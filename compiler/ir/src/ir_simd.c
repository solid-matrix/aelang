#include "ir_internal.h"

#include <string.h>

static LLVMValueRef simd_splat_val(IrContext *ctx, LLVMValueRef scalar, uint32_t lanes) {
    LLVMTypeRef ety = LLVMTypeOf(scalar);
    LLVMTypeRef vty = LLVMVectorType(ety, lanes);
    LLVMValueRef ins = LLVMBuildInsertElement(
        ctx->builder, LLVMGetPoison(vty), scalar, LLVMConstInt(ctx->i32_ty, 0, 0), "splat.ins"
    );
    LLVMValueRef *zeros = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, lanes, sizeof(LLVMValueRef));
    LLVMValueRef z = LLVMConstInt(ctx->i32_ty, 0, 0);
    for (uint32_t i = 0; i < lanes; ++i) zeros[i] = z;
    return LLVMBuildShuffleVector(ctx->builder, ins, LLVMGetPoison(vty), LLVMConstVector(zeros, lanes), "splat");
}

static LLVMValueRef simd_const_int_vec(IrContext *ctx, LLVMTypeRef ity, uint64_t val, uint32_t lanes) {
    LLVMValueRef *elems = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, lanes, sizeof(LLVMValueRef));
    LLVMValueRef c = LLVMConstInt(ity, val, 0);
    for (uint32_t i = 0; i < lanes; ++i) elems[i] = c;
    return LLVMConstVector(elems, lanes);
}

static LLVMTypeRef simd_lane_int_ty(IrContext *ctx, uint64_t elem_bytes) {
    if (elem_bytes == 1u) return ctx->i8_ty;
    if (elem_bytes == 2u) return ctx->i16_ty;
    if (elem_bytes == 4u) return ctx->i32_ty;
    return ctx->i64_ty;
}

static LLVMValueRef simd_shuffle_const(
    IrContext *ctx,
    LLVMValueRef a,
    LLVMValueRef b,
    const uint32_t *indices,
    uint32_t out_lanes,
    const char *name
) {
    LLVMValueRef *mask = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, out_lanes, sizeof(LLVMValueRef));
    for (uint32_t i = 0; i < out_lanes; ++i) {
        mask[i] = LLVMConstInt(ctx->i32_ty, indices[i], 0);
    }
    return LLVMBuildShuffleVector(ctx->builder, a, b, LLVMConstVector(mask, out_lanes), name);
}

static void simd_emit_debug_null_check(
    IrContext *ctx,
    LLVMValueRef llvm_fn,
    const SemanticFunction *fn,
    LLVMValueRef ptr_val,
    const char *reason
) {
    if (ctx->program->mode != SEMANTIC_BUILD_MODE_DEBUG) return;
    LLVMValueRef is_null = LLVMBuildICmp(
        ctx->builder, LLVMIntEQ, ptr_val, LLVMConstPointerNull(ctx->ptr_ty), "simd.null"
    );
    LLVMBasicBlockRef trap_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, llvm_fn, "simd.null.trap");
    LLVMBasicBlockRef ok_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, llvm_fn, "simd.null.ok");
    LLVMBuildCondBr(ctx->builder, is_null, trap_bb, ok_bb);
    LLVMPositionBuilderAtEnd(ctx->builder, trap_bb);
    ir_emit_trap_with_reason(ctx, fn->source, fn->qualified_name, reason, fn->span);
    LLVMPositionBuilderAtEnd(ctx->builder, ok_bb);
}

static void simd_emit_bounds_check(
    IrContext *ctx,
    LLVMValueRef llvm_fn,
    const SemanticFunction *fn,
    LLVMValueRef idx_val,
    uint64_t limit,
    const char *reason
) {
    LLVMValueRef oob = LLVMBuildICmp(
        ctx->builder, LLVMIntUGE, idx_val, LLVMConstInt(ctx->usize_ty, limit, 0), "simd.oob"
    );
    LLVMBasicBlockRef trap_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, llvm_fn, "simd.oob.trap");
    LLVMBasicBlockRef ok_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, llvm_fn, "simd.oob.ok");
    LLVMBuildCondBr(ctx->builder, oob, trap_bb, ok_bb);
    LLVMPositionBuilderAtEnd(ctx->builder, trap_bb);
    ir_emit_trap_with_reason(ctx, fn->source, fn->qualified_name, reason, fn->span);
    LLVMPositionBuilderAtEnd(ctx->builder, ok_bb);
}

/* Deterministic zero-libm IEEE 754 minimumnum / maximumnum matching core::f32::min / max */
static LLVMValueRef simd_float_minmax(
    IrContext *ctx,
    LLVMValueRef a,
    LLVMValueRef b,
    bool is_max,
    uint64_t elem_bytes,
    uint32_t lanes
) {
    LLVMTypeRef int_vec_ty = LLVMVectorType(simd_lane_int_ty(ctx, elem_bytes), lanes);
    LLVMValueRef zero_i = LLVMConstNull(int_vec_ty);
    LLVMValueRef cmp_ord = LLVMBuildFCmp(ctx->builder, is_max ? LLVMRealOGT : LLVMRealOLT, a, b, "fmm.ord");
    LLVMValueRef b_nan = LLVMBuildFCmp(ctx->builder, LLVMRealUNO, b, b, "fmm.bnan");
    LLVMValueRef eq = LLVMBuildFCmp(ctx->builder, LLVMRealOEQ, a, b, "fmm.eq");
    LLVMValueRef a_bits = LLVMBuildBitCast(ctx->builder, a, int_vec_ty, "fmm.abits");
    LLVMValueRef a_sign = LLVMBuildICmp(ctx->builder, is_max ? LLVMIntSGE : LLVMIntSLT, a_bits, zero_i, "fmm.asign");
    LLVMValueRef pick_a = LLVMBuildOr(
        ctx->builder,
        LLVMBuildOr(ctx->builder, cmp_ord, b_nan, "fmm.o1"),
        LLVMBuildAnd(ctx->builder, eq, a_sign, "fmm.o2"),
        "fmm.picka"
    );
    return LLVMBuildSelect(ctx->builder, pick_a, a, b, is_max ? "fmm.max" : "fmm.min");
}

static LLVMValueRef simd_call_unary_intrinsic(
    IrContext *ctx,
    const char *iname,
    LLVMTypeRef ty,
    LLVMValueRef arg,
    const char *res_name
) {
    unsigned iid = LLVMLookupIntrinsicID(iname, strlen(iname));
    LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &ty, 1);
    LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &ty, 1);
    return LLVMBuildCall2(ctx->builder, ifn_ty, ifn, &arg, 1, res_name);
}

static LLVMValueRef simd_call_binary_intrinsic(
    IrContext *ctx,
    const char *iname,
    LLVMTypeRef ty,
    LLVMValueRef a,
    LLVMValueRef b,
    const char *res_name
) {
    unsigned iid = LLVMLookupIntrinsicID(iname, strlen(iname));
    LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &ty, 1);
    LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &ty, 1);
    LLVMValueRef args[2] = {a, b};
    return LLVMBuildCall2(ctx->builder, ifn_ty, ifn, args, 2, res_name);
}

typedef struct IrSimdCtx {
    IrContext *ctx;
    const SemanticFunction *fn;
    LLVMValueRef llvm_fn;
    const SemanticIntrinsicInfo *info;
    const SemanticType *vt;
    const SemanticType *et;
    const SemanticType *ft;
    uint32_t lanes;
    LLVMTypeRef vec_ty;
    LLVMTypeRef elem_int_ty;
    LLVMTypeRef mask_ty;
    bool is_flt;
    bool is_sgn;
    unsigned elem_bits;
} IrSimdCtx;

static bool lower_simd_mem_and_lane(const IrSimdCtx *sc) {
    IrContext *ctx = sc->ctx;
    const SemanticFunction *fn = sc->fn;
    LLVMValueRef llvm_fn = sc->llvm_fn;
    const SemanticIntrinsicInfo *info = sc->info;
    const SemanticType *vt = sc->vt;
    const SemanticType *et = sc->et;
    const SemanticType *ft = sc->ft;
    uint32_t lanes = sc->lanes;
    LLVMTypeRef vec_ty = sc->vec_ty;
    switch (sc->info->kind) {
    case SEMANTIC_INTRINSIC_SIMD_SPLAT:
        LLVMBuildRet(ctx->builder, simd_splat_val(ctx, LLVMGetParam(llvm_fn, 0), lanes));
        return true;

    case SEMANTIC_INTRINSIC_SIMD_FROM_ARRAY: {
        SemanticTypeId arr_tid = ft->data.func_info.parameter_types.data[0];
        LLVMValueRef p0 = LLVMGetParam(llvm_fn, 0);
        if (ir_is_mem_agg(ctx, arr_tid)) {
            LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, vec_ty, p0, "fa.ld");
            LLVMSetAlignment(ld, ir_align_u(et->align));
            LLVMBuildRet(ctx->builder, ld);
        } else {
            LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, llvm_fn, vec_ty, ir_align_u(vt->align), "fa.slot");
            LLVMValueRef st = LLVMBuildStore(ctx->builder, p0, slot);
            LLVMSetAlignment(st, ir_align_u(vt->align));
            LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, vec_ty, slot, "fa.ld");
            LLVMSetAlignment(ld, ir_align_u(vt->align));
            LLVMBuildRet(ctx->builder, ld);
        }
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_TO_ARRAY: {
        SemanticTypeId arr_tid = ft->data.func_info.return_type_id;
        LLVMTypeRef arr_ty = ir_get_llvm_type(ctx, arr_tid);
        if (ir_is_mem_agg(ctx, arr_tid)) {
            LLVMValueRef st = LLVMBuildStore(ctx->builder, LLVMGetParam(llvm_fn, 1), LLVMGetParam(llvm_fn, 0));
            LLVMSetAlignment(st, ir_align_u(et->align));
            LLVMBuildRetVoid(ctx->builder);
        } else {
            LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, llvm_fn, vec_ty, ir_align_u(vt->align), "ta.slot");
            LLVMValueRef st = LLVMBuildStore(ctx->builder, LLVMGetParam(llvm_fn, 0), slot);
            LLVMSetAlignment(st, ir_align_u(vt->align));
            LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, arr_ty, slot, "ta.ld");
            LLVMSetAlignment(ld, ir_align_u(vt->align));
            LLVMBuildRet(ctx->builder, ld);
        }
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_LOAD:
    case SEMANTIC_INTRINSIC_SIMD_UNALIGNED_LOAD: {
        LLVMValueRef ptr = LLVMGetParam(llvm_fn, 0);
        simd_emit_debug_null_check(ctx, llvm_fn, fn, ptr, "null pointer dereference in Simd::load");
        LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, vec_ty, ptr, "simd.ld");
        LLVMSetAlignment(ld, info->kind == SEMANTIC_INTRINSIC_SIMD_LOAD ? ir_align_u(vt->align) : 1u);
        LLVMBuildRet(ctx->builder, ld);
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_STORE:
    case SEMANTIC_INTRINSIC_SIMD_UNALIGNED_STORE: {
        LLVMValueRef val = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef ptr = LLVMGetParam(llvm_fn, 1);
        simd_emit_debug_null_check(ctx, llvm_fn, fn, ptr, "null pointer dereference in Simd::store");
        LLVMValueRef st = LLVMBuildStore(ctx->builder, val, ptr);
        LLVMSetAlignment(st, info->kind == SEMANTIC_INTRINSIC_SIMD_STORE ? ir_align_u(vt->align) : 1u);
        LLVMBuildRetVoid(ctx->builder);
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_EXTRACT: {
        LLVMValueRef v = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef idx = LLVMGetParam(llvm_fn, 1);
        simd_emit_bounds_check(ctx, llvm_fn, fn, idx, lanes, "simd lane index out of bounds");
        LLVMValueRef idx32 = (ctx->program->target.pointer_size == 4)
                                 ? idx
                                 : LLVMBuildTrunc(ctx->builder, idx, ctx->i32_ty, "idx32");
        LLVMBuildRet(ctx->builder, LLVMBuildExtractElement(ctx->builder, v, idx32, "simd.ext"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_REPLACE: {
        LLVMValueRef v = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef idx = LLVMGetParam(llvm_fn, 1);
        LLVMValueRef val = LLVMGetParam(llvm_fn, 2);
        simd_emit_bounds_check(ctx, llvm_fn, fn, idx, lanes, "simd lane index out of bounds");
        LLVMValueRef idx32 = (ctx->program->target.pointer_size == 4)
                                 ? idx
                                 : LLVMBuildTrunc(ctx->builder, idx, ctx->i32_ty, "idx32");
        LLVMBuildRet(ctx->builder, LLVMBuildInsertElement(ctx->builder, v, val, idx32, "simd.ins"));
        return true;
    }
    default:
        return false;
    }
}

static bool lower_simd_arith_and_math(const IrSimdCtx *sc) {
    IrContext *ctx = sc->ctx;
    LLVMValueRef llvm_fn = sc->llvm_fn;
    const SemanticIntrinsicInfo *info = sc->info;
    const SemanticType *et = sc->et;
    uint32_t lanes = sc->lanes;
    LLVMTypeRef vec_ty = sc->vec_ty;
    LLVMTypeRef mask_ty = sc->mask_ty;
    bool is_flt = sc->is_flt;
    bool is_sgn = sc->is_sgn;
    switch (sc->info->kind) {
    case SEMANTIC_INTRINSIC_SIMD_ADD: {
        LLVMValueRef a = LLVMGetParam(llvm_fn, 0), b = LLVMGetParam(llvm_fn, 1);
        LLVMBuildRet(ctx->builder, is_flt ? LLVMBuildFAdd(ctx->builder, a, b, "vadd")
                                          : LLVMBuildAdd(ctx->builder, a, b, "vadd"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_SUB: {
        LLVMValueRef a = LLVMGetParam(llvm_fn, 0), b = LLVMGetParam(llvm_fn, 1);
        LLVMBuildRet(ctx->builder, is_flt ? LLVMBuildFSub(ctx->builder, a, b, "vsub")
                                          : LLVMBuildSub(ctx->builder, a, b, "vsub"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_MUL: {
        LLVMValueRef a = LLVMGetParam(llvm_fn, 0), b = LLVMGetParam(llvm_fn, 1);
        LLVMBuildRet(ctx->builder, is_flt ? LLVMBuildFMul(ctx->builder, a, b, "vmul")
                                          : LLVMBuildMul(ctx->builder, a, b, "vmul"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_MIN:
    case SEMANTIC_INTRINSIC_SIMD_MAX: {
        bool is_max = (info->kind == SEMANTIC_INTRINSIC_SIMD_MAX);
        LLVMValueRef a = LLVMGetParam(llvm_fn, 0), b = LLVMGetParam(llvm_fn, 1);
        if (is_flt) {
            LLVMBuildRet(ctx->builder, simd_float_minmax(ctx, a, b, is_max, et->size, lanes));
        } else {
            const char *iname = is_max ? (is_sgn ? "llvm.smax" : "llvm.umax")
                                       : (is_sgn ? "llvm.smin" : "llvm.umin");
            LLVMBuildRet(ctx->builder, simd_call_binary_intrinsic(ctx, iname, vec_ty, a, b, "vmm"));
        }
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_NEGATE: {
        LLVMValueRef v = LLVMGetParam(llvm_fn, 0);
        LLVMBuildRet(ctx->builder, is_flt ? LLVMBuildFNeg(ctx->builder, v, "vfneg")
                                          : LLVMBuildSub(ctx->builder, LLVMConstNull(vec_ty), v, "vneg"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_ABS: {
        LLVMValueRef v = LLVMGetParam(llvm_fn, 0);
        if (is_flt) {
            LLVMBuildRet(ctx->builder, simd_call_unary_intrinsic(ctx, "llvm.fabs", vec_ty, v, "vfabs"));
        } else {
            unsigned iid = LLVMLookupIntrinsicID("llvm.abs", 8);
            LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &vec_ty, 1);
            LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &vec_ty, 1);
            LLVMValueRef args[2] = {v, LLVMConstInt(ctx->i1_ty, 0, 0)};
            LLVMBuildRet(ctx->builder, LLVMBuildCall2(ctx->builder, ifn_ty, ifn, args, 2, "vabs"));
        }
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_DIV:
        LLVMBuildRet(ctx->builder, LLVMBuildFDiv(ctx->builder, LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1), "vfdiv"));
        return true;

    case SEMANTIC_INTRINSIC_SIMD_SQRT: {
        LLVMValueRef v = LLVMGetParam(llvm_fn, 0);
        if (ctx->has_hw_sqrt) {
            LLVMBuildRet(ctx->builder, simd_call_unary_intrinsic(ctx, "llvm.sqrt", vec_ty, v, "vsqrt"));
            return true;
        }
        SemanticFunctionId fb_fid = info->fallback_func_id;
        const SemanticFunction *fb_sem = &ctx->program->functions.data[fb_fid];
        const IrAbiFnSig *fb_sig = ir_abi_get_fn_sig(ctx, fb_sem->signature_type_id);
        LLVMValueRef fb_fn = ctx->functions[fb_fid];
        LLVMValueRef out = LLVMGetPoison(vec_ty);
        for (uint32_t i = 0; i < lanes; ++i) {
            LLVMValueRef ci = LLVMConstInt(ctx->i32_ty, i, 0);
            LLVMValueRef lv = LLVMBuildExtractElement(ctx->builder, v, ci, "vsqrt.e");
            LLVMValueRef r = LLVMBuildCall2(ctx->builder, fb_sig->llvm_fn_type, fb_fn, &lv, 1, "vsqrt.r");
            ir_abi_apply_call_attrs(ctx, r, fb_sig, false);
            out = LLVMBuildInsertElement(ctx->builder, out, r, ci, "vsqrt.out");
        }
        LLVMBuildRet(ctx->builder, out);
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_MUL_ADD: {
        unsigned iid = LLVMLookupIntrinsicID("llvm.fmuladd", 12);
        LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &vec_ty, 1);
        LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &vec_ty, 1);
        LLVMValueRef args[3] = {LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1), LLVMGetParam(llvm_fn, 2)};
        LLVMBuildRet(ctx->builder, LLVMBuildCall2(ctx->builder, ifn_ty, ifn, args, 3, "vfmuladd"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_FMA: {
        LLVMValueRef a = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef b = LLVMGetParam(llvm_fn, 1);
        LLVMValueRef c = LLVMGetParam(llvm_fn, 2);
        if (ctx->has_fma) {
            unsigned iid = LLVMLookupIntrinsicID("llvm.fma", 8);
            LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &vec_ty, 1);
            LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &vec_ty, 1);
            LLVMValueRef args[3] = {a, b, c};
            LLVMBuildRet(ctx->builder, LLVMBuildCall2(ctx->builder, ifn_ty, ifn, args, 3, "vfma"));
            return true;
        }
        SemanticFunctionId fb_fid = info->fallback_func_id;
        const SemanticFunction *fb_sem = &ctx->program->functions.data[fb_fid];
        const IrAbiFnSig *fb_sig = ir_abi_get_fn_sig(ctx, fb_sem->signature_type_id);
        LLVMValueRef fb_fn = ctx->functions[fb_fid];
        LLVMValueRef out = LLVMGetPoison(vec_ty);
        for (uint32_t i = 0; i < lanes; ++i) {
            LLVMValueRef ci = LLVMConstInt(ctx->i32_ty, i, 0);
            LLVMValueRef la = LLVMBuildExtractElement(ctx->builder, a, ci, "vfma.a");
            LLVMValueRef lb = LLVMBuildExtractElement(ctx->builder, b, ci, "vfma.b");
            LLVMValueRef lc = LLVMBuildExtractElement(ctx->builder, c, ci, "vfma.c");
            LLVMValueRef args[3] = {la, lb, lc};
            LLVMValueRef r = LLVMBuildCall2(ctx->builder, fb_sig->llvm_fn_type, fb_fn, args, 3, "vfma.r");
            ir_abi_apply_call_attrs(ctx, r, fb_sig, false);
            out = LLVMBuildInsertElement(ctx->builder, out, r, ci, "vfma.out");
        }
        LLVMBuildRet(ctx->builder, out);
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_FLOOR:
    case SEMANTIC_INTRINSIC_SIMD_CEIL:
    case SEMANTIC_INTRINSIC_SIMD_TRUNC:
    case SEMANTIC_INTRINSIC_SIMD_ROUND_EVEN: {
        LLVMValueRef v = LLVMGetParam(llvm_fn, 0);
        if (ctx->has_hw_round) {
            const char *iname = "llvm.floor";
            if (info->kind == SEMANTIC_INTRINSIC_SIMD_CEIL) iname = "llvm.ceil";
            else if (info->kind == SEMANTIC_INTRINSIC_SIMD_TRUNC) iname = "llvm.trunc";
            else if (info->kind == SEMANTIC_INTRINSIC_SIMD_ROUND_EVEN) iname = "llvm.roundeven";
            LLVMBuildRet(ctx->builder, simd_call_unary_intrinsic(ctx, iname, vec_ty, v, "vrnd"));
            return true;
        }
        SemanticFunctionId fb_fid = info->fallback_func_id;
        const SemanticFunction *fb_sem = &ctx->program->functions.data[fb_fid];
        const IrAbiFnSig *fb_sig = ir_abi_get_fn_sig(ctx, fb_sem->signature_type_id);
        LLVMValueRef fb_fn = ctx->functions[fb_fid];
        LLVMValueRef out = LLVMGetPoison(vec_ty);
        for (uint32_t i = 0; i < lanes; ++i) {
            LLVMValueRef ci = LLVMConstInt(ctx->i32_ty, i, 0);
            LLVMValueRef lv = LLVMBuildExtractElement(ctx->builder, v, ci, "vrnd.e");
            LLVMValueRef r = LLVMBuildCall2(ctx->builder, fb_sig->llvm_fn_type, fb_fn, &lv, 1, "vrnd.r");
            ir_abi_apply_call_attrs(ctx, r, fb_sig, false);
            out = LLVMBuildInsertElement(ctx->builder, out, r, ci, "vrnd.out");
        }
        LLVMBuildRet(ctx->builder, out);
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_IS_NAN: {
        LLVMValueRef v = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef cmp = LLVMBuildFCmp(ctx->builder, LLVMRealUNO, v, v, "visnan");
        LLVMBuildRet(ctx->builder, LLVMBuildSExt(ctx->builder, cmp, mask_ty, "visnan.m"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_IS_FINITE: {
        LLVMValueRef v = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef av = simd_call_unary_intrinsic(ctx, "llvm.fabs", vec_ty, v, "vfabs");
        LLVMValueRef inf_s = (et->kind == SEMANTIC_TYPE_F32)
                                 ? LLVMConstBitCast(LLVMConstInt(ctx->i32_ty, 0x7F800000u, 0), ctx->f32_ty)
                                 : LLVMConstBitCast(LLVMConstInt(ctx->i64_ty, UINT64_C(0x7FF0000000000000), 0), ctx->f64_ty);
        LLVMValueRef *infs = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, lanes, sizeof(LLVMValueRef));
        for (uint32_t i = 0; i < lanes; ++i) infs[i] = inf_s;
        LLVMValueRef cmp = LLVMBuildFCmp(ctx->builder, LLVMRealOLT, av, LLVMConstVector(infs, lanes), "visfin");
        LLVMBuildRet(ctx->builder, LLVMBuildSExt(ctx->builder, cmp, mask_ty, "visfin.m"));
        return true;
    }
    default:
        return false;
    }
}

static bool lower_simd_bit_and_cmp(const IrSimdCtx *sc) {
    IrContext *ctx = sc->ctx;
    LLVMValueRef llvm_fn = sc->llvm_fn;
    const SemanticIntrinsicInfo *info = sc->info;
    uint32_t lanes = sc->lanes;
    LLVMTypeRef vec_ty = sc->vec_ty;
    LLVMTypeRef elem_int_ty = sc->elem_int_ty;
    LLVMTypeRef mask_ty = sc->mask_ty;
    bool is_flt = sc->is_flt;
    bool is_sgn = sc->is_sgn;
    unsigned elem_bits = sc->elem_bits;
    switch (sc->info->kind) {
    case SEMANTIC_INTRINSIC_SIMD_BIT_AND:
        LLVMBuildRet(ctx->builder, LLVMBuildAnd(ctx->builder, LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1), "vand"));
        return true;

    case SEMANTIC_INTRINSIC_SIMD_BIT_OR:
        LLVMBuildRet(ctx->builder, LLVMBuildOr(ctx->builder, LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1), "vor"));
        return true;

    case SEMANTIC_INTRINSIC_SIMD_BIT_XOR:
        LLVMBuildRet(ctx->builder, LLVMBuildXor(ctx->builder, LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1), "vxor"));
        return true;

    case SEMANTIC_INTRINSIC_SIMD_BIT_NOT:
        LLVMBuildRet(ctx->builder, LLVMBuildXor(ctx->builder, LLVMGetParam(llvm_fn, 0), LLVMConstAllOnes(vec_ty), "vnot"));
        return true;

    case SEMANTIC_INTRINSIC_SIMD_BIT_AND_NOT: {
        LLVMValueRef nb = LLVMBuildXor(ctx->builder, LLVMGetParam(llvm_fn, 1), LLVMConstAllOnes(vec_ty), "vnotb");
        LLVMBuildRet(ctx->builder, LLVMBuildAnd(ctx->builder, LLVMGetParam(llvm_fn, 0), nb, "vandn"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_SHIFT_LEFT:
    case SEMANTIC_INTRINSIC_SIMD_SHIFT_RIGHT: {
        LLVMValueRef v = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef sh = LLVMGetParam(llvm_fn, 1);
        LLVMValueRef sh_masked = LLVMBuildAnd(
            ctx->builder,
            sh,
            LLVMConstInt(ctx->usize_ty, (uint64_t)(elem_bits - 1u), 0),
            "sh.mask"
        );
        LLVMValueRef sh_e = sh_masked;
        unsigned ptr_bits = (unsigned)ctx->program->target.pointer_size * 8u;
        if (elem_bits < ptr_bits) sh_e = LLVMBuildTrunc(ctx->builder, sh_masked, elem_int_ty, "sh.tr");
        else if (elem_bits > ptr_bits) sh_e = LLVMBuildZExt(ctx->builder, sh_masked, elem_int_ty, "sh.ext");
        LLVMValueRef shv = simd_splat_val(ctx, sh_e, lanes);
        if (info->kind == SEMANTIC_INTRINSIC_SIMD_SHIFT_LEFT) {
            LLVMBuildRet(ctx->builder, LLVMBuildShl(ctx->builder, v, shv, "vshl"));
        } else if (is_sgn) {
            LLVMBuildRet(ctx->builder, LLVMBuildAShr(ctx->builder, v, shv, "vashr"));
        } else {
            LLVMBuildRet(ctx->builder, LLVMBuildLShr(ctx->builder, v, shv, "vlshr"));
        }
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_SHIFT_LEFT_LANES:
    case SEMANTIC_INTRINSIC_SIMD_SHIFT_RIGHT_LANES: {
        LLVMValueRef v = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef c = LLVMGetParam(llvm_fn, 1);
        LLVMValueRef mask = simd_const_int_vec(ctx, elem_int_ty, (uint64_t)(elem_bits - 1u), lanes);
        LLVMValueRef mc = LLVMBuildAnd(ctx->builder, c, mask, "sh.mask");
        if (info->kind == SEMANTIC_INTRINSIC_SIMD_SHIFT_LEFT_LANES) {
            LLVMBuildRet(ctx->builder, LLVMBuildShl(ctx->builder, v, mc, "vshlv"));
        } else if (is_sgn) {
            LLVMBuildRet(ctx->builder, LLVMBuildAShr(ctx->builder, v, mc, "vashrv"));
        } else {
            LLVMBuildRet(ctx->builder, LLVMBuildLShr(ctx->builder, v, mc, "vlshrv"));
        }
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_SATURATING_ADD:
        LLVMBuildRet(ctx->builder, simd_call_binary_intrinsic(
            ctx, is_sgn ? "llvm.sadd.sat" : "llvm.uadd.sat", vec_ty,
            LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1), "vsatadd"));
        return true;

    case SEMANTIC_INTRINSIC_SIMD_SATURATING_SUB:
        LLVMBuildRet(ctx->builder, simd_call_binary_intrinsic(
            ctx, is_sgn ? "llvm.ssub.sat" : "llvm.usub.sat", vec_ty,
            LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1), "vsatsub"));
        return true;

    case SEMANTIC_INTRINSIC_SIMD_LANES_EQUAL:
    case SEMANTIC_INTRINSIC_SIMD_LANES_NOT_EQUAL:
    case SEMANTIC_INTRINSIC_SIMD_LANES_LESS_THAN:
    case SEMANTIC_INTRINSIC_SIMD_LANES_LESS_EQUAL:
    case SEMANTIC_INTRINSIC_SIMD_LANES_GREATER_THAN:
    case SEMANTIC_INTRINSIC_SIMD_LANES_GREATER_EQUAL: {
        LLVMValueRef a = LLVMGetParam(llvm_fn, 0), b = LLVMGetParam(llvm_fn, 1);
        LLVMValueRef cmp = NULL;
        if (is_flt) {
            LLVMRealPredicate pred = LLVMRealOEQ;
            if (info->kind == SEMANTIC_INTRINSIC_SIMD_LANES_NOT_EQUAL) pred = LLVMRealUNE;
            else if (info->kind == SEMANTIC_INTRINSIC_SIMD_LANES_LESS_THAN) pred = LLVMRealOLT;
            else if (info->kind == SEMANTIC_INTRINSIC_SIMD_LANES_LESS_EQUAL) pred = LLVMRealOLE;
            else if (info->kind == SEMANTIC_INTRINSIC_SIMD_LANES_GREATER_THAN) pred = LLVMRealOGT;
            else if (info->kind == SEMANTIC_INTRINSIC_SIMD_LANES_GREATER_EQUAL) pred = LLVMRealOGE;
            cmp = LLVMBuildFCmp(ctx->builder, pred, a, b, "vfcmp");
        } else {
            LLVMIntPredicate pred = LLVMIntEQ;
            if (info->kind == SEMANTIC_INTRINSIC_SIMD_LANES_NOT_EQUAL) pred = LLVMIntNE;
            else if (info->kind == SEMANTIC_INTRINSIC_SIMD_LANES_LESS_THAN) pred = is_sgn ? LLVMIntSLT : LLVMIntULT;
            else if (info->kind == SEMANTIC_INTRINSIC_SIMD_LANES_LESS_EQUAL) pred = is_sgn ? LLVMIntSLE : LLVMIntULE;
            else if (info->kind == SEMANTIC_INTRINSIC_SIMD_LANES_GREATER_THAN) pred = is_sgn ? LLVMIntSGT : LLVMIntUGT;
            else if (info->kind == SEMANTIC_INTRINSIC_SIMD_LANES_GREATER_EQUAL) pred = is_sgn ? LLVMIntSGE : LLVMIntUGE;
            cmp = LLVMBuildICmp(ctx->builder, pred, a, b, "vicmp");
        }
        LLVMBuildRet(ctx->builder, LLVMBuildSExt(ctx->builder, cmp, mask_ty, "vcmp.m"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_SELECT: {
        LLVMValueRef m = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef cond = LLVMBuildICmp(ctx->builder, LLVMIntSLT, m, LLVMConstNull(mask_ty), "vsel.c");
        LLVMBuildRet(ctx->builder, LLVMBuildSelect(ctx->builder, cond, LLVMGetParam(llvm_fn, 1), LLVMGetParam(llvm_fn, 2), "vsel"));
        return true;
    }
    default:
        return false;
    }
}

static bool lower_simd_reduce_and_shuffle(const IrSimdCtx *sc) {
    IrContext *ctx = sc->ctx;
    LLVMValueRef llvm_fn = sc->llvm_fn;
    const SemanticIntrinsicInfo *info = sc->info;
    const SemanticType *et = sc->et;
    uint32_t lanes = sc->lanes;
    LLVMTypeRef vec_ty = sc->vec_ty;
    bool is_flt = sc->is_flt;
    bool is_sgn = sc->is_sgn;
    switch (sc->info->kind) {
    case SEMANTIC_INTRINSIC_SIMD_REDUCE_ADD: {
        LLVMValueRef v = LLVMGetParam(llvm_fn, 0);
        if (is_flt) {
            LLVMValueRef acc = LLVMBuildExtractElement(ctx->builder, v, LLVMConstInt(ctx->i32_ty, 0, 0), "radd.0");
            for (uint32_t i = 1u; i < lanes; ++i) {
                LLVMValueRef el = LLVMBuildExtractElement(ctx->builder, v, LLVMConstInt(ctx->i32_ty, i, 0), "radd.e");
                acc = LLVMBuildFAdd(ctx->builder, acc, el, "radd.s");
            }
            LLVMBuildRet(ctx->builder, acc);
        } else {
            LLVMBuildRet(ctx->builder, simd_call_unary_intrinsic(ctx, "llvm.vector.reduce.add", vec_ty, v, "radd"));
        }
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_REDUCE_MIN:
    case SEMANTIC_INTRINSIC_SIMD_REDUCE_MAX: {
        bool is_max = (info->kind == SEMANTIC_INTRINSIC_SIMD_REDUCE_MAX);
        LLVMValueRef v = LLVMGetParam(llvm_fn, 0);
        if (is_flt) {
            LLVMValueRef cur = v;
            uint32_t cur_lanes = lanes;
            while (cur_lanes > 1u) {
                uint32_t half = cur_lanes / 2u;
                uint32_t lo_idx[32], hi_idx[32];
                for (uint32_t i = 0; i < half; ++i) {
                    lo_idx[i] = i;
                    hi_idx[i] = half + i;
                }
                LLVMValueRef poison = LLVMGetPoison(LLVMTypeOf(cur));
                LLVMValueRef lo = simd_shuffle_const(ctx, cur, poison, lo_idx, half, "rmm.lo");
                LLVMValueRef hi = simd_shuffle_const(ctx, cur, poison, hi_idx, half, "rmm.hi");
                cur = simd_float_minmax(ctx, lo, hi, is_max, et->size, half);
                cur_lanes = half;
            }
            LLVMBuildRet(ctx->builder, LLVMBuildExtractElement(ctx->builder, cur, LLVMConstInt(ctx->i32_ty, 0, 0), "rmm.res"));
        } else {
            const char *iname = is_max ? (is_sgn ? "llvm.vector.reduce.smax" : "llvm.vector.reduce.umax")
                                       : (is_sgn ? "llvm.vector.reduce.smin" : "llvm.vector.reduce.umin");
            LLVMBuildRet(ctx->builder, simd_call_unary_intrinsic(ctx, iname, vec_ty, v, "rmm"));
        }
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_REDUCE_BIT_AND:
        LLVMBuildRet(ctx->builder, simd_call_unary_intrinsic(ctx, "llvm.vector.reduce.and", vec_ty, LLVMGetParam(llvm_fn, 0), "rand"));
        return true;

    case SEMANTIC_INTRINSIC_SIMD_REDUCE_BIT_OR:
        LLVMBuildRet(ctx->builder, simd_call_unary_intrinsic(ctx, "llvm.vector.reduce.or", vec_ty, LLVMGetParam(llvm_fn, 0), "ror"));
        return true;

    case SEMANTIC_INTRINSIC_SIMD_REDUCE_BIT_XOR:
        LLVMBuildRet(ctx->builder, simd_call_unary_intrinsic(ctx, "llvm.vector.reduce.xor", vec_ty, LLVMGetParam(llvm_fn, 0), "rxor"));
        return true;

    case SEMANTIC_INTRINSIC_SIMD_INTERLEAVE_LOW:
    case SEMANTIC_INTRINSIC_SIMD_INTERLEAVE_HIGH: {
        uint32_t idx[64];
        uint32_t base = (info->kind == SEMANTIC_INTRINSIC_SIMD_INTERLEAVE_HIGH) ? (lanes / 2u) : 0u;
        for (uint32_t i = 0; i < lanes / 2u; ++i) {
            idx[2u * i] = base + i;
            idx[2u * i + 1u] = lanes + base + i;
        }
        LLVMBuildRet(ctx->builder, simd_shuffle_const(ctx, LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1), idx, lanes, "vzip"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_DEINTERLEAVE_EVEN:
    case SEMANTIC_INTRINSIC_SIMD_DEINTERLEAVE_ODD: {
        uint32_t idx[64];
        uint32_t odd = (info->kind == SEMANTIC_INTRINSIC_SIMD_DEINTERLEAVE_ODD) ? 1u : 0u;
        for (uint32_t i = 0; i < lanes; ++i) idx[i] = 2u * i + odd;
        LLVMBuildRet(ctx->builder, simd_shuffle_const(ctx, LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1), idx, lanes, "vuzp"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_REVERSE: {
        uint32_t idx[64];
        for (uint32_t i = 0; i < lanes; ++i) idx[i] = lanes - 1u - i;
        LLVMValueRef v = LLVMGetParam(llvm_fn, 0);
        LLVMBuildRet(ctx->builder, simd_shuffle_const(ctx, v, LLVMGetPoison(vec_ty), idx, lanes, "vrev"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_SPLAT_LANE: {
        uint32_t idx[64];
        for (uint32_t i = 0; i < lanes; ++i) idx[i] = (uint32_t)info->const_arg;
        LLVMValueRef v = LLVMGetParam(llvm_fn, 0);
        LLVMBuildRet(ctx->builder, simd_shuffle_const(ctx, v, LLVMGetPoison(vec_ty), idx, lanes, "vsplatlane"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_ROTATE_LEFT: {
        uint32_t idx[64];
        uint32_t amt = (uint32_t)(info->const_arg % lanes);
        for (uint32_t i = 0; i < lanes; ++i) idx[i] = (i + amt) % lanes;
        LLVMValueRef v = LLVMGetParam(llvm_fn, 0);
        LLVMBuildRet(ctx->builder, simd_shuffle_const(ctx, v, LLVMGetPoison(vec_ty), idx, lanes, "vrotl"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_SWIZZLE: {
        LLVMValueRef tbl = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef idx = LLVMGetParam(llvm_fn, 1);
        SemanticArch arch = ctx->program->target.target.arch;
        if (arch == SEMANTIC_ARCH_AARCH64) {
            unsigned iid = LLVMLookupIntrinsicID("llvm.aarch64.neon.tbl1", 22);
            if (iid != 0u) {
                LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &vec_ty, 1);
                LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &vec_ty, 1);
                LLVMValueRef args[2] = {tbl, idx};
                LLVMBuildRet(ctx->builder, LLVMBuildCall2(ctx->builder, ifn_ty, ifn, args, 2, "vtbl1"));
                return true;
            }
        }
        if ((arch == SEMANTIC_ARCH_X86 || arch == SEMANTIC_ARCH_X86_64) && ctx->has_ssse3) {
            unsigned iid = LLVMLookupIntrinsicID("llvm.x86.ssse3.pshuf.b.128", 26);
            if (iid != 0u) {
                /* Unsigned saturating add by 0x70 maps [0..15] -> [0x70..0x7F] (bit 7 = 0,
                 * low 4 bits preserved for pshufb) and [16..255] -> [0x80..0xFF] (bit 7 = 1,
                 * zeroing out-of-range lanes in a single paddusb/vpaddusb instruction). */
                LLVMValueRef c70 = simd_const_int_vec(ctx, ctx->i8_ty, 0x70u, 16u);
                LLVMValueRef adj = simd_call_binary_intrinsic(ctx, "llvm.uadd.sat", vec_ty, idx, c70, "swz.adj");
                LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, NULL, 0);
                LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, NULL, 0);
                LLVMValueRef args[2] = {tbl, adj};
                LLVMBuildRet(ctx->builder, LLVMBuildCall2(ctx->builder, ifn_ty, ifn, args, 2, "vpshufb"));
                return true;
            }
        }
        /* Portable branchless fallback for baseline SSE2 (zero UB, zero SIGILL) */
        LLVMTypeRef buf_ty = LLVMArrayType2(ctx->i8_ty, 32u);
        LLVMValueRef buf = ir_abi_create_entry_alloca(ctx, llvm_fn, buf_ty, 16u, "swz.buf");
        LLVMValueRef st0 = LLVMBuildStore(ctx->builder, tbl, buf);
        LLVMSetAlignment(st0, 16u);
        LLVMValueRef off16 = LLVMConstInt(ctx->usize_ty, 16u, 0);
        LLVMValueRef hi_ptr = LLVMBuildInBoundsGEP2(ctx->builder, ctx->i8_ty, buf, &off16, 1, "swz.hi");
        LLVMValueRef st1 = LLVMBuildStore(ctx->builder, LLVMConstNull(vec_ty), hi_ptr);
        LLVMSetAlignment(st1, 16u);
        LLVMValueRef clamped = simd_call_binary_intrinsic(
            ctx, "llvm.umin", vec_ty, idx, simd_const_int_vec(ctx, ctx->i8_ty, 16u, 16u), "swz.clamp"
        );
        LLVMValueRef out = LLVMGetPoison(vec_ty);
        for (uint32_t i = 0; i < 16u; ++i) {
            LLVMValueRef ci = LLVMConstInt(ctx->i32_ty, i, 0);
            LLVMValueRef lane_i = LLVMBuildExtractElement(ctx->builder, clamped, ci, "swz.li");
            LLVMValueRef z_i = LLVMBuildZExt(ctx->builder, lane_i, ctx->usize_ty, "swz.zi");
            LLVMValueRef ep = LLVMBuildInBoundsGEP2(ctx->builder, ctx->i8_ty, buf, &z_i, 1, "swz.ep");
            LLVMValueRef b = LLVMBuildLoad2(ctx->builder, ctx->i8_ty, ep, "swz.b");
            out = LLVMBuildInsertElement(ctx->builder, out, b, ci, "swz.out");
        }
        LLVMBuildRet(ctx->builder, out);
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_LOW_HALF:
    case SEMANTIC_INTRINSIC_SIMD_HIGH_HALF:
    case SEMANTIC_INTRINSIC_SIMD_MASK_LOW_HALF:
    case SEMANTIC_INTRINSIC_SIMD_MASK_HIGH_HALF: {
        uint32_t half = lanes / 2u;
        uint32_t base = (info->kind == SEMANTIC_INTRINSIC_SIMD_HIGH_HALF ||
                         info->kind == SEMANTIC_INTRINSIC_SIMD_MASK_HIGH_HALF) ? half : 0u;
        uint32_t idx[32];
        for (uint32_t i = 0; i < half; ++i) idx[i] = base + i;
        LLVMValueRef v = LLVMGetParam(llvm_fn, 0);
        LLVMBuildRet(ctx->builder, simd_shuffle_const(ctx, v, LLVMGetPoison(vec_ty), idx, half, "vhalf"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_FROM_HALVES:
    case SEMANTIC_INTRINSIC_SIMD_MASK_FROM_HALVES: {
        uint32_t idx[64];
        for (uint32_t i = 0; i < lanes; ++i) idx[i] = i;
        LLVMBuildRet(ctx->builder, simd_shuffle_const(ctx, LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1), idx, lanes, "vconcat"));
        return true;
    }
    default:
        return false;
    }
}

static bool lower_simd_cast(const IrSimdCtx *sc) {
    IrContext *ctx = sc->ctx;
    LLVMValueRef llvm_fn = sc->llvm_fn;
    const SemanticIntrinsicInfo *info = sc->info;
    const SemanticType *et = sc->et;
    uint32_t lanes = sc->lanes;
    LLVMTypeRef vec_ty = sc->vec_ty;
    bool is_flt = sc->is_flt;
    bool is_sgn = sc->is_sgn;
    const SemanticType *dst_vt = &ctx->program->types.data[info->aux_type_id];
    const SemanticType *dst_et = &ctx->program->types.data[dst_vt->data.simd_info.element_type_id];
    LLVMTypeRef dst_ty = ir_get_llvm_type(ctx, info->aux_type_id);
    LLVMValueRef v = LLVMGetParam(llvm_fn, 0);
    bool dst_flt = ir_type_is_float(dst_et->kind);
    bool dst_sgn = ir_type_is_signed_int(dst_et->kind);

    if (et->kind == dst_et->kind) {
        LLVMBuildRet(ctx->builder, v);
    } else if (!is_flt && !dst_flt) {
        if (et->size == dst_et->size) {
            LLVMBuildRet(ctx->builder, v);
        } else if (dst_et->size < et->size) {
            LLVMBuildRet(ctx->builder, LLVMBuildTrunc(ctx->builder, v, dst_ty, "vcast.tr"));
        } else {
            LLVMBuildRet(ctx->builder, is_sgn ? LLVMBuildSExt(ctx->builder, v, dst_ty, "vcast.sext")
                                              : LLVMBuildZExt(ctx->builder, v, dst_ty, "vcast.zext"));
        }
    } else if (is_flt && dst_flt) {
        LLVMBuildRet(ctx->builder, (dst_et->size > et->size)
                                       ? LLVMBuildFPExt(ctx->builder, v, dst_ty, "vcast.fpext")
                                       : LLVMBuildFPTrunc(ctx->builder, v, dst_ty, "vcast.fptrunc"));
    } else if (!is_flt && dst_flt) {
        LLVMBuildRet(ctx->builder, is_sgn ? LLVMBuildSIToFP(ctx->builder, v, dst_ty, "vcast.sitofp")
                                          : LLVMBuildUIToFP(ctx->builder, v, dst_ty, "vcast.uitofp"));
    } else if ((ctx->program->target.target.arch == SEMANTIC_ARCH_X86 ||
                ctx->program->target.target.arch == SEMANTIC_ARCH_X86_64) &&
               dst_et->size <= 4u) {
        /* x86/x86-64 SSE2/AVX2 vectorized saturating float-to-int lowering:
         * avoids LLVM SDAG scalarization of llvm.fptosi/ui.sat into 41 scalar ops
         * while matching IEEE/LLVM saturation bit-for-bit on NaN, +/-Inf, and bounds. */
        LLVMTypeRef flt_ety = (et->kind == SEMANTIC_TYPE_F32) ? ctx->f32_ty : ctx->f64_ty;
        LLVMTypeRef i32_vec_ty = LLVMVectorType(ctx->i32_ty, lanes);
        LLVMValueRef fzero = simd_splat_val(ctx, LLVMConstReal(flt_ety, 0.0), lanes);
        LLVMValueRef izero_dst = LLVMConstNull(dst_ty);
        LLVMValueRef izero_i32 = LLVMConstNull(i32_vec_ty);

        if (dst_sgn) {
            bool is_f32_to_i32 = (et->kind == SEMANTIC_TYPE_F32 && dst_et->size == 4u);
            double lo_d = -2147483648.0;
            double hi_d = 2147483647.0;
            if (dst_et->size == 1u) {
                lo_d = -128.0;
                hi_d = 127.0;
            } else if (dst_et->size == 2u) {
                lo_d = -32768.0;
                hi_d = 32767.0;
            }
            LLVMValueRef flo = simd_splat_val(ctx, LLVMConstReal(flt_ety, lo_d), lanes);
            LLVMValueRef s1_cmp = LLVMBuildFCmp(ctx->builder, LLVMRealOGT, v, flo, "vcast.gtmin");
            LLVMValueRef s1 = LLVMBuildSelect(ctx->builder, s1_cmp, v, flo, "vcast.clmin");
            LLVMValueRef is_ord = LLVMBuildFCmp(ctx->builder, LLVMRealORD, v, v, "vcast.ord");

            if (is_f32_to_i32) {
                /* 2^31 - 1 is not exact in f32 (rounds up to 2^31 = 2147483648.0f).
                 * Clamp >= 2^31 to 0.0f before fptosi (zero UB) and select INT32_MAX in i32. */
                LLVMValueRef fhi_excl = simd_splat_val(ctx, LLVMConstReal(flt_ety, 2147483648.0), lanes);
                LLVMValueRef is_ge_max = LLVMBuildFCmp(ctx->builder, LLVMRealOGE, v, fhi_excl, "vcast.gemax");
                LLVMValueRef lt_max = LLVMBuildFCmp(ctx->builder, LLVMRealOLT, s1, fhi_excl, "vcast.ltmax");
                LLVMValueRef safe_v = LLVMBuildSelect(ctx->builder, lt_max, s1, fzero, "vcast.safe");
                LLVMValueRef conv = LLVMBuildFPToSI(ctx->builder, safe_v, i32_vec_ty, "vcast.si");
                LLVMValueRef imax = simd_splat_val(ctx, LLVMConstInt(ctx->i32_ty, 0x7FFFFFFFu, 0), lanes);
                LLVMValueRef sat = LLVMBuildSelect(ctx->builder, is_ge_max, imax, conv, "vcast.sat");
                LLVMValueRef res = LLVMBuildSelect(ctx->builder, is_ord, sat, izero_i32, "vcast.res");
                LLVMBuildRet(ctx->builder, res);
            } else {
                /* Both lo_d and hi_d are exact in flt_ety (i8/i16 from f32/f64, i32 from f64). */
                LLVMValueRef fhi = simd_splat_val(ctx, LLVMConstReal(flt_ety, hi_d), lanes);
                LLVMValueRef s2_cmp = LLVMBuildFCmp(ctx->builder, LLVMRealOLT, s1, fhi, "vcast.ltmax");
                LLVMValueRef safe_v = LLVMBuildSelect(ctx->builder, s2_cmp, s1, fhi, "vcast.safe");
                LLVMValueRef conv32 = LLVMBuildFPToSI(ctx->builder, safe_v, i32_vec_ty, "vcast.si");
                LLVMValueRef conv = (dst_et->size < 4u)
                                        ? LLVMBuildTrunc(ctx->builder, conv32, dst_ty, "vcast.tr")
                                        : conv32;
                LLVMValueRef res = LLVMBuildSelect(ctx->builder, is_ord, conv, izero_dst, "vcast.res");
                LLVMBuildRet(ctx->builder, res);
            }
        } else {
            /* Unsigned saturation: NaN and <= 0 both clamp cleanly to 0.0 -> 0! */
            LLVMValueRef s1_cmp = LLVMBuildFCmp(ctx->builder, LLVMRealOGT, v, fzero, "vcast.gtz");
            LLVMValueRef s1 = LLVMBuildSelect(ctx->builder, s1_cmp, v, fzero, "vcast.clz");

            if (dst_et->size < 4u) {
                /* u8 (255.0) and u16 (65535.0) are exact in both f32 and f64 and fit in non-negative i32. */
                double hi_d = (dst_et->size == 1u) ? 255.0 : 65535.0;
                LLVMValueRef fhi = simd_splat_val(ctx, LLVMConstReal(flt_ety, hi_d), lanes);
                LLVMValueRef s2_cmp = LLVMBuildFCmp(ctx->builder, LLVMRealOLT, s1, fhi, "vcast.ltmax");
                LLVMValueRef safe_v = LLVMBuildSelect(ctx->builder, s2_cmp, s1, fhi, "vcast.safe");
                LLVMValueRef conv32 = LLVMBuildFPToSI(ctx->builder, safe_v, i32_vec_ty, "vcast.si");
                LLVMBuildRet(ctx->builder, LLVMBuildTrunc(ctx->builder, conv32, dst_ty, "vcast.tr"));
            } else if (et->kind == SEMANTIC_TYPE_F64) {
                /* f64 -> u32: 0.0, 2^31, and 2^32 - 1 are all exact in f64.
                 * Subtract 2^31 ONLY on lanes >= 2^31 (Sterbenz-exact, keeps value >= 0 so
                 * truncation direction toward zero is preserved), convert via fptosi, then flip bit 31. */
                LLVMValueRef fhi = simd_splat_val(ctx, LLVMConstReal(flt_ety, 4294967295.0), lanes);
                LLVMValueRef s2_cmp = LLVMBuildFCmp(ctx->builder, LLVMRealOLT, s1, fhi, "vcast.ltmax");
                LLVMValueRef s2 = LLVMBuildSelect(ctx->builder, s2_cmp, s1, fhi, "vcast.safe");
                LLVMValueRef fbias = simd_splat_val(ctx, LLVMConstReal(flt_ety, 2147483648.0), lanes);
                LLVMValueRef hi_mask = LLVMBuildFCmp(ctx->builder, LLVMRealOGE, s2, fbias, "vcast.hi");
                LLVMValueRef sub = LLVMBuildFSub(ctx->builder, s2, fbias, "vcast.sub");
                LLVMValueRef shifted = LLVMBuildSelect(ctx->builder, hi_mask, sub, s2, "vcast.sh");
                LLVMValueRef conv = LLVMBuildFPToSI(ctx->builder, shifted, i32_vec_ty, "vcast.si");
                LLVMValueRef sign_bit = simd_splat_val(ctx, LLVMConstInt(ctx->i32_ty, 0x80000000u, 0), lanes);
                LLVMValueRef xor_mask = LLVMBuildSelect(ctx->builder, hi_mask, sign_bit, izero_i32, "vcast.xm");
                LLVMBuildRet(ctx->builder, LLVMBuildXor(ctx->builder, conv, xor_mask, "vcast.res"));
            } else {
                /* f32 -> u32: 2^32 - 1 rounds to 2^32 (4294967296.0f). Clamp >= 2^32 to 0.0f before
                 * Sterbenz-exact 2^31 split + fptosi, then select 0xFFFFFFFF for lanes >= 2^32. */
                LLVMValueRef fhi_excl = simd_splat_val(ctx, LLVMConstReal(flt_ety, 4294967296.0), lanes);
                LLVMValueRef is_ge_max = LLVMBuildFCmp(ctx->builder, LLVMRealOGE, v, fhi_excl, "vcast.gemax");
                LLVMValueRef lt_max = LLVMBuildFCmp(ctx->builder, LLVMRealOLT, s1, fhi_excl, "vcast.ltmax");
                LLVMValueRef s2 = LLVMBuildSelect(ctx->builder, lt_max, s1, fzero, "vcast.safe");
                LLVMValueRef fbias = simd_splat_val(ctx, LLVMConstReal(flt_ety, 2147483648.0), lanes);
                LLVMValueRef hi_mask = LLVMBuildFCmp(ctx->builder, LLVMRealOGE, s2, fbias, "vcast.hi");
                LLVMValueRef sub = LLVMBuildFSub(ctx->builder, s2, fbias, "vcast.sub");
                LLVMValueRef shifted = LLVMBuildSelect(ctx->builder, hi_mask, sub, s2, "vcast.sh");
                LLVMValueRef conv = LLVMBuildFPToSI(ctx->builder, shifted, i32_vec_ty, "vcast.si");
                LLVMValueRef sign_bit = simd_splat_val(ctx, LLVMConstInt(ctx->i32_ty, 0x80000000u, 0), lanes);
                LLVMValueRef xor_mask = LLVMBuildSelect(ctx->builder, hi_mask, sign_bit, izero_i32, "vcast.xm");
                LLVMValueRef combined = LLVMBuildXor(ctx->builder, conv, xor_mask, "vcast.comb");
                LLVMValueRef umax = simd_splat_val(ctx, LLVMConstInt(ctx->i32_ty, 0xFFFFFFFFu, 0), lanes);
                LLVMBuildRet(ctx->builder, LLVMBuildSelect(ctx->builder, is_ge_max, umax, combined, "vcast.res"));
            }
        }
    } else {
        const char *iname = dst_sgn ? "llvm.fptosi.sat" : "llvm.fptoui.sat";
        unsigned iid = LLVMLookupIntrinsicID(iname, strlen(iname));
        LLVMTypeRef ov[2] = {dst_ty, vec_ty};
        LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, ov, 2);
        LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, ov, 2);
        LLVMBuildRet(ctx->builder, LLVMBuildCall2(ctx->builder, ifn_ty, ifn, &v, 1, "vcast.ftoi"));
    }
    return true;
}

static bool lower_simd_mask(const IrSimdCtx *sc) {
    IrContext *ctx = sc->ctx;
    const SemanticFunction *fn = sc->fn;
    LLVMValueRef llvm_fn = sc->llvm_fn;
    const SemanticIntrinsicInfo *info = sc->info;
    const SemanticType *ft = sc->ft;
    uint32_t lanes = sc->lanes;
    LLVMTypeRef elem_int_ty = sc->elem_int_ty;
    LLVMTypeRef mask_ty = sc->mask_ty;
    switch (sc->info->kind) {
    case SEMANTIC_INTRINSIC_SIMD_MASK_SPLAT: {
        LLVMValueRef b1 = LLVMBuildICmp(ctx->builder, LLVMIntNE, LLVMGetParam(llvm_fn, 0), LLVMConstInt(ctx->i8_ty, 0, 0), "ms.b");
        LLVMValueRef lane = LLVMBuildSExt(ctx->builder, b1, elem_int_ty, "ms.lane");
        LLVMBuildRet(ctx->builder, simd_splat_val(ctx, lane, lanes));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_MASK_FROM_ARRAY: {
        SemanticTypeId arr_tid = ft->data.func_info.parameter_types.data[0];
        LLVMTypeRef bvec_ty = LLVMVectorType(ctx->i8_ty, lanes);
        LLVMValueRef p0 = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef bvec = NULL;
        if (ir_is_mem_agg(ctx, arr_tid)) {
            bvec = LLVMBuildLoad2(ctx->builder, bvec_ty, p0, "mfa.ld");
            LLVMSetAlignment(bvec, 1u);
        } else {
            LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, llvm_fn, bvec_ty, 16u, "mfa.slot");
            LLVMValueRef st = LLVMBuildStore(ctx->builder, p0, slot);
            LLVMSetAlignment(st, 1u);
            bvec = LLVMBuildLoad2(ctx->builder, bvec_ty, slot, "mfa.ld");
            LLVMSetAlignment(bvec, 16u);
        }
        LLVMValueRef c1 = LLVMBuildICmp(ctx->builder, LLVMIntNE, bvec, LLVMConstNull(bvec_ty), "mfa.c");
        LLVMBuildRet(ctx->builder, LLVMBuildSExt(ctx->builder, c1, mask_ty, "mfa.m"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_MASK_TO_ARRAY: {
        SemanticTypeId arr_tid = ft->data.func_info.return_type_id;
        LLVMTypeRef arr_ty = ir_get_llvm_type(ctx, arr_tid);
        LLVMTypeRef bvec_ty = LLVMVectorType(ctx->i8_ty, lanes);
        bool sret = ir_is_mem_agg(ctx, arr_tid);
        LLVMValueRef m = LLVMGetParam(llvm_fn, sret ? 1u : 0u);
        LLVMValueRef c1 = LLVMBuildICmp(ctx->builder, LLVMIntSLT, m, LLVMConstNull(mask_ty), "mta.c");
        LLVMValueRef bvec = LLVMBuildZExt(ctx->builder, c1, bvec_ty, "mta.b");
        if (sret) {
            LLVMValueRef st = LLVMBuildStore(ctx->builder, bvec, LLVMGetParam(llvm_fn, 0));
            LLVMSetAlignment(st, 1u);
            LLVMBuildRetVoid(ctx->builder);
        } else {
            LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, llvm_fn, bvec_ty, 16u, "mta.slot");
            LLVMValueRef st = LLVMBuildStore(ctx->builder, bvec, slot);
            LLVMSetAlignment(st, 16u);
            LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, arr_ty, slot, "mta.ld");
            LLVMSetAlignment(ld, 1u);
            LLVMBuildRet(ctx->builder, ld);
        }
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_MASK_FROM_BITMASK: {
        LLVMValueRef bits = LLVMGetParam(llvm_fn, 0);
        LLVMTypeRef in_ty = LLVMIntTypeInContext(ctx->llvm_ctx, lanes);
        LLVMValueRef lo = (lanes < 64u) ? LLVMBuildTrunc(ctx->builder, bits, in_ty, "mbm.tr") : bits;
        LLVMValueRef v1 = LLVMBuildBitCast(ctx->builder, lo, LLVMVectorType(ctx->i1_ty, lanes), "mbm.v1");
        LLVMBuildRet(ctx->builder, LLVMBuildSExt(ctx->builder, v1, mask_ty, "mbm.m"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_MASK_TO_BITMASK: {
        LLVMValueRef m = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef v1 = LLVMBuildICmp(ctx->builder, LLVMIntSLT, m, LLVMConstNull(mask_ty), "mtb.v1");
        LLVMTypeRef in_ty = LLVMIntTypeInContext(ctx->llvm_ctx, lanes);
        LLVMValueRef packed = LLVMBuildBitCast(ctx->builder, v1, in_ty, "mtb.pk");
        LLVMValueRef res = (lanes < 64u) ? LLVMBuildZExt(ctx->builder, packed, ctx->i64_ty, "mtb.u64") : packed;
        LLVMBuildRet(ctx->builder, res);
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_MASK_CAST:
        LLVMBuildRet(ctx->builder, LLVMGetParam(llvm_fn, 0));
        return true;

    case SEMANTIC_INTRINSIC_SIMD_MASK_EXTRACT: {
        LLVMValueRef m = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef idx = LLVMGetParam(llvm_fn, 1);
        simd_emit_bounds_check(ctx, llvm_fn, fn, idx, lanes, "simd mask lane index out of bounds");
        LLVMValueRef idx32 = (ctx->program->target.pointer_size == 4)
                                 ? idx
                                 : LLVMBuildTrunc(ctx->builder, idx, ctx->i32_ty, "idx32");
        LLVMValueRef el = LLVMBuildExtractElement(ctx->builder, m, idx32, "mext.el");
        LLVMValueRef c1 = LLVMBuildICmp(ctx->builder, LLVMIntSLT, el, LLVMConstInt(elem_int_ty, 0, 0), "mext.c");
        LLVMBuildRet(ctx->builder, LLVMBuildZExt(ctx->builder, c1, ctx->i8_ty, "mext.b"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_MASK_REPLACE: {
        LLVMValueRef m = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef idx = LLVMGetParam(llvm_fn, 1);
        LLVMValueRef b = LLVMGetParam(llvm_fn, 2);
        simd_emit_bounds_check(ctx, llvm_fn, fn, idx, lanes, "simd mask lane index out of bounds");
        LLVMValueRef idx32 = (ctx->program->target.pointer_size == 4)
                                 ? idx
                                 : LLVMBuildTrunc(ctx->builder, idx, ctx->i32_ty, "idx32");
        LLVMValueRef c1 = LLVMBuildICmp(ctx->builder, LLVMIntNE, b, LLVMConstInt(ctx->i8_ty, 0, 0), "mrep.c");
        LLVMValueRef lane = LLVMBuildSExt(ctx->builder, c1, elem_int_ty, "mrep.l");
        LLVMBuildRet(ctx->builder, LLVMBuildInsertElement(ctx->builder, m, lane, idx32, "mrep.out"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_MASK_BIT_AND:
        LLVMBuildRet(ctx->builder, LLVMBuildAnd(ctx->builder, LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1), "mand"));
        return true;

    case SEMANTIC_INTRINSIC_SIMD_MASK_BIT_OR:
        LLVMBuildRet(ctx->builder, LLVMBuildOr(ctx->builder, LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1), "mor"));
        return true;

    case SEMANTIC_INTRINSIC_SIMD_MASK_BIT_XOR:
        LLVMBuildRet(ctx->builder, LLVMBuildXor(ctx->builder, LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1), "mxor"));
        return true;

    case SEMANTIC_INTRINSIC_SIMD_MASK_BIT_NOT:
        LLVMBuildRet(ctx->builder, LLVMBuildXor(ctx->builder, LLVMGetParam(llvm_fn, 0), LLVMConstAllOnes(mask_ty), "mnot"));
        return true;

    case SEMANTIC_INTRINSIC_SIMD_MASK_BIT_AND_NOT: {
        LLVMValueRef nb = LLVMBuildXor(ctx->builder, LLVMGetParam(llvm_fn, 1), LLVMConstAllOnes(mask_ty), "mnotb");
        LLVMBuildRet(ctx->builder, LLVMBuildAnd(ctx->builder, LLVMGetParam(llvm_fn, 0), nb, "mandn"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SIMD_MASK_ANY:
    case SEMANTIC_INTRINSIC_SIMD_MASK_ALL: {
        LLVMValueRef m = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef v1 = LLVMBuildICmp(ctx->builder, LLVMIntSLT, m, LLVMConstNull(mask_ty), "mp.v1");
        LLVMTypeRef in_ty = LLVMIntTypeInContext(ctx->llvm_ctx, lanes);
        LLVMValueRef pk = LLVMBuildBitCast(ctx->builder, v1, in_ty, "mp.pk");
        LLVMValueRef c = (info->kind == SEMANTIC_INTRINSIC_SIMD_MASK_ANY)
                             ? LLVMBuildICmp(ctx->builder, LLVMIntNE, pk, LLVMConstInt(in_ty, 0, 0), "mp.any")
                             : LLVMBuildICmp(ctx->builder, LLVMIntEQ, pk, LLVMConstAllOnes(in_ty), "mp.all");
        LLVMBuildRet(ctx->builder, LLVMBuildZExt(ctx->builder, c, ctx->i8_ty, "mp.b"));
        return true;
    }
    default:
        return false;
    }
}

bool ir_lower_simd_intrinsic(
    IrContext *ctx,
    const SemanticFunction *fn,
    LLVMValueRef llvm_fn
) {
    const SemanticIntrinsicInfo *info = &fn->intrinsic;
    const SemanticType *vt = &ctx->program->types.data[info->target_type_id];
    const SemanticType *et = &ctx->program->types.data[vt->data.simd_info.element_type_id];
    uint32_t lanes = vt->data.simd_info.lane_count;
    LLVMTypeRef elem_int_ty = simd_lane_int_ty(ctx, et->size);
    IrSimdCtx sc;
    sc.ctx = ctx;
    sc.fn = fn;
    sc.llvm_fn = llvm_fn;
    sc.info = info;
    sc.vt = vt;
    sc.et = et;
    sc.ft = &ctx->program->types.data[fn->signature_type_id];
    sc.lanes = lanes;
    sc.vec_ty = ir_get_llvm_type(ctx, info->target_type_id);
    sc.elem_int_ty = elem_int_ty;
    sc.mask_ty = LLVMVectorType(elem_int_ty, lanes);
    sc.is_flt = ir_type_is_float(et->kind);
    sc.is_sgn = ir_type_is_signed_int(et->kind);
    sc.elem_bits = (unsigned)(et->size * 8u);

    if (lower_simd_mem_and_lane(&sc)) return true;
    if (lower_simd_arith_and_math(&sc)) return true;
    if (lower_simd_bit_and_cmp(&sc)) return true;
    if (lower_simd_reduce_and_shuffle(&sc)) return true;
    if (info->kind == SEMANTIC_INTRINSIC_SIMD_CAST) return lower_simd_cast(&sc);
    return lower_simd_mask(&sc);
}
