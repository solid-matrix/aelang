#include "sema_internal.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static bool sv_eq_lit(StringView sv, const char *lit) {
    return ae_string_view_equal(sv, ae_string_view_from_cstr(lit));
}

static uint64_t f32_to_bits(float v) {
    uint32_t b32 = 0;
    memcpy(&b32, &v, sizeof(b32));
    return (uint64_t)b32;
}

static uint64_t f64_to_bits(double v) {
    uint64_t b64 = 0;
    memcpy(&b64, &v, sizeof(b64));
    return b64;
}

bool sema_eval_is_direct_zeroed(const SyntaxNode *expr) {
    while (expr != NULL && expr->kind == SYNTAX_KIND_PARENTHESIZED_EXPR) {
        expr = ((const SyntaxParenthesizedExpr *)expr)->expression;
    }
    if (expr == NULL || expr->kind != SYNTAX_KIND_BUILTIN_EXPR) return false;
    const SyntaxBuiltinExpr *be = (const SyntaxBuiltinExpr *)expr;
    return sv_eq_lit(be->name->value, "zeroed");
}

static bool rodata_eq_sv(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const SemaContext *ctx = (const SemaContext *)eq_ctx;
    const StringView *bytes = (const StringView *)key;
    return ae_string_view_equal(ctx->rodata.data[existing_idx].bytes, *bytes);
}

SemanticRodataId sema_intern_rodata(SemaContext *ctx, StringView bytes) {
    uint64_t h = ae_hash_sv(bytes);
    uint32_t found = ae_hash_index_find(&ctx->rodata_index, h, &bytes, rodata_eq_sv, ctx);
    if (found != AE_HASH_INDEX_EMPTY) {
        return ctx->rodata.data[found].id;
    }
    SemanticRodata rd;
    rd.id = (SemanticRodataId)ctx->rodata.count;
    rd.bytes = ae_string_view_clone(ctx->result_arena, bytes);
    sema_rodata_vec_push(&ctx->rodata, rd);
    ae_hash_index_insert_unique(&ctx->rodata_index, h, (uint32_t)rd.id);
    return rd.id;
}

bool sema_parse_int_literal(
    SemaContext *ctx,
    StringView raw,
    bool negate_literal,
    SemanticTypeId *out_tid,
    uint64_t *out_bits
) {
    const char *p = (const char *)raw.data;
    size_t len = raw.length;
    if (len == 0) return false;

    uint32_t base = 10u;
    size_t start = 0;
    if (len >= 2 && p[0] == '0' && (p[1] == 'b' || p[1] == 'o' || p[1] == 'x')) {
        if (p[1] == 'b') base = 2u;
        else if (p[1] == 'o') base = 8u;
        else base = 16u;
        start = 2;
    }

    /* Detect optional suffix at end (note: in hex, only i/u suffixes follow after optional '_' or non-hex 'i'/'u') */
    SemanticTypeId tid = ctx->core_types.type_i32;
    size_t body_end = len;

    static const struct {
        const char *suf;
        size_t slen;
        int kind; /* 0..9 -> i8..usize */
    } kSuf[] = {
        {"i16", 3, 1}, {"i32", 3, 2}, {"i64", 3, 3},
        {"u16", 3, 6}, {"u32", 3, 7}, {"u64", 3, 8},
        {"i8", 2, 0},  {"u8", 2, 5},
        {"i", 1, 4},   {"u", 1, 9},
    };
    SemanticTypeId kind_tids[10] = {
        ctx->core_types.type_i8, ctx->core_types.type_i16, ctx->core_types.type_i32,
        ctx->core_types.type_i64, ctx->core_types.type_isize,
        ctx->core_types.type_u8, ctx->core_types.type_u16, ctx->core_types.type_u32,
        ctx->core_types.type_u64, ctx->core_types.type_usize,
    };
    for (size_t i = 0; i < sizeof(kSuf) / sizeof(kSuf[0]); ++i) {
        if (len > start + kSuf[i].slen &&
            memcmp(p + (len - kSuf[i].slen), kSuf[i].suf, kSuf[i].slen) == 0) {
            body_end = len - kSuf[i].slen;
            if (body_end > start && p[body_end - 1] == '_') {
                body_end -= 1;
            }
            tid = kind_tids[kSuf[i].kind];
            break;
        }
    }

    uint64_t mag = 0;
    for (size_t i = start; i < body_end; ++i) {
        char c = p[i];
        if (c == '_') continue;
        uint32_t digit = 0;
        if (c >= '0' && c <= '9') digit = (uint32_t)(c - '0');
        else if (c >= 'a' && c <= 'f') digit = (uint32_t)(c - 'a' + 10);
        else if (c >= 'A' && c <= 'F') digit = (uint32_t)(c - 'A' + 10);
        else return false;
        if (digit >= base) return false;
        if (mag > (UINT64_MAX - digit) / base) {
            return false; /* Overflow > u64::MAX */
        }
        mag = mag * base + digit;
    }

    bool is_signed = sema_type_is_signed_int(ctx, tid);
    uint64_t width = sema_type_int_bit_width(ctx, tid);
    uint64_t mask = sema_type_int_mask(ctx, tid);
    *out_tid = tid;

    if (negate_literal) {
        if (!is_signed) return false;
        uint64_t max_neg_mag = UINT64_C(1) << (width - 1u);
        if (mag > max_neg_mag) return false;
        *out_bits = (UINT64_C(0) - mag) & mask;
        return true;
    }

    if (is_signed) {
        uint64_t max_pos = (UINT64_C(1) << (width - 1u)) - 1u;
        if (mag > max_pos) return false;
        *out_tid = tid;
        *out_bits = mag & mask;
        return true;
    } else {
        if (mag > mask) return false;
        *out_tid = tid;
        *out_bits = mag & mask;
        return true;
    }
}

bool sema_parse_float_literal(
    SemaContext *ctx,
    StringView raw,
    SemanticTypeId *out_tid,
    uint64_t *out_bits
) {
    size_t len = raw.length;
    if (len == 0) return false;
    bool is_f32 = false;
    size_t body_end = len;
    if (len > 3 && memcmp(raw.data + len - 3, "f32", 3) == 0) {
        is_f32 = true;
        body_end = len - 3;
    } else if (len > 3 && memcmp(raw.data + len - 3, "f64", 3) == 0) {
        is_f32 = false;
        body_end = len - 3;
    }
    if (body_end > 0 && raw.data[body_end - 1] == '_') {
        body_end -= 1;
    }

    char *buf = (char *)ae_arena_alloc(ctx->scratch, body_end + 1, 1);
    size_t out_n = 0;
    bool exact_zero = true;
    bool in_exp = false;
    for (size_t i = 0; i < body_end; ++i) {
        char c = (char)raw.data[i];
        if (c == '_') continue;
        if (c == 'e' || c == 'E') in_exp = true;
        if (!in_exp && c >= '1' && c <= '9') exact_zero = false;
        buf[out_n++] = c;
    }
    buf[out_n] = '\0';

    errno = 0;
    char *endp = NULL;
    if (is_f32) {
        float v = strtof(buf, &endp);
        if (endp == buf || *endp != '\0') return false;
        if (isinf(v) || isnan(v)) return false;
        if (!exact_zero && v == 0.0f) return false;
        *out_tid = ctx->core_types.type_f32;
        *out_bits = f32_to_bits(v);
        return true;
    } else {
        double v = strtod(buf, &endp);
        if (endp == buf || *endp != '\0') return false;
        if (isinf(v) || isnan(v)) return false;
        if (!exact_zero && v == 0.0) return false;
        *out_tid = ctx->core_types.type_f64;
        *out_bits = f64_to_bits(v);
        return true;
    }
}

bool sema_eval_has_reloc(const SemaEvalVal *v) {
    if (v == NULL) return false;
    switch (v->kind) {
    case SEMA_EVAL_ADDR:
        return v->data.addr.kind == SEMA_ADDR_RODATA ||
               v->data.addr.kind == SEMA_ADDR_GLOBAL ||
               v->data.addr.kind == SEMA_ADDR_FUNC;
    case SEMA_EVAL_STRUCT:
    case SEMA_EVAL_ARRAY:
        for (size_t i = 0; i < v->data.seq.count; ++i) {
            if (sema_eval_has_reloc(&v->data.seq.items[i])) return true;
        }
        return false;
    case SEMA_EVAL_VARIANT:
        return v->data.variant.payload != NULL && sema_eval_has_reloc(v->data.variant.payload);
    case SEMA_EVAL_UNION:
        return v->data.union_val.has_reloc;
    default:
        return false;
    }
}

/* Convert a SEMA_EVAL_ZERO struct/variant into typed zero fields so padding becomes indeterminate on copy (B4) */
SemaEvalVal sema_eval_make_zero(SemaContext *ctx, SemanticTypeId tid) {
    const SemanticType *t = sema_get_type(ctx, tid);
    SemaEvalVal r;
    memset(&r, 0, sizeof(r));
    r.type_id = tid;
    r.is_direct_zeroed = false;
    if (t == NULL) return r;

    switch (t->kind) {
    case SEMANTIC_TYPE_BOOL:
        r.kind = SEMA_EVAL_BOOL;
        r.data.bool_val = false;
        return r;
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
    case SEMANTIC_TYPE_ENUM:
        r.kind = SEMA_EVAL_INT;
        r.data.int_bits = 0;
        return r;
    case SEMANTIC_TYPE_F32:
    case SEMANTIC_TYPE_F64:
        r.kind = SEMA_EVAL_FLOAT;
        r.data.float_val.bits = 0;
        r.data.float_val.bits_known = true;
        return r;
    case SEMANTIC_TYPE_REFERENCE:
    case SEMANTIC_TYPE_FUNCTION:
        r.kind = SEMA_EVAL_ADDR;
        r.data.addr.kind = SEMA_ADDR_NULL;
        return r;
    case SEMANTIC_TYPE_STRUCT: {
        size_t n = t->data.record.fields.count;
        r.kind = SEMA_EVAL_STRUCT;
        r.data.seq.count = n;
        r.data.seq.items = (SemaEvalVal *)ae_arena_calloc(ctx->scratch, n, sizeof(SemaEvalVal));
        for (size_t i = 0; i < n; ++i) {
            r.data.seq.items[i] = sema_eval_make_zero(ctx, t->data.record.fields.data[i].type_id);
        }
        return r;
    }
    case SEMANTIC_TYPE_ARRAY: {
        size_t n = (size_t)t->data.array_info.length;
        r.kind = SEMA_EVAL_ARRAY;
        r.data.seq.count = n;
        r.data.seq.items = (SemaEvalVal *)ae_arena_calloc(ctx->scratch, n, sizeof(SemaEvalVal));
        for (size_t i = 0; i < n; ++i) {
            r.data.seq.items[i] = sema_eval_make_zero(ctx, t->data.array_info.element_type_id);
        }
        return r;
    }
    case SEMANTIC_TYPE_SIMD: {
        size_t n = (size_t)t->data.simd_info.lane_count;
        r.kind = SEMA_EVAL_ARRAY;
        r.data.seq.count = n;
        r.data.seq.items = (SemaEvalVal *)ae_arena_calloc(ctx->scratch, n, sizeof(SemaEvalVal));
        for (size_t i = 0; i < n; ++i) {
            r.data.seq.items[i] = sema_eval_make_zero(ctx, t->data.simd_info.element_type_id);
        }
        return r;
    }
    case SEMANTIC_TYPE_SIMD_MASK: {
        size_t n = (size_t)t->data.simd_info.lane_count;
        const SemanticType *et = sema_get_type(ctx, t->data.simd_info.element_type_id);
        SemanticTypeId mask_lane_tid = ctx->core_types.type_u8;
        if (et != NULL) {
            if (et->size == 2u) mask_lane_tid = ctx->core_types.type_u16;
            else if (et->size == 4u) mask_lane_tid = ctx->core_types.type_u32;
            else if (et->size == 8u) mask_lane_tid = ctx->core_types.type_u64;
        }
        r.kind = SEMA_EVAL_ARRAY;
        r.data.seq.count = n;
        r.data.seq.items = (SemaEvalVal *)ae_arena_calloc(ctx->scratch, n, sizeof(SemaEvalVal));
        for (size_t i = 0; i < n; ++i) {
            r.data.seq.items[i] = sema_eval_make_zero(ctx, mask_lane_tid);
        }
        return r;
    }
    case SEMANTIC_TYPE_VARIANT: {
        r.kind = SEMA_EVAL_VARIANT;
        r.data.variant.case_index = 0;
        SemanticTypeId ptid = t->data.variant_info.cases.data[0].payload_type_id;
        if (sema_tid_is_valid(ptid)) {
            SemaEvalVal *p = (SemaEvalVal *)ae_arena_alloc(ctx->scratch, sizeof(SemaEvalVal), _Alignof(SemaEvalVal));
            *p = sema_eval_make_zero(ctx, ptid);
            r.data.variant.payload = p;
        }
        return r;
    }
    case SEMANTIC_TYPE_UNION: {
        r.kind = SEMA_EVAL_UNION;
        r.data.union_val.size = (size_t)t->size;
        r.data.union_val.bytes = (uint8_t *)ae_arena_calloc(ctx->scratch, (size_t)t->size, 1);
        r.data.union_val.known_mask = (uint8_t *)ae_arena_alloc(ctx->scratch, (size_t)t->size, 1);
        memset(r.data.union_val.known_mask, 1, (size_t)t->size);
        return r;
    }
    default:
        return r;
    }
}

SemaEvalVal sema_eval_copy_value(SemaContext *ctx, SemaEvalVal v) {
    const SemanticType *t = sema_get_type(ctx, v.type_id);
    if (t == NULL) return v;
    if (v.kind == SEMA_EVAL_ZERO) {
        if (t->kind == SEMANTIC_TYPE_UNION) {
            /* Union copy preserves all-zero known bytes */
            return sema_eval_make_zero(ctx, v.type_id);
        }
        if (t->kind == SEMANTIC_TYPE_STRUCT || t->kind == SEMANTIC_TYPE_VARIANT || t->kind == SEMANTIC_TYPE_ARRAY) {
            /* Clears padding/inactive-payload determinism per B4 */
            return sema_eval_make_zero(ctx, v.type_id);
        }
    }
    v.is_direct_zeroed = false;
    return v;
}

bool sema_eval_serialize_bytes(
    const SemaContext *ctx,
    const SemaEvalVal *v,
    uint8_t *bytes,
    uint8_t *known
) {
    const SemanticType *t = sema_get_type(ctx, v->type_id);
    if (t == NULL || !t->is_complete) return false;
    size_t sz = (size_t)t->size;
    memset(bytes, 0, sz);
    memset(known, 0, sz);

    if (v->kind == SEMA_EVAL_ZERO) {
        if (v->is_direct_zeroed || t->kind == SEMANTIC_TYPE_UNION || sema_type_is_scalar(ctx, v->type_id)) {
            memset(known, 1, sz);
            return true;
        }
        /* Non-direct zero on struct/variant/array: serialize logically so padding stays unknown */
        SemaEvalVal typed = sema_eval_make_zero((SemaContext *)(uintptr_t)ctx, v->type_id);
        return sema_eval_serialize_bytes(ctx, &typed, bytes, known);
    }

    switch (v->kind) {
    case SEMA_EVAL_BOOL:
        bytes[0] = v->data.bool_val ? 1u : 0u;
        known[0] = 1u;
        return true;
    case SEMA_EVAL_INT:
        for (size_t i = 0; i < sz; ++i) {
            bytes[i] = (uint8_t)((v->data.int_bits >> (i * 8u)) & 0xFFu);
            known[i] = 1u;
        }
        return true;
    case SEMA_EVAL_FLOAT:
        if (!v->data.float_val.bits_known) {
            /* Indeterminate NaN: bytes stay unknown */
            return true;
        }
        for (size_t i = 0; i < sz; ++i) {
            bytes[i] = (uint8_t)((v->data.float_val.bits >> (i * 8u)) & 0xFFu);
            known[i] = 1u;
        }
        return true;
    case SEMA_EVAL_ADDR:
        if (v->data.addr.kind == SEMA_ADDR_NULL) {
            memset(known, 1, sz);
            return true;
        }
        if (v->data.addr.kind == SEMA_ADDR_NUMERIC) {
            for (size_t i = 0; i < sz; ++i) {
                bytes[i] = (uint8_t)((v->data.addr.target >> (i * 8u)) & 0xFFu);
                known[i] = 1u;
            }
            return true;
        }
        /* Relocatable address cannot be serialized to constant bytes */
        return false;
    case SEMA_EVAL_STRUCT:
        for (size_t i = 0; i < t->data.record.fields.count; ++i) {
            size_t off = (size_t)t->data.record.fields.data[i].offset;
            if (!sema_eval_serialize_bytes(ctx, &v->data.seq.items[i], bytes + off, known + off)) {
                return false;
            }
        }
        return true;
    case SEMA_EVAL_ARRAY: {
        size_t esz = 0;
        if (t->kind == SEMANTIC_TYPE_ARRAY) {
            const SemanticType *et = sema_get_type(ctx, t->data.array_info.element_type_id);
            esz = (size_t)et->size;
        } else if (t->kind == SEMANTIC_TYPE_SIMD || t->kind == SEMANTIC_TYPE_SIMD_MASK) {
            const SemanticType *et = sema_get_type(ctx, t->data.simd_info.element_type_id);
            esz = (size_t)et->size;
        } else {
            return false;
        }
        for (size_t i = 0; i < v->data.seq.count; ++i) {
            if (!sema_eval_serialize_bytes(ctx, &v->data.seq.items[i], bytes + i * esz, known + i * esz)) {
                return false;
            }
        }
        return true;
    }
    case SEMA_EVAL_VARIANT: {
        const SemanticType *tag_t = sema_get_type(ctx, t->data.variant_info.tag_type_id);
        uint64_t tag = t->data.variant_info.cases.data[v->data.variant.case_index].tag_value;
        for (size_t i = 0; i < (size_t)tag_t->size; ++i) {
            bytes[i] = (uint8_t)((tag >> (i * 8u)) & 0xFFu);
            known[i] = 1u;
        }
        if (v->data.variant.payload != NULL) {
            size_t poff = (size_t)t->data.variant_info.payload_offset;
            if (!sema_eval_serialize_bytes(ctx, v->data.variant.payload, bytes + poff, known + poff)) {
                return false;
            }
        }
        return true;
    }
    case SEMA_EVAL_UNION:
        if (v->data.union_val.has_reloc) return false;
        memcpy(bytes, v->data.union_val.bytes, sz);
        memcpy(known, v->data.union_val.known_mask, sz);
        return true;
    default:
        return false;
    }
}

bool sema_eval_deserialize_bytes(
    SemaContext *ctx,
    SemanticTypeId dst_tid,
    const uint8_t *bytes,
    const uint8_t *known,
    SemaEvalVal *out_val
) {
    const SemanticType *t = sema_get_type(ctx, dst_tid);
    if (t == NULL || !t->is_complete) return false;
    size_t sz = (size_t)t->size;
    memset(out_val, 0, sizeof(*out_val));
    out_val->type_id = dst_tid;

    switch (t->kind) {
    case SEMANTIC_TYPE_BOOL:
        if (known[0] == 0u || (bytes[0] != 0u && bytes[0] != 1u)) return false;
        out_val->kind = SEMA_EVAL_BOOL;
        out_val->data.bool_val = (bytes[0] == 1u);
        return true;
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
    case SEMANTIC_TYPE_ENUM: {
        uint64_t acc = 0;
        for (size_t i = 0; i < sz; ++i) {
            if (known[i] == 0u) return false;
            acc |= ((uint64_t)bytes[i]) << (i * 8u);
        }
        out_val->kind = SEMA_EVAL_INT;
        out_val->data.int_bits = acc;
        return true;
    }
    case SEMANTIC_TYPE_F32:
    case SEMANTIC_TYPE_F64: {
        uint64_t acc = 0;
        for (size_t i = 0; i < sz; ++i) {
            if (known[i] == 0u) return false;
            acc |= ((uint64_t)bytes[i]) << (i * 8u);
        }
        out_val->kind = SEMA_EVAL_FLOAT;
        out_val->data.float_val.bits = acc;
        out_val->data.float_val.bits_known = true;
        return true;
    }
    case SEMANTIC_TYPE_REFERENCE:
    case SEMANTIC_TYPE_FUNCTION: {
        uint64_t acc = 0;
        for (size_t i = 0; i < sz; ++i) {
            if (known[i] == 0u) return false;
            acc |= ((uint64_t)bytes[i]) << (i * 8u);
        }
        out_val->kind = SEMA_EVAL_ADDR;
        if (acc == 0u) {
            out_val->data.addr.kind = SEMA_ADDR_NULL;
        } else {
            out_val->data.addr.kind = SEMA_ADDR_NUMERIC;
            out_val->data.addr.target = acc;
        }
        return true;
    }
    case SEMANTIC_TYPE_STRUCT: {
        size_t n = t->data.record.fields.count;
        out_val->kind = SEMA_EVAL_STRUCT;
        out_val->data.seq.count = n;
        out_val->data.seq.items = (SemaEvalVal *)ae_arena_calloc(ctx->scratch, n, sizeof(SemaEvalVal));
        for (size_t i = 0; i < n; ++i) {
            size_t off = (size_t)t->data.record.fields.data[i].offset;
            if (!sema_eval_deserialize_bytes(
                    ctx, t->data.record.fields.data[i].type_id,
                    bytes + off, known + off, &out_val->data.seq.items[i]
                )) {
                return false;
            }
        }
        return true;
    }
    case SEMANTIC_TYPE_ARRAY: {
        size_t n = (size_t)t->data.array_info.length;
        const SemanticType *et = sema_get_type(ctx, t->data.array_info.element_type_id);
        size_t esz = (size_t)et->size;
        out_val->kind = SEMA_EVAL_ARRAY;
        out_val->data.seq.count = n;
        out_val->data.seq.items = (SemaEvalVal *)ae_arena_calloc(ctx->scratch, n, sizeof(SemaEvalVal));
        for (size_t i = 0; i < n; ++i) {
            if (!sema_eval_deserialize_bytes(
                    ctx, t->data.array_info.element_type_id,
                    bytes + i * esz, known + i * esz, &out_val->data.seq.items[i]
                )) {
                return false;
            }
        }
        return true;
    }
    case SEMANTIC_TYPE_SIMD: {
        size_t n = (size_t)t->data.simd_info.lane_count;
        const SemanticType *et = sema_get_type(ctx, t->data.simd_info.element_type_id);
        size_t esz = (size_t)et->size;
        out_val->kind = SEMA_EVAL_ARRAY;
        out_val->data.seq.count = n;
        out_val->data.seq.items = (SemaEvalVal *)ae_arena_calloc(ctx->scratch, n, sizeof(SemaEvalVal));
        for (size_t i = 0; i < n; ++i) {
            if (!sema_eval_deserialize_bytes(
                    ctx, t->data.simd_info.element_type_id,
                    bytes + i * esz, known + i * esz, &out_val->data.seq.items[i]
                )) {
                return false;
            }
        }
        return true;
    }
    case SEMANTIC_TYPE_SIMD_MASK: {
        size_t n = (size_t)t->data.simd_info.lane_count;
        const SemanticType *et = sema_get_type(ctx, t->data.simd_info.element_type_id);
        size_t esz = (size_t)et->size;
        SemanticTypeId mask_lane_tid = ctx->core_types.type_u8;
        if (esz == 2u) mask_lane_tid = ctx->core_types.type_u16;
        else if (esz == 4u) mask_lane_tid = ctx->core_types.type_u32;
        else if (esz == 8u) mask_lane_tid = ctx->core_types.type_u64;
        out_val->kind = SEMA_EVAL_ARRAY;
        out_val->data.seq.count = n;
        out_val->data.seq.items = (SemaEvalVal *)ae_arena_calloc(ctx->scratch, n, sizeof(SemaEvalVal));
        for (size_t i = 0; i < n; ++i) {
            uint8_t first = bytes[i * esz];
            if (first != 0x00u && first != 0xFFu) return false;
            uint64_t acc = 0;
            for (size_t b = 0; b < esz; ++b) {
                if (known[i * esz + b] == 0u || bytes[i * esz + b] != first) return false;
                acc |= ((uint64_t)first) << (b * 8u);
            }
            out_val->data.seq.items[i].kind = SEMA_EVAL_INT;
            out_val->data.seq.items[i].type_id = mask_lane_tid;
            out_val->data.seq.items[i].data.int_bits = acc;
        }
        return true;
    }
    case SEMANTIC_TYPE_VARIANT: {
        const SemanticType *tag_t = sema_get_type(ctx, t->data.variant_info.tag_type_id);
        uint64_t tag = 0;
        for (size_t i = 0; i < (size_t)tag_t->size; ++i) {
            if (known[i] == 0u) return false;
            tag |= ((uint64_t)bytes[i]) << (i * 8u);
        }
        if (tag >= t->data.variant_info.cases.count) return false;
        out_val->kind = SEMA_EVAL_VARIANT;
        out_val->data.variant.case_index = (uint32_t)tag;
        SemanticTypeId ptid = t->data.variant_info.cases.data[tag].payload_type_id;
        if (sema_tid_is_valid(ptid)) {
            size_t poff = (size_t)t->data.variant_info.payload_offset;
            SemaEvalVal *p = (SemaEvalVal *)ae_arena_alloc(ctx->scratch, sizeof(SemaEvalVal), _Alignof(SemaEvalVal));
            if (!sema_eval_deserialize_bytes(ctx, ptid, bytes + poff, known + poff, p)) {
                return false;
            }
            out_val->data.variant.payload = p;
        }
        return true;
    }
    case SEMANTIC_TYPE_UNION: {
        out_val->kind = SEMA_EVAL_UNION;
        out_val->data.union_val.size = sz;
        out_val->data.union_val.bytes = (uint8_t *)ae_arena_alloc(ctx->scratch, sz, 1);
        out_val->data.union_val.known_mask = (uint8_t *)ae_arena_alloc(ctx->scratch, sz, 1);
        memcpy(out_val->data.union_val.bytes, bytes, sz);
        memcpy(out_val->data.union_val.known_mask, known, sz);
        return true;
    }
    default:
        return false;
    }
}

SemanticConstValue sema_eval_to_hir_const(SemaContext *ctx, const SemaEvalVal *v) {
    SemanticConstValue c;
    memset(&c, 0, sizeof(c));
    c.type_id = v->type_id;

    switch (v->kind) {
    case SEMA_EVAL_ZERO:
        c.kind = SEMANTIC_CONST_ZERO;
        return c;
    case SEMA_EVAL_BOOL:
        c.kind = SEMANTIC_CONST_BOOL;
        c.data.bool_val = v->data.bool_val;
        return c;
    case SEMA_EVAL_INT:
        c.kind = SEMANTIC_CONST_INT;
        c.data.int_bits = v->data.int_bits;
        return c;
    case SEMA_EVAL_FLOAT:
        c.kind = SEMANTIC_CONST_FLOAT;
        if (v->data.float_val.bits_known) {
            c.data.float_bits = v->data.float_val.bits;
        } else {
            const SemanticType *ft = sema_get_type(ctx, v->type_id);
            c.data.float_bits = (ft != NULL && ft->kind == SEMANTIC_TYPE_F32)
                                    ? UINT64_C(0x7FC00000)
                                    : UINT64_C(0x7FF8000000000000);
        }
        return c;
    case SEMA_EVAL_ADDR:
        switch (v->data.addr.kind) {
        case SEMA_ADDR_NULL:
            c.kind = SEMANTIC_CONST_NULL_REF;
            return c;
        case SEMA_ADDR_NUMERIC:
            c.kind = SEMANTIC_CONST_NUMERIC_ADDR;
            c.data.addr_bits = v->data.addr.target;
            return c;
        case SEMA_ADDR_RODATA:
            c.kind = SEMANTIC_CONST_RODATA_PTR;
            c.data.rodata_ptr.rodata_id = (SemanticRodataId)v->data.addr.target;
            c.data.rodata_ptr.byte_offset = v->data.addr.byte_offset;
            return c;
        case SEMA_ADDR_GLOBAL:
            c.kind = SEMANTIC_CONST_GLOBAL_ADDR;
            c.data.global_addr.global_id = (SemanticGlobalId)v->data.addr.target;
            c.data.global_addr.byte_offset = v->data.addr.byte_offset;
            return c;
        case SEMA_ADDR_FUNC:
            c.kind = SEMANTIC_CONST_FUNC_ADDR;
            c.data.func_id = (SemanticFunctionId)v->data.addr.target;
            return c;
        }
        return c;
    case SEMA_EVAL_STRUCT:
    case SEMA_EVAL_ARRAY: {
        c.kind = SEMANTIC_CONST_COMPOSITE;
        size_t n = v->data.seq.count;
        SemanticConstValue *elems = (SemanticConstValue *)ae_arena_calloc(
            ctx->result_arena, n, sizeof(SemanticConstValue)
        );
        for (size_t i = 0; i < n; ++i) {
            elems[i] = sema_eval_to_hir_const(ctx, &v->data.seq.items[i]);
        }
        c.data.composite.elements = ae_semantic_const_slice_make(elems, n);
        return c;
    }
    case SEMA_EVAL_VARIANT: {
        c.kind = SEMANTIC_CONST_COMPOSITE;
        c.data.composite.variant_case_index = v->data.variant.case_index;
        if (v->data.variant.payload != NULL) {
            SemanticConstValue *el = (SemanticConstValue *)ae_arena_alloc(
                ctx->result_arena, sizeof(SemanticConstValue), _Alignof(SemanticConstValue)
            );
            *el = sema_eval_to_hir_const(ctx, v->data.variant.payload);
            c.data.composite.elements = ae_semantic_const_slice_make(el, 1);
        }
        return c;
    }
    case SEMA_EVAL_UNION: {
        if (v->data.union_val.has_reloc) {
            c.kind = SEMANTIC_CONST_COMPOSITE;
            c.data.composite.union_field_index = v->data.union_val.reloc_field_index;
            SemanticConstValue *el = (SemanticConstValue *)ae_arena_alloc(
                ctx->result_arena, sizeof(SemanticConstValue), _Alignof(SemanticConstValue)
            );
            *el = sema_eval_to_hir_const(ctx, v->data.union_val.reloc_field_val);
            c.data.composite.elements = ae_semantic_const_slice_make(el, 1);
        } else {
            c.kind = SEMANTIC_CONST_UNION_BYTES;
            size_t sz = v->data.union_val.size;
            uint8_t *buf = (uint8_t *)ae_arena_alloc(ctx->result_arena, sz, 1);
            for (size_t i = 0; i < sz; ++i) {
                buf[i] = v->data.union_val.known_mask[i] ? v->data.union_val.bytes[i] : 0u;
            }
            c.data.union_bytes = ae_string_view_make(buf, sz);
        }
        return c;
    }
    }
    return c;
}

SemaEvalVal sema_eval_make_string_const(
    SemaContext *ctx,
    SemanticTypeId struct_tid,
    StringView bytes
) {
    SemaEvalVal r;
    memset(&r, 0, sizeof(r));
    r.type_id = struct_tid;
    if (bytes.length == 0) {
        r.kind = SEMA_EVAL_ZERO;
        r.is_direct_zeroed = true;
        return r;
    }
    SemanticRodataId rid = sema_intern_rodata(ctx, bytes);
    r.kind = SEMA_EVAL_STRUCT;
    r.data.seq.count = 2;
    r.data.seq.items = (SemaEvalVal *)ae_arena_calloc(ctx->scratch, 2, sizeof(SemaEvalVal));
    /* Field 0: data: &readonly u8 */
    r.data.seq.items[0].kind = SEMA_EVAL_ADDR;
    r.data.seq.items[0].type_id = sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_READONLY, ctx->core_types.type_u8);
    r.data.seq.items[0].data.addr.kind = SEMA_ADDR_RODATA;
    r.data.seq.items[0].data.addr.target = rid;
    r.data.seq.items[0].data.addr.byte_offset = 0;
    /* Field 1: length: usize */
    r.data.seq.items[1].kind = SEMA_EVAL_INT;
    r.data.seq.items[1].type_id = ctx->core_types.type_usize;
    r.data.seq.items[1].data.int_bits = (uint64_t)bytes.length;
    return r;
}
