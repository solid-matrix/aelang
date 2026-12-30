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

const SemanticType *sema_get_type(const SemaContext *ctx, SemanticTypeId tid) {
    if (!sema_tid_is_valid(tid) || sema_tid_is_symbolic(tid) || tid >= ctx->types.count) {
        return NULL;
    }
    return &ctx->types.data[tid];
}

const SemaSymType *sema_get_sym_type(const SemaContext *ctx, SemanticTypeId tid) {
    if (!sema_tid_is_symbolic(tid)) {
        return NULL;
    }
    uint32_t idx = sema_tid_sym_index(tid);
    if (idx >= ctx->sym_types.count) {
        return NULL;
    }
    return &ctx->sym_types.data[idx];
}

static bool type_origin_eq_tid(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const SemaContext *ctx = (const SemaContext *)eq_ctx;
    const SemanticTypeId *tid = (const SemanticTypeId *)key;
    return ctx->type_origins.data[existing_idx].tid == *tid;
}

void sema_register_type_origin(SemaContext *ctx, SemanticTypeId tid, SemaSymbol *sym, uint32_t ginst) {
    SemaTypeOrigin o = {tid, sym, ginst};
    uint32_t idx = (uint32_t)ctx->type_origins.count;
    sema_type_origin_vec_push(&ctx->type_origins, o);
    uint64_t h = ae_hash_u32(AE_FNV1A_64_OFFSET, tid);
    (void)ae_hash_index_insert(&ctx->type_origin_index, h, &tid, idx, type_origin_eq_tid, ctx, NULL);
}

SemaSymbol *sema_type_origin_sym(const SemaContext *ctx, SemanticTypeId tid, uint32_t *out_ginst) {
    if (out_ginst != NULL) *out_ginst = UINT32_MAX;
    if (sema_tid_is_symbolic(tid)) {
        const SemaSymType *st = sema_get_sym_type(ctx, tid);
        if (st != NULL && st->kind == SEMA_SYMTYPE_GENERIC_APP) {
            return st->data.generic_app.template_sym;
        }
        return NULL;
    }
    uint64_t h = ae_hash_u32(AE_FNV1A_64_OFFSET, tid);
    uint32_t idx = ae_hash_index_find(&ctx->type_origin_index, h, &tid, type_origin_eq_tid, ctx);
    if (idx != AE_HASH_INDEX_EMPTY) {
        if (out_ginst != NULL) *out_ginst = ctx->type_origins.data[idx].generic_inst_index;
        return ctx->type_origins.data[idx].sym;
    }
    return NULL;
}

bool sema_type_is_integer(const SemaContext *ctx, SemanticTypeId tid) {
    const SemanticType *t = sema_get_type(ctx, tid);
    if (t == NULL) return false;
    return t->kind >= SEMANTIC_TYPE_I8 && t->kind <= SEMANTIC_TYPE_USIZE;
}

bool sema_type_is_signed_int(const SemaContext *ctx, SemanticTypeId tid) {
    const SemanticType *t = sema_get_type(ctx, tid);
    if (t == NULL) return false;
    return t->kind >= SEMANTIC_TYPE_I8 && t->kind <= SEMANTIC_TYPE_ISIZE;
}

bool sema_type_is_unsigned_int(const SemaContext *ctx, SemanticTypeId tid) {
    const SemanticType *t = sema_get_type(ctx, tid);
    if (t == NULL) return false;
    return t->kind >= SEMANTIC_TYPE_U8 && t->kind <= SEMANTIC_TYPE_USIZE;
}

bool sema_type_is_float(const SemaContext *ctx, SemanticTypeId tid) {
    const SemanticType *t = sema_get_type(ctx, tid);
    if (t == NULL) return false;
    return t->kind == SEMANTIC_TYPE_F32 || t->kind == SEMANTIC_TYPE_F64;
}

bool sema_type_is_scalar(const SemaContext *ctx, SemanticTypeId tid) {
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
    case SEMANTIC_TYPE_FUNCTION:
        return true;
    default:
        return false;
    }
}

bool sema_type_is_ref(const SemaContext *ctx, SemanticTypeId tid) {
    const SemanticType *t = sema_get_type(ctx, tid);
    if (t == NULL) return false;
    return t->kind == SEMANTIC_TYPE_REFERENCE || t->kind == SEMANTIC_TYPE_FUNCTION;
}

bool sema_type_is_complete(const SemaContext *ctx, SemanticTypeId tid) {
    if (!sema_tid_is_valid(tid)) return false;
    if (sema_tid_is_symbolic(tid)) {
        const SemaSymType *st = sema_get_sym_type(ctx, tid);
        if (st == NULL) return false;
        if (st->kind == SEMA_SYMTYPE_GENERIC_APP) {
            const SyntaxNode *d = st->data.generic_app.template_sym->ast_decl;
            if (d->kind == SYNTAX_KIND_STRUCT_DECL) {
                return ((const SyntaxStructDecl *)d)->has_body ||
                       st->data.generic_app.template_sym->anns.is_intrinsic;
            }
            return true;
        }
        return true; /* Type params, symbolic arrays, refs, funcs are complete */
    }
    const SemanticType *t = sema_get_type(ctx, tid);
    return t != NULL && t->is_complete;
}

uint64_t sema_type_int_bit_width(const SemaContext *ctx, SemanticTypeId tid) {
    const SemanticType *t = sema_get_type(ctx, tid);
    if (t == NULL) return 0;
    if (t->kind == SEMANTIC_TYPE_ENUM) {
        return sema_type_int_bit_width(ctx, t->data.enum_info.underlying_type_id);
    }
    switch (t->kind) {
    case SEMANTIC_TYPE_I8:
    case SEMANTIC_TYPE_U8:
        return 8u;
    case SEMANTIC_TYPE_I16:
    case SEMANTIC_TYPE_U16:
        return 16u;
    case SEMANTIC_TYPE_I32:
    case SEMANTIC_TYPE_U32:
        return 32u;
    case SEMANTIC_TYPE_I64:
    case SEMANTIC_TYPE_U64:
        return 64u;
    case SEMANTIC_TYPE_ISIZE:
    case SEMANTIC_TYPE_USIZE:
        return (uint64_t)ctx->target.pointer_size * 8u;
    default:
        return 0u;
    }
}

uint64_t sema_type_int_mask(const SemaContext *ctx, SemanticTypeId tid) {
    uint64_t w = sema_type_int_bit_width(ctx, tid);
    if (w >= 64u) return UINT64_MAX;
    if (w == 0u) return 0u;
    return (UINT64_C(1) << w) - 1u;
}

bool sema_ref_can_narrow(SyntaxReferenceModifier from, SyntaxReferenceModifier to) {
    if (from == to) return true;
    if (from == SYNTAX_REFERENCE_MODIFIER_READWRITE) return true;
    if (to == SYNTAX_REFERENCE_MODIFIER_NOACCESS) return true;
    return false;
}

static bool unpack_ref_type(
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

static bool unpack_array_type(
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

static bool unpack_func_type(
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

static bool unpack_generic_nominal(
    const SemaContext *ctx,
    SemanticTypeId tid,
    SemaSymbol **out_sym,
    const SemaGenericArg **out_args,
    size_t *out_count
) {
    if (sema_tid_is_symbolic(tid)) {
        const SemaSymType *st = sema_get_sym_type(ctx, tid);
        if (st != NULL && st->kind == SEMA_SYMTYPE_GENERIC_APP) {
            *out_sym = st->data.generic_app.template_sym;
            *out_args = st->data.generic_app.args;
            *out_count = st->data.generic_app.arg_count;
            return true;
        }
        return false;
    }
    uint32_t gidx = UINT32_MAX;
    SemaSymbol *sym = sema_type_origin_sym(ctx, tid, &gidx);
    if (sym != NULL && gidx != UINT32_MAX) {
        const SemaGenericTypeInst *inst = &ctx->gtype_insts.data[gidx];
        *out_sym = sym;
        *out_args = inst->args;
        *out_count = inst->arg_count;
        return true;
    }
    return false;
}

bool sema_types_equal(const SemaContext *ctx, SemanticTypeId a, SemanticTypeId b, bool def_mode) {
    if (!sema_tid_is_valid(a) || !sema_tid_is_valid(b)) return false;
    if (a == b) return true;
    if (!def_mode && !sema_tid_is_symbolic(a) && !sema_tid_is_symbolic(b)) {
        return false;
    }

    /* Reference */
    SyntaxReferenceModifier ma, mb;
    SemanticTypeId pa, pb;
    if (unpack_ref_type(ctx, a, &ma, &pa) && unpack_ref_type(ctx, b, &mb, &pb)) {
        return ma == mb && sema_types_equal(ctx, pa, pb, def_mode);
    }

    /* Array (A5: if at least one length is dependent in def_mode, match element type) */
    SemanticTypeId ea, eb;
    bool hla, hlb;
    uint64_t la, lb;
    if (unpack_array_type(ctx, a, &ea, &hla, &la) && unpack_array_type(ctx, b, &eb, &hlb, &lb)) {
        if (!sema_types_equal(ctx, ea, eb, def_mode)) return false;
        if (hla && hlb) return la == lb;
        return def_mode;
    }

    /* Function */
    const SemanticTypeId *fpa, *fpb;
    size_t fpca, fpcb;
    SemanticCallConv cca, ccb;
    SemanticReturnKind rka, rkb;
    SemanticTypeId rta, rtb;
    if (unpack_func_type(ctx, a, &fpa, &fpca, &cca, &rka, &rta) &&
        unpack_func_type(ctx, b, &fpb, &fpcb, &ccb, &rkb, &rtb)) {
        if (cca != ccb || rka != rkb || fpca != fpcb) return false;
        for (size_t i = 0; i < fpca; ++i) {
            if (!sema_types_equal(ctx, fpa[i], fpb[i], def_mode)) return false;
        }
        if (rka == SEMANTIC_RETURN_VALUE) {
            return sema_types_equal(ctx, rta, rtb, def_mode);
        }
        return true;
    }

    /* Generic nominal (A5: dependent const generic arg deferred in def_mode) */
    SemaSymbol *sa, *sb;
    const SemaGenericArg *gaa, *gab;
    size_t gca, gcb;
    if (unpack_generic_nominal(ctx, a, &sa, &gaa, &gca) &&
        unpack_generic_nominal(ctx, b, &sb, &gab, &gcb)) {
        if (sa != sb || gca != gcb) return false;
        for (size_t i = 0; i < gca; ++i) {
            if (gaa[i].is_const != gab[i].is_const) return false;
            if (gaa[i].is_const) {
                if (!gaa[i].is_dependent && !gab[i].is_dependent) {
                    if (gaa[i].const_usize != gab[i].const_usize) return false;
                } else if (!def_mode) {
                    return false;
                }
            } else {
                if (!sema_types_equal(ctx, gaa[i].type_id, gab[i].type_id, def_mode)) return false;
            }
        }
        return true;
    }

    /* Symbolic type param */
    if (sema_tid_is_symbolic(a) && sema_tid_is_symbolic(b)) {
        const SemaSymType *sta = sema_get_sym_type(ctx, a);
        const SemaSymType *stb = sema_get_sym_type(ctx, b);
        if (sta != NULL && stb != NULL &&
            sta->kind == SEMA_SYMTYPE_PARAM && stb->kind == SEMA_SYMTYPE_PARAM) {
            return sta->data.param.owner_decl == stb->data.param.owner_decl &&
                   sta->data.param.param_index == stb->data.param.param_index;
        }
    }

    return false;
}

bool sema_type_assignable(const SemaContext *ctx, SemanticTypeId src, SemanticTypeId dst, bool def_mode) {
    if (sema_types_equal(ctx, src, dst, def_mode)) return true;
    SyntaxReferenceModifier msrc, mdst;
    SemanticTypeId psrc, pdst;
    if (unpack_ref_type(ctx, src, &msrc, &psrc) && unpack_ref_type(ctx, dst, &mdst, &pdst)) {
        return sema_ref_can_narrow(msrc, mdst) && sema_types_equal(ctx, psrc, pdst, def_mode);
    }
    return false;
}

static uint64_t hash_sym_type(const SemaSymType *st) {
    uint64_t h = ae_hash_u32(AE_FNV1A_64_OFFSET, (uint32_t)st->kind);
    switch (st->kind) {
    case SEMA_SYMTYPE_PARAM:
        h = ae_hash_ptr(h, st->data.param.owner_decl);
        h = ae_hash_u32(h, st->data.param.param_index);
        break;
    case SEMA_SYMTYPE_GENERIC_APP:
        h = ae_hash_ptr(h, st->data.generic_app.template_sym);
        h = ae_hash_u64(h, (uint64_t)st->data.generic_app.arg_count);
        for (size_t i = 0; i < st->data.generic_app.arg_count; ++i) {
            const SemaGenericArg *a = &st->data.generic_app.args[i];
            if (!a->is_const) {
                h = ae_hash_u32(h, 0u);
                h = ae_hash_u32(h, a->type_id);
            } else if (!a->is_dependent) {
                h = ae_hash_u32(h, 1u);
                h = ae_hash_u64(h, a->const_usize);
            } else {
                h = ae_hash_u32(h, 2u);
                h = ae_hash_ptr(h, a->const_expr);
            }
        }
        break;
    case SEMA_SYMTYPE_ARRAY:
        h = ae_hash_u32(h, st->data.array_info.elem_tid);
        h = ae_hash_u32(h, st->data.array_info.has_concrete_len ? 1u : 0u);
        if (st->data.array_info.has_concrete_len) {
            h = ae_hash_u64(h, st->data.array_info.concrete_len);
        } else {
            h = ae_hash_ptr(h, st->data.array_info.len_expr);
        }
        break;
    case SEMA_SYMTYPE_REFERENCE:
        h = ae_hash_u32(h, (uint32_t)st->data.ref_info.modifier);
        h = ae_hash_u32(h, st->data.ref_info.pointee_tid);
        break;
    case SEMA_SYMTYPE_FUNCTION:
        h = ae_hash_u32(h, (uint32_t)st->data.func_info.call_conv);
        h = ae_hash_u32(h, (uint32_t)st->data.func_info.return_kind);
        h = ae_hash_u32(h, st->data.func_info.ret_tid);
        h = ae_hash_u64(h, (uint64_t)st->data.func_info.param_count);
        for (size_t i = 0; i < st->data.func_info.param_count; ++i) {
            h = ae_hash_u32(h, st->data.func_info.param_tids[i]);
        }
        break;
    }
    return h;
}

static bool sym_type_eq(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const SemaContext *ctx = (const SemaContext *)eq_ctx;
    const SemaSymType *a = &ctx->sym_types.data[existing_idx];
    const SemaSymType *b = (const SemaSymType *)key;
    if (a->kind != b->kind) return false;
    switch (a->kind) {
    case SEMA_SYMTYPE_PARAM:
        return a->data.param.owner_decl == b->data.param.owner_decl &&
               a->data.param.param_index == b->data.param.param_index;
    case SEMA_SYMTYPE_GENERIC_APP:
        if (a->data.generic_app.template_sym != b->data.generic_app.template_sym ||
            a->data.generic_app.arg_count != b->data.generic_app.arg_count) {
            return false;
        }
        for (size_t i = 0; i < a->data.generic_app.arg_count; ++i) {
            const SemaGenericArg *ga = &a->data.generic_app.args[i];
            const SemaGenericArg *gb = &b->data.generic_app.args[i];
            if (ga->is_const != gb->is_const) return false;
            if (!ga->is_const) {
                if (ga->type_id != gb->type_id) return false;
            } else {
                if (ga->is_dependent != gb->is_dependent) return false;
                if (ga->is_dependent) {
                    if (ga->const_expr != gb->const_expr) return false;
                } else {
                    if (ga->const_usize != gb->const_usize) return false;
                }
            }
        }
        return true;
    case SEMA_SYMTYPE_ARRAY:
        if (a->data.array_info.elem_tid != b->data.array_info.elem_tid ||
            a->data.array_info.has_concrete_len != b->data.array_info.has_concrete_len) {
            return false;
        }
        if (a->data.array_info.has_concrete_len) {
            return a->data.array_info.concrete_len == b->data.array_info.concrete_len;
        }
        return a->data.array_info.len_expr == b->data.array_info.len_expr;
    case SEMA_SYMTYPE_REFERENCE:
        return a->data.ref_info.modifier == b->data.ref_info.modifier &&
               a->data.ref_info.pointee_tid == b->data.ref_info.pointee_tid;
    case SEMA_SYMTYPE_FUNCTION:
        if (a->data.func_info.call_conv != b->data.func_info.call_conv ||
            a->data.func_info.return_kind != b->data.func_info.return_kind ||
            a->data.func_info.ret_tid != b->data.func_info.ret_tid ||
            a->data.func_info.param_count != b->data.func_info.param_count) {
            return false;
        }
        for (size_t i = 0; i < a->data.func_info.param_count; ++i) {
            if (a->data.func_info.param_tids[i] != b->data.func_info.param_tids[i]) return false;
        }
        return true;
    }
    return false;
}

typedef struct SemaTypeInternKey {
    SemanticTypeKind kind;
    union {
        struct {
            SyntaxReferenceModifier modifier;
            SemanticTypeId pointee;
        } ref_info;
        struct {
            SemanticTypeId elem_tid;
            uint64_t length;
        } array_info;
        struct {
            const SemanticTypeId *params;
            size_t param_count;
            SemanticCallConv cc;
            SemanticReturnKind ret_kind;
            SemanticTypeId ret_tid;
        } func_info;
    } data;
} SemaTypeInternKey;

static uint64_t hash_type_intern_key(const SemaTypeInternKey *k) {
    uint64_t h = ae_hash_u32(AE_FNV1A_64_OFFSET, (uint32_t)k->kind);
    if (k->kind == SEMANTIC_TYPE_REFERENCE) {
        h = ae_hash_u32(h, (uint32_t)k->data.ref_info.modifier);
        h = ae_hash_u32(h, k->data.ref_info.pointee);
    } else if (k->kind == SEMANTIC_TYPE_ARRAY) {
        h = ae_hash_u32(h, k->data.array_info.elem_tid);
        h = ae_hash_u64(h, k->data.array_info.length);
    } else if (k->kind == SEMANTIC_TYPE_FUNCTION) {
        h = ae_hash_u32(h, (uint32_t)k->data.func_info.cc);
        h = ae_hash_u32(h, (uint32_t)k->data.func_info.ret_kind);
        h = ae_hash_u32(h, k->data.func_info.ret_tid);
        h = ae_hash_u64(h, (uint64_t)k->data.func_info.param_count);
        for (size_t i = 0; i < k->data.func_info.param_count; ++i) {
            h = ae_hash_u32(h, k->data.func_info.params[i]);
        }
    }
    return h;
}

static bool type_intern_eq(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const SemaContext *ctx = (const SemaContext *)eq_ctx;
    const SemanticType *t = &ctx->types.data[existing_idx];
    const SemaTypeInternKey *k = (const SemaTypeInternKey *)key;
    if (t->kind != k->kind) return false;
    if (k->kind == SEMANTIC_TYPE_REFERENCE) {
        return t->data.ref_info.modifier == k->data.ref_info.modifier &&
               t->data.ref_info.pointee_type_id == k->data.ref_info.pointee;
    }
    if (k->kind == SEMANTIC_TYPE_ARRAY) {
        return t->data.array_info.element_type_id == k->data.array_info.elem_tid &&
               t->data.array_info.length == k->data.array_info.length;
    }
    if (k->kind == SEMANTIC_TYPE_FUNCTION) {
        if (t->data.func_info.call_conv != k->data.func_info.cc ||
            t->data.func_info.return_kind != k->data.func_info.ret_kind ||
            t->data.func_info.return_type_id != k->data.func_info.ret_tid ||
            t->data.func_info.parameter_types.count != k->data.func_info.param_count) {
            return false;
        }
        for (size_t i = 0; i < k->data.func_info.param_count; ++i) {
            if (t->data.func_info.parameter_types.data[i] != k->data.func_info.params[i]) return false;
        }
        return true;
    }
    return false;
}

SemanticTypeId sema_intern_sym_param(
    SemaContext *ctx,
    StringView name,
    uint32_t param_index,
    const SyntaxNode *owner_decl
) {
    SemaSymType st;
    memset(&st, 0, sizeof(st));
    st.kind = SEMA_SYMTYPE_PARAM;
    st.data.param.name = name;
    st.data.param.param_index = param_index;
    st.data.param.owner_decl = owner_decl;
    uint64_t h = hash_sym_type(&st);
    uint32_t found = ae_hash_index_find(&ctx->sym_type_index, h, &st, sym_type_eq, ctx);
    if (found != AE_HASH_INDEX_EMPTY) {
        return sema_make_sym_tid(found);
    }
    uint32_t idx = (uint32_t)ctx->sym_types.count;
    sema_symtype_vec_push(&ctx->sym_types, st);
    ae_hash_index_insert_unique(&ctx->sym_type_index, h, idx);
    return sema_make_sym_tid(idx);
}

SemanticTypeId sema_intern_sym_generic_app(
    SemaContext *ctx,
    SemaSymbol *template_sym,
    const SemaGenericArg *args,
    size_t arg_count
) {
    SemaSymType key;
    memset(&key, 0, sizeof(key));
    key.kind = SEMA_SYMTYPE_GENERIC_APP;
    key.data.generic_app.template_sym = template_sym;
    key.data.generic_app.args = args;
    key.data.generic_app.arg_count = arg_count;
    uint64_t h = hash_sym_type(&key);
    uint32_t found = ae_hash_index_find(&ctx->sym_type_index, h, &key, sym_type_eq, ctx);
    if (found != AE_HASH_INDEX_EMPTY) {
        return sema_make_sym_tid(found);
    }
    SemaGenericArg *copied = NULL;
    if (arg_count > 0) {
        copied = (SemaGenericArg *)ae_arena_alloc(ctx->scratch, arg_count * sizeof(SemaGenericArg), _Alignof(SemaGenericArg));
        memcpy(copied, args, arg_count * sizeof(SemaGenericArg));
    }
    key.data.generic_app.args = copied;
    uint32_t idx = (uint32_t)ctx->sym_types.count;
    sema_symtype_vec_push(&ctx->sym_types, key);
    ae_hash_index_insert_unique(&ctx->sym_type_index, h, idx);
    return sema_make_sym_tid(idx);
}

SemanticTypeId sema_intern_sym_array(
    SemaContext *ctx,
    SemanticTypeId elem_tid,
    const SyntaxNode *len_expr
) {
    SemaSymType st;
    memset(&st, 0, sizeof(st));
    st.kind = SEMA_SYMTYPE_ARRAY;
    st.data.array_info.elem_tid = elem_tid;
    st.data.array_info.has_concrete_len = false;
    st.data.array_info.concrete_len = 0;
    st.data.array_info.len_expr = len_expr;
    uint64_t h = hash_sym_type(&st);
    uint32_t found = ae_hash_index_find(&ctx->sym_type_index, h, &st, sym_type_eq, ctx);
    if (found != AE_HASH_INDEX_EMPTY) {
        return sema_make_sym_tid(found);
    }
    uint32_t idx = (uint32_t)ctx->sym_types.count;
    sema_symtype_vec_push(&ctx->sym_types, st);
    ae_hash_index_insert_unique(&ctx->sym_type_index, h, idx);
    return sema_make_sym_tid(idx);
}

SemanticTypeId sema_intern_ref(
    SemaContext *ctx,
    SyntaxReferenceModifier mod,
    SemanticTypeId pointee
) {
    if (!sema_tid_is_valid(pointee)) return SEMANTIC_INVALID_ID;
    if (sema_tid_is_symbolic(pointee)) {
        SemaSymType st;
        memset(&st, 0, sizeof(st));
        st.kind = SEMA_SYMTYPE_REFERENCE;
        st.data.ref_info.modifier = mod;
        st.data.ref_info.pointee_tid = pointee;
        uint64_t h = hash_sym_type(&st);
        uint32_t found = ae_hash_index_find(&ctx->sym_type_index, h, &st, sym_type_eq, ctx);
        if (found != AE_HASH_INDEX_EMPTY) {
            return sema_make_sym_tid(found);
        }
        uint32_t idx = (uint32_t)ctx->sym_types.count;
        sema_symtype_vec_push(&ctx->sym_types, st);
        ae_hash_index_insert_unique(&ctx->sym_type_index, h, idx);
        return sema_make_sym_tid(idx);
    }

    SemaTypeInternKey key;
    memset(&key, 0, sizeof(key));
    key.kind = SEMANTIC_TYPE_REFERENCE;
    key.data.ref_info.modifier = mod;
    key.data.ref_info.pointee = pointee;
    uint64_t h = hash_type_intern_key(&key);
    uint32_t found = ae_hash_index_find(&ctx->type_intern_index, h, &key, type_intern_eq, ctx);
    if (found != AE_HASH_INDEX_EMPTY) {
        return ctx->types.data[found].id;
    }

    SemanticType t;
    memset(&t, 0, sizeof(t));
    t.id = (SemanticTypeId)ctx->types.count;
    t.kind = SEMANTIC_TYPE_REFERENCE;
    t.size = ctx->target.pointer_size;
    t.align = ctx->target.pointer_align;
    t.is_complete = true;
    t.data.ref_info.modifier = mod;
    t.data.ref_info.pointee_type_id = pointee;
    const SemanticType *pt = sema_get_type(ctx, pointee);
    const char *mp = "";
    if (mod == SYNTAX_REFERENCE_MODIFIER_READONLY) mp = "readonly ";
    else if (mod == SYNTAX_REFERENCE_MODIFIER_WRITEONLY) mp = "writeonly ";
    else if (mod == SYNTAX_REFERENCE_MODIFIER_NOACCESS) mp = "noaccess ";
    t.debug_name = sema_arena_printf(
        ctx->result_arena,
        "&%s%.*s",
        mp,
        (int)(pt != NULL ? pt->debug_name.length : 1),
        pt != NULL ? (const char *)pt->debug_name.data : "?"
    );
    sema_type_vec_push(&ctx->types, t);
    ae_hash_index_insert_unique(&ctx->type_intern_index, h, (uint32_t)t.id);
    return t.id;
}

SemanticTypeId sema_intern_array(
    SemaContext *ctx,
    SemanticTypeId elem_tid,
    uint64_t length,
    const Source *src,
    uint32_t project_id,
    uint32_t unit_index,
    Span span
) {
    if (!sema_tid_is_valid(elem_tid)) return SEMANTIC_INVALID_ID;
    if (length == 0u) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ARRAY_LENGTH, project_id, unit_index, src, span);
        return SEMANTIC_INVALID_ID;
    }
    if (sema_tid_is_symbolic(elem_tid)) {
        SemaSymType st;
        memset(&st, 0, sizeof(st));
        st.kind = SEMA_SYMTYPE_ARRAY;
        st.data.array_info.elem_tid = elem_tid;
        st.data.array_info.has_concrete_len = true;
        st.data.array_info.concrete_len = length;
        uint64_t h = hash_sym_type(&st);
        uint32_t found = ae_hash_index_find(&ctx->sym_type_index, h, &st, sym_type_eq, ctx);
        if (found != AE_HASH_INDEX_EMPTY) {
            return sema_make_sym_tid(found);
        }
        uint32_t idx = (uint32_t)ctx->sym_types.count;
        sema_symtype_vec_push(&ctx->sym_types, st);
        ae_hash_index_insert_unique(&ctx->sym_type_index, h, idx);
        return sema_make_sym_tid(idx);
    }

    const SemanticType *et = sema_get_type(ctx, elem_tid);
    if (et == NULL || !et->is_complete) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, project_id, unit_index, src, span);
        return SEMANTIC_INVALID_ID;
    }

    /* Ensure concrete element layout is computed if it is a nominal type */
    if (et->size == 0u) {
        uint32_t gidx = UINT32_MAX;
        SemaSymbol *esym = sema_type_origin_sym(ctx, elem_tid, &gidx);
        if (esym != NULL) {
            bool ok = (gidx == UINT32_MAX)
                          ? sema_compute_non_generic_type_layout(ctx, esym)
                          : sema_compute_generic_inst_layout(ctx, gidx, project_id, unit_index, src, span);
            if (!ok) return SEMANTIC_INVALID_ID;
        }
        et = sema_get_type(ctx, elem_tid);
        if (et == NULL || et->size == 0u) return SEMANTIC_INVALID_ID;
    }

    if (length > ctx->target.max_type_size / et->size) {
        sema_emit_error(ctx, SEMANTIC_ERROR_LAYOUT_SIZE_OVERFLOW, project_id, unit_index, src, span);
        return SEMANTIC_INVALID_ID;
    }
    uint64_t total_size = length * et->size;

    SemaTypeInternKey key;
    memset(&key, 0, sizeof(key));
    key.kind = SEMANTIC_TYPE_ARRAY;
    key.data.array_info.elem_tid = elem_tid;
    key.data.array_info.length = length;
    uint64_t h = hash_type_intern_key(&key);
    uint32_t found = ae_hash_index_find(&ctx->type_intern_index, h, &key, type_intern_eq, ctx);
    if (found != AE_HASH_INDEX_EMPTY) {
        return ctx->types.data[found].id;
    }

    SemanticType t;
    memset(&t, 0, sizeof(t));
    t.id = (SemanticTypeId)ctx->types.count;
    t.kind = SEMANTIC_TYPE_ARRAY;
    t.size = total_size;
    t.align = et->align;
    t.is_complete = true;
    t.data.array_info.element_type_id = elem_tid;
    t.data.array_info.length = length;
    t.debug_name = sema_arena_printf(
        ctx->result_arena,
        "[%llu]%.*s",
        (unsigned long long)length,
        (int)et->debug_name.length,
        et->debug_name.data
    );
    sema_type_vec_push(&ctx->types, t);
    ae_hash_index_insert_unique(&ctx->type_intern_index, h, (uint32_t)t.id);
    return t.id;
}

SemanticTypeId sema_intern_func(
    SemaContext *ctx,
    const SemanticTypeId *params,
    size_t param_count,
    SemanticCallConv cc,
    SemanticReturnKind ret_kind,
    SemanticTypeId ret_tid
) {
    bool any_sym = (ret_kind == SEMANTIC_RETURN_VALUE && sema_tid_is_symbolic(ret_tid));
    for (size_t i = 0; i < param_count; ++i) {
        if (!sema_tid_is_valid(params[i])) return SEMANTIC_INVALID_ID;
        if (sema_tid_is_symbolic(params[i])) any_sym = true;
    }
    if (ret_kind == SEMANTIC_RETURN_VALUE && !sema_tid_is_valid(ret_tid)) {
        return SEMANTIC_INVALID_ID;
    }
    if (ret_kind != SEMANTIC_RETURN_VALUE) {
        ret_tid = SEMANTIC_INVALID_ID;
    }

    if (any_sym) {
        SemaSymType key;
        memset(&key, 0, sizeof(key));
        key.kind = SEMA_SYMTYPE_FUNCTION;
        key.data.func_info.param_tids = params;
        key.data.func_info.param_count = param_count;
        key.data.func_info.call_conv = cc;
        key.data.func_info.return_kind = ret_kind;
        key.data.func_info.ret_tid = ret_tid;
        uint64_t h = hash_sym_type(&key);
        uint32_t found = ae_hash_index_find(&ctx->sym_type_index, h, &key, sym_type_eq, ctx);
        if (found != AE_HASH_INDEX_EMPTY) {
            return sema_make_sym_tid(found);
        }
        SemanticTypeId *cp = NULL;
        if (param_count > 0) {
            cp = (SemanticTypeId *)ae_arena_alloc(ctx->scratch, param_count * sizeof(SemanticTypeId), _Alignof(SemanticTypeId));
            memcpy(cp, params, param_count * sizeof(SemanticTypeId));
        }
        key.data.func_info.param_tids = cp;
        uint32_t idx = (uint32_t)ctx->sym_types.count;
        sema_symtype_vec_push(&ctx->sym_types, key);
        ae_hash_index_insert_unique(&ctx->sym_type_index, h, idx);
        return sema_make_sym_tid(idx);
    }

    SemaTypeInternKey key;
    memset(&key, 0, sizeof(key));
    key.kind = SEMANTIC_TYPE_FUNCTION;
    key.data.func_info.params = params;
    key.data.func_info.param_count = param_count;
    key.data.func_info.cc = cc;
    key.data.func_info.ret_kind = ret_kind;
    key.data.func_info.ret_tid = ret_tid;
    uint64_t h = hash_type_intern_key(&key);
    uint32_t found = ae_hash_index_find(&ctx->type_intern_index, h, &key, type_intern_eq, ctx);
    if (found != AE_HASH_INDEX_EMPTY) {
        return ctx->types.data[found].id;
    }

    SemanticTypeIdSlice pslice = {NULL, 0};
    if (param_count > 0) {
        SemanticTypeIdSlice tmp = ae_semantic_type_id_slice_make(params, param_count);
        pslice = ae_semantic_type_id_slice_clone(ctx->result_arena, tmp);
    }
    SemanticType t;
    memset(&t, 0, sizeof(t));
    t.id = (SemanticTypeId)ctx->types.count;
    t.kind = SEMANTIC_TYPE_FUNCTION;
    t.size = ctx->target.pointer_size;
    t.align = ctx->target.pointer_align;
    t.is_complete = true;
    t.data.func_info.parameter_types = pslice;
    t.data.func_info.call_conv = cc;
    t.data.func_info.return_kind = ret_kind;
    t.data.func_info.return_type_id = ret_tid;
    t.debug_name = AE_STRING_VIEW_LIT("&func(...)");
    sema_type_vec_push(&ctx->types, t);
    ae_hash_index_insert_unique(&ctx->type_intern_index, h, (uint32_t)t.id);
    return t.id;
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
                ctx, project_id, ns, fn_ctx, first->identifier->value,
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

    if (node->kind == SYNTAX_KIND_ARRAY_TYPE) {
        const SyntaxArrayType *at = (const SyntaxArrayType *)node;
        SemanticTypeId elem = sema_resolve_type(
            ctx, project_id, unit_index, ns, source, at->element_type, false, subst, fn_ctx
        );
        if (!sema_tid_is_valid(elem)) return SEMANTIC_INVALID_ID;
        bool is_dep = false;
        uint64_t len = 0;
        bool def_mode = (fn_ctx != NULL && fn_ctx->is_def_check) || (subst != NULL && sema_tid_is_symbolic(elem));
        /* Check if subst has any symbolic entry */
        if (!def_mode && subst != NULL) {
            for (size_t i = 0; i < subst->count; ++i) {
                if ((subst->args[i].is_const && subst->args[i].is_dependent) ||
                    (!subst->args[i].is_const && sema_tid_is_symbolic(subst->args[i].type_id))) {
                    def_mode = true;
                    break;
                }
            }
        }
        if (!sema_eval_usize_const(
                ctx, project_id, unit_index, ns, source, at->length, subst, fn_ctx,
                &len, def_mode ? &is_dep : NULL
            )) {
            return SEMANTIC_INVALID_ID;
        }
        if (is_dep) {
            return sema_intern_sym_array(ctx, elem, at->length);
        }
        return sema_intern_array(ctx, elem, len, source, project_id, unit_index, node->span);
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

static bool ensure_concrete_layout(
    SemaContext *ctx,
    SemanticTypeId tid,
    uint32_t use_project_id,
    uint32_t use_unit_index,
    const Source *use_source,
    Span use_span
) {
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
    if (unpack_ref_type(ctx, tid, &mod, &pointee)) {
        return sema_check_public_type_exposure(ctx, project_id, unit_index, source, span, pointee);
    }

    SemanticTypeId elem;
    bool has_len;
    uint64_t len;
    if (unpack_array_type(ctx, tid, &elem, &has_len, &len)) {
        return sema_check_public_type_exposure(ctx, project_id, unit_index, source, span, elem);
    }

    const SemanticTypeId *params;
    size_t pcount;
    SemanticCallConv cc;
    SemanticReturnKind rk;
    SemanticTypeId rtid;
    if (unpack_func_type(ctx, tid, &params, &pcount, &cc, &rk, &rtid)) {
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
    if (unpack_generic_nominal(ctx, tid, &gsym, &gargs, &gcount)) {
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
            const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)sym->ast_decl;
            SemanticCallConv cc = SEMANTIC_CALL_CONV_DEFAULT;
            if (!sema_parse_call_conv(ctx, sym->project_id, sym->unit_index, sym->source, fd->calling_convention, &cc)) {
                sym->poisoned = true;
                continue;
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
                sym->poisoned = true;
                continue;
            }
            SemanticTypeId ftid = sema_intern_func(ctx, ptids, pcount, cc, rk, rtid);
            if (!sema_tid_is_valid(ftid)) {
                sym->poisoned = true;
                continue;
            }
            if (cc != SEMANTIC_CALL_CONV_DEFAULT) {
                if (!sema_check_c_abi_func_type(ctx, sym->project_id, sym->unit_index, sym->source, sym->span, ftid)) {
                    sym->poisoned = true;
                    continue;
                }
            }
            if (sym->visibility == SEMA_VIS_PUBLIC) {
                (void)sema_check_public_type_exposure(ctx, sym->project_id, sym->unit_index, sym->source, sym->span, ftid);
            }
            if (sym->anns.is_intrinsic) {
                if (fd->body != NULL || cc != SEMANTIC_CALL_CONV_DEFAULT) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, sym->project_id, sym->unit_index, sym->source, sym->span);
                    sym->poisoned = true;
                    continue;
                }
                if (!sema_classify_core_intrinsic_func(ctx, ns, NULL, sym->name, fd, &sym->intrinsic)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, sym->project_id, sym->unit_index, sym->source, sym->span);
                    sym->poisoned = true;
                    continue;
                }
            } else if (!sym->anns.is_import && fd->body == NULL) {
                sema_emit_error(ctx, SEMANTIC_ERROR_BODYLESS_DECLARATION_FORBIDDEN, sym->project_id, sym->unit_index, sym->source, sym->span);
                sym->poisoned = true;
                continue;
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
            sym->sig_resolved = true;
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
                    const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)ad->ast_decl;
                    SemanticCallConv cc = SEMANTIC_CALL_CONV_DEFAULT;
                    if (!sema_parse_call_conv(ctx, ad->project_id, ad->unit_index, ad->source, fd->calling_convention, &cc)) {
                        ad->poisoned = true;
                        continue;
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
                        ad->poisoned = true;
                        continue;
                    }
                    SemanticTypeId ftid = sema_intern_func(ctx, ptids, pcount, cc, rk, rtid);
                    if (!sema_tid_is_valid(ftid)) {
                        ad->poisoned = true;
                        continue;
                    }
                    if (cc != SEMANTIC_CALL_CONV_DEFAULT) {
                        if (!sema_check_c_abi_func_type(ctx, ad->project_id, ad->unit_index, ad->source, ad->span, ftid)) {
                            ad->poisoned = true;
                            continue;
                        }
                    }
                    if (ad->visibility == SEMA_VIS_PUBLIC) {
                        (void)sema_check_public_type_exposure(ctx, ad->project_id, ad->unit_index, ad->source, ad->span, ftid);
                    }
                    if (ad->anns.is_intrinsic) {
                        if (fd->body != NULL || cc != SEMANTIC_CALL_CONV_DEFAULT) {
                            sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, ad->project_id, ad->unit_index, ad->source, ad->span);
                            ad->poisoned = true;
                            continue;
                        }
                        if (!sema_classify_core_intrinsic_func(ctx, ns, sym, ad->name, fd, &ad->intrinsic)) {
                            sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, ad->project_id, ad->unit_index, ad->source, ad->span);
                            ad->poisoned = true;
                            continue;
                        }
                    } else if (fd->body == NULL) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_BODYLESS_DECLARATION_FORBIDDEN, ad->project_id, ad->unit_index, ad->source, ad->span);
                        ad->poisoned = true;
                        continue;
                    }

                    SemanticFunction fn;
                    memset(&fn, 0, sizeof(fn));
                    fn.id = (SemanticFunctionId)ctx->functions.count;
                    fn.project_id = ad->project_id;
                    fn.is_entry_project = (ad->project_id == ctx->entry_project_id);
                    fn.qualified_name = sema_make_qualified_name(ctx->result_arena, ns, sym, ad->name);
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
                    ad->sig_resolved = true;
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

    /* 2. Locate core special library symbols */
    SemaNamespace *core_root = ctx->projects[ctx->core_project_id].root_ns;
    ctx->core_string_sym = sema_lookup_in_ns(core_root, AE_STRING_VIEW_LIT("String"));
    ctx->core_view_sym = sema_lookup_in_ns(core_root, AE_STRING_VIEW_LIT("View"));
    ctx->core_status_sym = sema_lookup_in_ns(core_root, AE_STRING_VIEW_LIT("Status"));
    ctx->core_trap_sym = sema_lookup_in_ns(core_root, AE_STRING_VIEW_LIT("trap"));
    ctx->core_simd_sym = sema_lookup_in_ns(core_root, AE_STRING_VIEW_LIT("Simd"));
    ctx->core_simd_mask_sym = sema_lookup_in_ns(core_root, AE_STRING_VIEW_LIT("SimdMask"));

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
