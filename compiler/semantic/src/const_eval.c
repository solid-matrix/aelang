#include "sema_internal.h"

#include <math.h>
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
);

static bool eval_unary_expr(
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
    (void)allow_reloc;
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
        if (sema_tid_is_valid(opv.type_id)) {
            const SemanticType *ot = sema_get_type(ctx, opv.type_id);
            if (ue->op == SYNTAX_OPERATOR_NEGATIVE) {
                if (!sema_type_is_signed_int(ctx, opv.type_id) && !sema_type_is_float(ctx, opv.type_id)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, expr->span);
                    return false;
                }
                out_val->type_id = opv.type_id;
            } else if (ue->op == SYNTAX_OPERATOR_LOGICAL_NOT) {
                if (ot == NULL || ot->kind != SEMANTIC_TYPE_BOOL) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, expr->span);
                    return false;
                }
                out_val->type_id = ctx->core_types.type_bool;
            } else if (ue->op == SYNTAX_OPERATOR_BITWISE_NOT) {
                if (!sema_type_is_integer(ctx, opv.type_id) && (ot == NULL || ot->kind != SEMANTIC_TYPE_ENUM)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, expr->span);
                    return false;
                }
                out_val->type_id = opv.type_id;
            } else {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, expr->span);
                return false;
            }
        }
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
            out_val->data.float_bits = opv.data.float_bits ^ sign_bit;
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

static bool eval_binary_expr(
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
        if (sema_tid_is_valid(lv.type_id) && lv.type_id != ctx->core_types.type_bool) {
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
        if (sema_tid_is_valid(rv.type_id) && rv.type_id != ctx->core_types.type_bool) {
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
        if (sema_tid_is_valid(lv.type_id) && sema_tid_is_valid(rv.type_id)) {
            if (be->op == SYNTAX_OPERATOR_SHIFT_LEFT || be->op == SYNTAX_OPERATOR_SHIFT_RIGHT) {
                if (!sema_type_is_integer(ctx, lv.type_id) || rv.type_id != ctx->core_types.type_usize) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, be->op_span);
                    return false;
                }
                out_val->type_id = lv.type_id;
            } else if (be->op == SYNTAX_OPERATOR_EQUAL || be->op == SYNTAX_OPERATOR_NOT_EQUAL) {
                SyntaxReferenceModifier lm, rm;
                SemanticTypeId lp, rp;
                const SemanticTypeId *fp;
                size_t fpc;
                SemanticCallConv fcc;
                SemanticReturnKind frk;
                SemanticTypeId frt;
                bool ok = false;
                if (sema_unpack_ref_type(ctx, lv.type_id, &lm, &lp) &&
                    sema_unpack_ref_type(ctx, rv.type_id, &rm, &rp)) {
                    ok = sema_types_equal(ctx, lp, rp, true);
                } else if (sema_unpack_func_type(ctx, lv.type_id, &fp, &fpc, &fcc, &frk, &frt) &&
                           sema_types_equal(ctx, lv.type_id, rv.type_id, true)) {
                    ok = true;
                } else if (sema_types_equal(ctx, lv.type_id, rv.type_id, true)) {
                    const SemanticType *lt0 = sema_get_type(ctx, lv.type_id);
                    if (lt0 != NULL && (lt0->kind == SEMANTIC_TYPE_BOOL || lt0->kind == SEMANTIC_TYPE_ENUM ||
                                        sema_type_is_integer(ctx, lv.type_id) || sema_type_is_float(ctx, lv.type_id))) {
                        ok = true;
                    }
                }
                if (!ok) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, be->op_span);
                    return false;
                }
                out_val->type_id = ctx->core_types.type_bool;
            } else if (be->op == SYNTAX_OPERATOR_LESS || be->op == SYNTAX_OPERATOR_LESS_EQUAL ||
                       be->op == SYNTAX_OPERATOR_GREATER || be->op == SYNTAX_OPERATOR_GREATER_EQUAL) {
                if (!sema_types_equal(ctx, lv.type_id, rv.type_id, true) ||
                    (!sema_type_is_integer(ctx, lv.type_id) && !sema_type_is_float(ctx, lv.type_id))) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, be->op_span);
                    return false;
                }
                out_val->type_id = ctx->core_types.type_bool;
            } else if (be->op == SYNTAX_OPERATOR_ADD || be->op == SYNTAX_OPERATOR_SUBTRACT ||
                       be->op == SYNTAX_OPERATOR_MULTIPLY || be->op == SYNTAX_OPERATOR_DIVIDE) {
                if (!sema_types_equal(ctx, lv.type_id, rv.type_id, true) ||
                    (!sema_type_is_integer(ctx, lv.type_id) && !sema_type_is_float(ctx, lv.type_id))) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, be->op_span);
                    return false;
                }
                out_val->type_id = lv.type_id;
            } else if (be->op == SYNTAX_OPERATOR_REMAINDER) {
                if (!sema_types_equal(ctx, lv.type_id, rv.type_id, true) || !sema_type_is_integer(ctx, lv.type_id)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, be->op_span);
                    return false;
                }
                out_val->type_id = lv.type_id;
            } else if (be->op == SYNTAX_OPERATOR_BITWISE_AND || be->op == SYNTAX_OPERATOR_BITWISE_OR ||
                       be->op == SYNTAX_OPERATOR_BITWISE_XOR) {
                const SemanticType *lt0 = sema_get_type(ctx, lv.type_id);
                if (!sema_types_equal(ctx, lv.type_id, rv.type_id, true) ||
                    (!sema_type_is_integer(ctx, lv.type_id) && (lt0 == NULL || lt0->kind != SEMANTIC_TYPE_ENUM))) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, be->op_span);
                    return false;
                }
                out_val->type_id = lv.type_id;
            } else {
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, be->op_span);
                return false;
            }
        } else if (be->op >= SYNTAX_OPERATOR_EQUAL && be->op <= SYNTAX_OPERATOR_GREATER_EQUAL) {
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
            double a = is_f32 ? (double)bits_to_f32(lv.data.float_bits) : bits_to_f64(lv.data.float_bits);
            double b = is_f32 ? (double)bits_to_f32(rv.data.float_bits) : bits_to_f64(rv.data.float_bits);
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
            float a = bits_to_f32(lv.data.float_bits);
            float b = bits_to_f32(rv.data.float_bits);
            float r = 0.0f;
            if (be->op == SYNTAX_OPERATOR_ADD) r = a + b;
            else if (be->op == SYNTAX_OPERATOR_SUBTRACT) r = a - b;
            else if (be->op == SYNTAX_OPERATOR_MULTIPLY) r = a * b;
            else r = a / b;
            out_val->data.float_bits = isnan(r) ? UINT64_C(0x7FC00000) : f32_to_bits(r);
        } else {
            double a = bits_to_f64(lv.data.float_bits);
            double b = bits_to_f64(rv.data.float_bits);
            double r = 0.0;
            if (be->op == SYNTAX_OPERATOR_ADD) r = a + b;
            else if (be->op == SYNTAX_OPERATOR_SUBTRACT) r = a - b;
            else if (be->op == SYNTAX_OPERATOR_MULTIPLY) r = a * b;
            else r = a / b;
            out_val->data.float_bits = isnan(r) ? UINT64_C(0x7FF8000000000000) : f64_to_bits(r);
        }
        return true;
    }

    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, project_id, unit_index, source, be->op_span);
    return false;
}

static bool eval_dot_expr(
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
        SemanticTypeId ptid = bt->data.ref_info.pointee_type_id;
        if (sema_type_is_complete(ctx, ptid)) {
            if (!sema_ensure_type_layout_ready(ctx, ptid, project_id, unit_index, source, expr->span)) {
                return false;
            }
        }
        bt = sema_get_type(ctx, base.type_id);
        uint32_t fidx = 0;
        SemanticTypeId ftid = SEMANTIC_INVALID_ID;
        uint32_t owner_proj = 0;
        if (!sema_lookup_record_field(ctx, ptid, de->member->value, &fidx, &ftid, NULL, &owner_proj)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, project_id, unit_index, source, de->member->header.span);
            return false;
        }
        if (!sema_field_visible_from(ctx, ptid, fidx, project_id)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, project_id, unit_index, source, de->member->header.span);
            return false;
        }
        if (!skip_runtime_checks &&
            (base.data.addr.kind == SEMA_ADDR_NULL ||
             (base.data.addr.kind == SEMA_ADDR_NUMERIC && base.data.addr.target == 0u))) {
            sema_emit_error(ctx, SEMANTIC_ERROR_CONST_EVAL_FAILURE, project_id, unit_index, source, expr->span);
            return false;
        }
        const SemanticType *pt = sema_get_type(ctx, ptid);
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
    if (!sema_ensure_type_layout_ready(ctx, base.type_id, project_id, unit_index, source, expr->span)) {
        return false;
    }
    bt = sema_get_type(ctx, base.type_id);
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
            *out_val = sema_eval_make_zero(ctx, ftid);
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
        if (base.kind == SEMA_EVAL_ZERO) {
            *out_val = sema_eval_make_zero(ctx, ftid);
            return true;
        }
        if (base.kind == SEMA_EVAL_UNION && base.data.union_val.field_index == fidx) {
            *out_val = *base.data.union_val.field_val;
            if (!allow_reloc && sema_eval_has_reloc(out_val)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                return false;
            }
            return true;
        }
        if (skip_runtime_checks) {
            *out_val = sema_eval_make_zero(ctx, ftid);
            return true;
        }
        /* Cross-field compile-time union punning is disallowed */
        sema_emit_error(ctx, SEMANTIC_ERROR_CONST_INVALID_REPRESENTATION, project_id, unit_index, source, expr->span);
        return false;
    }
    sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, project_id, unit_index, source, de->member->header.span);
    return false;
}

static bool eval_index_expr(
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
            *out_val = sema_eval_make_zero(ctx, bt->data.array_info.element_type_id);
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

static bool eval_is_as_expr(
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
    bool is_is = (expr->kind == SYNTAX_KIND_IS_EXPR);
    const SyntaxNode *lhs_node = is_is ? ((const SyntaxIsExpr *)expr)->expression : ((const SyntaxAsExpr *)expr)->expression;
    const SyntaxIdentifier *case_ident = is_is ? ((const SyntaxIsExpr *)expr)->case_name : ((const SyntaxAsExpr *)expr)->case_name;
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
    if (!sema_ensure_type_layout_ready(ctx, lv.type_id, project_id, unit_index, source, expr->span)) {
        return false;
    }
    const SemanticType *vt = sema_get_type(ctx, lv.type_id);
    if (vt == NULL || vt->kind != SEMANTIC_TYPE_VARIANT) {
        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_IS_OR_AS, project_id, unit_index, source, op_span);
        return false;
    }
    uint32_t cidx = 0;
    SemanticTypeId ptid = SEMANTIC_INVALID_ID;
    if (!sema_lookup_variant_case(ctx, lv.type_id, case_ident->value, &cidx, &ptid, NULL)) {
        sema_emit_error(ctx, SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, project_id, unit_index, source, case_ident->header.span);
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
        *out_val = sema_eval_make_zero(ctx, ptid);
    } else {
        *out_val = *lv.data.variant.payload;
    }
    if (!allow_reloc && sema_eval_has_reloc(out_val)) {
        sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
        return false;
    }
    return true;
}

static bool eval_composite_expr(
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
                if (!sema_ensure_type_layout_ready(ctx, vtid, project_id, unit_index, source, expr->span)) {
                    return false;
                }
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
    if (!sema_ensure_type_layout_ready(ctx, tid, project_id, unit_index, source, expr->span)) {
        return false;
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
        out_val->data.union_val.field_index = fidx;
        SemaEvalVal *fbox = (SemaEvalVal *)ae_arena_alloc(ctx->scratch, sizeof(SemaEvalVal), _Alignof(SemaEvalVal));
        *fbox = fv;
        out_val->data.union_val.field_val = fbox;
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

static bool eval_builtin_expr(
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
    const SyntaxBuiltinExpr *be = (const SyntaxBuiltinExpr *)expr;
    StringView bname = be->name->value;

    /* @offset and @uninit are runtime-only builtins (not compile-time constant expressions) */
    if (sv_eq_lit(bname, "offset") || sv_eq_lit(bname, "uninit")) {
        sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
        return false;
    }

    if (sv_eq_lit(bname, "filled")) {
        if (be->arguments.count != 2) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
            return false;
        }
        SemanticTypeId arr_tid = sema_resolve_type(
            ctx, project_id, unit_index, ns, source, be->arguments.data[0], false, subst, fn_ctx
        );
        if (!sema_tid_is_valid(arr_tid)) return false;
        SemanticTypeId elem_tid = SEMANTIC_INVALID_ID;
        bool has_len = false;
        uint64_t len = 0;
        if (!sema_unpack_array_type(ctx, arr_tid, &elem_tid, &has_len, &len)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[0]->span);
            return false;
        }
        SemaEvalVal elem_val;
        bool edep = false;
        if (!eval_expr_impl(
                ctx, project_id, unit_index, ns, source, be->arguments.data[1],
                allow_reloc, skip_runtime_checks, subst, fn_ctx, &elem_val, out_is_dependent ? &edep : NULL
            )) {
            return false;
        }
        if (sema_tid_is_symbolic(arr_tid) || edep) {
            if (!edep && sema_tid_is_valid(elem_val.type_id) &&
                !sema_type_assignable(ctx, elem_val.type_id, elem_tid, true)) {
                sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, project_id, unit_index, source, be->arguments.data[1]->span);
                return false;
            }
            if (out_is_dependent != NULL) *out_is_dependent = true;
            out_val->type_id = arr_tid;
            return true;
        }
        if (!sema_ensure_type_layout_ready(ctx, arr_tid, project_id, unit_index, source, expr->span)) {
            return false;
        }
        if (!sema_type_assignable(ctx, elem_val.type_id, elem_tid, false)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, project_id, unit_index, source, be->arguments.data[1]->span);
            return false;
        }
        elem_val.type_id = elem_tid;
        bool is_zero_elem = (elem_val.kind == SEMA_EVAL_ZERO);
        if (!is_zero_elem && sema_type_is_scalar(ctx, elem_tid)) {
            if (elem_val.kind == SEMA_EVAL_BOOL && !elem_val.data.bool_val) is_zero_elem = true;
            else if (elem_val.kind == SEMA_EVAL_INT && elem_val.data.int_bits == 0u) is_zero_elem = true;
            else if (elem_val.kind == SEMA_EVAL_FLOAT && elem_val.data.float_bits == 0u) is_zero_elem = true;
            else if (elem_val.kind == SEMA_EVAL_ADDR && elem_val.data.addr.kind == SEMA_ADDR_NULL) is_zero_elem = true;
        }
        if (is_zero_elem) {
            out_val->kind = SEMA_EVAL_ZERO;
            out_val->type_id = arr_tid;
            return true;
        }
        SemaEvalVal *evals = (SemaEvalVal *)ae_arena_calloc(ctx->scratch, (size_t)len, sizeof(SemaEvalVal));
        for (size_t i = 0; i < (size_t)len; ++i) {
            evals[i] = elem_val;
        }
        out_val->kind = SEMA_EVAL_ARRAY;
        out_val->type_id = arr_tid;
        out_val->data.seq.items = evals;
        out_val->data.seq.count = (size_t)len;
        return true;
    }

    SemaQueryBuiltinStatus qstatus = sema_try_eval_query_builtin(
        ctx, project_id, unit_index, ns, source, be, subst, fn_ctx, true, out_val, out_is_dependent
    );
    if (qstatus == SEMA_QUERY_BUILTIN_OK) return true;
    if (qstatus == SEMA_QUERY_BUILTIN_ERROR) return false;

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
            bool dst_conc = !sema_tid_is_symbolic(dst_tid);
            bool src_conc = sema_tid_is_valid(src.type_id) && !sema_tid_is_symbolic(src.type_id);
            if (sv_eq_lit(bname, "itoi")) {
                if ((dst_conc && !sema_type_is_integer(ctx, dst_tid)) ||
                    (src_conc && !sema_type_is_integer(ctx, src.type_id))) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                    return false;
                }
            } else if (sv_eq_lit(bname, "itof")) {
                if ((dst_conc && !sema_type_is_float(ctx, dst_tid)) ||
                    (src_conc && !sema_type_is_integer(ctx, src.type_id))) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                    return false;
                }
            } else if (sv_eq_lit(bname, "ftoi")) {
                if ((dst_conc && !sema_type_is_integer(ctx, dst_tid)) ||
                    (src_conc && !sema_type_is_float(ctx, src.type_id))) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                    return false;
                }
            } else if (sv_eq_lit(bname, "ftof")) {
                if ((dst_conc && !sema_type_is_float(ctx, dst_tid)) ||
                    (src_conc && !sema_type_is_float(ctx, src.type_id))) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                    return false;
                }
            } else if (sv_eq_lit(bname, "itoe")) {
                const SemanticType *dt = dst_conc ? sema_get_type(ctx, dst_tid) : NULL;
                if ((dst_conc && (dt == NULL || dt->kind != SEMANTIC_TYPE_ENUM)) ||
                    (dst_conc && src_conc && src.type_id != dt->data.enum_info.underlying_type_id)) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                    return false;
                }
            } else if (sv_eq_lit(bname, "bitcast")) {
                if ((dst_conc && !sema_type_is_scalar(ctx, dst_tid)) ||
                    (src_conc && !sema_type_is_scalar(ctx, src.type_id))) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
                    return false;
                }
            }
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
            if (dt->kind == SEMANTIC_TYPE_F32) {
                float f = sig ? (float)to_signed_i64(src.data.int_bits, sw)
                              : (float)(src.data.int_bits & sema_type_int_mask(ctx, src.type_id));
                out_val->data.float_bits = f32_to_bits(f);
            } else {
                double d = sig ? (double)to_signed_i64(src.data.int_bits, sw)
                               : (double)(src.data.int_bits & sema_type_int_mask(ctx, src.type_id));
                out_val->data.float_bits = f64_to_bits(d);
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
                           ? (double)bits_to_f32(src.data.float_bits)
                           : bits_to_f64(src.data.float_bits);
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
                float f = (float)bits_to_f64(src.data.float_bits);
                out_val->data.float_bits = isnan(f) ? UINT64_C(0x7FC00000) : f32_to_bits(f);
            } else {
                double d = (double)bits_to_f32(src.data.float_bits);
                out_val->data.float_bits = isnan(d) ? UINT64_C(0x7FF8000000000000) : f64_to_bits(d);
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
        /* @bitcast: compile-time restricted to scalar types; source float NaN rejected */
        if (!sema_ensure_type_layout_ready(ctx, dst_tid, project_id, unit_index, source, expr->span) ||
            !sema_ensure_type_layout_ready(ctx, src.type_id, project_id, unit_index, source, expr->span)) {
            return false;
        }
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
        if (!sema_type_is_scalar(ctx, dst_tid) || !sema_type_is_scalar(ctx, src.type_id)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
            return false;
        }
        if (sema_eval_has_reloc(&src)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER, project_id, unit_index, source, expr->span);
            return false;
        }
        if (skip_runtime_checks) {
            *out_val = sema_eval_make_zero(ctx, dst_tid);
            return true;
        }
        uint64_t raw_bits = 0;
        switch (src.kind) {
        case SEMA_EVAL_ZERO:
            raw_bits = 0u;
            break;
        case SEMA_EVAL_BOOL:
            raw_bits = src.data.bool_val ? 1u : 0u;
            break;
        case SEMA_EVAL_INT:
            raw_bits = src.data.int_bits & sema_type_int_mask(ctx, src.type_id);
            break;
        case SEMA_EVAL_FLOAT: {
            bool is_nan = (st->kind == SEMANTIC_TYPE_F32)
                              ? isnan(bits_to_f32(src.data.float_bits))
                              : isnan(bits_to_f64(src.data.float_bits));
            if (is_nan) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CONST_INVALID_REPRESENTATION, project_id, unit_index, source, expr->span);
                return false;
            }
            raw_bits = src.data.float_bits;
            break;
        }
        case SEMA_EVAL_ADDR:
            raw_bits = (src.data.addr.kind == SEMA_ADDR_NUMERIC) ? src.data.addr.target : 0u;
            break;
        default:
            sema_emit_error(ctx, SEMANTIC_ERROR_CONST_INVALID_REPRESENTATION, project_id, unit_index, source, expr->span);
            return false;
        }
        memset(out_val, 0, sizeof(*out_val));
        out_val->type_id = dst_tid;
        switch (dt->kind) {
        case SEMANTIC_TYPE_BOOL:
            if (raw_bits != 0u && raw_bits != 1u) {
                sema_emit_error(ctx, SEMANTIC_ERROR_CONST_INVALID_REPRESENTATION, project_id, unit_index, source, expr->span);
                return false;
            }
            out_val->kind = SEMA_EVAL_BOOL;
            out_val->data.bool_val = (raw_bits == 1u);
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
        case SEMANTIC_TYPE_ENUM:
            out_val->kind = SEMA_EVAL_INT;
            out_val->data.int_bits = raw_bits & sema_type_int_mask(ctx, dst_tid);
            return true;
        case SEMANTIC_TYPE_F32:
            out_val->kind = SEMA_EVAL_FLOAT;
            out_val->data.float_bits = raw_bits & UINT64_C(0xFFFFFFFF);
            return true;
        case SEMANTIC_TYPE_F64:
            out_val->kind = SEMA_EVAL_FLOAT;
            out_val->data.float_bits = raw_bits;
            return true;
        case SEMANTIC_TYPE_REFERENCE:
        case SEMANTIC_TYPE_FUNCTION: {
            uint64_t pmask = (ctx->target.pointer_size == 4) ? UINT32_MAX : UINT64_MAX;
            uint64_t addr = raw_bits & pmask;
            out_val->kind = SEMA_EVAL_ADDR;
            if (addr == 0u) {
                out_val->data.addr.kind = SEMA_ADDR_NULL;
            } else {
                out_val->data.addr.kind = SEMA_ADDR_NUMERIC;
                out_val->data.addr.target = addr;
            }
            return true;
        }
        default:
            sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
            return false;
        }
    }

    if (sv_eq_lit(bname, "is_null")) {
        if (be->arguments.count != 1) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
            return false;
        }
        SemaEvalVal src;
        bool sdep = false;
        if (!eval_expr_impl(
                ctx, project_id, unit_index, ns, source, be->arguments.data[0],
                allow_reloc, skip_runtime_checks, subst, fn_ctx, &src, out_is_dependent ? &sdep : NULL
            )) {
            return false;
        }
        if (sdep) {
            if (sema_tid_is_valid(src.type_id)) {
                SyntaxReferenceModifier rmod;
                SemanticTypeId ptid;
                const SemanticTypeId *fp;
                size_t fpc;
                SemanticCallConv fcc;
                SemanticReturnKind frk;
                SemanticTypeId frt;
                bool ok = sema_unpack_ref_type(ctx, src.type_id, &rmod, &ptid) ||
                          sema_unpack_func_type(ctx, src.type_id, &fp, &fpc, &fcc, &frk, &frt);
                if (!ok && sema_tid_is_symbolic(src.type_id)) {
                    const SemaSymType *sym_t = sema_get_sym_type(ctx, src.type_id);
                    if (sym_t != NULL && sym_t->kind == SEMA_SYMTYPE_PARAM) {
                        ok = true;
                    }
                }
                if (!ok) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[0]->span);
                    return false;
                }
            }
            out_val->type_id = ctx->core_types.type_bool;
            if (out_is_dependent != NULL) *out_is_dependent = true;
            return true;
        }
        if (!sema_type_is_ref(ctx, src.type_id)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, be->arguments.data[0]->span);
            return false;
        }
        if (sema_eval_has_reloc(&src)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER, project_id, unit_index, source, expr->span);
            return false;
        }
        uint64_t addr = (src.data.addr.kind == SEMA_ADDR_NUMERIC) ? src.data.addr.target : 0u;
        out_val->kind = SEMA_EVAL_BOOL;
        out_val->type_id = ctx->core_types.type_bool;
        out_val->data.bool_val = (addr == 0u);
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
            if (sema_tid_is_valid(src.type_id) && !sema_tid_is_symbolic(src.type_id)) {
                const SemanticType *st0 = sema_get_type(ctx, src.type_id);
                if (st0 == NULL || st0->kind != SEMANTIC_TYPE_ENUM) {
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, project_id, unit_index, source, expr->span);
                    return false;
                }
                out_val->type_id = st0->data.enum_info.underlying_type_id;
            }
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

static bool eval_named_expr(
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
    (void)skip_runtime_checks;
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
            ctx, project_id, ns, fn_ctx, first->identifier->value, named->segments.count > 1,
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
        if (sym->anns.is_import && !sym->is_storage_obj) {
            sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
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
        if (sym->const_val == NULL) {
            sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
            return false;
        }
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
        if (sym->anns.is_import && sym->anns.has_import_lib_key &&
            sym->anns.resolved_linkage == SEMANTIC_LINKAGE_INTERNAL) {
            const SemanticLibraryInputSlice libs = ctx->projects[sym->project_id].input->libraries;
            for (size_t li = 0; li < libs.count; ++li) {
                if (ae_string_view_equal(libs.data[li].key, sym->anns.import_lib_key)) {
                    if (libs.data[li].kind != SEMANTIC_LIBRARY_STATIC) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER, project_id, unit_index, source, expr->span);
                        return false;
                    }
                    break;
                }
            }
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
            if (!sym->sig_resolved && !sema_resolve_non_generic_func_sig(ctx, sym)) {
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
            if (!ad->sig_resolved && !sema_resolve_non_generic_assoc_func_sig(ctx, sym, ad)) {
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
    sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
    return false;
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

    switch (expr->kind) {
    case SYNTAX_KIND_PARENTHESIZED_EXPR: {
        const SyntaxParenthesizedExpr *pe = (const SyntaxParenthesizedExpr *)expr;
        return eval_expr_impl(
            ctx, project_id, unit_index, ns, source, pe->expression,
            allow_reloc, skip_runtime_checks, subst, fn_ctx, out_val, out_is_dependent
        );
    }
    case SYNTAX_KIND_INTEGER_LITERAL_EXPR: {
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
    case SYNTAX_KIND_FLOAT_LITERAL_EXPR: {
        const SyntaxFloatLiteralExpr *fl = (const SyntaxFloatLiteralExpr *)expr;
        SemanticTypeId tid = SEMANTIC_INVALID_ID;
        uint64_t bits = 0;
        if (!sema_parse_float_literal(ctx, fl->raw_value, &tid, &bits)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, project_id, unit_index, source, expr->span);
            return false;
        }
        out_val->kind = SEMA_EVAL_FLOAT;
        out_val->type_id = tid;
        out_val->data.float_bits = bits;
        return true;
    }
    case SYNTAX_KIND_BYTE_LITERAL_EXPR: {
        const SyntaxByteLiteralExpr *bl = (const SyntaxByteLiteralExpr *)expr;
        uint8_t byte_val = 0;
        if (!sema_decode_byte_literal(bl->raw_value, &byte_val)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, project_id, unit_index, source, expr->span);
            return false;
        }
        out_val->kind = SEMA_EVAL_INT;
        out_val->type_id = ctx->core_types.type_u8;
        out_val->data.int_bits = (uint64_t)byte_val;
        return true;
    }
    case SYNTAX_KIND_RUNE_LITERAL_EXPR: {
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
    case SYNTAX_KIND_STRING_LITERAL_EXPR: {
        const SyntaxStringLiteralExpr *sl = (const SyntaxStringLiteralExpr *)expr;
        StringView decoded = {NULL, 0};
        if (!sema_decode_string_literal(ctx->scratch, sl->raw_value, &decoded)) {
            sema_emit_error(ctx, SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, project_id, unit_index, source, expr->span);
            return false;
        }
        *out_val = sema_eval_make_string_const(ctx, ctx->core_types.type_string, decoded);
        return true;
    }
    case SYNTAX_KIND_UNARY_EXPR:
        return eval_unary_expr(ctx, project_id, unit_index, ns, source, expr, allow_reloc, skip_runtime_checks, subst, fn_ctx, out_val, out_is_dependent);
    case SYNTAX_KIND_BINARY_EXPR:
        return eval_binary_expr(ctx, project_id, unit_index, ns, source, expr, allow_reloc, skip_runtime_checks, subst, fn_ctx, out_val, out_is_dependent);
    case SYNTAX_KIND_DOT_EXPR:
        return eval_dot_expr(ctx, project_id, unit_index, ns, source, expr, allow_reloc, skip_runtime_checks, subst, fn_ctx, out_val, out_is_dependent);
    case SYNTAX_KIND_INDEX_EXPR:
        return eval_index_expr(ctx, project_id, unit_index, ns, source, expr, allow_reloc, skip_runtime_checks, subst, fn_ctx, out_val, out_is_dependent);
    case SYNTAX_KIND_IS_EXPR:
    case SYNTAX_KIND_AS_EXPR:
        return eval_is_as_expr(ctx, project_id, unit_index, ns, source, expr, allow_reloc, skip_runtime_checks, subst, fn_ctx, out_val, out_is_dependent);
    case SYNTAX_KIND_COMPOSITE_LITERAL_EXPR:
        return eval_composite_expr(ctx, project_id, unit_index, ns, source, expr, allow_reloc, skip_runtime_checks, subst, fn_ctx, out_val, out_is_dependent);
    case SYNTAX_KIND_BUILTIN_EXPR:
        return eval_builtin_expr(ctx, project_id, unit_index, ns, source, expr, allow_reloc, skip_runtime_checks, subst, fn_ctx, out_val, out_is_dependent);
    case SYNTAX_KIND_NAMED:
        return eval_named_expr(ctx, project_id, unit_index, ns, source, expr, allow_reloc, skip_runtime_checks, subst, fn_ctx, out_val, out_is_dependent);
    case SYNTAX_KIND_VAR_EXPR:
        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, project_id, unit_index, source, ((const SyntaxVarExpr *)expr)->var_span);
        return false;
    default:
        /* Call expressions or anything else are not compile-time constant expressions */
        sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, project_id, unit_index, source, expr->span);
        return false;
    }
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
        if (sema_tid_is_valid(v.type_id) && v.type_id != ctx->core_types.type_usize) {
            sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, project_id, unit_index, source, expr->span);
            return false;
        }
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

            bool has_st_ann = sema_anns_has_storage(&sym->anns);
            if (ld->initializer == NULL) {
                sema_emit_error(
                    ctx,
                    has_st_ann ? SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE : SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER,
                    sym->project_id, sym->unit_index, sym->source, sym->span
                );
                sym->poisoned = true;
                continue;
            }

            Span var_span = {0, 0};
            bool is_var_storage = sema_expr_is_var(ld->initializer, NULL, &var_span);
            if (has_st_ann != is_var_storage) {
                Span err_span = is_var_storage ? var_span : sym->anns.storage_ann_span;
                sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, sym->project_id, sym->unit_index, sym->source, err_span);
                sym->poisoned = true;
                continue;
            }

            if (has_st_ann) {
                SemanticGlobalStorageKind sk = sema_anns_storage_kind(&sym->anns);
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
                if (!sema_tid_is_valid(ad->binding_type_id)) continue;

                bool has_st_ann = sema_anns_has_storage(&ad->anns);
                if (ld->initializer == NULL) {
                    if (has_st_ann) {
                        sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, ad->project_id, ad->unit_index, ad->source, ad->span);
                        ad->poisoned = true;
                    }
                    continue;
                }
                Span var_span = {0, 0};
                bool is_var_storage = sema_expr_is_var(ld->initializer, NULL, &var_span);
                if (has_st_ann != is_var_storage) {
                    Span err_span = is_var_storage ? var_span : ad->anns.storage_ann_span;
                    sema_emit_error(ctx, SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, ad->project_id, ad->unit_index, ad->source, err_span);
                    ad->poisoned = true;
                    continue;
                }
                if (has_st_ann) {
                    SemanticGlobalStorageKind sk = sema_anns_storage_kind(&ad->anns);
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
    const SyntaxNode *var_inner = NULL;
    bool is_var_storage = sema_expr_is_var(ld->initializer, &var_inner, NULL);
    if (!sym->is_storage_obj && (is_var_storage || sema_anns_has_storage(&sym->anns))) {
        /* Referenced as pure constant in Stage 2 before Stage 3 storage registration */
        sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, sym->project_id, sym->unit_index, sym->source, sym->span);
        return false;
    }
    sym->eval_state = 1;

    if (sym->is_storage_obj) {
        const SyntaxNode *inner = var_inner;
        SemaEvalVal iv;
        if (!sema_eval_const_expr(
                ctx, sym->project_id, sym->unit_index, sym->owner_ns, sym->source,
                inner, true, NULL, NULL, &iv, NULL
            )) {
            sym->eval_state = 3;
            return false;
        }
        SemanticTypeId stid = ctx->globals.data[sym->global_id].storage_type_id;
        /* Storage object type is determined by init independently (binding type cannot coerce init) */
        if (iv.type_id != stid) {
            sema_emit_error(ctx, SEMANTIC_ERROR_TYPE_MISMATCH, sym->project_id, sym->unit_index, sym->source, inner->span);
            sym->eval_state = 3;
            return false;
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
    const SyntaxNode *var_inner = NULL;
    bool is_var_storage = sema_expr_is_var(ld->initializer, &var_inner, NULL);
    if (!ad->is_storage_obj && (is_var_storage || sema_anns_has_storage(&ad->anns))) {
        sema_emit_error(ctx, SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, ad->project_id, ad->unit_index, ad->source, ad->span);
        return false;
    }
    ad->eval_state = 1;

    if (ad->is_storage_obj) {
        const SyntaxNode *inner = var_inner;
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
            bool is_var_storage = false;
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
                is_var_storage = sema_expr_is_var(ld->initializer, NULL, NULL);
                dtid = sym->binding_type_id;
            }
            SemanticLinkage linkage = SEMANTIC_LINKAGE_INTERNAL;
            if (sema_check_ffi_decl(
                    ctx, sym->project_id, sym->unit_index, ns, sym->source, sym->span,
                    &sym->anns, is_func, sym->is_generic, false, cc, dtid, body_or_init, is_var_storage, &linkage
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
