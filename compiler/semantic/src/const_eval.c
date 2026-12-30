#include "sema_internal.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static bool sv_eq_lit(StringView sv, const char *lit) {
    return ae_string_view_equal(sv, ae_string_view_from_cstr(lit));
}

static uint64_t sign_extend_u64(uint64_t bits, uint64_t width) {
    if (width >= 64u) return bits;
    uint64_t sign_bit = UINT64_C(1) << (width - 1u);
    uint64_t mask = (UINT64_C(1) << width) - 1u;
    bits &= mask;
    if ((bits & sign_bit) != 0u) {
        return bits | ~mask;
    }
    return bits;
}

static int64_t to_signed_i64(uint64_t bits, uint64_t width) {
    uint64_t ext = sign_extend_u64(bits, width);
    int64_t res = 0;
    memcpy(&res, &ext, sizeof(res));
    return res;
}

static float bits_to_f32(uint64_t bits) {
    uint32_t b32 = (uint32_t)bits;
    float v = 0.0f;
    memcpy(&v, &b32, sizeof(v));
    return v;
}

static uint64_t f32_to_bits(float v) {
    uint32_t b32 = 0;
    memcpy(&b32, &v, sizeof(b32));
    return (uint64_t)b32;
}

static double bits_to_f64(uint64_t bits) {
    double v = 0.0;
    memcpy(&v, &bits, sizeof(v));
    return v;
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
static SemaEvalVal make_typed_zero_no_padding(SemaContext *ctx, SemanticTypeId tid) {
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
            r.data.seq.items[i] = make_typed_zero_no_padding(ctx, t->data.record.fields.data[i].type_id);
        }
        return r;
    }
    case SEMANTIC_TYPE_ARRAY: {
        size_t n = (size_t)t->data.array_info.length;
        r.kind = SEMA_EVAL_ARRAY;
        r.data.seq.count = n;
        r.data.seq.items = (SemaEvalVal *)ae_arena_calloc(ctx->scratch, n, sizeof(SemaEvalVal));
        for (size_t i = 0; i < n; ++i) {
            r.data.seq.items[i] = make_typed_zero_no_padding(ctx, t->data.array_info.element_type_id);
        }
        return r;
    }
    case SEMANTIC_TYPE_SIMD: {
        size_t n = (size_t)t->data.simd_info.lane_count;
        r.kind = SEMA_EVAL_ARRAY;
        r.data.seq.count = n;
        r.data.seq.items = (SemaEvalVal *)ae_arena_calloc(ctx->scratch, n, sizeof(SemaEvalVal));
        for (size_t i = 0; i < n; ++i) {
            r.data.seq.items[i] = make_typed_zero_no_padding(ctx, t->data.simd_info.element_type_id);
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
            r.data.seq.items[i] = make_typed_zero_no_padding(ctx, mask_lane_tid);
        }
        return r;
    }
    case SEMANTIC_TYPE_VARIANT: {
        r.kind = SEMA_EVAL_VARIANT;
        r.data.variant.case_index = 0;
        SemanticTypeId ptid = t->data.variant_info.cases.data[0].payload_type_id;
        if (sema_tid_is_valid(ptid)) {
            SemaEvalVal *p = (SemaEvalVal *)ae_arena_alloc(ctx->scratch, sizeof(SemaEvalVal), _Alignof(SemaEvalVal));
            *p = make_typed_zero_no_padding(ctx, ptid);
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
            return make_typed_zero_no_padding(ctx, v.type_id);
        }
        if (t->kind == SEMANTIC_TYPE_STRUCT || t->kind == SEMANTIC_TYPE_VARIANT || t->kind == SEMANTIC_TYPE_ARRAY) {
            /* Clears padding/inactive-payload determinism per B4 */
            return make_typed_zero_no_padding(ctx, v.type_id);
        }
    }
    v.is_direct_zeroed = false;
    return v;
}

static bool serialize_eval_to_bytes(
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
        SemaEvalVal typed = make_typed_zero_no_padding((SemaContext *)(uintptr_t)ctx, v->type_id);
        return serialize_eval_to_bytes(ctx, &typed, bytes, known);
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
            if (!serialize_eval_to_bytes(ctx, &v->data.seq.items[i], bytes + off, known + off)) {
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
            if (!serialize_eval_to_bytes(ctx, &v->data.seq.items[i], bytes + i * esz, known + i * esz)) {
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
            if (!serialize_eval_to_bytes(ctx, v->data.variant.payload, bytes + poff, known + poff)) {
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

static bool deserialize_bytes_to_eval(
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
            if (!deserialize_bytes_to_eval(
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
            if (!deserialize_bytes_to_eval(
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
            if (!deserialize_bytes_to_eval(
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
            if (!deserialize_bytes_to_eval(ctx, ptid, bytes + poff, known + poff, p)) {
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

static bool eval_enum_member(
    SemaContext *ctx,
    SemaSymbol *enum_sym,
    size_t member_idx,
    uint8_t *member_states,
    uint64_t *out_bits
);

static uint8_t *get_or_create_enum_states(SemaContext *ctx, SemaSymbol *enum_sym) {
    if (enum_sym->enum_member_states == NULL) {
        const SyntaxEnumDecl *ed = (const SyntaxEnumDecl *)enum_sym->ast_decl;
        enum_sym->enum_member_states = (uint8_t *)ae_arena_calloc(ctx->scratch, ed->members.count + 1, 1);
        if (enum_sym->eval_state == 2) {
            memset(enum_sym->enum_member_states, 2, ed->members.count);
        }
    }
    return enum_sym->enum_member_states;
}

static bool eval_enum_member_by_sym(
    SemaContext *ctx,
    SemaSymbol *enum_sym,
    size_t member_idx,
    uint64_t *out_bits
) {
    SemanticType *t = &ctx->types.data[enum_sym->type_id];
    if (enum_sym->eval_state == 2) {
        *out_bits = t->data.enum_info.members.data[member_idx].raw_bits;
        return true;
    }
    uint8_t *states = get_or_create_enum_states(ctx, enum_sym);
    return eval_enum_member(ctx, enum_sym, member_idx, states, out_bits);
}

static bool eval_enum_member(
    SemaContext *ctx,
    SemaSymbol *enum_sym,
    size_t member_idx,
    uint8_t *member_states,
    uint64_t *out_bits
) {
    const SyntaxEnumDecl *ed = (const SyntaxEnumDecl *)enum_sym->ast_decl;
    SemanticType *t = &ctx->types.data[enum_sym->type_id];
    SemanticTypeId utid = t->data.enum_info.underlying_type_id;
    SemanticEnumMemberValue *mv = (SemanticEnumMemberValue *)(uintptr_t)t->data.enum_info.members.data;
    if (member_states[member_idx] == 2) {
        *out_bits = mv[member_idx].raw_bits;
        return true;
    }
    if (member_states[member_idx] == 3) return false;
    if (member_states[member_idx] == 1) {
        const SyntaxEnumMember *m = (const SyntaxEnumMember *)ed->members.data[member_idx];
        sema_emit_error(ctx, SEMANTIC_ERROR_STATIC_DEPENDENCY_CYCLE, enum_sym->project_id, enum_sym->unit_index, enum_sym->source, m->name->header.span);
        member_states[member_idx] = 3;
        return false;
    }

    const SyntaxEnumMember *m = (const SyntaxEnumMember *)ed->members.data[member_idx];
    if (m->value == NULL) {
        member_states[member_idx] = 3;
        return false;
    }
    member_states[member_idx] = 1;
    SemaEvalVal val;
    bool ok = sema_eval_const_expr(
        ctx, enum_sym->project_id, enum_sym->unit_index, enum_sym->owner_ns, enum_sym->source,
        m->value, false, NULL, NULL, &val, NULL
    );
    if (!ok) {
        member_states[member_idx] = 3;
        return false;
    }
    if (val.type_id != utid && val.type_id != enum_sym->type_id) {
        sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, enum_sym->project_id, enum_sym->unit_index, enum_sym->source, m->value->span);
        member_states[member_idx] = 3;
        return false;
    }
    mv[member_idx].raw_bits = val.data.int_bits & sema_type_int_mask(ctx, utid);
    member_states[member_idx] = 2;
    *out_bits = mv[member_idx].raw_bits;
    return true;
}

static bool eval_all_enum_members(SemaContext *ctx, SemaSymbol *enum_sym) {
    if (enum_sym->eval_state == 2) return true;
    if (enum_sym->eval_state == 3 || enum_sym->layout_state != 2) return false;
    const SyntaxEnumDecl *ed = (const SyntaxEnumDecl *)enum_sym->ast_decl;
    uint8_t *states = get_or_create_enum_states(ctx, enum_sym);
    bool all_ok = true;
    for (size_t i = 0; i < ed->members.count; ++i) {
        uint64_t dummy = 0;
        if (!eval_enum_member(ctx, enum_sym, i, states, &dummy)) {
            all_ok = false;
        }
    }
    enum_sym->eval_state = all_ok ? 2 : 3;
    return all_ok;
}

static SemaEvalVal make_string_or_slice_const(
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

/* Evaluate a syntax expression in compile-time context.
 * When `skip_runtime_checks == true`, evaluates inside the untaken RHS of `&&` / `||`:
 * still validates names, types, const-expr formation, and static dependency cycles! */
static bool eval_expr_impl(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxNode *expr,
    bool allow_reloc,
    bool skip_runtime_checks,
    const SemaTypeSubst *subst,
    SemaFnCtx *fn_ctx,
    SemaEvalVal *out_val,
    bool *out_is_dependent
) {
    if (out_is_dependent != NULL) *out_is_dependent = false;
    if (expr == NULL) return false;
    memset(out_val, 0, sizeof(*out_val));

    if (expr->kind == SYNTAX_KIND_PARENTHESIZED_EXPR) {
        const SyntaxParenthesizedExpr *pe = (const SyntaxParenthesizedExpr *)expr;
        return eval_expr_impl(
            ctx, project_id, unit_index, ns, source, pe->expression,
            allow_reloc, skip_runtime_checks, subst, fn_ctx, out_val, out_is_dependent
        );
    }

    if (expr->kind == SYNTAX_KIND_INTEGER_LITERAL_EXPR) {
        const SyntaxIntegerLiteralExpr *il = (const SyntaxIntegerLiteralExpr *)expr;
        SemanticTypeId tid = SEMANTIC_INVALID_ID;
        uint64_t bits = 0;
        if (!sema_parse_int_literal(ctx, il->raw_value, false, &tid, &bits)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, project_id, unit_index, source, expr->span);
            return false;
        }
        out_val->kind = SEMA_EVAL_INT;
        out_val->type_id = tid;
        out_val->data.int_bits = bits;
        return true;
    }

    if (expr->kind == SYNTAX_KIND_FLOAT_LITERAL_EXPR) {
        const SyntaxFloatLiteralExpr *fl = (const SyntaxFloatLiteralExpr *)expr;
        SemanticTypeId tid = SEMANTIC_INVALID_ID;
        uint64_t bits = 0;
        if (!sema_parse_float_literal(ctx, fl->raw_value, &tid, &bits)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, project_id, unit_index, source, expr->span);
            return false;
        }
        out_val->kind = SEMA_EVAL_FLOAT;
        out_val->type_id = tid;
        out_val->data.float_val.bits = bits;
        out_val->data.float_val.bits_known = true;
        return true;
    }

    if (expr->kind == SYNTAX_KIND_RUNE_LITERAL_EXPR) {
        const SyntaxRuneLiteralExpr *rl = (const SyntaxRuneLiteralExpr *)expr;
        uint32_t scalar = 0;
        if (!sema_decode_rune_literal(rl->raw_value, &scalar)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, project_id, unit_index, source, expr->span);
            return false;
        }
        out_val->kind = SEMA_EVAL_INT;
        out_val->type_id = ctx->core_types.type_u32;
        out_val->data.int_bits = (uint64_t)scalar;
        return true;
    }

    if (expr->kind == SYNTAX_KIND_STRING_LITERAL_EXPR) {
        const SyntaxStringLiteralExpr *sl = (const SyntaxStringLiteralExpr *)expr;
        StringView decoded = {NULL, 0};
        if (!sema_decode_string_literal(ctx->scratch, sl->raw_value, &decoded)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, project_id, unit_index, source, expr->span);
            return false;
        }
        *out_val = make_string_or_slice_const(ctx, ctx->core_types.type_string, decoded);
        return true;
    }

    if (expr->kind == SYNTAX_KIND_UNARY_EXPR) {
        const SyntaxUnaryExpr *ue = (const SyntaxUnaryExpr *)expr;
        if (ue->op == SYNTAX_OPERATOR_DEREFERENCE) {
            sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
            return false;
        }
        /* Special rule: unary '-' directly on signed int literal merges sign before range check */
        if (ue->op == SYNTAX_OPERATOR_NEGATIVE && ue->operand->kind == SYNTAX_KIND_INTEGER_LITERAL_EXPR) {
            const SyntaxIntegerLiteralExpr *il = (const SyntaxIntegerLiteralExpr *)ue->operand;
            SemanticTypeId tid = SEMANTIC_INVALID_ID;
            uint64_t bits = 0;
            if (sema_parse_int_literal(ctx, il->raw_value, true, &tid, &bits)) {
                out_val->kind = SEMA_EVAL_INT;
                out_val->type_id = tid;
                out_val->data.int_bits = bits;
                return true;
            }
            if (sema_type_is_signed_int(ctx, tid)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, project_id, unit_index, source, expr->span);
                return false;
            }
        }

        SemaEvalVal opv;
        bool dep = false;
        if (!eval_expr_impl(
                ctx, project_id, unit_index, ns, source, ue->operand,
                false, skip_runtime_checks, subst, fn_ctx, &opv, out_is_dependent ? &dep : NULL
            )) {
            return false;
        }
        if (dep) {
            if (out_is_dependent != NULL) *out_is_dependent = true;
            out_val->type_id = opv.type_id;
            return true;
        }
        const SemanticType *ot = sema_get_type(ctx, opv.type_id);
        if (ue->op == SYNTAX_OPERATOR_NEGATIVE) {
            if (sema_type_is_signed_int(ctx, opv.type_id)) {
                uint64_t mask = sema_type_int_mask(ctx, opv.type_id);
                out_val->kind = SEMA_EVAL_INT;
                out_val->type_id = opv.type_id;
                out_val->data.int_bits = (UINT64_C(0) - opv.data.int_bits) & mask;
                return true;
            }
            if (sema_type_is_float(ctx, opv.type_id)) {
                uint64_t sign_bit = (ot->kind == SEMANTIC_TYPE_F32) ? UINT64_C(0x80000000) : (UINT64_C(1) << 63);
                out_val->kind = SEMA_EVAL_FLOAT;
                out_val->type_id = opv.type_id;
                out_val->data.float_val.bits = opv.data.float_val.bits ^ sign_bit;
                out_val->data.float_val.bits_known = opv.data.float_val.bits_known;
                return true;
            }
        } else if (ue->op == SYNTAX_OPERATOR_LOGICAL_NOT) {
            if (ot != NULL && ot->kind == SEMANTIC_TYPE_BOOL) {
                out_val->kind = SEMA_EVAL_BOOL;
                out_val->type_id = opv.type_id;
                out_val->data.bool_val = !opv.data.bool_val;
                return true;
            }
        } else if (ue->op == SYNTAX_OPERATOR_BITWISE_NOT) {
            if (sema_type_is_integer(ctx, opv.type_id) || (ot != NULL && ot->kind == SEMANTIC_TYPE_ENUM)) {
                uint64_t mask = sema_type_int_mask(ctx, opv.type_id);
                out_val->kind = SEMA_EVAL_INT;
                out_val->type_id = opv.type_id;
                out_val->data.int_bits = (~opv.data.int_bits) & mask;
                return true;
            }
        }
        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, expr->span);
        return false;
    }

    if (expr->kind == SYNTAX_KIND_BINARY_EXPR) {
        const SyntaxBinaryExpr *be = (const SyntaxBinaryExpr *)expr;
        /* Short-circuit && and || */
        if (be->op == SYNTAX_OPERATOR_LOGICAL_AND || be->op == SYNTAX_OPERATOR_LOGICAL_OR) {
            SemaEvalVal lv;
            bool ldep = false;
            if (!eval_expr_impl(
                    ctx, project_id, unit_index, ns, source, be->left,
                    false, skip_runtime_checks, subst, fn_ctx, &lv, out_is_dependent ? &ldep : NULL
                )) {
                return false;
            }
            if (!ldep && lv.type_id != ctx->core_types.type_bool) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, be->op_span);
                return false;
            }
            bool short_skip = skip_runtime_checks ||
                              (!ldep && ((be->op == SYNTAX_OPERATOR_LOGICAL_AND && !lv.data.bool_val) ||
                                         (be->op == SYNTAX_OPERATOR_LOGICAL_OR && lv.data.bool_val)));
            SemaEvalVal rv;
            bool rdep = false;
            if (!eval_expr_impl(
                    ctx, project_id, unit_index, ns, source, be->right,
                    false, short_skip, subst, fn_ctx, &rv, out_is_dependent ? &rdep : NULL
                )) {
                return false;
            }
            if (!rdep && rv.type_id != ctx->core_types.type_bool) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, be->op_span);
                return false;
            }
            if (ldep || (!short_skip && rdep)) {
                if (out_is_dependent != NULL) *out_is_dependent = true;
                out_val->type_id = ctx->core_types.type_bool;
                return true;
            }
            out_val->kind = SEMA_EVAL_BOOL;
            out_val->type_id = ctx->core_types.type_bool;
            if (be->op == SYNTAX_OPERATOR_LOGICAL_AND) {
                out_val->data.bool_val = lv.data.bool_val && (short_skip ? false : rv.data.bool_val);
            } else {
                out_val->data.bool_val = lv.data.bool_val || (short_skip ? true : rv.data.bool_val);
            }
            return true;
        }

        SemaEvalVal lv, rv;
        bool ldep = false, rdep = false;
        if (!eval_expr_impl(
                ctx, project_id, unit_index, ns, source, be->left,
                allow_reloc, skip_runtime_checks, subst, fn_ctx, &lv, out_is_dependent ? &ldep : NULL
            )) {
            return false;
        }
        if (!eval_expr_impl(
                ctx, project_id, unit_index, ns, source, be->right,
                allow_reloc, skip_runtime_checks, subst, fn_ctx, &rv, out_is_dependent ? &rdep : NULL
            )) {
            return false;
        }
        if (ldep || rdep) {
            if (out_is_dependent != NULL) *out_is_dependent = true;
            if (be->op >= SYNTAX_OPERATOR_EQUAL && be->op <= SYNTAX_OPERATOR_GREATER_EQUAL) {
                out_val->type_id = ctx->core_types.type_bool;
            } else {
                out_val->type_id = sema_tid_is_valid(lv.type_id) ? lv.type_id : rv.type_id;
            }
            return true;
        }

        const SemanticType *lt = sema_get_type(ctx, lv.type_id);
        const SemanticType *rt = sema_get_type(ctx, rv.type_id);
        if (lt == NULL || rt == NULL) return false;

        /* Shifts: left is integer, right is usize */
        if (be->op == SYNTAX_OPERATOR_SHIFT_LEFT || be->op == SYNTAX_OPERATOR_SHIFT_RIGHT) {
            if (!sema_type_is_integer(ctx, lv.type_id) || rv.type_id != ctx->core_types.type_usize) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, be->op_span);
                return false;
            }
            uint64_t w = sema_type_int_bit_width(ctx, lv.type_id);
            uint64_t mask = sema_type_int_mask(ctx, lv.type_id);
            uint64_t sh = rv.data.int_bits % w;
            uint64_t res = 0;
            if (be->op == SYNTAX_OPERATOR_SHIFT_LEFT) {
                res = (lv.data.int_bits << sh) & mask;
            } else if (sema_type_is_signed_int(ctx, lv.type_id)) {
                int64_t sv = to_signed_i64(lv.data.int_bits, w);
                /* Portable arithmetic right shift */
                uint64_t uext = (uint64_t)sv;
                if (sh == 0u) {
                    res = uext & mask;
                } else if (sv < 0) {
                    res = ((uext >> sh) | (~UINT64_C(0) << (64u - sh))) & mask;
                } else {
                    res = (uext >> sh) & mask;
                }
            } else {
                res = ((lv.data.int_bits & mask) >> sh) & mask;
            }
            out_val->kind = SEMA_EVAL_INT;
            out_val->type_id = lv.type_id;
            out_val->data.int_bits = res;
            return true;
        }

        /* Reference comparison == / != (forbid relocatable!) */
        if ((be->op == SYNTAX_OPERATOR_EQUAL || be->op == SYNTAX_OPERATOR_NOT_EQUAL) &&
            ((lt->kind == SEMANTIC_TYPE_REFERENCE && rt->kind == SEMANTIC_TYPE_REFERENCE &&
              lt->data.ref_info.pointee_type_id == rt->data.ref_info.pointee_type_id) ||
             (lt->kind == SEMANTIC_TYPE_FUNCTION && lv.type_id == rv.type_id))) {
            if (sema_eval_has_reloc(&lv) || sema_eval_has_reloc(&rv)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER, project_id, unit_index, source, be->op_span);
                return false;
            }
            uint64_t la = (lv.data.addr.kind == SEMA_ADDR_NUMERIC) ? lv.data.addr.target : 0u;
            uint64_t ra = (rv.data.addr.kind == SEMA_ADDR_NUMERIC) ? rv.data.addr.target : 0u;
            out_val->kind = SEMA_EVAL_BOOL;
            out_val->type_id = ctx->core_types.type_bool;
            out_val->data.bool_val = (be->op == SYNTAX_OPERATOR_EQUAL) ? (la == ra) : (la != ra);
            return true;
        }

        if (lv.type_id != rv.type_id) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, be->op_span);
            return false;
        }

        /* Bool == / != */
        if (lt->kind == SEMANTIC_TYPE_BOOL) {
            if (be->op != SYNTAX_OPERATOR_EQUAL && be->op != SYNTAX_OPERATOR_NOT_EQUAL) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, be->op_span);
                return false;
            }
            out_val->kind = SEMA_EVAL_BOOL;
            out_val->type_id = ctx->core_types.type_bool;
            out_val->data.bool_val = (be->op == SYNTAX_OPERATOR_EQUAL)
                                         ? (lv.data.bool_val == rv.data.bool_val)
                                         : (lv.data.bool_val != rv.data.bool_val);
            return true;
        }

        /* Enum ==, !=, &, |, ^ */
        if (lt->kind == SEMANTIC_TYPE_ENUM) {
            uint64_t mask = sema_type_int_mask(ctx, lv.type_id);
            uint64_t a = lv.data.int_bits & mask;
            uint64_t b = rv.data.int_bits & mask;
            if (be->op == SYNTAX_OPERATOR_EQUAL || be->op == SYNTAX_OPERATOR_NOT_EQUAL) {
                out_val->kind = SEMA_EVAL_BOOL;
                out_val->type_id = ctx->core_types.type_bool;
                out_val->data.bool_val = (be->op == SYNTAX_OPERATOR_EQUAL) ? (a == b) : (a != b);
                return true;
            }
            if (be->op == SYNTAX_OPERATOR_BITWISE_AND || be->op == SYNTAX_OPERATOR_BITWISE_OR ||
                be->op == SYNTAX_OPERATOR_BITWISE_XOR) {
                out_val->kind = SEMA_EVAL_INT;
                out_val->type_id = lv.type_id;
                if (be->op == SYNTAX_OPERATOR_BITWISE_AND) out_val->data.int_bits = a & b;
                else if (be->op == SYNTAX_OPERATOR_BITWISE_OR) out_val->data.int_bits = a | b;
                else out_val->data.int_bits = a ^ b;
                return true;
            }
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, be->op_span);
            return false;
        }

        /* Integer arithmetic, bitwise & comparisons */
        if (sema_type_is_integer(ctx, lv.type_id)) {
            uint64_t w = sema_type_int_bit_width(ctx, lv.type_id);
            uint64_t mask = sema_type_int_mask(ctx, lv.type_id);
            uint64_t ua = lv.data.int_bits & mask;
            uint64_t ub = rv.data.int_bits & mask;
            bool is_sig = sema_type_is_signed_int(ctx, lv.type_id);

            if (be->op >= SYNTAX_OPERATOR_EQUAL && be->op <= SYNTAX_OPERATOR_GREATER_EQUAL) {
                bool res = false;
                if (is_sig) {
                    int64_t sa = to_signed_i64(ua, w);
                    int64_t sb = to_signed_i64(ub, w);
                    if (be->op == SYNTAX_OPERATOR_EQUAL) res = (sa == sb);
                    else if (be->op == SYNTAX_OPERATOR_NOT_EQUAL) res = (sa != sb);
                    else if (be->op == SYNTAX_OPERATOR_LESS) res = (sa < sb);
                    else if (be->op == SYNTAX_OPERATOR_LESS_EQUAL) res = (sa <= sb);
                    else if (be->op == SYNTAX_OPERATOR_GREATER) res = (sa > sb);
                    else res = (sa >= sb);
                } else {
                    if (be->op == SYNTAX_OPERATOR_EQUAL) res = (ua == ub);
                    else if (be->op == SYNTAX_OPERATOR_NOT_EQUAL) res = (ua != ub);
                    else if (be->op == SYNTAX_OPERATOR_LESS) res = (ua < ub);
                    else if (be->op == SYNTAX_OPERATOR_LESS_EQUAL) res = (ua <= ub);
                    else if (be->op == SYNTAX_OPERATOR_GREATER) res = (ua > ub);
                    else res = (ua >= ub);
                }
                out_val->kind = SEMA_EVAL_BOOL;
                out_val->type_id = ctx->core_types.type_bool;
                out_val->data.bool_val = res;
                return true;
            }

            uint64_t res = 0;
            if (be->op == SYNTAX_OPERATOR_ADD) res = (ua + ub) & mask;
            else if (be->op == SYNTAX_OPERATOR_SUBTRACT) res = (ua - ub) & mask;
            else if (be->op == SYNTAX_OPERATOR_MULTIPLY) res = (ua * ub) & mask;
            else if (be->op == SYNTAX_OPERATOR_BITWISE_AND) res = ua & ub;
            else if (be->op == SYNTAX_OPERATOR_BITWISE_OR) res = ua | ub;
            else if (be->op == SYNTAX_OPERATOR_BITWISE_XOR) res = ua ^ ub;
            else if (be->op == SYNTAX_OPERATOR_DIVIDE || be->op == SYNTAX_OPERATOR_REMAINDER) {
                if (skip_runtime_checks) {
                    res = 0;
                } else {
                    if (ub == 0u) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_CONST_EVAL_FAILURE, project_id, unit_index, source, be->op_span);
                        return false;
                    }
                    if (is_sig) {
                        int64_t sa = to_signed_i64(ua, w);
                        int64_t sb = to_signed_i64(ub, w);
                        int64_t smin = to_signed_i64(UINT64_C(1) << (w - 1u), w);
                        if (sa == smin && sb == -1) {
                            sema_emit_error(ctx, SEMANTIC_ERROR_CONST_EVAL_FAILURE, project_id, unit_index, source, be->op_span);
                            return false;
                        }
                        int64_t q = (be->op == SYNTAX_OPERATOR_DIVIDE) ? (sa / sb) : (sa % sb);
                        res = ((uint64_t)q) & mask;
                    } else {
                        res = ((be->op == SYNTAX_OPERATOR_DIVIDE) ? (ua / ub) : (ua % ub)) & mask;
                    }
                }
            } else {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, be->op_span);
                return false;
            }
            out_val->kind = SEMA_EVAL_INT;
            out_val->type_id = lv.type_id;
            out_val->data.int_bits = res;
            return true;
        }

        /* Float arithmetic & comparisons */
        if (sema_type_is_float(ctx, lv.type_id)) {
            bool is_f32 = (lt->kind == SEMANTIC_TYPE_F32);
            if (be->op >= SYNTAX_OPERATOR_EQUAL && be->op <= SYNTAX_OPERATOR_GREATER_EQUAL) {
                double a = is_f32 ? (double)bits_to_f32(lv.data.float_val.bits) : bits_to_f64(lv.data.float_val.bits);
                double b = is_f32 ? (double)bits_to_f32(rv.data.float_val.bits) : bits_to_f64(rv.data.float_val.bits);
                bool res = false;
                if (be->op == SYNTAX_OPERATOR_EQUAL) res = (a == b);
                else if (be->op == SYNTAX_OPERATOR_NOT_EQUAL) res = (a != b);
                else if (be->op == SYNTAX_OPERATOR_LESS) res = (a < b);
                else if (be->op == SYNTAX_OPERATOR_LESS_EQUAL) res = (a <= b);
                else if (be->op == SYNTAX_OPERATOR_GREATER) res = (a > b);
                else res = (a >= b);
                out_val->kind = SEMA_EVAL_BOOL;
                out_val->type_id = ctx->core_types.type_bool;
                out_val->data.bool_val = res;
                return true;
            }
            if (be->op != SYNTAX_OPERATOR_ADD && be->op != SYNTAX_OPERATOR_SUBTRACT &&
                be->op != SYNTAX_OPERATOR_MULTIPLY && be->op != SYNTAX_OPERATOR_DIVIDE) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, be->op_span);
                return false;
            }
            out_val->kind = SEMA_EVAL_FLOAT;
            out_val->type_id = lv.type_id;
            if (is_f32) {
                float a = bits_to_f32(lv.data.float_val.bits);
                float b = bits_to_f32(rv.data.float_val.bits);
                float r = 0.0f;
                if (be->op == SYNTAX_OPERATOR_ADD) r = a + b;
                else if (be->op == SYNTAX_OPERATOR_SUBTRACT) r = a - b;
                else if (be->op == SYNTAX_OPERATOR_MULTIPLY) r = a * b;
                else r = a / b;
                out_val->data.float_val.bits = f32_to_bits(r);
                out_val->data.float_val.bits_known = !isnan(r);
            } else {
                double a = bits_to_f64(lv.data.float_val.bits);
                double b = bits_to_f64(rv.data.float_val.bits);
                double r = 0.0;
                if (be->op == SYNTAX_OPERATOR_ADD) r = a + b;
                else if (be->op == SYNTAX_OPERATOR_SUBTRACT) r = a - b;
                else if (be->op == SYNTAX_OPERATOR_MULTIPLY) r = a * b;
                else r = a / b;
                out_val->data.float_val.bits = f64_to_bits(r);
                out_val->data.float_val.bits_known = !isnan(r);
            }
            return true;
        }

        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, be->op_span);
        return false;
    }

    if (expr->kind == SYNTAX_KIND_DOT_EXPR) {
        const SyntaxDotExpr *de = (const SyntaxDotExpr *)expr;
        SemaEvalVal base;
        bool bdep = false;
        if (!eval_expr_impl(
                ctx, project_id, unit_index, ns, source, de->expression,
                true, skip_runtime_checks, subst, fn_ctx, &base, out_is_dependent ? &bdep : NULL
            )) {
            return false;
        }
        if (bdep) {
            if (out_is_dependent != NULL) *out_is_dependent = true;
            return true;
        }
        const SemanticType *bt = sema_get_type(ctx, base.type_id);
        if (bt == NULL) return false;

        /* Reference projection p.field */
        if (bt->kind == SEMANTIC_TYPE_REFERENCE) {
            uint32_t fidx = 0;
            SemanticTypeId ftid = SEMANTIC_INVALID_ID;
            uint32_t owner_proj = 0;
            if (!sema_lookup_record_field(ctx, bt->data.ref_info.pointee_type_id, de->member->value, &fidx, &ftid, NULL, &owner_proj)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, project_id, unit_index, source, de->member->header.span);
                return false;
            }
            if (!sema_field_visible_from(ctx, bt->data.ref_info.pointee_type_id, fidx, project_id)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, project_id, unit_index, source, de->member->header.span);
                return false;
            }
            if (!skip_runtime_checks &&
                (base.data.addr.kind == SEMA_ADDR_NULL ||
                 (base.data.addr.kind == SEMA_ADDR_NUMERIC && base.data.addr.target == 0u))) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CONST_EVAL_FAILURE, project_id, unit_index, source, expr->span);
                return false;
            }
            const SemanticType *pt = sema_get_type(ctx, bt->data.ref_info.pointee_type_id);
            uint64_t foff = pt->data.record.fields.data[fidx].offset;
            *out_val = base;
            out_val->type_id = sema_intern_ref(ctx, bt->data.ref_info.modifier, ftid);
            if (base.data.addr.kind == SEMA_ADDR_NUMERIC) {
                uint64_t pmask = (ctx->target.pointer_size == 4) ? UINT32_MAX : UINT64_MAX;
                out_val->data.addr.target = (base.data.addr.target + foff) & pmask;
            } else if (base.data.addr.kind == SEMA_ADDR_GLOBAL || base.data.addr.kind == SEMA_ADDR_RODATA) {
                out_val->data.addr.byte_offset += foff;
            }
            if (!allow_reloc && sema_eval_has_reloc(out_val)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
            return true;
        }

        /* Value extraction s.field / u.field */
        uint32_t fidx = 0;
        SemanticTypeId ftid = SEMANTIC_INVALID_ID;
        if (!sema_lookup_record_field(ctx, base.type_id, de->member->value, &fidx, &ftid, NULL, NULL)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, project_id, unit_index, source, de->member->header.span);
            return false;
        }
        if (!sema_field_visible_from(ctx, base.type_id, fidx, project_id)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, project_id, unit_index, source, de->member->header.span);
            return false;
        }
        if (bt->kind == SEMANTIC_TYPE_STRUCT) {
            if (base.kind == SEMA_EVAL_ZERO) {
                SemaEvalVal typed = make_typed_zero_no_padding(ctx, base.type_id);
                *out_val = typed.data.seq.items[fidx];
            } else {
                *out_val = base.data.seq.items[fidx];
            }
            if (!allow_reloc && sema_eval_has_reloc(out_val)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
            return true;
        }
        if (bt->kind == SEMANTIC_TYPE_UNION) {
            if (base.kind == SEMA_EVAL_UNION && base.data.union_val.has_reloc) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER, project_id, unit_index, source, expr->span);
                return false;
            }
            uint8_t *bytes = (uint8_t *)ae_arena_alloc(ctx->scratch, (size_t)bt->size, 1);
            uint8_t *known = (uint8_t *)ae_arena_alloc(ctx->scratch, (size_t)bt->size, 1);
            if (!serialize_eval_to_bytes(ctx, &base, bytes, known) ||
                !deserialize_bytes_to_eval(ctx, ftid, bytes, known, out_val)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CONST_INVALID_REPRESENTATION, project_id, unit_index, source, expr->span);
                return false;
            }
            return true;
        }
        sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, project_id, unit_index, source, de->member->header.span);
        return false;
    }

    if (expr->kind == SYNTAX_KIND_INDEX_EXPR) {
        const SyntaxIndexExpr *ie = (const SyntaxIndexExpr *)expr;
        SemaEvalVal base, idxv;
        bool bdep = false, idep = false;
        if (!eval_expr_impl(
                ctx, project_id, unit_index, ns, source, ie->expression,
                true, skip_runtime_checks, subst, fn_ctx, &base, out_is_dependent ? &bdep : NULL
            )) {
            return false;
        }
        if (!eval_expr_impl(
                ctx, project_id, unit_index, ns, source, ie->index,
                false, skip_runtime_checks, subst, fn_ctx, &idxv, out_is_dependent ? &idep : NULL
            )) {
            return false;
        }
        if (bdep || idep) {
            if (out_is_dependent != NULL) *out_is_dependent = true;
            return true;
        }
        if (idxv.type_id != ctx->core_types.type_usize) {
            sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, project_id, unit_index, source, ie->index->span);
            return false;
        }
        const SemanticType *bt = sema_get_type(ctx, base.type_id);
        if (bt == NULL) return false;
        if (bt->kind == SEMANTIC_TYPE_REFERENCE) {
            const SemanticType *pt = sema_get_type(ctx, bt->data.ref_info.pointee_type_id);
            if (pt == NULL || pt->kind != SEMANTIC_TYPE_ARRAY) {
                sema_emit_error(ctx, SEMANTIC_ERROR_NOT_INDEXABLE, project_id, unit_index, source, ie->op_span);
                return false;
            }
            if (!skip_runtime_checks &&
                (base.data.addr.kind == SEMA_ADDR_NULL ||
                 (base.data.addr.kind == SEMA_ADDR_NUMERIC && base.data.addr.target == 0u))) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CONST_EVAL_FAILURE, project_id, unit_index, source, ie->op_span);
                return false;
            }
            if (!skip_runtime_checks && idxv.data.int_bits >= pt->data.array_info.length) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CONST_EVAL_FAILURE, project_id, unit_index, source, ie->op_span);
                return false;
            }
            const SemanticType *et = sema_get_type(ctx, pt->data.array_info.element_type_id);
            uint64_t off = idxv.data.int_bits * et->size;
            *out_val = base;
            out_val->type_id = sema_intern_ref(ctx, bt->data.ref_info.modifier, pt->data.array_info.element_type_id);
            if (base.data.addr.kind == SEMA_ADDR_NUMERIC) {
                uint64_t pmask = (ctx->target.pointer_size == 4) ? UINT32_MAX : UINT64_MAX;
                out_val->data.addr.target = (base.data.addr.target + off) & pmask;
            } else if (base.data.addr.kind == SEMA_ADDR_GLOBAL || base.data.addr.kind == SEMA_ADDR_RODATA) {
                out_val->data.addr.byte_offset += off;
            }
            if (!allow_reloc && sema_eval_has_reloc(out_val)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
            return true;
        }
        if (bt->kind == SEMANTIC_TYPE_ARRAY) {
            if (!skip_runtime_checks && idxv.data.int_bits >= bt->data.array_info.length) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CONST_EVAL_FAILURE, project_id, unit_index, source, ie->op_span);
                return false;
            }
            size_t idx = skip_runtime_checks ? 0u : (size_t)idxv.data.int_bits;
            if (base.kind == SEMA_EVAL_ZERO) {
                *out_val = make_typed_zero_no_padding(ctx, bt->data.array_info.element_type_id);
            } else {
                *out_val = base.data.seq.items[idx];
            }
            if (!allow_reloc && sema_eval_has_reloc(out_val)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
            return true;
        }
        sema_emit_error(ctx, SEMANTIC_ERROR_NOT_INDEXABLE, project_id, unit_index, source, ie->op_span);
        return false;
    }

    if (expr->kind == SYNTAX_KIND_IS_EXPR || expr->kind == SYNTAX_KIND_AS_EXPR) {
        bool is_is = (expr->kind == SYNTAX_KIND_IS_EXPR);
        const SyntaxNode *lhs_node = is_is ? ((const SyntaxIsExpr *)expr)->expression : ((const SyntaxAsExpr *)expr)->expression;
        const SyntaxNamed *target = is_is ? ((const SyntaxIsExpr *)expr)->target : ((const SyntaxAsExpr *)expr)->target;
        Span op_span = is_is ? ((const SyntaxIsExpr *)expr)->op_span : ((const SyntaxAsExpr *)expr)->op_span;

        SemaEvalVal lv;
        bool ldep = false;
        if (!eval_expr_impl(
                ctx, project_id, unit_index, ns, source, lhs_node,
                true, skip_runtime_checks, subst, fn_ctx, &lv, out_is_dependent ? &ldep : NULL
            )) {
            return false;
        }
        if (ldep) {
            if (out_is_dependent != NULL) *out_is_dependent = true;
            if (is_is) out_val->type_id = ctx->core_types.type_bool;
            return true;
        }
        const SemanticType *vt = sema_get_type(ctx, lv.type_id);
        if (vt == NULL || vt->kind != SEMANTIC_TYPE_VARIANT || target->segments.count < 2) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_IS_OR_AS, project_id, unit_index, source, op_span);
            return false;
        }
        /* Resolve prefix type of target */
        SyntaxNamed prefix_named = *target;
        prefix_named.segments.count = target->segments.count - 1;
        SemanticTypeId target_vtid = sema_resolve_type(
            ctx, project_id, unit_index, ns, source, &prefix_named.header, false, subst, fn_ctx
        );
        if (target_vtid != lv.type_id) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_IS_OR_AS, project_id, unit_index, source, target->header.span);
            return false;
        }
        const SyntaxNameSegment *last = (const SyntaxNameSegment *)target->segments.data[target->segments.count - 1];
        if (last->generic_arguments.count > 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_IS_OR_AS, project_id, unit_index, source, last->header.span);
            return false;
        }
        uint32_t cidx = 0;
        SemanticTypeId ptid = SEMANTIC_INVALID_ID;
        if (!sema_lookup_variant_case(ctx, lv.type_id, last->identifier->value, &cidx, &ptid, NULL)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, project_id, unit_index, source, last->header.span);
            return false;
        }
        uint32_t active = (lv.kind == SEMA_EVAL_ZERO) ? 0u : lv.data.variant.case_index;
        if (is_is) {
            out_val->kind = SEMA_EVAL_BOOL;
            out_val->type_id = ctx->core_types.type_bool;
            out_val->data.bool_val = (active == cidx);
            return true;
        }
        if (!sema_tid_is_valid(ptid)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_IS_OR_AS, project_id, unit_index, source, op_span);
            return false;
        }
        if (!skip_runtime_checks && active != cidx) {
            sema_emit_error(ctx, SEMANTIC_ERROR_CONST_EVAL_FAILURE, project_id, unit_index, source, op_span);
            return false;
        }
        if (lv.kind == SEMA_EVAL_ZERO || skip_runtime_checks) {
            *out_val = make_typed_zero_no_padding(ctx, ptid);
        } else {
            *out_val = *lv.data.variant.payload;
        }
        if (!allow_reloc && sema_eval_has_reloc(out_val)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
            return false;
        }
        return true;
    }

    if (expr->kind == SYNTAX_KIND_COMPOSITE_LITERAL_EXPR) {
        const SyntaxCompositeLiteralExpr *cl = (const SyntaxCompositeLiteralExpr *)expr;
        if (cl->elements.count == 0) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, project_id, unit_index, source, expr->span);
            return false;
        }
        /* Check if Variant::Case{ payload } */
        if (cl->type->kind == SYNTAX_KIND_NAMED) {
            const SyntaxNamed *tn = (const SyntaxNamed *)cl->type;
            if (tn->segments.count >= 2) {
                SyntaxNamed pref = *tn;
                pref.segments.count = tn->segments.count - 1;
                /* Try resolving prefix as Variant type */
                size_t saved_errs = ctx->error_count;
                size_t saved_diags = ctx->diagnostics.count;
                SemanticTypeId vtid = sema_resolve_type(
                    ctx, project_id, unit_index, ns, source, &pref.header, false, subst, fn_ctx
                );
                const SemanticType *vt = sema_get_type(ctx, vtid);
                if (vt != NULL && vt->kind == SEMANTIC_TYPE_VARIANT) {
                    const SyntaxNameSegment *cseg = (const SyntaxNameSegment *)tn->segments.data[tn->segments.count - 1];
                    uint32_t cidx = 0;
                    SemanticTypeId ptid = SEMANTIC_INVALID_ID;
                    if (cl->elements.data[0]->kind == SYNTAX_KIND_NAMED_ELEMENT ||
                        cseg->generic_arguments.count > 0 ||
                        !sema_lookup_variant_case(ctx, vtid, cseg->identifier->value, &cidx, &ptid, NULL) ||
                        !sema_tid_is_valid(ptid) || cl->elements.count != 1) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, project_id, unit_index, source, expr->span);
                        return false;
                    }
                    SemaEvalVal pv;
                    bool pdep = false;
                    if (!eval_expr_impl(
                            ctx, project_id, unit_index, ns, source, cl->elements.data[0],
                            allow_reloc, skip_runtime_checks, subst, fn_ctx, &pv, out_is_dependent ? &pdep : NULL
                        )) {
                        return false;
                    }
                    if (pdep) {
                        if (out_is_dependent != NULL) *out_is_dependent = true;
                        out_val->type_id = vtid;
                        return true;
                    }
                    if (!sema_type_assignable(ctx, pv.type_id, ptid, false)) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, project_id, unit_index, source, cl->elements.data[0]->span);
                        return false;
                    }
                    pv = sema_eval_copy_value(ctx, pv);
                    pv.type_id = ptid;
                    SemaEvalVal *pbox = (SemaEvalVal *)ae_arena_alloc(ctx->scratch, sizeof(SemaEvalVal), _Alignof(SemaEvalVal));
                    *pbox = pv;
                    out_val->kind = SEMA_EVAL_VARIANT;
                    out_val->type_id = vtid;
                    out_val->data.variant.case_index = cidx;
                    out_val->data.variant.payload = pbox;
                    return true;
                }
                ctx->error_count = saved_errs;
                ctx->diagnostics.count = saved_diags;
            }
        }

        SemanticTypeId tid = sema_resolve_type(
            ctx, project_id, unit_index, ns, source, cl->type, false, subst, fn_ctx
        );
        if (!sema_tid_is_valid(tid)) return false;
        if (sema_tid_is_symbolic(tid)) {
            if (out_is_dependent != NULL) *out_is_dependent = true;
            out_val->type_id = tid;
            return true;
        }
        const SemanticType *t = sema_get_type(ctx, tid);
        if (t->kind == SEMANTIC_TYPE_STRUCT) {
            size_t fc = t->data.record.fields.count;
            if (cl->elements.count != fc) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, project_id, unit_index, source, expr->span);
                return false;
            }
            for (size_t i = 0; i < fc; ++i) {
                if (!sema_field_visible_from(ctx, tid, i, project_id)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, project_id, unit_index, source, expr->span);
                    return false;
                }
            }
            bool *seen = (bool *)ae_arena_calloc(ctx->scratch, fc, sizeof(bool));
            SemaEvalVal *fvals = (SemaEvalVal *)ae_arena_calloc(ctx->scratch, fc, sizeof(SemaEvalVal));
            bool any_dep = false;
            for (size_t i = 0; i < cl->elements.count; ++i) {
                if (cl->elements.data[i]->kind != SYNTAX_KIND_NAMED_ELEMENT) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, project_id, unit_index, source, cl->elements.data[i]->span);
                    return false;
                }
                const SyntaxNamedElement *ne = (const SyntaxNamedElement *)cl->elements.data[i];
                uint32_t fidx = 0;
                SemanticTypeId ftid = SEMANTIC_INVALID_ID;
                if (!sema_lookup_record_field(ctx, tid, ne->name->value, &fidx, &ftid, NULL, NULL) || seen[fidx]) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, project_id, unit_index, source, ne->header.span);
                    return false;
                }
                seen[fidx] = true;
                bool fdep = false;
                if (!eval_expr_impl(
                        ctx, project_id, unit_index, ns, source, ne->value,
                        allow_reloc, skip_runtime_checks, subst, fn_ctx, &fvals[fidx], out_is_dependent ? &fdep : NULL
                    )) {
                    return false;
                }
                if (fdep) {
                    any_dep = true;
                } else {
                    if (!sema_type_assignable(ctx, fvals[fidx].type_id, ftid, false)) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, project_id, unit_index, source, ne->value->span);
                        return false;
                    }
                    fvals[fidx] = sema_eval_copy_value(ctx, fvals[fidx]);
                    fvals[fidx].type_id = ftid;
                }
            }
            if (any_dep) {
                if (out_is_dependent != NULL) *out_is_dependent = true;
                out_val->type_id = tid;
                return true;
            }
            out_val->kind = SEMA_EVAL_STRUCT;
            out_val->type_id = tid;
            out_val->data.seq.items = fvals;
            out_val->data.seq.count = fc;
            return true;
        }

        if (t->kind == SEMANTIC_TYPE_UNION) {
            if (cl->elements.count != 1 || cl->elements.data[0]->kind != SYNTAX_KIND_NAMED_ELEMENT) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, project_id, unit_index, source, expr->span);
                return false;
            }
            const SyntaxNamedElement *ne = (const SyntaxNamedElement *)cl->elements.data[0];
            uint32_t fidx = 0;
            SemanticTypeId ftid = SEMANTIC_INVALID_ID;
            if (!sema_lookup_record_field(ctx, tid, ne->name->value, &fidx, &ftid, NULL, NULL)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, project_id, unit_index, source, ne->name->header.span);
                return false;
            }
            if (!sema_field_visible_from(ctx, tid, fidx, project_id)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, project_id, unit_index, source, ne->name->header.span);
                return false;
            }
            SemaEvalVal fv;
            bool fdep = false;
            if (!eval_expr_impl(
                    ctx, project_id, unit_index, ns, source, ne->value,
                    allow_reloc, skip_runtime_checks, subst, fn_ctx, &fv, out_is_dependent ? &fdep : NULL
                )) {
                return false;
            }
            if (fdep) {
                if (out_is_dependent != NULL) *out_is_dependent = true;
                out_val->type_id = tid;
                return true;
            }
            if (!sema_type_assignable(ctx, fv.type_id, ftid, false)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, project_id, unit_index, source, ne->value->span);
                return false;
            }
            fv.type_id = ftid;
            out_val->kind = SEMA_EVAL_UNION;
            out_val->type_id = tid;
            out_val->data.union_val.size = (size_t)t->size;
            if (sema_eval_has_reloc(&fv)) {
                out_val->data.union_val.has_reloc = true;
                out_val->data.union_val.reloc_field_index = fidx;
                SemaEvalVal *fbox = (SemaEvalVal *)ae_arena_alloc(ctx->scratch, sizeof(SemaEvalVal), _Alignof(SemaEvalVal));
                *fbox = fv;
                out_val->data.union_val.reloc_field_val = fbox;
            } else {
                /* Direct @zeroed(T) in Union{ field = @zeroed(T) } keeps all-zero known bytes for that field per B4! */
                out_val->data.union_val.bytes = (uint8_t *)ae_arena_calloc(ctx->scratch, (size_t)t->size, 1);
                out_val->data.union_val.known_mask = (uint8_t *)ae_arena_calloc(ctx->scratch, (size_t)t->size, 1);
                (void)serialize_eval_to_bytes(ctx, &fv, out_val->data.union_val.bytes, out_val->data.union_val.known_mask);
            }
            return true;
        }

        if (t->kind == SEMANTIC_TYPE_ARRAY) {
            size_t len = (size_t)t->data.array_info.length;
            if (cl->elements.count != len) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, project_id, unit_index, source, expr->span);
                return false;
            }
            SemanticTypeId etid = t->data.array_info.element_type_id;
            SemaEvalVal *evals = (SemaEvalVal *)ae_arena_calloc(ctx->scratch, len, sizeof(SemaEvalVal));
            bool any_dep = false;
            for (size_t i = 0; i < len; ++i) {
                if (cl->elements.data[i]->kind == SYNTAX_KIND_NAMED_ELEMENT) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, project_id, unit_index, source, cl->elements.data[i]->span);
                    return false;
                }
                bool edep = false;
                if (!eval_expr_impl(
                        ctx, project_id, unit_index, ns, source, cl->elements.data[i],
                        allow_reloc, skip_runtime_checks, subst, fn_ctx, &evals[i], out_is_dependent ? &edep : NULL
                    )) {
                    return false;
                }
                if (edep) {
                    any_dep = true;
                } else {
                    if (!sema_type_assignable(ctx, evals[i].type_id, etid, false)) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, project_id, unit_index, source, cl->elements.data[i]->span);
                        return false;
                    }
                    evals[i] = sema_eval_copy_value(ctx, evals[i]);
                    evals[i].type_id = etid;
                }
            }
            if (any_dep) {
                if (out_is_dependent != NULL) *out_is_dependent = true;
                out_val->type_id = tid;
                return true;
            }
            out_val->kind = SEMA_EVAL_ARRAY;
            out_val->type_id = tid;
            out_val->data.seq.items = evals;
            out_val->data.seq.count = len;
            return true;
        }

        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, project_id, unit_index, source, expr->span);
        return false;
    }

    if (expr->kind == SYNTAX_KIND_BUILTIN_EXPR) {
        const SyntaxBuiltinExpr *be = (const SyntaxBuiltinExpr *)expr;
        StringView bname = be->name->value;

        /* Storage primitives are forbidden as general expressions (304); @offset is not const (300) */
        if (sv_eq_lit(bname, "var") || sv_eq_lit(bname, "var_uninit") ||
            sv_eq_lit(bname, "static") || sv_eq_lit(bname, "const") ||
            sv_eq_lit(bname, "thread_local")) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, project_id, unit_index, source, expr->span);
            return false;
        }
        if (sv_eq_lit(bname, "offset")) {
            sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
            return false;
        }

        if (sv_eq_lit(bname, "zeroed")) {
            if (be->arguments.count != 1) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            SemanticTypeId tid = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[0], false, subst, fn_ctx);
            if (!sema_tid_is_valid(tid)) return false;
            if (sema_tid_is_symbolic(tid)) {
                if (out_is_dependent != NULL) *out_is_dependent = true;
                out_val->type_id = tid;
                return true;
            }
            out_val->kind = SEMA_EVAL_ZERO;
            out_val->type_id = tid;
            out_val->is_direct_zeroed = true;
            return true;
        }

        if (sv_eq_lit(bname, "null")) {
            if (be->arguments.count != 1) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            SemanticTypeId tid = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[0], false, subst, fn_ctx);
            if (!sema_tid_is_valid(tid)) return false;
            if (sema_tid_is_symbolic(tid)) {
                const SemaSymType *st = sema_get_sym_type(ctx, tid);
                if (st == NULL || (st->kind != SEMA_SYMTYPE_REFERENCE && st->kind != SEMA_SYMTYPE_FUNCTION)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                    return false;
                }
                if (out_is_dependent != NULL) *out_is_dependent = true;
                out_val->type_id = tid;
                return true;
            }
            const SemanticType *t = sema_get_type(ctx, tid);
            if (t == NULL || (t->kind != SEMANTIC_TYPE_REFERENCE && t->kind != SEMANTIC_TYPE_FUNCTION)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            out_val->kind = SEMA_EVAL_ADDR;
            out_val->type_id = tid;
            out_val->data.addr.kind = SEMA_ADDR_NULL;
            return true;
        }

        if (sv_eq_lit(bname, "sizeof") || sv_eq_lit(bname, "alignof")) {
            if (be->arguments.count != 1) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            SemanticTypeId tid = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[0], false, subst, fn_ctx);
            if (!sema_tid_is_valid(tid)) return false;
            if (sema_tid_is_symbolic(tid)) {
                if (out_is_dependent != NULL) *out_is_dependent = true;
                out_val->type_id = ctx->core_types.type_usize;
                return true;
            }
            uint32_t gidx = UINT32_MAX;
            SemaSymbol *osym = sema_type_origin_sym(ctx, tid, &gidx);
            if (osym != NULL) {
                bool lok = (gidx == UINT32_MAX)
                               ? sema_compute_non_generic_type_layout(ctx, osym)
                               : sema_compute_generic_inst_layout(ctx, gidx, project_id, unit_index, source, expr->span);
                if (!lok) return false;
            }
            const SemanticType *t = sema_get_type(ctx, tid);
            out_val->kind = SEMA_EVAL_INT;
            out_val->type_id = ctx->core_types.type_usize;
            out_val->data.int_bits = sv_eq_lit(bname, "sizeof") ? t->size : t->align;
            return true;
        }

        if (sv_eq_lit(bname, "offsetof")) {
            if (be->arguments.count != 2 || be->arguments.data[1]->kind != SYNTAX_KIND_NAMED) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            const SyntaxNamed *fnamed = (const SyntaxNamed *)be->arguments.data[1];
            if (fnamed->segments.count != 1 || ((const SyntaxNameSegment *)fnamed->segments.data[0])->generic_arguments.count != 0) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[1]->span);
                return false;
            }
            StringView fname = ((const SyntaxNameSegment *)fnamed->segments.data[0])->identifier->value;
            SemanticTypeId tid = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[0], false, subst, fn_ctx);
            if (!sema_tid_is_valid(tid)) return false;
            if (!sema_tid_is_symbolic(tid)) {
                uint32_t gidx = UINT32_MAX;
                SemaSymbol *osym = sema_type_origin_sym(ctx, tid, &gidx);
                if (osym != NULL) {
                    bool lok = (gidx == UINT32_MAX)
                                   ? sema_compute_non_generic_type_layout(ctx, osym)
                                   : sema_compute_generic_inst_layout(ctx, gidx, project_id, unit_index, source, expr->span);
                    if (!lok) return false;
                }
            }
            uint32_t fidx = 0;
            if (!sema_lookup_record_field(ctx, tid, fname, &fidx, NULL, NULL, NULL)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, project_id, unit_index, source, be->arguments.data[1]->span);
                return false;
            }
            if (!sema_field_visible_from(ctx, tid, fidx, project_id)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, project_id, unit_index, source, be->arguments.data[1]->span);
                return false;
            }
            if (sema_tid_is_symbolic(tid)) {
                if (out_is_dependent != NULL) *out_is_dependent = true;
                out_val->type_id = ctx->core_types.type_usize;
                return true;
            }
            const SemanticType *t = sema_get_type(ctx, tid);
            out_val->kind = SEMA_EVAL_INT;
            out_val->type_id = ctx->core_types.type_usize;
            out_val->data.int_bits = t->data.record.fields.data[fidx].offset;
            return true;
        }

        if (sv_eq_lit(bname, "is_type")) {
            if (be->arguments.count < 2) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            SemanticTypeId t0 = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[0], false, subst, fn_ctx);
            if (!sema_tid_is_valid(t0)) return false;
            bool any_sym = sema_tid_is_symbolic(t0);
            bool matched = false;
            for (size_t i = 1; i < be->arguments.count; ++i) {
                SemanticTypeId ti = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[i], false, subst, fn_ctx);
                if (!sema_tid_is_valid(ti)) return false;
                if (sema_tid_is_symbolic(ti)) any_sym = true;
                else if (!any_sym && t0 == ti) matched = true;
            }
            if (any_sym) {
                if (out_is_dependent != NULL) *out_is_dependent = true;
                out_val->type_id = ctx->core_types.type_bool;
                return true;
            }
            out_val->kind = SEMA_EVAL_BOOL;
            out_val->type_id = ctx->core_types.type_bool;
            out_val->data.bool_val = matched;
            return true;
        }

        if (sv_eq_lit(bname, "is_scalar")) {
            if (be->arguments.count != 1) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            SemanticTypeId tid = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[0], false, subst, fn_ctx);
            if (!sema_tid_is_valid(tid)) return false;
            if (sema_tid_is_symbolic(tid)) {
                if (out_is_dependent != NULL) *out_is_dependent = true;
                out_val->type_id = ctx->core_types.type_bool;
                return true;
            }
            out_val->kind = SEMA_EVAL_BOOL;
            out_val->type_id = ctx->core_types.type_bool;
            out_val->data.bool_val = sema_type_is_scalar(ctx, tid);
            return true;
        }

        if (sv_eq_lit(bname, "is_ref")) {
            if (be->arguments.count != 1) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            SemanticTypeId tid = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[0], false, subst, fn_ctx);
            if (!sema_tid_is_valid(tid)) return false;
            if (sema_tid_is_symbolic(tid)) {
                if (out_is_dependent != NULL) *out_is_dependent = true;
                out_val->type_id = ctx->core_types.type_bool;
                return true;
            }
            out_val->kind = SEMA_EVAL_BOOL;
            out_val->type_id = ctx->core_types.type_bool;
            out_val->data.bool_val = sema_type_is_ref(ctx, tid);
            return true;
        }

        if (sv_eq_lit(bname, "target_os") || sv_eq_lit(bname, "target_arch") ||
            sv_eq_lit(bname, "target_abi") || sv_eq_lit(bname, "build_mode") ||
            sv_eq_lit(bname, "target_feature")) {
            if (be->arguments.count != 1 || be->arguments.data[0]->kind != SYNTAX_KIND_STRING_LITERAL_EXPR) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            StringView s = {NULL, 0};
            if (!sema_decode_string_literal(ctx->scratch, ((const SyntaxStringLiteralExpr *)be->arguments.data[0])->raw_value, &s)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            bool res = false;
            if (sv_eq_lit(bname, "target_os")) {
                if (sv_eq_lit(s, "linux")) res = (ctx->options->target.os == SEMANTIC_OS_LINUX);
                else if (sv_eq_lit(s, "windows")) res = (ctx->options->target.os == SEMANTIC_OS_WINDOWS);
                else if (sv_eq_lit(s, "macos")) res = (ctx->options->target.os == SEMANTIC_OS_MACOS);
                else {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[0]->span);
                    return false;
                }
            } else if (sv_eq_lit(bname, "target_arch")) {
                if (sv_eq_lit(s, "x86")) res = (ctx->options->target.arch == SEMANTIC_ARCH_X86);
                else if (sv_eq_lit(s, "x86_64")) res = (ctx->options->target.arch == SEMANTIC_ARCH_X86_64);
                else if (sv_eq_lit(s, "aarch64")) res = (ctx->options->target.arch == SEMANTIC_ARCH_AARCH64);
                else {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[0]->span);
                    return false;
                }
            } else if (sv_eq_lit(bname, "target_abi")) {
                if (sv_eq_lit(s, "gnu")) res = (ctx->options->target.abi == SEMANTIC_ABI_GNU);
                else if (sv_eq_lit(s, "musl")) res = (ctx->options->target.abi == SEMANTIC_ABI_MUSL);
                else if (sv_eq_lit(s, "msvc")) res = (ctx->options->target.abi == SEMANTIC_ABI_MSVC);
                else if (sv_eq_lit(s, "darwin")) res = (ctx->options->target.abi == SEMANTIC_ABI_DARWIN);
                else {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[0]->span);
                    return false;
                }
            } else if (sv_eq_lit(bname, "build_mode")) {
                if (sv_eq_lit(s, "debug")) res = (ctx->options->mode == SEMANTIC_BUILD_MODE_DEBUG);
                else if (sv_eq_lit(s, "release")) res = (ctx->options->mode == SEMANTIC_BUILD_MODE_RELEASE);
                else {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[0]->span);
                    return false;
                }
            } else {
                uint64_t fbit = 0ull;
                if (!ae_semantic_target_feature_bit(s, &fbit)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[0]->span);
                    return false;
                }
                res = (ctx->target_feature_mask & fbit) != 0ull;
            }
            out_val->kind = SEMA_EVAL_BOOL;
            out_val->type_id = ctx->core_types.type_bool;
            out_val->data.bool_val = res;
            return true;
        }

        if (sv_eq_lit(bname, "line") || sv_eq_lit(bname, "column")) {
            if (be->arguments.count != 0) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            SourceLocation loc = {1, 1};
            (void)ae_source_get_location(source, expr->span.begin, &loc);
            out_val->kind = SEMA_EVAL_INT;
            out_val->type_id = ctx->core_types.type_usize;
            out_val->data.int_bits = sv_eq_lit(bname, "line") ? (uint64_t)loc.line : (uint64_t)loc.column;
            return true;
        }

        if (sv_eq_lit(bname, "function") || sv_eq_lit(bname, "location")) {
            if (fn_ctx == NULL) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            if (sv_eq_lit(bname, "function")) {
                if (be->arguments.count != 0) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                    return false;
                }
                *out_val = make_string_or_slice_const(ctx, ctx->core_types.type_string, fn_ctx->qualified_name);
                return true;
            }
            if (be->arguments.count > 1) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            StringView prefix = {NULL, 0};
            bool has_prefix = false;
            if (be->arguments.count == 1) {
                if (be->arguments.data[0]->kind != SYNTAX_KIND_STRING_LITERAL_EXPR) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[0]->span);
                    return false;
                }
                if (!sema_decode_string_literal(ctx->scratch, ((const SyntaxStringLiteralExpr *)be->arguments.data[0])->raw_value, &prefix)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[0]->span);
                    return false;
                }
                has_prefix = true;
            }
            StringView formatted = sema_format_location_string(
                ctx->scratch, source, expr->span, fn_ctx->qualified_name, prefix, has_prefix
            );
            *out_val = make_string_or_slice_const(ctx, ctx->core_types.type_string, formatted);
            return true;
        }

        if (sv_eq_lit(bname, "embed")) {
            if (be->arguments.count != 1 || be->arguments.data[0]->kind != SYNTAX_KIND_STRING_LITERAL_EXPR) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            StringView key = {NULL, 0};
            if (!sema_decode_string_literal(ctx->scratch, ((const SyntaxStringLiteralExpr *)be->arguments.data[0])->raw_value, &key)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            const SemanticEmbedInputSlice embeds = ctx->projects[project_id].input->embeds;
            for (size_t i = 0; i < embeds.count; ++i) {
                if (ae_string_view_equal(embeds.data[i].key, key)) {
                    *out_val = make_string_or_slice_const(ctx, ctx->core_types.type_u8_view, embeds.data[i].bytes);
                    return true;
                }
            }
            sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_EMBED_KEY, project_id, unit_index, source, be->arguments.data[0]->span);
            return false;
        }

        if (sv_eq_lit(bname, "itoi") || sv_eq_lit(bname, "itof") || sv_eq_lit(bname, "ftoi") ||
            sv_eq_lit(bname, "ftof") || sv_eq_lit(bname, "itoe") || sv_eq_lit(bname, "bitcast")) {
            if (be->arguments.count != 2) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            SemanticTypeId dst_tid = sema_resolve_type(ctx, project_id, unit_index, ns, source, be->arguments.data[0], false, subst, fn_ctx);
            if (!sema_tid_is_valid(dst_tid)) return false;
            SemaEvalVal src;
            bool sdep = false;
            if (!eval_expr_impl(
                    ctx, project_id, unit_index, ns, source, be->arguments.data[1],
                    false, skip_runtime_checks, subst, fn_ctx, &src, out_is_dependent ? &sdep : NULL
                )) {
                return false;
            }
            if (sema_tid_is_symbolic(dst_tid) || sdep) {
                if (out_is_dependent != NULL) *out_is_dependent = true;
                out_val->type_id = dst_tid;
                return true;
            }
            if (sv_eq_lit(bname, "itoi")) {
                if (!sema_type_is_integer(ctx, dst_tid) || !sema_type_is_integer(ctx, src.type_id)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                    return false;
                }
                uint64_t sw = sema_type_int_bit_width(ctx, src.type_id);
                uint64_t dm = sema_type_int_mask(ctx, dst_tid);
                uint64_t val = sema_type_is_signed_int(ctx, src.type_id)
                                   ? sign_extend_u64(src.data.int_bits, sw)
                                   : (src.data.int_bits & sema_type_int_mask(ctx, src.type_id));
                out_val->kind = SEMA_EVAL_INT;
                out_val->type_id = dst_tid;
                out_val->data.int_bits = val & dm;
                return true;
            }
            if (sv_eq_lit(bname, "itof")) {
                if (!sema_type_is_float(ctx, dst_tid) || !sema_type_is_integer(ctx, src.type_id)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                    return false;
                }
                uint64_t sw = sema_type_int_bit_width(ctx, src.type_id);
                bool sig = sema_type_is_signed_int(ctx, src.type_id);
                const SemanticType *dt = sema_get_type(ctx, dst_tid);
                out_val->kind = SEMA_EVAL_FLOAT;
                out_val->type_id = dst_tid;
                out_val->data.float_val.bits_known = true;
                if (dt->kind == SEMANTIC_TYPE_F32) {
                    float f = sig ? (float)to_signed_i64(src.data.int_bits, sw)
                                  : (float)(src.data.int_bits & sema_type_int_mask(ctx, src.type_id));
                    out_val->data.float_val.bits = f32_to_bits(f);
                } else {
                    double d = sig ? (double)to_signed_i64(src.data.int_bits, sw)
                                   : (double)(src.data.int_bits & sema_type_int_mask(ctx, src.type_id));
                    out_val->data.float_val.bits = f64_to_bits(d);
                }
                return true;
            }
            if (sv_eq_lit(bname, "ftoi")) {
                if (!sema_type_is_integer(ctx, dst_tid) || !sema_type_is_float(ctx, src.type_id)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                    return false;
                }
                const SemanticType *st = sema_get_type(ctx, src.type_id);
                double d = (st->kind == SEMANTIC_TYPE_F32)
                               ? (double)bits_to_f32(src.data.float_val.bits)
                               : bits_to_f64(src.data.float_val.bits);
                uint64_t dw = sema_type_int_bit_width(ctx, dst_tid);
                uint64_t dm = sema_type_int_mask(ctx, dst_tid);
                bool dsig = sema_type_is_signed_int(ctx, dst_tid);
                uint64_t res = 0;
                if (isnan(d)) {
                    res = 0;
                } else if (dsig) {
                    double lo = -(double)(UINT64_C(1) << (dw - 1u));
                    double hi = (dw == 64u) ? 9223372036854775808.0 : (double)(UINT64_C(1) << (dw - 1u));
                    if (d <= lo) res = (UINT64_C(1) << (dw - 1u)) & dm;
                    else if (d >= hi) res = ((UINT64_C(1) << (dw - 1u)) - 1u) & dm;
                    else res = ((uint64_t)(int64_t)trunc(d)) & dm;
                } else {
                    double hi = (dw == 64u) ? 18446744073709551616.0 : (double)(UINT64_C(1) << dw);
                    if (d <= 0.0) res = 0;
                    else if (d >= hi) res = dm;
                    else res = ((uint64_t)trunc(d)) & dm;
                }
                out_val->kind = SEMA_EVAL_INT;
                out_val->type_id = dst_tid;
                out_val->data.int_bits = res;
                return true;
            }
            if (sv_eq_lit(bname, "ftof")) {
                if (!sema_type_is_float(ctx, dst_tid) || !sema_type_is_float(ctx, src.type_id)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                    return false;
                }
                if (dst_tid == src.type_id) {
                    *out_val = src;
                    return true;
                }
                const SemanticType *dt = sema_get_type(ctx, dst_tid);
                out_val->kind = SEMA_EVAL_FLOAT;
                out_val->type_id = dst_tid;
                if (dt->kind == SEMANTIC_TYPE_F32) {
                    float f = (float)bits_to_f64(src.data.float_val.bits);
                    out_val->data.float_val.bits = f32_to_bits(f);
                    out_val->data.float_val.bits_known = !isnan(f);
                } else {
                    double d = (double)bits_to_f32(src.data.float_val.bits);
                    out_val->data.float_val.bits = f64_to_bits(d);
                    out_val->data.float_val.bits_known = !isnan(d);
                }
                return true;
            }
            if (sv_eq_lit(bname, "itoe")) {
                const SemanticType *dt = sema_get_type(ctx, dst_tid);
                if (dt == NULL || dt->kind != SEMANTIC_TYPE_ENUM || src.type_id != dt->data.enum_info.underlying_type_id) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                    return false;
                }
                out_val->kind = SEMA_EVAL_INT;
                out_val->type_id = dst_tid;
                out_val->data.int_bits = src.data.int_bits;
                return true;
            }
            /* @bitcast */
            const SemanticType *dt = sema_get_type(ctx, dst_tid);
            const SemanticType *st = sema_get_type(ctx, src.type_id);
            if (dt == NULL || st == NULL || !dt->is_complete || !st->is_complete) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, project_id, unit_index, source, expr->span);
                return false;
            }
            if (dt->size != st->size) {
                sema_emit_error(ctx, SEMANTIC_ERROR_BITCAST_SIZE_MISMATCH, project_id, unit_index, source, expr->span);
                return false;
            }
            if (sema_eval_has_reloc(&src)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER, project_id, unit_index, source, expr->span);
                return false;
            }
            uint8_t *bytes = (uint8_t *)ae_arena_alloc(ctx->scratch, (size_t)st->size, 1);
            uint8_t *known = (uint8_t *)ae_arena_alloc(ctx->scratch, (size_t)st->size, 1);
            if (!serialize_eval_to_bytes(ctx, &src, bytes, known) ||
                !deserialize_bytes_to_eval(ctx, dst_tid, bytes, known, out_val)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CONST_INVALID_REPRESENTATION, project_id, unit_index, source, expr->span);
                return false;
            }
            return true;
        }

        if (sv_eq_lit(bname, "etoi")) {
            if (be->arguments.count != 1) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            SemaEvalVal src;
            bool sdep = false;
            if (!eval_expr_impl(
                    ctx, project_id, unit_index, ns, source, be->arguments.data[0],
                    false, skip_runtime_checks, subst, fn_ctx, &src, out_is_dependent ? &sdep : NULL
                )) {
                return false;
            }
            if (sdep) {
                if (out_is_dependent != NULL) *out_is_dependent = true;
                return true;
            }
            const SemanticType *st = sema_get_type(ctx, src.type_id);
            if (st == NULL || st->kind != SEMANTIC_TYPE_ENUM) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                return false;
            }
            out_val->kind = SEMA_EVAL_INT;
            out_val->type_id = st->data.enum_info.underlying_type_id;
            out_val->data.int_bits = src.data.int_bits;
            return true;
        }

        sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_BUILTIN, project_id, unit_index, source, expr->span);
        return false;
    }

    if (expr->kind == SYNTAX_KIND_NAMED) {
        const SyntaxNamed *named = (const SyntaxNamed *)expr;
        const SyntaxNameSegment *first = (const SyntaxNameSegment *)named->segments.data[0];

        /* Check direct subst when fn_ctx == NULL */
        if (fn_ctx == NULL && subst != NULL && named->segments.count == 1 && first->generic_arguments.count == 0) {
            for (size_t i = 0; i < subst->count; ++i) {
                if (ae_string_view_equal(subst->param_names[i], first->identifier->value)) {
                    if (!subst->args[i].is_const) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, project_id, unit_index, source, expr->span);
                        return false;
                    }
                    if (subst->args[i].is_dependent) {
                        if (out_is_dependent != NULL) *out_is_dependent = true;
                        out_val->type_id = ctx->core_types.type_usize;
                        return true;
                    }
                    out_val->kind = SEMA_EVAL_INT;
                    out_val->type_id = ctx->core_types.type_usize;
                    out_val->data.int_bits = subst->args[i].const_usize;
                    return true;
                }
            }
        }

        SemaSymbol *sym = NULL;
        SemaNamespace *cur_ns = NULL;
        SemanticTypeId param_tid = SEMANTIC_INVALID_ID;
        bool is_const_param = false;
        uint64_t cp_val = 0;
        const SyntaxNode *cp_expr = NULL;
        SemaLocalEntry *local = NULL;

        if (!sema_resolve_named_head(
                ctx, project_id, ns, fn_ctx, first->identifier->value,
                &sym, &cur_ns, &param_tid, &is_const_param, &cp_val, &cp_expr, &local
            )) {
            sema_emit_error(ctx, SEMANTIC_ERROR_UNRESOLVED_NAME, project_id, unit_index, source, first->identifier->header.span);
            return false;
        }

        /* Local let in compile-time eval (B2 方案 2!) */
        if (local != NULL) {
            if (named->segments.count > 1 || first->generic_arguments.count > 0) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
            if (local->is_parameter || local->is_stack_storage || local->init_ast == NULL) {
                sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
            if (local->const_state == 4) {
                sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
            if (local->const_state == 3) {
                if (out_is_dependent != NULL) {
                    *out_is_dependent = true;
                    out_val->type_id = local->type_id;
                    return true;
                }
                sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
            if (local->const_state == 1) {
                sema_emit_error(ctx, SEMANTIC_ERROR_STATIC_DEPENDENCY_CYCLE, project_id, unit_index, source, expr->span);
                return false;
            }
            if (local->const_state == 0) {
                local->const_state = 1;
                SemaEvalVal lv;
                bool ldep = false;
                bool ok = eval_expr_impl(
                    ctx, project_id, unit_index, ns, source, local->init_ast,
                    true, false, subst, fn_ctx, &lv, out_is_dependent ? &ldep : NULL
                );
                if (!ok) {
                    local->const_state = 4;
                    return false;
                }
                if (ldep) {
                    local->const_state = 3;
                    if (out_is_dependent != NULL) {
                        *out_is_dependent = true;
                        out_val->type_id = local->type_id;
                        return true;
                    }
                    return false;
                }
                lv = sema_eval_copy_value(ctx, lv);
                lv.type_id = local->type_id;
                SemaEvalVal *box = (SemaEvalVal *)ae_arena_alloc(ctx->scratch, sizeof(SemaEvalVal), _Alignof(SemaEvalVal));
                *box = lv;
                local->const_val = box;
                local->const_state = 2;
            }
            *out_val = *local->const_val;
            if (!allow_reloc && sema_eval_has_reloc(out_val)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
            return true;
        }

        if (is_const_param) {
            if (named->segments.count > 1 || first->generic_arguments.count > 0) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
            if (cp_expr != NULL) {
                if (out_is_dependent != NULL) *out_is_dependent = true;
                out_val->type_id = ctx->core_types.type_usize;
                return true;
            }
            out_val->kind = SEMA_EVAL_INT;
            out_val->type_id = ctx->core_types.type_usize;
            out_val->data.int_bits = cp_val;
            return true;
        }

        if (sema_tid_is_valid(param_tid)) {
            /* Type param in value position (e.g. T::method -> function address in def-mode) */
            if (named->segments.count == 2 && out_is_dependent != NULL) {
                *out_is_dependent = true;
                return true;
            }
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, project_id, unit_index, source, expr->span);
            return false;
        }

        /* Walk namespace segments */
        size_t seg_i = 0;
        if (cur_ns != NULL) {
            if (first->generic_arguments.count > 0) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, project_id, unit_index, source, first->header.span);
                return false;
            }
            seg_i = 1;
            while (seg_i < named->segments.count) {
                const SyntaxNameSegment *seg = (const SyntaxNameSegment *)named->segments.data[seg_i];
                SemaSymbol *found = sema_lookup_in_ns(cur_ns, seg->identifier->value);
                if (found != NULL) {
                    if (!sema_symbol_visible_from(found, project_id)) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, project_id, unit_index, source, seg->identifier->header.span);
                        return false;
                    }
                    sym = found;
                    break;
                }
                SemaNamespace *next_ns = sema_lookup_child_ns(cur_ns, seg->identifier->value);
                if (next_ns == NULL || seg->generic_arguments.count > 0) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_UNRESOLVED_NAME, project_id, unit_index, source, seg->identifier->header.span);
                    return false;
                }
                if (next_ns->project_id != project_id && !next_ns->has_public_descendant) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, project_id, unit_index, source, seg->identifier->header.span);
                    return false;
                }
                cur_ns = next_ns;
                seg_i += 1;
            }
            if (sym == NULL) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
        } else {
            if (!sema_symbol_visible_from(sym, project_id)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, project_id, unit_index, source, first->identifier->header.span);
                return false;
            }
        }

        /* Remaining segments after sym at seg_i */
        const SyntaxNameSegment *sym_seg = (const SyntaxNameSegment *)named->segments.data[seg_i];
        if (sym->kind == SEMA_SYM_LET) {
            if (seg_i + 1 != named->segments.count || sym_seg->generic_arguments.count > 0) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
            if (sym->is_core_bool_const) {
                out_val->kind = SEMA_EVAL_BOOL;
                out_val->type_id = ctx->core_types.type_bool;
                out_val->data.bool_val = sym->core_bool_value;
                return true;
            }
            if (sym->anns.resolved_linkage == SEMANTIC_LINKAGE_IMPORT_DYNAMIC) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER, project_id, unit_index, source, expr->span);
                return false;
            }
            if (sym->is_storage_obj) {
                const SemanticGlobal *g = &ctx->globals.data[sym->global_id];
                if (g->storage_kind == SEMANTIC_GLOBAL_THREAD_LOCAL) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER, project_id, unit_index, source, expr->span);
                    return false;
                }
                if (!allow_reloc) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                    return false;
                }
                out_val->kind = SEMA_EVAL_ADDR;
                out_val->type_id = sym->binding_type_id;
                out_val->data.addr.kind = SEMA_ADDR_GLOBAL;
                out_val->data.addr.target = sym->global_id;
                out_val->data.addr.byte_offset = 0;
                return true;
            }
            if (!sema_eval_symbol_let(ctx, sym)) return false;
            *out_val = *sym->const_val;
            if (!allow_reloc && sema_eval_has_reloc(out_val)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
            return true;
        }

        if (sym->kind == SEMA_SYM_FUNC) {
            if (seg_i + 1 != named->segments.count) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
            if (sym->anns.resolved_linkage == SEMANTIC_LINKAGE_IMPORT_DYNAMIC) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER, project_id, unit_index, source, expr->span);
                return false;
            }
            if (!allow_reloc) {
                sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
            SemanticFunctionId fid = SEMANTIC_INVALID_ID;
            if (!sym->is_generic) {
                if (sym_seg->generic_arguments.count > 0) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, project_id, unit_index, source, sym_seg->header.span);
                    return false;
                }
                fid = sym->func_id;
            } else {
                const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)sym->ast_decl;
                if (sym_seg->generic_arguments.count == 0) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_UNINSTANTIATED_GENERIC, project_id, unit_index, source, sym_seg->header.span);
                    return false;
                }
                SemaGenericArg *fargs = (SemaGenericArg *)ae_arena_calloc(ctx->scratch, fd->generic_parameters.count, sizeof(SemaGenericArg));
                bool any_sym = false;
                if (!sema_resolve_generic_args_list(
                        ctx, project_id, unit_index, ns, source, sym_seg->header.span,
                        fd->generic_parameters, sym_seg->generic_arguments, subst, fn_ctx, fargs, &any_sym
                    )) {
                    return false;
                }
                if (any_sym) {
                    if (out_is_dependent != NULL) *out_is_dependent = true;
                    return true;
                }
                fid = sema_instantiate_func(
                    ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
                    fd, &sym->anns, NULL, NULL, 0, fargs, fd->generic_parameters.count,
                    project_id, unit_index, source, expr->span, fn_ctx
                );
            }
            if (fid == SEMANTIC_INVALID_ID) return false;
            out_val->kind = SEMA_EVAL_ADDR;
            out_val->type_id = ctx->functions.data[fid].signature_type_id;
            out_val->data.addr.kind = SEMA_ADDR_FUNC;
            out_val->data.addr.target = fid;
            return true;
        }

        if (sym->kind == SEMA_SYM_TYPE) {
            if (seg_i + 2 != named->segments.count) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
            const SyntaxNameSegment *mseg = (const SyntaxNameSegment *)named->segments.data[seg_i + 1];
            /* Resolve owner type (concrete or generic instance) */
            SemanticTypeId otid = sym->type_id;
            SemaGenericArg *oargs = NULL;
            size_t oarg_count = 0;
            bool owner_sym = false;
            if (sym->is_generic) {
                SyntaxNodeSlice ogp = {NULL, 0};
                if (sym->ast_decl->kind == SYNTAX_KIND_STRUCT_DECL) ogp = ((const SyntaxStructDecl *)sym->ast_decl)->generic_parameters;
                else if (sym->ast_decl->kind == SYNTAX_KIND_UNION_DECL) ogp = ((const SyntaxUnionDecl *)sym->ast_decl)->generic_parameters;
                else if (sym->ast_decl->kind == SYNTAX_KIND_VARIANT_DECL) ogp = ((const SyntaxVariantDecl *)sym->ast_decl)->generic_parameters;
                if (sym_seg->generic_arguments.count == 0) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_UNINSTANTIATED_GENERIC, project_id, unit_index, source, sym_seg->header.span);
                    return false;
                }
                oarg_count = ogp.count;
                oargs = (SemaGenericArg *)ae_arena_calloc(ctx->scratch, oarg_count, sizeof(SemaGenericArg));
                if (!sema_resolve_generic_args_list(
                        ctx, project_id, unit_index, ns, source, sym_seg->header.span,
                        ogp, sym_seg->generic_arguments, subst, fn_ctx, oargs, &owner_sym
                    )) {
                    return false;
                }
                if (!owner_sym) {
                    otid = sema_instantiate_generic_type(
                        ctx, sym, oargs, oarg_count, project_id, unit_index, source, sym_seg->header.span
                    );
                    if (!sema_tid_is_valid(otid)) return false;
                }
            } else if (sym_seg->generic_arguments.count > 0) {
                sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, project_id, unit_index, source, sym_seg->header.span);
                return false;
            }

            if (owner_sym) {
                if (out_is_dependent != NULL) *out_is_dependent = true;
                return true;
            }

            /* Ensure non-generic nominal type layout (e.g. enum members / variant cases) is ready during Stage 2 forward refs */
            if (!sym->is_generic && sym->layout_state == 0 && !sym->anns.is_intrinsic) {
                (void)sema_compute_non_generic_type_layout(ctx, sym);
            }
            const SemanticType *ot = sema_get_type(ctx, otid);
            /* Enum member */
            if (ot != NULL && ot->kind == SEMANTIC_TYPE_ENUM) {
                for (size_t m = 0; m < ot->data.enum_info.members.count; ++m) {
                    if (ae_string_view_equal(ot->data.enum_info.members.data[m].name, mseg->identifier->value)) {
                        if (mseg->generic_arguments.count > 0) {
                            sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, project_id, unit_index, source, mseg->header.span);
                            return false;
                        }
                        uint64_t mbits = 0;
                        if (!eval_enum_member_by_sym(ctx, sym, m, &mbits)) return false;
                        out_val->kind = SEMA_EVAL_INT;
                        out_val->type_id = otid;
                        out_val->data.int_bits = mbits;
                        return true;
                    }
                }
            }
            /* Variant payloadless case */
            if (ot != NULL && ot->kind == SEMANTIC_TYPE_VARIANT) {
                uint32_t cidx = 0;
                SemanticTypeId ptid = SEMANTIC_INVALID_ID;
                if (sema_lookup_variant_case(ctx, otid, mseg->identifier->value, &cidx, &ptid, NULL)) {
                    if (mseg->generic_arguments.count > 0 || sema_tid_is_valid(ptid)) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, project_id, unit_index, source, mseg->header.span);
                        return false;
                    }
                    out_val->kind = SEMA_EVAL_VARIANT;
                    out_val->type_id = otid;
                    out_val->data.variant.case_index = cidx;
                    out_val->data.variant.payload = NULL;
                    return true;
                }
            }
            /* Associated let or func */
            SemaAssocDecl *ad = sema_find_assoc_decl(sym, mseg->identifier->value);
            if (ad == NULL) {
                sema_emit_error(ctx, SEMANTIC_ERROR_UNRESOLVED_NAME, project_id, unit_index, source, mseg->identifier->header.span);
                return false;
            }
            if (!sema_assoc_visible_from(ad, project_id)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, project_id, unit_index, source, mseg->identifier->header.span);
                return false;
            }
            if (!ad->is_func) {
                if (mseg->generic_arguments.count > 0) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, project_id, unit_index, source, mseg->header.span);
                    return false;
                }
                if (!ad->is_generic) {
                    if (ad->is_storage_obj) {
                        const SemanticGlobal *g = &ctx->globals.data[ad->global_id];
                        if (g->storage_kind == SEMANTIC_GLOBAL_THREAD_LOCAL) {
                            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER, project_id, unit_index, source, expr->span);
                            return false;
                        }
                        if (!allow_reloc) {
                            sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                            return false;
                        }
                        out_val->kind = SEMA_EVAL_ADDR;
                        out_val->type_id = ad->binding_type_id;
                        out_val->data.addr.kind = SEMA_ADDR_GLOBAL;
                        out_val->data.addr.target = ad->global_id;
                        return true;
                    }
                    if (!sema_eval_assoc_let(ctx, ad)) return false;
                    *out_val = *ad->const_val;
                    if (!allow_reloc && sema_eval_has_reloc(out_val)) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                        return false;
                    }
                    return true;
                }
                /* Generic associated let */
                SemaGenericGlobalInst *gi = sema_instantiate_assoc_let(
                    ctx, ad, oargs, oarg_count, project_id, unit_index, source, expr->span
                );
                if (gi == NULL) return false;
                if (gi->is_storage_obj) {
                    const SemanticGlobal *g = &ctx->globals.data[gi->global_id];
                    if (g->storage_kind == SEMANTIC_GLOBAL_THREAD_LOCAL) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER, project_id, unit_index, source, expr->span);
                        return false;
                    }
                    if (!allow_reloc) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                        return false;
                    }
                    out_val->kind = SEMA_EVAL_ADDR;
                    out_val->type_id = gi->binding_type_id;
                    out_val->data.addr.kind = SEMA_ADDR_GLOBAL;
                    out_val->data.addr.target = gi->global_id;
                    return true;
                }
                *out_val = *gi->const_val;
                if (!allow_reloc && sema_eval_has_reloc(out_val)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                    return false;
                }
                return true;
            }

            /* Associated func address */
            if (!allow_reloc) {
                sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
            const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)ad->ast_decl;
            SemanticFunctionId fid = SEMANTIC_INVALID_ID;
            if (!ad->is_generic) {
                if (mseg->generic_arguments.count > 0) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, project_id, unit_index, source, mseg->header.span);
                    return false;
                }
                fid = ad->func_id;
            } else {
                SemaGenericArg *fargs = NULL;
                size_t fcount = fd->generic_parameters.count;
                bool any_sym = false;
                if (fcount > 0) {
                    if (mseg->generic_arguments.count == 0) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_UNINSTANTIATED_GENERIC, project_id, unit_index, source, mseg->header.span);
                        return false;
                    }
                    fargs = (SemaGenericArg *)ae_arena_calloc(ctx->scratch, fcount, sizeof(SemaGenericArg));
                    if (!sema_resolve_generic_args_list(
                            ctx, project_id, unit_index, ns, source, mseg->header.span,
                            fd->generic_parameters, mseg->generic_arguments, subst, fn_ctx, fargs, &any_sym
                        )) {
                        return false;
                    }
                } else if (mseg->generic_arguments.count > 0) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, project_id, unit_index, source, mseg->header.span);
                    return false;
                }
                if (any_sym) {
                    if (out_is_dependent != NULL) *out_is_dependent = true;
                    return true;
                }
                fid = sema_instantiate_func(
                    ctx, ad->project_id, ad->unit_index, ad->owner_ns, ad->source,
                    fd, &ad->anns, sym, oargs, oarg_count, fargs, fcount,
                    project_id, unit_index, source, expr->span, fn_ctx
                );
            }
            if (fid == SEMANTIC_INVALID_ID) return false;
            out_val->kind = SEMA_EVAL_ADDR;
            out_val->type_id = ctx->functions.data[fid].signature_type_id;
            out_val->data.addr.kind = SEMA_ADDR_FUNC;
            out_val->data.addr.target = fid;
            return true;
        }
    }

    /* Call expressions or anything else are not compile-time constant expressions */
    sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
    return false;
}

bool sema_eval_const_expr(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxNode *expr,
    bool allow_reloc,
    const SemaTypeSubst *subst,
    SemaFnCtx *fn_ctx,
    SemaEvalVal *out_val,
    bool *out_is_dependent
) {
    return eval_expr_impl(
        ctx, project_id, unit_index, ns, source, expr,
        allow_reloc, false, subst, fn_ctx, out_val, out_is_dependent
    );
}

bool sema_eval_usize_const(
    SemaContext *ctx,
    uint32_t project_id,
    uint32_t unit_index,
    const SemaNamespace *ns,
    const Source *source,
    const SyntaxNode *expr,
    const SemaTypeSubst *subst,
    SemaFnCtx *fn_ctx,
    uint64_t *out_val,
    bool *out_is_dependent
) {
    SemaEvalVal v;
    bool dep = false;
    if (!sema_eval_const_expr(
            ctx, project_id, unit_index, ns, source, expr,
            false, subst, fn_ctx, &v, out_is_dependent ? &dep : NULL
        )) {
        return false;
    }
    if (dep) {
        if (out_is_dependent != NULL) *out_is_dependent = true;
        *out_val = 0;
        return true;
    }
    if (v.type_id != ctx->core_types.type_usize || v.kind != SEMA_EVAL_INT) {
        sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, project_id, unit_index, source, expr->span);
        return false;
    }
    *out_val = v.data.int_bits;
    return true;
}

static bool detect_top_storage_primitive(
    const SyntaxNode *init,
    SemanticGlobalStorageKind *out_kind,
    const SyntaxNode **out_inner
) {
    if (init == NULL || init->kind != SYNTAX_KIND_BUILTIN_EXPR) return false;
    const SyntaxBuiltinExpr *be = (const SyntaxBuiltinExpr *)init;
    if (sv_eq_lit(be->name->value, "static")) {
        *out_kind = SEMANTIC_GLOBAL_STATIC_MUT;
    } else if (sv_eq_lit(be->name->value, "const")) {
        *out_kind = SEMANTIC_GLOBAL_STATIC_CONST;
    } else if (sv_eq_lit(be->name->value, "thread_local")) {
        *out_kind = SEMANTIC_GLOBAL_THREAD_LOCAL;
    } else {
        return false;
    }
    *out_inner = (be->arguments.count == 1) ? be->arguments.data[0] : NULL;
    return true;
}

static void pre_register_global_storage_in_ns(SemaContext *ctx, SemaNamespace *ns) {
    for (size_t i = 0; i < ns->symbols.count; ++i) {
        SemaSymbol *sym = ns->symbols.data[i];
        if (sym->poisoned) continue;

        if (sym->kind == SEMA_SYM_LET) {
            if (sym->is_core_bool_const) continue;
            const SyntaxLetDecl *ld = (const SyntaxLetDecl *)sym->ast_decl;
            if (!sema_tid_is_valid(sym->binding_type_id)) continue;

            if (sym->anns.is_import) {
                const SemanticType *bt = sema_get_type(ctx, sym->binding_type_id);
                if (bt == NULL || bt->kind != SEMANTIC_TYPE_REFERENCE) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_FFI_DECL, sym->project_id, sym->unit_index, sym->source, sym->span);
                    sym->poisoned = true;
                    continue;
                }
                SemanticGlobal g;
                memset(&g, 0, sizeof(g));
                g.id = (SemanticGlobalId)ctx->globals.count;
                g.project_id = sym->project_id;
                g.is_entry_project = (sym->project_id == ctx->entry_project_id);
                g.debug_name = sema_make_qualified_name(ctx->result_arena, ns, NULL, sym->name);
                g.type_id = sym->binding_type_id;
                g.storage_type_id = bt->data.ref_info.pointee_type_id;
                g.storage_kind = SEMANTIC_GLOBAL_EXTERNAL;
                g.linkage = SEMANTIC_LINKAGE_IMPORT_STATIC; /* Updated in FFI check */
                g.has_initializer = false;
                g.source = sym->source;
                g.span = sym->span;
                sema_global_vec_push(&ctx->globals, g);
                sym->is_storage_obj = true;
                sym->global_id = g.id;
                continue;
            }

            if (ld->initializer == NULL) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER, sym->project_id, sym->unit_index, sym->source, sym->span);
                sym->poisoned = true;
                continue;
            }

            /* Reject parenthesized storage primitives */
            if (ld->initializer->kind == SYNTAX_KIND_PARENTHESIZED_EXPR) {
                const SyntaxNode *unw = ld->initializer;
                while (unw->kind == SYNTAX_KIND_PARENTHESIZED_EXPR) {
                    unw = ((const SyntaxParenthesizedExpr *)unw)->expression;
                }
                SemanticGlobalStorageKind tmp_sk;
                const SyntaxNode *tmp_in;
                if (detect_top_storage_primitive(unw, &tmp_sk, &tmp_in)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, sym->project_id, sym->unit_index, sym->source, ld->initializer->span);
                    sym->poisoned = true;
                    continue;
                }
            }

            SemanticGlobalStorageKind sk = SEMANTIC_GLOBAL_STATIC_MUT;
            const SyntaxNode *inner = NULL;
            if (detect_top_storage_primitive(ld->initializer, &sk, &inner)) {
                if (inner == NULL) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, sym->project_id, sym->unit_index, sym->source, ld->initializer->span);
                    sym->poisoned = true;
                    continue;
                }
                const SemanticType *bt = sema_get_type(ctx, sym->binding_type_id);
                if (bt == NULL || bt->kind != SEMANTIC_TYPE_REFERENCE) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, sym->project_id, sym->unit_index, sym->source, sym->span);
                    sym->poisoned = true;
                    continue;
                }
                SyntaxReferenceModifier prod_mod =
                    (sk == SEMANTIC_GLOBAL_STATIC_CONST)
                        ? SYNTAX_REFERENCE_MODIFIER_READONLY
                        : SYNTAX_REFERENCE_MODIFIER_READWRITE;
                if (!sema_ref_can_narrow(prod_mod, bt->data.ref_info.modifier)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_REFERENCE_PERMISSION_DENIED, sym->project_id, sym->unit_index, sym->source, sym->span);
                    sym->poisoned = true;
                    continue;
                }
                if (!sema_type_is_complete(ctx, bt->data.ref_info.pointee_type_id)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, sym->project_id, sym->unit_index, sym->source, sym->span);
                    sym->poisoned = true;
                    continue;
                }
                SemanticGlobal g;
                memset(&g, 0, sizeof(g));
                g.id = (SemanticGlobalId)ctx->globals.count;
                g.project_id = sym->project_id;
                g.is_entry_project = (sym->project_id == ctx->entry_project_id);
                g.debug_name = sema_make_qualified_name(ctx->result_arena, ns, NULL, sym->name);
                g.type_id = sym->binding_type_id;
                g.storage_type_id = bt->data.ref_info.pointee_type_id;
                g.storage_kind = sk;
                g.linkage = SEMANTIC_LINKAGE_INTERNAL;
                g.has_initializer = true;
                g.source = sym->source;
                g.span = sym->span;
                sema_global_vec_push(&ctx->globals, g);
                sym->is_storage_obj = true;
                sym->global_id = g.id;
            }
        } else if (sym->kind == SEMA_SYM_TYPE && !sym->is_generic) {
            for (size_t a = 0; a < sym->assoc_decls.count; ++a) {
                SemaAssocDecl *ad = sym->assoc_decls.data[a];
                if (ad->poisoned || ad->is_func || ad->is_generic) continue;
                const SyntaxLetDecl *ld = (const SyntaxLetDecl *)ad->ast_decl;
                if (!sema_tid_is_valid(ad->binding_type_id) || ld->initializer == NULL) continue;
                /* Reject parenthesized storage primitives */
                if (ld->initializer->kind == SYNTAX_KIND_PARENTHESIZED_EXPR) {
                    const SyntaxNode *unw = ld->initializer;
                    while (unw->kind == SYNTAX_KIND_PARENTHESIZED_EXPR) {
                        unw = ((const SyntaxParenthesizedExpr *)unw)->expression;
                    }
                    SemanticGlobalStorageKind tmp_sk;
                    const SyntaxNode *tmp_in;
                    if (detect_top_storage_primitive(unw, &tmp_sk, &tmp_in)) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, ad->project_id, ad->unit_index, ad->source, ld->initializer->span);
                        ad->poisoned = true;
                        continue;
                    }
                }
                SemanticGlobalStorageKind sk = SEMANTIC_GLOBAL_STATIC_MUT;
                const SyntaxNode *inner = NULL;
                if (detect_top_storage_primitive(ld->initializer, &sk, &inner)) {
                    if (inner == NULL) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, ad->project_id, ad->unit_index, ad->source, ld->initializer->span);
                        ad->poisoned = true;
                        continue;
                    }
                    const SemanticType *bt = sema_get_type(ctx, ad->binding_type_id);
                    if (bt == NULL || bt->kind != SEMANTIC_TYPE_REFERENCE) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, ad->project_id, ad->unit_index, ad->source, ad->span);
                        ad->poisoned = true;
                        continue;
                    }
                    SyntaxReferenceModifier prod_mod =
                        (sk == SEMANTIC_GLOBAL_STATIC_CONST)
                            ? SYNTAX_REFERENCE_MODIFIER_READONLY
                            : SYNTAX_REFERENCE_MODIFIER_READWRITE;
                    if (!sema_ref_can_narrow(prod_mod, bt->data.ref_info.modifier)) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_REFERENCE_PERMISSION_DENIED, ad->project_id, ad->unit_index, ad->source, ad->span);
                        ad->poisoned = true;
                        continue;
                    }
                    if (!sema_type_is_complete(ctx, bt->data.ref_info.pointee_type_id)) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, ad->project_id, ad->unit_index, ad->source, ad->span);
                        ad->poisoned = true;
                        continue;
                    }
                    SemanticGlobal g;
                    memset(&g, 0, sizeof(g));
                    g.id = (SemanticGlobalId)ctx->globals.count;
                    g.project_id = ad->project_id;
                    g.is_entry_project = (ad->project_id == ctx->entry_project_id);
                    g.debug_name = sema_make_qualified_name(ctx->result_arena, ns, sym, ad->name);
                    g.type_id = ad->binding_type_id;
                    g.storage_type_id = bt->data.ref_info.pointee_type_id;
                    g.storage_kind = sk;
                    g.linkage = SEMANTIC_LINKAGE_INTERNAL;
                    g.has_initializer = true;
                    g.source = ad->source;
                    g.span = ad->span;
                    sema_global_vec_push(&ctx->globals, g);
                    ad->is_storage_obj = true;
                    ad->global_id = g.id;
                }
            }
        }
    }
    for (size_t i = 0; i < ns->children.count; ++i) {
        pre_register_global_storage_in_ns(ctx, ns->children.data[i]);
    }
}

bool sema_eval_symbol_let(SemaContext *ctx, SemaSymbol *sym) {
    if (sym->poisoned || sym->is_core_bool_const) return !sym->poisoned;
    if (sym->eval_state == 2) return true;
    if (sym->eval_state == 3) return false;
    if (sym->eval_state == 1) {
        sema_emit_error(ctx, SEMANTIC_ERROR_STATIC_DEPENDENCY_CYCLE, sym->project_id, sym->unit_index, sym->source, sym->span);
        sym->eval_state = 3;
        return false;
    }
    const SyntaxLetDecl *ld = (const SyntaxLetDecl *)sym->ast_decl;
    if (!sema_tid_is_valid(sym->binding_type_id)) {
        /* On-demand binding type resolution for Stage 2 forward refs (e.g. [SIZE]u8 before let SIZE) */
        sym->binding_type_id = sema_resolve_type(
            ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
            ld->type, false, NULL, NULL
        );
        if (!sema_tid_is_valid(sym->binding_type_id)) {
            sym->eval_state = 3;
            return false;
        }
    }
    if (sym->anns.is_import) {
        sym->eval_state = 2;
        return true;
    }
    if (!sym->is_storage_obj && ld->initializer != NULL) {
        SemanticGlobalStorageKind tmp_sk;
        const SyntaxNode *tmp_in = NULL;
        if (detect_top_storage_primitive(ld->initializer, &tmp_sk, &tmp_in)) {
            /* Referenced as pure constant in Stage 2 before Stage 3 storage registration */
            sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, sym->project_id, sym->unit_index, sym->source, sym->span);
            return false;
        }
    }
    sym->eval_state = 1;

    if (sym->is_storage_obj) {
        SemanticGlobalStorageKind sk = SEMANTIC_GLOBAL_STATIC_MUT;
        const SyntaxNode *inner = NULL;
        (void)detect_top_storage_primitive(ld->initializer, &sk, &inner);
        SemaEvalVal iv;
        if (!sema_eval_const_expr(
                ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
                inner, true, NULL, NULL, &iv, NULL
            )) {
            sym->eval_state = 3;
            return false;
        }
        SemanticTypeId stid = ctx->globals.data[sym->global_id].storage_type_id;
        /* Storage primitive object type is determined by init independently (binding type cannot coerce init) */
        if (iv.type_id != stid) {
            sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, sym->project_id, sym->unit_index, sym->source, inner->span);
            sym->eval_state = 3;
            return false;
        }
        if (sema_eval_is_direct_zeroed(inner)) {
            iv.kind = SEMA_EVAL_ZERO;
            iv.is_direct_zeroed = true;
        }
        ctx->globals.data[sym->global_id].initializer = sema_eval_to_hir_const(ctx, &iv);
        sym->eval_state = 2;
        return true;
    }

    SemaEvalVal val;
    if (!sema_eval_const_expr(
            ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
            ld->initializer, true, NULL, NULL, &val, NULL
        )) {
        sym->eval_state = 3;
        return false;
    }
    if (!sema_type_assignable(ctx, val.type_id, sym->binding_type_id, false)) {
        sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, sym->project_id, sym->unit_index, sym->source, ld->initializer->span);
        sym->eval_state = 3;
        return false;
    }
    val = sema_eval_copy_value(ctx, val);
    val.type_id = sym->binding_type_id;
    SemaEvalVal *box = (SemaEvalVal *)ae_arena_alloc(ctx->scratch, sizeof(SemaEvalVal), _Alignof(SemaEvalVal));
    *box = val;
    sym->const_val = box;
    sym->eval_state = 2;
    return true;
}

bool sema_eval_assoc_let(SemaContext *ctx, SemaAssocDecl *ad) {
    if (ad->poisoned || ad->is_generic) return !ad->poisoned;
    if (ad->eval_state == 2) return true;
    if (ad->eval_state == 3) return false;
    if (ad->eval_state == 1) {
        sema_emit_error(ctx, SEMANTIC_ERROR_STATIC_DEPENDENCY_CYCLE, ad->project_id, ad->unit_index, ad->source, ad->span);
        ad->eval_state = 3;
        return false;
    }
    const SyntaxLetDecl *ld = (const SyntaxLetDecl *)ad->ast_decl;
    if (!sema_tid_is_valid(ad->binding_type_id)) {
        ad->binding_type_id = sema_resolve_type(
            ctx, ad->project_id, ad->unit_index, ad->owner_ns, ad->source,
            ld->type, false, NULL, NULL
        );
        if (!sema_tid_is_valid(ad->binding_type_id)) {
            ad->eval_state = 3;
            return false;
        }
    }
    if (ld->initializer == NULL) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER, ad->project_id, ad->unit_index, ad->source, ad->span);
        ad->eval_state = 3;
        return false;
    }
    if (!ad->is_storage_obj) {
        SemanticGlobalStorageKind tmp_sk;
        const SyntaxNode *tmp_in = NULL;
        if (detect_top_storage_primitive(ld->initializer, &tmp_sk, &tmp_in)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, ad->project_id, ad->unit_index, ad->source, ad->span);
            return false;
        }
    }
    ad->eval_state = 1;

    if (ad->is_storage_obj) {
        SemanticGlobalStorageKind sk = SEMANTIC_GLOBAL_STATIC_MUT;
        const SyntaxNode *inner = NULL;
        (void)detect_top_storage_primitive(ld->initializer, &sk, &inner);
        SemaEvalVal iv;
        if (!sema_eval_const_expr(
                ctx, ad->project_id, ad->unit_index, ad->owner_ns, ad->source,
                inner, true, NULL, NULL, &iv, NULL
            )) {
            ad->eval_state = 3;
            return false;
        }
        SemanticTypeId stid = ctx->globals.data[ad->global_id].storage_type_id;
        if (iv.type_id != stid) {
            sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, ad->project_id, ad->unit_index, ad->source, inner->span);
            ad->eval_state = 3;
            return false;
        }
        if (sema_eval_is_direct_zeroed(inner)) {
            iv.kind = SEMA_EVAL_ZERO;
            iv.is_direct_zeroed = true;
        }
        ctx->globals.data[ad->global_id].initializer = sema_eval_to_hir_const(ctx, &iv);
        ad->eval_state = 2;
        return true;
    }

    SemaEvalVal val;
    if (!sema_eval_const_expr(
            ctx, ad->project_id, ad->unit_index, ad->owner_ns, ad->source,
            ld->initializer, true, NULL, NULL, &val, NULL
        )) {
        ad->eval_state = 3;
        return false;
    }
    if (!sema_type_assignable(ctx, val.type_id, ad->binding_type_id, false)) {
        sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, ad->project_id, ad->unit_index, ad->source, ld->initializer->span);
        ad->eval_state = 3;
        return false;
    }
    val = sema_eval_copy_value(ctx, val);
    val.type_id = ad->binding_type_id;
    SemaEvalVal *box = (SemaEvalVal *)ae_arena_alloc(ctx->scratch, sizeof(SemaEvalVal), _Alignof(SemaEvalVal));
    *box = val;
    ad->const_val = box;
    ad->eval_state = 2;
    return true;
}

static void check_ffi_in_ns(SemaContext *ctx, SemaNamespace *ns) {
    for (size_t i = 0; i < ns->symbols.count; ++i) {
        SemaSymbol *sym = ns->symbols.data[i];
        if (sym->poisoned) continue;
        if (sym->anns.is_import || sym->anns.is_export) {
            bool is_func = (sym->kind == SEMA_SYM_FUNC);
            SemanticCallConv cc = SEMANTIC_CALL_CONV_DEFAULT;
            SemanticTypeId dtid = SEMANTIC_INVALID_ID;
            const SyntaxNode *body_or_init = NULL;
            if (is_func) {
                const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)sym->ast_decl;
                body_or_init = (const SyntaxNode *)fd->body;
                if (sym->sig_resolved) {
                    cc = ctx->functions.data[sym->func_id].call_conv;
                    dtid = ctx->functions.data[sym->func_id].signature_type_id;
                }
            } else if (sym->kind == SEMA_SYM_LET) {
                const SyntaxLetDecl *ld = (const SyntaxLetDecl *)sym->ast_decl;
                body_or_init = ld->initializer;
                dtid = sym->binding_type_id;
            }
            SemanticLinkage linkage = SEMANTIC_LINKAGE_INTERNAL;
            if (sema_check_ffi_decl(
                    ctx, sym->project_id, sym->unit_index, ns, sym->source, sym->span,
                    &sym->anns, is_func, sym->is_generic, false, cc, dtid, body_or_init, &linkage
                )) {
                sym->anns.resolved_linkage = linkage;
                if (is_func && sym->sig_resolved) {
                    ctx->functions.data[sym->func_id].linkage = linkage;
                } else if (!is_func && sym->is_storage_obj) {
                    ctx->globals.data[sym->global_id].linkage = linkage;
                }
            } else {
                sym->poisoned = true;
            }
        }
    }
    for (size_t i = 0; i < ns->children.count; ++i) {
        check_ffi_in_ns(ctx, ns->children.data[i]);
    }
}

static void eval_enums_and_lets_in_ns(SemaContext *ctx, SemaNamespace *ns) {
    for (size_t i = 0; i < ns->symbols.count; ++i) {
        SemaSymbol *sym = ns->symbols.data[i];
        if (sym->poisoned) continue;
        if (sym->kind == SEMA_SYM_TYPE && !sym->is_generic) {
            if (sym->ast_decl->kind == SYNTAX_KIND_ENUM_DECL) {
                (void)eval_all_enum_members(ctx, sym);
            }
            for (size_t a = 0; a < sym->assoc_decls.count; ++a) {
                SemaAssocDecl *ad = sym->assoc_decls.data[a];
                if (!ad->is_func && !ad->is_generic) {
                    (void)sema_eval_assoc_let(ctx, ad);
                }
            }
        } else if (sym->kind == SEMA_SYM_LET) {
            (void)sema_eval_symbol_let(ctx, sym);
        }
    }
    for (size_t i = 0; i < ns->children.count; ++i) {
        eval_enums_and_lets_in_ns(ctx, ns->children.data[i]);
    }
}

void sema_stage3_consts_and_ffi(SemaContext *ctx) {
    ctx->current_stage = 3;

    /* 1. Pre-register all @static / @const / @thread_local / @import let globals */
    for (uint32_t p = 0; p < ctx->project_count; ++p) {
        pre_register_global_storage_in_ns(ctx, ctx->projects[p].root_ns);
    }

    /* 2. Validate FFI declarations & populate resolved_linkage BEFORE evaluating static initializers
     *    (so dynamic-imported symbols are rejected in static initializers immediately!) */
    for (uint32_t p = 0; p < ctx->project_count; ++p) {
        check_ffi_in_ns(ctx, ctx->projects[p].root_ns);
    }

    /* 3. Evaluate all enum members & top-level/associated let values and global initializers */
    for (uint32_t p = 0; p < ctx->project_count; ++p) {
        eval_enums_and_lets_in_ns(ctx, ctx->projects[p].root_ns);
    }
}
