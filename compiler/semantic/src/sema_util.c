#include "sema_internal.h"

#include <stdarg.h>
#include <stdio.h>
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
AE_SLICE_DEFINE(SemanticMatchArmSlice, ae_semantic_match_arm_slice, SemanticMatchArm)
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

bool sema_decode_byte_literal(StringView raw_lit, uint8_t *out_byte) {
    *out_byte = 0;
    if (raw_lit.length < 4 || raw_lit.data[0] != 'b' || raw_lit.data[1] != '\'' ||
        raw_lit.data[raw_lit.length - 1] != '\'') {
        return false;
    }
    const uint8_t *s = raw_lit.data + 2;
    size_t slen = raw_lit.length - 3;
    if (s[0] == '\\') {
        if (slen < 2 || s[1] == 'u') return false;
        size_t pos = 1;
        bool is_raw = false;
        uint32_t val = 0;
        if (!decode_escape(s, slen, &pos, &is_raw, &val) || pos != slen || val > 0x7Fu) {
            return false;
        }
        *out_byte = (uint8_t)val;
        return true;
    }
    if (slen != 1 || s[0] == 0u || s[0] > 0x7Fu || s[0] == '\'' || s[0] == '\\' ||
        s[0] == '\r' || s[0] == '\n') {
        return false;
    }
    *out_byte = s[0];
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
/* Qualified names, link names & location formatting                         */
/* ========================================================================= */
StringView sema_make_qualified_name(
    Arena *arena,
    const SemaNamespace *ns,
    const SemaSymbol *owner_type_sym,
    StringView decl_name
) {
    bool has_ns = (ns != NULL && ns->full_path.length > 0);
    bool has_owner = (owner_type_sym != NULL && owner_type_sym->name.length > 0);

    if (has_ns && has_owner) {
        return sema_arena_printf(
            arena, "%.*s::%.*s::%.*s",
            (int)ns->full_path.length, (const char *)ns->full_path.data,
            (int)owner_type_sym->name.length, (const char *)owner_type_sym->name.data,
            (int)decl_name.length, (const char *)decl_name.data
        );
    }
    if (has_ns) {
        return sema_arena_printf(
            arena, "%.*s::%.*s",
            (int)ns->full_path.length, (const char *)ns->full_path.data,
            (int)decl_name.length, (const char *)decl_name.data
        );
    }
    if (has_owner) {
        return sema_arena_printf(
            arena, "%.*s::%.*s",
            (int)owner_type_sym->name.length, (const char *)owner_type_sym->name.data,
            (int)decl_name.length, (const char *)decl_name.data
        );
    }
    return ae_string_view_clone(arena, decl_name);
}

static size_t append_str(char *buf, size_t cap, size_t pos, const char *s, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        if (pos + 1 < cap) buf[pos] = s[i];
        pos += 1;
    }
    return pos;
}

static size_t append_mangled_part(char *buf, size_t cap, size_t pos, StringView sv) {
    char num[32];
    int n = snprintf(num, sizeof(num), "_%zu_", sv.length);
    if (n > 0) pos = append_str(buf, cap, pos, num, (size_t)n);
    for (size_t i = 0; i < sv.length; ++i) {
        uint8_t c = sv.data[i];
        char ch = ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                   (c >= '0' && c <= '9') || c == '_')
                      ? (char)c
                      : '_';
        if (pos + 1 < cap) buf[pos] = ch;
        pos += 1;
    }
    return pos;
}

static size_t append_ns_segments(char *buf, size_t cap, size_t pos, const SemaNamespace *ns) {
    if (ns == NULL || ns->full_path.length == 0) return pos;
    const uint8_t *p = ns->full_path.data;
    size_t len = ns->full_path.length;
    size_t seg_start = 0;
    for (size_t i = 0; i <= len; ++i) {
        bool at_sep = (i + 1 < len && p[i] == ':' && p[i + 1] == ':');
        if (i == len || at_sep) {
            if (i > seg_start) {
                pos = append_str(buf, cap, pos, "_N", 2);
                pos = append_mangled_part(buf, cap, pos, ae_string_view_make(p + seg_start, i - seg_start));
            }
            if (at_sep) {
                i += 1;
                seg_start = i + 1;
            }
        }
    }
    return pos;
}

static size_t append_canonical_type(
    const SemaContext *ctx,
    char *buf,
    size_t cap,
    size_t pos,
    SemanticTypeId tid,
    unsigned depth
);

static size_t append_generic_args(
    const SemaContext *ctx,
    char *buf,
    size_t cap,
    size_t pos,
    const SemaGenericArg *args,
    size_t arg_count,
    unsigned depth
) {
    char hdr[32];
    int hn = snprintf(hdr, sizeof(hdr), "_G%zu", arg_count);
    if (hn > 0) pos = append_str(buf, cap, pos, hdr, (size_t)hn);
    for (size_t i = 0; i < arg_count; ++i) {
        if (args[i].is_const) {
            char tmp[64];
            int n = snprintf(tmp, sizeof(tmp), "_C%llu_", (unsigned long long)args[i].const_usize);
            if (n > 0) pos = append_str(buf, cap, pos, tmp, (size_t)n);
        } else {
            pos = append_str(buf, cap, pos, "_Y", 2);
            pos = append_canonical_type(ctx, buf, cap, pos, args[i].type_id, depth + 1u);
        }
    }
    return pos;
}

static size_t append_canonical_type(
    const SemaContext *ctx,
    char *buf,
    size_t cap,
    size_t pos,
    SemanticTypeId tid,
    unsigned depth
) {
    const SemanticType *t = sema_get_type(ctx, tid);
    if (t == NULL || depth > 256u) {
        char tmp[32];
        int n = snprintf(tmp, sizeof(tmp), "t%u_", (unsigned)tid);
        if (n > 0) pos = append_str(buf, cap, pos, tmp, (size_t)n);
        return pos;
    }

    switch (t->kind) {
    case SEMANTIC_TYPE_BOOL:  return append_str(buf, cap, pos, "b_", 2);
    case SEMANTIC_TYPE_I8:    return append_str(buf, cap, pos, "i8_", 3);
    case SEMANTIC_TYPE_I16:   return append_str(buf, cap, pos, "i16_", 4);
    case SEMANTIC_TYPE_I32:   return append_str(buf, cap, pos, "i32_", 4);
    case SEMANTIC_TYPE_I64:   return append_str(buf, cap, pos, "i64_", 4);
    case SEMANTIC_TYPE_ISIZE: return append_str(buf, cap, pos, "is_", 3);
    case SEMANTIC_TYPE_U8:    return append_str(buf, cap, pos, "u8_", 3);
    case SEMANTIC_TYPE_U16:   return append_str(buf, cap, pos, "u16_", 4);
    case SEMANTIC_TYPE_U32:   return append_str(buf, cap, pos, "u32_", 4);
    case SEMANTIC_TYPE_U64:   return append_str(buf, cap, pos, "u64_", 4);
    case SEMANTIC_TYPE_USIZE: return append_str(buf, cap, pos, "us_", 3);
    case SEMANTIC_TYPE_F32:   return append_str(buf, cap, pos, "f32_", 4);
    case SEMANTIC_TYPE_F64:   return append_str(buf, cap, pos, "f64_", 4);

    case SEMANTIC_TYPE_ARRAY: {
        char tmp[48];
        int n = snprintf(tmp, sizeof(tmp), "A%llu_", (unsigned long long)t->data.array_info.length);
        if (n > 0) pos = append_str(buf, cap, pos, tmp, (size_t)n);
        return append_canonical_type(ctx, buf, cap, pos, t->data.array_info.element_type_id, depth + 1u);
    }

    case SEMANTIC_TYPE_SIMD:
    case SEMANTIC_TYPE_SIMD_MASK: {
        char tag = (t->kind == SEMANTIC_TYPE_SIMD) ? 'V' : 'M';
        char tmp[32];
        int n = snprintf(tmp, sizeof(tmp), "%c%u_", tag, (unsigned)t->data.simd_info.lane_count);
        if (n > 0) pos = append_str(buf, cap, pos, tmp, (size_t)n);
        return append_canonical_type(ctx, buf, cap, pos, t->data.simd_info.element_type_id, depth + 1u);
    }

    case SEMANTIC_TYPE_REFERENCE: {
        const char *pfx = "Rw_";
        if (t->data.ref_info.modifier == SYNTAX_REFERENCE_MODIFIER_READONLY) pfx = "Rr_";
        else if (t->data.ref_info.modifier == SYNTAX_REFERENCE_MODIFIER_WRITEONLY) pfx = "Ro_";
        else if (t->data.ref_info.modifier == SYNTAX_REFERENCE_MODIFIER_NOACCESS) pfx = "Rn_";
        pos = append_str(buf, cap, pos, pfx, 3);
        return append_canonical_type(ctx, buf, cap, pos, t->data.ref_info.pointee_type_id, depth + 1u);
    }

    case SEMANTIC_TYPE_FUNCTION: {
        char cc = 'd';
        if (t->data.func_info.call_conv == SEMANTIC_CALL_CONV_CDECL) cc = 'c';
        else if (t->data.func_info.call_conv == SEMANTIC_CALL_CONV_SYSTEM) cc = 's';
        char tmp[48];
        int n = snprintf(tmp, sizeof(tmp), "F%c%zu_", cc, t->data.func_info.parameter_types.count);
        if (n > 0) pos = append_str(buf, cap, pos, tmp, (size_t)n);
        for (size_t i = 0; i < t->data.func_info.parameter_types.count; ++i) {
            pos = append_canonical_type(ctx, buf, cap, pos, t->data.func_info.parameter_types.data[i], depth + 1u);
        }
        if (t->data.func_info.return_kind == SEMANTIC_RETURN_NONE) {
            return append_str(buf, cap, pos, "v_", 2);
        }
        if (t->data.func_info.return_kind == SEMANTIC_RETURN_NEVER) {
            return append_str(buf, cap, pos, "x_", 2);
        }
        pos = append_str(buf, cap, pos, "r_", 2);
        return append_canonical_type(ctx, buf, cap, pos, t->data.func_info.return_type_id, depth + 1u);
    }

    case SEMANTIC_TYPE_STRUCT:
    case SEMANTIC_TYPE_UNION:
    case SEMANTIC_TYPE_ENUM:
    case SEMANTIC_TYPE_VARIANT: {
        uint32_t ginst = UINT32_MAX;
        const SemaSymbol *sym = sema_type_origin_sym(ctx, tid, &ginst);
        if (sym == NULL) {
            char tmp[32];
            int n = snprintf(tmp, sizeof(tmp), "t%u_", (unsigned)tid);
            if (n > 0) pos = append_str(buf, cap, pos, tmp, (size_t)n);
            return pos;
        }
        pos = append_str(buf, cap, pos, "T", 1);
        pos = append_mangled_part(buf, cap, pos, ctx->projects[sym->project_id].input->project_key);
        pos = append_ns_segments(buf, cap, pos, sym->owner_ns);
        pos = append_str(buf, cap, pos, "_D", 2);
        pos = append_mangled_part(buf, cap, pos, sym->name);
        if (ginst != UINT32_MAX && ginst < ctx->gtype_insts.count) {
            const SemaGenericTypeInst *ti = &ctx->gtype_insts.data[ginst];
            if (ti->arg_count > 0 && ti->args != NULL) {
                pos = append_generic_args(ctx, buf, cap, pos, ti->args, ti->arg_count, depth + 1u);
            }
        }
        return append_str(buf, cap, pos, "_E_", 3);
    }
    }
    return pos;
}

StringView sema_make_internal_link_name(
    SemaContext *ctx,
    uint32_t project_id,
    const SemaNamespace *ns,
    const SemaSymbol *owner_type_sym,
    StringView decl_name,
    const SemaGenericArg *args,
    size_t arg_count
) {
    StringView pkey = ctx->projects[project_id].input->project_key;
    char stack_buf[512];
    size_t cap = sizeof(stack_buf);
    char *buf = stack_buf;

    for (int pass = 0; pass < 2; ++pass) {
        size_t pos = 0;
        pos = append_str(buf, cap, pos, "_AE", 3);
        pos = append_mangled_part(buf, cap, pos, pkey);
        pos = append_ns_segments(buf, cap, pos, ns);
        if (owner_type_sym != NULL) {
            pos = append_str(buf, cap, pos, "_T", 2);
            pos = append_mangled_part(buf, cap, pos, owner_type_sym->name);
        }
        pos = append_str(buf, cap, pos, "_D", 2);
        pos = append_mangled_part(buf, cap, pos, decl_name);
        if (arg_count > 0 && args != NULL) {
            pos = append_generic_args(ctx, buf, cap, pos, args, arg_count, 0u);
        }
        if (pass == 0) {
            if (pos < cap) {
                buf[pos] = '\0';
                return ae_string_view_clone(ctx->result_arena, ae_string_view_make((const uint8_t *)buf, pos));
            }
            cap = pos + 1;
            buf = (char *)ae_arena_malloc(ctx->result_arena, cap);
        } else {
            buf[pos] = '\0';
            return ae_string_view_make((const uint8_t *)buf, pos);
        }
    }
    return (StringView){NULL, 0};
}

StringView sema_format_location_string(
    Arena *arena,
    const Source *source,
    Span span,
    StringView qualified_name,
    StringView prefix_msg,
    bool has_prefix
) {
    SourceLocation loc = {1, 1};
    if (source != NULL) {
        (void)ae_source_get_location(source, span.begin, &loc);
    }
    if (has_prefix) {
        return sema_arena_printf(
            arena, "%.*s[%zu,%zu]: %.*s",
            (int)qualified_name.length, qualified_name.data ? (const char *)qualified_name.data : "",
            loc.line, loc.column,
            (int)prefix_msg.length, prefix_msg.data ? (const char *)prefix_msg.data : ""
        );
    }
    return sema_arena_printf(
        arena, "%.*s[%zu,%zu]",
        (int)qualified_name.length, qualified_name.data ? (const char *)qualified_name.data : "",
        loc.line, loc.column
    );
}
