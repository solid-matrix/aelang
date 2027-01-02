#include "ir_internal.h"

#include <string.h>

static LLVMAtomicOrdering to_llvm_ordering(SemanticMemoryOrder ord) {
    switch (ord) {
    case SEMANTIC_MEMORDER_RELAXED: return LLVMAtomicOrderingMonotonic;
    case SEMANTIC_MEMORDER_ACQUIRE: return LLVMAtomicOrderingAcquire;
    case SEMANTIC_MEMORDER_RELEASE: return LLVMAtomicOrderingRelease;
    case SEMANTIC_MEMORDER_ACQ_REL: return LLVMAtomicOrderingAcquireRelease;
    case SEMANTIC_MEMORDER_SEQ_CST: return LLVMAtomicOrderingSequentiallyConsistent;
    default: return LLVMAtomicOrderingNotAtomic;
    }
}

bool ir_lower_intrinsic_function(IrContext *ctx, const SemanticFunction *fn, LLVMValueRef llvm_fn) {
    unsigned k_ai = LLVMGetEnumAttributeKindForName("alwaysinline", 12);
    if (k_ai != 0u) {
        LLVMAddAttributeAtIndex(llvm_fn, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
                                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_ai, 0));
    }

    LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, llvm_fn, "entry");
    LLVMPositionBuilderAtEnd(ctx->builder, entry);

    const SemanticIntrinsicInfo *info = &fn->intrinsic;
    switch (info->kind) {
    case SEMANTIC_INTRINSIC_TRAP: {
        ir_ensure_trap_decl(ctx);
        unsigned k_nr = LLVMGetEnumAttributeKindForName("noreturn", 8);
        unsigned k_cold = LLVMGetEnumAttributeKindForName("cold", 4);
        if (k_nr != 0u) {
            LLVMAddAttributeAtIndex(llvm_fn, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
                                    LLVMCreateEnumAttribute(ctx->llvm_ctx, k_nr, 0));
        }
        if (k_cold != 0u) {
            LLVMAddAttributeAtIndex(llvm_fn, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
                                    LLVMCreateEnumAttribute(ctx->llvm_ctx, k_cold, 0));
        }
        LLVMValueRef msg = LLVMGetParam(llvm_fn, 0);
        SemanticTypeId str_tid = ctx->program->core_types.type_string;
        uint32_t data_idx = ctx->struct_maps[str_tid].llvm_indices[0];
        uint32_t len_idx = ctx->struct_maps[str_tid].llvm_indices[1];
        LLVMValueRef args[2] = {
            LLVMBuildExtractValue(ctx->builder, msg, data_idx, "msg.data"),
            LLVMBuildExtractValue(ctx->builder, msg, len_idx, "msg.len"),
        };
        LLVMBuildCall2(ctx->builder, ctx->trap_fn_ty, ctx->trap_fn, args, 2, "");
        LLVMBuildUnreachable(ctx->builder);
        return true;
    }

    case SEMANTIC_INTRINSIC_FRAME_ADDRESS: {
        LLVMTypeRef p0 = ctx->ptr_ty;
        unsigned iid = LLVMLookupIntrinsicID("llvm.frameaddress", 17);
        LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &p0, 1);
        LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &p0, 1);
        LLVMValueRef zero = LLVMConstInt(ctx->i32_ty, 0, 0);
        LLVMValueRef fp = LLVMBuildCall2(ctx->builder, ifn_ty, ifn, &zero, 1, "fp");
        LLVMBuildRet(ctx->builder, fp);
        return true;
    }

    case SEMANTIC_INTRINSIC_COUNT_ONES:
    case SEMANTIC_INTRINSIC_LEADING_ZEROS:
    case SEMANTIC_INTRINSIC_TRAILING_ZEROS: {
        LLVMTypeRef tty = ir_get_llvm_type(ctx, info->target_type_id);
        const char *iname = (info->kind == SEMANTIC_INTRINSIC_COUNT_ONES) ? "llvm.ctpop"
                          : (info->kind == SEMANTIC_INTRINSIC_LEADING_ZEROS) ? "llvm.ctlz"
                                                                             : "llvm.cttz";
        unsigned iid = LLVMLookupIntrinsicID(iname, strlen(iname));
        LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &tty, 1);
        LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &tty, 1);
        LLVMValueRef p0 = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef res = NULL;
        if (info->kind == SEMANTIC_INTRINSIC_COUNT_ONES) {
            res = LLVMBuildCall2(ctx->builder, ifn_ty, ifn, &p0, 1, "ctpop");
        } else {
            LLVMValueRef args[2] = {p0, LLVMConstInt(ctx->i1_ty, 0, 0)};
            res = LLVMBuildCall2(ctx->builder, ifn_ty, ifn, args, 2, "cz");
        }
        unsigned bits = LLVMGetIntTypeWidth(tty);
        if (bits < 32u) res = LLVMBuildZExt(ctx->builder, res, ctx->i32_ty, "cz.ext");
        else if (bits > 32u) res = LLVMBuildTrunc(ctx->builder, res, ctx->i32_ty, "cz.tr");
        LLVMBuildRet(ctx->builder, res);
        return true;
    }

    case SEMANTIC_INTRINSIC_BYTE_SWAP:
    case SEMANTIC_INTRINSIC_BIT_REVERSE: {
        LLVMTypeRef tty = ir_get_llvm_type(ctx, info->target_type_id);
        const char *iname = (info->kind == SEMANTIC_INTRINSIC_BYTE_SWAP) ? "llvm.bswap" : "llvm.bitreverse";
        unsigned iid = LLVMLookupIntrinsicID(iname, strlen(iname));
        LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &tty, 1);
        LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &tty, 1);
        LLVMValueRef p0 = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef res = LLVMBuildCall2(ctx->builder, ifn_ty, ifn, &p0, 1, "bitop");
        LLVMBuildRet(ctx->builder, res);
        return true;
    }

    case SEMANTIC_INTRINSIC_MUL_HIGH: {
        LLVMTypeRef tty = ir_get_llvm_type(ctx, info->target_type_id);
        unsigned bits = LLVMGetIntTypeWidth(tty);
        LLVMTypeRef wide_ty = LLVMIntTypeInContext(ctx->llvm_ctx, bits * 2u);
        bool is_signed = ir_type_is_signed_int(ctx->program->types.data[info->target_type_id].kind);
        LLVMValueRef lhs = is_signed
            ? LLVMBuildSExt(ctx->builder, LLVMGetParam(llvm_fn, 0), wide_ty, "mulhi.l")
            : LLVMBuildZExt(ctx->builder, LLVMGetParam(llvm_fn, 0), wide_ty, "mulhi.l");
        LLVMValueRef rhs = is_signed
            ? LLVMBuildSExt(ctx->builder, LLVMGetParam(llvm_fn, 1), wide_ty, "mulhi.r")
            : LLVMBuildZExt(ctx->builder, LLVMGetParam(llvm_fn, 1), wide_ty, "mulhi.r");
        LLVMValueRef prod = LLVMBuildMul(ctx->builder, lhs, rhs, "mulhi.prod");
        LLVMValueRef hi = is_signed
            ? LLVMBuildAShr(ctx->builder, prod, LLVMConstInt(wide_ty, (uint64_t)bits, 0), "mulhi.hi")
            : LLVMBuildLShr(ctx->builder, prod, LLVMConstInt(wide_ty, (uint64_t)bits, 0), "mulhi.hi");
        LLVMValueRef res = LLVMBuildTrunc(ctx->builder, hi, tty, "mulhi.res");
        LLVMBuildRet(ctx->builder, res);
        return true;
    }

    case SEMANTIC_INTRINSIC_FABS: {
        LLVMTypeRef tty = ir_get_llvm_type(ctx, info->target_type_id);
        unsigned iid = LLVMLookupIntrinsicID("llvm.fabs", 9);
        LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &tty, 1);
        LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &tty, 1);
        LLVMValueRef p0 = LLVMGetParam(llvm_fn, 0);
        LLVMBuildRet(ctx->builder, LLVMBuildCall2(ctx->builder, ifn_ty, ifn, &p0, 1, "fabs"));
        return true;
    }

    case SEMANTIC_INTRINSIC_COPYSIGN: {
        LLVMTypeRef tty = ir_get_llvm_type(ctx, info->target_type_id);
        unsigned iid = LLVMLookupIntrinsicID("llvm.copysign", 13);
        LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &tty, 1);
        LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &tty, 1);
        LLVMValueRef args[2] = {LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1)};
        LLVMBuildRet(ctx->builder, LLVMBuildCall2(ctx->builder, ifn_ty, ifn, args, 2, "copysign"));
        return true;
    }

    case SEMANTIC_INTRINSIC_SQRT: {
        LLVMTypeRef tty = ir_get_llvm_type(ctx, info->target_type_id);
        unsigned iid = LLVMLookupIntrinsicID("llvm.sqrt", 9);
        LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &tty, 1);
        LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &tty, 1);
        LLVMValueRef p0 = LLVMGetParam(llvm_fn, 0);
        LLVMBuildRet(ctx->builder, LLVMBuildCall2(ctx->builder, ifn_ty, ifn, &p0, 1, "sqrt"));
        return true;
    }

    case SEMANTIC_INTRINSIC_MUL_ADD: {
        LLVMTypeRef tty = ir_get_llvm_type(ctx, info->target_type_id);
        unsigned iid = LLVMLookupIntrinsicID("llvm.fmuladd", 12);
        LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &tty, 1);
        LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &tty, 1);
        LLVMValueRef args[3] = {LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1), LLVMGetParam(llvm_fn, 2)};
        LLVMBuildRet(ctx->builder, LLVMBuildCall2(ctx->builder, ifn_ty, ifn, args, 3, "fmuladd"));
        return true;
    }

    case SEMANTIC_INTRINSIC_FMA: {
        LLVMTypeRef tty = ir_get_llvm_type(ctx, info->target_type_id);
        unsigned iid = LLVMLookupIntrinsicID("llvm.fma", 8);
        LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &tty, 1);
        LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &tty, 1);
        LLVMValueRef args[3] = {LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1), LLVMGetParam(llvm_fn, 2)};
        LLVMBuildRet(ctx->builder, LLVMBuildCall2(ctx->builder, ifn_ty, ifn, args, 3, "fma"));
        return true;
    }

    case SEMANTIC_INTRINSIC_FLOOR:
    case SEMANTIC_INTRINSIC_CEIL:
    case SEMANTIC_INTRINSIC_TRUNC:
    case SEMANTIC_INTRINSIC_ROUND_EVEN: {
        LLVMTypeRef tty = ir_get_llvm_type(ctx, info->target_type_id);
        const char *iname = "llvm.floor";
        if (info->kind == SEMANTIC_INTRINSIC_CEIL) iname = "llvm.ceil";
        else if (info->kind == SEMANTIC_INTRINSIC_TRUNC) iname = "llvm.trunc";
        else if (info->kind == SEMANTIC_INTRINSIC_ROUND_EVEN) iname = "llvm.nearbyint";
        unsigned iid = LLVMLookupIntrinsicID(iname, strlen(iname));
        LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &tty, 1);
        LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &tty, 1);
        LLVMValueRef p0 = LLVMGetParam(llvm_fn, 0);
        LLVMBuildRet(ctx->builder, LLVMBuildCall2(ctx->builder, ifn_ty, ifn, &p0, 1, "frnd"));
        return true;
    }

    case SEMANTIC_INTRINSIC_UNALIGNED_LOAD: {
        if (ir_is_mem_agg(ctx, info->target_type_id)) {
            const SemanticType *t = &ctx->program->types.data[info->target_type_id];
            ir_emit_memcpy_typed(ctx, LLVMGetParam(llvm_fn, 0), ir_align_u(t->align), LLVMGetParam(llvm_fn, 1), 1u, t->size);
            LLVMBuildRetVoid(ctx->builder);
            return true;
        }
        LLVMTypeRef tty = ir_get_llvm_type(ctx, info->target_type_id);
        LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, tty, LLVMGetParam(llvm_fn, 0), "uload");
        LLVMSetAlignment(ld, 1u);
        LLVMBuildRet(ctx->builder, ld);
        return true;
    }

    case SEMANTIC_INTRINSIC_UNALIGNED_STORE: {
        if (ir_is_mem_agg(ctx, info->target_type_id)) {
            const SemanticType *t = &ctx->program->types.data[info->target_type_id];
            ir_emit_memcpy_typed(ctx, LLVMGetParam(llvm_fn, 0), 1u, LLVMGetParam(llvm_fn, 1), ir_align_u(t->align), t->size);
            LLVMBuildRetVoid(ctx->builder);
            return true;
        }
        LLVMValueRef st = LLVMBuildStore(ctx->builder, LLVMGetParam(llvm_fn, 1), LLVMGetParam(llvm_fn, 0));
        LLVMSetAlignment(st, 1u);
        LLVMBuildRetVoid(ctx->builder);
        return true;
    }

    case SEMANTIC_INTRINSIC_VOLATILE_LOAD: {
        const SemanticType *t = &ctx->program->types.data[info->target_type_id];
        LLVMTypeRef tty = ir_get_llvm_type(ctx, info->target_type_id);
        LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, tty, LLVMGetParam(llvm_fn, 0), "vload");
        LLVMSetVolatile(ld, 1);
        LLVMSetAlignment(ld, ir_align_u(t->align));
        LLVMBuildRet(ctx->builder, ld);
        return true;
    }

    case SEMANTIC_INTRINSIC_VOLATILE_STORE: {
        const SemanticType *t = &ctx->program->types.data[info->target_type_id];
        LLVMValueRef st = LLVMBuildStore(ctx->builder, LLVMGetParam(llvm_fn, 1), LLVMGetParam(llvm_fn, 0));
        LLVMSetVolatile(st, 1);
        LLVMSetAlignment(st, ir_align_u(t->align));
        LLVMBuildRetVoid(ctx->builder);
        return true;
    }

    case SEMANTIC_INTRINSIC_COPY_BYTES:
    case SEMANTIC_INTRINSIC_MOVE_BYTES:
    case SEMANTIC_INTRINSIC_FILL_BYTES: {
        LLVMValueRef dst = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef arg1 = LLVMGetParam(llvm_fn, 1);
        LLVMValueRef len = LLVMGetParam(llvm_fn, 2);
        LLVMValueRef is_zero = LLVMBuildICmp(
            ctx->builder, LLVMIntEQ, len, LLVMConstInt(ctx->usize_ty, 0, 0), "bytes.zero"
        );
        LLVMBasicBlockRef op_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, llvm_fn, "bytes.op");
        LLVMBasicBlockRef done_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, llvm_fn, "bytes.done");
        LLVMBuildCondBr(ctx->builder, is_zero, done_bb, op_bb);
        LLVMPositionBuilderAtEnd(ctx->builder, op_bb);
        if (info->kind == SEMANTIC_INTRINSIC_COPY_BYTES) {
            LLVMBuildMemCpy(ctx->builder, dst, 1u, arg1, 1u, len);
        } else if (info->kind == SEMANTIC_INTRINSIC_MOVE_BYTES) {
            LLVMBuildMemMove(ctx->builder, dst, 1u, arg1, 1u, len);
        } else {
            LLVMBuildMemSet(ctx->builder, dst, arg1, len, 1u);
        }
        LLVMBuildBr(ctx->builder, done_bb);
        LLVMPositionBuilderAtEnd(ctx->builder, done_bb);
        LLVMBuildRetVoid(ctx->builder);
        return true;
    }

    case SEMANTIC_INTRINSIC_ATOMIC_LOAD: {
        const SemanticType *t = &ctx->program->types.data[info->target_type_id];
        LLVMTypeRef tty = ir_get_llvm_type(ctx, info->target_type_id);
        LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, tty, LLVMGetParam(llvm_fn, 0), "aload");
        LLVMSetOrdering(ld, to_llvm_ordering(info->success_order));
        LLVMSetAlignment(ld, ir_align_u(t->size));
        LLVMBuildRet(ctx->builder, ld);
        return true;
    }

    case SEMANTIC_INTRINSIC_ATOMIC_STORE: {
        const SemanticType *t = &ctx->program->types.data[info->target_type_id];
        LLVMValueRef st = LLVMBuildStore(ctx->builder, LLVMGetParam(llvm_fn, 1), LLVMGetParam(llvm_fn, 0));
        LLVMSetOrdering(st, to_llvm_ordering(info->success_order));
        LLVMSetAlignment(st, ir_align_u(t->size));
        LLVMBuildRetVoid(ctx->builder);
        return true;
    }

    case SEMANTIC_INTRINSIC_ATOMIC_SWAP:
    case SEMANTIC_INTRINSIC_ATOMIC_FETCH_ADD:
    case SEMANTIC_INTRINSIC_ATOMIC_FETCH_SUB:
    case SEMANTIC_INTRINSIC_ATOMIC_FETCH_AND:
    case SEMANTIC_INTRINSIC_ATOMIC_FETCH_OR:
    case SEMANTIC_INTRINSIC_ATOMIC_FETCH_XOR: {
        const SemanticType *t = &ctx->program->types.data[info->target_type_id];
        LLVMAtomicRMWBinOp binop = LLVMAtomicRMWBinOpXchg;
        if (info->kind == SEMANTIC_INTRINSIC_ATOMIC_FETCH_ADD) binop = LLVMAtomicRMWBinOpAdd;
        else if (info->kind == SEMANTIC_INTRINSIC_ATOMIC_FETCH_SUB) binop = LLVMAtomicRMWBinOpSub;
        else if (info->kind == SEMANTIC_INTRINSIC_ATOMIC_FETCH_AND) binop = LLVMAtomicRMWBinOpAnd;
        else if (info->kind == SEMANTIC_INTRINSIC_ATOMIC_FETCH_OR) binop = LLVMAtomicRMWBinOpOr;
        else if (info->kind == SEMANTIC_INTRINSIC_ATOMIC_FETCH_XOR) binop = LLVMAtomicRMWBinOpXor;
        LLVMValueRef rmw = LLVMBuildAtomicRMW(
            ctx->builder, binop, LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1),
            to_llvm_ordering(info->success_order), 0
        );
        LLVMSetAlignment(rmw, ir_align_u(t->size));
        LLVMBuildRet(ctx->builder, rmw);
        return true;
    }

    case SEMANTIC_INTRINSIC_ATOMIC_CAS:
    case SEMANTIC_INTRINSIC_ATOMIC_CAS_WEAK: {
        const SemanticType *t = &ctx->program->types.data[info->target_type_id];
        const SemanticType *ft = &ctx->program->types.data[fn->signature_type_id];
        SemanticTypeId res_tid = ft->data.func_info.return_type_id;
        const SemanticType *res_t = &ctx->program->types.data[res_tid];
        LLVMTypeRef res_ty = ir_get_llvm_type(ctx, res_tid);

        LLVMValueRef cx = LLVMBuildAtomicCmpXchg(
            ctx->builder,
            LLVMGetParam(llvm_fn, 0),
            LLVMGetParam(llvm_fn, 1),
            LLVMGetParam(llvm_fn, 2),
            to_llvm_ordering(info->success_order),
            to_llvm_ordering(info->failure_order),
            0
        );
        LLVMSetAlignment(cx, ir_align_u(t->size));
        if (info->kind == SEMANTIC_INTRINSIC_ATOMIC_CAS_WEAK) {
            LLVMSetWeak(cx, 1);
        }
        LLVMValueRef old_v = LLVMBuildExtractValue(ctx->builder, cx, 0, "cas.old");
        LLVMValueRef ok_v = LLVMBuildExtractValue(ctx->builder, cx, 1, "cas.ok");
        LLVMTypeRef tag_ty = ir_get_llvm_type(ctx, res_t->data.variant_info.tag_type_id);
        LLVMValueRef tag = LLVMBuildSelect(
            ctx->builder, ok_v, LLVMConstInt(tag_ty, 0, 0), LLVMConstInt(tag_ty, 1, 0), "cas.tag"
        );

        if (ctx->variant_info[res_tid].is_direct_payload) {
            LLVMValueRef agg = LLVMConstNull(res_ty);
            agg = LLVMBuildInsertValue(ctx->builder, agg, tag, 0, "cas.r0");
            agg = LLVMBuildInsertValue(ctx->builder, agg, old_v, ctx->variant_info[res_tid].payload_index, "cas.r1");
            LLVMBuildRet(ctx->builder, agg);
            return true;
        }

        LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, llvm_fn, res_ty, ir_align_u(res_t->align), "cas.res");
        LLVMValueRef zst = LLVMBuildStore(ctx->builder, LLVMConstNull(res_ty), slot);
        LLVMSetAlignment(zst, ir_align_u(res_t->align));
        LLVMValueRef st_tag = LLVMBuildStore(ctx->builder, tag, slot);
        LLVMSetAlignment(st_tag, ir_align_u(ctx->program->types.data[res_t->data.variant_info.tag_type_id].align));
        LLVMValueRef poff = LLVMConstInt(ctx->usize_ty, res_t->data.variant_info.payload_offset, 0);
        LLVMValueRef pptr = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, slot, &poff, 1, "cas.pptr");
        LLVMValueRef st_p = LLVMBuildStore(ctx->builder, old_v, pptr);
        LLVMSetAlignment(st_p, ir_align_u(t->align));
        LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, res_ty, slot, "cas.ret");
        LLVMSetAlignment(ld, ir_align_u(res_t->align));
        LLVMBuildRet(ctx->builder, ld);
        return true;
    }

    case SEMANTIC_INTRINSIC_ATOMIC_FENCE:
        LLVMBuildFence(ctx->builder, to_llvm_ordering(info->success_order), 0, "");
        LLVMBuildRetVoid(ctx->builder);
        return true;

    case SEMANTIC_INTRINSIC_COMPILER_FENCE:
        LLVMBuildFence(ctx->builder, to_llvm_ordering(info->success_order), 1, "");
        LLVMBuildRetVoid(ctx->builder);
        return true;

    case SEMANTIC_INTRINSIC_ATOMIC_SPIN_LOOP: {
        SemanticArch arch = ctx->program->target.target.arch;
        if (arch == SEMANTIC_ARCH_X86 || arch == SEMANTIC_ARCH_X86_64) {
            unsigned iid = LLVMLookupIntrinsicID("llvm.x86.sse2.pause", 19);
            if (iid != 0u) {
                LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, NULL, 0);
                LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, NULL, 0);
                LLVMBuildCall2(ctx->builder, ifn_ty, ifn, NULL, 0, "");
            }
        } else if (arch == SEMANTIC_ARCH_AARCH64) {
            unsigned iid = LLVMLookupIntrinsicID("llvm.aarch64.isb", 16);
            if (iid != 0u) {
                LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, NULL, 0);
                LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, NULL, 0);
                LLVMValueRef arg = LLVMConstInt(ctx->i32_ty, 15, 0);
                LLVMBuildCall2(ctx->builder, ifn_ty, ifn, &arg, 1, "");
            }
        }
        LLVMBuildRetVoid(ctx->builder);
        return true;
    }

    case SEMANTIC_INTRINSIC_NONE:
        break;

    default:
        if (info->kind >= SEMANTIC_INTRINSIC_SIMD_SPLAT &&
            info->kind <= SEMANTIC_INTRINSIC_SIMD_MASK_FROM_HALVES) {
            return ir_lower_simd_intrinsic(ctx, fn, llvm_fn);
        }
        break;
    }

    ir_emit_error(ctx, IR_ERROR_UNKNOWN_INTRINSIC, fn->source, fn->span, "unhandled SemanticIntrinsicKind");
    return false;
}
