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

void ir_ensure_trap_decl(IrContext *ctx) {
    if (ctx->trap_fn != NULL) return;
    LLVMTypeRef params[2] = {ctx->ptr_ty, ctx->usize_ty};
    ctx->trap_fn_ty = LLVMFunctionType(ctx->void_ty, params, 2, 0);
    ctx->trap_fn = get_or_replace_rt_fn(ctx, "__ae_trap", ctx->trap_fn_ty);
    LLVMSetLinkage(ctx->trap_fn, LLVMExternalLinkage);
    LLVMSetFunctionCallConv(ctx->trap_fn, LLVMCCallConv);
    ir_add_fn_nounwind(ctx, ctx->trap_fn);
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

void ir_ensure_trap_at_decl(IrContext *ctx) {
    if (ctx->trap_at_fn != NULL) return;
    LLVMTypeRef params[4] = {ctx->ptr_ty, ctx->usize_ty, ctx->ptr_ty, ctx->usize_ty};
    ctx->trap_at_fn_ty = LLVMFunctionType(ctx->void_ty, params, 4, 0);
    ctx->trap_at_fn = get_or_replace_rt_fn(ctx, "__ae_trap_at", ctx->trap_at_fn_ty);
    LLVMSetLinkage(ctx->trap_at_fn, LLVMExternalLinkage);
    LLVMSetFunctionCallConv(ctx->trap_at_fn, LLVMCCallConv);
    ir_add_fn_nounwind(ctx, ctx->trap_at_fn);
    unsigned k_nr = LLVMGetEnumAttributeKindForName("noreturn", 8);
    unsigned k_cold = LLVMGetEnumAttributeKindForName("cold", 4);
    if (k_nr != 0u) {
        LLVMAddAttributeAtIndex(ctx->trap_at_fn, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
                                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_nr, 0));
    }
    if (k_cold != 0u) {
        LLVMAddAttributeAtIndex(ctx->trap_at_fn, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
                                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_cold, 0));
    }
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
    LLVMValueRef init_val,
    unsigned align
) {
    LLVMValueRef g = LLVMGetNamedGlobal(ctx->module, name);
    if (g != NULL && LLVMGlobalGetValueType(g) != ty) {
        LLVMValueRef fresh = LLVMAddGlobal(ctx->module, ty, "");
        LLVMReplaceAllUsesWith(g, fresh);
        LLVMDeleteGlobal(g);
        LLVMSetValueName2(fresh, name, strlen(name));
        if (ctx->globals != NULL) {
            size_t gcnt = ctx->program->globals.count;
            for (size_t k = 0; k < gcnt; ++k) {
                if (ctx->globals[k] == g) {
                    ctx->globals[k] = fresh;
                }
            }
        }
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
    ir_add_fn_nounwind(ctx, main_fn);
    ir_add_fn_unwind_attrs(ctx, main_fn);

    LLVMBasicBlockRef entry = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "entry");
    LLVMPositionBuilderAtEnd(ctx->builder, entry);
    emit_rt_store_main_args(ctx, main_fn);

    const IrAbiFnSig *esig = ir_abi_get_fn_sig(ctx, efn->signature_type_id);
    LLVMValueRef call_inst = LLVMBuildCall2(
        ctx->builder, esig->llvm_fn_type, ctx->functions[efn->id], NULL, 0, ""
    );
    ir_abi_apply_call_attrs(ctx, call_inst, esig, efn->return_kind == SEMANTIC_RETURN_NEVER && efn->body != NULL);

    if (efn->return_kind == SEMANTIC_RETURN_NEVER) {
        ir_emit_trap_with_reason(ctx, efn->source, efn->qualified_name, "never function returned", efn->span);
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
        if (is_dllimport && LLVMCountBasicBlocks(existing) == 0u) {
            LLVMSetDLLStorageClass(existing, LLVMDLLImportStorageClass);
        }
        return existing;
    }
    LLVMValueRef fn = LLVMAddFunction(ctx->module, name, fn_ty);
    LLVMSetLinkage(fn, LLVMExternalLinkage);
    LLVMSetFunctionCallConv(fn, call_conv);
    ir_add_fn_nounwind(ctx, fn);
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
    ir_add_fn_nounwind(ctx, fn);
    ir_add_fn_unwind_attrs(ctx, fn);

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
    ir_add_fn_nounwind(ctx, fn);
    ir_add_fn_unwind_attrs(ctx, fn);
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

static void emit_optional_rt_backtrace_call(IrContext *ctx, uint64_t skip_frames) {
    if (!ctx->emit_debug_info) return;
    SemanticFunctionId btid = ctx->program->rt_print_backtrace_id;
    if (btid == SEMANTIC_INVALID_ID || btid >= ctx->program->functions.count) return;
    if (ctx->functions == NULL || ctx->functions[btid] == NULL) return;
    const SemanticFunction *bt_sem = &ctx->program->functions.data[btid];
    const IrAbiFnSig *bt_sig = ir_abi_get_fn_sig(ctx, bt_sem->signature_type_id);
    if (bt_sig == NULL) return;
    LLVMValueRef skip_val = LLVMConstInt(ctx->usize_ty, skip_frames, 0);
    LLVMValueRef call_inst = LLVMBuildCall2(
        ctx->builder, bt_sig->llvm_fn_type, ctx->functions[btid], &skip_val, 1, ""
    );
    ir_abi_apply_call_attrs(ctx, call_inst, bt_sig, false);
}

bool ir_emit_trap_runtime(IrContext *ctx) {
    if (!ctx->options->emit_trap_runtime) {
        return true;
    }

    ensure_rt_arg_globals(ctx, NULL, NULL);
    ir_ensure_trap_decl(ctx);
    ir_ensure_trap_at_decl(ctx);

    LLVMTypeRef write_raw_ty = NULL;
    LLVMValueRef write_raw_fn = get_or_emit_rt_write_raw(ctx, &write_raw_ty);
    LLVMTypeRef term_ty = NULL;
    LLVMValueRef term_fn = get_or_emit_rt_terminate(ctx, &term_ty);

    /* 1. __ae_trap_at(ptr msg_ptr, usize msg_len, ptr loc_ptr, usize loc_len) noreturn */
    LLVMValueRef at_fn = ctx->trap_at_fn;
    if (LLVMCountBasicBlocks(at_fn) == 0u) {
        set_rt_hook_visibility(ctx, at_fn);
        ir_add_fn_unwind_attrs(ctx, at_fn);

        LLVMValueRef msg_ptr = LLVMGetParam(at_fn, 0);
        LLVMValueRef msg_len = LLVMGetParam(at_fn, 1);
        LLVMValueRef loc_ptr = LLVMGetParam(at_fn, 2);
        LLVMValueRef loc_len = LLVMGetParam(at_fn, 3);
        LLVMSetValueName2(msg_ptr, "msg_ptr", 7);
        LLVMSetValueName2(msg_len, "msg_len", 7);
        LLVMSetValueName2(loc_ptr, "loc_ptr", 7);
        LLVMSetValueName2(loc_len, "loc_len", 7);

        static const char kTrapPre[] = "trap: ";
        static const char kTrapBare[] = "trap\n";
        static const char kAtPre[] = "  at ";
        static const char kNl[] = "\n";
        LLVMValueRef pre_ptr = ir_get_or_create_string_global(ctx, (StringView){(const uint8_t *)kTrapPre, sizeof(kTrapPre) - 1u});
        LLVMValueRef bare_ptr = ir_get_or_create_string_global(ctx, (StringView){(const uint8_t *)kTrapBare, sizeof(kTrapBare) - 1u});
        LLVMValueRef at_pre_ptr = ir_get_or_create_string_global(ctx, (StringView){(const uint8_t *)kAtPre, sizeof(kAtPre) - 1u});
        LLVMValueRef nl_ptr = ir_get_or_create_string_global(ctx, (StringView){(const uint8_t *)kNl, 1u});

        LLVMBasicBlockRef entry_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, at_fn, "entry");
        LLVMBasicBlockRef msg_nonempty_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, at_fn, "msg.nonempty");
        LLVMBasicBlockRef msg_empty_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, at_fn, "msg.empty");
        LLVMBasicBlockRef loc_check_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, at_fn, "loc.check");
        LLVMBasicBlockRef loc_emit_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, at_fn, "loc.emit");
        LLVMBasicBlockRef bt_term_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, at_fn, "bt.term");

        LLVMValueRef fd2 = LLVMConstInt(ctx->i32_ty, 2, 0);
        LLVMValueRef zero_u = LLVMConstInt(ctx->usize_ty, 0, 0);
        LLVMValueRef null_p = LLVMConstPointerNull(ctx->ptr_ty);

        LLVMPositionBuilderAtEnd(ctx->builder, entry_bb);
        LLVMValueRef has_msg = LLVMBuildAnd(
            ctx->builder,
            LLVMBuildICmp(ctx->builder, LLVMIntNE, msg_ptr, null_p, "mp.nn"),
            LLVMBuildICmp(ctx->builder, LLVMIntNE, msg_len, zero_u, "ml.nz"),
            "has_msg"
        );
        LLVMBuildCondBr(ctx->builder, has_msg, msg_nonempty_bb, msg_empty_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, msg_nonempty_bb);
        {
            LLVMValueRef a1[3] = {fd2, pre_ptr, LLVMConstInt(ctx->usize_ty, sizeof(kTrapPre) - 1u, 0)};
            LLVMSetInstructionCallConv(LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, a1, 3, ""), LLVMCCallConv);
            LLVMValueRef a2[3] = {fd2, msg_ptr, msg_len};
            LLVMSetInstructionCallConv(LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, a2, 3, ""), LLVMCCallConv);
            LLVMValueRef a3[3] = {fd2, nl_ptr, LLVMConstInt(ctx->usize_ty, 1, 0)};
            LLVMSetInstructionCallConv(LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, a3, 3, ""), LLVMCCallConv);
            LLVMBuildBr(ctx->builder, loc_check_bb);
        }

        LLVMPositionBuilderAtEnd(ctx->builder, msg_empty_bb);
        {
            LLVMValueRef a1[3] = {fd2, bare_ptr, LLVMConstInt(ctx->usize_ty, sizeof(kTrapBare) - 1u, 0)};
            LLVMSetInstructionCallConv(LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, a1, 3, ""), LLVMCCallConv);
            LLVMBuildBr(ctx->builder, loc_check_bb);
        }

        LLVMPositionBuilderAtEnd(ctx->builder, loc_check_bb);
        LLVMValueRef has_loc = LLVMBuildAnd(
            ctx->builder,
            LLVMBuildICmp(ctx->builder, LLVMIntNE, loc_ptr, null_p, "lp.nn"),
            LLVMBuildICmp(ctx->builder, LLVMIntNE, loc_len, zero_u, "ll.nz"),
            "has_loc"
        );
        LLVMBuildCondBr(ctx->builder, has_loc, loc_emit_bb, bt_term_bb);

        LLVMPositionBuilderAtEnd(ctx->builder, loc_emit_bb);
        {
            LLVMValueRef a1[3] = {fd2, at_pre_ptr, LLVMConstInt(ctx->usize_ty, sizeof(kAtPre) - 1u, 0)};
            LLVMSetInstructionCallConv(LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, a1, 3, ""), LLVMCCallConv);
            LLVMValueRef a2[3] = {fd2, loc_ptr, loc_len};
            LLVMSetInstructionCallConv(LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, a2, 3, ""), LLVMCCallConv);
            LLVMValueRef a3[3] = {fd2, nl_ptr, LLVMConstInt(ctx->usize_ty, 1, 0)};
            LLVMSetInstructionCallConv(LLVMBuildCall2(ctx->builder, write_raw_ty, write_raw_fn, a3, 3, ""), LLVMCCallConv);
            LLVMBuildBr(ctx->builder, bt_term_bb);
        }

        LLVMPositionBuilderAtEnd(ctx->builder, bt_term_bb);
        emit_optional_rt_backtrace_call(ctx, 2u);
        LLVMValueRef code134 = LLVMConstInt(ctx->i32_ty, 134u, 0);
        LLVMValueRef ct = LLVMBuildCall2(ctx->builder, term_ty, term_fn, &code134, 1, "");
        LLVMSetInstructionCallConv(ct, LLVMCCallConv);
        LLVMBuildUnreachable(ctx->builder);
    }

    /* 2. __ae_trap(ptr msg_ptr, usize msg_len) noreturn -> forwards to __ae_trap_at(msg, NULL, 0) */
    LLVMValueRef fn = ctx->trap_fn;
    if (LLVMCountBasicBlocks(fn) == 0u) {
        set_rt_hook_visibility(ctx, fn);
        ir_add_fn_unwind_attrs(ctx, fn);

        LLVMValueRef msg_ptr = LLVMGetParam(fn, 0);
        LLVMValueRef msg_len = LLVMGetParam(fn, 1);
        LLVMSetValueName2(msg_ptr, "msg_ptr", 7);
        LLVMSetValueName2(msg_len, "msg_len", 7);

        LLVMBasicBlockRef entry_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, fn, "entry");
        LLVMPositionBuilderAtEnd(ctx->builder, entry_bb);
        LLVMValueRef args[4] = {
            msg_ptr, msg_len,
            LLVMConstPointerNull(ctx->ptr_ty),
            LLVMConstInt(ctx->usize_ty, 0, 0)
        };
        LLVMValueRef c = LLVMBuildCall2(ctx->builder, ctx->trap_at_fn_ty, ctx->trap_at_fn, args, 4, "");
        LLVMSetInstructionCallConv(c, LLVMCCallConv);
        LLVMBuildUnreachable(ctx->builder);
    }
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
    ir_add_fn_nounwind(ctx, fn);
    ir_add_fn_unwind_attrs(ctx, fn);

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
    ir_add_fn_nounwind(ctx, fn);
    ir_add_fn_unwind_attrs(ctx, fn);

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
    LLVMValueRef fn = get_or_replace_rt_fn(ctx, name, fn_ty);
    set_rt_hook_visibility(ctx, fn);
    LLVMSetFunctionCallConv(fn, LLVMCCallConv);
    ir_add_fn_nounwind(ctx, fn);
    ir_add_fn_unwind_attrs(ctx, fn);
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

            emit_optional_rt_backtrace_call(ctx, 2u);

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

            emit_optional_rt_backtrace_call(ctx, 2u);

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
    ir_add_fn_nounwind(ctx, main_fn);
    ir_add_fn_unwind_attrs(ctx, main_fn);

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

    LLVMBasicBlockRef check_b1_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "check_b1");
    LLVMBasicBlockRef check_b2_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "check_b2");
    LLVMBasicBlockRef check_batch_bb = LLVMAppendBasicBlockInContext(ctx->llvm_ctx, main_fn, "check_batch");

    LLVMPositionBuilderAtEnd(ctx->builder, check_mode_bb);
    LLVMValueRef b0 = LLVMBuildLoad2(ctx->builder, ctx->i8_ty, a1, "b0");
    LLVMSetAlignment(b0, 1);
    LLVMValueRef is_dash = LLVMBuildICmp(ctx->builder, LLVMIntEQ, b0, LLVMConstInt(ctx->i8_ty, '-', 0), "is_dash");
    LLVMBuildCondBr(ctx->builder, is_dash, check_b1_bb, bad_arg_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, check_b1_bb);
    LLVMValueRef off1 = LLVMConstInt(ctx->usize_ty, 1, 0);
    LLVMValueRef p1 = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, a1, &off1, 1, "p1");
    LLVMValueRef b1 = LLVMBuildLoad2(ctx->builder, ctx->i8_ty, p1, "b1");
    LLVMSetAlignment(b1, 1);
    LLVMValueRef is_one_ch = LLVMBuildICmp(ctx->builder, LLVMIntEQ, b1, LLVMConstInt(ctx->i8_ty, '1', 0), "is_1");
    LLVMValueRef is_batch_ch = LLVMBuildICmp(ctx->builder, LLVMIntEQ, b1, LLVMConstInt(ctx->i8_ty, 'b', 0), "is_b");
    LLVMValueRef is_known_ch = LLVMBuildOr(ctx->builder, is_one_ch, is_batch_ch, "is_known");
    LLVMBuildCondBr(ctx->builder, is_known_ch, check_b2_bb, bad_arg_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, check_b2_bb);
    LLVMValueRef off2 = LLVMConstInt(ctx->usize_ty, 2, 0);
    LLVMValueRef p2 = LLVMBuildGEP2(ctx->builder, ctx->i8_ty, a1, &off2, 1, "p2");
    LLVMValueRef b2 = LLVMBuildLoad2(ctx->builder, ctx->i8_ty, p2, "b2");
    LLVMSetAlignment(b2, 1);
    LLVMValueRef is_nul2 = LLVMBuildICmp(ctx->builder, LLVMIntEQ, b2, LLVMConstInt(ctx->i8_ty, 0, 0), "is_nul2");
    LLVMBuildCondBr(ctx->builder, is_nul2, check_batch_bb, bad_arg_bb);

    LLVMPositionBuilderAtEnd(ctx->builder, check_batch_bb);
    LLVMBuildCondBr(ctx->builder, is_one_ch, one_bb, batch_init_bb);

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
    ir_add_call_nounwind(ctx, one_call);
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
    ir_add_call_nounwind(ctx, b_call);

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
    ir_add_call_nounwind(ctx, d_call);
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
