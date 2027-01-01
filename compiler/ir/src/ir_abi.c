#include "ir_internal.h"

#include <stdio.h>
#include <string.h>

static bool is_aggregate_type(SemanticTypeKind k) {
    return k == SEMANTIC_TYPE_STRUCT || k == SEMANTIC_TYPE_UNION;
}

static SemanticTypeKind scalar_ext_base_kind(const SemanticProgram *prog, SemanticTypeId tid) {
    const SemanticType *t = &prog->types.data[tid];
    if (t->kind == SEMANTIC_TYPE_ENUM) {
        return prog->types.data[t->data.enum_info.underlying_type_id].kind;
    }
    return t->kind;
}

/* Windows x86-32 MSVC ABI passes records with explicit over-alignment > 4 indirectly via ptr */
static bool has_explicit_overalign_gt4(const SemanticProgram *prog, SemanticTypeId tid) {
    const SemanticType *t = &prog->types.data[tid];
    if (t->kind == SEMANTIC_TYPE_ARRAY) {
        return has_explicit_overalign_gt4(prog, t->data.array_info.element_type_id);
    }
    if (t->kind == SEMANTIC_TYPE_STRUCT || t->kind == SEMANTIC_TYPE_UNION) {
        uint64_t max_field_align = 1u;
        for (size_t i = 0; i < t->data.record.fields.count; ++i) {
            SemanticTypeId ftid = t->data.record.fields.data[i].type_id;
            uint64_t fa = prog->types.data[ftid].align;
            if (fa > max_field_align) max_field_align = fa;
        }
        if (t->align > 4u && t->align > max_field_align) {
            return true;
        }
        for (size_t i = 0; i < t->data.record.fields.count; ++i) {
            if (has_explicit_overalign_gt4(prog, t->data.record.fields.data[i].type_id)) {
                return true;
            }
        }
    }
    return false;
}

/* Unadjusted (natural) alignment of a struct/union ignoring explicit @align on the record itself.
 * Matches Clang ASTContext::getTypeUnadjustedAlign used by Linux AAPCS64 §6.8.2 (Rules C.8 / C.12). */
static uint64_t record_unadjusted_align(const SemanticProgram *prog, SemanticTypeId tid) {
    const SemanticType *t = &prog->types.data[tid];
    if (t->kind != SEMANTIC_TYPE_STRUCT && t->kind != SEMANTIC_TYPE_UNION) {
        return t->align;
    }
    uint64_t max_align = 1u;
    for (size_t i = 0; i < t->data.record.fields.count; ++i) {
        uint64_t fa = prog->types.data[t->data.record.fields.data[i].type_id].align;
        if (fa > max_align) max_align = fa;
    }
    return max_align;
}

/* Windows x86-32 MinGW (GNU) returns single-element float/double aggregates in x87 ST(0)
 * instead of EAX/EAX:EDX, provided there is no extra padding beyond the scalar element. */
static LLVMTypeRef x86_mingw_single_float_return_type(IrContext *ctx, SemanticTypeId tid) {
    const SemanticProgram *prog = ctx->program;
    const SemanticType *t = &prog->types.data[tid];
    switch (t->kind) {
    case SEMANTIC_TYPE_F32:
        return ctx->f32_ty;
    case SEMANTIC_TYPE_F64:
        return ctx->f64_ty;
    case SEMANTIC_TYPE_ARRAY:
        if (t->data.array_info.length != 1u) return NULL;
        return x86_mingw_single_float_return_type(ctx, t->data.array_info.element_type_id);
    case SEMANTIC_TYPE_STRUCT:
    case SEMANTIC_TYPE_UNION: {
        if (t->data.record.fields.count != 1u) return NULL;
        SemanticTypeId ftid = t->data.record.fields.data[0].type_id;
        if (prog->types.data[ftid].size != t->size) return NULL;
        return x86_mingw_single_float_return_type(ctx, ftid);
    }
    default:
        return NULL;
    }
}

/* ========================================================================= */
/* AArch64 HFA detection                                                     */
/* ========================================================================= */
static bool check_hfa_recursive(
    const SemanticProgram *prog,
    SemanticTypeId tid,
    SemanticTypeKind *io_base_kind,
    uint32_t *io_count
) {
    const SemanticType *t = &prog->types.data[tid];
    switch (t->kind) {
    case SEMANTIC_TYPE_F32:
    case SEMANTIC_TYPE_F64:
        if (*io_base_kind == SEMANTIC_TYPE_BOOL) {
            *io_base_kind = t->kind;
        } else if (*io_base_kind != t->kind) {
            return false;
        }
        *io_count += 1u;
        return *io_count <= 4u;
    case SEMANTIC_TYPE_ARRAY: {
        if (t->data.array_info.length > 4u) return false;
        for (uint64_t i = 0; i < t->data.array_info.length; ++i) {
            if (!check_hfa_recursive(prog, t->data.array_info.element_type_id, io_base_kind, io_count)) {
                return false;
            }
        }
        return true;
    }
    case SEMANTIC_TYPE_STRUCT: {
        uint32_t before = *io_count;
        for (size_t i = 0; i < t->data.record.fields.count; ++i) {
            if (!check_hfa_recursive(prog, t->data.record.fields.data[i].type_id, io_base_kind, io_count)) {
                return false;
            }
        }
        uint32_t added = *io_count - before;
        if (added == 0u) return false;
        uint64_t elem_sz = (*io_base_kind == SEMANTIC_TYPE_F32) ? 4u : 8u;
        return (uint64_t)added * elem_sz == t->size;
    }
    case SEMANTIC_TYPE_UNION: {
        uint32_t max_branch = 0u;
        for (size_t i = 0; i < t->data.record.fields.count; ++i) {
            uint32_t branch_cnt = 0u;
            if (!check_hfa_recursive(prog, t->data.record.fields.data[i].type_id, io_base_kind, &branch_cnt)) {
                return false;
            }
            if (branch_cnt > max_branch) max_branch = branch_cnt;
        }
        if (max_branch == 0u || *io_count + max_branch > 4u) return false;
        uint64_t elem_sz = (*io_base_kind == SEMANTIC_TYPE_F32) ? 4u : 8u;
        if ((uint64_t)max_branch * elem_sz != t->size) return false;
        *io_count += max_branch;
        return true;
    }
    default:
        return false;
    }
}

/* ========================================================================= */
/* System V AMD64 eightbyte classification                                   */
/* ========================================================================= */
typedef enum SysVClass {
    SYSV_NO_CLASS = 0,
    SYSV_SSE = 1,
    SYSV_INTEGER = 2,
    SYSV_MEMORY = 3,
} SysVClass;

static SysVClass sysv_merge(SysVClass a, SysVClass b) {
    if (a == b) return a;
    if (a == SYSV_NO_CLASS) return b;
    if (b == SYSV_NO_CLASS) return a;
    if (a == SYSV_MEMORY || b == SYSV_MEMORY) return SYSV_MEMORY;
    if (a == SYSV_INTEGER || b == SYSV_INTEGER) return SYSV_INTEGER;
    return SYSV_SSE;
}

typedef struct SysVEightbytes {
    SysVClass cls[2];
    bool has_f32_lo[2];
    bool has_f32_hi[2];
    bool has_f64[2];
} SysVEightbytes;

static void sysv_classify_field(
    const SemanticProgram *prog,
    SemanticTypeId tid,
    uint64_t base_off,
    SysVEightbytes *eb
) {
    const SemanticType *t = &prog->types.data[tid];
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
    case SEMANTIC_TYPE_ENUM:
    case SEMANTIC_TYPE_REFERENCE:
    case SEMANTIC_TYPE_FUNCTION: {
        uint64_t first = base_off / 8u;
        uint64_t last = (base_off + t->size - 1u) / 8u;
        for (uint64_t e = first; e <= last && e < 2u; ++e) {
            eb->cls[e] = sysv_merge(eb->cls[e], SYSV_INTEGER);
        }
        break;
    }
    case SEMANTIC_TYPE_F32: {
        uint64_t e = base_off / 8u;
        if (e < 2u) {
            eb->cls[e] = sysv_merge(eb->cls[e], SYSV_SSE);
            if ((base_off % 8u) == 0u) eb->has_f32_lo[e] = true;
            else eb->has_f32_hi[e] = true;
        }
        break;
    }
    case SEMANTIC_TYPE_F64: {
        uint64_t e = base_off / 8u;
        if (e < 2u) {
            eb->cls[e] = sysv_merge(eb->cls[e], SYSV_SSE);
            eb->has_f64[e] = true;
        }
        break;
    }
    case SEMANTIC_TYPE_ARRAY: {
        uint64_t esz = prog->types.data[t->data.array_info.element_type_id].size;
        for (uint64_t i = 0; i < t->data.array_info.length; ++i) {
            sysv_classify_field(prog, t->data.array_info.element_type_id, base_off + i * esz, eb);
        }
        break;
    }
    case SEMANTIC_TYPE_STRUCT: {
        for (size_t i = 0; i < t->data.record.fields.count; ++i) {
            const SemanticFieldLayout *f = &t->data.record.fields.data[i];
            sysv_classify_field(prog, f->type_id, base_off + f->offset, eb);
        }
        break;
    }
    case SEMANTIC_TYPE_UNION: {
        for (size_t i = 0; i < t->data.record.fields.count; ++i) {
            const SemanticFieldLayout *f = &t->data.record.fields.data[i];
            sysv_classify_field(prog, f->type_id, base_off, eb);
        }
        break;
    }
    default:
        eb->cls[0] = SYSV_MEMORY;
        eb->cls[1] = SYSV_MEMORY;
        break;
    }
}

static LLVMTypeRef sysv_eightbyte_llvm_type(
    IrContext *ctx,
    const SysVEightbytes *eb,
    size_t idx,
    uint64_t total_size
) {
    uint64_t rem = total_size - (uint64_t)idx * 8u;
    uint64_t bytes = rem > 8u ? 8u : rem;
    if (eb->cls[idx] == SYSV_SSE) {
        if (eb->has_f64[idx]) return ctx->f64_ty;
        if (eb->has_f32_hi[idx]) return LLVMVectorType(ctx->f32_ty, 2);
        return ctx->f32_ty;
    }
    return LLVMIntTypeInContext(ctx->llvm_ctx, (unsigned)(bytes * 8u));
}

static LLVMTypeRef int_type_for_pow2_size(IrContext *ctx, uint64_t size) {
    switch (size) {
    case 1u: return ctx->i8_ty;
    case 2u: return ctx->i16_ty;
    case 4u: return ctx->i32_ty;
    case 8u: return ctx->i64_ty;
    default: return NULL;
    }
}

/* ========================================================================= */
/* Per-argument / return classification across all 4 C ABIs                  */
/* ========================================================================= */
static IrAbiArgInfo classify_value_c_abi(
    IrContext *ctx,
    SemanticTypeId tid,
    bool is_return,
    int *free_int,
    int *free_sse
) {
    const SemanticTarget target = ctx->program->target.target;
    const SemanticType *t = &ctx->program->types.data[tid];
    LLVMTypeRef orig_ty = ir_get_llvm_type(ctx, tid);

    IrAbiArgInfo info;
    memset(&info, 0, sizeof(info));
    info.kind = IR_ABI_ARG_DIRECT;
    info.orig_tid = tid;
    info.orig_ty = orig_ty;
    info.coerced_ty = orig_ty;
    info.align = ir_align_u(t->align);

    /* Non-aggregates: direct scalar/ptr; narrow int / bool extension attrs per target C ABI */
    if (!is_aggregate_type(t->kind)) {
        SemanticTypeKind bk = scalar_ext_base_kind(ctx->program, tid);
        bool needs_narrow_ext =
            (target.arch == SEMANTIC_ARCH_X86) ||
            (target.arch == SEMANTIC_ARCH_X86_64 && target.os != SEMANTIC_OS_WINDOWS) ||
            (target.arch == SEMANTIC_ARCH_AARCH64 && target.os == SEMANTIC_OS_MACOS);
        bool needs_bool_zext =
            needs_narrow_ext ||
            (target.os == SEMANTIC_OS_WINDOWS && target.arch == SEMANTIC_ARCH_X86_64);
        if (bk == SEMANTIC_TYPE_BOOL) {
            info.is_zeroext = needs_bool_zext;
        } else if (needs_narrow_ext) {
            if (bk == SEMANTIC_TYPE_I8 || bk == SEMANTIC_TYPE_I16) {
                info.is_signext = true;
            } else if (bk == SEMANTIC_TYPE_U8 || bk == SEMANTIC_TYPE_U16) {
                info.is_zeroext = true;
            }
        }
        if (!is_return && target.arch == SEMANTIC_ARCH_X86_64 && target.os != SEMANTIC_OS_WINDOWS) {
            if (t->kind == SEMANTIC_TYPE_F32 || t->kind == SEMANTIC_TYPE_F64) {
                if (*free_sse > 0) *free_sse -= 1;
            } else {
                if (*free_int > 0) *free_int -= 1;
            }
        }
        return info;
    }

    /* 1. Windows x64 */
    if (target.os == SEMANTIC_OS_WINDOWS && target.arch == SEMANTIC_ARCH_X86_64) {
        LLVMTypeRef ity = int_type_for_pow2_size(ctx, t->size);
        if (ity != NULL) {
            info.kind = IR_ABI_ARG_DIRECT;
            info.coerced_ty = ity;
        } else if (is_return) {
            info.kind = IR_ABI_ARG_SRET;
        } else {
            info.kind = IR_ABI_ARG_INDIRECT;
        }
        return info;
    }

    /* 2. 32-bit x86 (Linux & Windows) */
    if (target.arch == SEMANTIC_ARCH_X86) {
        if (is_return) {
            if (target.os == SEMANTIC_OS_WINDOWS) {
                LLVMTypeRef ity = int_type_for_pow2_size(ctx, t->size);
                if (ity != NULL) {
                    if (target.abi == SEMANTIC_ABI_GNU) {
                        LLVMTypeRef fty = x86_mingw_single_float_return_type(ctx, tid);
                        if (fty != NULL) {
                            info.kind = IR_ABI_ARG_DIRECT;
                            info.coerced_ty = fty;
                            return info;
                        }
                    }
                    info.kind = IR_ABI_ARG_DIRECT;
                    info.coerced_ty = ity;
                    return info;
                }
            }
            info.kind = IR_ABI_ARG_SRET;
            return info;
        }
        if (target.os == SEMANTIC_OS_WINDOWS &&
            target.abi == SEMANTIC_ABI_MSVC &&
            has_explicit_overalign_gt4(ctx->program, tid)) {
            info.kind = IR_ABI_ARG_INDIRECT;
            return info;
        }
        info.kind = IR_ABI_ARG_BYVAL;
        info.align = 4u;
        return info;
    }

    /* 3. AArch64 (Linux / macOS Darwin / Windows) */
    if (target.arch == SEMANTIC_ARCH_AARCH64) {
        SemanticTypeKind hfa_base = SEMANTIC_TYPE_BOOL;
        uint32_t hfa_cnt = 0u;
        if (check_hfa_recursive(ctx->program, tid, &hfa_base, &hfa_cnt) && hfa_cnt >= 1u && hfa_cnt <= 4u) {
            LLVMTypeRef fty = (hfa_base == SEMANTIC_TYPE_F32) ? ctx->f32_ty : ctx->f64_ty;
            info.kind = IR_ABI_ARG_DIRECT;
            info.coerced_ty = LLVMArrayType2(fty, (uint64_t)hfa_cnt);
            if (!is_return && target.os == SEMANTIC_OS_LINUX) {
                uint64_t unadj = record_unadjusted_align(ctx->program, tid);
                info.alignstack = (unadj >= 16u) ? 16u : 8u;
            }
            return info;
        }
        if (t->size > 16u) {
            info.kind = is_return ? IR_ABI_ARG_SRET : IR_ABI_ARG_INDIRECT;
            return info;
        }
        info.kind = IR_ABI_ARG_DIRECT;
        uint64_t aarch64_align = (!is_return && target.os == SEMANTIC_OS_LINUX)
            ? record_unadjusted_align(ctx->program, tid)
            : t->align;
        if (t->size == 16u && aarch64_align >= 16u) {
            info.coerced_ty = LLVMIntTypeInContext(ctx->llvm_ctx, 128u);
        } else if (t->size <= 8u) {
            if (!is_return) {
                /* All three AArch64 OSes pass <= 8B non-HFA composites in 8-byte GPR / stack slot */
                info.coerced_ty = ctx->i64_ty;
            } else {
                info.coerced_ty = LLVMIntTypeInContext(ctx->llvm_ctx, (unsigned)(t->size * 8u));
            }
        } else {
            /* 9..16 bytes */
            info.coerced_ty = LLVMArrayType2(ctx->i64_ty, 2u);
        }
        return info;
    }

    /* 4. System V AMD64 (Linux x86_64 & macOS x86_64) */
    if (t->size > 16u) {
        if (is_return) {
            info.kind = IR_ABI_ARG_SRET;
            *free_int -= 1;
        } else {
            info.kind = IR_ABI_ARG_BYVAL;
            if (info.align < 8u) info.align = 8u;
        }
        return info;
    }

    SysVEightbytes eb;
    memset(&eb, 0, sizeof(eb));
    sysv_classify_field(ctx->program, tid, 0u, &eb);

    if (eb.cls[0] == SYSV_MEMORY || eb.cls[1] == SYSV_MEMORY) {
        if (is_return) {
            info.kind = IR_ABI_ARG_SRET;
            *free_int -= 1;
        } else {
            info.kind = IR_ABI_ARG_BYVAL;
            if (info.align < 8u) info.align = 8u;
        }
        return info;
    }

    bool has_eb1 = (t->size > 8u && eb.cls[1] != SYSV_NO_CLASS);
    int need_int = 0;
    int need_sse = 0;
    if (eb.cls[0] == SYSV_INTEGER) need_int += 1;
    else if (eb.cls[0] == SYSV_SSE) need_sse += 1;
    if (has_eb1) {
        if (eb.cls[1] == SYSV_INTEGER) need_int += 1;
        else if (eb.cls[1] == SYSV_SSE) need_sse += 1;
    }

    if (!is_return && (need_int > *free_int || need_sse > *free_sse)) {
        info.kind = IR_ABI_ARG_BYVAL;
        if (info.align < 8u) info.align = 8u;
        return info;
    }
    if (!is_return) {
        *free_int -= need_int;
        *free_sse -= need_sse;
    }

    info.kind = IR_ABI_ARG_DIRECT;
    if (!has_eb1) {
        info.coerced_ty = sysv_eightbyte_llvm_type(ctx, &eb, 0u, t->size > 8u ? 8u : t->size);
    } else {
        info.is_sysv_two_eb = true;
        info.eb_tys[0] = sysv_eightbyte_llvm_type(ctx, &eb, 0u, t->size);
        info.eb_tys[1] = sysv_eightbyte_llvm_type(ctx, &eb, 1u, t->size);
        info.coerced_ty = LLVMStructTypeInContext(ctx->llvm_ctx, info.eb_tys, 2, 0);
    }
    return info;
}

unsigned ir_abi_default_call_conv(const IrContext *ctx) {
    const SemanticTarget target = ctx->program->target.target;
    /* On Windows x86_64, LLVM's fastcc still passes 256-bit YMM vectors indirectly via pointer
     * (forcing 32B stack alignment and spill). Native x86_vectorcallcc passes up to 6 XMM/YMM/ZMM
     * vectors directly in ymm0..ymm5 while preserving Win64 callee-saved xmm6..xmm15. */
    if (target.os == SEMANTIC_OS_WINDOWS && target.arch == SEMANTIC_ARCH_X86_64) {
        return LLVMX86VectorCallCallConv;
    }
    return LLVMFastCallConv;
}

const IrAbiFnSig *ir_abi_get_fn_sig(IrContext *ctx, SemanticTypeId func_tid) {
    if (func_tid >= ctx->program->types.count) return NULL;
    if (ctx->abi_sigs[func_tid] != NULL) return ctx->abi_sigs[func_tid];

    const SemanticType *ft = &ctx->program->types.data[func_tid];
    IrAbiFnSig *sig = (IrAbiFnSig *)ae_arena_calloc(ctx->type_arena, 1, sizeof(IrAbiFnSig));
    size_t pcount = ft->data.func_info.parameter_types.count;
    sig->param_count = pcount;
    if (pcount > 0) {
        sig->params = (IrAbiArgInfo *)ae_arena_calloc(ctx->type_arena, pcount, sizeof(IrAbiArgInfo));
    }

    SemanticCallConv cc = ft->data.func_info.call_conv;
    sig->is_default_cc = (cc == SEMANTIC_CALL_CONV_DEFAULT);
    const SemanticTarget target = ctx->program->target.target;
    if (sig->is_default_cc) {
        sig->llvm_call_conv = ir_abi_default_call_conv(ctx);
    } else if (cc == SEMANTIC_CALL_CONV_SYSTEM &&
               target.os == SEMANTIC_OS_WINDOWS &&
               target.arch == SEMANTIC_ARCH_X86) {
        sig->llvm_call_conv = LLVMX86StdcallCallConv;
    } else {
        sig->llvm_call_conv = LLVMCCallConv;
    }

    if (cc == SEMANTIC_CALL_CONV_DEFAULT) {
        /* Internal aelang calling convention: direct pass/return for scalars and small aggregates (<= 16B);
         * indirect pointer / sret for large aggregates (> 16B) to avoid LLVM FCA scalarization blowup. */
        if (ft->data.func_info.return_kind == SEMANTIC_RETURN_VALUE) {
            SemanticTypeId rtid = ft->data.func_info.return_type_id;
            sig->ret.orig_tid = rtid;
            sig->ret.orig_ty = ir_get_llvm_type(ctx, rtid);
            sig->ret.align = ir_align_u(ctx->program->types.data[rtid].align);
            if (ir_is_mem_agg(ctx, rtid)) {
                sig->ret.kind = IR_ABI_ARG_SRET;
            } else {
                sig->ret.kind = IR_ABI_ARG_DIRECT;
                sig->ret.coerced_ty = sig->ret.orig_ty;
            }
        } else {
            sig->ret.kind = IR_ABI_ARG_IGNORE;
        }
        for (size_t i = 0; i < pcount; ++i) {
            SemanticTypeId ptid = ft->data.func_info.parameter_types.data[i];
            sig->params[i].orig_tid = ptid;
            sig->params[i].orig_ty = ir_get_llvm_type(ctx, ptid);
            sig->params[i].align = ir_align_u(ctx->program->types.data[ptid].align);
            if (ir_is_mem_agg(ctx, ptid)) {
                sig->params[i].kind = IR_ABI_ARG_INDIRECT;
            } else {
                sig->params[i].kind = IR_ABI_ARG_DIRECT;
                sig->params[i].coerced_ty = sig->params[i].orig_ty;
            }
        }
    } else {
        /* Explicit C ABI (cdecl / system) */
        int free_int = 6;
        int free_sse = 8;
        if (ft->data.func_info.return_kind == SEMANTIC_RETURN_VALUE) {
            sig->ret = classify_value_c_abi(ctx, ft->data.func_info.return_type_id, true, &free_int, &free_sse);
        } else {
            sig->ret.kind = IR_ABI_ARG_IGNORE;
        }
        for (size_t i = 0; i < pcount; ++i) {
            sig->params[i] = classify_value_c_abi(ctx, ft->data.func_info.parameter_types.data[i], false, &free_int, &free_sse);
        }
    }

    sig->has_sret = (sig->ret.kind == IR_ABI_ARG_SRET);
    LLVMTypeRef llvm_ret_ty = (sig->ret.kind == IR_ABI_ARG_DIRECT) ? sig->ret.coerced_ty : ctx->void_ty;

    size_t llvm_pcnt = pcount + (sig->has_sret ? 1u : 0u);
    LLVMTypeRef *llvm_ptys = NULL;
    if (llvm_pcnt > 0) {
        llvm_ptys = (LLVMTypeRef *)ae_arena_calloc(ctx->scratch_arena, llvm_pcnt, sizeof(LLVMTypeRef));
        size_t out_i = 0;
        if (sig->has_sret) {
            llvm_ptys[out_i++] = ctx->ptr_ty;
        }
        for (size_t i = 0; i < pcount; ++i) {
            if (sig->params[i].kind == IR_ABI_ARG_DIRECT) {
                llvm_ptys[out_i++] = sig->params[i].coerced_ty;
            } else {
                llvm_ptys[out_i++] = ctx->ptr_ty;
            }
        }
    }

    sig->llvm_fn_type = LLVMFunctionType(llvm_ret_ty, llvm_ptys, (unsigned)llvm_pcnt, 0);
    ctx->abi_sigs[func_tid] = sig;
    return sig;
}

static bool sig_needs_win32_msvc_stdcall_mangle(const IrContext *ctx, const IrAbiFnSig *sig) {
    const SemanticTarget target = ctx->program->target.target;
    if (sig->llvm_call_conv != LLVMX86StdcallCallConv ||
        target.os != SEMANTIC_OS_WINDOWS ||
        target.arch != SEMANTIC_ARCH_X86 ||
        target.abi != SEMANTIC_ABI_MSVC) {
        return false;
    }
    for (size_t i = 0; i < sig->param_count; ++i) {
        if (sig->params[i].kind == IR_ABI_ARG_INDIRECT) {
            return true;
        }
    }
    return false;
}

/* On windows-x86-msvc, __stdcall functions with over-aligned (>4B) struct params pass them
 * indirectly via a 4-byte pointer (callee pops 4 bytes), yet MSVC decorates the symbol using
 * the source-level parameter byte sum (@N, excluding sret). Emit an explicit \01_<name>@<N>
 * literal COFF name so LLVM's x86_stdcallcc mangler does not miscompute @4 from the pointer. */
char *ir_abi_llvm_func_name(IrContext *ctx, StringView link_name, const IrAbiFnSig *sig) {
    if (!sig_needs_win32_msvc_stdcall_mangle(ctx, sig)) {
        return ir_sv_to_cstr(ctx->scratch_arena, link_name);
    }
    uint64_t arg_bytes = 0u;
    for (size_t i = 0; i < sig->param_count; ++i) {
        uint64_t sz = ctx->program->types.data[sig->params[i].orig_tid].size;
        uint64_t aligned = ((sz + 3u) / 4u) * 4u;
        if (aligned < 4u) aligned = 4u;
        arg_bytes += aligned;
    }
    char suffix[32];
    int n = snprintf(suffix, sizeof(suffix), "@%llu", (unsigned long long)arg_bytes);
    size_t slen = (n > 0) ? (size_t)n : 0u;
    size_t total = 2u + link_name.length + slen;
    char *buf = (char *)ae_arena_calloc(ctx->scratch_arena, total + 1u, 1u);
    buf[0] = '\x01';
    buf[1] = '_';
    if (link_name.length > 0u) {
        memcpy(buf + 2u, link_name.data, link_name.length);
    }
    if (slen > 0u) {
        memcpy(buf + 2u + link_name.length, suffix, slen);
    }
    buf[total] = '\0';
    return buf;
}

static void add_attr_target(
    IrContext *ctx,
    LLVMValueRef target,
    bool is_call,
    LLVMAttributeIndex idx,
    LLVMAttributeRef attr
) {
    (void)ctx;
    if (is_call) {
        LLVMAddCallSiteAttribute(target, idx, attr);
    } else {
        LLVMAddAttributeAtIndex(target, idx, attr);
    }
}

static void add_bool_range_attr(
    IrContext *ctx,
    LLVMValueRef target,
    bool is_call,
    LLVMAttributeIndex idx,
    const IrAbiArgInfo *info
) {
#if defined(AE_LLVM_VERSION_MAJOR) && AE_LLVM_VERSION_MAJOR >= 19
    if (info->kind != IR_ABI_ARG_DIRECT || info->coerced_ty != ctx->i8_ty) {
        return;
    }
    if (info->orig_tid == SEMANTIC_INVALID_ID ||
        ctx->program->types.data[info->orig_tid].kind != SEMANTIC_TYPE_BOOL) {
        return;
    }
    unsigned k_range = LLVMGetEnumAttributeKindForName("range", 5);
    if (k_range != 0u) {
        uint64_t lo = 0u;
        uint64_t hi = 2u;
        add_attr_target(
            ctx, target, is_call, idx,
            LLVMCreateConstantRangeAttribute(ctx->llvm_ctx, k_range, 8u, &lo, &hi)
        );
    }
#else
    (void)ctx;
    (void)target;
    (void)is_call;
    (void)idx;
    (void)info;
#endif
}

static void apply_sig_attrs_common(
    IrContext *ctx,
    LLVMValueRef target,
    bool is_call,
    const IrAbiFnSig *sig,
    bool is_guaranteed_noreturn
) {
    unsigned k_nounwind = LLVMGetEnumAttributeKindForName("nounwind", 8);
    unsigned k_noreturn = LLVMGetEnumAttributeKindForName("noreturn", 8);
    unsigned k_cold = LLVMGetEnumAttributeKindForName("cold", 4);
    unsigned k_zext = LLVMGetEnumAttributeKindForName("zeroext", 7);
    unsigned k_sext = LLVMGetEnumAttributeKindForName("signext", 7);
    unsigned k_byval = LLVMGetEnumAttributeKindForName("byval", 5);
    unsigned k_sret = LLVMGetEnumAttributeKindForName("sret", 4);
    unsigned k_align = LLVMGetEnumAttributeKindForName("align", 5);
    unsigned k_alignstack = LLVMGetEnumAttributeKindForName("alignstack", 10);
    unsigned k_noalias = LLVMGetEnumAttributeKindForName("noalias", 7);
    unsigned k_readonly = LLVMGetEnumAttributeKindForName("readonly", 8);
    unsigned k_nonnull = LLVMGetEnumAttributeKindForName("nonnull", 7);
    unsigned k_noundef = LLVMGetEnumAttributeKindForName("noundef", 7);
    unsigned k_deref = LLVMGetEnumAttributeKindForName("dereferenceable", 15);

    if (k_nounwind != 0u) {
        add_attr_target(ctx, target, is_call, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
                        LLVMCreateEnumAttribute(ctx->llvm_ctx, k_nounwind, 0));
    }
    /* Guardrail: only emit noreturn/cold for guaranteed-never-returning internal aelang definitions
     * (never for @import declarations or indirect function pointer calls). */
    if (is_guaranteed_noreturn) {
        if (k_noreturn != 0u) {
            add_attr_target(ctx, target, is_call, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
                            LLVMCreateEnumAttribute(ctx->llvm_ctx, k_noreturn, 0));
        }
        if (k_cold != 0u) {
            add_attr_target(ctx, target, is_call, (LLVMAttributeIndex)LLVMAttributeFunctionIndex,
                            LLVMCreateEnumAttribute(ctx->llvm_ctx, k_cold, 0));
        }
    }

    if (sig->ret.kind == IR_ABI_ARG_DIRECT) {
        if (sig->ret.is_zeroext && k_zext != 0u) {
            add_attr_target(ctx, target, is_call, LLVMAttributeReturnIndex,
                            LLVMCreateEnumAttribute(ctx->llvm_ctx, k_zext, 0));
        } else if (sig->ret.is_signext && k_sext != 0u) {
            add_attr_target(ctx, target, is_call, LLVMAttributeReturnIndex,
                            LLVMCreateEnumAttribute(ctx->llvm_ctx, k_sext, 0));
        }
        add_bool_range_attr(ctx, target, is_call, LLVMAttributeReturnIndex, &sig->ret);
    }

    unsigned llvm_idx = 1u;
    if (sig->has_sret) {
        uint64_t ret_sz = ctx->program->types.data[sig->ret.orig_tid].size;
        if (k_sret != 0u) {
            add_attr_target(ctx, target, is_call, llvm_idx,
                            LLVMCreateTypeAttribute(ctx->llvm_ctx, k_sret, sig->ret.orig_ty));
        }
        if (k_align != 0u) {
            add_attr_target(ctx, target, is_call, llvm_idx,
                            LLVMCreateEnumAttribute(ctx->llvm_ctx, k_align, sig->ret.align));
        }
        if (k_noalias != 0u) {
            add_attr_target(ctx, target, is_call, llvm_idx,
                            LLVMCreateEnumAttribute(ctx->llvm_ctx, k_noalias, 0));
        }
        if (k_nonnull != 0u) {
            add_attr_target(ctx, target, is_call, llvm_idx,
                            LLVMCreateEnumAttribute(ctx->llvm_ctx, k_nonnull, 0));
        }
        if (k_noundef != 0u) {
            add_attr_target(ctx, target, is_call, llvm_idx,
                            LLVMCreateEnumAttribute(ctx->llvm_ctx, k_noundef, 0));
        }
        if (k_deref != 0u && ret_sz > 0u) {
            add_attr_target(ctx, target, is_call, llvm_idx,
                            LLVMCreateEnumAttribute(ctx->llvm_ctx, k_deref, ret_sz));
        }
        llvm_idx += 1u;
    }

    for (size_t i = 0; i < sig->param_count; ++i) {
        const IrAbiArgInfo *p = &sig->params[i];
        if (p->kind == IR_ABI_ARG_DIRECT) {
            if (p->is_zeroext && k_zext != 0u) {
                add_attr_target(ctx, target, is_call, llvm_idx,
                                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_zext, 0));
            } else if (p->is_signext && k_sext != 0u) {
                add_attr_target(ctx, target, is_call, llvm_idx,
                                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_sext, 0));
            }
            if (p->alignstack > 0u && k_alignstack != 0u) {
                add_attr_target(ctx, target, is_call, llvm_idx,
                                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_alignstack, p->alignstack));
            }
            /* Note: never add noundef to ordinary scalar params (protects @var_uninit reads). */
            add_bool_range_attr(ctx, target, is_call, llvm_idx, p);
        } else if (p->kind == IR_ABI_ARG_BYVAL) {
            if (k_byval != 0u) {
                add_attr_target(ctx, target, is_call, llvm_idx,
                                LLVMCreateTypeAttribute(ctx->llvm_ctx, k_byval, p->orig_ty));
            }
            if (k_align != 0u) {
                add_attr_target(ctx, target, is_call, llvm_idx,
                                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_align, p->align));
            }
        } else if (p->kind == IR_ABI_ARG_INDIRECT) {
            uint64_t param_sz = ctx->program->types.data[p->orig_tid].size;
            if (sig->is_default_cc) {
                if (k_noalias != 0u) {
                    add_attr_target(ctx, target, is_call, llvm_idx,
                                    LLVMCreateEnumAttribute(ctx->llvm_ctx, k_noalias, 0));
                }
                if (k_readonly != 0u) {
                    add_attr_target(ctx, target, is_call, llvm_idx,
                                    LLVMCreateEnumAttribute(ctx->llvm_ctx, k_readonly, 0));
                }
            }
            if (k_nonnull != 0u) {
                add_attr_target(ctx, target, is_call, llvm_idx,
                                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_nonnull, 0));
            }
            if (k_noundef != 0u) {
                add_attr_target(ctx, target, is_call, llvm_idx,
                                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_noundef, 0));
            }
            if (k_align != 0u) {
                add_attr_target(ctx, target, is_call, llvm_idx,
                                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_align, p->align));
            }
            if (k_deref != 0u && param_sz > 0u) {
                add_attr_target(ctx, target, is_call, llvm_idx,
                                LLVMCreateEnumAttribute(ctx->llvm_ctx, k_deref, param_sz));
            }
        }
        llvm_idx += 1u;
    }
}

void ir_abi_apply_fn_attrs(IrContext *ctx, LLVMValueRef fn, const IrAbiFnSig *sig, bool is_guaranteed_noreturn) {
    LLVMSetFunctionCallConv(fn, sig->llvm_call_conv);
    apply_sig_attrs_common(ctx, fn, false, sig, is_guaranteed_noreturn);
}

void ir_abi_apply_call_attrs(IrContext *ctx, LLVMValueRef call_inst, const IrAbiFnSig *sig, bool is_guaranteed_noreturn) {
    LLVMSetInstructionCallConv(call_inst, sig->llvm_call_conv);
    apply_sig_attrs_common(ctx, call_inst, true, sig, is_guaranteed_noreturn);
}

static void emit_lifetime_intrinsic(
    IrContext *ctx,
    bool is_start,
    LLVMValueRef alloca_ptr,
    uint64_t size
) {
    if (alloca_ptr == NULL) return;
    const char *name = is_start ? "llvm.lifetime.start" : "llvm.lifetime.end";
    unsigned iid = LLVMLookupIntrinsicID(name, strlen(name));
    if (iid == 0u) return;
    LLVMTypeRef overloads[1] = {ctx->ptr_ty};
    size_t overload_cnt = LLVMIntrinsicIsOverloaded(iid) ? 1u : 0u;
    LLVMValueRef ifn = LLVMGetIntrinsicDeclaration(
        ctx->module, iid, overload_cnt ? overloads : NULL, overload_cnt
    );
    LLVMTypeRef ifn_ty = LLVMIntrinsicGetType(
        ctx->llvm_ctx, iid, overload_cnt ? overloads : NULL, overload_cnt
    );
    unsigned pcnt = LLVMCountParamTypes(ifn_ty);
    if (pcnt == 1u) {
        /* LLVM 22+: void @llvm.lifetime.{start,end}(ptr) */
        LLVMBuildCall2(ctx->builder, ifn_ty, ifn, &alloca_ptr, 1u, "");
    } else if (pcnt == 2u) {
        /* LLVM 18-21: void @llvm.lifetime.{start,end}.p0(i64, ptr) */
        LLVMValueRef args[2] = {LLVMConstInt(ctx->i64_ty, size, 0), alloca_ptr};
        LLVMBuildCall2(ctx->builder, ifn_ty, ifn, args, 2u, "");
    }
}

void ir_emit_lifetime_start(IrContext *ctx, LLVMValueRef alloca_ptr, uint64_t size) {
    emit_lifetime_intrinsic(ctx, true, alloca_ptr, size);
}

void ir_emit_lifetime_end(IrContext *ctx, LLVMValueRef alloca_ptr, uint64_t size) {
    emit_lifetime_intrinsic(ctx, false, alloca_ptr, size);
}

LLVMValueRef ir_abi_create_entry_alloca(
    IrContext *ctx,
    LLVMValueRef fn,
    LLVMTypeRef ty,
    unsigned align,
    const char *name
) {
    LLVMBuilderRef tmp = LLVMCreateBuilderInContext(ctx->llvm_ctx);
    LLVMBasicBlockRef entry = LLVMGetEntryBasicBlock(fn);
    LLVMValueRef first = LLVMGetFirstInstruction(entry);
    if (first != NULL) {
        LLVMPositionBuilderBefore(tmp, first);
    } else {
        LLVMPositionBuilderAtEnd(tmp, entry);
    }
    LLVMValueRef alloca_val = LLVMBuildAlloca(tmp, ty, name);
    LLVMSetAlignment(alloca_val, align > 0u ? align : 1u);
    LLVMDisposeBuilder(tmp);
    return alloca_val;
}

LLVMValueRef ir_abi_pack_value(
    IrContext *ctx,
    LLVMValueRef fn,
    const IrAbiArgInfo *info,
    LLVMValueRef orig_val
) {
    if (info->coerced_ty == info->orig_ty) {
        return orig_val;
    }

    uint64_t orig_sz = LLVMABISizeOfType(ctx->target_data, info->orig_ty);
    uint64_t coerced_sz = LLVMABISizeOfType(ctx->target_data, info->coerced_ty);
    if (info->is_sysv_two_eb) {
        uint64_t eb1_sz = LLVMABISizeOfType(ctx->target_data, info->eb_tys[1]);
        uint64_t need = 8u + eb1_sz;
        if (need > coerced_sz) coerced_sz = need;
    }
    uint64_t buf_sz = (orig_sz > coerced_sz) ? orig_sz : coerced_sz;
    unsigned coerced_align = LLVMABIAlignmentOfType(ctx->target_data, info->coerced_ty);
    unsigned buf_align = (info->align > coerced_align) ? info->align : coerced_align;
    if (buf_align < 8u && info->is_sysv_two_eb) buf_align = 8u;

    LLVMTypeRef buf_ty = LLVMArrayType2(ctx->i8_ty, buf_sz);
    LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fn, buf_ty, buf_align, "abi.pack");
    ir_emit_lifetime_start(ctx, slot, buf_sz);
    if (buf_sz > orig_sz) {
        LLVMBuildMemSet(
            ctx->builder, slot,
            LLVMConstInt(ctx->i8_ty, 0, 0),
            LLVMConstInt(ctx->usize_ty, buf_sz, 0),
            buf_align
        );
    }
    LLVMValueRef st = LLVMBuildStore(ctx->builder, orig_val, slot);
    LLVMSetAlignment(st, info->align);

    if (info->is_sysv_two_eb) {
        LLVMValueRef v0 = LLVMBuildLoad2(ctx->builder, info->eb_tys[0], slot, "abi.eb0");
        LLVMSetAlignment(v0, buf_align);
        LLVMValueRef off8 = LLVMConstInt(ctx->usize_ty, 8u, 0);
        LLVMValueRef ptr1 = LLVMBuildInBoundsGEP2(ctx->builder, ctx->i8_ty, slot, &off8, 1, "abi.eb1.ptr");
        LLVMValueRef v1 = LLVMBuildLoad2(ctx->builder, info->eb_tys[1], ptr1, "abi.eb1");
        LLVMSetAlignment(v1, buf_align > 8u ? 8u : buf_align);
        ir_emit_lifetime_end(ctx, slot, buf_sz);
        LLVMValueRef agg = LLVMGetUndef(info->coerced_ty);
        agg = LLVMBuildInsertValue(ctx->builder, agg, v0, 0, "abi.pack0");
        agg = LLVMBuildInsertValue(ctx->builder, agg, v1, 1, "abi.pack1");
        return agg;
    }

    LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, info->coerced_ty, slot, "abi.packed");
    LLVMSetAlignment(ld, buf_align);
    ir_emit_lifetime_end(ctx, slot, buf_sz);
    return ld;
}

LLVMValueRef ir_abi_unpack_value(
    IrContext *ctx,
    LLVMValueRef fn,
    const IrAbiArgInfo *info,
    LLVMValueRef passed_val
) {
    if (info->coerced_ty == info->orig_ty) {
        return passed_val;
    }

    uint64_t orig_sz = LLVMABISizeOfType(ctx->target_data, info->orig_ty);
    uint64_t coerced_sz = LLVMABISizeOfType(ctx->target_data, info->coerced_ty);
    if (info->is_sysv_two_eb) {
        uint64_t eb1_sz = LLVMABISizeOfType(ctx->target_data, info->eb_tys[1]);
        uint64_t need = 8u + eb1_sz;
        if (need > coerced_sz) coerced_sz = need;
    }
    uint64_t buf_sz = (orig_sz > coerced_sz) ? orig_sz : coerced_sz;
    unsigned coerced_align = LLVMABIAlignmentOfType(ctx->target_data, info->coerced_ty);
    unsigned buf_align = (info->align > coerced_align) ? info->align : coerced_align;
    if (buf_align < 8u && info->is_sysv_two_eb) buf_align = 8u;

    LLVMTypeRef buf_ty = LLVMArrayType2(ctx->i8_ty, buf_sz);
    LLVMValueRef slot = ir_abi_create_entry_alloca(ctx, fn, buf_ty, buf_align, "abi.unpack");
    ir_emit_lifetime_start(ctx, slot, buf_sz);
    if (info->is_sysv_two_eb) {
        LLVMValueRef v0 = LLVMBuildExtractValue(ctx->builder, passed_val, 0, "abi.ueb0");
        LLVMValueRef v1 = LLVMBuildExtractValue(ctx->builder, passed_val, 1, "abi.ueb1");
        LLVMValueRef st0 = LLVMBuildStore(ctx->builder, v0, slot);
        LLVMSetAlignment(st0, buf_align);
        LLVMValueRef off8 = LLVMConstInt(ctx->usize_ty, 8u, 0);
        LLVMValueRef ptr1 = LLVMBuildInBoundsGEP2(ctx->builder, ctx->i8_ty, slot, &off8, 1, "abi.ueb1.ptr");
        LLVMValueRef st1 = LLVMBuildStore(ctx->builder, v1, ptr1);
        LLVMSetAlignment(st1, buf_align > 8u ? 8u : buf_align);
    } else {
        LLVMValueRef st = LLVMBuildStore(ctx->builder, passed_val, slot);
        LLVMSetAlignment(st, buf_align);
    }

    LLVMValueRef ld = LLVMBuildLoad2(ctx->builder, info->orig_ty, slot, "abi.unpacked");
    LLVMSetAlignment(ld, info->align);
    ir_emit_lifetime_end(ctx, slot, buf_sz);
    return ld;
}
