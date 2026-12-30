#include "sema_internal.h"

#include <stdio.h>
#include <string.h>

static bool sv_eq_lit(StringView sv, const char *lit) {
    return ae_string_view_equal(sv, ae_string_view_from_cstr(lit));
}

static bool sv_starts_with_lit(StringView sv, const char *lit) {
    return ae_string_view_starts_with(sv, ae_string_view_from_cstr(lit));
}

static SemanticMemoryOrder parse_mem_order(StringView sv) {
    if (sv_eq_lit(sv, "relaxed")) return SEMANTIC_MEMORDER_RELAXED;
    if (sv_eq_lit(sv, "acquire")) return SEMANTIC_MEMORDER_ACQUIRE;
    if (sv_eq_lit(sv, "release")) return SEMANTIC_MEMORDER_RELEASE;
    if (sv_eq_lit(sv, "acq_rel")) return SEMANTIC_MEMORDER_ACQ_REL;
    if (sv_eq_lit(sv, "seq_cst")) return SEMANTIC_MEMORDER_SEQ_CST;
    return SEMANTIC_MEMORDER_NONE;
}

static bool valid_cas_order_pair(SemanticMemoryOrder succ, SemanticMemoryOrder fail) {
    switch (succ) {
    case SEMANTIC_MEMORDER_RELAXED:
        return fail == SEMANTIC_MEMORDER_RELAXED;
    case SEMANTIC_MEMORDER_ACQUIRE:
        return fail == SEMANTIC_MEMORDER_RELAXED || fail == SEMANTIC_MEMORDER_ACQUIRE;
    case SEMANTIC_MEMORDER_RELEASE:
        return fail == SEMANTIC_MEMORDER_RELAXED;
    case SEMANTIC_MEMORDER_ACQ_REL:
        return fail == SEMANTIC_MEMORDER_RELAXED || fail == SEMANTIC_MEMORDER_ACQUIRE;
    case SEMANTIC_MEMORDER_SEQ_CST:
        return fail == SEMANTIC_MEMORDER_RELAXED || fail == SEMANTIC_MEMORDER_ACQUIRE ||
               fail == SEMANTIC_MEMORDER_SEQ_CST;
    default:
        return false;
    }
}

static bool parse_cas_order_suffix(
    StringView suffix,
    SemanticMemoryOrder *out_succ,
    SemanticMemoryOrder *out_fail
) {
    static const char *const kOrders[5] = {"relaxed", "acquire", "release", "acq_rel", "seq_cst"};
    for (size_t i = 0; i < 5; ++i) {
        size_t len = strlen(kOrders[i]);
        if (suffix.length > len + 1 &&
            memcmp(suffix.data, kOrders[i], len) == 0 &&
            suffix.data[len] == '_') {
            StringView rest = ae_string_view_make(suffix.data + len + 1, suffix.length - len - 1);
            SemanticMemoryOrder s = parse_mem_order(ae_string_view_make((const uint8_t *)kOrders[i], len));
            SemanticMemoryOrder f = parse_mem_order(rest);
            if (valid_cas_order_pair(s, f)) {
                *out_succ = s;
                *out_fail = f;
                return true;
            }
        }
    }
    return false;
}

bool sema_classify_core_intrinsic_func(
    SemaContext *ctx,
    const SemaNamespace *ns,
    const SemaSymbol *owner_type_sym,
    StringView func_name,
    const SyntaxFuncDecl *decl,
    SemanticIntrinsicInfo *out_info
) {
    memset(out_info, 0, sizeof(*out_info));
    out_info->target_type_id = SEMANTIC_INVALID_ID;
    out_info->aux_type_id = SEMANTIC_INVALID_ID;
    out_info->fallback_func_id = SEMANTIC_INVALID_ID;
    if (decl->body != NULL || decl->calling_convention != NULL) {
        return false;
    }

    /* 1. Root namespace: trap(message: String): never */
    if (ns->full_path.length == 0 && owner_type_sym == NULL) {
        if (sv_eq_lit(func_name, "trap") &&
            decl->generic_parameters.count == 0 &&
            decl->parameters.count == 1 &&
            decl->return_kind == SYNTAX_RETURN_NEVER) {
            out_info->kind = SEMANTIC_INTRINSIC_TRAP;
            return true;
        }
        return false;
    }

    /* 2. Associated intrinsic methods in root namespace */
    if (ns->full_path.length != 0 || owner_type_sym == NULL) {
        return false;
    }

    /* 2a. Memory::* and Atomic::* (non-intrinsic incomplete structs in core root) */
    if (!owner_type_sym->anns.is_intrinsic) {
        if (sv_eq_lit(owner_type_sym->name, "Memory")) {
            if (sv_eq_lit(func_name, "unaligned_load") &&
                decl->generic_parameters.count == 1 && decl->parameters.count == 1 &&
                decl->return_kind == SYNTAX_RETURN_TYPE) {
                out_info->kind = SEMANTIC_INTRINSIC_UNALIGNED_LOAD;
                return true;
            }
            if (sv_eq_lit(func_name, "unaligned_store") &&
                decl->generic_parameters.count == 1 && decl->parameters.count == 2 &&
                decl->return_kind == SYNTAX_RETURN_NONE) {
                out_info->kind = SEMANTIC_INTRINSIC_UNALIGNED_STORE;
                return true;
            }
            if (sv_eq_lit(func_name, "volatile_load") &&
                decl->generic_parameters.count == 1 && decl->parameters.count == 1 &&
                decl->return_kind == SYNTAX_RETURN_TYPE) {
                out_info->kind = SEMANTIC_INTRINSIC_VOLATILE_LOAD;
                return true;
            }
            if (sv_eq_lit(func_name, "volatile_store") &&
                decl->generic_parameters.count == 1 && decl->parameters.count == 2 &&
                decl->return_kind == SYNTAX_RETURN_NONE) {
                out_info->kind = SEMANTIC_INTRINSIC_VOLATILE_STORE;
                return true;
            }
            if (sv_eq_lit(func_name, "copy_bytes") &&
                decl->generic_parameters.count == 0 && decl->parameters.count == 3 &&
                decl->return_kind == SYNTAX_RETURN_NONE) {
                out_info->kind = SEMANTIC_INTRINSIC_COPY_BYTES;
                return true;
            }
            if (sv_eq_lit(func_name, "move_bytes") &&
                decl->generic_parameters.count == 0 && decl->parameters.count == 3 &&
                decl->return_kind == SYNTAX_RETURN_NONE) {
                out_info->kind = SEMANTIC_INTRINSIC_MOVE_BYTES;
                return true;
            }
            if (sv_eq_lit(func_name, "fill_bytes") &&
                decl->generic_parameters.count == 0 && decl->parameters.count == 3 &&
                decl->return_kind == SYNTAX_RETURN_NONE) {
                out_info->kind = SEMANTIC_INTRINSIC_FILL_BYTES;
                return true;
            }
            return false;
        }

        if (sv_eq_lit(owner_type_sym->name, "Atomic")) {
            if (decl->generic_parameters.count == 0) {
                if (sv_starts_with_lit(func_name, "fence_") &&
                    decl->parameters.count == 0 && decl->return_kind == SYNTAX_RETURN_NONE) {
                    StringView ord_sv = ae_string_view_make(func_name.data + 6, func_name.length - 6);
                    SemanticMemoryOrder ord = parse_mem_order(ord_sv);
                    if (ord == SEMANTIC_MEMORDER_ACQUIRE || ord == SEMANTIC_MEMORDER_RELEASE ||
                        ord == SEMANTIC_MEMORDER_ACQ_REL || ord == SEMANTIC_MEMORDER_SEQ_CST) {
                        out_info->kind = SEMANTIC_INTRINSIC_ATOMIC_FENCE;
                        out_info->success_order = ord;
                        return true;
                    }
                }
                if (sv_starts_with_lit(func_name, "compiler_fence_") &&
                    decl->parameters.count == 0 && decl->return_kind == SYNTAX_RETURN_NONE) {
                    StringView ord_sv = ae_string_view_make(func_name.data + 15, func_name.length - 15);
                    SemanticMemoryOrder ord = parse_mem_order(ord_sv);
                    if (ord == SEMANTIC_MEMORDER_ACQUIRE || ord == SEMANTIC_MEMORDER_RELEASE ||
                        ord == SEMANTIC_MEMORDER_ACQ_REL || ord == SEMANTIC_MEMORDER_SEQ_CST) {
                        out_info->kind = SEMANTIC_INTRINSIC_COMPILER_FENCE;
                        out_info->success_order = ord;
                        return true;
                    }
                }
                if (sv_eq_lit(func_name, "spin_loop") &&
                    decl->parameters.count == 0 && decl->return_kind == SYNTAX_RETURN_NONE) {
                    out_info->kind = SEMANTIC_INTRINSIC_ATOMIC_SPIN_LOOP;
                    return true;
                }
                return false;
            }

            if (decl->generic_parameters.count != 1) {
                return false;
            }
            if (sv_starts_with_lit(func_name, "load_") && decl->parameters.count == 1 && decl->return_kind == SYNTAX_RETURN_TYPE) {
                SemanticMemoryOrder ord = parse_mem_order(ae_string_view_make(func_name.data + 5, func_name.length - 5));
                if (ord == SEMANTIC_MEMORDER_RELAXED || ord == SEMANTIC_MEMORDER_ACQUIRE || ord == SEMANTIC_MEMORDER_SEQ_CST) {
                    out_info->kind = SEMANTIC_INTRINSIC_ATOMIC_LOAD;
                    out_info->success_order = ord;
                    return true;
                }
            } else if (sv_starts_with_lit(func_name, "store_") && decl->parameters.count == 2 && decl->return_kind == SYNTAX_RETURN_NONE) {
                SemanticMemoryOrder ord = parse_mem_order(ae_string_view_make(func_name.data + 6, func_name.length - 6));
                if (ord == SEMANTIC_MEMORDER_RELAXED || ord == SEMANTIC_MEMORDER_RELEASE || ord == SEMANTIC_MEMORDER_SEQ_CST) {
                    out_info->kind = SEMANTIC_INTRINSIC_ATOMIC_STORE;
                    out_info->success_order = ord;
                    return true;
                }
            } else if (sv_starts_with_lit(func_name, "swap_") && decl->parameters.count == 2 && decl->return_kind == SYNTAX_RETURN_TYPE) {
                SemanticMemoryOrder ord = parse_mem_order(ae_string_view_make(func_name.data + 5, func_name.length - 5));
                if (ord != SEMANTIC_MEMORDER_NONE) {
                    out_info->kind = SEMANTIC_INTRINSIC_ATOMIC_SWAP;
                    out_info->success_order = ord;
                    return true;
                }
            } else if (sv_starts_with_lit(func_name, "fetch_add_") && decl->parameters.count == 2 && decl->return_kind == SYNTAX_RETURN_TYPE) {
                SemanticMemoryOrder ord = parse_mem_order(ae_string_view_make(func_name.data + 10, func_name.length - 10));
                if (ord != SEMANTIC_MEMORDER_NONE) {
                    out_info->kind = SEMANTIC_INTRINSIC_ATOMIC_FETCH_ADD;
                    out_info->success_order = ord;
                    return true;
                }
            } else if (sv_starts_with_lit(func_name, "fetch_sub_") && decl->parameters.count == 2 && decl->return_kind == SYNTAX_RETURN_TYPE) {
                SemanticMemoryOrder ord = parse_mem_order(ae_string_view_make(func_name.data + 10, func_name.length - 10));
                if (ord != SEMANTIC_MEMORDER_NONE) {
                    out_info->kind = SEMANTIC_INTRINSIC_ATOMIC_FETCH_SUB;
                    out_info->success_order = ord;
                    return true;
                }
            } else if (sv_starts_with_lit(func_name, "fetch_and_") && decl->parameters.count == 2 && decl->return_kind == SYNTAX_RETURN_TYPE) {
                SemanticMemoryOrder ord = parse_mem_order(ae_string_view_make(func_name.data + 10, func_name.length - 10));
                if (ord != SEMANTIC_MEMORDER_NONE) {
                    out_info->kind = SEMANTIC_INTRINSIC_ATOMIC_FETCH_AND;
                    out_info->success_order = ord;
                    return true;
                }
            } else if (sv_starts_with_lit(func_name, "fetch_or_") && decl->parameters.count == 2 && decl->return_kind == SYNTAX_RETURN_TYPE) {
                SemanticMemoryOrder ord = parse_mem_order(ae_string_view_make(func_name.data + 9, func_name.length - 9));
                if (ord != SEMANTIC_MEMORDER_NONE) {
                    out_info->kind = SEMANTIC_INTRINSIC_ATOMIC_FETCH_OR;
                    out_info->success_order = ord;
                    return true;
                }
            } else if (sv_starts_with_lit(func_name, "fetch_xor_") && decl->parameters.count == 2 && decl->return_kind == SYNTAX_RETURN_TYPE) {
                SemanticMemoryOrder ord = parse_mem_order(ae_string_view_make(func_name.data + 10, func_name.length - 10));
                if (ord != SEMANTIC_MEMORDER_NONE) {
                    out_info->kind = SEMANTIC_INTRINSIC_ATOMIC_FETCH_XOR;
                    out_info->success_order = ord;
                    return true;
                }
            } else if (sv_starts_with_lit(func_name, "cas_weak_") && decl->parameters.count == 3 && decl->return_kind == SYNTAX_RETURN_TYPE) {
                SemanticMemoryOrder succ = SEMANTIC_MEMORDER_NONE, fail = SEMANTIC_MEMORDER_NONE;
                if (parse_cas_order_suffix(ae_string_view_make(func_name.data + 9, func_name.length - 9), &succ, &fail)) {
                    out_info->kind = SEMANTIC_INTRINSIC_ATOMIC_CAS_WEAK;
                    out_info->success_order = succ;
                    out_info->failure_order = fail;
                    return true;
                }
            } else if (sv_starts_with_lit(func_name, "cas_") && decl->parameters.count == 3 && decl->return_kind == SYNTAX_RETURN_TYPE) {
                SemanticMemoryOrder succ = SEMANTIC_MEMORDER_NONE, fail = SEMANTIC_MEMORDER_NONE;
                if (parse_cas_order_suffix(ae_string_view_make(func_name.data + 4, func_name.length - 4), &succ, &fail)) {
                    out_info->kind = SEMANTIC_INTRINSIC_ATOMIC_CAS;
                    out_info->success_order = succ;
                    out_info->failure_order = fail;
                    return true;
                }
            }
            return false;
        }

        if (sv_eq_lit(owner_type_sym->name, "Intrinsics")) {
            if (decl->generic_parameters.count != 0 || decl->return_kind != SYNTAX_RETURN_TYPE) {
                return false;
            }
            static const struct {
                const char *name;
                SemanticIntrinsicKind kind;
                size_t arity;
                int type_slot; /* 0=f32, 1=f64, 2=u64 */
            } kIntrOps[15] = {
                {"sqrt_f32", SEMANTIC_INTRINSIC_SQRT, 1u, 0},
                {"sqrt_f64", SEMANTIC_INTRINSIC_SQRT, 1u, 1},
                {"mul_add_f32", SEMANTIC_INTRINSIC_MUL_ADD, 3u, 0},
                {"mul_add_f64", SEMANTIC_INTRINSIC_MUL_ADD, 3u, 1},
                {"fma_f32", SEMANTIC_INTRINSIC_FMA, 3u, 0},
                {"fma_f64", SEMANTIC_INTRINSIC_FMA, 3u, 1},
                {"floor_f32", SEMANTIC_INTRINSIC_FLOOR, 1u, 0},
                {"floor_f64", SEMANTIC_INTRINSIC_FLOOR, 1u, 1},
                {"ceil_f32", SEMANTIC_INTRINSIC_CEIL, 1u, 0},
                {"ceil_f64", SEMANTIC_INTRINSIC_CEIL, 1u, 1},
                {"trunc_f32", SEMANTIC_INTRINSIC_TRUNC, 1u, 0},
                {"trunc_f64", SEMANTIC_INTRINSIC_TRUNC, 1u, 1},
                {"round_even_f32", SEMANTIC_INTRINSIC_ROUND_EVEN, 1u, 0},
                {"round_even_f64", SEMANTIC_INTRINSIC_ROUND_EVEN, 1u, 1},
                {"mul_high_u64", SEMANTIC_INTRINSIC_MUL_HIGH, 2u, 2},
            };
            for (size_t i = 0; i < 15u; ++i) {
                if (sv_eq_lit(func_name, kIntrOps[i].name) && decl->parameters.count == kIntrOps[i].arity) {
                    out_info->kind = kIntrOps[i].kind;
                    if (kIntrOps[i].type_slot == 0) out_info->target_type_id = ctx->core_types.type_f32;
                    else if (kIntrOps[i].type_slot == 1) out_info->target_type_id = ctx->core_types.type_f64;
                    else out_info->target_type_id = ctx->core_types.type_u64;
                    return true;
                }
            }
            return false;
        }

        return false;
    }

    /* 2b. Generic Simd$[T, N] and SimdMask$[T, N] intrinsics */
    if (owner_type_sym == ctx->core_simd_sym) {
        size_t gp = decl->generic_parameters.count;
        size_t pc = decl->parameters.count;
        SyntaxReturnKind rk = decl->return_kind;
        if (gp == 0u) {
            if (sv_eq_lit(func_name, "splat") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_SPLAT; return true; }
            if (sv_eq_lit(func_name, "from_array") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_FROM_ARRAY; return true; }
            if (sv_eq_lit(func_name, "to_array") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_TO_ARRAY; return true; }
            if (sv_eq_lit(func_name, "load") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_LOAD; return true; }
            if (sv_eq_lit(func_name, "unaligned_load") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_UNALIGNED_LOAD; return true; }
            if (sv_eq_lit(func_name, "store") && pc == 2u && rk == SYNTAX_RETURN_NONE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_STORE; return true; }
            if (sv_eq_lit(func_name, "unaligned_store") && pc == 2u && rk == SYNTAX_RETURN_NONE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_UNALIGNED_STORE; return true; }
            if (sv_eq_lit(func_name, "extract") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_EXTRACT; return true; }
            if (sv_eq_lit(func_name, "replace") && pc == 3u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_REPLACE; return true; }
            if (sv_eq_lit(func_name, "add") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_ADD; return true; }
            if (sv_eq_lit(func_name, "sub") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_SUB; return true; }
            if (sv_eq_lit(func_name, "mul") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MUL; return true; }
            if (sv_eq_lit(func_name, "min") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MIN; return true; }
            if (sv_eq_lit(func_name, "max") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MAX; return true; }
            if (sv_eq_lit(func_name, "negate") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_NEGATE; return true; }
            if (sv_eq_lit(func_name, "abs") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_ABS; return true; }
            if (sv_eq_lit(func_name, "div") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_DIV; return true; }
            if (sv_eq_lit(func_name, "sqrt") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_SQRT; return true; }
            if (sv_eq_lit(func_name, "mul_add") && pc == 3u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MUL_ADD; return true; }
            if (sv_eq_lit(func_name, "fma") && pc == 3u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_FMA; return true; }
            if (sv_eq_lit(func_name, "floor") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_FLOOR; return true; }
            if (sv_eq_lit(func_name, "ceil") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_CEIL; return true; }
            if (sv_eq_lit(func_name, "trunc") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_TRUNC; return true; }
            if (sv_eq_lit(func_name, "round_even") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_ROUND_EVEN; return true; }
            if (sv_eq_lit(func_name, "is_nan") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_IS_NAN; return true; }
            if (sv_eq_lit(func_name, "is_finite") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_IS_FINITE; return true; }
            if (sv_eq_lit(func_name, "bit_and") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_BIT_AND; return true; }
            if (sv_eq_lit(func_name, "bit_or") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_BIT_OR; return true; }
            if (sv_eq_lit(func_name, "bit_xor") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_BIT_XOR; return true; }
            if (sv_eq_lit(func_name, "bit_not") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_BIT_NOT; return true; }
            if (sv_eq_lit(func_name, "bit_and_not") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_BIT_AND_NOT; return true; }
            if (sv_eq_lit(func_name, "shift_left") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_SHIFT_LEFT; return true; }
            if (sv_eq_lit(func_name, "shift_right") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_SHIFT_RIGHT; return true; }
            if (sv_eq_lit(func_name, "shift_left_lanes") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_SHIFT_LEFT_LANES; return true; }
            if (sv_eq_lit(func_name, "shift_right_lanes") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_SHIFT_RIGHT_LANES; return true; }
            if (sv_eq_lit(func_name, "saturating_add") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_SATURATING_ADD; return true; }
            if (sv_eq_lit(func_name, "saturating_sub") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_SATURATING_SUB; return true; }
            if (sv_eq_lit(func_name, "lanes_equal") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_LANES_EQUAL; return true; }
            if (sv_eq_lit(func_name, "lanes_not_equal") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_LANES_NOT_EQUAL; return true; }
            if (sv_eq_lit(func_name, "lanes_less_than") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_LANES_LESS_THAN; return true; }
            if (sv_eq_lit(func_name, "lanes_less_equal") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_LANES_LESS_EQUAL; return true; }
            if (sv_eq_lit(func_name, "lanes_greater_than") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_LANES_GREATER_THAN; return true; }
            if (sv_eq_lit(func_name, "lanes_greater_equal") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_LANES_GREATER_EQUAL; return true; }
            if (sv_eq_lit(func_name, "select") && pc == 3u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_SELECT; return true; }
            if (sv_eq_lit(func_name, "reduce_add") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_REDUCE_ADD; return true; }
            if (sv_eq_lit(func_name, "reduce_min") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_REDUCE_MIN; return true; }
            if (sv_eq_lit(func_name, "reduce_max") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_REDUCE_MAX; return true; }
            if (sv_eq_lit(func_name, "reduce_bit_and") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_REDUCE_BIT_AND; return true; }
            if (sv_eq_lit(func_name, "reduce_bit_or") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_REDUCE_BIT_OR; return true; }
            if (sv_eq_lit(func_name, "reduce_bit_xor") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_REDUCE_BIT_XOR; return true; }
            if (sv_eq_lit(func_name, "interleave_low") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_INTERLEAVE_LOW; return true; }
            if (sv_eq_lit(func_name, "interleave_high") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_INTERLEAVE_HIGH; return true; }
            if (sv_eq_lit(func_name, "deinterleave_even") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_DEINTERLEAVE_EVEN; return true; }
            if (sv_eq_lit(func_name, "deinterleave_odd") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_DEINTERLEAVE_ODD; return true; }
            if (sv_eq_lit(func_name, "reverse") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_REVERSE; return true; }
            if (sv_eq_lit(func_name, "swizzle") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_SWIZZLE; return true; }
            if (sv_eq_lit(func_name, "low_half") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_LOW_HALF; return true; }
            if (sv_eq_lit(func_name, "high_half") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_HIGH_HALF; return true; }
            if (sv_eq_lit(func_name, "from_halves") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_FROM_HALVES; return true; }
            return false;
        }
        if (gp == 1u) {
            if (sv_eq_lit(func_name, "splat_lane") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_SPLAT_LANE; return true; }
            if (sv_eq_lit(func_name, "rotate_left") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_ROTATE_LEFT; return true; }
            if (sv_eq_lit(func_name, "cast") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_CAST; return true; }
        }
        return false;
    }

    if (owner_type_sym == ctx->core_simd_mask_sym) {
        size_t gp = decl->generic_parameters.count;
        size_t pc = decl->parameters.count;
        SyntaxReturnKind rk = decl->return_kind;
        if (gp == 0u) {
            if (sv_eq_lit(func_name, "splat") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_SPLAT; return true; }
            if (sv_eq_lit(func_name, "from_array") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_FROM_ARRAY; return true; }
            if (sv_eq_lit(func_name, "to_array") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_TO_ARRAY; return true; }
            if (sv_eq_lit(func_name, "from_bitmask") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_FROM_BITMASK; return true; }
            if (sv_eq_lit(func_name, "to_bitmask") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_TO_BITMASK; return true; }
            if (sv_eq_lit(func_name, "extract") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_EXTRACT; return true; }
            if (sv_eq_lit(func_name, "replace") && pc == 3u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_REPLACE; return true; }
            if (sv_eq_lit(func_name, "bit_and") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_BIT_AND; return true; }
            if (sv_eq_lit(func_name, "bit_or") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_BIT_OR; return true; }
            if (sv_eq_lit(func_name, "bit_xor") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_BIT_XOR; return true; }
            if (sv_eq_lit(func_name, "bit_not") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_BIT_NOT; return true; }
            if (sv_eq_lit(func_name, "bit_and_not") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_BIT_AND_NOT; return true; }
            if (sv_eq_lit(func_name, "any") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_ANY; return true; }
            if (sv_eq_lit(func_name, "all") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_ALL; return true; }
            if (sv_eq_lit(func_name, "low_half") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_LOW_HALF; return true; }
            if (sv_eq_lit(func_name, "high_half") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_HIGH_HALF; return true; }
            if (sv_eq_lit(func_name, "from_halves") && pc == 2u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_FROM_HALVES; return true; }
            return false;
        }
        if (gp == 1u) {
            if (sv_eq_lit(func_name, "cast") && pc == 1u && rk == SYNTAX_RETURN_TYPE) { out_info->kind = SEMANTIC_INTRINSIC_SIMD_MASK_CAST; return true; }
        }
        return false;
    }

    /* 2c. Unsigned primitive bit operations */
    if (decl->generic_parameters.count != 0) {
        return false;
    }
    SemanticTypeId otid = owner_type_sym->type_id;
    const SemanticType *ot = sema_get_type(ctx, otid);
    if (ot == NULL) return false;

    if (!sema_type_is_unsigned_int(ctx, otid)) return false;

    if (sv_eq_lit(func_name, "count_ones") && decl->parameters.count == 1 && decl->return_kind == SYNTAX_RETURN_TYPE) {
        out_info->kind = SEMANTIC_INTRINSIC_COUNT_ONES;
        out_info->target_type_id = otid;
        return true;
    }
    if (sv_eq_lit(func_name, "leading_zeros") && decl->parameters.count == 1 && decl->return_kind == SYNTAX_RETURN_TYPE) {
        out_info->kind = SEMANTIC_INTRINSIC_LEADING_ZEROS;
        out_info->target_type_id = otid;
        return true;
    }
    if (sv_eq_lit(func_name, "trailing_zeros") && decl->parameters.count == 1 && decl->return_kind == SYNTAX_RETURN_TYPE) {
        out_info->kind = SEMANTIC_INTRINSIC_TRAILING_ZEROS;
        out_info->target_type_id = otid;
        return true;
    }
    if (sv_eq_lit(func_name, "byte_swap") && ot->kind != SEMANTIC_TYPE_U8 &&
        decl->parameters.count == 1 && decl->return_kind == SYNTAX_RETURN_TYPE) {
        out_info->kind = SEMANTIC_INTRINSIC_BYTE_SWAP;
        out_info->target_type_id = otid;
        return true;
    }

    return false;
}

static bool verify_non_generic_intrinsic_signature(
    SemaContext *ctx,
    const SemanticFunction *fn
) {
    const SemanticType *ft = sema_get_type(ctx, fn->signature_type_id);
    if (ft == NULL || ft->kind != SEMANTIC_TYPE_FUNCTION) return false;
    const SemanticTypeIdSlice ps = ft->data.func_info.parameter_types;
    SemanticReturnKind rk = ft->data.func_info.return_kind;
    SemanticTypeId rtid = ft->data.func_info.return_type_id;
    SemanticTypeId t = fn->intrinsic.target_type_id;

    switch (fn->intrinsic.kind) {
    case SEMANTIC_INTRINSIC_TRAP:
        return ps.count == 1 && ps.data[0] == ctx->core_types.type_string && rk == SEMANTIC_RETURN_NEVER;
    case SEMANTIC_INTRINSIC_COUNT_ONES:
    case SEMANTIC_INTRINSIC_LEADING_ZEROS:
    case SEMANTIC_INTRINSIC_TRAILING_ZEROS:
        return ps.count == 1 && ps.data[0] == t && rk == SEMANTIC_RETURN_VALUE && rtid == ctx->core_types.type_u32;
    case SEMANTIC_INTRINSIC_BYTE_SWAP:
    case SEMANTIC_INTRINSIC_SQRT:
    case SEMANTIC_INTRINSIC_FLOOR:
    case SEMANTIC_INTRINSIC_CEIL:
    case SEMANTIC_INTRINSIC_TRUNC:
    case SEMANTIC_INTRINSIC_ROUND_EVEN:
        return ps.count == 1 && ps.data[0] == t && rk == SEMANTIC_RETURN_VALUE && rtid == t;
    case SEMANTIC_INTRINSIC_MUL_ADD:
    case SEMANTIC_INTRINSIC_FMA:
        return ps.count == 3 && ps.data[0] == t && ps.data[1] == t && ps.data[2] == t &&
               rk == SEMANTIC_RETURN_VALUE && rtid == t;
    case SEMANTIC_INTRINSIC_MUL_HIGH:
        return ps.count == 2 && ps.data[0] == t && ps.data[1] == t &&
               rk == SEMANTIC_RETURN_VALUE && rtid == t;
    case SEMANTIC_INTRINSIC_COPY_BYTES:
    case SEMANTIC_INTRINSIC_MOVE_BYTES:
        return ps.count == 3 &&
               ps.data[0] == sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_WRITEONLY, ctx->core_types.type_u8) &&
               ps.data[1] == sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_READONLY, ctx->core_types.type_u8) &&
               ps.data[2] == ctx->core_types.type_usize &&
               rk == SEMANTIC_RETURN_NONE;
    case SEMANTIC_INTRINSIC_FILL_BYTES:
        return ps.count == 3 &&
               ps.data[0] == sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_WRITEONLY, ctx->core_types.type_u8) &&
               ps.data[1] == ctx->core_types.type_u8 &&
               ps.data[2] == ctx->core_types.type_usize &&
               rk == SEMANTIC_RETURN_NONE;
    case SEMANTIC_INTRINSIC_ATOMIC_FENCE:
    case SEMANTIC_INTRINSIC_COMPILER_FENCE:
    case SEMANTIC_INTRINSIC_ATOMIC_SPIN_LOOP:
        return ps.count == 0 && rk == SEMANTIC_RETURN_NONE;
    default:
        return false;
    }
}

static const SyntaxNode *strip_parens(const SyntaxNode *node) {
    while (node != NULL && node->kind == SYNTAX_KIND_PARENTHESIZED_EXPR) {
        node = ((const SyntaxParenthesizedExpr *)node)->expression;
    }
    return node;
}

static bool match_unary_type_builtin(
    SemaContext *ctx,
    const SemaNamespace *ns,
    const SemaAssocDecl *ad,
    const SemaTypeSubst *subst,
    const SyntaxNode *node,
    const char *builtin_name,
    SemanticTypeId tparam
) {
    node = strip_parens(node);
    if (node == NULL || node->kind != SYNTAX_KIND_BUILTIN_EXPR) return false;
    const SyntaxBuiltinExpr *be = (const SyntaxBuiltinExpr *)node;
    if (!sv_eq_lit(be->name->value, builtin_name) || be->arguments.count != 1) return false;
    SemanticTypeId arg_tid = sema_resolve_type(
        ctx, ad->project_id, ad->unit_index, ns, ad->source, be->arguments.data[0], false, subst, NULL
    );
    return sema_types_equal(ctx, arg_tid, tparam, true);
}

static bool match_is_type_prim_mask(
    SemaContext *ctx,
    const SemaNamespace *ns,
    const SemaAssocDecl *ad,
    const SemaTypeSubst *subst,
    const SyntaxNode *node,
    SemanticTypeId tparam,
    uint32_t expected_mask
) {
    node = strip_parens(node);
    if (node == NULL || node->kind != SYNTAX_KIND_BUILTIN_EXPR) return false;
    const SyntaxBuiltinExpr *be = (const SyntaxBuiltinExpr *)node;
    if (!sv_eq_lit(be->name->value, "is_type") || be->arguments.count < 2) return false;
    SemanticTypeId arg0 = sema_resolve_type(
        ctx, ad->project_id, ad->unit_index, ns, ad->source, be->arguments.data[0], false, subst, NULL
    );
    if (!sema_types_equal(ctx, arg0, tparam, true)) return false;

    uint32_t mask = 0u;
    for (size_t i = 1; i < be->arguments.count; ++i) {
        SemanticTypeId ti = sema_resolve_type(
            ctx, ad->project_id, ad->unit_index, ns, ad->source, be->arguments.data[i], false, subst, NULL
        );
        if (!sema_tid_is_valid(ti) || sema_tid_is_symbolic(ti)) return false;
        const SemanticType *t = sema_get_type(ctx, ti);
        if (t == NULL || t->kind > SEMANTIC_TYPE_USIZE) return false;
        uint32_t bit = 1u << (uint32_t)t->kind;
        if ((mask & bit) != 0u) return false;
        mask |= bit;
    }
    return mask == expected_mask;
}

static bool verify_simd_assoc_intrinsic_signature(
    SemaContext *ctx,
    const SemaNamespace *ns,
    const SemaAssocDecl *ad,
    SemanticIntrinsicKind kind
) {
    const SemaSymbol *owner = ad->owner_type_sym;
    const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)ad->ast_decl;
    if (owner == NULL || owner->ast_decl->kind != SYNTAX_KIND_STRUCT_DECL) return false;
    const SyntaxStructDecl *osd = (const SyntaxStructDecl *)owner->ast_decl;
    if (osd->generic_parameters.count != 2u) return false;

    const SyntaxGenericParameter *gp0 = (const SyntaxGenericParameter *)osd->generic_parameters.data[0];
    const SyntaxGenericParameter *gp1 = (const SyntaxGenericParameter *)osd->generic_parameters.data[1];
    if (gp0->type != NULL || gp1->type == NULL) return false;

    StringView pnames[3];
    SemaGenericArg args[3];
    memset(args, 0, sizeof(args));
    size_t scnt = 2u;

    SemanticTypeId tparam = sema_intern_sym_param(ctx, gp0->name->value, 0, owner->ast_decl);
    pnames[0] = gp0->name->value;
    args[0].is_const = false;
    args[0].type_id = tparam;

    pnames[1] = gp1->name->value;
    args[1].is_const = true;
    args[1].is_dependent = true;
    args[1].const_expr = &gp1->header;

    SemanticTypeId uparam = SEMANTIC_INVALID_ID;
    if (fd->generic_parameters.count == 1u) {
        const SyntaxGenericParameter *fgp = (const SyntaxGenericParameter *)fd->generic_parameters.data[0];
        pnames[2] = fgp->name->value;
        if (kind == SEMANTIC_INTRINSIC_SIMD_CAST || kind == SEMANTIC_INTRINSIC_SIMD_MASK_CAST) {
            if (fgp->type != NULL) return false;
            uparam = sema_intern_sym_param(ctx, fgp->name->value, 0, &fd->header);
            args[2].is_const = false;
            args[2].type_id = uparam;
        } else if (kind == SEMANTIC_INTRINSIC_SIMD_SPLAT_LANE || kind == SEMANTIC_INTRINSIC_SIMD_ROTATE_LEFT) {
            if (fgp->type == NULL) return false;
            args[2].is_const = true;
            args[2].is_dependent = true;
            args[2].const_expr = &fgp->header;
        } else {
            return false;
        }
        scnt = 3u;
    } else if (fd->generic_parameters.count != 0u) {
        return false;
    }

    SemaTypeSubst subst = {
        .param_names = pnames,
        .args = args,
        .count = scnt,
        .expr_ns = ns,
        .expr_project_id = ad->project_id,
        .expr_source = ad->source,
    };

    SemanticTypeId simd_t = sema_intern_sym_generic_app(ctx, ctx->core_simd_sym, args, 2u);
    SemanticTypeId mask_t = sema_intern_sym_generic_app(ctx, ctx->core_simd_mask_sym, args, 2u);
    SemaGenericArg u8_args[2] = {
        {.is_const = false, .type_id = ctx->core_types.type_u8},
        args[1],
    };
    SemanticTypeId simd_u8 = sema_intern_sym_generic_app(ctx, ctx->core_simd_sym, u8_args, 2u);
    SemanticTypeId arr_t = sema_intern_sym_array(ctx, tparam, &gp1->header);
    SemanticTypeId arr_bool = sema_intern_sym_array(ctx, ctx->core_types.type_bool, &gp1->header);
    SemanticTypeId ro_t = sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_READONLY, tparam);
    SemanticTypeId wo_t = sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_WRITEONLY, tparam);
    SemanticTypeId usize_t = ctx->core_types.type_usize;
    SemanticTypeId u64_t = ctx->core_types.type_u64;
    SemanticTypeId bool_t = ctx->core_types.type_bool;

    SemanticTypeId pt[3] = {SEMANTIC_INVALID_ID, SEMANTIC_INVALID_ID, SEMANTIC_INVALID_ID};
    for (size_t i = 0; i < fd->parameters.count && i < 3u; ++i) {
        const SyntaxCallParameter *cp = (const SyntaxCallParameter *)fd->parameters.data[i];
        pt[i] = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, cp->type, false, &subst, NULL);
        if (!sema_tid_is_valid(pt[i])) return false;
    }
    SemanticTypeId rt = SEMANTIC_INVALID_ID;
    if (fd->return_kind == SYNTAX_RETURN_TYPE) {
        rt = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, fd->return_type, false, &subst, NULL);
        if (!sema_tid_is_valid(rt)) return false;
    }

    switch (kind) {
    case SEMANTIC_INTRINSIC_SIMD_SPLAT:
        return sema_types_equal(ctx, pt[0], tparam, true) && sema_types_equal(ctx, rt, simd_t, true);
    case SEMANTIC_INTRINSIC_SIMD_FROM_ARRAY:
        return sema_types_equal(ctx, pt[0], arr_t, true) && sema_types_equal(ctx, rt, simd_t, true);
    case SEMANTIC_INTRINSIC_SIMD_TO_ARRAY:
        return sema_types_equal(ctx, pt[0], simd_t, true) && sema_types_equal(ctx, rt, arr_t, true);
    case SEMANTIC_INTRINSIC_SIMD_LOAD:
    case SEMANTIC_INTRINSIC_SIMD_UNALIGNED_LOAD:
        return sema_types_equal(ctx, pt[0], ro_t, true) && sema_types_equal(ctx, rt, simd_t, true);
    case SEMANTIC_INTRINSIC_SIMD_STORE:
    case SEMANTIC_INTRINSIC_SIMD_UNALIGNED_STORE:
        return sema_types_equal(ctx, pt[0], wo_t, true) && sema_types_equal(ctx, pt[1], simd_t, true);
    case SEMANTIC_INTRINSIC_SIMD_EXTRACT:
        return sema_types_equal(ctx, pt[0], simd_t, true) && sema_types_equal(ctx, pt[1], usize_t, true) &&
               sema_types_equal(ctx, rt, tparam, true);
    case SEMANTIC_INTRINSIC_SIMD_REPLACE:
        return sema_types_equal(ctx, pt[0], simd_t, true) && sema_types_equal(ctx, pt[1], usize_t, true) &&
               sema_types_equal(ctx, pt[2], tparam, true) && sema_types_equal(ctx, rt, simd_t, true);
    case SEMANTIC_INTRINSIC_SIMD_ADD:
    case SEMANTIC_INTRINSIC_SIMD_SUB:
    case SEMANTIC_INTRINSIC_SIMD_MUL:
    case SEMANTIC_INTRINSIC_SIMD_MIN:
    case SEMANTIC_INTRINSIC_SIMD_MAX:
    case SEMANTIC_INTRINSIC_SIMD_DIV:
    case SEMANTIC_INTRINSIC_SIMD_BIT_AND:
    case SEMANTIC_INTRINSIC_SIMD_BIT_OR:
    case SEMANTIC_INTRINSIC_SIMD_BIT_XOR:
    case SEMANTIC_INTRINSIC_SIMD_BIT_AND_NOT:
    case SEMANTIC_INTRINSIC_SIMD_SHIFT_LEFT_LANES:
    case SEMANTIC_INTRINSIC_SIMD_SHIFT_RIGHT_LANES:
    case SEMANTIC_INTRINSIC_SIMD_SATURATING_ADD:
    case SEMANTIC_INTRINSIC_SIMD_SATURATING_SUB:
    case SEMANTIC_INTRINSIC_SIMD_INTERLEAVE_LOW:
    case SEMANTIC_INTRINSIC_SIMD_INTERLEAVE_HIGH:
    case SEMANTIC_INTRINSIC_SIMD_DEINTERLEAVE_EVEN:
    case SEMANTIC_INTRINSIC_SIMD_DEINTERLEAVE_ODD:
    case SEMANTIC_INTRINSIC_SIMD_FROM_HALVES:
        return sema_types_equal(ctx, pt[0], simd_t, true) && sema_types_equal(ctx, pt[1], simd_t, true) &&
               sema_types_equal(ctx, rt, simd_t, true);
    case SEMANTIC_INTRINSIC_SIMD_NEGATE:
    case SEMANTIC_INTRINSIC_SIMD_ABS:
    case SEMANTIC_INTRINSIC_SIMD_SQRT:
    case SEMANTIC_INTRINSIC_SIMD_FLOOR:
    case SEMANTIC_INTRINSIC_SIMD_CEIL:
    case SEMANTIC_INTRINSIC_SIMD_TRUNC:
    case SEMANTIC_INTRINSIC_SIMD_ROUND_EVEN:
    case SEMANTIC_INTRINSIC_SIMD_BIT_NOT:
    case SEMANTIC_INTRINSIC_SIMD_REVERSE:
    case SEMANTIC_INTRINSIC_SIMD_SPLAT_LANE:
    case SEMANTIC_INTRINSIC_SIMD_ROTATE_LEFT:
    case SEMANTIC_INTRINSIC_SIMD_LOW_HALF:
    case SEMANTIC_INTRINSIC_SIMD_HIGH_HALF:
        return sema_types_equal(ctx, pt[0], simd_t, true) && sema_types_equal(ctx, rt, simd_t, true);
    case SEMANTIC_INTRINSIC_SIMD_MUL_ADD:
    case SEMANTIC_INTRINSIC_SIMD_FMA:
        return sema_types_equal(ctx, pt[0], simd_t, true) && sema_types_equal(ctx, pt[1], simd_t, true) &&
               sema_types_equal(ctx, pt[2], simd_t, true) && sema_types_equal(ctx, rt, simd_t, true);
    case SEMANTIC_INTRINSIC_SIMD_IS_NAN:
    case SEMANTIC_INTRINSIC_SIMD_IS_FINITE:
        return sema_types_equal(ctx, pt[0], simd_t, true) && sema_types_equal(ctx, rt, mask_t, true);
    case SEMANTIC_INTRINSIC_SIMD_SHIFT_LEFT:
    case SEMANTIC_INTRINSIC_SIMD_SHIFT_RIGHT:
        return sema_types_equal(ctx, pt[0], simd_t, true) && sema_types_equal(ctx, pt[1], usize_t, true) &&
               sema_types_equal(ctx, rt, simd_t, true);
    case SEMANTIC_INTRINSIC_SIMD_LANES_EQUAL:
    case SEMANTIC_INTRINSIC_SIMD_LANES_NOT_EQUAL:
    case SEMANTIC_INTRINSIC_SIMD_LANES_LESS_THAN:
    case SEMANTIC_INTRINSIC_SIMD_LANES_LESS_EQUAL:
    case SEMANTIC_INTRINSIC_SIMD_LANES_GREATER_THAN:
    case SEMANTIC_INTRINSIC_SIMD_LANES_GREATER_EQUAL:
        return sema_types_equal(ctx, pt[0], simd_t, true) && sema_types_equal(ctx, pt[1], simd_t, true) &&
               sema_types_equal(ctx, rt, mask_t, true);
    case SEMANTIC_INTRINSIC_SIMD_SELECT:
        return sema_types_equal(ctx, pt[0], mask_t, true) && sema_types_equal(ctx, pt[1], simd_t, true) &&
               sema_types_equal(ctx, pt[2], simd_t, true) && sema_types_equal(ctx, rt, simd_t, true);
    case SEMANTIC_INTRINSIC_SIMD_REDUCE_ADD:
    case SEMANTIC_INTRINSIC_SIMD_REDUCE_MIN:
    case SEMANTIC_INTRINSIC_SIMD_REDUCE_MAX:
    case SEMANTIC_INTRINSIC_SIMD_REDUCE_BIT_AND:
    case SEMANTIC_INTRINSIC_SIMD_REDUCE_BIT_OR:
    case SEMANTIC_INTRINSIC_SIMD_REDUCE_BIT_XOR:
        return sema_types_equal(ctx, pt[0], simd_t, true) && sema_types_equal(ctx, rt, tparam, true);
    case SEMANTIC_INTRINSIC_SIMD_SWIZZLE:
        return sema_types_equal(ctx, pt[0], simd_t, true) && sema_types_equal(ctx, pt[1], simd_u8, true) &&
               sema_types_equal(ctx, rt, simd_t, true);
    case SEMANTIC_INTRINSIC_SIMD_CAST: {
        SemaGenericArg u_args[2] = {{.is_const = false, .type_id = uparam}, args[1]};
        SemanticTypeId simd_u = sema_intern_sym_generic_app(ctx, ctx->core_simd_sym, u_args, 2u);
        return sema_types_equal(ctx, pt[0], simd_t, true) && sema_types_equal(ctx, rt, simd_u, true);
    }
    case SEMANTIC_INTRINSIC_SIMD_MASK_SPLAT:
        return sema_types_equal(ctx, pt[0], bool_t, true) && sema_types_equal(ctx, rt, mask_t, true);
    case SEMANTIC_INTRINSIC_SIMD_MASK_FROM_ARRAY:
        return sema_types_equal(ctx, pt[0], arr_bool, true) && sema_types_equal(ctx, rt, mask_t, true);
    case SEMANTIC_INTRINSIC_SIMD_MASK_TO_ARRAY:
        return sema_types_equal(ctx, pt[0], mask_t, true) && sema_types_equal(ctx, rt, arr_bool, true);
    case SEMANTIC_INTRINSIC_SIMD_MASK_FROM_BITMASK:
        return sema_types_equal(ctx, pt[0], u64_t, true) && sema_types_equal(ctx, rt, mask_t, true);
    case SEMANTIC_INTRINSIC_SIMD_MASK_TO_BITMASK:
        return sema_types_equal(ctx, pt[0], mask_t, true) && sema_types_equal(ctx, rt, u64_t, true);
    case SEMANTIC_INTRINSIC_SIMD_MASK_CAST: {
        SemaGenericArg u_args[2] = {{.is_const = false, .type_id = uparam}, args[1]};
        SemanticTypeId mask_u = sema_intern_sym_generic_app(ctx, ctx->core_simd_mask_sym, u_args, 2u);
        return sema_types_equal(ctx, pt[0], mask_t, true) && sema_types_equal(ctx, rt, mask_u, true);
    }
    case SEMANTIC_INTRINSIC_SIMD_MASK_EXTRACT:
        return sema_types_equal(ctx, pt[0], mask_t, true) && sema_types_equal(ctx, pt[1], usize_t, true) &&
               sema_types_equal(ctx, rt, bool_t, true);
    case SEMANTIC_INTRINSIC_SIMD_MASK_REPLACE:
        return sema_types_equal(ctx, pt[0], mask_t, true) && sema_types_equal(ctx, pt[1], usize_t, true) &&
               sema_types_equal(ctx, pt[2], bool_t, true) && sema_types_equal(ctx, rt, mask_t, true);
    case SEMANTIC_INTRINSIC_SIMD_MASK_BIT_AND:
    case SEMANTIC_INTRINSIC_SIMD_MASK_BIT_OR:
    case SEMANTIC_INTRINSIC_SIMD_MASK_BIT_XOR:
    case SEMANTIC_INTRINSIC_SIMD_MASK_BIT_AND_NOT:
    case SEMANTIC_INTRINSIC_SIMD_MASK_FROM_HALVES:
        return sema_types_equal(ctx, pt[0], mask_t, true) && sema_types_equal(ctx, pt[1], mask_t, true) &&
               sema_types_equal(ctx, rt, mask_t, true);
    case SEMANTIC_INTRINSIC_SIMD_MASK_BIT_NOT:
    case SEMANTIC_INTRINSIC_SIMD_MASK_LOW_HALF:
    case SEMANTIC_INTRINSIC_SIMD_MASK_HIGH_HALF:
        return sema_types_equal(ctx, pt[0], mask_t, true) && sema_types_equal(ctx, rt, mask_t, true);
    case SEMANTIC_INTRINSIC_SIMD_MASK_ANY:
    case SEMANTIC_INTRINSIC_SIMD_MASK_ALL:
        return sema_types_equal(ctx, pt[0], mask_t, true) && sema_types_equal(ctx, rt, bool_t, true);
    default:
        return false;
    }
}

static bool verify_generic_assoc_intrinsic_signature(
    SemaContext *ctx,
    const SemaNamespace *ns,
    const SemaAssocDecl *ad,
    SemanticIntrinsicKind kind
) {
    if (kind >= SEMANTIC_INTRINSIC_SIMD_SPLAT && kind <= SEMANTIC_INTRINSIC_SIMD_MASK_FROM_HALVES) {
        return verify_simd_assoc_intrinsic_signature(ctx, ns, ad, kind);
    }
    const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)ad->ast_decl;
    if (fd->generic_parameters.count != 1) return false;
    const SyntaxGenericParameter *gp = (const SyntaxGenericParameter *)fd->generic_parameters.data[0];
    if (gp->type != NULL) return false; /* Must be type param T, not const param */

    SemanticTypeId tparam = sema_intern_sym_param(ctx, gp->name->value, 0, &fd->header);
    StringView pname = gp->name->value;
    SemaGenericArg targ;
    memset(&targ, 0, sizeof(targ));
    targ.is_const = false;
    targ.type_id = tparam;
    SemaTypeSubst subst = {
        .param_names = &pname,
        .args = &targ,
        .count = 1,
        .expr_ns = ns,
        .expr_project_id = ad->project_id,
        .expr_source = ad->source,
    };

    SemanticTypeId ro_u8 = sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_READONLY, ctx->core_types.type_u8);
    SemanticTypeId wo_u8 = sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_WRITEONLY, ctx->core_types.type_u8);
    SemanticTypeId ro_t = sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_READONLY, tparam);
    SemanticTypeId wo_t = sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_WRITEONLY, tparam);
    SemanticTypeId rw_t = sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_READWRITE, tparam);

    switch (kind) {
    case SEMANTIC_INTRINSIC_UNALIGNED_LOAD:
    case SEMANTIC_INTRINSIC_VOLATILE_LOAD:
    case SEMANTIC_INTRINSIC_ATOMIC_LOAD: {
        if (fd->parameters.count != 1 || fd->return_kind != SYNTAX_RETURN_TYPE) return false;
        const SyntaxCallParameter *p0 = (const SyntaxCallParameter *)fd->parameters.data[0];
        SemanticTypeId p0_tid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, p0->type, false, &subst, NULL);
        SemanticTypeId ret_tid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, fd->return_type, false, &subst, NULL);
        SemanticTypeId exp_p0 = (kind == SEMANTIC_INTRINSIC_UNALIGNED_LOAD) ? ro_u8 : ro_t;
        if (!sema_types_equal(ctx, p0_tid, exp_p0, true) || !sema_types_equal(ctx, ret_tid, tparam, true)) {
            return false;
        }
        break;
    }
    case SEMANTIC_INTRINSIC_UNALIGNED_STORE:
    case SEMANTIC_INTRINSIC_VOLATILE_STORE:
    case SEMANTIC_INTRINSIC_ATOMIC_STORE: {
        if (fd->parameters.count != 2 || fd->return_kind != SYNTAX_RETURN_NONE) return false;
        const SyntaxCallParameter *p0 = (const SyntaxCallParameter *)fd->parameters.data[0];
        const SyntaxCallParameter *p1 = (const SyntaxCallParameter *)fd->parameters.data[1];
        SemanticTypeId p0_tid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, p0->type, false, &subst, NULL);
        SemanticTypeId p1_tid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, p1->type, false, &subst, NULL);
        SemanticTypeId exp_p0 = (kind == SEMANTIC_INTRINSIC_UNALIGNED_STORE) ? wo_u8 : wo_t;
        if (!sema_types_equal(ctx, p0_tid, exp_p0, true) || !sema_types_equal(ctx, p1_tid, tparam, true)) {
            return false;
        }
        break;
    }
    case SEMANTIC_INTRINSIC_ATOMIC_SWAP:
    case SEMANTIC_INTRINSIC_ATOMIC_FETCH_ADD:
    case SEMANTIC_INTRINSIC_ATOMIC_FETCH_SUB:
    case SEMANTIC_INTRINSIC_ATOMIC_FETCH_AND:
    case SEMANTIC_INTRINSIC_ATOMIC_FETCH_OR:
    case SEMANTIC_INTRINSIC_ATOMIC_FETCH_XOR: {
        if (fd->parameters.count != 2 || fd->return_kind != SYNTAX_RETURN_TYPE) return false;
        const SyntaxCallParameter *p0 = (const SyntaxCallParameter *)fd->parameters.data[0];
        const SyntaxCallParameter *p1 = (const SyntaxCallParameter *)fd->parameters.data[1];
        SemanticTypeId p0_tid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, p0->type, false, &subst, NULL);
        SemanticTypeId p1_tid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, p1->type, false, &subst, NULL);
        SemanticTypeId ret_tid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, fd->return_type, false, &subst, NULL);
        if (!sema_types_equal(ctx, p0_tid, rw_t, true) ||
            !sema_types_equal(ctx, p1_tid, tparam, true) ||
            !sema_types_equal(ctx, ret_tid, tparam, true)) {
            return false;
        }
        break;
    }
    case SEMANTIC_INTRINSIC_ATOMIC_CAS:
    case SEMANTIC_INTRINSIC_ATOMIC_CAS_WEAK: {
        if (fd->parameters.count != 3 || fd->return_kind != SYNTAX_RETURN_TYPE || ctx->core_status_sym == NULL) {
            return false;
        }
        const SyntaxCallParameter *p0 = (const SyntaxCallParameter *)fd->parameters.data[0];
        const SyntaxCallParameter *p1 = (const SyntaxCallParameter *)fd->parameters.data[1];
        const SyntaxCallParameter *p2 = (const SyntaxCallParameter *)fd->parameters.data[2];
        SemanticTypeId p0_tid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, p0->type, false, &subst, NULL);
        SemanticTypeId p1_tid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, p1->type, false, &subst, NULL);
        SemanticTypeId p2_tid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, p2->type, false, &subst, NULL);
        SemanticTypeId ret_tid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, fd->return_type, false, &subst, NULL);
        SemaGenericArg sargs[1] = {
            {.is_const = false, .type_id = tparam},
        };
        SemanticTypeId exp_ret = sema_intern_sym_generic_app(ctx, ctx->core_status_sym, sargs, 1);
        if (!sema_types_equal(ctx, p0_tid, rw_t, true) ||
            !sema_types_equal(ctx, p1_tid, tparam, true) ||
            !sema_types_equal(ctx, p2_tid, tparam, true) ||
            !sema_types_equal(ctx, ret_tid, exp_ret, true)) {
            return false;
        }
        break;
    }
    default:
        return false;
    }

    /* Require clause verification */
    if (kind == SEMANTIC_INTRINSIC_UNALIGNED_LOAD || kind == SEMANTIC_INTRINSIC_UNALIGNED_STORE) {
        return fd->require_clauses.count == 0;
    }

    if (fd->require_clauses.count != 1 || fd->require_clauses.data[0]->kind != SYNTAX_KIND_STATIC_REQUIRE) {
        return false;
    }
    const SyntaxNode *cond = strip_parens(((const SyntaxStaticRequire *)fd->require_clauses.data[0])->condition);
    if (cond == NULL) return false;

    if (kind == SEMANTIC_INTRINSIC_VOLATILE_LOAD || kind == SEMANTIC_INTRINSIC_VOLATILE_STORE) {
        return match_unary_type_builtin(ctx, ns, ad, &subst, cond, "is_scalar", tparam);
    }

    const uint32_t kIntMask =
        (1u << SEMANTIC_TYPE_I8) | (1u << SEMANTIC_TYPE_I16) | (1u << SEMANTIC_TYPE_I32) |
        (1u << SEMANTIC_TYPE_I64) | (1u << SEMANTIC_TYPE_ISIZE) | (1u << SEMANTIC_TYPE_U8) |
        (1u << SEMANTIC_TYPE_U16) | (1u << SEMANTIC_TYPE_U32) | (1u << SEMANTIC_TYPE_U64) |
        (1u << SEMANTIC_TYPE_USIZE);
    const uint32_t kBoolIntMask = kIntMask | (1u << SEMANTIC_TYPE_BOOL);

    if (kind == SEMANTIC_INTRINSIC_ATOMIC_FETCH_ADD || kind == SEMANTIC_INTRINSIC_ATOMIC_FETCH_SUB) {
        return match_is_type_prim_mask(ctx, ns, ad, &subst, cond, tparam, kIntMask);
    }
    if (kind == SEMANTIC_INTRINSIC_ATOMIC_FETCH_AND || kind == SEMANTIC_INTRINSIC_ATOMIC_FETCH_OR ||
        kind == SEMANTIC_INTRINSIC_ATOMIC_FETCH_XOR) {
        return match_is_type_prim_mask(ctx, ns, ad, &subst, cond, tparam, kBoolIntMask);
    }

    /* load / store / swap / cas / cas_weak: (@is_type(T, bool, i8..usize) || @is_ref(T)) */
    if (cond->kind != SYNTAX_KIND_BINARY_EXPR) return false;
    const SyntaxBinaryExpr *bin = (const SyntaxBinaryExpr *)cond;
    if (bin->op != SYNTAX_OPERATOR_LOGICAL_OR) return false;
    bool lr = match_is_type_prim_mask(ctx, ns, ad, &subst, bin->left, tparam, kBoolIntMask) &&
              match_unary_type_builtin(ctx, ns, ad, &subst, bin->right, "is_ref", tparam);
    bool rl = match_unary_type_builtin(ctx, ns, ad, &subst, bin->left, "is_ref", tparam) &&
              match_is_type_prim_mask(ctx, ns, ad, &subst, bin->right, tparam, kBoolIntMask);
    return lr || rl;
}

static void require_core_assoc_intrinsic(
    SemaContext *ctx,
    const SemaNamespace *ns,
    const SemaSymbol *owner,
    const char *name,
    bool is_generic,
    SemanticIntrinsicKind expected_kind
) {
    uint32_t cp = ctx->core_project_id;
    SemaAssocDecl *ad = (owner != NULL) ? sema_find_assoc_decl(owner, ae_string_view_from_cstr(name)) : NULL;
    if (ad == NULL || !ad->is_func || ad->is_generic != is_generic || ad->visibility != SEMA_VIS_PUBLIC ||
        !ad->anns.is_intrinsic || ad->poisoned) {
        sema_emit_error_msg(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, cp, 0,
            ad ? ad->source : (owner ? owner->source : NULL),
            ad ? ad->span : (owner ? owner->span : (Span){0, 0}),
            name);
        return;
    }
    if (is_generic) {
        SemanticIntrinsicInfo info;
        if (!sema_classify_core_intrinsic_func(ctx, ns, owner, ad->name, (const SyntaxFuncDecl *)ad->ast_decl, &info) ||
            info.kind != expected_kind ||
            !verify_generic_assoc_intrinsic_signature(ctx, ns, ad, expected_kind)) {
            sema_emit_error_msg(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, cp, 0, ad->source, ad->span, name);
        }
    } else if (!ad->sig_resolved || ad->intrinsic.kind != expected_kind) {
        sema_emit_error_msg(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, cp, 0, ad->source, ad->span, name);
    }
}

static const SemaSymbol *require_core_incomplete_struct(
    SemaContext *ctx,
    const SemaNamespace *core_root,
    const char *name
) {
    uint32_t cp = ctx->core_project_id;
    SemaSymbol *sym = sema_lookup_in_ns(core_root, ae_string_view_from_cstr(name));
    if (sym == NULL || sym->kind != SEMA_SYM_TYPE || sym->visibility != SEMA_VIS_PUBLIC ||
        sym->is_generic || sym->anns.is_intrinsic || sym->anns.has_align ||
        sym->ast_decl->kind != SYNTAX_KIND_STRUCT_DECL ||
        ((const SyntaxStructDecl *)sym->ast_decl)->has_body) {
        sema_emit_error_msg(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, cp, 0,
            sym ? sym->source : NULL, sym ? sym->span : (Span){0, 0}, name);
        return NULL;
    }
    return sym;
}

static void verify_all_required_core_intrinsics(SemaContext *ctx, const SemaNamespace *core_root) {
    /* 1. Memory::* (4 generic + 3 raw byte-block) */
    const SemaSymbol *mem_sym = require_core_incomplete_struct(ctx, core_root, "Memory");
    require_core_assoc_intrinsic(ctx, core_root, mem_sym, "unaligned_load", true, SEMANTIC_INTRINSIC_UNALIGNED_LOAD);
    require_core_assoc_intrinsic(ctx, core_root, mem_sym, "unaligned_store", true, SEMANTIC_INTRINSIC_UNALIGNED_STORE);
    require_core_assoc_intrinsic(ctx, core_root, mem_sym, "volatile_load", true, SEMANTIC_INTRINSIC_VOLATILE_LOAD);
    require_core_assoc_intrinsic(ctx, core_root, mem_sym, "volatile_store", true, SEMANTIC_INTRINSIC_VOLATILE_STORE);
    require_core_assoc_intrinsic(ctx, core_root, mem_sym, "copy_bytes", false, SEMANTIC_INTRINSIC_COPY_BYTES);
    require_core_assoc_intrinsic(ctx, core_root, mem_sym, "move_bytes", false, SEMANTIC_INTRINSIC_MOVE_BYTES);
    require_core_assoc_intrinsic(ctx, core_root, mem_sym, "fill_bytes", false, SEMANTIC_INTRINSIC_FILL_BYTES);

    /* 2. Atomic::* (8 fences + spin_loop + 54 generic atomic ops) */
    const SemaSymbol *atomic_sym = require_core_incomplete_struct(ctx, core_root, "Atomic");
    static const char *const kFenceOrds[4] = {"acquire", "release", "acq_rel", "seq_cst"};
    for (size_t i = 0; i < 4; ++i) {
        char buf[64];
        snprintf(buf, sizeof(buf), "fence_%s", kFenceOrds[i]);
        require_core_assoc_intrinsic(ctx, core_root, atomic_sym, buf, false, SEMANTIC_INTRINSIC_ATOMIC_FENCE);
        snprintf(buf, sizeof(buf), "compiler_fence_%s", kFenceOrds[i]);
        require_core_assoc_intrinsic(ctx, core_root, atomic_sym, buf, false, SEMANTIC_INTRINSIC_COMPILER_FENCE);
    }
    require_core_assoc_intrinsic(ctx, core_root, atomic_sym, "spin_loop", false, SEMANTIC_INTRINSIC_ATOMIC_SPIN_LOOP);

    static const char *const kLoadOrds[3] = {"relaxed", "acquire", "seq_cst"};
    static const char *const kStoreOrds[3] = {"relaxed", "release", "seq_cst"};
    static const char *const kAllOrds[5] = {"relaxed", "acquire", "release", "acq_rel", "seq_cst"};
    static const char *const kCasPairs[9] = {
        "relaxed_relaxed",
        "acquire_relaxed", "acquire_acquire",
        "release_relaxed",
        "acq_rel_relaxed", "acq_rel_acquire",
        "seq_cst_relaxed", "seq_cst_acquire", "seq_cst_seq_cst",
    };

    char buf[64];
    for (size_t i = 0; i < 3; ++i) {
        snprintf(buf, sizeof(buf), "load_%s", kLoadOrds[i]);
        require_core_assoc_intrinsic(ctx, core_root, atomic_sym, buf, true, SEMANTIC_INTRINSIC_ATOMIC_LOAD);
        snprintf(buf, sizeof(buf), "store_%s", kStoreOrds[i]);
        require_core_assoc_intrinsic(ctx, core_root, atomic_sym, buf, true, SEMANTIC_INTRINSIC_ATOMIC_STORE);
    }
    for (size_t i = 0; i < 5; ++i) {
        snprintf(buf, sizeof(buf), "swap_%s", kAllOrds[i]);
        require_core_assoc_intrinsic(ctx, core_root, atomic_sym, buf, true, SEMANTIC_INTRINSIC_ATOMIC_SWAP);
        snprintf(buf, sizeof(buf), "fetch_add_%s", kAllOrds[i]);
        require_core_assoc_intrinsic(ctx, core_root, atomic_sym, buf, true, SEMANTIC_INTRINSIC_ATOMIC_FETCH_ADD);
        snprintf(buf, sizeof(buf), "fetch_sub_%s", kAllOrds[i]);
        require_core_assoc_intrinsic(ctx, core_root, atomic_sym, buf, true, SEMANTIC_INTRINSIC_ATOMIC_FETCH_SUB);
        snprintf(buf, sizeof(buf), "fetch_and_%s", kAllOrds[i]);
        require_core_assoc_intrinsic(ctx, core_root, atomic_sym, buf, true, SEMANTIC_INTRINSIC_ATOMIC_FETCH_AND);
        snprintf(buf, sizeof(buf), "fetch_or_%s", kAllOrds[i]);
        require_core_assoc_intrinsic(ctx, core_root, atomic_sym, buf, true, SEMANTIC_INTRINSIC_ATOMIC_FETCH_OR);
        snprintf(buf, sizeof(buf), "fetch_xor_%s", kAllOrds[i]);
        require_core_assoc_intrinsic(ctx, core_root, atomic_sym, buf, true, SEMANTIC_INTRINSIC_ATOMIC_FETCH_XOR);
    }
    for (size_t i = 0; i < 9; ++i) {
        snprintf(buf, sizeof(buf), "cas_%s", kCasPairs[i]);
        require_core_assoc_intrinsic(ctx, core_root, atomic_sym, buf, true, SEMANTIC_INTRINSIC_ATOMIC_CAS);
        snprintf(buf, sizeof(buf), "cas_weak_%s", kCasPairs[i]);
        require_core_assoc_intrinsic(ctx, core_root, atomic_sym, buf, true, SEMANTIC_INTRINSIC_ATOMIC_CAS_WEAK);
    }

    /* 3. 20 unsigned integer bit-ops & widening multiply */
    static const size_t kUnsignedPrimIdx[5] = {
        SEMANTIC_TYPE_U8, SEMANTIC_TYPE_U16, SEMANTIC_TYPE_U32, SEMANTIC_TYPE_U64, SEMANTIC_TYPE_USIZE
    };
    for (size_t i = 0; i < 5; ++i) {
        const SemaSymbol *usym = ctx->core_prim_syms[kUnsignedPrimIdx[i]];
        require_core_assoc_intrinsic(ctx, core_root, usym, "count_ones", false, SEMANTIC_INTRINSIC_COUNT_ONES);
        require_core_assoc_intrinsic(ctx, core_root, usym, "leading_zeros", false, SEMANTIC_INTRINSIC_LEADING_ZEROS);
        require_core_assoc_intrinsic(ctx, core_root, usym, "trailing_zeros", false, SEMANTIC_INTRINSIC_TRAILING_ZEROS);
        if (kUnsignedPrimIdx[i] != SEMANTIC_TYPE_U8) {
            require_core_assoc_intrinsic(ctx, core_root, usym, "byte_swap", false, SEMANTIC_INTRINSIC_BYTE_SWAP);
        }
    }
    /* 4. Intrinsics::* (15 hardware ops + 12 @internal pure-ae software fallbacks) */
    const SemaSymbol *intr_sym = require_core_incomplete_struct(ctx, core_root, "Intrinsics");
    require_core_assoc_intrinsic(ctx, core_root, intr_sym, "mul_high_u64", false, SEMANTIC_INTRINSIC_MUL_HIGH);
    require_core_assoc_intrinsic(ctx, core_root, intr_sym, "mul_add_f32", false, SEMANTIC_INTRINSIC_MUL_ADD);
    require_core_assoc_intrinsic(ctx, core_root, intr_sym, "mul_add_f64", false, SEMANTIC_INTRINSIC_MUL_ADD);

    static const struct {
        const char *op_prefix;
        SemanticIntrinsicKind kind;
        size_t arity;
    } kFloatHwOps[6] = {
        {"sqrt", SEMANTIC_INTRINSIC_SQRT, 1u},
        {"fma", SEMANTIC_INTRINSIC_FMA, 3u},
        {"floor", SEMANTIC_INTRINSIC_FLOOR, 1u},
        {"ceil", SEMANTIC_INTRINSIC_CEIL, 1u},
        {"trunc", SEMANTIC_INTRINSIC_TRUNC, 1u},
        {"round_even", SEMANTIC_INTRINSIC_ROUND_EVEN, 1u},
    };
    for (size_t fi = 0; fi < 2u; ++fi) {
        const char *suffix = (fi == 0u) ? "f32" : "f64";
        SemanticTypeId ftid = (fi == 0u) ? ctx->core_types.type_f32 : ctx->core_types.type_f64;
        SemanticFunctionId *soft_arr = (fi == 0u) ? ctx->core_f32_soft : ctx->core_f64_soft;
        for (size_t op = 0; op < 6u; ++op) {
            soft_arr[op] = SEMANTIC_INVALID_ID;
            char intr_name[64];
            char soft_name[64];
            snprintf(intr_name, sizeof(intr_name), "%s_%s", kFloatHwOps[op].op_prefix, suffix);
            snprintf(soft_name, sizeof(soft_name), "%s_%s_soft", kFloatHwOps[op].op_prefix, suffix);
            require_core_assoc_intrinsic(ctx, core_root, intr_sym, intr_name, false, kFloatHwOps[op].kind);
            SemaAssocDecl *soft_ad = (intr_sym != NULL)
                ? sema_find_assoc_decl(intr_sym, ae_string_view_from_cstr(soft_name))
                : NULL;
            bool soft_ok = false;
            if (soft_ad != NULL && soft_ad->is_func && !soft_ad->is_generic &&
                soft_ad->visibility == SEMA_VIS_INTERNAL && !soft_ad->anns.is_intrinsic &&
                soft_ad->sig_resolved && !soft_ad->poisoned && soft_ad->func_id != SEMANTIC_INVALID_ID) {
                const SemanticFunction *sfn = &ctx->functions.data[soft_ad->func_id];
                const SemanticType *sft = sema_get_type(ctx, sfn->signature_type_id);
                if (sft != NULL && sft->kind == SEMANTIC_TYPE_FUNCTION &&
                    sft->data.func_info.call_conv == SEMANTIC_CALL_CONV_DEFAULT &&
                    sft->data.func_info.parameter_types.count == kFloatHwOps[op].arity &&
                    sft->data.func_info.return_kind == SEMANTIC_RETURN_VALUE &&
                    sft->data.func_info.return_type_id == ftid) {
                    soft_ok = true;
                    for (size_t a = 0; a < kFloatHwOps[op].arity; ++a) {
                        if (sft->data.func_info.parameter_types.data[a] != ftid) soft_ok = false;
                    }
                }
            }
            if (!soft_ok) {
                sema_emit_error_msg(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, ctx->core_project_id, 0,
                    soft_ad ? soft_ad->source : (intr_sym ? intr_sym->source : NULL),
                    soft_ad ? soft_ad->span : (intr_sym ? intr_sym->span : (Span){0, 0}),
                    soft_name);
            } else {
                soft_arr[op] = soft_ad->func_id;
                SemaAssocDecl *intr_ad = sema_find_assoc_decl(intr_sym, ae_string_view_from_cstr(intr_name));
                if (intr_ad != NULL && intr_ad->sig_resolved && intr_ad->func_id != SEMANTIC_INVALID_ID) {
                    intr_ad->intrinsic.fallback_func_id = soft_ad->func_id;
                    ctx->functions.data[intr_ad->func_id].intrinsic.fallback_func_id = soft_ad->func_id;
                }
            }
        }
    }

    /* 5. Simd$[T, N] (62 intrinsics) & SimdMask$[T, N] (18 intrinsics) */
    bool simd_ok = (ctx->core_simd_sym != NULL && ctx->core_simd_sym->kind == SEMA_SYM_TYPE &&
                    ctx->core_simd_sym->visibility == SEMA_VIS_PUBLIC && ctx->core_simd_sym->is_generic &&
                    ctx->core_simd_sym->anns.is_intrinsic && !ctx->core_simd_sym->anns.has_align &&
                    ctx->core_simd_sym->ast_decl->kind == SYNTAX_KIND_STRUCT_DECL &&
                    !((const SyntaxStructDecl *)ctx->core_simd_sym->ast_decl)->has_body &&
                    ((const SyntaxStructDecl *)ctx->core_simd_sym->ast_decl)->generic_parameters.count == 2u &&
                    ((const SyntaxStructDecl *)ctx->core_simd_sym->ast_decl)->require_clauses.count > 0u);
    if (!simd_ok) {
        sema_emit_error_msg(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, ctx->core_project_id, 0,
            ctx->core_simd_sym ? ctx->core_simd_sym->source : NULL,
            ctx->core_simd_sym ? ctx->core_simd_sym->span : (Span){0, 0},
            "missing or invalid core::Simd$[T, N] @intrinsic struct");
    } else {
        static const struct { const char *name; SemanticIntrinsicKind kind; } kSimdIntrinsics[62] = {
            {"splat", SEMANTIC_INTRINSIC_SIMD_SPLAT},
            {"from_array", SEMANTIC_INTRINSIC_SIMD_FROM_ARRAY},
            {"to_array", SEMANTIC_INTRINSIC_SIMD_TO_ARRAY},
            {"load", SEMANTIC_INTRINSIC_SIMD_LOAD},
            {"unaligned_load", SEMANTIC_INTRINSIC_SIMD_UNALIGNED_LOAD},
            {"store", SEMANTIC_INTRINSIC_SIMD_STORE},
            {"unaligned_store", SEMANTIC_INTRINSIC_SIMD_UNALIGNED_STORE},
            {"extract", SEMANTIC_INTRINSIC_SIMD_EXTRACT},
            {"replace", SEMANTIC_INTRINSIC_SIMD_REPLACE},
            {"add", SEMANTIC_INTRINSIC_SIMD_ADD},
            {"sub", SEMANTIC_INTRINSIC_SIMD_SUB},
            {"mul", SEMANTIC_INTRINSIC_SIMD_MUL},
            {"min", SEMANTIC_INTRINSIC_SIMD_MIN},
            {"max", SEMANTIC_INTRINSIC_SIMD_MAX},
            {"negate", SEMANTIC_INTRINSIC_SIMD_NEGATE},
            {"abs", SEMANTIC_INTRINSIC_SIMD_ABS},
            {"div", SEMANTIC_INTRINSIC_SIMD_DIV},
            {"sqrt", SEMANTIC_INTRINSIC_SIMD_SQRT},
            {"mul_add", SEMANTIC_INTRINSIC_SIMD_MUL_ADD},
            {"fma", SEMANTIC_INTRINSIC_SIMD_FMA},
            {"floor", SEMANTIC_INTRINSIC_SIMD_FLOOR},
            {"ceil", SEMANTIC_INTRINSIC_SIMD_CEIL},
            {"trunc", SEMANTIC_INTRINSIC_SIMD_TRUNC},
            {"round_even", SEMANTIC_INTRINSIC_SIMD_ROUND_EVEN},
            {"is_nan", SEMANTIC_INTRINSIC_SIMD_IS_NAN},
            {"is_finite", SEMANTIC_INTRINSIC_SIMD_IS_FINITE},
            {"bit_and", SEMANTIC_INTRINSIC_SIMD_BIT_AND},
            {"bit_or", SEMANTIC_INTRINSIC_SIMD_BIT_OR},
            {"bit_xor", SEMANTIC_INTRINSIC_SIMD_BIT_XOR},
            {"bit_not", SEMANTIC_INTRINSIC_SIMD_BIT_NOT},
            {"bit_and_not", SEMANTIC_INTRINSIC_SIMD_BIT_AND_NOT},
            {"shift_left", SEMANTIC_INTRINSIC_SIMD_SHIFT_LEFT},
            {"shift_right", SEMANTIC_INTRINSIC_SIMD_SHIFT_RIGHT},
            {"shift_left_lanes", SEMANTIC_INTRINSIC_SIMD_SHIFT_LEFT_LANES},
            {"shift_right_lanes", SEMANTIC_INTRINSIC_SIMD_SHIFT_RIGHT_LANES},
            {"saturating_add", SEMANTIC_INTRINSIC_SIMD_SATURATING_ADD},
            {"saturating_sub", SEMANTIC_INTRINSIC_SIMD_SATURATING_SUB},
            {"lanes_equal", SEMANTIC_INTRINSIC_SIMD_LANES_EQUAL},
            {"lanes_not_equal", SEMANTIC_INTRINSIC_SIMD_LANES_NOT_EQUAL},
            {"lanes_less_than", SEMANTIC_INTRINSIC_SIMD_LANES_LESS_THAN},
            {"lanes_less_equal", SEMANTIC_INTRINSIC_SIMD_LANES_LESS_EQUAL},
            {"lanes_greater_than", SEMANTIC_INTRINSIC_SIMD_LANES_GREATER_THAN},
            {"lanes_greater_equal", SEMANTIC_INTRINSIC_SIMD_LANES_GREATER_EQUAL},
            {"select", SEMANTIC_INTRINSIC_SIMD_SELECT},
            {"reduce_add", SEMANTIC_INTRINSIC_SIMD_REDUCE_ADD},
            {"reduce_min", SEMANTIC_INTRINSIC_SIMD_REDUCE_MIN},
            {"reduce_max", SEMANTIC_INTRINSIC_SIMD_REDUCE_MAX},
            {"reduce_bit_and", SEMANTIC_INTRINSIC_SIMD_REDUCE_BIT_AND},
            {"reduce_bit_or", SEMANTIC_INTRINSIC_SIMD_REDUCE_BIT_OR},
            {"reduce_bit_xor", SEMANTIC_INTRINSIC_SIMD_REDUCE_BIT_XOR},
            {"interleave_low", SEMANTIC_INTRINSIC_SIMD_INTERLEAVE_LOW},
            {"interleave_high", SEMANTIC_INTRINSIC_SIMD_INTERLEAVE_HIGH},
            {"deinterleave_even", SEMANTIC_INTRINSIC_SIMD_DEINTERLEAVE_EVEN},
            {"deinterleave_odd", SEMANTIC_INTRINSIC_SIMD_DEINTERLEAVE_ODD},
            {"reverse", SEMANTIC_INTRINSIC_SIMD_REVERSE},
            {"splat_lane", SEMANTIC_INTRINSIC_SIMD_SPLAT_LANE},
            {"rotate_left", SEMANTIC_INTRINSIC_SIMD_ROTATE_LEFT},
            {"swizzle", SEMANTIC_INTRINSIC_SIMD_SWIZZLE},
            {"low_half", SEMANTIC_INTRINSIC_SIMD_LOW_HALF},
            {"high_half", SEMANTIC_INTRINSIC_SIMD_HIGH_HALF},
            {"from_halves", SEMANTIC_INTRINSIC_SIMD_FROM_HALVES},
            {"cast", SEMANTIC_INTRINSIC_SIMD_CAST},
        };
        for (size_t i = 0; i < 62u; ++i) {
            require_core_assoc_intrinsic(ctx, core_root, ctx->core_simd_sym, kSimdIntrinsics[i].name, true, kSimdIntrinsics[i].kind);
        }
    }

    bool mask_ok = (ctx->core_simd_mask_sym != NULL && ctx->core_simd_mask_sym->kind == SEMA_SYM_TYPE &&
                    ctx->core_simd_mask_sym->visibility == SEMA_VIS_PUBLIC && ctx->core_simd_mask_sym->is_generic &&
                    ctx->core_simd_mask_sym->anns.is_intrinsic && !ctx->core_simd_mask_sym->anns.has_align &&
                    ctx->core_simd_mask_sym->ast_decl->kind == SYNTAX_KIND_STRUCT_DECL &&
                    !((const SyntaxStructDecl *)ctx->core_simd_mask_sym->ast_decl)->has_body &&
                    ((const SyntaxStructDecl *)ctx->core_simd_mask_sym->ast_decl)->generic_parameters.count == 2u &&
                    ((const SyntaxStructDecl *)ctx->core_simd_mask_sym->ast_decl)->require_clauses.count > 0u);
    if (!mask_ok) {
        sema_emit_error_msg(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, ctx->core_project_id, 0,
            ctx->core_simd_mask_sym ? ctx->core_simd_mask_sym->source : NULL,
            ctx->core_simd_mask_sym ? ctx->core_simd_mask_sym->span : (Span){0, 0},
            "missing or invalid core::SimdMask$[T, N] @intrinsic struct");
    } else {
        static const struct { const char *name; SemanticIntrinsicKind kind; } kMaskIntrinsics[18] = {
            {"splat", SEMANTIC_INTRINSIC_SIMD_MASK_SPLAT},
            {"from_array", SEMANTIC_INTRINSIC_SIMD_MASK_FROM_ARRAY},
            {"to_array", SEMANTIC_INTRINSIC_SIMD_MASK_TO_ARRAY},
            {"from_bitmask", SEMANTIC_INTRINSIC_SIMD_MASK_FROM_BITMASK},
            {"to_bitmask", SEMANTIC_INTRINSIC_SIMD_MASK_TO_BITMASK},
            {"cast", SEMANTIC_INTRINSIC_SIMD_MASK_CAST},
            {"extract", SEMANTIC_INTRINSIC_SIMD_MASK_EXTRACT},
            {"replace", SEMANTIC_INTRINSIC_SIMD_MASK_REPLACE},
            {"bit_and", SEMANTIC_INTRINSIC_SIMD_MASK_BIT_AND},
            {"bit_or", SEMANTIC_INTRINSIC_SIMD_MASK_BIT_OR},
            {"bit_xor", SEMANTIC_INTRINSIC_SIMD_MASK_BIT_XOR},
            {"bit_not", SEMANTIC_INTRINSIC_SIMD_MASK_BIT_NOT},
            {"bit_and_not", SEMANTIC_INTRINSIC_SIMD_MASK_BIT_AND_NOT},
            {"any", SEMANTIC_INTRINSIC_SIMD_MASK_ANY},
            {"all", SEMANTIC_INTRINSIC_SIMD_MASK_ALL},
            {"low_half", SEMANTIC_INTRINSIC_SIMD_MASK_LOW_HALF},
            {"high_half", SEMANTIC_INTRINSIC_SIMD_MASK_HIGH_HALF},
            {"from_halves", SEMANTIC_INTRINSIC_SIMD_MASK_FROM_HALVES},
        };
        for (size_t i = 0; i < 18u; ++i) {
            require_core_assoc_intrinsic(ctx, core_root, ctx->core_simd_mask_sym, kMaskIntrinsics[i].name, true, kMaskIntrinsics[i].kind);
        }
    }
}

static void check_all_core_intrinsics_in_ns(SemaContext *ctx, const SemaNamespace *ns) {
    for (size_t i = 0; i < ns->symbols.count; ++i) {
        const SemaSymbol *sym = ns->symbols.data[i];
        if (sym->anns.is_intrinsic) {
            if (sym->visibility != SEMA_VIS_PUBLIC) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, sym->project_id, sym->unit_index, sym->source, sym->span);
            }
            if (sym->kind == SEMA_SYM_TYPE) {
                bool is_known_prim = (sym == ctx->core_simd_sym || sym == ctx->core_simd_mask_sym);
                for (size_t p = 0; p < 13; ++p) {
                    if (ctx->core_prim_syms[p] == sym) is_known_prim = true;
                }
                if (!is_known_prim) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, sym->project_id, sym->unit_index, sym->source, sym->span);
                }
            } else if (sym->kind == SEMA_SYM_LET) {
                const SyntaxLetDecl *ld = (const SyntaxLetDecl *)sym->ast_decl;
                if (!sym->is_core_bool_const || ld->initializer != NULL ||
                    sym->binding_type_id != ctx->core_types.type_bool) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, sym->project_id, sym->unit_index, sym->source, sym->span);
                }
            } else if (sym->kind == SEMA_SYM_FUNC && !sym->is_generic && sym->sig_resolved) {
                if (!verify_non_generic_intrinsic_signature(ctx, &ctx->functions.data[sym->func_id])) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, sym->project_id, sym->unit_index, sym->source, sym->span);
                }
            } else if (sym->kind == SEMA_SYM_FUNC && sym->is_generic) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, sym->project_id, sym->unit_index, sym->source, sym->span);
            }
        }
        if (sym->kind == SEMA_SYM_TYPE) {
            for (size_t a = 0; a < sym->assoc_decls.count; ++a) {
                const SemaAssocDecl *ad = sym->assoc_decls.data[a];
                if (!ad->anns.is_intrinsic) continue;
                if (ad->visibility != SEMA_VIS_PUBLIC || !ad->is_func) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, ad->project_id, ad->unit_index, ad->source, ad->span);
                } else if (!ad->is_generic && ad->sig_resolved) {
                    if (!verify_non_generic_intrinsic_signature(ctx, &ctx->functions.data[ad->func_id])) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, ad->project_id, ad->unit_index, ad->source, ad->span);
                    }
                } else if (ad->is_generic) {
                    SemanticIntrinsicInfo info;
                    if (!sema_classify_core_intrinsic_func(ctx, ns, sym, ad->name, (const SyntaxFuncDecl *)ad->ast_decl, &info) ||
                        !verify_generic_assoc_intrinsic_signature(ctx, ns, ad, info.kind)) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, ad->project_id, ad->unit_index, ad->source, ad->span);
                    }
                }
            }
        }
    }
    for (size_t i = 0; i < ns->children.count; ++i) {
        check_all_core_intrinsics_in_ns(ctx, ns->children.data[i]);
    }
}

void sema_verify_core_contract(SemaContext *ctx) {
    uint32_t cp = ctx->core_project_id;
    SemaNamespace *core_root = ctx->projects[cp].root_ns;

    /* Verify true, false */
    SemaSymbol *sym_true = sema_lookup_in_ns(core_root, AE_STRING_VIEW_LIT("true"));
    SemaSymbol *sym_false = sema_lookup_in_ns(core_root, AE_STRING_VIEW_LIT("false"));
    if (sym_true == NULL || !sym_true->is_core_bool_const || sym_true->visibility != SEMA_VIS_PUBLIC ||
        sym_false == NULL || !sym_false->is_core_bool_const || sym_false->visibility != SEMA_VIS_PUBLIC) {
        sema_emit_error_msg(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, cp, 0, NULL, (Span){0, 0}, "missing core true/false intrinsic");
    }

    /* Verify trap */
    if (ctx->core_trap_sym == NULL || ctx->core_trap_sym->kind != SEMA_SYM_FUNC ||
        ctx->core_trap_sym->visibility != SEMA_VIS_PUBLIC || !ctx->core_trap_sym->anns.is_intrinsic ||
        !ctx->core_trap_sym->sig_resolved) {
        sema_emit_error_msg(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, cp, 0, NULL, (Span){0, 0}, "missing or invalid core::trap");
    }

    /* Verify String: @public struct String { data: &readonly u8, len: usize } (no @align, no @intrinsic) */
    bool string_ok = false;
    if (ctx->core_string_sym != NULL && ctx->core_string_sym->kind == SEMA_SYM_TYPE &&
        ctx->core_string_sym->visibility == SEMA_VIS_PUBLIC && !ctx->core_string_sym->is_generic &&
        !ctx->core_string_sym->anns.is_intrinsic && !ctx->core_string_sym->anns.has_align &&
        ctx->core_string_sym->layout_state == 2) {
        const SemanticType *st = sema_get_type(ctx, ctx->core_types.type_string);
        SemanticTypeId ro_u8 = sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_READONLY, ctx->core_types.type_u8);
        if (st != NULL && st->kind == SEMANTIC_TYPE_STRUCT && st->data.record.fields.count == 2 &&
            sv_eq_lit(st->data.record.fields.data[0].name, "data") &&
            st->data.record.fields.data[0].type_id == ro_u8 &&
            sema_field_visible_from(ctx, ctx->core_types.type_string, 0, UINT32_MAX) &&
            sv_eq_lit(st->data.record.fields.data[1].name, "len") &&
            st->data.record.fields.data[1].type_id == ctx->core_types.type_usize &&
            sema_field_visible_from(ctx, ctx->core_types.type_string, 1, UINT32_MAX)) {
            string_ok = true;
        }
    }
    if (!string_ok) {
        sema_emit_error_msg(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, cp, 0,
            ctx->core_string_sym ? ctx->core_string_sym->source : NULL,
            ctx->core_string_sym ? ctx->core_string_sym->span : (Span){0, 0},
            "invalid core::String layout contract");
    }

    /* Verify View$[T] */
    bool view_ok = false;
    if (ctx->core_view_sym != NULL && ctx->core_view_sym->kind == SEMA_SYM_TYPE &&
        ctx->core_view_sym->visibility == SEMA_VIS_PUBLIC && ctx->core_view_sym->is_generic &&
        !ctx->core_view_sym->anns.is_intrinsic && !ctx->core_view_sym->anns.has_align &&
        ctx->core_view_sym->ast_decl->kind == SYNTAX_KIND_STRUCT_DECL) {
        const SyntaxStructDecl *sd = (const SyntaxStructDecl *)ctx->core_view_sym->ast_decl;
        const SemanticType *st = sema_get_type(ctx, ctx->core_types.type_u8_view);
        SemanticTypeId ro_u8 = sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_READONLY, ctx->core_types.type_u8);
        if (sd->generic_parameters.count == 1 && st != NULL && st->kind == SEMANTIC_TYPE_STRUCT &&
            st->data.record.fields.count == 2 &&
            sv_eq_lit(st->data.record.fields.data[0].name, "data") &&
            st->data.record.fields.data[0].type_id == ro_u8 &&
            sema_field_visible_from(ctx, ctx->core_types.type_u8_view, 0, UINT32_MAX) &&
            sv_eq_lit(st->data.record.fields.data[1].name, "len") &&
            st->data.record.fields.data[1].type_id == ctx->core_types.type_usize &&
            sema_field_visible_from(ctx, ctx->core_types.type_u8_view, 1, UINT32_MAX)) {
            view_ok = true;
        }
    }
    if (!view_ok) {
        sema_emit_error_msg(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, cp, 0,
            ctx->core_view_sym ? ctx->core_view_sym->source : NULL,
            ctx->core_view_sym ? ctx->core_view_sym->span : (Span){0, 0},
            "invalid core::View$[T] layout contract");
    }

    /* Verify Status$[E]: u8 { Ok, Err: E } */
    bool status_ok = false;
    if (ctx->core_status_sym != NULL && ctx->core_status_sym->kind == SEMA_SYM_TYPE &&
        ctx->core_status_sym->visibility == SEMA_VIS_PUBLIC && ctx->core_status_sym->is_generic &&
        !ctx->core_status_sym->anns.is_intrinsic &&
        ctx->core_status_sym->ast_decl->kind == SYNTAX_KIND_VARIANT_DECL) {
        const SyntaxVariantDecl *vd = (const SyntaxVariantDecl *)ctx->core_status_sym->ast_decl;
        if (vd->generic_parameters.count == 1 && vd->has_body && vd->cases.count == 2) {
            SemaGenericArg sargs[1] = {
                {.is_const = false, .type_id = ctx->core_types.type_u32},
            };
            SemanticTypeId stid = sema_instantiate_generic_type(
                ctx, ctx->core_status_sym, sargs, 1, cp, 0, ctx->core_status_sym->source, ctx->core_status_sym->span
            );
            const SemanticType *st = sema_get_type(ctx, stid);
            if (st != NULL && st->kind == SEMANTIC_TYPE_VARIANT &&
                st->data.variant_info.tag_type_id == ctx->core_types.type_u8 &&
                st->data.variant_info.cases.count == 2 &&
                sv_eq_lit(st->data.variant_info.cases.data[0].name, "Ok") &&
                st->data.variant_info.cases.data[0].payload_type_id == SEMANTIC_INVALID_ID &&
                sv_eq_lit(st->data.variant_info.cases.data[1].name, "Err") &&
                st->data.variant_info.cases.data[1].payload_type_id == ctx->core_types.type_u32) {
                status_ok = true;
            }
        }
    }
    if (!status_ok) {
        sema_emit_error_msg(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, cp, 0,
            ctx->core_status_sym ? ctx->core_status_sym->source : NULL,
            ctx->core_status_sym ? ctx->core_status_sym->span : (Span){0, 0},
            "invalid core::Status$[E] layout contract");
    }

    /* Validate every @intrinsic declaration in core & require all 90 trusted intrinsics exist */
    check_all_core_intrinsics_in_ns(ctx, core_root);
    verify_all_required_core_intrinsics(ctx, core_root);
}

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
        case SEMA_SYMTYPE_ARRAY:
            if (is_direct) return false;
            return check_c_abi_type_recursive(ctx, st->data.array_info.elem_tid, false);
        case SEMA_SYMTYPE_GENERIC_APP: {
            const SemaSymbol *tsym = st->data.generic_app.template_sym;
            if (tsym == ctx->core_simd_sym || tsym == ctx->core_simd_mask_sym) return false;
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
            /* @export let must directly initialize via @static(...) or @const(...) */
            if (body_or_init == NULL || body_or_init->kind != SYNTAX_KIND_BUILTIN_EXPR) {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_FFI_DECL, project_id, unit_index, source, span);
                return false;
            }
            const SyntaxBuiltinExpr *be = (const SyntaxBuiltinExpr *)body_or_init;
            if (!sv_eq_lit(be->name->value, "static") && !sv_eq_lit(be->name->value, "const")) {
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

static void collect_entry_in_ns(SemaContext *ctx, const SemaNamespace *ns) {
    for (size_t i = 0; i < ns->symbols.count; ++i) {
        const SemaSymbol *sym = ns->symbols.data[i];
        if (sym->kind != SEMA_SYM_FUNC || !sym->anns.is_entry) continue;
        ctx->entry_count += 1;
        if (ctx->entry_count > 1) {
            sema_emit_error(ctx, SEMANTIC_ERROR_MULTIPLE_ENTRIES, sym->project_id, sym->unit_index, sym->source, sym->span);
            continue;
        }
        const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)sym->ast_decl;
        if (sym->is_generic || fd->body == NULL || !sym->sig_resolved) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ENTRY_SIGNATURE, sym->project_id, sym->unit_index, sym->source, sym->span);
            continue;
        }
        const SemanticFunction *fn = &ctx->functions.data[sym->func_id];
        if (fn->call_conv != SEMANTIC_CALL_CONV_DEFAULT ||
            fn->parameter_count != 0 ||
            (fn->return_kind != SEMANTIC_RETURN_NONE && fn->return_kind != SEMANTIC_RETURN_NEVER)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_ENTRY_SIGNATURE, sym->project_id, sym->unit_index, sym->source, sym->span);
            continue;
        }
        ctx->has_entry = true;
        ctx->entry_func_id = sym->func_id;
        ctx->functions.data[sym->func_id].is_entry = true;
    }
    for (size_t i = 0; i < ns->children.count; ++i) {
        collect_entry_in_ns(ctx, ns->children.data[i]);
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
            if (sym->anns.is_export || sym->anns.is_import) {
                fn->link_name = ae_string_view_clone(ctx->result_arena, sym->anns.external_symbol);
            } else if (sym->anns.is_intrinsic) {
                fn->link_name = sema_arena_printf(
                    ctx->result_arena, "_AE_intrinsic_%u_%.*s",
                    fn->id, (int)sym->name.length, sym->name.data
                );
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
                    if (ad->anns.is_intrinsic) {
                        fn->link_name = sema_arena_printf(
                            ctx->result_arena, "_AE_intrinsic_%u_%.*s",
                            fn->id, (int)ad->name.length, ad->name.data
                        );
                    } else {
                        fn->link_name = sema_make_internal_link_name(ctx, ad->project_id, ns, sym, ad->name, NULL, 0);
                    }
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
    if (ctx->options->kind == SEMANTIC_BUILD_KIND_NORMAL) {
        collect_entry_in_ns(ctx, ctx->projects[ctx->entry_project_id].root_ns);
    } else if (ctx->options->kind == SEMANTIC_BUILD_KIND_TEST) {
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
    /* Ensure generic instances also have deterministic link_names */
    for (size_t i = 0; i < ctx->gfunc_insts.count; ++i) {
        const SemaGenericFuncInst *fi = &ctx->gfunc_insts.data[i];
        SemanticFunction *fn = &ctx->functions.data[fi->concrete_fid];
        if (fn->link_name.length == 0) {
            if (fn->linkage == SEMANTIC_LINKAGE_INTRINSIC) {
                fn->link_name = sema_arena_printf(
                    ctx->result_arena, "_AE_intrinsic_%u_%.*s",
                    fn->id, (int)fi->ast_decl->name->value.length, fi->ast_decl->name->value.data
                );
            } else {
                fn->link_name = sema_make_internal_link_name(
                    ctx, fi->decl_project_id, fi->decl_ns, fi->owner_type_sym,
                    fi->ast_decl->name->value, fi->args, fi->total_arg_count
                );
            }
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
