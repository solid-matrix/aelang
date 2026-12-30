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

static void add_fn_nounwind(IrContext *ctx, LLVMValueRef fn) {
    unsigned k_nw = LLVMGetEnumAttributeKindForName("nounwind", 8);
    if (k_nw != 0u) {
        LLVMAddAttributeAtIndex(
            fn, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
            LLVMCreateEnumAttribute(ctx->llvm_ctx, k_nw, 0)
        );
    }
}

static void add_call_nounwind(IrContext *ctx, LLVMValueRef call_inst) {
    unsigned k_nw = LLVMGetEnumAttributeKindForName("nounwind", 8);
    if (k_nw != 0u) {
        LLVMAddCallSiteAttribute(
            call_inst, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
            LLVMCreateEnumAttribute(ctx->llvm_ctx, k_nw, 0)
        );
    }
}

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
    add_fn_nounwind(ctx, ctx->trap_fn);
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
        buf, sizeof(buf), "%.*s[%zu,%zu]: %s",
        (int)qualified_name.length,
        qualified_name.data ? (const char *)qualified_name.data : "",
        loc.line, loc.column,
        reason
    );
    size_t len = (n > 0) ? ((size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1u) : 0u;
    StringView msg_sv = {(const uint8_t *)buf, len};
    LLVMValueRef str_ptr = ir_get_or_create_string_global(ctx, msg_sv);
    LLVMValueRef args[2] = {str_ptr, LLVMConstInt(ctx->usize_ty, (uint64_t)len, 0)};
    LLVMBuildCall2(ctx->builder, ctx->trap_fn_ty, ctx->trap_fn, args, 2, "");
    LLVMBuildUnreachable(ctx->builder);
}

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
    LLVMBuildCondBr(ctx->builder, is_null, trap_bb, ok_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, trap_bb);
    ir_debug_set_location(ctx, fg->cur_di_scope, fg->sem_fn->source, op_span);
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
            if (is_direct_zeroed_expr(aexpr) &&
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
            emit_trap_with_reason(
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
        bool dst_agg = ir_is_mem_agg(ctx, dst_tid);
        bool src_agg = ir_is_mem_agg(ctx, src_tid);
        if (dst_agg) {
            unsigned al = ir_align_u(st->align > dt->align ? st->align : dt->align);
            LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, dst_ty, al, "bc.agg");
            push_expr_lifetime(fg, slot, dt->size);
            if (is_direct_zeroed_expr(expr->data.builtin.operand)) {
                LLVMBuildMemSet(
                    ctx->builder, slot, LLVMConstInt(ctx->i8_ty, 0, 0),
                    LLVMConstInt(ctx->usize_ty, dt->size, 0), al
                );
            } else if (src_agg) {
                emit_memcpy_typed(ctx, slot, al, src, ir_align_u(st->align), dt->size);
            } else {
                LLVMValueRef sto = LLVMBuildStore(ctx->builder, src, slot);
                LLVMSetAlignment(sto, ir_align_u(st->align));
            }
            return slot;
        }
        if (src_agg) {
            if (is_direct_zeroed_expr(expr->data.builtin.operand)) {
                return LLVMConstNull(dst_ty);
            }
            unsigned al = ir_align_u(st->align < dt->align ? st->align : dt->align);
            LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, dst_ty, src, "bc.agg2val");
            LLVMSetAlignment(ld, al);
            return ld;
        }
        if (src_ty == dst_ty) return src;
        if (is_direct_zeroed_expr(expr->data.builtin.operand)) {
            return LLVMConstNull(dst_ty);
        }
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
            emit_debug_null_check(fg, expr->data.unary.operand, opv, "null pointer dereference", expr->data.unary.op_span);
            SemanticTypeId ptid = ot->data.ref_info.pointee_type_id;
            const SemanticType *pt = &ctx->program->types.data[ptid];
            if (ir_is_mem_agg(ctx, ptid)) {
                unsigned al = ir_align_u(pt->align);
                LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, ir_get_llvm_type(ctx, ptid), al, "deref.agg");
                push_expr_lifetime(fg, slot, pt->size);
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
                push_expr_lifetime(fg, slot, ft->size);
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
        ir_emit_lifetime_start(ctx, slot, rt->size);
        LLVMValueRef st = LLVMBuildStore(ctx->builder, base, slot);
        LLVMSetAlignment(st, ir_align_u(rt->align));
        LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, ir_get_llvm_type(ctx, expr->type_id), slot, "union.field");
        LLVMSetAlignment(ld, ir_align_u(ft->align));
        ir_emit_lifetime_end(ctx, slot, rt->size);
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
            LLVMBuildCondBr(ctx->builder, oob, trap_bb, ok_bb);

            LLVMPositionBuilderAtEnd(ctx->builder, trap_bb);
            emit_trap_with_reason(ctx, fg->sem_fn->source, fg->sem_fn->qualified_name,
                                  "index out of bounds", expr->data.index_expr.op_span);

            LLVMPositionBuilderAtEnd(ctx->builder, ok_bb);
        }
        if (is_ref) {
            return LLVMBuildGEP2(ctx->builder, ety, base, &idx, 1, "idx.proj");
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
        LLVMValueRef ep = LLVMBuildGEP2(ctx->builder, ety, arr_ptr, &idx, 1, "arr.elem.ptr");
        if (ir_is_mem_agg(ctx, etid)) {
            unsigned eal = ir_align_u(et->align);
            LLVMValueRef eslot = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, ety, eal, "arr.elem.agg");
            push_expr_lifetime(fg, eslot, et->size);
            emit_memcpy_typed(ctx, eslot, eal, ep, eal, et->size);
            if (arr_is_tmp) ir_emit_lifetime_end(ctx, arr_ptr, at->size);
            return eslot;
        }
        LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, ety, ep, "arr.elem");
        LLVMSetAlignment(ld, ir_align_u(et->align));
        if (arr_is_tmp) ir_emit_lifetime_end(ctx, arr_ptr, at->size);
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
        if (!v_is_mem && ctx->variant_info[vtid].is_direct_payload) {
            return LLVMBuildExtractValue(
                ctx->builder, base, ctx->variant_info[vtid].payload_index, "var.payload"
            );
        }
        LLVMValueRef vptr = base;
        bool v_is_tmp = false;
        if (!v_is_mem) {
            vptr = ir_abi_create_entry_alloca(ctx, fg->llvm_fn, ir_get_llvm_type(ctx, vtid), ir_align_u(vt->align), "var.tmp");
            ir_emit_lifetime_start(ctx, vptr, vt->size);
            v_is_tmp = true;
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
            push_expr_lifetime(fg, pslot, pt->size);
            emit_memcpy_typed(ctx, pslot, pal, pptr, pal, pt->size);
            if (v_is_tmp) ir_emit_lifetime_end(ctx, vptr, vt->size);
            return pslot;
        }
        LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, ir_get_llvm_type(ctx, vc->payload_type_id), pptr, "var.payload");
        LLVMSetAlignment(ld, ir_align_u(pt->align));
        if (v_is_tmp) ir_emit_lifetime_end(ctx, vptr, vt->size);
        return ld;
    }

    case SEMANTIC_EXPR_COMPOSITE: {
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
                LLVMValueRef pptr = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, slot, &poff, 1, "var.pptr");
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
        emit_debug_null_check(fg, expr->data.unary.operand, opv, "null pointer dereference", expr->data.unary.op_span);
        emit_memcpy_typed(ctx, dst_ptr, dal, opv, tal, t->size);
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
            emit_memcpy_typed(ctx, dst_ptr, dal, src_ptr, tal, t->size);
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
                    fptr = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, dst_ptr, &off_v, 1, "comp.fld");
                }
                unsigned fal = ir_align_u(ft->align);
                if (is_direct_zeroed_expr(item_expr)) {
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
                LLVMValueRef eptr = LLVMBuildGEP2(ctx->builder, ety, dst_ptr, &idx_v, 1, "comp.elem");
                if (is_direct_zeroed_expr(item_expr)) {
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
            if (is_direct_zeroed_expr(item_expr)) {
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
                LLVMValueRef pptr = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, dst_ptr, &poff, 1, "var.pptr");
                const SemanticType *pt = &ctx->program->types.data[vc->payload_type_id];
                unsigned pal = ir_align_u(pt->align);
                if (is_direct_zeroed_expr(item_expr)) {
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
        emit_memcpy_typed(ctx, dst_ptr, dal, src_ptr, tal, t->size);
    }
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
            if (init == NULL) {
                /* @var_uninit(T): start lifetime at declaration point, no initial store */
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
        LLVMValueRef val = lower_expr(fg, stmt->data.set_stmt.rhs);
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
        if (stmt->data.return_stmt.value != NULL) {
            ret_is_zeroed = is_direct_zeroed_expr(stmt->data.return_stmt.value);
            if (can_direct_sret) {
                lower_expr_into(fg, stmt->data.return_stmt.value, fg->sret_ptr, fg->sig->ret.align);
                if (block_is_terminated(ctx) || ctx->has_error) {
                    fg->expr_lifetime_count = expr_lt_mark;
                    return;
                }
            } else if (!(fg->sig->has_sret && ret_is_zeroed)) {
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
                } else {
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
    emit_trap_with_reason(ctx, fn->source, fn->qualified_name, reason, fn->span);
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
    emit_trap_with_reason(ctx, fn->source, fn->qualified_name, reason, fn->span);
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

static bool lower_simd_intrinsic(
    IrContext *ctx,
    const SemanticFunction *fn,
    LLVMValueRef llvm_fn
) {
    const SemanticIntrinsicInfo *info = &fn->intrinsic;
    const SemanticType *vt = &ctx->program->types.data[info->target_type_id];
    const SemanticType *et = &ctx->program->types.data[vt->data.simd_info.element_type_id];
    uint32_t lanes = vt->data.simd_info.lane_count;
    LLVMTypeRef vec_ty = ir_get_llvm_type(ctx, info->target_type_id);
    LLVMTypeRef elem_int_ty = simd_lane_int_ty(ctx, et->size);
    LLVMTypeRef mask_ty = LLVMVectorType(elem_int_ty, lanes);
    bool is_flt = ir_type_is_float(et->kind);
    bool is_sgn = ir_type_is_signed_int(et->kind);
    unsigned elem_bits = (unsigned)(et->size * 8u);
    const SemanticType *ft = &ctx->program->types.data[fn->signature_type_id];

    switch (info->kind) {
    /* ===================================================================== */
    /* Simd$[T, N] intrinsics                                                */
    /* ===================================================================== */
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
        LLVMValueRef ptr = LLVMGetParam(llvm_fn, 0);
        simd_emit_debug_null_check(ctx, llvm_fn, fn, ptr, "null pointer dereference in Simd::store");
        LLVMValueRef st = LLVMBuildStore(ctx->builder, LLVMGetParam(llvm_fn, 1), ptr);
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
        simd_emit_bounds_check(ctx, llvm_fn, fn, sh, elem_bits, "simd shift amount out of bounds");
        LLVMValueRef sh_e = sh;
        unsigned ptr_bits = (unsigned)ctx->program->target.pointer_size * 8u;
        if (elem_bits < ptr_bits) sh_e = LLVMBuildTrunc(ctx->builder, sh, elem_int_ty, "sh.tr");
        else if (elem_bits > ptr_bits) sh_e = LLVMBuildZExt(ctx->builder, sh, elem_int_ty, "sh.ext");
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
        LLVMValueRef hi_ptr = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, buf, &off16, 1, "swz.hi");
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
            LLVMValueRef ep = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, buf, &z_i, 1, "swz.ep");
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

    case SEMANTIC_INTRINSIC_SIMD_CAST: {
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

    /* ===================================================================== */
    /* SimdMask$[T, N] intrinsics                                            */
    /* ===================================================================== */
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

    case SEMANTIC_INTRINSIC_MUL_HIGH: {
        LLVMTypeRef tty = ir_get_llvm_type(ctx, info->target_type_id);
        unsigned bits = LLVMGetIntTypeWidth(tty);
        LLVMTypeRef wide_ty = LLVMIntTypeInContext(ctx->llvm_ctx, bits * 2u);
        LLVMValueRef lhs = LLVMBuildZExt(ctx->builder, LLVMGetParam(llvm_fn, 0), wide_ty, "mulhi.l");
        LLVMValueRef rhs = LLVMBuildZExt(ctx->builder, LLVMGetParam(llvm_fn, 1), wide_ty, "mulhi.r");
        LLVMValueRef prod = LLVMBuildMul(ctx->builder, lhs, rhs, "mulhi.prod");
        LLVMValueRef hi = LLVMBuildLShr(ctx->builder, prod, LLVMConstInt(wide_ty, (uint64_t)bits, 0), "mulhi.hi");
        LLVMValueRef res = LLVMBuildTrunc(ctx->builder, hi, tty, "mulhi.res");
        LLVMBuildRet(ctx->builder, res);
        return true;
    }

    case SEMANTIC_INTRINSIC_SQRT: {
        LLVMValueRef p0 = LLVMGetParam(llvm_fn, 0);
        if (ctx->has_hw_sqrt) {
            LLVMTypeRef tty = ir_get_llvm_type(ctx, info->target_type_id);
            unsigned iid = LLVMLookupIntrinsicID("llvm.sqrt", 9);
            LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &tty, 1);
            LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &tty, 1);
            LLVMValueRef res = LLVMBuildCall2(ctx->builder, ifn_ty, ifn, &p0, 1, "sqrt");
            LLVMBuildRet(ctx->builder, res);
            return true;
        }
        SemanticFunctionId fb_fid = info->fallback_func_id;
        const SemanticFunction *fb_sem = &ctx->program->functions.data[fb_fid];
        const IrAbiFnSig *fb_sig = ir_abi_get_fn_sig(ctx, fb_sem->signature_type_id);
        LLVMValueRef res = LLVMBuildCall2(ctx->builder, fb_sig->llvm_fn_type, ctx->functions[fb_fid], &p0, 1, "sqrt.soft");
        ir_abi_apply_call_attrs(ctx, res, fb_sig, false);
        LLVMBuildRet(ctx->builder, res);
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
        LLVMValueRef args[3] = {LLVMGetParam(llvm_fn, 0), LLVMGetParam(llvm_fn, 1), LLVMGetParam(llvm_fn, 2)};
        if (ctx->has_fma) {
            LLVMTypeRef tty = ir_get_llvm_type(ctx, info->target_type_id);
            unsigned iid = LLVMLookupIntrinsicID("llvm.fma", 8);
            LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &tty, 1);
            LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &tty, 1);
            LLVMBuildRet(ctx->builder, LLVMBuildCall2(ctx->builder, ifn_ty, ifn, args, 3, "fma"));
            return true;
        }
        SemanticFunctionId fb_fid = info->fallback_func_id;
        const SemanticFunction *fb_sem = &ctx->program->functions.data[fb_fid];
        const IrAbiFnSig *fb_sig = ir_abi_get_fn_sig(ctx, fb_sem->signature_type_id);
        LLVMValueRef res = LLVMBuildCall2(ctx->builder, fb_sig->llvm_fn_type, ctx->functions[fb_fid], args, 3, "fma.soft");
        ir_abi_apply_call_attrs(ctx, res, fb_sig, false);
        LLVMBuildRet(ctx->builder, res);
        return true;
    }

    case SEMANTIC_INTRINSIC_FLOOR:
    case SEMANTIC_INTRINSIC_CEIL:
    case SEMANTIC_INTRINSIC_TRUNC:
    case SEMANTIC_INTRINSIC_ROUND_EVEN: {
        LLVMValueRef p0 = LLVMGetParam(llvm_fn, 0);
        if (ctx->has_hw_round) {
            LLVMTypeRef tty = ir_get_llvm_type(ctx, info->target_type_id);
            const char *iname = "llvm.floor";
            if (info->kind == SEMANTIC_INTRINSIC_CEIL) iname = "llvm.ceil";
            else if (info->kind == SEMANTIC_INTRINSIC_TRUNC) iname = "llvm.trunc";
            else if (info->kind == SEMANTIC_INTRINSIC_ROUND_EVEN) iname = "llvm.roundeven";
            unsigned iid = LLVMLookupIntrinsicID(iname, strlen(iname));
            LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(ctx->module, iid, &tty, 1);
            LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(ctx->llvm_ctx, iid, &tty, 1);
            LLVMBuildRet(ctx->builder, LLVMBuildCall2(ctx->builder, ifn_ty, ifn, &p0, 1, "frnd"));
            return true;
        }
        SemanticFunctionId fb_fid = info->fallback_func_id;
        const SemanticFunction *fb_sem = &ctx->program->functions.data[fb_fid];
        const IrAbiFnSig *fb_sig = ir_abi_get_fn_sig(ctx, fb_sem->signature_type_id);
        LLVMValueRef res = LLVMBuildCall2(ctx->builder, fb_sig->llvm_fn_type, ctx->functions[fb_fid], &p0, 1, "frnd.soft");
        ir_abi_apply_call_attrs(ctx, res, fb_sig, false);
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
            return lower_simd_intrinsic(ctx, fn, llvm_fn);
        }
        break;
    }

    ir_emit_error(ctx, IR_ERROR_UNKNOWN_INTRINSIC, fn->source, fn->span, "unhandled SemanticIntrinsicKind");
    return false;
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
                apply_func_opt_attrs(ctx, existing, fn);
                ctx->functions[i] = existing;
                continue;
            }
            /* Local definition takes precedence over an earlier @import declaration of the same C symbol */
            LLVMValueRef lfn = existing;
            if (LLVMGlobalGetValueType(existing) != sig->llvm_fn_type) {
                lfn = LLVMAddFunction(ctx->module, "", sig->llvm_fn_type);
                LLVMReplaceAllUsesWith(existing, lfn);
                LLVMDeleteFunction(existing);
                LLVMSetValueName2(lfn, lname, strlen(lname));
                for (size_t k = 0; k < i; ++k) {
                    if (ctx->functions[k] == existing) ctx->functions[k] = lfn;
                }
                ir_abi_apply_fn_attrs(ctx, lfn, sig, is_guaranteed_noreturn);
            }
            apply_func_linkage_and_vis(ctx, lfn, fn->linkage, fn->is_entry_project, true);
            apply_func_opt_attrs(ctx, lfn, fn);
            ctx->functions[i] = lfn;
            continue;
        }

        LLVMValueRef lfn = LLVMAddFunction(ctx->module, lname, sig->llvm_fn_type);
        ir_abi_apply_fn_attrs(ctx, lfn, sig, is_guaranteed_noreturn);
        apply_func_linkage_and_vis(ctx, lfn, fn->linkage, fn->is_entry_project, is_def);
        apply_func_opt_attrs(ctx, lfn, fn);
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

static void set_rt_hook_visibility(IrContext *ctx, LLVMValueRef gv_or_fn) {
    bool is_windows = (ctx->program->target.target.os == SEMANTIC_OS_WINDOWS);
    if (!ir_is_split_module(ctx)) {
        LLVMSetLinkage(gv_or_fn, LLVMInternalLinkage);
        LLVMSetVisibility(gv_or_fn, LLVMDefaultVisibility);
        LLVMSetDLLStorageClass(gv_or_fn, LLVMDefaultStorageClass);
    } else {
        LLVMSetLinkage(gv_or_fn, LLVMExternalLinkage);
        LLVMSetVisibility(gv_or_fn, is_windows ? LLVMDefaultVisibility : LLVMHiddenVisibility);
        LLVMSetDLLStorageClass(gv_or_fn, LLVMDefaultStorageClass);
    }
}

static LLVMValueRef get_or_define_rt_global(
    IrContext *ctx,
    const char *name,
    LLVMTypeRef ty,
    LLVMValueRef init_val,
    unsigned align
) {
    LLVMValueRef g = LLVMGetNamedGlobal(ctx->module, name);
    if (g != NULL && LLVMGlobalGetValueType(g) != ty) {
        LLVMValueRef fresh = LLVMAddGlobal(ctx->module, ty, "");
        LLVMReplaceAllUsesWith(g, fresh);
        LLVMDeleteGlobal(g);
        LLVMSetValueName2(fresh, name, strlen(name));
        g = fresh;
    }
    if (g == NULL) {
        g = LLVMAddGlobal(ctx->module, ty, name);
    }
    if (LLVMGetInitializer(g) == NULL) {
        LLVMSetInitializer(g, init_val);
    }
    LLVMSetGlobalConstant(g, 0);
    LLVMSetAlignment(g, align);
    set_rt_hook_visibility(ctx, g);
    return g;
}

static void ensure_rt_arg_globals(IrContext *ctx, LLVMValueRef *out_argc, LLVMValueRef *out_argv) {
    LLVMValueRef argc_g = get_or_define_rt_global(
        ctx, "__ae_argc", ctx->i32_ty, LLVMConstInt(ctx->i32_ty, 0, 0), 4u
    );
    LLVMValueRef argv_g = get_or_define_rt_global(
        ctx, "__ae_argv", ctx->ptr_ty, LLVMConstPointerNull(ctx->ptr_ty),
        (unsigned)ctx->program->target.pointer_align
    );
    if (out_argc != NULL) *out_argc = argc_g;
    if (out_argv != NULL) *out_argv = argv_g;
}

static void emit_rt_store_main_args(IrContext *ctx, LLVMValueRef main_fn) {
    LLVMValueRef argc_g = NULL;
    LLVMValueRef argv_g = NULL;
    ensure_rt_arg_globals(ctx, &argc_g, &argv_g);
    LLVMValueRef st_argc = LLVMBuildStore(ctx->builder, LLVMGetParam(main_fn, 0), argc_g);
    LLVMSetAlignment(st_argc, 4u);
    LLVMValueRef st_argv = LLVMBuildStore(ctx->builder, LLVMGetParam(main_fn, 1), argv_g);
    LLVMSetAlignment(st_argv, (unsigned)ctx->program->target.pointer_align);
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
    add_fn_nounwind(ctx, main_fn);

    LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "entry");
    LLVMPositionBuilderAtEnd(ctx->builder, entry);
    emit_rt_store_main_args(ctx, main_fn);

    const IrAbiFnSig *esig = ir_abi_get_fn_sig(ctx, efn->signature_type_id);
    LLVMValueRef call_inst = LLVMBuildCall2(
        ctx->builder, esig->llvm_fn_type, ctx->functions[efn->id], NULL, 0, ""
    );
    ir_abi_apply_call_attrs(ctx, call_inst, esig, efn->return_kind == SEMANTIC_RETURN_NEVER && efn->body != NULL);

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
    add_fn_nounwind(ctx, fn);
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
    LLVMValueRef owner_fn,
    LLVMValueRef write_fn,
    LLVMTypeRef write_ty,
    LLVMValueRef errno_fn,
    LLVMTypeRef errno_ty,
    LLVMValueRef fd_val,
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

    LLVMBasicBlockRef init_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, owner_fn, n_init);
    LLVMBasicBlockRef hdr_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, owner_fn, n_hdr);
    LLVMBasicBlockRef body_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, owner_fn, n_body);
    LLVMBasicBlockRef adv_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, owner_fn, n_adv);
    LLVMBasicBlockRef nonpos_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, owner_fn, n_nonpos);
    LLVMBasicBlockRef eintr_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, owner_fn, n_eintr);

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
    LLVMValueRef wargs[3] = {fd_val, cur_ptr, rem};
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

/* Internal target-native raw write helper: void @__ae_rt_write_raw(i32 fd_kind, ptr buf, usize len)
 * fd_kind == 1 -> stdout, fd_kind == 2 -> stderr. Safe with null/empty buffer. */
static LLVMValueRef get_or_emit_rt_write_raw(IrContext *ctx, LLVMTypeRef *out_ty) {
    LLVMTypeRef params[3] = {ctx->i32_ty, ctx->ptr_ty, ctx->usize_ty};
    LLVMTypeRef fn_ty = LLVMFunctionType(ctx->void_ty, params, 3, 0);
    if (out_ty != NULL) *out_ty = fn_ty;

    LLVMValueRef existing = LLVMGetNamedFunction(ctx->module, "__ae_rt_write_raw");
    if (existing != NULL && LLVMCountBasicBlocks(existing) > 0u) {
        return existing;
    }

    LLVMValueRef fn = existing != NULL ? existing : LLVMAddFunction(ctx->module, "__ae_rt_write_raw", fn_ty);
    LLVMSetLinkage(fn, LLVMInternalLinkage);
    LLVMSetFunctionCallConv(fn, LLVMCCallConv);
    add_fn_nounwind(ctx, fn);

    LLVMValueRef fd_kind = LLVMGetParam(fn, 0);
    LLVMValueRef buf_ptr = LLVMGetParam(fn, 1);
    LLVMValueRef buf_len = LLVMGetParam(fn, 2);
    LLVMSetValueName2(fd_kind, "fd_kind", 7);
    LLVMSetValueName2(buf_ptr, "buf_ptr", 7);
    LLVMSetValueName2(buf_len, "buf_len", 7);

    SemanticTarget target = ctx->program->target.target;
    if (target.os == SEMANTIC_OS_WINDOWS) {
        unsigned winapi_cc = (target.arch == SEMANTIC_ARCH_X86) ? LLVMX86StdcallCallConv : LLVMCCallConv;

        LLVMTypeRef gsh_params[1] = {ctx->i32_ty};
        LLVMTypeRef gsh_ty = LLVMFunctionType(ctx->ptr_ty, gsh_params, 1, 0);
        LLVMValueRef gsh_fn = get_or_declare_rt_extern(ctx, "GetStdHandle", gsh_ty, winapi_cc, true, false);

        LLVMTypeRef wf_params[5] = {ctx->ptr_ty, ctx->ptr_ty, ctx->i32_ty, ctx->ptr_ty, ctx->ptr_ty};
        LLVMTypeRef wf_ty = LLVMFunctionType(ctx->i32_ty, wf_params, 5, 0);
        LLVMValueRef wf_fn = get_or_declare_rt_extern(ctx, "WriteFile", wf_ty, winapi_cc, true, false);

        LLVMBasicBlockRef entry_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "entry");
        LLVMBasicBlockRef handle_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "handle");
        LLVMBasicBlockRef loop_init_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "loop.init");
        LLVMBasicBlockRef loop_hdr_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "loop.hdr");
        LLVMBasicBlockRef loop_body_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "loop.body");
        LLVMBasicBlockRef ret_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "ret");

        LLVMPositionBuilderAtEnd(ctx->builder, entry_bb);
        LLVMValueRef wrote_slot = LLVMBuildAlloca(ctx->builder, ctx->i32_ty, "wrote");
        LLVMSetAlignment(wrote_slot, 4);
        LLVMValueRef is_null = LLVMBuildICmp(ctx->builder, LLVMIntEQ, buf_ptr, LLVMConstPointerNull(ctx->ptr_ty), "p.null");
        LLVMValueRef is_zero = LLVMBuildICmp(ctx->builder, LLVMIntEQ, buf_len, LLVMConstInt(ctx->usize_ty, 0, 0), "l.zero");
        LLVMValueRef skip = LLVMBuildOr(ctx->builder, is_null, is_zero, "skip");
        LLVMBuildCondBr(ctx->builder, skip, ret_bb, handle_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, handle_bb);
        /* STD_OUTPUT_HANDLE = -11, STD_ERROR_HANDLE = -12 */
        LLVMValueRef is_out = LLVMBuildICmp(ctx->builder, LLVMIntEQ, fd_kind, LLVMConstInt(ctx->i32_ty, 1, 0), "is_out");
        LLVMValueRef std_id = LLVMBuildSelect(
            ctx->builder,
            is_out,
            LLVMConstInt(ctx->i32_ty, (uint64_t)(uint32_t)-11, 0),
            LLVMConstInt(ctx->i32_ty, (uint64_t)(uint32_t)-12, 0),
            "std_id"
        );
        LLVMValueRef h = LLVMBuildCall2(ctx->builder, gsh_ty, gsh_fn, &std_id, 1, "h");
        LLVMSetInstructionCallConv(h, winapi_cc);
        LLVMValueRef h_null = LLVMBuildICmp(ctx->builder, LLVMIntEQ, h, LLVMConstPointerNull(ctx->ptr_ty), "h.null");
        LLVMValueRef inv_h = LLVMConstIntToPtr(LLVMConstAllOnes(ctx->usize_ty), ctx->ptr_ty);
        LLVMValueRef h_inv = LLVMBuildICmp(ctx->builder, LLVMIntEQ, h, inv_h, "h.inv");
        LLVMValueRef h_bad = LLVMBuildOr(ctx->builder, h_null, h_inv, "h.bad");
        LLVMBuildCondBr(ctx->builder, h_bad, ret_bb, loop_init_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, loop_init_bb);
        LLVMBuildBr(ctx->builder, loop_hdr_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, loop_hdr_bb);
        LLVMValueRef written_phi = LLVMBuildPhi(ctx->builder, ctx->usize_ty, "written");
        LLVMValueRef more = LLVMBuildICmp(ctx->builder, LLVMIntULT, written_phi, buf_len, "more");
        LLVMBuildCondBr(ctx->builder, more, loop_body_bb, ret_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, loop_body_bb);
        LLVMValueRef rem = LLVMBuildSub(ctx->builder, buf_len, written_phi, "rem");
        LLVMValueRef max_chunk = LLVMConstInt(ctx->usize_ty, 0x7FFFFFFFu, 0);
        LLVMValueRef too_big = LLVMBuildICmp(ctx->builder, LLVMIntUGT, rem, max_chunk, "too_big");
        LLVMValueRef chunk_u = LLVMBuildSelect(ctx->builder, too_big, max_chunk, rem, "chunk.u");
        LLVMValueRef chunk_i32 = LLVMBuildTruncOrBitCast(ctx->builder, chunk_u, ctx->i32_ty, "chunk");

        LLVMValueRef st0 = LLVMBuildStore(ctx->builder, LLVMConstInt(ctx->i32_ty, 0, 0), wrote_slot);
        LLVMSetAlignment(st0, 4);
        LLVMValueRef cur_ptr = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, buf_ptr, &written_phi, 1, "cur");
        LLVMValueRef wf_args[5] = {h, cur_ptr, chunk_i32, wrote_slot, LLVMConstPointerNull(ctx->ptr_ty)};
        LLVMValueRef wf_ok = LLVMBuildCall2(ctx->builder, wf_ty, wf_fn, wf_args, 5, "wf.ok");
        LLVMSetInstructionCallConv(wf_ok, winapi_cc);

        LLVMValueRef wrote_val = LLVMBuildLoad2(ctx->builder, ctx->i32_ty, wrote_slot, "wrote.v");
        LLVMSetAlignment(wrote_val, 4);
        LLVMValueRef ok_z = LLVMBuildICmp(ctx->builder, LLVMIntEQ, wf_ok, LLVMConstInt(ctx->i32_ty, 0, 0), "ok.z");
        LLVMValueRef wr_z = LLVMBuildICmp(ctx->builder, LLVMIntEQ, wrote_val, LLVMConstInt(ctx->i32_ty, 0, 0), "wr.z");
        LLVMValueRef stop = LLVMBuildOr(ctx->builder, ok_z, wr_z, "stop");
        LLVMValueRef wrote_u = LLVMBuildZExtOrBitCast(ctx->builder, wrote_val, ctx->usize_ty, "wrote.u");
        LLVMValueRef written_next = LLVMBuildAdd(ctx->builder, written_phi, wrote_u, "written.next");
        LLVMBuildCondBr(ctx->builder, stop, ret_bb, loop_hdr_bb);

        LLVMValueRef phi_vals[2] = {LLVMConstInt(ctx->usize_ty, 0, 0), written_next};
        LLVMBasicBlockRef phi_bbs[2] = {loop_init_bb, loop_body_bb};
        LLVMAddIncoming(written_phi, phi_vals, phi_bbs, 2);

        LLVMPositionBuilderAtEnd(ctx->builder, ret_bb);
        LLVMBuildRetVoid(ctx->builder);
    } else {
        LLVMTypeRef write_params[3] = {ctx->i32_ty, ctx->ptr_ty, ctx->usize_ty};
        LLVMTypeRef write_ty = LLVMFunctionType(ctx->usize_ty, write_params, 3, 0);
        LLVMValueRef write_fn = get_or_declare_rt_extern(ctx, "write", write_ty, LLVMCCallConv, false, false);

        const char *errno_sym = (target.os == SEMANTIC_OS_MACOS) ? "__error" : "__errno_location";
        LLVMTypeRef errno_ty = LLVMFunctionType(ctx->ptr_ty, NULL, 0, 0);
        LLVMValueRef errno_fn = get_or_declare_rt_extern(ctx, errno_sym, errno_ty, LLVMCCallConv, false, false);

        LLVMBasicBlockRef entry_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "entry");
        LLVMBasicBlockRef do_write_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "do_write");
        LLVMBasicBlockRef ret_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "ret");

        LLVMPositionBuilderAtEnd(ctx->builder, entry_bb);
        LLVMValueRef is_null = LLVMBuildICmp(ctx->builder, LLVMIntEQ, buf_ptr, LLVMConstPointerNull(ctx->ptr_ty), "p.null");
        LLVMValueRef is_zero = LLVMBuildICmp(ctx->builder, LLVMIntEQ, buf_len, LLVMConstInt(ctx->usize_ty, 0, 0), "l.zero");
        LLVMValueRef skip = LLVMBuildOr(ctx->builder, is_null, is_zero, "skip");
        LLVMBuildCondBr(ctx->builder, skip, ret_bb, do_write_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, do_write_bb);
        emit_posix_write_all_blocks(ctx, fn, write_fn, write_ty, errno_fn, errno_ty, fd_kind, buf_ptr, buf_len, ret_bb, "w");

        LLVMPositionBuilderAtEnd(ctx->builder, ret_bb);
        LLVMBuildRetVoid(ctx->builder);
    }
    return fn;
}

/* Internal target-native immediate termination helper: void @__ae_rt_terminate(i32 code) noreturn */
static LLVMValueRef get_or_emit_rt_terminate(IrContext *ctx, LLVMTypeRef *out_ty) {
    LLVMTypeRef params[1] = {ctx->i32_ty};
    LLVMTypeRef fn_ty = LLVMFunctionType(ctx->void_ty, params, 1, 0);
    if (out_ty != NULL) *out_ty = fn_ty;

    LLVMValueRef existing = LLVMGetNamedFunction(ctx->module, "__ae_rt_terminate");
    if (existing != NULL && LLVMCountBasicBlocks(existing) > 0u) {
        return existing;
    }

    LLVMValueRef fn = existing != NULL ? existing : LLVMAddFunction(ctx->module, "__ae_rt_terminate", fn_ty);
    LLVMSetLinkage(fn, LLVMInternalLinkage);
    LLVMSetFunctionCallConv(fn, LLVMCCallConv);
    add_fn_nounwind(ctx, fn);
    unsigned k_nr = LLVMGetEnumAttributeKindForName("noreturn", 8);
    if (k_nr != 0u) {
        LLVMAddAttributeAtIndex(
            fn, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
            LLVMCreateEnumAttribute(ctx->llvm_ctx, k_nr, 0)
        );
    }

    LLVMValueRef code_val = LLVMGetParam(fn, 0);
    LLVMSetValueName2(code_val, "code", 4);

    SemanticTarget target = ctx->program->target.target;
    if (target.os == SEMANTIC_OS_WINDOWS) {
        unsigned winapi_cc = (target.arch == SEMANTIC_ARCH_X86) ? LLVMX86StdcallCallConv : LLVMCCallConv;

        LLVMTypeRef gcp_ty = LLVMFunctionType(ctx->ptr_ty, NULL, 0, 0);
        LLVMValueRef gcp_fn = get_or_declare_rt_extern(ctx, "GetCurrentProcess", gcp_ty, winapi_cc, true, false);

        LLVMTypeRef tp_params[2] = {ctx->ptr_ty, ctx->i32_ty};
        LLVMTypeRef tp_ty = LLVMFunctionType(ctx->i32_ty, tp_params, 2, 0);
        LLVMValueRef tp_fn = get_or_declare_rt_extern(ctx, "TerminateProcess", tp_ty, winapi_cc, true, false);

        LLVMBasicBlockRef entry_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "entry");
        LLVMBasicBlockRef halt_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "halt");

        LLVMPositionBuilderAtEnd(ctx->builder, entry_bb);
        LLVMValueRef cur_proc = LLVMBuildCall2(ctx->builder, gcp_ty, gcp_fn, NULL, 0, "cur_proc");
        LLVMSetInstructionCallConv(cur_proc, winapi_cc);
        LLVMValueRef tp_args[2] = {cur_proc, code_val};
        LLVMValueRef tp_call = LLVMBuildCall2(ctx->builder, tp_ty, tp_fn, tp_args, 2, "");
        LLVMSetInstructionCallConv(tp_call, winapi_cc);
        LLVMBuildBr(ctx->builder, halt_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, halt_bb);
        LLVMBuildBr(ctx->builder, halt_bb);
    } else {
        LLVMTypeRef exit_params[1] = {ctx->i32_ty};
        LLVMTypeRef exit_ty = LLVMFunctionType(ctx->void_ty, exit_params, 1, 0);
        LLVMValueRef exit_fn = get_or_declare_rt_extern(ctx, "_exit", exit_ty, LLVMCCallConv, false, true);

        LLVMBasicBlockRef entry_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "entry");
        LLVMPositionBuilderAtEnd(ctx->builder, entry_bb);
        LLVMValueRef ex_call = LLVMBuildCall2(ctx->builder, exit_ty, exit_fn, &code_val, 1, "");
        LLVMSetInstructionCallConv(ex_call, LLVMCCallConv);
        LLVMBuildUnreachable(ctx->builder);
    }
    return fn;
}

bool ir_emit_trap_runtime(IrContext *ctx) {
    if (!ctx->options->emit_trap_runtime) {
        return true;
    }

    ensure_rt_arg_globals(ctx, NULL, NULL);
    ensure_trap_decl(ctx);
    LLVMValueRef fn = ctx->trap_fn;
    if (LLVMCountBasicBlocks(fn) > 0u) {
        return true;
    }

    set_rt_hook_visibility(ctx, fn);

    LLVMValueRef msg_ptr = LLVMGetParam(fn, 0);
    LLVMValueRef msg_len = LLVMGetParam(fn, 1);
    LLVMSetValueName2(msg_ptr, "msg_ptr", 7);
    LLVMSetValueName2(msg_len, "msg_len", 7);

    LLVMTypeRef write_raw_ty = NULL;
    LLVMValueRef write_raw_fn = get_or_emit_rt_write_raw(ctx, &write_raw_ty);
    LLVMTypeRef term_ty = NULL;
    LLVMValueRef term_fn = get_or_emit_rt_terminate(ctx, &term_ty);

    StringView nl_sv = {(const uint8_t *)"\n", 1u};
    LLVMValueRef nl_ptr = ir_get_or_create_string_global(ctx, nl_sv);

    LLVMBasicBlockRef entry_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "entry");
    LLVMPositionBuilderAtEnd(ctx->builder, entry_bb);

    LLVMValueRef fd2 = LLVMConstInt(ctx->i32_ty, 2, 0);
    LLVMValueRef w1[3] = {fd2, msg_ptr, msg_len};
    LLVMValueRef c1 = LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, w1, 3, "");
    LLVMSetInstructionCallConv(c1, LLVMCCallConv);

    LLVMValueRef w2[3] = {fd2, nl_ptr, LLVMConstInt(ctx->usize_ty, 1, 0)};
    LLVMValueRef c2 = LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, w2, 3, "");
    LLVMSetInstructionCallConv(c2, LLVMCCallConv);

    LLVMValueRef code134 = LLVMConstInt(ctx->i32_ty, 134u, 0);
    LLVMValueRef ct = LLVMBuildCall2(ctx->builder, term_ty, term_fn, &code134, 1, "");
    LLVMSetInstructionCallConv(ct, LLVMCCallConv);
    LLVMBuildUnreachable(ctx->builder);
    return true;
}

/* ========================================================================= */
/* Target-native test runtime hooks & test runner main() (zero os dep)       */
/* ========================================================================= */
static LLVMValueRef emit_test_parse_u32_helper(IrContext *ctx, LLVMTypeRef *out_ty) {
    LLVMTypeRef params[1] = {ctx->ptr_ty};
    LLVMTypeRef fn_ty = LLVMFunctionType(ctx->i32_ty, params, 1, 0);
    *out_ty = fn_ty;

    LLVMValueRef fn = LLVMAddFunction(ctx->module, "__ae_test_parse_u32", fn_ty);
    LLVMSetLinkage(fn, LLVMInternalLinkage);
    LLVMSetFunctionCallConv(fn, LLVMCCallConv);
    add_fn_nounwind(ctx, fn);

    LLVMValueRef s_ptr = LLVMGetParam(fn, 0);
    LLVMBasicBlockRef entry_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "entry");
    LLVMBasicBlockRef first_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "first");
    LLVMBasicBlockRef loop_hdr_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "loop.hdr");
    LLVMBasicBlockRef digit_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "digit");
    LLVMBasicBlockRef ok_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "ok");
    LLVMBasicBlockRef bad_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "bad");

    LLVMPositionBuilderAtEnd(ctx->builder, entry_bb);
    LLVMValueRef s_null = LLVMBuildICmp(ctx->builder, LLVMIntEQ, s_ptr, LLVMConstPointerNull(ctx->ptr_ty), "s.null");
    LLVMBuildCondBr(ctx->builder, s_null, bad_bb, first_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, first_bb);
    LLVMValueRef c0 = LLVMBuildLoad2(ctx->builder, ctx->i8_ty, s_ptr, "c0");
    LLVMSetAlignment(c0, 1);
    LLVMValueRef c0_zero = LLVMBuildICmp(ctx->builder, LLVMIntEQ, c0, LLVMConstInt(ctx->i8_ty, 0, 0), "c0.z");
    LLVMBuildCondBr(ctx->builder, c0_zero, bad_bb, loop_hdr_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, loop_hdr_bb);
    LLVMValueRef idx_phi = LLVMBuildPhi(ctx->builder, ctx->usize_ty, "i");
    LLVMValueRef acc_phi = LLVMBuildPhi(ctx->builder, ctx->i32_ty, "acc");
    LLVMValueRef p = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, s_ptr, &idx_phi, 1, "p");
    LLVMValueRef ch = LLVMBuildLoad2(ctx->builder, ctx->i8_ty, p, "ch");
    LLVMSetAlignment(ch, 1);
    LLVMValueRef is_nul = LLVMBuildICmp(ctx->builder, LLVMIntEQ, ch, LLVMConstInt(ctx->i8_ty, 0, 0), "is_nul");
    LLVMBuildCondBr(ctx->builder, is_nul, ok_bb, digit_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, digit_bb);
    LLVMValueRef sub = LLVMBuildSub(ctx->builder, ch, LLVMConstInt(ctx->i8_ty, '0', 0), "sub");
    LLVMValueRef valid_d = LLVMBuildICmp(ctx->builder, LLVMIntULE, sub, LLVMConstInt(ctx->i8_ty, 9, 0), "valid_d");
    LLVMValueRef not_ovf = LLVMBuildICmp(ctx->builder, LLVMIntSLE, acc_phi, LLVMConstInt(ctx->i32_ty, 200000000, 0), "not_ovf");
    LLVMValueRef step_ok = LLVMBuildAnd(ctx->builder, valid_d, not_ovf, "step_ok");
    LLVMValueRef d32 = LLVMBuildZExt(ctx->builder, sub, ctx->i32_ty, "d32");
    LLVMValueRef mul = LLVMBuildMul(ctx->builder, acc_phi, LLVMConstInt(ctx->i32_ty, 10, 0), "mul");
    LLVMValueRef acc_next = LLVMBuildAdd(ctx->builder, mul, d32, "acc.next");
    LLVMValueRef idx_next = LLVMBuildAdd(ctx->builder, idx_phi, LLVMConstInt(ctx->usize_ty, 1, 0), "i.next");
    LLVMBuildCondBr(ctx->builder, step_ok, loop_hdr_bb, bad_bb);

    LLVMValueRef i_vals[2] = {LLVMConstInt(ctx->usize_ty, 0, 0), idx_next};
    LLVMBasicBlockRef i_bbs[2] = {first_bb, digit_bb};
    LLVMAddIncoming(idx_phi, i_vals, i_bbs, 2);

    LLVMValueRef a_vals[2] = {LLVMConstInt(ctx->i32_ty, 0, 0), acc_next};
    LLVMBasicBlockRef a_bbs[2] = {first_bb, digit_bb};
    LLVMAddIncoming(acc_phi, a_vals, a_bbs, 2);

    LLVMPositionBuilderAtEnd(ctx->builder, ok_bb);
    LLVMBuildRet(ctx->builder, acc_phi);

    LLVMPositionBuilderAtEnd(ctx->builder, bad_bb);
    LLVMBuildRet(ctx->builder, LLVMConstInt(ctx->i32_ty, (uint64_t)(uint32_t)-1, 0));

    return fn;
}

static LLVMValueRef emit_test_write_mark_helper(
    IrContext *ctx,
    LLVMValueRef write_raw_fn,
    LLVMTypeRef write_raw_ty,
    LLVMTypeRef *out_ty
) {
    LLVMTypeRef params[3] = {ctx->i32_ty, ctx->i32_ty, ctx->i32_ty};
    LLVMTypeRef fn_ty = LLVMFunctionType(ctx->void_ty, params, 3, 0);
    *out_ty = fn_ty;

    LLVMValueRef fn = LLVMAddFunction(ctx->module, "__ae_test_write_mark", fn_ty);
    LLVMSetLinkage(fn, LLVMInternalLinkage);
    LLVMSetFunctionCallConv(fn, LLVMCCallConv);
    add_fn_nounwind(ctx, fn);

    LLVMValueRef is_end = LLVMGetParam(fn, 0);
    LLVMValueRef idx_val = LLVMGetParam(fn, 1);
    LLVMValueRef status_val = LLVMGetParam(fn, 2);

    static const char kBeginPre[] = "\n__AE_TEST_MARK_BEGIN__ ";
    static const char kEndPre[]   = "\n__AE_TEST_MARK_END__ ";
    static const char kNl[]       = "\n";
    static const char kEndOk[]    = " 0\n";
    static const char kEndFail[]  = " 135\n";

    LLVMValueRef begin_pre = ir_get_or_create_string_global(ctx, (StringView){(const uint8_t *)kBeginPre, sizeof(kBeginPre) - 1u});
    LLVMValueRef end_pre   = ir_get_or_create_string_global(ctx, (StringView){(const uint8_t *)kEndPre, sizeof(kEndPre) - 1u});
    LLVMValueRef nl_str    = ir_get_or_create_string_global(ctx, (StringView){(const uint8_t *)kNl, sizeof(kNl) - 1u});
    LLVMValueRef ok_suf    = ir_get_or_create_string_global(ctx, (StringView){(const uint8_t *)kEndOk, sizeof(kEndOk) - 1u});
    LLVMValueRef fail_suf  = ir_get_or_create_string_global(ctx, (StringView){(const uint8_t *)kEndFail, sizeof(kEndFail) - 1u});

    LLVMBasicBlockRef entry_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "entry");
    LLVMBasicBlockRef fmt_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "fmt");
    LLVMBasicBlockRef emit_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "emit");

    LLVMPositionBuilderAtEnd(ctx->builder, entry_bb);
    LLVMTypeRef buf_ty = LLVMArrayType2(ctx->i8_ty, 16u);
    LLVMValueRef buf = LLVMBuildAlloca(ctx->builder, buf_ty, "digits");
    LLVMSetAlignment(buf, 1);
    LLVMBuildBr(ctx->builder, fmt_bb);

    /* Backward decimal format into digits[0..15] */
    LLVMPositionBuilderAtEnd(ctx->builder, fmt_bb);
    LLVMValueRef v_phi = LLVMBuildPhi(ctx->builder, ctx->i32_ty, "v");
    LLVMValueRef pos_phi = LLVMBuildPhi(ctx->builder, ctx->usize_ty, "pos");
    LLVMValueRef pos_dec = LLVMBuildSub(ctx->builder, pos_phi, LLVMConstInt(ctx->usize_ty, 1, 0), "pos.dec");
    LLVMValueRef rem10 = LLVMBuildURem(ctx->builder, v_phi, LLVMConstInt(ctx->i32_ty, 10, 0), "rem10");
    LLVMValueRef rem8 = LLVMBuildTrunc(ctx->builder, rem10, ctx->i8_ty, "rem8");
    LLVMValueRef ch = LLVMBuildAdd(ctx->builder, rem8, LLVMConstInt(ctx->i8_ty, '0', 0), "ch");
    LLVMValueRef slot = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, buf, &pos_dec, 1, "slot");
    LLVMValueRef st = LLVMBuildStore(ctx->builder, ch, slot);
    LLVMSetAlignment(st, 1);
    LLVMValueRef v_next = LLVMBuildUDiv(ctx->builder, v_phi, LLVMConstInt(ctx->i32_ty, 10, 0), "v.next");
    LLVMValueRef v_nz = LLVMBuildICmp(ctx->builder, LLVMIntNE, v_next, LLVMConstInt(ctx->i32_ty, 0, 0), "v.nz");
    LLVMBuildCondBr(ctx->builder, v_nz, fmt_bb, emit_bb);

    LLVMValueRef v_vals[2] = {idx_val, v_next};
    LLVMBasicBlockRef v_bbs[2] = {entry_bb, fmt_bb};
    LLVMAddIncoming(v_phi, v_vals, v_bbs, 2);

    LLVMValueRef p_vals[2] = {LLVMConstInt(ctx->usize_ty, 16, 0), pos_dec};
    LLVMBasicBlockRef p_bbs[2] = {entry_bb, fmt_bb};
    LLVMAddIncoming(pos_phi, p_vals, p_bbs, 2);

    LLVMPositionBuilderAtEnd(ctx->builder, emit_bb);
    LLVMValueRef digits_ptr = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, buf, &pos_dec, 1, "digits.p");
    LLVMValueRef digits_len = LLVMBuildSub(ctx->builder, LLVMConstInt(ctx->usize_ty, 16, 0), pos_dec, "digits.len");

    LLVMValueRef end_flag = LLVMBuildICmp(ctx->builder, LLVMIntNE, is_end, LLVMConstInt(ctx->i32_ty, 0, 0), "end_f");
    LLVMValueRef st_zero = LLVMBuildICmp(ctx->builder, LLVMIntEQ, status_val, LLVMConstInt(ctx->i32_ty, 0, 0), "st_z");

    LLVMValueRef pre_ptr = LLVMBuildSelect(ctx->builder, end_flag, end_pre, begin_pre, "pre.p");
    LLVMValueRef pre_len = LLVMBuildSelect(
        ctx->builder, end_flag,
        LLVMConstInt(ctx->usize_ty, sizeof(kEndPre) - 1u, 0),
        LLVMConstInt(ctx->usize_ty, sizeof(kBeginPre) - 1u, 0),
        "pre.l"
    );

    LLVMValueRef end_suf_p = LLVMBuildSelect(ctx->builder, st_zero, ok_suf, fail_suf, "esuf.p");
    LLVMValueRef end_suf_l = LLVMBuildSelect(
        ctx->builder, st_zero,
        LLVMConstInt(ctx->usize_ty, sizeof(kEndOk) - 1u, 0),
        LLVMConstInt(ctx->usize_ty, sizeof(kEndFail) - 1u, 0),
        "esuf.l"
    );
    LLVMValueRef suf_ptr = LLVMBuildSelect(ctx->builder, end_flag, end_suf_p, nl_str, "suf.p");
    LLVMValueRef suf_len = LLVMBuildSelect(ctx->builder, end_flag, end_suf_l, LLVMConstInt(ctx->usize_ty, 1, 0), "suf.l");

    /* Emit marker to BOTH stdout (fd=1) and stderr (fd=2) so parent attributes both streams accurately */
    for (unsigned fd = 1u; fd <= 2u; ++fd) {
        LLVMValueRef fd_v = LLVMConstInt(ctx->i32_ty, fd, 0);
        LLVMValueRef a1[3] = {fd_v, pre_ptr, pre_len};
        LLVMValueRef c1 = LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, a1, 3, "");
        LLVMSetInstructionCallConv(c1, LLVMCCallConv);
        LLVMValueRef a2[3] = {fd_v, digits_ptr, digits_len};
        LLVMValueRef c2 = LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, a2, 3, "");
        LLVMSetInstructionCallConv(c2, LLVMCCallConv);
        LLVMValueRef a3[3] = {fd_v, suf_ptr, suf_len};
        LLVMValueRef c3 = LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, a3, 3, "");
        LLVMSetInstructionCallConv(c3, LLVMCCallConv);
    }

    LLVMBuildRetVoid(ctx->builder);
    return fn;
}

static LLVMValueRef get_or_add_test_hook_fn(IrContext *ctx, const char *name, LLVMTypeRef fn_ty, bool is_noreturn) {
    LLVMValueRef existing = LLVMGetNamedFunction(ctx->module, name);
    LLVMValueRef fn = existing != NULL ? existing : LLVMAddFunction(ctx->module, name, fn_ty);
    set_rt_hook_visibility(ctx, fn);
    LLVMSetFunctionCallConv(fn, LLVMCCallConv);
    add_fn_nounwind(ctx, fn);
    if (is_noreturn) {
        unsigned k_nr = LLVMGetEnumAttributeKindForName("noreturn", 8);
        unsigned k_cold = LLVMGetEnumAttributeKindForName("cold", 4);
        if (k_nr != 0u) {
            LLVMAddAttributeAtIndex(
                fn, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_nr, 0)
            );
        }
        if (k_cold != 0u) {
            LLVMAddAttributeAtIndex(
                fn, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_cold, 0)
            );
        }
    }
    return fn;
}

bool ir_emit_test_runner(IrContext *ctx) {
    if (!ctx->options->emit_test_runner) {
        return true;
    }

    LLVMTypeRef write_raw_ty = NULL;
    LLVMValueRef write_raw_fn = get_or_emit_rt_write_raw(ctx, &write_raw_ty);
    LLVMTypeRef term_ty = NULL;
    LLVMValueRef term_fn = get_or_emit_rt_terminate(ctx, &term_ty);

    StringView nl_sv = {(const uint8_t *)"\n", 1u};
    LLVMValueRef nl_ptr = ir_get_or_create_string_global(ctx, nl_sv);

    /* Module-local test failure counter (reset before each test invocation) */
    LLVMValueRef fail_count_g = LLVMAddGlobal(ctx->module, ctx->i32_ty, "__ae_test_fail_count");
    LLVMSetLinkage(fail_count_g, LLVMInternalLinkage);
    LLVMSetInitializer(fail_count_g, LLVMConstInt(ctx->i32_ty, 0, 0));
    LLVMSetAlignment(fail_count_g, 4);

    LLVMTypeRef hook_params[2] = {ctx->ptr_ty, ctx->usize_ty};
    LLVMTypeRef hook_ty = LLVMFunctionType(ctx->void_ty, hook_params, 2, 0);

    /* 1. __ae_test_fail(ptr msg, usize len) */
    {
        LLVMValueRef fn = get_or_add_test_hook_fn(ctx, "__ae_test_fail", hook_ty, false);
        if (LLVMCountBasicBlocks(fn) == 0u) {
            LLVMValueRef msg_ptr = LLVMGetParam(fn, 0);
            LLVMValueRef msg_len = LLVMGetParam(fn, 1);
            LLVMBasicBlockRef bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "entry");
            LLVMPositionBuilderAtEnd(ctx->builder, bb);

            LLVMValueRef fd2 = LLVMConstInt(ctx->i32_ty, 2, 0);
            LLVMValueRef w1[3] = {fd2, msg_ptr, msg_len};
            LLVMValueRef c1 = LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, w1, 3, "");
            LLVMSetInstructionCallConv(c1, LLVMCCallConv);
            LLVMValueRef w2[3] = {fd2, nl_ptr, LLVMConstInt(ctx->usize_ty, 1, 0)};
            LLVMValueRef c2 = LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, w2, 3, "");
            LLVMSetInstructionCallConv(c2, LLVMCCallConv);

            LLVMValueRef rmw = LLVMBuildAtomicRMW(
                ctx->builder, LLVMAtomicRMWBinOpAdd, fail_count_g,
                LLVMConstInt(ctx->i32_ty, 1, 0), LLVMAtomicOrderingSequentiallyConsistent, 0
            );
            LLVMSetAlignment(rmw, 4);
            LLVMBuildRetVoid(ctx->builder);
        }
    }

    /* 2. __ae_test_abort(ptr msg, usize len) noreturn -> exit code 135 */
    {
        LLVMValueRef fn = get_or_add_test_hook_fn(ctx, "__ae_test_abort", hook_ty, true);
        if (LLVMCountBasicBlocks(fn) == 0u) {
            LLVMValueRef msg_ptr = LLVMGetParam(fn, 0);
            LLVMValueRef msg_len = LLVMGetParam(fn, 1);
            LLVMBasicBlockRef bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "entry");
            LLVMPositionBuilderAtEnd(ctx->builder, bb);

            LLVMValueRef fd2 = LLVMConstInt(ctx->i32_ty, 2, 0);
            LLVMValueRef w1[3] = {fd2, msg_ptr, msg_len};
            LLVMValueRef c1 = LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, w1, 3, "");
            LLVMSetInstructionCallConv(c1, LLVMCCallConv);
            LLVMValueRef w2[3] = {fd2, nl_ptr, LLVMConstInt(ctx->usize_ty, 1, 0)};
            LLVMValueRef c2 = LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, w2, 3, "");
            LLVMSetInstructionCallConv(c2, LLVMCCallConv);

            LLVMValueRef code135 = LLVMConstInt(ctx->i32_ty, 135u, 0);
            LLVMValueRef ct = LLVMBuildCall2(ctx->builder, term_ty, term_fn, &code135, 1, "");
            LLVMSetInstructionCallConv(ct, LLVMCCallConv);
            LLVMBuildUnreachable(ctx->builder);
        }
    }

    /* 3. __ae_test_log(ptr msg, usize len) -> stdout */
    {
        LLVMValueRef fn = get_or_add_test_hook_fn(ctx, "__ae_test_log", hook_ty, false);
        if (LLVMCountBasicBlocks(fn) == 0u) {
            LLVMValueRef msg_ptr = LLVMGetParam(fn, 0);
            LLVMValueRef msg_len = LLVMGetParam(fn, 1);
            LLVMBasicBlockRef bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "entry");
            LLVMPositionBuilderAtEnd(ctx->builder, bb);

            LLVMValueRef fd1 = LLVMConstInt(ctx->i32_ty, 1, 0);
            LLVMValueRef w1[3] = {fd1, msg_ptr, msg_len};
            LLVMValueRef c1 = LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, w1, 3, "");
            LLVMSetInstructionCallConv(c1, LLVMCCallConv);
            LLVMValueRef w2[3] = {fd1, nl_ptr, LLVMConstInt(ctx->usize_ty, 1, 0)};
            LLVMValueRef c2 = LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, w2, 3, "");
            LLVMSetInstructionCallConv(c2, LLVMCCallConv);
            LLVMBuildRetVoid(ctx->builder);
        }
    }

    /* 4. Dispatcher int main(int argc, char **argv) */
    LLVMTypeRef main_params[2] = {ctx->i32_ty, ctx->ptr_ty};
    LLVMTypeRef main_ty = LLVMFunctionType(ctx->i32_ty, main_params, 2, 0);
    LLVMValueRef main_fn = LLVMAddFunction(ctx->module, "main", main_ty);
    LLVMSetLinkage(main_fn, LLVMExternalLinkage);
    LLVMSetFunctionCallConv(main_fn, LLVMCCallConv);
    add_fn_nounwind(ctx, main_fn);

    size_t test_count = ctx->program->tests.count;
    if (test_count == 0u) {
        LLVMBasicBlockRef entry_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "entry");
        LLVMPositionBuilderAtEnd(ctx->builder, entry_bb);
        emit_rt_store_main_args(ctx, main_fn);
        LLVMBuildRet(ctx->builder, LLVMConstInt(ctx->i32_ty, 0, 0));
        return true;
    }

    /* Static tables: @__ae_test_fns[N] and @__ae_test_traps[N] */
    LLVMValueRef *fn_elems = (LLVMValueRef *)ae_arena_mallocn(ctx->scratch_arena, test_count, sizeof(LLVMValueRef));
    LLVMValueRef *trap_elems = (LLVMValueRef *)ae_arena_mallocn(ctx->scratch_arena, test_count, sizeof(LLVMValueRef));
    for (size_t i = 0; i < test_count; ++i) {
        const SemanticTestCase *tc = &ctx->program->tests.data[i];
        fn_elems[i] = ctx->functions[tc->function_id];
        trap_elems[i] = LLVMConstInt(ctx->i8_ty, tc->expect_trap ? 1u : 0u, 0);
    }

    LLVMTypeRef fns_arr_ty = LLVMArrayType2(ctx->ptr_ty, test_count);
    LLVMValueRef fns_global = LLVMAddGlobal(ctx->module, fns_arr_ty, "__ae_test_fns");
    LLVMSetLinkage(fns_global, LLVMInternalLinkage);
    LLVMSetGlobalConstant(fns_global, 1);
    LLVMSetInitializer(fns_global, LLVMConstArray2(ctx->ptr_ty, fn_elems, test_count));

    LLVMTypeRef traps_arr_ty = LLVMArrayType2(ctx->i8_ty, test_count);
    LLVMValueRef traps_global = LLVMAddGlobal(ctx->module, traps_arr_ty, "__ae_test_traps");
    LLVMSetLinkage(traps_global, LLVMInternalLinkage);
    LLVMSetGlobalConstant(traps_global, 1);
    LLVMSetInitializer(traps_global, LLVMConstArray2(ctx->i8_ty, trap_elems, test_count));

    LLVMTypeRef parse_ty = NULL;
    LLVMValueRef parse_fn = emit_test_parse_u32_helper(ctx, &parse_ty);
    LLVMTypeRef mark_ty = NULL;
    LLVMValueRef mark_fn = emit_test_write_mark_helper(ctx, write_raw_fn, write_raw_ty, &mark_ty);

    LLVMTypeRef test_fn_ty = LLVMFunctionType(ctx->void_ty, NULL, 0, 0);
    LLVMValueRef argc = LLVMGetParam(main_fn, 0);
    LLVMValueRef argv = LLVMGetParam(main_fn, 1);
    LLVMValueRef n_i32 = LLVMConstInt(ctx->i32_ty, (uint64_t)test_count, 0);

    LLVMBasicBlockRef entry_bb     = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "entry");
    LLVMBasicBlockRef check_opt_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "check_opt");
    LLVMBasicBlockRef check_mode_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "check_mode");
    LLVMBasicBlockRef one_bb       = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "mode_one");
    LLVMBasicBlockRef one_run_bb   = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "one_run");
    LLVMBasicBlockRef batch_init_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "batch_init");
    LLVMBasicBlockRef batch_hdr_bb  = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "batch_hdr");
    LLVMBasicBlockRef batch_body_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "batch_body");
    LLVMBasicBlockRef batch_run_bb  = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "batch_run");
    LLVMBasicBlockRef batch_done_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "batch_done");
    LLVMBasicBlockRef def_init_bb   = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "def_init");
    LLVMBasicBlockRef def_hdr_bb    = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "def_hdr");
    LLVMBasicBlockRef def_body_bb   = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "def_body");
    LLVMBasicBlockRef def_run_bb    = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "def_run");
    LLVMBasicBlockRef def_next_bb   = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "def_next");
    LLVMBasicBlockRef def_done_bb   = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "def_done");
    LLVMBasicBlockRef bad_arg_bb    = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "bad_arg");

    /* entry: store argc/argv, then if argc >= 3 -> check_opt else def_init */
    LLVMPositionBuilderAtEnd(ctx->builder, entry_bb);
    emit_rt_store_main_args(ctx, main_fn);
    LLVMValueRef any_fail_slot = LLVMBuildAlloca(ctx->builder, ctx->i32_ty, "any_fail");
    LLVMSetAlignment(any_fail_slot, 4);
    LLVMValueRef st_af0 = LLVMBuildStore(ctx->builder, LLVMConstInt(ctx->i32_ty, 0, 0), any_fail_slot);
    LLVMSetAlignment(st_af0, 4);
    LLVMValueRef has_args = LLVMBuildICmp(ctx->builder, LLVMIntSGE, argc, LLVMConstInt(ctx->i32_ty, 3, 0), "has_args");
    LLVMBuildCondBr(ctx->builder, has_args, check_opt_bb, def_init_bb);

    /* check_opt: load argv[1], verify a1 != null && a1[0] == '-' && a1[1] != 0 && a1[2] == 0 */
    LLVMPositionBuilderAtEnd(ctx->builder, check_opt_bb);
    LLVMValueRef idx1 = LLVMConstInt(ctx->usize_ty, 1, 0);
    LLVMValueRef a1_slot = LLVMBuildGEP2(ctx->builder, ctx->ptr_ty, argv, &idx1, 1, "a1.slot");
    LLVMValueRef a1 = LLVMBuildLoad2(ctx->builder, ctx->ptr_ty, a1_slot, "a1");
    LLVMSetAlignment(a1, (unsigned)ctx->program->target.pointer_align);
    LLVMValueRef a1_ok = LLVMBuildICmp(ctx->builder, LLVMIntNE, a1, LLVMConstPointerNull(ctx->ptr_ty), "a1.ok");
    LLVMBuildCondBr(ctx->builder, a1_ok, check_mode_bb, bad_arg_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, check_mode_bb);
    LLVMValueRef b0 = LLVMBuildLoad2(ctx->builder, ctx->i8_ty, a1, "b0");
    LLVMSetAlignment(b0, 1);
    LLVMValueRef off1 = LLVMConstInt(ctx->usize_ty, 1, 0);
    LLVMValueRef off2 = LLVMConstInt(ctx->usize_ty, 2, 0);
    LLVMValueRef p1 = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, a1, &off1, 1, "p1");
    LLVMValueRef p2 = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, a1, &off2, 1, "p2");
    LLVMValueRef b1 = LLVMBuildLoad2(ctx->builder, ctx->i8_ty, p1, "b1");
    LLVMSetAlignment(b1, 1);
    LLVMValueRef b2 = LLVMBuildLoad2(ctx->builder, ctx->i8_ty, p2, "b2");
    LLVMSetAlignment(b2, 1);

    LLVMValueRef is_dash = LLVMBuildICmp(ctx->builder, LLVMIntEQ, b0, LLVMConstInt(ctx->i8_ty, '-', 0), "is_dash");
    LLVMValueRef is_nul2 = LLVMBuildICmp(ctx->builder, LLVMIntEQ, b2, LLVMConstInt(ctx->i8_ty, 0, 0), "is_nul2");
    LLVMValueRef is_flag = LLVMBuildAnd(ctx->builder, is_dash, is_nul2, "is_flag");
    LLVMValueRef is_one_ch = LLVMBuildICmp(ctx->builder, LLVMIntEQ, b1, LLVMConstInt(ctx->i8_ty, '1', 0), "is_1");
    LLVMValueRef is_one = LLVMBuildAnd(ctx->builder, is_flag, is_one_ch, "mode.one");
    LLVMValueRef is_batch_ch = LLVMBuildICmp(ctx->builder, LLVMIntEQ, b1, LLVMConstInt(ctx->i8_ty, 'b', 0), "is_b");
    LLVMValueRef is_batch = LLVMBuildAnd(ctx->builder, is_flag, is_batch_ch, "mode.batch");

    LLVMBasicBlockRef check_batch_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "check_batch");
    LLVMBuildCondBr(ctx->builder, is_one, one_bb, check_batch_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, check_batch_bb);
    LLVMBuildCondBr(ctx->builder, is_batch, batch_init_bb, bad_arg_bb);

    /* mode_one: -1 <idx> (no markers, pristine stdout/stderr) */
    LLVMPositionBuilderAtEnd(ctx->builder, one_bb);
    LLVMValueRef idx2 = LLVMConstInt(ctx->usize_ty, 2, 0);
    LLVMValueRef a2_slot = LLVMBuildGEP2(ctx->builder, ctx->ptr_ty, argv, &idx2, 1, "a2.slot");
    LLVMValueRef a2 = LLVMBuildLoad2(ctx->builder, ctx->ptr_ty, a2_slot, "a2");
    LLVMSetAlignment(a2, (unsigned)ctx->program->target.pointer_align);
    LLVMValueRef one_idx = LLVMBuildCall2(ctx->builder, parse_ty, parse_fn, &a2, 1, "one.idx");
    LLVMSetInstructionCallConv(one_idx, LLVMCCallConv);
    LLVMValueRef one_ge0 = LLVMBuildICmp(ctx->builder, LLVMIntSGE, one_idx, LLVMConstInt(ctx->i32_ty, 0, 0), "one.ge0");
    LLVMValueRef one_ltN = LLVMBuildICmp(ctx->builder, LLVMIntSLT, one_idx, n_i32, "one.ltN");
    LLVMValueRef one_ok = LLVMBuildAnd(ctx->builder, one_ge0, one_ltN, "one.ok");
    LLVMBuildCondBr(ctx->builder, one_ok, one_run_bb, bad_arg_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, one_run_bb);
    LLVMValueRef st_fc0 = LLVMBuildStore(ctx->builder, LLVMConstInt(ctx->i32_ty, 0, 0), fail_count_g);
    LLVMSetAlignment(st_fc0, 4);
    LLVMValueRef one_idx_u = LLVMBuildZExtOrBitCast(ctx->builder, one_idx, ctx->usize_ty, "one.idx.u");
    LLVMValueRef one_gep_idx[2] = {LLVMConstInt(ctx->usize_ty, 0, 0), one_idx_u};
    LLVMValueRef one_fn_slot = LLVMBuildGEP2(ctx->builder, fns_arr_ty, fns_global, one_gep_idx, 2, "one.fn.s");
    LLVMValueRef one_fn = LLVMBuildLoad2(ctx->builder, ctx->ptr_ty, one_fn_slot, "one.fn");
    LLVMSetAlignment(one_fn, (unsigned)ctx->program->target.pointer_align);
    LLVMValueRef one_call = LLVMBuildCall2(ctx->builder, test_fn_ty, one_fn, NULL, 0, "");
    LLVMSetInstructionCallConv(one_call, ir_abi_default_call_conv(ctx));
    add_call_nounwind(ctx, one_call);
    LLVMValueRef one_fc = LLVMBuildLoad2(ctx->builder, ctx->i32_ty, fail_count_g, "one.fc");
    LLVMSetAlignment(one_fc, 4);
    LLVMValueRef one_failed = LLVMBuildICmp(ctx->builder, LLVMIntNE, one_fc, LLVMConstInt(ctx->i32_ty, 0, 0), "one.failed");
    LLVMValueRef one_ret = LLVMBuildSelect(
        ctx->builder, one_failed, LLVMConstInt(ctx->i32_ty, 135u, 0), LLVMConstInt(ctx->i32_ty, 0, 0), "one.ret"
    );
    LLVMBuildRet(ctx->builder, one_ret);

    /* mode_batch: -b <idx0> <idx1> ... */
    LLVMPositionBuilderAtEnd(ctx->builder, batch_init_bb);
    LLVMBuildBr(ctx->builder, batch_hdr_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, batch_hdr_bb);
    LLVMValueRef arg_i = LLVMBuildPhi(ctx->builder, ctx->i32_ty, "arg_i");
    LLVMValueRef more_args = LLVMBuildICmp(ctx->builder, LLVMIntSLT, arg_i, argc, "more_args");
    LLVMBuildCondBr(ctx->builder, more_args, batch_body_bb, batch_done_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, batch_body_bb);
    LLVMValueRef arg_i_u = LLVMBuildZExtOrBitCast(ctx->builder, arg_i, ctx->usize_ty, "arg_i.u");
    LLVMValueRef ai_slot = LLVMBuildGEP2(ctx->builder, ctx->ptr_ty, argv, &arg_i_u, 1, "ai.slot");
    LLVMValueRef ai_str = LLVMBuildLoad2(ctx->builder, ctx->ptr_ty, ai_slot, "ai.str");
    LLVMSetAlignment(ai_str, (unsigned)ctx->program->target.pointer_align);
    LLVMValueRef b_idx = LLVMBuildCall2(ctx->builder, parse_ty, parse_fn, &ai_str, 1, "b.idx");
    LLVMSetInstructionCallConv(b_idx, LLVMCCallConv);
    LLVMValueRef b_ge0 = LLVMBuildICmp(ctx->builder, LLVMIntSGE, b_idx, LLVMConstInt(ctx->i32_ty, 0, 0), "b.ge0");
    LLVMValueRef b_ltN = LLVMBuildICmp(ctx->builder, LLVMIntSLT, b_idx, n_i32, "b.ltN");
    LLVMValueRef b_ok = LLVMBuildAnd(ctx->builder, b_ge0, b_ltN, "b.ok");
    LLVMBuildCondBr(ctx->builder, b_ok, batch_run_bb, bad_arg_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, batch_run_bb);
    LLVMValueRef m_begin_args[3] = {LLVMConstInt(ctx->i32_ty, 0, 0), b_idx, LLVMConstInt(ctx->i32_ty, 0, 0)};
    LLVMValueRef mb_call = LLVMBuildCall2(ctx->builder, mark_ty, mark_fn, m_begin_args, 3, "");
    LLVMSetInstructionCallConv(mb_call, LLVMCCallConv);

    LLVMValueRef st_bfc0 = LLVMBuildStore(ctx->builder, LLVMConstInt(ctx->i32_ty, 0, 0), fail_count_g);
    LLVMSetAlignment(st_bfc0, 4);
    LLVMValueRef b_idx_u = LLVMBuildZExtOrBitCast(ctx->builder, b_idx, ctx->usize_ty, "b.idx.u");
    LLVMValueRef b_gep_idx[2] = {LLVMConstInt(ctx->usize_ty, 0, 0), b_idx_u};
    LLVMValueRef b_fn_slot = LLVMBuildGEP2(ctx->builder, fns_arr_ty, fns_global, b_gep_idx, 2, "b.fn.s");
    LLVMValueRef b_fn = LLVMBuildLoad2(ctx->builder, ctx->ptr_ty, b_fn_slot, "b.fn");
    LLVMSetAlignment(b_fn, (unsigned)ctx->program->target.pointer_align);
    LLVMValueRef b_call = LLVMBuildCall2(ctx->builder, test_fn_ty, b_fn, NULL, 0, "");
    LLVMSetInstructionCallConv(b_call, ir_abi_default_call_conv(ctx));
    add_call_nounwind(ctx, b_call);

    LLVMValueRef b_fc = LLVMBuildLoad2(ctx->builder, ctx->i32_ty, fail_count_g, "b.fc");
    LLVMSetAlignment(b_fc, 4);
    LLVMValueRef b_failed = LLVMBuildICmp(ctx->builder, LLVMIntNE, b_fc, LLVMConstInt(ctx->i32_ty, 0, 0), "b.failed");
    LLVMValueRef b_st = LLVMBuildSelect(
        ctx->builder, b_failed, LLVMConstInt(ctx->i32_ty, 135u, 0), LLVMConstInt(ctx->i32_ty, 0, 0), "b.st"
    );
    LLVMValueRef prev_af = LLVMBuildLoad2(ctx->builder, ctx->i32_ty, any_fail_slot, "af.prev");
    LLVMSetAlignment(prev_af, 4);
    LLVMValueRef next_af = LLVMBuildSelect(ctx->builder, b_failed, LLVMConstInt(ctx->i32_ty, 1, 0), prev_af, "af.next");
    LLVMValueRef st_af1 = LLVMBuildStore(ctx->builder, next_af, any_fail_slot);
    LLVMSetAlignment(st_af1, 4);

    LLVMValueRef m_end_args[3] = {LLVMConstInt(ctx->i32_ty, 1, 0), b_idx, b_st};
    LLVMValueRef me_call = LLVMBuildCall2(ctx->builder, mark_ty, mark_fn, m_end_args, 3, "");
    LLVMSetInstructionCallConv(me_call, LLVMCCallConv);

    LLVMValueRef arg_i_next = LLVMBuildAdd(ctx->builder, arg_i, LLVMConstInt(ctx->i32_ty, 1, 0), "arg_i.next");
    LLVMBuildBr(ctx->builder, batch_hdr_bb);

    LLVMValueRef bi_vals[2] = {LLVMConstInt(ctx->i32_ty, 2, 0), arg_i_next};
    LLVMBasicBlockRef bi_bbs[2] = {batch_init_bb, batch_run_bb};
    LLVMAddIncoming(arg_i, bi_vals, bi_bbs, 2);

    LLVMPositionBuilderAtEnd(ctx->builder, batch_done_bb);
    LLVMValueRef b_af = LLVMBuildLoad2(ctx->builder, ctx->i32_ty, any_fail_slot, "b.af");
    LLVMSetAlignment(b_af, 4);
    LLVMValueRef b_any = LLVMBuildICmp(ctx->builder, LLVMIntNE, b_af, LLVMConstInt(ctx->i32_ty, 0, 0), "b.any");
    LLVMValueRef b_ret = LLVMBuildSelect(
        ctx->builder, b_any, LLVMConstInt(ctx->i32_ty, 135u, 0), LLVMConstInt(ctx->i32_ty, 0, 0), "b.ret"
    );
    LLVMBuildRet(ctx->builder, b_ret);

    /* def_init: direct no-args execution runs all non-trap tests sequentially */
    LLVMPositionBuilderAtEnd(ctx->builder, def_init_bb);
    LLVMBuildBr(ctx->builder, def_hdr_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, def_hdr_bb);
    LLVMValueRef d_idx = LLVMBuildPhi(ctx->builder, ctx->i32_ty, "d.idx");
    LLVMValueRef d_more = LLVMBuildICmp(ctx->builder, LLVMIntSLT, d_idx, n_i32, "d.more");
    LLVMBuildCondBr(ctx->builder, d_more, def_body_bb, def_done_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, def_body_bb);
    LLVMValueRef d_idx_u = LLVMBuildZExtOrBitCast(ctx->builder, d_idx, ctx->usize_ty, "d.idx.u");
    LLVMValueRef d_t_gep[2] = {LLVMConstInt(ctx->usize_ty, 0, 0), d_idx_u};
    LLVMValueRef d_t_slot = LLVMBuildGEP2(ctx->builder, traps_arr_ty, traps_global, d_t_gep, 2, "d.t.s");
    LLVMValueRef d_t_val = LLVMBuildLoad2(ctx->builder, ctx->i8_ty, d_t_slot, "d.t.v");
    LLVMSetAlignment(d_t_val, 1);
    LLVMValueRef d_is_trap = LLVMBuildICmp(ctx->builder, LLVMIntNE, d_t_val, LLVMConstInt(ctx->i8_ty, 0, 0), "d.is_trap");
    LLVMBuildCondBr(ctx->builder, d_is_trap, def_next_bb, def_run_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, def_run_bb);
    LLVMValueRef st_dfc0 = LLVMBuildStore(ctx->builder, LLVMConstInt(ctx->i32_ty, 0, 0), fail_count_g);
    LLVMSetAlignment(st_dfc0, 4);
    LLVMValueRef d_fn_slot = LLVMBuildGEP2(ctx->builder, fns_arr_ty, fns_global, d_t_gep, 2, "d.fn.s");
    LLVMValueRef d_fn = LLVMBuildLoad2(ctx->builder, ctx->ptr_ty, d_fn_slot, "d.fn");
    LLVMSetAlignment(d_fn, (unsigned)ctx->program->target.pointer_align);
    LLVMValueRef d_call = LLVMBuildCall2(ctx->builder, test_fn_ty, d_fn, NULL, 0, "");
    LLVMSetInstructionCallConv(d_call, ir_abi_default_call_conv(ctx));
    add_call_nounwind(ctx, d_call);
    LLVMValueRef d_fc = LLVMBuildLoad2(ctx->builder, ctx->i32_ty, fail_count_g, "d.fc");
    LLVMSetAlignment(d_fc, 4);
    LLVMValueRef d_failed = LLVMBuildICmp(ctx->builder, LLVMIntNE, d_fc, LLVMConstInt(ctx->i32_ty, 0, 0), "d.failed");
    LLVMValueRef d_prev_af = LLVMBuildLoad2(ctx->builder, ctx->i32_ty, any_fail_slot, "d.af.prev");
    LLVMSetAlignment(d_prev_af, 4);
    LLVMValueRef d_next_af = LLVMBuildSelect(ctx->builder, d_failed, LLVMConstInt(ctx->i32_ty, 1, 0), d_prev_af, "d.af.next");
    LLVMValueRef st_daf = LLVMBuildStore(ctx->builder, d_next_af, any_fail_slot);
    LLVMSetAlignment(st_daf, 4);
    LLVMBuildBr(ctx->builder, def_next_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, def_next_bb);
    LLVMValueRef d_idx_next = LLVMBuildAdd(ctx->builder, d_idx, LLVMConstInt(ctx->i32_ty, 1, 0), "d.idx.next");
    LLVMBuildBr(ctx->builder, def_hdr_bb);

    LLVMValueRef di_vals[2] = {LLVMConstInt(ctx->i32_ty, 0, 0), d_idx_next};
    LLVMBasicBlockRef di_bbs[2] = {def_init_bb, def_next_bb};
    LLVMAddIncoming(d_idx, di_vals, di_bbs, 2);

    LLVMPositionBuilderAtEnd(ctx->builder, def_done_bb);
    LLVMValueRef d_af = LLVMBuildLoad2(ctx->builder, ctx->i32_ty, any_fail_slot, "d.af");
    LLVMSetAlignment(d_af, 4);
    LLVMValueRef d_any = LLVMBuildICmp(ctx->builder, LLVMIntNE, d_af, LLVMConstInt(ctx->i32_ty, 0, 0), "d.any");
    LLVMValueRef d_ret = LLVMBuildSelect(
        ctx->builder, d_any, LLVMConstInt(ctx->i32_ty, 135u, 0), LLVMConstInt(ctx->i32_ty, 0, 0), "d.ret"
    );
    LLVMBuildRet(ctx->builder, d_ret);

    LLVMPositionBuilderAtEnd(ctx->builder, bad_arg_bb);
    LLVMBuildRet(ctx->builder, LLVMConstInt(ctx->i32_ty, 2, 0));

    return true;
}
