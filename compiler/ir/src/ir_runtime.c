#include "ir_internal.h"

#include <stdio.h>
#include <string.h>

static LLVMValueRef get_or_replace_rt_fn(IrContext *ctx, const char *name, LLVMTypeRef fn_ty) {
    LLVMValueRef existing = LLVMGetNamedFunction(ctx->module, name);
    if (existing == NULL) {
        return LLVMAddFunction(ctx->module, name, fn_ty);
    }
    if (LLVMCountBasicBlocks(existing) > 0u || LLVMGlobalGetValueType(existing) == fn_ty) {
        return existing;
    }
    LLVMValueRef fresh = LLVMAddFunction(ctx->module, "", fn_ty);
    LLVMReplaceAllUsesWith(existing, fresh);
    LLVMDeleteFunction(existing);
    LLVMSetValueName2(fresh, name, strlen(name));
    if (ctx->functions != NULL) {
        size_t fcnt = ctx->program->functions.count;
        for (size_t k = 0; k < fcnt; ++k) {
            if (ctx->functions[k] == existing) {
                ctx->functions[k] = fresh;
            }
        }
    }
    return fresh;
}

static void add_trap_fn_attrs(IrContext *ctx, LLVMValueRef fn) {
    ir_add_fn_nounwind(ctx, fn);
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

void ir_ensure_trap_decl(IrContext *ctx) {
    if (ctx->trap_fn != NULL) return;
    LLVMTypeRef params[2] = {ctx->ptr_ty, ctx->usize_ty};
    ctx->trap_fn_ty = LLVMFunctionType(ctx->void_ty, params, 2, 0);
    if (ctx->program->rt_trap_id != SEMANTIC_INVALID_ID &&
        ctx->functions != NULL &&
        ctx->functions[ctx->program->rt_trap_id] != NULL) {
        ctx->trap_fn = ctx->functions[ctx->program->rt_trap_id];
        add_trap_fn_attrs(ctx, ctx->trap_fn);
        return;
    }
    ctx->trap_fn = get_or_replace_rt_fn(ctx, "__ae_trap", ctx->trap_fn_ty);
    LLVMSetLinkage(ctx->trap_fn, LLVMExternalLinkage);
    LLVMSetFunctionCallConv(ctx->trap_fn, LLVMCCallConv);
    add_trap_fn_attrs(ctx, ctx->trap_fn);
}

void ir_ensure_trap_at_decl(IrContext *ctx) {
    if (ctx->trap_at_fn != NULL) return;
    LLVMTypeRef params[4] = {ctx->ptr_ty, ctx->usize_ty, ctx->ptr_ty, ctx->usize_ty};
    ctx->trap_at_fn_ty = LLVMFunctionType(ctx->void_ty, params, 4, 0);
    if (ctx->program->rt_trap_at_id != SEMANTIC_INVALID_ID &&
        ctx->functions != NULL &&
        ctx->functions[ctx->program->rt_trap_at_id] != NULL) {
        ctx->trap_at_fn = ctx->functions[ctx->program->rt_trap_at_id];
        add_trap_fn_attrs(ctx, ctx->trap_at_fn);
        return;
    }
    ctx->trap_at_fn = get_or_replace_rt_fn(ctx, "__ae_trap_at", ctx->trap_at_fn_ty);
    LLVMSetLinkage(ctx->trap_at_fn, LLVMExternalLinkage);
    LLVMSetFunctionCallConv(ctx->trap_at_fn, LLVMCCallConv);
    add_trap_fn_attrs(ctx, ctx->trap_at_fn);
}

static void ensure_branch_weight_md(IrContext *ctx) {
    if (ctx->unlikely_branch_md != NULL) return;
    ctx->prof_md_kind_id = LLVMGetMDKindIDInContext(ctx->llvm_ctx, "prof", 4);
    LLVMMetadataRef tag = LLVMMDStringInContext2(ctx->llvm_ctx, "branch_weights", 14);
    LLVMMetadataRef w_cold = LLVMValueAsMetadata(LLVMConstInt(ctx->i32_ty, 1, 0));
    LLVMMetadataRef w_hot = LLVMValueAsMetadata(LLVMConstInt(ctx->i32_ty, 2000, 0));
    LLVMMetadataRef unl_ops[3] = {tag, w_cold, w_hot};
    LLVMMetadataRef lik_ops[3] = {tag, w_hot, w_cold};
    ctx->unlikely_branch_md = LLVMMetadataAsValue(
        ctx->llvm_ctx, LLVMMDNodeInContext2(ctx->llvm_ctx, unl_ops, 3)
    );
    ctx->likely_branch_md = LLVMMetadataAsValue(
        ctx->llvm_ctx, LLVMMDNodeInContext2(ctx->llvm_ctx, lik_ops, 3)
    );
}

void ir_mark_branch_unlikely(IrContext *ctx, LLVMValueRef br_inst) {
    if (br_inst == NULL) return;
    ensure_branch_weight_md(ctx);
    LLVMSetMetadata(br_inst, ctx->prof_md_kind_id, ctx->unlikely_branch_md);
}

void ir_mark_branch_likely(IrContext *ctx, LLVMValueRef br_inst) {
    if (br_inst == NULL) return;
    ensure_branch_weight_md(ctx);
    LLVMSetMetadata(br_inst, ctx->prof_md_kind_id, ctx->likely_branch_md);
}

static size_t format_trap_location(
    char *buf,
    size_t cap,
    const Source *source,
    StringView qualified_name,
    Span span
) {
    SourceLocation loc = {1, 1};
    if (source != NULL) {
        (void)ae_source_get_location(source, span.begin, &loc);
        if (loc.line == 0u) loc.line = 1u;
        if (loc.column == 0u) loc.column = 1u;
    }
    const char *raw_path = ae_source_display_path(source);
    char pbuf[256];
    const char *vpath = NULL;
    if (raw_path != NULL && raw_path[0] != '\0') {
        size_t plen = strlen(raw_path);
        if (plen >= sizeof(pbuf)) plen = sizeof(pbuf) - 1u;
        for (size_t i = 0u; i < plen; ++i) {
            pbuf[i] = (raw_path[i] == '\\') ? '/' : raw_path[i];
        }
        pbuf[plen] = '\0';
        const char *p = pbuf;
        while (p[0] == '.' && p[1] == '/') {
            p += 2;
        }
        if (p[0] != '\0') vpath = p;
    }

    int n = 0;
    if (vpath != NULL && qualified_name.length > 0u && qualified_name.data != NULL) {
        n = snprintf(
            buf, cap, "%s:%zu:%zu in %.*s",
            vpath, loc.line, loc.column,
            (int)qualified_name.length, (const char *)qualified_name.data
        );
    } else if (vpath != NULL) {
        n = snprintf(buf, cap, "%s:%zu:%zu", vpath, loc.line, loc.column);
    } else {
        n = snprintf(
            buf, cap, "%.*s:%zu:%zu",
            (int)qualified_name.length,
            qualified_name.data ? (const char *)qualified_name.data : "<unknown>",
            loc.line, loc.column
        );
    }
    if (n <= 0) return 0u;
    return ((size_t)n < cap) ? (size_t)n : (cap - 1u);
}

void ir_emit_direct_trap_call(
    IrContext *ctx,
    const Source *source,
    StringView qualified_name,
    LLVMValueRef msg_ptr,
    LLVMValueRef msg_len,
    Span span
) {
    ir_ensure_trap_at_decl(ctx);
    char loc_buf[512];
    size_t loc_len = format_trap_location(loc_buf, sizeof(loc_buf), source, qualified_name, span);
    StringView loc_sv = {(const uint8_t *)loc_buf, loc_len};
    LLVMValueRef loc_ptr = ir_get_or_create_string_global(ctx, loc_sv);
    LLVMValueRef args[4] = {
        msg_ptr, msg_len, loc_ptr, LLVMConstInt(ctx->usize_ty, (uint64_t)loc_len, 0)
    };
    LLVMBuildCall2(ctx->builder, ctx->trap_at_fn_ty, ctx->trap_at_fn, args, 4, "");
    LLVMBuildUnreachable(ctx->builder);
}

void ir_emit_trap_with_reason(
    IrContext *ctx,
    const Source *source,
    StringView qualified_name,
    const char *reason,
    Span span
) {
    size_t rlen = (reason != NULL) ? strlen(reason) : 0u;
    StringView msg_sv = {(const uint8_t *)(reason != NULL ? reason : ""), rlen};
    LLVMValueRef msg_ptr = ir_get_or_create_string_global(ctx, msg_sv);
    ir_emit_direct_trap_call(
        ctx, source, qualified_name,
        msg_ptr, LLVMConstInt(ctx->usize_ty, (uint64_t)rlen, 0), span
    );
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
    LLVMValueRef init,
    unsigned align,
    bool define_here
) {
    LLVMValueRef gv = LLVMGetNamedGlobal(ctx->module, name);
    if (gv == NULL) {
        gv = LLVMAddGlobal(ctx->module, ty, name);
    }
    if (define_here && LLVMGetInitializer(gv) == NULL) {
        LLVMSetInitializer(gv, init);
        LLVMSetGlobalConstant(gv, 0);
        LLVMSetAlignment(gv, align);
        set_rt_hook_visibility(ctx, gv);
    } else if (!define_here && LLVMGetInitializer(gv) == NULL) {
        LLVMSetLinkage(gv, LLVMExternalLinkage);
        LLVMSetAlignment(gv, align);
    }
    return gv;
}

static void ensure_rt_arg_globals(
    IrContext *ctx,
    bool define_here,
    LLVMValueRef *out_argc_g,
    LLVMValueRef *out_argv_g
) {
    unsigned ptr_align = (unsigned)ctx->program->target.pointer_align;
    LLVMValueRef argc_g = get_or_define_rt_global(
        ctx, "__ae_argc", ctx->i32_ty, LLVMConstInt(ctx->i32_ty, 0, 0), 4u, define_here
    );
    LLVMValueRef argv_g = get_or_define_rt_global(
        ctx, "__ae_argv", ctx->ptr_ty, LLVMConstPointerNull(ctx->ptr_ty), ptr_align, define_here
    );
    if (out_argc_g != NULL) *out_argc_g = argc_g;
    if (out_argv_g != NULL) *out_argv_g = argv_g;
}

static void emit_rt_store_main_args(IrContext *ctx, LLVMValueRef main_fn) {
    bool define_here = (ctx->program->runtime_project_id == SEMANTIC_INVALID_ID) ||
                       ir_project_is_local(ctx, ctx->program->runtime_project_id);
    LLVMValueRef argc_g = NULL;
    LLVMValueRef argv_g = NULL;
    ensure_rt_arg_globals(ctx, define_here, &argc_g, &argv_g);
    LLVMValueRef st_c = LLVMBuildStore(ctx->builder, LLVMGetParam(main_fn, 0), argc_g);
    LLVMSetAlignment(st_c, 4u);
    LLVMValueRef st_v = LLVMBuildStore(ctx->builder, LLVMGetParam(main_fn, 1), argv_g);
    LLVMSetAlignment(st_v, (unsigned)ctx->program->target.pointer_align);
}

/* ========================================================================= */
/* Thin C `main(argc, argv)` trampoline for @entry                           */
/* ========================================================================= */
bool ir_emit_entry_wrapper(IrContext *ctx) {
    if (!ctx->options->emit_entry_wrapper || !ctx->program->has_entry) {
        return true;
    }
    const SemanticFunction *efn = &ctx->program->functions.data[ctx->program->entry_function_id];
    if (efn->body == NULL) return true;

    LLVMTypeRef main_params[2] = {ctx->i32_ty, ctx->ptr_ty};
    LLVMTypeRef main_ty = LLVMFunctionType(ctx->i32_ty, main_params, 2, 0);
    LLVMValueRef main_fn = LLVMAddFunction(ctx->module, "main", main_ty);
    LLVMSetLinkage(main_fn, LLVMExternalLinkage);
    LLVMSetFunctionCallConv(main_fn, LLVMCCallConv);
    ir_add_fn_nounwind(ctx, main_fn);
    ir_add_fn_unwind_attrs(ctx, main_fn);

    LLVMBasicBlockRef bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "entry");
    LLVMPositionBuilderAtEnd(ctx->builder, bb);
    emit_rt_store_main_args(ctx, main_fn);

    const IrAbiFnSig *esig = ir_abi_get_fn_sig(ctx, efn->signature_type_id);
    LLVMValueRef callee = ctx->functions[efn->id];
    LLVMValueRef call = LLVMBuildCall2(ctx->builder, esig->llvm_fn_type, callee, NULL, 0, "");
    LLVMSetInstructionCallConv(call, esig->llvm_call_conv);
    ir_abi_apply_call_attrs(ctx, call, esig, efn->return_kind == SEMANTIC_RETURN_NEVER);
    ir_add_call_nounwind(ctx, call);

    if (efn->return_kind == SEMANTIC_RETURN_NEVER) {
        ir_emit_trap_with_reason(
            ctx, efn->source, efn->qualified_name,
            "entry function returning never exited unexpectedly", efn->span
        );
    } else {
        LLVMBuildRet(ctx->builder, LLVMConstInt(ctx->i32_ty, 0, 0));
    }
    return true;
}

/* ========================================================================= */
/* Hosted runtime globals owner (__ae_argc / __ae_argv)                      */
/* Trap hooks (__ae_trap, __ae_trap_at) live in aelang/runtime/src/trap.ae.  */
/* ========================================================================= */
bool ir_emit_trap_runtime(IrContext *ctx) {
    if (!ctx->options->emit_trap_runtime) {
        return true;
    }
    if (ctx->program->rt_trap_id == SEMANTIC_INVALID_ID ||
        ctx->program->rt_trap_at_id == SEMANTIC_INVALID_ID) {
        ir_emit_error(
            ctx, IR_ERROR_VERIFICATION_FAILED, NULL, (Span){0, 0},
            "emit_trap_runtime requires the runtime package (__ae_trap / __ae_trap_at)"
        );
        return false;
    }
    ensure_rt_arg_globals(ctx, true, NULL, NULL);
    return true;
}

/* ========================================================================= */
/* Thin C `main(argc, argv)` test runner trampoline                          */
/* Test hooks and dispatcher live in aelang/runtime/src/test_runner.ae.      */
/* ========================================================================= */
bool ir_emit_test_runner(IrContext *ctx) {
    if (!ctx->options->emit_test_runner) {
        return true;
    }
    if (ctx->program->rt_test_main_id == SEMANTIC_INVALID_ID) {
        ir_emit_error(
            ctx, IR_ERROR_VERIFICATION_FAILED, NULL, (Span){0, 0},
            "emit_test_runner requires the runtime package (__ae_rt_test_main)"
        );
        return false;
    }

    LLVMTypeRef main_params[2] = {ctx->i32_ty, ctx->ptr_ty};
    LLVMTypeRef main_ty = LLVMFunctionType(ctx->i32_ty, main_params, 2, 0);
    LLVMValueRef main_fn = LLVMAddFunction(ctx->module, "main", main_ty);
    LLVMSetLinkage(main_fn, LLVMExternalLinkage);
    LLVMSetFunctionCallConv(main_fn, LLVMCCallConv);
    ir_add_fn_nounwind(ctx, main_fn);
    ir_add_fn_unwind_attrs(ctx, main_fn);

    LLVMBasicBlockRef entry_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "entry");
    LLVMPositionBuilderAtEnd(ctx->builder, entry_bb);
    emit_rt_store_main_args(ctx, main_fn);

    size_t test_count = ctx->program->tests.count;
    if (test_count == 0u) {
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

    SemanticFunctionId tm_id = ctx->program->rt_test_main_id;
    const SemanticFunction *tm_fn = &ctx->program->functions.data[tm_id];
    const IrAbiFnSig *tm_sig = ir_abi_get_fn_sig(ctx, tm_fn->signature_type_id);
    LLVMValueRef tm_lfn = ctx->functions[tm_id];

    LLVMValueRef args[5] = {
        LLVMGetParam(main_fn, 0),
        LLVMGetParam(main_fn, 1),
        fns_global,
        traps_global,
        LLVMConstInt(ctx->usize_ty, (uint64_t)test_count, 0),
    };
    LLVMValueRef ret_code = LLVMBuildCall2(ctx->builder, tm_sig->llvm_fn_type, tm_lfn, args, 5, "test.rc");
    LLVMSetInstructionCallConv(ret_code, tm_sig->llvm_call_conv);
    ir_abi_apply_call_attrs(ctx, ret_code, tm_sig, false);
    ir_add_call_nounwind(ctx, ret_code);
    LLVMBuildRet(ctx->builder, ret_code);
    return true;
}
