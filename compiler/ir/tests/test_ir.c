/* IR-API-01: independent & repeated include of <ae/ir/ir.h> with zero LLVM header leakage */
#include <ae/ir/ir.h>
#include <ae/ir/ir.h>

#if defined(LLVM_C_CORE_H) || defined(LLVM_C_TYPES_H) || defined(LLVM_C_TARGET_H)
#error "<ae/ir/ir.h> must not leak LLVM-C headers"
#endif

#include <ae/common/memory.h>
#include <ae/common/source.h>
#include <ae/common/string_view.h>
#include <ae/semantic/semantic.h>
#include <ae/syntax/syntax.h>

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <unity.h>

#include "core_fixture.h"

/* ========================================================================= */
/* Shared core/src pre-parsed fixture & test helpers                         */
/* ========================================================================= */
static const char *g_exe_path = NULL;
static SourceManager *g_core_sm = NULL;
static Arena *g_core_ast_arena = NULL;
static SemanticUnitInputSlice g_real_core_units = {NULL, 0};
static bool g_real_core_loaded = false;
static size_t g_vpath_seq = 0;

static void ensure_real_core_loaded(void) {
    if (g_real_core_loaded) return;
    g_core_sm = ae_source_manager_create();
    g_core_ast_arena = ae_arena_create();
    if (!ae_test_load_core_units(AE_CORE_LIB_DIR, g_core_sm, g_core_ast_arena, &g_real_core_units)) {
        abort();
    }
    g_real_core_loaded = true;
}

static void destroy_real_core(void) {
    if (!g_real_core_loaded) return;
    ae_arena_destroy(g_core_ast_arena);
    ae_source_manager_destroy(g_core_sm);
    g_core_ast_arena = NULL;
    g_core_sm = NULL;
    g_real_core_loaded = false;
}

void setUp(void) {}
void tearDown(void) {}

typedef struct TestUnitSpec {
    const char *rel_path;
    const char *code;
    bool is_test_unit;
} TestUnitSpec;

typedef struct TestProjectSpec {
    const char *project_key;
    bool is_core;
    bool is_entry;
    const SemanticProjectDepInput *deps;
    size_t dep_count;
    const SemanticEmbedInput *embeds;
    size_t embed_count;
    const SemanticLibraryInput *libs;
    size_t lib_count;
    const TestUnitSpec *units;
    size_t unit_count;
    bool is_runtime;
} TestProjectSpec;

typedef struct CompiledIr {
    SourceManager *sm;
    Arena *ast_arena;
    Arena *sem_arena;
    Arena *ir_arena;
    SemanticAnalyzeResult sem;
    IrEmitResult ir;
} CompiledIr;

static void destroy_compiled_ir(CompiledIr *ci) {
    if (ci->ir_arena != NULL) ae_arena_destroy(ci->ir_arena);
    if (ci->sem_arena != NULL) ae_arena_destroy(ci->sem_arena);
    if (ci->ast_arena != NULL) ae_arena_destroy(ci->ast_arena);
    if (ci->sm != NULL) ae_source_manager_destroy(ci->sm);
    memset(ci, 0, sizeof(*ci));
}

static IrEmitOptions default_ir_opts(void) {
    IrEmitOptions o;
    memset(&o, 0, sizeof(o));
    o.module_name = (StringView){NULL, 0};
    o.emit_flags = IR_EMIT_OBJECT;
    o.artifact = IR_ARTIFACT_EXECUTABLE;
    o.emit_project_id = SEMANTIC_INVALID_ID;
    o.opt_level = IR_OPT_DEFAULT;
    o.reloc_mode = IR_RELOC_DEFAULT;
    o.code_model = IR_CODE_MODEL_DEFAULT;
    o.verify_module = true;
    o.emit_entry_wrapper = true;
    return o;
}

static SemanticOptions make_sem_opts(
    SemanticOs os,
    SemanticArch arch,
    SemanticAbi abi,
    SemanticBuildMode mode
) {
    SemanticOptions o;
    memset(&o, 0, sizeof(o));
    o.target.os = os;
    o.target.arch = arch;
    o.target.abi = abi;
    o.mode = mode;
    o.kind = SEMANTIC_BUILD_KIND_NORMAL;
    return o;
}

static CompiledIr compile_projects(
    const TestProjectSpec *specs,
    size_t project_count,
    SemanticOptions sem_opts,
    IrEmitOptions ir_opts
) {
    ensure_real_core_loaded();
    CompiledIr ci;
    memset(&ci, 0, sizeof(ci));
    ci.sm = ae_source_manager_create();
    ci.ast_arena = ae_arena_create();
    ci.sem_arena = ae_arena_create();
    ci.ir_arena = ae_arena_create();

    SemanticProjectInput *projs = (SemanticProjectInput *)ae_arena_calloc(
        ci.ast_arena, project_count, sizeof(SemanticProjectInput)
    );
    for (size_t p = 0; p < project_count; ++p) {
        projs[p].project_id = (uint32_t)p;
        projs[p].project_key = ae_string_view_from_cstr(specs[p].project_key);
        projs[p].is_core = specs[p].is_core;
        projs[p].is_runtime = specs[p].is_runtime;
        projs[p].is_entry = specs[p].is_entry;
        projs[p].dependencies = ae_semantic_proj_dep_slice_make(specs[p].deps, specs[p].dep_count);
        projs[p].embeds = ae_semantic_embed_input_slice_make(specs[p].embeds, specs[p].embed_count);
        projs[p].libraries = ae_semantic_lib_input_slice_make(specs[p].libs, specs[p].lib_count);

        if (specs[p].is_core && specs[p].unit_count == 0) {
            projs[p].units = g_real_core_units;
        } else if (specs[p].is_runtime && specs[p].unit_count == 0) {
            TEST_ASSERT_TRUE_MESSAGE(
                ae_test_load_runtime_units(AE_RUNTIME_LIB_DIR, sem_opts.target, ci.sm, ci.ast_arena, &projs[p].units),
                "failed to load runtime units"
            );
        } else {
            SemanticUnitInput *units = (SemanticUnitInput *)ae_arena_calloc(
                ci.ast_arena, specs[p].unit_count, sizeof(SemanticUnitInput)
            );
            for (size_t u = 0; u < specs[p].unit_count; ++u) {
                char vpath[256];
                snprintf(vpath, sizeof(vpath), "ir%zu/%s/%s", g_vpath_seq++, specs[p].project_key, specs[p].units[u].rel_path);
                const Source *src = ae_source_manager_add_buffer(
                    ci.sm, vpath, ae_string_view_from_cstr(specs[p].units[u].code)
                );
                SyntaxParseResult pr = ae_syntax_parse(src, ci.ast_arena);
                if (pr.program == NULL || pr.diagnostics.count > 0) {
                    fprintf(stderr, "Syntax parse error in %s:\n", vpath);
                    for (size_t d = 0; d < pr.diagnostics.count; ++d) {
                        fprintf(stderr, "  code=%u %.*s\n", pr.diagnostics.data[d].code,
                                (int)pr.diagnostics.data[d].message.length,
                                (const char *)pr.diagnostics.data[d].message.data);
                    }
                    TEST_FAIL_MESSAGE("syntax parse failed");
                }
                units[u].source = src;
                units[u].ast = pr.program;
                units[u].rel_path = ae_string_view_from_cstr(specs[p].units[u].rel_path);
                units[u].is_test_unit = specs[p].units[u].is_test_unit;
            }
            projs[p].units = ae_semantic_unit_input_slice_make(units, specs[p].unit_count);
        }
    }

    SemanticInput sem_in;
    sem_in.projects = ae_semantic_proj_input_slice_make(projs, project_count);
    ci.sem = ae_semantic_analyze(&sem_in, &sem_opts, ci.sem_arena);
    if (ci.sem.program == NULL) {
        fprintf(stderr, "Semantic analysis failed (%zu diags):\n", ci.sem.diagnostics.count);
        for (size_t d = 0; d < ci.sem.diagnostics.count; ++d) {
            fprintf(stderr, "  code=%u %.*s\n", ci.sem.diagnostics.data[d].code,
                    (int)ci.sem.diagnostics.data[d].message.length,
                    (const char *)ci.sem.diagnostics.data[d].message.data);
        }
        TEST_FAIL_MESSAGE("semantic analysis failed");
    }

    ci.ir = ae_ir_emit(ci.sem.program, &ir_opts, ci.ir_arena);
    if (!ci.ir.ok) {
        fprintf(stderr, "ae_ir_emit failed (%zu diags):\n", ci.ir.diagnostics.count);
        for (size_t d = 0; d < ci.ir.diagnostics.count; ++d) {
            fprintf(stderr, "  code=%u %.*s\n", ci.ir.diagnostics.data[d].code,
                    (int)ci.ir.diagnostics.data[d].message.length,
                    (const char *)ci.ir.diagnostics.data[d].message.data);
        }
    }
    return ci;
}

static CompiledIr compile_single_app(
    const char *code,
    SemanticOptions sem_opts,
    IrEmitOptions ir_opts
) {
    SemanticProjectDepInput dep = {ae_string_view_from_cstr("core"), 0u};
    TestUnitSpec app_u[1] = {{"main.ae", code, false}};
    bool attach_runtime = ir_opts.emit_trap_runtime || ir_opts.emit_test_runner;
    TestProjectSpec projs[3];
    memset(projs, 0, sizeof(projs));
    projs[0].project_key = "core";
    projs[0].is_core = true;
    projs[1].project_key = "app";
    projs[1].is_entry = true;
    projs[1].deps = &dep;
    projs[1].dep_count = 1;
    projs[1].units = app_u;
    projs[1].unit_count = 1;
    if (attach_runtime) {
        projs[2].project_key = "runtime";
        projs[2].is_runtime = true;
    }
    return compile_projects(projs, attach_runtime ? 3u : 2u, sem_opts, ir_opts);
}

static const char *sv_find(StringView haystack, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0) return (const char *)haystack.data;
    if (haystack.data == NULL || haystack.length < nlen) return NULL;
    for (size_t i = 0; i + nlen <= haystack.length; ++i) {
        if (memcmp(haystack.data + i, needle, nlen) == 0) {
            return (const char *)(haystack.data + i);
        }
    }
    return NULL;
}

static bool sv_contains(StringView haystack, const char *needle) {
    return sv_find(haystack, needle) != NULL;
}

/* Extracts the single line containing `anchor` from LLVM IR into `buf`. */
static bool sv_extract_line(StringView ir, const char *anchor, char *buf, size_t buf_sz) {
    const char *hit = sv_find(ir, anchor);
    if (hit == NULL) return false;
    const char *base = (const char *)ir.data;
    const char *end = base + ir.length;
    const char *ls = hit;
    while (ls > base && ls[-1] != '\n') --ls;
    const char *le = hit;
    while (le < end && *le != '\n' && *le != '\r') ++le;
    size_t len = (size_t)(le - ls);
    if (len >= buf_sz) len = buf_sz - 1u;
    memcpy(buf, ls, len);
    buf[len] = '\0';
    return true;
}

/* Extracts a function body from `define ... @<name>(` through the matching `\n}` line. */
static StringView sv_extract_func_ir(StringView ir, const char *fn_anchor) {
    const char *hit = sv_find(ir, fn_anchor);
    if (hit == NULL) return (StringView){NULL, 0};
    const char *base = (const char *)ir.data;
    const char *end = base + ir.length;
    const char *ls = hit;
    while (ls > base && ls[-1] != '\n') --ls;
    const char *p = hit;
    while (p + 1 < end) {
        if (p[0] == '\n' && p[1] == '}') {
            return (StringView){(const uint8_t *)ls, (size_t)((p + 2) - ls)};
        }
        ++p;
    }
    return (StringView){(const uint8_t *)ls, (size_t)(end - ls)};
}

/* ========================================================================= */
/* Death-test subprocess runner (IR-API-01)                                  */
/* ========================================================================= */
static bool run_death_case(const char *case_name) {
#ifdef _WIN32
    char cmd[1024];
    snprintf(cmd, sizeof(cmd), "\"%s\" --death %s", g_exe_path, case_name);
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);
    if (!CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
        return false;
    }
    WaitForSingleObject(pi.hProcess, 15000);
    DWORD exit_code = 0;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return exit_code != 0;
#else
    pid_t pid = fork();
    if (pid < 0) return false;
    if (pid == 0) {
        execl(g_exe_path, g_exe_path, "--death", case_name, (char *)NULL);
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    return WIFSIGNALED(status) || (WIFEXITED(status) && WEXITSTATUS(status) != 0);
#endif
}

static int exec_death_case(const char *case_name) {
#ifdef _WIN32
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    ensure_real_core_loaded();
    SourceManager *sm = ae_source_manager_create();
    Arena *ast_arena = ae_arena_create();
    Arena *sem_arena = ae_arena_create();
    Arena *ir_arena = ae_arena_create();

    const Source *src = ae_source_manager_add_buffer(sm, "d.ae", ae_string_view_from_cstr("func f() {}\n"));
    SyntaxParseResult pr = ae_syntax_parse(src, ast_arena);
    SemanticUnitInput u = {src, pr.program, ae_string_view_from_cstr("d.ae"), false};
    SemanticProjectDepInput dep = {ae_string_view_from_cstr("core"), 0u};
    SemanticProjectInput projs[2];
    memset(projs, 0, sizeof(projs));
    projs[0].project_id = 0u;
    projs[0].project_key = ae_string_view_from_cstr("core");
    projs[0].is_core = true;
    projs[0].units = g_real_core_units;
    projs[1].project_id = 1u;
    projs[1].project_key = ae_string_view_from_cstr("app");
    projs[1].is_entry = true;
    projs[1].dependencies = ae_semantic_proj_dep_slice_make(&dep, 1);
    projs[1].units = ae_semantic_unit_input_slice_make(&u, 1);

    SemanticInput in;
    in.projects = ae_semantic_proj_input_slice_make(projs, 2);
    SemanticOptions sem_opts = make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG);
    SemanticAnalyzeResult sr = ae_semantic_analyze(&in, &sem_opts, sem_arena);
    if (sr.program == NULL) return 0;

    IrEmitOptions opts = default_ir_opts();
    if (strcmp(case_name, "null_program") == 0) {
        (void)ae_ir_emit(NULL, &opts, ir_arena);
    } else if (strcmp(case_name, "null_options") == 0) {
        (void)ae_ir_emit(sr.program, NULL, ir_arena);
    } else if (strcmp(case_name, "null_arena") == 0) {
        (void)ae_ir_emit(sr.program, &opts, NULL);
    } else if (strcmp(case_name, "zero_flags") == 0) {
        opts.emit_flags = 0u;
        (void)ae_ir_emit(sr.program, &opts, ir_arena);
    } else if (strcmp(case_name, "bad_flags") == 0) {
        opts.emit_flags = 0x80u;
        (void)ae_ir_emit(sr.program, &opts, ir_arena);
    } else if (strcmp(case_name, "bad_artifact") == 0) {
        opts.artifact = (IrArtifactKind)99;
        (void)ae_ir_emit(sr.program, &opts, ir_arena);
    } else if (strcmp(case_name, "bad_opt") == 0) {
        opts.opt_level = (IrOptLevel)99;
        (void)ae_ir_emit(sr.program, &opts, ir_arena);
    } else if (strcmp(case_name, "bad_reloc") == 0) {
        opts.reloc_mode = (IrRelocMode)99;
        (void)ae_ir_emit(sr.program, &opts, ir_arena);
    } else if (strcmp(case_name, "bad_code_model") == 0) {
        opts.code_model = (IrCodeModel)99;
        (void)ae_ir_emit(sr.program, &opts, ir_arena);
    } else if (strcmp(case_name, "bad_project_id") == 0) {
        opts.emit_project_id = 42u;
        (void)ae_ir_emit(sr.program, &opts, ir_arena);
    }

    ae_arena_destroy(ir_arena);
    ae_arena_destroy(sem_arena);
    ae_arena_destroy(ast_arena);
    ae_source_manager_destroy(sm);
    destroy_real_core();
    return 0; /* Should not reach here if abort() triggered */
}

/* ========================================================================= */
/* 1. IR-API-01: Header cleanliness, default options & abort preconditions   */
/* ========================================================================= */
static void test_ir_api_01_header_and_preconditions(void) {
    IrEmitOptions def = default_ir_opts();
    TEST_ASSERT_EQUAL_UINT32(IR_EMIT_OBJECT, def.emit_flags);
    TEST_ASSERT_EQUAL_INT(IR_ARTIFACT_EXECUTABLE, def.artifact);
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, def.emit_project_id);
    TEST_ASSERT_EQUAL_INT(IR_OPT_DEFAULT, def.opt_level);
    TEST_ASSERT_EQUAL_INT(IR_RELOC_DEFAULT, def.reloc_mode);
    TEST_ASSERT_EQUAL_INT(IR_CODE_MODEL_DEFAULT, def.code_model);
    TEST_ASSERT_TRUE(def.verify_module);
    TEST_ASSERT_TRUE(def.emit_entry_wrapper);

    static const char *const kCases[] = {
        "null_program",
        "null_options",
        "null_arena",
        "zero_flags",
        "bad_flags",
        "bad_artifact",
        "bad_opt",
        "bad_reloc",
        "bad_code_model",
        "bad_project_id",
    };
    for (size_t i = 0; i < sizeof(kCases) / sizeof(kCases[0]); ++i) {
        TEST_ASSERT_TRUE_MESSAGE(run_death_case(kCases[i]), kCases[i]);
    }
}

/* ========================================================================= */
/* 2. IR-TYPE-01: 5 targets, nested structs, @align, union, variant, opaque  */
/* ========================================================================= */
static void test_ir_type_01_five_targets_and_layouts(void) {
    const char *src =
        "struct OpaqueHandle;\n"
        "enum Tag: u16 { A = 1u16, B = 2u16 }\n"
        "@align(16u) struct Aligned16 { x: u8, y: u32 }\n"
        "union MixU { b: u8, q: i64, arr: Array$[u8, 12u] }\n"
        "variant Msg: u8 { Empty, Small: u16, Big: Aligned16, Ptr: &OpaqueHandle }\n"
        "struct Outer {\n"
        "    head: u8,\n"
        "    u: MixU,\n"
        "    tag: Tag,\n"
        "    msg: Msg,\n"
        "    al: Aligned16,\n"
        "    tail: Array$[u16, 3u],\n"
        "    op: &readonly OpaqueHandle,\n"
        "}\n"
        "@const let G_OUTER: &readonly Outer = var @zeroed(Outer);\n"
        "func inspect(p: &readonly Outer): u32 {\n"
        "    let o: Outer = *p;\n"
        "    match (o.msg)\n"
        "    ::Big as a {\n"
        "        return a.y + o.al.y;\n"
        "    }\n"
        "    else {}\n"
        "    return @itoi(u32, o.tail[1u]);\n"
        "}\n";

    typedef struct TargetCase {
        SemanticOs os;
        SemanticArch arch;
        SemanticAbi abi;
        const char *expected_triple;
    } TargetCase;

    static const TargetCase kTargets[5] = {
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU, "i686-unknown-linux-gnu"},
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC, "i686-pc-windows-msvc"},
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, "x86_64-unknown-linux-gnu"},
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, "x86_64-pc-windows-msvc"},
        {SEMANTIC_OS_MACOS, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_DARWIN, "arm64-apple-darwin"},
    };

    for (size_t i = 0; i < 5; ++i) {
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(
            src,
            make_sem_opts(kTargets[i].os, kTargets[i].arch, kTargets[i].abi, SEMANTIC_BUILD_MODE_DEBUG),
            ir_opts
        );
        TEST_ASSERT_TRUE_MESSAGE(ci.ir.ok, kTargets[i].expected_triple);
        TEST_ASSERT_EQUAL_size_t(0u, ci.ir.diagnostics.count);
        TEST_ASSERT_TRUE(ci.ir.output.llvm_ir.length > 0u);
        TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
        TEST_ASSERT_TRUE_MESSAGE(
            sv_contains(ci.ir.output.llvm_ir, kTargets[i].expected_triple),
            kTargets[i].expected_triple
        );
        destroy_compiled_ir(&ci);
    }
}

/* ========================================================================= */
/* 3. IR-ABI-01: 4 C ABIs exact IR signature verification                    */
/* ========================================================================= */
static void test_ir_abi_01_four_c_abis_signatures(void) {
    const char *src =
        "struct S1 { a: u8 }\n"
        "struct S3 { a: u8, b: u8, c: u8 }\n"
        "struct S4 { a: u32 }\n"
        "struct S8 { a: u32, b: i32 }\n"
        "struct S12 { a: u32, b: u32, c: u32 }\n"
        "struct S16 { a: i64, b: i64 }\n"
        "struct S24 { a: i64, b: i64, c: i64 }\n"
        "struct PairF32 { x: f32, y: f32 }\n"
        "struct Hfa4F32 { v: Array$[f32, 4u] }\n"
        "struct Hfa3F64 { x: f64, y: f64, z: f64 }\n"
        "union U8 { i: u64, f: f64 }\n"
        "enum SmallE: i8 { A = 1i8 }\n"
        "@align(8u) struct Over8 { a: u32 }\n"
        "struct WrapOver8 { tag: u32, inner: Over8 }\n"
        "struct Nat8 { a: u64, b: u32 }\n"
        "@export(\"abi_bool\") func abi_bool(b: bool) cdecl: bool { return b; }\n"
        "@export(\"abi_i8\") func abi_i8(v: i8) cdecl: i8 { return v; }\n"
        "@export(\"abi_u16\") func abi_u16(v: u16) cdecl: u16 { return v; }\n"
        "@export(\"abi_enum\") func abi_enum(e: SmallE) cdecl: SmallE { return e; }\n"
        "@export(\"abi_over8\") func abi_over8(v: Over8) cdecl: u32 { return v.a; }\n"
        "@export(\"abi_wrap_over8\") func abi_wrap_over8(v: WrapOver8) cdecl: u32 { return v.tag + v.inner.a; }\n"
        "@export(\"abi_nat8\") func abi_nat8(v: Nat8) cdecl: u32 { return v.b; }\n"
        "@export(\"abi_s1\") func abi_s1(v: S1) cdecl: S1 { return v; }\n"
        "@export(\"abi_s3\") func abi_s3(v: S3) cdecl: S3 { return v; }\n"
        "@export(\"abi_s4\") func abi_s4(v: S4) cdecl: S4 { return v; }\n"
        "@export(\"abi_s8\") func abi_s8(v: S8) cdecl: S8 { return v; }\n"
        "@export(\"abi_s12\") func abi_s12(v: S12) cdecl: S12 { return v; }\n"
        "@export(\"abi_s16\") func abi_s16(v: S16) cdecl: S16 { return v; }\n"
        "@export(\"abi_s24\") func abi_s24(v: S24) cdecl: S24 { return v; }\n"
        "@export(\"abi_pair_f32\") func abi_pair_f32(v: PairF32) cdecl: PairF32 { return v; }\n"
        "@export(\"abi_hfa4\") func abi_hfa4(v: Hfa4F32) cdecl: Hfa4F32 { return v; }\n"
        "@export(\"abi_hfa3\") func abi_hfa3(v: Hfa3F64) cdecl: Hfa3F64 { return v; }\n"
        "@export(\"abi_u8\") func abi_u8(u: U8) cdecl: U8 { return u; }\n"
        "@export(\"abi_spill\") func abi_spill(a: i64, b: i64, c: i64, d: i64, e: i64, s: S16) cdecl: i64 {\n"
        "    return a + b + c + d + e + s.a + s.b;\n"
        "}\n"
        "@export(\"abi_sys\") func abi_sys(x: i32) system: i32 { return x + 1; }\n";

    IrEmitOptions ir_opts = default_ir_opts();
    ir_opts.emit_flags = IR_EMIT_LLVM_IR;
    ir_opts.opt_level = IR_OPT_O0;
    ir_opts.verify_module = true;
    ir_opts.emit_entry_wrapper = false;

    char line[512];

    /* 3a. SysV AMD64 (linux-x86_64-gnu) */
    {
        CompiledIr ci = compile_single_app(
            src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG), ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        StringView ir = ci.ir.output.llvm_ir;

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_bool(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "zeroext"), line);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i8 @abi_bool(i8 zeroext"), line);
#if defined(AE_LLVM_VERSION_MAJOR) && AE_LLVM_VERSION_MAJOR >= 19
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "range(i8 0, 2)"), line);
#endif

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_i8(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "signext i8 @abi_i8(i8 signext"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_u16(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "zeroext i16 @abi_u16(i16 zeroext"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_enum(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "signext i8 @abi_enum(i8 signext"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_pair_f32(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "<2 x float>"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_s12(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "{ i64, i32 }"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_s24(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "sret("), line);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "byval("), line);

        /* 5 GPRs used + S16 needs 2 GPRs -> register exhaustion -> byval */
        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_spill(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "byval("), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_u8(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i64"), line);

        destroy_compiled_ir(&ci);
    }

    /* 3b. Win64 (windows-x86_64-msvc) */
    {
        CompiledIr ci = compile_single_app(
            src, make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_DEBUG), ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        StringView ir = ci.ir.output.llvm_ir;

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_s1(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i8 @abi_s1(i8"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_s8(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i64 @abi_s8(i64"), line);

        /* Win64: PairF32 is 8B power-of-2 -> passed/returned in GPR i64, NOT <2 x float> */
        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_pair_f32(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i64 @abi_pair_f32(i64"), line);

        /* Win64: S3 (3B non-pow2) & S16 (>8B) -> sret + indirect ptr WITHOUT byval */
        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_s3(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "sret("), line);
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "byval("), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_s16(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "sret("), line);
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "byval("), line);

        /* Win64: narrow ints omit signext/zeroext (only bool uses zeroext) */
        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_i8(", line, sizeof(line)));
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "signext"), line);
        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_u16(", line, sizeof(line)));
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "zeroext"), line);

        /* Win64 system cc is standard C cc, not x86_stdcallcc */
        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_sys(", line, sizeof(line)));
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "x86_stdcallcc"), line);

        destroy_compiled_ir(&ci);
    }

    /* 3c. AAPCS64 (linux-aarch64-gnu) & Darwin64 (macos-aarch64-darwin) */
    {
        CompiledIr ci_lin = compile_single_app(
            src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG), ir_opts
        );
        TEST_ASSERT_TRUE(ci_lin.ir.ok);
        StringView ir = ci_lin.ir.output.llvm_ir;

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_pair_f32(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "[2 x float] alignstack(8)"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_hfa4(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "[4 x float] alignstack(8)"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_hfa3(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "[3 x double] alignstack(8)"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_s1(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i8 @abi_s1(i64"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_s3(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i24 @abi_s3(i64"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_i8(", line, sizeof(line)));
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "signext"), line);

        /* AAPCS64 >16B non-HFA -> sret + indirect ptr WITHOUT byval */
        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_s24(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "sret("), line);
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "byval("), line);

        destroy_compiled_ir(&ci_lin);

        CompiledIr ci_mac = compile_single_app(
            src, make_sem_opts(SEMANTIC_OS_MACOS, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_DARWIN, SEMANTIC_BUILD_MODE_DEBUG), ir_opts
        );
        TEST_ASSERT_TRUE(ci_mac.ir.ok);
        StringView mir = ci_mac.ir.output.llvm_ir;

        TEST_ASSERT_TRUE(sv_extract_line(mir, "@abi_s1(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i8 @abi_s1(i64"), line);

        TEST_ASSERT_TRUE(sv_extract_line(mir, "@abi_s3(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i24 @abi_s3(i64"), line);

        TEST_ASSERT_TRUE(sv_extract_line(mir, "@abi_pair_f32(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "[2 x float]"), line);
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "alignstack("), line);

        TEST_ASSERT_TRUE(sv_extract_line(mir, "@abi_i8(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "signext i8 @abi_i8(i8 signext"), line);

        TEST_ASSERT_TRUE(sv_extract_line(mir, "@abi_u16(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "zeroext i16 @abi_u16(i16 zeroext"), line);
        destroy_compiled_ir(&ci_mac);
    }

    /* 3d. x86-32 (windows-x86-msvc stdcall + EAX/EDX:EAX, linux-x86-gnu byval/sret) */
    {
        CompiledIr ci_w32 = compile_single_app(
            src, make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_DEBUG), ir_opts
        );
        TEST_ASSERT_TRUE(ci_w32.ir.ok);
        StringView ir = ci_w32.ir.output.llvm_ir;

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_sys(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "x86_stdcallcc"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_s4(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i32 @abi_s4("), line);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "byval("), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_s8(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i64 @abi_s8("), line);

        /* Windows x86-32 MSVC: explicit over-align > 4 uses indirect ptr (no byval), natural align 8 uses byval */
        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_over8(", line, sizeof(line)));
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "byval("), line);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "ptr "), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_wrap_over8(", line, sizeof(line)));
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "byval("), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_nat8(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "byval("), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@abi_i8(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "signext i8 @abi_i8(i8 signext"), line);
        destroy_compiled_ir(&ci_w32);

        CompiledIr ci_l32 = compile_single_app(
            src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG), ir_opts
        );
        TEST_ASSERT_TRUE(ci_l32.ir.ok);
        TEST_ASSERT_TRUE(sv_extract_line(ci_l32.ir.output.llvm_ir, "@abi_sys(", line, sizeof(line)));
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "x86_stdcallcc"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ci_l32.ir.output.llvm_ir, "@abi_s4(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "sret("), line);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "byval("), line);

        TEST_ASSERT_TRUE(sv_extract_line(ci_l32.ir.output.llvm_ir, "@abi_over8(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "byval("), line);
        destroy_compiled_ir(&ci_l32);
    }
}

/* ========================================================================= */
/* 4. IR-OP-01: Wrapping int, div/rem traps, shift mask, strict FP, builtins */
/* ========================================================================= */
static void test_ir_op_01_arithmetic_shifts_floats_casts(void) {
    const char *src =
        "struct Pair { a: u32, b: u32 }\n"
        "@export(\"int_wrap\") func int_wrap(a: i32, b: i32) cdecl: i32 {\n"
        "    return (a + b) - (a * b);\n"
        "}\n"
        "@export(\"int_div\") func int_div(a: i32, b: i32) cdecl: i32 {\n"
        "    return (a / b) + (a % b);\n"
        "}\n"
        "@export(\"int_shift\") func int_shift(x: u32, y: i32, z: u64, n: usize) cdecl: u64 {\n"
        "    let s1: u32 = x << n;\n"
        "    let s2: i32 = y >> n;\n"
        "    let s3: u64 = z >> n;\n"
        "    return @itoi(u64, s1) + @itoi(u64, s2) + s3;\n"
        "}\n"
        "@export(\"fp_strict\") func fp_strict(a: f64, b: f64, c: f64) cdecl: f64 {\n"
        "    return -(a * b + c) / (a - b);\n"
        "}\n"
        "@export(\"sat_cast\") func sat_cast(a: f64, b: f32) cdecl: i64 {\n"
        "    let s: i32 = @ftoi(i32, a);\n"
        "    let u: u64 = @ftoi(u64, b);\n"
        "    return @itoi(i64, s) + @itoi(i64, u);\n"
        "}\n"
        "@export(\"ptr_off_bc\") func ptr_off_bc(p: &readonly u32, n: usize, f: f32, pr: Pair) cdecl: u32 {\n"
        "    let q: &readonly u32 = @offset(p, 3i);\n"
        "    let r: &readonly u32 = @offset(q, n);\n"
        "    let fb: u32 = @bitcast(u32, f);\n"
        "    let bytes: Array$[u8, 8u] = @bitcast(Array$[u8, 8u], pr);\n"
        "    return *r + fb + @itoi(u32, bytes[0u]);\n"
        "}\n"
        "@export(\"proj_inbounds\") func proj_inbounds(arr: &readonly Array$[Pair, 4u], i: usize) cdecl: u32 {\n"
        "    return *(arr[i].b);\n"
        "}\n"
        "@export(\"check_is_null\") func check_is_null(p: &readonly u32, f: &func(u32) cdecl: u32) cdecl: bool {\n"
        "    return @is_null(p) || @is_null(f);\n"
        "}\n";

    for (int mode_idx = 0; mode_idx < 2; ++mode_idx) {
        SemanticBuildMode bm = (mode_idx == 0) ? SEMANTIC_BUILD_MODE_DEBUG : SEMANTIC_BUILD_MODE_RELEASE;
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR;
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(
            src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, bm), ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        StringView ir = ci.ir.output.llvm_ir;

        /* Wrapping int ops: NO nsw / nuw */
        StringView wrap_fn = sv_extract_func_ir(ir, "@int_wrap(");
        TEST_ASSERT_TRUE(sv_contains(wrap_fn, "add i32"));
        TEST_ASSERT_TRUE(sv_contains(wrap_fn, "sub i32"));
        TEST_ASSERT_TRUE(sv_contains(wrap_fn, "mul i32"));
        TEST_ASSERT_FALSE(sv_contains(wrap_fn, "nsw"));
        TEST_ASSERT_FALSE(sv_contains(wrap_fn, "nuw"));

        /* Div/rem traps ALWAYS on in both DEBUG and RELEASE */
        StringView div_fn = sv_extract_func_ir(ir, "@int_div(");
        TEST_ASSERT_TRUE(sv_contains(div_fn, "call void @__ae_trap_at("));
        TEST_ASSERT_TRUE(sv_contains(ir, "division by zero"));
        TEST_ASSERT_TRUE(sv_contains(ir, "integer division overflow"));
        TEST_ASSERT_TRUE(sv_contains(div_fn, "sdiv i32"));
        TEST_ASSERT_TRUE(sv_contains(div_fn, "srem i32"));

        /* Branchless shift masks: rhs (usize=i64) & 31 / rhs & 63 */
        StringView sh_fn = sv_extract_func_ir(ir, "@int_shift(");
        TEST_ASSERT_TRUE(sv_contains(sh_fn, "and i64 "));
        TEST_ASSERT_TRUE(sv_contains(sh_fn, ", 31"));
        TEST_ASSERT_TRUE(sv_contains(sh_fn, ", 63"));
        TEST_ASSERT_TRUE(sv_contains(sh_fn, "trunc i64"));
        TEST_ASSERT_TRUE(sv_contains(sh_fn, "shl i32"));
        TEST_ASSERT_TRUE(sv_contains(sh_fn, "ashr i32"));
        TEST_ASSERT_TRUE(sv_contains(sh_fn, "lshr i64"));

        /* Strict IEEE 754 floats: no fast-math flags, no FMA */
        StringView fp_fn = sv_extract_func_ir(ir, "@fp_strict(");
        TEST_ASSERT_TRUE(sv_contains(fp_fn, "fmul double"));
        TEST_ASSERT_TRUE(sv_contains(fp_fn, "fadd double"));
        TEST_ASSERT_TRUE(sv_contains(fp_fn, "fsub double"));
        TEST_ASSERT_TRUE(sv_contains(fp_fn, "fdiv double"));
        TEST_ASSERT_TRUE(sv_contains(fp_fn, "fneg double"));
        TEST_ASSERT_FALSE(sv_contains(fp_fn, "fast "));
        TEST_ASSERT_FALSE(sv_contains(fp_fn, "contract "));
        TEST_ASSERT_FALSE(sv_contains(fp_fn, "nnan "));
        TEST_ASSERT_FALSE(sv_contains(fp_fn, "llvm.fmuladd"));

        /* Saturating float->int intrinsics */
        StringView sat_fn = sv_extract_func_ir(ir, "@sat_cast(");
        TEST_ASSERT_TRUE(sv_contains(sat_fn, "@llvm.fptosi.sat.i32.f64"));
        TEST_ASSERT_TRUE(sv_contains(sat_fn, "@llvm.fptoui.sat.i64.f32"));

        /* @offset (isize & usize, non-inbounds) & @bitcast */
        StringView ob_fn = sv_extract_func_ir(ir, "@ptr_off_bc(");
        TEST_ASSERT_TRUE(sv_contains(ob_fn, "getelementptr i32"));
        TEST_ASSERT_FALSE(sv_contains(ob_fn, "getelementptr inbounds i32"));
        TEST_ASSERT_TRUE(sv_contains(ob_fn, "bitcast float "));

        /* Sub-object field & checked array index projections emit inbounds GEPs */
        StringView proj_fn = sv_extract_func_ir(ir, "@proj_inbounds(");
        TEST_ASSERT_TRUE(sv_contains(proj_fn, "getelementptr inbounds %struct."));
        TEST_ASSERT_TRUE(sv_contains(proj_fn, "getelementptr inbounds i8, ptr %idx.proj, i64 4"));

        /* @is_null emits icmp eq ptr ..., null with NO debug null trap */
        StringView null_fn = sv_extract_func_ir(ir, "@check_is_null(");
        TEST_ASSERT_TRUE(sv_contains(null_fn, "icmp eq ptr "));
        TEST_ASSERT_TRUE(sv_contains(null_fn, ", null"));
        TEST_ASSERT_FALSE(sv_contains(null_fn, "@__ae_trap"));

        destroy_compiled_ir(&ci);
    }

    /* 32-bit x86 strict IEEE 754 SSE2 check: no x87 80-bit arithmetic instructions */
    {
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_ASSEMBLY;
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(
            src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "mulsd"));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "addsd"));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "subsd"));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "divsd"));
        TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "faddl"));
        TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "fmull"));
        destroy_compiled_ir(&ci);
    }
}

/* ========================================================================= */
/* 5. IR-SAFETY-01: DEBUG vs RELEASE check tiers, p[i] order, @zeroed memset */
/* ========================================================================= */
static void test_ir_safety_01_debug_vs_release_and_zeroed(void) {
    const char *src =
        "struct Padded { a: u8, b: u32 }\n"
        "variant OptI: u8 { None, Some: i32 }\n"
        "func halt_ext(): never { core::trap(\"explicit\"); }\n"
        "@export(\"chk_deref_set\") func chk_deref_set(p: &i32) cdecl: i32 {\n"
        "    let v: i32 = *p;\n"
        "    set p = v + 1;\n"
        "    return *p;\n"
        "}\n"
        "@export(\"chk_field\") func chk_field(p: &readonly Padded) cdecl: u32 {\n"
        "    return *(p.b);\n"
        "}\n"
        "@export(\"chk_arr_ref\") func chk_arr_ref(p: &readonly Array$[i32, 4u], idx: usize) cdecl: i32 {\n"
        "    return *(p[idx]);\n"
        "}\n"
        "@export(\"chk_ind_call\") func chk_ind_call(fp: &func(i32) cdecl: i32, x: i32) cdecl: i32 {\n"
        "    return fp(x);\n"
        "}\n"
        "@export(\"chk_match_ref\") func chk_match_ref(p: &readonly OptI) cdecl: i32 {\n"
        "    match (p)\n"
        "    ::Some as x { return *x; }\n"
        "    ::None { return 0; }\n"
        "}\n"
        "@export(\"chk_never\") func chk_never() cdecl: i32 {\n"
        "    halt_ext();\n"
        "}\n"
        "@export(\"chk_zeroed\") func chk_zeroed(out: &Padded) cdecl: u8 {\n"
        "    set out = @zeroed(Padded);\n"
        "    let bytes: Array$[u8, 8u] = @bitcast(Array$[u8, 8u], @zeroed(Padded));\n"
        "    return bytes[1u];\n"
        "}\n";

    /* DEBUG mode */
    {
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR;
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(
            src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG), ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        StringView ir = ci.ir.output.llvm_ir;

        /* Null checks emitted in DEBUG for deref, set, field, index, match ref, indirect call */
        TEST_ASSERT_TRUE(sv_contains(ir, "in chk_deref_set") && sv_contains(ir, "null pointer dereference"));
        TEST_ASSERT_TRUE(sv_contains(ir, "null pointer write"));
        TEST_ASSERT_TRUE(sv_contains(ir, "in chk_field") && sv_contains(ir, "null pointer field projection"));
        TEST_ASSERT_TRUE(sv_contains(ir, "in chk_arr_ref") && sv_contains(ir, "null pointer index projection"));
        TEST_ASSERT_TRUE(sv_contains(ir, "in chk_match_ref") && sv_contains(ir, "null pointer match"));
        TEST_ASSERT_TRUE(sv_contains(ir, "in chk_ind_call") && sv_contains(ir, "null function call"));

        /* In chk_arr_ref: null check MUST precede bounds check */
        StringView arr_fn = sv_extract_func_ir(ir, "@chk_arr_ref(");
        const char *null_pos = sv_find(arr_fn, "null.trap");
        const char *oob_pos = sv_find(arr_fn, "idx.trap");
        TEST_ASSERT_NOT_NULL(null_pos);
        TEST_ASSERT_NOT_NULL(oob_pos);
        TEST_ASSERT_TRUE_MESSAGE(null_pos < oob_pos, "p[i] must check null before bounds");

        /* Always-on checks */
        TEST_ASSERT_TRUE(sv_contains(ir, "in chk_arr_ref") && sv_contains(ir, "index out of bounds"));
        TEST_ASSERT_TRUE(sv_contains(ir, "in chk_never") && sv_contains(ir, "never function returned"));

        /* @zeroed(Padded) emits full-size (8 bytes) llvm.memset 0 */
        StringView z_fn = sv_extract_func_ir(ir, "@chk_zeroed(");
        TEST_ASSERT_TRUE(sv_contains(z_fn, "llvm.memset"));
        TEST_ASSERT_TRUE(sv_contains(z_fn, "i8 0, i64 8"));

        destroy_compiled_ir(&ci);
    }

    /* RELEASE mode (O0 for inspection + O2 for optimizer soundness) */
    {
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR;
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(
            src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        StringView ir = ci.ir.output.llvm_ir;

        /* Null checks SKIPPED in RELEASE */
        TEST_ASSERT_FALSE(sv_contains(ir, "null pointer"));
        TEST_ASSERT_FALSE(sv_contains(ir, "null function"));

        /* Bounds, never return guard, and @zeroed memset RETAINED in RELEASE */
        TEST_ASSERT_TRUE(sv_contains(ir, "in chk_arr_ref") && sv_contains(ir, "index out of bounds"));
        TEST_ASSERT_TRUE(sv_contains(ir, "in chk_never") && sv_contains(ir, "never function returned"));
        StringView z_fn = sv_extract_func_ir(ir, "@chk_zeroed(");
        TEST_ASSERT_TRUE(sv_contains(z_fn, "llvm.memset"));
        destroy_compiled_ir(&ci);

        /* Also verify RELEASE + O2 compiles & verifies cleanly */
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        CompiledIr ci_o2 = compile_single_app(
            src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
        );
        TEST_ASSERT_TRUE(ci_o2.ir.ok);
        TEST_ASSERT_TRUE(ci_o2.ir.output.object.count > 0u);
        destroy_compiled_ir(&ci_o2);
    }
}

/* ========================================================================= */
/* 6. IR-CTRL-01: Eval order, nested defer LIFO, : never fallthrough, @entry */
/* ========================================================================= */
static void test_ir_ctrl_01_eval_order_defer_never_entry(void) {
    const char *src =
        "@import(\"rec_a\") func rec_a() cdecl: i32;\n"
        "@import(\"rec_b\") func rec_b() cdecl: i32;\n"
        "@import(\"step1\") func step1() cdecl;\n"
        "@import(\"step2\") func step2() cdecl;\n"
        "@import(\"step3\") func step3() cdecl;\n"
        "@import(\"outer_never_defer\") func outer_never_defer() cdecl;\n"
        "struct Pair { first: i32, second: i32 }\n"
        "@export(\"eval_order\") func eval_order() cdecl: Pair {\n"
        "    return Pair{ second = rec_b(), first = rec_a() };\n"
        "}\n"
        "@export(\"defer_ret\") func defer_ret(flag: bool) cdecl: i32 {\n"
        "    defer step1();\n"
        "    {\n"
        "        defer step2();\n"
        "        if (flag) {\n"
        "            defer step3();\n"
        "            return 42;\n"
        "        }\n"
        "    }\n"
        "    return 0;\n"
        "}\n"
        "@export(\"defer_loop\") func defer_loop(n: i32) cdecl: i32 {\n"
        "    defer step1();\n"
        "    let i = var 0;\n"
        "    let ro: &readonly i32 = i;\n"
        "    let scratch = var @uninit(Array$[i32, 2u]);\n"
        "    set scratch[0u] = 0;\n"
        "    while (*ro < n) {\n"
        "        defer step2();\n"
        "        set i = *i + 1;\n"
        "        if (*i == 2) { continue; }\n"
        "        if (*i == 4) { break; }\n"
        "    }\n"
        "    return *i + *(scratch[0u]);\n"
        "}\n"
        "@export(\"never_fall\") func never_fall() cdecl: never {\n"
        "    defer outer_never_defer();\n"
        "    step1();\n"
        "}\n"
        "@entry func app_start() {\n"
        "    step1();\n"
        "}\n";

    IrEmitOptions ir_opts = default_ir_opts();
    ir_opts.emit_flags = IR_EMIT_LLVM_IR;
    ir_opts.opt_level = IR_OPT_O0;
    ir_opts.verify_module = true;
    ir_opts.emit_entry_wrapper = true;

    CompiledIr ci = compile_single_app(
        src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG), ir_opts
    );
    TEST_ASSERT_TRUE(ci.ir.ok);
    StringView ir = ci.ir.output.llvm_ir;

    /* Out-of-order composite literal evaluates source-order: rec_b() before rec_a() */
    StringView eo_fn = sv_extract_func_ir(ir, "@eval_order(");
    const char *pb = sv_find(eo_fn, "call i32 @rec_b()");
    const char *pa = sv_find(eo_fn, "call i32 @rec_a()");
    TEST_ASSERT_NOT_NULL(pb);
    TEST_ASSERT_NOT_NULL(pa);
    TEST_ASSERT_TRUE_MESSAGE(pb < pa, "composite literal must evaluate in source order");

    /* Nested defer LIFO on early return: step3 -> step2 -> step1 */
    StringView dr_fn = sv_extract_func_ir(ir, "@defer_ret(");
    const char *p3 = sv_find(dr_fn, "call void @step3()");
    TEST_ASSERT_NOT_NULL(p3);
    const char *p2 = strstr(p3, "call void @step2()");
    TEST_ASSERT_NOT_NULL(p2);
    const char *p1 = strstr(p2, "call void @step1()");
    TEST_ASSERT_NOT_NULL(p1);
    TEST_ASSERT_TRUE(p3 < p2 && p2 < p1);

    /* Loop defer on continue/break: step2 runs inside loop, step1 runs on exit */
    StringView dl_fn = sv_extract_func_ir(ir, "@defer_loop(");
    TEST_ASSERT_TRUE(sv_contains(dl_fn, "call void @step2()"));
    TEST_ASSERT_TRUE(sv_contains(dl_fn, "call void @step1()"));

    /* : never fallthrough traps WITHOUT executing outer_never_defer */
    StringView nf_fn = sv_extract_func_ir(ir, "@never_fall(");
    TEST_ASSERT_TRUE(sv_contains(nf_fn, "call void @__ae_trap_at("));
    TEST_ASSERT_TRUE(sv_contains(ir, "in never_fall") && sv_contains(ir, "never function fell through"));
    TEST_ASSERT_FALSE_MESSAGE(sv_contains(nf_fn, "@outer_never_defer"), "never fallthrough must NOT run outer defer");

    /* @entry wrapper emits external i32 @main(i32, ptr) returning 0 */
    StringView main_fn = sv_extract_func_ir(ir, "define i32 @main(");
    TEST_ASSERT_TRUE(main_fn.length > 0u);
    TEST_ASSERT_TRUE(sv_contains(main_fn, "ret i32 0"));

    destroy_compiled_ir(&ci);

    /* With emit_entry_wrapper = false, NO @main is emitted */
    ir_opts.emit_entry_wrapper = false;
    CompiledIr ci_no_main = compile_single_app(
        src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG), ir_opts
    );
    TEST_ASSERT_TRUE(ci_no_main.ir.ok);
    TEST_ASSERT_FALSE(sv_contains(ci_no_main.ir.output.llvm_ir, "@main("));
    destroy_compiled_ir(&ci_no_main);

    /* @entry : never emits @main calling entry + trap + unreachable */
    const char *never_entry_src =
        "@entry func die(): never { core::trap(\"bye\"); }\n";
    ir_opts.emit_entry_wrapper = true;
    CompiledIr ci_ne = compile_single_app(
        never_entry_src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG), ir_opts
    );
    TEST_ASSERT_TRUE(ci_ne.ir.ok);
    StringView ne_main = sv_extract_func_ir(ci_ne.ir.output.llvm_ir, "define i32 @main(");
    TEST_ASSERT_TRUE(sv_contains(ne_main, "call void @__ae_trap_at("));
    TEST_ASSERT_TRUE(sv_contains(ne_main, "unreachable"));
    destroy_compiled_ir(&ci_ne);
}

/* ========================================================================= */
/* 7. IR-FFI-01: Linkage, visibility, dllimport/export, split project, TLS   */
/* ========================================================================= */
static void test_ir_ffi_01_linkage_visibility_dynamic_split_globals(void) {
    SemanticProjectDepInput dep_core = {ae_string_view_from_cstr("core"), 0u};
    SemanticProjectDepInput app_deps[2] = {
        {ae_string_view_from_cstr("core"), 0u},
        {ae_string_view_from_cstr("dep"), 1u},
    };
    SemanticLibraryInput app_libs[2] = {
        {ae_string_view_from_cstr("stlib"), SEMANTIC_LIBRARY_STATIC},
        {ae_string_view_from_cstr("dynlib"), SEMANTIC_LIBRARY_DYNAMIC},
    };

    const char *dep_src =
        "@public func dep_internal(x: i32): i32 { return x + 10; }\n"
        "@export(\"dep_exp\") func dep_exp(x: i32) cdecl: i32 { return dep_internal(x); }\n";

    const char *app_src =
        "struct OpaqueExt;\n"
        "union PtrU { p: &readonly i32, raw: usize }\n"
        "variant PtrV: u8 { None, Some: &readonly i32 }\n"
        "struct Elem { p: &readonly i32, u: PtrU }\n"
        "struct WrapArr { tag: u8, arr: Array$[Elem, 2u] }\n"
        "@import(\"c_static\") func c_static() cdecl;\n"
        "@import(stlib, \"lib_static\") func lib_static() cdecl;\n"
        "@import(dynlib, \"lib_dyn\") func lib_dyn() cdecl;\n"
        "@import(\"ext_ro\") let EXT_RO: &readonly i32;\n"
        "@import(dynlib, \"ext_dyn_g\") let EXT_DYN_G: &readonly i32;\n"
        "@import(dynlib, \"ext_opaque\") let EXT_OPQ: &readonly OpaqueExt;\n"
        "@const let CONST_G: &readonly i32 = var 42;\n"
        "@static let MUT_G: &i32 = var 7;\n"
        "@thread_local let TLS_G: &i32 = var 9;\n"
        "@const let PURE_U: &readonly PtrU = var PtrU{ raw = 0x1234u };\n"
        "@const let RELOC_U: &readonly PtrU = var PtrU{ p = CONST_G };\n"
        "@const let RELOC_V: &readonly PtrV = var PtrV::Some{ CONST_G };\n"
        "@const let RELOC_NESTED: &readonly WrapArr = var WrapArr{\n"
        "    tag = 1u8,\n"
        "    arr = Array$[Elem, 2u]{\n"
        "        Elem{ p = CONST_G, u = PtrU{ p = CONST_G } },\n"
        "        Elem{ p = CONST_G, u = PtrU{ raw = 99u } },\n"
        "    },\n"
        "};\n"
        "@export(\"app_exp\") func app_exp(x: i32) cdecl: i32 {\n"
        "    c_static();\n"
        "    lib_static();\n"
        "    lib_dyn();\n"
        "    let opq: &readonly OpaqueExt = EXT_OPQ;\n"
        "    let r: i32 = dep::dep_internal(x) + *EXT_RO + *EXT_DYN_G + *CONST_G + *MUT_G + *TLS_G;\n"
        "    let pv: PtrV = *RELOC_V;\n"
        "    let pu: PtrU = *RELOC_U;\n"
        "    let pr: PtrU = *PURE_U;\n"
        "    let wn: WrapArr = *RELOC_NESTED;\n"
        "    if (opq == @null(&readonly OpaqueExt)) { return 0; }\n"
        "    let pv_v = var 0;\n"
        "    match (pv) ::Some as sp { set pv_v = *sp; } ::None {}\n"
        "    return r + *(pu.p) + *pv_v + @itoi(i32, pr.raw) + *(wn.arr[0u].u.p);\n"
        "}\n";

    TestUnitSpec dep_u[1] = {{"dep.ae", dep_src, false}};
    TestUnitSpec app_u[1] = {{"app.ae", app_src, false}};

    TestProjectSpec projs[3];
    memset(projs, 0, sizeof(projs));
    projs[0].project_key = "core";
    projs[0].is_core = true;

    projs[1].project_key = "dep";
    projs[1].is_entry = false;
    projs[1].deps = &dep_core;
    projs[1].dep_count = 1;
    projs[1].units = dep_u;
    projs[1].unit_count = 1;

    projs[2].project_key = "app";
    projs[2].is_entry = true;
    projs[2].deps = app_deps;
    projs[2].dep_count = 2;
    projs[2].libs = app_libs;
    projs[2].lib_count = 2;
    projs[2].units = app_u;
    projs[2].unit_count = 1;

    char line[512];

    /* 7a. Windows DYNAMIC_LIB: dllimport on dynlib, dllexport ONLY on entry project app_exp (NOT dep_exp!) */
    {
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.artifact = IR_ARTIFACT_DYNAMIC_LIB;
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_projects(
            projs, 3,
            make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_DEBUG),
            ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        StringView ir = ci.ir.output.llvm_ir;

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@c_static(", line, sizeof(line)));
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "dllimport"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@lib_static(", line, sizeof(line)));
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "dllimport"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@lib_dyn(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "dllimport"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@app_exp(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "dllexport"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@dep_exp(", line, sizeof(line)));
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "dllexport"), line);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "hidden"), line);

        /* External global MUST NOT be marked constant, even if &readonly */
        TEST_ASSERT_TRUE(sv_extract_line(ir, "@ext_ro =", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "external global"), line);
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "constant"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@ext_dyn_g =", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "dllimport"), line);
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "constant"), line);

        /* TLS & zero static constructors */
        TEST_ASSERT_TRUE(sv_contains(ir, "thread_local global"));
        TEST_ASSERT_FALSE(sv_contains(ir, "llvm.global_ctors"));
        TEST_ASSERT_FALSE(sv_contains(ir, ".init_array"));
        TEST_ASSERT_FALSE(sv_contains(ir, ".CRT$XCU"));

        destroy_compiled_ir(&ci);
    }

    /* 7b. Windows EXECUTABLE & STATIC_LIB: app_exp MUST be hidden and NOT dllexport */
    {
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR;
        ir_opts.artifact = IR_ARTIFACT_EXECUTABLE;
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_projects(
            projs, 3,
            make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_DEBUG),
            ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(sv_extract_line(ci.ir.output.llvm_ir, "@app_exp(", line, sizeof(line)));
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "dllexport"), line);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "hidden"), line);
        destroy_compiled_ir(&ci);
    }

    /* 7c. Linux DYNAMIC_LIB: NO dllimport/dllexport; app_exp default vis, dep_exp hidden vis */
    {
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR;
        ir_opts.artifact = IR_ARTIFACT_DYNAMIC_LIB;
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_projects(
            projs, 3,
            make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG),
            ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        StringView ir = ci.ir.output.llvm_ir;
        TEST_ASSERT_FALSE(sv_contains(ir, "dllimport"));
        TEST_ASSERT_FALSE(sv_contains(ir, "dllexport"));

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@app_exp(", line, sizeof(line)));
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "hidden"), line);

        TEST_ASSERT_TRUE(sv_extract_line(ir, "@dep_exp(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "hidden"), line);
        destroy_compiled_ir(&ci);
    }

    /* 7d. Split-project emission: project 1 (dep) vs project 2 (app) */
    {
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.artifact = IR_ARTIFACT_STATIC_LIB;
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.emit_entry_wrapper = false;

        /* Emit dep (project 1): dep_exp defined, app_exp only declared */
        ir_opts.emit_project_id = 1u;
        CompiledIr ci_dep = compile_projects(
            projs, 3,
            make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG),
            ir_opts
        );
        TEST_ASSERT_TRUE(ci_dep.ir.ok);
        TEST_ASSERT_TRUE(sv_contains(ci_dep.ir.output.llvm_ir, "define hidden i32 @dep_exp("));
        TEST_ASSERT_TRUE(sv_contains(ci_dep.ir.output.llvm_ir, "declare hidden i32 @app_exp("));
        destroy_compiled_ir(&ci_dep);

        /* Emit app (project 2): app_exp defined, dep_exp only declared */
        ir_opts.emit_project_id = 2u;
        CompiledIr ci_app = compile_projects(
            projs, 3,
            make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG),
            ir_opts
        );
        TEST_ASSERT_TRUE(ci_app.ir.ok);
        TEST_ASSERT_TRUE(sv_contains(ci_app.ir.output.llvm_ir, "define hidden i32 @app_exp("));
        TEST_ASSERT_TRUE(sv_contains(ci_app.ir.output.llvm_ir, "declare hidden i32 @dep_exp("));
        destroy_compiled_ir(&ci_app);
    }
}

/* ========================================================================= */
/* 8. IR-INTRINSIC-01: All 25 intrinsics + fn ptr + ref atomics + O0/O2      */
/* ========================================================================= */
static void test_ir_intrinsic_01_all_21_intrinsics_and_full_core(void) {
    const char *src =
        "func use_all_intrinsics(p32: &u32, pb: &bool, pp: & &u32, raw: &u8, val: u32, v16: u16, v64: u64): u32 {\n"
        "    // Bit ops + float sqrt + taking function reference to @intrinsic\n"
        "    let fp: &func(u32): u32 = u32::count_ones;\n"
        "    let c1: u32 = fp(val) + u8::count_ones(0x55u8) + u64::count_ones(v64);\n"
        "    let lz: u32 = u32::leading_zeros(val) + u32::trailing_zeros(val);\n"
        "    let sw: u32 = u32::byte_swap(val) + @itoi(u32, u16::byte_swap(v16));\n"
        "    let mh_fp: &func(u64, u64): u64 = Intrinsics::mul_high_u64;\n"
        "    let mh: u32 = @itoi(u32, mh_fp(v64, u64::MAX));\n"
        "    let sq_fp: &func(f64): f64 = Intrinsics::sqrt_f64;\n"
        "    let sq_sum: u32 = @ftoi(u32, Intrinsics::sqrt_f32(4.0_f32)) + @ftoi(u32, sq_fp(9.0_f64));\n"
        "    // Unaligned, volatile & raw byte-block ops\n"
        "    let ul: u32 = Memory::unaligned_load$[u32](raw);\n"
        "    Memory::unaligned_store$[u32](raw, ul + 1u32);\n"
        "    let vl: u32 = Memory::volatile_load$[u32](p32);\n"
        "    Memory::volatile_store$[u32](p32, vl + 2u32);\n"
        "    let tmp_buf: &Array$[u8, 8u] = var @uninit(Array$[u8, 8u]);\n"
        "    Memory::copy_bytes(tmp_buf[0u], raw, 4u);\n"
        "    Memory::move_bytes(tmp_buf[1u], tmp_buf[0u], 4u);\n"
        "    Memory::fill_bytes(tmp_buf[0u], 0xAA_u8, 8u);\n"
        "    Memory::volatile_zero_bytes(tmp_buf[0u], 8u);\n"
        "    // Atomics: load, store, swap, fetch_add/sub/and/or/xor, cas, cas_weak\n"
        "    let al: u32 = Atomic::load_acquire$[u32](p32);\n"
        "    Atomic::store_release$[u32](p32, al + 1u32);\n"
        "    let old_sw: u32 = Atomic::swap_acq_rel$[u32](p32, 10u32);\n"
        "    let old_add: u32 = Atomic::fetch_add_relaxed$[u32](p32, 1u32);\n"
        "    let old_sub: u32 = Atomic::fetch_sub_acquire$[u32](p32, 1u32);\n"
        "    let old_and: u32 = Atomic::fetch_and_release$[u32](p32, 0xFFu32);\n"
        "    let old_or: u32 = Atomic::fetch_or_acq_rel$[u32](p32, 0x10u32);\n"
        "    let old_xor: u32 = Atomic::fetch_xor_seq_cst$[u32](p32, 0x01u32);\n"
        "    let r1: StatusWith$[u32] = Atomic::cas_seq_cst_acquire$[u32](p32, 10u32, 20u32);\n"
        "    let r2: StatusWith$[u32] = Atomic::cas_weak_acq_rel_relaxed$[u32](p32, 20u32, 30u32);\n"
        "    let r1v: &u32 = var 0u32;\n"
        "    match (r1) ::Error as e { set r1v = e; } ::Success {}\n"
        "    let r2v: &u32 = var 0u32;\n"
        "    match (r2) ::Error as e { set r2v = e; } ::Success {}\n"
        "    // bool atomics\n"
        "    let bl: bool = Atomic::load_seq_cst$[bool](pb);\n"
        "    Atomic::store_relaxed$[bool](pb, bl);\n"
        "    let bsw: bool = Atomic::swap_seq_cst$[bool](pb, true);\n"
        "    let bx: bool = Atomic::fetch_xor_acq_rel$[bool](pb, bsw);\n"
        "    let bcas: StatusWith$[bool] = Atomic::cas_seq_cst_relaxed$[bool](pb, bx, false);\n"
        "    // reference atomics (&u32)\n"
        "    let pl: &u32 = Atomic::load_acquire$[&u32](pp);\n"
        "    Atomic::store_release$[&u32](pp, pl);\n"
        "    let psw: &u32 = Atomic::swap_acq_rel$[&u32](pp, p32);\n"
        "    let pcas: StatusWith$[&u32] = Atomic::cas_seq_cst_relaxed$[&u32](pp, psw, p32);\n"
        "    let _pr = var p32;\n"
        "    match (pcas) ::Error as e { set _pr = e; } ::Success {}\n"
        "    // Atomic fences, compiler fences & spin_loop\n"
        "    Atomic::fence_acquire();\n"
        "    Atomic::fence_release();\n"
        "    Atomic::fence_acq_rel();\n"
        "    Atomic::fence_seq_cst();\n"
        "    Atomic::compiler_fence_acquire();\n"
        "    Atomic::compiler_fence_release();\n"
        "    Atomic::compiler_fence_acq_rel();\n"
        "    Atomic::compiler_fence_seq_cst();\n"
        "    Atomic::spin_loop();\n"
        "    if (bcas is ::Error) {\n"
        "        core::trap(\"cas err\");\n"
        "    }\n"
        "    return c1 + lz + sw + mh + sq_sum + old_sw + old_add + old_sub + old_and + old_or + old_xor + *r1v + *r2v;\n"
        "}\n";

    /* O0: emit ALL 4 formats (.ll, .bc, .o, .s) across full 35-file core + user */
    {
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_BITCODE | IR_EMIT_OBJECT | IR_EMIT_ASSEMBLY;
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(
            src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG), ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_EQUAL_size_t(0u, ci.ir.diagnostics.count);
        TEST_ASSERT_TRUE(ci.ir.output.llvm_ir.length > 0u);
        TEST_ASSERT_TRUE(ci.ir.output.bitcode.count >= 4u);
        TEST_ASSERT_EQUAL_UINT8('B', ci.ir.output.bitcode.data[0]);
        TEST_ASSERT_EQUAL_UINT8('C', ci.ir.output.bitcode.data[1]);
        TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
        TEST_ASSERT_TRUE(ci.ir.output.assembly.length > 0u);

        StringView ir = ci.ir.output.llvm_ir;
        TEST_ASSERT_TRUE(sv_contains(ir, "@llvm.ctpop.i32"));
        TEST_ASSERT_TRUE(sv_contains(ir, "@llvm.ctlz.i32"));
        TEST_ASSERT_TRUE(sv_contains(ir, "@llvm.cttz.i32"));
        TEST_ASSERT_TRUE(sv_contains(ir, "@llvm.bswap.i32"));
        TEST_ASSERT_TRUE(sv_contains(ir, "@llvm.bswap.i16"));
        TEST_ASSERT_TRUE(sv_contains(ir, "zext i64"));
        TEST_ASSERT_TRUE(sv_contains(ir, "lshr i128"));
        TEST_ASSERT_TRUE(sv_contains(ir, "@llvm.sqrt.f32"));
        TEST_ASSERT_TRUE(sv_contains(ir, "@llvm.sqrt.f64"));
        TEST_ASSERT_TRUE(sv_contains(ir, "load i32, ptr %0, align 1"));
        TEST_ASSERT_TRUE(sv_contains(ir, "store i32 %1, ptr %0, align 1"));
        TEST_ASSERT_TRUE(sv_contains(ir, "load volatile i32"));
        TEST_ASSERT_TRUE(sv_contains(ir, "store volatile i32"));
        TEST_ASSERT_TRUE(sv_contains(ir, "@llvm.memcpy."));
        TEST_ASSERT_TRUE(sv_contains(ir, "@llvm.memmove."));
        TEST_ASSERT_TRUE(sv_contains(ir, "@llvm.memset."));
        TEST_ASSERT_TRUE(sv_contains(ir, "load atomic i32"));
        TEST_ASSERT_TRUE(sv_contains(ir, "store atomic i32"));
        TEST_ASSERT_TRUE(sv_contains(ir, "load atomic ptr"));
        TEST_ASSERT_TRUE(sv_contains(ir, "store atomic ptr"));
        TEST_ASSERT_TRUE(sv_contains(ir, "atomicrmw xchg"));
        TEST_ASSERT_TRUE(sv_contains(ir, "atomicrmw add"));
        TEST_ASSERT_TRUE(sv_contains(ir, "atomicrmw sub"));
        TEST_ASSERT_TRUE(sv_contains(ir, "atomicrmw and"));
        TEST_ASSERT_TRUE(sv_contains(ir, "atomicrmw or"));
        TEST_ASSERT_TRUE(sv_contains(ir, "atomicrmw xor"));
        TEST_ASSERT_TRUE(sv_contains(ir, "cmpxchg ptr"));
        TEST_ASSERT_TRUE(sv_contains(ir, "cmpxchg weak ptr"));
        TEST_ASSERT_TRUE(sv_contains(ir, "fence acquire"));
        TEST_ASSERT_TRUE(sv_contains(ir, "fence release"));
        TEST_ASSERT_TRUE(sv_contains(ir, "fence acq_rel"));
        TEST_ASSERT_TRUE(sv_contains(ir, "fence seq_cst"));
        TEST_ASSERT_TRUE(sv_contains(ir, "fence syncscope(\"singlethread\") acquire"));
        TEST_ASSERT_TRUE(sv_contains(ir, "fence syncscope(\"singlethread\") release"));
        TEST_ASSERT_TRUE(sv_contains(ir, "fence syncscope(\"singlethread\") acq_rel"));
        TEST_ASSERT_TRUE(sv_contains(ir, "fence syncscope(\"singlethread\") seq_cst"));
        TEST_ASSERT_TRUE(sv_contains(ir, "@llvm.x86.sse2.pause"));
        TEST_ASSERT_TRUE(sv_contains(ir, "alwaysinline"));

        destroy_compiled_ir(&ci);
    }

    /* AArch64 O0: verify spin_loop lowers to llvm.aarch64.isb */
    {
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(
            src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG), ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "@llvm.aarch64.isb"));
        TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
        destroy_compiled_ir(&ci);
    }

    /* O2: emit ALL 4 formats across full 35-file core + user (verifies PassManager + codegen + zero leaks) */
    {
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_BITCODE | IR_EMIT_OBJECT | IR_EMIT_ASSEMBLY;
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(
            src, make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_EQUAL_size_t(0u, ci.ir.diagnostics.count);
        TEST_ASSERT_TRUE(ci.ir.output.llvm_ir.length > 0u);
        TEST_ASSERT_TRUE(ci.ir.output.bitcode.count >= 4u);
        TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
        TEST_ASSERT_TRUE(ci.ir.output.assembly.length > 0u);
        destroy_compiled_ir(&ci);
    }

    /* Hardware sqrt zero-libm assembly verification across x86_64, x86 (+sse2), and aarch64 */
    {
        const char *sqrt_src =
            "@export(\"ae_sqrt32\") func ae_sqrt32(x: f32) cdecl: f32 { return Intrinsics::sqrt_f32(x); }\n"
            "@export(\"ae_sqrt64\") func ae_sqrt64(x: f64) cdecl: f64 { return Intrinsics::sqrt_f64(x); }\n";
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_ASSEMBLY | IR_EMIT_OBJECT;
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.prune_unreachable = true;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        /* x86_64 Linux GNU */
        {
            CompiledIr ci = compile_single_app(
                sqrt_src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "sqrtss"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "sqrtsd"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "callq"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "sqrtf"));
            destroy_compiled_ir(&ci);
        }

        /* x86 (i686 +sse2) Linux GNU */
        {
            CompiledIr ci = compile_single_app(
                sqrt_src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "sqrtss"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "sqrtsd"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "calll"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "sqrtf"));
            destroy_compiled_ir(&ci);
        }

        /* AArch64 Linux GNU */
        {
            CompiledIr ci = compile_single_app(
                sqrt_src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "fsqrt\ts0, s0"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "fsqrt\td0, d0"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "\tbl\t"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "sqrtf"));
            destroy_compiled_ir(&ci);
        }
    }

    /* Hardware mul_high_{u64,i64}, bit_reverse, fabs/copysign zero-runtime-helper + volatile_zero_bytes DSE-resistance verification */
    {
        const char *crypto_prim_src =
            "@export(\"ae_mulhi64\") func ae_mulhi64(a: u64, b: u64) cdecl: u64 { return Intrinsics::mul_high_u64(a, b); }\n"
            "@export(\"ae_mulhi_i64\") func ae_mulhi_i64(a: i64, b: i64) cdecl: i64 { return Intrinsics::mul_high_i64(a, b); }\n"
            "@export(\"ae_bitrev\") func ae_bitrev(a: u8, b: u32, c: u64) cdecl: u64 {\n"
            "    return @itoi(u64, u8::bit_reverse(a)) + @itoi(u64, u32::bit_reverse(b)) + u64::bit_reverse(c);\n"
            "}\n"
            "@export(\"ae_fabs_cs\") func ae_fabs_cs(x: f64, y: f64, xf: f32, yf: f32) cdecl: f64 {\n"
            "    return f64::abs(x) + f64::copysign(x, y) + @ftof(f64, f32::abs(xf) + f32::copysign(xf, yf));\n"
            "}\n"
            "@export(\"ae_wipe16\") func ae_wipe16(seed: u8) cdecl {\n"
            "    let buf = var Array$[u8, 16u]{ seed, seed, seed, seed, seed, seed, seed, seed, seed, seed, seed, seed, seed, seed, seed, seed };\n"
            "    Memory::volatile_zero_bytes(buf[0u], 16u);\n"
            "}\n";
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_ASSEMBLY | IR_EMIT_OBJECT;
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.prune_unreachable = true;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        /* x86_64 Linux GNU */
        {
            CompiledIr ci = compile_single_app(
                crypto_prim_src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "mulq"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "imulq"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "callq"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "__multi3"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "copysign"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "store volatile i8 0"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "fence syncscope(\"singlethread\") seq_cst"));
            destroy_compiled_ir(&ci);
        }

        /* x86 (i686) Windows MSVC: must NOT emit __multi3 or any runtime helper call */
        {
            CompiledIr ci = compile_single_app(
                crypto_prim_src, make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "__multi3"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "calll"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "copysign"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "store volatile i8 0"));
            destroy_compiled_ir(&ci);
        }

        /* AArch64 Linux GNU */
        {
            CompiledIr ci = compile_single_app(
                crypto_prim_src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "umulh"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "smulh"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "rbit"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "fabs"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "\tbl\t"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "__multi3"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "copysign"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "store volatile i8 0"));
            destroy_compiled_ir(&ci);
        }
    }
}

/* ========================================================================= */
/* 9. IR-PERF-01: Large aggregates (>16B) use indirect/sret + memcpy/memset  */
/* ========================================================================= */
static void test_ir_perf_01_large_agg_no_fca_blowup(void) {
    const char *src =
        "struct Big64K {\n"
        "    words: Array$[u64, 8192u],\n"
        "    len: usize,\n"
        "}\n"
        "func make_big(v: u64): ResultWith$[Big64K, u32] {\n"
        "    let b: &Big64K = var Big64K{ words = @zeroed(Array$[u64, 8192u]), len = 1u };\n"
        "    set b.words[0u] = v;\n"
        "    return ResultWith$[Big64K, u32]::Value{ *b };\n"
        "}\n"
        "func read_big(r: ResultWith$[Big64K, u32]): u64 {\n"
        "    match (r)\n"
        "    ::Value as b { return b.words[0u] + @itoi(u64, b.len); }\n"
        "    ::Error { return 0_u64; }\n"
        "}\n"
        "func unaligned_big(dst: &writeonly u8, src: &readonly u8) {\n"
        "    let b: Big64K = Memory::unaligned_load$[Big64K](src);\n"
        "    Memory::unaligned_store$[Big64K](dst, b);\n"
        "}\n"
        "@export(\"run_big\") func run_big(v: u64) cdecl: u64 {\n"
        "    return read_big(make_big(v));\n"
        "}\n";

    IrEmitOptions ir_opts = default_ir_opts();
    ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
    ir_opts.opt_level = IR_OPT_O2;
    ir_opts.verify_module = true;
    ir_opts.emit_entry_wrapper = false;

    CompiledIr ci = compile_single_app(
        src,
        make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_RELEASE),
        ir_opts
    );
    TEST_ASSERT_TRUE(ci.ir.ok);
    TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
    TEST_ASSERT_FALSE_MESSAGE(sv_contains(ci.ir.output.llvm_ir, ".fca."), "must not produce FCA byte-unpacking");
    TEST_ASSERT_TRUE_MESSAGE(ci.ir.output.llvm_ir.length < 32768u, "64KB aggregate IR must stay compact (<32KB)");
    destroy_compiled_ir(&ci);
}

/* 10. IR-RUNTIME-01: Target-native @__ae_trap IR emission across OS/Arch/Split modes */
static void test_ir_runtime_01_embedded_trap_all_targets(void) {
    /* 1. Windows x86_64 split-project runtime module with ZERO trap calls in entry itself */
    {
        const char *src = "@entry func main() {}\n";
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.artifact = IR_ARTIFACT_EXECUTABLE;
        ir_opts.emit_project_id = 2u; /* runtime module */
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.debug_info = IR_DEBUG_INFO_NONE;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;
        ir_opts.emit_trap_runtime = true;
        ir_opts.prune_unreachable = true;

        SemanticOptions sem_opts = make_sem_opts(
            SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_DEBUG
        );
        sem_opts.debug_info = SEMANTIC_DEBUG_INFO_NONE;
        CompiledIr ci = compile_single_app(src, sem_opts, ir_opts);
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "define void @__ae_trap("));
        TEST_ASSERT_FALSE(sv_contains(ci.ir.output.llvm_ir, "dllexport void @__ae_trap"));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "@GetStdHandle("));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "@WriteFile("));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "@GetCurrentProcess("));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "@TerminateProcess("));
        TEST_ASSERT_FALSE(sv_contains(ci.ir.output.llvm_ir, "__ae_rt_print_backtrace"));
        TEST_ASSERT_FALSE(sv_contains(ci.ir.output.llvm_ir, "@LoadLibraryA("));
        destroy_compiled_ir(&ci);
    }

    /* 2. Windows x86 whole-program static lib with user @import("WriteFile"): internal linkage, stdcall, zero collision */
    {
        const char *src =
            "@import(\"WriteFile\") func WriteFile(h: &Opaque, buf: &readonly u8, n: u32, w: &u32, ov: &Opaque) system: i32;\n"
            "@export(\"trigger\") func trigger(x: i32) cdecl: i32 {\n"
            "    if (x == 0) { trap(\"boom\"); }\n"
            "    let w: &u32 = var 0u32;\n"
            "    return WriteFile(@null(&Opaque), @null(&readonly u8), 0u32, w, @null(&Opaque));\n"
            "}\n";
        /* 2a. O0: verify exact internal linkage, stdcall, and zero @WriteFile collision */
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.artifact = IR_ARTIFACT_STATIC_LIB;
        ir_opts.emit_project_id = SEMANTIC_INVALID_ID;
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.debug_info = IR_DEBUG_INFO_NONE;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;
        ir_opts.emit_trap_runtime = true;
        ir_opts.prune_unreachable = true;

        SemanticOptions sem_opts0 = make_sem_opts(
            SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_DEBUG
        );
        sem_opts0.debug_info = SEMANTIC_DEBUG_INFO_NONE;
        CompiledIr ci0 = compile_single_app(src, sem_opts0, ir_opts);
        TEST_ASSERT_TRUE(ci0.ir.ok);
        TEST_ASSERT_TRUE(ci0.ir.output.object.count > 0u);
        TEST_ASSERT_TRUE(sv_contains(ci0.ir.output.llvm_ir, "define internal void @__ae_trap("));
        TEST_ASSERT_TRUE(sv_contains(ci0.ir.output.llvm_ir, "x86_stdcallcc"));
        TEST_ASSERT_FALSE(sv_contains(ci0.ir.output.llvm_ir, "@WriteFile.1"));
        TEST_ASSERT_FALSE(sv_contains(ci0.ir.output.llvm_ir, "__ae_rt_print_backtrace"));
        destroy_compiled_ir(&ci0);

        /* 2b. O2: verify optimization & codegen succeed and @__ae_trap never leaks externally */
        ir_opts.opt_level = IR_OPT_O2;
        CompiledIr ci2 = compile_single_app(
            src,
            make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_RELEASE),
            ir_opts
        );
        TEST_ASSERT_TRUE(ci2.ir.ok);
        TEST_ASSERT_TRUE(ci2.ir.output.object.count > 0u);
        TEST_ASSERT_FALSE(sv_contains(ci2.ir.output.llvm_ir, "define void @__ae_trap("));
        TEST_ASSERT_TRUE(sv_contains(ci2.ir.output.llvm_ir, "x86_stdcallcc"));
        TEST_ASSERT_FALSE(sv_contains(ci2.ir.output.llvm_ir, "@WriteFile.1"));
        destroy_compiled_ir(&ci2);
    }

    /* 3. Linux x86_64 GNU split-project DYLIB runtime: hidden __ae_trap using write + _exit + __errno_location */
    {
        const char *src = "@export(\"noop\") func noop() cdecl {}\n";
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.artifact = IR_ARTIFACT_DYNAMIC_LIB;
        ir_opts.emit_project_id = 2u; /* runtime module */
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.debug_info = IR_DEBUG_INFO_NONE;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;
        ir_opts.emit_trap_runtime = true;
        ir_opts.prune_unreachable = true;

        CompiledIr ci = compile_single_app(
            src,
            make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE),
            ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "define hidden void @__ae_trap("));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "@write("));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "@_exit("));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "@__errno_location("));
        TEST_ASSERT_FALSE(sv_contains(ci.ir.output.llvm_ir, "__ae_rt_print_backtrace"));
        TEST_ASSERT_FALSE(sv_contains(ci.ir.output.llvm_ir, "@dl_iterate_phdr("));
        destroy_compiled_ir(&ci);
    }

    /* 3b. Linux x86_64 GNU release + explicit line-tables debug info: @debug_info() is true,
     *     keeping __ae_rt_print_backtrace + Intrinsics::frame_address() -> llvm.frameaddress */
    {
        const char *src =
            "@export(\"fp\") func fp() cdecl: &readonly u8 { return Intrinsics::frame_address(); }\n";
        SemanticOptions sem_opts = make_sem_opts(
            SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE
        );
        sem_opts.debug_info = SEMANTIC_DEBUG_INFO_ENABLED;

        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.artifact = IR_ARTIFACT_DYNAMIC_LIB;
        ir_opts.emit_project_id = 2u; /* runtime module */
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.debug_info = IR_DEBUG_INFO_LINE_TABLES;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;
        ir_opts.emit_trap_runtime = true;
        ir_opts.prune_unreachable = true;

        CompiledIr ci_rt = compile_single_app(src, sem_opts, ir_opts);
        TEST_ASSERT_TRUE(ci_rt.ir.ok);
        TEST_ASSERT_TRUE(ci_rt.ir.output.object.count > 0u);
        TEST_ASSERT_TRUE(sv_contains(ci_rt.ir.output.llvm_ir, "__ae_rt_print_backtrace"));
        TEST_ASSERT_TRUE(sv_contains(ci_rt.ir.output.llvm_ir, "@dl_iterate_phdr("));
        TEST_ASSERT_TRUE(sv_contains(ci_rt.ir.output.llvm_ir, "llvm.frameaddress"));
        destroy_compiled_ir(&ci_rt);

        /* Direct user call to core's public Intrinsics::frame_address() */
        ir_opts.emit_project_id = 1u; /* entry project */
        ir_opts.emit_trap_runtime = false;
        CompiledIr ci_app = compile_single_app(src, sem_opts, ir_opts);
        TEST_ASSERT_TRUE(ci_app.ir.ok);
        TEST_ASSERT_TRUE(sv_contains(ci_app.ir.output.llvm_ir, "llvm.frameaddress"));
        destroy_compiled_ir(&ci_app);
    }

#ifdef AE_LLVM_HAS_AARCH64
    /* 4. macOS AArch64 Darwin split-project runtime: hidden __ae_trap using write + _exit + __error */
    {
        const char *src = "@entry func main() {}\n";
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.artifact = IR_ARTIFACT_EXECUTABLE;
        ir_opts.emit_project_id = 2u; /* runtime module */
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.debug_info = IR_DEBUG_INFO_NONE;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;
        ir_opts.emit_trap_runtime = true;
        ir_opts.prune_unreachable = true;

        CompiledIr ci = compile_single_app(
            src,
            make_sem_opts(SEMANTIC_OS_MACOS, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_DARWIN, SEMANTIC_BUILD_MODE_RELEASE),
            ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "define hidden void @__ae_trap("));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "@write("));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "@_exit("));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "@__error("));
        TEST_ASSERT_FALSE(sv_contains(ci.ir.output.llvm_ir, "__ae_rt_print_backtrace"));
        destroy_compiled_ir(&ci);
    }
#endif
}

static void test_ir_test_runner_01_all_targets(void) {
    const char *src =
        "@import(\"__ae_test_fail\") func tf(p: &readonly u8, n: usize) cdecl;\n"
        "@import(\"__ae_test_abort\") func ta(p: &readonly u8, n: usize) cdecl: never;\n"
        "@import(\"__ae_test_log\") func tl(p: &readonly u8, n: usize) cdecl;\n"
        "@test func t_ok() { let s: String = \"hi\"; tl(s.data, s.len); }\n"
        "@test @expect_trap(\"boom\") func t_trap() { trap(\"boom\"); }\n"
        "@test func t_fail() { let s: String = \"oops\"; tf(s.data, s.len); }\n"
        "@test func t_abort() { let s: String = \"halt\"; ta(s.data, s.len); }\n";

    SemanticTarget targets[4] = {
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU},
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU},
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU},
        {SEMANTIC_OS_MACOS, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_DARWIN},
    };
    size_t count =
#ifdef AE_LLVM_HAS_AARCH64
        4u;
#else
        3u;
#endif

    for (size_t i = 0; i < count; ++i) {
        SemanticOptions sopts = make_sem_opts(targets[i].os, targets[i].arch, targets[i].abi, SEMANTIC_BUILD_MODE_RELEASE);
        sopts.kind = SEMANTIC_BUILD_KIND_TEST;

        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.artifact = IR_ARTIFACT_EXECUTABLE;
        ir_opts.emit_project_id = 2u; /* split runtime module: hooks stay externally visible at O2 */
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.debug_info = IR_DEBUG_INFO_NONE;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;
        ir_opts.emit_trap_runtime = true;
        ir_opts.emit_test_runner = false;
        ir_opts.prune_unreachable = true;

        CompiledIr ci_rt = compile_single_app(src, sopts, ir_opts);
        TEST_ASSERT_TRUE(ci_rt.ir.ok);
        TEST_ASSERT_TRUE(ci_rt.ir.output.object.count > 0u);
        TEST_ASSERT_TRUE(sv_contains(ci_rt.ir.output.llvm_ir, "@__ae_test_fail("));
        TEST_ASSERT_TRUE(sv_contains(ci_rt.ir.output.llvm_ir, "@__ae_test_abort("));
        TEST_ASSERT_TRUE(sv_contains(ci_rt.ir.output.llvm_ir, "@__ae_test_log("));
        destroy_compiled_ir(&ci_rt);

        /* Whole-program O2 test runner: compiles @main + dispatcher + hooks end-to-end */
        ir_opts.emit_project_id = SEMANTIC_INVALID_ID;
        ir_opts.emit_test_runner = true;
        CompiledIr ci = compile_single_app(src, sopts, ir_opts);
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "@main("));
        destroy_compiled_ir(&ci);
    }

    /* Zero-test project also emits hooks + trivial main returning 0 */
    {
        SemanticOptions sopts = make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MUSL, SEMANTIC_BUILD_MODE_DEBUG);
        sopts.kind = SEMANTIC_BUILD_KIND_TEST;
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.artifact = IR_ARTIFACT_EXECUTABLE;
        ir_opts.emit_project_id = SEMANTIC_INVALID_ID;
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;
        ir_opts.emit_trap_runtime = true;
        ir_opts.emit_test_runner = true;
        ir_opts.prune_unreachable = true;

        CompiledIr ci = compile_single_app("func helper(): i32 { return 1_i32; }\n", sopts, ir_opts);
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "define i32 @main("));
        destroy_compiled_ir(&ci);
    }
}

static void test_ir_prune_unreachable_01(void) {
    /* 1. Normal @entry + @export build: prunes dead functions/globals/rodata, preserves
     *    transitive calls, function pointers stored in @const vtables, and @export roots */
    {
        const char *src =
            "struct VTable { cb: &func(i32): i32 }\n"
            "func dead_unused(): i32 { let s: String = \"DEAD_RODATA_MARKER\"; return @itoi(i32, s.len); }\n"
            "@const let DEAD_GLOB: &readonly i32 = var 999_i32;\n"
            "func alive_direct(x: i32): i32 { return x + 1_i32; }\n"
            "func alive_via_vtable(x: i32): i32 { return x + 2_i32; }\n"
            "@const let ALIVE_VTABLE: &readonly VTable = var VTable { cb = alive_via_vtable };\n"
            "func alive_via_export(): i32 { return 7_i32; }\n"
            "@export(\"exp_root_fn\") func exp_root_fn() cdecl: i32 { return alive_via_export(); }\n"
            "@entry func main() {\n"
            "    let f: &func(i32): i32 = *ALIVE_VTABLE.cb;\n"
            "    let _a: i32 = alive_direct(f(10_i32));\n"
            "}\n";

        SemanticOptions sopts = make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG);
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.emit_project_id = SEMANTIC_INVALID_ID;
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = true;
        ir_opts.prune_unreachable = true;

        CompiledIr ci = compile_single_app(src, sopts, ir_opts);
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "alive_direct"));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "alive_via_vtable"));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "ALIVE_VTABLE"));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "@exp_root_fn("));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "alive_via_export"));
        TEST_ASSERT_FALSE(sv_contains(ci.ir.output.llvm_ir, "dead_unused"));
        TEST_ASSERT_FALSE(sv_contains(ci.ir.output.llvm_ir, "DEAD_GLOB"));
        TEST_ASSERT_FALSE(sv_contains(ci.ir.output.llvm_ir, "DEAD_RODATA_MARKER"));
        destroy_compiled_ir(&ci);
    }

    /* 2. Test build: prunes uncalled @entry while preserving @test targets and @export;
     *    unused split core module (emit_project_id = 0) produces an empty valid object */
    {
        const char *src =
            "func only_used_by_entry(): i32 { return 1_i32; }\n"
            "@entry func main() { let _x: i32 = only_used_by_entry(); }\n"
            "func used_by_test(): i32 { return 2_i32; }\n"
            "@test func t_case() { let _y: i32 = used_by_test(); }\n";

        SemanticOptions sopts = make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG);
        sopts.kind = SEMANTIC_BUILD_KIND_TEST;
        sopts.debug_info = SEMANTIC_DEBUG_INFO_NONE;

        IrEmitOptions entry_opts = default_ir_opts();
        entry_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        entry_opts.emit_project_id = 1u;
        entry_opts.opt_level = IR_OPT_O0;
        entry_opts.debug_info = IR_DEBUG_INFO_NONE;
        entry_opts.verify_module = true;
        entry_opts.emit_entry_wrapper = false;
        entry_opts.emit_trap_runtime = true;
        entry_opts.emit_test_runner = true;
        entry_opts.prune_unreachable = true;

        CompiledIr ci = compile_single_app(src, sopts, entry_opts);
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "t_case"));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "used_by_test"));
        TEST_ASSERT_FALSE(sv_contains(ci.ir.output.llvm_ir, "only_used_by_entry"));

        /* Unused split core module (pid=0) has zero reachable local defs -> skip_all_decls fast path */
        IrEmitOptions core_opts = default_ir_opts();
        core_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        core_opts.emit_project_id = 0u;
        core_opts.opt_level = IR_OPT_O2;
        core_opts.debug_info = IR_DEBUG_INFO_NONE;
        core_opts.verify_module = true;
        core_opts.prune_unreachable = true;

        Arena *core_arena = ae_arena_create();
        IrEmitResult core_res = ae_ir_emit(ci.sem.program, &core_opts, core_arena);
        TEST_ASSERT_TRUE(core_res.ok);
        TEST_ASSERT_TRUE(core_res.output.object.count > 0u);
        TEST_ASSERT_FALSE(sv_contains(core_res.output.llvm_ir, "define "));
        ae_arena_destroy(core_arena);
        destroy_compiled_ir(&ci);
    }

    /* 3. Whole-program single-module symbol merging across projects:
     *    - duplicate @import of same C function/global across dep & entry merges without '.1' renaming
     *    - same-build dep @export + entry @import merges onto the defining symbol in single module */
    {
        TestUnitSpec dep_units[1] = {{
            "lib.ae",
            "@import(\"ext_shared_fn\") func ext_a(x: i32) cdecl: i32;\n"
            "@import(\"ext_shared_gv\") let EXT_GA: &readonly i32;\n"
            "@export(\"local_shared_fn\") func local_def(x: i32) cdecl: i32 { return x + 40_i32; }\n"
            "@export(\"local_shared_gv\") @const let LOCAL_GDEF: &readonly i32 = var 2_i32;\n"
            "@public func call_a(): i32 { return ext_a(*EXT_GA); }\n",
            false
        }};
        TestUnitSpec app_units[1] = {{
            "main.ae",
            "@import(\"ext_shared_fn\") func ext_b(x: i32) cdecl: i32;\n"
            "@import(\"ext_shared_gv\") let EXT_GB: &readonly i32;\n"
            "@import(\"local_shared_fn\") func local_imp(x: i32) cdecl: i32;\n"
            "@import(\"local_shared_gv\") let LOCAL_GIMP: &readonly i32;\n"
            "@entry func main() {\n"
            "    let _v: i32 = mydep::call_a() + ext_b(*EXT_GB) + local_imp(*LOCAL_GIMP);\n"
            "}\n",
            false
        }};
        SemanticProjectDepInput app_deps[1] = {{AE_STRING_VIEW_LIT("mydep"), 1u}};
        TestProjectSpec projs[3] = {
            {"core", true, false, NULL, 0u, NULL, 0u, NULL, 0u, NULL, 0u, false},
            {"dep", false, false, NULL, 0u, NULL, 0u, NULL, 0u, dep_units, 1u, false},
            {"app", false, true, app_deps, 1u, NULL, 0u, NULL, 0u, app_units, 1u, false},
        };
        SemanticOptions sopts = make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE);
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.emit_project_id = SEMANTIC_INVALID_ID;
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = true;
        ir_opts.prune_unreachable = true;

        CompiledIr ci = compile_projects(projs, 3u, sopts, ir_opts);
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "@ext_shared_fn("));
        TEST_ASSERT_FALSE(sv_contains(ci.ir.output.llvm_ir, "@ext_shared_fn."));
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "@ext_shared_gv"));
        TEST_ASSERT_FALSE(sv_contains(ci.ir.output.llvm_ir, "@ext_shared_gv."));
        char line[512];
        TEST_ASSERT_TRUE(sv_extract_line(ci.ir.output.llvm_ir, "@local_shared_fn(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "define "), line);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "hidden"), line);
        TEST_ASSERT_FALSE(sv_contains(ci.ir.output.llvm_ir, "@local_shared_fn."));
        TEST_ASSERT_TRUE(sv_extract_line(ci.ir.output.llvm_ir, "@local_shared_gv =", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "hidden"), line);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "constant"), line);
        TEST_ASSERT_FALSE(sv_contains(ci.ir.output.llvm_ir, "@local_shared_gv."));
        destroy_compiled_ir(&ci);
    }
}

/* ========================================================================= */
/* 12. SIMD 128b/256b/512b lowering, zero-libm & --cpu microarchitecture     */
/* ========================================================================= */
static void test_ir_simd_and_cpu_profiles(void) {
    /* 1. CPU validation matrix */
    {
        char err[256];
        SemanticTarget x64_lin = {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU};
        SemanticTarget arm_lin = {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU};
        TEST_ASSERT_TRUE(ae_ir_validate_cpu(x64_lin, (StringView){NULL, 0}, err, sizeof(err)));
        TEST_ASSERT_TRUE(ae_ir_validate_cpu(x64_lin, AE_STRING_VIEW_LIT("baseline"), err, sizeof(err)));
        TEST_ASSERT_TRUE(ae_ir_validate_cpu(x64_lin, AE_STRING_VIEW_LIT("x86-64-v3"), err, sizeof(err)));
        TEST_ASSERT_TRUE(ae_ir_validate_cpu(arm_lin, AE_STRING_VIEW_LIT("neoverse-n1"), err, sizeof(err)));
        TEST_ASSERT_FALSE(ae_ir_validate_cpu(x64_lin, AE_STRING_VIEW_LIT("nonexistent-cpu-xyz"), err, sizeof(err)));
        TEST_ASSERT_FALSE(ae_ir_validate_cpu(x64_lin, AE_STRING_VIEW_LIT("apple-m1"), err, sizeof(err)));
#if defined(__x86_64__) || defined(_M_X64)
        TEST_ASSERT_TRUE(ae_ir_validate_cpu(x64_lin, AE_STRING_VIEW_LIT("native"), err, sizeof(err)));
        TEST_ASSERT_FALSE(ae_ir_validate_cpu(arm_lin, AE_STRING_VIEW_LIT("native"), err, sizeof(err)));
#endif
    }

    /* 2. Zero-libm & instruction selection across baseline SSE2, x86-64-v3 AVX2+FMA+pshufb, AArch64 NEON+tbl */
    {
        const char *simd_src =
            "@export(\"ae_simd_fma8\") func ae_simd_fma8(pa: &readonly f32, pb: &readonly f32, pc: &readonly f32, out: &writeonly f32) cdecl {\n"
            "    let a = Simd$[f32, 8u]::unaligned_load(pa);\n"
            "    let b = Simd$[f32, 8u]::unaligned_load(pb);\n"
            "    let c = Simd$[f32, 8u]::unaligned_load(pc);\n"
            "    let r = Intrinsics::simd_sqrt$[f32, 8u](Simd$[f32, 8u]::min(Simd$[f32, 8u]::mul_add(a, b, c), c));\n"
            "    Simd$[f32, 8u]::unaligned_store(r, out);\n"
            "}\n"
            "@export(\"ae_simd_swz\") func ae_simd_swz(pt: &readonly u8, pi: &readonly u8, out: &writeonly u8) cdecl {\n"
            "    let t = Simd$[u8, 16u]::unaligned_load(pt);\n"
            "    let i = Simd$[u8, 16u]::unaligned_load(pi);\n"
            "    Simd$[u8, 16u]::unaligned_store(Simd$[u8, 16u]::swizzle(t, i), out);\n"
            "}\n"
            "@export(\"ae_simd_512\") func ae_simd_512(pa: &readonly i32, pb: &readonly i32, out: &writeonly i32) cdecl {\n"
            "    let a = Simd$[i32, 16u]::unaligned_load(pa);\n"
            "    let b = Simd$[i32, 16u]::unaligned_load(pb);\n"
            "    let m = Simd$[i32, 16u]::lanes_less_than(a, b);\n"
            "    let r = SimdMask$[i32, 16u]::select(m, Simd$[i32, 16u]::add(a, b), Simd$[i32, 16u]::sub(a, b));\n"
            "    Simd$[i32, 16u]::unaligned_store(r, out);\n"
            "}\n";

        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_ASSEMBLY | IR_EMIT_OBJECT;
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.prune_unreachable = true;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        /* x86_64 baseline (SSE2): zero libm calls, zero AVX/FMA instructions */
        {
            CompiledIr ci = compile_single_app(
                simd_src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "sqrtps"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "callq"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "vfmadd"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "%ymm"));
            destroy_compiled_ir(&ci);
        }

        /* x86_64 --cpu x86-64-v3: real 256-bit AVX2 ymm, hardware FMA3 vfmadd, hardware vpshufb, zero libm */
        {
            IrEmitOptions v3_opts = ir_opts;
            v3_opts.cpu = AE_STRING_VIEW_LIT("x86-64-v3");
            CompiledIr ci = compile_single_app(
                simd_src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE), v3_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "%ymm"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "vfmadd"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "vsqrtps"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "vpshufb"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "callq"));
            destroy_compiled_ir(&ci);
        }

        /* AArch64 baseline: real NEON fmla, fsqrt, tbl, zero libm */
        {
            CompiledIr ci = compile_single_app(
                simd_src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "fmla"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "fsqrt"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "tbl"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "\tbl\t"));
            destroy_compiled_ir(&ci);
        }

        /* x86-32 (i686 +sse2) object emission with 128b/256b/512b vectors (no libm / PLT calls) */
        {
            CompiledIr ci = compile_single_app(
                simd_src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "sqrtps"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "@PLT"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "sqrtf"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "fmaf"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "fminf"));
            destroy_compiled_ir(&ci);
        }
    }

    /* 3. Direct LLVM math intrinsic lowering: hardware instructions on capable CPUs, C99 libm fallback on baseline */
    {
        const char *hw_fp_src =
            "@export(\"ae_fp_fma64\") func ae_fp_fma64(a: f64, b: f64, c: f64) cdecl: f64 { return Intrinsics::fma_f64(a, b, c); }\n"
            "@export(\"ae_fp_rnd64\") func ae_fp_rnd64(x: f64) cdecl: f64 {\n"
            "    return Intrinsics::floor_f64(x) + Intrinsics::ceil_f64(x) + Intrinsics::trunc_f64(x) + Intrinsics::round_even_f64(x);\n"
            "}\n"
            "@export(\"ae_simd_hw\") func ae_simd_hw(pa: &readonly f32, pb: &readonly f32, pc: &readonly f32, out: &writeonly f32) cdecl {\n"
            "    let a = Simd$[f32, 8u]::unaligned_load(pa);\n"
            "    let b = Simd$[f32, 8u]::unaligned_load(pb);\n"
            "    let c = Simd$[f32, 8u]::unaligned_load(pc);\n"
            "    let r = Simd$[f32, 8u]::add(Intrinsics::simd_floor$[f32, 8u](Intrinsics::simd_fma$[f32, 8u](a, b, c)), Intrinsics::simd_round_even$[f32, 8u](c));\n"
            "    Simd$[f32, 8u]::unaligned_store(r, out);\n"
            "}\n";

        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_ASSEMBLY | IR_EMIT_OBJECT;
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.prune_unreachable = true;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        /* x86_64 baseline (SSE2): LLVM lowers directly to standard C99 libm (never C23 roundeven, never SSE4.1/FMA3) */
        {
            CompiledIr ci = compile_single_app(
                hw_fp_src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "fma@PLT"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "floor@PLT"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "nearbyint@PLT"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "fmaf@PLT"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "floorf@PLT"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "nearbyintf@PLT"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "roundeven"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "roundsd"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "vfmadd"));
            destroy_compiled_ir(&ci);
        }

        /* x86_64 --cpu x86-64-v2 (SSE4.1, no FMA3): hardware roundsd/roundps (zero rounding libcalls), C99 fma fallback */
        {
            IrEmitOptions v2_opts = ir_opts;
            v2_opts.cpu = AE_STRING_VIEW_LIT("x86-64-v2");
            CompiledIr ci = compile_single_app(
                hw_fp_src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE), v2_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "roundsd"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "roundps"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "floor@PLT"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "nearbyint@PLT"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "roundeven"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "fma@PLT"));
            destroy_compiled_ir(&ci);
        }

        /* x86_64 --cpu x86-64-v3 (AVX2 + FMA3 + SSE4.1): hardware vfmadd + vround*, ZERO callq */
        {
            IrEmitOptions v3_opts = ir_opts;
            v3_opts.cpu = AE_STRING_VIEW_LIT("x86-64-v3");
            CompiledIr ci = compile_single_app(
                hw_fp_src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE), v3_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "vfmadd"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "vroundsd"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "vroundps"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "callq"));
            destroy_compiled_ir(&ci);
        }

        /* AArch64 baseline: hardware fmadd/fmla + frintm/frintp/frintz/frinti, ZERO bl */
        {
            CompiledIr ci = compile_single_app(
                hw_fp_src, make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "fmadd"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "fmla"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "frintm"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "frintp"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "frintz"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "frinti"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "\tbl\t"));
            destroy_compiled_ir(&ci);
        }
    }
}

/* ========================================================================= */
/* 13. IR-ABI-03: Cross-target C ABI regressions (COMP-15 / COMP-16 / COMP-17) */
/* ========================================================================= */
static void test_ir_abi_03_cross_target_regressions(void) {
    char line[1024];

    /* 1. COMP-15: Linux AAPCS64 @align(16u) 16B records use unadjusted align ([2 x i64]),
     * while Darwin & Windows ARM64 use effective align (i128), and nested align-16 fields use i128. */
    {
        const char *arm64_src =
            "@align(16u) struct Align16Pair { a: u64, b: u64 }\n"
            "@align(16u) union Align16Union { a: u64, b: u64 }\n"
            "struct WrapAlign16 { inner: Align16Pair }\n"
            "@align(16u) struct HfaAlign16 { a: f32, b: f32, c: f32, d: f32 }\n"
            "struct WrapHfaAlign16 { inner: HfaAlign16 }\n"
            "@export(\"reg_a16\") func reg_a16(a0: u64, v: Align16Pair) cdecl: u64 { return a0 + v.a + v.b; }\n"
            "@export(\"spill_a16\") func spill_a16(\n"
            "    a0: u64, a1: u64, a2: u64, a3: u64,\n"
            "    a4: u64, a5: u64, a6: u64, a7: u64,\n"
            "    a8: u64, v: Align16Pair\n"
            ") cdecl: u64 { return a0 + a8 + v.a + v.b; }\n"
            "@export(\"reg_u16\") func reg_u16(a0: u64, v: Align16Union) cdecl: u64 { return a0 + v.a; }\n"
            "@export(\"reg_wrap16\") func reg_wrap16(a0: u64, v: WrapAlign16) cdecl: u64 { return a0 + v.inner.a + v.inner.b; }\n"
            "@export(\"reg_hfa16\") func reg_hfa16(a0: u64, v: HfaAlign16) cdecl: f32 { return v.a + v.d; }\n"
            "@export(\"reg_wrap_hfa16\") func reg_wrap_hfa16(a0: u64, v: WrapHfaAlign16) cdecl: f32 { return v.inner.a + v.inner.d; }\n";

        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_ASSEMBLY;
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        /* Linux AArch64 GNU & musl: unadjusted align -> [2 x i64] for Align16Pair/Union, i128 for WrapAlign16 */
        const SemanticAbi kLinAbis[2] = {SEMANTIC_ABI_GNU, SEMANTIC_ABI_MUSL};
        for (size_t i = 0; i < 2; ++i) {
            CompiledIr ci = compile_single_app(
                arm64_src,
                make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, kLinAbis[i], SEMANTIC_BUILD_MODE_RELEASE),
                ir_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            StringView ir = ci.ir.output.llvm_ir;

            TEST_ASSERT_TRUE(sv_extract_line(ir, "@reg_a16(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "[2 x i64]"), line);
            TEST_ASSERT_NULL_MESSAGE(strstr(line, "i128"), line);

            TEST_ASSERT_TRUE(sv_extract_line(ir, "@spill_a16(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "[2 x i64]"), line);
            TEST_ASSERT_NULL_MESSAGE(strstr(line, "i128"), line);

            TEST_ASSERT_TRUE(sv_extract_line(ir, "@reg_u16(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "[2 x i64]"), line);

            TEST_ASSERT_TRUE(sv_extract_line(ir, "@reg_wrap16(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i128"), line);

            TEST_ASSERT_TRUE(sv_extract_line(ir, "@reg_hfa16(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "[4 x float] alignstack(8)"), line);

            TEST_ASSERT_TRUE(sv_extract_line(ir, "@reg_wrap_hfa16(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "[4 x float] alignstack(16)"), line);

            /* Verify generated AAPCS64 assembly reads stack spill from [sp, #8] rather than [sp, #16] */
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.assembly, "[sp, #8]"));
            TEST_ASSERT_FALSE(sv_contains(ci.ir.output.assembly, "[sp, #16]"));
            destroy_compiled_ir(&ci);
        }

        /* macOS Darwin & Windows ARM64 (MSVC / GNU): effective align -> i128 for Align16Pair */
        const struct {
            SemanticOs os;
            SemanticAbi abi;
        } kEffTargets[3] = {
            {SEMANTIC_OS_MACOS, SEMANTIC_ABI_DARWIN},
            {SEMANTIC_OS_WINDOWS, SEMANTIC_ABI_MSVC},
            {SEMANTIC_OS_WINDOWS, SEMANTIC_ABI_GNU},
        };
        IrEmitOptions ir_only = default_ir_opts();
        ir_only.emit_flags = IR_EMIT_LLVM_IR;
        ir_only.opt_level = IR_OPT_O0;
        ir_only.verify_module = true;
        ir_only.emit_entry_wrapper = false;

        for (size_t i = 0; i < 3; ++i) {
            CompiledIr ci = compile_single_app(
                arm64_src,
                make_sem_opts(kEffTargets[i].os, SEMANTIC_ARCH_AARCH64, kEffTargets[i].abi, SEMANTIC_BUILD_MODE_DEBUG),
                ir_only
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            TEST_ASSERT_TRUE(sv_extract_line(ci.ir.output.llvm_ir, "@reg_a16(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i128"), line);
            destroy_compiled_ir(&ci);
        }
    }

    /* 2. COMP-16: windows-x86-gnu returns unpadded single-element float/double aggregates in ST(0),
     * whereas multi-field, padded, and windows-x86-msvc return in integer registers (i32 / i64). */
    {
        const char *x86_float_src =
            "struct SFloat { x: f32 }\n"
            "struct SDouble { x: f64 }\n"
            "struct NestedSF { s: SFloat }\n"
            "struct ArrF1 { a: Array$[f32, 1u] }\n"
            "union UFloat { x: f32 }\n"
            "union UFloat2 { a: f32, b: f32 }\n"
            "union UFloatInt { a: f32, b: u32 }\n"
            "@align(8u) struct SFloatPad { x: f32 }\n"
            "@align(8u) struct SDoubleA8 { x: f64 }\n"
            "struct PairF32 { x: f32, y: f32 }\n"
            "@export(\"r_sf\") func r_sf(v: SFloat) cdecl: SFloat { return v; }\n"
            "@export(\"r_sd\") func r_sd(v: SDouble) cdecl: SDouble { return v; }\n"
            "@export(\"r_nsf\") func r_nsf(v: NestedSF) cdecl: NestedSF { return v; }\n"
            "@export(\"r_af1\") func r_af1(v: ArrF1) cdecl: ArrF1 { return v; }\n"
            "@export(\"r_uf\") func r_uf(v: UFloat) cdecl: UFloat { return v; }\n"
            "@export(\"r_uf2\") func r_uf2(v: UFloat2) cdecl: UFloat2 { return v; }\n"
            "@export(\"r_ufi\") func r_ufi(v: UFloatInt) cdecl: UFloatInt { return v; }\n"
            "@export(\"r_sfpad\") func r_sfpad(v: SFloatPad) cdecl: SFloatPad { return v; }\n"
            "@export(\"r_sda8\") func r_sda8(v: SDoubleA8) cdecl: SDoubleA8 { return v; }\n"
            "@export(\"r_pair\") func r_pair(v: PairF32) cdecl: PairF32 { return v; }\n"
            "@export(\"r_std_sf\") func r_std_sf(v: SFloat) system: SFloat { return v; }\n"
            "@export(\"r_std_sd\") func r_std_sd(v: SDouble) system: SDouble { return v; }\n";

        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR;
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        /* windows-x86-gnu */
        {
            CompiledIr ci = compile_single_app(
                x86_float_src,
                make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG),
                ir_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            StringView ir = ci.ir.output.llvm_ir;

            TEST_ASSERT_TRUE(sv_extract_line(ir, "@r_sf(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "float @r_sf("), line);
            TEST_ASSERT_TRUE(sv_extract_line(ir, "@r_sd(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "double @r_sd("), line);
            TEST_ASSERT_TRUE(sv_extract_line(ir, "@r_nsf(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "float @r_nsf("), line);
            TEST_ASSERT_TRUE(sv_extract_line(ir, "@r_af1(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "float @r_af1("), line);
            TEST_ASSERT_TRUE(sv_extract_line(ir, "@r_uf(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "float @r_uf("), line);
            TEST_ASSERT_TRUE(sv_extract_line(ir, "@r_sda8(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "double @r_sda8("), line);
            TEST_ASSERT_TRUE(sv_extract_line(ir, "@r_std_sf(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "x86_stdcallcc float @r_std_sf("), line);
            TEST_ASSERT_TRUE(sv_extract_line(ir, "@r_std_sd(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "x86_stdcallcc double @r_std_sd("), line);

            /* Multi-field / padded cases must stay integer */
            TEST_ASSERT_TRUE(sv_extract_line(ir, "@r_uf2(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i32 @r_uf2("), line);
            TEST_ASSERT_TRUE(sv_extract_line(ir, "@r_ufi(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i32 @r_ufi("), line);
            TEST_ASSERT_TRUE(sv_extract_line(ir, "@r_sfpad(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i64 @r_sfpad("), line);
            TEST_ASSERT_TRUE(sv_extract_line(ir, "@r_pair(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i64 @r_pair("), line);
            destroy_compiled_ir(&ci);
        }

        /* windows-x86-msvc: single float/double structs still return in i32 / i64 */
        {
            CompiledIr ci = compile_single_app(
                x86_float_src,
                make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_DEBUG),
                ir_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            StringView ir = ci.ir.output.llvm_ir;

            TEST_ASSERT_TRUE(sv_extract_line(ir, "@r_sf(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i32 @r_sf("), line);
            TEST_ASSERT_TRUE(sv_extract_line(ir, "@r_sd(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i64 @r_sd("), line);
            destroy_compiled_ir(&ci);
        }
    }

    /* 3. COMP-17: windows-x86-msvc system (__stdcall) over-aligned struct params emit explicit
     * \01_<name>@<source_bytes> while preserving 4-byte indirect pointer stack cleanup (retl). */
    {
        const char *msvc_stdcall_src =
            "@align(8u) struct A8 { a: u32 }\n"
            "@align(16u) struct A16 { a: u64, b: u64 }\n"
            "struct S3 { a: u8, b: u8, c: u8 }\n"
            "@import(\"imp_stdcall_a8\") func imp_stdcall_a8(v: A8) system: A8;\n"
            "@export(\"msvc_stdcall_a8\") func msvc_stdcall_a8(v: A8) system: A8 {\n"
            "    return imp_stdcall_a8(A8{ a = v.a + 1u32 });\n"
            "}\n"
            "@export(\"msvc_stdcall_a16\") func msvc_stdcall_a16(v: A16) system: A16 {\n"
            "    return A16{ a = v.a + 1u64, b = v.b + 2u64 };\n"
            "}\n"
            "@export(\"msvc_stdcall_mix\") func msvc_stdcall_mix(v: A8, b: u8, s: S3) system: u32 {\n"
            "    return v.a + @itoi(u32, b) + @itoi(u32, s.c);\n"
            "}\n"
            "@export(\"msvc_stdcall_plain\") func msvc_stdcall_plain(x: i32) system: i32 {\n"
            "    return x + 1;\n"
            "}\n";

        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_ASSEMBLY | IR_EMIT_OBJECT;
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        /* windows-x86-msvc */
        {
            CompiledIr ci = compile_single_app(
                msvc_stdcall_src,
                make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_RELEASE),
                ir_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
            StringView ir = ci.ir.output.llvm_ir;
            StringView as = ci.ir.output.assembly;

            /* IR checks */
            TEST_ASSERT_TRUE(sv_extract_line(ir, "@\"\\01_imp_stdcall_a8@8\"(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "x86_stdcallcc"), line);
            TEST_ASSERT_NULL_MESSAGE(strstr(line, "byval("), line);

            TEST_ASSERT_TRUE(sv_extract_line(ir, "@\"\\01_msvc_stdcall_a8@8\"(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "x86_stdcallcc"), line);
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "i64 @\"\\01_msvc_stdcall_a8@8\"(ptr"), line);
            TEST_ASSERT_NULL_MESSAGE(strstr(line, "byval("), line);

            TEST_ASSERT_TRUE(sv_extract_line(ir, "@\"\\01_msvc_stdcall_a16@16\"(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "x86_stdcallcc"), line);
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "sret("), line);
            TEST_ASSERT_NULL_MESSAGE(strstr(line, "byval("), line);

            TEST_ASSERT_TRUE(sv_extract_line(ir, "@\"\\01_msvc_stdcall_mix@16\"(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "x86_stdcallcc"), line);
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "byval("), line);

            /* Plain stdcall without indirect params keeps undecorated IR name */
            TEST_ASSERT_TRUE(sv_extract_line(ir, "@msvc_stdcall_plain(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "x86_stdcallcc"), line);

            /* Assembly checks: COFF symbols match MSVC cl.exe, and callee retl pops actual stack args */
            TEST_ASSERT_TRUE(sv_contains(as, "_msvc_stdcall_a8@8:"));
            TEST_ASSERT_TRUE(sv_contains(as, "_imp_stdcall_a8@8"));
            TEST_ASSERT_TRUE(sv_contains(as, "_msvc_stdcall_a16@16:"));
            TEST_ASSERT_TRUE(sv_contains(as, "_msvc_stdcall_mix@16:"));
            TEST_ASSERT_TRUE(sv_contains(as, "_msvc_stdcall_plain@4:"));
            TEST_ASSERT_FALSE(sv_contains(as, "_msvc_stdcall_a8@4"));
            TEST_ASSERT_FALSE(sv_contains(as, "_msvc_stdcall_a16@4"));
            TEST_ASSERT_FALSE(sv_contains(as, "_msvc_stdcall_a16@8"));
            TEST_ASSERT_TRUE(sv_contains(as, "retl\t$4"));
            TEST_ASSERT_TRUE(sv_contains(as, "retl\t$8"));
            TEST_ASSERT_TRUE(sv_contains(as, "retl\t$12"));
            destroy_compiled_ir(&ci);
        }

        /* windows-x86-gnu: over-aligned params stay byval (not indirect, no \01_ mangle override) */
        {
            CompiledIr ci = compile_single_app(
                msvc_stdcall_src,
                make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE),
                ir_opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            StringView ir = ci.ir.output.llvm_ir;
            TEST_ASSERT_TRUE(sv_extract_line(ir, "@msvc_stdcall_a8(", line, sizeof(line)));
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "x86_stdcallcc"), line);
            TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "byval("), line);
            TEST_ASSERT_FALSE(sv_contains(ir, "\\01_msvc_stdcall_a8"));
            destroy_compiled_ir(&ci);
        }
    }
}

/* ========================================================================= */
/* 15. COMP-01 + COMP-19: Natural variant/union layout, SSA variant, NRVO    */
/* ========================================================================= */
static void test_ir_variant_layout_and_nrvo(void) {
    /* 1. Natural non-packed variant/union layouts, outer struct non-packed preservation,
     *    pure SSA Option/Atomic::cas construction, and zero <=16B byte-shredding. */
    {
        const char *layout_src =
            "union U8 { a: u64, b: f64 }\n"
            "variant OptU64: u8 { None, Some: u64 }\n"
            "variant OptF64: u8 { None, Some: f64 }\n"
            "variant Res16: u8 { Ok: u64, Err: u32 }\n"
            "variant Res24: u8 { Ok: u64, Err: Array$[u64, 2u] }\n"
            "variant ExitSt: u8 { Exited: i32, Signaled: i32 }\n"
            "variant UnitOnly: u8 { A, B }\n"
            "@align(32u) struct OverPay { v: u64 }\n"
            "variant OverOpt: u8 { None, Some: OverPay }\n"
            "@align(8u) struct Align8Byte { b: u8 }\n"
            "variant SmallAlign: u8 { A: Align8Byte, B: Array$[u8, 3u] }\n"
            "variant PaddedTail: u32 { None, Some: u8 }\n"
            "struct Outer { flag: u8, opt: OptU64, res: Res24, u: U8, ex: ExitSt }\n"
            "@const let G_VAL: &readonly u64 = var 42u64;\n"
            "variant OptPtr: u8 { None, Some: &readonly u64 }\n"
            "@const let G_OPT_PTR: &readonly OptPtr = var OptPtr::Some{ G_VAL };\n"
            "@const let G_OPT_NONE: &readonly OptPtr = var OptPtr::None;\n"
            "func mk_opt_u64(x: u64): OptU64 {\n"
            "    if (x == 0u64) { return OptU64::None; }\n"
            "    return OptU64::Some{ x + 9u64 };\n"
            "}\n"
            "func mk_opt_f64(x: f64): OptF64 {\n"
            "    return OptF64::Some{ x };\n"
            "}\n"
            "func mk_res16(x: u64): Res16 {\n"
            "    if (x == 0u64) { return Res16::Err{ 7u32 }; }\n"
            "    return Res16::Ok{ x };\n"
            "}\n"
            "func unwrap_opt_u64(o: OptU64): u64 {\n"
            "    match (o) ::Some as v { return v; } ::None { return 0u64; }\n"
            "}\n"
            "func use_outer(o: Outer): u64 {\n"
            "    let a = unwrap_opt_u64(o.opt);\n"
            "    let b = o.u.a;\n"
            "    let c = var 0u64;\n"
            "    match (o.ex) ::Exited as code { set c = @itoi(u64, code); } else {}\n"
            "    let d = var 0u64;\n"
            "    match (G_OPT_PTR) ::Some as sp { set d = **sp; } ::None {}\n"
            "    let _n = *G_OPT_NONE;\n"
            "    let _oo = OverOpt::Some{ OverPay{ v = a } };\n"
            "    let _sa = SmallAlign::A{ Align8Byte{ b = 1u8 } };\n"
            "    let _pt = PaddedTail::Some{ 2u8 };\n"
            "    let _uo = UnitOnly::B;\n"
            "    return a + b + *c + *d;\n"
            "}\n"
            "func cas_probe(p: &u64, exp: u64, des: u64): core::StatusWith$[u64] {\n"
            "    return core::Atomic::cas_acq_rel_acquire$[u64](p, exp, des);\n"
            "}\n"
            "@export(\"entry_layout\") func entry_layout(x: u64, p: &u64) cdecl: u64 {\n"
            "    let o = mk_opt_u64(x);\n"
            "    let _f = mk_opt_f64(1.5);\n"
            "    let _r = mk_res16(x);\n"
            "    let _c = cas_probe(p, 0u64, 1u64);\n"
            "    let out = Outer{\n"
            "        flag = 1u8,\n"
            "        opt = o,\n"
            "        res = Res24::Ok{ x },\n"
            "        u = U8{ a = x },\n"
            "        ex = ExitSt::Exited{ 3 },\n"
            "    };\n"
            "    return use_outer(out);\n"
            "}\n";

        /* Unoptimized O0 IR checks on Linux x86_64 */
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR;
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(
            layout_src,
            make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG),
            ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        StringView ir = ci.ir.output.llvm_ir;

        /* Option$[u64], Option$[f64], and Res16 lower to clean non-packed { i8, i64 } / { i8, double } */
        StringView opt_fn = sv_extract_func_ir(ir, "mk_opt_u64(");
        TEST_ASSERT_TRUE(opt_fn.length > 0u);
        TEST_ASSERT_TRUE(sv_contains(opt_fn, "{ i8, i64 }"));
        TEST_ASSERT_FALSE(sv_contains(opt_fn, "<{ i8, [7 x i8], [8 x i8] }>"));
        /* Pure SSA construction: zero %var.lit stack alloca */
        TEST_ASSERT_FALSE(sv_contains(opt_fn, "alloca"));

        StringView optf_fn = sv_extract_func_ir(ir, "mk_opt_f64(");
        TEST_ASSERT_TRUE(sv_contains(optf_fn, "{ i8, double }"));
        TEST_ASSERT_FALSE(sv_contains(optf_fn, "alloca"));

        StringView res16_fn = sv_extract_func_ir(ir, "mk_res16(");
        TEST_ASSERT_TRUE(sv_contains(res16_fn, "{ i8, i64 }"));
        TEST_ASSERT_FALSE(sv_contains(res16_fn, "<{ i8, [7 x i8], [8 x i8] }>"));

        /* Single-payload `as` uses direct extractvalue with zero %var.tmp stack alloca */
        StringView unwrap_fn = sv_extract_func_ir(ir, "unwrap_opt_u64(");
        TEST_ASSERT_TRUE(sv_contains(unwrap_fn, "extractvalue { i8, i64 }"));
        TEST_ASSERT_FALSE(sv_contains(unwrap_fn, "var.tmp"));

        /* Outer struct embedding OptU64, Res24, U8, ExitSt stays NON-PACKED */
        TEST_ASSERT_FALSE(sv_contains(ir, "= type <{ i8, [7 x i8],"));

        /* Atomic::cas returns pure SSA StatusWith$[u64] = { i8, i64 } with zero %cas.res alloca */
        StringView cas_fn = sv_extract_func_ir(ir, "cas_acq_rel_acquire");
        TEST_ASSERT_TRUE(cas_fn.length > 0u);
        TEST_ASSERT_TRUE(sv_contains(cas_fn, "{ i8, i64 }"));
        TEST_ASSERT_FALSE(sv_contains(cas_fn, "cas.res"));
        destroy_compiled_ir(&ci);

        /* Cross-target O2 assembly & verifier check: x86_64, aarch64, linux-x86, windows-x86-msvc */
        const struct {
            SemanticOs os;
            SemanticArch arch;
            SemanticAbi abi;
        } kTargets[4] = {
            {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU},
            {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU},
            {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU},
            {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC},
        };
        IrEmitOptions rel_opts = default_ir_opts();
        rel_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_ASSEMBLY | IR_EMIT_OBJECT;
        rel_opts.opt_level = IR_OPT_O2;
        rel_opts.verify_module = true;
        rel_opts.emit_entry_wrapper = false;

        for (size_t i = 0; i < 4; ++i) {
            CompiledIr rci = compile_single_app(
                layout_src,
                make_sem_opts(kTargets[i].os, kTargets[i].arch, kTargets[i].abi, SEMANTIC_BUILD_MODE_RELEASE),
                rel_opts
            );
            TEST_ASSERT_TRUE(rci.ir.ok);
            TEST_ASSERT_TRUE(rci.ir.output.object.count > 0u);
            destroy_compiled_ir(&rci);
        }
    }

    /* 2. COMP-19: sret NRVO for LOCAL_INIT / nested composites / internal return,
     *    while strictly preserving temp-slot copy on SEMANTIC_STMT_SET (aliasing safety). */
    {
        const char *nrvo_src =
            "struct Big32 { a: u64, b: u64, c: u64, d: u64 }\n"
            "struct Wrap64 { first: Big32, second: Big32 }\n"
            "func make_big(x: u64): Big32 {\n"
            "    return Big32{ a = x, b = x + 1u64, c = x + 2u64, d = x + 3u64 };\n"
            "}\n"
            "func forward_big(x: u64): Big32 {\n"
            "    return make_big(x + 10u64);\n"
            "}\n"
            "func transform_big(p: &readonly Big32): Big32 {\n"
            "    return Big32{ a = *(p.d), b = *(p.c), c = *(p.b), d = *(p.a) };\n"
            "}\n"
            "func nrvo_local(x: u64): u64 {\n"
            "    let v = make_big(x);\n"
            "    return v.a + v.d;\n"
            "}\n"
            "func nrvo_nested(x: u64): u64 {\n"
            "    let w = var Wrap64{ second = make_big(x + 1u64), first = make_big(x) };\n"
            "    return *(w.first.a) + *(w.second.d);\n"
            "}\n"
            "func nrvo_return_defer(p: &u64): Big32 {\n"
            "    defer { set p = 999u64; }\n"
            "    return make_big(*p);\n"
            "}\n"
            "func set_overlap_safe(p: &Big32, w: &Wrap64) {\n"
            "    set p = transform_big(p);\n"
            "    set w = Wrap64{ first = *(w.second), second = *(w.first) };\n"
            "}\n"
            "@export(\"entry_nrvo\") func entry_nrvo(x: u64) cdecl: u64 {\n"
            "    let acc = var x;\n"
            "    let b = var forward_big(x);\n"
            "    let w = var Wrap64{ first = make_big(x), second = nrvo_return_defer(acc) };\n"
            "    set_overlap_safe(b, w);\n"
            "    return nrvo_local(x) + nrvo_nested(x) + *(b.a) + *(w.first.a) + *acc;\n"
            "}\n";

        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR;
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(
            nrvo_src,
            make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG),
            ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        StringView ir = ci.ir.output.llvm_ir;

        /* make_big writes directly into caller's sret (zero %comp.agg, zero llvm.memcpy) */
        StringView mk_fn = sv_extract_func_ir(ir, "make_big(");
        TEST_ASSERT_TRUE(mk_fn.length > 0u);
        TEST_ASSERT_FALSE(sv_contains(mk_fn, "comp.agg"));
        TEST_ASSERT_FALSE(sv_contains(mk_fn, "llvm.memcpy"));

        /* forward_big forwards caller sret directly to make_big (zero %call.sret, zero llvm.memcpy) */
        StringView fwd_fn = sv_extract_func_ir(ir, "forward_big(");
        TEST_ASSERT_TRUE(fwd_fn.length > 0u);
        TEST_ASSERT_FALSE(sv_contains(fwd_fn, "call.sret"));
        TEST_ASSERT_FALSE(sv_contains(fwd_fn, "llvm.memcpy"));

        /* nrvo_local initializes v directly via sret (zero %call.sret, zero llvm.memcpy) */
        StringView loc_fn = sv_extract_func_ir(ir, "nrvo_local(");
        TEST_ASSERT_TRUE(loc_fn.length > 0u);
        TEST_ASSERT_FALSE(sv_contains(loc_fn, "call.sret"));
        TEST_ASSERT_FALSE(sv_contains(loc_fn, "llvm.memcpy"));

        /* nrvo_nested writes both nested calls directly into w sub-fields (zero %call.sret, zero llvm.memcpy)
         * and strictly evaluates second (x + 1) before first (x) in source order. */
        StringView nest_fn = sv_extract_func_ir(ir, "nrvo_nested(");
        TEST_ASSERT_TRUE(nest_fn.length > 0u);
        TEST_ASSERT_FALSE(sv_contains(nest_fn, "call.sret"));
        TEST_ASSERT_FALSE(sv_contains(nest_fn, "comp.agg"));
        TEST_ASSERT_FALSE(sv_contains(nest_fn, "llvm.memcpy"));
        const char *c1 = sv_find(nest_fn, "make_big(");
        TEST_ASSERT_NOT_NULL(c1);
        const char *c2 = strstr(c1 + 9, "make_big(");
        TEST_ASSERT_NOT_NULL(c2);
        const char *add1 = sv_find(nest_fn, "add i64");
        TEST_ASSERT_NOT_NULL(add1);
        TEST_ASSERT_TRUE_MESSAGE(add1 < c1 && c1 < c2, "nested composite must evaluate fields in source order");

        /* nrvo_return_defer evaluates make_big(*p) directly into sret BEFORE defer writes 999 */
        StringView def_fn = sv_extract_func_ir(ir, "nrvo_return_defer(");
        TEST_ASSERT_TRUE(def_fn.length > 0u);
        TEST_ASSERT_FALSE(sv_contains(def_fn, "call.sret"));
        const char *call_pos = sv_find(def_fn, "make_big(");
        const char *defer_store = sv_find(def_fn, "i64 999");
        TEST_ASSERT_NOT_NULL(call_pos);
        TEST_ASSERT_NOT_NULL(defer_store);
        TEST_ASSERT_TRUE_MESSAGE(call_pos < defer_store, "return expr must run before defer");

        /* set_overlap_safe MUST NOT alias lhs directly as sret or comp.agg (keeps temp + memcpy) */
        StringView set_fn = sv_extract_func_ir(ir, "set_overlap_safe(");
        TEST_ASSERT_TRUE(set_fn.length > 0u);
        TEST_ASSERT_TRUE(sv_contains(set_fn, "call.sret"));
        TEST_ASSERT_TRUE(sv_contains(set_fn, "comp.agg"));
        TEST_ASSERT_TRUE(sv_contains(set_fn, "llvm.memcpy"));

        destroy_compiled_ir(&ci);
    }
}

/* ========================================================================= */
/* 16. COMP-18 / COMP-20a / COMP-21 / COMP-22: IR attrs, lifetime, SIMD, CC  */
/* ========================================================================= */
static void test_ir_attrs_lifetime_simd_cast_and_fastcc(void) {
    char line[512];

    /* 1. COMP-20a: nounwind, sret/indirect attrs, bool range(0, 2), noreturn guardrails */
    {
        const char *attr_src =
            "struct Big32 { a: u64, b: u64, c: u64, d: u64 }\n"
            "@import(\"ext_never\") func ext_never() cdecl: never;\n"
            "func internal_never(): never { core::trap(\"boom\"); }\n"
            "func take_scalar(x: u64, b: bool): bool { return b && (x != 0u64); }\n"
            "func take_big(x: Big32): Big32 { return Big32{ a = x.d, b = x.c, c = x.b, d = x.a }; }\n"
            "func call_indirect_never(fp: &func() cdecl: never): never { fp(); }\n"
            "@export(\"attr_entry\") func attr_entry(x: u64, b: bool, fp: &func() cdecl: never) cdecl: u64 {\n"
            "    if (x == 99u64) { ext_never(); }\n"
            "    if (x == 98u64) { internal_never(); }\n"
            "    if (x == 97u64) { call_indirect_never(fp); }\n"
            "    let big = Big32{ a = x, b = 1u64, c = 2u64, d = 3u64 };\n"
            "    let out = take_big(big);\n"
            "    if (take_scalar(out.a, b)) { return out.d; }\n"
            "    return 0u64;\n"
            "}\n";

        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR;
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(
            attr_src,
            make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG),
            ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        StringView ir = ci.ir.output.llvm_ir;

        /* All functions carry nounwind */
        TEST_ASSERT_TRUE(sv_contains(ir, "nounwind"));

        /* sret + internal IR_ABI_ARG_INDIRECT carry full aliasing/nonnull/dereferenceable attrs */
        TEST_ASSERT_TRUE(sv_extract_line(ir, "take_big(", line, sizeof(line)));
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "fastcc"), line);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "noalias"), line);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "nonnull"), line);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "noundef"), line);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "dereferenceable(32)"), line);
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "readonly"), line);

        /* Ordinary scalar param MUST NOT receive noundef (protects @var_uninit reads);
         * bool param & return receive range(i8 0, 2) on LLVM >= 19. */
        TEST_ASSERT_TRUE(sv_extract_line(ir, "take_scalar(", line, sizeof(line)));
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "noundef"), line);
#if defined(AE_LLVM_VERSION_MAJOR) && AE_LLVM_VERSION_MAJOR >= 19
        TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "range(i8 0, 2)"), line);
#endif

        /* Internal : never definition gets noreturn cold, while @import : never and
         * indirect : never call MUST NOT get noreturn (preserve unexpected-return trap). */
        StringView entry_fn = sv_extract_func_ir(ir, "@attr_entry(");
        TEST_ASSERT_TRUE(entry_fn.length > 0u);
        TEST_ASSERT_TRUE(sv_contains(entry_fn, "call void @__ae_trap_at("));
        TEST_ASSERT_TRUE(sv_extract_line(ir, "declare void @ext_never()", line, sizeof(line)));
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "noreturn"), line);
        StringView ind_fn = sv_extract_func_ir(ir, "call_indirect_never(");
        TEST_ASSERT_TRUE(ind_fn.length > 0u);
        TEST_ASSERT_TRUE(sv_contains(ind_fn, "call void @__ae_trap_at("));

        destroy_compiled_ir(&ci);
    }

    /* 2. COMP-21: llvm.lifetime.start/end, defer-before-lifetime.end, and 3x stack slot reuse */
    {
        const char *lt_src =
            "@import(\"ext_sink\") func ext_sink(p: &u8) cdecl;\n"
            "@import(\"ext_cleanup\") func ext_cleanup(p: &u8) cdecl;\n"
            "@export(\"seq_4k_frames\") func seq_4k_frames(seed: u8) cdecl: u64 {\n"
            "    let total = var 0u64;\n"
            "    {\n"
            "        let b1 = var @uninit(Array$[u8, 4096u]);\n"
            "        set b1[0u] = seed;\n"
            "        ext_sink(b1[0u]);\n"
            "        set total = *total + @itoi(u64, *(b1[4095u]));\n"
            "    }\n"
            "    {\n"
            "        let b2 = var @uninit(Array$[u8, 4096u]);\n"
            "        set b2[0u] = seed + 1u8;\n"
            "        ext_sink(b2[0u]);\n"
            "        set total = *total + @itoi(u64, *(b2[4095u]));\n"
            "    }\n"
            "    {\n"
            "        let b3 = var @uninit(Array$[u8, 4096u]);\n"
            "        set b3[0u] = seed + 2u8;\n"
            "        ext_sink(b3[0u]);\n"
            "        set total = *total + @itoi(u64, *(b3[4095u]));\n"
            "    }\n"
            "    return *total;\n"
            "}\n"
            "@export(\"defer_before_lt\") func defer_before_lt(flag: bool) cdecl: u64 {\n"
            "    let buf = var @uninit(Array$[u8, 128u]);\n"
            "    set buf[0u] = 7u8;\n"
            "    defer { ext_cleanup(buf[0u]); }\n"
            "    if (flag) { return @itoi(u64, *(buf[0u])); }\n"
            "    return 1u64;\n"
            "}\n";

        /* O0 IR: verify lifetime intrinsics exist and defer runs strictly BEFORE lifetime.end */
        IrEmitOptions o0 = default_ir_opts();
        o0.emit_flags = IR_EMIT_LLVM_IR;
        o0.opt_level = IR_OPT_O0;
        o0.verify_module = true;
        o0.emit_entry_wrapper = false;

        CompiledIr ci0 = compile_single_app(
            lt_src,
            make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG),
            o0
        );
        TEST_ASSERT_TRUE(ci0.ir.ok);
        StringView ir0 = ci0.ir.output.llvm_ir;
        TEST_ASSERT_TRUE(sv_contains(ir0, "llvm.lifetime.start"));
        TEST_ASSERT_TRUE(sv_contains(ir0, "llvm.lifetime.end"));

        StringView dfn = sv_extract_func_ir(ir0, "@defer_before_lt(");
        const char *cleanup_call = sv_find(dfn, "@ext_cleanup(");
        const char *lt_end = sv_find(dfn, "llvm.lifetime.end");
        TEST_ASSERT_NOT_NULL(cleanup_call);
        TEST_ASSERT_NOT_NULL(lt_end);
        TEST_ASSERT_TRUE_MESSAGE(cleanup_call < lt_end, "defer must execute strictly before llvm.lifetime.end");
        destroy_compiled_ir(&ci0);

        /* O2 with BOTH IR_EMIT_OBJECT | IR_EMIT_ASSEMBLY: StackColoring merges 3x4096B -> 4096B */
        IrEmitOptions o2 = default_ir_opts();
        o2.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT | IR_EMIT_ASSEMBLY;
        o2.opt_level = IR_OPT_O2;
        o2.verify_module = true;
        o2.emit_entry_wrapper = false;

        CompiledIr cil = compile_single_app(
            lt_src,
            make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE),
            o2
        );
        TEST_ASSERT_TRUE(cil.ir.ok);
        StringView lasm = cil.ir.output.assembly;
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(lasm, "$4096, %rsp"), "Linux x64 must merge 3x4096B frames into 4096B");
        TEST_ASSERT_FALSE_MESSAGE(sv_contains(lasm, "$12288, %rsp"), "StackColoring regression (12288B frame)");
        TEST_ASSERT_FALSE_MESSAGE(sv_contains(lasm, "$12296, %rsp"), "Dual-emit module mutation regression (12296B)");
        destroy_compiled_ir(&cil);

        CompiledIr ciw = compile_single_app(
            lt_src,
            make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE),
            o2
        );
        TEST_ASSERT_TRUE(ciw.ir.ok);
        StringView wasm = ciw.ir.output.assembly;
        TEST_ASSERT_FALSE_MESSAGE(sv_contains(wasm, "$12328, %eax"), "Win64 must merge 3x4096B frames");
        TEST_ASSERT_FALSE_MESSAGE(sv_contains(wasm, "$12320, %eax"), "Win64 must merge 3x4096B frames");
        destroy_compiled_ir(&ciw);
    }

    /* 3. COMP-22(a): Debug guaranteed-non-null alloca & constant in-bounds index check elision */
    {
        const char *dbg_src =
            "@export(\"local_var_sum\") func local_var_sum(x: u64) cdecl: u64 {\n"
            "    let acc = var x;\n"
            "    let buf = var Array$[u64, 4u]{ 1u64, 2u64, 3u64, 4u64 };\n"
            "    set acc = *acc + *(buf[0u]) + *(buf[3u]);\n"
            "    set buf[1u] = *acc;\n"
            "    return *acc + *(buf[1u]);\n"
            "}\n"
            "@export(\"param_dyn_checked\") func param_dyn_checked(p: &readonly Array$[u64, 4u], idx: usize) cdecl: u64 {\n"
            "    return *(p[idx]);\n"
            "}\n";

        IrEmitOptions dbg_opts = default_ir_opts();
        dbg_opts.emit_flags = IR_EMIT_LLVM_IR;
        dbg_opts.opt_level = IR_OPT_O0;
        dbg_opts.verify_module = true;
        dbg_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(
            dbg_src,
            make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG),
            dbg_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        StringView ir = ci.ir.output.llvm_ir;

        /* Guaranteed non-null @var + constant in-bounds [0u]/[1u]/[3u]: ZERO null.chk & ZERO idx.trap */
        StringView sum_fn = sv_extract_func_ir(ir, "@local_var_sum(");
        TEST_ASSERT_TRUE(sum_fn.length > 0u);
        TEST_ASSERT_FALSE_MESSAGE(sv_contains(sum_fn, "null.chk"), "local @var must skip redundant null check");
        TEST_ASSERT_FALSE_MESSAGE(sv_contains(sum_fn, "idx.trap"), "constant in-bounds index must skip dead idx.trap");

        /* Dynamic parameter pointer & dynamic index MUST retain both null.chk and idx.trap */
        StringView dyn_fn = sv_extract_func_ir(ir, "@param_dyn_checked(");
        TEST_ASSERT_TRUE(dyn_fn.length > 0u);
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(dyn_fn, "null.chk"), "param pointer must keep debug null check");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(dyn_fn, "idx.trap"), "dynamic index must keep bounds check");

        destroy_compiled_ir(&ci);
    }

    /* 4. COMP-18 & COMP-22(b): x86 SSE2/AVX2 Simd::cast vectorization & Win64 vectorcall zero spill */
    {
        const char *simd_src =
            "func v256_add(a: core::Simd$[f32, 8u], b: core::Simd$[f32, 8u]): core::Simd$[f32, 8u] {\n"
            "    return core::Simd$[f32, 8u]::add(a, b);\n"
            "}\n"
            "@static let FP_V256: & &func(core::Simd$[f32, 8u], core::Simd$[f32, 8u]): core::Simd$[f32, 8u] = var v256_add;\n"
            "@export(\"call_v256\") func call_v256(x: f32) cdecl: f32 {\n"
            "    let f = core::Memory::volatile_load$[&func(core::Simd$[f32, 8u], core::Simd$[f32, 8u]): core::Simd$[f32, 8u]](FP_V256);\n"
            "    let r = f(core::Simd$[f32, 8u]::splat(x), core::Simd$[f32, 8u]::splat(2.0f32));\n"
            "    return core::Simd$[f32, 8u]::extract(r, 0u);\n"
            "}\n"
            "@export(\"cast_f64_i32\") func cast_f64_i32(src: &readonly f64, dst: &writeonly i32) cdecl {\n"
            "    let v = core::Simd$[f64, 4u]::unaligned_load(src);\n"
            "    core::Simd$[i32, 4u]::unaligned_store(core::Simd$[f64, 4u]::cast$[i32](v), dst);\n"
            "}\n"
            "@export(\"cast_f32_i32\") func cast_f32_i32(src: &readonly f32, dst: &writeonly i32) cdecl {\n"
            "    let v = core::Simd$[f32, 8u]::unaligned_load(src);\n"
            "    core::Simd$[i32, 8u]::unaligned_store(core::Simd$[f32, 8u]::cast$[i32](v), dst);\n"
            "}\n"
            "@export(\"cast_f64_u32\") func cast_f64_u32(src: &readonly f64, dst: &writeonly u32) cdecl {\n"
            "    let v = core::Simd$[f64, 4u]::unaligned_load(src);\n"
            "    core::Simd$[u32, 4u]::unaligned_store(core::Simd$[f64, 4u]::cast$[u32](v), dst);\n"
            "}\n"
            "@export(\"cast_f32_u32\") func cast_f32_u32(src: &readonly f32, dst: &writeonly u32) cdecl {\n"
            "    let v = core::Simd$[f32, 8u]::unaligned_load(src);\n"
            "    core::Simd$[u32, 8u]::unaligned_store(core::Simd$[f32, 8u]::cast$[u32](v), dst);\n"
            "}\n";

        IrEmitOptions rel = default_ir_opts();
        rel.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_ASSEMBLY | IR_EMIT_OBJECT;
        rel.opt_level = IR_OPT_O2;
        rel.verify_module = true;
        rel.emit_entry_wrapper = false;

        /* Win64 x86-64-v3 (if cpu supported) or baseline: x86_vectorcallcc + vectorized cvttpd2dq/cvttps2dq */
        SemanticOptions win_sem = make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE);
        char cpu_err[128] = {0};
        bool has_v3 = ae_ir_validate_cpu(win_sem.target, ae_string_view_from_cstr("x86-64-v3"), cpu_err, sizeof(cpu_err));
        if (has_v3) {
            rel.cpu = ae_string_view_from_cstr("x86-64-v3");
        }

        CompiledIr ciw = compile_single_app(simd_src, win_sem, rel);
        TEST_ASSERT_TRUE(ciw.ir.ok);
        TEST_ASSERT_TRUE(sv_contains(ciw.ir.output.llvm_ir, "x86_vectorcallcc"));
        StringView wasm = ciw.ir.output.assembly;
        TEST_ASSERT_FALSE_MESSAGE(sv_contains(wasm, "andq\t$-32, %rsp"), "Win64 vectorcall must eliminate 32B stack spill");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(wasm, "cvttpd2dq"), "x86 f64->i32/u32 Simd::cast must vectorize");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(wasm, "cvttps2dq"), "x86 f32->i32/u32 Simd::cast must vectorize");
        TEST_ASSERT_FALSE_MESSAGE(sv_contains(wasm, "cvttsd2si"), "x86 f64->i32/u32 Simd::cast must not scalarize");
        TEST_ASSERT_FALSE_MESSAGE(sv_contains(wasm, "cvttss2si"), "x86 f32->i32/u32 Simd::cast must not scalarize");
        destroy_compiled_ir(&ciw);

        /* AArch64: keeps native llvm.fptosi.sat / fcvtzs + fastcc */
        IrEmitOptions arm_opts = default_ir_opts();
        arm_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_ASSEMBLY | IR_EMIT_OBJECT;
        arm_opts.opt_level = IR_OPT_O2;
        arm_opts.verify_module = true;
        arm_opts.emit_entry_wrapper = false;
        CompiledIr cia = compile_single_app(
            simd_src,
            make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE),
            arm_opts
        );
        TEST_ASSERT_TRUE(cia.ir.ok);
        TEST_ASSERT_TRUE(sv_contains(cia.ir.output.llvm_ir, "fastcc"));
        TEST_ASSERT_TRUE(sv_contains(cia.ir.output.assembly, "fcvtzs"));
        TEST_ASSERT_TRUE(sv_contains(cia.ir.output.assembly, "fcvtzu"));
        destroy_compiled_ir(&cia);
    }
}

static void test_ir_session_split_module_bit_identical(void) {
    const char *src =
        "struct Acc { total: u64, count: u32 }\n"
        "func step(a: Acc, s: String): Acc {\n"
        "    let len_u64 = @itoi(u64, s.len);\n"
        "    return Acc{ total = a.total + len_u64, count = a.count + 1_u32 };\n"
        "}\n"
        "@entry func main() {\n"
        "    let s = String::make(\"hello\".data, 5u);\n"
        "    let a = step(Acc{ total = 0_u64, count = 0_u32 }, s);\n"
        "    if (a.total != 5_u64) { trap(\"bad total\"); }\n"
        "}\n";

    SemanticOptions sem_opts = make_sem_opts(
        SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG
    );
    IrEmitOptions base_opts = default_ir_opts();
    base_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
    base_opts.opt_level = IR_OPT_O0;
    base_opts.prune_unreachable = true;
    base_opts.verify_module = true;

    /* Run semantic analysis once via compile_single_app, then emit split modules (pid=0 core, pid=1 entry)
     * both via a single shared IrEmitSession AND via two independent ae_ir_emit calls. */
    CompiledIr ci = compile_single_app(src, sem_opts, base_opts);
    TEST_ASSERT_TRUE(ci.ir.ok);
    const SemanticProgram *prog = ci.sem.program;
    TEST_ASSERT_EQUAL_UINT32(2u, prog->project_count);

    IrSessionOptions sopts;
    memset(&sopts, 0, sizeof(sopts));
    sopts.opt_level = IR_OPT_O0;
    sopts.reloc_mode = IR_RELOC_DEFAULT;
    sopts.code_model = IR_CODE_MODEL_DEFAULT;
    sopts.prune_unreachable = true;
    sopts.emit_entry_wrapper_any = true;
    sopts.emit_trap_runtime_any = false;

    Arena *sess_out = ae_arena_create();
    Arena *solo_out = ae_arena_create();
    DiagnosticSlice sdiags = ae_diagnostic_slice_make(NULL, 0u);
    IrEmitSession *sess = ae_ir_session_create(prog, &sopts, sess_out, &sdiags);
    TEST_ASSERT_NOT_NULL(sess);
    TEST_ASSERT_NOT_NULL(ae_ir_session_fn_reachable(sess));
    TEST_ASSERT_NOT_NULL(ae_ir_session_global_reachable(sess));

    for (uint32_t pid = 0u; pid < 2u; ++pid) {
        IrEmitOptions mo = base_opts;
        mo.module_name = ae_string_view_from_cstr(pid == 0u ? "core" : "app");
        mo.emit_project_id = pid;
        mo.emit_entry_wrapper = (pid == 1u);
        mo.emit_trap_runtime = false;

        IrEmitResult r_sess = ae_ir_session_emit(sess, &mo, sess_out);
        DiagnosticSlice fresh_diags = ae_diagnostic_slice_make(NULL, 0u);
        IrEmitSession *fresh_sess = ae_ir_session_create(prog, &sopts, solo_out, &fresh_diags);
        TEST_ASSERT_NOT_NULL(fresh_sess);
        IrEmitResult r_solo = ae_ir_session_emit(fresh_sess, &mo, solo_out);
        ae_ir_session_destroy(fresh_sess);
        TEST_ASSERT_TRUE(r_sess.ok);
        TEST_ASSERT_TRUE(r_solo.ok);
        TEST_ASSERT_EQUAL_UINT64((uint64_t)r_solo.output.llvm_ir.length, (uint64_t)r_sess.output.llvm_ir.length);
        TEST_ASSERT_EQUAL_MEMORY(
            r_solo.output.llvm_ir.data, r_sess.output.llvm_ir.data, r_solo.output.llvm_ir.length
        );
        TEST_ASSERT_EQUAL_UINT64((uint64_t)r_solo.output.object.count, (uint64_t)r_sess.output.object.count);
        TEST_ASSERT_EQUAL_MEMORY(
            r_solo.output.object.data, r_sess.output.object.data, r_solo.output.object.count
        );
    }

    ae_ir_session_destroy(sess);
    ae_arena_destroy(solo_out);
    ae_arena_destroy(sess_out);
    destroy_compiled_ir(&ci);
}

/* ========================================================================= */
/* 18. COMP-20b: DWARF v4 & CodeView debug info emission (DEBUG vs RELEASE)  */
/* ========================================================================= */
static void test_ir_debug_info_dwarf_and_codeview(void) {
    const char *src =
        "struct OpaqueCtx;\n"
        "struct Node {\n"
        "    val: i32,\n"
        "    next: &Node,\n"
        "    cb: &func(&Node): i32,\n"
        "}\n"
        "struct Big32 { a: u64, b: u64, c: u64, d: u64 }\n"
        "union NumBits { i: u64, f: f64 }\n"
        "enum SignKind: i8 { Neg = -5_i8, Zero = 0_i8, Pos = 7_i8 }\n"
        "variant Expr: u8 { Empty, Lit: i32, Pair: Big32 }\n"
        "@static let G_COUNTER: &i32 = var 10_i32;\n"
        "@const let G_CONST: &readonly u64 = var 42_u64;\n"
        "@thread_local let G_TLS: &i32 = var 3_i32;\n"
        "func node_val(n: &Node): i32 {\n"
        "    if (n == @zeroed(&Node)) { return 0_i32; }\n"
        "    return *(n.val);\n"
        "}\n"
        "func sum_big(big: Big32, opq: &OpaqueCtx, sk: SignKind): u64 {\n"
        "    let _p = opq;\n"
        "    let acc = var big.a + big.d;\n"
        "    defer {\n"
        "        let dtmp = var 1_u64;\n"
        "        set acc = *acc + *dtmp;\n"
        "    }\n"
        "    if (sk == SignKind::Neg) {\n"
        "        let inner: u64 = *acc + 5_u64;\n"
        "        return inner;\n"
        "    }\n"
        "    let v = core::Simd$[f32, 4u]::splat(1.0_f32);\n"
        "    let m = core::Simd$[f32, 4u]::lanes_equal(v, v);\n"
        "    let _any = core::SimdMask$[f32, 4u]::any(m);\n"
        "    let nb = NumBits{ i = *G_CONST };\n"
        "    let ex = Expr::Pair{ big };\n"
        "    match (ex)\n"
        "    ::Pair as p {\n"
        "        set acc = *acc + p.b + nb.i;\n"
        "    }\n"
        "    else {}\n"
        "    return *acc;\n"
        "}\n"
        "@entry func main() {\n"
        "    let n = var Node{ val = 7_i32, next = @zeroed(&Node), cb = node_val };\n"
        "    let big = Big32{ a = 1_u64, b = 2_u64, c = 3_u64, d = 4_u64 };\n"
        "    let r = sum_big(big, @zeroed(&OpaqueCtx), SignKind::Pos);\n"
        "    let cb_fn = *(n.cb);\n"
        "    set G_COUNTER = *G_COUNTER + cb_fn(n) + *G_TLS;\n"
        "    if (r == 0_u64) { core::trap(\"bad\"); }\n"
        "}\n";

    /* 1. Linux x86_64 DEBUG: DWARF v4 metadata, CU, SP, locals, lexical blocks, globals, types, dual emit */
    {
        IrEmitOptions opts = default_ir_opts();
        opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT | IR_EMIT_ASSEMBLY;
        opts.opt_level = IR_OPT_O0;
        opts.verify_module = true;
        opts.emit_entry_wrapper = true;
        opts.emit_trap_runtime = true;

        CompiledIr ci = compile_single_app(
            src,
            make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG),
            opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
        TEST_ASSERT_TRUE(ci.ir.output.assembly.length > 0u);

        StringView ir = ci.ir.output.llvm_ir;
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "!DICompileUnit("), "missing DICompileUnit");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "!DISubprogram("), "missing DISubprogram");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "!DILocalVariable("), "missing DILocalVariable");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "!DILexicalBlock("), "missing DILexicalBlock");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "!DILocation("), "missing DILocation");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "!DIGlobalVariableExpression("), "missing DIGlobalVariableExpression");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "\"Dwarf Version\", i32 4"), "missing Dwarf Version 4");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "\"Debug Info Version\""), "missing Debug Info Version");
        TEST_ASSERT_FALSE_MESSAGE(sv_contains(ir, "\"CodeView\""), "Linux must not emit CodeView flag");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "name: \"Node\""), "missing struct Node DIType");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "name: \"NumBits\""), "missing union NumBits DIType");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "name: \"SignKind\""), "missing enum SignKind DIType");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "name: \"Expr\""), "missing variant Expr DIType");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "name: \"acc\""), "missing local var acc");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "name: \"big\""), "missing param var big");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "name: \"G_COUNTER\""), "missing global var G_COUNTER");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "uwtable") && sv_contains(ir, "\"uwtable\", i32 2"), "debug build missing uwtable(async)");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "\"frame-pointer\"=\"all\""), "debug build missing frame-pointer=all");

        /* Assembly contains DWARF .file / .loc directives and .debug_info section */
        TEST_ASSERT_TRUE_MESSAGE(
            sv_contains(ci.ir.output.assembly, ".loc\t") || sv_contains(ci.ir.output.assembly, ".loc "),
            "Linux debug asm missing .loc"
        );
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ci.ir.output.assembly, ".debug_info"), "Linux debug asm missing .debug_info");
        destroy_compiled_ir(&ci);
    }

    /* 2. Windows MSVC DEBUG: CodeView flag (no Dwarf Version), passes verifier & emits COFF .obj */
    {
        IrEmitOptions opts = default_ir_opts();
        opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        opts.opt_level = IR_OPT_O0;
        opts.verify_module = true;
        opts.emit_entry_wrapper = true;
        opts.emit_trap_runtime = true;

        CompiledIr ci = compile_single_app(
            src,
            make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_DEBUG),
            opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);

        StringView ir = ci.ir.output.llvm_ir;
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "!DICompileUnit("), "MSVC missing DICompileUnit");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "\"CodeView\", i32 1"), "MSVC missing CodeView flag");
        TEST_ASSERT_FALSE_MESSAGE(sv_contains(ir, "\"Dwarf Version\""), "MSVC must not emit Dwarf Version");
        /* COFF object contains .debug$S and .debug$T CodeView sections */
        StringView obj_sv = {(const uint8_t *)ci.ir.output.object.data, ci.ir.output.object.count};
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(obj_sv, ".debug$S"), "MSVC debug obj missing .debug$S");
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(obj_sv, ".debug$T"), "MSVC debug obj missing .debug$T");
        destroy_compiled_ir(&ci);
    }

    /* 3. Cross-target DEBUG matrix (Windows MinGW, macOS arm64, Linux aarch64, Windows x86 MSVC) + DEBUG with O2 */
    {
        const struct {
            SemanticOs os;
            SemanticArch arch;
            SemanticAbi abi;
            IrOptLevel opt;
            bool expect_cv;
        } kCases[5] = {
            {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, IR_OPT_O0, false},
            {SEMANTIC_OS_MACOS, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_DARWIN, IR_OPT_O0, false},
            {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU, IR_OPT_O0, false},
            {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC, IR_OPT_O0, true},
            {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, IR_OPT_O2, false},
        };
        for (size_t i = 0; i < 5u; ++i) {
            IrEmitOptions opts = default_ir_opts();
            opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
            opts.opt_level = kCases[i].opt;
            opts.verify_module = true;
            opts.emit_entry_wrapper = true;
            opts.emit_trap_runtime = true;

            CompiledIr ci = compile_single_app(
                src,
                make_sem_opts(kCases[i].os, kCases[i].arch, kCases[i].abi, SEMANTIC_BUILD_MODE_DEBUG),
                opts
            );
            TEST_ASSERT_TRUE(ci.ir.ok);
            TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
            if (kCases[i].expect_cv) {
                TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "\"CodeView\", i32 1"));
            } else {
                TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "\"Dwarf Version\", i32 4"));
            }
            destroy_compiled_ir(&ci);
        }
    }

    /* 4. RELEASE mode MUST emit ZERO debug metadata across both DWARF & MSVC targets */
    {
        IrEmitOptions opts = default_ir_opts();
        opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        opts.opt_level = IR_OPT_O2;
        opts.verify_module = true;
        opts.emit_entry_wrapper = true;
        opts.emit_trap_runtime = true;

        CompiledIr ci_lin = compile_single_app(
            src,
            make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE),
            opts
        );
        TEST_ASSERT_TRUE(ci_lin.ir.ok);
        TEST_ASSERT_FALSE(sv_contains(ci_lin.ir.output.llvm_ir, "!DICompileUnit("));
        TEST_ASSERT_FALSE(sv_contains(ci_lin.ir.output.llvm_ir, "!DISubprogram("));
        TEST_ASSERT_FALSE(sv_contains(ci_lin.ir.output.llvm_ir, "!dbg"));
        TEST_ASSERT_FALSE(sv_contains(ci_lin.ir.output.llvm_ir, "\"Dwarf Version\""));
        TEST_ASSERT_FALSE(sv_contains(ci_lin.ir.output.llvm_ir, "\"frame-pointer\"=\"all\""));
        destroy_compiled_ir(&ci_lin);

        CompiledIr ci_win = compile_single_app(
            src,
            make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_RELEASE),
            opts
        );
        TEST_ASSERT_TRUE(ci_win.ir.ok);
        TEST_ASSERT_FALSE(sv_contains(ci_win.ir.output.llvm_ir, "!DICompileUnit("));
        TEST_ASSERT_FALSE(sv_contains(ci_win.ir.output.llvm_ir, "\"CodeView\""));
        StringView wobj = {(const uint8_t *)ci_win.ir.output.object.data, ci_win.ir.output.object.count};
        TEST_ASSERT_FALSE(sv_contains(wobj, ".debug$S"));
        destroy_compiled_ir(&ci_win);
    }

    /* 5. RELEASE + IR_DEBUG_INFO_LINE_TABLES emits LineTablesOnly, uwtable, frame-pointer, NO locals/globals */
    {
        IrEmitOptions opts = default_ir_opts();
        opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        opts.opt_level = IR_OPT_O2;
        opts.debug_info = IR_DEBUG_INFO_LINE_TABLES;
        opts.verify_module = true;
        opts.emit_entry_wrapper = true;
        opts.emit_trap_runtime = true;

        CompiledIr ci_lt_lin = compile_single_app(
            src,
            make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE),
            opts
        );
        TEST_ASSERT_TRUE(ci_lt_lin.ir.ok);
        TEST_ASSERT_TRUE(ci_lt_lin.ir.output.object.count > 0u);
        StringView ir_lt = ci_lt_lin.ir.output.llvm_ir;
        TEST_ASSERT_TRUE(sv_contains(ir_lt, "emissionKind: LineTablesOnly"));
        TEST_ASSERT_TRUE(sv_contains(ir_lt, "!DISubprogram("));
        TEST_ASSERT_TRUE(sv_contains(ir_lt, "uwtable") && sv_contains(ir_lt, "\"uwtable\", i32 2"));
        TEST_ASSERT_TRUE(sv_contains(ir_lt, "\"frame-pointer\"=\"all\""));
        TEST_ASSERT_FALSE(sv_contains(ir_lt, "!DILocalVariable("));
        TEST_ASSERT_FALSE(sv_contains(ir_lt, "!DIGlobalVariableExpression("));
        destroy_compiled_ir(&ci_lt_lin);

        CompiledIr ci_lt_win = compile_single_app(
            src,
            make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_RELEASE),
            opts
        );
        TEST_ASSERT_TRUE(ci_lt_win.ir.ok);
        TEST_ASSERT_TRUE(ci_lt_win.ir.output.object.count > 0u);
        TEST_ASSERT_TRUE(sv_contains(ci_lt_win.ir.output.llvm_ir, "emissionKind: LineTablesOnly"));
        TEST_ASSERT_TRUE(sv_contains(ci_lt_win.ir.output.llvm_ir, "\"CodeView\", i32 1"));
        destroy_compiled_ir(&ci_lt_win);
    }
}

static void test_ir_cold_noinline_and_target_feature(void) {
    /* 1. ae_ir_query_target_feature_mask across baseline, x86-64-v3, and aarch64 */
    {
        SemanticTarget t_x64 = {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU};
        SemanticTarget t_arm = {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU};
        uint64_t mask = 0ull;
        char err[256];

        TEST_ASSERT_TRUE(ae_ir_query_target_feature_mask(t_x64, (StringView){NULL, 0}, &mask, err, sizeof(err)));
        TEST_ASSERT_TRUE((mask & (uint64_t)SEMANTIC_FEATURE_SSE2) != 0ull);
        TEST_ASSERT_TRUE((mask & (uint64_t)SEMANTIC_FEATURE_AVX2) == 0ull);
        TEST_ASSERT_TRUE((mask & (uint64_t)SEMANTIC_FEATURE_FMA) == 0ull);
        TEST_ASSERT_TRUE((mask & (uint64_t)SEMANTIC_FEATURE_NEON) == 0ull);

        TEST_ASSERT_TRUE(ae_ir_query_target_feature_mask(
            t_x64, ae_string_view_from_cstr("x86-64-v3"), &mask, err, sizeof(err)
        ));
        TEST_ASSERT_TRUE((mask & (uint64_t)SEMANTIC_FEATURE_SSE2) != 0ull);
        TEST_ASSERT_TRUE((mask & (uint64_t)SEMANTIC_FEATURE_SSSE3) != 0ull);
        TEST_ASSERT_TRUE((mask & (uint64_t)SEMANTIC_FEATURE_SSE4_1) != 0ull);
        TEST_ASSERT_TRUE((mask & (uint64_t)SEMANTIC_FEATURE_BMI1) != 0ull);
        TEST_ASSERT_TRUE((mask & (uint64_t)SEMANTIC_FEATURE_BMI2) != 0ull);
        TEST_ASSERT_TRUE((mask & (uint64_t)SEMANTIC_FEATURE_AVX2) != 0ull);
        TEST_ASSERT_TRUE((mask & (uint64_t)SEMANTIC_FEATURE_FMA) != 0ull);

        TEST_ASSERT_TRUE(ae_ir_query_target_feature_mask(t_arm, (StringView){NULL, 0}, &mask, err, sizeof(err)));
        TEST_ASSERT_TRUE((mask & (uint64_t)SEMANTIC_FEATURE_NEON) != 0ull);
        TEST_ASSERT_TRUE((mask & (uint64_t)SEMANTIC_FEATURE_FMA) != 0ull);
        TEST_ASSERT_TRUE((mask & (uint64_t)SEMANTIC_FEATURE_AVX2) == 0ull);
    }

    /* 2. @cold / @noinline lower to LLVM cold & noinline attributes (including generics),
     *    and @target_feature("avx2") constant-folds dead branch away at O2 */
    {
        const char *src =
            "@cold @noinline func slow_path(x: i32): i32 { return x + 77; }\n"
            "@cold func slow_gen$[T](x: T): T { return x; }\n"
            "@export(\"dispatch\") func dispatch(x: i32) cdecl: i32 {\n"
            "    if (@target_feature(\"avx2\")) {\n"
            "        return slow_gen$[i32](x + 32);\n"
            "    }\n"
            "    return slow_path(x);\n"
            "}\n";

        SemanticTarget t_x64 = {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU};
        uint64_t base_mask = 0ull, v3_mask = 0ull;
        char err[256];
        TEST_ASSERT_TRUE(ae_ir_query_target_feature_mask(t_x64, (StringView){NULL, 0}, &base_mask, err, sizeof(err)));
        TEST_ASSERT_TRUE(ae_ir_query_target_feature_mask(
            t_x64, ae_string_view_from_cstr("x86-64-v3"), &v3_mask, err, sizeof(err)
        ));

        /* Baseline O2: dispatch calls slow_path (which has cold + noinline, NOT inlined!) */
        {
            SemanticOptions sem_opts = make_sem_opts(
                SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE
            );
            sem_opts.target_feature_mask = base_mask;
            IrEmitOptions ir_opts = default_ir_opts();
            ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
            ir_opts.opt_level = IR_OPT_O2;
            ir_opts.verify_module = true;

            CompiledIr ci = compile_single_app(src, sem_opts, ir_opts);
            TEST_ASSERT_TRUE(ci.ir.ok);
            StringView ir = ci.ir.output.llvm_ir;
            TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "cold"), "expected LLVM cold attribute in IR");
            TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "noinline"), "expected LLVM noinline attribute in IR");
            /* Because slow_path is @noinline, dispatch MUST still call it even at O2 */
            TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "slow_path"), "noinline slow_path must not be inlined away");
            destroy_compiled_ir(&ci);
        }

        /* x86-64-v3 O0: verify monomorphized generic slow_gen$[i32] carries LLVM cold attribute */
        {
            SemanticOptions sem_opts = make_sem_opts(
                SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG
            );
            sem_opts.target_feature_mask = v3_mask;
            IrEmitOptions ir_opts = default_ir_opts();
            ir_opts.cpu = ae_string_view_from_cstr("x86-64-v3");
            ir_opts.emit_flags = IR_EMIT_LLVM_IR;
            ir_opts.opt_level = IR_OPT_O0;
            ir_opts.verify_module = true;

            CompiledIr ci = compile_single_app(src, sem_opts, ir_opts);
            TEST_ASSERT_TRUE(ci.ir.ok);
            StringView ir = ci.ir.output.llvm_ir;
            TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "slow_gen"), "expected slow_gen in O0 IR");
            TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "cold"), "expected LLVM cold attribute on generic slow_gen");
            destroy_compiled_ir(&ci);
        }

        /* x86-64-v3 O2: @target_feature("avx2") is true, so slow_path is dead and eliminated! */
        {
            SemanticOptions sem_opts = make_sem_opts(
                SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE
            );
            sem_opts.target_feature_mask = v3_mask;
            IrEmitOptions ir_opts = default_ir_opts();
            ir_opts.cpu = ae_string_view_from_cstr("x86-64-v3");
            ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
            ir_opts.opt_level = IR_OPT_O2;
            ir_opts.verify_module = true;

            CompiledIr ci = compile_single_app(src, sem_opts, ir_opts);
            TEST_ASSERT_TRUE(ci.ir.ok);
            StringView ir = ci.ir.output.llvm_ir;
            TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "add i32 %0, 32"), "expected AVX2 branch folded to x + 32");
            TEST_ASSERT_FALSE_MESSAGE(sv_contains(ir, "slow_path"), "dead baseline branch slow_path should be eliminated");
            destroy_compiled_ir(&ci);
        }
    }
}

/* ========================================================================= */
/* 20. Comprehensive SIMD 128/256/512b + SimdMask + all-cast stress matrix   */
/* ========================================================================= */
static void test_ir_stress_all_simd_widths_and_casts(void) {
    const char *src_part1 =
        "@export(\"simd_all_512\") func simd_all_512(\n"
        "    pu8: &readonly u8, out_u8: &writeonly u8,\n"
        "    pf32: &readonly f32, out_f32: &writeonly f32,\n"
        "    pf64: &readonly f64, out_f64: &writeonly f64,\n"
        "    pi64: &readonly i64, out_i64: &writeonly i64,\n"
        "    bits: u64\n"
        ") cdecl: u64 {\n"
        "    let v64a = Simd$[u8, 64u]::unaligned_load(pu8);\n"
        "    let v64b = Simd$[u8, 64u]::splat(3u8);\n"
        "    let v64c = Simd$[u8, 64u]::saturating_add(v64a, v64b);\n"
        "    let v64d = Simd$[u8, 64u]::saturating_sub(v64c, v64b);\n"
        "    let v64e = Simd$[u8, 64u]::shift_left(v64d, 1u);\n"
        "    let v64f = Simd$[u8, 64u]::shift_right(v64e, 1u);\n"
        "    let v64g = Simd$[u8, 64u]::shift_left_lanes(v64f, v64b);\n"
        "    let v64h = Simd$[u8, 64u]::shift_right_lanes(v64g, v64b);\n"
        "    let v64rev = Simd$[u8, 64u]::reverse(v64h);\n"
        "    let v64rot = Simd$[u8, 64u]::rotate_left$[7u](v64rev);\n"
        "    let v64spl = Simd$[u8, 64u]::splat_lane$[63u](v64rot);\n"
        "    let v64zip = Simd$[u8, 64u]::interleave_low(v64a, v64spl);\n"
        "    let v64uzp = Simd$[u8, 64u]::deinterleave_odd(v64zip, v64b);\n"
        "    let lo32 = Simd$[u8, 64u]::low_half(v64uzp);\n"
        "    let hi32 = Simd$[u8, 64u]::high_half(v64uzp);\n"
        "    let recon64 = Simd$[u8, 64u]::from_halves(lo32, hi32);\n"
        "    let arr64 = Simd$[u8, 64u]::to_array(recon64);\n"
        "    let from64 = Simd$[u8, 64u]::from_array(arr64);\n"
        "    let m64a = SimdMask$[u8, 64u]::from_bitmask(bits);\n"
        "    let m64b = Simd$[u8, 64u]::lanes_greater_equal(from64, v64b);\n"
        "    let m64c = SimdMask$[u8, 64u]::bit_and_not(SimdMask$[u8, 64u]::bit_xor(m64a, m64b), SimdMask$[u8, 64u]::bit_not(m64a));\n"
        "    let m64_arr = SimdMask$[u8, 64u]::to_array(m64c);\n"
        "    let m64_rt = SimdMask$[u8, 64u]::from_array(m64_arr);\n"
        "    let m64_rep = SimdMask$[u8, 64u]::replace(m64_rt, 63u, SimdMask$[u8, 64u]::extract(m64_rt, 0u));\n"
        "    let m64_lo = SimdMask$[u8, 64u]::low_half(m64_rep);\n"
        "    let m64_hi = SimdMask$[u8, 64u]::high_half(m64_rep);\n"
        "    let m64_cat = SimdMask$[u8, 64u]::from_halves(m64_lo, m64_hi);\n"
        "    let m64_i8 = SimdMask$[u8, 64u]::cast$[i8](m64_cat);\n"
        "    let sel64 = SimdMask$[u8, 64u]::select(m64_cat, from64, v64b);\n"
        "    Simd$[u8, 64u]::unaligned_store(sel64, out_u8);\n"
        "    let vf16 = Simd$[f32, 16u]::unaligned_load(pf32);\n"
        "    let vf16b = Simd$[f32, 16u]::div(Simd$[f32, 16u]::abs(Simd$[f32, 16u]::negate(vf16)), Simd$[f32, 16u]::splat(2.0f32));\n"
        "    let vf16c = Intrinsics::simd_trunc$[f32, 16u](Intrinsics::simd_ceil$[f32, 16u](Intrinsics::simd_floor$[f32, 16u](Intrinsics::simd_round_even$[f32, 16u](vf16b))));\n"
        "    let mf16 = SimdMask$[f32, 16u]::bit_or(Simd$[f32, 16u]::is_nan(vf16c), Simd$[f32, 16u]::is_finite(vf16c));\n"
        "    Simd$[f32, 16u]::unaligned_store(SimdMask$[f32, 16u]::select(mf16, vf16c, vf16), out_f32);\n"
        "    let rf32 = Simd$[f32, 16u]::reduce_add(vf16c) + Simd$[f32, 16u]::reduce_min(vf16c) + Simd$[f32, 16u]::reduce_max(vf16c);\n"
        "    let vd8 = Simd$[f64, 8u]::unaligned_load(pf64);\n"
        "    let vd8r = Intrinsics::simd_fma$[f64, 8u](vd8, Intrinsics::simd_sqrt$[f64, 8u](vd8), Simd$[f64, 8u]::splat(1.0f64));\n"
        "    Simd$[f64, 8u]::unaligned_store(vd8r, out_f64);\n"
        "    let rf64 = Simd$[f64, 8u]::reduce_add(vd8r) + Simd$[f64, 8u]::reduce_min(vd8r) + Simd$[f64, 8u]::reduce_max(vd8r);\n"
        "    let vi8 = Simd$[i64, 8u]::unaligned_load(pi64);\n"
        "    let vi8a = Simd$[i64, 8u]::abs(Simd$[i64, 8u]::negate(vi8));\n"
        "    let vi8b = Simd$[i64, 8u]::replace(vi8a, 3u, Simd$[i64, 8u]::extract(vi8a, 2u));\n"
        "    Simd$[i64, 8u]::unaligned_store(vi8b, out_i64);\n"
        "    let ri = Simd$[i64, 8u]::reduce_bit_and(vi8b) | Simd$[i64, 8u]::reduce_bit_or(vi8b) ^ Simd$[i64, 8u]::reduce_bit_xor(vi8b);\n"
        "    let swz_i8 = Simd$[i8, 16u]::swizzle(Simd$[i8, 16u]::splat(-1i8), Simd$[u8, 16u]::splat(2u8));\n"
        "    let bm = SimdMask$[i8, 64u]::to_bitmask(m64_i8);\n"
        "    let bflag: u64 = if_any_all(m64_cat);\n"
        "    return bm + bflag + @bitcast(u64, ri) + @itoi(u64, @ftoi(i64, rf64 + @ftof(f64, rf32))) + @itoi(u64, @bitcast(u8, Simd$[i8, 16u]::extract(swz_i8, 0u)));\n"
        "}\n"
        "func if_any_all(m: SimdMask$[u8, 64u]): u64 {\n"
        "    if (SimdMask$[u8, 64u]::any(m) && SimdMask$[u8, 64u]::all(m)) { return 1u64; }\n"
        "    return 0u64;\n"
        "}\n";
    const char *src_part2 =
        "@export(\"simd_all_casts\") func simd_all_casts(pf32: &readonly f32, pf64: &readonly f64, pu8: &readonly u8) cdecl: i64 {\n"
        "    let f16 = Simd$[f32, 16u]::unaligned_load(pf32);\n"
        "    let f8 = Simd$[f32, 8u]::unaligned_load(pf32);\n"
        "    let f4 = Simd$[f32, 4u]::unaligned_load(pf32);\n"
        "    let c_f32_i8 = Simd$[f32, 16u]::cast$[i8](f16);\n"
        "    let c_f32_u8 = Simd$[f32, 16u]::cast$[u8](f16);\n"
        "    let c_f32_i16 = Simd$[f32, 8u]::cast$[i16](f8);\n"
        "    let c_f32_u16 = Simd$[f32, 8u]::cast$[u16](f8);\n"
        "    let c_f32_i32 = Simd$[f32, 4u]::cast$[i32](f4);\n"
        "    let c_f32_u32 = Simd$[f32, 4u]::cast$[u32](f4);\n"
        "    let c_f32_i64 = Simd$[f32, 4u]::cast$[i64](f4);\n"
        "    let c_f32_u64 = Simd$[f32, 4u]::cast$[u64](f4);\n"
        "    let c_f32_f64 = Simd$[f32, 4u]::cast$[f64](f4);\n"
        "    let d8 = Simd$[f64, 8u]::unaligned_load(pf64);\n"
        "    let d4 = Simd$[f64, 4u]::unaligned_load(pf64);\n"
        "    let c_f64_i16 = Simd$[f64, 8u]::cast$[i16](d8);\n"
        "    let c_f64_u16 = Simd$[f64, 8u]::cast$[u16](d8);\n"
        "    let c_f64_i32 = Simd$[f64, 4u]::cast$[i32](d4);\n"
        "    let c_f64_u32 = Simd$[f64, 4u]::cast$[u32](d4);\n"
        "    let c_f64_i64 = Simd$[f64, 4u]::cast$[i64](d4);\n"
        "    let c_f64_u64 = Simd$[f64, 4u]::cast$[u64](d4);\n"
        "    let c_f64_f32 = Simd$[f64, 4u]::cast$[f32](d4);\n"
        "    let b16 = Simd$[u8, 16u]::unaligned_load(pu8);\n"
        "    let w_u8_u32 = Simd$[u8, 16u]::cast$[u32](b16);\n"
        "    let w_i8_i32 = Simd$[i8, 16u]::cast$[i32](Simd$[u8, 16u]::cast$[i8](b16));\n"
        "    let n_i64_i32 = Simd$[i64, 4u]::cast$[i32](c_f32_i64);\n"
        "    let i2f_s = Simd$[i32, 4u]::cast$[f32](c_f32_i32);\n"
        "    let i2f_u = Simd$[u32, 4u]::cast$[f64](c_f32_u32);\n"
        "    return @itoi(i64, Simd$[i8, 16u]::extract(c_f32_i8, 0u))\n"
        "         + @itoi(i64, Simd$[u8, 16u]::extract(c_f32_u8, 0u))\n"
        "         + @itoi(i64, Simd$[i16, 8u]::extract(c_f32_i16, 0u))\n"
        "         + @itoi(i64, Simd$[u16, 8u]::extract(c_f32_u16, 0u))\n"
        "         + Simd$[i64, 4u]::extract(c_f32_i64, 0u)\n"
        "         + @bitcast(i64, Simd$[u64, 4u]::extract(c_f32_u64, 0u))\n"
        "         + @ftoi(i64, Simd$[f64, 4u]::extract(c_f32_f64, 0u))\n"
        "         + @itoi(i64, Simd$[i16, 8u]::extract(c_f64_i16, 0u))\n"
        "         + @itoi(i64, Simd$[u16, 8u]::extract(c_f64_u16, 0u))\n"
        "         + @itoi(i64, Simd$[i32, 4u]::extract(c_f64_i32, 0u))\n"
        "         + @itoi(i64, Simd$[u32, 4u]::extract(c_f64_u32, 0u))\n"
        "         + Simd$[i64, 4u]::extract(c_f64_i64, 0u)\n"
        "         + @bitcast(i64, Simd$[u64, 4u]::extract(c_f64_u64, 0u))\n"
        "         + @ftoi(i64, Simd$[f32, 4u]::extract(c_f64_f32, 0u))\n"
        "         + @itoi(i64, Simd$[u32, 16u]::extract(w_u8_u32, 0u))\n"
        "         + @itoi(i64, Simd$[i32, 16u]::extract(w_i8_i32, 0u))\n"
        "         + @itoi(i64, Simd$[i32, 4u]::extract(n_i64_i32, 0u))\n"
        "         + @ftoi(i64, Simd$[f32, 4u]::extract(i2f_s, 0u))\n"
        "         + @ftoi(i64, Simd$[f64, 4u]::extract(i2f_u, 0u));\n"
        "}\n"
        "func pass_512(a: Simd$[f32, 16u], b: Simd$[f32, 16u], c: Simd$[u8, 64u]): Simd$[f32, 16u] {\n"
        "    let s = Simd$[f32, 16u]::add(a, b);\n"
        "    if (Simd$[u8, 64u]::extract(c, 0u) == 0u8) { return s; }\n"
        "    return Simd$[f32, 16u]::sub(a, b);\n"
        "}\n"
        "@export(\"call_pass_512\") func call_pass_512(pa: &readonly f32, pb: &readonly f32, pc: &readonly u8, out: &writeonly f32) cdecl {\n"
        "    let r = pass_512(Simd$[f32, 16u]::unaligned_load(pa), Simd$[f32, 16u]::unaligned_load(pb), Simd$[u8, 64u]::unaligned_load(pc));\n"
        "    Simd$[f32, 16u]::unaligned_store(r, out);\n"
        "}\n";

    SemanticProjectDepInput dep = {ae_string_view_from_cstr("core"), 0u};
    TestUnitSpec app_u[2] = {
        {"simd1.ae", src_part1, false},
        {"simd2.ae", src_part2, false},
    };
    TestProjectSpec projs[2];
    memset(projs, 0, sizeof(projs));
    projs[0].project_key = "core";
    projs[0].is_core = true;
    projs[1].project_key = "app";
    projs[1].is_entry = true;
    projs[1].deps = &dep;
    projs[1].dep_count = 1;
    projs[1].units = app_u;
    projs[1].unit_count = 2;

    const struct {
        SemanticOs os;
        SemanticArch arch;
        SemanticAbi abi;
        const char *cpu;
        const char *label;
    } kTargets[] = {
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, "", "win64-baseline"},
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, "x86-64-v3", "win64-v3"},
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, "x86-64-v4", "win64-v4"},
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, "", "lin64-baseline"},
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, "x86-64-v3", "lin64-v3"},
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU, "", "lin32-sse2"},
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC, "", "win32-sse2"},
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU, "", "lin-arm64"},
        {SEMANTIC_OS_MACOS, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_DARWIN, "", "mac-arm64"},
    };

    for (size_t i = 0; i < sizeof(kTargets) / sizeof(kTargets[0]); ++i) {
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.cpu = ae_string_view_from_cstr(kTargets[i].cpu);
        ir_opts.emit_flags = IR_EMIT_OBJECT | IR_EMIT_ASSEMBLY;
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.prune_unreachable = true;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_projects(
            projs, 2, make_sem_opts(kTargets[i].os, kTargets[i].arch, kTargets[i].abi, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
        );
        TEST_ASSERT_TRUE_MESSAGE(ci.ir.ok, kTargets[i].label);
        TEST_ASSERT_TRUE_MESSAGE(ci.ir.output.object.count > 0u, kTargets[i].label);
        if (kTargets[i].arch == SEMANTIC_ARCH_AARCH64 ||
            strcmp(kTargets[i].cpu, "x86-64-v3") == 0 ||
            strcmp(kTargets[i].cpu, "x86-64-v4") == 0) {
            TEST_ASSERT_FALSE_MESSAGE(sv_contains(ci.ir.output.assembly, "fma@PLT"), kTargets[i].label);
        }
        TEST_ASSERT_FALSE_MESSAGE(sv_contains(ci.ir.output.assembly, "sqrt@PLT"), kTargets[i].label);
        TEST_ASSERT_FALSE_MESSAGE(sv_contains(ci.ir.output.assembly, "roundeven"), kTargets[i].label);
        destroy_compiled_ir(&ci);
    }
}

/* ========================================================================= */
/* 21. Atomics (refs, bool, 8..64b), Memory unaligned/volatile, mul_high_u64 */
/* ========================================================================= */
static void test_ir_stress_atomics_memory_and_mulhi_all_targets(void) {
    const char *src =
        "struct Big40 { a: u64, b: u64, c: u64, d: u64, e: u64 }\n"
        "struct Small12 { a: u32, b: u32, c: u32 }\n"
        "enum Color: u16 { Red = 1u16, Blue = 2u16 }\n"
        "@export(\"atomic_ref_and_bool\") func atomic_ref_and_bool(\n"
        "    pr: & &readonly u32, expected: &readonly u32, desired: &readonly u32,\n"
        "    pb: &bool, pu64: &u64, pi8: &i8\n"
        ") cdecl: u64 {\n"
        "    let old_r = Atomic::load_acquire$[&readonly u32](pr);\n"
        "    Atomic::store_release$[&readonly u32](pr, desired);\n"
        "    let sw_r = Atomic::swap_acq_rel$[&readonly u32](pr, old_r);\n"
        "    let c1 = Atomic::cas_seq_cst_seq_cst$[&readonly u32](pr, expected, sw_r);\n"
        "    let c2 = Atomic::cas_weak_acq_rel_acquire$[&readonly u32](pr, expected, desired);\n"
        "    let ob = Atomic::fetch_xor_seq_cst$[bool](pb, true);\n"
        "    let ob2 = Atomic::fetch_and_relaxed$[bool](pb, ob);\n"
        "    let ob3 = Atomic::fetch_or_release$[bool](pb, ob2);\n"
        "    let cb = Atomic::cas_acquire_relaxed$[bool](pb, ob3, false);\n"
        "    let u = Atomic::fetch_add_seq_cst$[u64](pu64, 7u64);\n"
        "    let u2 = Atomic::fetch_sub_acq_rel$[u64](pu64, 3u64);\n"
        "    let b8 = Atomic::fetch_add_relaxed$[i8](pi8, 1i8);\n"
        "    Atomic::fence_seq_cst();\n"
        "    Atomic::compiler_fence_acq_rel();\n"
        "    Atomic::spin_loop();\n"
        "    let mut_acc = var u + u2 + @itoi(u64, b8);\n"
        "    if (c1 is ::Error) { set mut_acc = *mut_acc + 1u64; }\n"
        "    if (c2 is ::Success) { set mut_acc = *mut_acc + 2u64; }\n"
        "    if (cb is ::Success) { set mut_acc = *mut_acc + 4u64; }\n"
        "    return *mut_acc;\n"
        "}\n"
        "@export(\"mem_and_mulhi\") func mem_and_mulhi(\n"
        "    src_b: &readonly u8, dst_b: &writeonly u8,\n"
        "    vc: &Color, vf: &f64, x: u64, y: u64\n"
        ") cdecl: u64 {\n"
        "    let big = Memory::unaligned_load$[Big40](src_b);\n"
        "    Memory::unaligned_store$[Big40](dst_b, big);\n"
        "    let sm = Memory::unaligned_load$[Small12](src_b);\n"
        "    Memory::unaligned_store$[Small12](dst_b, sm);\n"
        "    let c = Memory::volatile_load$[Color](vc);\n"
        "    Memory::volatile_store$[Color](vc, c);\n"
        "    let f = Memory::volatile_load$[f64](vf);\n"
        "    Memory::volatile_store$[f64](vf, f + 1.0f64);\n"
        "    let hi = Intrinsics::mul_high_u64(x, y);\n"
        "    return hi + big.e + @itoi(u64, sm.c) + @itoi(u64, @etoi(c));\n"
        "}\n";

    const struct {
        SemanticOs os;
        SemanticArch arch;
        SemanticAbi abi;
        const char *label;
    } kTargets[] = {
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, "lin-x64"},
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, "win-x64"},
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU, "lin-x86"},
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC, "win-x86"},
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU, "lin-arm64"},
        {SEMANTIC_OS_MACOS, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_DARWIN, "mac-arm64"},
    };

    for (size_t i = 0; i < sizeof(kTargets) / sizeof(kTargets[0]); ++i) {
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT | IR_EMIT_ASSEMBLY;
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.prune_unreachable = true;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(
            src, make_sem_opts(kTargets[i].os, kTargets[i].arch, kTargets[i].abi, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
        );
        TEST_ASSERT_TRUE_MESSAGE(ci.ir.ok, kTargets[i].label);
        TEST_ASSERT_TRUE_MESSAGE(ci.ir.output.object.count > 0u, kTargets[i].label);
        /* mul_high_u64 must NEVER degrade to __multi3 even on 32-bit x86! */
        TEST_ASSERT_FALSE_MESSAGE(sv_contains(ci.ir.output.assembly, "__multi3"), kTargets[i].label);
        destroy_compiled_ir(&ci);
    }
}

/* ========================================================================= */
/* 22. Relocatable globals, swap order, over-aligned structs/arrays/variants */
/* ========================================================================= */
static void test_ir_stress_globals_reloc_layouts_and_overalign(void) {
    const char *src =
        "@align(16u) struct Over16 { x: u32 }\n"
        "@align(32u) struct Over32 { a: u8, b: u64 }\n"
        "@align(16u) union OverU16 { a: u32, b: u8 }\n"
        "struct OuterOver { tag: u8, o: Over16, u: OverU16, arr: Array$[Over16, 2u] }\n"
        "union RelocU { p: &readonly u8, raw: Array$[u64, 2u] }\n"
        "variant WideTag: u16 { A, B, C }\n"
        "variant UnitOnly: u8 { X, Y }\n"
        "variant DirectVal: u8 { None, Val: u32 }\n"
        "variant OverPayload: u8 { Empty, Item: Over16 }\n"
        "variant MultiReloc: u8 { Empty, Ptr: &readonly u8, Arr: Array$[RelocU, 2u] }\n"
        "struct RelocHolder { u: RelocU, v: MultiReloc, n: u32 }\n"
        "\n"
        "@const let BYTE_TARGET: &readonly u8 = var 0x5Au8;\n"
        "// Forward reference to G_RELOC_B (declared later, whose global type is swapped in ir_init_globals!)\n"
        "@const let G_PTR_BEFORE: &readonly &readonly RelocHolder = var G_RELOC_B;\n"
        "@const let G_FIELD_BEFORE: &readonly &readonly u32 = var G_RELOC_B.n;\n"
        "@const let G_RELOC_B: &readonly RelocHolder = var RelocHolder{\n"
        "    u = RelocU{ p = BYTE_TARGET },\n"
        "    v = MultiReloc::Arr{ Array$[RelocU, 2u]{ RelocU{ p = BYTE_TARGET }, RelocU{ raw = Array$[u64, 2u]{ 1u64, 2u64 } } } },\n"
        "    n = 77u32\n"
        "};\n"
        "@const let G_PTR_AFTER: &readonly &readonly RelocHolder = var G_RELOC_B;\n"
        "@const let G_OVER_ARR: &readonly Array$[Over16, 3u] = var Array$[Over16, 3u]{ Over16{ x = 1u32 }, Over16{ x = 2u32 }, Over16{ x = 3u32 } };\n"
        "@thread_local let G_OVER32: &Over32 = var Over32{ a = 1u8, b = 2u64 };\n"
        "\n"
        "@export(\"use_layouts\") func use_layouts(idx: usize) cdecl: u64 {\n"
        "    let o = OuterOver{ tag = 1u8, o = Over16{ x = 10u32 }, u = OverU16{ a = 5u32 }, arr = Array$[Over16, 2u]{ Over16{ x = 20u32 }, Over16{ x = 30u32 } } };\n"
        "    let wt = WideTag::C;\n"
        "    let uo = UnitOnly::Y;\n"
        "    let dov = DirectVal::Val{ 99u32 };\n"
        "    let op = OverPayload::Item{ Over16{ x = 42u32 } };\n"
        "    let p1 = *G_PTR_BEFORE;\n"
        "    let p2 = *G_PTR_AFTER;\n"
        "    let fn_val = **G_FIELD_BEFORE;\n"
        "    let acc = var @itoi(u64, o.o.x + o.u.a + o.arr[idx % 2u].x + fn_val + (*G_OVER_ARR)[idx % 3u].x);\n"
        "    if (wt is ::C && uo is ::Y) { set acc = *acc + 1u64; }\n"
        "    match (dov) ::Val as v { set acc = *acc + @itoi(u64, v); } else {}\n"
        "    match (op) ::Item as it { set acc = *acc + @itoi(u64, it.x); } else {}\n"
        "    set G_OVER32.b = *(G_OVER32.b) + 1u64;\n"
        "    if (p1 == p2) { set acc = *acc + @itoi(u64, *(p1.n)); }\n"
        "    return *acc + *(G_OVER32.b);\n"
        "}\n";

    const struct {
        SemanticOs os;
        SemanticArch arch;
        SemanticAbi abi;
        const char *label;
    } kTargets[] = {
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU, "lin-x86"},
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC, "win-x86-msvc"},
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU, "win-x86-gnu"},
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, "lin-x64"},
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, "win-x64"},
        {SEMANTIC_OS_MACOS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_DARWIN, "mac-x64"},
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU, "lin-arm64"},
        {SEMANTIC_OS_MACOS, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_DARWIN, "mac-arm64"},
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_MSVC, "win-arm64"},
    };

    for (size_t i = 0; i < sizeof(kTargets) / sizeof(kTargets[0]); ++i) {
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(
            src, make_sem_opts(kTargets[i].os, kTargets[i].arch, kTargets[i].abi, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
        );
        TEST_ASSERT_TRUE_MESSAGE(ci.ir.ok, kTargets[i].label);
        TEST_ASSERT_TRUE_MESSAGE(ci.ir.output.object.count > 0u, kTargets[i].label);
        destroy_compiled_ir(&ci);
    }
}

/* ========================================================================= */
/* 23. Control flow, defer, short-circuit temps, indirect C ABI, DEBUG+O0..3 */
/* ========================================================================= */
static void test_ir_stress_control_flow_lifetimes_and_debug_opt(void) {
    const char *src =
        "struct Big32 { a: u64, b: u64, c: u64, d: u64 }\n"
        "struct Hfa3 { x: f64, y: f64, z: f64 }\n"
        "struct SmallPad { a: u8, b: u32 }\n"
        "func make_big(x: u64): Big32 {\n"
        "    return Big32{ a = x, b = x + 1u64, c = x + 2u64, d = x + 3u64 };\n"
        "}\n"
        "@export(\"cf_cdecl_hfa\") func cf_cdecl_hfa(h: Hfa3, flag: bool) cdecl: Hfa3 {\n"
        "    let v = var h;\n"
        "    defer {\n"
        "        let tmp = var Big32{ a = 1u64, b = 2u64, c = 3u64, d = 4u64 };\n"
        "        set tmp = *tmp;\n"
        "        set v.x = *v.x + 1.0f64;\n"
        "    }\n"
        "    if (flag) {\n"
        "        return @zeroed(Hfa3);\n"
        "    }\n"
        "    return *v;\n"
        "}\n"
        "@export(\"cf_cdecl_big\") func cf_cdecl_big(cb: &func(Big32) cdecl: Big32, x: u64) cdecl: Big32 {\n"
        "    let acc = var make_big(x);\n"
        "    defer set acc.a = 999u64;\n"
        "    let i = var 0u64;\n"
        "    while (*i < 4u64) {\n"
        "        defer set i = *i + 1u64;\n"
        "        if (*i == 1u64) { continue; }\n"
        "        if (*i == 2u64 && (make_big(*i).b == 3u64 || make_big(*i).c == 4u64)) {\n"
        "            set acc = cb(*acc);\n"
        "            break;\n"
        "        }\n"
        "        set acc = Big32{ a = (*acc).d, b = (*acc).c, c = (*acc).b, d = (*acc).a };\n"
        "    }\n"
        "    return *acc;\n"
        "}\n"
        "func never_fallthrough(flag: bool): never {\n"
        "    let x = var 0u32;\n"
        "    defer set x = 1u32;\n"
        "    if (flag) { core::trap(\"explicit\"); }\n"
        "}\n"
        "@export(\"call_never_ptr\") func call_never_ptr(fp: &func() cdecl: never, b: bool) cdecl {\n"
        "    if (b) { fp(); }\n"
        "    never_fallthrough(b);\n"
        "}\n"
        "@export(\"entry_never_helper\") func entry_never_helper(a: f64, b: f64, c: f64) cdecl: f64 {\n"
        "    return Intrinsics::fma_f64(a, b, c);\n"
        "}\n";

    /* 1. Verify DEBUG + O0/O1/O2/O3 + simultaneous IR/BC/OBJ/ASM emit on DWARF & CodeView + AArch64 */
    const struct {
        SemanticOs os;
        SemanticArch arch;
        SemanticAbi abi;
        IrOptLevel opt;
        const char *label;
    } kCases[] = {
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, IR_OPT_O0, "lin64-dbg-O0"},
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, IR_OPT_O1, "lin64-dbg-O1"},
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, IR_OPT_O2, "lin64-dbg-O2"},
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, IR_OPT_O3, "lin64-dbg-O3"},
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, IR_OPT_O2, "win64-dbg-O2"},
        {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU, IR_OPT_O2, "lin-arm64-dbg-O2"},
        {SEMANTIC_OS_MACOS, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_DARWIN, IR_OPT_O2, "mac-arm64-dbg-O2"},
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC, IR_OPT_O2, "win32-dbg-O2"},
    };

    for (size_t i = 0; i < sizeof(kCases) / sizeof(kCases[0]); ++i) {
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_BITCODE | IR_EMIT_OBJECT | IR_EMIT_ASSEMBLY;
        ir_opts.opt_level = kCases[i].opt;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;
        ir_opts.emit_trap_runtime = true;

        CompiledIr ci = compile_single_app(
            src, make_sem_opts(kCases[i].os, kCases[i].arch, kCases[i].abi, SEMANTIC_BUILD_MODE_DEBUG), ir_opts
        );
        TEST_ASSERT_TRUE_MESSAGE(ci.ir.ok, kCases[i].label);
        TEST_ASSERT_TRUE_MESSAGE(ci.ir.output.bitcode.count > 0u, kCases[i].label);
        TEST_ASSERT_TRUE_MESSAGE(ci.ir.output.object.count > 0u, kCases[i].label);
        TEST_ASSERT_TRUE_MESSAGE(ci.ir.output.assembly.length > 0u, kCases[i].label);
        destroy_compiled_ir(&ci);
    }

    /* 2. @entry returning : never + empty test runner + split-module unused dep fast path (skip_all_decls) */
    {
        const char *never_entry_src =
            "@entry func main(): never {\n"
            "    core::trap(\"done\");\n"
            "}\n";
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.opt_level = IR_OPT_O0;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = true;
        ir_opts.emit_trap_runtime = true;
        CompiledIr ci = compile_single_app(
            never_entry_src,
            make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG),
            ir_opts
        );
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "never function returned"));
        destroy_compiled_ir(&ci);
    }
    {
        /* Empty @test program with emit_test_runner = true */
        const char *empty_test_src = "func helper(): i32 { return 1; }\n";
        SemanticOptions sem_opts = make_sem_opts(
            SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG
        );
        sem_opts.kind = SEMANTIC_BUILD_KIND_TEST;
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;
        ir_opts.emit_test_runner = true;
        ir_opts.emit_trap_runtime = true;
        CompiledIr ci = compile_single_app(empty_test_src, sem_opts, ir_opts);
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "define i32 @main("));
        destroy_compiled_ir(&ci);
    }
}

/* ========================================================================= */
/* 24. @bitcast(@zeroed(...)) same-LLVM-type & edge bitcasts                 */
/* ========================================================================= */
static void test_ir_stress_bitcast_zeroed_and_edge_casts(void) {
    const char *src =
        "struct Pad8 { a: u8, b: u32 }\n"
        "union UA { x: u64, f: f64 }\n"
        "union UB { y: i64, b: Array$[u8, 8u] }\n"
        "union BigU { p: Pad8, raw: Array$[u8, 32u] }\n"
        "@export(\"bc_zero_simd128\") func bc_zero_simd128() cdecl: i32 {\n"
        "    let v = @bitcast(Simd$[i32, 4u], @zeroed(Simd$[u32, 4u]));\n"
        "    return Simd$[i32, 4u]::extract(v, 0u);\n"
        "}\n"
        "@export(\"bc_zero_simd256\") func bc_zero_simd256() cdecl: i32 {\n"
        "    let v = @bitcast(Simd$[i32, 8u], @zeroed(Simd$[u32, 8u]));\n"
        "    return Simd$[i32, 8u]::extract(v, 0u);\n"
        "}\n"
        "@export(\"bc_zero_simd512\") func bc_zero_simd512() cdecl: i32 {\n"
        "    let v = @bitcast(Simd$[i32, 16u], @zeroed(Simd$[u32, 16u]));\n"
        "    return Simd$[i32, 16u]::extract(v, 0u);\n"
        "}\n"
        "@export(\"bc_zero_set\") func bc_zero_set(out: &Pad8) cdecl {\n"
        "    set out = @bitcast(Pad8, @zeroed(Pad8));\n"
        "}\n"
        "@export(\"bc_zero_variant\") func bc_zero_variant() cdecl: bool {\n"
        "    let o = @bitcast(Option$[i32], @zeroed(Option$[u32]));\n"
        "    return o is ::None;\n"
        "}\n"
        "@export(\"bc_zero_arr16\") func bc_zero_arr16() cdecl: i32 {\n"
        "    return (@bitcast(Array$[i32, 4u], @zeroed(Array$[u32, 4u])))[0u];\n"
        "}\n"
        "@export(\"bc_zero_union\") func bc_zero_union() cdecl: i64 {\n"
        "    return (@bitcast(UB, @zeroed(UA))).y;\n"
        "}\n"
        "@export(\"bc_zero_same_struct\") func bc_zero_same_struct() cdecl: Pad8 {\n"
        "    return @bitcast(Pad8, @zeroed(Pad8));\n"
        "}\n"
        "@export(\"bc_zero_pad_to_u64\") func bc_zero_pad_to_u64() cdecl: u64 {\n"
        "    return @bitcast(u64, @zeroed(Pad8));\n"
        "}\n"
        "@export(\"bc_ptr_f64\") func bc_ptr_f64(p: &readonly u8) cdecl: &readonly u8 {\n"
        "    let f = @bitcast(f64, p);\n"
        "    return @bitcast(&readonly u8, f);\n"
        "}\n"
        "@export(\"bc_union_zero_pad\") func bc_union_zero_pad() cdecl: u8 {\n"
        "    let u = BigU{ p = @zeroed(Pad8) };\n"
        "    return u.raw[1u];\n"
        "}\n";

    /* Sub-test 1: test bc_zero_same_struct + bc_zero_arr16 + bc_zero_union + bc_zero_simd128/256 */
    IrEmitOptions ir_opts = default_ir_opts();
    ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
    ir_opts.opt_level = IR_OPT_O0;
    ir_opts.verify_module = true;
    ir_opts.emit_entry_wrapper = false;

    CompiledIr ci = compile_single_app(
        src,
        make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG),
        ir_opts
    );
    TEST_ASSERT_TRUE(ci.ir.ok);
    StringView ir = ci.ir.output.llvm_ir;

    StringView fn_same = sv_extract_func_ir(ir, "@bc_zero_same_struct(");
    TEST_ASSERT_TRUE_MESSAGE(sv_contains(fn_same, "ret i64"), "bc_zero_same_struct must return i64");
    TEST_ASSERT_FALSE_MESSAGE(sv_contains(fn_same, "unreachable"), "bc_zero_same_struct must not fall through to unreachable");

    StringView fn_pad_u64 = sv_extract_func_ir(ir, "@bc_zero_pad_to_u64(");
    TEST_ASSERT_TRUE_MESSAGE(sv_contains(fn_pad_u64, "ret i64 0"), "bc_zero_pad_to_u64 must return exact i64 0");

    StringView fn_simd128 = sv_extract_func_ir(ir, "@bc_zero_simd128(");
    TEST_ASSERT_TRUE_MESSAGE(sv_contains(fn_simd128, "ret i32"), "bc_zero_simd128 must return i32");

    StringView fn_simd256 = sv_extract_func_ir(ir, "@bc_zero_simd256(");
    TEST_ASSERT_TRUE_MESSAGE(sv_contains(fn_simd256, "ret i32"), "bc_zero_simd256 must return i32");

    StringView fn_simd512 = sv_extract_func_ir(ir, "@bc_zero_simd512(");
    TEST_ASSERT_TRUE_MESSAGE(sv_contains(fn_simd512, "ret i32"), "bc_zero_simd512 must return i32");

    StringView fn_set = sv_extract_func_ir(ir, "@bc_zero_set(");
    TEST_ASSERT_TRUE_MESSAGE(sv_contains(fn_set, "store %struct."), "bc_zero_set must emit store, not drop it");

    StringView fn_var = sv_extract_func_ir(ir, "@bc_zero_variant(");
    TEST_ASSERT_TRUE_MESSAGE(sv_contains(fn_var, "ret i8"), "bc_zero_variant must return i8");

    StringView fn_arr16 = sv_extract_func_ir(ir, "@bc_zero_arr16(");
    TEST_ASSERT_TRUE_MESSAGE(sv_contains(fn_arr16, "ret i32"), "bc_zero_arr16 must return i32");

    StringView fn_union = sv_extract_func_ir(ir, "@bc_zero_union(");
    TEST_ASSERT_TRUE_MESSAGE(sv_contains(fn_union, "ret i64"), "bc_zero_union must return i64");

    destroy_compiled_ir(&ci);
}

/* ========================================================================= */
/* 25. AArch64 bool ABI, @import/@export collisions, __ae_trap & runner edge */
/* ========================================================================= */
static void test_ir_bug_aarch64_bool_abi(void) {
    char line[1024];

    /* AAPCS64 (Linux & Windows ARM64) bool must NOT carry zeroext (matches Clang & AAPCS64);
     * assembly must mask to low byte (tst w0, #0xff), not compare all 32 bits (cmp w0, #0). */
    const char *bool_src =
        "@export(\"chk_bool\") func chk_bool(b: bool) cdecl: u32 {\n"
        "    if (b) { return 11u32; }\n"
        "    return 22u32;\n"
        "}\n"
        "@export(\"ret_bool\") func ret_bool(b: bool) cdecl: bool { return !b; }\n";

    const struct {
        SemanticOs os;
        SemanticAbi abi;
        const char *label;
    } kAapcs64[] = {
        {SEMANTIC_OS_LINUX, SEMANTIC_ABI_GNU, "lin-arm64-gnu"},
        {SEMANTIC_OS_LINUX, SEMANTIC_ABI_MUSL, "lin-arm64-musl"},
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ABI_MSVC, "win-arm64-msvc"},
        {SEMANTIC_OS_WINDOWS, SEMANTIC_ABI_GNU, "win-arm64-gnu"},
    };
    for (size_t i = 0; i < sizeof(kAapcs64) / sizeof(kAapcs64[0]); ++i) {
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_ASSEMBLY;
        ir_opts.opt_level = IR_OPT_O2;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(
            bool_src, make_sem_opts(kAapcs64[i].os, SEMANTIC_ARCH_AARCH64, kAapcs64[i].abi, SEMANTIC_BUILD_MODE_RELEASE), ir_opts
        );
        TEST_ASSERT_TRUE_MESSAGE(ci.ir.ok, kAapcs64[i].label);
        TEST_ASSERT_TRUE(sv_extract_line(ci.ir.output.llvm_ir, "@chk_bool(", line, sizeof(line)));
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "zeroext"), line);
        TEST_ASSERT_TRUE(sv_extract_line(ci.ir.output.llvm_ir, "@ret_bool(", line, sizeof(line)));
        TEST_ASSERT_NULL_MESSAGE(strstr(line, "zeroext"), line);
        TEST_ASSERT_TRUE_MESSAGE(sv_contains(ci.ir.output.assembly, "tst\tw0, #0xff") ||
                                 sv_contains(ci.ir.output.assembly, "tst w0, #0xff"),
                                 kAapcs64[i].label);
        destroy_compiled_ir(&ci);
    }
}

static void test_ir_bug_import_export_same_llvm_type(void) {
    char line[1024];

    /* @import declaration preceding local @export definition with SAME LLVM function type
     * but DIFFERENT ABI attributes (byval, signext/zeroext, noreturn). */
    const char *lib_src =
        "@public @import(\"shared_never\") func imp_never() cdecl: never;\n"
        "@public @import(\"shared_byval\") func imp_byval(p: &readonly u8) cdecl;\n"
        "@public @import(\"shared_ext\") func imp_ext(x: u8) cdecl: u8;\n"
        "@public func use_imps(p: &readonly u8): u8 {\n"
        "    imp_byval(p);\n"
        "    return imp_ext(1u8);\n"
        "}\n";
    const char *app_src =
        "struct Big24 { a: u64, b: u64, c: u64 }\n"
        "@export(\"shared_never\") func exp_never() cdecl: never {\n"
        "    core::trap(\"boom\");\n"
        "}\n"
        "@export(\"shared_byval\") func exp_byval(x: Big24) cdecl {\n"
        "    let _v = x.a;\n"
        "}\n"
        "@export(\"shared_ext\") func exp_ext(x: i8) cdecl: i8 {\n"
        "    return x;\n"
        "}\n"
        "@export(\"driver\") func driver(p: &readonly u8) cdecl: u8 {\n"
        "    return lib::use_imps(p);\n"
        "}\n";

    SemanticProjectDepInput lib_deps[1] = {{ae_string_view_from_cstr("core"), 0u}};
    SemanticProjectDepInput app_deps[2] = {
        {ae_string_view_from_cstr("core"), 0u},
        {ae_string_view_from_cstr("lib"), 1u},
    };
    TestUnitSpec lib_u[1] = {{"lib.ae", lib_src, false}};
    TestUnitSpec app_u[1] = {{"main.ae", app_src, false}};
    TestProjectSpec projs[3];
    memset(projs, 0, sizeof(projs));
    projs[0].project_key = "core"; projs[0].is_core = true;
    projs[1].project_key = "lib";  projs[1].deps = lib_deps; projs[1].dep_count = 1; projs[1].units = lib_u; projs[1].unit_count = 1;
    projs[2].project_key = "app";  projs[2].is_entry = true; projs[2].deps = app_deps; projs[2].dep_count = 2; projs[2].units = app_u; projs[2].unit_count = 1;

    IrEmitOptions ir_opts = default_ir_opts();
    ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
    ir_opts.opt_level = IR_OPT_O0;
    ir_opts.verify_module = true;
    ir_opts.emit_entry_wrapper = false;

    CompiledIr ci = compile_projects(
        projs, 3,
        make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG),
        ir_opts
    );
    TEST_ASSERT_TRUE(ci.ir.ok);
    StringView ir = ci.ir.output.llvm_ir;

    TEST_ASSERT_TRUE(sv_extract_line(ir, "define hidden void @shared_byval(", line, sizeof(line)));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, " byval("), line);

    TEST_ASSERT_TRUE(sv_extract_line(ir, "define hidden signext i8 @shared_ext(", line, sizeof(line)));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "signext i8 @shared_ext(i8 signext"), line);
    TEST_ASSERT_NULL_MESSAGE(strstr(line, "zeroext"), line);

    /* Verify local : never definition gets noreturn + cold even after @import declaration */
    TEST_ASSERT_TRUE(sv_extract_line(ir, "define hidden void @shared_never()", line, sizeof(line)));
    const char *attr_ref = strstr(line, "#");
    TEST_ASSERT_NOT_NULL_MESSAGE(attr_ref, line);
    char attr_hdr[32];
    int attr_num = atoi(attr_ref + 1);
    snprintf(attr_hdr, sizeof(attr_hdr), "attributes #%d =", attr_num);
    TEST_ASSERT_TRUE(sv_extract_line(ir, attr_hdr, line, sizeof(line)));
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "noreturn"), line);
    TEST_ASSERT_NOT_NULL_MESSAGE(strstr(line, "cold"), line);

    destroy_compiled_ir(&ci);
}

static void test_ir_bug_trap_import_collision(void) {
    /* User @import("__ae_trap") + emit_trap_runtime = true must NOT create @__ae_trap.1! */
    const char *trap_imp_src =
        "@import(\"__ae_trap\") func user_trap(msg: &readonly u8, len: usize) cdecl: never;\n"
        "@export(\"trigger\") func trigger(a: i32, b: i32) cdecl: i32 {\n"
        "    if (b == 99) { user_trap(@zeroed(&readonly u8), 0u); }\n"
        "    return a / b;\n"
        "}\n";
    IrEmitOptions ir_opts = default_ir_opts();
    ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
    ir_opts.opt_level = IR_OPT_O0;
    ir_opts.verify_module = true;
    ir_opts.emit_entry_wrapper = false;
    ir_opts.emit_trap_runtime = true;

    CompiledIr ci = compile_single_app(
        trap_imp_src,
        make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG),
        ir_opts
    );
    TEST_ASSERT_TRUE(ci.ir.ok);
    StringView ir = ci.ir.output.llvm_ir;
    TEST_ASSERT_FALSE_MESSAGE(sv_contains(ir, "@__ae_trap.1"), "duplicate @__ae_trap.1 emitted!");
    TEST_ASSERT_TRUE_MESSAGE(sv_contains(ir, "define internal void @__ae_trap("), "missing @__ae_trap definition");
    destroy_compiled_ir(&ci);

    /* Also test mismatched @import("__ae_trap") and @import("__ae_test_fail") signature replacement. */
    {
        const char *mismatch_src =
            "@import(\"__ae_trap\") func bad_trap(x: i32) cdecl;\n"
            "@import(\"__ae_test_fail\") func bad_fail(x: i32) cdecl;\n"
            "@test func t_ok() {\n"
            "    if (false) { bad_trap(1); bad_fail(2); }\n"
            "}\n";
        SemanticOptions sem_opts = make_sem_opts(
            SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG
        );
        sem_opts.kind = SEMANTIC_BUILD_KIND_TEST;
        IrEmitOptions ir_opts2 = default_ir_opts();
        ir_opts2.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts2.opt_level = IR_OPT_O0;
        ir_opts2.verify_module = true;
        ir_opts2.emit_entry_wrapper = false;
        ir_opts2.emit_trap_runtime = true;
        ir_opts2.emit_test_runner = true;

        CompiledIr ci2 = compile_single_app(mismatch_src, sem_opts, ir_opts2);
        TEST_ASSERT_TRUE(ci2.ir.ok);
        TEST_ASSERT_FALSE(sv_contains(ci2.ir.output.llvm_ir, "@__ae_trap.1"));
        TEST_ASSERT_FALSE(sv_contains(ci2.ir.output.llvm_ir, "@__ae_test_fail.1"));
        TEST_ASSERT_TRUE(sv_contains(ci2.ir.output.llvm_ir, "define internal void @__ae_trap(ptr"));
        TEST_ASSERT_TRUE(sv_contains(ci2.ir.output.llvm_ir, "define internal void @__ae_test_fail(ptr"));
        destroy_compiled_ir(&ci2);
    }
}

static void test_ir_bug_runner_argv_oob(void) {
    /* Test runner delegates from thin main() into runtime::__ae_rt_test_main,
     * which must check argv[1][0] == '-' and argv[1][1] in {'1','b'} before reading argv[1][2]. */
    const char *t_src = "@test func t1() {}\n";
    SemanticOptions sem_opts = make_sem_opts(
        SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG
    );
    sem_opts.kind = SEMANTIC_BUILD_KIND_TEST;
    sem_opts.debug_info = SEMANTIC_DEBUG_INFO_NONE;
    IrEmitOptions ir_opts = default_ir_opts();
    ir_opts.emit_flags = IR_EMIT_LLVM_IR;
    ir_opts.opt_level = IR_OPT_O0;
    ir_opts.debug_info = IR_DEBUG_INFO_NONE;
    ir_opts.verify_module = true;
    ir_opts.emit_entry_wrapper = false;
    ir_opts.emit_test_runner = true;
    ir_opts.prune_unreachable = true;

    CompiledIr ci = compile_single_app(t_src, sem_opts, ir_opts);
    TEST_ASSERT_TRUE(ci.ir.ok);
    StringView main_fn = sv_extract_func_ir(ci.ir.output.llvm_ir, "define i32 @main(");
    TEST_ASSERT_TRUE_MESSAGE(sv_contains(main_fn, "__ae_rt_test_main"), "main() must call runtime::__ae_rt_test_main");
    StringView rt_main_fn = sv_extract_func_ir(ci.ir.output.llvm_ir, "define internal i32 @_AE_7_runtime_D_17___ae_rt_test_main(");
    TEST_ASSERT_TRUE_MESSAGE(rt_main_fn.length > 0u, "missing runtime::__ae_rt_test_main definition");
    /* Verify byte offset 2 load is gated behind a separate branch after checking byte 1 (49='1', 98='b'). */
    const char *cmp_45 = sv_find(rt_main_fn, ", 45");
    const char *cmp_49 = sv_find(rt_main_fn, ", 49");
    const char *cmp_98 = sv_find(rt_main_fn, ", 98");
    const char *gep_2 = sv_find(rt_main_fn, "getelementptr");
    TEST_ASSERT_NOT_NULL(cmp_45);
    TEST_ASSERT_NOT_NULL(cmp_49);
    TEST_ASSERT_NOT_NULL(cmp_98);
    TEST_ASSERT_NOT_NULL(gep_2);
    TEST_ASSERT_TRUE(cmp_45 < cmp_49 && cmp_49 < cmp_98);
    destroy_compiled_ir(&ci);
}

/* ========================================================================= */
/* 29. Session pruning fast-path, reloc/code models, CPU validation & tools  */
/* ========================================================================= */
static void test_ir_session_reloc_codemodel_and_tools_api(void) {
    /* 1. CPU validation edge cases (whitespace, control chars, >128B name, bad target) */
    {
        char err[256];
        SemanticTarget x64 = {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU};
        SemanticTarget bad_t = {SEMANTIC_OS_MACOS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_DARWIN};
        TEST_ASSERT_FALSE(ae_ir_validate_cpu(x64, AE_STRING_VIEW_LIT("has well"), err, sizeof(err)));
        TEST_ASSERT_FALSE(ae_ir_validate_cpu(x64, AE_STRING_VIEW_LIT("haswell\n"), err, sizeof(err)));
        char long_cpu[200];
        memset(long_cpu, 'a', sizeof(long_cpu) - 1u);
        long_cpu[sizeof(long_cpu) - 1u] = '\0';
        TEST_ASSERT_FALSE(ae_ir_validate_cpu(x64, ae_string_view_from_cstr(long_cpu), err, sizeof(err)));
        TEST_ASSERT_FALSE(ae_ir_validate_cpu(bad_t, (StringView){NULL, 0}, err, sizeof(err)));
    }

    /* 2. IrEmitSession: invalid CPU error diagnostic + split-module unused dep skip_all_decls fast path */
    {
        ensure_real_core_loaded();
        SourceManager *sm = ae_source_manager_create();
        Arena *ast_arena = ae_arena_create();
        Arena *sem_arena = ae_arena_create();
        Arena *err_arena = ae_arena_create();

        const char *unused_src = "@public func never_called(x: i32): i32 { return x + 1; }\n";
        const char *app_src = "@entry func main() { let _x = 1i32; }\n";

        const Source *s_unused = ae_source_manager_add_buffer(sm, "dead/lib.ae", ae_string_view_from_cstr(unused_src));
        const Source *s_app = ae_source_manager_add_buffer(sm, "app/main.ae", ae_string_view_from_cstr(app_src));
        SyntaxParseResult p_unused = ae_syntax_parse(s_unused, ast_arena);
        SyntaxParseResult p_app = ae_syntax_parse(s_app, ast_arena);
        TEST_ASSERT_NOT_NULL(p_unused.program);
        TEST_ASSERT_NOT_NULL(p_app.program);

        SemanticUnitInput u_unused = {s_unused, p_unused.program, AE_STRING_VIEW_LIT("lib.ae"), false};
        SemanticUnitInput u_app = {s_app, p_app.program, AE_STRING_VIEW_LIT("main.ae"), false};
        SemanticProjectDepInput dead_deps[1] = {{AE_STRING_VIEW_LIT("core"), 0u}};
        SemanticProjectDepInput app_deps[2] = {{AE_STRING_VIEW_LIT("core"), 0u}, {AE_STRING_VIEW_LIT("dead"), 1u}};

        SemanticProjectInput projs[3];
        memset(projs, 0, sizeof(projs));
        projs[0].project_id = 0u; projs[0].project_key = AE_STRING_VIEW_LIT("core"); projs[0].is_core = true; projs[0].units = g_real_core_units;
        projs[1].project_id = 1u; projs[1].project_key = AE_STRING_VIEW_LIT("dead"); projs[1].dependencies = ae_semantic_proj_dep_slice_make(dead_deps, 1); projs[1].units = ae_semantic_unit_input_slice_make(&u_unused, 1);
        projs[2].project_id = 2u; projs[2].project_key = AE_STRING_VIEW_LIT("app");  projs[2].is_entry = true; projs[2].dependencies = ae_semantic_proj_dep_slice_make(app_deps, 2); projs[2].units = ae_semantic_unit_input_slice_make(&u_app, 1);

        SemanticInput sin = {ae_semantic_proj_input_slice_make(projs, 3)};
        SemanticOptions sopts = make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG);
        SemanticAnalyzeResult sr = ae_semantic_analyze(&sin, &sopts, sem_arena);
        TEST_ASSERT_NOT_NULL(sr.program);

        /* Bad CPU -> session_create returns NULL with diagnostic */
        IrSessionOptions bad_so;
        memset(&bad_so, 0, sizeof(bad_so));
        bad_so.cpu = AE_STRING_VIEW_LIT("invalid-cpu-999");
        DiagnosticSlice diags = {NULL, 0};
        TEST_ASSERT_NULL(ae_ir_session_create(sr.program, &bad_so, err_arena, &diags));
        TEST_ASSERT_EQUAL_UINT32(1u, (uint32_t)diags.count);
        TEST_ASSERT_EQUAL_UINT32((uint32_t)IR_ERROR_TARGET_MACHINE_FAILED, diags.data[0].code);

        /* Pruned session: dead dep module (project 1) hits skip_all_decls fast path -> emits empty valid object */
        IrSessionOptions ok_so;
        memset(&ok_so, 0, sizeof(ok_so));
        ok_so.prune_unreachable = true;
        ok_so.emit_entry_wrapper_any = true;
        IrEmitSession *sess = ae_ir_session_create(sr.program, &ok_so, err_arena, &diags);
        TEST_ASSERT_NOT_NULL(sess);
        TEST_ASSERT_NOT_NULL(ae_ir_session_fn_reachable(sess));
        TEST_ASSERT_NOT_NULL(ae_ir_session_global_reachable(sess));

        Arena *out_arena = ae_arena_create();
        IrEmitOptions dead_opts = default_ir_opts();
        dead_opts.emit_project_id = 1u;
        dead_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        dead_opts.prune_unreachable = true;
        dead_opts.emit_entry_wrapper = false;
        dead_opts.emit_trap_runtime = false;
        IrEmitResult r_dead = ae_ir_session_emit(sess, &dead_opts, out_arena);
        TEST_ASSERT_TRUE(r_dead.ok);
        TEST_ASSERT_TRUE(r_dead.output.object.count > 0u);
        TEST_ASSERT_FALSE(sv_contains(r_dead.output.llvm_ir, "never_called"));
        TEST_ASSERT_FALSE(sv_contains(r_dead.output.llvm_ir, "!DICompileUnit"));

        IrEmitOptions app_opts = default_ir_opts();
        app_opts.emit_project_id = 2u;
        app_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        app_opts.prune_unreachable = true;
        app_opts.emit_entry_wrapper = true;
        app_opts.emit_trap_runtime = false;
        IrEmitResult r_app = ae_ir_session_emit(sess, &app_opts, out_arena);
        TEST_ASSERT_TRUE(r_app.ok);
        TEST_ASSERT_TRUE(sv_contains(r_app.output.llvm_ir, "define i32 @main("));

        ae_arena_destroy(out_arena);
        ae_ir_session_destroy(sess);
        ae_arena_destroy(err_arena);
        ae_arena_destroy(sem_arena);
        ae_arena_destroy(ast_arena);
        ae_source_manager_destroy(sm);
    }

    /* 3. Reloc modes & Code models on linux-x86_64-gnu */
    {
        const char *m_src =
            "@const let G: &readonly u64 = var 123u64;\n"
            "@export(\"get_g\") func get_g() cdecl: u64 { return *G; }\n";
        const IrRelocMode kRelocs[2] = {IR_RELOC_STATIC, IR_RELOC_PIC};
        const IrCodeModel kModels[3] = {IR_CODE_MODEL_SMALL, IR_CODE_MODEL_MEDIUM, IR_CODE_MODEL_LARGE};
        for (size_t r = 0; r < 2; ++r) {
            for (size_t m = 0; m < 3; ++m) {
                IrEmitOptions opts = default_ir_opts();
                opts.emit_flags = IR_EMIT_OBJECT;
                opts.reloc_mode = kRelocs[r];
                opts.code_model = kModels[m];
                opts.emit_entry_wrapper = false;
                CompiledIr ci = compile_single_app(
                    m_src,
                    make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE),
                    opts
                );
                TEST_ASSERT_TRUE(ci.ir.ok);
                TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
                destroy_compiled_ir(&ci);
            }
        }
    }

    /* 4. Embedded tools API error handling (works identically in both static & dynamic LLVM builds) */
    {
        char err[256];
        TEST_ASSERT_FALSE(ae_ir_write_archive(IR_ARCHIVE_GNU, NULL, NULL, 0, err, sizeof(err)));
        TEST_ASSERT_FALSE(ae_ir_create_coff_import_lib(IR_COFF_MACHINE_AMD64, false, NULL, NULL, err, sizeof(err)));
        Arena *a = ae_arena_create();
        char *out = NULL;
        size_t out_len = 0u;
        if (!ae_ir_has_embedded_lld()) {
            TEST_ASSERT_FALSE(ae_ir_lld_link(IR_LLD_ELF, NULL, 0, a, &out, &out_len));
            TEST_ASSERT_NOT_NULL(out);
            TEST_ASSERT_TRUE(out_len > 0u);
        }
        ae_arena_destroy(a);
    }
}

static void test_ir_variant_match_switch_and_lifetimes(void) {
    const char *src =
        "struct Big32 { a: u64, b: u64, c: u64, d: u64 }\n"
        "variant Packet: u8 { Empty, Small: u32, Big: Big32, Ping, Pong }\n"
        "func make_packet(k: u32): Packet {\n"
        "    if (k == 1_u32) { return Packet::Small{ 42_u32 }; }\n"
        "    if (k == 2_u32) { return Packet::Big{ Big32{ a = 1_u64, b = 2_u64, c = 3_u64, d = 4_u64 } }; }\n"
        "    return Packet::Empty;\n"
        "}\n"
        "@export(\"match_exhaustive\") func match_exhaustive(k: u32) cdecl: u64 {\n"
        "    match (make_packet(k))\n"
        "    ::Big as bp {\n"
        "        return bp.a + bp.b + bp.c + bp.d;\n"
        "    }\n"
        "    ::Small as n {\n"
        "        return @itoi(u64, n);\n"
        "    }\n"
        "    ::Ping, ::Pong {\n"
        "        return 7_u64;\n"
        "    }\n"
        "    ::Empty {\n"
        "        return 0_u64;\n"
        "    }\n"
        "}\n"
        "@export(\"match_else_loop\") func match_else_loop(k: u32) cdecl: u64 {\n"
        "    let sum = var 0_u64;\n"
        "    let i = var 0_u32;\n"
        "    while (*i < 3_u32) {\n"
        "        set i = *i + 1_u32;\n"
        "        match (make_packet(k))\n"
        "        ::Big as bp {\n"
        "            defer set sum = *sum + bp.d;\n"
        "            set sum = *sum + bp.a;\n"
        "            break;\n"
        "        }\n"
        "        else {\n"
        "            set sum = *sum + 1_u64;\n"
        "        }\n"
        "    }\n"
        "    return *sum;\n"
        "}\n"
        "@export(\"match_ref_mutate\") func match_ref_mutate(p: &Packet, ro: &readonly Packet) cdecl: u64 {\n"
        "    let acc = var 0_u64;\n"
        "    match (p)\n"
        "    ::Big as bp {\n"
        "        set bp.a = *bp.a + 1_u64;\n"
        "        set acc = *acc + *bp.a;\n"
        "    }\n"
        "    ::Small as sp {\n"
        "        set sp = *sp + 1_u32;\n"
        "        set acc = *acc + @itoi(u64, *sp);\n"
        "    }\n"
        "    else {}\n"
        "    match (ro)\n"
        "    ::Big as bp {\n"
        "        set acc = *acc + *bp.d;\n"
        "    }\n"
        "    else {}\n"
        "    set p = Packet::Empty;\n"
        "    set p = Packet::Big{ @uninit(Big32) };\n"
        "    return *acc;\n"
        "}\n";

    /* O0 IR check with debug info (DWARF on Linux + CodeView on Windows) & O2 optimization */
    for (int t = 0; t < 2; ++t) {
        SemanticOptions sem = (t == 0)
            ? make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG)
            : make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_RELEASE);
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.opt_level = (t == 0) ? IR_OPT_O0 : IR_OPT_O2;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(src, sem, ir_opts);
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
        if (t == 0) {
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "switch i8 "));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "match.unreach"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "match.else"));
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "name: \"bp\""));
            StringView mr_fn = sv_extract_func_ir(ci.ir.output.llvm_ir, "@match_ref_mutate(");
            TEST_ASSERT_TRUE(sv_contains(mr_fn, "null.trap"));
            TEST_ASSERT_TRUE(sv_contains(mr_fn, "getelementptr inbounds i8, ptr"));
            TEST_ASSERT_FALSE_MESSAGE(sv_contains(mr_fn, "llvm.memcpy"), "ref match and tag-only set must not copy whole variant");
        }
        destroy_compiled_ir(&ci);
    }
}

static void test_ir_storage_var_uninit_and_filled(void) {
    const char *src =
        "struct PartialPath { buf: Array$[u8, 1024u], len: usize }\n"
        "struct Big24 { a: u64, b: u64, c: u64 }\n"
        "@const let CONST_LUT: &readonly Array$[u32, 16u] = var @filled(Array$[u32, 16u], 0x1234_5678_u32);\n"
        "@const let ZERO_LUT: &readonly Array$[u8, 4096u] = var @filled(Array$[u8, 4096u], 0_u8);\n"
        "@static let CALLS: &u32 = var 0_u32;\n"
        "func make_big_once(): Big24 {\n"
        "    set CALLS = *CALLS + 1_u32;\n"
        "    return Big24{ a = 1_u64, b = 2_u64, c = 3_u64 };\n"
        "}\n"
        "@export(\"ir_partial_uninit\") func ir_partial_uninit() cdecl: usize {\n"
        "    let p = var PartialPath{ buf = @uninit(Array$[u8, 1024u]), len = 5u };\n"
        "    set p.buf[0u] = b'A';\n"
        "    return *(p.len);\n"
        "}\n"
        "@export(\"ir_filled_u8\") func ir_filled_u8(b: u8) cdecl: u8 {\n"
        "    let a = var @filled(Array$[u8, 256u], b);\n"
        "    return (*a)[123u];\n"
        "}\n"
        "@export(\"ir_filled_loop\") func ir_filled_loop(v: u32) cdecl: u32 {\n"
        "    let a = var @filled(Array$[u32, 32u], v);\n"
        "    let small = @filled(Array$[u32, 4u], v);\n"
        "    let bigs = var @filled(Array$[Big24, 12u], make_big_once());\n"
        "    return (*a)[31u] + small[3u] + @itoi(u32, (*bigs)[11u].c) + (*CONST_LUT)[7u] + @itoi(u32, (*ZERO_LUT)[0u]);\n"
        "}\n"
        "@export(\"ir_uninit_scalar\") func ir_uninit_scalar() cdecl: i32 {\n"
        "    let x = @uninit(i32);\n"
        "    return x;\n"
        "}\n";

    for (int t = 0; t < 2; ++t) {
        SemanticOptions sem = (t == 0)
            ? make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG)
            : make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_RELEASE);
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.opt_level = (t == 0) ? IR_OPT_O0 : IR_OPT_O2;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(src, sem, ir_opts);
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
        if (t == 0) {
            /* Partial struct @uninit(Array$[u8, 1024u]) must NOT emit memset/memcpy for buf */
            StringView fn_partial = sv_extract_func_ir(ci.ir.output.llvm_ir, "define hidden i64 @ir_partial_uninit(");
            TEST_ASSERT_FALSE(sv_contains(fn_partial, "llvm.memset"));
            TEST_ASSERT_FALSE(sv_contains(fn_partial, "llvm.memcpy"));
            /* 1-byte @filled(Array$[u8, 256u], b) lowers to llvm.memset */
            StringView fn_u8 = sv_extract_func_ir(ci.ir.output.llvm_ir, "define hidden zeroext i8 @ir_filled_u8(");
            TEST_ASSERT_TRUE(sv_contains(fn_u8, "llvm.memset"));
            /* Large non-byte @filled lowers to counted fill.loop */
            StringView fn_loop = sv_extract_func_ir(ci.ir.output.llvm_ir, "define hidden i32 @ir_filled_loop(");
            TEST_ASSERT_TRUE(sv_contains(fn_loop, "fill.loop"));
            /* Scalar @uninit(i32) lowers to poison */
            StringView fn_uninit = sv_extract_func_ir(ci.ir.output.llvm_ir, "define hidden i32 @ir_uninit_scalar(");
            TEST_ASSERT_TRUE(sv_contains(fn_uninit, "ret i32 poison"));
            /* All-zero scalar @filled global uses zeroinitializer */
            TEST_ASSERT_TRUE(sv_contains(ci.ir.output.llvm_ir, "[4096 x i8] zeroinitializer"));
        }
        destroy_compiled_ir(&ci);
    }
}

static void test_ir_receiver_method_call(void) {
    const char *src =
        "struct Acc { val: i32 }\n"
        "func Acc::add_val(a: Acc, d: i32): Acc { return Acc{ val = a.val + d }; }\n"
        "func Acc::read(a: &readonly Acc): i32 { return *(a.val); }\n"
        "func Acc::slot(a: &Acc): &i32 { return a.val; }\n"
        "func Acc::bump(a: &Acc, d: i32) { set a.val = *(a.val) + d; }\n"
        "func Acc::equal(a: Acc, b: Acc): bool { return a.val == b.val; }\n"
        "func Acc::with_delta$[U](a: &readonly Acc, d: U): U require U::add(U, U): U {\n"
        "    let _cur = *(a.val);\n"
        "    return d->add(d);\n"
        "}\n"
        "func eq_via_method$[T](x: T, y: T): bool require T::equal(T, T): bool {\n"
        "    return x->equal(y);\n"
        "}\n"
        "@export(\"ir_method_chain\") func ir_method_chain(x: i32) cdecl: i32 {\n"
        "    let a = var Acc{ val = x }->add_val(5)->add_val(7);\n"
        "    defer a->bump(1);\n"
        "    set a->slot() = a->read() + 3;\n"
        "    let extra = a->with_delta$[i32](2);\n"
        "    if (eq_via_method$[Acc](*a, *a)) {\n"
        "        return a->read() + extra;\n"
        "    }\n"
        "    return 0;\n"
        "}\n";

    for (int t = 0; t < 2; ++t) {
        SemanticOptions sem = (t == 0)
            ? make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG)
            : make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_RELEASE);
        IrEmitOptions ir_opts = default_ir_opts();
        ir_opts.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
        ir_opts.opt_level = (t == 0) ? IR_OPT_O0 : IR_OPT_O2;
        ir_opts.verify_module = true;
        ir_opts.emit_entry_wrapper = false;

        CompiledIr ci = compile_single_app(src, sem, ir_opts);
        TEST_ASSERT_TRUE(ci.ir.ok);
        TEST_ASSERT_TRUE(ci.ir.output.object.count > 0u);
        destroy_compiled_ir(&ci);
    }
}

static void test_ir_cold_trap_branch_weights(void) {
    const char *src =
        "@export(\"idx_div_guard\")\n"
        "func idx_div_guard(arr: &readonly core::Array$[i32, 4u], idx: usize, d: i32) cdecl: i32 {\n"
        "    if (d < 0_i32) {\n"
        "        trap(\"negative divisor\");\n"
        "    }\n"
        "    return *arr[idx] / d;\n"
        "}\n";

    /* Unoptimized IR must carry !prof branch_weights on bounds, div, and guard traps */
    IrEmitOptions dbg = default_ir_opts();
    dbg.emit_flags = IR_EMIT_LLVM_IR;
    dbg.opt_level = IR_OPT_O0;
    dbg.verify_module = true;
    dbg.emit_entry_wrapper = false;

    CompiledIr ci0 = compile_single_app(
        src,
        make_sem_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_RELEASE),
        dbg
    );
    TEST_ASSERT_TRUE(ci0.ir.ok);
    TEST_ASSERT_TRUE(sv_contains(ci0.ir.output.llvm_ir, "!\"branch_weights\""));
    TEST_ASSERT_TRUE(sv_contains(ci0.ir.output.llvm_ir, "!prof"));
    destroy_compiled_ir(&ci0);

    /* Release + IR_OPT_DEFAULT (O2) compiles and verifies cleanly */
    IrEmitOptions rel = default_ir_opts();
    rel.emit_flags = IR_EMIT_LLVM_IR | IR_EMIT_OBJECT;
    rel.opt_level = IR_OPT_DEFAULT;
    rel.verify_module = true;
    rel.emit_entry_wrapper = false;

    CompiledIr ci3 = compile_single_app(
        src,
        make_sem_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_RELEASE),
        rel
    );
    TEST_ASSERT_TRUE(ci3.ir.ok);
    TEST_ASSERT_TRUE(ci3.ir.output.object.count > 0u);
    destroy_compiled_ir(&ci3);
}

int main(int argc, char **argv) {
    g_exe_path = (argc > 0) ? argv[0] : "test_ae_ir";
    if (argc == 3 && strcmp(argv[1], "--death") == 0) {
        return exec_death_case(argv[2]);
    }

    UNITY_BEGIN();
    RUN_TEST(test_ir_api_01_header_and_preconditions);
    RUN_TEST(test_ir_type_01_five_targets_and_layouts);
    RUN_TEST(test_ir_abi_01_four_c_abis_signatures);
    RUN_TEST(test_ir_abi_03_cross_target_regressions);
    RUN_TEST(test_ir_op_01_arithmetic_shifts_floats_casts);
    RUN_TEST(test_ir_safety_01_debug_vs_release_and_zeroed);
    RUN_TEST(test_ir_ctrl_01_eval_order_defer_never_entry);
    RUN_TEST(test_ir_ffi_01_linkage_visibility_dynamic_split_globals);
    RUN_TEST(test_ir_intrinsic_01_all_21_intrinsics_and_full_core);
    RUN_TEST(test_ir_perf_01_large_agg_no_fca_blowup);
    RUN_TEST(test_ir_runtime_01_embedded_trap_all_targets);
    RUN_TEST(test_ir_test_runner_01_all_targets);
    RUN_TEST(test_ir_prune_unreachable_01);
    RUN_TEST(test_ir_simd_and_cpu_profiles);
    RUN_TEST(test_ir_variant_layout_and_nrvo);
    RUN_TEST(test_ir_attrs_lifetime_simd_cast_and_fastcc);
    RUN_TEST(test_ir_session_split_module_bit_identical);
    RUN_TEST(test_ir_debug_info_dwarf_and_codeview);
    RUN_TEST(test_ir_cold_noinline_and_target_feature);
    RUN_TEST(test_ir_stress_all_simd_widths_and_casts);
    RUN_TEST(test_ir_stress_atomics_memory_and_mulhi_all_targets);
    RUN_TEST(test_ir_stress_globals_reloc_layouts_and_overalign);
    RUN_TEST(test_ir_stress_control_flow_lifetimes_and_debug_opt);
    RUN_TEST(test_ir_bug_aarch64_bool_abi);
    RUN_TEST(test_ir_bug_import_export_same_llvm_type);
    RUN_TEST(test_ir_bug_trap_import_collision);
    RUN_TEST(test_ir_bug_runner_argv_oob);
    RUN_TEST(test_ir_stress_bitcast_zeroed_and_edge_casts);
    RUN_TEST(test_ir_session_reloc_codemodel_and_tools_api);
    RUN_TEST(test_ir_variant_match_switch_and_lifetimes);
    RUN_TEST(test_ir_storage_var_uninit_and_filled);
    RUN_TEST(test_ir_receiver_method_call);
    RUN_TEST(test_ir_cold_trap_branch_weights);
    int rc = UNITY_END();
    destroy_real_core();
    return rc;
}
