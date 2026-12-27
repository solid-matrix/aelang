#include "ir_internal.h"

#include <stdio.h>
#include <string.h>

typedef struct IrBlockScope {
    size_t defer_start;
    bool is_loop_body;
    LLVMBasicBlockRef loop_break_bb;
    LLVMBasicBlockRef loop_cond_bb;
} IrBlockScope;

typedef struct IrFnGen {
    IrContext *ctx;
    const SemanticFunction *sem_fn;
    const IrAbiFnSig *sig;
    LLVMValueRef llvm_fn;
    LLVMValueRef sret_ptr;
    LLVMValueRef *local_vals;
    size_t local_count;

    const SemanticStmt **defer_stack;
    size_t defer_count;
    size_t defer_cap;

    IrBlockScope *scope_stack;
    size_t scope_count;
    size_t scope_cap;
} IrFnGen;

static void apply_func_linkage_and_vis(
    IrContext *ctx,
    LLVMValueRef fn,
    SemanticLinkage linkage,
    bool is_entry_project,
    bool is_definition
) {
    bool is_windows = (ctx->program->target.target.os == SEMANTIC_OS_WINDOWS);

    switch (linkage) {
    case SEMANTIC_LINKAGE_INTERNAL:
        if (!ir_is_split_module(ctx)) {
            LLVMSetLinkage(fn, LLVMInternalLinkage);
            LLVMSetVisibility(fn, LLVMDefaultVisibility);
        } else {
            LLVMSetLinkage(fn, LLVMExternalLinkage);
            LLVMSetVisibility(fn, LLVMHiddenVisibility);
        }
        LLVMSetDLLStorageClass(fn, LLVMDefaultStorageClass);
        break;

    case SEMANTIC_LINKAGE_EXPORT:
        LLVMSetLinkage(fn, LLVMExternalLinkage);
        if (ctx->options->artifact == IR_ARTIFACT_DYNAMIC_LIB && is_entry_project) {
            LLVMSetVisibility(fn, LLVMDefaultVisibility);
            if (is_windows && is_definition) {
                LLVMSetDLLStorageClass(fn, LLVMDLLExportStorageClass);
            } else {
                LLVMSetDLLStorageClass(fn, LLVMDefaultStorageClass);
            }
        } else {
            LLVMSetVisibility(fn, LLVMHiddenVisibility);
            LLVMSetDLLStorageClass(fn, LLVMDefaultStorageClass);
        }
        break;

    case SEMANTIC_LINKAGE_IMPORT_STATIC:
        LLVMSetLinkage(fn, LLVMExternalLinkage);
        LLVMSetVisibility(fn, LLVMDefaultVisibility);
        LLVMSetDLLStorageClass(fn, LLVMDefaultStorageClass);
        break;

    case SEMANTIC_LINKAGE_IMPORT_DYNAMIC:
        LLVMSetLinkage(fn, LLVMExternalLinkage);
        LLVMSetVisibility(fn, LLVMDefaultVisibility);
        LLVMSetDLLStorageClass(fn, is_windows ? LLVMDLLImportStorageClass : LLVMDefaultStorageClass);
        break;

    case SEMANTIC_LINKAGE_INTRINSIC:
        LLVMSetLinkage(fn, LLVMInternalLinkage);
        LLVMSetVisibility(fn, LLVMDefaultVisibility);
        LLVMSetDLLStorageClass(fn, LLVMDefaultStorageClass);
        break;
    }
}

static void ensure_trap_decl(IrContext *ctx) {
    if (ctx->trap_fn != NULL) return;
    LLVMTypeRef params[2] = {ctx->ptr_ty, ctx->usize_ty};
    ctx->trap_fn_ty = LLVMFunctionType(ctx->void_ty, params, 2, 0);
    ctx->trap_fn = LLVMAddFunction(ctx->module, "__ae_trap", ctx->trap_fn_ty);
    LLVMSetLinkage(ctx->trap_fn, LLVMExternalLinkage);
    LLVMSetFunctionCallConv(ctx->trap_fn, LLVMCCallConv);
    unsigned k_nr = LLVMGetEnumAttributeKindForName("noreturn", 8);
    unsigned k_cold = LLVMGetEnumAttributeKindForName("cold", 4);
    if (k_nr != 0u) {
        LLVMAddAttributeAtIndex(ctx->trap_fn, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
                                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_nr, 0));
    }
    if (k_cold != 0u) {
        LLVMAddAttributeAtIndex(ctx->trap_fn, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
                                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_cold, 0));
    }
}

static void emit_trap_with_reason(
    IrContext *ctx,
    const Source *source,
    StringView qualified_name,
    const char *reason,
    Span span
) {
    ensure_trap_decl(ctx);
    SourceLocation loc = {1, 1};
    if (source != NULL) {
        (void)ae_source_get_location(source, span.begin, &loc);
    }
    char buf[512];
    int n = snprintf(
        buf, sizeof(buf), "%s at %.*s@%zu:%zu",
        reason,
        (int)qualified_name.length,
        qualified_name.data ? (const char *)qualified_name.data : "",
        loc.line, loc.column
    );
    size_t len = (n > 0) ? ((size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1u) : 0u;
    StringView msg_sv = {(const uint8_t *)buf, len};
    LLVMValueRef str_ptr = ir_get_or_create_string_global(ctx, msg_sv);
    LLVMValueRef args[2] = {str_ptr, LLVMConstInt(ctx->usize_ty, (uint64_t)len, 0)};
    LLVMBuildCall2(ctx->builder, ctx->trap_fn_ty, ctx->trap_fn, args, 2, "");
    LLVMBuildUnreachable(ctx->builder);
}

static void emit_debug_null_check(
    IrFnGen *fg,
    LLVMValueRef ptr_val,
    const char *reason,
    Span op_span
) {
    IrContext *ctx = fg->ctx;
    if (ctx->program->mode != SEMANTIC_BUILD_MODE_DEBUG) return;

    LLVMValueRef is_null = LLVMBuildICmp(
        ctx->builder, LLVMIntEQ, ptr_val, LLVMConstPointerNull(ctx->ptr_ty), "null.chk"
    );
    LLVMBasicBlockRef trap_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "null.trap");
    LLVMBasicBlockRef ok_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "null.ok");
    LLVMBuildCondBr(ctx->builder, is_null, trap_bb, ok_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, trap_bb);
    emit_trap_with_reason(ctx, fg->sem_fn->source, fg->sem_fn->qualified_name, reason, op_span);

    LLVMPositionBuilderAtEnd(ctx->builder, ok_bb);
}

static bool block_is_terminated(IrContext *ctx) {
    LLVMBasicBlockRef cur = LLVMGetInsertBlock(ctx->builder);
    return cur != NULL && LLVMGetBasicBlockTerminator(cur) != NULL;
}

static bool is_direct_zeroed_expr(const SemanticExpr *expr) {
    return expr != NULL &&
           expr->kind == SEMANTIC_EXPR_CONST &&
           expr->data.const_val.kind == SEMANTIC_CONST_ZERO;
}

static void push_defer(IrFnGen *fg, const SemanticStmt *stmt) {
    if (fg->defer_count == fg->defer_cap) {
        size_t new_cap = fg->defer_cap == 0 ? 8 : fg->defer_cap * 2;
        const SemanticStmt **nd = (const SemanticStmt **)ae_arena_calloc(
            fg->ctx->scratch_arena, new_cap, sizeof(const SemanticStmt *)
        );
        if (fg->defer_count > 0) {
            memcpy(nd, fg->defer_stack, fg->defer_count * sizeof(const SemanticStmt *));
        }
        fg->defer_stack = nd;
        fg->defer_cap = new_cap;
    }
    fg->defer_stack[fg->defer_count++] = stmt;
}

static void push_scope(IrFnGen *fg, bool is_loop, LLVMBasicBlockRef brk_bb, LLVMBasicBlockRef cond_bb) {
    if (fg->scope_count == fg->scope_cap) {
        size_t new_cap = fg->scope_cap == 0 ? 8 : fg->scope_cap * 2;
        IrBlockScope *ns = (IrBlockScope *)ae_arena_calloc(
            fg->ctx->scratch_arena, new_cap, sizeof(IrBlockScope)
        );
        if (fg->scope_count > 0) {
            memcpy(ns, fg->scope_stack, fg->scope_count * sizeof(IrBlockScope));
        }
        fg->scope_stack = ns;
        fg->scope_cap = new_cap;
    }
    IrBlockScope s = {fg->defer_count, is_loop, brk_bb, cond_bb};
    fg->scope_stack[fg->scope_count++] = s;
}

static void lower_stmt(IrFnGen *fg, const SemanticStmt *stmt);
static LLVMValueRef lower_expr(IrFnGen *fg, const SemanticExpr *expr);
static void lower_expr_into(IrFnGen *fg, const SemanticExpr *expr, LLVMValueRef dst_ptr, unsigned dst_align);

static void emit_memcpy_typed(
    IrContext *ctx,
    LLVMValueRef dst_ptr,
    unsigned dst_align,
    LLVMValueRef src_ptr,
    unsigned src_align,
    uint64_t size
) {
    LLVMBuildMemCpy(
        ctx->builder,
        dst_ptr, dst_align > 0u ? dst_align : 1u,
        src_ptr, src_align > 0u ? src_align : 1u,
        LLVMConstInt(ctx->usize_ty, size, 0)
    );
}

static void store_val_into_slot(
    IrFnGen *fg,
    SemanticTypeId tid,
    LLVMValueRef val_or_ptr,
    LLVMValueRef dst_ptr,
    unsigned dst_align
) {
    IrContext *ctx = fg->ctx;
    const SemanticType *t = &ctx->program->types.data[tid];
    unsigned tal = ir_align_u(t->align);
    unsigned dal = dst_align > 0u ? dst_align : tal;
    if (ir_is_mem_agg(ctx, tid)) {
        emit_memcpy_typed(ctx, dst_ptr, dal, val_or_ptr, tal, t->size);
    } else {
        LLVMValueRef st = LLVMBuildStore(ctx->builder, val_or_ptr, dst_ptr);
        LLVMSetAlignment(st, dal);
    }
}

static LLVMValueRef emit_const_agg_global(
    IrContext *ctx,
    const SemanticConstValue *cv,
    SemanticTypeId tid
) {
    LLVMValueRef init = ir_lower_const_value(ctx, cv);
    if (init == NULL) return NULL;
    const SemanticType *t = &ctx->program->types.data[tid];
    LLVMValueRef g = LLVMAddGlobal(ctx->module, LLVMTypeOf(init), ".const.agg");
    LLVMSetInitializer(g, init);
    LLVMSetGlobalConstant(g, 1);
    LLVMSetLinkage(g, LLVMPrivateLinkage);
    LLVMSetUnnamedAddress(g, LLVMGlobalUnnamedAddr);
    LLVMSetAlignment(g, ir_align_u(t->align));
    return g;
}

static void emit_defers_down_to(IrFnGen *fg, size_t target_defer_count) {
    size_t saved_count = fg->defer_count;
    for (size_t i = saved_count; i > target_defer_count; --i) {
        if (block_is_terminated(fg->ctx)) break;
        fg->defer_count = i - 1;
        lower_stmt(fg, fg->defer_stack[i - 1]);
    }
    fg->defer_count = saved_count;
}

static LLVMValueRef lower_call_expr(IrFnGen *fg, const SemanticExpr *expr) {
    IrContext *ctx = fg->ctx;
    const SemanticExpr *callee_expr = expr->data.call.callee;

    /* Determine whether this is a direct call to core::trap (exempt from post-call never guard) */
    bool is_direct_core_trap = false;
    if (callee_expr->kind == SEMANTIC_EXPR_FUNC_REF) {
        const SemanticFunction *cfn = &ctx->program->functions.data[callee_expr->data.func_id];
        if (cfn->linkage == SEMANTIC_LINKAGE_INTRINSIC &&
            cfn->intrinsic.kind == SEMANTIC_INTRINSIC_TRAP) {
            is_direct_core_trap = true;
        }
    }

    const SemanticType *ft = &ctx->program->types.data[callee_expr->type_id];
    const IrAbiFnSig *csig = ir_abi_get_fn_sig(ctx, callee_expr->type_id);
    if (csig == NULL) return NULL;

    /* 1. Evaluate callee first, then arguments strictly left-to-right */
    LLVMValueRef callee_val = lower_expr(fg, callee_expr);
    if (callee_val == NULL || ctx->has_error) return NULL;

    size_t acnt = expr->data.call.arguments.count;
    LLVMValueRef *raw_args = NULL;
    if (acnt > 0) {
        raw_args = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, acnt, sizeof(LLVMValueRef));
        for (size_t i = 0; i < acnt; ++i) {
            const SemanticExpr *aexpr = expr->data.call.arguments.data[i];
            const IrAbiArgInfo *pinfo = &csig->params[i];
            if (is_direct_zeroed_expr(aexpr) &&
                (pinfo->kind == IR_ABI_ARG_BYVAL || pinfo->kind == IR_ABI_ARG_INDIRECT ||
                 (pinfo->kind == IR_ABI_ARG_DIRECT && pinfo->coerced_ty != pinfo->orig_ty))) {
                raw_args[i] = NULL;
                continue;
            }
            raw_args[i] = lower_expr(fg, aexpr);
            if (raw_args[i] == NULL || ctx->has_error) return NULL;
        }
    }

    /* 2. DEBUG null check on callee before invoking (skip for direct known non-null function symbol) */
    if (callee_expr->kind != SEMANTIC_EXPR_FUNC_REF) {
        emit_debug_null_check(fg, callee_val, "null function call", expr->data.call.op_span);
    }

    /* 3. Prepare ABI-classified LLVM call arguments */
    LLVMValueRef sret_slot = NULL;
    size_t llvm_acnt = acnt + (csig->has_sret ? 1u : 0u);
    LLVMValueRef *llvm_args = NULL;
    if (llvm_acnt > 0) {
        llvm_args = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, llvm_acnt, sizeof(LLVMValueRef));
    }
    size_t out_i = 0;
    if (csig->has_sret) {
        sret_slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, csig->ret.orig_ty, csig->ret.align, "call.sret");
        llvm_args[out_i++] = sret_slot;
    }
    for (size_t i = 0; i < acnt; ++i) {
        const IrAbiArgInfo *pinfo = &csig->params[i];
        bool arg_zeroed = is_direct_zeroed_expr(expr->data.call.arguments.data[i]);
        if (pinfo->kind == IR_ABI_ARG_BYVAL || pinfo->kind == IR_ABI_ARG_INDIRECT) {
            LLVMValueRef tmp = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, pinfo->orig_ty, pinfo->align, "call.arg");
            if (arg_zeroed) {
                const SemanticType *at = &ctx->program->types.data[pinfo->orig_tid];
                LLVMBuildMemSet(
                    ctx->builder, tmp, LLVMConstInt(ctx->i8_ty, 0, 0),
                    LLVMConstInt(ctx->usize_ty, at->size, 0), pinfo->align
                );
            } else {
                store_val_into_slot(fg, pinfo->orig_tid, raw_args[i], tmp, pinfo->align);
            }
            llvm_args[out_i++] = tmp;
        } else if (arg_zeroed && pinfo->kind == IR_ABI_ARG_DIRECT && pinfo->coerced_ty != pinfo->orig_ty) {
            llvm_args[out_i++] = LLVMConstNull(pinfo->coerced_ty);
        } else if (ir_is_mem_agg(ctx, pinfo->orig_tid)) {
            /* Direct large aggregate (e.g. AArch64 24B/32B HFA [3/4 x double]) */
            LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, pinfo->coerced_ty, raw_args[i], "hfa.arg");
            LLVMSetAlignment(ld, pinfo->align);
            llvm_args[out_i++] = ld;
        } else {
            llvm_args[out_i++] = ir_abi_pack_value(ctx, fg->llvm_fn, pinfo, raw_args[i]);
        }
    }

    const char *cname = (csig->ret.kind == IR_ABI_ARG_DIRECT) ? "call.res" : "";
    LLVMValueRef call_inst = LLVMBuildCall2(
        ctx->builder, csig->llvm_fn_type, callee_val, llvm_args, (unsigned)llvm_acnt, cname
    );
    bool is_never = (ft->data.func_info.return_kind == SEMANTIC_RETURN_NEVER);
    ir_abi_apply_call_attrs(ctx, call_inst, csig, is_never);

    if (is_never) {
        if (is_direct_core_trap) {
            LLVMBuildUnreachable(ctx->builder);
        } else {
            emit_trap_with_reason(
                ctx, fg->sem_fn->source, fg->sem_fn->qualified_name,
                "never function returned", expr->data.call.op_span
            );
        }
        return NULL;
    }

    if (csig->ret.kind == IR_ABI_ARG_IGNORE) {
        return NULL;
    }
    if (csig->has_sret) {
        if (ir_is_mem_agg(ctx, csig->ret.orig_tid)) {
            return sret_slot;
        }
        LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, csig->ret.orig_ty, sret_slot, "call.sret.val");
        LLVMSetAlignment(ld, csig->ret.align);
        return ld;
    }
    if (ir_is_mem_agg(ctx, csig->ret.orig_tid)) {
        /* Direct large aggregate return (e.g. AArch64 24B/32B HFA) */
        LLVMValueRef hslot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, csig->ret.orig_ty, csig->ret.align, "call.hfa");
        LLVMValueRef st = LLVMBuildStore(ctx->builder, call_inst, hslot);
        LLVMSetAlignment(st, csig->ret.align);
        return hslot;
    }
    return ir_abi_unpack_value(ctx, fg->llvm_fn, &csig->ret, call_inst);
}

static LLVMValueRef lower_builtin_expr(IrFnGen *fg, const SemanticExpr *expr) {
    IrContext *ctx = fg->ctx;
    SemanticBuiltinOp op = expr->data.builtin.op;
    bool skip_eval_zeroed = (op == SEMANTIC_BUILTIN_BITCAST && is_direct_zeroed_expr(expr->data.builtin.operand));
    LLVMValueRef src = NULL;
    if (!skip_eval_zeroed) {
        src = lower_expr(fg, expr->data.builtin.operand);
        if (src == NULL || ctx->has_error) return NULL;
    }

    SemanticTypeId src_tid = expr->data.builtin.operand->type_id;
    SemanticTypeId dst_tid = expr->type_id;
    const SemanticType *st = &ctx->program->types.data[src_tid];
    const SemanticType *dt = &ctx->program->types.data[dst_tid];
    LLVMTypeRef src_ty = ir_get_llvm_type(ctx, src_tid);
    LLVMTypeRef dst_ty = ir_get_llvm_type(ctx, dst_tid);

    switch (op) {
    case SEMANTIC_BUILTIN_ITOI: {
        unsigned sb = ir_type_int_bits(ctx, st->kind);
        unsigned db = ir_type_int_bits(ctx, dt->kind);
        if (sb == db) return src;
        if (db < sb) return LLVMBuildTrunc(ctx->builder, src, dst_ty, "itoi.trunc");
        return ir_type_is_signed_int(st->kind)
                   ? LLVMBuildSExt(ctx->builder, src, dst_ty, "itoi.sext")
                   : LLVMBuildZExt(ctx->builder, src, dst_ty, "itoi.zext");
    }
    case SEMANTIC_BUILTIN_FTOF:
        if (src_ty == dst_ty) return src;
        return (dt->kind == SEMANTIC_TYPE_F64)
                   ? LLVMBuildFPExt(ctx->builder, src, dst_ty, "ftof.ext")
                   : LLVMBuildFPTrunc(ctx->builder, src, dst_ty, "ftof.trunc");

    case SEMANTIC_BUILTIN_ITOF:
        return ir_type_is_signed_int(st->kind)
                   ? LLVMBuildSIToFP(ctx->builder, src, dst_ty, "itof.s")
                   : LLVMBuildUIToFP(ctx->builder, src, dst_ty, "itof.u");

    case SEMANTIC_BUILTIN_FTOI: {
        const char *iname = ir_type_is_signed_int(dt->kind) ? "llvm.fptosi.sat" : "llvm.fptoui.sat";
        unsigned iid = LLVMLookupIntrinsicID(iname, strlen(iname));
        LLVMTypeRef overload_tys[2] = {dst_ty, src_ty};
        LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, overload_tys, 2);
        LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, overload_tys, 2);
        return LLVMBuildCall2(ctx->builder, ifn_ty, ifn, &src, 1, "ftoi.sat");
    }

    case SEMANTIC_BUILTIN_ITOE:
    case SEMANTIC_BUILTIN_ETOI:
    case SEMANTIC_BUILTIN_REF_NARROW:
        return src;

    case SEMANTIC_BUILTIN_BITCAST: {
        if (ir_is_mem_agg(ctx, dst_tid)) {
            unsigned al = ir_align_u(st->align > dt->align ? st->align : dt->align);
            LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, dst_ty, al, "bc.agg");
            if (is_direct_zeroed_expr(expr->data.builtin.operand)) {
                LLVMBuildMemSet(
                    ctx->builder, slot, LLVMConstInt(ctx->i8_ty, 0, 0),
                    LLVMConstInt(ctx->usize_ty, dt->size, 0), al
                );
            } else {
                emit_memcpy_typed(ctx, slot, al, src, ir_align_u(st->align), dt->size);
            }
            return slot;
        }
        if (src_ty == dst_ty) return src;
        LLVMTypeKind sk = LLVMGetTypeKind(src_ty);
        LLVMTypeKind dk = LLVMGetTypeKind(dst_ty);
        if (sk == LLVMPointerTypeKind && dk == LLVMIntegerTypeKind) {
            return LLVMBuildPtrToInt(ctx->builder, src, dst_ty, "bc.p2i");
        }
        if (sk == LLVMIntegerTypeKind && dk == LLVMPointerTypeKind) {
            return LLVMBuildIntToPtr(ctx->builder, src, dst_ty, "bc.i2p");
        }
        if ((sk == LLVMIntegerTypeKind || sk == LLVMFloatTypeKind || sk == LLVMDoubleTypeKind) &&
            (dk == LLVMIntegerTypeKind || dk == LLVMFloatTypeKind || dk == LLVMDoubleTypeKind)) {
            return LLVMBuildBitCast(ctx->builder, src, dst_ty, "bc.val");
        }
        unsigned al = ir_align_u(st->align > dt->align ? st->align : dt->align);
        LLVMTypeRef buf_ty = LLVMArrayType2(ctx->i8_ty, dt->size);
        LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, buf_ty, al, "bc.tmp");
        if (is_direct_zeroed_expr(expr->data.builtin.operand)) {
            LLVMBuildMemSet(
                ctx->builder, slot, LLVMConstInt(ctx->i8_ty, 0, 0),
                LLVMConstInt(ctx->usize_ty, dt->size, 0), al
            );
        } else {
            LLVMValueRef sto = LLVMBuildStore(ctx->builder, src, slot);
            LLVMSetAlignment(sto, ir_align_u(st->align));
        }
        LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, dst_ty, slot, "bc.ld");
        LLVMSetAlignment(ld, ir_align_u(dt->align));
        return ld;
    }

    case SEMANTIC_BUILTIN_OFFSET: {
        LLVMValueRef idx = lower_expr(fg, expr->data.builtin.second_operand);
        if (idx == NULL || ctx->has_error) return NULL;
        LLVMTypeRef pty = ir_get_llvm_type(ctx, st->data.ref_info.pointee_type_id);
        return LLVMBuildGEP2(ctx->builder, pty, src, &idx, 1, "ptr.offset");
    }
    }

    ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, fg->sem_fn->source, expr->span, "unknown SemanticBuiltinOp");
    return NULL;
}

static LLVMValueRef lower_expr(IrFnGen *fg, const SemanticExpr *expr) {
    IrContext *ctx = fg->ctx;
    if (expr == NULL || ctx->has_error) return NULL;

    switch (expr->kind) {
    case SEMANTIC_EXPR_CONST: {
        if (ir_is_mem_agg(ctx, expr->type_id)) {
            const SemanticType *t = &ctx->program->types.data[expr->type_id];
            unsigned al = ir_align_u(t->align);
            if (expr->data.const_val.kind == SEMANTIC_CONST_ZERO) {
                LLVMValueRef slot = ir_abi_create_entry_alloca(
                    ctx, fg->llvm_fn, ir_get_llvm_type(ctx, expr->type_id), al, "zero.agg"
                );
                LLVMBuildMemSet(
                    ctx->builder, slot, LLVMConstInt(ctx->i8_ty, 0, 0),
                    LLVMConstInt(ctx->usize_ty, t->size, 0), al
                );
                return slot;
            }
            return emit_const_agg_global(ctx, &expr->data.const_val, expr->type_id);
        }
        LLVMValueRef cv = ir_lower_const_value(ctx, &expr->data.const_val);
        if (cv == NULL) return NULL;
        LLVMTypeRef expected_ty = ir_get_llvm_type(ctx, expr->type_id);
        if (LLVMTypeOf(cv) == expected_ty) {
            return cv;
        }
        /* Concrete packed union/variant const with reloc ptr -> copy via aligned stack slot to expected_ty */
        const SemanticType *t = &ctx->program->types.data[expr->type_id];
        unsigned al = ir_align_u(t->align);
        LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, expected_ty, al, "const.coerce");
        LLVMValueRef st = LLVMBuildStore(ctx->builder, cv, slot);
        LLVMSetAlignment(st, al);
        LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, expected_ty, slot, "const.val");
        LLVMSetAlignment(ld, al);
        return ld;
    }

    case SEMANTIC_EXPR_LOCAL_REF:
        return fg->local_vals[expr->data.local_id];

    case SEMANTIC_EXPR_GLOBAL_REF:
        return ctx->globals[expr->data.global_id];

    case SEMANTIC_EXPR_FUNC_REF:
        return ctx->functions[expr->data.func_id];

    case SEMANTIC_EXPR_UNARY: {
        LLVMValueRef opv = lower_expr(fg, expr->data.unary.operand);
        if (opv == NULL || ctx->has_error) return NULL;
        const SemanticType *ot = &ctx->program->types.data[expr->data.unary.operand->type_id];
        switch (expr->data.unary.op) {
        case SYNTAX_OPERATOR_NEGATIVE:
            if (ir_type_is_float(ot->kind)) {
                return LLVMBuildFNeg(ctx->builder, opv, "fneg");
            }
            return LLVMBuildSub(ctx->builder, LLVMConstNull(LLVMTypeOf(opv)), opv, "ineg");

        case SYNTAX_OPERATOR_LOGICAL_NOT: {
            LLVMValueRef cmp = LLVMBuildICmp(
                ctx->builder, LLVMIntEQ, opv, LLVMConstInt(ctx->i8_ty, 0, 0), "lnot"
            );
            return LLVMBuildZExt(ctx->builder, cmp, ctx->i8_ty, "lnot.b");
        }

        case SYNTAX_OPERATOR_BITWISE_NOT:
            return LLVMBuildXor(ctx->builder, opv, LLVMConstAllOnes(LLVMTypeOf(opv)), "bnot");

        case SYNTAX_OPERATOR_DEREFERENCE: {
            emit_debug_null_check(fg, opv, "null pointer dereference", expr->data.unary.op_span);
            SemanticTypeId ptid = ot->data.ref_info.pointee_type_id;
            const SemanticType *pt = &ctx->program->types.data[ptid];
            if (ir_is_mem_agg(ctx, ptid)) {
                unsigned al = ir_align_u(pt->align);
                LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, ir_get_llvm_type(ctx, ptid), al, "deref.agg");
                emit_memcpy_typed(ctx, slot, al, opv, al, pt->size);
                return slot;
            }
            LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, ir_get_llvm_type(ctx, ptid), opv, "deref");
            LLVMSetAlignment(ld, ir_align_u(pt->align));
            return ld;
        }
        default:
            break;
        }
        ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, fg->sem_fn->source, expr->span, "unknown unary op");
        return NULL;
    }

    case SEMANTIC_EXPR_BINARY: {
        SyntaxOperator op = expr->data.binary.op;

        /* Short-circuit && and || */
        if (op == SYNTAX_OPERATOR_LOGICAL_AND || op == SYNTAX_OPERATOR_LOGICAL_OR) {
            LLVMValueRef lv = lower_expr(fg, expr->data.binary.left);
            if (lv == NULL || ctx->has_error) return NULL;
            LLVMBasicBlockRef lhs_bb = LLVMGetInsertBlock(ctx->builder);
            LLVMValueRef lcond = LLVMBuildICmp(
                ctx->builder, LLVMIntNE, lv, LLVMConstInt(ctx->i8_ty, 0, 0), "sc.cond"
            );
            LLVMBasicBlockRef rhs_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "sc.rhs");
            LLVMBasicBlockRef merge_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "sc.merge");
            if (op == SYNTAX_OPERATOR_LOGICAL_AND) {
                LLVMBuildCondBr(ctx->builder, lcond, rhs_bb, merge_bb);
            } else {
                LLVMBuildCondBr(ctx->builder, lcond, merge_bb, rhs_bb);
            }

            LLVMPositionBuilderAtEnd(ctx->builder, rhs_bb);
            LLVMValueRef rv = lower_expr(fg, expr->data.binary.right);
            if (ctx->has_error) return NULL;
            LLVMBasicBlockRef rhs_end_bb = LLVMGetInsertBlock(ctx->builder);
            bool rhs_falls = !block_is_terminated(ctx);
            if (rhs_falls) {
                LLVMBuildBr(ctx->builder, merge_bb);
            }

            LLVMPositionBuilderAtEnd(ctx->builder, merge_bb);
            LLVMValueRef phi = LLVMBuildPhi(ctx->builder, ctx->i8_ty, "sc.res");
            LLVMValueRef short_val = LLVMConstInt(ctx->i8_ty, op == SYNTAX_OPERATOR_LOGICAL_AND ? 0u : 1u, 0);
            LLVMAddIncoming(phi, &short_val, &lhs_bb, 1);
            if (rhs_falls && rv != NULL) {
                LLVMAddIncoming(phi, &rv, &rhs_end_bb, 1);
            }
            return phi;
        }

        LLVMValueRef lv = lower_expr(fg, expr->data.binary.left);
        LLVMValueRef rv = lower_expr(fg, expr->data.binary.right);
        if (lv == NULL || rv == NULL || ctx->has_error) return NULL;

        const SemanticType *lt = &ctx->program->types.data[expr->data.binary.left->type_id];
        bool is_flt = ir_type_is_float(lt->kind);
        bool is_sig = ir_type_is_signed_int(lt->kind);

        switch (op) {
        case SYNTAX_OPERATOR_ADD:
            return is_flt ? LLVMBuildFAdd(ctx->builder, lv, rv, "fadd")
                          : LLVMBuildAdd(ctx->builder, lv, rv, "add");
        case SYNTAX_OPERATOR_SUBTRACT:
            return is_flt ? LLVMBuildFSub(ctx->builder, lv, rv, "fsub")
                          : LLVMBuildSub(ctx->builder, lv, rv, "sub");
        case SYNTAX_OPERATOR_MULTIPLY:
            return is_flt ? LLVMBuildFMul(ctx->builder, lv, rv, "fmul")
                          : LLVMBuildMul(ctx->builder, lv, rv, "mul");
        case SYNTAX_OPERATOR_DIVIDE:
        case SYNTAX_OPERATOR_REMAINDER: {
            if (is_flt) {
                return LLVMBuildFDiv(ctx->builder, lv, rv, "fdiv");
            }
            LLVMTypeRef ity = LLVMTypeOf(lv);
            LLVMValueRef is_zero = LLVMBuildICmp(ctx->builder, LLVMIntEQ, rv, LLVMConstNull(ity), "div.z");
            LLVMBasicBlockRef ztrap = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "div.ztrap");
            LLVMBasicBlockRef nz_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "div.nz");
            LLVMBuildCondBr(ctx->builder, is_zero, ztrap, nz_bb);

            LLVMPositionBuilderAtEnd(ctx->builder, ztrap);
            emit_trap_with_reason(ctx, fg->sem_fn->source, fg->sem_fn->qualified_name,
                                  "division by zero", expr->data.binary.op_span);

            LLVMPositionBuilderAtEnd(ctx->builder, nz_bb);
            if (is_sig) {
                unsigned bits = ir_type_int_bits(ctx, lt->kind);
                uint64_t min_bits = UINT64_C(1) << (bits - 1u);
                LLVMValueRef is_min = LLVMBuildICmp(ctx->builder, LLVMIntEQ, lv, LLVMConstInt(ity, min_bits, 0), "div.min");
                LLVMValueRef is_neg1 = LLVMBuildICmp(ctx->builder, LLVMIntEQ, rv, LLVMConstAllOnes(ity), "div.m1");
                LLVMValueRef is_ovf = LLVMBuildAnd(ctx->builder, is_min, is_neg1, "div.ovf");
                LLVMBasicBlockRef otrap = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "div.otrap");
                LLVMBasicBlockRef ok_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "div.ok");
                LLVMBuildCondBr(ctx->builder, is_ovf, otrap, ok_bb);

                LLVMPositionBuilderAtEnd(ctx->builder, otrap);
                emit_trap_with_reason(ctx, fg->sem_fn->source, fg->sem_fn->qualified_name,
                                      "integer division overflow", expr->data.binary.op_span);

                LLVMPositionBuilderAtEnd(ctx->builder, ok_bb);
                return (op == SYNTAX_OPERATOR_DIVIDE)
                           ? LLVMBuildSDiv(ctx->builder, lv, rv, "sdiv")
                           : LLVMBuildSRem(ctx->builder, lv, rv, "srem");
            }
            return (op == SYNTAX_OPERATOR_DIVIDE)
                       ? LLVMBuildUDiv(ctx->builder, lv, rv, "udiv")
                       : LLVMBuildURem(ctx->builder, lv, rv, "urem");
        }
        case SYNTAX_OPERATOR_BITWISE_AND:
            return LLVMBuildAnd(ctx->builder, lv, rv, "band");
        case SYNTAX_OPERATOR_BITWISE_OR:
            return LLVMBuildOr(ctx->builder, lv, rv, "bor");
        case SYNTAX_OPERATOR_BITWISE_XOR:
            return LLVMBuildXor(ctx->builder, lv, rv, "bxor");
        case SYNTAX_OPERATOR_SHIFT_LEFT:
        case SYNTAX_OPERATOR_SHIFT_RIGHT: {
            unsigned bits = ir_type_int_bits(ctx, lt->kind);
            LLVMValueRef mask = LLVMConstInt(ctx->usize_ty, (uint64_t)(bits - 1u), 0);
            LLVMValueRef masked = LLVMBuildAnd(ctx->builder, rv, mask, "sh.mask");
            LLVMTypeRef lty = LLVMTypeOf(lv);
            unsigned usize_bits = (unsigned)ctx->program->target.pointer_size * 8u;
            LLVMValueRef amt = masked;
            if (bits < usize_bits) {
                amt = LLVMBuildTrunc(ctx->builder, masked, lty, "sh.trunc");
            } else if (bits > usize_bits) {
                amt = LLVMBuildZExt(ctx->builder, masked, lty, "sh.zext");
            }
            if (op == SYNTAX_OPERATOR_SHIFT_LEFT) {
                return LLVMBuildShl(ctx->builder, lv, amt, "shl");
            }
            return is_sig ? LLVMBuildAShr(ctx->builder, lv, amt, "ashr")
                          : LLVMBuildLShr(ctx->builder, lv, amt, "lshr");
        }
        case SYNTAX_OPERATOR_EQUAL:
        case SYNTAX_OPERATOR_NOT_EQUAL:
        case SYNTAX_OPERATOR_LESS:
        case SYNTAX_OPERATOR_GREATER:
        case SYNTAX_OPERATOR_LESS_EQUAL:
        case SYNTAX_OPERATOR_GREATER_EQUAL: {
            LLVMValueRef cmp = NULL;
            if (is_flt) {
                LLVMRealPredicate pred = LLVMRealOEQ;
                if (op == SYNTAX_OPERATOR_NOT_EQUAL) pred = LLVMRealUNE;
                else if (op == SYNTAX_OPERATOR_LESS) pred = LLVMRealOLT;
                else if (op == SYNTAX_OPERATOR_LESS_EQUAL) pred = LLVMRealOLE;
                else if (op == SYNTAX_OPERATOR_GREATER) pred = LLVMRealOGT;
                else if (op == SYNTAX_OPERATOR_GREATER_EQUAL) pred = LLVMRealOGE;
                cmp = LLVMBuildFCmp(ctx->builder, pred, lv, rv, "fcmp");
            } else {
                LLVMIntPredicate pred = LLVMIntEQ;
                if (op == SYNTAX_OPERATOR_NOT_EQUAL) pred = LLVMIntNE;
                else if (op == SYNTAX_OPERATOR_LESS) pred = is_sig ? LLVMIntSLT : LLVMIntULT;
                else if (op == SYNTAX_OPERATOR_LESS_EQUAL) pred = is_sig ? LLVMIntSLE : LLVMIntULE;
                else if (op == SYNTAX_OPERATOR_GREATER) pred = is_sig ? LLVMIntSGT : LLVMIntUGT;
                else if (op == SYNTAX_OPERATOR_GREATER_EQUAL) pred = is_sig ? LLVMIntSGE : LLVMIntUGE;
                cmp = LLVMBuildICmp(ctx->builder, pred, lv, rv, "icmp");
            }
            return LLVMBuildZExt(ctx->builder, cmp, ctx->i8_ty, "cmp.b");
        }
        default:
            break;
        }
        ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, fg->sem_fn->source, expr->span, "unknown binary op");
        return NULL;
    }

    case SEMANTIC_EXPR_FIELD_ACCESS: {
        LLVMValueRef base = lower_expr(fg, expr->data.field_access.base);
        if (base == NULL || ctx->has_error) return NULL;
        uint32_t fidx = expr->data.field_access.field_index;

        if (expr->data.field_access.is_ref_projection) {
            emit_debug_null_check(fg, base, "null pointer field projection", expr->data.field_access.op_span);
            SemanticTypeId ref_tid = expr->data.field_access.base->type_id;
            SemanticTypeId rec_tid = ctx->program->types.data[ref_tid].data.ref_info.pointee_type_id;
            const SemanticType *rt = &ctx->program->types.data[rec_tid];
            if (rt->kind == SEMANTIC_TYPE_UNION) {
                return base; /* All union fields sit at offset 0 */
            }
            uint64_t foff = rt->data.record.fields.data[fidx].offset;
            if (foff == 0u) return base;
            LLVMValueRef off_val = LLVMConstInt(ctx->usize_ty, foff, 0);
            /* Non-inbounds GEP strictly implements modulo-2^W address projection */
            return LLVMBuildGEP2(ctx->builder, ctx->i8_ty, base, &off_val, 1, "field.proj");
        }

        SemanticTypeId rec_tid = expr->data.field_access.base->type_id;
        const SemanticType *rt = &ctx->program->types.data[rec_tid];
        if (ir_is_mem_agg(ctx, rec_tid)) {
            const SemanticType *ft = &ctx->program->types.data[expr->type_id];
            LLVMValueRef fptr = base;
            if (rt->kind == SEMANTIC_TYPE_STRUCT) {
                uint64_t foff = rt->data.record.fields.data[fidx].offset;
                if (foff > 0u) {
                    LLVMValueRef off_val = LLVMConstInt(ctx->usize_ty, foff, 0);
                    fptr = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, base, &off_val, 1, "field.ptr");
                }
            }
            if (ir_is_mem_agg(ctx, expr->type_id)) {
                unsigned fal = ir_align_u(ft->align);
                LLVMValueRef slot = ir_abi_create_entry_alloca(
                    ctx, fg->llvm_fn, ir_get_llvm_type(ctx, expr->type_id), fal, "field.agg"
                );
                emit_memcpy_typed(ctx, slot, fal, fptr, fal, ft->size);
                return slot;
            }
            LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, ir_get_llvm_type(ctx, expr->type_id), fptr, "field.val");
            LLVMSetAlignment(ld, ir_align_u(ft->align));
            return ld;
        }
        if (rt->kind == SEMANTIC_TYPE_STRUCT) {
            uint32_t lidx = ctx->struct_maps[rec_tid].llvm_indices[fidx];
            return LLVMBuildExtractValue(ctx->builder, base, lidx, "field.val");
        }
        /* Union value field extraction via aligned stack slot */
        const SemanticType *ft = &ctx->program->types.data[expr->type_id];
        unsigned al = ir_align_u(rt->align > ft->align ? rt->align : ft->align);
        LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, ir_get_llvm_type(ctx, rec_tid), al, "union.tmp");
        LLVMValueRef st = LLVMBuildStore(ctx->builder, base, slot);
        LLVMSetAlignment(st, ir_align_u(rt->align));
        LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, ir_get_llvm_type(ctx, expr->type_id), slot, "union.field");
        LLVMSetAlignment(ld, ir_align_u(ft->align));
        return ld;
    }

    case SEMANTIC_EXPR_INDEX: {
        LLVMValueRef base = lower_expr(fg, expr->data.index_expr.base);
        LLVMValueRef idx = lower_expr(fg, expr->data.index_expr.index);
        if (base == NULL || idx == NULL || ctx->has_error) return NULL;

        bool is_ref = expr->data.index_expr.is_ref_projection;
        SemanticTypeId arr_tid = expr->data.index_expr.base->type_id;
        if (is_ref) {
            /* Spec: evaluate e then i; in DEBUG check base != null BEFORE bounds check */
            emit_debug_null_check(fg, base, "null pointer index projection", expr->data.index_expr.op_span);
            arr_tid = ctx->program->types.data[arr_tid].data.ref_info.pointee_type_id;
        }
        const SemanticType *at = &ctx->program->types.data[arr_tid];
        uint64_t len = at->data.array_info.length;
        SemanticTypeId etid = at->data.array_info.element_type_id;
        const SemanticType *et = &ctx->program->types.data[etid];
        LLVMTypeRef ety = ir_get_llvm_type(ctx, etid);

        /* Always-on bounds check (DEBUG & RELEASE) */
        LLVMValueRef oob = LLVMBuildICmp(
            ctx->builder, LLVMIntUGE, idx, LLVMConstInt(ctx->usize_ty, len, 0), "idx.oob"
        );
        LLVMBasicBlockRef trap_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "idx.trap");
        LLVMBasicBlockRef ok_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "idx.ok");
        LLVMBuildCondBr(ctx->builder, oob, trap_bb, ok_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, trap_bb);
        emit_trap_with_reason(ctx, fg->sem_fn->source, fg->sem_fn->qualified_name,
                              "index out of bounds", expr->data.index_expr.op_span);

        LLVMPositionBuilderAtEnd(ctx->builder, ok_bb);
        if (is_ref) {
            return LLVMBuildGEP2(ctx->builder, ety, base, &idx, 1, "idx.proj");
        }
        LLVMValueRef arr_ptr = base;
        if (!ir_is_mem_agg(ctx, arr_tid)) {
            arr_ptr = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, ir_get_llvm_type(ctx, arr_tid), ir_align_u(at->align), "arr.tmp");
            LLVMValueRef st = LLVMBuildStore(ctx->builder, base, arr_ptr);
            LLVMSetAlignment(st, ir_align_u(at->align));
        }
        LLVMValueRef ep = LLVMBuildGEP2(ctx->builder, ety, arr_ptr, &idx, 1, "arr.elem.ptr");
        if (ir_is_mem_agg(ctx, etid)) {
            unsigned eal = ir_align_u(et->align);
            LLVMValueRef eslot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, ety, eal, "arr.elem.agg");
            emit_memcpy_typed(ctx, eslot, eal, ep, eal, et->size);
            return eslot;
        }
        LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, ety, ep, "arr.elem");
        LLVMSetAlignment(ld, ir_align_u(et->align));
        return ld;
    }

    case SEMANTIC_EXPR_CALL:
        return lower_call_expr(fg, expr);

    case SEMANTIC_EXPR_VARIANT_IS:
    case SEMANTIC_EXPR_VARIANT_AS: {
        LLVMValueRef base = lower_expr(fg, expr->data.variant_op.base);
        if (base == NULL || ctx->has_error) return NULL;
        SemanticTypeId vtid = expr->data.variant_op.base->type_id;
        const SemanticType *vt = &ctx->program->types.data[vtid];
        uint32_t cidx = expr->data.variant_op.case_index;
        const SemanticVariantCaseLayout *vc = &vt->data.variant_info.cases.data[cidx];
        const SemanticType *tag_t = &ctx->program->types.data[vt->data.variant_info.tag_type_id];
        LLVMTypeRef tag_ty = ir_get_llvm_type(ctx, vt->data.variant_info.tag_type_id);
        bool v_is_mem = ir_is_mem_agg(ctx, vtid);

        LLVMValueRef tag = NULL;
        if (v_is_mem) {
            tag = LLVMBuildLoad2(ctx->builder, tag_ty, base, "var.tag");
            LLVMSetAlignment(tag, ir_align_u(tag_t->align));
        } else {
            tag = LLVMBuildExtractValue(ctx->builder, base, 0, "var.tag");
        }
        LLVMValueRef expected = LLVMConstInt(tag_ty, vc->tag_value, 0);

        if (expr->kind == SEMANTIC_EXPR_VARIANT_IS) {
            LLVMValueRef eq = LLVMBuildICmp(ctx->builder, LLVMIntEQ, tag, expected, "var.is");
            return LLVMBuildZExt(ctx->builder, eq, ctx->i8_ty, "var.is.b");
        }

        /* variant as: always-on tag check */
        LLVMValueRef ne = LLVMBuildICmp(ctx->builder, LLVMIntNE, tag, expected, "var.ne");
        LLVMBasicBlockRef trap_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "var.trap");
        LLVMBasicBlockRef ok_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "var.ok");
        LLVMBuildCondBr(ctx->builder, ne, trap_bb, ok_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, trap_bb);
        emit_trap_with_reason(ctx, fg->sem_fn->source, fg->sem_fn->qualified_name,
                              "variant tag mismatch", expr->data.variant_op.op_span);

        LLVMPositionBuilderAtEnd(ctx->builder, ok_bb);
        LLVMValueRef vptr = base;
        if (!v_is_mem) {
            vptr = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, ir_get_llvm_type(ctx, vtid), ir_align_u(vt->align), "var.tmp");
            LLVMValueRef st = LLVMBuildStore(ctx->builder, base, vptr);
            LLVMSetAlignment(st, ir_align_u(vt->align));
        }
        LLVMValueRef poff = LLVMConstInt(ctx->usize_ty, vt->data.variant_info.payload_offset, 0);
        LLVMValueRef pptr = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, vptr, &poff, 1, "var.payload.ptr");
        const SemanticType *pt = &ctx->program->types.data[vc->payload_type_id];
        if (ir_is_mem_agg(ctx, vc->payload_type_id)) {
            unsigned pal = ir_align_u(pt->align);
            LLVMValueRef pslot = ir_abi_create_entry_alloca(
                ctx, fg->llvm_fn, ir_get_llvm_type(ctx, vc->payload_type_id), pal, "var.payload.agg"
            );
            emit_memcpy_typed(ctx, pslot, pal, pptr, pal, pt->size);
            return pslot;
        }
        LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, ir_get_llvm_type(ctx, vc->payload_type_id), pptr, "var.payload");
        LLVMSetAlignment(ld, ir_align_u(pt->align));
        return ld;
    }

    case SEMANTIC_EXPR_COMPOSITE: {
        const SemanticType *t = &ctx->program->types.data[expr->type_id];
        LLVMTypeRef lty = ir_get_llvm_type(ctx, expr->type_id);
        if (ir_is_mem_agg(ctx, expr->type_id)) {
            unsigned al = ir_align_u(t->align);
            LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, lty, al, "comp.agg");
            lower_expr_into(fg, expr, slot, al);
            return slot;
        }
        size_t icnt = expr->data.composite.items.count;

        /* Strictly evaluate all items in source order first! */
        LLVMValueRef *vals = NULL;
        if (icnt > 0) {
            vals = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, icnt, sizeof(LLVMValueRef));
            for (size_t i = 0; i < icnt; ++i) {
                vals[i] = lower_expr(fg, expr->data.composite.items.data[i].value);
                if (vals[i] == NULL || ctx->has_error) return NULL;
            }
        }

        if (t->kind == SEMANTIC_TYPE_STRUCT) {
            LLVMValueRef agg = LLVMGetUndef(lty);
            for (size_t i = 0; i < icnt; ++i) {
                uint32_t fidx = expr->data.composite.items.data[i].target_index;
                uint32_t lidx = ctx->struct_maps[expr->type_id].llvm_indices[fidx];
                agg = LLVMBuildInsertValue(ctx->builder, agg, vals[i], lidx, "struct.ins");
            }
            return agg;
        }
        if (t->kind == SEMANTIC_TYPE_ARRAY) {
            LLVMValueRef agg = LLVMGetUndef(lty);
            for (size_t i = 0; i < icnt; ++i) {
                uint32_t idx = expr->data.composite.items.data[i].target_index;
                agg = LLVMBuildInsertValue(ctx->builder, agg, vals[i], idx, "arr.ins");
            }
            return agg;
        }
        if (t->kind == SEMANTIC_TYPE_UNION) {
            uint32_t fidx = expr->data.composite.items.data[0].target_index;
            const SemanticType *ft = &ctx->program->types.data[t->data.record.fields.data[fidx].type_id];
            LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, lty, ir_align_u(t->align), "union.lit");
            if (is_direct_zeroed_expr(expr->data.composite.items.data[0].value)) {
                LLVMBuildMemSet(
                    ctx->builder, slot, LLVMConstInt(ctx->i8_ty, 0, 0),
                    LLVMConstInt(ctx->usize_ty, ft->size, 0), ir_align_u(ft->align)
                );
            } else {
                LLVMValueRef st = LLVMBuildStore(ctx->builder, vals[0], slot);
                LLVMSetAlignment(st, ir_align_u(ft->align));
            }
            LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, lty, slot, "union.val");
            LLVMSetAlignment(ld, ir_align_u(t->align));
            return ld;
        }
        if (t->kind == SEMANTIC_TYPE_VARIANT) {
            uint32_t cidx = expr->data.composite.variant_case_index;
            const SemanticVariantCaseLayout *vc = &t->data.variant_info.cases.data[cidx];
            const SemanticType *tag_t = &ctx->program->types.data[t->data.variant_info.tag_type_id];
            LLVMTypeRef tag_ty = ir_get_llvm_type(ctx, t->data.variant_info.tag_type_id);

            LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, lty, ir_align_u(t->align), "var.lit");
            LLVMValueRef st_tag = LLVMBuildStore(ctx->builder, LLVMConstInt(tag_ty, vc->tag_value, 0), slot);
            LLVMSetAlignment(st_tag, ir_align_u(tag_t->align));
            if (icnt == 1) {
                LLVMValueRef poff = LLVMConstInt(ctx->usize_ty, t->data.variant_info.payload_offset, 0);
                LLVMValueRef pptr = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, slot, &poff, 1, "var.pptr");
                const SemanticType *pt = &ctx->program->types.data[vc->payload_type_id];
                LLVMValueRef st_p = LLVMBuildStore(ctx->builder, vals[0], pptr);
                LLVMSetAlignment(st_p, ir_align_u(pt->align));
            }
            LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, lty, slot, "var.val");
            LLVMSetAlignment(ld, ir_align_u(t->align));
            return ld;
        }
        ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, fg->sem_fn->source, expr->span, "unexpected composite type");
        return NULL;
    }

    case SEMANTIC_EXPR_BUILTIN:
        return lower_builtin_expr(fg, expr);
    }

    ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, fg->sem_fn->source, expr->span, "unknown SemanticExprKind");
    return NULL;
}

static void lower_expr_into(IrFnGen *fg, const SemanticExpr *expr, LLVMValueRef dst_ptr, unsigned dst_align) {
    IrContext *ctx = fg->ctx;
    if (expr == NULL || ctx->has_error) return;
    const SemanticType *t = &ctx->program->types.data[expr->type_id];
    unsigned tal = ir_align_u(t->align);
    unsigned dal = dst_align > 0u ? dst_align : tal;

    if (expr->kind == SEMANTIC_EXPR_CONST) {
        if (expr->data.const_val.kind == SEMANTIC_CONST_ZERO) {
            LLVMBuildMemSet(
                ctx->builder, dst_ptr, LLVMConstInt(ctx->i8_ty, 0, 0),
                LLVMConstInt(ctx->usize_ty, t->size, 0), dal
            );
            return;
        }
        LLVMValueRef g = emit_const_agg_global(ctx, &expr->data.const_val, expr->type_id);
        if (g != NULL) {
            emit_memcpy_typed(ctx, dst_ptr, dal, g, tal, t->size);
        }
        return;
    }

    if (expr->kind == SEMANTIC_EXPR_LOCAL_REF) {
        emit_memcpy_typed(ctx, dst_ptr, dal, fg->local_vals[expr->data.local_id], tal, t->size);
        return;
    }

    if (expr->kind == SEMANTIC_EXPR_UNARY && expr->data.unary.op == SYNTAX_OPERATOR_DEREFERENCE) {
        LLVMValueRef opv = lower_expr(fg, expr->data.unary.operand);
        if (opv == NULL || ctx->has_error) return;
        emit_debug_null_check(fg, opv, "null pointer dereference", expr->data.unary.op_span);
        emit_memcpy_typed(ctx, dst_ptr, dal, opv, tal, t->size);
        return;
    }

    if (expr->kind == SEMANTIC_EXPR_COMPOSITE) {
        size_t icnt = expr->data.composite.items.count;
        LLVMValueRef *vals = NULL;
        bool *is_zeroed = NULL;
        if (icnt > 0) {
            vals = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, icnt, sizeof(LLVMValueRef));
            is_zeroed = (bool *)ae_arena_calloc(ctx->scratch_arena, icnt, sizeof(bool));
            for (size_t i = 0; i < icnt; ++i) {
                const SemanticExpr *item_expr = expr->data.composite.items.data[i].value;
                if (is_direct_zeroed_expr(item_expr)) {
                    is_zeroed[i] = true;
                } else {
                    vals[i] = lower_expr(fg, item_expr);
                    if (vals[i] == NULL || ctx->has_error) return;
                }
            }
        }

        if (t->kind == SEMANTIC_TYPE_STRUCT) {
            for (size_t i = 0; i < icnt; ++i) {
                uint32_t fidx = expr->data.composite.items.data[i].target_index;
                const SemanticFieldLayout *fl = &t->data.record.fields.data[fidx];
                const SemanticType *ft = &ctx->program->types.data[fl->type_id];
                LLVMValueRef fptr = dst_ptr;
                if (fl->offset > 0u) {
                    LLVMValueRef off_v = LLVMConstInt(ctx->usize_ty, fl->offset, 0);
                    fptr = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, dst_ptr, &off_v, 1, "comp.fld");
                }
                unsigned fal = ir_align_u(ft->align);
                if (is_zeroed[i]) {
                    LLVMBuildMemSet(
                        ctx->builder, fptr, LLVMConstInt(ctx->i8_ty, 0, 0),
                        LLVMConstInt(ctx->usize_ty, ft->size, 0), fal
                    );
                } else {
                    store_val_into_slot(fg, fl->type_id, vals[i], fptr, fal);
                }
            }
            return;
        }
        if (t->kind == SEMANTIC_TYPE_ARRAY) {
            SemanticTypeId etid = t->data.array_info.element_type_id;
            const SemanticType *et = &ctx->program->types.data[etid];
            LLVMTypeRef ety = ir_get_llvm_type(ctx, etid);
            unsigned eal = ir_align_u(et->align);
            for (size_t i = 0; i < icnt; ++i) {
                uint32_t idx = expr->data.composite.items.data[i].target_index;
                LLVMValueRef idx_v = LLVMConstInt(ctx->usize_ty, idx, 0);
                LLVMValueRef eptr = LLVMBuildGEP2(ctx->builder, ety, dst_ptr, &idx_v, 1, "comp.elem");
                if (is_zeroed[i]) {
                    LLVMBuildMemSet(
                        ctx->builder, eptr, LLVMConstInt(ctx->i8_ty, 0, 0),
                        LLVMConstInt(ctx->usize_ty, et->size, 0), eal
                    );
                } else {
                    store_val_into_slot(fg, etid, vals[i], eptr, eal);
                }
            }
            return;
        }
        if (t->kind == SEMANTIC_TYPE_UNION) {
            uint32_t fidx = expr->data.composite.items.data[0].target_index;
            SemanticTypeId ftid = t->data.record.fields.data[fidx].type_id;
            const SemanticType *ft = &ctx->program->types.data[ftid];
            unsigned fal = ir_align_u(ft->align);
            if (is_zeroed[0]) {
                LLVMBuildMemSet(
                    ctx->builder, dst_ptr, LLVMConstInt(ctx->i8_ty, 0, 0),
                    LLVMConstInt(ctx->usize_ty, ft->size, 0), fal
                );
            } else {
                store_val_into_slot(fg, ftid, vals[0], dst_ptr, fal);
            }
            return;
        }
        if (t->kind == SEMANTIC_TYPE_VARIANT) {
            uint32_t cidx = expr->data.composite.variant_case_index;
            const SemanticVariantCaseLayout *vc = &t->data.variant_info.cases.data[cidx];
            const SemanticType *tag_t = &ctx->program->types.data[t->data.variant_info.tag_type_id];
            LLVMTypeRef tag_ty = ir_get_llvm_type(ctx, t->data.variant_info.tag_type_id);
            LLVMValueRef st_tag = LLVMBuildStore(ctx->builder, LLVMConstInt(tag_ty, vc->tag_value, 0), dst_ptr);
            LLVMSetAlignment(st_tag, ir_align_u(tag_t->align));
            if (icnt == 1) {
                LLVMValueRef poff = LLVMConstInt(ctx->usize_ty, t->data.variant_info.payload_offset, 0);
                LLVMValueRef pptr = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, dst_ptr, &poff, 1, "var.pptr");
                const SemanticType *pt = &ctx->program->types.data[vc->payload_type_id];
                unsigned pal = ir_align_u(pt->align);
                if (is_zeroed[0]) {
                    LLVMBuildMemSet(
                        ctx->builder, pptr, LLVMConstInt(ctx->i8_ty, 0, 0),
                        LLVMConstInt(ctx->usize_ty, pt->size, 0), pal
                    );
                } else {
                    store_val_into_slot(fg, vc->payload_type_id, vals[0], pptr, pal);
                }
            }
            return;
        }
        ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, fg->sem_fn->source, expr->span, "unexpected composite type");
        return;
    }

    LLVMValueRef src_ptr = lower_expr(fg, expr);
    if (src_ptr != NULL && !ctx->has_error) {
        emit_memcpy_typed(ctx, dst_ptr, dal, src_ptr, tal, t->size);
    }
}

static void lower_block(IrFnGen *fg, const SemanticStmt *block_stmt, bool is_loop, LLVMBasicBlockRef brk_bb, LLVMBasicBlockRef cond_bb) {
    IrContext *ctx = fg->ctx;
    push_scope(fg, is_loop, brk_bb, cond_bb);
    size_t my_defer_start = fg->scope_stack[fg->scope_count - 1].defer_start;

    for (size_t i = 0; i < block_stmt->data.block.statements.count; ++i) {
        if (block_is_terminated(ctx) || ctx->has_error) break;
        lower_stmt(fg, block_stmt->data.block.statements.data[i]);
    }

    if (!block_is_terminated(ctx) && !ctx->has_error) {
        emit_defers_down_to(fg, my_defer_start);
    }
    fg->defer_count = my_defer_start;
    fg->scope_count -= 1;
}

static void lower_stmt(IrFnGen *fg, const SemanticStmt *stmt) {
    IrContext *ctx = fg->ctx;
    if (stmt == NULL || block_is_terminated(ctx) || ctx->has_error) return;

    switch (stmt->kind) {
    case SEMANTIC_STMT_BLOCK:
        lower_block(fg, stmt, false, NULL, NULL);
        return;

    case SEMANTIC_STMT_LOCAL_INIT: {
        SemanticLocalId lid = stmt->data.local_init.local_id;
        const SemanticLocal *loc = &fg->sem_fn->locals.data[lid];
        const SemanticExpr *init = stmt->data.local_init.initializer;
        if (loc->is_stack_storage) {
            if (init == NULL) {
                /* @var_uninit(T): alloca already exists in entry block, no initial store */
                return;
            }
            const SemanticType *st = &ctx->program->types.data[loc->storage_type_id];
            if (is_direct_zeroed_expr(init)) {
                LLVMBuildMemSet(
                    ctx->builder, fg->local_vals[lid],
                    LLVMConstInt(ctx->i8_ty, 0, 0),
                    LLVMConstInt(ctx->usize_ty, st->size, 0),
                    ir_align_u(st->align)
                );
            } else if (ir_is_mem_agg(ctx, loc->storage_type_id)) {
                lower_expr_into(fg, init, fg->local_vals[lid], ir_align_u(st->align));
            } else {
                LLVMValueRef val = lower_expr(fg, init);
                if (val == NULL || ctx->has_error) return;
                LLVMValueRef sto = LLVMBuildStore(ctx->builder, val, fg->local_vals[lid]);
                LLVMSetAlignment(sto, ir_align_u(st->align));
            }
        } else if (ir_is_mem_agg(ctx, loc->type_id)) {
            const SemanticType *lt = &ctx->program->types.data[loc->type_id];
            lower_expr_into(fg, init, fg->local_vals[lid], ir_align_u(lt->align));
        } else {
            LLVMValueRef val = lower_expr(fg, init);
            if (val == NULL || ctx->has_error) return;
            fg->local_vals[lid] = val;
        }
        return;
    }

    case SEMANTIC_STMT_SET: {
        /* Evaluate lhs first, then rhs, then DEBUG null check on lhs, then store/memcpy/memset 0 */
        LLVMValueRef dst = lower_expr(fg, stmt->data.set_stmt.lhs);
        if (dst == NULL || ctx->has_error) return;
        const SemanticType *ref_t = &ctx->program->types.data[stmt->data.set_stmt.lhs->type_id];
        SemanticTypeId ptid = ref_t->data.ref_info.pointee_type_id;
        const SemanticType *pt = &ctx->program->types.data[ptid];
        if (is_direct_zeroed_expr(stmt->data.set_stmt.rhs)) {
            emit_debug_null_check(fg, dst, "null pointer write", stmt->data.set_stmt.op_span);
            LLVMBuildMemSet(
                ctx->builder, dst,
                LLVMConstInt(ctx->i8_ty, 0, 0),
                LLVMConstInt(ctx->usize_ty, pt->size, 0),
                ir_align_u(pt->align)
            );
            return;
        }
        LLVMValueRef val = lower_expr(fg, stmt->data.set_stmt.rhs);
        if (val == NULL || ctx->has_error) return;
        emit_debug_null_check(fg, dst, "null pointer write", stmt->data.set_stmt.op_span);
        store_val_into_slot(fg, ptid, val, dst, ir_align_u(pt->align));
        return;
    }

    case SEMANTIC_STMT_IF: {
        LLVMValueRef cond_b = lower_expr(fg, stmt->data.if_stmt.condition);
        if (cond_b == NULL || ctx->has_error) return;
        LLVMValueRef cond = LLVMBuildICmp(ctx->builder, LLVMIntNE, cond_b, LLVMConstInt(ctx->i8_ty, 0, 0), "if.c");

        LLVMBasicBlockRef then_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "if.then");
        LLVMBasicBlockRef else_bb = stmt->data.if_stmt.else_branch != NULL
                                        ? LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "if.else")
                                        : NULL;
        LLVMBasicBlockRef end_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "if.end");

        LLVMBuildCondBr(ctx->builder, cond, then_bb, else_bb != NULL ? else_bb : end_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, then_bb);
        lower_stmt(fg, stmt->data.if_stmt.then_block);
        bool then_falls = !block_is_terminated(ctx);
        if (then_falls) LLVMBuildBr(ctx->builder, end_bb);

        bool else_falls = (else_bb == NULL);
        if (else_bb != NULL) {
            LLVMPositionBuilderAtEnd(ctx->builder, else_bb);
            lower_stmt(fg, stmt->data.if_stmt.else_branch);
            else_falls = !block_is_terminated(ctx);
            if (else_falls) LLVMBuildBr(ctx->builder, end_bb);
        }

        if (then_falls || else_falls) {
            LLVMPositionBuilderAtEnd(ctx->builder, end_bb);
        } else {
            LLVMDeleteBasicBlock(end_bb);
        }
        return;
    }

    case SEMANTIC_STMT_WHILE: {
        LLVMBasicBlockRef cond_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "while.cond");
        LLVMBasicBlockRef body_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "while.body");
        LLVMBasicBlockRef end_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "while.end");

        LLVMBuildBr(ctx->builder, cond_bb);
        LLVMPositionBuilderAtEnd(ctx->builder, cond_bb);
        LLVMValueRef cond_b = lower_expr(fg, stmt->data.while_stmt.condition);
        if (cond_b == NULL || ctx->has_error) return;
        LLVMValueRef cond = LLVMBuildICmp(ctx->builder, LLVMIntNE, cond_b, LLVMConstInt(ctx->i8_ty, 0, 0), "while.c");
        LLVMBuildCondBr(ctx->builder, cond, body_bb, end_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, body_bb);
        lower_block(fg, stmt->data.while_stmt.body_block, true, end_bb, cond_bb);
        if (!block_is_terminated(ctx)) {
            LLVMBuildBr(ctx->builder, cond_bb);
        }

        LLVMPositionBuilderAtEnd(ctx->builder, end_bb);
        return;
    }

    case SEMANTIC_STMT_DEFER:
        push_defer(fg, stmt->data.defer_stmt.statement);
        return;

    case SEMANTIC_STMT_BREAK:
    case SEMANTIC_STMT_CONTINUE: {
        for (size_t i = fg->scope_count; i > 0; --i) {
            const IrBlockScope *sc = &fg->scope_stack[i - 1];
            if (sc->is_loop_body) {
                emit_defers_down_to(fg, sc->defer_start);
                if (!block_is_terminated(ctx)) {
                    LLVMBuildBr(
                        ctx->builder,
                        stmt->kind == SEMANTIC_STMT_BREAK ? sc->loop_break_bb : sc->loop_cond_bb
                    );
                }
                return;
            }
        }
        ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, fg->sem_fn->source, stmt->span, "break/continue without loop");
        return;
    }

    case SEMANTIC_STMT_RETURN: {
        LLVMValueRef rval = NULL;
        bool ret_is_zeroed = false;
        if (stmt->data.return_stmt.value != NULL) {
            ret_is_zeroed = is_direct_zeroed_expr(stmt->data.return_stmt.value);
            if (!(fg->sig->has_sret && ret_is_zeroed)) {
                rval = lower_expr(fg, stmt->data.return_stmt.value);
                if (rval == NULL || ctx->has_error) return;
            }
        }
        /* Unwind all active defers across the entire function before returning */
        emit_defers_down_to(fg, 0);
        if (block_is_terminated(ctx)) return;

        if (fg->sig->ret.kind == IR_ABI_ARG_IGNORE) {
            LLVMBuildRetVoid(ctx->builder);
        } else if (fg->sig->has_sret) {
            if (ret_is_zeroed) {
                const SemanticType *rt = &ctx->program->types.data[fg->sig->ret.orig_tid];
                LLVMBuildMemSet(
                    ctx->builder, fg->sret_ptr,
                    LLVMConstInt(ctx->i8_ty, 0, 0),
                    LLVMConstInt(ctx->usize_ty, rt->size, 0),
                    fg->sig->ret.align
                );
            } else {
                store_val_into_slot(fg, fg->sig->ret.orig_tid, rval, fg->sret_ptr, fg->sig->ret.align);
            }
            LLVMBuildRetVoid(ctx->builder);
        } else if (ret_is_zeroed && fg->sig->ret.kind == IR_ABI_ARG_DIRECT &&
                   fg->sig->ret.coerced_ty != fg->sig->ret.orig_ty) {
            LLVMBuildRet(ctx->builder, LLVMConstNull(fg->sig->ret.coerced_ty));
        } else if (ir_is_mem_agg(ctx, fg->sig->ret.orig_tid)) {
            /* Direct large aggregate return (e.g. AArch64 24B/32B HFA) */
            LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, fg->sig->ret.coerced_ty, rval, "ret.hfa");
            LLVMSetAlignment(ld, fg->sig->ret.align);
            LLVMBuildRet(ctx->builder, ld);
        } else {
            LLVMValueRef packed = ir_abi_pack_value(ctx, fg->llvm_fn, &fg->sig->ret, rval);
            LLVMBuildRet(ctx->builder, packed);
        }
        return;
    }

    case SEMANTIC_STMT_EXPR:
        (void)lower_expr(fg, stmt->data.expr_stmt.expression);
        return;
    }
}

/* ========================================================================= */
/* Structured @intrinsic lowering (zero string parsing)                      */
/* ========================================================================= */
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

static bool lower_intrinsic_function(IrContext *ctx, const SemanticFunction *fn, LLVMValueRef llvm_fn) {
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
        ensure_trap_decl(ctx);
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

    case SEMANTIC_INTRINSIC_BYTE_SWAP: {
        LLVMTypeRef tty = ir_get_llvm_type(ctx, info->target_type_id);
        unsigned iid = LLVMLookupIntrinsicID("llvm.bswap", 10);
        LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &tty, 1);
        LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &tty, 1);
        LLVMValueRef p0 = LLVMGetParam(llvm_fn, 0);
        LLVMValueRef res = LLVMBuildCall2(ctx->builder, ifn_ty, ifn, &p0, 1, "bswap");
        LLVMBuildRet(ctx->builder, res);
        return true;
    }

    case SEMANTIC_INTRINSIC_UNALIGNED_LOAD: {
        if (ir_is_mem_agg(ctx, info->target_type_id)) {
            const SemanticType *t = &ctx->program->types.data[info->target_type_id];
            emit_memcpy_typed(ctx, LLVMGetParam(llvm_fn, 0), ir_align_u(t->align), LLVMGetParam(llvm_fn, 1), 1u, t->size);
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
            emit_memcpy_typed(ctx, LLVMGetParam(llvm_fn, 0), 1u, LLVMGetParam(llvm_fn, 1), ir_align_u(t->align), t->size);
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
    case SEMANTIC_INTRINSIC_SET_BYTES: {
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

        LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, llvm_fn, res_ty, ir_align_u(res_t->align), "cas.res");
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
    }

    ir_emit_error(ctx, IR_ERROR_UNKNOWN_INTRINSIC, fn->source, fn->span, "unhandled SemanticIntrinsicKind");
    return false;
}

/* ========================================================================= */
/* Function declarations, definitions & @entry wrapper                       */
/* ========================================================================= */
bool ir_declare_functions(IrContext *ctx) {
    size_t fcnt = ctx->program->functions.count;
    if (fcnt == 0) return true;
    ctx->functions = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, fcnt, sizeof(LLVMValueRef));

    for (size_t i = 0; i < fcnt; ++i) {
        const SemanticFunction *fn = &ctx->program->functions.data[i];
        const IrAbiFnSig *sig = ir_abi_get_fn_sig(ctx, fn->signature_type_id);
        if (sig == NULL) return false;

        char *lname = ir_sv_to_cstr(ctx->scratch_arena, fn->link_name);
        LLVMValueRef lfn = LLVMAddFunction(ctx->module, lname, sig->llvm_fn_type);
        ir_abi_apply_fn_attrs(ctx, lfn, sig, fn->return_kind == SEMANTIC_RETURN_NEVER);

        bool is_def = (fn->linkage == SEMANTIC_LINKAGE_INTRINSIC) ||
                      (fn->body != NULL && ir_project_is_local(ctx, fn->project_id));
        apply_func_linkage_and_vis(ctx, lfn, fn->linkage, fn->is_entry_project, is_def);
        ctx->functions[i] = lfn;
    }
    return true;
}

bool ir_lower_functions(IrContext *ctx) {
    size_t fcnt = ctx->program->functions.count;
    for (size_t i = 0; i < fcnt; ++i) {
        const SemanticFunction *fn = &ctx->program->functions.data[i];
        LLVMValueRef lfn = ctx->functions[i];

        if (fn->linkage == SEMANTIC_LINKAGE_INTRINSIC) {
            if (!lower_intrinsic_function(ctx, fn, lfn)) return false;
            continue;
        }
        if (fn->body == NULL || !ir_project_is_local(ctx, fn->project_id)) {
            continue;
        }

        const IrAbiFnSig *sig = ir_abi_get_fn_sig(ctx, fn->signature_type_id);
        IrFnGen fg;
        memset(&fg, 0, sizeof(fg));
        fg.ctx = ctx;
        fg.sem_fn = fn;
        fg.sig = sig;
        fg.llvm_fn = lfn;
        fg.local_count = fn->locals.count;
        if (fg.local_count > 0) {
            fg.local_vals = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, fg.local_count, sizeof(LLVMValueRef));
        }

        LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, lfn, "entry");
        LLVMPositionBuilderAtEnd(ctx->builder, entry);

        /* Pre-allocate entry allocas for @var / @var_uninit stack storage locals
         * and for non-parameter value locals whose type is a large aggregate (> 16B) */
        for (size_t l = 0; l < fg.local_count; ++l) {
            const SemanticLocal *loc = &fn->locals.data[l];
            if (loc->is_stack_storage) {
                const SemanticType *st = &ctx->program->types.data[loc->storage_type_id];
                char *vname = ir_sv_to_cstr(ctx->scratch_arena, loc->name);
                fg.local_vals[l] = ir_abi_create_entry_alloca(
                    ctx, lfn, ir_get_llvm_type(ctx, loc->storage_type_id), ir_align_u(st->align), vname
                );
            } else if (l >= fn->parameter_count && ir_is_mem_agg(ctx, loc->type_id)) {
                const SemanticType *lt = &ctx->program->types.data[loc->type_id];
                char *vname = ir_sv_to_cstr(ctx->scratch_arena, loc->name);
                fg.local_vals[l] = ir_abi_create_entry_alloca(
                    ctx, lfn, ir_get_llvm_type(ctx, loc->type_id), ir_align_u(lt->align), vname
                );
            }
        }

        /* Unpack ABI parameters into local_vals[0..parameter_count-1] */
        unsigned llvm_pidx = 0;
        if (sig->has_sret) {
            fg.sret_ptr = LLVMGetParam(lfn, 0);
            llvm_pidx = 1;
        }
        for (uint32_t p = 0; p < fn->parameter_count; ++p) {
            const IrAbiArgInfo *pinfo = &sig->params[p];
            LLVMValueRef pval = LLVMGetParam(lfn, llvm_pidx++);
            if (ir_is_mem_agg(ctx, pinfo->orig_tid)) {
                if (pinfo->kind == IR_ABI_ARG_BYVAL || pinfo->kind == IR_ABI_ARG_INDIRECT) {
                    fg.local_vals[p] = pval;
                } else {
                    /* Direct large aggregate param (e.g. AArch64 24B/32B HFA) */
                    LLVMValueRef hslot = ir_abi_create_entry_alloca(
                        ctx, lfn, pinfo->orig_ty, pinfo->align, "param.hfa"
                    );
                    LLVMValueRef st = LLVMBuildStore(ctx->builder, pval, hslot);
                    LLVMSetAlignment(st, pinfo->align);
                    fg.local_vals[p] = hslot;
                }
            } else if (pinfo->kind == IR_ABI_ARG_BYVAL || pinfo->kind == IR_ABI_ARG_INDIRECT) {
                LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, pinfo->orig_ty, pval, "param.ld");
                LLVMSetAlignment(ld, pinfo->align);
                fg.local_vals[p] = ld;
            } else {
                fg.local_vals[p] = ir_abi_unpack_value(ctx, lfn, pinfo, pval);
            }
        }

        /* Lower function body block */
        if (fn->return_kind == SEMANTIC_RETURN_NEVER) {
            /* For `: never`, if body falls through to closing '}', trap immediately WITHOUT running outer defers */
            push_scope(&fg, false, NULL, NULL);
            for (size_t s = 0; s < fn->body->data.block.statements.count; ++s) {
                if (block_is_terminated(ctx) || ctx->has_error) break;
                lower_stmt(&fg, fn->body->data.block.statements.data[s]);
            }
            if (!block_is_terminated(ctx) && !ctx->has_error) {
                emit_trap_with_reason(
                    ctx, fn->source, fn->qualified_name,
                    "never function fell through", fn->body_end_span
                );
            }
            fg.defer_count = 0;
            fg.scope_count = 0;
        } else {
            lower_block(&fg, fn->body, false, NULL, NULL);
            if (!block_is_terminated(ctx) && !ctx->has_error) {
                if (fn->return_kind == SEMANTIC_RETURN_NONE) {
                    LLVMBuildRetVoid(ctx->builder);
                } else {
                    /* Defensive unreachable for value-returning functions that passed return completeness */
                    LLVMBuildUnreachable(ctx->builder);
                }
            }
        }

        if (ctx->has_error) return false;
    }
    return true;
}

bool ir_emit_entry_wrapper(IrContext *ctx) {
    if (!ctx->program->has_entry || !ctx->options->emit_entry_wrapper) {
        return true;
    }
    const SemanticFunction *efn = &ctx->program->functions.data[ctx->program->entry_function_id];
    if (!ir_project_is_local(ctx, efn->project_id)) {
        return true;
    }

    LLVMTypeRef main_params[2] = {ctx->i32_ty, ctx->ptr_ty};
    LLVMTypeRef main_ty = LLVMFunctionType(ctx->i32_ty, main_params, 2, 0);
    LLVMValueRef main_fn = LLVMAddFunction(ctx->module, "main", main_ty);
    LLVMSetLinkage(main_fn, LLVMExternalLinkage);
    LLVMSetFunctionCallConv(main_fn, LLVMCCallConv);

    LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "entry");
    LLVMPositionBuilderAtEnd(ctx->builder, entry);

    const IrAbiFnSig *esig = ir_abi_get_fn_sig(ctx, efn->signature_type_id);
    LLVMValueRef call_inst = LLVMBuildCall2(
        ctx->builder, esig->llvm_fn_type, ctx->functions[efn->id], NULL, 0, ""
    );
    ir_abi_apply_call_attrs(ctx, call_inst, esig, efn->return_kind == SEMANTIC_RETURN_NEVER);

    if (efn->return_kind == SEMANTIC_RETURN_NEVER) {
        emit_trap_with_reason(ctx, efn->source, efn->qualified_name, "never function returned", efn->span);
    } else {
        LLVMBuildRet(ctx->builder, LLVMConstInt(ctx->i32_ty, 0, 0));
    }
    return true;
}

/* ========================================================================= */
/* Target-native @__ae_trap runtime emission (zero external ae_rt library)   */
/* ========================================================================= */
static LLVMValueRef get_or_declare_rt_extern(
    IrContext *ctx,
    const char *name,
    LLVMTypeRef fn_ty,
    unsigned call_conv,
    bool is_dllimport,
    bool is_noreturn
) {
    LLVMValueRef existing = LLVMGetNamedFunction(ctx->module, name);
    if (existing != NULL) {
        return existing;
    }
    LLVMValueRef fn = LLVMAddFunction(ctx->module, name, fn_ty);
    LLVMSetLinkage(fn, LLVMExternalLinkage);
    LLVMSetFunctionCallConv(fn, call_conv);
    if (is_dllimport) {
        LLVMSetDLLStorageClass(fn, LLVMDLLImportStorageClass);
    }
    if (is_noreturn) {
        unsigned k_nr = LLVMGetEnumAttributeKindForName("noreturn", 8);
        if (k_nr != 0u) {
            LLVMAddAttributeAtIndex(
                fn,
                (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_nr, 0)
            );
        }
    }
    return fn;
}

static void emit_posix_write_all_blocks(
    IrContext *ctx,
    LLVMValueRef trap_fn,
    LLVMValueRef write_fn,
    LLVMTypeRef write_ty,
    LLVMValueRef errno_fn,
    LLVMTypeRef errno_ty,
    LLVMValueRef buf_ptr,
    LLVMValueRef buf_len,
    LLVMBasicBlockRef done_bb,
    const char *prefix
) {
    char n_init[32], n_hdr[32], n_body[32], n_adv[32], n_nonpos[32], n_eintr[32];
    snprintf(n_init, sizeof(n_init), "%s.init", prefix);
    snprintf(n_hdr, sizeof(n_hdr), "%s.hdr", prefix);
    snprintf(n_body, sizeof(n_body), "%s.body", prefix);
    snprintf(n_adv, sizeof(n_adv), "%s.adv", prefix);
    snprintf(n_nonpos, sizeof(n_nonpos), "%s.nonpos", prefix);
    snprintf(n_eintr, sizeof(n_eintr), "%s.eintr", prefix);

    LLVMBasicBlockRef init_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, trap_fn, n_init);
    LLVMBasicBlockRef hdr_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, trap_fn, n_hdr);
    LLVMBasicBlockRef body_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, trap_fn, n_body);
    LLVMBasicBlockRef adv_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, trap_fn, n_adv);
    LLVMBasicBlockRef nonpos_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, trap_fn, n_nonpos);
    LLVMBasicBlockRef eintr_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, trap_fn, n_eintr);

    LLVMBuildBr(ctx->builder, init_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, init_bb);
    LLVMBuildBr(ctx->builder, hdr_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, hdr_bb);
    LLVMValueRef written_phi = LLVMBuildPhi(ctx->builder, ctx->usize_ty, "written");
    LLVMValueRef has_more = LLVMBuildICmp(ctx->builder, LLVMIntULT, written_phi, buf_len, "more");
    LLVMBuildCondBr(ctx->builder, has_more, body_bb, done_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, body_bb);
    LLVMValueRef cur_ptr = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, buf_ptr, &written_phi, 1, "cur");
    LLVMValueRef rem = LLVMBuildSub(ctx->builder, buf_len, written_phi, "rem");
    LLVMValueRef wargs[3] = {LLVMConstInt(ctx->i32_ty, 2, 0), cur_ptr, rem};
    LLVMValueRef n = LLVMBuildCall2(ctx->builder, write_ty, write_fn, wargs, 3, "n");
    LLVMSetInstructionCallConv(n, LLVMCCallConv);
    LLVMValueRef zero_usize = LLVMConstInt(ctx->usize_ty, 0, 0);
    LLVMValueRef is_pos = LLVMBuildICmp(ctx->builder, LLVMIntSGT, n, zero_usize, "is_pos");
    LLVMBuildCondBr(ctx->builder, is_pos, adv_bb, nonpos_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, adv_bb);
    LLVMValueRef written_next = LLVMBuildAdd(ctx->builder, written_phi, n, "written.next");
    LLVMBuildBr(ctx->builder, hdr_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, nonpos_bb);
    LLVMValueRef is_neg = LLVMBuildICmp(ctx->builder, LLVMIntSLT, n, zero_usize, "is_neg");
    LLVMBuildCondBr(ctx->builder, is_neg, eintr_bb, done_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, eintr_bb);
    LLVMValueRef ep = LLVMBuildCall2(ctx->builder, errno_ty, errno_fn, NULL, 0, "ep");
    LLVMSetInstructionCallConv(ep, LLVMCCallConv);
    LLVMValueRef err_val = LLVMBuildLoad2(ctx->builder, ctx->i32_ty, ep, "err");
    LLVMSetAlignment(err_val, 4);
    /* EINTR == 4 on Linux (glibc/musl) and macOS (Darwin) */
    LLVMValueRef is_eintr = LLVMBuildICmp(ctx->builder, LLVMIntEQ, err_val, LLVMConstInt(ctx->i32_ty, 4, 0), "is_eintr");
    LLVMBuildCondBr(ctx->builder, is_eintr, hdr_bb, done_bb);

    LLVMValueRef phi_vals[3] = {zero_usize, written_next, written_phi};
    LLVMBasicBlockRef phi_bbs[3] = {init_bb, adv_bb, eintr_bb};
    LLVMAddIncoming(written_phi, phi_vals, phi_bbs, 3);
}

bool ir_emit_trap_runtime(IrContext *ctx) {
    if (!ctx->options->emit_trap_runtime) {
        return true;
    }

    ensure_trap_decl(ctx);
    LLVMValueRef fn = ctx->trap_fn;
    if (LLVMCountBasicBlocks(fn) > 0u) {
        return true;
    }

    SemanticTarget target = ctx->program->target.target;
    bool is_windows = (target.os == SEMANTIC_OS_WINDOWS);

    if (!ir_is_split_module(ctx)) {
        /* Whole-program single module (e.g. STATIC_LIB): keep completely private */
        LLVMSetLinkage(fn, LLVMInternalLinkage);
        LLVMSetVisibility(fn, LLVMDefaultVisibility);
        LLVMSetDLLStorageClass(fn, LLVMDefaultStorageClass);
    } else {
        /* Split-project entry module (EXE / DYLIB): visible across deps archives, never exported */
        LLVMSetLinkage(fn, LLVMExternalLinkage);
        LLVMSetVisibility(fn, is_windows ? LLVMDefaultVisibility : LLVMHiddenVisibility);
        LLVMSetDLLStorageClass(fn, LLVMDefaultStorageClass);
    }

    LLVMValueRef msg_ptr = LLVMGetParam(fn, 0);
    LLVMValueRef msg_len = LLVMGetParam(fn, 1);
    LLVMSetValueName2(msg_ptr, "msg_ptr", 7);
    LLVMSetValueName2(msg_len, "msg_len", 7);

    StringView nl_sv = {(const uint8_t *)"\n", 1u};
    LLVMValueRef nl_ptr = ir_get_or_create_string_global(ctx, nl_sv);

    if (is_windows) {
        unsigned winapi_cc = (target.arch == SEMANTIC_ARCH_X86) ? LLVMX86StdcallCallConv : LLVMCCallConv;

        LLVMTypeRef gsh_params[1] = {ctx->i32_ty};
        LLVMTypeRef gsh_ty = LLVMFunctionType(ctx->ptr_ty, gsh_params, 1, 0);
        LLVMValueRef gsh_fn = get_or_declare_rt_extern(ctx, "GetStdHandle", gsh_ty, winapi_cc, true, false);

        LLVMTypeRef wf_params[5] = {ctx->ptr_ty, ctx->ptr_ty, ctx->i32_ty, ctx->ptr_ty, ctx->ptr_ty};
        LLVMTypeRef wf_ty = LLVMFunctionType(ctx->i32_ty, wf_params, 5, 0);
        LLVMValueRef wf_fn = get_or_declare_rt_extern(ctx, "WriteFile", wf_ty, winapi_cc, true, false);

        LLVMTypeRef gcp_ty = LLVMFunctionType(ctx->ptr_ty, NULL, 0, 0);
        LLVMValueRef gcp_fn = get_or_declare_rt_extern(ctx, "GetCurrentProcess", gcp_ty, winapi_cc, true, false);

        LLVMTypeRef tp_params[2] = {ctx->ptr_ty, ctx->i32_ty};
        LLVMTypeRef tp_ty = LLVMFunctionType(ctx->i32_ty, tp_params, 2, 0);
        LLVMValueRef tp_fn = get_or_declare_rt_extern(ctx, "TerminateProcess", tp_ty, winapi_cc, true, false);

        LLVMBasicBlockRef entry_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "entry");
        LLVMBasicBlockRef check_msg_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "check_msg");
        LLVMBasicBlockRef msg_init_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "msg.init");
        LLVMBasicBlockRef msg_hdr_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "msg.hdr");
        LLVMBasicBlockRef msg_body_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "msg.body");
        LLVMBasicBlockRef write_nl_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "write_nl");
        LLVMBasicBlockRef term_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "terminate");
        LLVMBasicBlockRef halt_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "halt");

        LLVMPositionBuilderAtEnd(ctx->builder, entry_bb);
        LLVMValueRef wrote_slot = LLVMBuildAlloca(ctx->builder, ctx->i32_ty, "wrote");
        LLVMSetAlignment(wrote_slot, 4);

        /* STD_ERROR_HANDLE == (DWORD)-12 == 0xFFFFFFF4 */
        LLVMValueRef std_err_arg[1] = {LLVMConstInt(ctx->i32_ty, (uint64_t)(uint32_t)-12, 0)};
        LLVMValueRef err_h = LLVMBuildCall2(ctx->builder, gsh_ty, gsh_fn, std_err_arg, 1, "err_h");
        LLVMSetInstructionCallConv(err_h, winapi_cc);

        LLVMValueRef h_is_null = LLVMBuildICmp(ctx->builder, LLVMIntEQ, err_h, LLVMConstPointerNull(ctx->ptr_ty), "h.null");
        LLVMValueRef invalid_h = LLVMConstIntToPtr(LLVMConstAllOnes(ctx->usize_ty), ctx->ptr_ty);
        LLVMValueRef h_is_inv = LLVMBuildICmp(ctx->builder, LLVMIntEQ, err_h, invalid_h, "h.inv");
        LLVMValueRef h_bad = LLVMBuildOr(ctx->builder, h_is_null, h_is_inv, "h.bad");
        LLVMBuildCondBr(ctx->builder, h_bad, term_bb, check_msg_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, check_msg_bb);
        LLVMValueRef msg_is_null = LLVMBuildICmp(ctx->builder, LLVMIntEQ, msg_ptr, LLVMConstPointerNull(ctx->ptr_ty), "msg.null");
        LLVMValueRef msg_is_zero = LLVMBuildICmp(ctx->builder, LLVMIntEQ, msg_len, LLVMConstInt(ctx->usize_ty, 0, 0), "msg.zero");
        LLVMValueRef skip_msg = LLVMBuildOr(ctx->builder, msg_is_null, msg_is_zero, "msg.skip");
        LLVMBuildCondBr(ctx->builder, skip_msg, write_nl_bb, msg_init_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, msg_init_bb);
        LLVMBuildBr(ctx->builder, msg_hdr_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, msg_hdr_bb);
        LLVMValueRef written_phi = LLVMBuildPhi(ctx->builder, ctx->usize_ty, "written");
        LLVMValueRef more = LLVMBuildICmp(ctx->builder, LLVMIntULT, written_phi, msg_len, "more");
        LLVMBuildCondBr(ctx->builder, more, msg_body_bb, write_nl_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, msg_body_bb);
        LLVMValueRef rem = LLVMBuildSub(ctx->builder, msg_len, written_phi, "rem");
        LLVMValueRef max_chunk = LLVMConstInt(ctx->usize_ty, 0x7FFFFFFFu, 0);
        LLVMValueRef too_big = LLVMBuildICmp(ctx->builder, LLVMIntUGT, rem, max_chunk, "too_big");
        LLVMValueRef chunk_usize = LLVMBuildSelect(ctx->builder, too_big, max_chunk, rem, "chunk.u");
        LLVMValueRef chunk_i32 = LLVMBuildTruncOrBitCast(ctx->builder, chunk_usize, ctx->i32_ty, "chunk");

        LLVMValueRef st0 = LLVMBuildStore(ctx->builder, LLVMConstInt(ctx->i32_ty, 0, 0), wrote_slot);
        LLVMSetAlignment(st0, 4);
        LLVMValueRef cur_ptr = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, msg_ptr, &written_phi, 1, "cur");
        LLVMValueRef wf_args[5] = {err_h, cur_ptr, chunk_i32, wrote_slot, LLVMConstPointerNull(ctx->ptr_ty)};
        LLVMValueRef wf_ok = LLVMBuildCall2(ctx->builder, wf_ty, wf_fn, wf_args, 5, "wf.ok");
        LLVMSetInstructionCallConv(wf_ok, winapi_cc);

        LLVMValueRef wrote_val = LLVMBuildLoad2(ctx->builder, ctx->i32_ty, wrote_slot, "wrote.v");
        LLVMSetAlignment(wrote_val, 4);
        LLVMValueRef ok_zero = LLVMBuildICmp(ctx->builder, LLVMIntEQ, wf_ok, LLVMConstInt(ctx->i32_ty, 0, 0), "ok.z");
        LLVMValueRef wrote_zero = LLVMBuildICmp(ctx->builder, LLVMIntEQ, wrote_val, LLVMConstInt(ctx->i32_ty, 0, 0), "wrote.z");
        LLVMValueRef stop = LLVMBuildOr(ctx->builder, ok_zero, wrote_zero, "stop");
        LLVMValueRef wrote_usize = LLVMBuildZExtOrBitCast(ctx->builder, wrote_val, ctx->usize_ty, "wrote.u");
        LLVMValueRef written_next = LLVMBuildAdd(ctx->builder, written_phi, wrote_usize, "written.next");
        LLVMBuildCondBr(ctx->builder, stop, write_nl_bb, msg_hdr_bb);

        LLVMValueRef phi_vals[2] = {LLVMConstInt(ctx->usize_ty, 0, 0), written_next};
        LLVMBasicBlockRef phi_bbs[2] = {msg_init_bb, msg_body_bb};
        LLVMAddIncoming(written_phi, phi_vals, phi_bbs, 2);

        LLVMPositionBuilderAtEnd(ctx->builder, write_nl_bb);
        LLVMValueRef st1 = LLVMBuildStore(ctx->builder, LLVMConstInt(ctx->i32_ty, 0, 0), wrote_slot);
        LLVMSetAlignment(st1, 4);
        LLVMValueRef nl_args[5] = {err_h, nl_ptr, LLVMConstInt(ctx->i32_ty, 1, 0), wrote_slot, LLVMConstPointerNull(ctx->ptr_ty)};
        LLVMValueRef nl_call = LLVMBuildCall2(ctx->builder, wf_ty, wf_fn, nl_args, 5, "");
        LLVMSetInstructionCallConv(nl_call, winapi_cc);
        LLVMBuildBr(ctx->builder, term_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, term_bb);
        LLVMValueRef cur_proc = LLVMBuildCall2(ctx->builder, gcp_ty, gcp_fn, NULL, 0, "cur_proc");
        LLVMSetInstructionCallConv(cur_proc, winapi_cc);
        LLVMValueRef tp_args[2] = {cur_proc, LLVMConstInt(ctx->i32_ty, 134u, 0)};
        LLVMValueRef tp_call = LLVMBuildCall2(ctx->builder, tp_ty, tp_fn, tp_args, 2, "");
        LLVMSetInstructionCallConv(tp_call, winapi_cc);
        LLVMBuildBr(ctx->builder, halt_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, halt_bb);
        LLVMBuildBr(ctx->builder, halt_bb);
    } else {
        /* POSIX: Linux (glibc/musl) and macOS (Darwin) */
        LLVMTypeRef write_params[3] = {ctx->i32_ty, ctx->ptr_ty, ctx->usize_ty};
        LLVMTypeRef write_ty = LLVMFunctionType(ctx->usize_ty, write_params, 3, 0);
        LLVMValueRef write_fn = get_or_declare_rt_extern(ctx, "write", write_ty, LLVMCCallConv, false, false);

        LLVMTypeRef exit_params[1] = {ctx->i32_ty};
        LLVMTypeRef exit_ty = LLVMFunctionType(ctx->void_ty, exit_params, 1, 0);
        LLVMValueRef exit_fn = get_or_declare_rt_extern(ctx, "_exit", exit_ty, LLVMCCallConv, false, true);

        const char *errno_sym = (target.os == SEMANTIC_OS_MACOS) ? "__error" : "__errno_location";
        LLVMTypeRef errno_ty = LLVMFunctionType(ctx->ptr_ty, NULL, 0, 0);
        LLVMValueRef errno_fn = get_or_declare_rt_extern(ctx, errno_sym, errno_ty, LLVMCCallConv, false, false);

        LLVMBasicBlockRef entry_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "entry");
        LLVMBasicBlockRef write_msg_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "write_msg");
        LLVMBasicBlockRef write_nl_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "write_nl");
        LLVMBasicBlockRef exit_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "exit");

        LLVMPositionBuilderAtEnd(ctx->builder, entry_bb);
        LLVMValueRef msg_is_null = LLVMBuildICmp(ctx->builder, LLVMIntEQ, msg_ptr, LLVMConstPointerNull(ctx->ptr_ty), "msg.null");
        LLVMValueRef msg_is_zero = LLVMBuildICmp(ctx->builder, LLVMIntEQ, msg_len, LLVMConstInt(ctx->usize_ty, 0, 0), "msg.zero");
        LLVMValueRef skip_msg = LLVMBuildOr(ctx->builder, msg_is_null, msg_is_zero, "msg.skip");
        LLVMBuildCondBr(ctx->builder, skip_msg, write_nl_bb, write_msg_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, write_msg_bb);
        emit_posix_write_all_blocks(ctx, fn, write_fn, write_ty, errno_fn, errno_ty, msg_ptr, msg_len, write_nl_bb, "msg");

        LLVMPositionBuilderAtEnd(ctx->builder, write_nl_bb);
        emit_posix_write_all_blocks(
            ctx, fn, write_fn, write_ty, errno_fn, errno_ty,
            nl_ptr, LLVMConstInt(ctx->usize_ty, 1, 0), exit_bb, "nl"
        );

        LLVMPositionBuilderAtEnd(ctx->builder, exit_bb);
        LLVMValueRef ex_args[1] = {LLVMConstInt(ctx->i32_ty, 134u, 0)};
        LLVMValueRef ex_call = LLVMBuildCall2(ctx->builder, exit_ty, exit_fn, ex_args, 1, "");
        LLVMSetInstructionCallConv(ex_call, LLVMCCallConv);
        LLVMBuildUnreachable(ctx->builder);
    }

    return true;
}
