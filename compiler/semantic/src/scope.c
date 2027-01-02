#include "sema_internal.h"

#include <string.h>

static bool sv_eq_lit(StringView sv, const char *lit) {
    return ae_string_view_equal(sv, ae_string_view_from_cstr(lit));
}

static bool sv_starts_with_lit(StringView sv, const char *lit) {
    return ae_string_view_starts_with(sv, ae_string_view_from_cstr(lit));
}

bool sema_parse_call_conv(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    const SyntaxIdentifier *cc_id,
    SemanticCallConv *out_cc
) {
    if (cc_id == NULL) {
        *out_cc = SEMANTIC_CALL_CONV_DEFAULT;
        return true;
    }
    if (sv_eq_lit(cc_id->value, "cdecl")) {
        *out_cc = SEMANTIC_CALL_CONV_CDECL;
        return true;
    }
    if (sv_eq_lit(cc_id->value, "system")) {
        *out_cc = SEMANTIC_CALL_CONV_SYSTEM;
        return true;
    }
    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_CALL_CONV, project_id, unit_index, source, cc_id->header.span);
    *out_cc = SEMANTIC_CALL_CONV_DEFAULT;
    return false;
}

bool sema_parse_annotations(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    SyntaxNodeSlice anns,
    int target_kind, /* 0=type, 1=let, 2=func, 3=field, 4=case/member/param */
    bool is_associated,
    bool is_complete_struct_or_union,
    SemaVisibility default_vis,
    SemaParsedAnnotations *out
) {
    memset(out, 0, sizeof(*out));
    out->visibility = default_vis;
    out->resolved_linkage = SEMANTIC_LINKAGE_INTERNAL;
    bool ok = true;
    bool has_role = false;

    for (size_t i = 0; i < anns.count; ++i) {
        const SyntaxAnnotation *ann = (const SyntaxAnnotation *)anns.data[i];
        StringView name = ann->name->value;
        Span span = ann->header.span;

        if (sv_eq_lit(name, "public") || sv_eq_lit(name, "internal")) {
            bool is_pub = sv_eq_lit(name, "public");
            if (target_kind == 4) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (ann->has_argument_list) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (out->has_visibility) {
                bool same = (is_pub && out->visibility == SEMA_VIS_PUBLIC) ||
                            (!is_pub && out->visibility == SEMA_VIS_INTERNAL);
                sema_emit_error(
                    ctx,
                    same ? SEMANTIC_ERROR_DUPLICATE_ANNOTATION : SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS,
                    project_id,
                    unit_index,
                    source,
                    span
                );
                ok = false;
                continue;
            }
            out->has_visibility = true;
            out->visibility = is_pub ? SEMA_VIS_PUBLIC : SEMA_VIS_INTERNAL;
        } else if (sv_eq_lit(name, "entry")) {
            if (target_kind != 2 || is_associated) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (ann->has_argument_list) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (out->is_entry) {
                sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_ANNOTATION, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (has_role) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            out->is_entry = true;
            has_role = true;
        } else if (sv_eq_lit(name, "test")) {
            if (target_kind != 2 || is_associated) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (ann->has_argument_list) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (out->is_test) {
                sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_ANNOTATION, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (has_role) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            out->is_test = true;
            out->test_span = span;
            has_role = true;
        } else if (sv_eq_lit(name, "expect_trap")) {
            if (target_kind != 2 || is_associated) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (out->expect_trap) {
                sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_ANNOTATION, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (ann->has_argument_list) {
                if (ann->arguments.count != 1 ||
                    ann->arguments.data[0]->kind != SYNTAX_KIND_STRING_LITERAL_EXPR) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, project_id, unit_index, source, span);
                    ok = false;
                    continue;
                }
                const SyntaxStringLiteralExpr *sl = (const SyntaxStringLiteralExpr *)ann->arguments.data[0];
                StringView decoded = {NULL, 0};
                if (!sema_decode_string_literal(ctx->result_arena, sl->raw_value, &decoded) ||
                    decoded.length == 0 || memchr(decoded.data, '\0', decoded.length) != NULL) {
                    sema_emit_error(
                        ctx,
                        SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS,
                        project_id,
                        unit_index,
                        source,
                        sl->header.span
                    );
                    ok = false;
                    continue;
                }
                out->has_expect_trap_msg = true;
                out->expect_trap_msg = decoded;
            }
            out->expect_trap = true;
            out->expect_trap_span = span;
        } else if (sv_eq_lit(name, "intrinsic")) {
            if (project_id != ctx->core_project_id) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INTRINSIC_OUTSIDE_CORE, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (target_kind > 2) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (ann->has_argument_list) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (out->is_intrinsic) {
                sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_ANNOTATION, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (has_role || out->has_align) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            out->is_intrinsic = true;
            has_role = true;
        } else if (sv_eq_lit(name, "align")) {
            if (target_kind != 0 || !is_complete_struct_or_union) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (!ann->has_argument_list || ann->arguments.count != 1) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (out->has_align) {
                sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_ANNOTATION, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (out->is_intrinsic) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            out->has_align = true;
            out->align_expr = ann->arguments.data[0];
            out->align_span = span;
        } else if (sv_eq_lit(name, "export")) {
            if ((target_kind != 1 && target_kind != 2) || is_associated) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (out->is_export) {
                sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_ANNOTATION, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (has_role) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (!ann->has_argument_list || ann->arguments.count != 1 ||
                ann->arguments.data[0]->kind != SYNTAX_KIND_STRING_LITERAL_EXPR) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            const SyntaxStringLiteralExpr *sl = (const SyntaxStringLiteralExpr *)ann->arguments.data[0];
            StringView decoded = {NULL, 0};
            if (!sema_decode_string_literal(ctx->scratch, sl->raw_value, &decoded) ||
                decoded.length == 0 || memchr(decoded.data, '\0', decoded.length) != NULL ||
                sv_starts_with_lit(decoded, "__ae_")) {
                sema_emit_error(
                    ctx,
                    SEMANTIC_ERROR_INVALID_EXTERNAL_SYMBOL_NAME,
                    project_id,
                    unit_index,
                    source,
                    sl->header.span
                );
                ok = false;
                continue;
            }
            out->is_export = true;
            out->external_symbol = decoded;
            out->external_symbol_span = sl->header.span;
            has_role = true;
        } else if (sv_eq_lit(name, "import")) {
            if ((target_kind != 1 && target_kind != 2) || is_associated) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (out->is_import) {
                sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_ANNOTATION, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (has_role) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (!ann->has_argument_list || (ann->arguments.count != 1 && ann->arguments.count != 2)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            const SyntaxNode *sym_arg = NULL;
            if (ann->arguments.count == 1) {
                sym_arg = ann->arguments.data[0];
            } else {
                const SyntaxNode *lib_arg = ann->arguments.data[0];
                sym_arg = ann->arguments.data[1];
                if (lib_arg->kind != SYNTAX_KIND_NAMED) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, project_id, unit_index, source, lib_arg->span);
                    ok = false;
                    continue;
                }
                const SyntaxNamed *named = (const SyntaxNamed *)lib_arg;
                if (named->segments.count != 1) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, project_id, unit_index, source, lib_arg->span);
                    ok = false;
                    continue;
                }
                const SyntaxNameSegment *seg = (const SyntaxNameSegment *)named->segments.data[0];
                if (seg->generic_arguments.count != 0) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, project_id, unit_index, source, lib_arg->span);
                    ok = false;
                    continue;
                }
                out->has_import_lib_key = true;
                out->import_lib_key = seg->identifier->value;
                out->import_lib_key_span = lib_arg->span;
            }
            if (sym_arg->kind != SYNTAX_KIND_STRING_LITERAL_EXPR) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, project_id, unit_index, source, sym_arg->span);
                ok = false;
                continue;
            }
            const SyntaxStringLiteralExpr *sl = (const SyntaxStringLiteralExpr *)sym_arg;
            StringView decoded = {NULL, 0};
            if (!sema_decode_string_literal(ctx->scratch, sl->raw_value, &decoded) ||
                decoded.length == 0 || memchr(decoded.data, '\0', decoded.length) != NULL) {
                sema_emit_error(
                    ctx,
                    SEMANTIC_ERROR_INVALID_EXTERNAL_SYMBOL_NAME,
                    project_id,
                    unit_index,
                    source,
                    sl->header.span
                );
                ok = false;
                continue;
            }
            out->is_import = true;
            out->external_symbol = decoded;
            out->external_symbol_span = sl->header.span;
            has_role = true;
        } else if (sv_eq_lit(name, "static") || sv_eq_lit(name, "const") || sv_eq_lit(name, "thread_local")) {
            bool is_st = sv_eq_lit(name, "static");
            bool is_co = sv_eq_lit(name, "const");
            bool is_tl = sv_eq_lit(name, "thread_local");
            if (target_kind != 1) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (ann->has_argument_list) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if ((is_st && out->is_static) || (is_co && out->is_const) || (is_tl && out->is_thread_local)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_ANNOTATION, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (sema_anns_has_storage(out)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (is_st) out->is_static = true;
            else if (is_co) out->is_const = true;
            else out->is_thread_local = true;
            out->storage_ann_span = span;
        } else if (sv_eq_lit(name, "cold") || sv_eq_lit(name, "noinline")) {
            bool is_cold = sv_eq_lit(name, "cold");
            if (target_kind != 2) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (ann->has_argument_list) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if ((is_cold && out->is_cold) || (!is_cold && out->is_noinline)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_ANNOTATION, project_id, unit_index, source, span);
                ok = false;
                continue;
            }
            if (is_cold) {
                out->is_cold = true;
                out->cold_span = span;
            } else {
                out->is_noinline = true;
                out->noinline_span = span;
            }
        } else {
            sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_ANNOTATION, project_id, unit_index, source, span);
            ok = false;
        }
    }

    if (out->expect_trap && !out->is_test) {
        sema_emit_error(
            ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, project_id, unit_index, source, out->expect_trap_span
        );
        ok = false;
    }
    if (out->is_test && out->visibility == SEMA_VIS_PUBLIC) {
        sema_emit_error(
            ctx, SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS, project_id, unit_index, source, out->test_span
        );
        ok = false;
    }
    if ((out->is_cold || out->is_noinline) && (out->is_import || out->is_intrinsic)) {
        Span conflict_span = out->is_cold ? out->cold_span : out->noinline_span;
        sema_emit_error(
            ctx, SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS, project_id, unit_index, source, conflict_span
        );
        ok = false;
    }
    if (sema_anns_has_storage(out) && (out->is_import || out->is_intrinsic)) {
        sema_emit_error(
            ctx, SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS, project_id, unit_index, source, out->storage_ann_span
        );
        ok = false;
    }
    if (out->is_thread_local && out->is_export) {
        sema_emit_error(
            ctx, SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS, project_id, unit_index, source, out->storage_ann_span
        );
        ok = false;
    }

    return ok;
}

static bool ns_sym_eq_sv(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const SemaNamespace *ns = (const SemaNamespace *)eq_ctx;
    const StringView *name = (const StringView *)key;
    return ae_string_view_equal(ns->symbols.data[existing_idx]->name, *name);
}

static bool ns_child_eq_sv(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const SemaNamespace *ns = (const SemaNamespace *)eq_ctx;
    const StringView *name = (const StringView *)key;
    return ae_string_view_equal(ns->children.data[existing_idx]->name, *name);
}

static bool proj_root_eq_sv(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const SemaProject *proj = (const SemaProject *)eq_ctx;
    const StringView *name = (const StringView *)key;
    return ae_string_view_equal(proj->root_table.data[existing_idx].name, *name);
}

static bool assoc_decl_eq_sv(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const SemaSymbol *type_sym = (const SemaSymbol *)eq_ctx;
    const StringView *name = (const StringView *)key;
    return ae_string_view_equal(type_sym->assoc_decls.data[existing_idx]->name, *name);
}

static bool fn_local_eq_sv(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const SemaFnCtx *fn_ctx = (const SemaFnCtx *)eq_ctx;
    const StringView *name = (const StringView *)key;
    return ae_string_view_equal(fn_ctx->scope_locals.data[existing_idx].name, *name);
}

SemaSymbol *sema_lookup_in_ns(const SemaNamespace *ns, StringView name) {
    uint32_t idx = ae_hash_index_find(&ns->sym_index, ae_hash_sv(name), &name, ns_sym_eq_sv, ns);
    return (idx != AE_HASH_INDEX_EMPTY) ? ns->symbols.data[idx] : NULL;
}

SemaNamespace *sema_lookup_child_ns(const SemaNamespace *ns, StringView name) {
    uint32_t idx = ae_hash_index_find(&ns->child_index, ae_hash_sv(name), &name, ns_child_eq_sv, ns);
    return (idx != AE_HASH_INDEX_EMPTY) ? ns->children.data[idx] : NULL;
}

const SemaRootEntry *sema_lookup_root(const SemaProject *proj, StringView name) {
    uint32_t idx = ae_hash_index_find(&proj->root_index, ae_hash_sv(name), &name, proj_root_eq_sv, proj);
    return (idx != AE_HASH_INDEX_EMPTY) ? &proj->root_table.data[idx] : NULL;
}

SemaAssocDecl *sema_find_assoc_decl(const SemaSymbol *type_sym, StringView name) {
    if (type_sym == NULL) {
        return NULL;
    }
    uint32_t idx = ae_hash_index_find(&type_sym->assoc_index, ae_hash_sv(name), &name, assoc_decl_eq_sv, type_sym);
    return (idx != AE_HASH_INDEX_EMPTY) ? type_sym->assoc_decls.data[idx] : NULL;
}

bool sema_symbol_visible_from(const SemaSymbol *sym, uint32_t from_project_id) {
    if (sym == NULL) {
        return false;
    }
    if (sym->project_id == from_project_id) {
        return true;
    }
    return sym->visibility == SEMA_VIS_PUBLIC;
}

bool sema_assoc_visible_from(const SemaAssocDecl *ad, uint32_t from_project_id) {
    if (ad == NULL) {
        return false;
    }
    if (ad->project_id == from_project_id) {
        return true;
    }
    return ad->visibility == SEMA_VIS_PUBLIC;
}

bool sema_check_no_shadowing(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const SemaFnCtx *fn_ctx,
    const Source *source,
    StringView name,
    Span span
) {
    /* 1. Function lexical scopes & generic parameters */
    if (fn_ctx != NULL) {
        if (ae_hash_index_find(&fn_ctx->scope_local_index, ae_hash_sv(name), &name, fn_local_eq_sv, fn_ctx) != AE_HASH_INDEX_EMPTY) {
            sema_emit_error(ctx, SEMANTIC_ERROR_SHADOWING_FORBIDDEN, project_id, unit_index, source, span);
            return false;
        }
        if (fn_ctx->subst != NULL) {
            for (size_t i = 0; i < fn_ctx->subst->count; ++i) {
                if (ae_string_view_equal(fn_ctx->subst->param_names[i], name)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_SHADOWING_FORBIDDEN, project_id, unit_index, source, span);
                    return false;
                }
            }
        }
    }
    /* 2. Current namespace direct declarations (non-root child subdirs require root-qualified path and do not shadow) */
    if (ns != NULL) {
        if (sema_lookup_in_ns(ns, name) != NULL) {
            sema_emit_error(ctx, SEMANTIC_ERROR_SHADOWING_FORBIDDEN, project_id, unit_index, source, span);
            return false;
        }
    }
    /* 3. Project root table: forbid shadowing root decls & core decls,
     *    but keep local bindings disjoint from path containers (root subdirs & dep keys) */
    const SemaProject *proj = &ctx->projects[project_id];
    const SemaRootEntry *re = sema_lookup_root(proj, name);
    if (re != NULL && !sema_root_entry_is_ns_or_dep(re)) {
        sema_emit_error(ctx, SEMANTIC_ERROR_SHADOWING_FORBIDDEN, project_id, unit_index, source, span);
        return false;
    }
    return true;
}

bool sema_resolve_named_head(
    SemaContext *ctx,
    uint32_t project_id,
    const SemaNamespace *ns,
    const SemaFnCtx *fn_ctx,
    StringView name,
    bool prefer_path_container,
    SemaSymbol **out_sym,
    SemaNamespace **out_ns,
    SemanticTypeId *out_param_tid,
    bool *out_is_const_param,
    uint64_t *out_const_param_val,
    const SyntaxNode **out_const_param_expr,
    SemaLocalEntry **out_local
) {
    if (out_sym != NULL) *out_sym = NULL;
    if (out_ns != NULL) *out_ns = NULL;
    if (out_param_tid != NULL) *out_param_tid = SEMANTIC_INVALID_ID;
    if (out_is_const_param != NULL) *out_is_const_param = false;
    if (out_const_param_val != NULL) *out_const_param_val = 0;
    if (out_const_param_expr != NULL) *out_const_param_expr = NULL;
    if (out_local != NULL) *out_local = NULL;

    /* 1. Lexical scopes (inner to outer).
     *    When immediately followed by `::` (prefer_path_container == true), local value bindings
     *    cannot act as path containers, so resolve generic params / current ns / root path
     *    containers first and only fall back to local bindings for accurate error reporting. */
    uint32_t fallback_local_idx = AE_HASH_INDEX_EMPTY;
    if (fn_ctx != NULL) {
        uint32_t lidx = ae_hash_index_find(&fn_ctx->scope_local_index, ae_hash_sv(name), &name, fn_local_eq_sv, fn_ctx);
        if (lidx != AE_HASH_INDEX_EMPTY) {
            if (!prefer_path_container) {
                if (out_local != NULL) *out_local = &fn_ctx->scope_locals.data[lidx];
                return true;
            }
            fallback_local_idx = lidx;
        }
        if (fn_ctx->subst != NULL) {
            for (size_t i = fn_ctx->subst->count; i > 0; --i) {
                size_t idx = i - 1;
                if (ae_string_view_equal(fn_ctx->subst->param_names[idx], name)) {
                    const SemaGenericArg *a = &fn_ctx->subst->args[idx];
                    if (a->is_const) {
                        if (out_is_const_param != NULL) *out_is_const_param = true;
                        if (a->is_dependent) {
                            if (out_const_param_expr != NULL) *out_const_param_expr = a->const_expr;
                        } else {
                            if (out_const_param_val != NULL) *out_const_param_val = a->const_usize;
                        }
                    } else {
                        if (out_param_tid != NULL) *out_param_tid = a->type_id;
                    }
                    return true;
                }
            }
        }
    }

    /* 2. Current namespace direct declarations (NOT intermediate parents) */
    if (ns != NULL) {
        SemaSymbol *s = sema_lookup_in_ns(ns, name);
        if (s != NULL) {
            if (out_sym != NULL) *out_sym = s;
            return true;
        }
    }

    /* 3. Project root table (root decls, root subdirs, dep keys, core mounted root) */
    const SemaProject *proj = &ctx->projects[project_id];
    const SemaRootEntry *re = sema_lookup_root(proj, name);
    if (re != NULL) {
        switch (re->kind) {
        case SEMA_ROOT_OWN_DECL:
        case SEMA_ROOT_CORE_DECL:
            if (out_sym != NULL) *out_sym = re->sym;
            return true;
        case SEMA_ROOT_OWN_SUBNS:
        case SEMA_ROOT_CORE_SUBNS:
            if (out_ns != NULL) *out_ns = re->ns;
            return true;
        case SEMA_ROOT_DEP_KEY:
            if (out_ns != NULL) *out_ns = ctx->projects[re->target_project_id].root_ns;
            return true;
        }
    }

    if (fallback_local_idx != AE_HASH_INDEX_EMPTY) {
        if (out_local != NULL) *out_local = &fn_ctx->scope_locals.data[fallback_local_idx];
        return true;
    }

    return false;
}

static SemaNamespace *create_namespace(
    SemaContext *ctx,
    uint32_t project_id,
    SemaNamespace *parent,
    StringView name
) {
    SemaNamespace *ns = (SemaNamespace *)ae_arena_calloc(ctx->scratch, 1, sizeof(SemaNamespace));
    ns->name = name;
    ns->project_id = project_id;
    ns->parent = parent;
    ns->symbols = sema_sym_vec_make(ctx->scratch);
    ns->sym_index = ae_hash_index_make(ctx->scratch);
    ns->children = sema_ns_vec_make(ctx->scratch);
    ns->child_index = ae_hash_index_make(ctx->scratch);
    if (parent == NULL || parent->full_path.length == 0) {
        ns->full_path = name;
    } else {
        ns->full_path = sema_arena_printf(
            ctx->scratch,
            "%.*s::%.*s",
            (int)parent->full_path.length,
            parent->full_path.data,
            (int)name.length,
            name.data
        );
    }
    return ns;
}

static SemaNamespace *ensure_unit_namespace(
    SemaContext *ctx,
    uint32_t project_id,
    SemaNamespace *root,
    StringView rel_path
) {
    /* Strip filename (everything after last '/') */
    size_t last_slash = SIZE_MAX;
    for (size_t i = 0; i < rel_path.length; ++i) {
        if (rel_path.data[i] == '/') {
            last_slash = i;
        }
    }
    if (last_slash == SIZE_MAX) {
        return root;
    }

    SemaNamespace *cur = root;
    size_t pos = 0;
    while (pos < last_slash) {
        size_t next = pos;
        while (next < last_slash && rel_path.data[next] != '/') {
            next += 1;
        }
        StringView seg = ae_string_view_make(rel_path.data + pos, next - pos);
        SemaNamespace *child = sema_lookup_child_ns(cur, seg);
        if (child == NULL) {
            child = create_namespace(ctx, project_id, cur, seg);
            uint32_t cidx = (uint32_t)cur->children.count;
            sema_ns_vec_push(&cur->children, child);
            ae_hash_index_insert_unique(&cur->child_index, ae_hash_sv(seg), cidx);
        }
        cur = child;
        pos = next + 1;
    }
    return cur;
}

static void check_generic_param_list_stage1(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    SyntaxNodeSlice gparams
) {
    for (size_t i = 0; i < gparams.count; ++i) {
        const SyntaxGenericParameter *gp = (const SyntaxGenericParameter *)gparams.data[i];
        if (gp->annotations.count > 0) {
            for (size_t a = 0; a < gp->annotations.count; ++a) {
                sema_emit_error(
                    ctx,
                    SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET,
                    project_id,
                    unit_index,
                    source,
                    gp->annotations.data[a]->span
                );
            }
        }
        for (size_t j = 0; j < i; ++j) {
            const SyntaxGenericParameter *prev = (const SyntaxGenericParameter *)gparams.data[j];
            if (ae_string_view_equal(gp->name->value, prev->name->value)) {
                sema_emit_error(
                    ctx,
                    SEMANTIC_ERROR_DUPLICATE_DECLARATION,
                    project_id,
                    unit_index,
                    source,
                    gp->name->header.span
                );
                break;
            }
        }
    }
}

static bool decl_has_member_name(const SemaSymbol *type_sym, StringView name) {
    const SyntaxNode *n = type_sym->ast_decl;
    if (n->kind == SYNTAX_KIND_STRUCT_DECL) {
        const SyntaxStructDecl *d = (const SyntaxStructDecl *)n;
        for (size_t i = 0; i < d->fields.count; ++i) {
            const SyntaxField *f = (const SyntaxField *)d->fields.data[i];
            if (ae_string_view_equal(f->name->value, name)) return true;
        }
    } else if (n->kind == SYNTAX_KIND_UNION_DECL) {
        const SyntaxUnionDecl *d = (const SyntaxUnionDecl *)n;
        for (size_t i = 0; i < d->fields.count; ++i) {
            const SyntaxField *f = (const SyntaxField *)d->fields.data[i];
            if (ae_string_view_equal(f->name->value, name)) return true;
        }
    } else if (n->kind == SYNTAX_KIND_VARIANT_DECL) {
        const SyntaxVariantDecl *d = (const SyntaxVariantDecl *)n;
        for (size_t i = 0; i < d->cases.count; ++i) {
            const SyntaxVariantCase *c = (const SyntaxVariantCase *)d->cases.data[i];
            if (ae_string_view_equal(c->name->value, name)) return true;
        }
    } else if (n->kind == SYNTAX_KIND_ENUM_DECL) {
        const SyntaxEnumDecl *d = (const SyntaxEnumDecl *)n;
        for (size_t i = 0; i < d->members.count; ++i) {
            const SyntaxEnumMember *m = (const SyntaxEnumMember *)d->members.data[i];
            if (ae_string_view_equal(m->name->value, name)) return true;
        }
    }
    return false;
}

static SyntaxNodeSlice type_decl_generic_params(const SyntaxNode *decl) {
    if (decl->kind == SYNTAX_KIND_STRUCT_DECL) return ((const SyntaxStructDecl *)decl)->generic_parameters;
    if (decl->kind == SYNTAX_KIND_UNION_DECL) return ((const SyntaxUnionDecl *)decl)->generic_parameters;
    if (decl->kind == SYNTAX_KIND_VARIANT_DECL) return ((const SyntaxVariantDecl *)decl)->generic_parameters;
    return (SyntaxNodeSlice){NULL, 0};
}

static bool compute_has_public_descendant(SemaNamespace *ns) {
    bool pub = false;
    for (size_t i = 0; i < ns->symbols.count; ++i) {
        if (ns->symbols.data[i]->visibility == SEMA_VIS_PUBLIC) {
            pub = true;
        }
    }
    for (size_t i = 0; i < ns->children.count; ++i) {
        if (compute_has_public_descendant(ns->children.data[i])) {
            pub = true;
        }
    }
    ns->has_public_descendant = pub;
    return pub;
}

static void add_root_entry(
    SemaContext *ctx,
    SemaProject *proj,
    SemaRootEntry entry,
    uint32_t unit_index,
    const Source *source,
    Span span
) {
    if (sema_lookup_root(proj, entry.name) != NULL) {
        sema_emit_error(
            ctx,
            SEMANTIC_ERROR_DUPLICATE_DECLARATION,
            proj->project_id,
            unit_index,
            source,
            span
        );
        return;
    }
    uint32_t ridx = (uint32_t)proj->root_table.count;
    sema_root_entry_vec_push(&proj->root_table, entry);
    ae_hash_index_insert_unique(&proj->root_index, ae_hash_sv(entry.name), ridx);
}

static void check_subns_shadowing_recursive(
    SemaContext *ctx,
    const SemaProject *proj,
    const SemaNamespace *ns
) {
    /* Non-root namespace declarations cannot shadow root-visible names,
     * and child sub-namespace names cannot collide with sibling symbols in the same parent ns. */
    for (size_t i = 0; i < ns->symbols.count; ++i) {
        SemaSymbol *sym = ns->symbols.data[i];
        if (ns->parent != NULL && sema_lookup_root(proj, sym->name) != NULL) {
            sema_emit_error(
                ctx,
                SEMANTIC_ERROR_SHADOWING_FORBIDDEN,
                sym->project_id,
                sym->unit_index,
                sym->source,
                sym->span
            );
        }
        /* Check generic parameters of top-level decls against current ns & root table */
        SyntaxNodeSlice gparams = {NULL, 0};
        if (sym->kind == SEMA_SYM_TYPE) {
            gparams = type_decl_generic_params(sym->ast_decl);
        } else if (sym->kind == SEMA_SYM_FUNC) {
            gparams = ((const SyntaxFuncDecl *)sym->ast_decl)->generic_parameters;
        }
        for (size_t g = 0; g < gparams.count; ++g) {
            const SyntaxGenericParameter *gp = (const SyntaxGenericParameter *)gparams.data[g];
            if (sema_lookup_in_ns(ns, gp->name->value) != NULL ||
                sema_lookup_root(proj, gp->name->value) != NULL) {
                sema_emit_error(
                    ctx,
                    SEMANTIC_ERROR_SHADOWING_FORBIDDEN,
                    sym->project_id,
                    sym->unit_index,
                    sym->source,
                    gp->name->header.span
                );
            }
        }
        /* Check associated func own generic params against owner generic params, current ns & root */
        if (sym->kind == SEMA_SYM_TYPE) {
            SyntaxNodeSlice owner_gp = type_decl_generic_params(sym->ast_decl);
            for (size_t a = 0; a < sym->assoc_decls.count; ++a) {
                const SemaAssocDecl *ad = sym->assoc_decls.data[a];
                if (!ad->is_func) continue;
                const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)ad->ast_decl;
                for (size_t g = 0; g < fd->generic_parameters.count; ++g) {
                    const SyntaxGenericParameter *gp =
                        (const SyntaxGenericParameter *)fd->generic_parameters.data[g];
                    bool dup_owner = false;
                    for (size_t og = 0; og < owner_gp.count; ++og) {
                        const SyntaxGenericParameter *ogp =
                            (const SyntaxGenericParameter *)owner_gp.data[og];
                        if (ae_string_view_equal(gp->name->value, ogp->name->value)) {
                            dup_owner = true;
                            break;
                        }
                    }
                    if (dup_owner ||
                        sema_lookup_in_ns(ns, gp->name->value) != NULL ||
                        sema_lookup_root(proj, gp->name->value) != NULL) {
                        sema_emit_error(
                            ctx,
                            SEMANTIC_ERROR_SHADOWING_FORBIDDEN,
                            ad->project_id,
                            ad->unit_index,
                            ad->source,
                            gp->name->header.span
                        );
                    }
                }
            }
        }
    }

    for (size_t i = 0; i < ns->children.count; ++i) {
        SemaNamespace *child = ns->children.data[i];
        /* Non-root child subdir name cannot collide with sibling symbol in same parent ns
         * (root-level collisions are already reported once in Pass 1D add_root_entry) */
        if (ns->parent != NULL) {
            SemaSymbol *conflict = sema_lookup_in_ns(ns, child->name);
            if (conflict != NULL) {
                sema_emit_error(
                    ctx,
                    SEMANTIC_ERROR_DUPLICATE_DECLARATION,
                    conflict->project_id,
                    conflict->unit_index,
                    conflict->source,
                    conflict->span
                );
            }
        }
        check_subns_shadowing_recursive(ctx, proj, child);
    }
}

void sema_stage1_collect(SemaContext *ctx) {
    ctx->current_stage = 1;
    ctx->project_count = (uint32_t)ctx->input->projects.count;
    ctx->projects = (SemaProject *)ae_arena_calloc(ctx->scratch, ctx->project_count, sizeof(SemaProject));

    for (uint32_t p = 0; p < ctx->project_count; ++p) {
        const SemanticProjectInput *pi = &ctx->input->projects.data[p];
        ctx->projects[p].project_id = p;
        ctx->projects[p].input = pi;
        ctx->projects[p].root_ns = create_namespace(ctx, p, NULL, AE_STRING_VIEW_LIT(""));
        ctx->projects[p].root_table = sema_root_entry_vec_make(ctx->scratch);
        ctx->projects[p].root_index = ae_hash_index_make(ctx->scratch);
        if (pi->is_core) ctx->core_project_id = p;
        if (pi->is_runtime) ctx->runtime_project_id = p;
        if (pi->is_entry) ctx->entry_project_id = p;
    }

    /* Check core has no dependencies */
    if (ctx->input->projects.data[ctx->core_project_id].dependencies.count > 0) {
        sema_emit_error_msg(
            ctx,
            SEMANTIC_ERROR_CORE_INVALID_DEPENDENCY,
            ctx->core_project_id,
            0,
            NULL,
            (Span){0, 0},
            "core project must not declare external dependencies"
        );
    }

    /* Pass 1A: create namespaces and collect all namespace-level declarations */
    for (uint32_t p = 0; p < ctx->project_count; ++p) {
        const SemanticProjectInput *pi = ctx->projects[p].input;
        for (uint32_t u = 0; u < (uint32_t)pi->units.count; ++u) {
            const SemanticUnitInput *unit = &pi->units.data[u];
            SemaNamespace *ns = ensure_unit_namespace(ctx, p, ctx->projects[p].root_ns, unit->rel_path);
            const SyntaxProgram *ast = unit->ast;
            for (size_t d = 0; d < ast->declarations.count; ++d) {
                const SyntaxNode *decl = ast->declarations.data[d];
                SemaSymbolKind sk = SEMA_SYM_TYPE;
                StringView name = {NULL, 0};
                Span name_span = decl->span;
                SyntaxNodeSlice anns = {NULL, 0};
                int ann_target = 0;
                bool is_complete_su = false;
                bool is_generic = false;

                if (decl->kind == SYNTAX_KIND_STRUCT_DECL) {
                    const SyntaxStructDecl *sd = (const SyntaxStructDecl *)decl;
                    sk = SEMA_SYM_TYPE;
                    name = sd->name->value;
                    name_span = sd->name->header.span;
                    anns = sd->annotations;
                    ann_target = 0;
                    is_complete_su = sd->has_body;
                    is_generic = sd->generic_parameters.count > 0;
                    if (sd->has_body && sd->fields.count == 0) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_EMPTY_AGGREGATE, p, u, unit->source, decl->span);
                    }
                    if (!is_generic && sd->require_clauses.count > 0) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_REQUIRE_CLAUSE, p, u, unit->source, sd->require_clauses.data[0]->span);
                    }
                    check_generic_param_list_stage1(ctx, p, u, unit->source, sd->generic_parameters);
                } else if (decl->kind == SYNTAX_KIND_UNION_DECL) {
                    const SyntaxUnionDecl *ud = (const SyntaxUnionDecl *)decl;
                    sk = SEMA_SYM_TYPE;
                    name = ud->name->value;
                    name_span = ud->name->header.span;
                    anns = ud->annotations;
                    ann_target = 0;
                    is_complete_su = ud->has_body;
                    is_generic = ud->generic_parameters.count > 0;
                    if (!ud->has_body) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_BODYLESS_DECLARATION_FORBIDDEN, p, u, unit->source, decl->span);
                    } else if (ud->fields.count == 0) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_EMPTY_AGGREGATE, p, u, unit->source, decl->span);
                    }
                    if (!is_generic && ud->require_clauses.count > 0) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_REQUIRE_CLAUSE, p, u, unit->source, ud->require_clauses.data[0]->span);
                    }
                    check_generic_param_list_stage1(ctx, p, u, unit->source, ud->generic_parameters);
                } else if (decl->kind == SYNTAX_KIND_VARIANT_DECL) {
                    const SyntaxVariantDecl *vd = (const SyntaxVariantDecl *)decl;
                    sk = SEMA_SYM_TYPE;
                    name = vd->name->value;
                    name_span = vd->name->header.span;
                    anns = vd->annotations;
                    ann_target = 0;
                    is_generic = vd->generic_parameters.count > 0;
                    if (!vd->has_body) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_BODYLESS_DECLARATION_FORBIDDEN, p, u, unit->source, decl->span);
                    } else if (vd->cases.count == 0) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_EMPTY_AGGREGATE, p, u, unit->source, decl->span);
                    }
                    if (!is_generic && vd->require_clauses.count > 0) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_REQUIRE_CLAUSE, p, u, unit->source, vd->require_clauses.data[0]->span);
                    }
                    check_generic_param_list_stage1(ctx, p, u, unit->source, vd->generic_parameters);
                } else if (decl->kind == SYNTAX_KIND_ENUM_DECL) {
                    const SyntaxEnumDecl *ed = (const SyntaxEnumDecl *)decl;
                    sk = SEMA_SYM_TYPE;
                    name = ed->name->value;
                    name_span = ed->name->header.span;
                    anns = ed->annotations;
                    ann_target = 0;
                    if (!ed->has_body) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_BODYLESS_DECLARATION_FORBIDDEN, p, u, unit->source, decl->span);
                    }
                } else if (decl->kind == SYNTAX_KIND_LET_DECL) {
                    const SyntaxLetDecl *ld = (const SyntaxLetDecl *)decl;
                    if (ld->associated != NULL) continue;
                    sk = SEMA_SYM_LET;
                    name = ld->name->value;
                    name_span = ld->name->header.span;
                    anns = ld->annotations;
                    ann_target = 1;
                } else if (decl->kind == SYNTAX_KIND_FUNC_DECL) {
                    const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)decl;
                    if (fd->associated != NULL) continue;
                    sk = SEMA_SYM_FUNC;
                    name = fd->name->value;
                    name_span = fd->name->header.span;
                    anns = fd->annotations;
                    ann_target = 2;
                    is_generic = fd->generic_parameters.count > 0;
                    if (!is_generic && fd->require_clauses.count > 0) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_REQUIRE_CLAUSE, p, u, unit->source, fd->require_clauses.data[0]->span);
                    }
                    check_generic_param_list_stage1(ctx, p, u, unit->source, fd->generic_parameters);
                    for (size_t cp = 0; cp < fd->parameters.count; ++cp) {
                        const SyntaxCallParameter *param = (const SyntaxCallParameter *)fd->parameters.data[cp];
                        for (size_t a = 0; a < param->annotations.count; ++a) {
                            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, p, u, unit->source, param->annotations.data[a]->span);
                        }
                    }
                } else {
                    continue;
                }

                SemaParsedAnnotations parsed_anns;
                bool ann_ok = sema_parse_annotations(
                    ctx, p, u, unit->source, anns, ann_target, false, is_complete_su, SEMA_VIS_INTERNAL, &parsed_anns
                );
                if (sk == SEMA_SYM_FUNC && is_generic && parsed_anns.is_entry) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, p, u, unit->source, name_span);
                    ann_ok = false;
                }
                if (sk == SEMA_SYM_FUNC && parsed_anns.is_test) {
                    const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)decl;
                    if (is_generic || fd->body == NULL || fd->parameters.count != 0 ||
                        fd->return_kind != SYNTAX_RETURN_NONE || fd->calling_convention != NULL) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_TEST_SIGNATURE, p, u, unit->source, name_span);
                        ann_ok = false;
                    }
                    /* Ignore @test declarations outside entry project test builds */
                    if (ctx->options->kind != SEMANTIC_BUILD_KIND_TEST || p != ctx->entry_project_id) {
                        continue;
                    }
                }

                /* Check duplicate in same namespace */
                if (sema_lookup_in_ns(ns, name) != NULL) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_DECLARATION, p, u, unit->source, name_span);
                    continue;
                }

                SemaSymbol *sym = (SemaSymbol *)ae_arena_calloc(ctx->scratch, 1, sizeof(SemaSymbol));
                sym->kind = sk;
                sym->name = name;
                sym->visibility = parsed_anns.visibility;
                sym->project_id = p;
                sym->unit_index = u;
                sym->owner_ns = ns;
                sym->source = unit->source;
                sym->span = name_span;
                sym->ast_decl = decl;
                sym->anns = parsed_anns;
                sym->is_generic = is_generic;
                sym->poisoned = !ann_ok;
                sym->type_id = SEMANTIC_INVALID_ID;
                sym->binding_type_id = SEMANTIC_INVALID_ID;
                sym->global_id = SEMANTIC_INVALID_ID;
                sym->func_id = SEMANTIC_INVALID_ID;
                sym->assoc_decls = sema_assoc_vec_make(ctx->scratch);
                sym->assoc_index = ae_hash_index_make(ctx->scratch);
                uint32_t sidx = (uint32_t)ns->symbols.count;
                sema_sym_vec_push(&ns->symbols, sym);
                ae_hash_index_insert_unique(&ns->sym_index, ae_hash_sv(name), sidx);
                if (sk == SEMA_SYM_FUNC && parsed_anns.is_test) {
                    sema_sym_vec_push(&ctx->test_syms, sym);
                }
            }
        }
    }

    /* Pass 1B: attach associated declarations to their same-file owner types */
    for (uint32_t p = 0; p < ctx->project_count; ++p) {
        const SemanticProjectInput *pi = ctx->projects[p].input;
        for (uint32_t u = 0; u < (uint32_t)pi->units.count; ++u) {
            const SemanticUnitInput *unit = &pi->units.data[u];
            SemaNamespace *ns = ensure_unit_namespace(ctx, p, ctx->projects[p].root_ns, unit->rel_path);
            const SyntaxProgram *ast = unit->ast;
            for (size_t d = 0; d < ast->declarations.count; ++d) {
                const SyntaxNode *decl = ast->declarations.data[d];
                const SyntaxAssociated *assoc = NULL;
                StringView name = {NULL, 0};
                Span name_span = decl->span;
                SyntaxNodeSlice anns = {NULL, 0};
                bool is_func = false;
                bool own_generic = false;

                if (decl->kind == SYNTAX_KIND_LET_DECL) {
                    const SyntaxLetDecl *ld = (const SyntaxLetDecl *)decl;
                    if (ld->associated == NULL) continue;
                    assoc = ld->associated;
                    name = ld->name->value;
                    name_span = ld->name->header.span;
                    anns = ld->annotations;
                    is_func = false;
                } else if (decl->kind == SYNTAX_KIND_FUNC_DECL) {
                    const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)decl;
                    if (fd->associated == NULL) continue;
                    assoc = fd->associated;
                    name = fd->name->value;
                    name_span = fd->name->header.span;
                    anns = fd->annotations;
                    is_func = true;
                    own_generic = fd->generic_parameters.count > 0;
                    check_generic_param_list_stage1(ctx, p, u, unit->source, fd->generic_parameters);
                    for (size_t cp = 0; cp < fd->parameters.count; ++cp) {
                        const SyntaxCallParameter *param = (const SyntaxCallParameter *)fd->parameters.data[cp];
                        for (size_t a = 0; a < param->annotations.count; ++a) {
                            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, p, u, unit->source, param->annotations.data[a]->span);
                        }
                    }
                } else {
                    continue;
                }

                SemaSymbol *owner = sema_lookup_in_ns(ns, assoc->type_name->value);
                if (owner == NULL || owner->kind != SEMA_SYM_TYPE || owner->source != unit->source) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ASSOCIATED_OWNER, p, u, unit->source, assoc->header.span);
                    continue;
                }

                /* Validate owner generic param list match */
                SyntaxNodeSlice owner_gp = type_decl_generic_params(owner->ast_decl);
                bool gp_match = (owner_gp.count == assoc->generic_names.count);
                if (gp_match) {
                    for (size_t g = 0; g < owner_gp.count; ++g) {
                        const SyntaxGenericParameter *ogp = (const SyntaxGenericParameter *)owner_gp.data[g];
                        const SyntaxIdentifier *aid = (const SyntaxIdentifier *)assoc->generic_names.data[g];
                        if (!ae_string_view_equal(ogp->name->value, aid->value)) {
                            gp_match = false;
                            break;
                        }
                    }
                }
                if (!gp_match) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_ASSOC_GENERIC_MISMATCH, p, u, unit->source, assoc->header.span);
                }

                if (is_func) {
                    const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)decl;
                    if (!owner->is_generic && !own_generic && fd->require_clauses.count > 0) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_REQUIRE_CLAUSE, p, u, unit->source, fd->require_clauses.data[0]->span);
                    }
                }

                SemaParsedAnnotations parsed_anns;
                bool ann_ok = sema_parse_annotations(
                    ctx, p, u, unit->source, anns, is_func ? 2 : 1, true, false, SEMA_VIS_INTERNAL, &parsed_anns
                );

                if (parsed_anns.visibility == SEMA_VIS_PUBLIC && owner->visibility == SEMA_VIS_INTERNAL) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VISIBILITY, p, u, unit->source, name_span);
                }

                if (decl_has_member_name(owner, name) || sema_find_assoc_decl(owner, name) != NULL) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_DUPLICATE_MEMBER_NAME, p, u, unit->source, name_span);
                    continue;
                }

                SemaAssocDecl *ad = (SemaAssocDecl *)ae_arena_calloc(ctx->scratch, 1, sizeof(SemaAssocDecl));
                ad->name = name;
                ad->visibility = parsed_anns.visibility;
                ad->project_id = p;
                ad->unit_index = u;
                ad->owner_ns = ns;
                ad->owner_type_sym = owner;
                ad->source = unit->source;
                ad->span = name_span;
                ad->ast_decl = decl;
                ad->anns = parsed_anns;
                ad->is_func = is_func;
                ad->is_generic = owner->is_generic || own_generic;
                ad->poisoned = !ann_ok || !gp_match;
                ad->binding_type_id = SEMANTIC_INVALID_ID;
                ad->global_id = SEMANTIC_INVALID_ID;
                ad->func_id = SEMANTIC_INVALID_ID;
                uint32_t aidx = (uint32_t)owner->assoc_decls.count;
                sema_assoc_vec_push(&owner->assoc_decls, ad);
                ae_hash_index_insert_unique(&owner->assoc_index, ae_hash_sv(name), aidx);
            }
        }
    }

    /* Pass 1C: compute public descendant flags for all projects (core and dependencies) */
    for (uint32_t p = 0; p < ctx->project_count; ++p) {
        (void)compute_has_public_descendant(ctx->projects[p].root_ns);
    }

    /* Pass 1D: build flat root name tables for all projects */
    SemaNamespace *core_root = ctx->projects[ctx->core_project_id].root_ns;
    for (uint32_t p = 0; p < ctx->project_count; ++p) {
        SemaProject *proj = &ctx->projects[p];
        SemaNamespace *root = proj->root_ns;

        /* Own root decls */
        for (size_t i = 0; i < root->symbols.count; ++i) {
            SemaSymbol *sym = root->symbols.data[i];
            SemaRootEntry e = {sym->name, SEMA_ROOT_OWN_DECL, p, sym, NULL};
            add_root_entry(ctx, proj, e, sym->unit_index, sym->source, sym->span);
        }
        /* Own root sub-namespaces */
        for (size_t i = 0; i < root->children.count; ++i) {
            SemaNamespace *child = root->children.data[i];
            SemaRootEntry e = {child->name, SEMA_ROOT_OWN_SUBNS, p, NULL, child};
            add_root_entry(ctx, proj, e, 0, NULL, (Span){0, 0});
        }
        /* Direct dependency keys */
        for (size_t i = 0; i < proj->input->dependencies.count; ++i) {
            const SemanticProjectDepInput *dep = &proj->input->dependencies.data[i];
            SemaRootEntry e = {dep->dep_key, SEMA_ROOT_DEP_KEY, dep->target_project_id, NULL, NULL};
            add_root_entry(ctx, proj, e, 0, NULL, (Span){0, 0});
        }
        /* Mount core public root declarations and public-bearing root sub-namespaces */
        if (p != ctx->core_project_id) {
            for (size_t i = 0; i < core_root->symbols.count; ++i) {
                SemaSymbol *csym = core_root->symbols.data[i];
                if (csym->visibility != SEMA_VIS_PUBLIC) continue;
                SemaRootEntry e = {csym->name, SEMA_ROOT_CORE_DECL, ctx->core_project_id, csym, NULL};
                add_root_entry(ctx, proj, e, 0, NULL, (Span){0, 0});
            }
            for (size_t i = 0; i < core_root->children.count; ++i) {
                SemaNamespace *cns = core_root->children.data[i];
                if (!cns->has_public_descendant) continue;
                SemaRootEntry e = {cns->name, SEMA_ROOT_CORE_SUBNS, ctx->core_project_id, NULL, cns};
                add_root_entry(ctx, proj, e, 0, NULL, (Span){0, 0});
            }
        }
    }

    /* Pass 1E: check sub-namespace & generic parameter shadowing */
    for (uint32_t p = 0; p < ctx->project_count; ++p) {
        check_subns_shadowing_recursive(ctx, &ctx->projects[p], ctx->projects[p].root_ns);
    }
}
