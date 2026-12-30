#include "sema_internal.h"

#include <string.h>

static bool sv_eq_lit(StringView sv, const char *lit) {
    return ae_string_view_equal(sv, ae_string_view_from_cstr(lit));
}

static SemanticExpr *alloc_expr(
    SemaContext *ctx,
    const SemaFnCtx *fn_ctx,
    SemanticExprKind kind,
    SemanticTypeId tid,
    Span span
) {
    if (fn_ctx->is_def_check) return NULL;
    SemanticExpr *e = (SemanticExpr *)ae_arena_calloc(ctx->result_arena, 1, sizeof(SemanticExpr));
    e->kind = kind;
    e->type_id = tid;
    e->span = span;
    return e;
}

static bool unpack_ref(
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

static bool unpack_array(
    const SemaContext *ctx,
    SemanticTypeId tid,
    SemanticTypeId *out_elem,
    bool *out_has_len,
    uint64_t *out_len
) {
    if (sema_tid_is_symbolic(tid)) {
        const SemaSymType *st = sema_get_sym_type(ctx, tid);
        if (st != NULL && st->kind == SEMA_SYMTYPE_ARRAY) {
            *out_elem = st->data.array_info.elem_tid;
            *out_has_len = st->data.array_info.has_concrete_len;
            *out_len = st->data.array_info.concrete_len;
            return true;
        }
        return false;
    }
    const SemanticType *t = sema_get_type(ctx, tid);
    if (t != NULL && t->kind == SEMANTIC_TYPE_ARRAY) {
        *out_elem = t->data.array_info.element_type_id;
        *out_has_len = true;
        *out_len = t->data.array_info.length;
        return true;
    }
    return false;
}

static bool unpack_func(
    const SemaContext *ctx,
    SemanticTypeId tid,
    const SemanticTypeId **out_params,
    size_t *out_param_count,
    SemanticCallConv *out_cc,
    SemanticReturnKind *out_ret_kind,
    SemanticTypeId *out_ret_tid
) {
    if (sema_tid_is_symbolic(tid)) {
        const SemaSymType *st = sema_get_sym_type(ctx, tid);
        if (st != NULL && st->kind == SEMA_SYMTYPE_FUNCTION) {
            *out_params = st->data.func_info.param_tids;
            *out_param_count = st->data.func_info.param_count;
            *out_cc = st->data.func_info.call_conv;
            *out_ret_kind = st->data.func_info.return_kind;
            *out_ret_tid = st->data.func_info.ret_tid;
            return true;
        }
        return false;
    }
    const SemanticType *t = sema_get_type(ctx, tid);
    if (t != NULL && t->kind == SEMANTIC_TYPE_FUNCTION) {
        *out_params = t->data.func_info.parameter_types.data;
        *out_param_count = t->data.func_info.parameter_types.count;
        *out_cc = t->data.func_info.call_conv;
        *out_ret_kind = t->data.func_info.return_kind;
        *out_ret_tid = t->data.func_info.return_type_id;
        return true;
    }
    return false;
}

static bool is_record_type_any(const SemaContext *ctx, SemanticTypeId tid, bool *out_is_union) {
    if (out_is_union != NULL) *out_is_union = false;
    if (sema_tid_is_symbolic(tid)) {
        const SemaSymType *st = sema_get_sym_type(ctx, tid);
        if (st != NULL && st->kind == SEMA_SYMTYPE_GENERIC_APP) {
            SyntaxKind k = st->data.generic_app.template_sym->ast_decl->kind;
            if (k == SYNTAX_KIND_STRUCT_DECL) return true;
            if (k == SYNTAX_KIND_UNION_DECL) {
                if (out_is_union != NULL) *out_is_union = true;
                return true;
            }
        }
        return false;
    }
    const SemanticType *t = sema_get_type(ctx, tid);
    if (t == NULL) return false;
    if (t->kind == SEMANTIC_TYPE_STRUCT) return true;
    if (t->kind == SEMANTIC_TYPE_UNION) {
        if (out_is_union != NULL) *out_is_union = true;
        return true;
    }
    return false;
}

static bool is_variant_type_any(const SemaContext *ctx, SemanticTypeId tid) {
    if (sema_tid_is_symbolic(tid)) {
        const SemaSymType *st = sema_get_sym_type(ctx, tid);
        return st != NULL && st->kind == SEMA_SYMTYPE_GENERIC_APP &&
               st->data.generic_app.template_sym->ast_decl->kind == SYNTAX_KIND_VARIANT_DECL;
    }
    const SemanticType *t = sema_get_type(ctx, tid);
    return t != NULL && t->kind == SEMANTIC_TYPE_VARIANT;
}

static SyntaxNodeSlice get_owner_gparams(const SemaSymbol *sym) {
    if (sym == NULL) return (SyntaxNodeSlice){NULL, 0};
    if (sym->ast_decl->kind == SYNTAX_KIND_STRUCT_DECL) return ((const SyntaxStructDecl *)sym->ast_decl)->generic_parameters;
    if (sym->ast_decl->kind == SYNTAX_KIND_UNION_DECL) return ((const SyntaxUnionDecl *)sym->ast_decl)->generic_parameters;
    if (sym->ast_decl->kind == SYNTAX_KIND_VARIANT_DECL) return ((const SyntaxVariantDecl *)sym->ast_decl)->generic_parameters;
    return (SyntaxNodeSlice){NULL, 0};
}

static const SemanticExpr *make_string_or_slice_expr(
    SemaContext *ctx,
    const SemaFnCtx *fn_ctx,
    SemanticTypeId tid,
    StringView bytes,
    Span span
) {
    if (fn_ctx->is_def_check) return NULL;
    SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, tid, span);
    if (bytes.length == 0) {
        e->data.const_val.kind = SEMANTIC_CONST_ZERO;
        e->data.const_val.type_id = tid;
        return e;
    }
    SemanticRodataId rid = sema_intern_rodata(ctx, bytes);
    SemanticConstValue *elems = (SemanticConstValue *)ae_arena_calloc(ctx->result_arena, 2, sizeof(SemanticConstValue));
    elems[0].kind = SEMANTIC_CONST_RODATA_PTR;
    elems[0].type_id = sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_READONLY, ctx->core_types.type_u8);
    elems[0].data.rodata_ptr.rodata_id = rid;
    elems[0].data.rodata_ptr.byte_offset = 0;

    elems[1].kind = SEMANTIC_CONST_INT;
    elems[1].type_id = ctx->core_types.type_usize;
    elems[1].data.int_bits = (uint64_t)bytes.length;

    e->data.const_val.kind = SEMANTIC_CONST_COMPOSITE;
    e->data.const_val.type_id = tid;
    e->data.const_val.data.composite.elements = ae_semantic_const_slice_make(elems, 2);
    return e;
}

const SemanticExpr *sema_coerce_expr(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SemanticExpr *expr,
    SemanticTypeId src_tid,
    SemanticTypeId dst_tid,
    Span span
) {
    if (!sema_tid_is_valid(src_tid) || !sema_tid_is_valid(dst_tid)) {
        return NULL;
    }
    if (!sema_type_assignable(ctx, src_tid, dst_tid, fn_ctx->is_def_check)) {
        sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
        return NULL;
    }
    if (fn_ctx->is_def_check) return NULL;
    if (src_tid == dst_tid) return expr;

    SemanticExpr *narrow = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_BUILTIN, dst_tid, span);
    narrow->data.builtin.op = SEMANTIC_BUILTIN_REF_NARROW;
    narrow->data.builtin.operand = expr;
    narrow->data.builtin.second_operand = NULL;
    return narrow;
}

static SemanticTypeId check_generic_func_in_def_mode(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    uint32_t decl_project_id,
    uint32_t decl_unit_index,
    const SemaNamespace *decl_ns,
    const Source *decl_source,
    const SyntaxFuncDecl *fd,
    SemaSymbol *owner_type_sym,
    const SemaGenericArg *owner_args,
    size_t owner_arg_count,
    const SemaGenericArg *func_args,
    size_t func_arg_count,
    Span use_span
) {
    size_t total = owner_arg_count + func_arg_count;
    SemaGenericArg *combined = NULL;
    StringView *pnames = NULL;
    if (total > 0) {
        combined = (SemaGenericArg *)ae_arena_alloc(ctx->scratch, total * sizeof(SemaGenericArg), _Alignof(SemaGenericArg));
        pnames = (StringView *)ae_arena_alloc(ctx->scratch, total * sizeof(StringView), _Alignof(StringView));
        if (owner_arg_count > 0) {
            SyntaxNodeSlice ogp = get_owner_gparams(owner_type_sym);
            for (size_t i = 0; i < owner_arg_count; ++i) {
                combined[i] = owner_args[i];
                pnames[i] = ((const SyntaxGenericParameter *)ogp.data[i])->name->value;
            }
        }
        for (size_t i = 0; i < func_arg_count; ++i) {
            combined[owner_arg_count + i] = func_args[i];
            pnames[owner_arg_count + i] = ((const SyntaxGenericParameter *)fd->generic_parameters.data[i])->name->value;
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

    if (fd->require_clauses.count > 0) {
        if (!sema_check_require_clauses(
                ctx, decl_project_id, decl_unit_index, decl_ns, decl_source,
                fd->require_clauses, &subst,
                fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, use_span,
                fn_ctx, true
            )) {
            return SEMANTIC_INVALID_ID;
        }
    }

    SemanticCallConv cc = SEMANTIC_CALL_CONV_DEFAULT;
    if (!sema_parse_call_conv(ctx, decl_project_id, decl_unit_index, decl_source, fd->calling_convention, &cc)) {
        return SEMANTIC_INVALID_ID;
    }
    size_t pcount = fd->parameters.count;
    SemanticTypeId *ptids = NULL;
    if (pcount > 0) {
        ptids = (SemanticTypeId *)ae_arena_alloc(ctx->scratch, pcount * sizeof(SemanticTypeId), _Alignof(SemanticTypeId));
        for (size_t i = 0; i < pcount; ++i) {
            const SyntaxCallParameter *cp = (const SyntaxCallParameter *)fd->parameters.data[i];
            ptids[i] = sema_resolve_type(ctx, decl_project_id, decl_unit_index, decl_ns, decl_source, cp->type, false, &subst, NULL);
            if (!sema_tid_is_valid(ptids[i])) return SEMANTIC_INVALID_ID;
        }
    }
    SemanticReturnKind rk = SEMANTIC_RETURN_NONE;
    SemanticTypeId rtid = SEMANTIC_INVALID_ID;
    if (fd->return_kind == SYNTAX_RETURN_NEVER) rk = SEMANTIC_RETURN_NEVER;
    else if (fd->return_kind == SYNTAX_RETURN_TYPE) {
        rk = SEMANTIC_RETURN_VALUE;
        rtid = sema_resolve_type(ctx, decl_project_id, decl_unit_index, decl_ns, decl_source, fd->return_type, false, &subst, NULL);
        if (!sema_tid_is_valid(rtid)) return SEMANTIC_INVALID_ID;
    }
    return sema_intern_func(ctx, ptids, pcount, cc, rk, rtid);
}

static const SemanticExpr *check_type_member_named(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    SemaSymbol *owner_sym,
    SemanticTypeId owner_tid,
    const SemaGenericArg *owner_args,
    size_t owner_arg_count,
    bool via_type_param,
    const SyntaxNameSegment *mseg,
    Span full_span,
    SemanticTypeId *out_tid
) {
    StringView mname = mseg->identifier->value;

    /* 1. Enum member */
    if (!sema_tid_is_symbolic(owner_tid)) {
        const SemanticType *ot = sema_get_type(ctx, owner_tid);
        if (ot != NULL && ot->kind == SEMANTIC_TYPE_ENUM) {
            for (size_t i = 0; i < ot->data.enum_info.members.count; ++i) {
                const SemanticEnumMemberValue *mv = &ot->data.enum_info.members.data[i];
                if (ae_string_view_equal(mv->name, mname)) {
                    if (mseg->generic_arguments.count > 0) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, mseg->header.span);
                        return NULL;
                    }
                    *out_tid = owner_tid;
                    if (fn_ctx->is_def_check) return NULL;
                    SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, owner_tid, full_span);
                    e->data.const_val.kind = SEMANTIC_CONST_INT;
                    e->data.const_val.type_id = owner_tid;
                    e->data.const_val.data.int_bits = mv->raw_bits;
                    return e;
                }
            }
        }
    }

    /* 2. Variant case (payloadless only as value expression) */
    if (is_variant_type_any(ctx, owner_tid)) {
        uint32_t cidx = 0;
        SemanticTypeId ptid = SEMANTIC_INVALID_ID;
        if (sema_lookup_variant_case(ctx, owner_tid, mname, &cidx, &ptid, NULL)) {
            if (mseg->generic_arguments.count > 0) {
                sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, mseg->header.span);
                return NULL;
            }
            if (sema_tid_is_valid(ptid)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, full_span);
                return NULL;
            }
            *out_tid = owner_tid;
            if (fn_ctx->is_def_check) return NULL;
            SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, owner_tid, full_span);
            e->data.const_val.kind = SEMANTIC_CONST_COMPOSITE;
            e->data.const_val.type_id = owner_tid;
            e->data.const_val.data.composite.variant_case_index = cidx;
            e->data.const_val.data.composite.elements = ae_semantic_const_slice_make(NULL, 0);
            return e;
        }
    }

    /* 3. Associated declaration */
    SemaAssocDecl *ad = sema_find_assoc_decl(owner_sym, mname);
    if (ad == NULL) {
        sema_emit_error(ctx, SEMANTIC_ERROR_UNRESOLVED_NAME, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, mseg->header.span);
        return NULL;
    }
    if (ad->poisoned) return NULL;
    if (!via_type_param && !sema_assoc_visible_from(ad, fn_ctx->project_id)) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, mseg->header.span);
        return NULL;
    }

    /* 3a. Associated let */
    if (!ad->is_func) {
        if (mseg->generic_arguments.count > 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, mseg->header.span);
            return NULL;
        }
        if (!ad->is_generic) {
            if (!sema_tid_is_valid(ad->binding_type_id)) return NULL;
            *out_tid = ad->binding_type_id;
            if (fn_ctx->is_def_check) return NULL;
            if (ad->is_storage_obj) {
                SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_GLOBAL_REF, ad->binding_type_id, full_span);
                e->data.global_id = ad->global_id;
                return e;
            }
            if (!sema_eval_assoc_let(ctx, ad) || ad->const_val == NULL) return NULL;
            SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, ad->binding_type_id, full_span);
            e->data.const_val = sema_eval_to_hir_const(ctx, ad->const_val);
            return e;
        }

        /* Generic associated let */
        if (fn_ctx->is_def_check) {
            SyntaxNodeSlice ogp = get_owner_gparams(owner_sym);
            StringView *pnames = (StringView *)ae_arena_alloc(ctx->scratch, ogp.count * sizeof(StringView), _Alignof(StringView));
            for (size_t i = 0; i < ogp.count; ++i) {
                pnames[i] = ((const SyntaxGenericParameter *)ogp.data[i])->name->value;
            }
            SemaTypeSubst subst = {
                .param_names = pnames,
                .args = owner_args,
                .count = owner_arg_count,
                .expr_ns = ad->owner_ns,
                .expr_project_id = ad->project_id,
                .expr_source = ad->source,
            };
            const SyntaxLetDecl *ld = (const SyntaxLetDecl *)ad->ast_decl;
            *out_tid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ad->owner_ns, ad->source, ld->type, false, &subst, NULL);
            return NULL;
        }

        SemaGenericGlobalInst *gi = sema_instantiate_assoc_let(
            ctx, ad, owner_args, owner_arg_count,
            fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, full_span
        );
        if (gi == NULL) return NULL;
        *out_tid = gi->binding_type_id;
        if (gi->is_storage_obj) {
            SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_GLOBAL_REF, gi->binding_type_id, full_span);
            e->data.global_id = gi->global_id;
            return e;
        }
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, gi->binding_type_id, full_span);
        e->data.const_val = sema_eval_to_hir_const(ctx, gi->const_val);
        return e;
    }

    /* 3b. Associated func */
    const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)ad->ast_decl;
    if (!ad->is_generic) {
        if (mseg->generic_arguments.count > 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, mseg->header.span);
            return NULL;
        }
        if (!ad->sig_resolved) return NULL;
        if (!fn_ctx->is_def_check && ad->anns.is_intrinsic) {
            if (!sema_check_target_atomic_use(ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, full_span, &ad->intrinsic)) {
                return NULL;
            }
        }
        SemanticFunction *fn = &ctx->functions.data[ad->func_id];
        *out_tid = fn->signature_type_id;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_FUNC_REF, fn->signature_type_id, full_span);
        e->data.func_id = ad->func_id;
        return e;
    }

    /* Generic associated func */
    size_t fparam_cnt = fd->generic_parameters.count;
    if (fparam_cnt > 0 && mseg->generic_arguments.count == 0) {
        sema_emit_error(ctx, SEMANTIC_ERROR_UNINSTANTIATED_GENERIC, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, mseg->header.span);
        return NULL;
    }
    if (fparam_cnt == 0 && mseg->generic_arguments.count > 0) {
        sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, mseg->header.span);
        return NULL;
    }
    SemaGenericArg *fargs = NULL;
    bool any_sym = false;
    if (fparam_cnt > 0) {
        fargs = (SemaGenericArg *)ae_arena_calloc(ctx->scratch, fparam_cnt, sizeof(SemaGenericArg));
        if (!sema_resolve_generic_args_list(
                ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx->source, mseg->header.span,
                fd->generic_parameters, mseg->generic_arguments, fn_ctx->subst, fn_ctx, fargs, &any_sym
            )) {
            return NULL;
        }
    }

    if (fn_ctx->is_def_check) {
        *out_tid = check_generic_func_in_def_mode(
            ctx, fn_ctx, ad->project_id, ad->unit_index, ad->owner_ns, ad->source,
            fd, owner_sym, owner_args, owner_arg_count, fargs, fparam_cnt, full_span
        );
        return NULL;
    }

    SemanticFunctionId fid = sema_instantiate_func(
        ctx, ad->project_id, ad->unit_index, ad->owner_ns, ad->source, fd, &ad->anns,
        owner_sym, owner_args, owner_arg_count, fargs, fparam_cnt,
        fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, full_span, fn_ctx
    );
    if (fid == SEMANTIC_INVALID_ID) return NULL;
    SemanticFunction *fn = &ctx->functions.data[fid];
    if (fn->linkage == SEMANTIC_LINKAGE_INTRINSIC) {
        if (!sema_check_target_atomic_use(ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, full_span, &fn->intrinsic)) {
            return NULL;
        }
    }
    *out_tid = fn->signature_type_id;
    SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_FUNC_REF, fn->signature_type_id, full_span);
    e->data.func_id = fid;
    return e;
}

static const SemanticExpr *check_named_expr(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SyntaxNamed *named,
    SemanticTypeId *out_tid
) {
    size_t seg_count = named->segments.count;
    if (seg_count == 0) return NULL;
    const SyntaxNameSegment *seg0 = (const SyntaxNameSegment *)named->segments.data[0];

    SemaSymbol *sym = NULL;
    SemaNamespace *cur_ns = NULL;
    SemanticTypeId param_tid = SEMANTIC_INVALID_ID;
    bool is_const_param = false;
    uint64_t const_param_val = 0;
    const SyntaxNode *const_param_expr = NULL;
    SemaLocalEntry *local = NULL;

    if (!sema_resolve_named_head(
            ctx, fn_ctx->project_id, fn_ctx->ns, fn_ctx, seg0->identifier->value,
            &sym, &cur_ns, &param_tid, &is_const_param, &const_param_val, &const_param_expr, &local
        )) {
        sema_emit_error(ctx, SEMANTIC_ERROR_UNRESOLVED_NAME, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, seg0->header.span);
        return NULL;
    }

    /* Local variable */
    if (local != NULL) {
        if (seg_count != 1 || seg0->generic_arguments.count > 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, named->header.span);
            return NULL;
        }
        *out_tid = local->type_id;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_LOCAL_REF, local->type_id, named->header.span);
        e->data.local_id = local->local_id;
        return e;
    }

    /* Const generic parameter */
    if (is_const_param) {
        if (seg_count != 1 || seg0->generic_arguments.count > 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, named->header.span);
            return NULL;
        }
        *out_tid = ctx->core_types.type_usize;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, ctx->core_types.type_usize, named->header.span);
        e->data.const_val.kind = SEMANTIC_CONST_INT;
        e->data.const_val.type_id = ctx->core_types.type_usize;
        e->data.const_val.data.int_bits = const_param_val;
        return e;
    }

    /* Generic type parameter T::method */
    if (sema_tid_is_valid(param_tid)) {
        if (seg_count != 2 || seg0->generic_arguments.count > 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, named->header.span);
            return NULL;
        }
        const SyntaxNameSegment *seg1 = (const SyntaxNameSegment *)named->segments.data[1];
        if (seg1->generic_arguments.count > 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, seg1->header.span);
            return NULL;
        }
        if (fn_ctx->is_def_check) {
            for (size_t i = 0; i < fn_ctx->cap_req_count; ++i) {
                const SemaCapReq *cr = &fn_ctx->cap_reqs[i];
                if (sema_types_equal(ctx, cr->type_param_tid, param_tid, true) &&
                    ae_string_view_equal(cr->func_name, seg1->identifier->value)) {
                    *out_tid = cr->sig_tid;
                    return NULL;
                }
            }
            sema_emit_error(ctx, SEMANTIC_ERROR_UNRESOLVED_NAME, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, seg1->header.span);
            return NULL;
        }
        /* Concrete mode: param_tid was substituted to a concrete type! */
        uint32_t gidx = UINT32_MAX;
        SemaSymbol *osym = sema_type_origin_sym(ctx, param_tid, &gidx);
        if (osym == NULL) {
            sema_emit_error(ctx, SEMANTIC_ERROR_UNRESOLVED_NAME, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, seg1->header.span);
            return NULL;
        }
        const SemaGenericArg *oargs = (gidx != UINT32_MAX) ? ctx->gtype_insts.data[gidx].args : NULL;
        size_t oarg_cnt = (gidx != UINT32_MAX) ? ctx->gtype_insts.data[gidx].arg_count : 0;
        return check_type_member_named(
            ctx, fn_ctx, osym, param_tid, oargs, oarg_cnt, true, seg1, named->header.span, out_tid
        );
    }

    /* Walk namespaces until reaching a symbol */
    size_t idx = 0;
    while (cur_ns != NULL) {
        const SyntaxNameSegment *cur_seg = (const SyntaxNameSegment *)named->segments.data[idx];
        if (cur_seg->generic_arguments.count > 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, cur_seg->header.span);
            return NULL;
        }
        idx += 1;
        if (idx >= seg_count) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, named->header.span);
            return NULL;
        }
        const SyntaxNameSegment *next_seg = (const SyntaxNameSegment *)named->segments.data[idx];
        SemaNamespace *child = sema_lookup_child_ns(cur_ns, next_seg->identifier->value);
        if (child != NULL) {
            if (child->project_id != fn_ctx->project_id && !child->has_public_descendant) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, next_seg->header.span);
                return NULL;
            }
            cur_ns = child;
            continue;
        }
        sym = sema_lookup_in_ns(cur_ns, next_seg->identifier->value);
        cur_ns = NULL;
        if (sym == NULL) {
            sema_emit_error(ctx, SEMANTIC_ERROR_UNRESOLVED_NAME, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, next_seg->header.span);
            return NULL;
        }
    }

    if (sym == NULL || sym->poisoned) return NULL;
    const SyntaxNameSegment *sym_seg = (const SyntaxNameSegment *)named->segments.data[idx];
    if (!sema_symbol_visible_from(sym, fn_ctx->project_id)) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, sym_seg->header.span);
        return NULL;
    }

    /* Case A: Type::Member */
    if (sym->kind == SEMA_SYM_TYPE) {
        if (idx + 2 != seg_count) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, named->header.span);
            return NULL;
        }
        SemanticTypeId owner_tid = SEMANTIC_INVALID_ID;
        SemaGenericArg *oargs = NULL;
        size_t oarg_cnt = 0;
        if (sym->is_generic) {
            SyntaxNodeSlice ogp = get_owner_gparams(sym);
            if (sym_seg->generic_arguments.count == 0) {
                sema_emit_error(ctx, SEMANTIC_ERROR_UNINSTANTIATED_GENERIC, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, sym_seg->header.span);
                return NULL;
            }
            oarg_cnt = ogp.count;
            oargs = (SemaGenericArg *)ae_arena_calloc(ctx->scratch, oarg_cnt, sizeof(SemaGenericArg));
            bool any_sym = false;
            if (!sema_resolve_generic_args_list(
                    ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx->source, sym_seg->header.span,
                    ogp, sym_seg->generic_arguments, fn_ctx->subst, fn_ctx, oargs, &any_sym
                )) {
                return NULL;
            }
            if (any_sym) {
                owner_tid = sema_intern_sym_generic_app(ctx, sym, oargs, oarg_cnt);
            } else {
                owner_tid = sema_instantiate_generic_type(
                    ctx, sym, oargs, oarg_cnt,
                    fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, sym_seg->header.span
                );
            }
        } else {
            if (sym_seg->generic_arguments.count > 0) {
                sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, sym_seg->header.span);
                return NULL;
            }
            owner_tid = sym->type_id;
        }
        if (!sema_tid_is_valid(owner_tid)) return NULL;
        const SyntaxNameSegment *mseg = (const SyntaxNameSegment *)named->segments.data[idx + 1];
        return check_type_member_named(
            ctx, fn_ctx, sym, owner_tid, oargs, oarg_cnt, false, mseg, named->header.span, out_tid
        );
    }

    /* Case B: Must be last segment for let / func */
    if (idx + 1 != seg_count) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, named->header.span);
        return NULL;
    }

    if (sym->kind == SEMA_SYM_LET) {
        if (sym_seg->generic_arguments.count > 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, sym_seg->header.span);
            return NULL;
        }
        if (sym->is_core_bool_const) {
            *out_tid = ctx->core_types.type_bool;
            if (fn_ctx->is_def_check) return NULL;
            SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, ctx->core_types.type_bool, named->header.span);
            e->data.const_val.kind = SEMANTIC_CONST_BOOL;
            e->data.const_val.type_id = ctx->core_types.type_bool;
            e->data.const_val.data.bool_val = sym->core_bool_value;
            return e;
        }
        if (!sema_tid_is_valid(sym->binding_type_id)) return NULL;
        *out_tid = sym->binding_type_id;
        if (fn_ctx->is_def_check) return NULL;
        if (sym->is_storage_obj) {
            SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_GLOBAL_REF, sym->binding_type_id, named->header.span);
            e->data.global_id = sym->global_id;
            return e;
        }
        if (!sema_eval_symbol_let(ctx, sym) || sym->const_val == NULL) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, sym->binding_type_id, named->header.span);
        e->data.const_val = sema_eval_to_hir_const(ctx, sym->const_val);
        return e;
    }

    if (sym->kind == SEMA_SYM_FUNC) {
        const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)sym->ast_decl;
        if (!sym->is_generic) {
            if (sym_seg->generic_arguments.count > 0) {
                sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, sym_seg->header.span);
                return NULL;
            }
            if (!sym->sig_resolved) return NULL;
            if (!fn_ctx->is_def_check && sym->anns.is_intrinsic) {
                if (!sema_check_target_atomic_use(ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, named->header.span, &sym->intrinsic)) {
                    return NULL;
                }
            }
            SemanticFunction *fn = &ctx->functions.data[sym->func_id];
            *out_tid = fn->signature_type_id;
            if (fn_ctx->is_def_check) return NULL;
            SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_FUNC_REF, fn->signature_type_id, named->header.span);
            e->data.func_id = sym->func_id;
            return e;
        }

        /* Generic namespace-level func */
        size_t fparam_cnt = fd->generic_parameters.count;
        if (sym_seg->generic_arguments.count == 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_UNINSTANTIATED_GENERIC, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, sym_seg->header.span);
            return NULL;
        }
        SemaGenericArg *fargs = (SemaGenericArg *)ae_arena_calloc(ctx->scratch, fparam_cnt, sizeof(SemaGenericArg));
        bool any_sym = false;
        if (!sema_resolve_generic_args_list(
                ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx->source, sym_seg->header.span,
                fd->generic_parameters, sym_seg->generic_arguments, fn_ctx->subst, fn_ctx, fargs, &any_sym
            )) {
            return NULL;
        }
        if (fn_ctx->is_def_check) {
            *out_tid = check_generic_func_in_def_mode(
                ctx, fn_ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
                fd, NULL, NULL, 0, fargs, fparam_cnt, named->header.span
            );
            return NULL;
        }
        SemanticFunctionId fid = sema_instantiate_func(
            ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source, fd, &sym->anns,
            NULL, NULL, 0, fargs, fparam_cnt,
            fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, named->header.span, fn_ctx
        );
        if (fid == SEMANTIC_INVALID_ID) return NULL;
        SemanticFunction *fn = &ctx->functions.data[fid];
        if (fn->linkage == SEMANTIC_LINKAGE_INTRINSIC) {
            if (!sema_check_target_atomic_use(ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, named->header.span, &fn->intrinsic)) {
                return NULL;
            }
        }
        *out_tid = fn->signature_type_id;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_FUNC_REF, fn->signature_type_id, named->header.span);
        e->data.func_id = fid;
        return e;
    }

    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, named->header.span);
    return NULL;
}

static const SemanticExpr *check_builtin_expr(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SyntaxBuiltinExpr *be,
    SemanticTypeId *out_tid
) {
    StringView bname = be->name->value;
    Span span = be->header.span;

    /* Storage primitives are forbidden as general expressions */
    if (sv_eq_lit(bname, "var") || sv_eq_lit(bname, "var_uninit") ||
        sv_eq_lit(bname, "static") || sv_eq_lit(bname, "const") ||
        sv_eq_lit(bname, "thread_local")) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
        return NULL;
    }

    if (sv_eq_lit(bname, "zeroed")) {
        if (be->arguments.count != 1) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        SemanticTypeId tid = sema_resolve_type(
            ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx->source,
            be->arguments.data[0], false, fn_ctx->subst, fn_ctx
        );
        if (!sema_tid_is_valid(tid)) return NULL;
        *out_tid = tid;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, tid, span);
        e->data.const_val.kind = SEMANTIC_CONST_ZERO;
        e->data.const_val.type_id = tid;
        return e;
    }

    if (sv_eq_lit(bname, "null")) {
        if (be->arguments.count != 1) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        SemanticTypeId tid = sema_resolve_type(
            ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx->source,
            be->arguments.data[0], false, fn_ctx->subst, fn_ctx
        );
        if (!sema_tid_is_valid(tid)) return NULL;
        SyntaxReferenceModifier rmod;
        SemanticTypeId rpt;
        const SemanticTypeId *fp;
        size_t fpc;
        SemanticCallConv fcc;
        SemanticReturnKind frk;
        SemanticTypeId frt;
        if (!unpack_ref(ctx, tid, &rmod, &rpt) &&
            !unpack_func(ctx, tid, &fp, &fpc, &fcc, &frk, &frt)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        *out_tid = tid;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, tid, span);
        e->data.const_val.kind = SEMANTIC_CONST_NULL_REF;
        e->data.const_val.type_id = tid;
        return e;
    }

    if (sv_eq_lit(bname, "sizeof") || sv_eq_lit(bname, "alignof")) {
        if (be->arguments.count != 1) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        SemanticTypeId tid = sema_resolve_type(
            ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx->source,
            be->arguments.data[0], false, fn_ctx->subst, fn_ctx
        );
        if (!sema_tid_is_valid(tid)) return NULL;
        *out_tid = ctx->core_types.type_usize;
        if (fn_ctx->is_def_check) return NULL;
        const SemanticType *t = sema_get_type(ctx, tid);
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, ctx->core_types.type_usize, span);
        e->data.const_val.kind = SEMANTIC_CONST_INT;
        e->data.const_val.type_id = ctx->core_types.type_usize;
        e->data.const_val.data.int_bits = sv_eq_lit(bname, "sizeof") ? t->size : t->align;
        return e;
    }

    if (sv_eq_lit(bname, "offsetof")) {
        if (be->arguments.count != 2 || be->arguments.data[1]->kind != SYNTAX_KIND_NAMED) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        const SyntaxNamed *fnamed = (const SyntaxNamed *)be->arguments.data[1];
        if (fnamed->segments.count != 1 || ((const SyntaxNameSegment *)fnamed->segments.data[0])->generic_arguments.count != 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->arguments.data[1]->span);
            return NULL;
        }
        StringView fname = ((const SyntaxNameSegment *)fnamed->segments.data[0])->identifier->value;
        SemanticTypeId tid = sema_resolve_type(
            ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx->source,
            be->arguments.data[0], false, fn_ctx->subst, fn_ctx
        );
        if (!sema_tid_is_valid(tid)) return NULL;
        uint32_t fidx = 0;
        if (!sema_lookup_record_field(ctx, tid, fname, &fidx, NULL, NULL, NULL)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->arguments.data[1]->span);
            return NULL;
        }
        if (!sema_field_visible_from(ctx, tid, fidx, fn_ctx->project_id)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->arguments.data[1]->span);
            return NULL;
        }
        *out_tid = ctx->core_types.type_usize;
        if (fn_ctx->is_def_check) return NULL;
        const SemanticType *t = sema_get_type(ctx, tid);
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, ctx->core_types.type_usize, span);
        e->data.const_val.kind = SEMANTIC_CONST_INT;
        e->data.const_val.type_id = ctx->core_types.type_usize;
        e->data.const_val.data.int_bits = t->data.record.fields.data[fidx].offset;
        return e;
    }

    if (sv_eq_lit(bname, "is_type")) {
        if (be->arguments.count < 2) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        SemanticTypeId t0 = sema_resolve_type(
            ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx->source,
            be->arguments.data[0], false, fn_ctx->subst, fn_ctx
        );
        if (!sema_tid_is_valid(t0)) return NULL;
        bool matched = false;
        for (size_t i = 1; i < be->arguments.count; ++i) {
            SemanticTypeId ti = sema_resolve_type(
                ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx->source,
                be->arguments.data[i], false, fn_ctx->subst, fn_ctx
            );
            if (!sema_tid_is_valid(ti)) return NULL;
            if (!fn_ctx->is_def_check && t0 == ti) matched = true;
        }
        *out_tid = ctx->core_types.type_bool;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, ctx->core_types.type_bool, span);
        e->data.const_val.kind = SEMANTIC_CONST_BOOL;
        e->data.const_val.type_id = ctx->core_types.type_bool;
        e->data.const_val.data.bool_val = matched;
        return e;
    }

    if (sv_eq_lit(bname, "is_scalar")) {
        if (be->arguments.count != 1) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        SemanticTypeId tid = sema_resolve_type(
            ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx->source,
            be->arguments.data[0], false, fn_ctx->subst, fn_ctx
        );
        if (!sema_tid_is_valid(tid)) return NULL;
        *out_tid = ctx->core_types.type_bool;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, ctx->core_types.type_bool, span);
        e->data.const_val.kind = SEMANTIC_CONST_BOOL;
        e->data.const_val.type_id = ctx->core_types.type_bool;
        e->data.const_val.data.bool_val = sema_type_is_scalar(ctx, tid);
        return e;
    }

    if (sv_eq_lit(bname, "is_ref")) {
        if (be->arguments.count != 1) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        SemanticTypeId tid = sema_resolve_type(
            ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx->source,
            be->arguments.data[0], false, fn_ctx->subst, fn_ctx
        );
        if (!sema_tid_is_valid(tid)) return NULL;
        *out_tid = ctx->core_types.type_bool;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, ctx->core_types.type_bool, span);
        e->data.const_val.kind = SEMANTIC_CONST_BOOL;
        e->data.const_val.type_id = ctx->core_types.type_bool;
        e->data.const_val.data.bool_val = sema_type_is_ref(ctx, tid);
        return e;
    }

    if (sv_eq_lit(bname, "target_os") || sv_eq_lit(bname, "target_arch") ||
        sv_eq_lit(bname, "target_abi") || sv_eq_lit(bname, "build_mode") ||
        sv_eq_lit(bname, "target_feature")) {
        if (be->arguments.count != 1 || be->arguments.data[0]->kind != SYNTAX_KIND_STRING_LITERAL_EXPR) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        StringView s = {NULL, 0};
        if (!sema_decode_string_literal(ctx->scratch, ((const SyntaxStringLiteralExpr *)be->arguments.data[0])->raw_value, &s)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        bool res = false;
        if (sv_eq_lit(bname, "target_os")) {
            if (sv_eq_lit(s, "linux")) res = (ctx->options->target.os == SEMANTIC_OS_LINUX);
            else if (sv_eq_lit(s, "windows")) res = (ctx->options->target.os == SEMANTIC_OS_WINDOWS);
            else if (sv_eq_lit(s, "macos")) res = (ctx->options->target.os == SEMANTIC_OS_MACOS);
            else {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->arguments.data[0]->span);
                return NULL;
            }
        } else if (sv_eq_lit(bname, "target_arch")) {
            if (sv_eq_lit(s, "x86")) res = (ctx->options->target.arch == SEMANTIC_ARCH_X86);
            else if (sv_eq_lit(s, "x86_64")) res = (ctx->options->target.arch == SEMANTIC_ARCH_X86_64);
            else if (sv_eq_lit(s, "aarch64")) res = (ctx->options->target.arch == SEMANTIC_ARCH_AARCH64);
            else {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->arguments.data[0]->span);
                return NULL;
            }
        } else if (sv_eq_lit(bname, "target_abi")) {
            if (sv_eq_lit(s, "gnu")) res = (ctx->options->target.abi == SEMANTIC_ABI_GNU);
            else if (sv_eq_lit(s, "musl")) res = (ctx->options->target.abi == SEMANTIC_ABI_MUSL);
            else if (sv_eq_lit(s, "msvc")) res = (ctx->options->target.abi == SEMANTIC_ABI_MSVC);
            else if (sv_eq_lit(s, "darwin")) res = (ctx->options->target.abi == SEMANTIC_ABI_DARWIN);
            else {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->arguments.data[0]->span);
                return NULL;
            }
        } else if (sv_eq_lit(bname, "build_mode")) {
            if (sv_eq_lit(s, "debug")) res = (ctx->options->mode == SEMANTIC_BUILD_MODE_DEBUG);
            else if (sv_eq_lit(s, "release")) res = (ctx->options->mode == SEMANTIC_BUILD_MODE_RELEASE);
            else {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->arguments.data[0]->span);
                return NULL;
            }
        } else {
            uint64_t fbit = 0ull;
            if (!ae_semantic_target_feature_bit(s, &fbit)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->arguments.data[0]->span);
                return NULL;
            }
            res = (ctx->target_feature_mask & fbit) != 0ull;
        }
        *out_tid = ctx->core_types.type_bool;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, ctx->core_types.type_bool, span);
        e->data.const_val.kind = SEMANTIC_CONST_BOOL;
        e->data.const_val.type_id = ctx->core_types.type_bool;
        e->data.const_val.data.bool_val = res;
        return e;
    }

    if (sv_eq_lit(bname, "line") || sv_eq_lit(bname, "column")) {
        if (be->arguments.count != 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        *out_tid = ctx->core_types.type_usize;
        if (fn_ctx->is_def_check) return NULL;
        SourceLocation loc = {1, 1};
        (void)ae_source_get_location(fn_ctx->source, span.begin, &loc);
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, ctx->core_types.type_usize, span);
        e->data.const_val.kind = SEMANTIC_CONST_INT;
        e->data.const_val.type_id = ctx->core_types.type_usize;
        e->data.const_val.data.int_bits = sv_eq_lit(bname, "line") ? (uint64_t)loc.line : (uint64_t)loc.column;
        return e;
    }

    if (sv_eq_lit(bname, "function")) {
        if (be->arguments.count != 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        *out_tid = ctx->core_types.type_string;
        return make_string_or_slice_expr(ctx, fn_ctx, ctx->core_types.type_string, fn_ctx->qualified_name, span);
    }

    if (sv_eq_lit(bname, "location")) {
        if (be->arguments.count > 1) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        StringView prefix = {NULL, 0};
        bool has_prefix = false;
        if (be->arguments.count == 1) {
            if (be->arguments.data[0]->kind != SYNTAX_KIND_STRING_LITERAL_EXPR) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->arguments.data[0]->span);
                return NULL;
            }
            if (!sema_decode_string_literal(ctx->scratch, ((const SyntaxStringLiteralExpr *)be->arguments.data[0])->raw_value, &prefix)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->arguments.data[0]->span);
                return NULL;
            }
            has_prefix = true;
        }
        *out_tid = ctx->core_types.type_string;
        if (fn_ctx->is_def_check) return NULL;
        StringView formatted = sema_format_location_string(
            ctx->scratch, fn_ctx->source, span, fn_ctx->qualified_name, prefix, has_prefix
        );
        return make_string_or_slice_expr(ctx, fn_ctx, ctx->core_types.type_string, formatted, span);
    }

    if (sv_eq_lit(bname, "embed")) {
        if (be->arguments.count != 1 || be->arguments.data[0]->kind != SYNTAX_KIND_STRING_LITERAL_EXPR) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        StringView key = {NULL, 0};
        if (!sema_decode_string_literal(ctx->scratch, ((const SyntaxStringLiteralExpr *)be->arguments.data[0])->raw_value, &key)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        const SemanticEmbedInputSlice embeds = ctx->projects[fn_ctx->project_id].input->embeds;
        for (size_t i = 0; i < embeds.count; ++i) {
            if (ae_string_view_equal(embeds.data[i].key, key)) {
                *out_tid = ctx->core_types.type_u8_view;
                return make_string_or_slice_expr(ctx, fn_ctx, ctx->core_types.type_u8_view, embeds.data[i].bytes, span);
            }
        }
        sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_EMBED_KEY, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->arguments.data[0]->span);
        return NULL;
    }

    if (sv_eq_lit(bname, "etoi")) {
        if (be->arguments.count != 1) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        SemanticTypeId stid = SEMANTIC_INVALID_ID;
        const SemanticExpr *op = sema_check_expr(ctx, fn_ctx, be->arguments.data[0], &stid, false);
        if (!sema_tid_is_valid(stid)) return NULL;
        const SemanticType *st = sema_get_type(ctx, stid);
        if (st == NULL || st->kind != SEMANTIC_TYPE_ENUM) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        *out_tid = st->data.enum_info.underlying_type_id;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_BUILTIN, *out_tid, span);
        e->data.builtin.op = SEMANTIC_BUILTIN_ETOI;
        e->data.builtin.operand = op;
        return e;
    }

    if (sv_eq_lit(bname, "offset")) {
        if (be->arguments.count != 2) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        SemanticTypeId rtid = SEMANTIC_INVALID_ID;
        SemanticTypeId ntid = SEMANTIC_INVALID_ID;
        const SemanticExpr *rexpr = sema_check_expr(ctx, fn_ctx, be->arguments.data[0], &rtid, false);
        const SemanticExpr *nexpr = sema_check_expr(ctx, fn_ctx, be->arguments.data[1], &ntid, false);
        if (!sema_tid_is_valid(rtid) || !sema_tid_is_valid(ntid)) return NULL;
        SyntaxReferenceModifier rmod;
        SemanticTypeId ptid = SEMANTIC_INVALID_ID;
        if (!unpack_ref(ctx, rtid, &rmod, &ptid)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->arguments.data[0]->span);
            return NULL;
        }
        if (!sema_type_is_complete(ctx, ptid)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->arguments.data[0]->span);
            return NULL;
        }
        if (ntid != ctx->core_types.type_isize) {
            sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->arguments.data[1]->span);
            return NULL;
        }
        *out_tid = rtid;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_BUILTIN, rtid, span);
        e->data.builtin.op = SEMANTIC_BUILTIN_OFFSET;
        e->data.builtin.operand = rexpr;
        e->data.builtin.second_operand = nexpr;
        return e;
    }

    if (sv_eq_lit(bname, "itoi") || sv_eq_lit(bname, "ftof") || sv_eq_lit(bname, "itof") ||
        sv_eq_lit(bname, "ftoi") || sv_eq_lit(bname, "itoe") || sv_eq_lit(bname, "bitcast")) {
        if (be->arguments.count != 2) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
            return NULL;
        }
        SemanticTypeId dst_tid = sema_resolve_type(
            ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx->source,
            be->arguments.data[0], false, fn_ctx->subst, fn_ctx
        );
        SemanticTypeId src_tid = SEMANTIC_INVALID_ID;
        const SemanticExpr *src_expr = sema_check_expr(ctx, fn_ctx, be->arguments.data[1], &src_tid, false);
        if (!sema_tid_is_valid(dst_tid) || !sema_tid_is_valid(src_tid)) return NULL;

        SemanticBuiltinOp bop = SEMANTIC_BUILTIN_ITOI;
        if (sv_eq_lit(bname, "itoi")) {
            bop = SEMANTIC_BUILTIN_ITOI;
            if (!sema_type_is_integer(ctx, dst_tid) || !sema_type_is_integer(ctx, src_tid)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
                return NULL;
            }
        } else if (sv_eq_lit(bname, "ftof")) {
            bop = SEMANTIC_BUILTIN_FTOF;
            if (!sema_type_is_float(ctx, dst_tid) || !sema_type_is_float(ctx, src_tid)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
                return NULL;
            }
        } else if (sv_eq_lit(bname, "itof")) {
            bop = SEMANTIC_BUILTIN_ITOF;
            if (!sema_type_is_float(ctx, dst_tid) || !sema_type_is_integer(ctx, src_tid)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
                return NULL;
            }
        } else if (sv_eq_lit(bname, "ftoi")) {
            bop = SEMANTIC_BUILTIN_FTOI;
            if (!sema_type_is_integer(ctx, dst_tid) || !sema_type_is_float(ctx, src_tid)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
                return NULL;
            }
        } else if (sv_eq_lit(bname, "itoe")) {
            bop = SEMANTIC_BUILTIN_ITOE;
            const SemanticType *dt = sema_get_type(ctx, dst_tid);
            if (dt == NULL || dt->kind != SEMANTIC_TYPE_ENUM || src_tid != dt->data.enum_info.underlying_type_id) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
                return NULL;
            }
        } else {
            bop = SEMANTIC_BUILTIN_BITCAST;
            if (!sema_type_is_complete(ctx, dst_tid) || !sema_type_is_complete(ctx, src_tid)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
                return NULL;
            }
            if (!sema_tid_is_symbolic(dst_tid) && !sema_tid_is_symbolic(src_tid)) {
                const SemanticType *dt = sema_get_type(ctx, dst_tid);
                const SemanticType *st = sema_get_type(ctx, src_tid);
                if (dt->size != st->size) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_BITCAST_SIZE_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
                    return NULL;
                }
            }
        }

        *out_tid = dst_tid;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_BUILTIN, dst_tid, span);
        e->data.builtin.op = bop;
        e->data.builtin.operand = src_expr;
        return e;
    }

    sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_BUILTIN, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, span);
    return NULL;
}

static const SemanticExpr *check_call_internal(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SyntaxCallExpr *call,
    bool allow_void_or_never,
    SemanticReturnKind *out_ret_kind,
    SemanticTypeId *out_tid
) {
    *out_tid = SEMANTIC_INVALID_ID;
    if (out_ret_kind != NULL) *out_ret_kind = SEMANTIC_RETURN_NONE;

    SemanticTypeId ctid = SEMANTIC_INVALID_ID;
    const SemanticExpr *callee = sema_check_expr(ctx, fn_ctx, call->callee, &ctid, false);
    if (!sema_tid_is_valid(ctid)) return NULL;

    const SemanticTypeId *ptids = NULL;
    size_t pcount = 0;
    SemanticCallConv cc = SEMANTIC_CALL_CONV_DEFAULT;
    SemanticReturnKind rk = SEMANTIC_RETURN_NONE;
    SemanticTypeId rtid = SEMANTIC_INVALID_ID;
    if (!unpack_func(ctx, ctid, &ptids, &pcount, &cc, &rk, &rtid)) {
        sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CALLABLE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, call->op_span);
        return NULL;
    }
    if (out_ret_kind != NULL) *out_ret_kind = rk;

    if (call->arguments.count != pcount) {
        sema_emit_error(ctx, SEMANTIC_ERROR_ARGUMENT_COUNT_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, call->op_span);
        return NULL;
    }

    const SemanticExpr **args_arr = NULL;
    if (!fn_ctx->is_def_check && pcount > 0) {
        args_arr = (const SemanticExpr **)ae_arena_calloc(ctx->result_arena, pcount, sizeof(const SemanticExpr *));
    }
    bool all_ok = true;
    for (size_t i = 0; i < pcount; ++i) {
        SemanticTypeId atid = SEMANTIC_INVALID_ID;
        const SemanticExpr *ae = sema_check_expr(ctx, fn_ctx, call->arguments.data[i], &atid, false);
        if (!sema_tid_is_valid(atid)) {
            all_ok = false;
            continue;
        }
        const SemanticExpr *coerced = sema_coerce_expr(ctx, fn_ctx, ae, atid, ptids[i], call->arguments.data[i]->span);
        if (!sema_type_assignable(ctx, atid, ptids[i], fn_ctx->is_def_check)) {
            all_ok = false;
            continue;
        }
        if (args_arr != NULL) args_arr[i] = coerced;
    }
    if (!all_ok) return NULL;

    if (rk != SEMANTIC_RETURN_VALUE && !allow_void_or_never) {
        sema_emit_error(ctx, SEMANTIC_ERROR_VOID_OR_NEVER_VALUE_USE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, call->header.span);
        return NULL;
    }

    if (rk == SEMANTIC_RETURN_VALUE) {
        *out_tid = rtid;
    }
    if (fn_ctx->is_def_check) return NULL;

    SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CALL, (rk == SEMANTIC_RETURN_VALUE) ? rtid : SEMANTIC_INVALID_ID, call->header.span);
    e->data.call.callee = callee;
    e->data.call.arguments = ae_semantic_expr_ptr_slice_make(args_arr, pcount);
    e->data.call.op_span = call->op_span;
    return e;
}

const SemanticExpr *sema_check_call_stmt(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SyntaxCallExpr *call,
    bool *out_is_never
) {
    SemanticReturnKind rk = SEMANTIC_RETURN_NONE;
    SemanticTypeId tid = SEMANTIC_INVALID_ID;
    const SemanticExpr *e = check_call_internal(ctx, fn_ctx, call, true, &rk, &tid);
    if (out_is_never != NULL) *out_is_never = (rk == SEMANTIC_RETURN_NEVER);
    return e;
}

const SemanticExpr *sema_check_expr(
    SemaContext *ctx,
    SemaFnCtx *fn_ctx,
    const SyntaxNode *node,
    SemanticTypeId *out_tid,
    bool allow_void_or_never
) {
    *out_tid = SEMANTIC_INVALID_ID;
    if (node == NULL) return NULL;

    if (node->kind == SYNTAX_KIND_PARENTHESIZED_EXPR) {
        return sema_check_expr(ctx, fn_ctx, ((const SyntaxParenthesizedExpr *)node)->expression, out_tid, allow_void_or_never);
    }

    if (node->kind == SYNTAX_KIND_INTEGER_LITERAL_EXPR) {
        const SyntaxIntegerLiteralExpr *il = (const SyntaxIntegerLiteralExpr *)node;
        SemanticTypeId tid = SEMANTIC_INVALID_ID;
        uint64_t bits = 0;
        if (!sema_parse_int_literal(ctx, il->raw_value, false, &tid, &bits)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
            return NULL;
        }
        *out_tid = tid;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, tid, node->span);
        e->data.const_val.kind = SEMANTIC_CONST_INT;
        e->data.const_val.type_id = tid;
        e->data.const_val.data.int_bits = bits;
        return e;
    }

    if (node->kind == SYNTAX_KIND_FLOAT_LITERAL_EXPR) {
        const SyntaxFloatLiteralExpr *fl = (const SyntaxFloatLiteralExpr *)node;
        SemanticTypeId tid = SEMANTIC_INVALID_ID;
        uint64_t bits = 0;
        if (!sema_parse_float_literal(ctx, fl->raw_value, &tid, &bits)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
            return NULL;
        }
        *out_tid = tid;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, tid, node->span);
        e->data.const_val.kind = SEMANTIC_CONST_FLOAT;
        e->data.const_val.type_id = tid;
        e->data.const_val.data.float_bits = bits;
        return e;
    }

    if (node->kind == SYNTAX_KIND_RUNE_LITERAL_EXPR) {
        const SyntaxRuneLiteralExpr *rl = (const SyntaxRuneLiteralExpr *)node;
        uint32_t scalar = 0;
        if (!sema_decode_rune_literal(rl->raw_value, &scalar)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
            return NULL;
        }
        *out_tid = ctx->core_types.type_u32;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, ctx->core_types.type_u32, node->span);
        e->data.const_val.kind = SEMANTIC_CONST_INT;
        e->data.const_val.type_id = ctx->core_types.type_u32;
        e->data.const_val.data.int_bits = (uint64_t)scalar;
        return e;
    }

    if (node->kind == SYNTAX_KIND_STRING_LITERAL_EXPR) {
        const SyntaxStringLiteralExpr *sl = (const SyntaxStringLiteralExpr *)node;
        StringView bytes = {NULL, 0};
        if (!sema_decode_string_literal(ctx->scratch, sl->raw_value, &bytes)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
            return NULL;
        }
        *out_tid = ctx->core_types.type_string;
        return make_string_or_slice_expr(ctx, fn_ctx, ctx->core_types.type_string, bytes, node->span);
    }

    if (node->kind == SYNTAX_KIND_NAMED) {
        return check_named_expr(ctx, fn_ctx, (const SyntaxNamed *)node, out_tid);
    }

    if (node->kind == SYNTAX_KIND_BUILTIN_EXPR) {
        return check_builtin_expr(ctx, fn_ctx, (const SyntaxBuiltinExpr *)node, out_tid);
    }

    if (node->kind == SYNTAX_KIND_CALL_EXPR) {
        return check_call_internal(ctx, fn_ctx, (const SyntaxCallExpr *)node, allow_void_or_never, NULL, out_tid);
    }

    if (node->kind == SYNTAX_KIND_UNARY_EXPR) {
        const SyntaxUnaryExpr *ue = (const SyntaxUnaryExpr *)node;
        /* Unary '-' directly on signed integer literal merges sign before range check */
        if (ue->op == SYNTAX_OPERATOR_NEGATIVE && ue->operand->kind == SYNTAX_KIND_INTEGER_LITERAL_EXPR) {
            const SyntaxIntegerLiteralExpr *il = (const SyntaxIntegerLiteralExpr *)ue->operand;
            SemanticTypeId tid = SEMANTIC_INVALID_ID;
            uint64_t bits = 0;
            if (sema_parse_int_literal(ctx, il->raw_value, true, &tid, &bits)) {
                *out_tid = tid;
                if (fn_ctx->is_def_check) return NULL;
                SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_CONST, tid, node->span);
                e->data.const_val.kind = SEMANTIC_CONST_INT;
                e->data.const_val.type_id = tid;
                e->data.const_val.data.int_bits = bits;
                return e;
            }
            if (sema_type_is_signed_int(ctx, tid)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
                return NULL;
            }
        }

        SemanticTypeId op_tid = SEMANTIC_INVALID_ID;
        const SemanticExpr *op = sema_check_expr(ctx, fn_ctx, ue->operand, &op_tid, false);
        if (!sema_tid_is_valid(op_tid)) return NULL;

        if (ue->op == SYNTAX_OPERATOR_DEREFERENCE) {
            SyntaxReferenceModifier mod;
            SemanticTypeId ptid = SEMANTIC_INVALID_ID;
            if (!unpack_ref(ctx, op_tid, &mod, &ptid)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
                return NULL;
            }
            if (mod != SYNTAX_REFERENCE_MODIFIER_READWRITE && mod != SYNTAX_REFERENCE_MODIFIER_READONLY) {
                sema_emit_error(ctx, SEMANTIC_ERROR_REFERENCE_PERMISSION_DENIED, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
                return NULL;
            }
            if (!sema_type_is_complete(ctx, ptid)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
                return NULL;
            }
            *out_tid = ptid;
        } else if (ue->op == SYNTAX_OPERATOR_NEGATIVE) {
            if (!sema_type_is_signed_int(ctx, op_tid) && !sema_type_is_float(ctx, op_tid)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
                return NULL;
            }
            *out_tid = op_tid;
        } else if (ue->op == SYNTAX_OPERATOR_LOGICAL_NOT) {
            if (op_tid != ctx->core_types.type_bool) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
                return NULL;
            }
            *out_tid = ctx->core_types.type_bool;
        } else if (ue->op == SYNTAX_OPERATOR_BITWISE_NOT) {
            const SemanticType *ot = sema_get_type(ctx, op_tid);
            if (!sema_type_is_integer(ctx, op_tid) && (ot == NULL || ot->kind != SEMANTIC_TYPE_ENUM)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
                return NULL;
            }
            *out_tid = op_tid;
        } else {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
            return NULL;
        }

        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_UNARY, *out_tid, node->span);
        e->data.unary.op = ue->op;
        e->data.unary.op_span = ue->header.span;
        e->data.unary.operand = op;
        return e;
    }

    if (node->kind == SYNTAX_KIND_BINARY_EXPR) {
        const SyntaxBinaryExpr *be = (const SyntaxBinaryExpr *)node;
        SemanticTypeId ltid = SEMANTIC_INVALID_ID;
        SemanticTypeId rtid = SEMANTIC_INVALID_ID;
        const SemanticExpr *lexpr = sema_check_expr(ctx, fn_ctx, be->left, &ltid, false);
        const SemanticExpr *rexpr = sema_check_expr(ctx, fn_ctx, be->right, &rtid, false);
        if (!sema_tid_is_valid(ltid) || !sema_tid_is_valid(rtid)) return NULL;

        bool def_mode = fn_ctx->is_def_check;
        if (be->op == SYNTAX_OPERATOR_LOGICAL_AND || be->op == SYNTAX_OPERATOR_LOGICAL_OR) {
            if (ltid != ctx->core_types.type_bool || rtid != ctx->core_types.type_bool) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->op_span);
                return NULL;
            }
            *out_tid = ctx->core_types.type_bool;
        } else if (be->op == SYNTAX_OPERATOR_SHIFT_LEFT || be->op == SYNTAX_OPERATOR_SHIFT_RIGHT) {
            if (!sema_type_is_integer(ctx, ltid) || rtid != ctx->core_types.type_usize) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->op_span);
                return NULL;
            }
            *out_tid = ltid;
        } else if (be->op == SYNTAX_OPERATOR_EQUAL || be->op == SYNTAX_OPERATOR_NOT_EQUAL) {
            SyntaxReferenceModifier lm, rm;
            SemanticTypeId lp, rp;
            const SemanticTypeId *fp;
            size_t fpc;
            SemanticCallConv fcc;
            SemanticReturnKind frk;
            SemanticTypeId frt;
            bool ok = false;
            if (unpack_ref(ctx, ltid, &lm, &lp) && unpack_ref(ctx, rtid, &rm, &rp)) {
                ok = sema_types_equal(ctx, lp, rp, def_mode);
            } else if (unpack_func(ctx, ltid, &fp, &fpc, &fcc, &frk, &frt) &&
                       sema_types_equal(ctx, ltid, rtid, def_mode)) {
                ok = true;
            } else if (sema_types_equal(ctx, ltid, rtid, def_mode)) {
                const SemanticType *lt = sema_get_type(ctx, ltid);
                if (lt != NULL && (lt->kind == SEMANTIC_TYPE_BOOL || lt->kind == SEMANTIC_TYPE_ENUM ||
                                   sema_type_is_integer(ctx, ltid) || sema_type_is_float(ctx, ltid))) {
                    ok = true;
                }
            }
            if (!ok) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->op_span);
                return NULL;
            }
            *out_tid = ctx->core_types.type_bool;
        } else if (be->op == SYNTAX_OPERATOR_LESS || be->op == SYNTAX_OPERATOR_LESS_EQUAL ||
                   be->op == SYNTAX_OPERATOR_GREATER || be->op == SYNTAX_OPERATOR_GREATER_EQUAL) {
            if (!sema_types_equal(ctx, ltid, rtid, def_mode) ||
                (!sema_type_is_integer(ctx, ltid) && !sema_type_is_float(ctx, ltid))) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->op_span);
                return NULL;
            }
            *out_tid = ctx->core_types.type_bool;
        } else if (be->op == SYNTAX_OPERATOR_ADD || be->op == SYNTAX_OPERATOR_SUBTRACT ||
                   be->op == SYNTAX_OPERATOR_MULTIPLY || be->op == SYNTAX_OPERATOR_DIVIDE) {
            if (!sema_types_equal(ctx, ltid, rtid, def_mode) ||
                (!sema_type_is_integer(ctx, ltid) && !sema_type_is_float(ctx, ltid))) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->op_span);
                return NULL;
            }
            *out_tid = ltid;
        } else if (be->op == SYNTAX_OPERATOR_REMAINDER) {
            if (!sema_types_equal(ctx, ltid, rtid, def_mode) || !sema_type_is_integer(ctx, ltid)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->op_span);
                return NULL;
            }
            *out_tid = ltid;
        } else if (be->op == SYNTAX_OPERATOR_BITWISE_AND || be->op == SYNTAX_OPERATOR_BITWISE_OR ||
                   be->op == SYNTAX_OPERATOR_BITWISE_XOR) {
            const SemanticType *lt = sema_get_type(ctx, ltid);
            if (!sema_types_equal(ctx, ltid, rtid, def_mode) ||
                (!sema_type_is_integer(ctx, ltid) && (lt == NULL || lt->kind != SEMANTIC_TYPE_ENUM))) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->op_span);
                return NULL;
            }
            *out_tid = ltid;
        } else {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, be->op_span);
            return NULL;
        }

        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_BINARY, *out_tid, node->span);
        e->data.binary.op = be->op;
        e->data.binary.op_span = be->op_span;
        e->data.binary.left = lexpr;
        e->data.binary.right = rexpr;
        return e;
    }

    if (node->kind == SYNTAX_KIND_DOT_EXPR) {
        const SyntaxDotExpr *de = (const SyntaxDotExpr *)node;
        SemanticTypeId btid = SEMANTIC_INVALID_ID;
        const SemanticExpr *base = sema_check_expr(ctx, fn_ctx, de->expression, &btid, false);
        if (!sema_tid_is_valid(btid)) return NULL;

        SyntaxReferenceModifier rmod = SYNTAX_REFERENCE_MODIFIER_READWRITE;
        SemanticTypeId record_tid = btid;
        bool is_ref = unpack_ref(ctx, btid, &rmod, &record_tid);

        if (is_record_type_any(ctx, record_tid, NULL) && !sema_type_is_complete(ctx, record_tid)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, de->member->header.span);
            return NULL;
        }
        uint32_t fidx = 0;
        SemanticTypeId ftid = SEMANTIC_INVALID_ID;
        if (!sema_lookup_record_field(ctx, record_tid, de->member->value, &fidx, &ftid, NULL, NULL)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, de->member->header.span);
            return NULL;
        }
        if (!sema_field_visible_from(ctx, record_tid, fidx, fn_ctx->project_id)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, de->member->header.span);
            return NULL;
        }
        *out_tid = is_ref ? sema_intern_ref(ctx, rmod, ftid) : ftid;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_FIELD_ACCESS, *out_tid, node->span);
        e->data.field_access.base = base;
        e->data.field_access.field_index = fidx;
        e->data.field_access.is_ref_projection = is_ref;
        e->data.field_access.op_span = de->member->header.span;
        return e;
    }

    if (node->kind == SYNTAX_KIND_INDEX_EXPR) {
        const SyntaxIndexExpr *ie = (const SyntaxIndexExpr *)node;
        SemanticTypeId btid = SEMANTIC_INVALID_ID;
        SemanticTypeId itid = SEMANTIC_INVALID_ID;
        const SemanticExpr *base = sema_check_expr(ctx, fn_ctx, ie->expression, &btid, false);
        const SemanticExpr *idx_expr = sema_check_expr(ctx, fn_ctx, ie->index, &itid, false);
        if (!sema_tid_is_valid(btid) || !sema_tid_is_valid(itid)) return NULL;

        SyntaxReferenceModifier rmod = SYNTAX_REFERENCE_MODIFIER_READWRITE;
        SemanticTypeId arr_tid = btid;
        bool is_ref = unpack_ref(ctx, btid, &rmod, &arr_tid);
        SemanticTypeId elem_tid = SEMANTIC_INVALID_ID;
        bool has_len = false;
        uint64_t len = 0;
        if (!unpack_array(ctx, arr_tid, &elem_tid, &has_len, &len)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_NOT_INDEXABLE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, ie->op_span);
            return NULL;
        }
        if (itid != ctx->core_types.type_usize) {
            sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, ie->index->span);
            return NULL;
        }
        *out_tid = is_ref ? sema_intern_ref(ctx, rmod, elem_tid) : elem_tid;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_INDEX, *out_tid, node->span);
        e->data.index_expr.base = base;
        e->data.index_expr.index = idx_expr;
        e->data.index_expr.is_ref_projection = is_ref;
        e->data.index_expr.op_span = ie->op_span;
        return e;
    }

    if (node->kind == SYNTAX_KIND_IS_EXPR || node->kind == SYNTAX_KIND_AS_EXPR) {
        bool is_is = (node->kind == SYNTAX_KIND_IS_EXPR);
        const SyntaxNode *lhs_node = is_is ? ((const SyntaxIsExpr *)node)->expression : ((const SyntaxAsExpr *)node)->expression;
        const SyntaxNamed *target = is_is ? ((const SyntaxIsExpr *)node)->target : ((const SyntaxAsExpr *)node)->target;
        Span op_span = is_is ? ((const SyntaxIsExpr *)node)->op_span : ((const SyntaxAsExpr *)node)->op_span;

        SemanticTypeId ltid = SEMANTIC_INVALID_ID;
        const SemanticExpr *lexpr = sema_check_expr(ctx, fn_ctx, lhs_node, &ltid, false);
        if (!sema_tid_is_valid(ltid)) return NULL;

        if (!is_variant_type_any(ctx, ltid) || target->segments.count < 2) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_IS_OR_AS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, op_span);
            return NULL;
        }
        SyntaxNamed pref = *target;
        pref.segments.count = target->segments.count - 1;
        SemanticTypeId target_vtid = sema_resolve_type(
            ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx->source,
            &pref.header, false, fn_ctx->subst, fn_ctx
        );
        if (!sema_tid_is_valid(target_vtid)) return NULL;
        if (!sema_types_equal(ctx, target_vtid, ltid, fn_ctx->is_def_check)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_IS_OR_AS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, target->header.span);
            return NULL;
        }
        const SyntaxNameSegment *last = (const SyntaxNameSegment *)target->segments.data[target->segments.count - 1];
        if (last->generic_arguments.count > 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_IS_OR_AS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, last->header.span);
            return NULL;
        }
        uint32_t cidx = 0;
        SemanticTypeId ptid = SEMANTIC_INVALID_ID;
        if (!sema_lookup_variant_case(ctx, ltid, last->identifier->value, &cidx, &ptid, NULL)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, last->header.span);
            return NULL;
        }
        if (!is_is && !sema_tid_is_valid(ptid)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_IS_OR_AS, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, op_span);
            return NULL;
        }
        *out_tid = is_is ? ctx->core_types.type_bool : ptid;
        if (fn_ctx->is_def_check) return NULL;
        SemanticExpr *e = alloc_expr(
            ctx, fn_ctx, is_is ? SEMANTIC_EXPR_VARIANT_IS : SEMANTIC_EXPR_VARIANT_AS, *out_tid, node->span
        );
        e->data.variant_op.base = lexpr;
        e->data.variant_op.case_index = cidx;
        e->data.variant_op.op_span = op_span;
        return e;
    }

    if (node->kind == SYNTAX_KIND_COMPOSITE_LITERAL_EXPR) {
        const SyntaxCompositeLiteralExpr *cl = (const SyntaxCompositeLiteralExpr *)node;
        if (cl->elements.count == 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
            return NULL;
        }

        /* 1. Try Variant::Case{ payload } */
        if (cl->type->kind == SYNTAX_KIND_NAMED) {
            const SyntaxNamed *tn = (const SyntaxNamed *)cl->type;
            if (tn->segments.count >= 2) {
                SyntaxNamed pref = *tn;
                pref.segments.count = tn->segments.count - 1;
                size_t saved_errs = ctx->error_count;
                size_t saved_diags = ctx->diagnostics.count;
                SemanticTypeId vtid = sema_resolve_type(
                    ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx->source,
                    &pref.header, false, fn_ctx->subst, fn_ctx
                );
                if (sema_tid_is_valid(vtid) && is_variant_type_any(ctx, vtid)) {
                    const SyntaxNameSegment *cseg = (const SyntaxNameSegment *)tn->segments.data[tn->segments.count - 1];
                    uint32_t cidx = 0;
                    SemanticTypeId ptid = SEMANTIC_INVALID_ID;
                    if (cl->elements.data[0]->kind == SYNTAX_KIND_NAMED_ELEMENT ||
                        cseg->generic_arguments.count > 0 ||
                        !sema_lookup_variant_case(ctx, vtid, cseg->identifier->value, &cidx, &ptid, NULL) ||
                        !sema_tid_is_valid(ptid) || cl->elements.count != 1) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
                        return NULL;
                    }
                    SemanticTypeId pv_tid = SEMANTIC_INVALID_ID;
                    const SemanticExpr *pv = sema_check_expr(ctx, fn_ctx, cl->elements.data[0], &pv_tid, false);
                    if (!sema_tid_is_valid(pv_tid)) return NULL;
                    const SemanticExpr *coerced = sema_coerce_expr(ctx, fn_ctx, pv, pv_tid, ptid, cl->elements.data[0]->span);
                    if (!sema_type_assignable(ctx, pv_tid, ptid, fn_ctx->is_def_check)) return NULL;
                    *out_tid = vtid;
                    if (fn_ctx->is_def_check) return NULL;
                    SemanticCompositeItem *items = (SemanticCompositeItem *)ae_arena_alloc(
                        ctx->result_arena, sizeof(SemanticCompositeItem), _Alignof(SemanticCompositeItem)
                    );
                    items[0].target_index = 0;
                    items[0].value = coerced;
                    SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_COMPOSITE, vtid, node->span);
                    e->data.composite.variant_case_index = cidx;
                    e->data.composite.items = ae_semantic_comp_item_slice_make(items, 1);
                    return e;
                }
                ctx->error_count = saved_errs;
                ctx->diagnostics.count = saved_diags;
            }
        }

        SemanticTypeId tid = sema_resolve_type(
            ctx, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->ns, fn_ctx->source,
            cl->type, false, fn_ctx->subst, fn_ctx
        );
        if (!sema_tid_is_valid(tid)) return NULL;

        /* 2. Struct or Union */
        bool is_union = false;
        if (is_record_type_any(ctx, tid, &is_union)) {
            if (is_union) {
                if (cl->elements.count != 1 || cl->elements.data[0]->kind != SYNTAX_KIND_NAMED_ELEMENT) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
                    return NULL;
                }
                const SyntaxNamedElement *ne = (const SyntaxNamedElement *)cl->elements.data[0];
                uint32_t fidx = 0;
                SemanticTypeId ftid = SEMANTIC_INVALID_ID;
                if (!sema_lookup_record_field(ctx, tid, ne->name->value, &fidx, &ftid, NULL, NULL)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, ne->name->header.span);
                    return NULL;
                }
                if (!sema_field_visible_from(ctx, tid, fidx, fn_ctx->project_id)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, ne->name->header.span);
                    return NULL;
                }
                SemanticTypeId vtid = SEMANTIC_INVALID_ID;
                const SemanticExpr *ve = sema_check_expr(ctx, fn_ctx, ne->value, &vtid, false);
                if (!sema_tid_is_valid(vtid)) return NULL;
                const SemanticExpr *coerced = sema_coerce_expr(ctx, fn_ctx, ve, vtid, ftid, ne->value->span);
                if (!sema_type_assignable(ctx, vtid, ftid, fn_ctx->is_def_check)) return NULL;
                *out_tid = tid;
                if (fn_ctx->is_def_check) return NULL;
                SemanticCompositeItem *items = (SemanticCompositeItem *)ae_arena_alloc(
                    ctx->result_arena, sizeof(SemanticCompositeItem), _Alignof(SemanticCompositeItem)
                );
                items[0].target_index = fidx;
                items[0].value = coerced;
                SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_COMPOSITE, tid, node->span);
                e->data.composite.items = ae_semantic_comp_item_slice_make(items, 1);
                return e;
            }

            /* Struct: determine field count (works for concrete and symbolic GENERIC_APP) */
            size_t fc = 0;
            if (sema_tid_is_symbolic(tid)) {
                const SemaSymType *st = sema_get_sym_type(ctx, tid);
                fc = ((const SyntaxStructDecl *)st->data.generic_app.template_sym->ast_decl)->fields.count;
            } else {
                fc = sema_get_type(ctx, tid)->data.record.fields.count;
            }
            if (cl->elements.count != fc) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
                return NULL;
            }
            for (size_t i = 0; i < fc; ++i) {
                if (!sema_field_visible_from(ctx, tid, i, fn_ctx->project_id)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
                    return NULL;
                }
            }
            bool *seen = (bool *)ae_arena_calloc(ctx->scratch, fc, sizeof(bool));
            SemanticCompositeItem *items = NULL;
            if (!fn_ctx->is_def_check) {
                items = (SemanticCompositeItem *)ae_arena_calloc(ctx->result_arena, fc, sizeof(SemanticCompositeItem));
            }
            bool all_ok = true;
            for (size_t i = 0; i < cl->elements.count; ++i) {
                if (cl->elements.data[i]->kind != SYNTAX_KIND_NAMED_ELEMENT) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, cl->elements.data[i]->span);
                    return NULL;
                }
                const SyntaxNamedElement *ne = (const SyntaxNamedElement *)cl->elements.data[i];
                uint32_t fidx = 0;
                SemanticTypeId ftid = SEMANTIC_INVALID_ID;
                if (!sema_lookup_record_field(ctx, tid, ne->name->value, &fidx, &ftid, NULL, NULL) || seen[fidx]) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, ne->header.span);
                    all_ok = false;
                    continue;
                }
                seen[fidx] = true;
                SemanticTypeId vtid = SEMANTIC_INVALID_ID;
                const SemanticExpr *ve = sema_check_expr(ctx, fn_ctx, ne->value, &vtid, false);
                if (!sema_tid_is_valid(vtid)) {
                    all_ok = false;
                    continue;
                }
                const SemanticExpr *coerced = sema_coerce_expr(ctx, fn_ctx, ve, vtid, ftid, ne->value->span);
                if (!sema_type_assignable(ctx, vtid, ftid, fn_ctx->is_def_check)) {
                    all_ok = false;
                    continue;
                }
                /* Preserves exact source evaluation order */
                if (items != NULL) {
                    items[i].target_index = fidx;
                    items[i].value = coerced;
                }
            }
            if (!all_ok) return NULL;
            *out_tid = tid;
            if (fn_ctx->is_def_check) return NULL;
            SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_COMPOSITE, tid, node->span);
            e->data.composite.items = ae_semantic_comp_item_slice_make(items, fc);
            return e;
        }

        /* 3. Array [N]T */
        SemanticTypeId elem_tid = SEMANTIC_INVALID_ID;
        bool has_len = false;
        uint64_t len = 0;
        if (unpack_array(ctx, tid, &elem_tid, &has_len, &len)) {
            if (!has_len || cl->elements.count != len) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
                return NULL;
            }
            SemanticCompositeItem *items = NULL;
            if (!fn_ctx->is_def_check) {
                items = (SemanticCompositeItem *)ae_arena_calloc(ctx->result_arena, cl->elements.count, sizeof(SemanticCompositeItem));
            }
            bool all_ok = true;
            for (size_t i = 0; i < cl->elements.count; ++i) {
                if (cl->elements.data[i]->kind == SYNTAX_KIND_NAMED_ELEMENT) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, cl->elements.data[i]->span);
                    return NULL;
                }
                SemanticTypeId vtid = SEMANTIC_INVALID_ID;
                const SemanticExpr *ve = sema_check_expr(ctx, fn_ctx, cl->elements.data[i], &vtid, false);
                if (!sema_tid_is_valid(vtid)) {
                    all_ok = false;
                    continue;
                }
                const SemanticExpr *coerced = sema_coerce_expr(ctx, fn_ctx, ve, vtid, elem_tid, cl->elements.data[i]->span);
                if (!sema_type_assignable(ctx, vtid, elem_tid, fn_ctx->is_def_check)) {
                    all_ok = false;
                    continue;
                }
                if (items != NULL) {
                    items[i].target_index = (uint32_t)i;
                    items[i].value = coerced;
                }
            }
            if (!all_ok) return NULL;
            *out_tid = tid;
            if (fn_ctx->is_def_check) return NULL;
            SemanticExpr *e = alloc_expr(ctx, fn_ctx, SEMANTIC_EXPR_COMPOSITE, tid, node->span);
            e->data.composite.items = ae_semantic_comp_item_slice_make(items, cl->elements.count);
            return e;
        }

        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
        return NULL;
    }

    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, fn_ctx->project_id, fn_ctx->unit_index, fn_ctx->source, node->span);
    return NULL;
}
