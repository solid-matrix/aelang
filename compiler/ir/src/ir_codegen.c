#include "ir_internal.h"

#include <stdio.h>
#include <string.h>

typedef struct IrLifetimeSlot {
    LLVMValueRef alloca_ptr;
    uint64_t size;
} IrLifetimeSlot;

typedef struct IrBlockScope {
    size_t defer_start;
    size_t local_lifetime_start;
    bool is_loop_body;
    LLVMBasicBlockRef loop_break_bb;
    LLVMBasicBlockRef loop_cond_bb;
} IrBlockScope;

typedef struct IrDeferEntry {
    const SemanticStmt *stmt;
    LLVMMetadataRef di_scope;
} IrDeferEntry;

typedef struct IrFnGen {
    IrContext *ctx;
    const SemanticFunction *sem_fn;
    const IrAbiFnSig *sig;
    LLVMValueRef llvm_fn;
    LLVMValueRef sret_ptr;
    LLVMValueRef *local_vals;
    size_t local_count;

    LLVMMetadataRef di_subprogram;
    LLVMMetadataRef di_file;
    LLVMMetadataRef cur_di_scope;

    IrDeferEntry *defer_stack;
    size_t defer_count;
    size_t defer_cap;

    IrLifetimeSlot *local_lifetimes;
    size_t local_lifetime_count;
    size_t local_lifetime_cap;

    IrLifetimeSlot *expr_lifetimes;
    size_t expr_lifetime_count;
    size_t expr_lifetime_cap;

    IrBlockScope *scope_stack;
    size_t scope_count;
    size_t scope_cap;
} IrFnGen;

static bool expr_is_guaranteed_non_null(const IrFnGen *fg, const SemanticExpr *expr) {
    if (expr == NULL) return false;
    switch (expr->kind) {
    case SEMANTIC_EXPR_LOCAL_REF: {
        SemanticLocalId lid = expr->data.local_id;
        return lid < fg->sem_fn->locals.count && fg->sem_fn->locals.data[lid].is_stack_storage;
    }
    case SEMANTIC_EXPR_GLOBAL_REF:
    case SEMANTIC_EXPR_FUNC_REF:
        return true;
    case SEMANTIC_EXPR_CONST:
        switch (expr->data.const_val.kind) {
        case SEMANTIC_CONST_GLOBAL_ADDR:
        case SEMANTIC_CONST_FUNC_ADDR:
        case SEMANTIC_CONST_RODATA_PTR:
            return true;
        case SEMANTIC_CONST_NUMERIC_ADDR:
            return expr->data.const_val.data.int_bits != 0u;
        default:
            return false;
        }
    case SEMANTIC_EXPR_FIELD_ACCESS:
        return expr->data.field_access.is_ref_projection &&
               expr_is_guaranteed_non_null(fg, expr->data.field_access.base);
    case SEMANTIC_EXPR_INDEX:
        /* Reference index projection always enforces bounds check (< array.len),
         * so a projection from a live non-null array object cannot wrap to null. */
        return expr->data.index_expr.is_ref_projection &&
               expr_is_guaranteed_non_null(fg, expr->data.index_expr.base);
    case SEMANTIC_EXPR_BUILTIN:
        return expr->data.builtin.op == SEMANTIC_BUILTIN_REF_NARROW &&
               expr_is_guaranteed_non_null(fg, expr->data.builtin.operand);
    default:
        return false;
    }
}

static void emit_debug_null_check(
    IrFnGen *fg,
    const SemanticExpr *ptr_expr,
    LLVMValueRef ptr_val,
    const char *reason,
    Span op_span
) {
    IrContext *ctx = fg->ctx;
    if (ctx->program->mode != SEMANTIC_BUILD_MODE_DEBUG) return;
    if (expr_is_guaranteed_non_null(fg, ptr_expr)) return;

    LLVMValueRef is_null = LLVMBuildICmp(
        ctx->builder, LLVMIntEQ, ptr_val, LLVMConstPointerNull(ctx->ptr_ty), "null.chk"
    );
    LLVMBasicBlockRef trap_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "null.trap");
    LLVMBasicBlockRef ok_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "null.ok");
    LLVMValueRef br_null = LLVMBuildCondBr(ctx->builder, is_null, trap_bb, ok_bb);
    ir_mark_branch_unlikely(ctx, br_null);

    LLVMPositionBuilderAtEnd(ctx->builder, trap_bb);
    ir_debug_set_location(ctx, fg->cur_di_scope, fg->sem_fn->source, op_span);
    ir_emit_trap_with_reason(ctx, fg->sem_fn->source, fg->sem_fn->qualified_name, reason, op_span);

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

static bool is_uninit_expr(const SemanticExpr *expr) {
    return expr != NULL && expr->kind == SEMANTIC_EXPR_UNINIT;
}

static void push_defer(IrFnGen *fg, const SemanticStmt *stmt) {
    if (fg->defer_count == fg->defer_cap) {
        size_t new_cap = fg->defer_cap == 0 ? 8 : fg->defer_cap * 2;
        IrDeferEntry *nd = (IrDeferEntry *)ae_arena_calloc(
            fg->ctx->scratch_arena, new_cap, sizeof(IrDeferEntry)
        );
        if (fg->defer_count > 0) {
            memcpy(nd, fg->defer_stack, fg->defer_count * sizeof(IrDeferEntry));
        }
        fg->defer_stack = nd;
        fg->defer_cap = new_cap;
    }
    fg->defer_stack[fg->defer_count++] = (IrDeferEntry){stmt, fg->cur_di_scope};
}

static void push_local_lifetime(IrFnGen *fg, LLVMValueRef alloca_ptr, uint64_t size) {
    if (alloca_ptr == NULL) return;
    if (fg->local_lifetime_count == fg->local_lifetime_cap) {
        size_t new_cap = fg->local_lifetime_cap == 0 ? 16 : fg->local_lifetime_cap * 2;
        IrLifetimeSlot *nl = (IrLifetimeSlot *)ae_arena_calloc(
            fg->ctx->scratch_arena, new_cap, sizeof(IrLifetimeSlot)
        );
        if (fg->local_lifetime_count > 0) {
            memcpy(nl, fg->local_lifetimes, fg->local_lifetime_count * sizeof(IrLifetimeSlot));
        }
        fg->local_lifetimes = nl;
        fg->local_lifetime_cap = new_cap;
    }
    ir_emit_lifetime_start(fg->ctx, alloca_ptr, size);
    fg->local_lifetimes[fg->local_lifetime_count++] = (IrLifetimeSlot){alloca_ptr, size};
}

static void emit_local_lifetimes_down_to(IrFnGen *fg, size_t target_count) {
    if (block_is_terminated(fg->ctx)) return;
    for (size_t i = fg->local_lifetime_count; i > target_count; --i) {
        IrLifetimeSlot s = fg->local_lifetimes[i - 1];
        ir_emit_lifetime_end(fg->ctx, s.alloca_ptr, s.size);
    }
}

static void push_expr_lifetime(IrFnGen *fg, LLVMValueRef alloca_ptr, uint64_t size) {
    if (alloca_ptr == NULL) return;
    if (fg->expr_lifetime_count == fg->expr_lifetime_cap) {
        size_t new_cap = fg->expr_lifetime_cap == 0 ? 16 : fg->expr_lifetime_cap * 2;
        IrLifetimeSlot *nl = (IrLifetimeSlot *)ae_arena_calloc(
            fg->ctx->scratch_arena, new_cap, sizeof(IrLifetimeSlot)
        );
        if (fg->expr_lifetime_count > 0) {
            memcpy(nl, fg->expr_lifetimes, fg->expr_lifetime_count * sizeof(IrLifetimeSlot));
        }
        fg->expr_lifetimes = nl;
        fg->expr_lifetime_cap = new_cap;
    }
    ir_emit_lifetime_start(fg->ctx, alloca_ptr, size);
    fg->expr_lifetimes[fg->expr_lifetime_count++] = (IrLifetimeSlot){alloca_ptr, size};
}

static void flush_expr_lifetimes_to(IrFnGen *fg, size_t mark) {
    if (!block_is_terminated(fg->ctx)) {
        for (size_t i = fg->expr_lifetime_count; i > mark; --i) {
            IrLifetimeSlot s = fg->expr_lifetimes[i - 1];
            ir_emit_lifetime_end(fg->ctx, s.alloca_ptr, s.size);
        }
    }
    fg->expr_lifetime_count = mark;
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
    IrBlockScope s = {fg->defer_count, fg->local_lifetime_count, is_loop, brk_bb, cond_bb};
    fg->scope_stack[fg->scope_count++] = s;
}

static void lower_stmt(IrFnGen *fg, const SemanticStmt *stmt);
static LLVMValueRef lower_expr(IrFnGen *fg, const SemanticExpr *expr);
static void lower_expr_into(IrFnGen *fg, const SemanticExpr *expr, LLVMValueRef dst_ptr, unsigned dst_align);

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
        ir_emit_memcpy_typed(ctx, dst_ptr, dal, val_or_ptr, tal, t->size);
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
    LLVMMetadataRef saved_scope = fg->cur_di_scope;
    for (size_t i = saved_count; i > target_defer_count; --i) {
        if (block_is_terminated(fg->ctx)) break;
        IrDeferEntry entry = fg->defer_stack[i - 1];
        fg->defer_count = i - 1;
        if (entry.di_scope != NULL) {
            fg->cur_di_scope = entry.di_scope;
        }
        lower_stmt(fg, entry.stmt);
    }
    fg->cur_di_scope = saved_scope;
    fg->defer_count = saved_count;
}

static LLVMValueRef lower_call_expr_into(IrFnGen *fg, const SemanticExpr *expr, LLVMValueRef direct_sret_dst) {
    IrContext *ctx = fg->ctx;
    const SemanticExpr *callee_expr = expr->data.call.callee;

    /* Determine direct call metadata (core::trap and guaranteed-noreturn aelang definitions) */
    bool is_direct_core_trap = false;
    bool is_guaranteed_noreturn = false;
    if (callee_expr->kind == SEMANTIC_EXPR_FUNC_REF) {
        const SemanticFunction *cfn = &ctx->program->functions.data[callee_expr->data.func_id];
        if (cfn->linkage == SEMANTIC_LINKAGE_INTRINSIC &&
            cfn->intrinsic.kind == SEMANTIC_INTRINSIC_TRAP) {
            is_direct_core_trap = true;
        }
        if (cfn->return_kind == SEMANTIC_RETURN_NEVER &&
            (cfn->body != NULL || cfn->linkage == SEMANTIC_LINKAGE_INTRINSIC)) {
            is_guaranteed_noreturn = true;
        }
    }

    if (is_direct_core_trap && expr->data.call.arguments.count == 1u) {
        LLVMValueRef msg_val = lower_expr(fg, expr->data.call.arguments.data[0]);
        if (msg_val == NULL || ctx->has_error) return NULL;
        SemanticTypeId str_tid = ctx->program->core_types.type_string;
        uint32_t data_idx = ctx->struct_maps[str_tid].llvm_indices[0];
        uint32_t len_idx = ctx->struct_maps[str_tid].llvm_indices[1];
        LLVMValueRef msg_data = LLVMBuildExtractValue(ctx->builder, msg_val, data_idx, "trap.data");
        LLVMValueRef msg_len = LLVMBuildExtractValue(ctx->builder, msg_val, len_idx, "trap.len");
        ir_debug_set_location(ctx, fg->cur_di_scope, fg->sem_fn->source, expr->span);
        ir_emit_direct_trap_call(
            ctx, fg->sem_fn->source, fg->sem_fn->qualified_name,
            msg_data, msg_len, expr->span
        );
        return NULL;
    }

    const SemanticType *ft = &ctx->program->types.data[callee_expr->type_id];
    const IrAbiFnSig *csig = ir_abi_get_fn_sig(ctx, callee_expr->type_id);
    if (csig == NULL) return NULL;

    /* 1. Evaluate callee first, then arguments strictly left-to-right */
    LLVMValueRef callee_val = lower_expr(fg, callee_expr);
    if (callee_val == NULL || ctx->has_error) return NULL;

    size_t acnt = expr->data.call.arguments.count;
    LLVMValueRef *raw_args = NULL;
    bool *arg_in_slot = NULL;
    LLVMValueRef *temp_arg_slots = NULL;
    uint64_t *temp_arg_sizes = NULL;
    if (acnt > 0) {
        raw_args = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, acnt, sizeof(LLVMValueRef));
        arg_in_slot = (bool *)ae_arena_calloc(ctx->scratch_arena, acnt, sizeof(bool));
        temp_arg_slots = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, acnt, sizeof(LLVMValueRef));
        temp_arg_sizes = (uint64_t *)ae_arena_calloc(ctx->scratch_arena, acnt, sizeof(uint64_t));
        for (size_t i = 0; i < acnt; ++i) {
            const SemanticExpr *aexpr = expr->data.call.arguments.data[i];
            const IrAbiArgInfo *pinfo = &csig->params[i];
            if ((is_direct_zeroed_expr(aexpr) || is_uninit_expr(aexpr)) &&
                (pinfo->kind == IR_ABI_ARG_BYVAL || pinfo->kind == IR_ABI_ARG_INDIRECT ||
                 (pinfo->kind == IR_ABI_ARG_DIRECT && pinfo->coerced_ty != pinfo->orig_ty))) {
                raw_args[i] = NULL;
                continue;
            }
            if ((pinfo->kind == IR_ABI_ARG_BYVAL || pinfo->kind == IR_ABI_ARG_INDIRECT) &&
                ir_is_mem_agg(ctx, pinfo->orig_tid)) {
                /* Materialize large indirect/byval argument directly into its call slot (zero double-copy). */
                uint64_t asz = ctx->program->types.data[pinfo->orig_tid].size;
                LLVMValueRef slot = ir_abi_create_entry_alloca(
                    ctx, fg->llvm_fn, pinfo->orig_ty, pinfo->align, "call.arg"
                );
                ir_emit_lifetime_start(ctx, slot, asz);
                lower_expr_into(fg, aexpr, slot, pinfo->align);
                if (block_is_terminated(ctx) || ctx->has_error) return NULL;
                raw_args[i] = slot;
                arg_in_slot[i] = true;
                temp_arg_slots[i] = slot;
                temp_arg_sizes[i] = asz;
                continue;
            }
            raw_args[i] = lower_expr(fg, aexpr);
            if (raw_args[i] == NULL || ctx->has_error) return NULL;
        }
    }

    /* 2. DEBUG null check on callee before invoking (skipped for guaranteed non-null targets) */
    emit_debug_null_check(fg, callee_expr, callee_val, "null function call", expr->data.call.op_span);

    /* 3. Prepare ABI-classified LLVM call arguments */
    LLVMValueRef sret_slot = NULL;
    bool sret_is_fresh_temp = false;
    uint64_t sret_sz = 0u;
    size_t llvm_acnt = acnt + (csig->has_sret ? 1u : 0u);
    LLVMValueRef *llvm_args = NULL;
    if (llvm_acnt > 0) {
        llvm_args = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, llvm_acnt, sizeof(LLVMValueRef));
    }
    size_t out_i = 0;
    if (csig->has_sret) {
        sret_sz = ctx->program->types.data[csig->ret.orig_tid].size;
        if (direct_sret_dst != NULL && ir_is_mem_agg(ctx, csig->ret.orig_tid)) {
            sret_slot = direct_sret_dst;
        } else {
            sret_slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, csig->ret.orig_ty, csig->ret.align, "call.sret");
            sret_is_fresh_temp = true;
            if (ir_is_mem_agg(ctx, csig->ret.orig_tid)) {
                push_expr_lifetime(fg, sret_slot, sret_sz);
            } else {
                ir_emit_lifetime_start(ctx, sret_slot, sret_sz);
            }
        }
        llvm_args[out_i++] = sret_slot;
    }
    for (size_t i = 0; i < acnt; ++i) {
        const IrAbiArgInfo *pinfo = &csig->params[i];
        bool arg_zeroed = is_direct_zeroed_expr(expr->data.call.arguments.data[i]);
        bool arg_uninit = is_uninit_expr(expr->data.call.arguments.data[i]);
        if (pinfo->kind == IR_ABI_ARG_BYVAL || pinfo->kind == IR_ABI_ARG_INDIRECT) {
            if (arg_in_slot[i]) {
                llvm_args[out_i++] = raw_args[i];
                continue;
            }
            uint64_t asz = ctx->program->types.data[pinfo->orig_tid].size;
            LLVMValueRef tmp = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, pinfo->orig_ty, pinfo->align, "call.arg");
            ir_emit_lifetime_start(ctx, tmp, asz);
            temp_arg_slots[i] = tmp;
            temp_arg_sizes[i] = asz;
            if (arg_zeroed) {
                LLVMBuildMemSet(
                    ctx->builder, tmp, LLVMConstInt(ctx->i8_ty, 0, 0),
                    LLVMConstInt(ctx->usize_ty, asz, 0), pinfo->align
                );
            } else if (!arg_uninit) {
                store_val_into_slot(fg, pinfo->orig_tid, raw_args[i], tmp, pinfo->align);
            }
            llvm_args[out_i++] = tmp;
        } else if (arg_zeroed && pinfo->kind == IR_ABI_ARG_DIRECT && pinfo->coerced_ty != pinfo->orig_ty) {
            llvm_args[out_i++] = LLVMConstNull(pinfo->coerced_ty);
        } else if (arg_uninit && pinfo->kind == IR_ABI_ARG_DIRECT && pinfo->coerced_ty != pinfo->orig_ty) {
            llvm_args[out_i++] = LLVMGetPoison(pinfo->coerced_ty);
        } else if (ir_is_mem_agg(ctx, pinfo->orig_tid)) {
            /* Direct large aggregate (e.g. AArch64 24B/32B HFA [3/4 x double]) */
            LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, pinfo->coerced_ty, raw_args[i], "hfa.arg");
            LLVMSetAlignment(ld, pinfo->align);
            llvm_args[out_i++] = ld;
        } else {
            llvm_args[out_i++] = ir_abi_pack_value(ctx, fg->llvm_fn, pinfo, raw_args[i]);
        }
    }

    ir_debug_set_location(ctx, fg->cur_di_scope, fg->sem_fn->source, expr->span);
    const char *cname = (csig->ret.kind == IR_ABI_ARG_DIRECT) ? "call.res" : "";
    LLVMValueRef call_inst = LLVMBuildCall2(
        ctx->builder, csig->llvm_fn_type, callee_val, llvm_args, (unsigned)llvm_acnt, cname
    );
    bool is_never = (ft->data.func_info.return_kind == SEMANTIC_RETURN_NEVER);
    ir_abi_apply_call_attrs(ctx, call_inst, csig, is_guaranteed_noreturn);

    if (is_never) {
        if (is_direct_core_trap) {
            LLVMBuildUnreachable(ctx->builder);
        } else {
            ir_emit_trap_with_reason(
                ctx, fg->sem_fn->source, fg->sem_fn->qualified_name,
                "never function returned", expr->data.call.op_span
            );
        }
        return NULL;
    }

    /* End lifetimes of call-local byval/indirect argument slots immediately after call returns. */
    for (size_t i = acnt; i > 0; --i) {
        if (temp_arg_slots[i - 1] != NULL) {
            ir_emit_lifetime_end(ctx, temp_arg_slots[i - 1], temp_arg_sizes[i - 1]);
        }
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
        if (sret_is_fresh_temp) {
            ir_emit_lifetime_end(ctx, sret_slot, sret_sz);
        }
        return ld;
    }
    if (ir_is_mem_agg(ctx, csig->ret.orig_tid)) {
        /* Direct large aggregate return (e.g. AArch64 24B/32B HFA) */
        uint64_t rsz = ctx->program->types.data[csig->ret.orig_tid].size;
        LLVMValueRef hslot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, csig->ret.orig_ty, csig->ret.align, "call.hfa");
        push_expr_lifetime(fg, hslot, rsz);
        LLVMValueRef st = LLVMBuildStore(ctx->builder, call_inst, hslot);
        LLVMSetAlignment(st, csig->ret.align);
        return hslot;
    }
    return ir_abi_unpack_value(ctx, fg->llvm_fn, &csig->ret, call_inst);
}

static LLVMValueRef lower_call_expr(IrFnGen *fg, const SemanticExpr *expr) {
    return lower_call_expr_into(fg, expr, NULL);
}

static LLVMValueRef lower_builtin_expr(IrFnGen *fg, const SemanticExpr *expr) {
    IrContext *ctx = fg->ctx;
    SemanticBuiltinOp op = expr->data.builtin.op;
    bool operand_zeroed = is_direct_zeroed_expr(expr->data.builtin.operand);
    bool operand_uninit = is_uninit_expr(expr->data.builtin.operand);
    bool skip_eval_special = (op == SEMANTIC_BUILTIN_BITCAST && (operand_zeroed || operand_uninit));
    LLVMValueRef src = NULL;
    if (!skip_eval_special) {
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
        bool dst_agg = ir_is_mem_agg(ctx, dst_tid);
        bool src_agg = ir_is_mem_agg(ctx, src_tid);
        if (operand_uninit) {
            if (dst_agg) {
                unsigned al = ir_align_u(st->align > dt->align ? st->align : dt->align);
                LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, dst_ty, al, "bc.uninit");
                push_expr_lifetime(fg, slot, dt->size);
                return slot;
            }
            return LLVMGetPoison(dst_ty);
        }
        if (dst_agg) {
            unsigned al = ir_align_u(st->align > dt->align ? st->align : dt->align);
            LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, dst_ty, al, "bc.agg");
            push_expr_lifetime(fg, slot, dt->size);
            if (operand_zeroed) {
                LLVMBuildMemSet(
                    ctx->builder, slot, LLVMConstInt(ctx->i8_ty, 0, 0),
                    LLVMConstInt(ctx->usize_ty, dt->size, 0), al
                );
            } else if (src_agg) {
                ir_emit_memcpy_typed(ctx, slot, al, src, ir_align_u(st->align), dt->size);
            } else {
                LLVMValueRef sto = LLVMBuildStore(ctx->builder, src, slot);
                LLVMSetAlignment(sto, ir_align_u(st->align));
            }
            return slot;
        }
        if (src_agg) {
            if (operand_zeroed) {
                return LLVMConstNull(dst_ty);
            }
            unsigned al = ir_align_u(st->align < dt->align ? st->align : dt->align);
            LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, dst_ty, src, "bc.agg2val");
            LLVMSetAlignment(ld, al);
            return ld;
        }
        if (operand_zeroed) {
            return LLVMConstNull(dst_ty);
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
        if ((sk == LLVMIntegerTypeKind || sk == LLVMFloatTypeKind ||
             sk == LLVMDoubleTypeKind || sk == LLVMVectorTypeKind) &&
            (dk == LLVMIntegerTypeKind || dk == LLVMFloatTypeKind ||
             dk == LLVMDoubleTypeKind || dk == LLVMVectorTypeKind)) {
            return LLVMBuildBitCast(ctx->builder, src, dst_ty, "bc.val");
        }
        unsigned al = ir_align_u(st->align > dt->align ? st->align : dt->align);
        LLVMTypeRef buf_ty = LLVMArrayType2(ctx->i8_ty, dt->size);
        LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, buf_ty, al, "bc.tmp");
        ir_emit_lifetime_start(ctx, slot, dt->size);
        LLVMValueRef sto = LLVMBuildStore(ctx->builder, src, slot);
        LLVMSetAlignment(sto, ir_align_u(st->align));
        LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, dst_ty, slot, "bc.ld");
        LLVMSetAlignment(ld, ir_align_u(dt->align));
        ir_emit_lifetime_end(ctx, slot, dt->size);
        return ld;
    }

    case SEMANTIC_BUILTIN_OFFSET: {
        LLVMValueRef idx = lower_expr(fg, expr->data.builtin.second_operand);
        if (idx == NULL || ctx->has_error) return NULL;
        LLVMTypeRef pty = ir_get_llvm_type(ctx, st->data.ref_info.pointee_type_id);
        return LLVMBuildGEP2(ctx->builder, pty, src, &idx, 1, "ptr.offset");
    }

    case SEMANTIC_BUILTIN_IS_NULL: {
        LLVMValueRef cmp = LLVMBuildICmp(
            ctx->builder, LLVMIntEQ, src, LLVMConstPointerNull(ctx->ptr_ty), "is_null"
        );
        return LLVMBuildZExt(ctx->builder, cmp, ctx->i8_ty, "is_null.b");
    }
    }

    ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, fg->sem_fn->source, expr->span, "unknown SemanticBuiltinOp");
    return NULL;
}

static LLVMValueRef lower_const_expr(IrFnGen *fg, const SemanticExpr *expr) {
    IrContext *ctx = fg->ctx;
    if (ir_is_mem_agg(ctx, expr->type_id)) {
        const SemanticType *t = &ctx->program->types.data[expr->type_id];
        unsigned al = ir_align_u(t->align);
        if (expr->data.const_val.kind == SEMANTIC_CONST_ZERO) {
            LLVMValueRef slot = ir_abi_create_entry_alloca(
                ctx, fg->llvm_fn, ir_get_llvm_type(ctx, expr->type_id), al, "zero.agg"
            );
            push_expr_lifetime(fg, slot, t->size);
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
    ir_emit_lifetime_start(ctx, slot, t->size);
    LLVMValueRef st = LLVMBuildStore(ctx->builder, cv, slot);
    LLVMSetAlignment(st, al);
    LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, expected_ty, slot, "const.val");
    LLVMSetAlignment(ld, al);
    ir_emit_lifetime_end(ctx, slot, t->size);
    return ld;
}

static LLVMValueRef lower_unary_expr(IrFnGen *fg, const SemanticExpr *expr) {
    IrContext *ctx = fg->ctx;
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
        emit_debug_null_check(fg, expr->data.unary.operand, opv, "null pointer dereference", expr->data.unary.op_span);
        SemanticTypeId ptid = ot->data.ref_info.pointee_type_id;
        const SemanticType *pt = &ctx->program->types.data[ptid];
        if (ir_is_mem_agg(ctx, ptid)) {
            unsigned al = ir_align_u(pt->align);
            LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, ir_get_llvm_type(ctx, ptid), al, "deref.agg");
            push_expr_lifetime(fg, slot, pt->size);
            ir_emit_memcpy_typed(ctx, slot, al, opv, al, pt->size);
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

static LLVMValueRef lower_binary_expr(IrFnGen *fg, const SemanticExpr *expr) {
    IrContext *ctx = fg->ctx;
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
        size_t rhs_lt_mark = fg->expr_lifetime_count;
        LLVMValueRef rv = lower_expr(fg, expr->data.binary.right);
        if (ctx->has_error) return NULL;
        flush_expr_lifetimes_to(fg, rhs_lt_mark);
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
        LLVMValueRef br_z = LLVMBuildCondBr(ctx->builder, is_zero, ztrap, nz_bb);
        ir_mark_branch_unlikely(ctx, br_z);

        LLVMPositionBuilderAtEnd(ctx->builder, ztrap);
        ir_emit_trap_with_reason(ctx, fg->sem_fn->source, fg->sem_fn->qualified_name,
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
            LLVMValueRef br_ovf = LLVMBuildCondBr(ctx->builder, is_ovf, otrap, ok_bb);
            ir_mark_branch_unlikely(ctx, br_ovf);

            LLVMPositionBuilderAtEnd(ctx->builder, otrap);
            ir_emit_trap_with_reason(ctx, fg->sem_fn->source, fg->sem_fn->qualified_name,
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

static LLVMValueRef lower_field_access_expr(IrFnGen *fg, const SemanticExpr *expr) {
    IrContext *ctx = fg->ctx;
    LLVMValueRef base = lower_expr(fg, expr->data.field_access.base);
    if (base == NULL || ctx->has_error) return NULL;
    uint32_t fidx = expr->data.field_access.field_index;

    if (expr->data.field_access.is_ref_projection) {
        emit_debug_null_check(
            fg, expr->data.field_access.base, base,
            "null pointer field projection", expr->data.field_access.op_span
        );
        SemanticTypeId ref_tid = expr->data.field_access.base->type_id;
        SemanticTypeId rec_tid = ctx->program->types.data[ref_tid].data.ref_info.pointee_type_id;
        const SemanticType *rt = &ctx->program->types.data[rec_tid];
        if (rt->kind == SEMANTIC_TYPE_UNION) {
            return base; /* All union fields sit at offset 0 */
        }
        uint64_t foff = rt->data.record.fields.data[fidx].offset;
        if (foff == 0u) return base;
        LLVMValueRef off_val = LLVMConstInt(ctx->usize_ty, foff, 0);
        /* In-bounds sub-object projection within a live struct (null/invalid base is UB in release;
         * pure modulo-2^W address arithmetic belongs to @offset). */
        return LLVMBuildInBoundsGEP2(ctx->builder, ctx->i8_ty, base, &off_val, 1, "field.proj");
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
                fptr = LLVMBuildInBoundsGEP2(ctx->builder, ctx->i8_ty, base, &off_val, 1, "field.ptr");
            }
        }
        if (ir_is_mem_agg(ctx, expr->type_id)) {
            unsigned fal = ir_align_u(ft->align);
            LLVMValueRef slot = ir_abi_create_entry_alloca(
                ctx, fg->llvm_fn, ir_get_llvm_type(ctx, expr->type_id), fal, "field.agg"
            );
            push_expr_lifetime(fg, slot, ft->size);
            ir_emit_memcpy_typed(ctx, slot, fal, fptr, fal, ft->size);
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
    ir_emit_lifetime_start(ctx, slot, rt->size);
    LLVMValueRef st = LLVMBuildStore(ctx->builder, base, slot);
    LLVMSetAlignment(st, ir_align_u(rt->align));
    LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, ir_get_llvm_type(ctx, expr->type_id), slot, "union.field");
    LLVMSetAlignment(ld, ir_align_u(ft->align));
    ir_emit_lifetime_end(ctx, slot, rt->size);
    return ld;
}

static LLVMValueRef lower_index_expr(IrFnGen *fg, const SemanticExpr *expr) {
    IrContext *ctx = fg->ctx;
    LLVMValueRef base = lower_expr(fg, expr->data.index_expr.base);
    LLVMValueRef idx = lower_expr(fg, expr->data.index_expr.index);
    if (base == NULL || idx == NULL || ctx->has_error) return NULL;

    bool is_ref = expr->data.index_expr.is_ref_projection;
    SemanticTypeId arr_tid = expr->data.index_expr.base->type_id;
    if (is_ref) {
        /* Spec: evaluate e then i; in DEBUG check base != null BEFORE bounds check */
        emit_debug_null_check(
            fg, expr->data.index_expr.base, base,
            "null pointer index projection", expr->data.index_expr.op_span
        );
        arr_tid = ctx->program->types.data[arr_tid].data.ref_info.pointee_type_id;
    }
    const SemanticType *at = &ctx->program->types.data[arr_tid];
    uint64_t len = at->data.array_info.length;
    SemanticTypeId etid = at->data.array_info.element_type_id;
    const SemanticType *et = &ctx->program->types.data[etid];
    LLVMTypeRef ety = ir_get_llvm_type(ctx, etid);

    /* Always-on bounds check (DEBUG & RELEASE); elided in IR only when index is a
     * compile-time constant strictly < len (semantic analysis remains untouched). */
    const SemanticExpr *idx_expr = expr->data.index_expr.index;
    bool index_known_in_bounds = (idx_expr->kind == SEMANTIC_EXPR_CONST &&
                                  idx_expr->data.const_val.kind == SEMANTIC_CONST_INT &&
                                  idx_expr->data.const_val.data.int_bits < len);
    if (!index_known_in_bounds) {
        LLVMValueRef oob = LLVMBuildICmp(
            ctx->builder, LLVMIntUGE, idx, LLVMConstInt(ctx->usize_ty, len, 0), "idx.oob"
        );
        LLVMBasicBlockRef trap_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "idx.trap");
        LLVMBasicBlockRef ok_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "idx.ok");
        LLVMValueRef br_oob = LLVMBuildCondBr(ctx->builder, oob, trap_bb, ok_bb);
        ir_mark_branch_unlikely(ctx, br_oob);

        LLVMPositionBuilderAtEnd(ctx->builder, trap_bb);
        ir_emit_trap_with_reason(ctx, fg->sem_fn->source, fg->sem_fn->qualified_name,
                              "index out of bounds", expr->data.index_expr.op_span);

        LLVMPositionBuilderAtEnd(ctx->builder, ok_bb);
    }
    if (is_ref) {
        return LLVMBuildInBoundsGEP2(ctx->builder, ety, base, &idx, 1, "idx.proj");
    }
    LLVMValueRef arr_ptr = base;
    bool arr_is_tmp = false;
    if (!ir_is_mem_agg(ctx, arr_tid)) {
        arr_ptr = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, ir_get_llvm_type(ctx, arr_tid), ir_align_u(at->align), "arr.tmp");
        ir_emit_lifetime_start(ctx, arr_ptr, at->size);
        arr_is_tmp = true;
        LLVMValueRef st = LLVMBuildStore(ctx->builder, base, arr_ptr);
        LLVMSetAlignment(st, ir_align_u(at->align));
    }
    LLVMValueRef ep = LLVMBuildInBoundsGEP2(ctx->builder, ety, arr_ptr, &idx, 1, "arr.elem.ptr");
    if (ir_is_mem_agg(ctx, etid)) {
        unsigned eal = ir_align_u(et->align);
        LLVMValueRef eslot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, ety, eal, "arr.elem.agg");
        push_expr_lifetime(fg, eslot, et->size);
        ir_emit_memcpy_typed(ctx, eslot, eal, ep, eal, et->size);
        if (arr_is_tmp) ir_emit_lifetime_end(ctx, arr_ptr, at->size);
        return eslot;
    }
    LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, ety, ep, "arr.elem");
    LLVMSetAlignment(ld, ir_align_u(et->align));
    if (arr_is_tmp) ir_emit_lifetime_end(ctx, arr_ptr, at->size);
    return ld;
}

static LLVMValueRef lower_variant_is_expr(IrFnGen *fg, const SemanticExpr *expr) {
    IrContext *ctx = fg->ctx;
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
    LLVMValueRef eq = LLVMBuildICmp(ctx->builder, LLVMIntEQ, tag, expected, "var.is");
    return LLVMBuildZExt(ctx->builder, eq, ctx->i8_ty, "var.is.b");
}

static LLVMValueRef lower_composite_expr(IrFnGen *fg, const SemanticExpr *expr) {
    IrContext *ctx = fg->ctx;
    const SemanticType *t = &ctx->program->types.data[expr->type_id];
    LLVMTypeRef lty = ir_get_llvm_type(ctx, expr->type_id);
    if (ir_is_mem_agg(ctx, expr->type_id)) {
        unsigned al = ir_align_u(t->align);
        LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, lty, al, "comp.agg");
        push_expr_lifetime(fg, slot, t->size);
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
        /* Zero-initialize explicit [pad x i8] elements so undef bytes are never loaded into FCAs. */
        LLVMValueRef agg = ctx->struct_maps[expr->type_id].has_explicit_pad
                               ? LLVMConstNull(lty)
                               : LLVMGetUndef(lty);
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
        ir_emit_lifetime_start(ctx, slot, t->size);
        if (is_direct_zeroed_expr(expr->data.composite.items.data[0].value)) {
            LLVMBuildMemSet(
                ctx->builder, slot, LLVMConstInt(ctx->i8_ty, 0, 0),
                LLVMConstInt(ctx->usize_ty, t->size, 0), ir_align_u(t->align)
            );
        } else {
            if (ft->size < t->size) {
                LLVMValueRef zst = LLVMBuildStore(ctx->builder, LLVMConstNull(lty), slot);
                LLVMSetAlignment(zst, ir_align_u(t->align));
            }
            LLVMValueRef st = LLVMBuildStore(ctx->builder, vals[0], slot);
            LLVMSetAlignment(st, ir_align_u(ft->align));
        }
        LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, lty, slot, "union.val");
        LLVMSetAlignment(ld, ir_align_u(t->align));
        ir_emit_lifetime_end(ctx, slot, t->size);
        return ld;
    }
    if (t->kind == SEMANTIC_TYPE_VARIANT) {
        uint32_t cidx = expr->data.composite.variant_case_index;
        const SemanticVariantCaseLayout *vc = &t->data.variant_info.cases.data[cidx];
        const SemanticType *tag_t = &ctx->program->types.data[t->data.variant_info.tag_type_id];
        LLVMTypeRef tag_ty = ir_get_llvm_type(ctx, t->data.variant_info.tag_type_id);
        const IrVariantLayoutInfo *vinfo = &ctx->variant_info[expr->type_id];

        if (vinfo->is_unit_only || vinfo->is_direct_payload) {
            /* Pure SSA construction on zeroinitializer: zero stack spill, zero undef padding. */
            LLVMValueRef agg = LLVMConstNull(lty);
            agg = LLVMBuildInsertValue(ctx->builder, agg, LLVMConstInt(tag_ty, vc->tag_value, 0), 0, "var.tag");
            if (icnt == 1 && vinfo->is_direct_payload) {
                agg = LLVMBuildInsertValue(ctx->builder, agg, vals[0], vinfo->payload_index, "var.pay");
            }
            return agg;
        }

        LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, lty, ir_align_u(t->align), "var.lit");
        ir_emit_lifetime_start(ctx, slot, t->size);
        LLVMValueRef zst = LLVMBuildStore(ctx->builder, LLVMConstNull(lty), slot);
        LLVMSetAlignment(zst, ir_align_u(t->align));
        LLVMValueRef st_tag = LLVMBuildStore(ctx->builder, LLVMConstInt(tag_ty, vc->tag_value, 0), slot);
        LLVMSetAlignment(st_tag, ir_align_u(tag_t->align));
        if (icnt == 1) {
            LLVMValueRef poff = LLVMConstInt(ctx->usize_ty, t->data.variant_info.payload_offset, 0);
            LLVMValueRef pptr = LLVMBuildInBoundsGEP2(ctx->builder, ctx->i8_ty, slot, &poff, 1, "var.pptr");
            const SemanticType *pt = &ctx->program->types.data[vc->payload_type_id];
            LLVMValueRef st_p = LLVMBuildStore(ctx->builder, vals[0], pptr);
            LLVMSetAlignment(st_p, ir_align_u(pt->align));
        }
        LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, lty, slot, "var.val");
        LLVMSetAlignment(ld, ir_align_u(t->align));
        ir_emit_lifetime_end(ctx, slot, t->size);
        return ld;
    }
    ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, fg->sem_fn->source, expr->span, "unexpected composite type");
    return NULL;
}

static void lower_array_fill_into(
    IrFnGen *fg,
    const SemanticExpr *expr,
    LLVMValueRef dst_ptr,
    unsigned dst_align
) {
    IrContext *ctx = fg->ctx;
    const SemanticType *at = &ctx->program->types.data[expr->type_id];
    uint64_t len = at->data.array_info.length;
    SemanticTypeId etid = at->data.array_info.element_type_id;
    const SemanticType *et = &ctx->program->types.data[etid];
    LLVMTypeRef ety = ir_get_llvm_type(ctx, etid);
    unsigned dal = dst_align > 0u ? dst_align : ir_align_u(at->align);
    unsigned eal = ir_align_u(et->align);
    unsigned st_al = (dal < eal) ? dal : eal;
    const SemanticExpr *elem = expr->data.array_fill.element;

    if (is_uninit_expr(elem)) {
        return;
    }
    if (is_direct_zeroed_expr(elem)) {
        LLVMBuildMemSet(
            ctx->builder, dst_ptr, LLVMConstInt(ctx->i8_ty, 0, 0),
            LLVMConstInt(ctx->usize_ty, at->size, 0), dal
        );
        return;
    }

    bool elem_is_mem = ir_is_mem_agg(ctx, etid);
    LLVMValueRef elem_val = NULL;
    LLVMValueRef elem_slot = NULL;
    if (elem_is_mem) {
        elem_slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, ety, eal, "fill.elem");
        ir_emit_lifetime_start(ctx, elem_slot, et->size);
        lower_expr_into(fg, elem, elem_slot, eal);
        if (block_is_terminated(ctx) || ctx->has_error) {
            return;
        }
    } else {
        elem_val = lower_expr(fg, elem);
        if (elem_val == NULL || ctx->has_error) {
            return;
        }
        if (et->size == 1u && LLVMTypeOf(elem_val) == ctx->i8_ty) {
            LLVMBuildMemSet(
                ctx->builder, dst_ptr, elem_val,
                LLVMConstInt(ctx->usize_ty, at->size, 0), dal
            );
            return;
        }
    }

    if (len <= 8u) {
        for (uint64_t i = 0; i < len; ++i) {
            LLVMValueRef idx_v = LLVMConstInt(ctx->usize_ty, i, 0);
            LLVMValueRef eptr = LLVMBuildInBoundsGEP2(ctx->builder, ety, dst_ptr, &idx_v, 1, "fill.ptr");
            if (elem_is_mem) {
                ir_emit_memcpy_typed(ctx, eptr, st_al, elem_slot, eal, et->size);
            } else {
                LLVMValueRef st = LLVMBuildStore(ctx->builder, elem_val, eptr);
                LLVMSetAlignment(st, st_al);
            }
        }
    } else {
        LLVMBasicBlockRef pre_bb = LLVMGetInsertBlock(ctx->builder);
        LLVMBasicBlockRef loop_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "fill.loop");
        LLVMBasicBlockRef end_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "fill.end");
        LLVMBuildBr(ctx->builder, loop_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, loop_bb);
        LLVMValueRef idx_phi = LLVMBuildPhi(ctx->builder, ctx->usize_ty, "fill.i");
        LLVMValueRef eptr = LLVMBuildInBoundsGEP2(ctx->builder, ety, dst_ptr, &idx_phi, 1, "fill.ptr");
        if (elem_is_mem) {
            ir_emit_memcpy_typed(ctx, eptr, st_al, elem_slot, eal, et->size);
        } else {
            LLVMValueRef st = LLVMBuildStore(ctx->builder, elem_val, eptr);
            LLVMSetAlignment(st, st_al);
        }
        LLVMValueRef next_idx = LLVMBuildNUWAdd(
            ctx->builder, idx_phi, LLVMConstInt(ctx->usize_ty, 1u, 0), "fill.next"
        );
        LLVMValueRef done = LLVMBuildICmp(
            ctx->builder, LLVMIntEQ, next_idx, LLVMConstInt(ctx->usize_ty, len, 0), "fill.done"
        );
        LLVMBuildCondBr(ctx->builder, done, end_bb, loop_bb);

        LLVMValueRef zero_idx = LLVMConstInt(ctx->usize_ty, 0u, 0);
        LLVMValueRef in_vals[2] = {zero_idx, next_idx};
        LLVMBasicBlockRef in_bbs[2] = {pre_bb, loop_bb};
        LLVMAddIncoming(idx_phi, in_vals, in_bbs, 2);

        LLVMPositionBuilderAtEnd(ctx->builder, end_bb);
    }

    if (elem_slot != NULL) {
        ir_emit_lifetime_end(ctx, elem_slot, et->size);
    }
}

static LLVMValueRef lower_array_fill_expr(IrFnGen *fg, const SemanticExpr *expr) {
    IrContext *ctx = fg->ctx;
    const SemanticType *at = &ctx->program->types.data[expr->type_id];
    LLVMTypeRef lty = ir_get_llvm_type(ctx, expr->type_id);
    if (ir_is_mem_agg(ctx, expr->type_id)) {
        unsigned al = ir_align_u(at->align);
        LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, lty, al, "fill.agg");
        push_expr_lifetime(fg, slot, at->size);
        lower_array_fill_into(fg, expr, slot, al);
        return slot;
    }
    const SemanticExpr *elem = expr->data.array_fill.element;
    if (is_uninit_expr(elem)) {
        return LLVMGetPoison(lty);
    }
    if (is_direct_zeroed_expr(elem)) {
        return LLVMConstNull(lty);
    }
    LLVMValueRef ev = lower_expr(fg, elem);
    if (ev == NULL || ctx->has_error) return NULL;
    uint64_t len = at->data.array_info.length;
    LLVMValueRef agg = LLVMGetUndef(lty);
    for (uint64_t i = 0; i < len; ++i) {
        agg = LLVMBuildInsertValue(ctx->builder, agg, ev, (unsigned)i, "fill.ins");
    }
    return agg;
}

static LLVMValueRef lower_expr(IrFnGen *fg, const SemanticExpr *expr) {
    IrContext *ctx = fg->ctx;
    if (expr == NULL || ctx->has_error) return NULL;

    switch (expr->kind) {
    case SEMANTIC_EXPR_CONST:
        return lower_const_expr(fg, expr);
    case SEMANTIC_EXPR_LOCAL_REF:
        return fg->local_vals[expr->data.local_id];
    case SEMANTIC_EXPR_GLOBAL_REF:
        return ctx->globals[expr->data.global_id];
    case SEMANTIC_EXPR_FUNC_REF:
        return ctx->functions[expr->data.func_id];
    case SEMANTIC_EXPR_UNARY:
        return lower_unary_expr(fg, expr);
    case SEMANTIC_EXPR_BINARY:
        return lower_binary_expr(fg, expr);
    case SEMANTIC_EXPR_FIELD_ACCESS:
        return lower_field_access_expr(fg, expr);
    case SEMANTIC_EXPR_INDEX:
        return lower_index_expr(fg, expr);
    case SEMANTIC_EXPR_CALL:
        return lower_call_expr(fg, expr);
    case SEMANTIC_EXPR_VARIANT_IS:
        return lower_variant_is_expr(fg, expr);
    case SEMANTIC_EXPR_COMPOSITE:
        return lower_composite_expr(fg, expr);
    case SEMANTIC_EXPR_BUILTIN:
        return lower_builtin_expr(fg, expr);
    case SEMANTIC_EXPR_UNINIT: {
        const SemanticType *t = &ctx->program->types.data[expr->type_id];
        LLVMTypeRef lty = ir_get_llvm_type(ctx, expr->type_id);
        if (ir_is_mem_agg(ctx, expr->type_id)) {
            unsigned al = ir_align_u(t->align);
            LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, lty, al, "uninit.agg");
            push_expr_lifetime(fg, slot, t->size);
            return slot;
        }
        return LLVMGetPoison(lty);
    }
    case SEMANTIC_EXPR_ARRAY_FILL:
        return lower_array_fill_expr(fg, expr);
    }
    ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, fg->sem_fn->source, expr->span, "unknown expression kind");
    return NULL;
}

static void lower_expr_into(IrFnGen *fg, const SemanticExpr *expr, LLVMValueRef dst_ptr, unsigned dst_align) {
    IrContext *ctx = fg->ctx;
    if (expr == NULL || ctx->has_error) return;
    const SemanticType *t = &ctx->program->types.data[expr->type_id];
    unsigned tal = ir_align_u(t->align);
    unsigned dal = dst_align > 0u ? dst_align : tal;

    if (expr->kind == SEMANTIC_EXPR_UNINIT) {
        return;
    }

    if (expr->kind == SEMANTIC_EXPR_ARRAY_FILL) {
        lower_array_fill_into(fg, expr, dst_ptr, dal);
        return;
    }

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
            ir_emit_memcpy_typed(ctx, dst_ptr, dal, g, tal, t->size);
        }
        return;
    }

    if (expr->kind == SEMANTIC_EXPR_LOCAL_REF) {
        ir_emit_memcpy_typed(ctx, dst_ptr, dal, fg->local_vals[expr->data.local_id], tal, t->size);
        return;
    }

    if (expr->kind == SEMANTIC_EXPR_UNARY && expr->data.unary.op == SYNTAX_OPERATOR_DEREFERENCE) {
        LLVMValueRef opv = lower_expr(fg, expr->data.unary.operand);
        if (opv == NULL || ctx->has_error) return;
        emit_debug_null_check(fg, expr->data.unary.operand, opv, "null pointer dereference", expr->data.unary.op_span);
        ir_emit_memcpy_typed(ctx, dst_ptr, dal, opv, tal, t->size);
        return;
    }

    if (expr->kind == SEMANTIC_EXPR_CALL) {
        /* NRVO / direct sret destination forwarding (ONLY called on guaranteed-unaliased fresh dst_ptr,
         * never on SEMANTIC_STMT_SET lhs). */
        const IrAbiFnSig *csig = ir_abi_get_fn_sig(ctx, expr->data.call.callee->type_id);
        if (csig != NULL && csig->has_sret && ir_is_mem_agg(ctx, csig->ret.orig_tid)) {
            (void)lower_call_expr_into(fg, expr, dst_ptr);
            return;
        }
        LLVMValueRef src_ptr = lower_call_expr_into(fg, expr, NULL);
        if (src_ptr != NULL && !ctx->has_error) {
            ir_emit_memcpy_typed(ctx, dst_ptr, dal, src_ptr, tal, t->size);
        }
        return;
    }

    if (expr->kind == SEMANTIC_EXPR_COMPOSITE) {
        /* dst_ptr is guaranteed fresh and unaliased; evaluate & materialize every element
         * strictly in source order directly into its sub-slot (recursive NRVO for >16B children). */
        size_t icnt = expr->data.composite.items.count;

        if (t->kind == SEMANTIC_TYPE_STRUCT) {
            for (size_t i = 0; i < icnt; ++i) {
                uint32_t fidx = expr->data.composite.items.data[i].target_index;
                const SemanticExpr *item_expr = expr->data.composite.items.data[i].value;
                const SemanticFieldLayout *fl = &t->data.record.fields.data[fidx];
                const SemanticType *ft = &ctx->program->types.data[fl->type_id];
                LLVMValueRef fptr = dst_ptr;
                if (fl->offset > 0u) {
                    LLVMValueRef off_v = LLVMConstInt(ctx->usize_ty, fl->offset, 0);
                    fptr = LLVMBuildInBoundsGEP2(ctx->builder, ctx->i8_ty, dst_ptr, &off_v, 1, "comp.fld");
                }
                unsigned fal = ir_align_u(ft->align);
                if (is_uninit_expr(item_expr)) {
                    continue;
                } else if (is_direct_zeroed_expr(item_expr)) {
                    LLVMBuildMemSet(
                        ctx->builder, fptr, LLVMConstInt(ctx->i8_ty, 0, 0),
                        LLVMConstInt(ctx->usize_ty, ft->size, 0), fal
                    );
                } else if (ir_is_mem_agg(ctx, fl->type_id)) {
                    lower_expr_into(fg, item_expr, fptr, fal);
                    if (block_is_terminated(ctx) || ctx->has_error) return;
                } else {
                    LLVMValueRef v = lower_expr(fg, item_expr);
                    if (v == NULL || ctx->has_error) return;
                    LLVMValueRef st = LLVMBuildStore(ctx->builder, v, fptr);
                    LLVMSetAlignment(st, fal);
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
                const SemanticExpr *item_expr = expr->data.composite.items.data[i].value;
                LLVMValueRef idx_v = LLVMConstInt(ctx->usize_ty, idx, 0);
                LLVMValueRef eptr = LLVMBuildInBoundsGEP2(ctx->builder, ety, dst_ptr, &idx_v, 1, "comp.elem");
                if (is_uninit_expr(item_expr)) {
                    continue;
                } else if (is_direct_zeroed_expr(item_expr)) {
                    LLVMBuildMemSet(
                        ctx->builder, eptr, LLVMConstInt(ctx->i8_ty, 0, 0),
                        LLVMConstInt(ctx->usize_ty, et->size, 0), eal
                    );
                } else if (ir_is_mem_agg(ctx, etid)) {
                    lower_expr_into(fg, item_expr, eptr, eal);
                    if (block_is_terminated(ctx) || ctx->has_error) return;
                } else {
                    LLVMValueRef v = lower_expr(fg, item_expr);
                    if (v == NULL || ctx->has_error) return;
                    LLVMValueRef st = LLVMBuildStore(ctx->builder, v, eptr);
                    LLVMSetAlignment(st, eal);
                }
            }
            return;
        }
        if (t->kind == SEMANTIC_TYPE_UNION) {
            uint32_t fidx = expr->data.composite.items.data[0].target_index;
            const SemanticExpr *item_expr = expr->data.composite.items.data[0].value;
            SemanticTypeId ftid = t->data.record.fields.data[fidx].type_id;
            const SemanticType *ft = &ctx->program->types.data[ftid];
            unsigned fal = ir_align_u(ft->align);
            if (is_uninit_expr(item_expr)) {
                return;
            } else if (is_direct_zeroed_expr(item_expr)) {
                LLVMBuildMemSet(
                    ctx->builder, dst_ptr, LLVMConstInt(ctx->i8_ty, 0, 0),
                    LLVMConstInt(ctx->usize_ty, ft->size, 0), fal
                );
            } else if (ir_is_mem_agg(ctx, ftid)) {
                lower_expr_into(fg, item_expr, dst_ptr, fal);
            } else {
                LLVMValueRef v = lower_expr(fg, item_expr);
                if (v == NULL || ctx->has_error) return;
                LLVMValueRef st = LLVMBuildStore(ctx->builder, v, dst_ptr);
                LLVMSetAlignment(st, fal);
            }
            return;
        }
        if (t->kind == SEMANTIC_TYPE_VARIANT) {
            uint32_t cidx = expr->data.composite.variant_case_index;
            const SemanticVariantCaseLayout *vc = &t->data.variant_info.cases.data[cidx];
            const SemanticType *tag_t = &ctx->program->types.data[t->data.variant_info.tag_type_id];
            LLVMTypeRef tag_ty = ir_get_llvm_type(ctx, t->data.variant_info.tag_type_id);
            if (icnt == 1) {
                const SemanticExpr *item_expr = expr->data.composite.items.data[0].value;
                LLVMValueRef poff = LLVMConstInt(ctx->usize_ty, t->data.variant_info.payload_offset, 0);
                LLVMValueRef pptr = LLVMBuildInBoundsGEP2(ctx->builder, ctx->i8_ty, dst_ptr, &poff, 1, "var.pptr");
                const SemanticType *pt = &ctx->program->types.data[vc->payload_type_id];
                unsigned pal = ir_align_u(pt->align);
                if (is_uninit_expr(item_expr)) {
                    /* Skip uninitialized payload bytes; tag store still runs below. */
                } else if (is_direct_zeroed_expr(item_expr)) {
                    LLVMBuildMemSet(
                        ctx->builder, pptr, LLVMConstInt(ctx->i8_ty, 0, 0),
                        LLVMConstInt(ctx->usize_ty, pt->size, 0), pal
                    );
                } else if (ir_is_mem_agg(ctx, vc->payload_type_id)) {
                    lower_expr_into(fg, item_expr, pptr, pal);
                    if (block_is_terminated(ctx) || ctx->has_error) return;
                } else {
                    LLVMValueRef v = lower_expr(fg, item_expr);
                    if (v == NULL || ctx->has_error) return;
                    LLVMValueRef st = LLVMBuildStore(ctx->builder, v, pptr);
                    LLVMSetAlignment(st, pal);
                }
            }
            LLVMValueRef st_tag = LLVMBuildStore(ctx->builder, LLVMConstInt(tag_ty, vc->tag_value, 0), dst_ptr);
            LLVMSetAlignment(st_tag, ir_align_u(tag_t->align));
            return;
        }
        ir_emit_error(ctx, IR_ERROR_UNSUPPORTED_CONSTRUCT, fg->sem_fn->source, expr->span, "unexpected composite type");
        return;
    }

    LLVMValueRef src_ptr = lower_expr(fg, expr);
    if (src_ptr != NULL && !ctx->has_error) {
        ir_emit_memcpy_typed(ctx, dst_ptr, dal, src_ptr, tal, t->size);
    }
}

static void emit_expr_lifetime_slice_ends(IrFnGen *fg, const IrLifetimeSlot *slots, size_t count) {
    if (block_is_terminated(fg->ctx)) return;
    for (size_t i = count; i > 0; --i) {
        ir_emit_lifetime_end(fg->ctx, slots[i - 1].alloca_ptr, slots[i - 1].size);
    }
}

static void lower_match_arm_body(
    IrFnGen *fg,
    const SemanticMatchArm *arm,
    LLVMValueRef base,
    SemanticTypeId vtid,
    bool is_ref_projection,
    const IrLifetimeSlot *scrut_lts,
    size_t scrut_lt_count
) {
    IrContext *ctx = fg->ctx;
    const SemanticStmt *block_stmt = arm->body_block;
    LLVMMetadataRef saved_di_scope = fg->cur_di_scope;
    if (ctx->emit_debug_info) {
        fg->cur_di_scope = ir_debug_create_lexical_block(
            ctx, saved_di_scope, fg->di_file, fg->sem_fn->source, block_stmt->span
        );
    }

    push_scope(fg, false, NULL, NULL);
    size_t my_defer_start = fg->scope_stack[fg->scope_count - 1].defer_start;
    size_t my_lt_start = fg->scope_stack[fg->scope_count - 1].local_lifetime_start;

    if (arm->has_binding && arm->case_count > 0) {
        const SemanticType *vt = &ctx->program->types.data[vtid];
        uint32_t cidx = arm->case_indices[0];
        const SemanticVariantCaseLayout *vc = &vt->data.variant_info.cases.data[cidx];
        const SemanticType *pt = &ctx->program->types.data[vc->payload_type_id];
        SemanticLocalId lid = arm->binding_local;
        const SemanticLocal *loc = &fg->sem_fn->locals.data[lid];

        if (is_ref_projection) {
            LLVMValueRef pptr = base;
            if (vt->data.variant_info.payload_offset > 0u) {
                LLVMValueRef poff = LLVMConstInt(ctx->usize_ty, vt->data.variant_info.payload_offset, 0);
                pptr = LLVMBuildInBoundsGEP2(ctx->builder, ctx->i8_ty, base, &poff, 1, "match.pptr");
            }
            fg->local_vals[lid] = pptr;
            ir_debug_declare_local(
                ctx, fg->cur_di_scope, fg->di_file, fg->sem_fn->source,
                loc, loc->type_id, pptr, false
            );
        } else {
            bool v_is_mem = ir_is_mem_agg(ctx, vtid);

            if (!v_is_mem && ctx->variant_info[vtid].is_direct_payload) {
                LLVMValueRef pval = LLVMBuildExtractValue(
                    ctx->builder, base, ctx->variant_info[vtid].payload_index, "match.pay"
                );
                if (ir_is_mem_agg(ctx, vc->payload_type_id)) {
                    push_local_lifetime(fg, fg->local_vals[lid], pt->size);
                    LLVMValueRef sto = LLVMBuildStore(ctx->builder, pval, fg->local_vals[lid]);
                    LLVMSetAlignment(sto, ir_align_u(pt->align));
                    ir_debug_declare_local(
                        ctx, fg->cur_di_scope, fg->di_file, fg->sem_fn->source,
                        loc, loc->type_id, fg->local_vals[lid], true
                    );
                } else {
                    fg->local_vals[lid] = pval;
                    ir_debug_declare_local(
                        ctx, fg->cur_di_scope, fg->di_file, fg->sem_fn->source,
                        loc, loc->type_id, pval, false
                    );
                }
            } else {
                LLVMValueRef vptr = base;
                bool v_is_tmp = false;
                if (!v_is_mem) {
                    vptr = ir_abi_create_entry_alloca(
                        ctx, fg->llvm_fn, ir_get_llvm_type(ctx, vtid), ir_align_u(vt->align), "match.vtmp"
                    );
                    ir_emit_lifetime_start(ctx, vptr, vt->size);
                    v_is_tmp = true;
                    LLVMValueRef sto = LLVMBuildStore(ctx->builder, base, vptr);
                    LLVMSetAlignment(sto, ir_align_u(vt->align));
                }
                LLVMValueRef poff = LLVMConstInt(ctx->usize_ty, vt->data.variant_info.payload_offset, 0);
                LLVMValueRef pptr = LLVMBuildInBoundsGEP2(ctx->builder, ctx->i8_ty, vptr, &poff, 1, "match.pptr");
                if (ir_is_mem_agg(ctx, vc->payload_type_id)) {
                    unsigned pal = ir_align_u(pt->align);
                    push_local_lifetime(fg, fg->local_vals[lid], pt->size);
                    ir_emit_memcpy_typed(ctx, fg->local_vals[lid], pal, pptr, pal, pt->size);
                    ir_debug_declare_local(
                        ctx, fg->cur_di_scope, fg->di_file, fg->sem_fn->source,
                        loc, loc->type_id, fg->local_vals[lid], true
                    );
                } else {
                    LLVMValueRef ld = LLVMBuildLoad2(
                        ctx->builder, ir_get_llvm_type(ctx, vc->payload_type_id), pptr, "match.pay"
                    );
                    LLVMSetAlignment(ld, ir_align_u(pt->align));
                    fg->local_vals[lid] = ld;
                    ir_debug_declare_local(
                        ctx, fg->cur_di_scope, fg->di_file, fg->sem_fn->source,
                        loc, loc->type_id, ld, false
                    );
                }
                if (v_is_tmp) {
                    ir_emit_lifetime_end(ctx, vptr, vt->size);
                }
            }
        }
    }

    emit_expr_lifetime_slice_ends(fg, scrut_lts, scrut_lt_count);

    for (size_t i = 0; i < block_stmt->data.block.statements.count; ++i) {
        if (block_is_terminated(ctx) || ctx->has_error) break;
        lower_stmt(fg, block_stmt->data.block.statements.data[i]);
    }

    if (!block_is_terminated(ctx) && !ctx->has_error) {
        emit_defers_down_to(fg, my_defer_start);
        emit_local_lifetimes_down_to(fg, my_lt_start);
    }
    fg->defer_count = my_defer_start;
    fg->local_lifetime_count = my_lt_start;
    fg->scope_count -= 1;
    fg->cur_di_scope = saved_di_scope;
}

static void lower_block(IrFnGen *fg, const SemanticStmt *block_stmt, bool is_loop, LLVMBasicBlockRef brk_bb, LLVMBasicBlockRef cond_bb) {
    IrContext *ctx = fg->ctx;
    LLVMMetadataRef saved_di_scope = fg->cur_di_scope;
    if (ctx->emit_debug_info && block_stmt != fg->sem_fn->body) {
        fg->cur_di_scope = ir_debug_create_lexical_block(
            ctx, saved_di_scope, fg->di_file, fg->sem_fn->source, block_stmt->span
        );
    }

    push_scope(fg, is_loop, brk_bb, cond_bb);
    size_t my_defer_start = fg->scope_stack[fg->scope_count - 1].defer_start;
    size_t my_lt_start = fg->scope_stack[fg->scope_count - 1].local_lifetime_start;

    for (size_t i = 0; i < block_stmt->data.block.statements.count; ++i) {
        if (block_is_terminated(ctx) || ctx->has_error) break;
        lower_stmt(fg, block_stmt->data.block.statements.data[i]);
    }

    if (!block_is_terminated(ctx) && !ctx->has_error) {
        /* Strictly run all block defers BEFORE ending stack lifetimes of this block's locals. */
        emit_defers_down_to(fg, my_defer_start);
        emit_local_lifetimes_down_to(fg, my_lt_start);
    }
    fg->defer_count = my_defer_start;
    fg->local_lifetime_count = my_lt_start;
    fg->scope_count -= 1;
    fg->cur_di_scope = saved_di_scope;
}

static void lower_stmt(IrFnGen *fg, const SemanticStmt *stmt) {
    IrContext *ctx = fg->ctx;
    if (stmt == NULL || block_is_terminated(ctx) || ctx->has_error) return;

    ir_debug_set_location(ctx, fg->cur_di_scope, fg->sem_fn->source, stmt->span);

    switch (stmt->kind) {
    case SEMANTIC_STMT_BLOCK:
        lower_block(fg, stmt, false, NULL, NULL);
        return;

    case SEMANTIC_STMT_LOCAL_INIT: {
        SemanticLocalId lid = stmt->data.local_init.local_id;
        const SemanticLocal *loc = &fg->sem_fn->locals.data[lid];
        const SemanticExpr *init = stmt->data.local_init.initializer;
        size_t expr_lt_mark = fg->expr_lifetime_count;
        if (loc->is_stack_storage) {
            const SemanticType *st = &ctx->program->types.data[loc->storage_type_id];
            if (init == NULL || is_uninit_expr(init)) {
                /* `let x = var @uninit(T);`: start lifetime at declaration point, no initial store */
                push_local_lifetime(fg, fg->local_vals[lid], st->size);
                ir_debug_declare_local(
                    ctx, fg->cur_di_scope, fg->di_file, fg->sem_fn->source,
                    loc, loc->storage_type_id, fg->local_vals[lid], true
                );
                return;
            }
            if (is_direct_zeroed_expr(init)) {
                push_local_lifetime(fg, fg->local_vals[lid], st->size);
                LLVMBuildMemSet(
                    ctx->builder, fg->local_vals[lid],
                    LLVMConstInt(ctx->i8_ty, 0, 0),
                    LLVMConstInt(ctx->usize_ty, st->size, 0),
                    ir_align_u(st->align)
                );
            } else if (ir_is_mem_agg(ctx, loc->storage_type_id)) {
                push_local_lifetime(fg, fg->local_vals[lid], st->size);
                lower_expr_into(fg, init, fg->local_vals[lid], ir_align_u(st->align));
            } else {
                LLVMValueRef val = lower_expr(fg, init);
                if (val == NULL || ctx->has_error) {
                    fg->expr_lifetime_count = expr_lt_mark;
                    return;
                }
                push_local_lifetime(fg, fg->local_vals[lid], st->size);
                LLVMValueRef sto = LLVMBuildStore(ctx->builder, val, fg->local_vals[lid]);
                LLVMSetAlignment(sto, ir_align_u(st->align));
            }
            if (!block_is_terminated(ctx) && !ctx->has_error) {
                ir_debug_declare_local(
                    ctx, fg->cur_di_scope, fg->di_file, fg->sem_fn->source,
                    loc, loc->storage_type_id, fg->local_vals[lid], true
                );
            }
        } else if (ir_is_mem_agg(ctx, loc->type_id)) {
            const SemanticType *lt = &ctx->program->types.data[loc->type_id];
            push_local_lifetime(fg, fg->local_vals[lid], lt->size);
            lower_expr_into(fg, init, fg->local_vals[lid], ir_align_u(lt->align));
            if (!block_is_terminated(ctx) && !ctx->has_error) {
                ir_debug_declare_local(
                    ctx, fg->cur_di_scope, fg->di_file, fg->sem_fn->source,
                    loc, loc->type_id, fg->local_vals[lid], true
                );
            }
        } else {
            LLVMValueRef val = lower_expr(fg, init);
            if (val == NULL || ctx->has_error) {
                fg->expr_lifetime_count = expr_lt_mark;
                return;
            }
            fg->local_vals[lid] = val;
            if (!block_is_terminated(ctx) && !ctx->has_error) {
                ir_debug_declare_local(
                    ctx, fg->cur_di_scope, fg->di_file, fg->sem_fn->source,
                    loc, loc->type_id, val, false
                );
            }
        }
        flush_expr_lifetimes_to(fg, expr_lt_mark);
        return;
    }

    case SEMANTIC_STMT_SET: {
        /* Evaluate lhs first, then rhs, then DEBUG null check on lhs, then store/memcpy/memset 0 */
        size_t expr_lt_mark = fg->expr_lifetime_count;
        LLVMValueRef dst = lower_expr(fg, stmt->data.set_stmt.lhs);
        if (dst == NULL || ctx->has_error) {
            fg->expr_lifetime_count = expr_lt_mark;
            return;
        }
        const SemanticType *ref_t = &ctx->program->types.data[stmt->data.set_stmt.lhs->type_id];
        SemanticTypeId ptid = ref_t->data.ref_info.pointee_type_id;
        const SemanticType *pt = &ctx->program->types.data[ptid];
        if (is_direct_zeroed_expr(stmt->data.set_stmt.rhs)) {
            emit_debug_null_check(fg, stmt->data.set_stmt.lhs, dst, "null pointer write", stmt->data.set_stmt.op_span);
            LLVMBuildMemSet(
                ctx->builder, dst,
                LLVMConstInt(ctx->i8_ty, 0, 0),
                LLVMConstInt(ctx->usize_ty, pt->size, 0),
                ir_align_u(pt->align)
            );
            flush_expr_lifetimes_to(fg, expr_lt_mark);
            return;
        }
        if (is_uninit_expr(stmt->data.set_stmt.rhs)) {
            emit_debug_null_check(fg, stmt->data.set_stmt.lhs, dst, "null pointer write", stmt->data.set_stmt.op_span);
            if (!ir_is_mem_agg(ctx, ptid)) {
                LLVMValueRef st = LLVMBuildStore(ctx->builder, LLVMGetPoison(ir_get_llvm_type(ctx, ptid)), dst);
                LLVMSetAlignment(st, ir_align_u(pt->align));
            }
            flush_expr_lifetimes_to(fg, expr_lt_mark);
            return;
        }
        const SemanticExpr *rhs = stmt->data.set_stmt.rhs;
        if (pt->kind == SEMANTIC_TYPE_VARIANT && ir_is_mem_agg(ctx, ptid)) {
            const SemanticType *tag_t = &ctx->program->types.data[pt->data.variant_info.tag_type_id];
            LLVMTypeRef tag_ty = ir_get_llvm_type(ctx, pt->data.variant_info.tag_type_id);
            if (rhs->kind == SEMANTIC_EXPR_CONST &&
                rhs->data.const_val.kind == SEMANTIC_CONST_COMPOSITE &&
                rhs->data.const_val.data.composite.elements.count == 0) {
                uint32_t cidx = rhs->data.const_val.data.composite.variant_case_index;
                const SemanticVariantCaseLayout *vc = &pt->data.variant_info.cases.data[cidx];
                emit_debug_null_check(fg, stmt->data.set_stmt.lhs, dst, "null pointer write", stmt->data.set_stmt.op_span);
                LLVMValueRef st_tag = LLVMBuildStore(ctx->builder, LLVMConstInt(tag_ty, vc->tag_value, 0), dst);
                LLVMSetAlignment(st_tag, ir_align_u(tag_t->align));
                flush_expr_lifetimes_to(fg, expr_lt_mark);
                return;
            }
            if (rhs->kind == SEMANTIC_EXPR_COMPOSITE) {
                uint32_t cidx = rhs->data.composite.variant_case_index;
                const SemanticVariantCaseLayout *vc = &pt->data.variant_info.cases.data[cidx];
                size_t icnt = rhs->data.composite.items.count;
                if (icnt == 0) {
                    emit_debug_null_check(fg, stmt->data.set_stmt.lhs, dst, "null pointer write", stmt->data.set_stmt.op_span);
                    LLVMValueRef st_tag = LLVMBuildStore(ctx->builder, LLVMConstInt(tag_ty, vc->tag_value, 0), dst);
                    LLVMSetAlignment(st_tag, ir_align_u(tag_t->align));
                    flush_expr_lifetimes_to(fg, expr_lt_mark);
                    return;
                }
                const SemanticExpr *item_expr = rhs->data.composite.items.data[0].value;
                const SemanticType *pay_t = &ctx->program->types.data[vc->payload_type_id];
                unsigned pay_al = ir_align_u(pay_t->align);
                LLVMValueRef poff = LLVMConstInt(ctx->usize_ty, pt->data.variant_info.payload_offset, 0);
                if (is_uninit_expr(item_expr)) {
                    emit_debug_null_check(fg, stmt->data.set_stmt.lhs, dst, "null pointer write", stmt->data.set_stmt.op_span);
                    LLVMValueRef st_tag = LLVMBuildStore(ctx->builder, LLVMConstInt(tag_ty, vc->tag_value, 0), dst);
                    LLVMSetAlignment(st_tag, ir_align_u(tag_t->align));
                    flush_expr_lifetimes_to(fg, expr_lt_mark);
                    return;
                }
                if (is_direct_zeroed_expr(item_expr)) {
                    emit_debug_null_check(fg, stmt->data.set_stmt.lhs, dst, "null pointer write", stmt->data.set_stmt.op_span);
                    LLVMValueRef pptr = LLVMBuildInBoundsGEP2(ctx->builder, ctx->i8_ty, dst, &poff, 1, "set.vpptr");
                    LLVMBuildMemSet(
                        ctx->builder, pptr, LLVMConstInt(ctx->i8_ty, 0, 0),
                        LLVMConstInt(ctx->usize_ty, pay_t->size, 0), pay_al
                    );
                    LLVMValueRef st_tag = LLVMBuildStore(ctx->builder, LLVMConstInt(tag_ty, vc->tag_value, 0), dst);
                    LLVMSetAlignment(st_tag, ir_align_u(tag_t->align));
                    flush_expr_lifetimes_to(fg, expr_lt_mark);
                    return;
                }
                if (!ir_is_mem_agg(ctx, vc->payload_type_id)) {
                    LLVMValueRef pv = lower_expr(fg, item_expr);
                    if (pv == NULL || ctx->has_error) {
                        fg->expr_lifetime_count = expr_lt_mark;
                        return;
                    }
                    emit_debug_null_check(fg, stmt->data.set_stmt.lhs, dst, "null pointer write", stmt->data.set_stmt.op_span);
                    LLVMValueRef pptr = LLVMBuildInBoundsGEP2(ctx->builder, ctx->i8_ty, dst, &poff, 1, "set.vpptr");
                    LLVMValueRef st_p = LLVMBuildStore(ctx->builder, pv, pptr);
                    LLVMSetAlignment(st_p, pay_al);
                    LLVMValueRef st_tag = LLVMBuildStore(ctx->builder, LLVMConstInt(tag_ty, vc->tag_value, 0), dst);
                    LLVMSetAlignment(st_tag, ir_align_u(tag_t->align));
                    flush_expr_lifetimes_to(fg, expr_lt_mark);
                    return;
                }
                LLVMValueRef ptmp = ir_abi_create_entry_alloca(
                    ctx, fg->llvm_fn, ir_get_llvm_type(ctx, vc->payload_type_id), pay_al, "set.vpay"
                );
                ir_emit_lifetime_start(ctx, ptmp, pay_t->size);
                lower_expr_into(fg, item_expr, ptmp, pay_al);
                if (block_is_terminated(ctx) || ctx->has_error) {
                    fg->expr_lifetime_count = expr_lt_mark;
                    return;
                }
                emit_debug_null_check(fg, stmt->data.set_stmt.lhs, dst, "null pointer write", stmt->data.set_stmt.op_span);
                LLVMValueRef pptr = LLVMBuildInBoundsGEP2(ctx->builder, ctx->i8_ty, dst, &poff, 1, "set.vpptr");
                ir_emit_memcpy_typed(ctx, pptr, pay_al, ptmp, pay_al, pay_t->size);
                ir_emit_lifetime_end(ctx, ptmp, pay_t->size);
                LLVMValueRef st_tag = LLVMBuildStore(ctx->builder, LLVMConstInt(tag_ty, vc->tag_value, 0), dst);
                LLVMSetAlignment(st_tag, ir_align_u(tag_t->align));
                flush_expr_lifetimes_to(fg, expr_lt_mark);
                return;
            }
        }
        LLVMValueRef val = lower_expr(fg, rhs);
        if (val == NULL || ctx->has_error) {
            fg->expr_lifetime_count = expr_lt_mark;
            return;
        }
        emit_debug_null_check(fg, stmt->data.set_stmt.lhs, dst, "null pointer write", stmt->data.set_stmt.op_span);
        store_val_into_slot(fg, ptid, val, dst, ir_align_u(pt->align));
        flush_expr_lifetimes_to(fg, expr_lt_mark);
        return;
    }

    case SEMANTIC_STMT_IF: {
        bool const_cond = false;
        if (ir_expr_const_bool(stmt->data.if_stmt.condition, &const_cond)) {
            if (const_cond) {
                lower_stmt(fg, stmt->data.if_stmt.then_block);
            } else if (stmt->data.if_stmt.else_branch != NULL) {
                lower_stmt(fg, stmt->data.if_stmt.else_branch);
            }
            return;
        }
        size_t expr_lt_mark = fg->expr_lifetime_count;
        LLVMValueRef cond_b = lower_expr(fg, stmt->data.if_stmt.condition);
        if (cond_b == NULL || ctx->has_error) {
            fg->expr_lifetime_count = expr_lt_mark;
            return;
        }
        LLVMValueRef cond = LLVMBuildICmp(ctx->builder, LLVMIntNE, cond_b, LLVMConstInt(ctx->i8_ty, 0, 0), "if.c");
        flush_expr_lifetimes_to(fg, expr_lt_mark);

        LLVMBasicBlockRef then_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "if.then");
        LLVMBasicBlockRef else_bb = stmt->data.if_stmt.else_branch != NULL
                                        ? LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "if.else")
                                        : NULL;
        LLVMBasicBlockRef end_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "if.end");

        LLVMValueRef br_if = LLVMBuildCondBr(ctx->builder, cond, then_bb, else_bb != NULL ? else_bb : end_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, then_bb);
        lower_stmt(fg, stmt->data.if_stmt.then_block);
        bool then_falls = !block_is_terminated(ctx);
        if (then_falls) LLVMBuildBr(ctx->builder, end_bb);
        bool then_traps = false;
        if (!then_falls) {
            LLVMBasicBlockRef cur_then = LLVMGetInsertBlock(ctx->builder);
            LLVMValueRef tterm = cur_then != NULL ? LLVMGetBasicBlockTerminator(cur_then) : NULL;
            if (cur_then == then_bb && tterm != NULL && LLVMGetInstructionOpcode(tterm) == LLVMUnreachable) {
                then_traps = true;
            }
        }

        bool else_falls = (else_bb == NULL);
        bool else_traps = false;
        if (else_bb != NULL) {
            LLVMPositionBuilderAtEnd(ctx->builder, else_bb);
            lower_stmt(fg, stmt->data.if_stmt.else_branch);
            else_falls = !block_is_terminated(ctx);
            if (else_falls) LLVMBuildBr(ctx->builder, end_bb);
            if (!else_falls) {
                LLVMBasicBlockRef cur_else = LLVMGetInsertBlock(ctx->builder);
                LLVMValueRef eterm = cur_else != NULL ? LLVMGetBasicBlockTerminator(cur_else) : NULL;
                if (cur_else == else_bb && eterm != NULL && LLVMGetInstructionOpcode(eterm) == LLVMUnreachable) {
                    else_traps = true;
                }
            }
        }

        if (then_traps && !else_traps) {
            ir_mark_branch_unlikely(ctx, br_if);
        } else if (else_traps && !then_traps) {
            ir_mark_branch_likely(ctx, br_if);
        }

        if (then_falls || else_falls) {
            LLVMPositionBuilderAtEnd(ctx->builder, end_bb);
        } else {
            LLVMDeleteBasicBlock(end_bb);
        }
        return;
    }

    case SEMANTIC_STMT_MATCH: {
        size_t expr_lt_mark = fg->expr_lifetime_count;
        const SemanticExpr *scrut_expr = stmt->data.match_stmt.scrutinee;
        LLVMValueRef base = lower_expr(fg, scrut_expr);
        if (base == NULL || ctx->has_error) {
            fg->expr_lifetime_count = expr_lt_mark;
            return;
        }
        size_t scrut_lt_count = fg->expr_lifetime_count - expr_lt_mark;
        IrLifetimeSlot *scrut_lts = NULL;
        if (scrut_lt_count > 0) {
            scrut_lts = (IrLifetimeSlot *)ae_arena_calloc(
                ctx->scratch_arena, scrut_lt_count, sizeof(IrLifetimeSlot)
            );
            memcpy(scrut_lts, fg->expr_lifetimes + expr_lt_mark, scrut_lt_count * sizeof(IrLifetimeSlot));
            fg->expr_lifetime_count = expr_lt_mark;
        }

        bool is_ref = stmt->data.match_stmt.is_ref_projection;
        SemanticTypeId vtid = scrut_expr->type_id;
        if (is_ref) {
            emit_debug_null_check(fg, scrut_expr, base, "null pointer match", scrut_expr->span);
            vtid = ctx->program->types.data[vtid].data.ref_info.pointee_type_id;
        }
        const SemanticType *vt = &ctx->program->types.data[vtid];
        const SemanticType *tag_t = &ctx->program->types.data[vt->data.variant_info.tag_type_id];
        LLVMTypeRef tag_ty = ir_get_llvm_type(ctx, vt->data.variant_info.tag_type_id);
        bool v_is_mem = ir_is_mem_agg(ctx, vtid);

        LLVMValueRef tag = NULL;
        if (is_ref || v_is_mem) {
            tag = LLVMBuildLoad2(ctx->builder, tag_ty, base, "match.tag");
            LLVMSetAlignment(tag, ir_align_u(tag_t->align));
        } else {
            tag = LLVMBuildExtractValue(ctx->builder, base, 0, "match.tag");
        }

        size_t arm_count = stmt->data.match_stmt.arms.count;
        LLVMBasicBlockRef *arm_bbs = (LLVMBasicBlockRef *)ae_arena_calloc(
            ctx->scratch_arena, arm_count, sizeof(LLVMBasicBlockRef)
        );
        uint32_t total_switch_cases = 0;
        for (size_t i = 0; i < arm_count; ++i) {
            arm_bbs[i] = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "match.arm");
            total_switch_cases += stmt->data.match_stmt.arms.data[i].case_count;
        }
        LLVMBasicBlockRef else_bb = (stmt->data.match_stmt.else_block != NULL)
                                        ? LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "match.else")
                                        : NULL;
        LLVMBasicBlockRef unreach_bb = (else_bb == NULL)
                                           ? LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "match.unreach")
                                           : NULL;
        LLVMBasicBlockRef end_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fg->llvm_fn, "match.end");

        LLVMValueRef sw = LLVMBuildSwitch(
            ctx->builder, tag, (else_bb != NULL) ? else_bb : unreach_bb, total_switch_cases
        );
        for (size_t i = 0; i < arm_count; ++i) {
            const SemanticMatchArm *arm = &stmt->data.match_stmt.arms.data[i];
            for (uint32_t c = 0; c < arm->case_count; ++c) {
                uint32_t cidx = arm->case_indices[c];
                uint64_t tval = vt->data.variant_info.cases.data[cidx].tag_value;
                LLVMAddCase(sw, LLVMConstInt(tag_ty, tval, 0), arm_bbs[i]);
            }
        }

        bool any_falls = false;
        for (size_t i = 0; i < arm_count; ++i) {
            LLVMPositionBuilderAtEnd(ctx->builder, arm_bbs[i]);
            lower_match_arm_body(fg, &stmt->data.match_stmt.arms.data[i], base, vtid, is_ref, scrut_lts, scrut_lt_count);
            if (!block_is_terminated(ctx)) {
                any_falls = true;
                LLVMBuildBr(ctx->builder, end_bb);
            }
        }

        if (else_bb != NULL) {
            LLVMPositionBuilderAtEnd(ctx->builder, else_bb);
            emit_expr_lifetime_slice_ends(fg, scrut_lts, scrut_lt_count);
            lower_block(fg, stmt->data.match_stmt.else_block, false, NULL, NULL);
            if (!block_is_terminated(ctx)) {
                any_falls = true;
                LLVMBuildBr(ctx->builder, end_bb);
            }
        } else {
            LLVMPositionBuilderAtEnd(ctx->builder, unreach_bb);
            LLVMBuildUnreachable(ctx->builder);
        }

        if (any_falls) {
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
        ir_debug_set_location(ctx, fg->cur_di_scope, fg->sem_fn->source, stmt->data.while_stmt.condition->span);
        size_t expr_lt_mark = fg->expr_lifetime_count;
        LLVMValueRef cond_b = lower_expr(fg, stmt->data.while_stmt.condition);
        if (cond_b == NULL || ctx->has_error) {
            fg->expr_lifetime_count = expr_lt_mark;
            return;
        }
        LLVMValueRef cond = LLVMBuildICmp(ctx->builder, LLVMIntNE, cond_b, LLVMConstInt(ctx->i8_ty, 0, 0), "while.c");
        flush_expr_lifetimes_to(fg, expr_lt_mark);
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
                size_t saved_lt = fg->local_lifetime_count;
                emit_defers_down_to(fg, sc->defer_start);
                emit_local_lifetimes_down_to(fg, sc->local_lifetime_start);
                fg->local_lifetime_count = saved_lt;
                if (!block_is_terminated(ctx)) {
                    ir_debug_set_location(ctx, fg->cur_di_scope, fg->sem_fn->source, stmt->span);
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
        size_t expr_lt_mark = fg->expr_lifetime_count;
        const SemanticType *fn_ft = &ctx->program->types.data[fg->sem_fn->signature_type_id];
        bool can_direct_sret = fg->sig->has_sret &&
                               stmt->data.return_stmt.value != NULL &&
                               ir_is_mem_agg(ctx, fg->sig->ret.orig_tid) &&
                               fn_ft->data.func_info.call_conv == SEMANTIC_CALL_CONV_DEFAULT;
        LLVMValueRef rval = NULL;
        bool ret_is_zeroed = false;
        bool ret_is_uninit = false;
        if (stmt->data.return_stmt.value != NULL) {
            ret_is_zeroed = is_direct_zeroed_expr(stmt->data.return_stmt.value);
            ret_is_uninit = is_uninit_expr(stmt->data.return_stmt.value);
            if (can_direct_sret) {
                lower_expr_into(fg, stmt->data.return_stmt.value, fg->sret_ptr, fg->sig->ret.align);
                if (block_is_terminated(ctx) || ctx->has_error) {
                    fg->expr_lifetime_count = expr_lt_mark;
                    return;
                }
            } else if (!(fg->sig->has_sret && (ret_is_zeroed || ret_is_uninit))) {
                rval = lower_expr(fg, stmt->data.return_stmt.value);
                if (rval == NULL || ctx->has_error) {
                    fg->expr_lifetime_count = expr_lt_mark;
                    return;
                }
            }
        }
        /* Unwind all active defers across the entire function BEFORE ending any local lifetimes. */
        size_t saved_lt = fg->local_lifetime_count;
        emit_defers_down_to(fg, 0);
        if (block_is_terminated(ctx)) {
            fg->local_lifetime_count = saved_lt;
            fg->expr_lifetime_count = expr_lt_mark;
            return;
        }
        ir_debug_set_location(ctx, fg->cur_di_scope, fg->sem_fn->source, stmt->span);

        if (fg->sig->ret.kind == IR_ABI_ARG_IGNORE) {
            flush_expr_lifetimes_to(fg, expr_lt_mark);
            emit_local_lifetimes_down_to(fg, 0);
            fg->local_lifetime_count = saved_lt;
            LLVMBuildRetVoid(ctx->builder);
        } else if (fg->sig->has_sret) {
            if (!can_direct_sret) {
                if (ret_is_zeroed) {
                    const SemanticType *rt = &ctx->program->types.data[fg->sig->ret.orig_tid];
                    LLVMBuildMemSet(
                        ctx->builder, fg->sret_ptr,
                        LLVMConstInt(ctx->i8_ty, 0, 0),
                        LLVMConstInt(ctx->usize_ty, rt->size, 0),
                        fg->sig->ret.align
                    );
                } else if (!ret_is_uninit) {
                    store_val_into_slot(fg, fg->sig->ret.orig_tid, rval, fg->sret_ptr, fg->sig->ret.align);
                }
            }
            flush_expr_lifetimes_to(fg, expr_lt_mark);
            emit_local_lifetimes_down_to(fg, 0);
            fg->local_lifetime_count = saved_lt;
            LLVMBuildRetVoid(ctx->builder);
        } else if (ret_is_zeroed && fg->sig->ret.kind == IR_ABI_ARG_DIRECT &&
                   fg->sig->ret.coerced_ty != fg->sig->ret.orig_ty) {
            flush_expr_lifetimes_to(fg, expr_lt_mark);
            emit_local_lifetimes_down_to(fg, 0);
            fg->local_lifetime_count = saved_lt;
            LLVMBuildRet(ctx->builder, LLVMConstNull(fg->sig->ret.coerced_ty));
        } else if (ret_is_uninit && fg->sig->ret.kind == IR_ABI_ARG_DIRECT &&
                   fg->sig->ret.coerced_ty != fg->sig->ret.orig_ty) {
            flush_expr_lifetimes_to(fg, expr_lt_mark);
            emit_local_lifetimes_down_to(fg, 0);
            fg->local_lifetime_count = saved_lt;
            LLVMBuildRet(ctx->builder, LLVMGetPoison(fg->sig->ret.coerced_ty));
        } else if (ir_is_mem_agg(ctx, fg->sig->ret.orig_tid)) {
            /* Direct large aggregate return (e.g. AArch64 24B/32B HFA) */
            LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, fg->sig->ret.coerced_ty, rval, "ret.hfa");
            LLVMSetAlignment(ld, fg->sig->ret.align);
            flush_expr_lifetimes_to(fg, expr_lt_mark);
            emit_local_lifetimes_down_to(fg, 0);
            fg->local_lifetime_count = saved_lt;
            LLVMBuildRet(ctx->builder, ld);
        } else {
            LLVMValueRef packed = ir_abi_pack_value(ctx, fg->llvm_fn, &fg->sig->ret, rval);
            flush_expr_lifetimes_to(fg, expr_lt_mark);
            emit_local_lifetimes_down_to(fg, 0);
            fg->local_lifetime_count = saved_lt;
            LLVMBuildRet(ctx->builder, packed);
        }
        return;
    }

    case SEMANTIC_STMT_EXPR: {
        size_t expr_lt_mark = fg->expr_lifetime_count;
        (void)lower_expr(fg, stmt->data.expr_stmt.expression);
        flush_expr_lifetimes_to(fg, expr_lt_mark);
        return;
    }
    }
}

/* ========================================================================= */
/* Function declarations, definitions & @entry wrapper                       */
/* ========================================================================= */
static void apply_func_opt_attrs(IrContext *ctx, LLVMValueRef lfn, const SemanticFunction *fn) {
    if (fn->is_cold) {
        unsigned k_cold = LLVMGetEnumAttributeKindForName("cold", 4);
        if (k_cold != 0u) {
            LLVMAddAttributeAtIndex(
                lfn, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_cold, 0)
            );
        }
    }
    if (fn->is_noinline) {
        unsigned k_noinline = LLVMGetEnumAttributeKindForName("noinline", 8);
        if (k_noinline != 0u) {
            LLVMAddAttributeAtIndex(
                lfn, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_noinline, 0)
            );
        }
    }
}

bool ir_declare_functions(IrContext *ctx) {
    if (ctx->skip_all_decls) return true;
    size_t fcnt = ctx->program->functions.count;
    if (fcnt == 0) return true;
    ctx->functions = (LLVMValueRef *)ae_arena_calloc(ctx->scratch_arena, fcnt, sizeof(LLVMValueRef));

    for (size_t i = 0; i < fcnt; ++i) {
        if (!ir_fn_is_reachable(ctx, (SemanticFunctionId)i)) continue;
        const SemanticFunction *fn = &ctx->program->functions.data[i];
        const IrAbiFnSig *sig = ir_abi_get_fn_sig(ctx, fn->signature_type_id);
        if (sig == NULL) return false;

        bool is_def = (fn->linkage == SEMANTIC_LINKAGE_INTRINSIC) ||
                      (fn->body != NULL && ir_project_is_local(ctx, fn->project_id));
        bool is_guaranteed_noreturn = (fn->return_kind == SEMANTIC_RETURN_NEVER) &&
                                      (fn->body != NULL || fn->linkage == SEMANTIC_LINKAGE_INTRINSIC);
        char *lname = ir_abi_llvm_func_name(ctx, fn->link_name, sig);

        LLVMValueRef existing = LLVMGetNamedFunction(ctx->module, lname);
        if (existing != NULL) {
            if (!is_def) {
                bool is_windows = (ctx->program->target.target.os == SEMANTIC_OS_WINDOWS);
                if (is_windows && fn->linkage == SEMANTIC_LINKAGE_IMPORT_DYNAMIC &&
                    LLVMCountBasicBlocks(existing) == 0u) {
                    LLVMSetDLLStorageClass(existing, LLVMDLLImportStorageClass);
                }
                apply_func_opt_attrs(ctx, existing, fn);
                ctx->functions[i] = existing;
                continue;
            }
            /* Local definition takes precedence over an earlier @import declaration of the same C symbol.
             * Always replace an empty prior declaration so stale ABI/calling-conv attributes from the
             * @import (e.g. zeroext vs signext, missing byval/sret/noreturn, cdecl vs stdcall) never
             * leak onto the real definition under opaque pointers. */
            LLVMValueRef lfn = existing;
            if (LLVMCountBasicBlocks(existing) == 0u) {
                lfn = LLVMAddFunction(ctx->module, "", sig->llvm_fn_type);
                LLVMReplaceAllUsesWith(existing, lfn);
                LLVMDeleteFunction(existing);
                LLVMSetValueName2(lfn, lname, strlen(lname));
                for (size_t k = 0; k < i; ++k) {
                    if (ctx->functions[k] == existing) ctx->functions[k] = lfn;
                }
                ir_abi_apply_fn_attrs(ctx, lfn, sig, is_guaranteed_noreturn);
            }
            if (fn->is_runtime_hook && ir_is_split_module(ctx) &&
                ctx->program->target.target.os == SEMANTIC_OS_WINDOWS) {
                LLVMSetLinkage(lfn, LLVMExternalLinkage);
                LLVMSetVisibility(lfn, LLVMDefaultVisibility);
                LLVMSetDLLStorageClass(lfn, LLVMDefaultStorageClass);
            } else {
                ir_apply_linkage_and_vis(ctx, lfn, fn->linkage, fn->is_entry_project, true);
            }
            apply_func_opt_attrs(ctx, lfn, fn);
            ir_add_fn_unwind_attrs(ctx, lfn);
            ctx->functions[i] = lfn;
            continue;
        }

        LLVMValueRef lfn = LLVMAddFunction(ctx->module, lname, sig->llvm_fn_type);
        ir_abi_apply_fn_attrs(ctx, lfn, sig, is_guaranteed_noreturn);
        if (fn->is_runtime_hook && is_def && ir_is_split_module(ctx) &&
            ctx->program->target.target.os == SEMANTIC_OS_WINDOWS) {
            LLVMSetLinkage(lfn, LLVMExternalLinkage);
            LLVMSetVisibility(lfn, LLVMDefaultVisibility);
            LLVMSetDLLStorageClass(lfn, LLVMDefaultStorageClass);
        } else {
            ir_apply_linkage_and_vis(ctx, lfn, fn->linkage, fn->is_entry_project, is_def);
        }
        apply_func_opt_attrs(ctx, lfn, fn);
        if (is_def) {
            ir_add_fn_unwind_attrs(ctx, lfn);
        }
        ctx->functions[i] = lfn;
    }
    return true;
}

bool ir_lower_functions(IrContext *ctx) {
    if (ctx->skip_all_decls) return true;
    size_t fcnt = ctx->program->functions.count;
    for (size_t i = 0; i < fcnt; ++i) {
        if (!ir_fn_is_reachable(ctx, (SemanticFunctionId)i)) continue;
        const SemanticFunction *fn = &ctx->program->functions.data[i];
        LLVMValueRef lfn = ctx->functions[i];

        if (fn->linkage == SEMANTIC_LINKAGE_INTRINSIC) {
            ir_debug_clear_location(ctx);
            if (!ir_lower_intrinsic_function(ctx, fn, lfn)) return false;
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

        fg.di_subprogram = ir_debug_begin_function(ctx, fn, lfn, &fg.di_file);
        fg.cur_di_scope = fg.di_subprogram;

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
            bool di_is_alloca_or_byval = false;
            bool di_is_indirect = false;
            if (ir_is_mem_agg(ctx, pinfo->orig_tid)) {
                if (pinfo->kind == IR_ABI_ARG_BYVAL) {
                    fg.local_vals[p] = pval;
                    di_is_alloca_or_byval = true;
                } else if (pinfo->kind == IR_ABI_ARG_INDIRECT) {
                    fg.local_vals[p] = pval;
                    di_is_indirect = true;
                } else {
                    /* Direct large aggregate param (e.g. AArch64 24B/32B HFA) */
                    LLVMValueRef hslot = ir_abi_create_entry_alloca(
                        ctx, lfn, pinfo->orig_ty, pinfo->align, "param.hfa"
                    );
                    LLVMValueRef st = LLVMBuildStore(ctx->builder, pval, hslot);
                    LLVMSetAlignment(st, pinfo->align);
                    fg.local_vals[p] = hslot;
                    di_is_alloca_or_byval = true;
                }
            } else if (pinfo->kind == IR_ABI_ARG_BYVAL || pinfo->kind == IR_ABI_ARG_INDIRECT) {
                LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, pinfo->orig_ty, pval, "param.ld");
                LLVMSetAlignment(ld, pinfo->align);
                fg.local_vals[p] = ld;
            } else {
                fg.local_vals[p] = ir_abi_unpack_value(ctx, lfn, pinfo, pval);
            }
            if (p < fg.local_count) {
                ir_debug_declare_param(
                    ctx, fg.di_subprogram, fg.di_file, fn->source,
                    &fn->locals.data[p], (unsigned)(p + 1u),
                    fg.local_vals[p], di_is_alloca_or_byval, di_is_indirect
                );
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
                ir_debug_set_location(ctx, fg.cur_di_scope, fn->source, fn->body_end_span);
                ir_emit_trap_with_reason(
                    ctx, fn->source, fn->qualified_name,
                    "never function fell through", fn->body_end_span
                );
            }
            fg.defer_count = 0;
            fg.scope_count = 0;
        } else {
            lower_block(&fg, fn->body, false, NULL, NULL);
            if (!block_is_terminated(ctx) && !ctx->has_error) {
                ir_debug_set_location(ctx, fg.cur_di_scope, fn->source, fn->body_end_span);
                if (fn->return_kind == SEMANTIC_RETURN_NONE) {
                    LLVMBuildRetVoid(ctx->builder);
                } else {
                    /* Defensive unreachable for value-returning functions that passed return completeness */
                    LLVMBuildUnreachable(ctx->builder);
                }
            }
        }

        ir_debug_clear_location(ctx);
        if (ctx->has_error) return false;
    }
    return true;
}
