#include "ir_internal.h"

#include <string.h>

AE_SLICE_DEFINE(IrByteSlice, ae_ir_byte_slice, uint8_t)
AE_VECTOR_DEFINE(IrDiagnosticVec, ir_diag_vec, Diagnostic)
AE_VECTOR_DEFINE(IrStringCacheVec, ir_str_cache_vec, IrStringCacheEntry)

/* ========================================================================= */
/* Diagnostics & basic string/type/module predicates                         */
/* ========================================================================= */
void ir_emit_error(
    IrContext *ctx,
    IrDiagnosticCode code,
    const Source *source,
    Span span,
    const char *detail
) {
    Diagnostic d;
    memset(&d, 0, sizeof(d));
    d.stage = DIAGNOSTIC_STAGE_IR;
    d.severity = DIAGNOSTIC_SEVERITY_ERROR;
    d.code = (DiagnosticCode)code;
    d.source = source;
    d.span = source != NULL ? span : (Span){0, 0};
    if (detail != NULL && detail[0] != '\0') {
        size_t len = strlen(detail);
        char *copy = ae_arena_strndup(ctx->result_arena, detail, len);
        d.message = (StringView){(const uint8_t *)copy, len};
    }
    ir_diag_vec_push(&ctx->diagnostics, d);
    ctx->has_error = true;
}

char *ir_sv_to_cstr(Arena *arena, StringView sv) {
    if (sv.length == 0 || sv.data == NULL) {
        return ae_arena_strndup(arena, "", 0);
    }
    return ae_arena_strndup(arena, (const char *)sv.data, sv.length);
}

bool ir_type_is_signed_int(SemanticTypeKind kind) {
    return kind == SEMANTIC_TYPE_I8 || kind == SEMANTIC_TYPE_I16 ||
           kind == SEMANTIC_TYPE_I32 || kind == SEMANTIC_TYPE_I64 ||
           kind == SEMANTIC_TYPE_ISIZE;
}

bool ir_type_is_unsigned_int(SemanticTypeKind kind) {
    return kind == SEMANTIC_TYPE_U8 || kind == SEMANTIC_TYPE_U16 ||
           kind == SEMANTIC_TYPE_U32 || kind == SEMANTIC_TYPE_U64 ||
           kind == SEMANTIC_TYPE_USIZE;
}

bool ir_type_is_int(SemanticTypeKind kind) {
    return ir_type_is_signed_int(kind) || ir_type_is_unsigned_int(kind);
}

bool ir_type_is_float(SemanticTypeKind kind) {
    return kind == SEMANTIC_TYPE_F32 || kind == SEMANTIC_TYPE_F64;
}

bool ir_expr_const_bool(const SemanticExpr *e, bool *out_val) {
    if (e == NULL) return false;
    switch (e->kind) {
    case SEMANTIC_EXPR_CONST:
        if (e->data.const_val.kind == SEMANTIC_CONST_BOOL) {
            if (out_val != NULL) *out_val = e->data.const_val.data.bool_val;
            return true;
        }
        return false;
    case SEMANTIC_EXPR_UNARY:
        if (e->data.unary.op == SYNTAX_OPERATOR_LOGICAL_NOT) {
            bool v = false;
            if (ir_expr_const_bool(e->data.unary.operand, &v)) {
                if (out_val != NULL) *out_val = !v;
                return true;
            }
        }
        return false;
    case SEMANTIC_EXPR_BINARY:
        if (e->data.binary.op == SYNTAX_OPERATOR_LOGICAL_AND) {
            bool lv = false;
            if (ir_expr_const_bool(e->data.binary.left, &lv)) {
                if (!lv) {
                    if (out_val != NULL) *out_val = false;
                    return true;
                }
                return ir_expr_const_bool(e->data.binary.right, out_val);
            }
        } else if (e->data.binary.op == SYNTAX_OPERATOR_LOGICAL_OR) {
            bool lv = false;
            if (ir_expr_const_bool(e->data.binary.left, &lv)) {
                if (lv) {
                    if (out_val != NULL) *out_val = true;
                    return true;
                }
                return ir_expr_const_bool(e->data.binary.right, out_val);
            }
        }
        return false;
    default:
        return false;
    }
}

unsigned ir_type_int_bits(const IrContext *ctx, SemanticTypeKind kind) {
    switch (kind) {
    case SEMANTIC_TYPE_I8:
    case SEMANTIC_TYPE_U8:
        return 8u;
    case SEMANTIC_TYPE_I16:
    case SEMANTIC_TYPE_U16:
        return 16u;
    case SEMANTIC_TYPE_I32:
    case SEMANTIC_TYPE_U32:
        return 32u;
    case SEMANTIC_TYPE_I64:
    case SEMANTIC_TYPE_U64:
        return 64u;
    case SEMANTIC_TYPE_ISIZE:
    case SEMANTIC_TYPE_USIZE:
        return (unsigned)ctx->program->target.pointer_size * 8u;
    default:
        return 0u;
    }
}

unsigned ir_align_u(uint64_t align) {
    return align > 0u ? (unsigned)align : 1u;
}

bool ir_is_mem_agg(const IrContext *ctx, SemanticTypeId tid) {
    if (tid == SEMANTIC_INVALID_ID || tid >= ctx->program->types.count) return false;
    const SemanticType *t = &ctx->program->types.data[tid];
    switch (t->kind) {
    case SEMANTIC_TYPE_STRUCT:
    case SEMANTIC_TYPE_UNION:
    case SEMANTIC_TYPE_VARIANT:
    case SEMANTIC_TYPE_ARRAY:
        return t->size > 16u;
    default:
        return false;
    }
}

bool ir_is_split_module(const IrContext *ctx) {
    return ctx->options->emit_project_id != SEMANTIC_INVALID_ID;
}

bool ir_project_is_local(const IrContext *ctx, uint32_t project_id) {
    return !ir_is_split_module(ctx) || ctx->options->emit_project_id == project_id;
}

bool ir_fn_is_reachable(const IrContext *ctx, SemanticFunctionId fid) {
    if (ctx->skip_all_decls) return false;
    if (ctx->fn_reachable == NULL) return true;
    return fid < ctx->program->functions.count && ctx->fn_reachable[fid];
}

bool ir_global_is_reachable(const IrContext *ctx, SemanticGlobalId gid) {
    if (ctx->skip_all_decls) return false;
    if (ctx->global_reachable == NULL) return true;
    return gid < ctx->program->globals.count && ctx->global_reachable[gid];
}

/* ========================================================================= */
/* Shared LLVM linkage, attribute & memory-copy helpers                      */
/* ========================================================================= */
void ir_apply_linkage_and_vis(
    IrContext *ctx,
    LLVMValueRef gv_or_fn,
    SemanticLinkage linkage,
    bool is_entry_project,
    bool is_definition
) {
    bool is_windows = (ctx->program->target.target.os == SEMANTIC_OS_WINDOWS);

    switch (linkage) {
    case SEMANTIC_LINKAGE_INTERNAL:
        if (!ir_is_split_module(ctx)) {
            LLVMSetLinkage(gv_or_fn, LLVMInternalLinkage);
            LLVMSetVisibility(gv_or_fn, LLVMDefaultVisibility);
        } else {
            LLVMSetLinkage(gv_or_fn, LLVMExternalLinkage);
            LLVMSetVisibility(gv_or_fn, LLVMHiddenVisibility);
        }
        LLVMSetDLLStorageClass(gv_or_fn, LLVMDefaultStorageClass);
        break;

    case SEMANTIC_LINKAGE_EXPORT:
        LLVMSetLinkage(gv_or_fn, LLVMExternalLinkage);
        if (ctx->options->artifact == IR_ARTIFACT_DYNAMIC_LIB && is_entry_project) {
            LLVMSetVisibility(gv_or_fn, LLVMDefaultVisibility);
            if (is_windows && is_definition) {
                LLVMSetDLLStorageClass(gv_or_fn, LLVMDLLExportStorageClass);
            } else {
                LLVMSetDLLStorageClass(gv_or_fn, LLVMDefaultStorageClass);
            }
        } else {
            LLVMSetVisibility(gv_or_fn, LLVMHiddenVisibility);
            LLVMSetDLLStorageClass(gv_or_fn, LLVMDefaultStorageClass);
        }
        break;

    case SEMANTIC_LINKAGE_IMPORT_STATIC:
        LLVMSetLinkage(gv_or_fn, LLVMExternalLinkage);
        LLVMSetVisibility(gv_or_fn, LLVMDefaultVisibility);
        LLVMSetDLLStorageClass(gv_or_fn, LLVMDefaultStorageClass);
        break;

    case SEMANTIC_LINKAGE_IMPORT_DYNAMIC:
        LLVMSetLinkage(gv_or_fn, LLVMExternalLinkage);
        LLVMSetVisibility(gv_or_fn, LLVMDefaultVisibility);
        LLVMSetDLLStorageClass(gv_or_fn, is_windows ? LLVMDLLImportStorageClass : LLVMDefaultStorageClass);
        break;

    case SEMANTIC_LINKAGE_INTRINSIC:
        LLVMSetLinkage(gv_or_fn, LLVMInternalLinkage);
        LLVMSetVisibility(gv_or_fn, LLVMDefaultVisibility);
        LLVMSetDLLStorageClass(gv_or_fn, LLVMDefaultStorageClass);
        break;
    }
}

IrDebugInfoLevel ir_effective_debug_info_level(const SemanticProgram *prog, IrDebugInfoLevel req) {
    if (req != IR_DEBUG_INFO_DEFAULT) {
        return req;
    }
    return (prog != NULL && prog->mode == SEMANTIC_BUILD_MODE_DEBUG)
               ? IR_DEBUG_INFO_FULL
               : IR_DEBUG_INFO_NONE;
}

void ir_add_fn_nounwind(IrContext *ctx, LLVMValueRef fn) {
    unsigned k_nw = LLVMGetEnumAttributeKindForName("nounwind", 8);
    if (k_nw != 0u) {
        LLVMAddAttributeAtIndex(
            fn, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
            LLVMCreateEnumAttribute(ctx->llvm_ctx, k_nw, 0)
        );
    }
}

void ir_add_fn_unwind_attrs(IrContext *ctx, LLVMValueRef fn) {
    if (!ctx->emit_debug_info || fn == NULL) {
        return;
    }
    unsigned k_uw = LLVMGetEnumAttributeKindForName("uwtable", 7);
    if (k_uw != 0u) {
        /* 2 = Async unwind table (standard modern default for debuggers & profilers) */
        LLVMAddAttributeAtIndex(
            fn, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
            LLVMCreateEnumAttribute(ctx->llvm_ctx, k_uw, 2)
        );
    }
    LLVMAddAttributeAtIndex(
        fn, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
        LLVMCreateStringAttribute(ctx->llvm_ctx, "frame-pointer", 13, "all", 3)
    );
}

void ir_add_call_nounwind(IrContext *ctx, LLVMValueRef call_inst) {
    unsigned k_nw = LLVMGetEnumAttributeKindForName("nounwind", 8);
    if (k_nw != 0u) {
        LLVMAddCallSiteAttribute(
            call_inst, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
            LLVMCreateEnumAttribute(ctx->llvm_ctx, k_nw, 0)
        );
    }
}

void ir_emit_memcpy_typed(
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
