#include "sema_internal.h"

#include <string.h>

static uint64_t align_up_u64(uint64_t value, uint64_t align, bool *overflow) {
    if (align <= 1u) {
        return value;
    }
    uint64_t rem = value % align;
    if (rem == 0u) {
        return value;
    }
    uint64_t add = align - rem;
    if (value > UINT64_MAX - add) {
        *overflow = true;
        return 0;
    }
    return value + add;
}

static bool is_power_of_two_u64(uint64_t x) {
    return x != 0u && (x & (x - 1u)) == 0u;
}

static SemaSymbol *resolve_type_named_symbol(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxNamed *named,
    const SemaTypeSubst *subst,
    SemaFnCtx *fn_ctx,
    SemanticTypeId *out_param_tid
) {
    *out_param_tid = SEMANTIC_INVALID_ID;
    const SyntaxNameSegment *first = (const SyntaxNameSegment *)named->segments.data[0];

    SemaSymbol *sym = NULL;
    SemaNamespace *cur_ns = NULL;
    SemanticTypeId param_tid = SEMANTIC_INVALID_ID;
    bool is_const_param = false;
    SemaLocalEntry *local = NULL;

    /* Check subst directly when fn_ctx is NULL */
    if (fn_ctx == NULL && subst != NULL) {
        for (size_t i = 0; i < subst->count; ++i) {
            if (ae_string_view_equal(subst->param_names[i], first->identifier->value)) {
                if (subst->args[i].is_const) {
                    is_const_param = true;
                } else {
                    param_tid = subst->args[i].type_id;
                }
                break;
            }
        }
    }

    if (!sema_tid_is_valid(param_tid) && !is_const_param) {
        if (!sema_resolve_named_head(
                ctx, project_id, ns, fn_ctx, first->identifier->value, named->segments.count > 1,
                &sym, &cur_ns, &param_tid, &is_const_param, NULL, NULL, &local
            )) {
            sema_emit_error(ctx, SEMANTIC_ERROR_UNRESOLVED_NAME, project_id, unit_index, source, first->identifier->header.span);
            return NULL;
        }
    }

    if (local != NULL || is_const_param) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_TYPE_EXPRESSION, project_id, unit_index, source, named->header.span);
        return NULL;
    }
    if (sema_tid_is_valid(param_tid)) {
        if (named->segments.count > 1 || first->generic_arguments.count > 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_TYPE_EXPRESSION, project_id, unit_index, source, named->header.span);
            return NULL;
        }
        *out_param_tid = param_tid;
        return NULL;
    }

    if (named->segments.count == 1) {
        if (cur_ns != NULL) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_TYPE_EXPRESSION, project_id, unit_index, source, named->header.span);
            return NULL;
        }
        if (sym == NULL || sym->kind != SEMA_SYM_TYPE) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_TYPE_EXPRESSION, project_id, unit_index, source, named->header.span);
            return NULL;
        }
        if (!sema_symbol_visible_from(sym, project_id)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, project_id, unit_index, source, named->header.span);
            return NULL;
        }
        return sym;
    }

    /* Multi-segment path: first segment must be namespace */
    if (cur_ns == NULL || first->generic_arguments.count > 0) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_TYPE_EXPRESSION, project_id, unit_index, source, first->header.span);
        return NULL;
    }
    for (size_t i = 1; i + 1 < named->segments.count; ++i) {
        const SyntaxNameSegment *seg = (const SyntaxNameSegment *)named->segments.data[i];
        if (seg->generic_arguments.count > 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_TYPE_EXPRESSION, project_id, unit_index, source, seg->header.span);
            return NULL;
        }
        SemaNamespace *next = sema_lookup_child_ns(cur_ns, seg->identifier->value);
        if (next == NULL) {
            sema_emit_error(ctx, SEMANTIC_ERROR_UNRESOLVED_NAME, project_id, unit_index, source, seg->identifier->header.span);
            return NULL;
        }
        if (next->project_id != project_id && !next->has_public_descendant) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, project_id, unit_index, source, seg->identifier->header.span);
            return NULL;
        }
        cur_ns = next;
    }
    const SyntaxNameSegment *last = (const SyntaxNameSegment *)named->segments.data[named->segments.count - 1];
    SemaSymbol *target = sema_lookup_in_ns(cur_ns, last->identifier->value);
    if (target == NULL) {
        sema_emit_error(ctx, SEMANTIC_ERROR_UNRESOLVED_NAME, project_id, unit_index, source, last->identifier->header.span);
        return NULL;
    }
    if (!sema_symbol_visible_from(target, project_id)) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, project_id, unit_index, source, last->identifier->header.span);
        return NULL;
    }
    if (target->kind != SEMA_SYM_TYPE) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_TYPE_EXPRESSION, project_id, unit_index, source, last->header.span);
        return NULL;
    }
    return target;
}

SemanticTypeId sema_resolve_type(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxNode *node,
    bool allow_incomplete,
    const SemaTypeSubst *subst,
    SemaFnCtx *fn_ctx
) {
    if (node == NULL) return SEMANTIC_INVALID_ID;
    if (node->kind == SYNTAX_KIND_PARENTHESIZED_EXPR) {
        sema_emit_error(ctx, SEMANTIC_ERROR_PARENTHESIZED_TYPE_ARGUMENT, project_id, unit_index, source, node->span);
        return SEMANTIC_INVALID_ID;
    }

    if (node->kind == SYNTAX_KIND_REFERENCE_TYPE) {
        const SyntaxReferenceType *rt = (const SyntaxReferenceType *)node;
        ctx->ref_type_depth += 1;
        SemanticTypeId inner = sema_resolve_type(
            ctx, project_id, unit_index, ns, source, rt->referenced_type, true, subst, fn_ctx
        );
        ctx->ref_type_depth -= 1;
        if (!sema_tid_is_valid(inner)) return SEMANTIC_INVALID_ID;
        return sema_intern_ref(ctx, rt->modifier, inner);
    }

    if (node->kind == SYNTAX_KIND_FUNC_TYPE) {
        const SyntaxFuncType *ft = (const SyntaxFuncType *)node;
        SemanticCallConv cc = SEMANTIC_CALL_CONV_DEFAULT;
        if (!sema_parse_call_conv(ctx, project_id, unit_index, source, ft->calling_convention, &cc)) {
            return SEMANTIC_INVALID_ID;
        }
        SemanticTypeId *ptids = NULL;
        size_t pcount = ft->parameter_types.count;
        if (pcount > 0) {
            ptids = (SemanticTypeId *)ae_arena_alloc(ctx->scratch, pcount * sizeof(SemanticTypeId), _Alignof(SemanticTypeId));
            for (size_t i = 0; i < pcount; ++i) {
                ctx->ref_type_depth += 1;
                ptids[i] = sema_resolve_type(
                    ctx, project_id, unit_index, ns, source, ft->parameter_types.data[i], false, subst, fn_ctx
                );
                ctx->ref_type_depth -= 1;
                if (!sema_tid_is_valid(ptids[i])) return SEMANTIC_INVALID_ID;
            }
        }
        SemanticReturnKind rk = SEMANTIC_RETURN_NONE;
        SemanticTypeId rtid = SEMANTIC_INVALID_ID;
        if (ft->return_kind == SYNTAX_RETURN_NEVER) {
            rk = SEMANTIC_RETURN_NEVER;
        } else if (ft->return_kind == SYNTAX_RETURN_TYPE) {
            rk = SEMANTIC_RETURN_VALUE;
            ctx->ref_type_depth += 1;
            rtid = sema_resolve_type(
                ctx, project_id, unit_index, ns, source, ft->return_type, false, subst, fn_ctx
            );
            ctx->ref_type_depth -= 1;
            if (!sema_tid_is_valid(rtid)) return SEMANTIC_INVALID_ID;
        }
        SemanticTypeId fid = sema_intern_func(ctx, ptids, pcount, cc, rk, rtid);
        if (sema_tid_is_valid(fid) && cc != SEMANTIC_CALL_CONV_DEFAULT) {
            if (!ctx->stage2_layouts_done && !sema_tid_is_symbolic(fid)) {
                SemaPendingCAbiCheck item = {fid, project_id, unit_index, source, node->span};
                sema_pending_cabi_vec_push(&ctx->pending_cabi, item);
            } else if (!sema_check_c_abi_func_type(ctx, project_id, unit_index, source, node->span, fid)) {
                return SEMANTIC_INVALID_ID;
            }
        }
        return fid;
    }

    if (node->kind == SYNTAX_KIND_NAMED) {
        const SyntaxNamed *named = (const SyntaxNamed *)node;
        SemanticTypeId param_tid = SEMANTIC_INVALID_ID;
        SemaSymbol *sym = resolve_type_named_symbol(
            ctx, project_id, unit_index, ns, source, named, subst, fn_ctx, &param_tid
        );
        if (sema_tid_is_valid(param_tid)) {
            return param_tid;
        }
        if (sym == NULL) return SEMANTIC_INVALID_ID;

        const SyntaxNameSegment *last = (const SyntaxNameSegment *)named->segments.data[named->segments.count - 1];
        if (!sym->is_generic) {
            if (last->generic_arguments.count > 0) {
                sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, project_id, unit_index, source, last->header.span);
                return SEMANTIC_INVALID_ID;
            }
            if (!allow_incomplete && !sema_type_is_complete(ctx, sym->type_id)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, project_id, unit_index, source, node->span);
                return SEMANTIC_INVALID_ID;
            }
            return sym->type_id;
        }

        /* Generic nominal type */
        SyntaxNodeSlice gparams = {NULL, 0};
        if (sym->ast_decl->kind == SYNTAX_KIND_STRUCT_DECL) {
            gparams = ((const SyntaxStructDecl *)sym->ast_decl)->generic_parameters;
        } else if (sym->ast_decl->kind == SYNTAX_KIND_UNION_DECL) {
            gparams = ((const SyntaxUnionDecl *)sym->ast_decl)->generic_parameters;
        } else if (sym->ast_decl->kind == SYNTAX_KIND_VARIANT_DECL) {
            gparams = ((const SyntaxVariantDecl *)sym->ast_decl)->generic_parameters;
        }
        if (last->generic_arguments.count == 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_UNINSTANTIATED_GENERIC, project_id, unit_index, source, last->header.span);
            return SEMANTIC_INVALID_ID;
        }
        SemaGenericArg *args = (SemaGenericArg *)ae_arena_calloc(ctx->scratch, gparams.count, sizeof(SemaGenericArg));
        bool any_sym = false;
        if (!sema_resolve_generic_args_list(
                ctx, project_id, unit_index, ns, source, last->header.span,
                gparams, last->generic_arguments, subst, fn_ctx, args, &any_sym
            )) {
            return SEMANTIC_INVALID_ID;
        }
        SemanticTypeId res = SEMANTIC_INVALID_ID;
        if (any_sym) {
            res = sema_intern_sym_generic_app(ctx, sym, args, gparams.count);
        } else {
            res = sema_instantiate_generic_type(
                ctx, sym, args, gparams.count, project_id, unit_index, source, node->span
            );
        }
        if (sema_tid_is_valid(res) && !allow_incomplete && !sema_type_is_complete(ctx, res)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, project_id, unit_index, source, node->span);
            return SEMANTIC_INVALID_ID;
        }
        return res;
    }

    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_TYPE_EXPRESSION, project_id, unit_index, source, node->span);
    return SEMANTIC_INVALID_ID;
}

static bool eval_explicit_align(
    SemaContext *ctx,
    SemaSymbol *sym,
    uint64_t *out_align
) {
    *out_align = 1u;
    if (!sym->anns.has_align) return true;
    if (sym->anns.explicit_align != 0u) {
        *out_align = sym->anns.explicit_align;
        return true;
    }
    /* @align must not depend on current decl's generic params -> pass NULL subst */
    uint64_t val = 0;
    if (!sema_eval_usize_const(
            ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
            sym->anns.align_expr, NULL, NULL, &val, NULL
        )) {
        return false;
    }
    uint64_t spec_max = UINT64_C(1) << 29;
    if (!is_power_of_two_u64(val) || val > spec_max || val > ctx->target.max_align) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ALIGN_VALUE, sym->project_id, sym->unit_index, sym->source, sym->anns.align_span);
        return false;
    }
    sym->anns.explicit_align = val;
    *out_align = val;
    return true;
}

bool sema_ensure_type_layout_ready(
    SemaContext *ctx,
    SemanticTypeId tid,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const Source *use_source,
    Span use_span
) {
    if (!sema_tid_is_valid(tid) || sema_tid_is_symbolic(tid)) return true;
    const SemanticType *t = sema_get_type(ctx, tid);
    if (t == NULL) return false;
    if (t->size > 0u) return true;
    if (!t->is_complete) return false;
    uint32_t gidx = UINT32_MAX;
    SemaSymbol *sym = sema_type_origin_sym(ctx, tid, &gidx);
    if (sym == NULL) return t->size > 0u;
    if (gidx == UINT32_MAX) {
        return sema_compute_non_generic_type_layout(ctx, sym);
    }
    return sema_compute_generic_inst_layout(ctx, gidx, use_project_id, use_unit_index, use_source, use_span);
}

static bool ensure_concrete_layout(
    SemaContext *ctx,
    SemanticTypeId tid,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const Source *use_source,
    Span use_span
) {
    return sema_ensure_type_layout_ready(ctx, tid, use_project_id, use_unit_index, use_source, use_span);
}

static bool compute_record_or_variant_layout(
    SemaContext *ctx,
    SemaSymbol *sym,
    SemanticTypeId tid,
    const SemaTypeSubst *subst,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const Source *use_source,
    Span use_span
) {
    const SyntaxNode *decl = sym->ast_decl;
    uint64_t explicit_align = 1u;
    if ((decl->kind == SYNTAX_KIND_STRUCT_DECL || decl->kind == SYNTAX_KIND_UNION_DECL) &&
        !eval_explicit_align(ctx, sym, &explicit_align)) {
        return false;
    }

    if (decl->kind == SYNTAX_KIND_STRUCT_DECL) {
        const SyntaxStructDecl *sd = (const SyntaxStructDecl *)decl;
        if (!sd->has_body) {
            /* Incomplete struct (size=0, align=0, is_complete=false) */
            return true;
        }
        size_t n = sd->fields.count;
        SemanticFieldLayout *fl = (SemanticFieldLayout *)ae_arena_calloc(ctx->result_arena, n, sizeof(SemanticFieldLayout));
        SemaVisibility *fvis = NULL;
        if (subst == NULL && sym->field_vis == NULL && n > 0) {
            fvis = (SemaVisibility *)ae_arena_calloc(ctx->scratch, n, sizeof(SemaVisibility));
            sym->field_vis = fvis;
            sym->field_vis_count = n;
        }

        uint64_t offset = 0;
        uint64_t max_align = 1;
        bool overflow = false;
        for (size_t i = 0; i < n; ++i) {
            const SyntaxField *f = (const SyntaxField *)sd->fields.data[i];
            for (size_t j = 0; j < i; ++j) {
                if (ae_string_view_equal(f->name->value, fl[j].name)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_MEMBER_NAME, sym->project_id, sym->unit_index, sym->source, f->name->header.span);
                    return false;
                }
            }
            if (fvis != NULL) {
                SemaParsedAnnotations fanns;
                (void)sema_parse_annotations(
                    ctx, sym->project_id, sym->unit_index, sym->source,
                    f->annotations, 3, false, false, sym->visibility, &fanns
                );
                if (fanns.visibility == SEMA_VIS_PUBLIC && sym->visibility == SEMA_VIS_INTERNAL) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VISIBILITY, sym->project_id, sym->unit_index, sym->source, f->name->header.span);
                }
                fvis[i] = fanns.visibility;
            }
            SemanticTypeId ftid = sema_resolve_type(
                ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
                f->type, false, subst, NULL
            );
            if (!sema_tid_is_valid(ftid)) return false;
            if (!ensure_concrete_layout(ctx, ftid, use_project_id, use_unit_index, use_source, use_span)) {
                return false;
            }
            const SemanticType *ft = sema_get_type(ctx, ftid);
            offset = align_up_u64(offset, ft->align, &overflow);
            fl[i].name = ae_string_view_clone(ctx->result_arena, f->name->value);
            fl[i].type_id = ftid;
            fl[i].offset = offset;
            if (offset > ctx->target.max_type_size || ft->size > ctx->target.max_type_size - offset) {
                overflow = true;
            } else {
                offset += ft->size;
            }
            if (ft->align > max_align) max_align = ft->align;
        }
        if (explicit_align > max_align) max_align = explicit_align;
        if (max_align > ctx->target.max_align) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ALIGN_VALUE, use_project_id, use_unit_index, use_source, use_span);
            return false;
        }
        uint64_t final_size = align_up_u64(offset, max_align, &overflow);
        if (overflow || final_size > ctx->target.max_type_size || final_size == 0u) {
            sema_emit_error(ctx, SEMANTIC_ERROR_LAYOUT_SIZE_OVERFLOW, use_project_id, use_unit_index, use_source, use_span);
            return false;
        }
        SemanticType *t = &ctx->types.data[tid];
        t->size = final_size;
        t->align = max_align;
        t->is_complete = true;
        t->data.record.fields = ae_semantic_field_layout_slice_make(fl, n);
        return true;
    }

    if (decl->kind == SYNTAX_KIND_UNION_DECL) {
        const SyntaxUnionDecl *ud = (const SyntaxUnionDecl *)decl;
        if (!ud->has_body || ud->fields.count == 0) return false;
        size_t n = ud->fields.count;
        SemanticFieldLayout *fl = (SemanticFieldLayout *)ae_arena_calloc(ctx->result_arena, n, sizeof(SemanticFieldLayout));
        SemaVisibility *fvis = NULL;
        if (subst == NULL && sym->field_vis == NULL && n > 0) {
            fvis = (SemaVisibility *)ae_arena_calloc(ctx->scratch, n, sizeof(SemaVisibility));
            sym->field_vis = fvis;
            sym->field_vis_count = n;
        }
        uint64_t max_size = 0;
        uint64_t max_align = 1;
        for (size_t i = 0; i < n; ++i) {
            const SyntaxField *f = (const SyntaxField *)ud->fields.data[i];
            for (size_t j = 0; j < i; ++j) {
                if (ae_string_view_equal(f->name->value, fl[j].name)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_MEMBER_NAME, sym->project_id, sym->unit_index, sym->source, f->name->header.span);
                    return false;
                }
            }
            if (fvis != NULL) {
                SemaParsedAnnotations fanns;
                (void)sema_parse_annotations(
                    ctx, sym->project_id, sym->unit_index, sym->source,
                    f->annotations, 3, false, false, sym->visibility, &fanns
                );
                if (fanns.visibility == SEMA_VIS_PUBLIC && sym->visibility == SEMA_VIS_INTERNAL) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VISIBILITY, sym->project_id, sym->unit_index, sym->source, f->name->header.span);
                }
                fvis[i] = fanns.visibility;
            }
            SemanticTypeId ftid = sema_resolve_type(
                ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
                f->type, false, subst, NULL
            );
            if (!sema_tid_is_valid(ftid)) return false;
            if (!ensure_concrete_layout(ctx, ftid, use_project_id, use_unit_index, use_source, use_span)) {
                return false;
            }
            const SemanticType *ft = sema_get_type(ctx, ftid);
            fl[i].name = ae_string_view_clone(ctx->result_arena, f->name->value);
            fl[i].type_id = ftid;
            fl[i].offset = 0;
            if (ft->size > max_size) max_size = ft->size;
            if (ft->align > max_align) max_align = ft->align;
        }
        if (explicit_align > max_align) max_align = explicit_align;
        if (max_align > ctx->target.max_align) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ALIGN_VALUE, use_project_id, use_unit_index, use_source, use_span);
            return false;
        }
        bool overflow = false;
        uint64_t final_size = align_up_u64(max_size, max_align, &overflow);
        if (overflow || final_size > ctx->target.max_type_size || final_size == 0u) {
            sema_emit_error(ctx, SEMANTIC_ERROR_LAYOUT_SIZE_OVERFLOW, use_project_id, use_unit_index, use_source, use_span);
            return false;
        }
        SemanticType *t = &ctx->types.data[tid];
        t->size = final_size;
        t->align = max_align;
        t->is_complete = true;
        t->data.record.fields = ae_semantic_field_layout_slice_make(fl, n);
        return true;
    }

    if (decl->kind == SYNTAX_KIND_VARIANT_DECL) {
        const SyntaxVariantDecl *vd = (const SyntaxVariantDecl *)decl;
        if (!vd->has_body || vd->cases.count == 0) return false;
        /* Tag type cannot depend on current decl's generic params */
        SemanticTypeId tag_tid = sema_resolve_type(
            ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
            vd->tag_type, false, NULL, NULL
        );
        const SemanticType *tag_t = sema_get_type(ctx, tag_tid);
        if (tag_t == NULL || (tag_t->kind != SEMANTIC_TYPE_U8 && tag_t->kind != SEMANTIC_TYPE_U16 &&
                              tag_t->kind != SEMANTIC_TYPE_U32 && tag_t->kind != SEMANTIC_TYPE_U64)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VARIANT_TAG_TYPE, sym->project_id, sym->unit_index, sym->source, vd->tag_type->span);
            return false;
        }
        /* Copy tag layout before resolving payload types, which may grow ctx->types and invalidate tag_t. */
        uint64_t tag_size = tag_t->size;
        uint64_t tag_align = tag_t->align;
        uint64_t max_tag = sema_type_int_mask(ctx, tag_tid);
        if ((uint64_t)(vd->cases.count - 1u) > max_tag) {
            sema_emit_error(ctx, SEMANTIC_ERROR_VARIANT_TAG_OVERFLOW, sym->project_id, sym->unit_index, sym->source, vd->header.span);
            return false;
        }
        size_t n = vd->cases.count;
        SemanticVariantCaseLayout *cl = (SemanticVariantCaseLayout *)ae_arena_calloc(
            ctx->result_arena, n, sizeof(SemanticVariantCaseLayout)
        );
        uint64_t payload_align = 1;
        uint64_t payload_size = 0;
        for (size_t i = 0; i < n; ++i) {
            const SyntaxVariantCase *c = (const SyntaxVariantCase *)vd->cases.data[i];
            if (c->annotations.count > 0) {
                SemaParsedAnnotations dummy;
                (void)sema_parse_annotations(
                    ctx, sym->project_id, sym->unit_index, sym->source,
                    c->annotations, 4, false, false, sym->visibility, &dummy
                );
            }
            for (size_t j = 0; j < i; ++j) {
                if (ae_string_view_equal(c->name->value, cl[j].name)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_MEMBER_NAME, sym->project_id, sym->unit_index, sym->source, c->name->header.span);
                    return false;
                }
            }
            cl[i].name = ae_string_view_clone(ctx->result_arena, c->name->value);
            cl[i].tag_value = (uint64_t)i;
            cl[i].payload_type_id = SEMANTIC_INVALID_ID;
            if (c->payload_type != NULL) {
                SemanticTypeId ptid = sema_resolve_type(
                    ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
                    c->payload_type, false, subst, NULL
                );
                if (!sema_tid_is_valid(ptid)) return false;
                if (!ensure_concrete_layout(ctx, ptid, use_project_id, use_unit_index, use_source, use_span)) {
                    return false;
                }
                const SemanticType *pt = sema_get_type(ctx, ptid);
                cl[i].payload_type_id = ptid;
                if (pt->align > payload_align) payload_align = pt->align;
                if (pt->size > payload_size) payload_size = pt->size;
            }
        }
        bool overflow = false;
        uint64_t payload_offset = align_up_u64(tag_size, payload_align, &overflow);
        uint64_t total_align = tag_align > payload_align ? tag_align : payload_align;
        if (payload_offset > ctx->target.max_type_size ||
            payload_size > ctx->target.max_type_size - payload_offset) {
            overflow = true;
        }
        uint64_t final_size = align_up_u64(payload_offset + payload_size, total_align, &overflow);
        if (overflow || final_size > ctx->target.max_type_size || final_size == 0u) {
            sema_emit_error(ctx, SEMANTIC_ERROR_LAYOUT_SIZE_OVERFLOW, use_project_id, use_unit_index, use_source, use_span);
            return false;
        }
        SemanticType *t = &ctx->types.data[tid];
        t->size = final_size;
        t->align = total_align;
        t->is_complete = true;
        t->data.variant_info.tag_type_id = tag_tid;
        t->data.variant_info.payload_offset = payload_offset;
        t->data.variant_info.cases = ae_semantic_variant_case_slice_make(cl, n);
        return true;
    }

    if (decl->kind == SYNTAX_KIND_ENUM_DECL) {
        const SyntaxEnumDecl *ed = (const SyntaxEnumDecl *)decl;
        if (!ed->has_body) return false;
        SemanticTypeId utid = sema_resolve_type(
            ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
            ed->underlying_type, false, NULL, NULL
        );
        if (!sema_type_is_integer(ctx, utid)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ENUM_UNDERLYING_TYPE, sym->project_id, sym->unit_index, sym->source, ed->underlying_type->span);
            return false;
        }
        const SemanticType *ut = sema_get_type(ctx, utid);
        size_t n = ed->members.count;
        SemanticEnumMemberValue *mv = NULL;
        if (n > 0) {
            mv = (SemanticEnumMemberValue *)ae_arena_calloc(ctx->result_arena, n, sizeof(SemanticEnumMemberValue));
        }
        for (size_t i = 0; i < n; ++i) {
            const SyntaxEnumMember *m = (const SyntaxEnumMember *)ed->members.data[i];
            if (m->annotations.count > 0) {
                SemaParsedAnnotations dummy;
                (void)sema_parse_annotations(
                    ctx, sym->project_id, sym->unit_index, sym->source,
                    m->annotations, 4, false, false, sym->visibility, &dummy
                );
            }
            for (size_t j = 0; j < i; ++j) {
                if (ae_string_view_equal(m->name->value, mv[j].name)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_MEMBER_NAME, sym->project_id, sym->unit_index, sym->source, m->name->header.span);
                    return false;
                }
            }
            if (m->value == NULL) {
                sema_emit_error(ctx, SEMANTIC_ERROR_MISSING_ENUM_VALUE, sym->project_id, sym->unit_index, sym->source, m->name->header.span);
                return false;
            }
            mv[i].name = ae_string_view_clone(ctx->result_arena, m->name->value);
            mv[i].raw_bits = 0;
        }
        SemanticType *t = &ctx->types.data[tid];
        t->size = ut->size;
        t->align = ut->align;
        t->is_complete = true;
        t->data.enum_info.underlying_type_id = utid;
        t->data.enum_info.members = ae_semantic_enum_member_slice_make(mv, n);
        return true;
    }

    return false;
}

bool sema_flush_pending_ginst_layouts(SemaContext *ctx) {
    bool all_ok = true;
    while (ctx->pending_ginst_layouts.count > 0) {
        size_t count = ctx->pending_ginst_layouts.count;
        SemaPendingGInstLayout *batch = (SemaPendingGInstLayout *)ae_arena_alloc(
            ctx->scratch, count * sizeof(SemaPendingGInstLayout), _Alignof(SemaPendingGInstLayout)
        );
        memcpy(batch, ctx->pending_ginst_layouts.data, count * sizeof(SemaPendingGInstLayout));
        ctx->pending_ginst_layouts.count = 0;
        for (size_t i = 0; i < count; ++i) {
            if (ctx->gtype_insts.data[batch[i].ginst_idx].layout_state == 0) {
                if (!sema_compute_generic_inst_layout(
                        ctx, batch[i].ginst_idx,
                        batch[i].use_project_id, batch[i].use_unit_index,
                        batch[i].use_source, batch[i].use_span
                    )) {
                    all_ok = false;
                }
            }
        }
    }
    return all_ok;
}

bool sema_compute_non_generic_type_layout(SemaContext *ctx, SemaSymbol *sym) {
    if (sym == NULL || sym->is_generic || sym->poisoned) return false;
    if (sym->anns.is_intrinsic) return true;
    if (sym->layout_state == 2) return true;
    if (sym->layout_state == 3) return false;
    if (sym->layout_state == 1) {
        sema_emit_error(ctx, SEMANTIC_ERROR_RECURSIVE_TYPE_LAYOUT, sym->project_id, sym->unit_index, sym->source, sym->span);
        sym->layout_state = 3;
        return false;
    }
    sym->layout_state = 1;
    ctx->layout_active_depth += 1;
    bool ok = compute_record_or_variant_layout(
        ctx, sym, sym->type_id, NULL, sym->project_id, sym->unit_index, sym->source, sym->span
    );
    ctx->layout_active_depth -= 1;
    sym->layout_state = ok ? 2 : 3;
    if (ok && ctx->layout_active_depth == 0) {
        ok = sema_flush_pending_ginst_layouts(ctx);
    }
    return ok;
}

bool sema_compute_generic_inst_layout(
    SemaContext *ctx,
    uint32_t ginst_idx,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const Source *use_source,
    Span use_span
) {
    SemaGenericTypeInst *inst = &ctx->gtype_insts.data[ginst_idx];
    if (inst->layout_state == 2) return true;
    if (inst->layout_state == 3) return false;
    if (inst->layout_state == 1) {
        sema_emit_error(ctx, SEMANTIC_ERROR_RECURSIVE_TYPE_LAYOUT, use_project_id, use_unit_index, use_source, use_span);
        inst->layout_state = 3;
        return false;
    }
    inst->layout_state = 1;

    SemaSymbol *sym = inst->template_sym;
    if (sym == ctx->core_array_sym) {
        SemanticTypeId elem_tid = inst->args[0].type_id;
        uint64_t len = inst->args[1].const_usize;
        SemanticTypeId tid = inst->concrete_tid;
        ctx->layout_active_depth += 1;
        bool ok = ensure_concrete_layout(ctx, elem_tid, use_project_id, use_unit_index, use_source, use_span);
        if (ok) {
            const SemanticType *et = sema_get_type(ctx, elem_tid);
            if (et == NULL || !et->is_complete || et->size == 0u) {
                ok = false;
            } else if (len == 0u) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ARRAY_LENGTH, use_project_id, use_unit_index, use_source, use_span);
                ok = false;
            } else if (len > ctx->target.max_type_size / et->size) {
                sema_emit_error(ctx, SEMANTIC_ERROR_LAYOUT_SIZE_OVERFLOW, use_project_id, use_unit_index, use_source, use_span);
                ok = false;
            } else {
                SemanticType *t = &ctx->types.data[tid];
                t->size = len * et->size;
                t->align = et->align;
            }
        }
        ctx->layout_active_depth -= 1;
        ctx->gtype_insts.data[ginst_idx].layout_state = ok ? 2 : 3;
        if (ok && ctx->layout_active_depth == 0) {
            ok = sema_flush_pending_ginst_layouts(ctx);
        }
        return ok;
    }
    if (sym->anns.is_intrinsic) {
        inst->layout_state = 2;
        return true;
    }
    SyntaxNodeSlice gparams = {NULL, 0};
    if (sym->ast_decl->kind == SYNTAX_KIND_STRUCT_DECL) gparams = ((const SyntaxStructDecl *)sym->ast_decl)->generic_parameters;
    else if (sym->ast_decl->kind == SYNTAX_KIND_UNION_DECL) gparams = ((const SyntaxUnionDecl *)sym->ast_decl)->generic_parameters;
    else if (sym->ast_decl->kind == SYNTAX_KIND_VARIANT_DECL) gparams = ((const SyntaxVariantDecl *)sym->ast_decl)->generic_parameters;

    StringView *pnames = (StringView *)ae_arena_alloc(ctx->scratch, gparams.count * sizeof(StringView), _Alignof(StringView));
    for (size_t i = 0; i < gparams.count; ++i) {
        pnames[i] = ((const SyntaxGenericParameter *)gparams.data[i])->name->value;
    }
    SemaTypeSubst subst = {
        .param_names = pnames,
        .args = inst->args,
        .count = inst->arg_count,
        .expr_ns = sym->owner_ns,
        .expr_project_id = sym->project_id,
        .expr_source = sym->source,
    };
    SemanticTypeId tid = inst->concrete_tid;
    SemaTypeExpandFrame frame = {sym, inst->args, inst->arg_count};
    sema_expand_stack_push(&ctx->type_expand_stack, frame);
    ctx->layout_active_depth += 1;
    /* Re-fetch pointer after layout recursion because ctx->gtype_insts may grow! */
    bool ok = compute_record_or_variant_layout(
        ctx, sym, tid, &subst, use_project_id, use_unit_index, use_source, use_span
    );
    ctx->layout_active_depth -= 1;
    ctx->gtype_insts.data[ginst_idx].layout_state = ok ? 2 : 3;
    if (ok && ctx->layout_active_depth == 0) {
        ok = sema_flush_pending_ginst_layouts(ctx);
    }
    ctx->type_expand_stack.count -= 1;
    return ok;
}

bool sema_check_public_type_exposure(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    Span span,
    SemanticTypeId tid
) {
    if (!sema_tid_is_valid(tid)) return true;

    SyntaxReferenceModifier mod;
    SemanticTypeId pointee;
    if (sema_unpack_ref_type(ctx, tid, &mod, &pointee)) {
        return sema_check_public_type_exposure(ctx, project_id, unit_index, source, span, pointee);
    }

    SemanticTypeId elem;
    bool has_len;
    uint64_t len;
    if (sema_unpack_array_type(ctx, tid, &elem, &has_len, &len)) {
        return sema_check_public_type_exposure(ctx, project_id, unit_index, source, span, elem);
    }

    const SemanticTypeId *params;
    size_t pcount;
    SemanticCallConv cc;
    SemanticReturnKind rk;
    SemanticTypeId rtid;
    if (sema_unpack_func_type(ctx, tid, &params, &pcount, &cc, &rk, &rtid)) {
        bool ok = true;
        for (size_t i = 0; i < pcount; ++i) {
            if (!sema_check_public_type_exposure(ctx, project_id, unit_index, source, span, params[i])) ok = false;
        }
        if (rk == SEMANTIC_RETURN_VALUE) {
            if (!sema_check_public_type_exposure(ctx, project_id, unit_index, source, span, rtid)) ok = false;
        }
        return ok;
    }

    /* Symbolic generic app or concrete generic instance */
    SemaSymbol *gsym = NULL;
    const SemaGenericArg *gargs = NULL;
    size_t gcount = 0;
    if (sema_unpack_generic_nominal(ctx, tid, &gsym, &gargs, &gcount)) {
        bool ok = true;
        if (gsym->visibility != SEMA_VIS_PUBLIC) {
            sema_emit_error(ctx, SEMANTIC_ERROR_PUBLIC_EXPOSES_INTERNAL, project_id, unit_index, source, span);
            ok = false;
        }
        for (size_t i = 0; i < gcount; ++i) {
            if (!gargs[i].is_const) {
                if (!sema_check_public_type_exposure(ctx, project_id, unit_index, source, span, gargs[i].type_id)) {
                    ok = false;
                }
            }
        }
        return ok;
    }

    if (sema_tid_is_symbolic(tid)) {
        return true; /* Generic type parameter T is checked at declaration, does not require caller concrete type to be public */
    }

    /* Non-generic nominal type */
    SemaSymbol *origin = sema_type_origin_sym(ctx, tid, NULL);
    if (origin != NULL && origin->visibility != SEMA_VIS_PUBLIC) {
        sema_emit_error(ctx, SEMANTIC_ERROR_PUBLIC_EXPOSES_INTERNAL, project_id, unit_index, source, span);
        return false;
    }
    return true;
}

bool sema_project_can_access_project(
    const SemaContext *ctx,
    uint32_t from_project_id,
    uint32_t target_project_id
) {
    if (target_project_id == from_project_id || target_project_id == ctx->core_project_id) {
        return true;
    }
    if (from_project_id >= ctx->project_count) {
        return false;
    }
    const SemaProject *proj = &ctx->projects[from_project_id];
    for (size_t i = 0; i < proj->input->dependencies.count; ++i) {
        if (proj->input->dependencies.data[i].target_project_id == target_project_id) {
            return true;
        }
    }
    return false;
}

static void emit_missing_direct_dep_error(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    Span span,
    const SemaSymbol *sym
) {
    StringView owner_key = (sym->project_id < ctx->project_count)
                               ? ctx->projects[sym->project_id].input->project_key
                               : AE_STRING_VIEW_LIT("<unknown>");
    StringView msg = sema_arena_printf(
        ctx->scratch,
        "type '%.*s' belongs to project '%.*s', which is not a direct dependency; add it to [dependency] in project.ae.toml",
        (int)sym->name.length, (const char *)sym->name.data,
        (int)owner_key.length, (const char *)owner_key.data
    );
    sema_emit_error_msg(
        ctx,
        SEMANTIC_ERROR_MISSING_DIRECT_DEPENDENCY,
        project_id,
        unit_index,
        source,
        span,
        (const char *)msg.data
    );
}

bool sema_check_type_direct_dependency(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    Span span,
    SemanticTypeId tid
) {
    if (!sema_tid_is_valid(tid)) return true;

    SyntaxReferenceModifier mod;
    SemanticTypeId pointee;
    if (sema_unpack_ref_type(ctx, tid, &mod, &pointee)) {
        return sema_check_type_direct_dependency(ctx, project_id, unit_index, source, span, pointee);
    }

    SemanticTypeId elem;
    bool has_len;
    uint64_t len;
    if (sema_unpack_array_type(ctx, tid, &elem, &has_len, &len)) {
        return sema_check_type_direct_dependency(ctx, project_id, unit_index, source, span, elem);
    }

    const SemanticTypeId *params;
    size_t pcount;
    SemanticCallConv cc;
    SemanticReturnKind rk;
    SemanticTypeId rtid;
    if (sema_unpack_func_type(ctx, tid, &params, &pcount, &cc, &rk, &rtid)) {
        for (size_t i = 0; i < pcount; ++i) {
            if (!sema_check_type_direct_dependency(ctx, project_id, unit_index, source, span, params[i])) {
                return false;
            }
        }
        if (rk == SEMANTIC_RETURN_VALUE) {
            if (!sema_check_type_direct_dependency(ctx, project_id, unit_index, source, span, rtid)) {
                return false;
            }
        }
        return true;
    }

    SemaSymbol *gsym = NULL;
    const SemaGenericArg *gargs = NULL;
    size_t gcount = 0;
    if (sema_unpack_generic_nominal(ctx, tid, &gsym, &gargs, &gcount)) {
        if (!sema_project_can_access_project(ctx, project_id, gsym->project_id)) {
            emit_missing_direct_dep_error(ctx, project_id, unit_index, source, span, gsym);
            return false;
        }
        for (size_t i = 0; i < gcount; ++i) {
            if (!gargs[i].is_const) {
                if (!sema_check_type_direct_dependency(ctx, project_id, unit_index, source, span, gargs[i].type_id)) {
                    return false;
                }
            }
        }
        return true;
    }

    if (sema_tid_is_symbolic(tid)) {
        return true; /* Generic type parameter T is validated at the call site */
    }

    SemaSymbol *origin = sema_type_origin_sym(ctx, tid, NULL);
    if (origin != NULL && !sema_project_can_access_project(ctx, project_id, origin->project_id)) {
        emit_missing_direct_dep_error(ctx, project_id, unit_index, source, span, origin);
        return false;
    }
    return true;
}

bool sema_field_visible_from(
    const SemaContext *ctx,
    SemanticTypeId tid,
    size_t field_idx,
    uint32_t from_project_id
) {
    SemaSymbol *sym = sema_type_origin_sym(ctx, tid, NULL);
    if (sym == NULL) return true;
    if (sym->project_id == from_project_id) return true;
    if (sym->field_vis != NULL && field_idx < sym->field_vis_count) {
        return sym->field_vis[field_idx] == SEMA_VIS_PUBLIC;
    }
    /* For generic types whose field_vis wasn't pre-populated on template, inspect AST field annotations */
    SyntaxNodeSlice fields = {NULL, 0};
    if (sym->ast_decl->kind == SYNTAX_KIND_STRUCT_DECL) fields = ((const SyntaxStructDecl *)sym->ast_decl)->fields;
    else if (sym->ast_decl->kind == SYNTAX_KIND_UNION_DECL) fields = ((const SyntaxUnionDecl *)sym->ast_decl)->fields;
    if (field_idx >= fields.count) return false;
    const SyntaxField *f = (const SyntaxField *)fields.data[field_idx];
    SemaVisibility v = sym->visibility;
    for (size_t i = 0; i < f->annotations.count; ++i) {
        const SyntaxAnnotation *ann = (const SyntaxAnnotation *)f->annotations.data[i];
        if (ae_string_view_equal(ann->name->value, AE_STRING_VIEW_LIT("internal"))) v = SEMA_VIS_INTERNAL;
        else if (ae_string_view_equal(ann->name->value, AE_STRING_VIEW_LIT("public"))) v = SEMA_VIS_PUBLIC;
    }
    return v == SEMA_VIS_PUBLIC;
}

bool sema_lookup_record_field(
    SemaContext *ctx,
    SemanticTypeId tid,
    StringView field_name,
    uint32_t *out_index,
    SemanticTypeId *out_field_tid,
    SemaVisibility *out_vis,
    uint32_t *out_owner_project_id
) {
    if (sema_tid_is_symbolic(tid)) {
        const SemaSymType *st = sema_get_sym_type(ctx, tid);
        if (st == NULL || st->kind != SEMA_SYMTYPE_GENERIC_APP) return false;
        SemaSymbol *sym = st->data.generic_app.template_sym;
        SyntaxNodeSlice fields = {NULL, 0};
        SyntaxNodeSlice gparams = {NULL, 0};
        if (sym->ast_decl->kind == SYNTAX_KIND_STRUCT_DECL) {
            const SyntaxStructDecl *sd = (const SyntaxStructDecl *)sym->ast_decl;
            if (!sd->has_body) return false;
            fields = sd->fields;
            gparams = sd->generic_parameters;
        } else if (sym->ast_decl->kind == SYNTAX_KIND_UNION_DECL) {
            const SyntaxUnionDecl *ud = (const SyntaxUnionDecl *)sym->ast_decl;
            if (!ud->has_body) return false;
            fields = ud->fields;
            gparams = ud->generic_parameters;
        } else {
            return false;
        }
        StringView *pnames = (StringView *)ae_arena_alloc(ctx->scratch, gparams.count * sizeof(StringView), _Alignof(StringView));
        for (size_t g = 0; g < gparams.count; ++g) {
            pnames[g] = ((const SyntaxGenericParameter *)gparams.data[g])->name->value;
        }
        SemaTypeSubst subst = {
            .param_names = pnames,
            .args = st->data.generic_app.args,
            .count = st->data.generic_app.arg_count,
            .expr_ns = sym->owner_ns,
            .expr_project_id = sym->project_id,
            .expr_source = sym->source,
        };
        for (size_t i = 0; i < fields.count; ++i) {
            const SyntaxField *f = (const SyntaxField *)fields.data[i];
            if (ae_string_view_equal(f->name->value, field_name)) {
                if (out_index != NULL) *out_index = (uint32_t)i;
                if (out_field_tid != NULL) {
                    *out_field_tid = sema_resolve_type(
                        ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
                        f->type, false, &subst, NULL
                    );
                }
                if (out_owner_project_id != NULL) *out_owner_project_id = sym->project_id;
                if (out_vis != NULL) {
                    *out_vis = sema_field_visible_from(ctx, tid, i, UINT32_MAX) ? SEMA_VIS_PUBLIC : SEMA_VIS_INTERNAL;
                }
                return true;
            }
        }
        return false;
    }

    const SemanticType *t = sema_get_type(ctx, tid);
    if (t == NULL || (t->kind != SEMANTIC_TYPE_STRUCT && t->kind != SEMANTIC_TYPE_UNION) || !t->is_complete) {
        return false;
    }
    SemaSymbol *sym = sema_type_origin_sym(ctx, tid, NULL);
    for (size_t i = 0; i < t->data.record.fields.count; ++i) {
        const SemanticFieldLayout *fl = &t->data.record.fields.data[i];
        if (ae_string_view_equal(fl->name, field_name)) {
            if (out_index != NULL) *out_index = (uint32_t)i;
            if (out_field_tid != NULL) *out_field_tid = fl->type_id;
            if (out_owner_project_id != NULL) *out_owner_project_id = sym != NULL ? sym->project_id : 0;
            if (out_vis != NULL) {
                *out_vis = sema_field_visible_from(ctx, tid, i, UINT32_MAX) ? SEMA_VIS_PUBLIC : SEMA_VIS_INTERNAL;
            }
            return true;
        }
    }
    return false;
}

bool sema_variant_case_count(
    const SemaContext *ctx,
    SemanticTypeId tid,
    size_t *out_count
) {
    if (sema_tid_is_symbolic(tid)) {
        const SemaSymType *st = sema_get_sym_type(ctx, tid);
        if (st == NULL || st->kind != SEMA_SYMTYPE_GENERIC_APP) return false;
        SemaSymbol *sym = st->data.generic_app.template_sym;
        if (sym->ast_decl->kind != SYNTAX_KIND_VARIANT_DECL) return false;
        const SyntaxVariantDecl *vd = (const SyntaxVariantDecl *)sym->ast_decl;
        if (!vd->has_body) return false;
        if (out_count != NULL) *out_count = vd->cases.count;
        return true;
    }
    const SemanticType *t = sema_get_type(ctx, tid);
    if (t == NULL || t->kind != SEMANTIC_TYPE_VARIANT || !t->is_complete) return false;
    if (out_count != NULL) *out_count = t->data.variant_info.cases.count;
    return true;
}

bool sema_lookup_variant_case(
    SemaContext *ctx,
    SemanticTypeId tid,
    StringView case_name,
    uint32_t *out_index,
    SemanticTypeId *out_payload_tid,
    uint64_t *out_tag_val
) {
    if (sema_tid_is_symbolic(tid)) {
        const SemaSymType *st = sema_get_sym_type(ctx, tid);
        if (st == NULL || st->kind != SEMA_SYMTYPE_GENERIC_APP) return false;
        SemaSymbol *sym = st->data.generic_app.template_sym;
        if (sym->ast_decl->kind != SYNTAX_KIND_VARIANT_DECL) return false;
        const SyntaxVariantDecl *vd = (const SyntaxVariantDecl *)sym->ast_decl;
        if (!vd->has_body) return false;
        StringView *pnames = (StringView *)ae_arena_alloc(
            ctx->scratch, vd->generic_parameters.count * sizeof(StringView), _Alignof(StringView)
        );
        for (size_t g = 0; g < vd->generic_parameters.count; ++g) {
            pnames[g] = ((const SyntaxGenericParameter *)vd->generic_parameters.data[g])->name->value;
        }
        SemaTypeSubst subst = {
            .param_names = pnames,
            .args = st->data.generic_app.args,
            .count = st->data.generic_app.arg_count,
            .expr_ns = sym->owner_ns,
            .expr_project_id = sym->project_id,
            .expr_source = sym->source,
        };
        for (size_t i = 0; i < vd->cases.count; ++i) {
            const SyntaxVariantCase *c = (const SyntaxVariantCase *)vd->cases.data[i];
            if (ae_string_view_equal(c->name->value, case_name)) {
                if (out_index != NULL) *out_index = (uint32_t)i;
                if (out_tag_val != NULL) *out_tag_val = (uint64_t)i;
                if (out_payload_tid != NULL) {
                    if (c->payload_type == NULL) {
                        *out_payload_tid = SEMANTIC_INVALID_ID;
                    } else {
                        *out_payload_tid = sema_resolve_type(
                            ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
                            c->payload_type, false, &subst, NULL
                        );
                    }
                }
                return true;
            }
        }
        return false;
    }

    const SemanticType *t = sema_get_type(ctx, tid);
    if (t == NULL || t->kind != SEMANTIC_TYPE_VARIANT || !t->is_complete) return false;
    for (size_t i = 0; i < t->data.variant_info.cases.count; ++i) {
        const SemanticVariantCaseLayout *cl = &t->data.variant_info.cases.data[i];
        if (ae_string_view_equal(cl->name, case_name)) {
            if (out_index != NULL) *out_index = (uint32_t)i;
            if (out_payload_tid != NULL) *out_payload_tid = cl->payload_type_id;
            if (out_tag_val != NULL) *out_tag_val = cl->tag_value;
            return true;
        }
    }
    return false;
}

static void register_primitives_from_core(SemaContext *ctx) {
    static const struct {
        const char *name;
        SemanticTypeKind kind;
    } kPrims[13] = {
        {"bool", SEMANTIC_TYPE_BOOL},
        {"i8", SEMANTIC_TYPE_I8},
        {"i16", SEMANTIC_TYPE_I16},
        {"i32", SEMANTIC_TYPE_I32},
        {"i64", SEMANTIC_TYPE_I64},
        {"isize", SEMANTIC_TYPE_ISIZE},
        {"u8", SEMANTIC_TYPE_U8},
        {"u16", SEMANTIC_TYPE_U16},
        {"u32", SEMANTIC_TYPE_U32},
        {"u64", SEMANTIC_TYPE_U64},
        {"usize", SEMANTIC_TYPE_USIZE},
        {"f32", SEMANTIC_TYPE_F32},
        {"f64", SEMANTIC_TYPE_F64},
    };

    SemaNamespace *core_root = ctx->projects[ctx->core_project_id].root_ns;
    for (size_t i = 0; i < 13; ++i) {
        SemaSymbol *sym = sema_lookup_in_ns(core_root, ae_string_view_from_cstr(kPrims[i].name));
        if (sym == NULL || sym->kind != SEMA_SYM_TYPE ||
            sym->ast_decl->kind != SYNTAX_KIND_STRUCT_DECL ||
            sym->visibility != SEMA_VIS_PUBLIC || !sym->anns.is_intrinsic ||
            sym->is_generic || ((const SyntaxStructDecl *)sym->ast_decl)->has_body) {
            sema_emit_error_msg(
                ctx,
                SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH,
                ctx->core_project_id,
                0,
                sym != NULL ? sym->source : NULL,
                sym != NULL ? sym->span : (Span){0, 0},
                "missing or invalid primitive @intrinsic struct in core"
            );
            continue;
        }

        SemanticType t;
        memset(&t, 0, sizeof(t));
        t.id = (SemanticTypeId)ctx->types.count;
        t.kind = kPrims[i].kind;
        t.debug_name = ae_string_view_from_cstr(kPrims[i].name);
        t.is_complete = true;
        t.is_intrinsic = true;
        switch (t.kind) {
        case SEMANTIC_TYPE_BOOL:
        case SEMANTIC_TYPE_I8:
        case SEMANTIC_TYPE_U8:
            t.size = 1;
            t.align = 1;
            break;
        case SEMANTIC_TYPE_I16:
        case SEMANTIC_TYPE_U16:
            t.size = 2;
            t.align = ctx->target.align_i16;
            break;
        case SEMANTIC_TYPE_I32:
        case SEMANTIC_TYPE_U32:
            t.size = 4;
            t.align = ctx->target.align_i32;
            break;
        case SEMANTIC_TYPE_I64:
        case SEMANTIC_TYPE_U64:
            t.size = 8;
            t.align = ctx->target.align_i64;
            break;
        case SEMANTIC_TYPE_ISIZE:
        case SEMANTIC_TYPE_USIZE:
            t.size = ctx->target.pointer_size;
            t.align = ctx->target.pointer_align;
            break;
        case SEMANTIC_TYPE_F32:
            t.size = 4;
            t.align = ctx->target.align_f32;
            break;
        case SEMANTIC_TYPE_F64:
            t.size = 8;
            t.align = ctx->target.align_f64;
            break;
        default:
            break;
        }
        sema_type_vec_push(&ctx->types, t);
        sym->type_id = t.id;
        sym->layout_state = 2;
        ctx->core_prim_syms[i] = sym;
        sema_register_type_origin(ctx, t.id, sym, UINT32_MAX);
    }

    ctx->core_types.type_bool = ctx->core_prim_syms[0] ? ctx->core_prim_syms[0]->type_id : SEMANTIC_INVALID_ID;
    ctx->core_types.type_i8 = ctx->core_prim_syms[1] ? ctx->core_prim_syms[1]->type_id : SEMANTIC_INVALID_ID;
    ctx->core_types.type_i16 = ctx->core_prim_syms[2] ? ctx->core_prim_syms[2]->type_id : SEMANTIC_INVALID_ID;
    ctx->core_types.type_i32 = ctx->core_prim_syms[3] ? ctx->core_prim_syms[3]->type_id : SEMANTIC_INVALID_ID;
    ctx->core_types.type_i64 = ctx->core_prim_syms[4] ? ctx->core_prim_syms[4]->type_id : SEMANTIC_INVALID_ID;
    ctx->core_types.type_isize = ctx->core_prim_syms[5] ? ctx->core_prim_syms[5]->type_id : SEMANTIC_INVALID_ID;
    ctx->core_types.type_u8 = ctx->core_prim_syms[6] ? ctx->core_prim_syms[6]->type_id : SEMANTIC_INVALID_ID;
    ctx->core_types.type_u16 = ctx->core_prim_syms[7] ? ctx->core_prim_syms[7]->type_id : SEMANTIC_INVALID_ID;
    ctx->core_types.type_u32 = ctx->core_prim_syms[8] ? ctx->core_prim_syms[8]->type_id : SEMANTIC_INVALID_ID;
    ctx->core_types.type_u64 = ctx->core_prim_syms[9] ? ctx->core_prim_syms[9]->type_id : SEMANTIC_INVALID_ID;
    ctx->core_types.type_usize = ctx->core_prim_syms[10] ? ctx->core_prim_syms[10]->type_id : SEMANTIC_INVALID_ID;
    ctx->core_types.type_f32 = ctx->core_prim_syms[11] ? ctx->core_prim_syms[11]->type_id : SEMANTIC_INVALID_ID;
    ctx->core_types.type_f64 = ctx->core_prim_syms[12] ? ctx->core_prim_syms[12]->type_id : SEMANTIC_INVALID_ID;
    ctx->core_types.type_string = SEMANTIC_INVALID_ID;
    ctx->core_types.type_u8_view = SEMANTIC_INVALID_ID;

    /* Mark core's true/false let bindings */
    SemaSymbol *sym_true = sema_lookup_in_ns(core_root, AE_STRING_VIEW_LIT("true"));
    if (sym_true != NULL && sym_true->kind == SEMA_SYM_LET && sym_true->anns.is_intrinsic) {
        sym_true->is_core_bool_const = true;
        sym_true->core_bool_value = true;
    }
    SemaSymbol *sym_false = sema_lookup_in_ns(core_root, AE_STRING_VIEW_LIT("false"));
    if (sym_false != NULL && sym_false->kind == SEMA_SYM_LET && sym_false->anns.is_intrinsic) {
        sym_false->is_core_bool_const = true;
        sym_false->core_bool_value = false;
    }
}

static void preallocate_nominal_types_in_ns(SemaContext *ctx, SemaNamespace *ns) {
    for (size_t i = 0; i < ns->symbols.count; ++i) {
        SemaSymbol *sym = ns->symbols.data[i];
        if (sym->kind != SEMA_SYM_TYPE || sym->is_generic || sym->anns.is_intrinsic) continue;

        SemanticType t;
        memset(&t, 0, sizeof(t));
        t.id = (SemanticTypeId)ctx->types.count;
        if (sym->ast_decl->kind == SYNTAX_KIND_STRUCT_DECL) {
            t.kind = SEMANTIC_TYPE_STRUCT;
            t.is_complete = ((const SyntaxStructDecl *)sym->ast_decl)->has_body;
        } else if (sym->ast_decl->kind == SYNTAX_KIND_UNION_DECL) {
            t.kind = SEMANTIC_TYPE_UNION;
            t.is_complete = ((const SyntaxUnionDecl *)sym->ast_decl)->has_body;
        } else if (sym->ast_decl->kind == SYNTAX_KIND_VARIANT_DECL) {
            t.kind = SEMANTIC_TYPE_VARIANT;
            t.is_complete = ((const SyntaxVariantDecl *)sym->ast_decl)->has_body;
        } else if (sym->ast_decl->kind == SYNTAX_KIND_ENUM_DECL) {
            t.kind = SEMANTIC_TYPE_ENUM;
            t.is_complete = ((const SyntaxEnumDecl *)sym->ast_decl)->has_body;
        }
        t.debug_name = sema_make_qualified_name(ctx->result_arena, ns, NULL, sym->name);
        sema_type_vec_push(&ctx->types, t);
        sym->type_id = t.id;
        sema_register_type_origin(ctx, t.id, sym, UINT32_MAX);
    }
    for (size_t i = 0; i < ns->children.count; ++i) {
        preallocate_nominal_types_in_ns(ctx, ns->children.data[i]);
    }
}

static void compute_layouts_in_ns(SemaContext *ctx, SemaNamespace *ns) {
    for (size_t i = 0; i < ns->symbols.count; ++i) {
        SemaSymbol *sym = ns->symbols.data[i];
        if (sym->kind != SEMA_SYM_TYPE || sym->is_generic || sym->anns.is_intrinsic) continue;
        (void)sema_compute_non_generic_type_layout(ctx, sym);
        if (sym->visibility == SEMA_VIS_PUBLIC && sym->layout_state == 2) {
            const SemanticType *t = sema_get_type(ctx, sym->type_id);
            if (t != NULL && (t->kind == SEMANTIC_TYPE_STRUCT || t->kind == SEMANTIC_TYPE_UNION)) {
                for (size_t f = 0; f < t->data.record.fields.count; ++f) {
                    if (sema_field_visible_from(ctx, sym->type_id, f, UINT32_MAX)) {
                        (void)sema_check_public_type_exposure(
                            ctx, sym->project_id, sym->unit_index, sym->source, sym->span,
                            t->data.record.fields.data[f].type_id
                        );
                    }
                }
            } else if (t != NULL && t->kind == SEMANTIC_TYPE_VARIANT) {
                for (size_t c = 0; c < t->data.variant_info.cases.count; ++c) {
                    SemanticTypeId ptid = t->data.variant_info.cases.data[c].payload_type_id;
                    if (sema_tid_is_valid(ptid)) {
                        (void)sema_check_public_type_exposure(
                            ctx, sym->project_id, sym->unit_index, sym->source, sym->span, ptid
                        );
                    }
                }
            }
        }
    }
    for (size_t i = 0; i < ns->children.count; ++i) {
        compute_layouts_in_ns(ctx, ns->children.data[i]);
    }
}

void sema_check_bodyless_func_params(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxFuncDecl *fd,
    const SemaTypeSubst *subst
) {
    const SemaProject *proj = &ctx->projects[project_id];
    for (size_t i = 0; i < fd->parameters.count; ++i) {
        const SyntaxCallParameter *cp = (const SyntaxCallParameter *)fd->parameters.data[i];
        StringView pname = cp->name->value;
        Span pspan = cp->name->header.span;
        bool shadow = false;
        for (size_t j = 0; j < i; ++j) {
            const SyntaxCallParameter *prev = (const SyntaxCallParameter *)fd->parameters.data[j];
            if (ae_string_view_equal(pname, prev->name->value)) {
                shadow = true;
                break;
            }
        }
        if (!shadow && subst != NULL) {
            for (size_t s = 0; s < subst->count; ++s) {
                if (ae_string_view_equal(subst->param_names[s], pname)) {
                    shadow = true;
                    break;
                }
            }
        }
        if (!shadow) {
            const SemaRootEntry *re = sema_lookup_root(proj, pname);
            if ((ns != NULL && sema_lookup_in_ns(ns, pname) != NULL) ||
                (re != NULL && !sema_root_entry_is_ns_or_dep(re))) {
                shadow = true;
            }
        }
        if (shadow) {
            sema_emit_error(ctx, SEMANTIC_ERROR_SHADOWING_FORBIDDEN, project_id, unit_index, source, pspan);
        }
    }
}

bool sema_resolve_non_generic_func_sig(SemaContext *ctx, SemaSymbol *sym) {
    if (sym == NULL || sym->kind != SEMA_SYM_FUNC || sym->is_generic || sym->poisoned) {
        return false;
    }
    if (sym->sig_resolved) return true;
    if (sym->sig_resolving) {
        sema_emit_error(ctx, SEMANTIC_ERROR_STATIC_DEPENDENCY_CYCLE, sym->project_id, sym->unit_index, sym->source, sym->span);
        sym->poisoned = true;
        return false;
    }
    sym->sig_resolving = true;
    const SemaNamespace *ns = sym->owner_ns;
    const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)sym->ast_decl;
    SemanticCallConv cc = SEMANTIC_CALL_CONV_DEFAULT;
    if (!sema_parse_call_conv(ctx, sym->project_id, sym->unit_index, sym->source, fd->calling_convention, &cc)) {
        sym->sig_resolving = false;
        sym->poisoned = true;
        return false;
    }
    size_t pcount = fd->parameters.count;
    SemanticTypeId *ptids = NULL;
    bool sig_ok = true;
    if (pcount > 0) {
        ptids = (SemanticTypeId *)ae_arena_alloc(ctx->scratch, pcount * sizeof(SemanticTypeId), _Alignof(SemanticTypeId));
        for (size_t k = 0; k < pcount; ++k) {
            const SyntaxCallParameter *cp = (const SyntaxCallParameter *)fd->parameters.data[k];
            ptids[k] = sema_resolve_type(
                ctx, sym->project_id, sym->unit_index, ns, sym->source, cp->type, false, NULL, NULL
            );
            if (!sema_tid_is_valid(ptids[k])) sig_ok = false;
        }
    }
    SemanticReturnKind rk = SEMANTIC_RETURN_NONE;
    SemanticTypeId rtid = SEMANTIC_INVALID_ID;
    if (fd->return_kind == SYNTAX_RETURN_NEVER) {
        rk = SEMANTIC_RETURN_NEVER;
    } else if (fd->return_kind == SYNTAX_RETURN_TYPE) {
        rk = SEMANTIC_RETURN_VALUE;
        rtid = sema_resolve_type(
            ctx, sym->project_id, sym->unit_index, ns, sym->source, fd->return_type, false, NULL, NULL
        );
        if (!sema_tid_is_valid(rtid)) sig_ok = false;
    }
    if (!sig_ok) {
        sym->sig_resolving = false;
        sym->poisoned = true;
        return false;
    }
    SemanticTypeId ftid = sema_intern_func(ctx, ptids, pcount, cc, rk, rtid);
    if (!sema_tid_is_valid(ftid)) {
        sym->sig_resolving = false;
        sym->poisoned = true;
        return false;
    }
    if (cc != SEMANTIC_CALL_CONV_DEFAULT) {
        if (!ctx->stage2_layouts_done) {
            SemaPendingCAbiCheck item = {ftid, sym->project_id, sym->unit_index, sym->source, sym->span};
            sema_pending_cabi_vec_push(&ctx->pending_cabi, item);
        } else if (!sema_check_c_abi_func_type(ctx, sym->project_id, sym->unit_index, sym->source, sym->span, ftid)) {
            sym->sig_resolving = false;
            sym->poisoned = true;
            return false;
        }
    }
    if (sym->visibility == SEMA_VIS_PUBLIC) {
        (void)sema_check_public_type_exposure(ctx, sym->project_id, sym->unit_index, sym->source, sym->span, ftid);
    }
    if (fd->body == NULL) {
        sema_check_bodyless_func_params(ctx, sym->project_id, sym->unit_index, ns, sym->source, fd, NULL);
    }
    if (sym->anns.is_intrinsic) {
        if (fd->body != NULL || cc != SEMANTIC_CALL_CONV_DEFAULT) {
            sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, sym->project_id, sym->unit_index, sym->source, sym->span);
            sym->sig_resolving = false;
            sym->poisoned = true;
            return false;
        }
        if (!sema_classify_core_intrinsic_func(ctx, ns, NULL, sym->name, fd, &sym->intrinsic)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, sym->project_id, sym->unit_index, sym->source, sym->span);
            sym->sig_resolving = false;
            sym->poisoned = true;
            return false;
        }
    } else if (!sym->anns.is_import && fd->body == NULL) {
        sema_emit_error(ctx, SEMANTIC_ERROR_BODYLESS_DECLARATION_FORBIDDEN, sym->project_id, sym->unit_index, sym->source, sym->span);
        sym->sig_resolving = false;
        sym->poisoned = true;
        return false;
    }

    SemanticFunction fn;
    memset(&fn, 0, sizeof(fn));
    fn.id = (SemanticFunctionId)ctx->functions.count;
    fn.project_id = sym->project_id;
    fn.is_entry_project = (sym->project_id == ctx->entry_project_id);
    fn.qualified_name = sema_make_qualified_name(ctx->result_arena, ns, NULL, sym->name);
    fn.debug_name = fn.qualified_name;
    fn.signature_type_id = ftid;
    fn.call_conv = cc;
    fn.return_kind = rk;
    fn.linkage = sym->anns.is_intrinsic ? SEMANTIC_LINKAGE_INTRINSIC : SEMANTIC_LINKAGE_INTERNAL;
    fn.intrinsic = sym->intrinsic;
    fn.is_cold = sym->anns.is_cold;
    fn.is_noinline = sym->anns.is_noinline;
    fn.parameter_count = (uint32_t)pcount;
    fn.source = sym->source;
    fn.span = sym->span;
    sema_func_vec_push(&ctx->functions, fn);
    sym->func_id = fn.id;
    sym->sig_resolving = false;
    sym->sig_resolved = true;
    return true;
}

bool sema_resolve_non_generic_assoc_func_sig(SemaContext *ctx, SemaSymbol *owner_sym, SemaAssocDecl *ad) {
    if (ad == NULL || !ad->is_func || ad->is_generic || ad->poisoned) {
        return false;
    }
    if (ad->sig_resolved) return true;
    if (ad->sig_resolving) {
        sema_emit_error(ctx, SEMANTIC_ERROR_STATIC_DEPENDENCY_CYCLE, ad->project_id, ad->unit_index, ad->source, ad->span);
        ad->poisoned = true;
        return false;
    }
    ad->sig_resolving = true;
    const SemaNamespace *ns = ad->owner_ns;
    const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)ad->ast_decl;
    SemanticCallConv cc = SEMANTIC_CALL_CONV_DEFAULT;
    if (!sema_parse_call_conv(ctx, ad->project_id, ad->unit_index, ad->source, fd->calling_convention, &cc)) {
        ad->sig_resolving = false;
        ad->poisoned = true;
        return false;
    }
    size_t pcount = fd->parameters.count;
    SemanticTypeId *ptids = NULL;
    bool sig_ok = true;
    if (pcount > 0) {
        ptids = (SemanticTypeId *)ae_arena_alloc(ctx->scratch, pcount * sizeof(SemanticTypeId), _Alignof(SemanticTypeId));
        for (size_t k = 0; k < pcount; ++k) {
            const SyntaxCallParameter *cp = (const SyntaxCallParameter *)fd->parameters.data[k];
            ptids[k] = sema_resolve_type(
                ctx, ad->project_id, ad->unit_index, ns, ad->source, cp->type, false, NULL, NULL
            );
            if (!sema_tid_is_valid(ptids[k])) sig_ok = false;
        }
    }
    SemanticReturnKind rk = SEMANTIC_RETURN_NONE;
    SemanticTypeId rtid = SEMANTIC_INVALID_ID;
    if (fd->return_kind == SYNTAX_RETURN_NEVER) {
        rk = SEMANTIC_RETURN_NEVER;
    } else if (fd->return_kind == SYNTAX_RETURN_TYPE) {
        rk = SEMANTIC_RETURN_VALUE;
        rtid = sema_resolve_type(
            ctx, ad->project_id, ad->unit_index, ns, ad->source, fd->return_type, false, NULL, NULL
        );
        if (!sema_tid_is_valid(rtid)) sig_ok = false;
    }
    if (!sig_ok) {
        ad->sig_resolving = false;
        ad->poisoned = true;
        return false;
    }
    SemanticTypeId ftid = sema_intern_func(ctx, ptids, pcount, cc, rk, rtid);
    if (!sema_tid_is_valid(ftid)) {
        ad->sig_resolving = false;
        ad->poisoned = true;
        return false;
    }
    if (cc != SEMANTIC_CALL_CONV_DEFAULT) {
        if (!ctx->stage2_layouts_done) {
            SemaPendingCAbiCheck item = {ftid, ad->project_id, ad->unit_index, ad->source, ad->span};
            sema_pending_cabi_vec_push(&ctx->pending_cabi, item);
        } else if (!sema_check_c_abi_func_type(ctx, ad->project_id, ad->unit_index, ad->source, ad->span, ftid)) {
            ad->sig_resolving = false;
            ad->poisoned = true;
            return false;
        }
    }
    if (ad->visibility == SEMA_VIS_PUBLIC) {
        (void)sema_check_public_type_exposure(ctx, ad->project_id, ad->unit_index, ad->source, ad->span, ftid);
    }
    if (fd->body == NULL) {
        sema_check_bodyless_func_params(ctx, ad->project_id, ad->unit_index, ns, ad->source, fd, NULL);
    }
    if (ad->anns.is_intrinsic) {
        if (fd->body != NULL || cc != SEMANTIC_CALL_CONV_DEFAULT) {
            sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, ad->project_id, ad->unit_index, ad->source, ad->span);
            ad->sig_resolving = false;
            ad->poisoned = true;
            return false;
        }
        if (!sema_classify_core_intrinsic_func(ctx, ns, owner_sym, ad->name, fd, &ad->intrinsic)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, ad->project_id, ad->unit_index, ad->source, ad->span);
            ad->sig_resolving = false;
            ad->poisoned = true;
            return false;
        }
    } else if (fd->body == NULL) {
        sema_emit_error(ctx, SEMANTIC_ERROR_BODYLESS_DECLARATION_FORBIDDEN, ad->project_id, ad->unit_index, ad->source, ad->span);
        ad->sig_resolving = false;
        ad->poisoned = true;
        return false;
    }

    SemanticFunction fn;
    memset(&fn, 0, sizeof(fn));
    fn.id = (SemanticFunctionId)ctx->functions.count;
    fn.project_id = ad->project_id;
    fn.is_entry_project = (ad->project_id == ctx->entry_project_id);
    fn.qualified_name = sema_make_qualified_name(ctx->result_arena, ns, owner_sym, ad->name);
    fn.debug_name = fn.qualified_name;
    fn.signature_type_id = ftid;
    fn.call_conv = cc;
    fn.return_kind = rk;
    fn.linkage = ad->anns.is_intrinsic ? SEMANTIC_LINKAGE_INTRINSIC : SEMANTIC_LINKAGE_INTERNAL;
    fn.intrinsic = ad->intrinsic;
    fn.is_cold = ad->anns.is_cold;
    fn.is_noinline = ad->anns.is_noinline;
    fn.parameter_count = (uint32_t)pcount;
    fn.source = ad->source;
    fn.span = ad->span;
    sema_func_vec_push(&ctx->functions, fn);
    ad->func_id = fn.id;
    ad->sig_resolving = false;
    ad->sig_resolved = true;
    return true;
}

static void resolve_func_and_let_sigs_in_ns(SemaContext *ctx, SemaNamespace *ns) {
    for (size_t i = 0; i < ns->symbols.count; ++i) {
        SemaSymbol *sym = ns->symbols.data[i];
        if (sym->poisoned) continue;

        if (sym->kind == SEMA_SYM_LET) {
            const SyntaxLetDecl *ld = (const SyntaxLetDecl *)sym->ast_decl;
            bool allow_inc = false;
            SemanticTypeId btid = sema_resolve_type(
                ctx, sym->project_id, sym->unit_index, ns, sym->source,
                ld->type, allow_inc, NULL, NULL
            );
            sym->binding_type_id = btid;
            if (sema_tid_is_valid(btid) && sym->visibility == SEMA_VIS_PUBLIC) {
                (void)sema_check_public_type_exposure(ctx, sym->project_id, sym->unit_index, sym->source, sym->span, btid);
            }
        } else if (sym->kind == SEMA_SYM_FUNC && !sym->is_generic) {
            (void)sema_resolve_non_generic_func_sig(ctx, sym);
        } else if (sym->kind == SEMA_SYM_TYPE && !sym->is_generic) {
            /* Resolve non-generic associated let & func signatures */
            for (size_t a = 0; a < sym->assoc_decls.count; ++a) {
                SemaAssocDecl *ad = sym->assoc_decls.data[a];
                if (ad->poisoned || ad->is_generic) continue;
                if (!ad->is_func) {
                    const SyntaxLetDecl *ld = (const SyntaxLetDecl *)ad->ast_decl;
                    ad->binding_type_id = sema_resolve_type(
                        ctx, ad->project_id, ad->unit_index, ns, ad->source, ld->type, false, NULL, NULL
                    );
                    if (sema_tid_is_valid(ad->binding_type_id) && ad->visibility == SEMA_VIS_PUBLIC) {
                        (void)sema_check_public_type_exposure(ctx, ad->project_id, ad->unit_index, ad->source, ad->span, ad->binding_type_id);
                    }
                } else {
                    (void)sema_resolve_non_generic_assoc_func_sig(ctx, sym, ad);
                }
            }
        }
    }
    for (size_t i = 0; i < ns->children.count; ++i) {
        resolve_func_and_let_sigs_in_ns(ctx, ns->children.data[i]);
    }
}

void sema_stage2_types_and_core(SemaContext *ctx) {
    ctx->current_stage = 2;

    /* 1. Register 13 core primitive types */
    register_primitives_from_core(ctx);
    if (ctx->error_count > 0) return;

    /* 2. Locate core special library symbols & optional runtime package hooks */
    SemaNamespace *core_root = ctx->projects[ctx->core_project_id].root_ns;
    ctx->core_string_sym = sema_lookup_in_ns(core_root, AE_STRING_VIEW_LIT("String"));
    ctx->core_view_sym = sema_lookup_in_ns(core_root, AE_STRING_VIEW_LIT("View"));
    ctx->core_status_sym = sema_lookup_in_ns(core_root, AE_STRING_VIEW_LIT("StatusWith"));
    ctx->core_trap_sym = sema_lookup_in_ns(core_root, AE_STRING_VIEW_LIT("trap"));
    ctx->core_simd_sym = sema_lookup_in_ns(core_root, AE_STRING_VIEW_LIT("Simd"));
    ctx->core_simd_mask_sym = sema_lookup_in_ns(core_root, AE_STRING_VIEW_LIT("SimdMask"));
    ctx->core_array_sym = sema_lookup_in_ns(core_root, AE_STRING_VIEW_LIT("Array"));

    if (ctx->runtime_project_id != UINT32_MAX) {
        SemaNamespace *rt_root = ctx->projects[ctx->runtime_project_id].root_ns;
        ctx->rt_trap_sym = sema_lookup_in_ns(rt_root, AE_STRING_VIEW_LIT("__ae_trap"));
        ctx->rt_trap_at_sym = sema_lookup_in_ns(rt_root, AE_STRING_VIEW_LIT("__ae_trap_at"));
        ctx->rt_test_fail_sym = sema_lookup_in_ns(rt_root, AE_STRING_VIEW_LIT("__ae_test_fail"));
        ctx->rt_test_abort_sym = sema_lookup_in_ns(rt_root, AE_STRING_VIEW_LIT("__ae_test_abort"));
        ctx->rt_test_log_sym = sema_lookup_in_ns(rt_root, AE_STRING_VIEW_LIT("__ae_test_log"));
        ctx->rt_test_main_sym = sema_lookup_in_ns(rt_root, AE_STRING_VIEW_LIT("__ae_rt_test_main"));
    }

    /* 3. Pre-allocate concrete TypeIds for all non-generic nominal types */
    for (uint32_t p = 0; p < ctx->project_count; ++p) {
        preallocate_nominal_types_in_ns(ctx, ctx->projects[p].root_ns);
    }

    if (ctx->core_string_sym != NULL && ctx->core_string_sym->kind == SEMA_SYM_TYPE) {
        ctx->core_types.type_string = ctx->core_string_sym->type_id;
    }

    /* 4. Compute layouts for all non-generic types */
    for (uint32_t p = 0; p < ctx->project_count; ++p) {
        compute_layouts_in_ns(ctx, ctx->projects[p].root_ns);
    }
    (void)sema_flush_pending_ginst_layouts(ctx);
    ctx->stage2_layouts_done = true;

    /* 4b. Flush deferred C ABI checks on &func(...) types declared inside struct/union/variant fields */
    for (size_t i = 0; i < ctx->pending_cabi.count; ++i) {
        const SemaPendingCAbiCheck *pc = &ctx->pending_cabi.data[i];
        (void)sema_check_c_abi_func_type(ctx, pc->project_id, pc->unit_index, pc->source, pc->span, pc->func_tid);
    }

    /* 5. Instantiate core::View$[u8] if core::View exists */
    if (ctx->core_view_sym != NULL && ctx->core_view_sym->kind == SEMA_SYM_TYPE &&
        ctx->core_view_sym->is_generic && sema_tid_is_valid(ctx->core_types.type_u8)) {
        SemaGenericArg u8_arg = {.is_const = false, .is_dependent = false, .type_id = ctx->core_types.type_u8};
        ctx->core_types.type_u8_view = sema_instantiate_generic_type(
            ctx, ctx->core_view_sym, &u8_arg, 1, ctx->core_project_id, 0, ctx->core_view_sym->source, ctx->core_view_sym->span
        );
    }

    /* 6. Resolve non-generic func & let signatures across all projects */
    for (uint32_t p = 0; p < ctx->project_count; ++p) {
        resolve_func_and_let_sigs_in_ns(ctx, ctx->projects[p].root_ns);
    }

    /* 7. Verify full core trusted contract */
    sema_verify_core_contract(ctx);
}
