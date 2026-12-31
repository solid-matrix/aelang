#include "sema_internal.h"

#include <errno.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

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
        return v->data.union_val.field_val != NULL && sema_eval_has_reloc(v->data.union_val.field_val);
    default:
        return false;
    }
}

/* Produce an O(1) algebraic zero value: typed scalar zero for scalars, SEMA_EVAL_ZERO for aggregates */
SemaEvalVal sema_eval_make_zero(SemaContext *ctx, SemanticTypeId tid) {
    const SemanticType *t = sema_get_type(ctx, tid);
    SemaEvalVal r;
    memset(&r, 0, sizeof(r));
    r.type_id = tid;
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
        r.data.float_bits = 0;
        return r;
    case SEMANTIC_TYPE_REFERENCE:
    case SEMANTIC_TYPE_FUNCTION:
        r.kind = SEMA_EVAL_ADDR;
        r.data.addr.kind = SEMA_ADDR_NULL;
        return r;
    default:
        r.kind = SEMA_EVAL_ZERO;
        return r;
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
        c.data.float_bits = v->data.float_bits;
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
        c.kind = SEMANTIC_CONST_COMPOSITE;
        c.data.composite.union_field_index = v->data.union_val.field_index;
        SemanticConstValue *el = (SemanticConstValue *)ae_arena_alloc(
            ctx->result_arena, sizeof(SemanticConstValue), _Alignof(SemanticConstValue)
        );
        *el = sema_eval_to_hir_const(ctx, v->data.union_val.field_val);
        c.data.composite.elements = ae_semantic_const_slice_make(el, 1);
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
