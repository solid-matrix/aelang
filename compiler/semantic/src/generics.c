#include "sema_internal.h"

#include <stdio.h>
#include <string.h>

static bool sv_eq_lit_g(StringView sv, const char *lit) {
    return ae_string_view_equal(sv, ae_string_view_from_cstr(lit));
}

static bool generic_args_equal(const SemaGenericArg *a, const SemaGenericArg *b, size_t count) {
    for (size_t i = 0; i < count; ++i) {
        if (a[i].is_const != b[i].is_const) return false;
        if (a[i].is_const) {
            if (a[i].is_dependent || b[i].is_dependent) return false;
            if (a[i].const_usize != b[i].const_usize) return false;
        } else {
            if (a[i].type_id != b[i].type_id) return false;
        }
    }
    return true;
}

static uint64_t hash_generic_args(uint64_t h, const SemaGenericArg *args, size_t count) {
    h = ae_hash_u64(h, (uint64_t)count);
    for (size_t i = 0; i < count; ++i) {
        if (args[i].is_const) {
            h = ae_hash_u32(h, args[i].is_dependent ? 2u : 1u);
            h = ae_hash_u64(
                h,
                args[i].is_dependent
                    ? (uint64_t)(uintptr_t)args[i].const_expr
                    : args[i].const_usize
            );
        } else {
            h = ae_hash_u32(h, 0u);
            h = ae_hash_u32(h, args[i].type_id);
        }
    }
    return h;
}

typedef struct SemaGTypeKey {
    SemaSymbol *template_sym;
    const SemaGenericArg *args;
    size_t arg_count;
} SemaGTypeKey;

static uint64_t hash_gtype_key(const SemaGTypeKey *k) {
    uint64_t h = ae_hash_ptr(AE_FNV1A_64_OFFSET, k->template_sym);
    return hash_generic_args(h, k->args, k->arg_count);
}

static bool gtype_inst_eq(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const SemaContext *ctx = (const SemaContext *)eq_ctx;
    const SemaGenericTypeInst *inst = &ctx->gtype_insts.data[existing_idx];
    const SemaGTypeKey *k = (const SemaGTypeKey *)key;
    return inst->template_sym == k->template_sym &&
           inst->arg_count == k->arg_count &&
           generic_args_equal(inst->args, k->args, k->arg_count);
}

typedef struct SemaGGlobalKey {
    SemaAssocDecl *assoc_decl;
    const SemaGenericArg *owner_args;
    size_t owner_arg_count;
} SemaGGlobalKey;

static uint64_t hash_gglobal_key(const SemaGGlobalKey *k) {
    uint64_t h = ae_hash_ptr(AE_FNV1A_64_OFFSET, k->assoc_decl);
    return hash_generic_args(h, k->owner_args, k->owner_arg_count);
}

static bool gglobal_inst_eq(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const SemaContext *ctx = (const SemaContext *)eq_ctx;
    const SemaGenericGlobalInst *gi = &ctx->gglobal_insts.data[existing_idx];
    const SemaGGlobalKey *k = (const SemaGGlobalKey *)key;
    return gi->assoc_decl == k->assoc_decl &&
           gi->owner_arg_count == k->owner_arg_count &&
           generic_args_equal(gi->owner_args, k->owner_args, k->owner_arg_count);
}

typedef struct SemaGFuncKey {
    const SyntaxFuncDecl *ast_decl;
    const SemaGenericArg *args;
    size_t total_arg_count;
} SemaGFuncKey;

static uint64_t hash_gfunc_key(const SemaGFuncKey *k) {
    uint64_t h = ae_hash_ptr(AE_FNV1A_64_OFFSET, k->ast_decl);
    return hash_generic_args(h, k->args, k->total_arg_count);
}

static bool gfunc_inst_eq(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const SemaContext *ctx = (const SemaContext *)eq_ctx;
    const SemaGenericFuncInst *fi = &ctx->gfunc_insts.data[existing_idx];
    const SemaGFuncKey *k = (const SemaGFuncKey *)key;
    return fi->ast_decl == k->ast_decl &&
           fi->total_arg_count == k->total_arg_count &&
           generic_args_equal(fi->args, k->args, k->total_arg_count);
}

static bool failed_generic_decl_eq(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const SemaContext *ctx = (const SemaContext *)eq_ctx;
    return ctx->failed_generic_decls.data[existing_idx] == (const SyntaxFuncDecl *)key;
}

static void mark_failed_generic_decl(SemaContext *ctx, const SyntaxFuncDecl *fd) {
    if (fd == NULL) return;
    uint64_t h = ae_hash_ptr(AE_FNV1A_64_OFFSET, fd);
    if (ae_hash_index_find(&ctx->failed_generic_decl_index, h, fd, failed_generic_decl_eq, ctx) != AE_HASH_INDEX_EMPTY) {
        return;
    }
    uint32_t idx = (uint32_t)ctx->failed_generic_decls.count;
    sema_func_decl_vec_push(&ctx->failed_generic_decls, fd);
    ae_hash_index_insert_unique(&ctx->failed_generic_decl_index, h, idx);
}

static bool is_failed_generic_decl(const SemaContext *ctx, const SyntaxFuncDecl *fd) {
    if (fd == NULL) return false;
    uint64_t h = ae_hash_ptr(AE_FNV1A_64_OFFSET, fd);
    return ae_hash_index_find(&ctx->failed_generic_decl_index, h, fd, failed_generic_decl_eq, ctx) != AE_HASH_INDEX_EMPTY;
}

static SyntaxNodeSlice get_type_gparams(const SemaSymbol *sym) {
    if (sym->ast_decl->kind == SYNTAX_KIND_STRUCT_DECL) return ((const SyntaxStructDecl *)sym->ast_decl)->generic_parameters;
    if (sym->ast_decl->kind == SYNTAX_KIND_UNION_DECL) return ((const SyntaxUnionDecl *)sym->ast_decl)->generic_parameters;
    if (sym->ast_decl->kind == SYNTAX_KIND_VARIANT_DECL) return ((const SyntaxVariantDecl *)sym->ast_decl)->generic_parameters;
    return (SyntaxNodeSlice){NULL, 0};
}

static SyntaxNodeSlice get_type_requires(const SemaSymbol *sym) {
    if (sym->ast_decl->kind == SYNTAX_KIND_STRUCT_DECL) return ((const SyntaxStructDecl *)sym->ast_decl)->require_clauses;
    if (sym->ast_decl->kind == SYNTAX_KIND_UNION_DECL) return ((const SyntaxUnionDecl *)sym->ast_decl)->require_clauses;
    if (sym->ast_decl->kind == SYNTAX_KIND_VARIANT_DECL) return ((const SyntaxVariantDecl *)sym->ast_decl)->require_clauses;
    return (SyntaxNodeSlice){NULL, 0};
}

bool sema_resolve_generic_args_list(
    SemaContext *ctx,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const SemaNamespace *use_ns,
    const Source *use_source,
    Span use_span,
    SyntaxNodeSlice param_decls,
    SyntaxNodeSlice arg_nodes,
    const SemaTypeSubst *use_subst,
    SemaFnCtx *fn_ctx,
    SemaGenericArg *out_args,
    bool *out_any_symbolic
) {
    if (out_any_symbolic != NULL) *out_any_symbolic = false;
    if (arg_nodes.count != param_decls.count) {
        sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, use_project_id, use_unit_index, use_source, use_span);
        return false;
    }
    bool def_mode = (fn_ctx != NULL && fn_ctx->is_def_check);
    if (!def_mode && use_subst != NULL) {
        for (size_t i = 0; i < use_subst->count; ++i) {
            if ((use_subst->args[i].is_const && use_subst->args[i].is_dependent) ||
                (!use_subst->args[i].is_const && sema_tid_is_symbolic(use_subst->args[i].type_id))) {
                def_mode = true;
                break;
            }
        }
    }

    for (size_t i = 0; i < param_decls.count; ++i) {
        const SyntaxGenericParameter *gp = (const SyntaxGenericParameter *)param_decls.data[i];
        const SyntaxNode *arg_node = arg_nodes.data[i];
        memset(&out_args[i], 0, sizeof(out_args[i]));
        if (gp->type != NULL) {
            /* Const generic parameter (usize) */
            out_args[i].is_const = true;
            bool dep = false;
            uint64_t val = 0;
            if (!sema_eval_usize_const(
                    ctx, use_project_id, use_unit_index, use_ns, use_source,
                    arg_node, use_subst, fn_ctx, &val, def_mode ? &dep : NULL
                )) {
                return false;
            }
            if (dep) {
                out_args[i].is_dependent = true;
                out_args[i].const_expr = arg_node;
                if (out_any_symbolic != NULL) *out_any_symbolic = true;
            } else {
                out_args[i].const_usize = val;
            }
        } else {
            /* Type generic parameter: MUST be complete type! */
            out_args[i].is_const = false;
            SemanticTypeId tid = sema_resolve_type(
                ctx, use_project_id, use_unit_index, use_ns, use_source,
                arg_node, true, use_subst, fn_ctx
            );
            if (!sema_tid_is_valid(tid)) return false;
            if (!sema_type_is_complete(ctx, tid)) {
                sema_emit_error(
                    ctx,
                    SEMANTIC_ERROR_INCOMPLETE_TYPE_IN_GENERIC_ARG,
                    use_project_id,
                    use_unit_index,
                    use_source,
                    arg_node->span
                );
                return false;
            }
            out_args[i].type_id = tid;
            if (sema_tid_is_symbolic(tid) && out_any_symbolic != NULL) {
                *out_any_symbolic = true;
            }
        }
    }
    return true;
}

static SemanticTypeId resolve_cap_req_sig(
    SemaContext *ctx,
    uint32_t decl_project_id,
    uint32_t decl_unit_index,
    const SemaNamespace *decl_ns,
    const Source *decl_source,
    const SyntaxCapabilityRequire *cr,
    const SemaTypeSubst *subst
) {
    SemanticCallConv cc = SEMANTIC_CALL_CONV_DEFAULT;
    if (!sema_parse_call_conv(ctx, decl_project_id, decl_unit_index, decl_source, cr->calling_convention, &cc)) {
        return SEMANTIC_INVALID_ID;
    }
    size_t pcount = cr->parameter_types.count;
    SemanticTypeId *ptids = NULL;
    if (pcount > 0) {
        ptids = (SemanticTypeId *)ae_arena_alloc(ctx->scratch, pcount * sizeof(SemanticTypeId), _Alignof(SemanticTypeId));
        for (size_t i = 0; i < pcount; ++i) {
            ptids[i] = sema_resolve_type(
                ctx, decl_project_id, decl_unit_index, decl_ns, decl_source,
                cr->parameter_types.data[i], false, subst, NULL
            );
            if (!sema_tid_is_valid(ptids[i])) return SEMANTIC_INVALID_ID;
        }
    }
    SemanticReturnKind rk = SEMANTIC_RETURN_NONE;
    SemanticTypeId rtid = SEMANTIC_INVALID_ID;
    if (cr->return_kind == SYNTAX_RETURN_NEVER) {
        rk = SEMANTIC_RETURN_NEVER;
    } else if (cr->return_kind == SYNTAX_RETURN_TYPE) {
        rk = SEMANTIC_RETURN_VALUE;
        rtid = sema_resolve_type(
            ctx, decl_project_id, decl_unit_index, decl_ns, decl_source,
            cr->return_type, false, subst, NULL
        );
        if (!sema_tid_is_valid(rtid)) return SEMANTIC_INVALID_ID;
    }
    SemanticTypeId sig = sema_intern_func(ctx, ptids, pcount, cc, rk, rtid);
    if (sema_tid_is_valid(sig) && cc != SEMANTIC_CALL_CONV_DEFAULT) {
        if (!sema_check_c_abi_func_type(ctx, decl_project_id, decl_unit_index, decl_source, cr->header.span, sig)) {
            return SEMANTIC_INVALID_ID;
        }
    }
    return sig;
}

static bool check_single_capability(
    SemaContext *ctx,
    SemanticTypeId target_tid,
    StringView func_name,
    SemanticTypeId expected_sig_tid,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const Source *use_source,
    Span use_span,
    const SemaFnCtx *caller_ctx,
    bool def_mode
) {
    /* Cycle detection on req_check_stack (both def-mode and concrete mode per A4) */
    for (size_t i = 0; i < ctx->req_check_stack.count; ++i) {
        const SemaReqCheckFrame *f = &ctx->req_check_stack.data[i];
        if (sema_types_equal(ctx, f->target_tid, target_tid, def_mode) &&
            ae_string_view_equal(f->func_name, func_name) &&
            sema_types_equal(ctx, f->sig_tid, expected_sig_tid, def_mode)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_REQUIRE_CYCLE, use_project_id, use_unit_index, use_source, use_span);
            return false;
        }
    }

    /* Case 1: target is a symbolic type parameter T -> must match caller's explicit cap_reqs */
    if (sema_tid_is_symbolic(target_tid)) {
        const SemaSymType *st = sema_get_sym_type(ctx, target_tid);
        if (st != NULL && st->kind == SEMA_SYMTYPE_PARAM) {
            if (caller_ctx != NULL) {
                for (size_t i = 0; i < caller_ctx->cap_req_count; ++i) {
                    const SemaCapReq *cr = &caller_ctx->cap_reqs[i];
                    if (sema_types_equal(ctx, cr->type_param_tid, target_tid, true) &&
                        ae_string_view_equal(cr->func_name, func_name) &&
                        sema_types_equal(ctx, cr->sig_tid, expected_sig_tid, true)) {
                        return true;
                    }
                }
            }
            sema_emit_error(ctx, SEMANTIC_ERROR_CAPABILITY_REQUIRE_FAILED, use_project_id, use_unit_index, use_source, use_span);
            return false;
        }
    }

    /* Case 1b: concrete forwarded capability already verified (including visibility & recursive requires)
     * when the enclosing generic function was instantiated at its caller. */
    if (!def_mode && caller_ctx != NULL) {
        for (size_t i = 0; i < caller_ctx->cap_req_count; ++i) {
            const SemaCapReq *cr = &caller_ctx->cap_reqs[i];
            if (sema_types_equal(ctx, cr->type_param_tid, target_tid, false) &&
                ae_string_view_equal(cr->func_name, func_name) &&
                sema_types_equal(ctx, cr->sig_tid, expected_sig_tid, false)) {
                return true;
            }
        }
    }

    /* Case 2: target is concrete nominal type or symbolic GENERIC_APP (e.g. Box$[T]) */
    uint32_t gidx = UINT32_MAX;
    SemaSymbol *owner_sym = sema_type_origin_sym(ctx, target_tid, &gidx);
    if (owner_sym == NULL) {
        sema_emit_error(ctx, SEMANTIC_ERROR_CAPABILITY_REQUIRE_FAILED, use_project_id, use_unit_index, use_source, use_span);
        return false;
    }
    SemaAssocDecl *ad = sema_find_assoc_decl(owner_sym, func_name);
    if (ad == NULL || !ad->is_func || ad->poisoned) {
        sema_emit_error(ctx, SEMANTIC_ERROR_CAPABILITY_REQUIRE_FAILED, use_project_id, use_unit_index, use_source, use_span);
        return false;
    }
    /* Visibility checked strictly in the direct call-site project (A4!) */
    if (!sema_assoc_visible_from(ad, use_project_id)) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, use_project_id, use_unit_index, use_source, use_span);
        return false;
    }
    const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)ad->ast_decl;
    /* Target associated function must NOT declare its own generic parameters */
    if (fd->generic_parameters.count > 0) {
        sema_emit_error(ctx, SEMANTIC_ERROR_CAPABILITY_REQUIRE_FAILED, use_project_id, use_unit_index, use_source, use_span);
        return false;
    }

    /* Build owner type subst if owner is generic */
    SemaTypeSubst owner_subst;
    memset(&owner_subst, 0, sizeof(owner_subst));
    const SemaTypeSubst *subst_ptr = NULL;
    if (owner_sym->is_generic) {
        SyntaxNodeSlice ogp = get_type_gparams(owner_sym);
        StringView *pnames = (StringView *)ae_arena_alloc(ctx->scratch, ogp.count * sizeof(StringView), _Alignof(StringView));
        for (size_t i = 0; i < ogp.count; ++i) {
            pnames[i] = ((const SyntaxGenericParameter *)ogp.data[i])->name->value;
        }
        owner_subst.param_names = pnames;
        owner_subst.count = ogp.count;
        owner_subst.expr_ns = owner_sym->owner_ns;
        owner_subst.expr_project_id = owner_sym->project_id;
        owner_subst.expr_source = owner_sym->source;
        if (sema_tid_is_symbolic(target_tid)) {
            const SemaSymType *st = sema_get_sym_type(ctx, target_tid);
            owner_subst.args = st->data.generic_app.args;
        } else {
            owner_subst.args = ctx->gtype_insts.data[gidx].args;
        }
        subst_ptr = &owner_subst;
    }

    /* Compute target assoc func signature */
    SemanticTypeId actual_sig_tid = SEMANTIC_INVALID_ID;
    if (!ad->is_generic && ad->sig_resolved) {
        actual_sig_tid = ctx->functions.data[ad->func_id].signature_type_id;
    } else {
        SemanticCallConv cc = SEMANTIC_CALL_CONV_DEFAULT;
        if (!sema_parse_call_conv(ctx, ad->project_id, ad->unit_index, ad->source, fd->calling_convention, &cc)) {
            return false;
        }
        size_t pcount = fd->parameters.count;
        SemanticTypeId *ptids = NULL;
        if (pcount > 0) {
            ptids = (SemanticTypeId *)ae_arena_alloc(ctx->scratch, pcount * sizeof(SemanticTypeId), _Alignof(SemanticTypeId));
            for (size_t i = 0; i < pcount; ++i) {
                const SyntaxCallParameter *cp = (const SyntaxCallParameter *)fd->parameters.data[i];
                ptids[i] = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ad->owner_ns, ad->source, cp->type, false, subst_ptr, NULL);
                if (!sema_tid_is_valid(ptids[i])) return false;
            }
        }
        SemanticReturnKind rk = SEMANTIC_RETURN_NONE;
        SemanticTypeId rtid = SEMANTIC_INVALID_ID;
        if (fd->return_kind == SYNTAX_RETURN_NEVER) rk = SEMANTIC_RETURN_NEVER;
        else if (fd->return_kind == SYNTAX_RETURN_TYPE) {
            rk = SEMANTIC_RETURN_VALUE;
            rtid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ad->owner_ns, ad->source, fd->return_type, false, subst_ptr, NULL);
            if (!sema_tid_is_valid(rtid)) return false;
        }
        actual_sig_tid = sema_intern_func(ctx, ptids, pcount, cc, rk, rtid);
    }

    /* Exact signature equality (NO permission narrowing) */
    if (!sema_types_equal(ctx, actual_sig_tid, expected_sig_tid, def_mode)) {
        sema_emit_error(ctx, SEMANTIC_ERROR_CAPABILITY_REQUIRE_FAILED, use_project_id, use_unit_index, use_source, use_span);
        return false;
    }

    /* Check target atomic support if concrete intrinsic atomic */
    if (!def_mode && ad->anns.is_intrinsic) {
        if (!sema_check_target_atomic_use(ctx, use_project_id, use_unit_index, use_source, use_span, &ad->intrinsic)) {
            return false;
        }
    }

    /* Recursively verify target assoc func's own require clauses with cycle guard */
    if (fd->require_clauses.count > 0) {
        SemaReqCheckFrame frame = {target_tid, func_name, expected_sig_tid};
        sema_req_stack_push(&ctx->req_check_stack, frame);
        bool ok = sema_check_require_clauses(
            ctx, ad->project_id, ad->unit_index, ad->owner_ns, ad->source,
            fd->require_clauses, subst_ptr,
            use_project_id, use_unit_index, use_source, use_span,
            caller_ctx, def_mode
        );
        ctx->req_check_stack.count -= 1;
        if (!ok) return false;
    }

    return true;
}

bool sema_check_require_clauses(
    SemaContext *ctx,
    uint32_t decl_project_id,
    uint32_t decl_unit_index,
    const SemaNamespace *decl_ns,
    const Source *decl_source,
    SyntaxNodeSlice clauses,
    const SemaTypeSubst *subst,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const Source *use_source,
    Span use_span,
    const SemaFnCtx *caller_ctx,
    bool def_mode
) {
    bool all_ok = true;
    for (size_t i = 0; i < clauses.count; ++i) {
        const SyntaxNode *cl = clauses.data[i];
        if (cl->kind == SYNTAX_KIND_STATIC_REQUIRE) {
            const SyntaxStaticRequire *sr = (const SyntaxStaticRequire *)cl;
            SemaEvalVal v;
            bool dep = false;
            if (!sema_eval_const_expr(
                    ctx, decl_project_id, decl_unit_index, decl_ns, decl_source,
                    sr->condition, false, subst, NULL, &v, def_mode ? &dep : NULL
                )) {
                all_ok = false;
                continue;
            }
            if (dep) {
                if (sema_tid_is_valid(v.type_id) && v.type_id != ctx->core_types.type_bool) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, decl_project_id, decl_unit_index, decl_source, sr->condition->span);
                    all_ok = false;
                }
                continue;
            }
            if (v.type_id != ctx->core_types.type_bool || v.kind != SEMA_EVAL_BOOL) {
                sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, decl_project_id, decl_unit_index, decl_source, sr->condition->span);
                all_ok = false;
                continue;
            }
            if (!v.data.bool_val) {
                sema_emit_error(ctx, SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, use_project_id, use_unit_index, use_source, use_span);
                all_ok = false;
            }
        } else if (cl->kind == SYNTAX_KIND_CAPABILITY_REQUIRE) {
            const SyntaxCapabilityRequire *cr = (const SyntaxCapabilityRequire *)cl;
            SemanticTypeId target_tid = SEMANTIC_INVALID_ID;
            if (subst != NULL) {
                for (size_t s = 0; s < subst->count; ++s) {
                    if (ae_string_view_equal(subst->param_names[s], cr->type_name->value) && !subst->args[s].is_const) {
                        target_tid = subst->args[s].type_id;
                        break;
                    }
                }
            }
            if (!sema_tid_is_valid(target_tid)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_REQUIRE_CLAUSE, decl_project_id, decl_unit_index, decl_source, cr->type_name->header.span);
                all_ok = false;
                continue;
            }
            SemanticTypeId sig_tid = resolve_cap_req_sig(
                ctx, decl_project_id, decl_unit_index, decl_ns, decl_source, cr, subst
            );
            if (!sema_tid_is_valid(sig_tid)) {
                all_ok = false;
                continue;
            }
            if (!check_single_capability(
                    ctx, target_tid, cr->function_name->value, sig_tid,
                    use_project_id, use_unit_index, use_source, use_span,
                    caller_ctx, def_mode
                )) {
                all_ok = false;
            }
        }
    }
    return all_ok;
}

SemanticTypeId sema_instantiate_generic_type(
    SemaContext *ctx,
    SemaSymbol *template_sym,
    const SemaGenericArg *args,
    size_t arg_count,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const Source *use_source,
    Span use_span
) {
    /* 1. Check active recursive type expansion stack: same template with DIFFERENT args -> 607! */
    for (size_t i = 0; i < ctx->type_expand_stack.count; ++i) {
        const SemaTypeExpandFrame *fr = &ctx->type_expand_stack.data[i];
        if (fr->template_sym == template_sym) {
            if (!generic_args_equal(fr->args, args, arg_count)) {
                sema_emit_error(
                    ctx,
                    SEMANTIC_ERROR_GENERIC_RECURSIVE_INSTANTIATION,
                    use_project_id,
                    use_unit_index,
                    use_source,
                    use_span
                );
                return SEMANTIC_INVALID_ID;
            }
            break;
        }
    }

    /* 2. Check existing concrete instance cache */
    SemaGTypeKey gkey = {template_sym, args, arg_count};
    uint64_t ghash = hash_gtype_key(&gkey);
    uint32_t found_gtype = ae_hash_index_find(&ctx->gtype_inst_index, ghash, &gkey, gtype_inst_eq, ctx);
    if (found_gtype != AE_HASH_INDEX_EMPTY) {
        return ctx->gtype_insts.data[found_gtype].concrete_tid;
    }

    if (ctx->gtype_insts.count >= SEMA_MAX_INSTANTIATIONS) {
        sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_INSTANTIATION_LIMIT, use_project_id, use_unit_index, use_source, use_span);
        return SEMANTIC_INVALID_ID;
    }

    /* 3. Verify static require clauses on generic type (even when used only via reference!) */
    SyntaxNodeSlice gparams = get_type_gparams(template_sym);
    StringView *pnames = (StringView *)ae_arena_alloc(ctx->scratch, gparams.count * sizeof(StringView), _Alignof(StringView));
    for (size_t i = 0; i < gparams.count; ++i) {
        pnames[i] = ((const SyntaxGenericParameter *)gparams.data[i])->name->value;
    }
    SemaGenericArg *copied = (SemaGenericArg *)ae_arena_alloc(ctx->scratch, arg_count * sizeof(SemaGenericArg), _Alignof(SemaGenericArg));
    memcpy(copied, args, arg_count * sizeof(SemaGenericArg));

    SemaTypeSubst subst = {
        .param_names = pnames,
        .args = copied,
        .count = arg_count,
        .expr_ns = template_sym->owner_ns,
        .expr_project_id = template_sym->project_id,
        .expr_source = template_sym->source,
    };
    SyntaxNodeSlice reqs = get_type_requires(template_sym);
    if (reqs.count > 0) {
        if (!sema_check_require_clauses(
                ctx, template_sym->project_id, template_sym->unit_index,
                template_sym->owner_ns, template_sym->source, reqs, &subst,
                use_project_id, use_unit_index, use_source, use_span, NULL, false
            )) {
            return SEMANTIC_INVALID_ID;
        }
    }

    /* 4. Allocate concrete SemanticType and cache entry BEFORE expanding fields (allows &ListNode$[T]!) */
    SemanticType t;
    memset(&t, 0, sizeof(t));
    t.id = (SemanticTypeId)ctx->types.count;
    bool is_intrinsic_simd =
        template_sym->anns.is_intrinsic &&
        (template_sym == ctx->core_simd_sym || template_sym == ctx->core_simd_mask_sym) &&
        arg_count == 2u && !copied[0].is_const && copied[1].is_const;
    bool is_intrinsic_array =
        template_sym->anns.is_intrinsic &&
        template_sym == ctx->core_array_sym &&
        arg_count == 2u && !copied[0].is_const && copied[1].is_const;
    if (is_intrinsic_simd) {
        const SemanticType *et = sema_get_type(ctx, copied[0].type_id);
        uint64_t total_sz = (et != NULL) ? (et->size * copied[1].const_usize) : 0u;
        t.kind = (template_sym == ctx->core_simd_sym) ? SEMANTIC_TYPE_SIMD : SEMANTIC_TYPE_SIMD_MASK;
        t.is_complete = true;
        t.is_intrinsic = true;
        t.size = total_sz;
        t.align = total_sz;
        t.data.simd_info.element_type_id = copied[0].type_id;
        t.data.simd_info.lane_count = (uint32_t)copied[1].const_usize;
        t.debug_name = sema_arena_printf(
            ctx->result_arena, "%.*s$[%.*s, %llu]",
            (int)template_sym->name.length, template_sym->name.data,
            et != NULL ? (int)et->debug_name.length : 1,
            et != NULL ? (const char *)et->debug_name.data : "?",
            (unsigned long long)copied[1].const_usize
        );
    } else if (is_intrinsic_array) {
        const SemanticType *et = sema_get_type(ctx, copied[0].type_id);
        t.kind = SEMANTIC_TYPE_ARRAY;
        t.is_complete = true;
        t.is_intrinsic = true;
        t.data.array_info.element_type_id = copied[0].type_id;
        t.data.array_info.length = copied[1].const_usize;
        t.debug_name = sema_arena_printf(
            ctx->result_arena, "Array$[%.*s, %llu]",
            et != NULL ? (int)et->debug_name.length : 1,
            et != NULL ? (const char *)et->debug_name.data : "?",
            (unsigned long long)copied[1].const_usize
        );
    } else if (template_sym->ast_decl->kind == SYNTAX_KIND_STRUCT_DECL) {
        t.kind = SEMANTIC_TYPE_STRUCT;
        t.is_complete = ((const SyntaxStructDecl *)template_sym->ast_decl)->has_body;
        t.debug_name = sema_make_qualified_name(ctx->result_arena, template_sym->owner_ns, NULL, template_sym->name);
    } else if (template_sym->ast_decl->kind == SYNTAX_KIND_UNION_DECL) {
        t.kind = SEMANTIC_TYPE_UNION;
        t.is_complete = true;
        t.debug_name = sema_make_qualified_name(ctx->result_arena, template_sym->owner_ns, NULL, template_sym->name);
    } else if (template_sym->ast_decl->kind == SYNTAX_KIND_VARIANT_DECL) {
        t.kind = SEMANTIC_TYPE_VARIANT;
        t.is_complete = true;
        t.debug_name = sema_make_qualified_name(ctx->result_arena, template_sym->owner_ns, NULL, template_sym->name);
    }
    sema_type_vec_push(&ctx->types, t);

    uint32_t gidx = (uint32_t)ctx->gtype_insts.count;
    SemaGenericTypeInst gi;
    memset(&gi, 0, sizeof(gi));
    gi.template_sym = template_sym;
    gi.args = copied;
    gi.arg_count = arg_count;
    gi.concrete_tid = t.id;
    gi.layout_state = is_intrinsic_simd ? 2 : 0;
    sema_gtype_inst_vec_push(&ctx->gtype_insts, gi);
    (void)ae_hash_index_insert(&ctx->gtype_inst_index, ghash, &gkey, gidx, gtype_inst_eq, ctx, NULL);

    sema_register_type_origin(ctx, t.id, template_sym, gidx);

    if (is_intrinsic_simd) {
        return t.id;
    }

    /* 5. Defer layout if inside a reference/func-ref while an outer type layout is active,
          otherwise compute concrete layout immediately (pushing type_expand_stack inside). */
    if (ctx->ref_type_depth > 0 && ctx->layout_active_depth > 0) {
        SemaPendingGInstLayout item = {gidx, use_project_id, use_unit_index, use_source, use_span};
        sema_pending_ginst_vec_push(&ctx->pending_ginst_layouts, item);
        return t.id;
    }
    bool ok = sema_compute_generic_inst_layout(ctx, gidx, use_project_id, use_unit_index, use_source, use_span);
    return ok ? t.id : SEMANTIC_INVALID_ID;
}

SemaGenericGlobalInst *sema_instantiate_assoc_let(
    SemaContext *ctx,
    SemaAssocDecl *assoc_decl,
    const SemaGenericArg *owner_args,
    size_t owner_arg_count,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const Source *use_source,
    Span use_span
) {
    /* Cache lookup */
    SemaGGlobalKey glkey = {assoc_decl, owner_args, owner_arg_count};
    uint64_t glhash = hash_gglobal_key(&glkey);
    uint32_t found_gl = ae_hash_index_find(&ctx->gglobal_inst_index, glhash, &glkey, gglobal_inst_eq, ctx);
    if (found_gl != AE_HASH_INDEX_EMPTY) {
        SemaGenericGlobalInst *gi = &ctx->gglobal_insts.data[found_gl];
        if (gi->eval_state == 1) {
            /* Taking the symbol address of an already-registered static/const storage object
             * does not depend on its initializer value (allows self/mutual address references,
             * matching non-generic static objects; @thread_local is rejected by const_eval). */
            if (gi->is_storage_obj && gi->global_id != SEMANTIC_INVALID_ID) {
                return gi;
            }
            sema_emit_error(ctx, SEMANTIC_ERROR_STATIC_DEPENDENCY_CYCLE, use_project_id, use_unit_index, use_source, use_span);
            return NULL;
        }
        return (gi->eval_state == 2) ? gi : NULL;
    }

    SemaSymbol *owner = assoc_decl->owner_type_sym;
    SyntaxNodeSlice ogp = get_type_gparams(owner);
    StringView *pnames = (StringView *)ae_arena_alloc(ctx->scratch, ogp.count * sizeof(StringView), _Alignof(StringView));
    for (size_t i = 0; i < ogp.count; ++i) {
        pnames[i] = ((const SyntaxGenericParameter *)ogp.data[i])->name->value;
    }
    SemaGenericArg *copied = (SemaGenericArg *)ae_arena_alloc(ctx->scratch, owner_arg_count * sizeof(SemaGenericArg), _Alignof(SemaGenericArg));
    memcpy(copied, owner_args, owner_arg_count * sizeof(SemaGenericArg));
    SemaTypeSubst subst = {
        .param_names = pnames,
        .args = copied,
        .count = owner_arg_count,
        .expr_ns = assoc_decl->owner_ns,
        .expr_project_id = assoc_decl->project_id,
        .expr_source = assoc_decl->source,
    };

    const SyntaxLetDecl *ld = (const SyntaxLetDecl *)assoc_decl->ast_decl;
    SemanticTypeId btid = sema_resolve_type(
        ctx, assoc_decl->project_id, assoc_decl->unit_index, assoc_decl->owner_ns, assoc_decl->source,
        ld->type, false, &subst, NULL
    );
    if (!sema_tid_is_valid(btid) || ld->initializer == NULL) return NULL;

    size_t idx = ctx->gglobal_insts.count;
    SemaGenericGlobalInst gi;
    memset(&gi, 0, sizeof(gi));
    gi.assoc_decl = assoc_decl;
    gi.owner_args = copied;
    gi.owner_arg_count = owner_arg_count;
    gi.binding_type_id = btid;
    gi.global_id = SEMANTIC_INVALID_ID;
    gi.eval_state = 1;
    sema_gglobal_inst_vec_push(&ctx->gglobal_insts, gi);
    (void)ae_hash_index_insert(&ctx->gglobal_inst_index, glhash, &glkey, (uint32_t)idx, gglobal_inst_eq, ctx, NULL);

    /* Check storage annotations (@static/@const/@thread_local) paired with `= var expr` */
    const SyntaxNode *init = ld->initializer;
    const SyntaxNode *var_inner = NULL;
    Span var_span = {0, 0};
    bool is_var_storage = sema_expr_is_var(init, &var_inner, &var_span);
    bool has_st_ann = sema_anns_has_storage(&assoc_decl->anns);
    if (has_st_ann != is_var_storage) {
        Span err_span = is_var_storage ? var_span : assoc_decl->anns.storage_ann_span;
        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, assoc_decl->project_id, assoc_decl->unit_index, assoc_decl->source, err_span);
        ctx->gglobal_insts.data[idx].eval_state = 3;
        return NULL;
    }

    if (has_st_ann) {
        SemanticGlobalStorageKind sk = sema_anns_storage_kind(&assoc_decl->anns);
        const SemanticType *bt = sema_get_type(ctx, btid);
        SyntaxReferenceModifier prod = (sk == SEMANTIC_GLOBAL_STATIC_CONST)
                                           ? SYNTAX_REFERENCE_MODIFIER_READONLY
                                           : SYNTAX_REFERENCE_MODIFIER_READWRITE;
        if (bt == NULL || bt->kind != SEMANTIC_TYPE_REFERENCE) {
            sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, assoc_decl->project_id, assoc_decl->unit_index, assoc_decl->source, assoc_decl->span);
            ctx->gglobal_insts.data[idx].eval_state = 3;
            return NULL;
        }
        if (!sema_ref_can_narrow(prod, bt->data.ref_info.modifier)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_REFERENCE_PERMISSION_DENIED, assoc_decl->project_id, assoc_decl->unit_index, assoc_decl->source, assoc_decl->span);
            ctx->gglobal_insts.data[idx].eval_state = 3;
            return NULL;
        }
        if (!sema_type_is_complete(ctx, bt->data.ref_info.pointee_type_id)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, assoc_decl->project_id, assoc_decl->unit_index, assoc_decl->source, var_inner->span);
            ctx->gglobal_insts.data[idx].eval_state = 3;
            return NULL;
        }
        SemanticGlobal g;
        memset(&g, 0, sizeof(g));
        g.id = (SemanticGlobalId)ctx->globals.count;
        /* Monomorphized generic global owned by entry project for single static identity */
        g.project_id = ctx->entry_project_id;
        g.is_entry_project = true;
        g.debug_name = sema_make_qualified_name(ctx->result_arena, assoc_decl->owner_ns, owner, assoc_decl->name);
        g.type_id = btid;
        g.storage_type_id = bt->data.ref_info.pointee_type_id;
        g.storage_kind = sk;
        g.linkage = SEMANTIC_LINKAGE_INTERNAL;
        g.has_initializer = true;
        g.source = assoc_decl->source;
        g.span = assoc_decl->span;
        sema_global_vec_push(&ctx->globals, g);
        ctx->gglobal_insts.data[idx].is_storage_obj = true;
        ctx->gglobal_insts.data[idx].global_id = g.id;

        SemaEvalVal iv;
        if (!sema_eval_const_expr(
                ctx, assoc_decl->project_id, assoc_decl->unit_index, assoc_decl->owner_ns, assoc_decl->source,
                var_inner, true, &subst, NULL, &iv, NULL
            )) {
            ctx->gglobal_insts.data[idx].eval_state = 3;
            return NULL;
        }
        if (iv.type_id != bt->data.ref_info.pointee_type_id) {
            sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, assoc_decl->project_id, assoc_decl->unit_index, assoc_decl->source, var_inner->span);
            ctx->gglobal_insts.data[idx].eval_state = 3;
            return NULL;
        }
        if (sema_eval_is_direct_zeroed(var_inner)) {
            iv.kind = SEMA_EVAL_ZERO;
            iv.is_direct_zeroed = true;
        }
        ctx->globals.data[g.id].initializer = sema_eval_to_hir_const(ctx, &iv);
        ctx->gglobal_insts.data[idx].eval_state = 2;
        return &ctx->gglobal_insts.data[idx];
    }

    SemaEvalVal val;
    if (!sema_eval_const_expr(
            ctx, assoc_decl->project_id, assoc_decl->unit_index, assoc_decl->owner_ns, assoc_decl->source,
            init, true, &subst, NULL, &val, NULL
        )) {
        ctx->gglobal_insts.data[idx].eval_state = 3;
        return NULL;
    }
    if (!sema_type_assignable(ctx, val.type_id, btid, false)) {
        sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, assoc_decl->project_id, assoc_decl->unit_index, assoc_decl->source, init->span);
        ctx->gglobal_insts.data[idx].eval_state = 3;
        return NULL;
    }
    val = sema_eval_copy_value(ctx, val);
    val.type_id = btid;
    SemaEvalVal *box = (SemaEvalVal *)ae_arena_alloc(ctx->scratch, sizeof(SemaEvalVal), _Alignof(SemaEvalVal));
    *box = val;
    ctx->gglobal_insts.data[idx].const_val = box;
    ctx->gglobal_insts.data[idx].eval_state = 2;
    return &ctx->gglobal_insts.data[idx];
}

SemanticFunctionId sema_instantiate_func(
    SemaContext *ctx,
    uint32_t decl_project_id,
    uint32_t decl_unit_index,
    const SemaNamespace *decl_ns,
    const Source *decl_source,
    const SyntaxFuncDecl *decl,
    const SemaParsedAnnotations *anns,
    SemaSymbol *owner_type_sym,
    const SemaGenericArg *owner_args,
    size_t owner_arg_count,
    const SemaGenericArg *func_args,
    size_t func_arg_count,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const Source *use_source,
    Span use_span,
    const SemaFnCtx *caller_ctx
) {
    size_t total = owner_arg_count + func_arg_count;
    SemaGenericArg *combined = NULL;
    StringView *pnames = NULL;
    if (total > 0) {
        combined = (SemaGenericArg *)ae_arena_alloc(ctx->scratch, total * sizeof(SemaGenericArg), _Alignof(SemaGenericArg));
        pnames = (StringView *)ae_arena_alloc(ctx->scratch, total * sizeof(StringView), _Alignof(StringView));
        if (owner_arg_count > 0) {
            SyntaxNodeSlice ogp = get_type_gparams(owner_type_sym);
            for (size_t i = 0; i < owner_arg_count; ++i) {
                combined[i] = owner_args[i];
                pnames[i] = ((const SyntaxGenericParameter *)ogp.data[i])->name->value;
            }
        }
        for (size_t i = 0; i < func_arg_count; ++i) {
            combined[owner_arg_count + i] = func_args[i];
            pnames[owner_arg_count + i] = ((const SyntaxGenericParameter *)decl->generic_parameters.data[i])->name->value;
        }
    }

    SemaTypeSubst subst = {
        .param_names = pnames,
        .args = combined,
        .count = total,
        .expr_ns = decl_ns,
        .expr_project_id = decl_project_id,
        .expr_source = decl_source,
    };

    /* ALWAYS verify require clauses at EVERY use site (even when reusing an existing instance!) */
    if (decl->require_clauses.count > 0) {
        if (!sema_check_require_clauses(
                ctx, decl_project_id, decl_unit_index, decl_ns, decl_source,
                decl->require_clauses, &subst,
                use_project_id, use_unit_index, use_source, use_span,
                caller_ctx, false
            )) {
            return SEMANTIC_INVALID_ID;
        }
    }

    /* Check cache for existing concrete instance */
    SemaGFuncKey fkey = {decl, combined, total};
    uint64_t fhash = hash_gfunc_key(&fkey);
    uint32_t found_gf = ae_hash_index_find(&ctx->gfunc_inst_index, fhash, &fkey, gfunc_inst_eq, ctx);
    if (found_gf != AE_HASH_INDEX_EMPTY) {
        return ctx->gfunc_insts.data[found_gf].concrete_fid;
    }

    if (ctx->gfunc_insts.count >= SEMA_MAX_INSTANTIATIONS || ctx->inst_depth >= SEMA_MAX_INST_DEPTH) {
        sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_INSTANTIATION_LIMIT, use_project_id, use_unit_index, use_source, use_span);
        return SEMANTIC_INVALID_ID;
    }

    /* Resolve concrete signature */
    SemanticCallConv cc = SEMANTIC_CALL_CONV_DEFAULT;
    if (!sema_parse_call_conv(ctx, decl_project_id, decl_unit_index, decl_source, decl->calling_convention, &cc)) {
        return SEMANTIC_INVALID_ID;
    }
    size_t pcount = decl->parameters.count;
    SemanticTypeId *ptids = NULL;
    if (pcount > 0) {
        ptids = (SemanticTypeId *)ae_arena_alloc(ctx->scratch, pcount * sizeof(SemanticTypeId), _Alignof(SemanticTypeId));
        for (size_t i = 0; i < pcount; ++i) {
            const SyntaxCallParameter *cp = (const SyntaxCallParameter *)decl->parameters.data[i];
            ptids[i] = sema_resolve_type(ctx, decl_project_id, decl_unit_index, decl_ns, decl_source, cp->type, false, &subst, NULL);
            if (!sema_tid_is_valid(ptids[i])) return SEMANTIC_INVALID_ID;
        }
    }
    SemanticReturnKind rk = SEMANTIC_RETURN_NONE;
    SemanticTypeId rtid = SEMANTIC_INVALID_ID;
    if (decl->return_kind == SYNTAX_RETURN_NEVER) rk = SEMANTIC_RETURN_NEVER;
    else if (decl->return_kind == SYNTAX_RETURN_TYPE) {
        rk = SEMANTIC_RETURN_VALUE;
        rtid = sema_resolve_type(ctx, decl_project_id, decl_unit_index, decl_ns, decl_source, decl->return_type, false, &subst, NULL);
        if (!sema_tid_is_valid(rtid)) return SEMANTIC_INVALID_ID;
    }
    SemanticTypeId sig_tid = sema_intern_func(ctx, ptids, pcount, cc, rk, rtid);
    if (!sema_tid_is_valid(sig_tid)) return SEMANTIC_INVALID_ID;
    if (cc != SEMANTIC_CALL_CONV_DEFAULT) {
        if (!sema_check_c_abi_func_type(ctx, use_project_id, use_unit_index, use_source, use_span, sig_tid)) {
            return SEMANTIC_INVALID_ID;
        }
    }

    SemanticIntrinsicInfo intr;
    memset(&intr, 0, sizeof(intr));
    intr.target_type_id = SEMANTIC_INVALID_ID;
    intr.aux_type_id = SEMANTIC_INVALID_ID;
    intr.fallback_func_id = SEMANTIC_INVALID_ID;
    if (anns->is_intrinsic) {
        if (!sema_classify_core_intrinsic_func(ctx, decl_ns, owner_type_sym, decl->name->value, decl, &intr)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, decl_project_id, decl_unit_index, decl_source, decl->header.span);
            return SEMANTIC_INVALID_ID;
        }
        if (owner_type_sym != NULL &&
            (owner_type_sym == ctx->core_simd_sym || owner_type_sym == ctx->core_simd_mask_sym)) {
            SemanticTypeId owner_tid = sema_instantiate_generic_type(
                ctx, owner_type_sym, owner_args, owner_arg_count,
                use_project_id, use_unit_index, use_source, use_span
            );
            if (!sema_tid_is_valid(owner_tid)) return SEMANTIC_INVALID_ID;
            intr.target_type_id = owner_tid;
            if (owner_type_sym == ctx->core_simd_sym && owner_arg_count >= 1u && !owner_args[0].is_const) {
                int soft_slot = -1;
                if (intr.kind == SEMANTIC_INTRINSIC_SIMD_SQRT) soft_slot = 0;
                else if (intr.kind == SEMANTIC_INTRINSIC_SIMD_FMA) soft_slot = 1;
                else if (intr.kind == SEMANTIC_INTRINSIC_SIMD_FLOOR) soft_slot = 2;
                else if (intr.kind == SEMANTIC_INTRINSIC_SIMD_CEIL) soft_slot = 3;
                else if (intr.kind == SEMANTIC_INTRINSIC_SIMD_TRUNC) soft_slot = 4;
                else if (intr.kind == SEMANTIC_INTRINSIC_SIMD_ROUND_EVEN) soft_slot = 5;
                if (soft_slot >= 0) {
                    if (owner_args[0].type_id == ctx->core_types.type_f32) {
                        intr.fallback_func_id = ctx->core_f32_soft[soft_slot];
                    } else if (owner_args[0].type_id == ctx->core_types.type_f64) {
                        intr.fallback_func_id = ctx->core_f64_soft[soft_slot];
                    }
                }
            }
            if (func_arg_count == 1u) {
                if (func_args[0].is_const) {
                    intr.const_arg = func_args[0].const_usize;
                } else {
                    intr.aux_type_id = rtid;
                }
            } else if (intr.kind == SEMANTIC_INTRINSIC_SIMD_LOW_HALF ||
                       intr.kind == SEMANTIC_INTRINSIC_SIMD_HIGH_HALF ||
                       intr.kind == SEMANTIC_INTRINSIC_SIMD_MASK_LOW_HALF ||
                       intr.kind == SEMANTIC_INTRINSIC_SIMD_MASK_HIGH_HALF) {
                intr.aux_type_id = rtid;
            } else if (intr.kind == SEMANTIC_INTRINSIC_SIMD_FROM_HALVES ||
                       intr.kind == SEMANTIC_INTRINSIC_SIMD_MASK_FROM_HALVES) {
                intr.aux_type_id = (pcount >= 1u) ? ptids[0] : SEMANTIC_INVALID_ID;
            }
        } else if (func_arg_count == 1 && !func_args[0].is_const) {
            intr.target_type_id = func_args[0].type_id;
        }
        if (!sema_check_target_atomic_use(ctx, use_project_id, use_unit_index, use_source, use_span, &intr)) {
            return SEMANTIC_INVALID_ID;
        }
    }

    SemanticFunction fn;
    memset(&fn, 0, sizeof(fn));
    fn.id = (SemanticFunctionId)ctx->functions.count;
    /* All monomorphized generic functions are emitted with entry project ownership */
    fn.project_id = ctx->entry_project_id;
    fn.is_entry_project = true;
    fn.qualified_name = sema_make_qualified_name(ctx->result_arena, decl_ns, owner_type_sym, decl->name->value);
    fn.debug_name = fn.qualified_name;
    fn.signature_type_id = sig_tid;
    fn.call_conv = cc;
    fn.return_kind = rk;
    fn.linkage = anns->is_intrinsic ? SEMANTIC_LINKAGE_INTRINSIC : SEMANTIC_LINKAGE_INTERNAL;
    fn.intrinsic = intr;
    fn.is_cold = anns->is_cold;
    fn.is_noinline = anns->is_noinline;
    fn.parameter_count = (uint32_t)pcount;
    fn.source = decl_source;
    fn.span = decl->name->header.span;
    sema_func_vec_push(&ctx->functions, fn);

    SemaGenericFuncInst inst;
    memset(&inst, 0, sizeof(inst));
    inst.ast_decl = decl;
    inst.decl_project_id = decl_project_id;
    inst.decl_unit_index = decl_unit_index;
    inst.decl_ns = decl_ns;
    inst.decl_source = decl_source;
    inst.anns = anns;
    inst.owner_type_sym = owner_type_sym;
    inst.args = combined;
    inst.owner_arg_count = owner_arg_count;
    inst.total_arg_count = total;
    inst.concrete_fid = fn.id;
    inst.inst_depth = ctx->inst_depth + 1u;
    inst.body_checked = (decl->body == NULL);
    uint32_t gf_idx = (uint32_t)ctx->gfunc_insts.count;
    sema_gfunc_inst_vec_push(&ctx->gfunc_insts, inst);
    (void)ae_hash_index_insert(&ctx->gfunc_inst_index, fhash, &fkey, gf_idx, gfunc_inst_eq, ctx, NULL);

    return fn.id;
}

void sema_drain_generic_func_worklist(SemaContext *ctx) {
    for (size_t i = 0; i < ctx->gfunc_insts.count; ++i) {
        if (ctx->gfunc_insts.data[i].body_checked) continue;
        ctx->gfunc_insts.data[i].body_checked = true;

        /* Copy value because checking the body may push new entries and reallocate gfunc_insts.data! */
        SemaGenericFuncInst inst = ctx->gfunc_insts.data[i];
        if (inst.ast_decl->body == NULL) continue;
        /* Skip re-checking generic templates that already failed Stage 4 definition check */
        if (is_failed_generic_decl(ctx, inst.ast_decl)) continue;

        StringView *pnames = NULL;
        if (inst.total_arg_count > 0) {
            pnames = (StringView *)ae_arena_alloc(
                ctx->scratch, inst.total_arg_count * sizeof(StringView), _Alignof(StringView)
            );
            if (inst.owner_arg_count > 0) {
                SyntaxNodeSlice ogp = get_type_gparams(inst.owner_type_sym);
                for (size_t k = 0; k < inst.owner_arg_count; ++k) {
                    pnames[k] = ((const SyntaxGenericParameter *)ogp.data[k])->name->value;
                }
            }
            size_t fcnt = inst.total_arg_count - inst.owner_arg_count;
            for (size_t k = 0; k < fcnt; ++k) {
                pnames[inst.owner_arg_count + k] =
                    ((const SyntaxGenericParameter *)inst.ast_decl->generic_parameters.data[k])->name->value;
            }
        }
        SemaTypeSubst subst = {
            .param_names = pnames,
            .args = inst.args,
            .count = inst.total_arg_count,
            .expr_ns = inst.decl_ns,
            .expr_project_id = inst.decl_project_id,
            .expr_source = inst.decl_source,
        };

        SemaCapReq *caps = NULL;
        size_t cap_count = 0;
        if (inst.ast_decl->require_clauses.count > 0) {
            caps = (SemaCapReq *)ae_arena_calloc(
                ctx->scratch, inst.ast_decl->require_clauses.count, sizeof(SemaCapReq)
            );
            for (size_t k = 0; k < inst.ast_decl->require_clauses.count; ++k) {
                const SyntaxNode *cl = inst.ast_decl->require_clauses.data[k];
                if (cl->kind != SYNTAX_KIND_CAPABILITY_REQUIRE) continue;
                const SyntaxCapabilityRequire *cr = (const SyntaxCapabilityRequire *)cl;
                SemanticTypeId tparam_tid = SEMANTIC_INVALID_ID;
                for (size_t s = 0; s < subst.count; ++s) {
                    if (ae_string_view_equal(subst.param_names[s], cr->type_name->value) && !subst.args[s].is_const) {
                        tparam_tid = subst.args[s].type_id;
                        break;
                    }
                }
                if (!sema_tid_is_valid(tparam_tid)) continue;
                SemanticTypeId sig_tid = resolve_cap_req_sig(
                    ctx, inst.decl_project_id, inst.decl_unit_index, inst.decl_ns, inst.decl_source, cr, &subst
                );
                if (!sema_tid_is_valid(sig_tid)) continue;
                caps[cap_count].type_param_name = cr->type_name->value;
                caps[cap_count].type_param_tid = tparam_tid;
                caps[cap_count].func_name = cr->function_name->value;
                caps[cap_count].sig_tid = sig_tid;
                caps[cap_count].ast = cr;
                cap_count += 1;
            }
        }

        uint32_t saved_depth = ctx->inst_depth;
        ctx->inst_depth = inst.inst_depth;
        sema_check_func_body(
            ctx, inst.decl_project_id, inst.decl_unit_index, inst.decl_ns, inst.decl_source,
            inst.ast_decl, inst.owner_type_sym, inst.concrete_fid, &subst, caps, cap_count, false
        );
        ctx->inst_depth = saved_depth;
    }
}

static bool build_symbolic_subst_for_gparams(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxNode *owner_decl_a,
    SyntaxNodeSlice gparams_a,
    const SyntaxNode *owner_decl_b,
    SyntaxNodeSlice gparams_b,
    SemaTypeSubst *out_subst
) {
    size_t total = gparams_a.count + gparams_b.count;
    StringView *pnames = (StringView *)ae_arena_alloc(ctx->scratch, total * sizeof(StringView), _Alignof(StringView));
    SemaGenericArg *args = (SemaGenericArg *)ae_arena_calloc(ctx->scratch, total, sizeof(SemaGenericArg));
    bool ok = true;

    for (size_t pass = 0; pass < 2; ++pass) {
        SyntaxNodeSlice gp_list = (pass == 0) ? gparams_a : gparams_b;
        const SyntaxNode *odecl = (pass == 0) ? owner_decl_a : owner_decl_b;
        size_t base = (pass == 0) ? 0 : gparams_a.count;
        for (size_t i = 0; i < gp_list.count; ++i) {
            const SyntaxGenericParameter *gp = (const SyntaxGenericParameter *)gp_list.data[i];
            pnames[base + i] = gp->name->value;
            if (gp->type != NULL) {
                /* Const generic param type MUST be usize */
                SemanticTypeId ctid = sema_resolve_type(ctx, project_id, unit_index, ns, source, gp->type, false, NULL, NULL);
                if (ctid != ctx->core_types.type_usize) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_GENERIC_PARAM, project_id, unit_index, source, gp->type->span);
                    ok = false;
                }
                args[base + i].is_const = true;
                args[base + i].is_dependent = true;
                args[base + i].const_expr = &gp->header;
            } else {
                args[base + i].is_const = false;
                args[base + i].type_id = sema_intern_sym_param(ctx, gp->name->value, (uint32_t)i, odecl);
            }
        }
    }

    out_subst->param_names = pnames;
    out_subst->args = args;
    out_subst->count = total;
    out_subst->expr_ns = ns;
    out_subst->expr_project_id = project_id;
    out_subst->expr_source = source;
    return ok;
}

static void check_static_require_expr_public_exposure(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxNode *expr,
    const SemaTypeSubst *subst
) {
    if (expr == NULL) return;
    switch (expr->kind) {
    case SYNTAX_KIND_PARENTHESIZED_EXPR:
        check_static_require_expr_public_exposure(
            ctx, project_id, unit_index, ns, source,
            ((const SyntaxParenthesizedExpr *)expr)->expression, subst
        );
        break;
    case SYNTAX_KIND_UNARY_EXPR:
        check_static_require_expr_public_exposure(
            ctx, project_id, unit_index, ns, source,
            ((const SyntaxUnaryExpr *)expr)->operand, subst
        );
        break;
    case SYNTAX_KIND_BINARY_EXPR: {
        const SyntaxBinaryExpr *be = (const SyntaxBinaryExpr *)expr;
        check_static_require_expr_public_exposure(ctx, project_id, unit_index, ns, source, be->left, subst);
        check_static_require_expr_public_exposure(ctx, project_id, unit_index, ns, source, be->right, subst);
        break;
    }
    case SYNTAX_KIND_DOT_EXPR:
        check_static_require_expr_public_exposure(
            ctx, project_id, unit_index, ns, source,
            ((const SyntaxDotExpr *)expr)->expression, subst
        );
        break;
    case SYNTAX_KIND_INDEX_EXPR: {
        const SyntaxIndexExpr *ie = (const SyntaxIndexExpr *)expr;
        check_static_require_expr_public_exposure(ctx, project_id, unit_index, ns, source, ie->expression, subst);
        check_static_require_expr_public_exposure(ctx, project_id, unit_index, ns, source, ie->index, subst);
        break;
    }
    case SYNTAX_KIND_IS_EXPR:
    case SYNTAX_KIND_AS_EXPR: {
        bool is_is = (expr->kind == SYNTAX_KIND_IS_EXPR);
        const SyntaxNode *lhs = is_is ? ((const SyntaxIsExpr *)expr)->expression : ((const SyntaxAsExpr *)expr)->expression;
        check_static_require_expr_public_exposure(ctx, project_id, unit_index, ns, source, lhs, subst);
        break;
    }
    case SYNTAX_KIND_COMPOSITE_LITERAL_EXPR: {
        const SyntaxCompositeLiteralExpr *cl = (const SyntaxCompositeLiteralExpr *)expr;
        size_t saved_e = ctx->error_count;
        size_t saved_d = ctx->diagnostics.count;
        SemanticTypeId tid = sema_resolve_type(ctx, project_id, unit_index, ns, source, cl->type, true, subst, NULL);
        if (!sema_tid_is_valid(tid) && cl->type->kind == SYNTAX_KIND_NAMED) {
            const SyntaxNamed *tn = (const SyntaxNamed *)cl->type;
            if (tn->segments.count >= 2) {
                ctx->error_count = saved_e;
                ctx->diagnostics.count = saved_d;
                SyntaxNamed pref = *tn;
                pref.segments.count = tn->segments.count - 1;
                tid = sema_resolve_type(ctx, project_id, unit_index, ns, source, &pref.header, true, subst, NULL);
            }
        }
        if (sema_tid_is_valid(tid)) {
            (void)sema_check_public_type_exposure(ctx, project_id, unit_index, source, cl->type->span, tid);
        }
        for (size_t i = 0; i < cl->elements.count; ++i) {
            const SyntaxNode *el = cl->elements.data[i];
            if (el->kind == SYNTAX_KIND_NAMED_ELEMENT) el = ((const SyntaxNamedElement *)el)->value;
            check_static_require_expr_public_exposure(ctx, project_id, unit_index, ns, source, el, subst);
        }
        break;
    }
    case SYNTAX_KIND_BUILTIN_EXPR: {
        const SyntaxBuiltinExpr *be = (const SyntaxBuiltinExpr *)expr;
        StringView bn = be->name->value;
        if (sv_eq_lit_g(bn, "is_type")) {
            for (size_t i = 0; i < be->arguments.count; ++i) {
                SemanticTypeId tid = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[i], true, subst, NULL);
                if (sema_tid_is_valid(tid)) {
                    (void)sema_check_public_type_exposure(ctx, project_id, unit_index, source, be->arguments.data[i]->span, tid);
                }
            }
        } else if (sv_eq_lit_g(bn, "sizeof") || sv_eq_lit_g(bn, "alignof") || sv_eq_lit_g(bn, "offsetof") ||
                   sv_eq_lit_g(bn, "is_scalar") || sv_eq_lit_g(bn, "is_ref") ||
                   sv_eq_lit_g(bn, "zeroed") || sv_eq_lit_g(bn, "null")) {
            if (be->arguments.count >= 1) {
                SemanticTypeId tid = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[0], true, subst, NULL);
                if (sema_tid_is_valid(tid)) {
                    (void)sema_check_public_type_exposure(ctx, project_id, unit_index, source, be->arguments.data[0]->span, tid);
                }
            }
        } else if (sv_eq_lit_g(bn, "itoi") || sv_eq_lit_g(bn, "ftof") || sv_eq_lit_g(bn, "itof") ||
                   sv_eq_lit_g(bn, "ftoi") || sv_eq_lit_g(bn, "itoe") || sv_eq_lit_g(bn, "bitcast") ||
                   sv_eq_lit_g(bn, "filled")) {
            if (be->arguments.count >= 1) {
                SemanticTypeId tid = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[0], true, subst, NULL);
                if (sema_tid_is_valid(tid)) {
                    (void)sema_check_public_type_exposure(ctx, project_id, unit_index, source, be->arguments.data[0]->span, tid);
                }
            }
            if (be->arguments.count >= 2) {
                check_static_require_expr_public_exposure(ctx, project_id, unit_index, ns, source, be->arguments.data[1], subst);
            }
        } else {
            for (size_t i = 0; i < be->arguments.count; ++i) {
                check_static_require_expr_public_exposure(ctx, project_id, unit_index, ns, source, be->arguments.data[i], subst);
            }
        }
        break;
    }
    case SYNTAX_KIND_NAMED: {
        const SyntaxNamed *named = (const SyntaxNamed *)expr;
        if (named->segments.count >= 2) {
            SyntaxNamed pref = *named;
            pref.segments.count = named->segments.count - 1;
            size_t saved_e = ctx->error_count;
            size_t saved_d = ctx->diagnostics.count;
            SemanticTypeId otid = sema_resolve_type(ctx, project_id, unit_index, ns, source, &pref.header, true, subst, NULL);
            if (sema_tid_is_valid(otid)) {
                (void)sema_check_public_type_exposure(ctx, project_id, unit_index, source, pref.header.span, otid);
            } else {
                ctx->error_count = saved_e;
                ctx->diagnostics.count = saved_d;
            }
        }
        break;
    }
    default:
        break;
    }
}

static void def_check_generic_type(SemaContext *ctx, SemaSymbol *sym) {
    SyntaxNodeSlice gp = get_type_gparams(sym);
    SemaTypeSubst subst;
    if (!build_symbolic_subst_for_gparams(
            ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
            sym->ast_decl, gp, NULL, (SyntaxNodeSlice){NULL, 0}, &subst
        )) {
        sym->poisoned = true;
        return;
    }

    /* Check @align (cannot depend on generic params) */
    if (sym->anns.has_align) {
        uint64_t val = 0;
        if (!sema_eval_usize_const(
                ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
                sym->anns.align_expr, NULL, NULL, &val, NULL
            )) {
            sym->poisoned = true;
        } else if (val == 0 || (val & (val - 1u)) != 0 || val > (UINT64_C(1) << 29) || val > ctx->target.max_align) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ALIGN_VALUE, sym->project_id, sym->unit_index, sym->source, sym->anns.align_span);
        } else {
            sym->anns.explicit_align = val;
        }
    }

    /* Check non-dependent static require clauses + public exposure */
    SyntaxNodeSlice reqs = get_type_requires(sym);
    if (reqs.count > 0) {
        (void)sema_check_require_clauses(
            ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
            reqs, &subst, sym->project_id, sym->unit_index, sym->source, sym->span, NULL, true
        );
        if (sym->visibility == SEMA_VIS_PUBLIC) {
            for (size_t i = 0; i < reqs.count; ++i) {
                if (reqs.data[i]->kind == SYNTAX_KIND_STATIC_REQUIRE) {
                    check_static_require_expr_public_exposure(
                        ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
                        ((const SyntaxStaticRequire *)reqs.data[i])->condition, &subst
                    );
                }
            }
        }
    }

    /* Check fields / cases in symbolic mode + duplicate member names + public exposure */
    if (sym->ast_decl->kind == SYNTAX_KIND_STRUCT_DECL || sym->ast_decl->kind == SYNTAX_KIND_UNION_DECL) {
        SyntaxNodeSlice fields = (sym->ast_decl->kind == SYNTAX_KIND_STRUCT_DECL)
                                     ? ((const SyntaxStructDecl *)sym->ast_decl)->fields
                                     : ((const SyntaxUnionDecl *)sym->ast_decl)->fields;
        for (size_t i = 0; i < fields.count; ++i) {
            const SyntaxField *f = (const SyntaxField *)fields.data[i];
            for (size_t j = 0; j < i; ++j) {
                const SyntaxField *prev = (const SyntaxField *)fields.data[j];
                if (ae_string_view_equal(f->name->value, prev->name->value)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_MEMBER_NAME, sym->project_id, sym->unit_index, sym->source, f->name->header.span);
                    break;
                }
            }
            SemaParsedAnnotations fanns;
            (void)sema_parse_annotations(
                ctx, sym->project_id, sym->unit_index, sym->source,
                f->annotations, 3, false, false, sym->visibility, &fanns
            );
            if (fanns.visibility == SEMA_VIS_PUBLIC && sym->visibility == SEMA_VIS_INTERNAL) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VISIBILITY, sym->project_id, sym->unit_index, sym->source, f->name->header.span);
            }
            SemanticTypeId ftid = sema_resolve_type(
                ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
                f->type, false, &subst, NULL
            );
            if (sema_tid_is_valid(ftid) && sym->visibility == SEMA_VIS_PUBLIC && fanns.visibility == SEMA_VIS_PUBLIC) {
                (void)sema_check_public_type_exposure(ctx, sym->project_id, sym->unit_index, sym->source, f->type->span, ftid);
            }
        }
    } else if (sym->ast_decl->kind == SYNTAX_KIND_VARIANT_DECL) {
        const SyntaxVariantDecl *vd = (const SyntaxVariantDecl *)sym->ast_decl;
        SemanticTypeId tag_tid = sema_resolve_type(
            ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source, vd->tag_type, false, NULL, NULL
        );
        const SemanticType *tag_t = sema_get_type(ctx, tag_tid);
        if (tag_t == NULL || (tag_t->kind != SEMANTIC_TYPE_U8 && tag_t->kind != SEMANTIC_TYPE_U16 &&
                              tag_t->kind != SEMANTIC_TYPE_U32 && tag_t->kind != SEMANTIC_TYPE_U64)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VARIANT_TAG_TYPE, sym->project_id, sym->unit_index, sym->source, vd->tag_type->span);
        } else if (vd->cases.count > 0 && (uint64_t)(vd->cases.count - 1u) > sema_type_int_mask(ctx, tag_tid)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_VARIANT_TAG_OVERFLOW, sym->project_id, sym->unit_index, sym->source, vd->header.span);
        }
        for (size_t i = 0; i < vd->cases.count; ++i) {
            const SyntaxVariantCase *c = (const SyntaxVariantCase *)vd->cases.data[i];
            if (c->annotations.count > 0) {
                SemaParsedAnnotations dummy;
                (void)sema_parse_annotations(
                    ctx, sym->project_id, sym->unit_index, sym->source,
                    c->annotations, 4, false, false, sym->visibility, &dummy
                );
            }
            for (size_t j = 0; j < i; ++j) {
                const SyntaxVariantCase *prev = (const SyntaxVariantCase *)vd->cases.data[j];
                if (ae_string_view_equal(c->name->value, prev->name->value)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_MEMBER_NAME, sym->project_id, sym->unit_index, sym->source, c->name->header.span);
                    break;
                }
            }
            if (c->payload_type != NULL) {
                SemanticTypeId ptid = sema_resolve_type(
                    ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
                    c->payload_type, false, &subst, NULL
                );
                if (sema_tid_is_valid(ptid) && sym->visibility == SEMA_VIS_PUBLIC) {
                    (void)sema_check_public_type_exposure(ctx, sym->project_id, sym->unit_index, sym->source, c->payload_type->span, ptid);
                }
            }
        }
    }
}

static void def_check_generic_func_impl(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxFuncDecl *fd,
    const SemaParsedAnnotations *anns,
    SemaSymbol *owner_type_sym
) {
    SyntaxNodeSlice ogp = owner_type_sym != NULL ? get_type_gparams(owner_type_sym) : (SyntaxNodeSlice){NULL, 0};
    SemaTypeSubst subst;
    if (!build_symbolic_subst_for_gparams(
            ctx, project_id, unit_index, ns, source,
            owner_type_sym != NULL ? owner_type_sym->ast_decl : NULL, ogp,
            &fd->header, fd->generic_parameters, &subst
        )) {
        return;
    }

    SemanticCallConv cc = SEMANTIC_CALL_CONV_DEFAULT;
    if (!sema_parse_call_conv(ctx, project_id, unit_index, source, fd->calling_convention, &cc)) {
        return;
    }

    /* Validate signature types, public exposure & concrete parts of C ABI */
    bool is_pub = (anns->visibility == SEMA_VIS_PUBLIC);
    size_t pcount = fd->parameters.count;
    SemanticTypeId *ptids = NULL;
    bool sig_ok = true;
    if (pcount > 0) {
        ptids = (SemanticTypeId *)ae_arena_alloc(ctx->scratch, pcount * sizeof(SemanticTypeId), _Alignof(SemanticTypeId));
    }
    for (size_t i = 0; i < pcount; ++i) {
        const SyntaxCallParameter *cp = (const SyntaxCallParameter *)fd->parameters.data[i];
        SemanticTypeId ptid = sema_resolve_type(ctx, project_id, unit_index, ns, source, cp->type, false, &subst, NULL);
        ptids[i] = ptid;
        if (!sema_tid_is_valid(ptid)) sig_ok = false;
        if (sema_tid_is_valid(ptid) && is_pub) {
            (void)sema_check_public_type_exposure(ctx, project_id, unit_index, source, cp->type->span, ptid);
        }
    }
    SemanticReturnKind rk = SEMANTIC_RETURN_NONE;
    SemanticTypeId rtid = SEMANTIC_INVALID_ID;
    if (fd->return_kind == SYNTAX_RETURN_NEVER) {
        rk = SEMANTIC_RETURN_NEVER;
    } else if (fd->return_kind == SYNTAX_RETURN_TYPE) {
        rk = SEMANTIC_RETURN_VALUE;
        rtid = sema_resolve_type(ctx, project_id, unit_index, ns, source, fd->return_type, false, &subst, NULL);
        if (!sema_tid_is_valid(rtid)) sig_ok = false;
        if (sema_tid_is_valid(rtid) && is_pub) {
            (void)sema_check_public_type_exposure(ctx, project_id, unit_index, source, fd->return_type->span, rtid);
        }
    }
    if (sig_ok && cc != SEMANTIC_CALL_CONV_DEFAULT) {
        SemanticTypeId sig_tid = sema_intern_func(ctx, ptids, pcount, cc, rk, rtid);
        if (sema_tid_is_valid(sig_tid)) {
            (void)sema_check_c_abi_func_type(ctx, project_id, unit_index, source, fd->header.span, sig_tid);
        }
    }

    /* Validate require clauses (non-dependent static requires, duplicate capability check, public exposure) */
    SemaCapReq *caps = NULL;
    size_t cap_count = 0;
    if (fd->require_clauses.count > 0) {
        caps = (SemaCapReq *)ae_arena_calloc(ctx->scratch, fd->require_clauses.count, sizeof(SemaCapReq));
        for (size_t i = 0; i < fd->require_clauses.count; ++i) {
            const SyntaxNode *cl = fd->require_clauses.data[i];
            if (cl->kind == SYNTAX_KIND_STATIC_REQUIRE) {
                const SyntaxStaticRequire *sr = (const SyntaxStaticRequire *)cl;
                SemaEvalVal v;
                bool dep = false;
                if (sema_eval_const_expr(ctx, project_id, unit_index, ns, source, sr->condition, false, &subst, NULL, &v, &dep)) {
                    if (dep) {
                        if (sema_tid_is_valid(v.type_id) && v.type_id != ctx->core_types.type_bool) {
                            sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, project_id, unit_index, source, sr->condition->span);
                        }
                    } else {
                        if (v.type_id != ctx->core_types.type_bool) {
                            sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, project_id, unit_index, source, sr->condition->span);
                        } else if (!v.data.bool_val) {
                            sema_emit_error(ctx, SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, project_id, unit_index, source, sr->condition->span);
                        }
                    }
                }
                if (is_pub) {
                    check_static_require_expr_public_exposure(ctx, project_id, unit_index, ns, source, sr->condition, &subst);
                }
            } else if (cl->kind == SYNTAX_KIND_CAPABILITY_REQUIRE) {
                const SyntaxCapabilityRequire *cr = (const SyntaxCapabilityRequire *)cl;
                SemanticTypeId tparam_tid = SEMANTIC_INVALID_ID;
                for (size_t s = 0; s < subst.count; ++s) {
                    if (ae_string_view_equal(subst.param_names[s], cr->type_name->value) && !subst.args[s].is_const) {
                        tparam_tid = subst.args[s].type_id;
                        break;
                    }
                }
                if (!sema_tid_is_valid(tparam_tid)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_REQUIRE_CLAUSE, project_id, unit_index, source, cr->type_name->header.span);
                    continue;
                }
                /* Check duplicate capability name on same type parameter */
                bool dup = false;
                for (size_t k = 0; k < cap_count; ++k) {
                    if (caps[k].type_param_tid == tparam_tid &&
                        ae_string_view_equal(caps[k].func_name, cr->function_name->value)) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_REQUIRE_CLAUSE, project_id, unit_index, source, cr->function_name->header.span);
                        dup = true;
                        break;
                    }
                }
                if (dup) continue;
                SemanticTypeId sig_tid = resolve_cap_req_sig(ctx, project_id, unit_index, ns, source, cr, &subst);
                if (!sema_tid_is_valid(sig_tid)) continue;
                if (is_pub) {
                    (void)sema_check_public_type_exposure(ctx, project_id, unit_index, source, cr->header.span, sig_tid);
                }
                caps[cap_count].type_param_name = cr->type_name->value;
                caps[cap_count].type_param_tid = tparam_tid;
                caps[cap_count].func_name = cr->function_name->value;
                caps[cap_count].sig_tid = sig_tid;
                caps[cap_count].ast = cr;
                cap_count += 1;
            }
        }
    }

    if (fd->body == NULL) {
        sema_check_bodyless_func_params(ctx, project_id, unit_index, ns, source, fd, &subst);
        if (!anns->is_intrinsic) {
            sema_emit_error(ctx, SEMANTIC_ERROR_BODYLESS_DECLARATION_FORBIDDEN, project_id, unit_index, source, fd->name->header.span);
        }
        return;
    }

    /* Run full symbolic definition-time body check! */
    sema_check_func_body(
        ctx, project_id, unit_index, ns, source,
        fd, owner_type_sym, SEMANTIC_INVALID_ID, &subst, caps, cap_count, true
    );
}

static void def_check_generic_func(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxFuncDecl *fd,
    const SemaParsedAnnotations *anns,
    SemaSymbol *owner_type_sym
) {
    size_t errs_before = ctx->error_count;
    def_check_generic_func_impl(ctx, project_id, unit_index, ns, source, fd, anns, owner_type_sym);
    if (ctx->error_count > errs_before) {
        mark_failed_generic_decl(ctx, fd);
    }
}

static void stage4_walk_ns(SemaContext *ctx, const SemaNamespace *ns) {
    for (size_t i = 0; i < ns->symbols.count; ++i) {
        SemaSymbol *sym = ns->symbols.data[i];
        if (sym->poisoned) continue;
        if (sym->kind == SEMA_SYM_TYPE) {
            if (sym->is_generic) {
                def_check_generic_type(ctx, sym);
            }
            for (size_t a = 0; a < sym->assoc_decls.count; ++a) {
                SemaAssocDecl *ad = sym->assoc_decls.data[a];
                if (ad->poisoned || !ad->is_generic) continue;
                if (ad->is_func) {
                    def_check_generic_func(
                        ctx, ad->project_id, ad->unit_index, ns, ad->source,
                        (const SyntaxFuncDecl *)ad->ast_decl, &ad->anns, sym
                    );
                } else {
                    /* Generic associated let: validate type, public exposure & initializer in symbolic mode */
                    const SyntaxLetDecl *ld = (const SyntaxLetDecl *)ad->ast_decl;
                    SemaTypeSubst subst;
                    if (build_symbolic_subst_for_gparams(
                            ctx, ad->project_id, ad->unit_index, ns, ad->source,
                            sym->ast_decl, get_type_gparams(sym), NULL, (SyntaxNodeSlice){NULL, 0}, &subst
                        )) {
                        SemanticTypeId btid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, ld->type, false, &subst, NULL);
                        if (sema_tid_is_valid(btid) && ad->visibility == SEMA_VIS_PUBLIC) {
                            (void)sema_check_public_type_exposure(ctx, ad->project_id, ad->unit_index, ad->source, ld->type->span, btid);
                        }
                        bool has_st_ann = sema_anns_has_storage(&ad->anns);
                        if (ld->initializer == NULL) {
                            sema_emit_error(
                                ctx,
                                has_st_ann ? SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE : SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER,
                                ad->project_id, ad->unit_index, ad->source, ad->span
                            );
                        } else if (sema_tid_is_valid(btid)) {
                            const SyntaxNode *init = ld->initializer;
                            const SyntaxNode *var_inner = NULL;
                            Span var_span = {0, 0};
                            bool is_var_storage = sema_expr_is_var(init, &var_inner, &var_span);
                            if (has_st_ann != is_var_storage) {
                                Span err_span = is_var_storage ? var_span : ad->anns.storage_ann_span;
                                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, ad->project_id, ad->unit_index, ad->source, err_span);
                            } else if (has_st_ann) {
                                SyntaxReferenceModifier bmod = SYNTAX_REFERENCE_MODIFIER_READWRITE;
                                SemanticTypeId ptid = SEMANTIC_INVALID_ID;
                                bool is_ref = false;
                                if (sema_tid_is_symbolic(btid)) {
                                    const SemaSymType *st = sema_get_sym_type(ctx, btid);
                                    if (st != NULL && st->kind == SEMA_SYMTYPE_REFERENCE) {
                                        is_ref = true;
                                        bmod = st->data.ref_info.modifier;
                                        ptid = st->data.ref_info.pointee_tid;
                                    }
                                } else {
                                    const SemanticType *bt = sema_get_type(ctx, btid);
                                    if (bt != NULL && bt->kind == SEMANTIC_TYPE_REFERENCE) {
                                        is_ref = true;
                                        bmod = bt->data.ref_info.modifier;
                                        ptid = bt->data.ref_info.pointee_type_id;
                                    }
                                }
                                SyntaxReferenceModifier prod = ad->anns.is_const
                                                                   ? SYNTAX_REFERENCE_MODIFIER_READONLY
                                                                   : SYNTAX_REFERENCE_MODIFIER_READWRITE;
                                if (!is_ref) {
                                    sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, ad->project_id, ad->unit_index, ad->source, ad->span);
                                } else if (!sema_ref_can_narrow(prod, bmod)) {
                                    sema_emit_error(ctx, SEMANTIC_ERROR_REFERENCE_PERMISSION_DENIED, ad->project_id, ad->unit_index, ad->source, ad->span);
                                } else if (!sema_type_is_complete(ctx, ptid)) {
                                    sema_emit_error(ctx, SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, ad->project_id, ad->unit_index, ad->source, var_inner->span);
                                } else {
                                    SemaEvalVal iv;
                                    bool dep = false;
                                    if (sema_eval_const_expr(ctx, ad->project_id, ad->unit_index, ns, ad->source, var_inner, true, &subst, NULL, &iv, &dep)) {
                                        if (!dep && !sema_types_equal(ctx, iv.type_id, ptid, true)) {
                                            sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, ad->project_id, ad->unit_index, ad->source, init->span);
                                        }
                                    }
                                }
                            } else {
                                SemaEvalVal val;
                                bool dep = false;
                                if (sema_eval_const_expr(ctx, ad->project_id, ad->unit_index, ns, ad->source, init, true, &subst, NULL, &val, &dep)) {
                                    if (!dep && !sema_type_assignable(ctx, val.type_id, btid, true)) {
                                        sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, ad->project_id, ad->unit_index, ad->source, init->span);
                                    }
                                }
                            }
                        }
                    }
                }
            }
        } else if (sym->kind == SEMA_SYM_FUNC && sym->is_generic) {
            def_check_generic_func(
                ctx, sym->project_id, sym->unit_index, ns, sym->source,
                (const SyntaxFuncDecl *)sym->ast_decl, &sym->anns, NULL
            );
        }
    }
    for (size_t i = 0; i < ns->children.count; ++i) {
        stage4_walk_ns(ctx, ns->children.data[i]);
    }
}

void sema_stage4_generic_def_checks(SemaContext *ctx) {
    ctx->current_stage = 4;
    for (uint32_t p = 0; p < ctx->project_count; ++p) {
        stage4_walk_ns(ctx, ctx->projects[p].root_ns);
    }
}
