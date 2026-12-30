#include "sema_internal.h"

#include <string.h>

static bool sv_eq_lit(StringView sv, const char *lit) {
    return ae_string_view_equal(sv, ae_string_view_from_cstr(lit));
}

bool sema_is_storage_primitive_builtin(StringView bname) {
    return sv_eq_lit(bname, "var") || sv_eq_lit(bname, "var_uninit") ||
           sv_eq_lit(bname, "static") || sv_eq_lit(bname, "const") ||
           sv_eq_lit(bname, "thread_local");
}

static bool ensure_type_layout_ready(
    SemaContext *ctx,
    SemanticTypeId tid,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    Span span
) {
    uint32_t gidx = UINT32_MAX;
    SemaSymbol *osym = sema_type_origin_sym(ctx, tid, &gidx);
    if (osym == NULL) {
        return true;
    }
    return (gidx == UINT32_MAX)
               ? sema_compute_non_generic_type_layout(ctx, osym)
               : sema_compute_generic_inst_layout(ctx, gidx, project_id, unit_index, source, span);
}

static SemaQueryBuiltinStatus eval_target_or_mode_query(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    const SyntaxBuiltinExpr *be,
    StringView bname,
    bool materialize_value,
    SemaEvalVal *out_val
) {
    Span span = be->header.span;
    if (be->arguments.count != 1 || be->arguments.data[0]->kind != SYNTAX_KIND_STRING_LITERAL_EXPR) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, span);
        return SEMA_QUERY_BUILTIN_ERROR;
    }
    StringView s = {NULL, 0};
    if (!sema_decode_string_literal(ctx->scratch, ((const SyntaxStringLiteralExpr *)be->arguments.data[0])->raw_value, &s)) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, span);
        return SEMA_QUERY_BUILTIN_ERROR;
    }
    bool res = false;
    if (sv_eq_lit(bname, "target_os")) {
        if (sv_eq_lit(s, "linux")) res = (ctx->options->target.os == SEMANTIC_OS_LINUX);
        else if (sv_eq_lit(s, "windows")) res = (ctx->options->target.os == SEMANTIC_OS_WINDOWS);
        else if (sv_eq_lit(s, "macos")) res = (ctx->options->target.os == SEMANTIC_OS_MACOS);
        else {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[0]->span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
    } else if (sv_eq_lit(bname, "target_arch")) {
        if (sv_eq_lit(s, "x86")) res = (ctx->options->target.arch == SEMANTIC_ARCH_X86);
        else if (sv_eq_lit(s, "x86_64")) res = (ctx->options->target.arch == SEMANTIC_ARCH_X86_64);
        else if (sv_eq_lit(s, "aarch64")) res = (ctx->options->target.arch == SEMANTIC_ARCH_AARCH64);
        else {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[0]->span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
    } else if (sv_eq_lit(bname, "target_abi")) {
        if (sv_eq_lit(s, "gnu")) res = (ctx->options->target.abi == SEMANTIC_ABI_GNU);
        else if (sv_eq_lit(s, "musl")) res = (ctx->options->target.abi == SEMANTIC_ABI_MUSL);
        else if (sv_eq_lit(s, "msvc")) res = (ctx->options->target.abi == SEMANTIC_ABI_MSVC);
        else if (sv_eq_lit(s, "darwin")) res = (ctx->options->target.abi == SEMANTIC_ABI_DARWIN);
        else {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[0]->span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
    } else if (sv_eq_lit(bname, "build_mode")) {
        if (sv_eq_lit(s, "debug")) res = (ctx->options->mode == SEMANTIC_BUILD_MODE_DEBUG);
        else if (sv_eq_lit(s, "release")) res = (ctx->options->mode == SEMANTIC_BUILD_MODE_RELEASE);
        else {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[0]->span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
    } else {
        uint64_t fbit = 0ull;
        if (!ae_semantic_target_feature_bit(s, &fbit)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[0]->span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
        res = (ctx->target_feature_mask & fbit) != 0ull;
    }
    out_val->type_id = ctx->core_types.type_bool;
    if (materialize_value) {
        out_val->kind = SEMA_EVAL_BOOL;
        out_val->data.bool_val = res;
    }
    return SEMA_QUERY_BUILTIN_OK;
}

SemaQueryBuiltinStatus sema_try_eval_query_builtin(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxBuiltinExpr *be,
    const SemaTypeSubst *subst,
    SemaFnCtx *fn_ctx,
    bool materialize_value,
    SemaEvalVal *out_val,
    bool *out_is_dependent
) {
    StringView bname = be->name->value;
    Span span = be->header.span;
    memset(out_val, 0, sizeof(*out_val));
    if (out_is_dependent != NULL) *out_is_dependent = false;

    if (sv_eq_lit(bname, "zeroed")) {
        if (be->arguments.count != 1) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
        SemanticTypeId tid = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[0], false, subst, fn_ctx);
        if (!sema_tid_is_valid(tid)) return SEMA_QUERY_BUILTIN_ERROR;
        out_val->type_id = tid;
        if (sema_tid_is_symbolic(tid)) {
            if (out_is_dependent != NULL) *out_is_dependent = true;
            return SEMA_QUERY_BUILTIN_OK;
        }
        if (materialize_value) {
            out_val->kind = SEMA_EVAL_ZERO;
            out_val->is_direct_zeroed = true;
        }
        return SEMA_QUERY_BUILTIN_OK;
    }

    if (sv_eq_lit(bname, "null")) {
        if (be->arguments.count != 1) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
        SemanticTypeId tid = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[0], false, subst, fn_ctx);
        if (!sema_tid_is_valid(tid)) return SEMA_QUERY_BUILTIN_ERROR;
        SyntaxReferenceModifier rmod;
        SemanticTypeId rpt;
        const SemanticTypeId *fp;
        size_t fpc;
        SemanticCallConv fcc;
        SemanticReturnKind frk;
        SemanticTypeId frt;
        if (!sema_unpack_ref_type(ctx, tid, &rmod, &rpt) &&
            !sema_unpack_func_type(ctx, tid, &fp, &fpc, &fcc, &frk, &frt)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
        out_val->type_id = tid;
        if (sema_tid_is_symbolic(tid)) {
            if (out_is_dependent != NULL) *out_is_dependent = true;
            return SEMA_QUERY_BUILTIN_OK;
        }
        if (materialize_value) {
            out_val->kind = SEMA_EVAL_ADDR;
            out_val->data.addr.kind = SEMA_ADDR_NULL;
        }
        return SEMA_QUERY_BUILTIN_OK;
    }

    if (sv_eq_lit(bname, "sizeof") || sv_eq_lit(bname, "alignof")) {
        if (be->arguments.count != 1) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
        SemanticTypeId tid = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[0], false, subst, fn_ctx);
        if (!sema_tid_is_valid(tid)) return SEMA_QUERY_BUILTIN_ERROR;
        out_val->type_id = ctx->core_types.type_usize;
        if (sema_tid_is_symbolic(tid)) {
            if (out_is_dependent != NULL) *out_is_dependent = true;
            return SEMA_QUERY_BUILTIN_OK;
        }
        if (!materialize_value) {
            return SEMA_QUERY_BUILTIN_OK;
        }
        if (!ensure_type_layout_ready(ctx, tid, project_id, unit_index, source, span)) {
            return SEMA_QUERY_BUILTIN_ERROR;
        }
        const SemanticType *t = sema_get_type(ctx, tid);
        out_val->kind = SEMA_EVAL_INT;
        out_val->data.int_bits = sv_eq_lit(bname, "sizeof") ? t->size : t->align;
        return SEMA_QUERY_BUILTIN_OK;
    }

    if (sv_eq_lit(bname, "offsetof")) {
        if (be->arguments.count != 2 || be->arguments.data[1]->kind != SYNTAX_KIND_NAMED) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
        const SyntaxNamed *fnamed = (const SyntaxNamed *)be->arguments.data[1];
        if (fnamed->segments.count != 1 || ((const SyntaxNameSegment *)fnamed->segments.data[0])->generic_arguments.count != 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[1]->span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
        StringView fname = ((const SyntaxNameSegment *)fnamed->segments.data[0])->identifier->value;
        SemanticTypeId tid = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[0], false, subst, fn_ctx);
        if (!sema_tid_is_valid(tid)) return SEMA_QUERY_BUILTIN_ERROR;
        if (!sema_tid_is_symbolic(tid)) {
            if (!ensure_type_layout_ready(ctx, tid, project_id, unit_index, source, span)) {
                return SEMA_QUERY_BUILTIN_ERROR;
            }
        }
        uint32_t fidx = 0;
        if (!sema_lookup_record_field(ctx, tid, fname, &fidx, NULL, NULL, NULL)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, project_id, unit_index, source, be->arguments.data[1]->span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
        if (!sema_field_visible_from(ctx, tid, fidx, project_id)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, project_id, unit_index, source, be->arguments.data[1]->span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
        out_val->type_id = ctx->core_types.type_usize;
        if (sema_tid_is_symbolic(tid)) {
            if (out_is_dependent != NULL) *out_is_dependent = true;
            return SEMA_QUERY_BUILTIN_OK;
        }
        if (materialize_value) {
            const SemanticType *t = sema_get_type(ctx, tid);
            out_val->kind = SEMA_EVAL_INT;
            out_val->data.int_bits = t->data.record.fields.data[fidx].offset;
        }
        return SEMA_QUERY_BUILTIN_OK;
    }

    if (sv_eq_lit(bname, "is_type")) {
        if (be->arguments.count < 2) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
        SemanticTypeId t0 = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[0], false, subst, fn_ctx);
        if (!sema_tid_is_valid(t0)) return SEMA_QUERY_BUILTIN_ERROR;
        bool any_sym = sema_tid_is_symbolic(t0);
        bool matched = false;
        for (size_t i = 1; i < be->arguments.count; ++i) {
            SemanticTypeId ti = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[i], false, subst, fn_ctx);
            if (!sema_tid_is_valid(ti)) return SEMA_QUERY_BUILTIN_ERROR;
            if (sema_tid_is_symbolic(ti)) any_sym = true;
            else if (!any_sym && t0 == ti) matched = true;
        }
        out_val->type_id = ctx->core_types.type_bool;
        if (any_sym) {
            if (out_is_dependent != NULL) *out_is_dependent = true;
            return SEMA_QUERY_BUILTIN_OK;
        }
        if (materialize_value) {
            out_val->kind = SEMA_EVAL_BOOL;
            out_val->data.bool_val = matched;
        }
        return SEMA_QUERY_BUILTIN_OK;
    }

    if (sv_eq_lit(bname, "is_scalar") || sv_eq_lit(bname, "is_ref")) {
        if (be->arguments.count != 1) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
        SemanticTypeId tid = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[0], false, subst, fn_ctx);
        if (!sema_tid_is_valid(tid)) return SEMA_QUERY_BUILTIN_ERROR;
        out_val->type_id = ctx->core_types.type_bool;
        if (sema_tid_is_symbolic(tid)) {
            if (out_is_dependent != NULL) *out_is_dependent = true;
            return SEMA_QUERY_BUILTIN_OK;
        }
        if (materialize_value) {
            out_val->kind = SEMA_EVAL_BOOL;
            out_val->data.bool_val = sv_eq_lit(bname, "is_scalar")
                                         ? sema_type_is_scalar(ctx, tid)
                                         : sema_type_is_ref(ctx, tid);
        }
        return SEMA_QUERY_BUILTIN_OK;
    }

    if (sv_eq_lit(bname, "target_os") || sv_eq_lit(bname, "target_arch") ||
        sv_eq_lit(bname, "target_abi") || sv_eq_lit(bname, "build_mode") ||
        sv_eq_lit(bname, "target_feature")) {
        return eval_target_or_mode_query(ctx, project_id, unit_index, source, be, bname, materialize_value, out_val);
    }

    if (sv_eq_lit(bname, "line") || sv_eq_lit(bname, "column")) {
        if (be->arguments.count != 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
        out_val->type_id = ctx->core_types.type_usize;
        if (materialize_value) {
            SourceLocation loc = {1, 1};
            (void)ae_source_get_location(source, span.begin, &loc);
            out_val->kind = SEMA_EVAL_INT;
            out_val->data.int_bits = sv_eq_lit(bname, "line") ? (uint64_t)loc.line : (uint64_t)loc.column;
        }
        return SEMA_QUERY_BUILTIN_OK;
    }

    if (sv_eq_lit(bname, "function") || sv_eq_lit(bname, "location")) {
        if (fn_ctx == NULL) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
        if (sv_eq_lit(bname, "function")) {
            if (be->arguments.count != 0) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, span);
                return SEMA_QUERY_BUILTIN_ERROR;
            }
            out_val->type_id = ctx->core_types.type_string;
            if (materialize_value) {
                *out_val = sema_eval_make_string_const(ctx, ctx->core_types.type_string, fn_ctx->qualified_name);
            }
            return SEMA_QUERY_BUILTIN_OK;
        }
        if (be->arguments.count > 1) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
        StringView prefix = {NULL, 0};
        bool has_prefix = false;
        if (be->arguments.count == 1) {
            if (be->arguments.data[0]->kind != SYNTAX_KIND_STRING_LITERAL_EXPR) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[0]->span);
                return SEMA_QUERY_BUILTIN_ERROR;
            }
            if (!sema_decode_string_literal(ctx->scratch, ((const SyntaxStringLiteralExpr *)be->arguments.data[0])->raw_value, &prefix)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[0]->span);
                return SEMA_QUERY_BUILTIN_ERROR;
            }
            has_prefix = true;
        }
        out_val->type_id = ctx->core_types.type_string;
        if (materialize_value) {
            StringView formatted = sema_format_location_string(
                ctx->scratch, source, span, fn_ctx->qualified_name, prefix, has_prefix
            );
            *out_val = sema_eval_make_string_const(ctx, ctx->core_types.type_string, formatted);
        }
        return SEMA_QUERY_BUILTIN_OK;
    }

    if (sv_eq_lit(bname, "embed")) {
        if (be->arguments.count != 1 || be->arguments.data[0]->kind != SYNTAX_KIND_STRING_LITERAL_EXPR) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
        StringView key = {NULL, 0};
        if (!sema_decode_string_literal(ctx->scratch, ((const SyntaxStringLiteralExpr *)be->arguments.data[0])->raw_value, &key)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, span);
            return SEMA_QUERY_BUILTIN_ERROR;
        }
        const SemanticEmbedInputSlice embeds = ctx->projects[project_id].input->embeds;
        for (size_t i = 0; i < embeds.count; ++i) {
            if (ae_string_view_equal(embeds.data[i].key, key)) {
                out_val->type_id = ctx->core_types.type_u8_view;
                if (materialize_value) {
                    *out_val = sema_eval_make_string_const(ctx, ctx->core_types.type_u8_view, embeds.data[i].bytes);
                }
                return SEMA_QUERY_BUILTIN_OK;
            }
        }
        sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_EMBED_KEY, project_id, unit_index, source, be->arguments.data[0]->span);
        return SEMA_QUERY_BUILTIN_ERROR;
    }

    return SEMA_QUERY_BUILTIN_NONE;
}
