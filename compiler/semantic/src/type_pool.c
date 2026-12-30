#include "sema_internal.h"

#include <string.h>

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

bool sema_unpack_ref_type(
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

bool sema_unpack_array_type(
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

bool sema_unpack_func_type(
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

bool sema_unpack_generic_nominal(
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
    if (sema_unpack_ref_type(ctx, a, &ma, &pa) && sema_unpack_ref_type(ctx, b, &mb, &pb)) {
        return ma == mb && sema_types_equal(ctx, pa, pb, def_mode);
    }

    /* Array (A5: if at least one length is dependent in def_mode, match element type) */
    SemanticTypeId ea, eb;
    bool hla, hlb;
    uint64_t la, lb;
    if (sema_unpack_array_type(ctx, a, &ea, &hla, &la) && sema_unpack_array_type(ctx, b, &eb, &hlb, &lb)) {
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
    if (sema_unpack_func_type(ctx, a, &fpa, &fpca, &cca, &rka, &rta) &&
        sema_unpack_func_type(ctx, b, &fpb, &fpcb, &ccb, &rkb, &rtb)) {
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
    if (sema_unpack_generic_nominal(ctx, a, &sa, &gaa, &gca) &&
        sema_unpack_generic_nominal(ctx, b, &sb, &gab, &gcb)) {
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
    if (sema_unpack_ref_type(ctx, src, &msrc, &psrc) && sema_unpack_ref_type(ctx, dst, &mdst, &pdst)) {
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
    if (et->size == 0u) return SEMANTIC_INVALID_ID;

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
