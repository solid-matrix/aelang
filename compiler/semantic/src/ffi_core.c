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
            if (sv_eq_lit(func_name, "set_bytes") &&
                decl->generic_parameters.count == 0 && decl->parameters.count == 3 &&
                decl->return_kind == SYNTAX_RETURN_NONE) {
                out_info->kind = SEMANTIC_INTRINSIC_SET_BYTES;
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

        return false;
    }

    /* 2b. Unsigned primitive bit operations & 2c. Floating-point hardware operations */
    if (decl->generic_parameters.count != 0) {
        return false;
    }
    SemanticTypeId otid = owner_type_sym->type_id;
    const SemanticType *ot = sema_get_type(ctx, otid);
    if (ot == NULL) return false;

    if (sema_type_is_float(ctx, otid)) {
        if (sv_eq_lit(func_name, "sqrt") && decl->parameters.count == 1 && decl->return_kind == SYNTAX_RETURN_TYPE) {
            out_info->kind = SEMANTIC_INTRINSIC_SQRT;
            out_info->target_type_id = otid;
            return true;
        }
        return false;
    }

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
    if (sv_eq_lit(func_name, "mul_hi") && ot->kind == SEMANTIC_TYPE_U64 &&
        decl->parameters.count == 2 && decl->return_kind == SYNTAX_RETURN_TYPE) {
        out_info->kind = SEMANTIC_INTRINSIC_MUL_HI;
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
        return ps.count == 1 && ps.data[0] == t && rk == SEMANTIC_RETURN_VALUE && rtid == t;
    case SEMANTIC_INTRINSIC_MUL_HI:
        return ps.count == 2 && ps.data[0] == t && ps.data[1] == t &&
               rk == SEMANTIC_RETURN_VALUE && rtid == t;
    case SEMANTIC_INTRINSIC_COPY_BYTES:
    case SEMANTIC_INTRINSIC_MOVE_BYTES:
        return ps.count == 3 &&
               ps.data[0] == sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_WRITEONLY, ctx->core_types.type_u8) &&
               ps.data[1] == sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_READONLY, ctx->core_types.type_u8) &&
               ps.data[2] == ctx->core_types.type_usize &&
               rk == SEMANTIC_RETURN_NONE;
    case SEMANTIC_INTRINSIC_SET_BYTES:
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

static bool verify_generic_assoc_intrinsic_signature(
    SemaContext *ctx,
    const SemaNamespace *ns,
    const SemaAssocDecl *ad,
    SemanticIntrinsicKind kind
) {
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
        if (fd->parameters.count != 3 || fd->return_kind != SYNTAX_RETURN_TYPE || ctx->core_result_sym == NULL) {
            return false;
        }
        const SyntaxCallParameter *p0 = (const SyntaxCallParameter *)fd->parameters.data[0];
        const SyntaxCallParameter *p1 = (const SyntaxCallParameter *)fd->parameters.data[1];
        const SyntaxCallParameter *p2 = (const SyntaxCallParameter *)fd->parameters.data[2];
        SemanticTypeId p0_tid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, p0->type, false, &subst, NULL);
        SemanticTypeId p1_tid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, p1->type, false, &subst, NULL);
        SemanticTypeId p2_tid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, p2->type, false, &subst, NULL);
        SemanticTypeId ret_tid = sema_resolve_type(ctx, ad->project_id, ad->unit_index, ns, ad->source, fd->return_type, false, &subst, NULL);
        SemaGenericArg rargs[2] = {
            {.is_const = false, .type_id = tparam},
            {.is_const = false, .type_id = tparam},
        };
        SemanticTypeId exp_ret = sema_intern_sym_generic_app(ctx, ctx->core_result_sym, rargs, 2);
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
    require_core_assoc_intrinsic(ctx, core_root, mem_sym, "set_bytes", false, SEMANTIC_INTRINSIC_SET_BYTES);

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
    require_core_assoc_intrinsic(ctx, core_root, ctx->core_prim_syms[SEMANTIC_TYPE_U64], "mul_hi", false, SEMANTIC_INTRINSIC_MUL_HI);

    /* 4. 2 floating-point hardware operations */
    require_core_assoc_intrinsic(ctx, core_root, ctx->core_prim_syms[SEMANTIC_TYPE_F32], "sqrt", false, SEMANTIC_INTRINSIC_SQRT);
    require_core_assoc_intrinsic(ctx, core_root, ctx->core_prim_syms[SEMANTIC_TYPE_F64], "sqrt", false, SEMANTIC_INTRINSIC_SQRT);
}

static void check_all_core_intrinsics_in_ns(SemaContext *ctx, const SemaNamespace *ns) {
    for (size_t i = 0; i < ns->symbols.count; ++i) {
        const SemaSymbol *sym = ns->symbols.data[i];
        if (sym->anns.is_intrinsic) {
            if (sym->visibility != SEMA_VIS_PUBLIC) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, sym->project_id, sym->unit_index, sym->source, sym->span);
            }
            if (sym->kind == SEMA_SYM_TYPE) {
                bool is_known_prim = false;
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

    /* Verify Slice$[T] */
    bool slice_ok = false;
    if (ctx->core_slice_sym != NULL && ctx->core_slice_sym->kind == SEMA_SYM_TYPE &&
        ctx->core_slice_sym->visibility == SEMA_VIS_PUBLIC && ctx->core_slice_sym->is_generic &&
        !ctx->core_slice_sym->anns.is_intrinsic && !ctx->core_slice_sym->anns.has_align &&
        ctx->core_slice_sym->ast_decl->kind == SYNTAX_KIND_STRUCT_DECL) {
        const SyntaxStructDecl *sd = (const SyntaxStructDecl *)ctx->core_slice_sym->ast_decl;
        const SemanticType *st = sema_get_type(ctx, ctx->core_types.type_u8_slice);
        SemanticTypeId ro_u8 = sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_READONLY, ctx->core_types.type_u8);
        if (sd->generic_parameters.count == 1 && st != NULL && st->kind == SEMANTIC_TYPE_STRUCT &&
            st->data.record.fields.count == 2 &&
            sv_eq_lit(st->data.record.fields.data[0].name, "data") &&
            st->data.record.fields.data[0].type_id == ro_u8 &&
            sema_field_visible_from(ctx, ctx->core_types.type_u8_slice, 0, UINT32_MAX) &&
            sv_eq_lit(st->data.record.fields.data[1].name, "len") &&
            st->data.record.fields.data[1].type_id == ctx->core_types.type_usize &&
            sema_field_visible_from(ctx, ctx->core_types.type_u8_slice, 1, UINT32_MAX)) {
            slice_ok = true;
        }
    }
    if (!slice_ok) {
        sema_emit_error_msg(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, cp, 0,
            ctx->core_slice_sym ? ctx->core_slice_sym->source : NULL,
            ctx->core_slice_sym ? ctx->core_slice_sym->span : (Span){0, 0},
            "invalid core::Slice$[T] layout contract");
    }

    /* Verify Result$[T, E]: u8 { Ok: T, Err: E } */
    bool result_ok = false;
    if (ctx->core_result_sym != NULL && ctx->core_result_sym->kind == SEMA_SYM_TYPE &&
        ctx->core_result_sym->visibility == SEMA_VIS_PUBLIC && ctx->core_result_sym->is_generic &&
        !ctx->core_result_sym->anns.is_intrinsic &&
        ctx->core_result_sym->ast_decl->kind == SYNTAX_KIND_VARIANT_DECL) {
        const SyntaxVariantDecl *vd = (const SyntaxVariantDecl *)ctx->core_result_sym->ast_decl;
        if (vd->generic_parameters.count == 2 && vd->has_body && vd->cases.count == 2) {
            SemaGenericArg rargs[2] = {
                {.is_const = false, .type_id = ctx->core_types.type_u8},
                {.is_const = false, .type_id = ctx->core_types.type_u32},
            };
            SemanticTypeId rtid = sema_instantiate_generic_type(
                ctx, ctx->core_result_sym, rargs, 2, cp, 0, ctx->core_result_sym->source, ctx->core_result_sym->span
            );
            const SemanticType *rt = sema_get_type(ctx, rtid);
            if (rt != NULL && rt->kind == SEMANTIC_TYPE_VARIANT &&
                rt->data.variant_info.tag_type_id == ctx->core_types.type_u8 &&
                rt->data.variant_info.cases.count == 2 &&
                sv_eq_lit(rt->data.variant_info.cases.data[0].name, "Ok") &&
                rt->data.variant_info.cases.data[0].payload_type_id == ctx->core_types.type_u8 &&
                sv_eq_lit(rt->data.variant_info.cases.data[1].name, "Err") &&
                rt->data.variant_info.cases.data[1].payload_type_id == ctx->core_types.type_u32) {
                result_ok = true;
            }
        }
    }
    if (!result_ok) {
        sema_emit_error_msg(ctx, SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, cp, 0,
            ctx->core_result_sym ? ctx->core_result_sym->source : NULL,
            ctx->core_result_sym ? ctx->core_result_sym->span : (Span){0, 0},
            "invalid core::Result$[T, E] layout contract");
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
            const SyntaxNode *d = st->data.generic_app.template_sym->ast_decl;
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
    SemaExtSym *entry = NULL;
    for (size_t i = 0; i < ctx->ext_syms.count; ++i) {
        if (ae_string_view_equal(ctx->ext_syms.data[i].name, anns->external_symbol)) {
            entry = &ctx->ext_syms.data[i];
            break;
        }
    }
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
        sema_ext_sym_vec_push(&ctx->ext_syms, ne);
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
