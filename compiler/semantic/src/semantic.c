#include "sema_internal.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ========================================================================= */
/* Public slice definitions (semantic.h)                                     */
/* ========================================================================= */
AE_SLICE_DEFINE(SemanticLibraryInputSlice, ae_semantic_lib_input_slice, SemanticLibraryInput)
AE_SLICE_DEFINE(SemanticEmbedInputSlice, ae_semantic_embed_input_slice, SemanticEmbedInput)
AE_SLICE_DEFINE(SemanticProjectDepInputSlice, ae_semantic_proj_dep_slice, SemanticProjectDepInput)
AE_SLICE_DEFINE(SemanticUnitInputSlice, ae_semantic_unit_input_slice, SemanticUnitInput)
AE_SLICE_DEFINE(SemanticProjectInputSlice, ae_semantic_proj_input_slice, SemanticProjectInput)
AE_SLICE_DEFINE(SemanticTypeIdSlice, ae_semantic_type_id_slice, SemanticTypeId)
AE_SLICE_DEFINE(SemanticFieldLayoutSlice, ae_semantic_field_layout_slice, SemanticFieldLayout)
AE_SLICE_DEFINE(SemanticVariantCaseLayoutSlice, ae_semantic_variant_case_slice, SemanticVariantCaseLayout)
AE_SLICE_DEFINE(SemanticEnumMemberValueSlice, ae_semantic_enum_member_slice, SemanticEnumMemberValue)
AE_SLICE_DEFINE(SemanticTypeSlice, ae_semantic_type_slice, SemanticType)
AE_SLICE_DEFINE(SemanticRodataSlice, ae_semantic_rodata_slice, SemanticRodata)
AE_SLICE_DEFINE(SemanticConstValueSlice, ae_semantic_const_slice, SemanticConstValue)
AE_SLICE_DEFINE(SemanticGlobalSlice, ae_semantic_global_slice, SemanticGlobal)
AE_SLICE_DEFINE(SemanticExprPtrSlice, ae_semantic_expr_ptr_slice, const SemanticExpr *)
AE_SLICE_DEFINE(SemanticCompositeItemSlice, ae_semantic_comp_item_slice, SemanticCompositeItem)
AE_SLICE_DEFINE(SemanticStmtPtrSlice, ae_semantic_stmt_ptr_slice, const SemanticStmt *)
AE_SLICE_DEFINE(SemanticLocalSlice, ae_semantic_local_slice, SemanticLocal)
AE_SLICE_DEFINE(SemanticFunctionSlice, ae_semantic_function_slice, SemanticFunction)
AE_SLICE_DEFINE(SemanticTestCaseSlice, ae_semantic_test_case_slice, SemanticTestCase)

/* ========================================================================= */
/* Internal vector definitions (sema_internal.h)                             */
/* ========================================================================= */
AE_VECTOR_DEFINE(SemaAssocDeclPtrVector, sema_assoc_vec, SemaAssocDecl *)
AE_VECTOR_DEFINE(SemaSymbolPtrVector, sema_sym_vec, SemaSymbol *)
AE_VECTOR_DEFINE(SemaNamespacePtrVector, sema_ns_vec, SemaNamespace *)
AE_VECTOR_DEFINE(SemaFuncDeclPtrVector, sema_func_decl_vec, const SyntaxFuncDecl *)
AE_VECTOR_DEFINE(SemaSymTypeVector, sema_symtype_vec, SemaSymType)
AE_VECTOR_DEFINE(SemanticTypeVector, sema_type_vec, SemanticType)
AE_VECTOR_DEFINE(SemanticRodataVector, sema_rodata_vec, SemanticRodata)
AE_VECTOR_DEFINE(SemanticGlobalVector, sema_global_vec, SemanticGlobal)
AE_VECTOR_DEFINE(SemanticFunctionVector, sema_func_vec, SemanticFunction)
AE_VECTOR_DEFINE(SemanticTestCaseVector, sema_test_vec, SemanticTestCase)
AE_VECTOR_DEFINE(SemanticLocalVector, sema_local_vec, SemanticLocal)
AE_VECTOR_DEFINE(SemaRootEntryVector, sema_root_entry_vec, SemaRootEntry)
AE_VECTOR_DEFINE(SemaGenericTypeInstVector, sema_gtype_inst_vec, SemaGenericTypeInst)
AE_VECTOR_DEFINE(SemaGenericGlobalInstVector, sema_gglobal_inst_vec, SemaGenericGlobalInst)
AE_VECTOR_DEFINE(SemaGenericFuncInstVector, sema_gfunc_inst_vec, SemaGenericFuncInst)
AE_VECTOR_DEFINE(SemaTypeExpandStack, sema_expand_stack, SemaTypeExpandFrame)
AE_VECTOR_DEFINE(SemaReqCheckStack, sema_req_stack, SemaReqCheckFrame)
AE_VECTOR_DEFINE(SemaExtSymVector, sema_ext_sym_vec, SemaExtSym)
AE_VECTOR_DEFINE(SemaDiagEntryVector, sema_diag_entry_vec, SemaDiagEntry)
AE_VECTOR_DEFINE(SemaLocalEntryVector, sema_local_entry_vec, SemaLocalEntry)
AE_VECTOR_DEFINE(SemaTypeOriginVector, sema_type_origin_vec, SemaTypeOrigin)
AE_VECTOR_DEFINE(SemaPendingCAbiCheckVector, sema_pending_cabi_vec, SemaPendingCAbiCheck)
AE_VECTOR_DEFINE(SemaPendingGInstLayoutVector, sema_pending_ginst_vec, SemaPendingGInstLayout)

/* ========================================================================= */
/* Diagnostics & formatting helpers                                          */
/* ========================================================================= */
void sema_emit_error(
    SemaContext *ctx,
    SemanticDiagnosticCode code,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    Span span
) {
    sema_emit_error_msg(ctx, code, project_id, unit_index, source, span, NULL);
}

void sema_emit_error_msg(
    SemaContext *ctx,
    SemanticDiagnosticCode code,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    Span span,
    const char *message
) {
    SemaDiagEntry e;
    memset(&e, 0, sizeof(e));
    e.diag.stage = DIAGNOSTIC_STAGE_SEMANTIC;
    e.diag.severity = DIAGNOSTIC_SEVERITY_ERROR;
    e.diag.code = (DiagnosticCode)code;
    e.diag.source = source;
    e.diag.span = (source != NULL) ? span : (Span){0, 0};
    if (message != NULL && message[0] != '\0') {
        e.diag.message = ae_string_view_clone(ctx->result_arena, ae_string_view_from_cstr(message));
    }
    e.stage_order = ctx->current_stage;
    e.project_id = project_id;
    e.unit_index = unit_index;
    e.seq = ctx->diag_seq++;
    sema_diag_entry_vec_push(&ctx->diagnostics, e);
    ctx->error_count += 1;
}

void sema_emit_info(
    SemaContext *ctx,
    SemanticDiagnosticCode code,
    uint32_t project_id,
    uint32_t unit_index,
    const Source *source,
    Span span
) {
    SemaDiagEntry e;
    memset(&e, 0, sizeof(e));
    e.diag.stage = DIAGNOSTIC_STAGE_SEMANTIC;
    e.diag.severity = DIAGNOSTIC_SEVERITY_INFO;
    e.diag.code = (DiagnosticCode)code;
    e.diag.source = source;
    e.diag.span = (source != NULL) ? span : (Span){0, 0};
    e.stage_order = ctx->current_stage;
    e.project_id = project_id;
    e.unit_index = unit_index;
    e.seq = ctx->diag_seq++;
    sema_diag_entry_vec_push(&ctx->diagnostics, e);
}

StringView sema_arena_printf(Arena *arena, const char *fmt, ...) {
    va_list ap1, ap2;
    va_start(ap1, fmt);
    va_copy(ap2, ap1);
    int needed = vsnprintf(NULL, 0, fmt, ap1);
    va_end(ap1);
    if (needed <= 0) {
        va_end(ap2);
        return (StringView){NULL, 0};
    }
    char *buf = (char *)ae_arena_malloc(arena, (size_t)needed + 1u);
    (void)vsnprintf(buf, (size_t)needed + 1u, fmt, ap2);
    va_end(ap2);
    return ae_string_view_make((const uint8_t *)buf, (size_t)needed);
}

/* ========================================================================= */
/* UTF-8 & literal escape decoders                                           */
/* ========================================================================= */
static int hex_val(uint8_t c) {
    if (c >= '0' && c <= '9') return (int)(c - '0');
    if (c >= 'a' && c <= 'f') return (int)(c - 'a' + 10);
    if (c >= 'A' && c <= 'F') return (int)(c - 'A' + 10);
    return -1;
}

static size_t encode_utf8(uint32_t cp, uint8_t out[4]) {
    if (cp <= 0x7Fu) {
        out[0] = (uint8_t)cp;
        return 1;
    }
    if (cp <= 0x7FFu) {
        out[0] = (uint8_t)(0xC0u | (cp >> 6));
        out[1] = (uint8_t)(0x80u | (cp & 0x3Fu));
        return 2;
    }
    if (cp <= 0xFFFFu) {
        out[0] = (uint8_t)(0xE0u | (cp >> 12));
        out[1] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
        out[2] = (uint8_t)(0x80u | (cp & 0x3Fu));
        return 3;
    }
    out[0] = (uint8_t)(0xF0u | (cp >> 18));
    out[1] = (uint8_t)(0x80u | ((cp >> 12) & 0x3Fu));
    out[2] = (uint8_t)(0x80u | ((cp >> 6) & 0x3Fu));
    out[3] = (uint8_t)(0x80u | (cp & 0x3Fu));
    return 4;
}

static bool decode_escape(
    const uint8_t *data,
    size_t len,
    size_t *pos,
    bool *out_is_raw_byte,
    uint32_t *out_val
) {
    *out_is_raw_byte = false;
    if (*pos >= len) return false;
    uint8_t esc = data[*pos];
    *pos += 1;
    switch (esc) {
    case 'n': *out_val = 0x0Au; *out_is_raw_byte = true; return true;
    case 'r': *out_val = 0x0Du; *out_is_raw_byte = true; return true;
    case 't': *out_val = 0x09u; *out_is_raw_byte = true; return true;
    case '\\': *out_val = 0x5Cu; *out_is_raw_byte = true; return true;
    case '\'': *out_val = 0x27u; *out_is_raw_byte = true; return true;
    case '"': *out_val = 0x22u; *out_is_raw_byte = true; return true;
    case '0': *out_val = 0x00u; *out_is_raw_byte = true; return true;
    case 'x': {
        if (*pos + 2 > len) return false;
        int h0 = hex_val(data[*pos]);
        int h1 = hex_val(data[*pos + 1]);
        if (h0 < 0 || h1 < 0) return false;
        uint32_t v = (uint32_t)((h0 << 4) | h1);
        if (v > 0x7Fu) return false;
        *pos += 2;
        *out_is_raw_byte = true;
        *out_val = v;
        return true;
    }
    case 'u': {
        if (*pos >= len || data[*pos] != '{') return false;
        *pos += 1;
        uint32_t v = 0;
        size_t digits = 0;
        while (*pos < len && data[*pos] != '}') {
            int h = hex_val(data[*pos]);
            if (h < 0 || digits >= 6) return false;
            v = (v << 4) | (uint32_t)h;
            digits += 1;
            *pos += 1;
        }
        if (digits == 0 || *pos >= len || data[*pos] != '}') return false;
        *pos += 1;
        if (v > 0x10FFFFu || (v >= 0xD800u && v <= 0xDFFFu)) return false;
        *out_val = v;
        return true;
    }
    default:
        return false;
    }
}

bool sema_decode_string_literal(
    Arena *arena,
    StringView raw_lit,
    StringView *out_bytes
) {
    *out_bytes = (StringView){NULL, 0};
    if (raw_lit.length < 2 || raw_lit.data[0] != '"' || raw_lit.data[raw_lit.length - 1] != '"') {
        return false;
    }
    const uint8_t *s = raw_lit.data + 1;
    size_t slen = raw_lit.length - 2;
    if (slen == 0) return true;

    /* Decoded UTF-8 length never exceeds raw length */
    uint8_t *buf = (uint8_t *)ae_arena_malloc(arena, slen + 4u);
    size_t out_len = 0;
    size_t i = 0;
    while (i < slen) {
        if (s[i] == '\\') {
            i += 1;
            bool is_raw = false;
            uint32_t val = 0;
            if (!decode_escape(s, slen, &i, &is_raw, &val)) return false;
            if (is_raw) {
                buf[out_len++] = (uint8_t)val;
            } else {
                uint8_t utf8[4];
                size_t n = encode_utf8(val, utf8);
                memcpy(buf + out_len, utf8, n);
                out_len += n;
            }
        } else {
            buf[out_len++] = s[i++];
        }
    }
    *out_bytes = ae_string_view_make(buf, out_len);
    return true;
}

bool sema_decode_rune_literal(StringView raw_lit, uint32_t *out_scalar) {
    *out_scalar = 0;
    if (raw_lit.length < 3 || raw_lit.data[0] != '\'' || raw_lit.data[raw_lit.length - 1] != '\'') {
        return false;
    }
    const uint8_t *s = raw_lit.data + 1;
    size_t slen = raw_lit.length - 2;
    if (s[0] == '\\') {
        size_t pos = 1;
        bool is_raw = false;
        uint32_t val = 0;
        if (!decode_escape(s, slen, &pos, &is_raw, &val) || pos != slen) return false;
        *out_scalar = val;
        return true;
    }
    /* Single UTF-8 scalar */
    uint8_t b0 = s[0];
    if (b0 < 0x80u) {
        if (slen != 1) return false;
        *out_scalar = b0;
        return true;
    }
    if ((b0 & 0xE0u) == 0xC0u) {
        if (slen != 2) return false;
        *out_scalar = ((uint32_t)(b0 & 0x1Fu) << 6) | (uint32_t)(s[1] & 0x3Fu);
        return true;
    }
    if ((b0 & 0xF0u) == 0xE0u) {
        if (slen != 3) return false;
        *out_scalar = ((uint32_t)(b0 & 0x0Fu) << 12) | ((uint32_t)(s[1] & 0x3Fu) << 6) | (uint32_t)(s[2] & 0x3Fu);
        return true;
    }
    if ((b0 & 0xF8u) == 0xF0u) {
        if (slen != 4) return false;
        *out_scalar = ((uint32_t)(b0 & 0x07u) << 18) | ((uint32_t)(s[1] & 0x3Fu) << 12) |
                      ((uint32_t)(s[2] & 0x3Fu) << 6) | (uint32_t)(s[3] & 0x3Fu);
        return true;
    }
    return false;
}

/* ========================================================================= */
/* Input contract precondition validation (aborts on violation per §3.1)     */
/* ========================================================================= */
static bool is_valid_rel_path(StringView rp) {
    if (!ae_string_view_is_valid(rp) || rp.length == 0) return false;
    if (rp.data[0] == '/' || rp.data[rp.length - 1] == '/') return false;
    size_t seg_start = 0;
    for (size_t i = 0; i <= rp.length; ++i) {
        if (i < rp.length && rp.data[i] == '\\') return false;
        if (i == rp.length || rp.data[i] == '/') {
            size_t slen = i - seg_start;
            if (slen == 0) return false;
            if ((slen == 1 && rp.data[seg_start] == '.') ||
                (slen == 2 && rp.data[seg_start] == '.' && rp.data[seg_start + 1] == '.')) {
                return false;
            }
            seg_start = i + 1;
        }
    }
    return true;
}

static bool has_dep_cycle_dfs(
    const SemanticInput *input,
    uint32_t u,
    uint8_t *color
) {
    color[u] = 1;
    const SemanticProjectDepInputSlice deps = input->projects.data[u].dependencies;
    for (size_t i = 0; i < deps.count; ++i) {
        uint32_t v = deps.data[i].target_project_id;
        if (color[v] == 1) return true;
        if (color[v] == 0 && has_dep_cycle_dfs(input, v, color)) return true;
    }
    color[u] = 2;
    return false;
}

static void validate_inputs_or_abort(
    const SemanticInput *input,
    const SemanticOptions *options,
    Arena *result_arena,
    SemanticTargetLayout *out_layout,
    uint32_t *out_core_id,
    uint32_t *out_entry_id
) {
    if (input == NULL || options == NULL || result_arena == NULL) abort();
    if (input->projects.count == 0 || input->projects.data == NULL) abort();
    if (options->mode != SEMANTIC_BUILD_MODE_DEBUG && options->mode != SEMANTIC_BUILD_MODE_RELEASE) abort();
    if (options->kind != SEMANTIC_BUILD_KIND_NORMAL && options->kind != SEMANTIC_BUILD_KIND_TEST) abort();
    if (!sema_resolve_target_layout(options->target, out_layout)) abort();

    size_t pcount = input->projects.count;
    if (pcount > UINT32_MAX - 1u) abort();

    uint32_t core_count = 0;
    uint32_t entry_count = 0;
    *out_core_id = 0;
    *out_entry_id = 0;

    for (size_t i = 0; i < pcount; ++i) {
        const SemanticProjectInput *p = &input->projects.data[i];
        if (p->project_id != (uint32_t)i) abort();
        if (!ae_string_view_is_valid(p->project_key) || p->project_key.length == 0) abort();
        for (size_t c = 0; c < p->project_key.length; ++c) {
            if (p->project_key.data[c] < 0x20u || p->project_key.data[c] > 0x7Eu) abort();
        }
        for (size_t j = 0; j < i; ++j) {
            if (ae_string_view_equal(p->project_key, input->projects.data[j].project_key)) abort();
        }
        if (p->is_core) {
            core_count += 1;
            *out_core_id = (uint32_t)i;
        }
        if (p->is_entry) {
            entry_count += 1;
            *out_entry_id = (uint32_t)i;
        }

        if (p->dependencies.count > 0 && p->dependencies.data == NULL) abort();
        for (size_t d = 0; d < p->dependencies.count; ++d) {
            const SemanticProjectDepInput *dep = &p->dependencies.data[d];
            if (!ae_string_view_is_valid(dep->dep_key) || dep->dep_key.length == 0) abort();
            if (dep->target_project_id >= pcount || dep->target_project_id == (uint32_t)i) abort();
            for (size_t prev = 0; prev < d; ++prev) {
                if (ae_string_view_equal(dep->dep_key, p->dependencies.data[prev].dep_key)) abort();
            }
        }

        if (p->embeds.count > 0 && p->embeds.data == NULL) abort();
        for (size_t e = 0; e < p->embeds.count; ++e) {
            const SemanticEmbedInput *emb = &p->embeds.data[e];
            if (!ae_string_view_is_valid(emb->key) || emb->key.length == 0) abort();
            if (!ae_string_view_is_valid(emb->bytes)) abort();
            for (size_t prev = 0; prev < e; ++prev) {
                if (ae_string_view_equal(emb->key, p->embeds.data[prev].key)) abort();
            }
        }

        if (p->libraries.count > 0 && p->libraries.data == NULL) abort();
        for (size_t l = 0; l < p->libraries.count; ++l) {
            const SemanticLibraryInput *lib = &p->libraries.data[l];
            if (!ae_string_view_is_valid(lib->key) || lib->key.length == 0) abort();
            if (lib->kind != SEMANTIC_LIBRARY_STATIC &&
                lib->kind != SEMANTIC_LIBRARY_DYNAMIC &&
                lib->kind != SEMANTIC_LIBRARY_FRAMEWORK) {
                abort();
            }
            for (size_t prev = 0; prev < l; ++prev) {
                if (ae_string_view_equal(lib->key, p->libraries.data[prev].key)) abort();
            }
        }

        if (p->units.count > 0 && p->units.data == NULL) abort();
        for (size_t u = 0; u < p->units.count; ++u) {
            const SemanticUnitInput *unit = &p->units.data[u];
            if (unit->source == NULL || unit->ast == NULL) abort();
            if (!is_valid_rel_path(unit->rel_path)) abort();
            if (unit->is_test_unit && (options->kind != SEMANTIC_BUILD_KIND_TEST || !p->is_entry)) {
                abort();
            }
        }
    }

    if (core_count != 1 || entry_count != 1) abort();

    /* Check project dependency graph is acyclic */
    uint8_t *color = (uint8_t *)ae_calloc(pcount, sizeof(uint8_t));
    bool cycle = false;
    for (uint32_t i = 0; i < (uint32_t)pcount; ++i) {
        if (color[i] == 0 && has_dep_cycle_dfs(input, i, color)) {
            cycle = true;
            break;
        }
    }
    ae_free(color);
    if (cycle) abort();
}

/* ========================================================================= */
/* Public entry point                                                        */
/* ========================================================================= */
SemanticAnalyzeResult ae_semantic_analyze(
    const SemanticInput *input,
    const SemanticOptions *options,
    Arena *result_arena
) {
    SemanticTargetLayout layout;
    uint32_t core_id = 0;
    uint32_t entry_id = 0;
    validate_inputs_or_abort(input, options, result_arena, &layout, &core_id, &entry_id);

    Arena *scratch = ae_arena_create();
    SemaContext ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.input = input;
    ctx.options = options;
    ctx.target = layout;
    ctx.target_feature_mask = (options->target_feature_mask != 0ull)
                                  ? options->target_feature_mask
                                  : ae_semantic_baseline_feature_mask(options->target);
    ctx.result_arena = result_arena;
    ctx.scratch = scratch;
    ctx.project_count = (uint32_t)input->projects.count;
    ctx.core_project_id = core_id;
    ctx.entry_project_id = entry_id;
    ctx.entry_func_id = SEMANTIC_INVALID_ID;

    ctx.core_types.type_bool = SEMANTIC_INVALID_ID;
    ctx.core_types.type_i8 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_i16 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_i32 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_i64 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_isize = SEMANTIC_INVALID_ID;
    ctx.core_types.type_u8 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_u16 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_u32 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_u64 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_usize = SEMANTIC_INVALID_ID;
    ctx.core_types.type_f32 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_f64 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_string = SEMANTIC_INVALID_ID;
    ctx.core_types.type_u8_view = SEMANTIC_INVALID_ID;

    ctx.diagnostics = sema_diag_entry_vec_make(scratch);
    ctx.types = sema_type_vec_make(scratch);
    ctx.type_intern_index = ae_hash_index_make(scratch);
    ctx.type_origins = sema_type_origin_vec_make(scratch);
    ctx.type_origin_index = ae_hash_index_make(scratch);
    ctx.sym_types = sema_symtype_vec_make(scratch);
    ctx.sym_type_index = ae_hash_index_make(scratch);
    ctx.rodata = sema_rodata_vec_make(scratch);
    ctx.rodata_index = ae_hash_index_make(scratch);
    ctx.globals = sema_global_vec_make(scratch);
    ctx.functions = sema_func_vec_make(scratch);
    ctx.test_syms = sema_sym_vec_make(scratch);
    ctx.tests = sema_test_vec_make(scratch);
    ctx.gtype_insts = sema_gtype_inst_vec_make(scratch);
    ctx.gtype_inst_index = ae_hash_index_make(scratch);
    ctx.gglobal_insts = sema_gglobal_inst_vec_make(scratch);
    ctx.gglobal_inst_index = ae_hash_index_make(scratch);
    ctx.gfunc_insts = sema_gfunc_inst_vec_make(scratch);
    ctx.gfunc_inst_index = ae_hash_index_make(scratch);
    ctx.failed_generic_decls = sema_func_decl_vec_make(scratch);
    ctx.failed_generic_decl_index = ae_hash_index_make(scratch);
    ctx.type_expand_stack = sema_expand_stack_make(scratch);
    ctx.req_check_stack = sema_req_stack_make(scratch);
    ctx.ext_syms = sema_ext_sym_vec_make(scratch);
    ctx.ext_sym_index = ae_hash_index_make(scratch);
    ctx.pending_cabi = sema_pending_cabi_vec_make(scratch);
    ctx.pending_ginst_layouts = sema_pending_ginst_vec_make(scratch);
    ctx.stage2_layouts_done = false;

    /* Stage 1 -> barrier -> Stage 2 -> barrier -> Stage 3 -> barrier -> Stage 4 -> Stage 5 -> Stage 6 */
    sema_stage1_collect(&ctx);
    if (ctx.error_count == 0) {
        sema_stage2_types_and_core(&ctx);
    }
    if (ctx.error_count == 0) {
        sema_stage3_consts_and_ffi(&ctx);
    }
    if (ctx.error_count == 0) {
        sema_stage4_generic_def_checks(&ctx);
        sema_stage5_check_bodies(&ctx);
        sema_stage6_entry_and_freeze(&ctx, NULL);
    }

    sema_sort_diagnostics(scratch, &ctx.diagnostics);

    SemanticAnalyzeResult res;
    memset(&res, 0, sizeof(res));
    if (ctx.diagnostics.count > 0) {
        Diagnostic *darr = (Diagnostic *)ae_arena_mallocn(result_arena, ctx.diagnostics.count, sizeof(Diagnostic));
        for (size_t i = 0; i < ctx.diagnostics.count; ++i) {
            darr[i] = ctx.diagnostics.data[i].diag;
        }
        res.diagnostics = ae_diagnostic_slice_make(darr, ctx.diagnostics.count);
    }
    if (ctx.error_count == 0) {
        res.program = sema_freeze_program(&ctx);
    } else {
        res.program = NULL;
    }

    ae_arena_destroy(scratch);
    return res;
}
