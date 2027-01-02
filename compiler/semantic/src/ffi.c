#include "sema_internal.h"

#include <string.h>

static bool check_c_abi_type_recursive(
    const SemaContext *ctx,
    SemanticTypeId tid,
    bool is_direct
) {
    if (sema_tid_is_symbolic(tid)) {
        const SemaSymType *st = sema_get_sym_type(ctx, tid);
        if (st == NULL) return false;
        switch (st->kind) {
        case SEMA_SYMTYPE_PARAM:
        case SEMA_SYMTYPE_REFERENCE:
            return true;
        case SEMA_SYMTYPE_FUNCTION:
            return st->data.func_info.call_conv != SEMANTIC_CALL_CONV_DEFAULT;
        case SEMA_SYMTYPE_GENERIC_APP: {
            const SemaSymbol *tsym = st->data.generic_app.template_sym;
            if (tsym == ctx->core_simd_sym || tsym == ctx->core_simd_mask_sym) return false;
            if (tsym == ctx->core_array_sym) {
                if (is_direct) return false;
                return st->data.generic_app.arg_count >= 1u &&
                       !st->data.generic_app.args[0].is_const &&
                       check_c_abi_type_recursive(ctx, st->data.generic_app.args[0].type_id, false);
            }
            const SyntaxNode *d = tsym->ast_decl;
            if (d->kind == SYNTAX_KIND_VARIANT_DECL) return false;
            return true; /* Generic struct/union fields checked completely on instantiation */
        }
        }
        return false;
    }

    const SemanticType *t = sema_get_type(ctx, tid);
    if (t == NULL) return false;
    switch (t->kind) {
    case SEMANTIC_TYPE_BOOL:
    case SEMANTIC_TYPE_I8:
    case SEMANTIC_TYPE_I16:
    case SEMANTIC_TYPE_I32:
    case SEMANTIC_TYPE_I64:
    case SEMANTIC_TYPE_ISIZE:
    case SEMANTIC_TYPE_U8:
    case SEMANTIC_TYPE_U16:
    case SEMANTIC_TYPE_U32:
    case SEMANTIC_TYPE_U64:
    case SEMANTIC_TYPE_USIZE:
    case SEMANTIC_TYPE_F32:
    case SEMANTIC_TYPE_F64:
    case SEMANTIC_TYPE_ENUM:
    case SEMANTIC_TYPE_REFERENCE:
        /* Stop recursion at data references */
        return true;
    case SEMANTIC_TYPE_FUNCTION:
        /* Default calling convention forbidden both directly and recursively inside aggregates (B5 方案 1) */
        return t->data.func_info.call_conv != SEMANTIC_CALL_CONV_DEFAULT;
    case SEMANTIC_TYPE_VARIANT:
    case SEMANTIC_TYPE_SIMD:
    case SEMANTIC_TYPE_SIMD_MASK:
        return false;
    case SEMANTIC_TYPE_ARRAY:
        if (is_direct) return false;
        return check_c_abi_type_recursive(ctx, t->data.array_info.element_type_id, false);
    case SEMANTIC_TYPE_STRUCT:
    case SEMANTIC_TYPE_UNION:
        if (!t->is_complete) return false;
        for (size_t i = 0; i < t->data.record.fields.count; ++i) {
            if (!check_c_abi_type_recursive(ctx, t->data.record.fields.data[i].type_id, false)) {
                return false;
            }
        }
        return true;
    }
    return false;
}

bool sema_check_c_abi_func_type(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    Span span,
    SemanticTypeId func_tid
) {
    const SemanticTypeId *params = NULL;
    size_t pcount = 0;
    SemanticCallConv cc = SEMANTIC_CALL_CONV_DEFAULT;
    SemanticReturnKind rk = SEMANTIC_RETURN_NONE;
    SemanticTypeId rtid = SEMANTIC_INVALID_ID;

    if (sema_tid_is_symbolic(func_tid)) {
        const SemaSymType *st = sema_get_sym_type(ctx, func_tid);
        if (st == NULL || st->kind != SEMA_SYMTYPE_FUNCTION) return false;
        params = st->data.func_info.param_tids;
        pcount = st->data.func_info.param_count;
        cc = st->data.func_info.call_conv;
        rk = st->data.func_info.return_kind;
        rtid = st->data.func_info.ret_tid;
    } else {
        const SemanticType *ft = sema_get_type(ctx, func_tid);
        if (ft == NULL || ft->kind != SEMANTIC_TYPE_FUNCTION) return false;
        params = ft->data.func_info.parameter_types.data;
        pcount = ft->data.func_info.parameter_types.count;
        cc = ft->data.func_info.call_conv;
        rk = ft->data.func_info.return_kind;
        rtid = ft->data.func_info.return_type_id;
    }
    if (cc == SEMANTIC_CALL_CONV_DEFAULT) return true;

    for (size_t i = 0; i < pcount; ++i) {
        if (!check_c_abi_type_recursive(ctx, params[i], true)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_C_ABI_TYPE, project_id, unit_index, source, span);
            return false;
        }
    }
    if (rk == SEMANTIC_RETURN_VALUE) {
        if (!check_c_abi_type_recursive(ctx, rtid, true)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_C_ABI_TYPE, project_id, unit_index, source, span);
            return false;
        }
    }
    return true;
}

static bool ext_sym_eq_sv(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const SemaContext *ctx = (const SemaContext *)eq_ctx;
    const StringView *name = (const StringView *)key;
    return ae_string_view_equal(ctx->ext_syms.data[existing_idx].name, *name);
}

bool sema_check_ffi_decl(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    Span span,
    const SemaParsedAnnotations *anns,
    bool is_func,
    bool is_generic,
    bool is_associated,
    SemanticCallConv call_conv,
    SemanticTypeId decl_tid,
    const SyntaxNode *body_or_init,
    bool is_var_storage,
    SemanticLinkage *out_linkage
) {
    (void)ns;
    *out_linkage = SEMANTIC_LINKAGE_INTERNAL;
    if (!anns->is_export && !anns->is_import) return true;

    if (is_generic || is_associated) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_FFI_DECL, project_id, unit_index, source, span);
        return false;
    }

    SemanticLinkage linkage = SEMANTIC_LINKAGE_INTERNAL;
    if (is_func) {
        if (call_conv == SEMANTIC_CALL_CONV_DEFAULT) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_FFI_DECL, project_id, unit_index, source, span);
            return false;
        }
        if (anns->is_import && body_or_init != NULL) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_FFI_DECL, project_id, unit_index, source, span);
            return false;
        }
        if (anns->is_export && body_or_init == NULL) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_FFI_DECL, project_id, unit_index, source, span);
            return false;
        }
    } else {
        const SemanticType *dt = sema_get_type(ctx, decl_tid);
        if (dt == NULL || dt->kind != SEMANTIC_TYPE_REFERENCE) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_FFI_DECL, project_id, unit_index, source, span);
            return false;
        }
        if (anns->is_import) {
            if (body_or_init != NULL) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_FFI_DECL, project_id, unit_index, source, span);
                return false;
            }
        } else {
            /* @export let must be a @static or @const storage object initialized with `= var expr` */
            if (body_or_init == NULL || !is_var_storage || (!anns->is_static && !anns->is_const)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_FFI_DECL, project_id, unit_index, source, span);
                return false;
            }
        }
    }

    if (anns->is_export) {
        linkage = SEMANTIC_LINKAGE_EXPORT;
    } else if (!anns->has_import_lib_key) {
        linkage = SEMANTIC_LINKAGE_IMPORT_STATIC;
    } else {
        const SemanticLibraryInputSlice libs = ctx->projects[project_id].input->libraries;
        bool found = false;
        for (size_t i = 0; i < libs.count; ++i) {
            if (ae_string_view_equal(libs.data[i].key, anns->import_lib_key)) {
                found = true;
                linkage = (libs.data[i].kind == SEMANTIC_LIBRARY_STATIC)
                              ? SEMANTIC_LINKAGE_IMPORT_STATIC
                              : SEMANTIC_LINKAGE_IMPORT_DYNAMIC;
                break;
            }
        }
        if (!found) {
            sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_LIBRARY_KEY, project_id, unit_index, source, anns->import_lib_key_span);
            return false;
        }
    }

    /* Runtime's @internal OS imports (trap / test / debug backtrace helpers) must not
     * lock external C symbol linkage (static vs dynamic) against downstream projects
     * like ae/os or user FFI bindings. */
    if (ctx->projects[project_id].input->is_runtime &&
        anns->is_import &&
        anns->visibility == SEMA_VIS_INTERNAL) {
        *out_linkage = linkage;
        return true;
    }

    /* Cross-project external symbol consistency table */
    uint64_t ext_hash = ae_hash_sv(anns->external_symbol);
    uint32_t ext_idx = ae_hash_index_find(
        &ctx->ext_sym_index, ext_hash, &anns->external_symbol,
        ext_sym_eq_sv, ctx
    );
    SemaExtSym *entry = (ext_idx != AE_HASH_INDEX_EMPTY) ? &ctx->ext_syms.data[ext_idx] : NULL;
    if (entry == NULL) {
        SemaExtSym ne;
        memset(&ne, 0, sizeof(ne));
        ne.name = anns->external_symbol;
        ne.is_func = is_func;
        ne.has_export = (linkage == SEMANTIC_LINKAGE_EXPORT);
        ne.has_import_static = (linkage == SEMANTIC_LINKAGE_IMPORT_STATIC);
        ne.has_import_dynamic = (linkage == SEMANTIC_LINKAGE_IMPORT_DYNAMIC);
        ne.first_source = source;
        ne.first_span = span;
        uint32_t new_idx = (uint32_t)ctx->ext_syms.count;
        sema_ext_sym_vec_push(&ctx->ext_syms, ne);
        ae_hash_index_insert_unique(&ctx->ext_sym_index, ext_hash, new_idx);
        *out_linkage = linkage;
        return true;
    }

    if (linkage == SEMANTIC_LINKAGE_EXPORT && entry->has_export) {
        sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_EXPORT_SYMBOL, project_id, unit_index, source, anns->external_symbol_span);
        return false;
    }
    if (entry->is_func != is_func) {
        sema_emit_error(ctx, SEMANTIC_ERROR_CONFLICTING_EXTERNAL_SYMBOL, project_id, unit_index, source, anns->external_symbol_span);
        return false;
    }
    if ((linkage == SEMANTIC_LINKAGE_IMPORT_STATIC && entry->has_import_dynamic) ||
        (linkage == SEMANTIC_LINKAGE_IMPORT_DYNAMIC && entry->has_import_static) ||
        (linkage == SEMANTIC_LINKAGE_IMPORT_DYNAMIC && entry->has_export) ||
        (linkage == SEMANTIC_LINKAGE_EXPORT && entry->has_import_dynamic)) {
        sema_emit_error(ctx, SEMANTIC_ERROR_CONFLICTING_EXTERNAL_SYMBOL, project_id, unit_index, source, anns->external_symbol_span);
        return false;
    }

    if (linkage == SEMANTIC_LINKAGE_EXPORT) entry->has_export = true;
    else if (linkage == SEMANTIC_LINKAGE_IMPORT_STATIC) entry->has_import_static = true;
    else if (linkage == SEMANTIC_LINKAGE_IMPORT_DYNAMIC) entry->has_import_dynamic = true;

    *out_linkage = linkage;
    return true;
}

bool sema_check_target_atomic_use(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    Span span,
    const SemanticIntrinsicInfo *info
) {
    if (info == NULL) return true;
    if (info->kind < SEMANTIC_INTRINSIC_ATOMIC_LOAD || info->kind > SEMANTIC_INTRINSIC_ATOMIC_CAS_WEAK) {
        return true;
    }
    const SemanticType *t = sema_get_type(ctx, info->target_type_id);
    if (t == NULL || !sema_target_supports_atomic(&ctx->target, t->size)) {
        sema_emit_error(ctx, SEMANTIC_ERROR_UNSUPPORTED_TARGET_ATOMIC, project_id, unit_index, source, span);
        return false;
    }
    return true;
}

static void check_entry_in_ns(SemaContext *ctx, const SemaNamespace *ns, bool is_active_entry_project) {
    for (size_t i = 0; i < ns->symbols.count; ++i) {
        const SemaSymbol *sym = ns->symbols.data[i];
        if (sym->poisoned || sym->kind != SEMA_SYM_FUNC || !sym->anns.is_entry) continue;
        const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)sym->ast_decl;
        bool sig_ok = (!sym->is_generic && fd->body != NULL && sym->sig_resolved);
        if (sig_ok) {
            const SemanticFunction *fn = &ctx->functions.data[sym->func_id];
            if (fn->call_conv != SEMANTIC_CALL_CONV_DEFAULT ||
                fn->parameter_count != 0 ||
                (fn->return_kind != SEMANTIC_RETURN_NONE && fn->return_kind != SEMANTIC_RETURN_NEVER)) {
                sig_ok = false;
            }
        }
        if (!sig_ok) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ENTRY_SIGNATURE, sym->project_id, sym->unit_index, sym->source, sym->span);
            if (is_active_entry_project) ctx->entry_count += 1;
            continue;
        }
        if (!is_active_entry_project) continue;
        ctx->entry_count += 1;
        if (ctx->entry_count > 1) {
            sema_emit_error(ctx, SEMANTIC_ERROR_MULTIPLE_ENTRIES, sym->project_id, sym->unit_index, sym->source, sym->span);
            continue;
        }
        ctx->has_entry = true;
        ctx->entry_func_id = sym->func_id;
        ctx->functions.data[sym->func_id].is_entry = true;
    }
    for (size_t i = 0; i < ns->children.count; ++i) {
        check_entry_in_ns(ctx, ns->children.data[i], is_active_entry_project);
    }
}

static void assign_link_names_in_ns(SemaContext *ctx, const SemaNamespace *ns) {
    for (size_t i = 0; i < ns->symbols.count; ++i) {
        const SemaSymbol *sym = ns->symbols.data[i];
        if (sym->poisoned) continue;
        if (sym->kind == SEMA_SYM_LET && sym->is_storage_obj && sym->global_id != SEMANTIC_INVALID_ID) {
            SemanticGlobal *g = &ctx->globals.data[sym->global_id];
            if (sym->anns.is_export || sym->anns.is_import) {
                g->link_name = ae_string_view_clone(ctx->result_arena, sym->anns.external_symbol);
            } else {
                g->link_name = sema_make_internal_link_name(ctx, sym->project_id, ns, NULL, sym->name, NULL, 0);
            }
        } else if (sym->kind == SEMA_SYM_FUNC && !sym->is_generic && sym->sig_resolved) {
            SemanticFunction *fn = &ctx->functions.data[sym->func_id];
            bool is_rt_c_hook = (sym->project_id == ctx->runtime_project_id && ns->parent == NULL &&
                                 (sym == ctx->rt_trap_sym || sym == ctx->rt_trap_at_sym ||
                                  sym == ctx->rt_test_fail_sym || sym == ctx->rt_test_abort_sym ||
                                  sym == ctx->rt_test_log_sym));
            if (is_rt_c_hook) {
                fn->link_name = ae_string_view_clone(ctx->result_arena, sym->name);
                fn->is_runtime_hook = true;
            } else if (sym->anns.is_export || sym->anns.is_import) {
                fn->link_name = ae_string_view_clone(ctx->result_arena, sym->anns.external_symbol);
            } else {
                fn->link_name = sema_make_internal_link_name(ctx, sym->project_id, ns, NULL, sym->name, NULL, 0);
            }
        } else if (sym->kind == SEMA_SYM_TYPE && !sym->is_generic) {
            for (size_t a = 0; a < sym->assoc_decls.count; ++a) {
                const SemaAssocDecl *ad = sym->assoc_decls.data[a];
                if (ad->poisoned || ad->is_generic) continue;
                if (!ad->is_func && ad->is_storage_obj && ad->global_id != SEMANTIC_INVALID_ID) {
                    ctx->globals.data[ad->global_id].link_name =
                        sema_make_internal_link_name(ctx, ad->project_id, ns, sym, ad->name, NULL, 0);
                } else if (ad->is_func && ad->sig_resolved) {
                    SemanticFunction *fn = &ctx->functions.data[ad->func_id];
                    fn->link_name = sema_make_internal_link_name(ctx, ad->project_id, ns, sym, ad->name, NULL, 0);
                }
            }
        }
    }
    for (size_t i = 0; i < ns->children.count; ++i) {
        assign_link_names_in_ns(ctx, ns->children.data[i]);
    }
}

void sema_stage6_entry_and_freeze(SemaContext *ctx, SemanticProgram *out_prog) {
    ctx->current_stage = 6;
    for (uint32_t p = 0; p < ctx->project_count; ++p) {
        bool is_active_entry = (ctx->options->kind == SEMANTIC_BUILD_KIND_NORMAL &&
                                p == ctx->entry_project_id);
        check_entry_in_ns(ctx, ctx->projects[p].root_ns, is_active_entry);
    }
    if (ctx->options->kind == SEMANTIC_BUILD_KIND_TEST) {
        for (size_t i = 0; i < ctx->test_syms.count; ++i) {
            const SemaSymbol *sym = ctx->test_syms.data[i];
            if (sym->poisoned || !sym->sig_resolved || sym->func_id == SEMANTIC_INVALID_ID) continue;
            const SemanticFunction *fn = &ctx->functions.data[sym->func_id];
            SemanticTestCase tc;
            memset(&tc, 0, sizeof(tc));
            tc.function_id = sym->func_id;
            tc.qualified_name = fn->qualified_name;
            tc.expect_trap = sym->anns.expect_trap;
            tc.has_expect_trap_msg = sym->anns.has_expect_trap_msg;
            tc.expect_trap_msg = sym->anns.expect_trap_msg;
            tc.source = sym->source;
            tc.span = sym->span;
            sema_test_vec_push(&ctx->tests, tc);
        }
    }
    for (uint32_t p = 0; p < ctx->project_count; ++p) {
        assign_link_names_in_ns(ctx, ctx->projects[p].root_ns);
    }
    /* Ensure generic instances also have canonical, order-independent link_names */
    for (size_t i = 0; i < ctx->gfunc_insts.count; ++i) {
        const SemaGenericFuncInst *fi = &ctx->gfunc_insts.data[i];
        SemanticFunction *fn = &ctx->functions.data[fi->concrete_fid];
        if (fn->link_name.length == 0) {
            fn->link_name = sema_make_internal_link_name(
                ctx, fi->decl_project_id, fi->decl_ns, fi->owner_type_sym,
                fi->ast_decl->name->value, fi->args, fi->total_arg_count
            );
        }
    }
    for (size_t i = 0; i < ctx->gglobal_insts.count; ++i) {
        const SemaGenericGlobalInst *gi = &ctx->gglobal_insts.data[i];
        if (gi->is_storage_obj && gi->global_id != SEMANTIC_INVALID_ID) {
            SemanticGlobal *g = &ctx->globals.data[gi->global_id];
            if (g->link_name.length == 0) {
                g->link_name = sema_make_internal_link_name(
                    ctx, gi->assoc_decl->project_id, gi->assoc_decl->owner_ns,
                    gi->assoc_decl->owner_type_sym, gi->assoc_decl->name,
                    gi->owner_args, gi->owner_arg_count
                );
            }
        }
    }
    (void)out_prog;
}
