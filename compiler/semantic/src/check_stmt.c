#include "sema_internal.h"

#include <string.h>

static bool sv_eq_lit(StringView sv, const char *lit) {
    return ae_string_view_equal(sv, ae_string_view_from_cstr(lit));
}

static SemanticStmt *alloc_stmt(
    SemaContext *ctx,
    const SemaFnCtx *fn_ctx,
    SemanticStmtKind kind,
    Span span
) {
    if (fn_ctx->is_def_check) return NULL;
    SemanticStmt *s = (SemanticStmt *)ae_arena_calloc(ctx->result_arena, 1, sizeof(SemanticStmt));
    s->kind = kind;
    s->span = span;
    return s;
}

static bool unpack_ref_stmt(
    const SemaContext *ctx,
    SemanticTypeId tid,
    SyntaxReferenceModifier *out_mod,
    SemanticTypeId *out_pointee
) {
    if (sema_tid_is_symbolic(tid)) {
        const SemaSymType *st = sema_get_sym_type(ctx, tid);
        if (st != NULL && st->kind == SEMA_SYMTYPE_REFERENCE) {
            *out_mod = st->data.ref_info.modifier;
            *out_pointee = st->data.ref_info.pointee_tid;
            return true;
        }
        return false;
    }
    const SemanticType *t = sema_get_type(ctx, tid);
    if (t != NULL && t->kind == SEMANTIC_TYPE_REFERENCE) {
        *out_mod = t->data.ref_info.modifier;
        *out_pointee = t->data.ref_info.pointee_type_id;
        return true;
    }
    return false;
}

static bool stmt_local_eq_sv(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const SemaFnCtx *fn_ctx = (const SemaFnCtx *)eq_ctx;
    const StringView *name = (const StringView *)key;
    return ae_string_view_equal(fn_ctx->scope_locals.data[existing_idx].name, *name);
}

static void pop_locals_to_depth(SemaFnCtx *fn_ctx, uint32_t target_depth) {
    while (fn_ctx->scope_locals.count > 0 &&
           fn_ctx->scope_locals.data[fn_ctx->scope_locals.count - 1].scope_depth > target_depth) {
        uint32_t popped_idx = (uint32_t)(fn_ctx->scope_locals.count - 1);
        StringView name = fn_ctx->scope_locals.data[popped_idx].name;
        uint64_t h = ae_hash_sv(name);
        uint32_t found = ae_hash_index_find(&fn_ctx->scope_local_index, h, &name, stmt_local_eq_sv, fn_ctx);
        if (found == popped_idx) {
            (void)ae_hash_index_remove(&fn_ctx->scope_local_index, h, &name, stmt_local_eq_sv, fn_ctx);
        }
        fn_ctx->scope_locals.count -= 1;
    }
}

static SemanticLocalId push_local(
    SemaFnCtx *fn_ctx,
    StringView name,
    SemanticTypeId type_id,
    SemanticTypeId storage_type_id,
    bool is_parameter,
    bool is_stack_storage,
    const SyntaxNode *init_ast,
    Span span
) {
    SemanticLocalId lid = (SemanticLocalId)fn_ctx->hir_locals.count;
    if (!fn_ctx->is_def_check) {
        SemanticLocal hl;
        memset(&hl, 0, sizeof(hl));
        hl.id = lid;
        hl.name = ae_string_view_clone(fn_ctx->hir_locals.arena, name);
        hl.type_id = type_id;
        hl.is_parameter = is_parameter;
        hl.is_stack_storage = is_stack_storage;
        hl.storage_type_id = storage_type_id;
        hl.span = span;
        sema_local_vec_push(&fn_ctx->hir_locals, hl);
    }
    SemaLocalEntry le;
    memset(&le, 0, sizeof(le));
    le.name = name;
    le.local_id = lid;
    le.type_id = type_id;
    le.storage_type_id = storage_type_id;
    le.scope_depth = fn_ctx->scope_depth;
    le.is_parameter = is_parameter;
    le.is_stack_storage = is_stack_storage;
    le.init_ast = init_ast;
    le.const_state = 0;
    le.span = span;
    uint32_t idx = (uint32_t)fn_ctx->scope_locals.count;
    sema_local_entry_vec_push(&fn_ctx->scope_locals, le);
    (void)ae_hash_index_insert(
        &fn_ctx->scope_local_index, ae_hash_sv(name), &name, idx, stmt_local_eq_sv, fn_ctx, NULL
    );
    return lid;
}

static const SemanticStmt *check_let_stmt(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SyntaxLetStmt *ls
) {
    /* Shadowing check against locals, generic params, current ns, project root */
    bool name_ok = sema_check_no_shadowing(
        ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx,
        fn_ctx->source, ls->name->value, ls->name->header.span
    );

    bool has_explicit_type = (ls->type != NULL);
    SemanticTypeId binding_tid = SEMANTIC_INVALID_ID;
    if (has_explicit_type) {
        binding_tid = sema_resolve_type(
            ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx->source,
            ls->type, false, fn_ctx->subst, fn_ctx
        );
    }

    const SyntaxNode *init = ls->initializer;
    if (init == NULL) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, ls->header.span);
        return NULL;
    }

    /* Check direct @var(...) or @var_uninit(T) (NO parentheses allowed!) */
    if (init->kind == SYNTAX_KIND_BUILTIN_EXPR) {
        const SyntaxBuiltinExpr *be = (const SyntaxBuiltinExpr *)init;
        StringView bn = be->name->value;

        if (sv_eq_lit(bn, "static") || sv_eq_lit(bn, "const") || sv_eq_lit(bn, "thread_local")) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, init->span);
            return NULL;
        }

        if (sv_eq_lit(bn, "var")) {
            if (be->arguments.count != 1) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, init->span);
                return NULL;
            }
            SemanticTypeId obj_tid = SEMANTIC_INVALID_ID;
            const SemanticExpr *val_expr = sema_check_expr(ctx, fn_ctx, be->arguments.data[0], &obj_tid, false);
            if (!sema_tid_is_valid(obj_tid) || (has_explicit_type && !sema_tid_is_valid(binding_tid))) return NULL;
            if (!sema_type_is_complete(ctx, obj_tid)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->arguments.data[0]->span);
                return NULL;
            }
            /* @var(init) yields &T (readwrite); explicit binding_tid may narrow permission to &[mod] T */
            SemanticTypeId produced_ref = sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_READWRITE, obj_tid);
            if (has_explicit_type) {
                if (!sema_type_assignable(ctx, produced_ref, binding_tid, fn_ctx->is_def_check)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, init->span);
                    return NULL;
                }
            } else {
                binding_tid = produced_ref;
            }
            if (!name_ok) return NULL;
            SemanticLocalId lid = push_local(fn_ctx, ls->name->value, binding_tid, obj_tid, false, true, NULL, ls->name->header.span);
            if (fn_ctx->is_def_check) return NULL;
            SemanticStmt *st = alloc_stmt(ctx, fn_ctx, SEMANTIC_STMT_LOCAL_INIT, ls->header.span);
            st->data.local_init.local_id = lid;
            st->data.local_init.initializer = val_expr;
            return st;
        }

        if (sv_eq_lit(bn, "var_uninit")) {
            if (be->arguments.count != 1) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, init->span);
                return NULL;
            }
            SemanticTypeId obj_tid = sema_resolve_type(
                ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx->source,
                be->arguments.data[0], false, fn_ctx->subst, fn_ctx
            );
            if (!sema_tid_is_valid(obj_tid) || (has_explicit_type && !sema_tid_is_valid(binding_tid))) return NULL;
            SemanticTypeId produced_ref = sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_READWRITE, obj_tid);
            if (has_explicit_type) {
                if (!sema_type_assignable(ctx, produced_ref, binding_tid, fn_ctx->is_def_check)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, init->span);
                    return NULL;
                }
            } else {
                binding_tid = produced_ref;
            }
            if (!name_ok) return NULL;
            SemanticLocalId lid = push_local(fn_ctx, ls->name->value, binding_tid, obj_tid, false, true, NULL, ls->name->header.span);
            if (fn_ctx->is_def_check) return NULL;
            SemanticStmt *st = alloc_stmt(ctx, fn_ctx, SEMANTIC_STMT_LOCAL_INIT, ls->header.span);
            st->data.local_init.local_id = lid;
            st->data.local_init.initializer = NULL;
            return st;
        }
    }

    /* Normal local value binding */
    SemanticTypeId init_tid = SEMANTIC_INVALID_ID;
    const SemanticExpr *init_expr = sema_check_expr(ctx, fn_ctx, init, &init_tid, false);
    if (!sema_tid_is_valid(init_tid) || (has_explicit_type && !sema_tid_is_valid(binding_tid))) return NULL;
    const SemanticExpr *coerced = init_expr;
    if (has_explicit_type) {
        coerced = sema_coerce_expr(ctx, fn_ctx, init_expr, init_tid, binding_tid, init->span);
        if (!sema_type_assignable(ctx, init_tid, binding_tid, fn_ctx->is_def_check)) return NULL;
    } else {
        if (!sema_type_is_complete(ctx, init_tid)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, init->span);
            return NULL;
        }
        binding_tid = init_tid;
    }
    if (!name_ok) return NULL;

    /* Record init_ast on SemaLocalEntry for lazy const-eval (B2 方案 2) */
    SemanticLocalId lid = push_local(fn_ctx, ls->name->value, binding_tid, binding_tid, false, false, init, ls->name->header.span);
    if (fn_ctx->is_def_check) return NULL;
    SemanticStmt *st = alloc_stmt(ctx, fn_ctx, SEMANTIC_STMT_LOCAL_INIT, ls->header.span);
    st->data.local_init.local_id = lid;
    st->data.local_init.initializer = coerced;
    return st;
}

static const SemanticStmt *check_block_impl(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SyntaxBlockStmt *block,
    bool open_new_scope,
    bool *out_has_normal_succ
);

static const SemanticStmt *check_match_stmt(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SyntaxMatchStmt *ms,
    bool *out_has_normal_succ
) {
    *out_has_normal_succ = true;
    SemanticTypeId stid = SEMANTIC_INVALID_ID;
    const SemanticExpr *scrut = sema_check_expr(ctx, fn_ctx, ms->expression, &stid, false);
    if (!sema_tid_is_valid(stid)) return NULL;

    if (!sema_tid_is_symbolic(stid)) {
        const SemanticType *st = sema_get_type(ctx, stid);
        if (st == NULL || st->kind != SEMANTIC_TYPE_VARIANT) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_MATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, ms->expression->span);
            return NULL;
        }
        if (!sema_ensure_type_layout_ready(ctx, stid, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, ms->expression->span)) {
            return NULL;
        }
    }

    size_t total_cases = 0;
    if (!sema_variant_case_count(ctx, stid, &total_cases) || total_cases == 0) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_MATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, ms->expression->span);
        return NULL;
    }

    bool *covered = (bool *)ae_arena_calloc(ctx->scratch, total_cases, sizeof(bool));
    size_t covered_count = 0;
    bool had_bad_case = false;
    bool any_arm_succ = false;

    size_t arm_count = ms->arms.count;
    SemanticMatchArm *hir_arms = NULL;
    if (!fn_ctx->is_def_check && arm_count > 0) {
        hir_arms = (SemanticMatchArm *)ae_arena_calloc(ctx->result_arena, arm_count, sizeof(SemanticMatchArm));
    }

    for (size_t i = 0; i < arm_count; ++i) {
        const SyntaxMatchArm *arm = (const SyntaxMatchArm *)ms->arms.data[i];
        uint32_t *cidxs = NULL;
        uint32_t valid_cidx_cnt = 0;
        if (!fn_ctx->is_def_check && arm->cases.count > 0) {
            cidxs = (uint32_t *)ae_arena_calloc(ctx->result_arena, arm->cases.count, sizeof(uint32_t));
        }

        bool arm_has_binding = false;
        const SyntaxIdentifier *bind_ident = NULL;
        SemanticTypeId bind_tid = SEMANTIC_INVALID_ID;

        for (size_t c = 0; c < arm->cases.count; ++c) {
            const SyntaxMatchCase *mc = (const SyntaxMatchCase *)arm->cases.data[c];
            uint32_t cidx = 0;
            SemanticTypeId ptid = SEMANTIC_INVALID_ID;
            if (!sema_lookup_variant_case(ctx, stid, mc->case_name->value, &cidx, &ptid, NULL)) {
                had_bad_case = true;
                sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, mc->case_name->header.span);
                continue;
            }
            if (covered[cidx]) {
                sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_MATCH_CASE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, mc->header.span);
                continue;
            }
            covered[cidx] = true;
            covered_count += 1;
            if (cidxs != NULL) {
                cidxs[valid_cidx_cnt++] = cidx;
            }

            if (mc->binding_name != NULL) {
                if (arm->cases.count > 1) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_MATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, mc->binding_name->header.span);
                } else if (!sema_tid_is_valid(ptid)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_MATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, mc->binding_name->header.span);
                } else {
                    arm_has_binding = true;
                    bind_ident = mc->binding_name;
                    bind_tid = ptid;
                }
            }
        }

        fn_ctx->scope_depth += 1;
        SemanticLocalId bind_lid = SEMANTIC_INVALID_ID;
        bool pushed_binding = false;
        if (arm_has_binding && bind_ident != NULL) {
            if (sema_check_no_shadowing(
                    ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx,
                    fn_ctx->source, bind_ident->value, bind_ident->header.span
                )) {
                bind_lid = push_local(
                    fn_ctx, bind_ident->value, bind_tid, bind_tid,
                    false, false, NULL, bind_ident->header.span
                );
                pushed_binding = true;
            }
        }
        bool arm_succ = true;
        const SemanticStmt *body_hir = check_block_impl(ctx, fn_ctx, arm->body, false, &arm_succ);
        pop_locals_to_depth(fn_ctx, fn_ctx->scope_depth - 1);
        fn_ctx->scope_depth -= 1;

        if (arm_succ) any_arm_succ = true;
        if (hir_arms != NULL) {
            hir_arms[i].case_indices = cidxs;
            hir_arms[i].case_count = valid_cidx_cnt;
            hir_arms[i].has_binding = pushed_binding;
            hir_arms[i].binding_local = bind_lid;
            hir_arms[i].body_block = body_hir;
        }
    }

    const SemanticStmt *else_hir = NULL;
    if (ms->else_branch != NULL) {
        if (!had_bad_case && covered_count == total_cases) {
            sema_emit_error(ctx, SEMANTIC_ERROR_REDUNDANT_MATCH_ELSE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, ms->else_branch->header.span);
        }
        bool else_succ = true;
        else_hir = sema_check_block(ctx, fn_ctx, ms->else_branch, &else_succ);
        if (else_succ) any_arm_succ = true;
    } else if (!had_bad_case && covered_count < total_cases) {
        sema_emit_error(ctx, SEMANTIC_ERROR_NON_EXHAUSTIVE_MATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, ms->header.span);
    }

    *out_has_normal_succ = any_arm_succ;
    if (fn_ctx->is_def_check) return NULL;
    SemanticStmt *st = alloc_stmt(ctx, fn_ctx, SEMANTIC_STMT_MATCH, ms->header.span);
    st->data.match_stmt.scrutinee = scrut;
    st->data.match_stmt.arms = ae_semantic_match_arm_slice_make(hir_arms, arm_count);
    st->data.match_stmt.else_block = else_hir;
    return st;
}

const SemanticStmt *sema_check_stmt(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SyntaxNode *node,
    bool *out_has_normal_succ
) {
    *out_has_normal_succ = true;
    if (node == NULL) return NULL;

    switch (node->kind) {
    case SYNTAX_KIND_BLOCK_STMT:
        return sema_check_block(ctx, fn_ctx, (const SyntaxBlockStmt *)node, out_has_normal_succ);

    case SYNTAX_KIND_LET_STMT:
        return check_let_stmt(ctx, fn_ctx, (const SyntaxLetStmt *)node);

    case SYNTAX_KIND_SET_STMT: {
        const SyntaxSetStmt *ss = (const SyntaxSetStmt *)node;
        SemanticTypeId ltid = SEMANTIC_INVALID_ID;
        SemanticTypeId rtid = SEMANTIC_INVALID_ID;
        const SemanticExpr *lhs = sema_check_expr(ctx, fn_ctx, ss->lhs, &ltid, false);
        const SemanticExpr *rhs = sema_check_expr(ctx, fn_ctx, ss->rhs, &rtid, false);
        if (!sema_tid_is_valid(ltid) || !sema_tid_is_valid(rtid)) return NULL;

        SyntaxReferenceModifier mod;
        SemanticTypeId ptid = SEMANTIC_INVALID_ID;
        if (!unpack_ref_stmt(ctx, ltid, &mod, &ptid)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_SET_TARGET, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, ss->lhs->span);
            return NULL;
        }
        if (mod != SYNTAX_REFERENCE_MODIFIER_READWRITE && mod != SYNTAX_REFERENCE_MODIFIER_WRITEONLY) {
            sema_emit_error(ctx, SEMANTIC_ERROR_REFERENCE_PERMISSION_DENIED, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, ss->lhs->span);
            return NULL;
        }
        if (!sema_type_is_complete(ctx, ptid)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, ss->lhs->span);
            return NULL;
        }
        const SemanticExpr *coerced = sema_coerce_expr(ctx, fn_ctx, rhs, rtid, ptid, ss->rhs->span);
        if (!sema_type_assignable(ctx, rtid, ptid, fn_ctx->is_def_check)) return NULL;
        if (fn_ctx->is_def_check) return NULL;
        SemanticStmt *st = alloc_stmt(ctx, fn_ctx, SEMANTIC_STMT_SET, ss->header.span);
        st->data.set_stmt.lhs = lhs;
        st->data.set_stmt.rhs = coerced;
        st->data.set_stmt.op_span = ss->header.span;
        return st;
    }

    case SYNTAX_KIND_IF_STMT: {
        const SyntaxIfStmt *is = (const SyntaxIfStmt *)node;
        SemanticTypeId ctid = SEMANTIC_INVALID_ID;
        const SemanticExpr *cond = sema_check_expr(ctx, fn_ctx, is->condition, &ctid, false);
        if (sema_tid_is_valid(ctid) && ctid != ctx->core_types.type_bool) {
            sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, is->condition->span);
        }
        bool then_succ = true;
        const SemanticStmt *then_blk = sema_check_block(ctx, fn_ctx, is->then_branch, &then_succ);
        bool else_succ = true;
        const SemanticStmt *else_br = NULL;
        if (is->else_branch != NULL) {
            else_br = sema_check_stmt(ctx, fn_ctx, is->else_branch, &else_succ);
            *out_has_normal_succ = then_succ || else_succ;
        } else {
            *out_has_normal_succ = true;
        }
        if (fn_ctx->is_def_check) return NULL;
        SemanticStmt *st = alloc_stmt(ctx, fn_ctx, SEMANTIC_STMT_IF, is->header.span);
        st->data.if_stmt.condition = cond;
        st->data.if_stmt.then_block = then_blk;
        st->data.if_stmt.else_branch = else_br;
        return st;
    }

    case SYNTAX_KIND_MATCH_STMT:
        return check_match_stmt(ctx, fn_ctx, (const SyntaxMatchStmt *)node, out_has_normal_succ);

    case SYNTAX_KIND_WHILE_STMT: {
        const SyntaxWhileStmt *ws = (const SyntaxWhileStmt *)node;
        SemanticTypeId ctid = SEMANTIC_INVALID_ID;
        const SemanticExpr *cond = sema_check_expr(ctx, fn_ctx, ws->condition, &ctid, false);
        if (sema_tid_is_valid(ctid) && ctid != ctx->core_types.type_bool) {
            sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, ws->condition->span);
        }
        fn_ctx->loop_depth += 1;
        bool body_succ = true;
        const SemanticStmt *body = sema_check_block(ctx, fn_ctx, ws->body, &body_succ);
        fn_ctx->loop_depth -= 1;
        /* Structural rule: while ALWAYS has a normal successor (even while (true)) */
        *out_has_normal_succ = true;
        if (fn_ctx->is_def_check) return NULL;
        SemanticStmt *st = alloc_stmt(ctx, fn_ctx, SEMANTIC_STMT_WHILE, ws->header.span);
        st->data.while_stmt.condition = cond;
        st->data.while_stmt.body_block = body;
        return st;
    }

    case SYNTAX_KIND_DEFER_STMT: {
        const SyntaxDeferStmt *ds = (const SyntaxDeferStmt *)node;
        if (fn_ctx->in_defer) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_DEFER_STATEMENT, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, ds->header.span);
            return NULL;
        }
        bool saved_in_defer = fn_ctx->in_defer;
        uint32_t saved_base = fn_ctx->defer_loop_base;
        fn_ctx->in_defer = true;
        fn_ctx->defer_loop_base = fn_ctx->loop_depth;

        /* Independent inner scope for defer body */
        fn_ctx->scope_depth += 1;
        bool inner_succ = true;
        const SemanticStmt *inner = sema_check_stmt(ctx, fn_ctx, ds->statement, &inner_succ);
        pop_locals_to_depth(fn_ctx, fn_ctx->scope_depth - 1);
        fn_ctx->scope_depth -= 1;

        fn_ctx->in_defer = saved_in_defer;
        fn_ctx->defer_loop_base = saved_base;
        *out_has_normal_succ = true;
        if (fn_ctx->is_def_check) return NULL;
        SemanticStmt *st = alloc_stmt(ctx, fn_ctx, SEMANTIC_STMT_DEFER, ds->header.span);
        st->data.defer_stmt.statement = inner;
        return st;
    }

    case SYNTAX_KIND_BREAK_STMT:
    case SYNTAX_KIND_CONTINUE_STMT: {
        if (fn_ctx->loop_depth == 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_BREAK_OR_CONTINUE_OUTSIDE_LOOP, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
        } else if (fn_ctx->in_defer && fn_ctx->loop_depth <= fn_ctx->defer_loop_base) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_DEFER_STATEMENT, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
        }
        *out_has_normal_succ = false;
        return alloc_stmt(
            ctx, fn_ctx,
            (node->kind == SYNTAX_KIND_BREAK_STMT) ? SEMANTIC_STMT_BREAK : SEMANTIC_STMT_CONTINUE,
            node->span
        );
    }

    case SYNTAX_KIND_RETURN_STMT: {
        const SyntaxReturnStmt *rs = (const SyntaxReturnStmt *)node;
        *out_has_normal_succ = false;
        if (fn_ctx->in_defer) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_DEFER_STATEMENT, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, rs->header.span);
            return NULL;
        }
        if (fn_ctx->return_kind == SEMANTIC_RETURN_NEVER) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_RETURN_VALUE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, rs->header.span);
            return NULL;
        }
        if (fn_ctx->return_kind == SEMANTIC_RETURN_NONE) {
            if (rs->value != NULL) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_RETURN_VALUE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, rs->value->span);
                return NULL;
            }
            SemanticStmt *st = alloc_stmt(ctx, fn_ctx, SEMANTIC_STMT_RETURN, rs->header.span);
            if (st != NULL) st->data.return_stmt.value = NULL;
            return st;
        }
        /* Value-returning function */
        if (rs->value == NULL) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_RETURN_VALUE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, rs->header.span);
            return NULL;
        }
        SemanticTypeId vtid = SEMANTIC_INVALID_ID;
        const SemanticExpr *val = sema_check_expr(ctx, fn_ctx, rs->value, &vtid, false);
        if (!sema_tid_is_valid(vtid)) return NULL;
        const SemanticExpr *coerced = sema_coerce_expr(ctx, fn_ctx, val, vtid, fn_ctx->return_type_id, rs->value->span);
        if (!sema_type_assignable(ctx, vtid, fn_ctx->return_type_id, fn_ctx->is_def_check)) return NULL;
        if (fn_ctx->is_def_check) return NULL;
        SemanticStmt *st = alloc_stmt(ctx, fn_ctx, SEMANTIC_STMT_RETURN, rs->header.span);
        st->data.return_stmt.value = coerced;
        return st;
    }

    case SYNTAX_KIND_EXPR_STMT: {
        const SyntaxExprStmt *es = (const SyntaxExprStmt *)node;
        const SyntaxNode *inner = es->expression;
        while (inner != NULL && inner->kind == SYNTAX_KIND_PARENTHESIZED_EXPR) {
            inner = ((const SyntaxParenthesizedExpr *)inner)->expression;
        }
        if (inner == NULL || inner->kind != SYNTAX_KIND_CALL_EXPR) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_EXPR_STATEMENT, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, es->header.span);
            return NULL;
        }
        bool is_never = false;
        const SemanticExpr *call_expr = sema_check_call_stmt(ctx, fn_ctx, (const SyntaxCallExpr *)inner, &is_never);
        *out_has_normal_succ = !is_never;
        if (fn_ctx->is_def_check) return NULL;
        SemanticStmt *st = alloc_stmt(ctx, fn_ctx, SEMANTIC_STMT_EXPR, es->header.span);
        st->data.expr_stmt.expression = call_expr;
        return st;
    }

    default:
        return NULL;
    }
}

static const SemanticStmt *check_block_impl(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SyntaxBlockStmt *block,
    bool open_new_scope,
    bool *out_has_normal_succ
) {
    if (open_new_scope) fn_ctx->scope_depth += 1;

    size_t count = block->statements.count;
    const SemanticStmt **stmts = NULL;
    size_t out_count = 0;
    if (!fn_ctx->is_def_check && count > 0) {
        stmts = (const SemanticStmt **)ae_arena_calloc(ctx->result_arena, count, sizeof(const SemanticStmt *));
    }

    bool saved_outer_unreach = fn_ctx->in_unreachable_region;
    bool reachable = true;
    bool reported_unreachable = false;
    bool emit_info_here = !saved_outer_unreach && (fn_ctx->is_def_check || fn_ctx->subst == NULL);
    for (size_t i = 0; i < count; ++i) {
        const SyntaxNode *sn = block->statements.data[i];
        if (!reachable && !reported_unreachable) {
            if (emit_info_here) {
                sema_emit_info(ctx, SEMANTIC_INFO_UNREACHABLE_CODE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, sn->span);
            }
            reported_unreachable = true;
        }
        bool stmt_succ = true;
        const SemanticStmt *hs = sema_check_stmt(ctx, fn_ctx, sn, &stmt_succ);
        if (stmts != NULL && hs != NULL) {
            stmts[out_count++] = hs;
        }
        if (reachable && !stmt_succ) {
            reachable = false;
            fn_ctx->in_unreachable_region = true;
        }
    }
    fn_ctx->in_unreachable_region = saved_outer_unreach;

    if (open_new_scope) {
        pop_locals_to_depth(fn_ctx, fn_ctx->scope_depth - 1);
        fn_ctx->scope_depth -= 1;
    }

    *out_has_normal_succ = reachable;
    if (fn_ctx->is_def_check) return NULL;
    SemanticStmt *blk = alloc_stmt(ctx, fn_ctx, SEMANTIC_STMT_BLOCK, block->header.span);
    blk->data.block.statements = ae_semantic_stmt_ptr_slice_make(stmts, out_count);
    return blk;
}

const SemanticStmt *sema_check_block(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SyntaxBlockStmt *block,
    bool *out_has_normal_succ
) {
    return check_block_impl(ctx, fn_ctx, block, true, out_has_normal_succ);
}

void sema_check_func_body(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxFuncDecl *decl,
    SemaSymbol *owner_type_sym,
    SemanticFunctionId fid,
    const SemaTypeSubst *subst,
    const SemaCapReq *cap_reqs,
    size_t cap_req_count,
    bool is_def_check
) {
    if (decl->body == NULL) return;

    SemaFnCtx fn_ctx;
    memset(&fn_ctx, 0, sizeof(fn_ctx));
    fn_ctx.project_id = project_id;
    fn_ctx.unit_index = unit_index;
    fn_ctx.ns = ns;
    fn_ctx.source = source;
    fn_ctx.ast_decl = decl;
    fn_ctx.func_id = fid;
    fn_ctx.qualified_name = sema_make_qualified_name(ctx->scratch, ns, owner_type_sym, decl->name->value);
    fn_ctx.is_def_check = is_def_check;
    fn_ctx.scope_depth = 0;
    fn_ctx.subst = subst;
    fn_ctx.cap_reqs = cap_reqs;
    fn_ctx.cap_req_count = cap_req_count;
    fn_ctx.scope_locals = sema_local_entry_vec_make(ctx->scratch);
    fn_ctx.scope_local_index = ae_hash_index_make(ctx->scratch);
    fn_ctx.hir_locals = sema_local_vec_make(is_def_check ? ctx->scratch : ctx->result_arena);

    if (is_def_check) {
        if (decl->return_kind == SYNTAX_RETURN_NEVER) {
            fn_ctx.return_kind = SEMANTIC_RETURN_NEVER;
            fn_ctx.return_type_id = SEMANTIC_INVALID_ID;
        } else if (decl->return_kind == SYNTAX_RETURN_TYPE) {
            fn_ctx.return_kind = SEMANTIC_RETURN_VALUE;
            fn_ctx.return_type_id = sema_resolve_type(ctx, project_id, unit_index, ns, source, decl->return_type, false, subst, NULL);
        } else {
            fn_ctx.return_kind = SEMANTIC_RETURN_NONE;
            fn_ctx.return_type_id = SEMANTIC_INVALID_ID;
        }
    } else {
        const SemanticFunction *fn = &ctx->functions.data[fid];
        const SemanticType *ft = sema_get_type(ctx, fn->signature_type_id);
        fn_ctx.qualified_name = fn->qualified_name;
        fn_ctx.return_kind = fn->return_kind;
        fn_ctx.return_type_id = (fn->return_kind == SEMANTIC_RETURN_VALUE && ft != NULL)
                                    ? ft->data.func_info.return_type_id
                                    : SEMANTIC_INVALID_ID;
    }

    /* Register parameters into scope 0 (shared with outermost body statements) */
    for (size_t i = 0; i < decl->parameters.count; ++i) {
        const SyntaxCallParameter *cp = (const SyntaxCallParameter *)decl->parameters.data[i];
        /* Check duplicate/shadowing parameter names (and disallow parameter annotations) */
        if (cp->annotations.count > 0) {
            SemaParsedAnnotations dummy;
            (void)sema_parse_annotations(ctx, project_id, unit_index, source, cp->annotations, 4, false, false, SEMA_VIS_INTERNAL, &dummy);
        }
        (void)sema_check_no_shadowing(ctx, project_id, unit_index, ns, &fn_ctx, source, cp->name->value, cp->name->header.span);

        SemanticTypeId ptid = SEMANTIC_INVALID_ID;
        if (is_def_check) {
            ptid = sema_resolve_type(ctx, project_id, unit_index, ns, source, cp->type, false, subst, NULL);
        } else {
            const SemanticType *ft = sema_get_type(ctx, ctx->functions.data[fid].signature_type_id);
            ptid = ft->data.func_info.parameter_types.data[i];
        }
        (void)push_local(&fn_ctx, cp->name->value, ptid, ptid, true, false, NULL, cp->name->header.span);
    }

    /* Check outermost block at scope_depth = 0 (shares scope with parameters) */
    bool has_normal_succ = true;
    const SemanticStmt *body_hir = check_block_impl(ctx, &fn_ctx, decl->body, false, &has_normal_succ);

    if (fn_ctx.return_kind == SEMANTIC_RETURN_VALUE && has_normal_succ) {
        sema_emit_error(ctx, SEMANTIC_ERROR_MISSING_RETURN, project_id, unit_index, source, decl->body->header.span);
    }

    if (!is_def_check && fid != SEMANTIC_INVALID_ID) {
        SemanticFunction *fn = &ctx->functions.data[fid];
        fn->locals = ae_semantic_local_slice_make(fn_ctx.hir_locals.data, fn_ctx.hir_locals.count);
        fn->body = body_hir;
        /* Closing '}' span for `: never` fallthrough trap location */
        Span bspan = decl->body->header.span;
        if (bspan.end > bspan.begin) {
            fn->body_end_span = ae_span_make(bspan.end - 1u, bspan.end);
        } else {
            fn->body_end_span = bspan;
        }
    }
}

static void stage5_walk_ns(SemaContext *ctx, const SemaNamespace *ns) {
    for (size_t i = 0; i < ns->symbols.count; ++i) {
        SemaSymbol *sym = ns->symbols.data[i];
        if (sym->poisoned) continue;
        if (sym->kind == SEMA_SYM_FUNC && !sym->is_generic && sym->sig_resolved && !sym->body_checked) {
            sym->body_checked = true;
            const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)sym->ast_decl;
            if (fd->body != NULL) {
                sema_check_func_body(
                    ctx, sym->project_id, sym->unit_index, ns, sym->source,
                    fd, NULL, sym->func_id, NULL, NULL, 0, false
                );
            }
        } else if (sym->kind == SEMA_SYM_TYPE && !sym->is_generic) {
            for (size_t a = 0; a < sym->assoc_decls.count; ++a) {
                SemaAssocDecl *ad = sym->assoc_decls.data[a];
                if (ad->poisoned || ad->is_generic || !ad->is_func || !ad->sig_resolved || ad->body_checked) {
                    continue;
                }
                ad->body_checked = true;
                const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)ad->ast_decl;
                if (fd->body != NULL) {
                    sema_check_func_body(
                        ctx, ad->project_id, ad->unit_index, ns, ad->source,
                        fd, sym, ad->func_id, NULL, NULL, 0, false
                    );
                }
            }
        }
    }
    for (size_t i = 0; i < ns->children.count; ++i) {
        stage5_walk_ns(ctx, ns->children.data[i]);
    }
}

void sema_stage5_check_bodies(SemaContext *ctx) {
    ctx->current_stage = 5;
    for (uint32_t p = 0; p < ctx->project_count; ++p) {
        stage5_walk_ns(ctx, ctx->projects[p].root_ns);
    }
    sema_drain_generic_func_worklist(ctx);
}
