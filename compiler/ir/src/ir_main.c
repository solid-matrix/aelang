#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif

#include "ir_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

AE_SLICE_DEFINE(IrByteSlice, ae_ir_byte_slice, uint8_t)
AE_VECTOR_DEFINE(IrDiagnosticVec, ir_diag_vec, Diagnostic)
AE_VECTOR_DEFINE(IrStringCacheVec, ir_str_cache_vec, IrStringCacheEntry)

/* ========================================================================= */
/* One-time process-level LLVM target registration                           */
/* ========================================================================= */
static void init_llvm_targets_impl(void) {
#ifdef AE_LLVM_HAS_X86
    LLVMInitializeX86TargetInfo();
    LLVMInitializeX86Target();
    LLVMInitializeX86TargetMC();
    LLVMInitializeX86AsmPrinter();
    LLVMInitializeX86AsmParser();
#endif
#ifdef AE_LLVM_HAS_AARCH64
    LLVMInitializeAArch64TargetInfo();
    LLVMInitializeAArch64Target();
    LLVMInitializeAArch64TargetMC();
    LLVMInitializeAArch64AsmPrinter();
    LLVMInitializeAArch64AsmParser();
#endif
}

#ifdef _WIN32
static INIT_ONCE g_llvm_init_once = INIT_ONCE_STATIC_INIT;
static BOOL CALLBACK init_llvm_targets_win32(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    init_llvm_targets_impl();
    return TRUE;
}
static void ensure_llvm_targets_initialized(void) {
    (void)InitOnceExecuteOnce(&g_llvm_init_once, init_llvm_targets_win32, NULL, NULL);
}
#else
static pthread_once_t g_llvm_init_once = PTHREAD_ONCE_INIT;
static void ensure_llvm_targets_initialized(void) {
    (void)pthread_once(&g_llvm_init_once, init_llvm_targets_impl);
}
#endif

/* ========================================================================= */
/* Common internal helpers                                                   */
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
/* Whole-program reachability analysis (BFS from @entry / @test / @export)   */
/* ========================================================================= */
typedef struct IrReachState {
    const SemanticProgram *prog;
    bool *fn_vis;
    bool *glob_vis;
    SemanticFunctionId *fn_q;
    size_t fn_q_tail;
    SemanticGlobalId *glob_q;
    size_t glob_q_tail;
} IrReachState;

static void reach_mark_fn(IrReachState *st, SemanticFunctionId fid) {
    if (fid >= st->prog->functions.count) return;
    if (!st->fn_vis[fid]) {
        st->fn_vis[fid] = true;
        st->fn_q[st->fn_q_tail++] = fid;
    }
}

static void reach_mark_glob(IrReachState *st, SemanticGlobalId gid) {
    if (gid >= st->prog->globals.count) return;
    if (!st->glob_vis[gid]) {
        st->glob_vis[gid] = true;
        st->glob_q[st->glob_q_tail++] = gid;
    }
}

static void reach_walk_const(IrReachState *st, const SemanticConstValue *cv) {
    if (cv == NULL) return;
    switch (cv->kind) {
    case SEMANTIC_CONST_GLOBAL_ADDR:
        reach_mark_glob(st, cv->data.global_addr.global_id);
        break;
    case SEMANTIC_CONST_FUNC_ADDR:
        reach_mark_fn(st, cv->data.func_id);
        break;
    case SEMANTIC_CONST_COMPOSITE:
        for (size_t i = 0; i < cv->data.composite.elements.count; ++i) {
            reach_walk_const(st, &cv->data.composite.elements.data[i]);
        }
        break;
    case SEMANTIC_CONST_ZERO:
    case SEMANTIC_CONST_BOOL:
    case SEMANTIC_CONST_INT:
    case SEMANTIC_CONST_FLOAT:
    case SEMANTIC_CONST_NULL_REF:
    case SEMANTIC_CONST_NUMERIC_ADDR:
    case SEMANTIC_CONST_RODATA_PTR:
    case SEMANTIC_CONST_UNION_BYTES:
        break;
    }
}

static void reach_walk_expr(IrReachState *st, const SemanticExpr *e) {
    if (e == NULL) return;
    switch (e->kind) {
    case SEMANTIC_EXPR_CONST:
        reach_walk_const(st, &e->data.const_val);
        break;
    case SEMANTIC_EXPR_LOCAL_REF:
        break;
    case SEMANTIC_EXPR_GLOBAL_REF:
        reach_mark_glob(st, e->data.global_id);
        break;
    case SEMANTIC_EXPR_FUNC_REF:
        reach_mark_fn(st, e->data.func_id);
        break;
    case SEMANTIC_EXPR_UNARY:
        reach_walk_expr(st, e->data.unary.operand);
        break;
    case SEMANTIC_EXPR_BINARY:
        reach_walk_expr(st, e->data.binary.left);
        reach_walk_expr(st, e->data.binary.right);
        break;
    case SEMANTIC_EXPR_FIELD_ACCESS:
        reach_walk_expr(st, e->data.field_access.base);
        break;
    case SEMANTIC_EXPR_INDEX:
        reach_walk_expr(st, e->data.index_expr.base);
        reach_walk_expr(st, e->data.index_expr.index);
        break;
    case SEMANTIC_EXPR_CALL:
        reach_walk_expr(st, e->data.call.callee);
        for (size_t i = 0; i < e->data.call.arguments.count; ++i) {
            reach_walk_expr(st, e->data.call.arguments.data[i]);
        }
        break;
    case SEMANTIC_EXPR_VARIANT_IS:
    case SEMANTIC_EXPR_VARIANT_AS:
        reach_walk_expr(st, e->data.variant_op.base);
        break;
    case SEMANTIC_EXPR_COMPOSITE:
        for (size_t i = 0; i < e->data.composite.items.count; ++i) {
            reach_walk_expr(st, e->data.composite.items.data[i].value);
        }
        break;
    case SEMANTIC_EXPR_BUILTIN:
        reach_walk_expr(st, e->data.builtin.operand);
        reach_walk_expr(st, e->data.builtin.second_operand);
        break;
    }
}

static void reach_walk_stmt(IrReachState *st, const SemanticStmt *s) {
    if (s == NULL) return;
    switch (s->kind) {
    case SEMANTIC_STMT_BLOCK:
        for (size_t i = 0; i < s->data.block.statements.count; ++i) {
            reach_walk_stmt(st, s->data.block.statements.data[i]);
        }
        break;
    case SEMANTIC_STMT_LOCAL_INIT:
        reach_walk_expr(st, s->data.local_init.initializer);
        break;
    case SEMANTIC_STMT_SET:
        reach_walk_expr(st, s->data.set_stmt.lhs);
        reach_walk_expr(st, s->data.set_stmt.rhs);
        break;
    case SEMANTIC_STMT_IF:
        reach_walk_expr(st, s->data.if_stmt.condition);
        reach_walk_stmt(st, s->data.if_stmt.then_block);
        reach_walk_stmt(st, s->data.if_stmt.else_branch);
        break;
    case SEMANTIC_STMT_WHILE:
        reach_walk_expr(st, s->data.while_stmt.condition);
        reach_walk_stmt(st, s->data.while_stmt.body_block);
        break;
    case SEMANTIC_STMT_DEFER:
        reach_walk_stmt(st, s->data.defer_stmt.statement);
        break;
    case SEMANTIC_STMT_RETURN:
        reach_walk_expr(st, s->data.return_stmt.value);
        break;
    case SEMANTIC_STMT_EXPR:
        reach_walk_expr(st, s->data.expr_stmt.expression);
        break;
    case SEMANTIC_STMT_BREAK:
    case SEMANTIC_STMT_CONTINUE:
        break;
    }
}

static void compute_reachability_masks(
    const SemanticProgram *prog,
    Arena *arena,
    bool emit_entry_wrapper_any,
    bool emit_test_runner_any,
    bool has_hw_sqrt,
    bool has_fma,
    bool has_hw_round,
    bool **out_fn_reachable,
    bool **out_global_reachable
) {
    size_t fcnt = prog->functions.count;
    size_t gcnt = prog->globals.count;

    IrReachState st;
    memset(&st, 0, sizeof(st));
    st.prog = prog;
    if (fcnt > 0) {
        st.fn_vis = (bool *)ae_arena_calloc(arena, fcnt, sizeof(bool));
        st.fn_q = (SemanticFunctionId *)ae_arena_calloc(arena, fcnt, sizeof(SemanticFunctionId));
    }
    if (gcnt > 0) {
        st.glob_vis = (bool *)ae_arena_calloc(arena, gcnt, sizeof(bool));
        st.glob_q = (SemanticGlobalId *)ae_arena_calloc(arena, gcnt, sizeof(SemanticGlobalId));
    }

    /* Seed roots:
     *  - Test builds: all entry @test cases
     *  - Normal builds: @entry (when present)
     *  - All builds: all @export functions and globals across all projects */
    if (prog->kind == SEMANTIC_BUILD_KIND_TEST || emit_test_runner_any) {
        for (size_t i = 0; i < prog->tests.count; ++i) {
            reach_mark_fn(&st, prog->tests.data[i].function_id);
        }
    }
    if (prog->has_entry &&
        (prog->kind == SEMANTIC_BUILD_KIND_NORMAL || emit_entry_wrapper_any)) {
        reach_mark_fn(&st, prog->entry_function_id);
    }
    for (size_t i = 0; i < fcnt; ++i) {
        if (prog->functions.data[i].linkage == SEMANTIC_LINKAGE_EXPORT) {
            reach_mark_fn(&st, (SemanticFunctionId)i);
        }
    }
    for (size_t i = 0; i < gcnt; ++i) {
        if (prog->globals.data[i].linkage == SEMANTIC_LINKAGE_EXPORT) {
            reach_mark_glob(&st, (SemanticGlobalId)i);
        }
    }

    size_t fn_head = 0u;
    size_t glob_head = 0u;
    while (fn_head < st.fn_q_tail || glob_head < st.glob_q_tail) {
        while (fn_head < st.fn_q_tail) {
            SemanticFunctionId fid = st.fn_q[fn_head++];
            const SemanticFunction *fn = &prog->functions.data[fid];
            if (fn->body != NULL) {
                reach_walk_stmt(&st, fn->body);
            }
            if (fn->linkage == SEMANTIC_LINKAGE_INTRINSIC &&
                fn->intrinsic.fallback_func_id != SEMANTIC_INVALID_ID) {
                bool need_fb = false;
                switch (fn->intrinsic.kind) {
                case SEMANTIC_INTRINSIC_SQRT:
                case SEMANTIC_INTRINSIC_SIMD_SQRT:
                    need_fb = !has_hw_sqrt;
                    break;
                case SEMANTIC_INTRINSIC_FMA:
                case SEMANTIC_INTRINSIC_SIMD_FMA:
                    need_fb = !has_fma;
                    break;
                case SEMANTIC_INTRINSIC_FLOOR:
                case SEMANTIC_INTRINSIC_CEIL:
                case SEMANTIC_INTRINSIC_TRUNC:
                case SEMANTIC_INTRINSIC_ROUND_EVEN:
                case SEMANTIC_INTRINSIC_SIMD_FLOOR:
                case SEMANTIC_INTRINSIC_SIMD_CEIL:
                case SEMANTIC_INTRINSIC_SIMD_TRUNC:
                case SEMANTIC_INTRINSIC_SIMD_ROUND_EVEN:
                    need_fb = !has_hw_round;
                    break;
                default:
                    break;
                }
                if (need_fb) {
                    reach_mark_fn(&st, fn->intrinsic.fallback_func_id);
                }
            }
        }
        while (glob_head < st.glob_q_tail) {
            SemanticGlobalId gid = st.glob_q[glob_head++];
            const SemanticGlobal *g = &prog->globals.data[gid];
            if (g->has_initializer && g->storage_kind != SEMANTIC_GLOBAL_EXTERNAL) {
                reach_walk_const(&st, &g->initializer);
            }
        }
    }

    *out_fn_reachable = st.fn_vis;
    *out_global_reachable = st.glob_vis;
}

static bool compute_module_skip_all_decls(const IrContext *ctx) {
    if (!ctx->options->prune_unreachable || ctx->fn_reachable == NULL) {
        return false;
    }
    /* Fast path: split dependency module with zero reachable local definitions and no runtime hooks */
    if (!ir_is_split_module(ctx) ||
        ctx->options->emit_entry_wrapper ||
        ctx->options->emit_trap_runtime ||
        ctx->options->emit_test_runner) {
        return false;
    }
    const SemanticProgram *prog = ctx->program;
    size_t fcnt = prog->functions.count;
    size_t gcnt = prog->globals.count;
    for (size_t i = 0; i < fcnt; ++i) {
        const SemanticFunction *fn = &prog->functions.data[i];
        if (ctx->fn_reachable[i] && fn->body != NULL && ir_project_is_local(ctx, fn->project_id)) {
            return false;
        }
    }
    for (size_t i = 0; i < gcnt; ++i) {
        const SemanticGlobal *g = &prog->globals.data[i];
        if (ctx->global_reachable[i] && g->has_initializer &&
            g->storage_kind != SEMANTIC_GLOBAL_EXTERNAL &&
            ir_project_is_local(ctx, g->project_id)) {
            return false;
        }
    }
    return true;
}

/* ========================================================================= */
/* Target mapping & options helpers                                          */
/* ========================================================================= */
typedef struct IrTargetTripleSpec {
    const char *triple;
    const char *cpu;
    const char *features;
} IrTargetTripleSpec;

static bool resolve_target_spec(SemanticTarget t, IrTargetTripleSpec *out) {
    if (t.os == SEMANTIC_OS_LINUX && (t.abi == SEMANTIC_ABI_GNU || t.abi == SEMANTIC_ABI_MUSL)) {
        bool musl = (t.abi == SEMANTIC_ABI_MUSL);
        if (t.arch == SEMANTIC_ARCH_X86) {
            *out = (IrTargetTripleSpec){musl ? "i686-unknown-linux-musl" : "i686-unknown-linux-gnu", "i686", "+cx8,+sse2"};
            return true;
        }
        if (t.arch == SEMANTIC_ARCH_X86_64) {
            *out = (IrTargetTripleSpec){musl ? "x86_64-unknown-linux-musl" : "x86_64-unknown-linux-gnu", "x86-64", ""};
            return true;
        }
        if (t.arch == SEMANTIC_ARCH_AARCH64) {
            *out = (IrTargetTripleSpec){musl ? "aarch64-unknown-linux-musl" : "aarch64-unknown-linux-gnu", "generic", ""};
            return true;
        }
    } else if (t.os == SEMANTIC_OS_WINDOWS && (t.abi == SEMANTIC_ABI_MSVC || t.abi == SEMANTIC_ABI_GNU)) {
        bool gnu = (t.abi == SEMANTIC_ABI_GNU);
        if (t.arch == SEMANTIC_ARCH_X86) {
            *out = (IrTargetTripleSpec){gnu ? "i686-w64-windows-gnu" : "i686-pc-windows-msvc", "i686", "+cx8,+sse2"};
            return true;
        }
        if (t.arch == SEMANTIC_ARCH_X86_64) {
            *out = (IrTargetTripleSpec){gnu ? "x86_64-w64-windows-gnu" : "x86_64-pc-windows-msvc", "x86-64", ""};
            return true;
        }
        if (t.arch == SEMANTIC_ARCH_AARCH64) {
            *out = (IrTargetTripleSpec){gnu ? "aarch64-w64-windows-gnu" : "aarch64-pc-windows-msvc", "generic", ""};
            return true;
        }
    } else if (t.os == SEMANTIC_OS_MACOS && t.abi == SEMANTIC_ABI_DARWIN) {
        if (t.arch == SEMANTIC_ARCH_X86_64) {
            *out = (IrTargetTripleSpec){"x86_64-apple-darwin", "core2", ""};
            return true;
        }
        if (t.arch == SEMANTIC_ARCH_AARCH64) {
            *out = (IrTargetTripleSpec){"arm64-apple-darwin", "apple-m1", ""};
            return true;
        }
    }
    return false;
}

static bool host_arch_matches_target(SemanticTarget t) {
#if defined(__x86_64__) || defined(_M_X64)
    return t.arch == SEMANTIC_ARCH_X86_64;
#elif defined(__i386__) || defined(_M_IX86)
    return t.arch == SEMANTIC_ARCH_X86;
#elif defined(__aarch64__) || defined(_M_ARM64)
    return t.arch == SEMANTIC_ARCH_AARCH64;
#else
    (void)t;
    return false;
#endif
}

static bool cpu_sv_eq(StringView sv, const char *lit) {
    size_t n = strlen(lit);
    return sv.length == n && (n == 0u || memcmp(sv.data, lit, n) == 0);
}

static void write_cpu_err(char *err_buf, size_t err_cap, const char *msg) {
    if (err_buf == NULL || err_cap == 0u) return;
    snprintf(err_buf, err_cap, "%s", msg);
}

static bool resolve_effective_cpu(
    SemanticTarget target,
    const IrTargetTripleSpec *base_spec,
    StringView cpu_opt,
    Arena *arena,
    const char **out_cpu,
    const char **out_features,
    char *err_buf,
    size_t err_cap
) {
    *out_cpu = base_spec->cpu;
    *out_features = base_spec->features;

    if (cpu_opt.length == 0u || cpu_sv_eq(cpu_opt, "baseline")) {
        return true;
    }

    /* Reject whitespace or control characters in CPU names */
    for (size_t i = 0; i < cpu_opt.length; ++i) {
        unsigned char c = cpu_opt.data[i];
        if (c <= 0x20u || c >= 0x7Fu) {
            write_cpu_err(err_buf, err_cap, "invalid characters in --cpu value");
            return false;
        }
    }

    if (cpu_sv_eq(cpu_opt, "native")) {
        if (!host_arch_matches_target(target)) {
            write_cpu_err(err_buf, err_cap, "'--cpu native' requires target architecture to match host");
            return false;
        }
        if (arena != NULL) {
            char *hcpu = LLVMGetHostCPUName();
            char *hfeat = LLVMGetHostCPUFeatures();
            if (hcpu != NULL && hcpu[0] != '\0') {
                *out_cpu = ae_arena_strndup(arena, hcpu, strlen(hcpu));
            }
            if (hfeat != NULL && hfeat[0] != '\0') {
                if (target.arch == SEMANTIC_ARCH_X86) {
                    size_t flen = strlen(hfeat);
                    const char *extra = ",+cx8,+sse2";
                    size_t elen = strlen(extra);
                    char *comb = (char *)ae_arena_calloc(arena, flen + elen + 1u, 1u);
                    memcpy(comb, hfeat, flen);
                    memcpy(comb + flen, extra, elen);
                    *out_features = comb;
                } else {
                    *out_features = ae_arena_strndup(arena, hfeat, strlen(hfeat));
                }
            }
            if (hcpu != NULL) LLVMDisposeMessage(hcpu);
            if (hfeat != NULL) LLVMDisposeMessage(hfeat);
        }
        return true;
    }

    char cpu_buf[128];
    if (cpu_opt.length >= sizeof(cpu_buf)) {
        write_cpu_err(err_buf, err_cap, "CPU name exceeds maximum length");
        return false;
    }
    memcpy(cpu_buf, cpu_opt.data, cpu_opt.length);
    cpu_buf[cpu_opt.length] = '\0';

    if (!ir_llvm_is_cpu_valid(base_spec->triple, cpu_buf)) {
        if (err_buf != NULL && err_cap > 0u) {
            snprintf(err_buf, err_cap, "unsupported CPU '%s' for target '%s'", cpu_buf, base_spec->triple);
        }
        return false;
    }

    if (arena != NULL) {
        *out_cpu = ae_arena_strndup(arena, cpu_buf, cpu_opt.length);
        *out_features = (target.arch == SEMANTIC_ARCH_X86) ? "+cx8,+sse2" : "";
    }
    return true;
}

bool ae_ir_validate_cpu(
    SemanticTarget target,
    StringView cpu,
    char *err_buf,
    size_t err_cap
) {
    ensure_llvm_targets_initialized();
    IrTargetTripleSpec tspec;
    if (!resolve_target_spec(target, &tspec)) {
        write_cpu_err(err_buf, err_cap, "unsupported target triple");
        return false;
    }
    const char *eff_cpu = NULL;
    const char *eff_features = NULL;
    return resolve_effective_cpu(target, &tspec, cpu, NULL, &eff_cpu, &eff_features, err_buf, err_cap);
}

bool ae_ir_query_target_feature_mask(
    SemanticTarget target,
    StringView cpu,
    uint64_t *out_mask,
    char *err_buf,
    size_t err_cap
) {
    if (out_mask != NULL) *out_mask = 0ull;
    ensure_llvm_targets_initialized();
    IrTargetTripleSpec tspec;
    if (!resolve_target_spec(target, &tspec)) {
        write_cpu_err(err_buf, err_cap, "unsupported target triple");
        return false;
    }
    Arena *tmp = ae_arena_create();
    const char *eff_cpu = NULL;
    const char *eff_features = NULL;
    bool ok = resolve_effective_cpu(target, &tspec, cpu, tmp, &eff_cpu, &eff_features, err_buf, err_cap);
    if (ok && out_mask != NULL) {
        *out_mask = ir_llvm_query_feature_mask(tspec.triple, eff_cpu, eff_features, target.arch);
    }
    ae_arena_destroy(tmp);
    return ok;
}

static void validate_inputs_or_abort(
    const SemanticProgram *program,
    const IrEmitOptions *options,
    Arena *result_arena
) {
    if (program == NULL || options == NULL || result_arena == NULL) abort();
    const IrEmitFlags valid_mask = IR_EMIT_LLVM_IR | IR_EMIT_BITCODE | IR_EMIT_OBJECT | IR_EMIT_ASSEMBLY;
    if (options->emit_flags == 0 || (options->emit_flags & ~valid_mask) != 0) abort();
    if (!ae_string_view_is_valid(options->module_name)) abort();
    if ((int)options->artifact < (int)IR_ARTIFACT_EXECUTABLE ||
        (int)options->artifact > (int)IR_ARTIFACT_DYNAMIC_LIB) {
        abort();
    }
    if ((int)options->opt_level < (int)IR_OPT_DEFAULT ||
        (int)options->opt_level > (int)IR_OPT_O3) {
        abort();
    }
    if ((int)options->reloc_mode < (int)IR_RELOC_DEFAULT ||
        (int)options->reloc_mode > (int)IR_RELOC_PIC) {
        abort();
    }
    if (options->emit_entry_wrapper && options->emit_test_runner) {
        abort();
    }
    if ((int)options->code_model < (int)IR_CODE_MODEL_DEFAULT ||
        (int)options->code_model > (int)IR_CODE_MODEL_LARGE) {
        abort();
    }
    if (program->target.pointer_size != 4 && program->target.pointer_size != 8) abort();
    if (program->has_entry && program->entry_function_id >= program->functions.count) abort();
    if (options->emit_project_id != SEMANTIC_INVALID_ID &&
        options->emit_project_id >= program->project_count) {
        abort();
    }
}

static LLVMRelocMode to_llvm_reloc(SemanticTarget t, IrRelocMode mode) {
    switch (mode) {
    case IR_RELOC_STATIC: return LLVMRelocStatic;
    case IR_RELOC_PIC: return LLVMRelocPIC;
    case IR_RELOC_DEFAULT:
        if (t.os == SEMANTIC_OS_WINDOWS) return LLVMRelocDefault;
        return LLVMRelocPIC;
    }
    return LLVMRelocDefault;
}

static LLVMCodeModel to_llvm_code_model(IrCodeModel cm) {
    switch (cm) {
    case IR_CODE_MODEL_SMALL: return LLVMCodeModelSmall;
    case IR_CODE_MODEL_MEDIUM: return LLVMCodeModelMedium;
    case IR_CODE_MODEL_LARGE: return LLVMCodeModelLarge;
    case IR_CODE_MODEL_DEFAULT: return LLVMCodeModelDefault;
    }
    return LLVMCodeModelDefault;
}

static IrOptLevel effective_opt_level(const SemanticProgram *program, IrOptLevel opt) {
    if (opt != IR_OPT_DEFAULT) return opt;
    return (program->mode == SEMANTIC_BUILD_MODE_RELEASE) ? IR_OPT_O2 : IR_OPT_O0;
}

static LLVMCodeGenOptLevel to_llvm_codegen_opt(IrOptLevel opt) {
    switch (opt) {
    case IR_OPT_O1: return LLVMCodeGenLevelLess;
    case IR_OPT_O2: return LLVMCodeGenLevelDefault;
    case IR_OPT_O3: return LLVMCodeGenLevelAggressive;
    case IR_OPT_O0:
    case IR_OPT_DEFAULT:
    default: return LLVMCodeGenLevelNone;
    }
}

static const char *to_pass_pipeline(IrOptLevel opt) {
    switch (opt) {
    case IR_OPT_O1: return "default<O1>";
    case IR_OPT_O2: return "default<O2>";
    case IR_OPT_O3: return "default<O3>";
    case IR_OPT_O0:
    case IR_OPT_DEFAULT:
    default: return NULL;
    }
}

static StringView dup_cstr_to_sv(Arena *arena, const char *s) {
    if (s == NULL) return (StringView){NULL, 0};
    size_t len = strlen(s);
    if (len == 0) return (StringView){NULL, 0};
    char *copy = ae_arena_strndup(arena, s, len);
    return (StringView){(const uint8_t *)copy, len};
}

static IrByteSlice dup_membuf_to_bytes(Arena *arena, LLVMMemoryBufferRef buf) {
    const char *start = LLVMGetBufferStart(buf);
    size_t len = LLVMGetBufferSize(buf);
    if (len == 0) return ae_ir_byte_slice_make(NULL, 0);
    uint8_t *copy = (uint8_t *)ae_arena_memdup(arena, start, len);
    return ae_ir_byte_slice_make(copy, len);
}

static StringView dup_membuf_to_sv(Arena *arena, LLVMMemoryBufferRef buf) {
    const char *start = LLVMGetBufferStart(buf);
    size_t len = LLVMGetBufferSize(buf);
    if (len == 0) return (StringView){NULL, 0};
    char *copy = ae_arena_strndup(arena, start, len);
    return (StringView){(const uint8_t *)copy, len};
}

/* ========================================================================= */
/* Reusable split-module emission session                                    */
/* ========================================================================= */
struct IrEmitSession {
    const SemanticProgram *program;
    IrSessionOptions opts;
    Arena *arena;
    IrTargetTripleSpec tspec;
    IrOptLevel eff_opt;
    bool has_ssse3;
    bool has_hw_sqrt;
    bool has_hw_round;
    bool has_fma;

    LLVMTargetMachineRef target_machine;
    LLVMTargetDataRef target_data;
    LLVMContextRef llvm_ctx;
    LLVMBuilderRef builder;

    LLVMTypeRef i1_ty;
    LLVMTypeRef i8_ty;
    LLVMTypeRef i16_ty;
    LLVMTypeRef i32_ty;
    LLVMTypeRef i64_ty;
    LLVMTypeRef usize_ty;
    LLVMTypeRef f32_ty;
    LLVMTypeRef f64_ty;
    LLVMTypeRef void_ty;
    LLVMTypeRef ptr_ty;

    bool *fn_reachable;
    bool *global_reachable;

    bool types_lowered;
    LLVMTypeRef *llvm_types;
    IrStructFieldMap *struct_maps;
    IrVariantLayoutInfo *variant_info;
    IrAbiFnSig **abi_sigs;
};

static void emit_session_create_err(
    Arena *err_arena,
    DiagnosticSlice *out_diagnostics,
    IrDiagnosticCode code,
    const char *detail
) {
    if (out_diagnostics == NULL || err_arena == NULL) return;
    Diagnostic *d = (Diagnostic *)ae_arena_calloc(err_arena, 1, sizeof(Diagnostic));
    d->stage = DIAGNOSTIC_STAGE_IR;
    d->severity = DIAGNOSTIC_SEVERITY_ERROR;
    d->code = (DiagnosticCode)code;
    if (detail != NULL) {
        size_t len = strlen(detail);
        if (len > 0u) {
            char *copy = ae_arena_strndup(err_arena, detail, len);
            d->message = (StringView){(const uint8_t *)copy, len};
        }
    }
    *out_diagnostics = ae_diagnostic_slice_make(d, 1u);
}

IrEmitSession *ae_ir_session_create(
    const SemanticProgram *program,
    const IrSessionOptions *options,
    Arena *err_arena,
    DiagnosticSlice *out_diagnostics
) {
    if (out_diagnostics != NULL) {
        *out_diagnostics = ae_diagnostic_slice_make(NULL, 0u);
    }
    if (program == NULL || options == NULL) abort();
    if (program->target.pointer_size != 4 && program->target.pointer_size != 8) abort();
    if (program->has_entry && program->entry_function_id >= program->functions.count) abort();
    ensure_llvm_targets_initialized();

    IrEmitSession *sess = (IrEmitSession *)ae_calloc(1, sizeof(IrEmitSession));
    sess->program = program;
    sess->opts = *options;
    sess->arena = ae_arena_create();

    if (!resolve_target_spec(program->target.target, &sess->tspec)) {
        emit_session_create_err(err_arena, out_diagnostics, IR_ERROR_UNSUPPORTED_TARGET, "unsupported target triple");
        ae_ir_session_destroy(sess);
        return NULL;
    }

    LLVMTargetRef llvm_target = NULL;
    char *err_msg = NULL;
    if (LLVMGetTargetFromTriple(sess->tspec.triple, &llvm_target, &err_msg) != 0) {
        emit_session_create_err(
            err_arena, out_diagnostics, IR_ERROR_UNSUPPORTED_TARGET,
            err_msg != NULL ? err_msg : "LLVM target not registered"
        );
        if (err_msg != NULL) LLVMDisposeMessage(err_msg);
        ae_ir_session_destroy(sess);
        return NULL;
    }

    const char *eff_cpu = sess->tspec.cpu;
    const char *eff_features = sess->tspec.features;
    char cpu_err[256];
    if (!resolve_effective_cpu(
            program->target.target, &sess->tspec, options->cpu, sess->arena,
            &eff_cpu, &eff_features, cpu_err, sizeof(cpu_err)
        )) {
        emit_session_create_err(err_arena, out_diagnostics, IR_ERROR_TARGET_MACHINE_FAILED, cpu_err);
        ae_ir_session_destroy(sess);
        return NULL;
    }

    sess->eff_opt = effective_opt_level(program, options->opt_level);
    sess->target_machine = LLVMCreateTargetMachine(
        llvm_target,
        sess->tspec.triple,
        eff_cpu,
        eff_features,
        to_llvm_codegen_opt(sess->eff_opt),
        to_llvm_reloc(program->target.target, options->reloc_mode),
        to_llvm_code_model(options->code_model)
    );
    if (sess->target_machine == NULL) {
        emit_session_create_err(err_arena, out_diagnostics, IR_ERROR_TARGET_MACHINE_FAILED, "LLVMCreateTargetMachine returned NULL");
        ae_ir_session_destroy(sess);
        return NULL;
    }

    uint64_t fmask = ir_llvm_query_feature_mask(
        sess->tspec.triple, eff_cpu, eff_features, program->target.target.arch
    );
    if (program->target.target.arch == SEMANTIC_ARCH_X86 ||
        program->target.target.arch == SEMANTIC_ARCH_X86_64) {
        sess->has_ssse3 = (fmask & (uint64_t)SEMANTIC_FEATURE_SSSE3) != 0ull;
        sess->has_hw_sqrt = (fmask & (uint64_t)SEMANTIC_FEATURE_SSE2) != 0ull;
        sess->has_hw_round = (fmask & (uint64_t)SEMANTIC_FEATURE_SSE4_1) != 0ull;
        sess->has_fma = (fmask & (uint64_t)SEMANTIC_FEATURE_FMA) != 0ull;
    } else if (program->target.target.arch == SEMANTIC_ARCH_AARCH64) {
        sess->has_hw_sqrt = true;
        sess->has_hw_round = true;
        sess->has_fma = true;
    }

    sess->target_data = LLVMCreateTargetDataLayout(sess->target_machine);
    sess->llvm_ctx = LLVMContextCreate();
    sess->builder = LLVMCreateBuilderInContext(sess->llvm_ctx);

    sess->i1_ty = LLVMInt1TypeInContext(sess->llvm_ctx);
    sess->i8_ty = LLVMInt8TypeInContext(sess->llvm_ctx);
    sess->i16_ty = LLVMInt16TypeInContext(sess->llvm_ctx);
    sess->i32_ty = LLVMInt32TypeInContext(sess->llvm_ctx);
    sess->i64_ty = LLVMInt64TypeInContext(sess->llvm_ctx);
    sess->usize_ty = (program->target.pointer_size == 4) ? sess->i32_ty : sess->i64_ty;
    sess->f32_ty = LLVMFloatTypeInContext(sess->llvm_ctx);
    sess->f64_ty = LLVMDoubleTypeInContext(sess->llvm_ctx);
    sess->void_ty = LLVMVoidTypeInContext(sess->llvm_ctx);
    sess->ptr_ty = LLVMPointerTypeInContext(sess->llvm_ctx, 0);

    if (options->prune_unreachable) {
        compute_reachability_masks(
            program,
            sess->arena,
            options->emit_entry_wrapper_any,
            options->emit_test_runner_any,
            sess->has_hw_sqrt,
            sess->has_fma,
            sess->has_hw_round,
            &sess->fn_reachable,
            &sess->global_reachable
        );
    }

    return sess;
}

const bool *ae_ir_session_fn_reachable(const IrEmitSession *session) {
    return (session != NULL) ? session->fn_reachable : NULL;
}

const bool *ae_ir_session_global_reachable(const IrEmitSession *session) {
    return (session != NULL) ? session->global_reachable : NULL;
}

void ae_ir_session_destroy(IrEmitSession *session) {
    if (session == NULL) return;
    if (session->builder != NULL) LLVMDisposeBuilder(session->builder);
    if (session->llvm_ctx != NULL) LLVMContextDispose(session->llvm_ctx);
    if (session->target_data != NULL) LLVMDisposeTargetData(session->target_data);
    if (session->target_machine != NULL) LLVMDisposeTargetMachine(session->target_machine);
    if (session->arena != NULL) ae_arena_destroy(session->arena);
    ae_free(session);
}

IrEmitResult ae_ir_session_emit(
    IrEmitSession *session,
    const IrEmitOptions *options,
    Arena *result_arena
) {
    if (session == NULL) abort();
    validate_inputs_or_abort(session->program, options, result_arena);

    IrEmitResult result;
    memset(&result, 0, sizeof(result));

    Arena *mod_scratch = ae_arena_create();
    IrContext ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.program = session->program;
    ctx.options = options;
    ctx.result_arena = result_arena;
    ctx.scratch_arena = mod_scratch;
    ctx.type_arena = session->arena;
    ctx.llvm_ctx = session->llvm_ctx;
    ctx.builder = session->builder;
    ctx.target_machine = session->target_machine;
    ctx.target_data = session->target_data;
    ctx.has_ssse3 = session->has_ssse3;
    ctx.has_hw_sqrt = session->has_hw_sqrt;
    ctx.has_hw_round = session->has_hw_round;
    ctx.has_fma = session->has_fma;

    ctx.i1_ty = session->i1_ty;
    ctx.i8_ty = session->i8_ty;
    ctx.i16_ty = session->i16_ty;
    ctx.i32_ty = session->i32_ty;
    ctx.i64_ty = session->i64_ty;
    ctx.usize_ty = session->usize_ty;
    ctx.f32_ty = session->f32_ty;
    ctx.f64_ty = session->f64_ty;
    ctx.void_ty = session->void_ty;
    ctx.ptr_ty = session->ptr_ty;

    ctx.diagnostics = ir_diag_vec_make(mod_scratch);
    ctx.string_cache = ir_str_cache_vec_make(mod_scratch);
    ctx.string_cache_index = ae_hash_index_make(mod_scratch);

    const char *mod_name = "ae_module";
    if (options->module_name.length > 0) {
        mod_name = ir_sv_to_cstr(mod_scratch, options->module_name);
    }
    ctx.module = LLVMModuleCreateWithNameInContext(mod_name, session->llvm_ctx);
    LLVMSetTarget(ctx.module, session->tspec.triple);
    LLVMSetModuleDataLayout(ctx.module, session->target_data);

    /* 0. Reuse session-level reachability masks (or compute per-module if session was unpruned) */
    if (options->prune_unreachable) {
        if (session->fn_reachable != NULL) {
            ctx.fn_reachable = session->fn_reachable;
            ctx.global_reachable = session->global_reachable;
        } else {
            compute_reachability_masks(
                session->program,
                mod_scratch,
                options->emit_entry_wrapper,
                options->emit_test_runner,
                ctx.has_hw_sqrt,
                ctx.has_fma,
                ctx.has_hw_round,
                &ctx.fn_reachable,
                &ctx.global_reachable
            );
        }
        ctx.skip_all_decls = compute_module_skip_all_decls(&ctx);
    }

    /* 1. Lazily lower & validate types ONCE per session (skip for completely empty pruned split module) */
    IrOptLevel eff_opt = (options->opt_level != IR_OPT_DEFAULT)
                             ? options->opt_level
                             : session->eff_opt;
    if (!ctx.skip_all_decls) {
        if (!session->types_lowered) {
            ctx.scratch_arena = session->arena;
            bool types_ok = ir_lower_types(&ctx) && !ctx.has_error;
            ctx.scratch_arena = mod_scratch;
            if (!types_ok) goto cleanup;
            session->llvm_types = ctx.llvm_types;
            session->struct_maps = ctx.struct_maps;
            session->variant_info = ctx.variant_info;
            session->abi_sigs = ctx.abi_sigs;
            session->types_lowered = true;
        } else {
            ctx.llvm_types = session->llvm_types;
            ctx.struct_maps = session->struct_maps;
            ctx.variant_info = session->variant_info;
            ctx.abi_sigs = session->abi_sigs;
        }

        /* 1b. Initialize per-module DWARF / CodeView debug info (DEBUG builds only) */
        ir_debug_init(&ctx, eff_opt != IR_OPT_O0);

        /* 2. Declare globals (with rodata) & functions (with C ABI signatures & linkage/visibility) */
        if (!ir_declare_globals(&ctx) || ctx.has_error) goto cleanup;
        if (!ir_declare_functions(&ctx) || ctx.has_error) goto cleanup;

        /* 3. Lower global initializers, function bodies, @intrinsics, optional @entry & @__ae_trap runtime */
        if (!ir_init_globals(&ctx) || ctx.has_error) goto cleanup;
        if (!ir_lower_functions(&ctx) || ctx.has_error) goto cleanup;
    }
    ir_debug_clear_location(&ctx);
    if (!ir_emit_entry_wrapper(&ctx) || ctx.has_error) goto cleanup;
    if (!ir_emit_trap_runtime(&ctx) || ctx.has_error) goto cleanup;
    if (!ir_emit_test_runner(&ctx) || ctx.has_error) goto cleanup;

    /* 3b. Finalize DIBuilder BEFORE LLVMVerifyModule, passes, and LLVMCloneModule */
    ir_debug_finalize(&ctx);

    /* 4. Verify module before optimization */
    if (options->verify_module && !ctx.skip_all_decls) {
        char *vmsg = NULL;
        if (LLVMVerifyModule(ctx.module, LLVMReturnStatusAction, &vmsg) != 0) {
            ir_emit_error(&ctx, IR_ERROR_VERIFICATION_FAILED, NULL, (Span){0, 0},
                          vmsg != NULL ? vmsg : "LLVMVerifyModule failed");
            if (vmsg != NULL) LLVMDisposeMessage(vmsg);
            goto cleanup;
        }
        if (vmsg != NULL) LLVMDisposeMessage(vmsg);
    }

    /* 5. Run New Pass Manager optimization pipeline (zero fast-math / FMA contraction) */
    const char *passes = to_pass_pipeline(eff_opt);
    if (passes != NULL && !ctx.skip_all_decls) {
        LLVMPassBuilderOptionsRef pb_opts = LLVMCreatePassBuilderOptions();
        LLVMErrorRef perr = LLVMRunPasses(ctx.module, passes, ctx.target_machine, pb_opts);
        LLVMDisposePassBuilderOptions(pb_opts);
        if (perr != NULL) {
            char *pmsg = LLVMGetErrorMessage(perr);
            ir_emit_error(&ctx, IR_ERROR_PASS_PIPELINE_FAILED, NULL, (Span){0, 0},
                          pmsg != NULL ? pmsg : "LLVMRunPasses failed");
            if (pmsg != NULL) LLVMDisposeErrorMessage(pmsg);
            goto cleanup;
        }
        if (options->verify_module) {
            char *vmsg = NULL;
            if (LLVMVerifyModule(ctx.module, LLVMReturnStatusAction, &vmsg) != 0) {
                ir_emit_error(&ctx, IR_ERROR_VERIFICATION_FAILED, NULL, (Span){0, 0},
                              vmsg != NULL ? vmsg : "post-opt LLVMVerifyModule failed");
                if (vmsg != NULL) LLVMDisposeMessage(vmsg);
                goto cleanup;
            }
            if (vmsg != NULL) LLVMDisposeMessage(vmsg);
        }
    }

    /* 6. Emit requested artifacts into result_arena */
    char *dl_str = LLVMCopyStringRepOfTargetData(ctx.target_data);
    result.output.target_triple = dup_cstr_to_sv(result_arena, session->tspec.triple);
    result.output.data_layout = dup_cstr_to_sv(result_arena, dl_str);
    LLVMDisposeMessage(dl_str);

    if ((options->emit_flags & IR_EMIT_LLVM_IR) != 0u) {
        char *ir_str = LLVMPrintModuleToString(ctx.module);
        result.output.llvm_ir = dup_cstr_to_sv(result_arena, ir_str);
        LLVMDisposeMessage(ir_str);
    }
    if ((options->emit_flags & IR_EMIT_BITCODE) != 0u) {
        LLVMMemoryBufferRef bc_buf = LLVMWriteBitcodeToMemoryBuffer(ctx.module);
        result.output.bitcode = dup_membuf_to_bytes(result_arena, bc_buf);
        LLVMDisposeMemoryBuffer(bc_buf);
    }
    /* LLVMTargetMachineEmitToMemoryBuffer runs IR-mutating CodeGen passes (CodeGenPrepare,
     * AtomicExpand, StackColoring prep) in place. Clone ctx.module when emitting both object
     * and assembly so the second emit sees the exact same clean IR and matches .o bit-for-bit. */
    LLVMModuleRef asm_mod = NULL;
    if ((options->emit_flags & IR_EMIT_OBJECT) != 0u &&
        (options->emit_flags & IR_EMIT_ASSEMBLY) != 0u) {
        asm_mod = LLVMCloneModule(ctx.module);
    }

    if ((options->emit_flags & IR_EMIT_OBJECT) != 0u) {
        LLVMMemoryBufferRef obj_buf = NULL;
        char *emsg = NULL;
        if (LLVMTargetMachineEmitToMemoryBuffer(ctx.target_machine, ctx.module, LLVMObjectFile, &emsg, &obj_buf) != 0) {
            ir_emit_error(&ctx, IR_ERROR_OBJECT_EMIT_FAILED, NULL, (Span){0, 0},
                          emsg != NULL ? emsg : "object emission failed");
            if (emsg != NULL) LLVMDisposeMessage(emsg);
            if (asm_mod != NULL) LLVMDisposeModule(asm_mod);
            goto cleanup;
        }
        if (emsg != NULL) LLVMDisposeMessage(emsg);
        result.output.object = dup_membuf_to_bytes(result_arena, obj_buf);
        LLVMDisposeMemoryBuffer(obj_buf);
    }
    if ((options->emit_flags & IR_EMIT_ASSEMBLY) != 0u) {
        LLVMMemoryBufferRef asm_buf = NULL;
        char *emsg = NULL;
        LLVMModuleRef emit_m = (asm_mod != NULL) ? asm_mod : ctx.module;
        if (LLVMTargetMachineEmitToMemoryBuffer(ctx.target_machine, emit_m, LLVMAssemblyFile, &emsg, &asm_buf) != 0) {
            ir_emit_error(&ctx, IR_ERROR_OBJECT_EMIT_FAILED, NULL, (Span){0, 0},
                          emsg != NULL ? emsg : "assembly emission failed");
            if (emsg != NULL) LLVMDisposeMessage(emsg);
            if (asm_mod != NULL) LLVMDisposeModule(asm_mod);
            goto cleanup;
        }
        if (emsg != NULL) LLVMDisposeMessage(emsg);
        result.output.assembly = dup_membuf_to_sv(result_arena, asm_buf);
        LLVMDisposeMemoryBuffer(asm_buf);
    }
    if (asm_mod != NULL) {
        LLVMDisposeModule(asm_mod);
    }

    result.ok = true;

cleanup:
    if (ctx.has_error) {
        result.ok = false;
        memset(&result.output, 0, sizeof(result.output));
        if (ctx.diagnostics.count > 0) {
            Diagnostic *darr = (Diagnostic *)ae_arena_memdup(
                result_arena, ctx.diagnostics.data, ctx.diagnostics.count * sizeof(Diagnostic)
            );
            result.diagnostics = ae_diagnostic_slice_make(darr, ctx.diagnostics.count);
        }
    }

    /* Clear shared session builder's debug location & dispose DIBuilder BEFORE disposing module */
    ir_debug_clear_location(&ctx);
    ir_debug_dispose(&ctx);
    if (ctx.module != NULL) LLVMDisposeModule(ctx.module);
    ae_arena_destroy(mod_scratch);
    return result;
}

/* ========================================================================= */
/* Public single-module entry point                                          */
/* ========================================================================= */
IrEmitResult ae_ir_emit(
    const SemanticProgram *program,
    const IrEmitOptions *options,
    Arena *result_arena
) {
    validate_inputs_or_abort(program, options, result_arena);

    IrSessionOptions sopts;
    memset(&sopts, 0, sizeof(sopts));
    sopts.cpu = options->cpu;
    sopts.opt_level = options->opt_level;
    sopts.reloc_mode = options->reloc_mode;
    sopts.code_model = options->code_model;
    sopts.prune_unreachable = options->prune_unreachable;
    sopts.emit_entry_wrapper_any = options->emit_entry_wrapper;
    sopts.emit_test_runner_any = options->emit_test_runner;

    DiagnosticSlice sess_diags = ae_diagnostic_slice_make(NULL, 0u);
    IrEmitSession *sess = ae_ir_session_create(program, &sopts, result_arena, &sess_diags);
    if (sess == NULL) {
        IrEmitResult fail;
        memset(&fail, 0, sizeof(fail));
        fail.ok = false;
        fail.diagnostics = sess_diags;
        return fail;
    }

    IrEmitResult res = ae_ir_session_emit(sess, options, result_arena);
    ae_ir_session_destroy(sess);
    return res;
}
