#include <ae/semantic/semantic.h>
#include <ae/semantic/semantic.h>

#include <ae/common/memory.h>
#include <ae/common/source.h>
#include <ae/syntax/syntax.h>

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

static const char *g_exe_path = NULL;
static SourceManager *g_core_sm = NULL;
static Arena *g_core_ast_arena = NULL;
static SemanticUnitInputSlice g_real_core_units = {NULL, 0};
static bool g_real_core_loaded = false;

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
void tearDown(void) { fflush(stdout); }

/* Sentinel source pointer: instructs run_projects to splice in the 23 real core/src units */
static const char *const kMinimalCoreSource = "__USE_REAL_CORE__";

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
} TestProjectSpec;

static SemanticOptions make_opts(
    SemanticOs os,
    SemanticArch arch,
    SemanticAbi abi,
    SemanticBuildMode mode,
    SemanticBuildKind kind
) {
    SemanticOptions o;
    memset(&o, 0, sizeof(o));
    o.target.os = os;
    o.target.arch = arch;
    o.target.abi = abi;
    o.mode = mode;
    o.kind = kind;
    return o;
}

static SemanticOptions default_opts(void) {
    return make_opts(
        SEMANTIC_OS_LINUX,
        SEMANTIC_ARCH_X86_64,
        SEMANTIC_ABI_GNU,
        SEMANTIC_BUILD_MODE_DEBUG,
        SEMANTIC_BUILD_KIND_NORMAL
    );
}

static size_t g_vpath_seq = 0;

static SemanticAnalyzeResult run_projects(
    SourceManager *sm,
    Arena *ast_arena,
    Arena *out_arena,
    const TestProjectSpec *specs,
    size_t project_count,
    SemanticOptions opts
) {
    SemanticProjectInput *projs = (SemanticProjectInput *)ae_arena_calloc(
        ast_arena, project_count, sizeof(SemanticProjectInput)
    );
    for (size_t p = 0; p < project_count; ++p) {
        projs[p].project_id = (uint32_t)p;
        projs[p].project_key = ae_string_view_from_cstr(specs[p].project_key);
        projs[p].is_core = specs[p].is_core;
        projs[p].is_entry = specs[p].is_entry;
        projs[p].dependencies = ae_semantic_proj_dep_slice_make(specs[p].deps, specs[p].dep_count);
        projs[p].embeds = ae_semantic_embed_input_slice_make(specs[p].embeds, specs[p].embed_count);
        projs[p].libraries = ae_semantic_lib_input_slice_make(specs[p].libs, specs[p].lib_count);

        size_t total_units = 0;
        for (size_t u = 0; u < specs[p].unit_count; ++u) {
            if (specs[p].is_core && specs[p].units[u].code == kMinimalCoreSource) {
                ensure_real_core_loaded();
                total_units += g_real_core_units.count;
            } else {
                total_units += 1;
            }
        }
        SemanticUnitInput *units = NULL;
        if (total_units > 0) {
            units = (SemanticUnitInput *)ae_arena_calloc(
                ast_arena, total_units, sizeof(SemanticUnitInput)
            );
        }
        size_t out_u = 0;
        for (size_t u = 0; u < specs[p].unit_count; ++u) {
            if (specs[p].is_core && specs[p].units[u].code == kMinimalCoreSource) {
                for (size_t c = 0; c < g_real_core_units.count; ++c) {
                    units[out_u++] = g_real_core_units.data[c];
                }
                continue;
            }
            char vpath[256];
            snprintf(vpath, sizeof(vpath), "run%zu/%s/%s", g_vpath_seq++, specs[p].project_key, specs[p].units[u].rel_path);
            const Source *src = ae_source_manager_add_buffer(
                sm, vpath, ae_string_view_from_cstr(specs[p].units[u].code)
            );
            TEST_ASSERT_NOT_NULL(src);
            SyntaxParseResult pr = ae_syntax_parse(src, ast_arena);
            if (pr.program == NULL) {
                char msg[512];
                snprintf(
                    msg, sizeof(msg), "syntax error in %s: code=%u at %zu..%zu",
                    vpath,
                    pr.diagnostics.count > 0 ? (unsigned)pr.diagnostics.data[0].code : 0u,
                    pr.diagnostics.count > 0 ? pr.diagnostics.data[0].span.begin : 0u,
                    pr.diagnostics.count > 0 ? pr.diagnostics.data[0].span.end : 0u
                );
                TEST_FAIL_MESSAGE(msg);
            }
            units[out_u].source = src;
            units[out_u].ast = pr.program;
            units[out_u].rel_path = ae_string_view_from_cstr(specs[p].units[u].rel_path);
            units[out_u].is_test_unit = specs[p].units[u].is_test_unit;
            out_u += 1;
        }
        projs[p].units = ae_semantic_unit_input_slice_make(units, total_units);
    }

    SemanticInput input;
    input.projects = ae_semantic_proj_input_slice_make(projs, project_count);
    return ae_semantic_analyze(&input, &opts, out_arena);
}

static SemanticAnalyzeResult run_single_app(
    SourceManager *sm,
    Arena *ast_arena,
    Arena *out_arena,
    const char *app_code,
    SemanticOptions opts
) {
    TestUnitSpec core_units[1] = {{"core.ae", kMinimalCoreSource, false}};
    TestUnitSpec app_units[1] = {{"main.ae", app_code, false}};
    TestProjectSpec projs[2];
    memset(projs, 0, sizeof(projs));
    projs[0].project_key = "core";
    projs[0].is_core = true;
    projs[0].units = core_units;
    projs[0].unit_count = 1;

    projs[1].project_key = "app";
    projs[1].is_entry = true;
    projs[1].units = app_units;
    projs[1].unit_count = 1;

    return run_projects(sm, ast_arena, out_arena, projs, 2, opts);
}

static bool has_diag(SemanticAnalyzeResult r, SemanticDiagnosticCode code, DiagnosticSeverity sev) {
    for (size_t i = 0; i < r.diagnostics.count; ++i) {
        const Diagnostic *d = &r.diagnostics.data[i];
        if (d->stage == DIAGNOSTIC_STAGE_SEMANTIC &&
            d->severity == sev &&
            d->code == (DiagnosticCode)code) {
            return true;
        }
    }
    return false;
}

static void assert_ok_res(SemanticAnalyzeResult r, const char *label) {
    if (r.program == NULL) {
        char buf[1024];
        size_t pos = (size_t)snprintf(buf, sizeof(buf), "[%s] expected OK but got %zu diags:", label, r.diagnostics.count);
        for (size_t i = 0; i < r.diagnostics.count && i < 6 && pos + 64 < sizeof(buf); ++i) {
            const Diagnostic *d = &r.diagnostics.data[i];
            pos += (size_t)snprintf(
                buf + pos, sizeof(buf) - pos, " [sev=%d code=%u span=%zu..%zu %.*s]",
                (int)d->severity, (unsigned)d->code, d->span.begin, d->span.end,
                (int)d->message.length, d->message.data ? (const char *)d->message.data : ""
            );
        }
        TEST_FAIL_MESSAGE(buf);
    }
    for (size_t i = 0; i < r.diagnostics.count; ++i) {
        TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(DIAGNOSTIC_SEVERITY_ERROR, r.diagnostics.data[i].severity, label);
    }
}

static void assert_err_res(SemanticAnalyzeResult r, SemanticDiagnosticCode code, const char *label) {
    TEST_ASSERT_NULL_MESSAGE(r.program, label);
    if (!has_diag(r, code, DIAGNOSTIC_SEVERITY_ERROR)) {
        char buf[1024];
        size_t pos = (size_t)snprintf(buf, sizeof(buf), "[%s] expected error %u, got:", label, (unsigned)code);
        for (size_t i = 0; i < r.diagnostics.count && i < 6 && pos + 48 < sizeof(buf); ++i) {
            pos += (size_t)snprintf(
                buf + pos, sizeof(buf) - pos, " (sev=%d code=%u)",
                (int)r.diagnostics.data[i].severity, (unsigned)r.diagnostics.data[i].code
            );
        }
        TEST_FAIL_MESSAGE(buf);
    }
}

static const SemanticType *find_type_by_name(const SemanticProgram *prog, const char *name) {
    StringView target = ae_string_view_from_cstr(name);
    for (size_t i = 0; i < prog->types.count; ++i) {
        if (ae_string_view_equal(prog->types.data[i].debug_name, target)) {
            return &prog->types.data[i];
        }
    }
    return NULL;
}

static const SemanticFunction *find_func_by_qname(const SemanticProgram *prog, const char *qname) {
    StringView target = ae_string_view_from_cstr(qname);
    for (size_t i = 0; i < prog->functions.count; ++i) {
        if (ae_string_view_equal(prog->functions.data[i].qualified_name, target)) {
            return &prog->functions.data[i];
        }
    }
    return NULL;
}

static const SemanticGlobal *find_global_by_dname(const SemanticProgram *prog, const char *dname) {
    StringView target = ae_string_view_from_cstr(dname);
    for (size_t i = 0; i < prog->globals.count; ++i) {
        if (ae_string_view_equal(prog->globals.data[i].debug_name, target)) {
            return &prog->globals.data[i];
        }
    }
    return NULL;
}

/* ========================================================================= */
/* SEMANTIC-API-02 death test runner                                         */
/* ========================================================================= */
static int run_death_case(const char *name) {
#ifdef _WIN32
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    SourceManager *sm = ae_source_manager_create();
    Arena *ast_arena = ae_arena_create();
    Arena *out_arena = ae_arena_create();
    SemanticOptions opts = default_opts();

    const Source *csrc = ae_source_manager_add_buffer(sm, "core.ae", AE_STRING_VIEW_LIT("struct Dummy;\n"));
    SyntaxParseResult cpr = ae_syntax_parse(csrc, ast_arena);
    SemanticUnitInput cunit = {csrc, cpr.program, AE_STRING_VIEW_LIT("core.ae"), false};

    SemanticProjectInput p0;
    memset(&p0, 0, sizeof(p0));
    p0.project_id = 0;
    p0.project_key = AE_STRING_VIEW_LIT("core");
    p0.is_core = true;
    p0.is_entry = true;
    p0.units = ae_semantic_unit_input_slice_make(&cunit, 1);

    SemanticInput valid_in;
    valid_in.projects = ae_semantic_proj_input_slice_make(&p0, 1);

    if (strcmp(name, "null_input") == 0) {
        (void)ae_semantic_analyze(NULL, &opts, out_arena);
    } else if (strcmp(name, "null_options") == 0) {
        (void)ae_semantic_analyze(&valid_in, NULL, out_arena);
    } else if (strcmp(name, "null_arena") == 0) {
        (void)ae_semantic_analyze(&valid_in, &opts, NULL);
    } else if (strcmp(name, "empty_projects") == 0) {
        SemanticInput bad = {{NULL, 0}};
        (void)ae_semantic_analyze(&bad, &opts, out_arena);
    } else if (strcmp(name, "bad_triple") == 0) {
        SemanticOptions bo = make_opts(SEMANTIC_OS_MACOS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_NORMAL);
        (void)ae_semantic_analyze(&valid_in, &bo, out_arena);
    } else if (strcmp(name, "missing_core") == 0) {
        p0.is_core = false;
        (void)ae_semantic_analyze(&valid_in, &opts, out_arena);
    } else if (strcmp(name, "missing_entry") == 0) {
        p0.is_entry = false;
        (void)ae_semantic_analyze(&valid_in, &opts, out_arena);
    } else if (strcmp(name, "bad_project_id") == 0) {
        p0.project_id = 5;
        (void)ae_semantic_analyze(&valid_in, &opts, out_arena);
    } else if (strcmp(name, "test_unit_normal") == 0) {
        cunit.is_test_unit = true;
        (void)ae_semantic_analyze(&valid_in, &opts, out_arena);
    } else if (strcmp(name, "empty_lib_key") == 0) {
        SemanticLibraryInput bad_lib = {{NULL, 0}, SEMANTIC_LIBRARY_STATIC};
        p0.libraries = ae_semantic_lib_input_slice_make(&bad_lib, 1);
        (void)ae_semantic_analyze(&valid_in, &opts, out_arena);
    } else if (strcmp(name, "dup_embed_key") == 0) {
        SemanticEmbedInput embs[2] = {
            {AE_STRING_VIEW_LIT("k"), {NULL, 0}},
            {AE_STRING_VIEW_LIT("k"), {NULL, 0}},
        };
        p0.embeds = ae_semantic_embed_input_slice_make(embs, 2);
        (void)ae_semantic_analyze(&valid_in, &opts, out_arena);
    } else if (strcmp(name, "dep_cycle") == 0) {
        SemanticProjectInput arr[3];
        memset(arr, 0, sizeof(arr));
        arr[0] = p0;
        arr[0].is_entry = false;
        SemanticProjectDepInput d1 = {AE_STRING_VIEW_LIT("b"), 2};
        SemanticProjectDepInput d2 = {AE_STRING_VIEW_LIT("a"), 1};
        arr[1].project_id = 1;
        arr[1].project_key = AE_STRING_VIEW_LIT("a");
        arr[1].dependencies = ae_semantic_proj_dep_slice_make(&d1, 1);
        arr[2].project_id = 2;
        arr[2].project_key = AE_STRING_VIEW_LIT("b");
        arr[2].is_entry = true;
        arr[2].dependencies = ae_semantic_proj_dep_slice_make(&d2, 1);
        SemanticInput cyc = {ae_semantic_proj_input_slice_make(arr, 3)};
        (void)ae_semantic_analyze(&cyc, &opts, out_arena);
    }

    ae_arena_destroy(out_arena);
    ae_arena_destroy(ast_arena);
    ae_source_manager_destroy(sm);
    return 0;
}

static void assert_aborts(const char *case_name) {
#ifdef _WIN32
    char cmd[1024];
    int n = snprintf(cmd, sizeof(cmd), "\"%s\" --death %s", g_exe_path, case_name);
    TEST_ASSERT_TRUE(n > 0 && (size_t)n < sizeof(cmd));

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);

    BOOL ok = CreateProcessA(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi);
    TEST_ASSERT_TRUE_MESSAGE(ok, case_name);
    WaitForSingleObject(pi.hProcess, 10000);
    DWORD exit_code = 0;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    TEST_ASSERT_NOT_EQUAL_UINT32_MESSAGE(0u, (uint32_t)exit_code, case_name);
#else
    pid_t pid = fork();
    TEST_ASSERT_TRUE(pid >= 0);
    if (pid == 0) _exit(run_death_case(case_name));
    int status = 0;
    TEST_ASSERT_EQUAL_INT(pid, waitpid(pid, &status, 0));
    TEST_ASSERT_TRUE_MESSAGE(WIFSIGNALED(status) || WEXITSTATUS(status) != 0, case_name);
#endif
}

/* ========================================================================= */
/* 1. SEMANTIC-API-01 & SEMANTIC-API-02                                      */
/* ========================================================================= */
static void test_semantic_api_01_header_and_isolation(void) {
    SemanticAnalyzeResult (*fn)(const SemanticInput *, const SemanticOptions *, Arena *) = ae_semantic_analyze;
    TEST_ASSERT_NOT_NULL(fn);
    SemanticTypeIdSlice empty = ae_semantic_type_id_slice_make(NULL, 0);
    TEST_ASSERT_TRUE(ae_semantic_type_id_slice_is_empty(empty));
}

static void test_semantic_api_02_preconditions_death(void) {
    assert_aborts("null_input");
    assert_aborts("null_options");
    assert_aborts("null_arena");
    assert_aborts("empty_projects");
    assert_aborts("bad_triple");
    assert_aborts("missing_core");
    assert_aborts("missing_entry");
    assert_aborts("bad_project_id");
    assert_aborts("test_unit_normal");
    assert_aborts("empty_lib_key");
    assert_aborts("dup_embed_key");
    assert_aborts("dep_cycle");
}

/* ========================================================================= */
/* 2. SEMANTIC-NS-01 & SEMANTIC-NS-02                                        */
/* ========================================================================= */
static void test_semantic_ns_01_namespaces_core_mount_visibility(void) {
    /* Core has a private subns "secret" (NOT mounted) and public subns "pubns" (mounted).
       Dep2 exposes HiddenType; Dep1 returns HiddenType value & exposes Wrap with @internal HiddenType.
       App depends ONLY on Dep1:
       - App can use Dep1's own types even if they hold @internal Dep2 fields;
       - App CANNOT call d1::get() returning Dep2::HiddenType without directly depending on Dep2 (109);
       - App CANNOT call @internal func in Dep1 (103) or name d2::HiddenType (102). */
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    TestUnitSpec core_u[3] = {
        {"core.ae", kMinimalCoreSource, false},
        {"secret/priv.ae", "let PRIV_CORE: i32 = 1;\n", false},
        {"pubns/ok.ae", "@public let PUB_CORE: i32 = 7;\n", false},
    };
    TestUnitSpec dep2_u[1] = {
        {"t.ae", "@public struct HiddenType { @public x: i32, @internal y: i32 }\n@public func make(): HiddenType { return HiddenType{ x = 3, y = 4 }; }\n", false},
    };
    TestUnitSpec dep1_u[1] = {
        {"a.ae",
         "@public struct OpaqueWrap { @public n: i32, @internal h: d2::HiddenType }\n"
         "@public func make_wrap(): OpaqueWrap { return OpaqueWrap{ n = 5, h = d2::make() }; }\n"
         "@public func get(): d2::HiddenType { return d2::make(); }\n"
         "@internal func hidden_fn(): i32 { return 1; }\n",
         false},
    };
    TestUnitSpec app_u[2] = {
        {"math/ops.ae",
         "let secret: i32 = 99;\n" /* Legal: core::secret has no public descendant so NOT mounted! */
         "func calc(): i32 { let h: i32 = d1::make_wrap().n; return h + pubns::PUB_CORE + secret; }\n",
         false},
        {"math/ops_test.ae",
         "func test_it(): i32 { return calc(); }\n", /* Shares namespace math with production unit */
         true},
    };
    SemanticProjectDepInput dep1_deps[1] = {{AE_STRING_VIEW_LIT("d2"), 1}};
    SemanticProjectDepInput app_deps[1] = {{AE_STRING_VIEW_LIT("d1"), 2}};

    TestProjectSpec projs[4];
    memset(projs, 0, sizeof(projs));
    projs[0] = (TestProjectSpec){"core", true, false, NULL, 0, NULL, 0, NULL, 0, core_u, 3};
    projs[1] = (TestProjectSpec){"dep2", false, false, NULL, 0, NULL, 0, NULL, 0, dep2_u, 1};
    projs[2] = (TestProjectSpec){"dep1", false, false, dep1_deps, 1, NULL, 0, NULL, 0, dep1_u, 1};
    projs[3] = (TestProjectSpec){"app", false, true, app_deps, 1, NULL, 0, NULL, 0, app_u, 2};

    SemanticOptions topts = make_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_TEST);
    SemanticAnalyzeResult r = run_projects(sm, ast, out, projs, 4, topts);
    assert_ok_res(r, "NS-01 valid");

    /* Negative 1: calling d1::get() returning non-direct dep2::HiddenType -> 109 */
    TestUnitSpec app_bad_dep[1] = {{"main.ae", "func f(): i32 { return d1::get().x; }\n", false}};
    projs[3].units = app_bad_dep;
    projs[3].unit_count = 1;
    assert_err_res(run_projects(sm, ast, out, projs, 4, default_opts()), SEMANTIC_ERROR_MISSING_DIRECT_DEPENDENCY, "NS-01 missing direct dep");

    /* Negative 2: reading @internal field on d1::OpaqueWrap -> 103 */
    TestUnitSpec app_bad_field[1] = {{"main.ae", "func f() { let _ = d1::make_wrap().h; }\n", false}};
    projs[3].units = app_bad_field;
    assert_err_res(run_projects(sm, ast, out, projs, 4, default_opts()), SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, "NS-01 internal field");

    /* Negative 3: calling @internal func in dep1 -> 103 */
    TestUnitSpec app_bad_fn[1] = {{"main.ae", "func f(): i32 { return d1::hidden_fn(); }\n", false}};
    projs[3].units = app_bad_fn;
    assert_err_res(run_projects(sm, ast, out, projs, 4, default_opts()), SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, "NS-01 internal fn");

    /* Negative 4: directly naming non-transitive dep2 -> 102 */
    TestUnitSpec app_bad_nt[1] = {{"main.ae", "func f(): d2::HiddenType { return d1::get(); }\n", false}};
    projs[3].units = app_bad_nt;
    assert_err_res(run_projects(sm, ast, out, projs, 4, default_opts()), SEMANTIC_ERROR_UNRESOLVED_NAME, "NS-01 non-transitive name");

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_ns_02_duplicates_shadowing_public_exposure(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    /* Duplicate declaration -> 100 */
    assert_err_res(
        run_single_app(sm, ast, out, "let X: i32 = 1;\nlet X: i32 = 2;\n", default_opts()),
        SEMANTIC_ERROR_DUPLICATE_DECLARATION, "NS-02 dup decl"
    );

    /* Core mount collision -> 100 */
    assert_err_res(
        run_single_app(sm, ast, out, "let String: i32 = 1;\n", default_opts()),
        SEMANTIC_ERROR_DUPLICATE_DECLARATION, "NS-02 core collision"
    );

    /* Local shadowing root declaration -> 101 */
    assert_err_res(
        run_single_app(sm, ast, out, "let G: i32 = 1;\nfunc f() { let G: i32 = 2; }\n", default_opts()),
        SEMANTIC_ERROR_SHADOWING_FORBIDDEN, "NS-02 local shadows root"
    );

    /* Param shadowing root declaration -> 101 */
    assert_err_res(
        run_single_app(sm, ast, out, "let P: i32 = 1;\nfunc f(P: i32) {}\n", default_opts()),
        SEMANTIC_ERROR_SHADOWING_FORBIDDEN, "NS-02 param shadows root"
    );

    /* Subnamespace declaration shadowing root -> 101 */
    {
        TestUnitSpec core_u[1] = {{"core.ae", kMinimalCoreSource, false}};
        TestUnitSpec app_u[2] = {
            {"root.ae", "let Scalar: i32 = 1;\n", false},
            {"sub/a.ae", "let Scalar: i32 = 2;\n", false},
        };
        TestProjectSpec projs[2];
        memset(projs, 0, sizeof(projs));
        projs[0] = (TestProjectSpec){"core", true, false, NULL, 0, NULL, 0, NULL, 0, core_u, 1};
        projs[1] = (TestProjectSpec){"app", false, true, NULL, 0, NULL, 0, NULL, 0, app_u, 2};
        assert_err_res(run_projects(sm, ast, out, projs, 2, default_opts()), SEMANTIC_ERROR_SHADOWING_FORBIDDEN, "NS-02 subns shadows root");
    }

    /* @public API exposes @internal type -> 104 */
    assert_err_res(
        run_single_app(sm, ast, out, "struct Secret { a: i32 }\n@public func leak(): Secret { return Secret{ a = 1 }; }\n", default_opts()),
        SEMANTIC_ERROR_PUBLIC_EXPOSES_INTERNAL, "NS-02 public exposes internal"
    );

    /* Field wider than owner -> 105 */
    assert_err_res(
        run_single_app(sm, ast, out, "struct S { @public x: i32 }\n", default_opts()),
        SEMANTIC_ERROR_INVALID_VISIBILITY, "NS-02 field wider"
    );

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

/* ========================================================================= */
/* 3. SEMANTIC-TYPE-01 & SEMANTIC-TYPE-02                                    */
/* ========================================================================= */
static void test_semantic_type_01_layouts_and_align(void) {
    const char *src =
        "struct Mixed { a: u8, b: i64 }\n"
        "union U { a: u8, b: i64 }\n"
        "variant V: u8 { None, Big: i64 }\n"
        "enum E: i16 { A = 1i16 }\n"
        "@align(64u) struct Aligned { x: u32 }\n"
        "let ARR: Array$[u16, 3u] = Array$[u16, 3u]{ 1u16, 2u16, 3u16 };\n";

    /* linux-x86-gnu: i64 align is 4! */
    {
        SourceManager *sm = ae_source_manager_create();
        Arena *ast = ae_arena_create();
        Arena *out = ae_arena_create();
        SemanticAnalyzeResult r = run_single_app(
            sm, ast, out, src,
            make_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_NORMAL)
        );
        assert_ok_res(r, "TYPE-01 linux-x86-gnu");
        const SemanticType *m = find_type_by_name(r.program, "Mixed");
        TEST_ASSERT_NOT_NULL(m);
        TEST_ASSERT_EQUAL_UINT64(12u, m->size);
        TEST_ASSERT_EQUAL_UINT64(4u, m->align);
        TEST_ASSERT_EQUAL_UINT64(4u, m->data.record.fields.data[1].offset);
        const SemanticType *v = find_type_by_name(r.program, "V");
        TEST_ASSERT_NOT_NULL(v);
        TEST_ASSERT_EQUAL_UINT64(12u, v->size);
        TEST_ASSERT_EQUAL_UINT64(4u, v->align);
        TEST_ASSERT_EQUAL_UINT64(4u, v->data.variant_info.payload_offset);
        const SemanticType *al = find_type_by_name(r.program, "Aligned");
        TEST_ASSERT_NOT_NULL(al);
        TEST_ASSERT_EQUAL_UINT64(64u, al->size);
        TEST_ASSERT_EQUAL_UINT64(64u, al->align);
        ae_arena_destroy(out);
        ae_arena_destroy(ast);
        ae_source_manager_destroy(sm);
    }

    /* windows-x86-msvc: i64 align is 8! */
    {
        SourceManager *sm = ae_source_manager_create();
        Arena *ast = ae_arena_create();
        Arena *out = ae_arena_create();
        SemanticAnalyzeResult r = run_single_app(
            sm, ast, out, src,
            make_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_NORMAL)
        );
        assert_ok_res(r, "TYPE-01 windows-x86-msvc");
        const SemanticType *m = find_type_by_name(r.program, "Mixed");
        TEST_ASSERT_NOT_NULL(m);
        TEST_ASSERT_EQUAL_UINT64(16u, m->size);
        TEST_ASSERT_EQUAL_UINT64(8u, m->align);
        TEST_ASSERT_EQUAL_UINT64(8u, m->data.record.fields.data[1].offset);
        ae_arena_destroy(out);
        ae_arena_destroy(ast);
        ae_source_manager_destroy(sm);
    }

    /* Alignment exceeding Windows PE 4096 and Mach-O 32768 -> 211; layout overflow -> 212 */
    {
        SourceManager *sm = ae_source_manager_create();
        Arena *ast = ae_arena_create();
        Arena *out = ae_arena_create();
        /* 4096 is valid on Windows PE (1 page) */
        SemanticAnalyzeResult r4k = run_single_app(
            sm, ast, out, "@align(4096u) struct Ok4K { a: u8 }\n",
            make_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_NORMAL)
        );
        assert_ok_res(r4k, "TYPE-01 Windows PE 4096 align ok");
        const SemanticType *t4k = find_type_by_name(r4k.program, "Ok4K");
        TEST_ASSERT_NOT_NULL(t4k);
        TEST_ASSERT_EQUAL_UINT64(4096u, t4k->size);
        TEST_ASSERT_EQUAL_UINT64(4096u, t4k->align);

        /* COMP-03: 8192 exceeds Windows PE runtime 4096 section alignment -> 211 on both MSVC & GNU */
        assert_err_res(
            run_single_app(sm, ast, out, "@align(8192u) struct Bad8K { a: u8 }\n",
                           make_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_NORMAL)),
            SEMANTIC_ERROR_INVALID_ALIGN_VALUE, "TYPE-01 Windows PE 8192 msvc limit"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "@align(8192u) struct Bad8K { a: u8 }\n",
                           make_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_NORMAL)),
            SEMANTIC_ERROR_INVALID_ALIGN_VALUE, "TYPE-01 Windows PE 8192 gnu limit"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "@align(16384u) struct Big { a: u8 }\n",
                           make_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_NORMAL)),
            SEMANTIC_ERROR_INVALID_ALIGN_VALUE, "TYPE-01 Windows PE 16384 limit"
        );
        /* 8192 remains valid on ELF Linux and Mach-O macOS */
        assert_ok_res(
            run_single_app(sm, ast, out, "@align(8192u) struct Ok8K { a: u8 }\n",
                           make_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_NORMAL)),
            "TYPE-01 Linux ELF 8192 ok"
        );
        assert_ok_res(
            run_single_app(sm, ast, out, "@align(8192u) struct Ok8K { a: u8 }\n",
                           make_opts(SEMANTIC_OS_MACOS, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_DARWIN, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_NORMAL)),
            "TYPE-01 macOS Mach-O 8192 ok"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "@align(65536u) struct Big { a: u8 }\n",
                           make_opts(SEMANTIC_OS_MACOS, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_DARWIN, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_NORMAL)),
            SEMANTIC_ERROR_INVALID_ALIGN_VALUE, "TYPE-01 Mach-O align limit"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "struct Huge { buf: Array$[u32, 0x7FFF_FFFFu] }\n",
                           make_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_NORMAL)),
            SEMANTIC_ERROR_LAYOUT_SIZE_OVERFLOW, "TYPE-01 x86 size overflow"
        );
        ae_arena_destroy(out);
        ae_arena_destroy(ast);
        ae_source_manager_destroy(sm);
    }
}

static void test_semantic_type_02_aggregates_incomplete_cycles_tags(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    /* Valid: empty enum + incomplete struct under &MyOpaque inside generic */
    assert_ok_res(
        run_single_app(
            sm, ast, out,
            "enum EmptyEnum: u32 {}\n"
            "struct MyOpaque;\n"
            "variant Opt$[T]: u8 { None, Some: T }\n"
            "func take(p: Opt$[&MyOpaque]) {}\n",
            default_opts()
        ),
        "TYPE-02 empty enum and &MyOpaque"
    );

    /* Empty aggregates -> 200 */
    assert_err_res(run_single_app(sm, ast, out, "struct S {}\n", default_opts()), SEMANTIC_ERROR_EMPTY_AGGREGATE, "TYPE-02 empty struct");
    assert_err_res(run_single_app(sm, ast, out, "union U {}\n", default_opts()), SEMANTIC_ERROR_EMPTY_AGGREGATE, "TYPE-02 empty union");
    assert_err_res(run_single_app(sm, ast, out, "variant V: u8 {}\n", default_opts()), SEMANTIC_ERROR_EMPTY_AGGREGATE, "TYPE-02 empty variant");

    /* Bodyless non-struct -> 201 */
    assert_err_res(run_single_app(sm, ast, out, "union U;\n", default_opts()), SEMANTIC_ERROR_BODYLESS_DECLARATION_FORBIDDEN, "TYPE-02 bodyless union");
    assert_err_res(run_single_app(sm, ast, out, "variant V: u8;\n", default_opts()), SEMANTIC_ERROR_BODYLESS_DECLARATION_FORBIDDEN, "TYPE-02 bodyless variant");
    assert_err_res(run_single_app(sm, ast, out, "enum E: u32;\n", default_opts()), SEMANTIC_ERROR_BODYLESS_DECLARATION_FORBIDDEN, "TYPE-02 bodyless enum");

    /* Incomplete struct misuse -> 202 and generic arg -> 203 */
    assert_err_res(run_single_app(sm, ast, out, "struct O;\nstruct S { o: O }\n", default_opts()), SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, "TYPE-02 incomplete field");
    assert_err_res(run_single_app(sm, ast, out, "struct O;\nstruct Box$[T] { v: T }\nfunc f(b: Box$[O]) {}\n", default_opts()), SEMANTIC_ERROR_INCOMPLETE_TYPE_IN_GENERIC_ARG, "TYPE-02 incomplete generic arg");

    /* By-value cycle -> 204 */
    assert_err_res(run_single_app(sm, ast, out, "struct A { b: B }\nstruct B { a: A }\n", default_opts()), SEMANTIC_ERROR_RECURSIVE_TYPE_LAYOUT, "TYPE-02 value cycle");

    /* Variant tag overflow (257 cases on u8) -> 206 */
    {
        char bigv[4096];
        size_t pos = (size_t)snprintf(bigv, sizeof(bigv), "variant Big: u8 { ");
        for (int i = 0; i < 257; ++i) {
            pos += (size_t)snprintf(bigv + pos, sizeof(bigv) - pos, "%sC%d", i == 0 ? "" : ", ", i);
        }
        snprintf(bigv + pos, sizeof(bigv) - pos, " }\n");
        assert_err_res(run_single_app(sm, ast, out, bigv, default_opts()), SEMANTIC_ERROR_VARIANT_TAG_OVERFLOW, "TYPE-02 tag overflow");
    }

    /* Parenthesized type argument -> 213 */
    assert_err_res(run_single_app(sm, ast, out, "let N: usize = @sizeof((i32));\n", default_opts()), SEMANTIC_ERROR_PARENTHESIZED_TYPE_ARGUMENT, "TYPE-02 paren type arg");

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

/* ========================================================================= */
/* 4. SEMANTIC-CONST-01, 02, 03                                              */
/* ========================================================================= */
static void test_semantic_const_01_consts_static_init_local_chain(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    const char *good =
        "enum Flags: u8 { B = Flags::A | Flags::C, A = 1u8, C = 2u8 }\n"
        "struct Node { next: &Node }\n"
        "@static let N1: &Node = var Node{ next = N2 };\n"
        "@static let N2: &Node = var Node{ next = N1 };\n"
        "let PURE_VAL: i32 = 10 + 20;\n"
        "let SKIP: bool = false && (1 / 0 == 0);\n"
        "let MMIO: &u32 = @bitcast(&u32, 0x4000_0000u);\n"
        "let MMIO_RAW: usize = @bitcast(usize, MMIO);\n"
        "func local_chain(): usize {\n"
        "    let rows: usize = 4u;\n"
        "    let size: usize = rows * 8u;\n"
        "    let buf: &Array$[u8, size] = var @uninit(Array$[u8, size]);\n"
        "    return @sizeof(Array$[u8, size]);\n"
        "}\n";
    SemanticAnalyzeResult r = run_single_app(sm, ast, out, good, default_opts());
    assert_ok_res(r, "CONST-01 valid");
    /* Pure value let MUST NOT appear in app globals! Only N1 and N2! */
    size_t app_globals = 0u;
    for (size_t i = 0; i < r.program->globals.count; ++i) {
        if (r.program->globals.data[i].project_id == 1u) app_globals += 1u;
    }
    TEST_ASSERT_EQUAL_size_t(2u, app_globals);
    TEST_ASSERT_NOT_NULL(find_global_by_dname(r.program, "N1"));
    TEST_ASSERT_NOT_NULL(find_global_by_dname(r.program, "N2"));
    TEST_ASSERT_NULL(find_global_by_dname(r.program, "PURE_VAL"));

    /* Static cycle -> 301 */
    assert_err_res(run_single_app(sm, ast, out, "let A: i32 = B;\nlet B: i32 = A;\n", default_opts()), SEMANTIC_ERROR_STATIC_DEPENDENCY_CYCLE, "CONST-01 cycle");

    /* @thread_local address in static init -> 303 */
    assert_err_res(
        run_single_app(sm, ast, out, "@thread_local let TL: &i32 = var 1;\nlet BAD: &i32 = TL;\n", default_opts()),
        SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER, "CONST-01 tls addr"
    );

    /* Short-circuit RHS non-const call -> 300 */
    assert_err_res(
        run_single_app(sm, ast, out, "func chk(): bool { return true; }\nlet BAD: bool = false && chk();\n", default_opts()),
        SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, "CONST-01 short-circuit call"
    );

    /* Zero-address compile-time projection -> 302 */
    assert_err_res(
        run_single_app(sm, ast, out, "struct S { a: u32, b: u32 }\nlet P: &u32 = (@null(&S)).b;\n", default_opts()),
        SEMANTIC_ERROR_CONST_EVAL_FAILURE, "CONST-01 null projection"
    );

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_const_02_floats_bitcast_union_zeroed(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    const char *good =
        "struct Padded { a: u8, b: u32 }\n"
        "union U { raw: u32, flt: f32 }\n"
        "let SUB: f32 = 1e-45f32;\n"
        "let NZ: f32 = -0.0f32;\n"
        "let ONE_BITS: u32 = @bitcast(u32, 1.0f32);\n"
        "let NAN_FROM_INT: f32 = @bitcast(f32, 0x7FC0_0000_u32);\n"
        "let U_SAME: u32 = U{ raw = 42_u32 }.raw;\n"
        "let U_ZERO: f32 = @zeroed(U).flt;\n"
        "let ZERO_FILL: Array$[Padded, 64u] = @filled(Array$[Padded, 64u], @zeroed(Padded));\n"
        "@const let NZ_STORE: &readonly f32 = var NZ;\n"
        "@const let OB_STORE: &readonly u32 = var ONE_BITS;\n"
        "@const let NFI_STORE: &readonly f32 = var NAN_FROM_INT;\n"
        "@const let US_STORE: &readonly u32 = var U_SAME;\n"
        "@const let UZ_STORE: &readonly f32 = var U_ZERO;\n"
        "@const let ZF_STORE: &readonly Array$[Padded, 64u] = var ZERO_FILL;\n";
    SemanticAnalyzeResult r = run_single_app(sm, ast, out, good, default_opts());
    assert_ok_res(r, "CONST-02 valid");
    const SemanticGlobal *nz = find_global_by_dname(r.program, "NZ_STORE");
    TEST_ASSERT_NOT_NULL(nz);
    TEST_ASSERT_EQUAL_INT(SEMANTIC_CONST_FLOAT, nz->initializer.kind);
    TEST_ASSERT_EQUAL_UINT64(0x80000000u, nz->initializer.data.float_bits);
    const SemanticGlobal *ob = find_global_by_dname(r.program, "OB_STORE");
    TEST_ASSERT_NOT_NULL(ob);
    TEST_ASSERT_EQUAL_UINT64(0x3F800000u, ob->initializer.data.int_bits);
    const SemanticGlobal *nfi = find_global_by_dname(r.program, "NFI_STORE");
    TEST_ASSERT_NOT_NULL(nfi);
    TEST_ASSERT_EQUAL_INT(SEMANTIC_CONST_FLOAT, nfi->initializer.kind);
    TEST_ASSERT_EQUAL_UINT64(0x7FC00000u, nfi->initializer.data.float_bits);
    const SemanticGlobal *us = find_global_by_dname(r.program, "US_STORE");
    TEST_ASSERT_NOT_NULL(us);
    TEST_ASSERT_EQUAL_UINT64(42u, us->initializer.data.int_bits);
    const SemanticGlobal *uz = find_global_by_dname(r.program, "UZ_STORE");
    TEST_ASSERT_NOT_NULL(uz);
    TEST_ASSERT_EQUAL_INT(SEMANTIC_CONST_FLOAT, uz->initializer.kind);
    TEST_ASSERT_EQUAL_UINT64(0u, uz->initializer.data.float_bits);
    const SemanticGlobal *zf = find_global_by_dname(r.program, "ZF_STORE");
    TEST_ASSERT_NOT_NULL(zf);
    TEST_ASSERT_EQUAL_INT(SEMANTIC_CONST_ZERO, zf->initializer.kind);

    /* Float overflow -> 402; non-zero underflow -> 402 */
    assert_err_res(run_single_app(sm, ast, out, "let E: f32 = 1e39f32;\n", default_opts()), SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, "CONST-02 float inf");
    assert_err_res(run_single_app(sm, ast, out, "let F: f32 = 1e-50f32;\n", default_opts()), SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, "CONST-02 float underflow");

    /* S-04: any source float NaN in compile-time @bitcast -> 309 */
    assert_err_res(
        run_single_app(sm, ast, out, "let N: f32 = 0.0f32 / 0.0f32;\nlet B: u32 = @bitcast(u32, N);\n", default_opts()),
        SEMANTIC_ERROR_CONST_INVALID_REPRESENTATION, "CONST-02 arithmetic NaN bitcast"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "let N: f32 = @bitcast(f32, 0x7FC0_1234_u32);\nlet B: u32 = @bitcast(u32, N);\n", default_opts()),
        SEMANTIC_ERROR_CONST_INVALID_REPRESENTATION, "CONST-02 bitcast NaN source bitcast"
    );

    /* S-04: compile-time @bitcast restricted to @is_scalar types -> 300 */
    assert_err_res(
        run_single_app(sm, ast, out, "struct Padded { a: u8, b: u32 }\nlet B: Array$[u8, 8u] = @bitcast(Array$[u8, 8u], @zeroed(Padded));\n", default_opts()),
        SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, "CONST-02 S-04 non-scalar direct zeroed bitcast"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "struct Padded { a: u8, b: u32 }\nlet P: Padded = @zeroed(Padded);\nlet B: Array$[u8, 8u] = @bitcast(Array$[u8, 8u], P);\n", default_opts()),
        SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, "CONST-02 S-04 non-scalar bound zeroed bitcast"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "struct Padded { a: u8, b: u32 }\nstruct Box$[T] { v: T }\nlet Box$[T]::B: u64 = @bitcast(u64, @zeroed(Padded));\n", default_opts()),
        SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, "CONST-02 S-04 generic def non-scalar bitcast"
    );

    /* S-04: compile-time union cross-field punning rejected -> 309 */
    assert_err_res(
        run_single_app(sm, ast, out, "union U { raw: u32, flt: f32 }\nlet X: f32 = U{ raw = 0x3F80_0000_u32 }.flt;\n", default_opts()),
        SEMANTIC_ERROR_CONST_INVALID_REPRESENTATION, "CONST-02 S-04 union cross-field read"
    );

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_const_03_queries_location_embed_rodata(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    static const uint8_t kAsset[3] = {'A', 'B', 'C'};
    SemanticEmbedInput dep_embeds[2] = {
        {AE_STRING_VIEW_LIT("data"), {kAsset, 3}},
        {AE_STRING_VIEW_LIT("empty"), {NULL, 0}},
    };
    TestUnitSpec core_u[1] = {{"core.ae", kMinimalCoreSource, false}};
    TestUnitSpec dep_u[1] = {
        {"res.ae",
         "@public func get_res$[T](): View$[u8] { return @embed(\"data\"); }\n"
         "@public func get_empty(): View$[u8] { return @embed(\"empty\"); }\n"
         "@public func get_file$[T](): String { return @file(); }\n",
         false},
    };
    TestUnitSpec app_u[1] = {
        {"main.ae",
         "let IS_LIN: bool = @target_os(\"linux\") && @target_arch(\"x86_64\") && @target_abi(\"gnu\") && @build_mode(\"debug\");\n"
         "let TOP_FILE: String = @file();\n"
         "func run(): String {\n"
         "    let s1: View$[u8] = dep::get_res$[u8]();\n"
         "    let s2: View$[u8] = dep::get_empty();\n"
         "    let dup: String = \"ABC\";\n" /* Shares rodata with dep's @embed("data")! */
         "    let fn_name: String = @function();\n"
         "    let cur_file: String = @file();\n"
         "    let ln: usize = @line();\n"
         "    let cl: usize = @column();\n"
         "    return dep::get_file$[u8]();\n"
         "}\n",
         false},
    };
    SemanticProjectDepInput app_deps[1] = {{AE_STRING_VIEW_LIT("dep"), 1}};
    TestProjectSpec projs[3];
    memset(projs, 0, sizeof(projs));
    projs[0] = (TestProjectSpec){"core", true, false, NULL, 0, NULL, 0, NULL, 0, core_u, 1};
    projs[1] = (TestProjectSpec){"dep", false, false, NULL, 0, dep_embeds, 2, NULL, 0, dep_u, 1};
    projs[2] = (TestProjectSpec){"app", false, true, app_deps, 1, NULL, 0, NULL, 0, app_u, 1};

    SemanticAnalyzeResult r = run_projects(sm, ast, out, projs, 3, default_opts());
    assert_ok_res(r, "CONST-03 valid");

    /* Verify "ABC" rodata deduplicated once and @file() emits normalized source path! */
    size_t abc_count = 0;
    bool found_dep_file = false;
    bool found_app_file = false;
    const char *dep_suf = "/dep/res.ae";
    const char *app_suf = "/app/main.ae";
    size_t dep_slen = strlen(dep_suf);
    size_t app_slen = strlen(app_suf);
    for (size_t i = 0; i < r.program->rodata.count; ++i) {
        StringView b = r.program->rodata.data[i].bytes;
        if (ae_string_view_equal(b, AE_STRING_VIEW_LIT("ABC"))) abc_count += 1;
        if (b.length >= dep_slen && memcmp(b.data + (b.length - dep_slen), dep_suf, dep_slen) == 0) {
            found_dep_file = true;
        }
        if (b.length >= app_slen && memcmp(b.data + (b.length - app_slen), app_suf, app_slen) == 0) {
            found_app_file = true;
        }
    }
    TEST_ASSERT_EQUAL_size_t(1u, abc_count);
    TEST_ASSERT_TRUE(found_dep_file);
    TEST_ASSERT_TRUE(found_app_file);

    /* Explicit virtual_path on Source overrides physical path in @file() */
    {
        SourceManager *vsm = ae_source_manager_create();
        const Source *vsrc = ae_source_manager_add_buffer(
            vsm, "C:\\secret\\host\\src\\v.ae",
            AE_STRING_VIEW_LIT("let F: String = @file();\n")
        );
        ae_source_set_virtual_path(vsm, vsrc, "src/v.ae");
        SyntaxParseResult vpr = ae_syntax_parse(vsrc, ast);
        TEST_ASSERT_NOT_NULL(vpr.program);
        ensure_real_core_loaded();
        SemanticProjectInput vprojs[2];
        memset(vprojs, 0, sizeof(vprojs));
        vprojs[0].project_id = 0u;
        vprojs[0].project_key = AE_STRING_VIEW_LIT("core");
        vprojs[0].is_core = true;
        vprojs[0].units = g_real_core_units;
        SemanticUnitInput vu[1] = {{vsrc, vpr.program, AE_STRING_VIEW_LIT("v.ae"), false}};
        vprojs[1].project_id = 1u;
        vprojs[1].project_key = AE_STRING_VIEW_LIT("app");
        vprojs[1].is_entry = true;
        vprojs[1].units = ae_semantic_unit_input_slice_make(vu, 1u);
        SemanticInput vin = {ae_semantic_proj_input_slice_make(vprojs, 2u)};
        SemanticOptions vopts = default_opts();
        SemanticAnalyzeResult vr = ae_semantic_analyze(&vin, &vopts, out);
        assert_ok_res(vr, "CONST-03 virtual_path @file");
        bool found_vpath = false;
        for (size_t i = 0; i < vr.program->rodata.count; ++i) {
            if (ae_string_view_equal(vr.program->rodata.data[i].bytes, AE_STRING_VIEW_LIT("src/v.ae"))) {
                found_vpath = true;
            }
        }
        TEST_ASSERT_TRUE(found_vpath);
        ae_source_manager_destroy(vsm);
    }

    /* Missing embed key -> 307 */
    assert_err_res(run_single_app(sm, ast, out, "func f(): View$[u8] { return @embed(\"missing\"); }\n", default_opts()), SEMANTIC_ERROR_UNKNOWN_EMBED_KEY, "CONST-03 missing embed");
    /* Invalid target_os string -> 306 */
    assert_err_res(run_single_app(sm, ast, out, "let B: bool = @target_os(\"freebsd\");\n", default_opts()), SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, "CONST-03 bad target_os");
    /* @file with arguments -> 306 */
    assert_err_res(run_single_app(sm, ast, out, "func f(): String { return @file(\"x\"); }\n", default_opts()), SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, "CONST-03 @file args");
    /* Removed @location -> 305 (UNKNOWN_BUILTIN) */
    assert_err_res(run_single_app(sm, ast, out, "func f(): String { return @location(); }\n", default_opts()), SEMANTIC_ERROR_UNKNOWN_BUILTIN, "CONST-03 removed @location");

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

/* ========================================================================= */
/* 5. SEMANTIC-EXPR-01 & SEMANTIC-STMT-01                                    */
/* ========================================================================= */
static void test_semantic_expr_01_literals_ops_composite_narrow_set(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    const char *good =
        "struct Pt { x: i32, y: i32 }\n"
        "variant Item: u8 { Empty, Num: i32 }\n"
        "func a(): i32 { return 1; }\n"
        "func b(): i32 { return 2; }\n"
        "func take_ro(p: &readonly i32): i32 { return *p; }\n"
        "func test_expr(): i32 {\n"
        "    let low: i8 = -128i8;\n"
        "    let pt: Pt = Pt{ y = b(), x = a() };\n"
        "    let p: &Pt = var pt;\n"
        "    set p.x = 42;\n"
        "    let r: i32 = take_ro(p.x);\n"
        "    let v: Item = Item::Num{ r };\n"
        "    if (v is ::Num) { match (v) ::Num as n { return n; } ::Empty { return 0; } }\n"
        "    return 0;\n"
        "}\n";
    SemanticAnalyzeResult r = run_single_app(sm, ast, out, good, default_opts());
    assert_ok_res(r, "EXPR-01 valid");

    const SemanticFunction *fn = find_func_by_qname(r.program, "test_expr");
    TEST_ASSERT_NOT_NULL(fn);
    TEST_ASSERT_NOT_NULL(fn->body);
    /* Statement 1: let pt: Pt = Pt{ y = b(), x = a() } -> items[0].target_index == 1 (y), items[1].target_index == 0 (x)! */
    const SemanticStmt *s_pt = fn->body->data.block.statements.data[1];
    TEST_ASSERT_EQUAL_INT(SEMANTIC_STMT_LOCAL_INIT, s_pt->kind);
    const SemanticExpr *comp = s_pt->data.local_init.initializer;
    TEST_ASSERT_EQUAL_INT(SEMANTIC_EXPR_COMPOSITE, comp->kind);
    TEST_ASSERT_EQUAL_size_t(2u, comp->data.composite.items.count);
    TEST_ASSERT_EQUAL_UINT32(1u, comp->data.composite.items.data[0].target_index);
    TEST_ASSERT_EQUAL_UINT32(0u, comp->data.composite.items.data[1].target_index);

    /* Statement 3: set p.x = 42 -> lhs is FIELD_ACCESS with is_ref_projection == true */
    const SemanticStmt *s_set = fn->body->data.block.statements.data[3];
    TEST_ASSERT_EQUAL_INT(SEMANTIC_STMT_SET, s_set->kind);
    TEST_ASSERT_EQUAL_INT(SEMANTIC_EXPR_FIELD_ACCESS, s_set->data.set_stmt.lhs->kind);
    TEST_ASSERT_TRUE(s_set->data.set_stmt.lhs->data.field_access.is_ref_projection);

    /* Statement 4: take_ro(p.x) -> arg0 wrapped in SEMANTIC_BUILTIN_REF_NARROW */
    const SemanticStmt *s_call = fn->body->data.block.statements.data[4];
    const SemanticExpr *arg0 = s_call->data.local_init.initializer->data.call.arguments.data[0];
    TEST_ASSERT_EQUAL_INT(SEMANTIC_EXPR_BUILTIN, arg0->kind);
    TEST_ASSERT_EQUAL_INT(SEMANTIC_BUILTIN_REF_NARROW, arg0->data.builtin.op);

    /* -(128i8) out of range -> 402; -1u8 -> 401; set on readonly -> 408; set on non-ref -> 407 */
    assert_err_res(run_single_app(sm, ast, out, "func f(): i8 { return -(128i8); }\n", default_opts()), SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, "EXPR-01 -(128i8)");
    assert_err_res(run_single_app(sm, ast, out, "func f(): u8 { return -1u8; }\n", default_opts()), SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, "EXPR-01 -1u8");
    assert_err_res(run_single_app(sm, ast, out, "func f(p: &readonly i32) { set p = 1; }\n", default_opts()), SEMANTIC_ERROR_REFERENCE_PERMISSION_DENIED, "EXPR-01 set readonly");
    assert_err_res(run_single_app(sm, ast, out, "func f(x: i32) { set x = 1; }\n", default_opts()), SEMANTIC_ERROR_INVALID_SET_TARGET, "EXPR-01 set value");

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_stmt_01_control_flow_defer_reachability(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    /* Unreachable code emits INFO 550 once per block, still returns program != NULL;
       if (false) does NOT emit unreachable; returning local stack address is legal! */
    const char *ok_info =
        "func helper() {}\n"
        "func ret_local(): &i32 { let p: &i32 = var 1; return p; }\n"
        "func with_dead(): i32 {\n"
        "    if (false) { helper(); }\n"
        "    return 1;\n"
        "    helper();\n"
        "    helper();\n"
        "}\n";
    SemanticAnalyzeResult r = run_single_app(sm, ast, out, ok_info, default_opts());
    assert_ok_res(r, "STMT-01 valid with unreachable INFO");
    TEST_ASSERT_EQUAL_size_t(1u, r.diagnostics.count);
    TEST_ASSERT_TRUE(has_diag(r, SEMANTIC_INFO_UNREACHABLE_CODE, DIAGNOSTIC_SEVERITY_INFO));

    /* Missing return -> 500 */
    assert_err_res(run_single_app(sm, ast, out, "func f(b: bool): i32 { if (b) { return 1; } }\n", default_opts()), SEMANTIC_ERROR_MISSING_RETURN, "STMT-01 missing return");
    /* : never with return -> 501 */
    assert_err_res(run_single_app(sm, ast, out, "func f(): never { return; }\n", default_opts()), SEMANTIC_ERROR_INVALID_RETURN_VALUE, "STMT-01 never return");
    /* break outside loop -> 502 */
    assert_err_res(run_single_app(sm, ast, out, "func f() { break; }\n", default_opts()), SEMANTIC_ERROR_BREAK_OR_CONTINUE_OUTSIDE_LOOP, "STMT-01 break outside");
    /* nested defer & escape -> 503 */
    assert_err_res(run_single_app(sm, ast, out, "func h() {}\nfunc f() { defer { defer h(); } }\n", default_opts()), SEMANTIC_ERROR_INVALID_DEFER_STATEMENT, "STMT-01 nested defer");
    assert_err_res(run_single_app(sm, ast, out, "func f() { defer return; }\n", default_opts()), SEMANTIC_ERROR_INVALID_DEFER_STATEMENT, "STMT-01 defer return");
    assert_err_res(run_single_app(sm, ast, out, "func f() { while (true) { defer break; } }\n", default_opts()), SEMANTIC_ERROR_INVALID_DEFER_STATEMENT, "STMT-01 defer break");
    /* non-call expr stmt -> 504 */
    assert_err_res(run_single_app(sm, ast, out, "func f() { 1 + 2; }\n", default_opts()), SEMANTIC_ERROR_INVALID_EXPR_STATEMENT, "STMT-01 non-call expr stmt");

    /* Optional local let `: Type` (bottom-up single-direction typing, no reverse inference) */
    {
        const char *inferred_ok =
            "func helper(v: u32): u32 { return v + 1_u32; }\n"
            "func wrap_id$[T](x: T): T {\n"
            "    let p = var x;\n"
            "    let v = *p;\n"
            "    return v;\n"
            "}\n"
            "@entry func main() {\n"
            "    let a = 42;\n"
            "    let b = 4u;\n"
            "    let arr = var @uninit(Array$[u8, b]);\n"
            "    set arr[0u] = 7_u8;\n"
            "    let p = var 10_u32;\n"
            "    set p = helper(*p);\n"
            "    let ro: &readonly u32 = p;\n"
            "    let q: &readonly u8 = var 1_u8;\n"
            "    let fref = helper;\n"
            "    let out = wrap_id$[u32](fref(*ro) + @itoi(u32, *q) + @itoi(u32, a) + @itoi(u32, *(arr[0u])));\n"
            "    let _unused = out;\n"
            "}\n";
        SemanticAnalyzeResult ir_ok = run_single_app(sm, ast, out, inferred_ok, default_opts());
        assert_ok_res(ir_ok, "STMT-01 optional local let type valid cases");

        /* No reverse inference: unsuffixed 1 is i32, cannot return as u64 */
        assert_err_res(
            run_single_app(sm, ast, out, "func f(): u64 { let x = 1; return x; }\n", default_opts()),
            SEMANTIC_ERROR_TYPE_MISMATCH, "STMT-01 no reverse inference"
        );
        /* Void / never calls cannot initialize untyped local let */
        assert_err_res(
            run_single_app(sm, ast, out, "func h() {}\nfunc f() { let x = h(); }\n", default_opts()),
            SEMANTIC_ERROR_VOID_OR_NEVER_VALUE_USE, "STMT-01 untyped let void init"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "func halt(): never { trap(\"x\"); }\nfunc f() { let x = halt(); }\n", default_opts()),
            SEMANTIC_ERROR_VOID_OR_NEVER_VALUE_USE, "STMT-01 untyped let never init"
        );
        /* Shadowing, invalid storage primitive, incomplete @var_uninit still rejected */
        assert_err_res(
            run_single_app(sm, ast, out, "func f(x: i32) { let x = 1; }\n", default_opts()),
            SEMANTIC_ERROR_SHADOWING_FORBIDDEN, "STMT-01 untyped let shadowing"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "func f() { let p = @static(1); }\n", default_opts()),
            SEMANTIC_ERROR_UNKNOWN_BUILTIN, "STMT-01 removed @static() builtin -> 305"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "struct Inc;\nfunc f() { let p = var @uninit(Inc); }\n", default_opts()),
            SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, "STMT-01 untyped let incomplete @var_uninit"
        );
    }

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

/* ========================================================================= */
/* 6. SEMANTIC-GEN-01 & SEMANTIC-GEN-02                                      */
/* ========================================================================= */
static void test_semantic_gen_01_def_check_and_instantiation(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    /* A5: [N + 1u]u8 vs [1u + N]u8 allowed at def-time, verified at instantiation;
       same-arg recursive generic struct &Node$[T] valid; monomorphized func owned by entry project */
    const char *good =
        "struct Node$[T] { val: T, next: &Node$[T] }\n"
        "func copy_arr$[N: usize](a: Array$[u8, N + 1u]): Array$[u8, 1u + N] { return a; }\n"
        "func use_it(): Array$[u8, 4u] {\n"
        "    let a: Array$[u8, 4u] = @zeroed(Array$[u8, 4u]);\n"
        "    let n: Node$[u8] = Node$[u8]{ val = 1u8, next = @null(&Node$[u8]) };\n"
        "    return copy_arr$[3u](a);\n"
        "}\n";
    SemanticAnalyzeResult r = run_single_app(sm, ast, out, good, default_opts());
    assert_ok_res(r, "GEN-01 valid");

    /* Unused generic with type error MUST be caught at Stage 4 def-time! */
    assert_err_res(
        run_single_app(sm, ast, out, "func unused$[T](x: T): i32 { return x; }\n", default_opts()),
        SEMANTIC_ERROR_TYPE_MISMATCH, "GEN-01 unused generic def error"
    );

    /* B2: local let inside generic depending on runtime param -> 300 at def-time */
    assert_err_res(
        run_single_app(sm, ast, out, "func bad$[T](n: usize) { let k: usize = n + 1u; let b: &Array$[u8, k] = var @uninit(Array$[u8, k]); }\n", default_opts()),
        SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, "GEN-01 generic local param const"
    );

    /* Recursive generic type instantiation with DIFFERENT args -> 607 */
    assert_err_res(
        run_single_app(sm, ast, out, "struct Box$[T] { v: T }\nstruct Bad$[T] { next: &Bad$[Box$[T]] }\nfunc f(p: &Bad$[u8]) {}\n", default_opts()),
        SEMANTIC_ERROR_GENERIC_RECURSIVE_INSTANTIATION, "GEN-01 recursive generic type"
    );

    /* Infinite generic function instantiation -> 608 */
    assert_err_res(
        run_single_app(sm, ast, out, "func boom$[N: usize]() { boom$[N + 1u](); }\nfunc f() { boom$[0u](); }\n", default_opts()),
        SEMANTIC_ERROR_GENERIC_INSTANTIATION_LIMIT, "GEN-01 instantiation limit"
    );

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_gen_02_requires_capabilities_cycles(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    /* Cross-project A4 test: app defines @internal struct Foo with @internal Foo::eq.
       lib defines @public func check$[T](a: T, b: T): bool require T::eq(T, T): bool.
       Direct call from app -> PASS! */
    TestUnitSpec core_u[1] = {{"core.ae", kMinimalCoreSource, false}};
    TestUnitSpec lib_u[1] = {
        {"lib.ae",
         "@public struct Holder$[T] { v: T }\n"
         "@public func Holder$[T]::same(a: Holder$[T], b: Holder$[T]): bool\n"
         "    require T::eq(T, T): bool\n"
         "{\n"
         "    return T::eq(a.v, b.v);\n"
         "}\n"
         "@public func size4$[T](x: T): T require (@sizeof(T) == 4u) { return x; }\n",
         false},
    };
    TestUnitSpec app_u[1] = {
        {"main.ae",
         "struct Foo { x: i32 }\n"
         "func Foo::eq(a: Foo, b: Foo): bool { return a.x == b.x; }\n"
         "func run(): bool {\n"
         "    let h1: lib::Holder$[Foo] = lib::Holder$[Foo]{ v = Foo{ x = 1 } };\n"
         "    let h2: lib::Holder$[Foo] = lib::Holder$[Foo]{ v = Foo{ x = 1 } };\n"
         "    let z: u32 = lib::size4$[u32](7u32);\n"
         "    return lib::Holder$[Foo]::same(h1, h2);\n"
         "}\n",
         false},
    };
    SemanticProjectDepInput app_deps[1] = {{AE_STRING_VIEW_LIT("lib"), 1}};
    TestProjectSpec projs[3];
    memset(projs, 0, sizeof(projs));
    projs[0] = (TestProjectSpec){"core", true, false, NULL, 0, NULL, 0, NULL, 0, core_u, 1};
    projs[1] = (TestProjectSpec){"lib", false, false, NULL, 0, NULL, 0, NULL, 0, lib_u, 1};
    projs[2] = (TestProjectSpec){"app", false, true, app_deps, 1, NULL, 0, NULL, 0, app_u, 1};

    SemanticAnalyzeResult r = run_projects(sm, ast, out, projs, 3, default_opts());
    assert_ok_res(r, "GEN-02 valid cross-project capability + assoc require");
    const SemanticFunction *same_fn = find_func_by_qname(r.program, "Holder::same");
    TEST_ASSERT_NOT_NULL(same_fn);
    /* Monomorphized generic function owned by entry project (project_id == 2)! */
    TEST_ASSERT_EQUAL_UINT32(2u, same_fn->project_id);
    TEST_ASSERT_TRUE(same_fn->is_entry_project);

    /* Static require failed -> 604 */
    assert_err_res(
        run_single_app(sm, ast, out, "func s4$[T](x: T): T require (@sizeof(T) == 4u) { return x; }\nfunc f() { s4$[u8](1u8); }\n", default_opts()),
        SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "GEN-02 static require fail"
    );

    /* Capability require failed -> 605 */
    assert_err_res(
        run_single_app(sm, ast, out, "struct A { x: i32 }\nfunc eq$[T](a: T, b: T): bool require T::eq(T, T): bool { return T::eq(a, b); }\nfunc f(): bool { return eq$[A](A{ x = 1 }, A{ x = 1 }); }\n", default_opts()),
        SEMANTIC_ERROR_CAPABILITY_REQUIRE_FAILED, "GEN-02 capability fail"
    );

    /* Capability require cycle -> 606 */
    assert_err_res(
        run_single_app(
            sm, ast, out,
            "struct A { x: i32 }\n"
            "func A::eq(a: A, b: A): bool require B::eq(B, B): bool { return true; }\n"
            "struct B { x: i32 }\n"
            "func B::eq(a: B, b: B): bool require A::eq(A, A): bool { return true; }\n"
            "func check$[T](a: T, b: T): bool require T::eq(T, T): bool { return T::eq(a, b); }\n"
            "func f(): bool { return check$[A](A{ x = 1 }, A{ x = 1 }); }\n",
            default_opts()
        ),
        SEMANTIC_ERROR_INVALID_REQUIRE_CLAUSE, "GEN-02 non-type-param require rejected"
    );

    /* Duplicate capability name on same type parameter -> 603 */
    assert_err_res(
        run_single_app(
            sm, ast, out,
            "func dup_cap$[T](a: T)\n"
            "    require T::eq(T, T): bool\n"
            "    require T::eq(T, T): bool\n"
            "{}\n",
            default_opts()
        ),
        SEMANTIC_ERROR_INVALID_REQUIRE_CLAUSE, "GEN-02 duplicate capability on T"
    );

    /* Associated generic parameter name mismatch -> 609 */
    assert_err_res(
        run_single_app(
            sm, ast, out,
            "struct Box$[T] { v: T }\n"
            "func Box$[U]::get(b: Box$[U]): U { return b.v; }\n",
            default_opts()
        ),
        SEMANTIC_ERROR_ASSOC_GENERIC_MISMATCH, "GEN-02 assoc generic mismatch"
    );

    /* Uninstantiated generic -> 602 & wrong arg count -> 601 */
    assert_err_res(
        run_single_app(sm, ast, out, "func id$[T](x: T): T { return x; }\nfunc f() { let p: &func(i32): i32 = id; }\n", default_opts()),
        SEMANTIC_ERROR_UNINSTANTIATED_GENERIC, "GEN-02 uninstantiated generic"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "func id$[T](x: T): T { return x; }\nfunc f(): i32 { return id$[i32, i32](1); }\n", default_opts()),
        SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, "GEN-02 generic arg count mismatch"
    );

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_gen_02_extra_cycle_and_visibility(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    /* Genuine valid Wrap$[Loop] */
    assert_ok_res(
        run_single_app(
            sm, ast, out,
            "struct Wrap$[T] { v: T }\n"
            "func Wrap$[T]::eq(a: Wrap$[T], b: Wrap$[T]): bool\n"
            "    require T::eq(T, T): bool\n"
            "{ return T::eq(a.v, b.v); }\n"
            "func id_cap$[T](a: Wrap$[T]): bool\n"
            "    require T::eq(T, T): bool\n"
            "{ return Wrap$[T]::eq(a, a); }\n"
            "struct Loop { x: i32 }\n"
            "func Loop::eq(a: Loop, b: Loop): bool { return true; }\n"
            "func f(): bool { return id_cap$[Loop](Wrap$[Loop]{ v = Loop{ x = 1 } }); }\n",
            default_opts()
        ),
        "GEN-02 valid Wrap$[Loop]"
    );

    /* Direct visibility check (A4): dep defines @public struct S with @internal S::eq; app cannot satisfy require T::eq with dep::S -> 103! */
    TestUnitSpec core_u[1] = {{"core.ae", kMinimalCoreSource, false}};
    TestUnitSpec dep_u[1] = {
        {"d.ae", "@public struct S { x: i32 }\n@internal func S::eq(a: S, b: S): bool { return a.x == b.x; }\n", false},
    };
    TestUnitSpec app_u[1] = {
        {"m.ae", "func chk$[T](a: T, b: T): bool require T::eq(T, T): bool { return T::eq(a, b); }\nfunc f(): bool { return chk$[dep::S](dep::S{ x = 1 }, dep::S{ x = 1 }); }\n", false},
    };
    SemanticProjectDepInput app_deps[1] = {{AE_STRING_VIEW_LIT("dep"), 1}};
    TestProjectSpec projs[3];
    memset(projs, 0, sizeof(projs));
    projs[0] = (TestProjectSpec){"core", true, false, NULL, 0, NULL, 0, NULL, 0, core_u, 1};
    projs[1] = (TestProjectSpec){"dep", false, false, NULL, 0, NULL, 0, NULL, 0, dep_u, 1};
    projs[2] = (TestProjectSpec){"app", false, true, app_deps, 1, NULL, 0, NULL, 0, app_u, 1};
    assert_err_res(run_projects(sm, ast, out, projs, 3, default_opts()), SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, "GEN-02 A4 inaccessible capability");

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

/* ========================================================================= */
/* 7. SEMANTIC-FFI-01 & SEMANTIC-FFI-02                                      */
/* ========================================================================= */
static void test_semantic_ffi_01_imports_exports_libraries(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    SemanticLibraryInput app_libs[2] = {
        {AE_STRING_VIEW_LIT("stlib"), SEMANTIC_LIBRARY_STATIC},
        {AE_STRING_VIEW_LIT("dynlib"), SEMANTIC_LIBRARY_DYNAMIC},
    };
    TestUnitSpec core_u[1] = {{"core.ae", kMinimalCoreSource, false}};
    TestUnitSpec dep_u[1] = {
        {"d.ae", "@export(\"dep_exp\") func dep_fn() cdecl {}\n", false},
    };
    TestUnitSpec app_u[1] = {
        {"m.ae",
         "let dynlib: i32 = 123;\n" /* Does NOT shadow library key in @import(dynlib, ...) */
         "@import(\"c_static\") func c_static() cdecl;\n"
         "@import(stlib, \"lib_static\") func lib_static() cdecl;\n"
         "@import(dynlib, \"lib_dyn\") func lib_dyn() system;\n"
         "@import(dynlib, \"dyn_global\") let DYN_G: &readonly i32;\n"
         "@export(\"app_exp\") func app_fn() cdecl { c_static(); lib_static(); lib_dyn(); }\n"
         "let STATIC_FP: &func() cdecl = c_static;\n",
         false},
    };
    SemanticProjectDepInput app_deps[1] = {{AE_STRING_VIEW_LIT("dep"), 1}};
    TestProjectSpec projs[3];
    memset(projs, 0, sizeof(projs));
    projs[0] = (TestProjectSpec){"core", true, false, NULL, 0, NULL, 0, NULL, 0, core_u, 1};
    projs[1] = (TestProjectSpec){"dep", false, false, NULL, 0, NULL, 0, NULL, 0, dep_u, 1};
    projs[2] = (TestProjectSpec){"app", false, true, app_deps, 1, NULL, 0, app_libs, 2, app_u, 1};

    SemanticAnalyzeResult r = run_projects(sm, ast, out, projs, 3, default_opts());
    assert_ok_res(r, "FFI-01 valid");

    const SemanticFunction *f_cs = find_func_by_qname(r.program, "c_static");
    const SemanticFunction *f_ls = find_func_by_qname(r.program, "lib_static");
    const SemanticFunction *f_ld = find_func_by_qname(r.program, "lib_dyn");
    const SemanticFunction *f_de = find_func_by_qname(r.program, "dep_fn");
    const SemanticFunction *f_ae = find_func_by_qname(r.program, "app_fn");
    TEST_ASSERT_NOT_NULL(f_cs);
    TEST_ASSERT_NOT_NULL(f_ls);
    TEST_ASSERT_NOT_NULL(f_ld);
    TEST_ASSERT_NOT_NULL(f_de);
    TEST_ASSERT_NOT_NULL(f_ae);
    TEST_ASSERT_EQUAL_INT(SEMANTIC_LINKAGE_IMPORT_STATIC, f_cs->linkage);
    TEST_ASSERT_EQUAL_INT(SEMANTIC_LINKAGE_IMPORT_STATIC, f_ls->linkage);
    TEST_ASSERT_EQUAL_INT(SEMANTIC_LINKAGE_IMPORT_DYNAMIC, f_ld->linkage);
    TEST_ASSERT_EQUAL_INT(SEMANTIC_CALL_CONV_SYSTEM, f_ld->call_conv);
    TEST_ASSERT_EQUAL_INT(SEMANTIC_LINKAGE_EXPORT, f_de->linkage);
    TEST_ASSERT_FALSE(f_de->is_entry_project);
    TEST_ASSERT_EQUAL_INT(SEMANTIC_LINKAGE_EXPORT, f_ae->linkage);
    TEST_ASSERT_TRUE(f_ae->is_entry_project);

    /* Unknown library key -> 701 */
    TestUnitSpec app_bad_lib[1] = {{"m.ae", "@import(nope, \"f\") func f() cdecl;\n", false}};
    projs[2].units = app_bad_lib;
    assert_err_res(run_projects(sm, ast, out, projs, 3, default_opts()), SEMANTIC_ERROR_UNKNOWN_LIBRARY_KEY, "FFI-01 unknown lib key");

    /* Dynamic import in static initializer -> 303 */
    TestUnitSpec app_dyn_init[1] = {
        {"m.ae", "@import(dynlib, \"lib_dyn\") func lib_dyn() cdecl;\nlet BAD: &func() cdecl = lib_dyn;\n", false},
    };
    projs[2].units = app_dyn_init;
    assert_err_res(run_projects(sm, ast, out, projs, 3, default_opts()), SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER, "FFI-01 dynamic import in static init");

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_ffi_02_conflicts_c_abi_entry(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    SemanticLibraryInput libs[1] = {{AE_STRING_VIEW_LIT("dl"), SEMANTIC_LIBRARY_DYNAMIC}};
    TestUnitSpec core_u[1] = {{"core.ae", kMinimalCoreSource, false}};

    /* Reserved __ae_ prefix -> 700 */
    assert_err_res(run_single_app(sm, ast, out, "@export(\"__ae_x\") func f() cdecl {}\n", default_opts()), SEMANTIC_ERROR_INVALID_EXTERNAL_SYMBOL_NAME, "FFI-02 __ae_");

    /* Duplicate @export -> 704 */
    assert_err_res(
        run_single_app(sm, ast, out, "@export(\"dup\") func f1() cdecl {}\n@export(\"dup\") func f2() cdecl {}\n", default_opts()),
        SEMANTIC_ERROR_DUPLICATE_EXPORT_SYMBOL, "FFI-02 dup export"
    );

    /* Conflict func vs let -> 705 */
    assert_err_res(
        run_single_app(sm, ast, out, "@import(\"sym\") func f() cdecl;\n@import(\"sym\") let G: &i32;\n", default_opts()),
        SEMANTIC_ERROR_CONFLICTING_EXTERNAL_SYMBOL, "FFI-02 func vs let"
    );

    /* Conflict static vs dynamic and dynamic vs export -> 705 */
    {
        TestUnitSpec u1[1] = {{"m.ae", "@import(\"s\") func f1() cdecl;\n@import(dl, \"s\") func f2() cdecl;\n", false}};
        TestProjectSpec ps[2];
        memset(ps, 0, sizeof(ps));
        ps[0] = (TestProjectSpec){"core", true, false, NULL, 0, NULL, 0, NULL, 0, core_u, 1};
        ps[1] = (TestProjectSpec){"app", false, true, NULL, 0, NULL, 0, libs, 1, u1, 1};
        assert_err_res(run_projects(sm, ast, out, ps, 2, default_opts()), SEMANTIC_ERROR_CONFLICTING_EXTERNAL_SYMBOL, "FFI-02 static vs dyn");

        TestUnitSpec u2[1] = {{"m.ae", "@export(\"e\") func f1() cdecl {}\n@import(dl, \"e\") func f2() cdecl;\n", false}};
        ps[1].units = u2;
        assert_err_res(run_projects(sm, ast, out, ps, 2, default_opts()), SEMANTIC_ERROR_CONFLICTING_EXTERNAL_SYMBOL, "FFI-02 export vs dyn");
    }

    /* C ABI checks (B5): direct [4u]u8, recursive variant, recursive default-cc &func -> 703 */
    assert_err_res(run_single_app(sm, ast, out, "func f(a: Array$[u8, 4u]) cdecl {}\n", default_opts()), SEMANTIC_ERROR_INVALID_C_ABI_TYPE, "FFI-02 C ABI direct array");
    assert_err_res(run_single_app(sm, ast, out, "variant V: u8 { A }\nstruct S { v: V }\nfunc f(s: S) cdecl {}\n", default_opts()), SEMANTIC_ERROR_INVALID_C_ABI_TYPE, "FFI-02 C ABI recursive variant");
    assert_err_res(run_single_app(sm, ast, out, "struct Cb { cb: &func() }\nfunc f(c: Cb) cdecl {}\n", default_opts()), SEMANTIC_ERROR_INVALID_C_ABI_TYPE, "FFI-02 C ABI recursive default func ptr");
    /* Allowed: &func() cdecl inside struct in C ABI! */
    assert_ok_res(run_single_app(sm, ast, out, "struct Cb { cb: &func() cdecl }\nfunc f(c: Cb) cdecl {}\n", default_opts()), "FFI-02 C ABI cdecl func ptr ok");

    /* @entry checks: valid, multiple (7), bad signature (8), ignored in TEST build */
    {
        SemanticAnalyzeResult re = run_single_app(sm, ast, out, "@entry func main() {}\n", default_opts());
        assert_ok_res(re, "FFI-02 valid @entry");
        TEST_ASSERT_TRUE(re.program->has_entry);
        TEST_ASSERT_NOT_EQUAL_UINT32(SEMANTIC_INVALID_ID, re.program->entry_function_id);
        TEST_ASSERT_TRUE(re.program->functions.data[re.program->entry_function_id].is_entry);
    }
    assert_err_res(run_single_app(sm, ast, out, "@entry func a() {}\n@entry func b() {}\n", default_opts()), SEMANTIC_ERROR_MULTIPLE_ENTRIES, "FFI-02 multiple entries");
    assert_err_res(run_single_app(sm, ast, out, "@entry func a(x: i32) {}\n", default_opts()), SEMANTIC_ERROR_INVALID_ENTRY_SIGNATURE, "FFI-02 entry with param");
    {
        /* S-08.4: In TEST build, @entry uniqueness is not enforced and has_entry is false,
           but @entry signature validity is still checked! */
        SemanticOptions topts = make_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_TEST);
        SemanticAnalyzeResult rt = run_single_app(sm, ast, out, "@entry func a() {}\n@entry func b() {}\n", topts);
        assert_ok_res(rt, "FFI-02 multiple valid @entry ok in TEST build");
        TEST_ASSERT_FALSE(rt.program->has_entry);
        assert_err_res(
            run_single_app(sm, ast, out, "@entry func a(x: i32): i32 { return x; }\n", topts),
            SEMANTIC_ERROR_INVALID_ENTRY_SIGNATURE, "FFI-02 invalid @entry signature in TEST build"
        );
    }

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

/* ========================================================================= */
/* 8. SEMANTIC-CORE-01: Full 35-file real core/src corpus + negative tests   */
/* ========================================================================= */
static void test_semantic_core_01_full_real_core_and_negative_contracts(void) {
    /* 1. Analyze ALL real core/src .ae files on x86_64-linux-gnu AND x86-windows-msvc,
          plus an app project instantiating View/Slice/Option/Result/Memory/Atomic/@is_ref! */
    const SemanticOptions target_list[2] = {
        make_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_NORMAL),
        make_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_RELEASE, SEMANTIC_BUILD_KIND_NORMAL),
    };

    for (size_t t = 0; t < 2; ++t) {
        SourceManager *sm = ae_source_manager_create();
        Arena *ast = ae_arena_create();
        Arena *out = ae_arena_create();

        SemanticUnitInputSlice core_units = {NULL, 0};
        TEST_ASSERT_TRUE_MESSAGE(
            ae_test_load_core_units(AE_CORE_LIB_DIR, sm, ast, &core_units),
            "load real core via project.ae.toml"
        );

        const char *app_code =
            "let R1: bool = @is_ref(&u32);\n"
            "let R2: bool = @is_ref(&readonly Opaque);\n"
            "let R3: bool = @is_ref(&func(u32): u32);\n"
            "let R4: bool = !@is_ref(u32);\n"
            "let R5: bool = !@is_ref(String);\n"
            "func need_ref$[T](x: T): bool require (@is_ref(T)) { return @is_ref(T); }\n"
            "@entry func main() {\n"
            "    let v: &u32 = var 42u32;\n"
            "    let a: u32 = Atomic::load_acquire$[u32](v);\n"
            "    let cas_r: StatusWith$[u32] = Atomic::cas_seq_cst_acquire$[u32](v, 42u32, 43u32);\n"
            "    let pv: & &u32 = var v;\n"
            "    let loaded_p: &u32 = Atomic::load_relaxed$[&u32](pv);\n"
            "    let sw_p: &u32 = Atomic::swap_acq_rel$[&u32](pv, loaded_p);\n"
            "    let cas_p: StatusWith$[&u32] = Atomic::cas_seq_cst_relaxed$[&u32](pv, sw_p, v);\n"
            "    let b: u32 = Memory::volatile_load$[u32](v);\n"
            "    let raw: &readonly u8 = @bitcast(&readonly u8, v);\n"
            "    let c: u32 = Memory::unaligned_load$[u32](raw);\n"
            "    let dst_buf: &Array$[u8, 4u] = var @uninit(Array$[u8, 4u]);\n"
            "    Memory::copy_bytes(dst_buf[0u], raw, 4u);\n"
            "    Memory::move_bytes(dst_buf[0u], dst_buf[0u], 4u);\n"
            "    Memory::fill_bytes(dst_buf[0u], 0_u8, 4u);\n"
            "    Atomic::fence_seq_cst();\n"
            "    Atomic::spin_loop();\n"
            "    let ok_ref: bool = need_ref$[&u32](v) && R1 && R2 && R3 && R4 && R5;\n"
            "    let o: Option$[u32] = Option$[u32]::Some{ a + b + c };\n"
            "    let r: ResultWith$[u32, i32] = ResultWith$[u32, i32]::Value{ u32::count_ones(a) };\n"
            "    let sf32: f32 = Intrinsics::sqrt_f32(4.0_f32);\n"
            "    let sf64: f64 = Intrinsics::sqrt_f64(9.0_f64);\n"
            "    let mh: u64 = Intrinsics::mul_high_u64(u64::MAX, u64::MAX);\n"
            "    Memory::volatile_zero_bytes(dst_buf[0u], 4u);\n"
            "    let s: String = \"hello\";\n"
            "    let n: usize = s.len;\n"
            "}\n";
        const Source *app_src = ae_source_manager_add_buffer(sm, "app/main.ae", ae_string_view_from_cstr(app_code));
        SyntaxParseResult app_pr = ae_syntax_parse(app_src, ast);
        TEST_ASSERT_NOT_NULL(app_pr.program);
        SemanticUnitInput app_unit = {app_src, app_pr.program, AE_STRING_VIEW_LIT("main.ae"), false};

        SemanticProjectInput projs[2];
        memset(projs, 0, sizeof(projs));
        projs[0].project_id = 0;
        projs[0].project_key = AE_STRING_VIEW_LIT("core");
        projs[0].is_core = true;
        projs[0].units = core_units;

        projs[1].project_id = 1;
        projs[1].project_key = AE_STRING_VIEW_LIT("app");
        projs[1].is_entry = true;
        projs[1].units = ae_semantic_unit_input_slice_make(&app_unit, 1);

        SemanticInput in = {ae_semantic_proj_input_slice_make(projs, 2)};
        SemanticAnalyzeResult r = ae_semantic_analyze(&in, &target_list[t], out);
        assert_ok_res(r, t == 0 ? "CORE-01 real core x86_64" : "CORE-01 real core x86");

        /* Verify all @intrinsic functions carry classified SemanticIntrinsicInfo */
        size_t intr_count = 0;
        bool saw_trap = false, saw_fence = false, saw_spin = false, saw_sqrt = false, saw_mul_hi = false;
        bool saw_vload = false, saw_uload = false, saw_cas = false, saw_copy = false;
        for (size_t i = 0; i < r.program->functions.count; ++i) {
            const SemanticFunction *fn = &r.program->functions.data[i];
            if (fn->linkage == SEMANTIC_LINKAGE_INTRINSIC) {
                intr_count += 1;
                TEST_ASSERT_NOT_EQUAL_INT(SEMANTIC_INTRINSIC_NONE, fn->intrinsic.kind);
                if (fn->intrinsic.kind == SEMANTIC_INTRINSIC_TRAP) saw_trap = true;
                if (fn->intrinsic.kind == SEMANTIC_INTRINSIC_MUL_HIGH) saw_mul_hi = true;
                if (fn->intrinsic.kind == SEMANTIC_INTRINSIC_SQRT) saw_sqrt = true;
                if (fn->intrinsic.kind == SEMANTIC_INTRINSIC_ATOMIC_FENCE) saw_fence = true;
                if (fn->intrinsic.kind == SEMANTIC_INTRINSIC_ATOMIC_SPIN_LOOP) saw_spin = true;
                if (fn->intrinsic.kind == SEMANTIC_INTRINSIC_VOLATILE_LOAD) saw_vload = true;
                if (fn->intrinsic.kind == SEMANTIC_INTRINSIC_UNALIGNED_LOAD) saw_uload = true;
                if (fn->intrinsic.kind == SEMANTIC_INTRINSIC_ATOMIC_CAS) saw_cas = true;
                if (fn->intrinsic.kind == SEMANTIC_INTRINSIC_COPY_BYTES) saw_copy = true;
            }
        }
        /* 1 trap + 19 unsigned bit-ops + 1 u64::mul_high + 2 float sqrt + 3 Memory byte-ops + 8 fences + 1 spin_loop = 35 non-generic + 7 instantiated generic = 42 */
        TEST_ASSERT_TRUE(intr_count >= 41u);
        TEST_ASSERT_TRUE(saw_trap);
        TEST_ASSERT_TRUE(saw_mul_hi);
        TEST_ASSERT_TRUE(saw_sqrt);
        TEST_ASSERT_TRUE(saw_fence);
        TEST_ASSERT_TRUE(saw_spin);
        TEST_ASSERT_TRUE(saw_vload);
        TEST_ASSERT_TRUE(saw_uload);
        TEST_ASSERT_TRUE(saw_cas);
        TEST_ASSERT_TRUE(saw_copy);

        ae_arena_destroy(out);
        ae_arena_destroy(ast);
        ae_source_manager_destroy(sm);
    }

    /* 2. Negative core contract & @is_ref / Atomic require tests */
    {
        SourceManager *sm = ae_source_manager_create();
        Arena *ast = ae_arena_create();
        Arena *out = ae_arena_create();

        /* @intrinsic outside core -> 9 (ordinary app AND hidden runtime package) */
        assert_err_res(run_single_app(sm, ast, out, "@intrinsic func bad();\n", default_opts()), SEMANTIC_ERROR_INTRINSIC_OUTSIDE_CORE, "CORE-01 intrinsic outside core");
        {
            ensure_real_core_loaded();
            const Source *rt_src = ae_source_manager_add_buffer(
                sm, "rt_intr_bad.ae", AE_STRING_VIEW_LIT("@internal @intrinsic func bad();\n")
            );
            SyntaxParseResult rt_pr = ae_syntax_parse(rt_src, ast);
            TEST_ASSERT_NOT_NULL(rt_pr.program);
            const Source *app_src = ae_source_manager_add_buffer(
                sm, "rt_intr_app.ae", AE_STRING_VIEW_LIT("@entry func main() {}\n")
            );
            SyntaxParseResult app_pr = ae_syntax_parse(app_src, ast);
            TEST_ASSERT_NOT_NULL(app_pr.program);

            SemanticUnitInput rt_u = {rt_src, rt_pr.program, AE_STRING_VIEW_LIT("src/rt.ae"), false};
            SemanticUnitInput app_u = {app_src, app_pr.program, AE_STRING_VIEW_LIT("src/main.ae"), false};
            SemanticProjectInput pi[3];
            memset(pi, 0, sizeof(pi));
            pi[0].project_id = 0u;
            pi[0].project_key = AE_STRING_VIEW_LIT("core");
            pi[0].is_core = true;
            pi[0].units = g_real_core_units;
            pi[1].project_id = 1u;
            pi[1].project_key = AE_STRING_VIEW_LIT("app");
            pi[1].is_entry = true;
            pi[1].units = ae_semantic_unit_input_slice_make(&app_u, 1u);
            pi[2].project_id = 2u;
            pi[2].project_key = AE_STRING_VIEW_LIT("runtime");
            pi[2].is_runtime = true;
            pi[2].units = ae_semantic_unit_input_slice_make(&rt_u, 1u);

            SemanticInput sin;
            sin.projects = ae_semantic_proj_input_slice_make(pi, 3u);
            SemanticOptions sopts = default_opts();
            assert_err_res(
                ae_semantic_analyze(&sin, &sopts, out),
                SEMANTIC_ERROR_INTRINSIC_OUTSIDE_CORE,
                "CORE-01 intrinsic forbidden in runtime package"
            );
        }

        /* Atomic::fetch_add_relaxed$[&u32] violates integer-only require -> 604 */
        assert_err_res(
            run_single_app(sm, ast, out, "func bad(p: & &u32, v: &u32) { let _x: &u32 = Atomic::fetch_add_relaxed$[&u32](p, v); }\n", default_opts()),
            SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "CORE-01 atomic fetch_add rejects ref"
        );

        /* Atomic::load_relaxed$[f32] violates require -> 604 */
        assert_err_res(
            run_single_app(sm, ast, out, "func bad(p: &f32): f32 { return Atomic::load_relaxed$[f32](p); }\n", default_opts()),
            SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "CORE-01 atomic load rejects f32"
        );

        /* core declaring dependency -> 10 */
        TestUnitSpec core_u[1] = {{"core.ae", kMinimalCoreSource, false}};
        TestUnitSpec app_u[1] = {{"main.ae", "func main() {}\n", false}};
        SemanticProjectDepInput bad_core_dep[1] = {{AE_STRING_VIEW_LIT("a"), 1}};
        TestProjectSpec ps[2];
        memset(ps, 0, sizeof(ps));
        ps[0] = (TestProjectSpec){"core", true, false, bad_core_dep, 1, NULL, 0, NULL, 0, core_u, 1};
        ps[1] = (TestProjectSpec){"app", false, true, NULL, 0, NULL, 0, NULL, 0, app_u, 1};
        assert_err_res(run_projects(sm, ast, out, ps, 2, default_opts()), SEMANTIC_ERROR_CORE_INVALID_DEPENDENCY, "CORE-01 core dep");

        /* Tampered core (missing String fields) -> 11 */
        TestUnitSpec bad_core_u[1] = {
            {"core.ae",
             "@public @intrinsic struct bool;\n@public @intrinsic let true: bool;\n@public @intrinsic let false: bool;\n"
             "@public @intrinsic struct i8;\n@public @intrinsic struct i16;\n@public @intrinsic struct i32;\n"
             "@public @intrinsic struct i64;\n@public @intrinsic struct isize;\n@public @intrinsic struct u8;\n"
             "@public @intrinsic struct u16;\n@public @intrinsic struct u32;\n@public @intrinsic struct u64;\n"
             "@public @intrinsic struct usize;\n@public @intrinsic struct f32;\n@public @intrinsic struct f64;\n"
             "@public struct String { wrong: usize }\n"
             "@public struct View$[T] { data: &readonly T, len: usize }\n"
             "@public variant StatusWith$[E]: u8 { Success, Error: E }\n"
             "@public @intrinsic func trap(message: String): never;\n",
             false},
        };
        ps[0] = (TestProjectSpec){"core", true, false, NULL, 0, NULL, 0, NULL, 0, bad_core_u, 1};
        assert_err_res(run_projects(sm, ast, out, ps, 2, default_opts()), SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, "CORE-01 tampered String");

        /* Tampered core (missing required Memory/Atomic/bit intrinsics) -> 11 */
        TestUnitSpec missing_intr_core[1] = {
            {"core.ae",
             "@public @intrinsic struct bool;\n@public @intrinsic let true: bool;\n@public @intrinsic let false: bool;\n"
             "@public @intrinsic struct i8;\n@public @intrinsic struct i16;\n@public @intrinsic struct i32;\n"
             "@public @intrinsic struct i64;\n@public @intrinsic struct isize;\n@public @intrinsic struct u8;\n"
             "@public @intrinsic struct u16;\n@public @intrinsic struct u32;\n@public @intrinsic struct u64;\n"
             "@public @intrinsic struct usize;\n@public @intrinsic struct f32;\n@public @intrinsic struct f64;\n"
             "@public struct String { data: &readonly u8, len: usize }\n"
             "@public struct View$[T] { data: &readonly T, len: usize }\n"
             "@public variant StatusWith$[E]: u8 { Success, Error: E }\n"
             "@public @intrinsic func trap(message: String): never;\n",
             false},
        };
        ps[0] = (TestProjectSpec){"core", true, false, NULL, 0, NULL, 0, NULL, 0, missing_intr_core, 1};
        assert_err_res(run_projects(sm, ast, out, ps, 2, default_opts()), SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, "CORE-01 missing required intrinsics");

        /* Tampered core (memory.ae missing require (@is_scalar(T)) on volatile_load) -> 11 */
        {
            ensure_real_core_loaded();
            size_t mem_idx = ae_test_find_core_unit(g_real_core_units, "memory.ae");
            TEST_ASSERT_NOT_EQUAL_UINT(SIZE_MAX, mem_idx);
            SemanticUnitInput *tampered_units = (SemanticUnitInput *)ae_arena_calloc(
                ast, g_real_core_units.count, sizeof(SemanticUnitInput)
            );
            TEST_ASSERT_NOT_NULL(tampered_units);
            for (size_t i = 0; i < g_real_core_units.count; ++i) {
                tampered_units[i] = g_real_core_units.data[i];
            }
            const char *bad_mem =
                "@public struct Memory;\n"
                "@public @intrinsic func Memory::volatile_load$[T](ptr: &readonly T): T;\n"
                "@public @intrinsic func Memory::volatile_store$[T](ptr: &writeonly T, value: T);\n"
                "@public @intrinsic func Memory::unaligned_load$[T](ptr: &readonly u8): T;\n"
                "@public @intrinsic func Memory::unaligned_store$[T](ptr: &writeonly u8, value: T);\n"
                "@public @intrinsic func Memory::copy_bytes(dst: &writeonly u8, src: &readonly u8, len: usize);\n"
                "@public @intrinsic func Memory::move_bytes(dst: &writeonly u8, src: &readonly u8, len: usize);\n"
                "@public @intrinsic func Memory::fill_bytes(dst: &writeonly u8, byte: u8, len: usize);\n";
            const Source *bm_src = ae_source_manager_add_buffer(sm, "tampered/memory.ae", ae_string_view_from_cstr(bad_mem));
            SyntaxParseResult bm_pr = ae_syntax_parse(bm_src, ast);
            TEST_ASSERT_NOT_NULL(bm_pr.program);
            tampered_units[mem_idx] = (SemanticUnitInput){bm_src, bm_pr.program, AE_STRING_VIEW_LIT("memory.ae"), false};

            SemanticProjectInput tproj;
            memset(&tproj, 0, sizeof(tproj));
            tproj.project_id = 0;
            tproj.project_key = AE_STRING_VIEW_LIT("core");
            tproj.is_core = true;
            tproj.is_entry = true;
            tproj.units = ae_semantic_unit_input_slice_make(tampered_units, g_real_core_units.count);
            SemanticInput tin = {ae_semantic_proj_input_slice_make(&tproj, 1)};
            SemanticOptions topts = default_opts();
            assert_err_res(ae_semantic_analyze(&tin, &topts, out), SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, "CORE-01 tampered volatile require");
        }

        /* Tampered core (intrinsics.ae wrong Intrinsics::sqrt_f32 return type) -> 11 */
        {
            ensure_real_core_loaded();
            size_t intr_idx = ae_test_find_core_unit(g_real_core_units, "intrinsics.ae");
            TEST_ASSERT_NOT_EQUAL_UINT(SIZE_MAX, intr_idx);
            SemanticUnitInput *tampered_units = (SemanticUnitInput *)ae_arena_calloc(
                ast, g_real_core_units.count, sizeof(SemanticUnitInput)
            );
            TEST_ASSERT_NOT_NULL(tampered_units);
            for (size_t i = 0; i < g_real_core_units.count; ++i) {
                tampered_units[i] = g_real_core_units.data[i];
            }
            const char *bad_intr =
                "@public struct Intrinsics;\n"
                "@public @intrinsic func Intrinsics::sqrt_f32(value: f32): f64;\n";
            const Source *bf_src = ae_source_manager_add_buffer(sm, "tampered/intrinsics.ae", ae_string_view_from_cstr(bad_intr));
            SyntaxParseResult bf_pr = ae_syntax_parse(bf_src, ast);
            TEST_ASSERT_NOT_NULL(bf_pr.program);
            tampered_units[intr_idx] = (SemanticUnitInput){bf_src, bf_pr.program, AE_STRING_VIEW_LIT("intrinsics.ae"), false};

            SemanticProjectInput tproj;
            memset(&tproj, 0, sizeof(tproj));
            tproj.project_id = 0;
            tproj.project_key = AE_STRING_VIEW_LIT("core");
            tproj.is_core = true;
            tproj.is_entry = true;
            tproj.units = ae_semantic_unit_input_slice_make(tampered_units, g_real_core_units.count);
            SemanticInput tin = {ae_semantic_proj_input_slice_make(&tproj, 1)};
            SemanticOptions topts = default_opts();
            assert_err_res(ae_semantic_analyze(&tin, &topts, out), SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, "CORE-01 tampered Intrinsics::sqrt_f32 sig");
        }

        /* Tampered core (intrinsics.ae wrong Intrinsics::mul_high_u64 signature) -> 11 */
        {
            ensure_real_core_loaded();
            size_t intr_idx = ae_test_find_core_unit(g_real_core_units, "intrinsics.ae");
            TEST_ASSERT_NOT_EQUAL_UINT(SIZE_MAX, intr_idx);
            SemanticUnitInput *tampered_units = (SemanticUnitInput *)ae_arena_calloc(
                ast, g_real_core_units.count, sizeof(SemanticUnitInput)
            );
            TEST_ASSERT_NOT_NULL(tampered_units);
            for (size_t i = 0; i < g_real_core_units.count; ++i) {
                tampered_units[i] = g_real_core_units.data[i];
            }
            const char *bad_intr =
                "@public struct Intrinsics;\n"
                "@public @intrinsic func Intrinsics::mul_high_u64(left: u64, right: u32): u64;\n";
            const Source *bu_src = ae_source_manager_add_buffer(sm, "tampered/intrinsics_mh.ae", ae_string_view_from_cstr(bad_intr));
            SyntaxParseResult bu_pr = ae_syntax_parse(bu_src, ast);
            TEST_ASSERT_NOT_NULL(bu_pr.program);
            tampered_units[intr_idx] = (SemanticUnitInput){bu_src, bu_pr.program, AE_STRING_VIEW_LIT("intrinsics.ae"), false};

            SemanticProjectInput tproj;
            memset(&tproj, 0, sizeof(tproj));
            tproj.project_id = 0;
            tproj.project_key = AE_STRING_VIEW_LIT("core");
            tproj.is_core = true;
            tproj.is_entry = true;
            tproj.units = ae_semantic_unit_input_slice_make(tampered_units, g_real_core_units.count);
            SemanticInput tin = {ae_semantic_proj_input_slice_make(&tproj, 1)};
            SemanticOptions topts = default_opts();
            assert_err_res(ae_semantic_analyze(&tin, &topts, out), SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, "CORE-01 tampered Intrinsics::mul_high_u64 sig");
        }

        /* Tampered core (array.ae missing require (N >= 1u)) -> 11 */
        {
            ensure_real_core_loaded();
            size_t arr_idx = ae_test_find_core_unit(g_real_core_units, "array.ae");
            TEST_ASSERT_NOT_EQUAL_UINT(SIZE_MAX, arr_idx);
            SemanticUnitInput *tampered_units = (SemanticUnitInput *)ae_arena_calloc(
                ast, g_real_core_units.count, sizeof(SemanticUnitInput)
            );
            TEST_ASSERT_NOT_NULL(tampered_units);
            for (size_t i = 0; i < g_real_core_units.count; ++i) {
                tampered_units[i] = g_real_core_units.data[i];
            }
            const char *bad_arr =
                "@public @intrinsic\n"
                "struct Array$[T, N: usize];\n";
            const Source *bu_src = ae_source_manager_add_buffer(sm, "tampered/array_noreq.ae", ae_string_view_from_cstr(bad_arr));
            SyntaxParseResult bu_pr = ae_syntax_parse(bu_src, ast);
            TEST_ASSERT_NOT_NULL(bu_pr.program);
            tampered_units[arr_idx] = (SemanticUnitInput){bu_src, bu_pr.program, AE_STRING_VIEW_LIT("array.ae"), false};

            SemanticProjectInput tproj;
            memset(&tproj, 0, sizeof(tproj));
            tproj.project_id = 0;
            tproj.project_key = AE_STRING_VIEW_LIT("core");
            tproj.is_core = true;
            tproj.is_entry = true;
            tproj.units = ae_semantic_unit_input_slice_make(tampered_units, g_real_core_units.count);
            SemanticInput tin = {ae_semantic_proj_input_slice_make(&tproj, 1)};
            SemanticOptions topts = default_opts();
            assert_err_res(ae_semantic_analyze(&tin, &topts, out), SEMANTIC_ERROR_CORE_CONTRACT_MISMATCH, "CORE-01 tampered Array contract");
        }

        ae_arena_destroy(out);
        ae_arena_destroy(ast);
        ae_source_manager_destroy(sm);
    }
}

/* ========================================================================= */
/* 9. Audit regression suite covering all 10 alignment fixes                 */
/* ========================================================================= */
static void test_semantic_audit_regressions(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    /* IMPL-1: Stage 2 forward references to top-level let, enum, and @offsetof */
    {
        const char *fwd =
            "struct S1 { buf: Array$[u8, SIZE] }\n"
            "struct S2 { buf: Array$[u8, @itoi(usize, @etoi(Kind::A))] }\n"
            "struct S3 { buf: Array$[u8, @offsetof(Late, b)] }\n"
            "let SIZE: usize = 16u;\n"
            "enum Kind: u8 { A = 4u8 }\n"
            "struct Late { a: u8, b: u32 }\n";
        SemanticAnalyzeResult r = run_single_app(sm, ast, out, fwd, default_opts());
        assert_ok_res(r, "IMPL-1 forward refs in Stage 2");
        TEST_ASSERT_EQUAL_UINT64(16u, find_type_by_name(r.program, "S1")->size);
        TEST_ASSERT_EQUAL_UINT64(4u, find_type_by_name(r.program, "S2")->size);
        TEST_ASSERT_EQUAL_UINT64(4u, find_type_by_name(r.program, "S3")->size);
    }

    /* IMPL-2: Pure const field extraction from relocatable String/struct */
    {
        const char *reloc_field =
            "let MSG: String = \"hello\";\n"
            "let BUF: Array$[u8, MSG.len] = @zeroed(Array$[u8, 5u]);\n"
            "func local_str_len(): usize {\n"
            "    let s: String = \"abc\";\n"
            "    let n: usize = s.len;\n"
            "    let b: &Array$[u8, n] = var @uninit(Array$[u8, n]);\n"
            "    return @sizeof(Array$[u8, n]);\n"
            "}\n";
        assert_ok_res(run_single_app(sm, ast, out, reloc_field, default_opts()), "IMPL-2 relocatable field extraction");
    }

    /* IMPL-3: Non-root child subdir does NOT shadow local/generic param; root collision reported once */
    {
        TestUnitSpec core_u[1] = {{"core.ae", kMinimalCoreSource, false}};
        TestUnitSpec app_u[2] = {
            {"geometry/point.ae",
             "func ok$[space]() { let x: i32 = 1; }\n"
             "func ok2() { let space: i32 = 2; }\n",
             false},
            {"geometry/space/ray.ae", "struct Ray { v: i32 }\n", false},
        };
        TestProjectSpec ps[2];
        memset(ps, 0, sizeof(ps));
        ps[0] = (TestProjectSpec){"core", true, false, NULL, 0, NULL, 0, NULL, 0, core_u, 1};
        ps[1] = (TestProjectSpec){"app", false, true, NULL, 0, NULL, 0, NULL, 0, app_u, 2};
        assert_ok_res(run_projects(sm, ast, out, ps, 2, default_opts()), "IMPL-3 non-root subdir no shadow");

        TestUnitSpec root_dup[2] = {
            {"main.ae", "let sub: i32 = 1;\n", false},
            {"sub/a.ae", "let v: i32 = 2;\n", false},
        };
        ps[1].units = root_dup;
        SemanticAnalyzeResult rdup = run_projects(sm, ast, out, ps, 2, default_opts());
        assert_err_res(rdup, SEMANTIC_ERROR_DUPLICATE_DECLARATION, "IMPL-3 root dup");
        TEST_ASSERT_EQUAL_size_t(1u, rdup.diagnostics.count);
    }

    /* IMPL-4: Deferred C ABI checks on &func(Late) cdecl and self-referential struct */
    assert_err_res(
        run_single_app(sm, ast, out, "struct Early { cb: &func(Late) cdecl }\nstruct Late { v: V }\nvariant V: u8 { A }\n", default_opts()),
        SEMANTIC_ERROR_INVALID_C_ABI_TYPE, "IMPL-4 forward Late in C ABI func type"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "struct Self { cb: &func(Self) cdecl, v: V }\nvariant V: u8 { A }\n", default_opts()),
        SEMANTIC_ERROR_INVALID_C_ABI_TYPE, "IMPL-4 self-ref struct in C ABI func type"
    );

    /* IMPL-5: @public generic static require exposing @internal type -> 104 */
    assert_err_res(
        run_single_app(sm, ast, out, "struct Secret { x: i32 }\n@public func f$[T]() require (@is_type(T, Secret)) {}\n", default_opts()),
        SEMANTIC_ERROR_PUBLIC_EXPOSES_INTERNAL, "IMPL-5 public generic func static require exposure"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "struct Secret { x: i32 }\n@public struct Box$[T] require (@sizeof(Secret) == 4u) { x: T }\n", default_opts()),
        SEMANTIC_ERROR_PUBLIC_EXPOSES_INTERNAL, "IMPL-5 public generic struct static require exposure"
    );

    /* IMPL-6: Generic assoc let def-time checking & top-level/assoc storage primitive errors */
    assert_err_res(
        run_single_app(sm, ast, out, "struct Box$[T] { v: T }\nlet Box$[T]::BAD: i32 = true;\n", default_opts()),
        SEMANTIC_ERROR_TYPE_MISMATCH, "IMPL-6 uninstantiated generic assoc let bad init"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "struct S { x: i32 }\nlet S::P: &i32 = var 1;\n", default_opts()),
        SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, "IMPL-6 assoc var without storage annotation -> 304"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "let P: &i32 = var 1;\n", default_opts()),
        SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, "IMPL-6 top-level var without storage annotation -> 304"
    );

    /* IMPL-8: Unreachable code INFO 550 deduplication in nested unreachable region and multi-instantiated generic */
    {
        const char *unreach_nested =
            "func h() {}\n"
            "func f() {\n"
            "    return;\n"
            "    if (true) {\n"
            "        return;\n"
            "        h();\n"
            "    }\n"
            "    h();\n"
            "}\n";
        SemanticAnalyzeResult rn = run_single_app(sm, ast, out, unreach_nested, default_opts());
        assert_ok_res(rn, "IMPL-8 nested unreachable");
        TEST_ASSERT_EQUAL_size_t(1u, rn.diagnostics.count);
        TEST_ASSERT_TRUE(has_diag(rn, SEMANTIC_INFO_UNREACHABLE_CODE, DIAGNOSTIC_SEVERITY_INFO));

        const char *unreach_gen =
            "func h() {}\n"
            "func g$[T]() { return; h(); }\n"
            "func run() { g$[u8](); g$[u16](); g$[u32](); }\n";
        SemanticAnalyzeResult rg = run_single_app(sm, ast, out, unreach_gen, default_opts());
        assert_ok_res(rg, "IMPL-8 generic unreachable once");
        TEST_ASSERT_EQUAL_size_t(1u, rg.diagnostics.count);
        TEST_ASSERT_TRUE(has_diag(rg, SEMANTIC_INFO_UNREACHABLE_CODE, DIAGNOSTIC_SEVERITY_INFO));
    }

    /* IMPL-9: @entry on generic func rejected even in TEST build -> 2; generic cdecl concrete C ABI checked at def-time -> 703 */
    assert_err_res(
        run_single_app(sm, ast, out, "@entry func g$[T]() {}\n",
                       make_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_TEST)),
        SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, "IMPL-9 generic @entry in TEST build"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "func g$[T](a: Array$[u8, 4u]) cdecl {}\n", default_opts()),
        SEMANTIC_ERROR_INVALID_C_ABI_TYPE, "IMPL-9 generic cdecl def-time C ABI"
    );

    /* IMPL-10: Def-time @offsetof invalid field in const expr -> 403; named element in variant composite -> 409 */
    assert_err_res(
        run_single_app(sm, ast, out, "struct Box$[T] { v: T }\nfunc f$[T]() require (@offsetof(Box$[T], nope) == 0u) {}\n", default_opts()),
        SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, "IMPL-10 def-time @offsetof bad field"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A: i32 }\nfunc f(): V { return V::A{ x = 1 }; }\n", default_opts()),
        SEMANTIC_ERROR_INVALID_COMPOSITE_LITERAL, "IMPL-10 named elem in variant composite"
    );

    /* IMPL-11: Dependency sub-namespace public descendant visibility (accessible @public vs private-only -> 103) */
    {
        TestUnitSpec core_u[1] = {{"core.ae", kMinimalCoreSource, false}};
        TestUnitSpec dep_u[2] = {
            {"sub/pub_mod.ae", "@public struct Item { v: i32 }\n@public let K: i32 = 42;\n@public func get(): i32 { return K; }\n", false},
            {"hidden/priv_mod.ae", "func secret(): i32 { return 1; }\n", false},
        };
        TestUnitSpec app_ok_u[1] = {
            {"main.ae",
             "let C: i32 = dep::sub::K;\n"
             "func f(): dep::sub::Item { return dep::sub::Item{ v = dep::sub::get() + C }; }\n",
             false},
        };
        TestUnitSpec app_bad_u[1] = {
            {"main.ae", "func f(): i32 { return dep::hidden::secret(); }\n", false},
        };
        SemanticProjectDepInput app_deps[1] = {{AE_STRING_VIEW_LIT("dep"), 1u}};
        TestProjectSpec projs_ok[3];
        memset(projs_ok, 0, sizeof(projs_ok));
        projs_ok[0] = (TestProjectSpec){"core", true, false, NULL, 0, NULL, 0, NULL, 0, core_u, 1};
        projs_ok[1] = (TestProjectSpec){"dep", false, false, NULL, 0, NULL, 0, NULL, 0, dep_u, 2};
        projs_ok[2] = (TestProjectSpec){"app", false, true, app_deps, 1, NULL, 0, NULL, 0, app_ok_u, 1};
        assert_ok_res(run_projects(sm, ast, out, projs_ok, 3, default_opts()), "IMPL-11 dep subns public ok");

        TestProjectSpec projs_bad[3];
        memcpy(projs_bad, projs_ok, sizeof(projs_ok));
        projs_bad[2].units = app_bad_u;
        assert_err_res(
            run_projects(sm, ast, out, projs_bad, 3, default_opts()),
            SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, "IMPL-11 dep subns private-only -> 103"
        );
    }

    /* IMPL-12: Cross-project generic capability forwarding preserves caller-verified visibility,
     * while direct concrete-type visibility still refuses cross-project penetration -> 103 */
    {
        TestUnitSpec core_u[1] = {{"core.ae", kMinimalCoreSource, false}};
        TestUnitSpec dep_u[1] = {
            {"lib.ae",
             "@public struct Secret { @internal v: i32 }\n"
             "func Secret::hack(s: Secret): i32 { return s.v; }\n"
             "func leaf$[S](x: &S): i32 require S::run(&S): i32 { return S::run(x); }\n"
             "func mid$[S](x: &S): i32 require S::run(&S): i32 { let f: &func(&S): i32 = leaf$[S]; return f(x); }\n"
             "@public func outer$[S](x: &S): i32 require S::run(&S): i32 { return mid$[S](x); }\n"
             "@public func run_hack$[T](s: T): i32 require T::hack(T): i32 { return T::hack(s); }\n",
             false},
        };
        TestUnitSpec app_ok_u[1] = {
            {"main.ae",
             "struct LocalSink { v: i32 }\n"
             "func LocalSink::run(s: &LocalSink): i32 { return *(s.v); }\n"
             "func entry(): i32 { let s: &LocalSink = var LocalSink{ v = 7 }; return dep::outer$[LocalSink](s); }\n",
             false},
        };
        TestUnitSpec app_bad_u[1] = {
            {"main.ae",
             "func bad(s: dep::Secret): i32 { return dep::run_hack$[dep::Secret](s); }\n",
             false},
        };
        SemanticProjectDepInput app_deps[1] = {{AE_STRING_VIEW_LIT("dep"), 1u}};
        TestProjectSpec projs_ok[3];
        memset(projs_ok, 0, sizeof(projs_ok));
        projs_ok[0] = (TestProjectSpec){"core", true, false, NULL, 0, NULL, 0, NULL, 0, core_u, 1};
        projs_ok[1] = (TestProjectSpec){"dep", false, false, NULL, 0, NULL, 0, NULL, 0, dep_u, 1};
        projs_ok[2] = (TestProjectSpec){"app", false, true, app_deps, 1, NULL, 0, NULL, 0, app_ok_u, 1};
        assert_ok_res(run_projects(sm, ast, out, projs_ok, 3, default_opts()), "IMPL-12 cross-project capability forwarding ok");

        TestProjectSpec projs_bad[3];
        memcpy(projs_bad, projs_ok, sizeof(projs_ok));
        projs_bad[2].units = app_bad_u;
        assert_err_res(
            run_projects(sm, ast, out, projs_bad, 3, default_opts()),
            SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, "IMPL-12 non-forwarded @internal still -> 103"
        );
    }

    /* COMP-04: Generic associated @static/@const self-ref & mutual-ref addresses allowed;
     * generic @thread_local static-init and pure constant cycles still rejected. */
    {
        const char *ok_src =
            "struct GenNode$[T] {\n"
            "    val: T,\n"
            "    next: &GenNode$[T],\n"
            "}\n"
            "@static let GenNode$[T]::SELF: &GenNode$[T] = var GenNode$[T]{\n"
            "    val = @zeroed(T),\n"
            "    next = GenNode$[T]::SELF,\n"
            "};\n"
            "let GenNode$[T]::PTR_ALIAS: &GenNode$[T] = GenNode$[T]::SELF;\n"
            "@static let GenNode$[T]::A: &GenNode$[T] = var GenNode$[T]{\n"
            "    val = @zeroed(T),\n"
            "    next = GenNode$[T]::B,\n"
            "};\n"
            "@static let GenNode$[T]::B: &GenNode$[T] = var GenNode$[T]{\n"
            "    val = @zeroed(T),\n"
            "    next = GenNode$[T]::A,\n"
            "};\n"
            "struct GenConstNode$[T] {\n"
            "    val: T,\n"
            "    next: &readonly GenConstNode$[T],\n"
            "}\n"
            "@const let GenConstNode$[T]::CSELF: &readonly GenConstNode$[T] = var GenConstNode$[T]{\n"
            "    val = @zeroed(T),\n"
            "    next = GenConstNode$[T]::CSELF,\n"
            "};\n"
            "func use_all(): bool {\n"
            "    let p = GenNode$[i32]::SELF;\n"
            "    let q = GenNode$[i32]::PTR_ALIAS;\n"
            "    let a = GenNode$[u64]::A;\n"
            "    let c = GenConstNode$[i32]::CSELF;\n"
            "    return p == q && *(a.next) == GenNode$[u64]::B && *(c.next) == c;\n"
            "}\n";
        assert_ok_res(run_single_app(sm, ast, out, ok_src, default_opts()), "COMP-04 generic assoc @static/@const self & mutual ref");

        const char *tls_src =
            "struct GenTls$[T] { val: T, next: &GenTls$[T] }\n"
            "@thread_local let GenTls$[T]::SELF: &GenTls$[T] = var GenTls$[T]{ val = @zeroed(T), next = GenTls$[T]::SELF };\n"
            "func use_tls(): &GenTls$[i32] { return GenTls$[i32]::SELF; }\n";
        assert_err_res(
            run_single_app(sm, ast, out, tls_src, default_opts()),
            SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER, "COMP-04 generic @thread_local self-ref -> 303"
        );

        const char *cycle_src =
            "struct GenCyc$[T] { x: T }\n"
            "let GenCyc$[T]::C1: i32 = GenCyc$[T]::C2;\n"
            "let GenCyc$[T]::C2: i32 = GenCyc$[T]::C1;\n"
            "func use_cyc(): i32 { return GenCyc$[u8]::C1; }\n";
        assert_err_res(
            run_single_app(sm, ast, out, cycle_src, default_opts()),
            SEMANTIC_ERROR_STATIC_DEPENDENCY_CYCLE, "COMP-04 generic pure const cycle -> 301"
        );
    }

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_test_annotations(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    /* 1. Normal build ignores @test bodies (even calling test-only symbols) and collects 0 tests */
    {
        const char *src =
            "@entry func main() {}\n"
            "@test func inline_t() { nonexistent_testing_dep::assert(true, \"ok\"); }\n"
            "@test @expect_trap(\"div\") func inline_trap() { nonexistent_testing_dep::boom(); }\n";
        SemanticAnalyzeResult r = run_single_app(sm, ast, out, src, default_opts());
        assert_ok_res(r, "TEST-SEM normal build ignores @test bodies");
        TEST_ASSERT_TRUE(r.program->has_entry);
        TEST_ASSERT_EQUAL_size_t(0u, r.program->tests.count);
    }

    /* 2. Test build collects entry @test from [source] + [test] in order, ignores dep @test & @entry */
    {
        TestUnitSpec core_u[1] = {{"core.ae", kMinimalCoreSource, false}};
        TestUnitSpec dep_u[1] = {
            {"dep.ae",
             "@public func add(a: i32, b: i32): i32 { return a + b; }\n"
             "@test func dep_ignored_test() { dep_only_missing_sym(); }\n",
             false},
        };
        TestUnitSpec app_u[3] = {
            {"main.ae",
             "@entry func main() {}\n"
             "@test func root_ok() { let _x: i32 = dep::add(1_i32, 2_i32); }\n",
             false},
            {"math/vec.ae",
             "@test\n"
             "@expect_trap\n"
             "func vec_trap_any() { trap(\"any\"); }\n",
             false},
            {"math/vec_test.ae",
             "@expect_trap(\"division by zero\")\n"
             "@test\n"
             "func vec_trap_msg() { trap(\"division by zero\"); }\n",
             true},
        };
        SemanticProjectDepInput app_deps[1] = {{AE_STRING_VIEW_LIT("dep"), 1u}};
        TestProjectSpec projs[3];
        memset(projs, 0, sizeof(projs));
        projs[0] = (TestProjectSpec){"core", true, false, NULL, 0, NULL, 0, NULL, 0, core_u, 1};
        projs[1] = (TestProjectSpec){"dep", false, false, NULL, 0, NULL, 0, NULL, 0, dep_u, 1};
        projs[2] = (TestProjectSpec){"app", false, true, app_deps, 1, NULL, 0, NULL, 0, app_u, 3};

        SemanticOptions opts = default_opts();
        opts.kind = SEMANTIC_BUILD_KIND_TEST;
        SemanticAnalyzeResult r = run_projects(sm, ast, out, projs, 3, opts);
        assert_ok_res(r, "TEST-SEM test build collects entry tests only");
        TEST_ASSERT_FALSE(r.program->has_entry);
        TEST_ASSERT_EQUAL_size_t(3u, r.program->tests.count);

        TEST_ASSERT_TRUE(ae_string_view_equal(r.program->tests.data[0].qualified_name, AE_STRING_VIEW_LIT("root_ok")));
        TEST_ASSERT_FALSE(r.program->tests.data[0].expect_trap);
        TEST_ASSERT_FALSE(r.program->tests.data[0].has_expect_trap_msg);

        TEST_ASSERT_TRUE(ae_string_view_equal(r.program->tests.data[1].qualified_name, AE_STRING_VIEW_LIT("math::vec_trap_any")));
        TEST_ASSERT_TRUE(r.program->tests.data[1].expect_trap);
        TEST_ASSERT_FALSE(r.program->tests.data[1].has_expect_trap_msg);

        TEST_ASSERT_TRUE(ae_string_view_equal(r.program->tests.data[2].qualified_name, AE_STRING_VIEW_LIT("math::vec_trap_msg")));
        TEST_ASSERT_TRUE(r.program->tests.data[2].expect_trap);
        TEST_ASSERT_TRUE(r.program->tests.data[2].has_expect_trap_msg);
        TEST_ASSERT_TRUE(ae_string_view_equal(r.program->tests.data[2].expect_trap_msg, AE_STRING_VIEW_LIT("division by zero")));
    }

    /* 3. Negative checks (enforced in both normal & test builds) */
    {
        SemanticOptions topts = default_opts();
        topts.kind = SEMANTIC_BUILD_KIND_TEST;

        assert_err_res(run_single_app(sm, ast, out, "@test() func t() {}\n", topts),
                       SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, "TEST-SEM @test() rejected");
        assert_err_res(run_single_app(sm, ast, out, "@expect_trap func t() {}\n", topts),
                       SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, "TEST-SEM @expect_trap without @test rejected");
        assert_err_res(run_single_app(sm, ast, out, "@test @expect_trap() func t() {}\n", topts),
                       SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, "TEST-SEM @expect_trap() empty parens rejected");
        assert_err_res(run_single_app(sm, ast, out, "@test @expect_trap(\"\") func t() {}\n", topts),
                       SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, "TEST-SEM @expect_trap empty string rejected");
        assert_err_res(run_single_app(sm, ast, out, "@public @test func t() {}\n", topts),
                       SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS, "TEST-SEM @public @test rejected");
        assert_err_res(run_single_app(sm, ast, out, "@entry @test func t() {}\n", topts),
                       SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS, "TEST-SEM @entry @test rejected");
        assert_err_res(run_single_app(sm, ast, out, "@test func t(x: i32) {}\n", topts),
                       SEMANTIC_ERROR_INVALID_TEST_SIGNATURE, "TEST-SEM param rejected");
        assert_err_res(run_single_app(sm, ast, out, "@test func t(): i32 { return 1_i32; }\n", topts),
                       SEMANTIC_ERROR_INVALID_TEST_SIGNATURE, "TEST-SEM return type rejected");
        assert_err_res(run_single_app(sm, ast, out, "@test func t$[T]() {}\n", topts),
                       SEMANTIC_ERROR_INVALID_TEST_SIGNATURE, "TEST-SEM generic rejected");
        assert_err_res(run_single_app(sm, ast, out, "@test func t() cdecl {}\n", topts),
                       SEMANTIC_ERROR_INVALID_TEST_SIGNATURE, "TEST-SEM cdecl rejected");
        assert_err_res(run_single_app(sm, ast, out, "struct S { x: i32 }\n@test func S::t() {}\n", topts),
                       SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, "TEST-SEM associated func rejected");
    }

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_simd_and_mask(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();
    SemanticOptions opts = default_opts();

    /* Valid 128b/256b/512b SIMD + const zeroed + capability require */
    {
        const char *ok_src =
            "@const let C_VEC: &readonly Simd$[u8, 16u] = var @zeroed(Simd$[u8, 16u]);\n"
            "@const let C_MASK: &readonly SimdMask$[u32, 4u] = var @zeroed(SimdMask$[u32, 4u]);\n"
            "func run_div$[V](x: V, y: V): V require V::div(V, V): V { return V::div(x, y); }\n"
            "func demo(a: Simd$[f32, 8u], b: Simd$[f32, 8u]): f32 {\n"
            "    let c = Simd$[f32, 8u]::mul_add(a, b, Simd$[f32, 8u]::splat(1.0_f32));\n"
            "    let lo = Simd$[f32, 8u]::low_half(c);\n"
            "    let s = run_div$[Simd$[f32, 4u]](lo, Simd$[f32, 4u]::splat(2.0_f32));\n"
            "    let big = Simd$[f32, 16u]::from_halves(c, c);\n"
            "    let m = @bitcast(SimdMask$[u32, 4u], Array$[u32, 4u]{ 0xFFFF_FFFF_u32, 0_u32, 0_u32, 0xFFFF_FFFF_u32 });\n"
            "    let _any = SimdMask$[u32, 4u]::any(m);\n"
            "    return Simd$[f32, 4u]::reduce_add(s) + Simd$[f32, 16u]::reduce_add(big);\n"
            "}\n";
        assert_ok_res(run_single_app(sm, ast, out, ok_src, opts), "SIMD valid 128b/256b/512b");
    }

    /* Invalid Simd/SimdMask type instantiations rejected by static require */
    assert_err_res(run_single_app(sm, ast, out, "func f(x: Simd$[f32, 2u]) {}\n", opts),
                   SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "SIMD 8B rejected");
    assert_err_res(run_single_app(sm, ast, out, "func f(x: Simd$[f32, 6u]) {}\n", opts),
                   SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "SIMD non-pow2 rejected");
    assert_err_res(run_single_app(sm, ast, out, "func f(x: Simd$[u8, 128u]) {}\n", opts),
                   SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "SIMD 128B rejected");
    assert_err_res(run_single_app(sm, ast, out, "func f(x: Simd$[bool, 16u]) {}\n", opts),
                   SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "SIMD bool elem rejected");
    assert_err_res(run_single_app(sm, ast, out, "func f(x: Simd$[usize, 4u]) {}\n", opts),
                   SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "SIMD usize elem rejected");

    /* Method-level require filtering */
    assert_err_res(run_single_app(sm, ast, out, "func f(x: Simd$[u32, 4u]): Simd$[u32, 4u] { return Intrinsics::simd_sqrt$[u32, 4u](x); }\n", opts),
                   SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "Intrinsics::simd_sqrt u32 rejected");
    assert_err_res(run_single_app(sm, ast, out, "func f(a: Simd$[i32, 4u], b: Simd$[i32, 4u], c: Simd$[i32, 4u]): Simd$[i32, 4u] { return Intrinsics::simd_fma$[i32, 4u](a, b, c); }\n", opts),
                   SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "Intrinsics::simd_fma i32 rejected");
    assert_err_res(run_single_app(sm, ast, out, "func f(x: Simd$[u32, 4u]): Simd$[u32, 4u] { return Intrinsics::simd_floor$[u32, 4u](x); }\n", opts),
                   SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "Intrinsics::simd_floor u32 rejected");
    assert_err_res(run_single_app(sm, ast, out, "func f(x: Simd$[u8, 16u]): Simd$[u8, 16u] { return Simd$[u8, 16u]::negate(x); }\n", opts),
                   SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "SIMD u8::negate rejected");
    assert_err_res(run_single_app(sm, ast, out, "func f(x: Simd$[f32, 4u]): Simd$[f32, 4u] { return Simd$[f32, 4u]::bit_not(x); }\n", opts),
                   SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "SIMD f32::bit_not rejected");
    assert_err_res(run_single_app(sm, ast, out, "func f(x: Simd$[f32, 4u]) { let _h = Simd$[f32, 4u]::low_half(x); }\n", opts),
                   SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "SIMD 128b low_half rejected");
    assert_err_res(run_single_app(sm, ast, out, "func f(x: Simd$[u8, 32u], i: Simd$[u8, 32u]) { let _r = Simd$[u8, 32u]::swizzle(x, i); }\n", opts),
                   SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "SIMD 256b swizzle rejected");
    assert_err_res(run_single_app(sm, ast, out, "func f(x: Simd$[f32, 4u]) { let _r = Simd$[f32, 4u]::splat_lane$[4u](x); }\n", opts),
                   SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "SIMD splat_lane OOB rejected");
    assert_err_res(run_single_app(sm, ast, out, "func f(x: Simd$[u8, 16u]) { let _r = Simd$[u8, 16u]::cast$[u64](x); }\n", opts),
                   SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "SIMD cast 128B target rejected");
    assert_err_res(run_single_app(sm, ast, out, "func f(m: SimdMask$[u8, 16u]) { let _r = SimdMask$[u8, 16u]::cast$[u16](m); }\n", opts),
                   SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, "SimdMask cast width mismatch rejected");

    /* Capability require propagates associated func static require */
    assert_err_res(
        run_single_app(
            sm, ast, out,
            "func run_div$[V](x: V, y: V): V require V::div(V, V): V { return V::div(x, y); }\n"
            "func bad(x: Simd$[i32, 4u]): Simd$[i32, 4u] { return run_div$[Simd$[i32, 4u]](x, x); }\n",
            opts
        ),
        SEMANTIC_ERROR_STATIC_REQUIRE_FAILED,
        "SIMD capability require rejects i32::div"
    );

    /* Operators disabled on Simd / SimdMask */
    assert_err_res(run_single_app(sm, ast, out, "func f(a: Simd$[f32, 4u], b: Simd$[f32, 4u]): Simd$[f32, 4u] { return a + b; }\n", opts),
                   SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, "SIMD operator + rejected");

    /* C ABI rejects Simd/SimdMask by value directly and inside structs */
    assert_err_res(run_single_app(sm, ast, out, "@import(\"ext_v\") func ext_v(x: Simd$[f32, 4u]) cdecl;\n", opts),
                   SEMANTIC_ERROR_INVALID_C_ABI_TYPE, "SIMD direct cdecl rejected");
    assert_err_res(
        run_single_app(sm, ast, out, "struct Wrap { v: Simd$[f32, 4u] }\n@import(\"ext_w\") func ext_w(w: Wrap) cdecl;\n", opts),
        SEMANTIC_ERROR_INVALID_C_ABI_TYPE, "SIMD nested struct cdecl rejected"
    );
    assert_err_res(run_single_app(sm, ast, out, "@import(\"ext_m\") func ext_m(m: SimdMask$[u32, 4u]) cdecl;\n", opts),
                   SEMANTIC_ERROR_INVALID_C_ABI_TYPE, "SimdMask direct cdecl rejected");

    /* S-04: Non-scalar SimdMask compile-time @bitcast rejected as non-constant expression */
    assert_err_res(
        run_single_app(sm, ast, out, "@const let BAD_M: &readonly SimdMask$[u32, 4u] = var @bitcast(SimdMask$[u32, 4u], Array$[u32, 4u]{ 1_u32, 0_u32, 0_u32, 0_u32 });\n", opts),
        SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, "SimdMask const bitcast rejected (non-scalar)"
    );

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_generic_error_dedup_and_scale(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();
    SemanticOptions opts = default_opts();

    /* 1. Broken generic template body caught in Stage 4 must NOT repeat across N instantiations */
    {
        const char *src =
            "func bad_tpl$[T](x: T): i32 {\n"
            "    let _unused: T = x;\n"
            "    let b: bool = 123;\n"
            "    return 0;\n"
            "}\n"
            "func caller(): i32 {\n"
            "    let a = bad_tpl$[i8](1_i8);\n"
            "    let b = bad_tpl$[i16](1_i16);\n"
            "    let c = bad_tpl$[i32](1_i32);\n"
            "    let d = bad_tpl$[i64](1_i64);\n"
            "    let e = bad_tpl$[u8](1_u8);\n"
            "    let f = bad_tpl$[u16](1_u16);\n"
            "    let g = bad_tpl$[u32](1_u32);\n"
            "    let h = bad_tpl$[u64](1_u64);\n"
            "    let i = bad_tpl$[f32](1.0_f32);\n"
            "    let j = bad_tpl$[f64](1.0_f64);\n"
            "    return a + b + c + d + e + f + g + h + i + j;\n"
            "}\n";
        SemanticAnalyzeResult res = run_single_app(sm, ast, out, src, opts);
        TEST_ASSERT_NULL(res.program);
        TEST_ASSERT_EQUAL_UINT64(1u, (uint64_t)res.diagnostics.count);
        TEST_ASSERT_EQUAL_INT(SEMANTIC_ERROR_TYPE_MISMATCH, (int)res.diagnostics.data[0].code);
    }

    /* 2. Instantiation-only error at identical template span across multiple specializations deduplicates to 1 */
    {
        const char *src =
            "func zero_arr$[T, N: usize](x: T): usize {\n"
            "    let _u: T = x;\n"
            "    return @sizeof(Array$[T, N]);\n"
            "}\n"
            "func caller(): usize {\n"
            "    let a = zero_arr$[i32, 0u](1);\n"
            "    let b = zero_arr$[u64, 0u](2_u64);\n"
            "    let c = zero_arr$[f32, 0u](3.0_f32);\n"
            "    return a + b + c;\n"
            "}\n";
        SemanticAnalyzeResult res = run_single_app(sm, ast, out, src, opts);
        TEST_ASSERT_NULL(res.program);
        TEST_ASSERT_EQUAL_UINT64(1u, (uint64_t)res.diagnostics.count);
        TEST_ASSERT_EQUAL_INT(SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, (int)res.diagnostics.data[0].code);
    }

    /* 3. Distinct call-site require failures keep distinct diagnostics (not over-deduplicated) */
    {
        const char *src =
            "func only_wide$[T](x: T): T require (@sizeof(T) >= 4u) { return x; }\n"
            "func caller() {\n"
            "    let _a = only_wide$[u8](1_u8);\n"
            "    let _b = only_wide$[u16](2_u16);\n"
            "    let _c = only_wide$[i8](3_i8);\n"
            "}\n";
        SemanticAnalyzeResult res = run_single_app(sm, ast, out, src, opts);
        TEST_ASSERT_NULL(res.program);
        TEST_ASSERT_EQUAL_UINT64(3u, (uint64_t)res.diagnostics.count);
        for (size_t i = 0; i < 3u; ++i) {
            TEST_ASSERT_EQUAL_INT(SEMANTIC_ERROR_STATIC_REQUIRE_FAILED, (int)res.diagnostics.data[i].code);
        }
    }

    /* 4. Large-scale hash table coverage: repeated symbolic generic apps, many symbols, locals, rodata & instances */
    {
        size_t cap = 65536u;
        char *csrc = (char *)ae_arena_malloc(ast, cap);
        size_t pos = 0;
        pos += (size_t)snprintf(
            csrc + pos, cap - pos,
            "struct Pair$[A, B] { a: A, b: B }\n"
            "func sym_heavy$[T, U, N: usize](\n"
            "    p1: Pair$[T, U],\n"
            "    p2: &readonly Pair$[T, U],\n"
            "    p3: &readonly Array$[Pair$[T, U], 4u],\n"
            "    p4: &readonly Array$[T, N],\n"
            "    cb: &func(Pair$[T, U], &readonly Array$[T, N]): Pair$[U, T]\n"
            "): Pair$[U, T] {\n"
            "    let _q1: Pair$[T, U] = p1;\n"
            "    let _q2: &readonly Pair$[T, U] = p2;\n"
            "    let _q3: &readonly Array$[Pair$[T, U], 4u] = p3;\n"
            "    let _q4: &readonly Array$[T, N] = p4;\n"
            "    let _cb2: &func(Pair$[T, U], &readonly Array$[T, N]): Pair$[U, T] = cb;\n"
            "    return _cb2(_q1, _q4);\n"
            "}\n"
            "func id_const$[N: usize](): usize { return N; }\n"
        );
        for (int i = 0; i < 120; ++i) {
            pos += (size_t)snprintf(
                csrc + pos, cap - pos,
                "func helper_%d(v: usize): usize { return v + %du; }\n", i, i
            );
        }
        pos += (size_t)snprintf(
            csrc + pos, cap - pos,
            "func big_locals(): usize {\n    let acc: &usize = var 0u;\n"
        );
        for (int i = 0; i < 120; ++i) {
            pos += (size_t)snprintf(
                csrc + pos, cap - pos,
                "    let v_%d: usize = id_const$[%du]() + helper_%d(%du);\n"
                "    let s_%d: String = \"shared_rodata_%d\";\n"
                "    set acc = *acc + v_%d + s_%d.len;\n",
                i, i + 1, i, i, i, i % 10, i, i
            );
        }
        pos += (size_t)snprintf(
            csrc + pos, cap - pos,
            "    { let inner_0: usize = 1u; let inner_1: usize = inner_0 + 2u; set acc = *acc + inner_1; }\n"
            "    { let inner_0: usize = 3u; let inner_1: usize = inner_0 + 4u; set acc = *acc + inner_1; }\n"
            "    return *acc;\n"
            "}\n"
        );
        TEST_ASSERT_TRUE(pos < cap);
        SemanticAnalyzeResult res = run_single_app(sm, ast, out, csrc, opts);
        assert_ok_res(res, "Hash table scale & symbolic dedup");
        /* Confirm rodata dedup: 10 unique "shared_rodata_k" strings (plus any core/location rodata) */
        size_t shared_matches = 0;
        for (size_t i = 0; i < res.program->rodata.count; ++i) {
            StringView rv = res.program->rodata.data[i].bytes;
            if (rv.length >= 14u && memcmp(rv.data, "shared_rodata_", 14u) == 0) {
                shared_matches += 1;
            }
        }
        TEST_ASSERT_EQUAL_UINT64(10u, (uint64_t)shared_matches);
    }

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_cold_noinline_and_target_feature(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    /* 1. Valid @cold / @noinline on free, associated, generic, @export, @entry functions */
    {
        const char *src =
            "@public struct S { x: i32 }\n"
            "@cold func f_cold(a: i32): i32 { return a + 1; }\n"
            "@noinline func f_noinline(a: i32): i32 { return a + 2; }\n"
            "@public @cold @noinline func S::slow(self: &readonly S): i32 { return *(self.x); }\n"
            "@cold @noinline func gen_slow$[T](v: T): T { return v; }\n"
            "@export(\"exp_cold\") @cold func exp_cold(x: i32) cdecl: i32 { return x; }\n"
            "@entry @noinline func main() {\n"
            "    let s = var S{ x = 5 };\n"
            "    let _a = f_cold(1) + f_noinline(2) + S::slow(s) + gen_slow$[i32](3) + exp_cold(4);\n"
            "}\n";
        SemanticOptions opts = default_opts();
        SemanticAnalyzeResult res = run_single_app(sm, ast, out, src, opts);
        assert_ok_res(res, "valid @cold / @noinline");

        bool saw_f_cold = false, saw_f_noinline = false, saw_s_slow = false;
        bool saw_gen_slow = false, saw_exp_cold = false, saw_main = false;
        for (size_t i = 0; i < res.program->functions.count; ++i) {
            const SemanticFunction *fn = &res.program->functions.data[i];
            if (fn->project_id == 0u) continue;
            if (ae_string_view_equal(fn->qualified_name, ae_string_view_from_cstr("f_cold"))) {
                TEST_ASSERT_TRUE(fn->is_cold);
                TEST_ASSERT_FALSE(fn->is_noinline);
                saw_f_cold = true;
            } else if (ae_string_view_equal(fn->qualified_name, ae_string_view_from_cstr("f_noinline"))) {
                TEST_ASSERT_FALSE(fn->is_cold);
                TEST_ASSERT_TRUE(fn->is_noinline);
                saw_f_noinline = true;
            } else if (ae_string_view_equal(fn->qualified_name, ae_string_view_from_cstr("S::slow"))) {
                TEST_ASSERT_TRUE(fn->is_cold);
                TEST_ASSERT_TRUE(fn->is_noinline);
                saw_s_slow = true;
            } else if (fn->qualified_name.length >= 8u &&
                       memcmp(fn->qualified_name.data, "gen_slow", 8u) == 0) {
                TEST_ASSERT_TRUE(fn->is_cold);
                TEST_ASSERT_TRUE(fn->is_noinline);
                saw_gen_slow = true;
            } else if (ae_string_view_equal(fn->qualified_name, ae_string_view_from_cstr("exp_cold"))) {
                TEST_ASSERT_TRUE(fn->is_cold);
                TEST_ASSERT_FALSE(fn->is_noinline);
                saw_exp_cold = true;
            } else if (ae_string_view_equal(fn->qualified_name, ae_string_view_from_cstr("main"))) {
                TEST_ASSERT_FALSE(fn->is_cold);
                TEST_ASSERT_TRUE(fn->is_noinline);
                saw_main = true;
            }
        }
        TEST_ASSERT_TRUE(saw_f_cold && saw_f_noinline && saw_s_slow && saw_gen_slow && saw_exp_cold && saw_main);
    }

    /* 2. Negative tests for @cold / @noinline */
    {
        SemanticOptions opts = default_opts();
        const struct {
            const char *src;
            SemanticDiagnosticCode code;
        } cases[] = {
            {"@cold struct Bad { x: i32 }\n", SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET},
            {"@noinline let X: i32 = 1;\n", SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET},
            {"@cold() func f() {}\n", SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS},
            {"@noinline(\"x\") func f() {}\n", SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS},
            {"@cold @cold func f() {}\n", SEMANTIC_ERROR_DUPLICATE_ANNOTATION},
            {"@noinline @noinline func f() {}\n", SEMANTIC_ERROR_DUPLICATE_ANNOTATION},
            {"@cold @import(\"puts\") func c_puts(s: &readonly u8) cdecl: i32;\n", SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS},
            {"@noinline @import(\"puts\") func c_puts(s: &readonly u8) cdecl: i32;\n", SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS},
        };
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
            SemanticAnalyzeResult res = run_single_app(sm, ast, out, cases[i].src, opts);
            TEST_ASSERT_NULL(res.program);
            TEST_ASSERT_TRUE(res.diagnostics.count > 0u);
            TEST_ASSERT_EQUAL_INT((int)cases[i].code, (int)res.diagnostics.data[0].code);
        }
    }

    /* 3. @target_feature("name") const-eval & custom feature mask */
    {
        const char *src =
            "let C_SSE2: bool = @target_feature(\"sse2\");\n"
            "@const let HAS_SSE2: &readonly bool = var C_SSE2;\n"
            "@const let HAS_AVX2: &readonly bool = var @target_feature(\"avx2\");\n"
            "@const let HAS_FMA: &readonly bool = var @target_feature(\"fma\");\n"
            "@const let HAS_NEON: &readonly bool = var @target_feature(\"neon\");\n"
            "func pick(): i32 {\n"
            "    if (@target_feature(\"avx2\")) { return 256; }\n"
            "    if (@target_feature(\"neon\")) { return 128; }\n"
            "    return 16;\n"
            "}\n";

        /* Baseline x86_64: sse2=true, avx2=false, fma=false, neon=false */
        SemanticOptions base_x64 = default_opts();
        SemanticAnalyzeResult r_base = run_single_app(sm, ast, out, src, base_x64);
        assert_ok_res(r_base, "baseline x86_64 @target_feature");
        const SemanticGlobal *g_sse2 = find_global_by_dname(r_base.program, "HAS_SSE2");
        const SemanticGlobal *g_avx2 = find_global_by_dname(r_base.program, "HAS_AVX2");
        const SemanticGlobal *g_fma = find_global_by_dname(r_base.program, "HAS_FMA");
        const SemanticGlobal *g_neon = find_global_by_dname(r_base.program, "HAS_NEON");
        TEST_ASSERT_NOT_NULL(g_sse2);
        TEST_ASSERT_NOT_NULL(g_avx2);
        TEST_ASSERT_NOT_NULL(g_fma);
        TEST_ASSERT_NOT_NULL(g_neon);
        TEST_ASSERT_TRUE(g_sse2->initializer.data.bool_val);
        TEST_ASSERT_FALSE(g_avx2->initializer.data.bool_val);
        TEST_ASSERT_FALSE(g_fma->initializer.data.bool_val);
        TEST_ASSERT_FALSE(g_neon->initializer.data.bool_val);

        /* Custom mask simulating x86-64-v3 */
        SemanticOptions v3_x64 = default_opts();
        v3_x64.target_feature_mask =
            (uint64_t)SEMANTIC_FEATURE_SSE2 | (uint64_t)SEMANTIC_FEATURE_AVX2 | (uint64_t)SEMANTIC_FEATURE_FMA;
        SemanticAnalyzeResult r_v3 = run_single_app(sm, ast, out, src, v3_x64);
        assert_ok_res(r_v3, "v3 x86_64 @target_feature");
        TEST_ASSERT_TRUE(find_global_by_dname(r_v3.program, "HAS_SSE2")->initializer.data.bool_val);
        TEST_ASSERT_TRUE(find_global_by_dname(r_v3.program, "HAS_AVX2")->initializer.data.bool_val);
        TEST_ASSERT_TRUE(find_global_by_dname(r_v3.program, "HAS_FMA")->initializer.data.bool_val);
        TEST_ASSERT_FALSE(find_global_by_dname(r_v3.program, "HAS_NEON")->initializer.data.bool_val);

        /* Baseline aarch64: sse2=false, avx2=false, fma=true, neon=true */
        SemanticOptions arm = make_opts(
            SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU,
            SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_NORMAL
        );
        SemanticAnalyzeResult r_arm = run_single_app(sm, ast, out, src, arm);
        assert_ok_res(r_arm, "baseline aarch64 @target_feature");
        TEST_ASSERT_FALSE(find_global_by_dname(r_arm.program, "HAS_SSE2")->initializer.data.bool_val);
        TEST_ASSERT_FALSE(find_global_by_dname(r_arm.program, "HAS_AVX2")->initializer.data.bool_val);
        TEST_ASSERT_TRUE(find_global_by_dname(r_arm.program, "HAS_FMA")->initializer.data.bool_val);
        TEST_ASSERT_TRUE(find_global_by_dname(r_arm.program, "HAS_NEON")->initializer.data.bool_val);
    }

    /* 4. @target_feature negative tests + dead branch MUST still be type-checked */
    {
        SemanticOptions opts = default_opts();
        const struct {
            const char *src;
            SemanticDiagnosticCode code;
        } cases[] = {
            {"let X: bool = @target_feature(\"unknown_feat\");\n", SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS},
            {"let X: bool = @target_feature(\"AVX2\");\n", SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS},
            {"let X: bool = @target_feature(\"bmi\");\n", SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS},
            {"let X: bool = @target_feature(123);\n", SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS},
            {"let X: bool = @target_feature();\n", SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS},
            {"let X: bool = @target_feature(\"avx2\", \"fma\");\n", SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS},
            {"func f(): i32 { if (@target_feature(\"avx2\")) { let bad: i32 = \"nope\"; return bad; } return 0; }\n", SEMANTIC_ERROR_TYPE_MISMATCH},
        };
        for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
            SemanticAnalyzeResult res = run_single_app(sm, ast, out, cases[i].src, opts);
            TEST_ASSERT_NULL(res.program);
            TEST_ASSERT_TRUE(res.diagnostics.count > 0u);
            TEST_ASSERT_EQUAL_INT((int)cases[i].code, (int)res.diagnostics.data[0].code);
        }
    }

    /* 5. @debug_info() const-eval, explicit overrides, negative args, and Intrinsics::frame_address() */
    {
        const char *src =
            "@const let HAS_DBG: &readonly bool = var @debug_info();\n"
            "func get_fp(): &readonly u8 { return Intrinsics::frame_address(); }\n";

        /* Default in DEBUG -> true */
        SemanticOptions dbg_def = default_opts();
        SemanticAnalyzeResult r1 = run_single_app(sm, ast, out, src, dbg_def);
        assert_ok_res(r1, "@debug_info() debug default");
        TEST_ASSERT_TRUE(r1.program->debug_info_enabled);
        TEST_ASSERT_TRUE(find_global_by_dname(r1.program, "HAS_DBG")->initializer.data.bool_val);

        /* Default in RELEASE -> false */
        SemanticOptions rel_def = make_opts(
            SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU,
            SEMANTIC_BUILD_MODE_RELEASE, SEMANTIC_BUILD_KIND_NORMAL
        );
        SemanticAnalyzeResult r2 = run_single_app(sm, ast, out, src, rel_def);
        assert_ok_res(r2, "@debug_info() release default");
        TEST_ASSERT_FALSE(r2.program->debug_info_enabled);
        TEST_ASSERT_FALSE(find_global_by_dname(r2.program, "HAS_DBG")->initializer.data.bool_val);

        /* Explicit NONE override in DEBUG -> false */
        SemanticOptions dbg_none = dbg_def;
        dbg_none.debug_info = SEMANTIC_DEBUG_INFO_NONE;
        SemanticAnalyzeResult r3 = run_single_app(sm, ast, out, src, dbg_none);
        assert_ok_res(r3, "@debug_info() debug none override");
        TEST_ASSERT_FALSE(r3.program->debug_info_enabled);
        TEST_ASSERT_FALSE(find_global_by_dname(r3.program, "HAS_DBG")->initializer.data.bool_val);

        /* Explicit ENABLED override in RELEASE -> true */
        SemanticOptions rel_on = rel_def;
        rel_on.debug_info = SEMANTIC_DEBUG_INFO_ENABLED;
        SemanticAnalyzeResult r4 = run_single_app(sm, ast, out, src, rel_on);
        assert_ok_res(r4, "@debug_info() release enabled override");
        TEST_ASSERT_TRUE(r4.program->debug_info_enabled);
        TEST_ASSERT_TRUE(find_global_by_dname(r4.program, "HAS_DBG")->initializer.data.bool_val);

        /* Negative tests: rejects any argument; dead branch still statically type-checked */
        assert_err_res(
            run_single_app(sm, ast, out, "let X: bool = @debug_info(\"full\");\n", dbg_def),
            SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS,
            "@debug_info rejects string arg"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "let X: bool = @debug_info(1);\n", dbg_def),
            SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS,
            "@debug_info rejects int arg"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "func f(): i32 { if (@debug_info()) { let bad: i32 = \"nope\"; return bad; } return 0; }\n", rel_def),
            SEMANTIC_ERROR_TYPE_MISMATCH,
            "@debug_info dead branch still type-checked"
        );
    }

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_edge_comprehensive_pass(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();
    SemanticOptions opts = default_opts();

    /* 1. Integer & float edge const-eval */
    {
        const char *code =
            "@const let SH_MOD: &readonly u32 = var 1u32 << 32u;\n"
            "@const let ASR_NEG: &readonly i8 = var -8i8 >> 1u;\n"
            "@const let MIN_I8: &readonly i8 = var -128i8;\n"
            "@const let DBL_NEG_MIN: &readonly i8 = var --128i8;\n"
            "@const let SUBN: &readonly f32 = var 1e-45f32;\n"
            "@const let ZERO_EQ: &readonly bool = var -0.0f32 == 0.0f32;\n"
            "let NAN_V: f32 = 0.0f32 / 0.0f32;\n"
            "@const let NAN_NE: &readonly bool = var NAN_V != NAN_V;\n"
            "@const let NAN_EQ: &readonly bool = var NAN_V == NAN_V;\n"
            "@const let NAN_LT: &readonly bool = var NAN_V < 0.0f32;\n"
            "@const let FTOI_NAN: &readonly i32 = var @ftoi(i32, NAN_V);\n"
            "@const let FTOI_PINF: &readonly i8 = var @ftoi(i8, 1.0f32 / 0.0f32);\n"
            "@const let FTOI_NINF: &readonly i8 = var @ftoi(i8, -1.0f32 / 0.0f32);\n"
            "@const let FTOI_U8_NEG: &readonly u8 = var @ftoi(u8, -1.0f32);\n"
            "@const let FTOI_I64_HI: &readonly i64 = var @ftoi(i64, 1e30);\n"
            "@const let FTOI_I64_LO: &readonly i64 = var @ftoi(i64, -1e30);\n"
            "@const let FTOI_U64_HI: &readonly u64 = var @ftoi(u64, 1e30);\n"
            "let EXACT_NAN: f32 = @bitcast(f32, 0x7FC0_1234u32);\n"
            "@const let NEG_EXACT_NAN: &readonly f32 = var -@ftof(f32, EXACT_NAN);\n";
        SemanticAnalyzeResult r = run_single_app(sm, ast, out, code, opts);
        assert_ok_res(r, "int/float const edges");
        TEST_ASSERT_EQUAL_UINT64(1u, find_global_by_dname(r.program, "SH_MOD")->initializer.data.int_bits);
        TEST_ASSERT_EQUAL_UINT64(0xFCu, find_global_by_dname(r.program, "ASR_NEG")->initializer.data.int_bits);
        TEST_ASSERT_EQUAL_UINT64(0x80u, find_global_by_dname(r.program, "MIN_I8")->initializer.data.int_bits);
        TEST_ASSERT_EQUAL_UINT64(0x80u, find_global_by_dname(r.program, "DBL_NEG_MIN")->initializer.data.int_bits);
        TEST_ASSERT_EQUAL_UINT64(1u, find_global_by_dname(r.program, "SUBN")->initializer.data.float_bits);
        TEST_ASSERT_TRUE(find_global_by_dname(r.program, "ZERO_EQ")->initializer.data.bool_val);
        TEST_ASSERT_TRUE(find_global_by_dname(r.program, "NAN_NE")->initializer.data.bool_val);
        TEST_ASSERT_FALSE(find_global_by_dname(r.program, "NAN_EQ")->initializer.data.bool_val);
        TEST_ASSERT_FALSE(find_global_by_dname(r.program, "NAN_LT")->initializer.data.bool_val);
        TEST_ASSERT_EQUAL_UINT64(0u, find_global_by_dname(r.program, "FTOI_NAN")->initializer.data.int_bits);
        TEST_ASSERT_EQUAL_UINT64(127u, find_global_by_dname(r.program, "FTOI_PINF")->initializer.data.int_bits);
        TEST_ASSERT_EQUAL_UINT64(0x80u, find_global_by_dname(r.program, "FTOI_NINF")->initializer.data.int_bits);
        TEST_ASSERT_EQUAL_UINT64(0u, find_global_by_dname(r.program, "FTOI_U8_NEG")->initializer.data.int_bits);
        TEST_ASSERT_EQUAL_UINT64(0x7FFFFFFFFFFFFFFFull, find_global_by_dname(r.program, "FTOI_I64_HI")->initializer.data.int_bits);
        TEST_ASSERT_EQUAL_UINT64(0x8000000000000000ull, find_global_by_dname(r.program, "FTOI_I64_LO")->initializer.data.int_bits);
        TEST_ASSERT_EQUAL_UINT64(0xFFFFFFFFFFFFFFFFull, find_global_by_dname(r.program, "FTOI_U64_HI")->initializer.data.int_bits);
        TEST_ASSERT_EQUAL_UINT64(0xFFC01234u, find_global_by_dname(r.program, "NEG_EXACT_NAN")->initializer.data.float_bits);

        /* Negative literal & div/rem overflow checks */
        assert_err_res(run_single_app(sm, ast, out, "let X: i8 = -(128i8);\n", opts), SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, "-(128i8)");
        assert_err_res(run_single_app(sm, ast, out, "let X: u8 = -0u8;\n", opts), SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, "-0u8");
        assert_err_res(run_single_app(sm, ast, out, "let X: i8 = -128i8 / -1i8;\n", opts), SEMANTIC_ERROR_CONST_EVAL_FAILURE, "i8 min / -1");
        assert_err_res(run_single_app(sm, ast, out, "let X: i8 = -128i8 % -1i8;\n", opts), SEMANTIC_ERROR_CONST_EVAL_FAILURE, "i8 min % -1");
        assert_err_res(run_single_app(sm, ast, out, "let X: f32 = 1e-50f32;\n", opts), SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, "underflow f32");
        assert_err_res(run_single_app(sm, ast, out, "let X: f32 = 1e39f32;\n", opts), SEMANTIC_ERROR_LITERAL_OUT_OF_RANGE, "overflow f32");
        assert_err_res(run_single_app(sm, ast, out, "let X: u32 = @bitcast(u32, 0.0f32 / 0.0f32);\n", opts), SEMANTIC_ERROR_CONST_INVALID_REPRESENTATION, "arith nan bitcast");
    }

    /* 2. Reference permission narrowing & invariance matrix */
    {
        const char *ok_code =
            "func ok(rw: &i32) {\n"
            "    let ro: &readonly i32 = rw;\n"
            "    let wo: &writeonly i32 = rw;\n"
            "    let n1: &noaccess i32 = ro;\n"
            "    let n2: &noaccess i32 = wo;\n"
            "    let n3: &noaccess i32 = rw;\n"
            "    let cmp: bool = ro == wo && ro == n1 && n2 == n3;\n"
            "}\n";
        assert_ok_res(run_single_app(sm, ast, out, ok_code, opts), "ref narrowing ok");
        assert_err_res(run_single_app(sm, ast, out, "func f(ro: &readonly i32) { let wo: &writeonly i32 = ro; }\n", opts), SEMANTIC_ERROR_TYPE_MISMATCH, "ro->wo");
        assert_err_res(run_single_app(sm, ast, out, "func f(wo: &writeonly i32) { let ro: &readonly i32 = wo; }\n", opts), SEMANTIC_ERROR_TYPE_MISMATCH, "wo->ro");
        assert_err_res(run_single_app(sm, ast, out, "func f(na: &noaccess i32) { let ro: &readonly i32 = na; }\n", opts), SEMANTIC_ERROR_TYPE_MISMATCH, "na->ro");
        assert_err_res(run_single_app(sm, ast, out, "func f(pp: & &i32) { let q: & &readonly i32 = pp; }\n", opts), SEMANTIC_ERROR_TYPE_MISMATCH, "nested ref invariant");
        assert_err_res(run_single_app(sm, ast, out, "func f(a: Array$[&i32, 2u]) { let b: Array$[&readonly i32, 2u] = a; }\n", opts), SEMANTIC_ERROR_TYPE_MISMATCH, "array ref invariant");
    }

    /* 3. Defer control-flow edges */
    {
        const char *ok_defer =
            "func die(): never { trap(\"die\"); }\n"
            "func ok(): i32 {\n"
            "    defer {\n"
            "        let i = var 0;\n"
            "        while (*i < 3) {\n"
            "            set i = *i + 1;\n"
            "            if (*i == 2) { break; }\n"
            "            continue;\n"
            "        }\n"
            "    }\n"
            "    defer die();\n"
            "    return 42;\n"
            "}\n";
        SemanticAnalyzeResult r = run_single_app(sm, ast, out, ok_defer, opts);
        assert_ok_res(r, "defer internal loop & never");
        TEST_ASSERT_FALSE_MESSAGE(has_diag(r, SEMANTIC_INFO_UNREACHABLE_CODE, DIAGNOSTIC_SEVERITY_INFO), "defer never must not mark following stmt unreachable");

        assert_err_res(run_single_app(sm, ast, out, "func f() { while (true) { defer break; } }\n", opts), SEMANTIC_ERROR_INVALID_DEFER_STATEMENT, "defer break escape");
        assert_err_res(run_single_app(sm, ast, out, "func f() { while (true) { defer continue; } }\n", opts), SEMANTIC_ERROR_INVALID_DEFER_STATEMENT, "defer continue escape");
        assert_err_res(run_single_app(sm, ast, out, "func f() { defer return; }\n", opts), SEMANTIC_ERROR_INVALID_DEFER_STATEMENT, "defer return");
        assert_err_res(run_single_app(sm, ast, out, "func f() { defer { defer {} } }\n", opts), SEMANTIC_ERROR_INVALID_DEFER_STATEMENT, "nested defer");
    }

    /* 4. Cross-project direct dependency requirement (app -> service -> model):
     * - Without direct dependency on model, using service::create(), accessing wrap.item,
     *   binding variant payload of type model::Item, or const-eval of model::Item all fail with 109.
     * - Unaccessed public/internal fields & generic passthrough of app's own direct deps succeed.
     * - Adding model under a different key (m2) makes all operations and explicit m2::Item work! */
    {
        TestUnitSpec core_u[1] = {{"core.ae", kMinimalCoreSource, false}};
        TestUnitSpec model_u[1] = {{
            "model.ae",
            "@public struct Item { @public id: u32, @internal secret: u32 }\n"
            "@public func Item::get_id(self: Item): u32 { return self.id; }\n"
            "@public variant Tag: u8 { None, Val: u32 }\n"
            "@public let CONST_ITEM: Item = Item{ id = 11u32, secret = 12u32 };\n"
            "@public func make(): Item { return Item{ id = 7u32, secret = 9u32 }; }\n"
            "@public func make_tag(): Tag { return Tag::Val{ 3u32 }; }\n",
            false
        }};
        TestUnitSpec svc_u[1] = {{
            "service.ae",
            "@public struct Wrap { @public count: u32, @public item: model::Item, @internal secret_item: model::Item }\n"
            "@public variant Holder: u8 { Empty, HasItem: model::Item }\n"
            "@public let SVC_CONST: model::Item = model::CONST_ITEM;\n"
            "@public func Wrap::get_item(self: Wrap): model::Item { return self.item; }\n"
            "@public func make_wrap(): Wrap { return Wrap{ count = 4u32, item = model::make(), secret_item = model::make() }; }\n"
            "@public func make_holder(): Holder { return Holder::HasItem{ model::make() }; }\n"
            "@public func create(): model::Item { return model::make(); }\n"
            "@public func consume(x: model::Item): u32 { return x.id; }\n"
            "@public func create_tag(): model::Tag { return model::make_tag(); }\n"
            "@public func identity$[T](x: T): T { return x; }\n",
            false
        }};
        TestUnitSpec extra_u[1] = {{
            "extra.ae",
            "@public struct Extra { @public v: u32 }\n",
            false
        }};
        SemanticProjectDepInput svc_deps[1] = {{AE_STRING_VIEW_LIT("model"), 1}};
        SemanticProjectDepInput app_deps_no_model[2] = {
            {AE_STRING_VIEW_LIT("service"), 2},
            {AE_STRING_VIEW_LIT("extra"), 3},
        };
        SemanticProjectDepInput app_deps_with_m2[3] = {
            {AE_STRING_VIEW_LIT("service"), 2},
            {AE_STRING_VIEW_LIT("extra"), 3},
            {AE_STRING_VIEW_LIT("m2"), 1},
        };
        TestProjectSpec projs[5];
        memset(projs, 0, sizeof(projs));
        projs[0].project_key = "core"; projs[0].is_core = true; projs[0].units = core_u; projs[0].unit_count = 1;
        projs[1].project_key = "model"; projs[1].units = model_u; projs[1].unit_count = 1;
        projs[2].project_key = "service"; projs[2].deps = svc_deps; projs[2].dep_count = 1; projs[2].units = svc_u; projs[2].unit_count = 1;
        projs[3].project_key = "extra"; projs[3].units = extra_u; projs[3].unit_count = 1;
        projs[4].project_key = "app"; projs[4].is_entry = true; projs[4].deps = app_deps_no_model; projs[4].dep_count = 2; projs[4].unit_count = 1;

        /* 4a. Without direct dep on model: untouched wrap fields, non-binding match, and generic passthrough of extra::Extra are OK */
        TestUnitSpec app_no_touch[1] = {{
            "main.ae",
            "func run(): u32 {\n"
            "    let w = service::make_wrap();\n"
            "    let h = service::make_holder();\n"
            "    let e = service::identity$[extra::Extra](extra::Extra{ v = 2u32 });\n"
            "    let acc = var 0u32;\n"
            "    match (h) ::Empty { set acc = 1u32; } else { set acc = 2u32; }\n"
            "    return w.count + e.v + *acc;\n"
            "}\n",
            false
        }};
        projs[4].units = app_no_touch;
        assert_ok_res(run_projects(sm, ast, out, projs, 5, opts), "no-touch wrap + generic passthrough ok");

        /* 4b. Calling function returning model::Item without direct dep -> 109 */
        TestUnitSpec app_bad_call[1] = {{"main.ae", "func run(): u32 { let item = service::create(); return item.id; }\n", false}};
        projs[4].units = app_bad_call;
        assert_err_res(run_projects(sm, ast, out, projs, 5, opts), SEMANTIC_ERROR_MISSING_DIRECT_DEPENDENCY, "missing direct dep on call");

        /* 4c. Accessing public field of type model::Item without direct dep -> 109 */
        TestUnitSpec app_bad_field[1] = {{"main.ae", "func run(): u32 { return service::make_wrap().item.id; }\n", false}};
        projs[4].units = app_bad_field;
        assert_err_res(run_projects(sm, ast, out, projs, 5, opts), SEMANTIC_ERROR_MISSING_DIRECT_DEPENDENCY, "missing direct dep on field");

        /* 4d. Calling method returning model::Item (discarded as stmt) without direct dep -> 109 */
        TestUnitSpec app_bad_method[1] = {{"main.ae", "func run() { let w = service::make_wrap(); w->get_item(); }\n", false}};
        projs[4].units = app_bad_method;
        assert_err_res(run_projects(sm, ast, out, projs, 5, opts), SEMANTIC_ERROR_MISSING_DIRECT_DEPENDENCY, "missing direct dep on method stmt");

        /* 4e. Binding variant payload of type model::Item without direct dep -> 109 */
        TestUnitSpec app_bad_match[1] = {{"main.ae", "func run() { let h = service::make_holder(); match (h) ::HasItem as it { let _ = it; } ::Empty {} }\n", false}};
        projs[4].units = app_bad_match;
        assert_err_res(run_projects(sm, ast, out, projs, 5, opts), SEMANTIC_ERROR_MISSING_DIRECT_DEPENDENCY, "missing direct dep on match payload");

        /* 4f. Compile-time const touching model::Item without direct dep -> 109 */
        TestUnitSpec app_bad_const[1] = {{"main.ae", "let X: u32 = service::SVC_CONST.id;\nfunc run(): u32 { return X; }\n", false}};
        projs[4].units = app_bad_const;
        assert_err_res(run_projects(sm, ast, out, projs, 5, opts), SEMANTIC_ERROR_MISSING_DIRECT_DEPENDENCY, "missing direct dep on const expr");

        /* 4g. Directly naming undeclared model key -> 102 */
        TestUnitSpec app_bad_path[1] = {{"main.ae", "func run() { let x: model::Item = service::create(); }\n", false}};
        projs[4].units = app_bad_path;
        assert_err_res(run_projects(sm, ast, out, projs, 5, opts), SEMANTIC_ERROR_UNRESOLVED_NAME, "undeclared direct path");

        /* 4h. With direct dep `m2 -> model`, everything works with explicit m2::Item / m2::Tag, while @internal fields stay 103 */
        projs[4].deps = app_deps_with_m2;
        projs[4].dep_count = 3;
        TestUnitSpec app_ok_u[1] = {{
            "main.ae",
            "let X: u32 = service::SVC_CONST.id;\n"
            "func run(): u32 {\n"
            "    let item: m2::Item = service::create();\n"
            "    let id: u32 = item.id;\n"
            "    let mid: u32 = item->get_id();\n"
            "    let tag: m2::Tag = service::create_tag();\n"
            "    let acc = var 0u32;\n"
            "    match (tag) ::Val as v { set acc = v; } ::None {}\n"
            "    if (tag is ::Val) { set acc = *acc + 1u32; }\n"
            "    return service::consume(item) + id + mid + *acc + X;\n"
            "}\n",
            false
        }};
        projs[4].units = app_ok_u;
        assert_ok_res(run_projects(sm, ast, out, projs, 5, opts), "direct dep m2 allows full usage");

        TestUnitSpec app_bad_priv[1] = {{"main.ae", "func run(): u32 { return service::create().secret; }\n", false}};
        projs[4].units = app_bad_priv;
        assert_err_res(run_projects(sm, ast, out, projs, 5, opts), SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, "direct dep still denies @internal field");
    }

    /* 5. Indirect generic recursive instantiation cycle (A$[T] -> &B$[T] -> &A$[&T]) */
    {
        const char *ok_mutual =
            "struct A$[T] { b: &B$[T] }\n"
            "struct B$[T] { a: &A$[T] }\n"
            "func f(p: &A$[i32]) {}\n";
        assert_ok_res(run_single_app(sm, ast, out, ok_mutual, opts), "mutual same-arg generic recursion ok");

        const char *bad_mutual =
            "struct A$[T] { b: &B$[T] }\n"
            "struct B$[T] { a: &A$[&T] }\n"
            "func f(p: &A$[i32]) {}\n";
        assert_err_res(run_single_app(sm, ast, out, bad_mutual, opts), SEMANTIC_ERROR_GENERIC_RECURSIVE_INSTANTIATION, "mutual growing generic recursion");
    }

    /* 6. S-08.4: @entry uniqueness ignored in dep projects, but signature validity is always checked */
    {
        TestUnitSpec core_u[1] = {{"core.ae", kMinimalCoreSource, false}};
        TestUnitSpec dep_ok_u[1] = {{
            "lib.ae",
            "@entry @public func dep_entry1() {}\n"
            "@entry @public func dep_entry2() {}\n",
            false
        }};
        TestUnitSpec app_u[1] = {{
            "main.ae",
            "@entry func main() { dep::dep_entry1(); dep::dep_entry2(); }\n",
            false
        }};
        SemanticProjectDepInput app_deps[1] = {{AE_STRING_VIEW_LIT("dep"), 1}};
        TestProjectSpec projs[3];
        memset(projs, 0, sizeof(projs));
        projs[0].project_key = "core"; projs[0].is_core = true; projs[0].units = core_u; projs[0].unit_count = 1;
        projs[1].project_key = "dep"; projs[1].units = dep_ok_u; projs[1].unit_count = 1;
        projs[2].project_key = "app"; projs[2].is_entry = true; projs[2].deps = app_deps; projs[2].dep_count = 1; projs[2].units = app_u; projs[2].unit_count = 1;
        SemanticAnalyzeResult r = run_projects(sm, ast, out, projs, 3, opts);
        assert_ok_res(r, "valid multiple @entry in dep ok");
        TEST_ASSERT_TRUE(r.program->has_entry);

        TestUnitSpec dep_bad_u[1] = {{
            "lib.ae",
            "@entry @public func dep_bad_entry(x: i32): i32 { return x; }\n",
            false
        }};
        projs[1].units = dep_bad_u;
        assert_err_res(run_projects(sm, ast, out, projs, 3, opts), SEMANTIC_ERROR_INVALID_ENTRY_SIGNATURE, "invalid @entry signature in dep rejected");
    }

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_zeroed_scalar_and_neg_float(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();
    SemanticOptions opts = default_opts();

    /* 1. -@zeroed(f32) and -@zeroed(f64) must be -0.0 with known bits, NOT indeterminate/NaN! */
    {
        const char *neg_code =
            "@const let NEG_Z_F32: &readonly f32 = var -@zeroed(f32);\n"
            "@const let NEG_Z_BITS: &readonly u32 = var @bitcast(u32, -@zeroed(f32));\n"
            "@const let NEG_Z_F64: &readonly f64 = var -@zeroed(f64);\n"
            "@const let NEG_Z_F64_BITS: &readonly u64 = var @bitcast(u64, -@zeroed(f64));\n";
        SemanticAnalyzeResult rn = run_single_app(sm, ast, out, neg_code, opts);
        assert_ok_res(rn, "-@zeroed(f32/f64) bitcast");
        TEST_ASSERT_EQUAL_UINT64(0x80000000ull, find_global_by_dname(rn.program, "NEG_Z_F32")->initializer.data.float_bits);
        TEST_ASSERT_EQUAL_UINT64(0x80000000ull, find_global_by_dname(rn.program, "NEG_Z_BITS")->initializer.data.int_bits);
        TEST_ASSERT_EQUAL_UINT64(0x8000000000000000ull, find_global_by_dname(rn.program, "NEG_Z_F64")->initializer.data.float_bits);
        TEST_ASSERT_EQUAL_UINT64(0x8000000000000000ull, find_global_by_dname(rn.program, "NEG_Z_F64_BITS")->initializer.data.int_bits);
    }

    /* 2. @zeroed(usize) in generic const arg & array length, and @zeroed(bool) in require */
    {
        const char *code =
            "let Z_USIZE: usize = @zeroed(usize);\n"
            "struct Tag$[N: usize] { x: u8 }\n"
            "let T0: Tag$[Z_USIZE] = Tag$[0u]{ x = 1u8 };\n"
            "let T1: Tag$[@zeroed(usize)] = T0;\n";
        SemanticAnalyzeResult r = run_single_app(sm, ast, out, code, opts);
        assert_ok_res(r, "@zeroed(usize) generic const arg");
    }

    /* require (@zeroed(bool)) must fail STATIC_REQUIRE_FAILED, not TYPE_MISMATCH */
    assert_err_res(
        run_single_app(sm, ast, out, "struct Bad$[T] require (@zeroed(bool)) { x: u8 }\n", opts),
        SEMANTIC_ERROR_STATIC_REQUIRE_FAILED,
        "require @zeroed(bool)"
    );
    /* Array$[u8, @zeroed(usize)] must fail STATIC_REQUIRE_FAILED (require N >= 1u), not TYPE_MISMATCH */
    assert_err_res(
        run_single_app(sm, ast, out, "struct BadArr { a: Array$[u8, @zeroed(usize)] }\n", opts),
        SEMANTIC_ERROR_STATIC_REQUIRE_FAILED,
        "Array$[u8, @zeroed(usize)]"
    );

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_stage2_forward_const_types(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();
    SemanticOptions opts = default_opts();

    /* Order-independent forward reference to structs/enums/unions/variants inside Stage 2 layout const exprs */
    const char *code =
        "@align(@etoi(@bitcast(Wrap, 16u)))\n"
        "struct AlignedFwd { x: u8 }\n"
        "struct Holder {\n"
        "    a: Array$[u8, Pair{ x = 2u, y = 3u }.x],\n"
        "    b: Array$[u8, @etoi(@bitcast(Wrap, 4u))],\n"
        "    c: Array$[u8, U{ n = 5u }.n],\n"
        "    d: Array$[u8, @itoi(usize, @bitcast(u8, V::Val{ 6u } is ::Val)) + 5u],\n"
        "}\n"
        "struct Pair { x: usize, y: usize }\n"
        "enum Wrap: usize { A = 16u }\n"
        "union U { n: usize }\n"
        "variant V: u8 { Empty, Val: usize }\n";
    SemanticAnalyzeResult r = run_single_app(sm, ast, out, code, opts);
    assert_ok_res(r, "stage2 forward const composite/bitcast/union/variant/align");
    const SemanticType *ht = find_type_by_name(r.program, "Holder");
    TEST_ASSERT_NOT_NULL(ht);
    TEST_ASSERT_EQUAL_UINT64(17u, ht->size);
    const SemanticType *at = find_type_by_name(r.program, "AlignedFwd");
    TEST_ASSERT_NOT_NULL(at);
    TEST_ASSERT_EQUAL_UINT64(16u, at->align);
    TEST_ASSERT_EQUAL_UINT64(16u, at->size);

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_generic_def_check_dependent_types(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();
    SemanticOptions opts = default_opts();

    /* Uninstantiated generics MUST reject type-invalid dependent const exprs at definition time */
    assert_err_res(run_single_app(sm, ast, out, "struct B1$[N: usize] require (N + true == 0u) { x: u8 }\n", opts), SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, "N + true");
    assert_err_res(run_single_app(sm, ast, out, "struct B2$[N: usize] require (-N == 0u) { x: u8 }\n", opts), SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, "-N");
    assert_err_res(run_single_app(sm, ast, out, "struct B3$[N: usize] require (!N) { x: u8 }\n", opts), SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, "!N");
    assert_err_res(run_single_app(sm, ast, out, "struct B4$[N: usize] require (N << 1 == 0u) { x: u8 }\n", opts), SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, "N << 1i32");
    assert_err_res(run_single_app(sm, ast, out, "struct B5$[N: usize] require (N + 1u) { x: u8 }\n", opts), SEMANTIC_ERROR_TYPE_MISMATCH, "require non-bool usize");
    assert_err_res(run_single_app(sm, ast, out, "struct B6$[N: usize] { a: Array$[u8, N == 1u] }\n", opts), SEMANTIC_ERROR_TYPE_MISMATCH, "array len bool");
    assert_err_res(run_single_app(sm, ast, out, "struct B7$[N: usize] require (@itoi(bool, N) == false) { x: u8 }\n", opts), SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, "@itoi(bool, N)");
    assert_err_res(run_single_app(sm, ast, out, "struct B8$[N: usize] require (@ftoi(usize, N) == 0u) { x: u8 }\n", opts), SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, "@ftoi(usize, N)");
    assert_err_res(run_single_app(sm, ast, out, "struct B9$[N: usize] require ((N + 1u) && true) { x: u8 }\n", opts), SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, "(N+1) && true");
    assert_err_res(run_single_app(sm, ast, out, "struct B10$[N: usize] require (@etoi(N) == 0u) { x: u8 }\n", opts), SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, "@etoi(N)");

    /* Valid dependent array length equivalence & mismatch at instantiation */
    const char *ok_dep_arr =
        "func copy$[N: usize](a: Array$[u8, N + 1u]): Array$[u8, 1u + N] { return a; }\n"
        "func use(): Array$[u8, 4u] { return copy$[3u](Array$[u8, 4u]{ 1u8, 2u8, 3u8, 4u8 }); }\n";
    assert_ok_res(run_single_app(sm, ast, out, ok_dep_arr, opts), "dependent [N+1] == [1+N]");

    const char *bad_dep_arr =
        "func bad$[N: usize](a: Array$[u8, N + 1u]): Array$[u8, N + 2u] { return a; }\n"
        "func use(): Array$[u8, 5u] { return bad$[3u](Array$[u8, 4u]{ 1u8, 2u8, 3u8, 4u8 }); }\n";
    assert_err_res(run_single_app(sm, ast, out, bad_dep_arr, opts), SEMANTIC_ERROR_TYPE_MISMATCH, "dependent [N+1] != [N+2] on inst");

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_short_circuit_bitcast_and_union(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();
    SemanticOptions opts = default_opts();

    const char *code =
        "union U { raw: u8, flag: bool }\n"
        "@const let OK1: &readonly bool = var false && @bitcast(bool, 2u8);\n"
        "@const let OK2: &readonly bool = var false && U{ raw = 2u8 }.flag;\n"
        "@const let OK3: &readonly bool = var true || @bitcast(bool, 2u8);\n";
    SemanticAnalyzeResult r = run_single_app(sm, ast, out, code, opts);
    assert_ok_res(r, "short-circuit skips bitcast & union repr checks");
    TEST_ASSERT_FALSE(find_global_by_dname(r.program, "OK1")->initializer.data.bool_val);
    TEST_ASSERT_FALSE(find_global_by_dname(r.program, "OK2")->initializer.data.bool_val);
    TEST_ASSERT_TRUE(find_global_by_dname(r.program, "OK3")->initializer.data.bool_val);

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_bodyless_duplicate_or_shadowing_params(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();
    SemanticOptions opts = default_opts();

    assert_err_res(
        run_single_app(sm, ast, out, "@import(\"c_dup\") func c_dup(x: i32, x: i32) cdecl;\n", opts),
        SEMANTIC_ERROR_SHADOWING_FORBIDDEN,
        "import duplicate param"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "let G: i32 = 1;\n@import(\"c_sh\") func c_sh(G: i32) cdecl;\n", opts),
        SEMANTIC_ERROR_SHADOWING_FORBIDDEN,
        "import shadowing param"
    );

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_stage2_func_and_import_edges(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();
    SemanticOptions opts = default_opts();

    /* 1. Valid Stage 2 func ref inside composite literal */
    const char *fn_code =
        "func foo() {}\n"
        "struct Pair { f: &func(), n: usize }\n"
        "struct S { a: Array$[u8, Pair{ f = foo, n = 4u }.n] }\n";
    SemanticAnalyzeResult rf = run_single_app(sm, ast, out, fn_code, opts);
    assert_ok_res(rf, "Stage 2 Pair{f=foo, n=4u}.n");
    const SemanticType *st = find_type_by_name(rf.program, "S");
    TEST_ASSERT_NOT_NULL(st);
    TEST_ASSERT_EQUAL_UINT64(4u, st->size);

    /* 2. Cyclic Stage 2 func sig dependency must report STATIC_DEPENDENCY_CYCLE */
    const char *cyc_code =
        "struct Pair { f: &func(Array$[u8, 4u]), n: usize }\n"
        "func foo(x: Array$[u8, Pair{ f = foo, n = 4u }.n]) {}\n";
    assert_err_res(
        run_single_app(sm, ast, out, cyc_code, opts),
        SEMANTIC_ERROR_STATIC_DEPENDENCY_CYCLE,
        "Stage 2 cyclic func sig"
    );

    /* 3. Dynamic-imported func in Stage 2 layout expr must report INVALID_STATIC_INITIALIZER */
    {
        TestUnitSpec core_u[1] = {{"core.ae", kMinimalCoreSource, false}};
        TestUnitSpec app_u[1] = {{
            "main.ae",
            "@import(dynlib, \"dyn_fn\") func dyn_fn() cdecl;\n"
            "struct Pair { f: &func() cdecl, n: usize }\n"
            "struct S { a: Array$[u8, Pair{ f = dyn_fn, n = 4u }.n] }\n",
            false
        }};
        SemanticLibraryInput libs[1] = {{AE_STRING_VIEW_LIT("dynlib"), SEMANTIC_LIBRARY_DYNAMIC}};
        TestProjectSpec projs[2];
        memset(projs, 0, sizeof(projs));
        projs[0].project_key = "core"; projs[0].is_core = true; projs[0].units = core_u; projs[0].unit_count = 1;
        projs[1].project_key = "app"; projs[1].is_entry = true; projs[1].libs = libs; projs[1].lib_count = 1; projs[1].units = app_u; projs[1].unit_count = 1;
        assert_err_res(
            run_projects(sm, ast, out, projs, 2, opts),
            SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER,
            "Stage 2 dynamic import func"
        );
    }

    /* 4. Referencing an @import let in Stage 2 must report NOT_CONSTANT_EXPRESSION, NOT segfault! */
    const char *imp_code =
        "@import(\"ext_x\") let EXT: &i32;\n"
        "struct S { a: Array$[u8, @bitcast(usize, EXT)] }\n";
    assert_err_res(
        run_single_app(sm, ast, out, imp_code, opts),
        SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION,
        "Stage 2 @import let ref"
    );

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_targets_locals_and_capability_forwarding(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    /* 1. Target layout matrix: linux-x86 (align_i64=4) vs windows-x86 (align_i64=8) vs align limits */
    {
        const char *lay_code = "struct P { a: u8, b: i64 }\n";
        SemanticOptions lin32 = make_opts(SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_NORMAL);
        SemanticOptions win32 = make_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_NORMAL);
        SemanticAnalyzeResult rl = run_single_app(sm, ast, out, lay_code, lin32);
        SemanticAnalyzeResult rw = run_single_app(sm, ast, out, lay_code, win32);
        assert_ok_res(rl, "linux-x86 layout");
        assert_ok_res(rw, "windows-x86 layout");
        const SemanticType *pl = find_type_by_name(rl.program, "P");
        const SemanticType *pw = find_type_by_name(rw.program, "P");
        TEST_ASSERT_EQUAL_UINT64(4u, pl->align);
        TEST_ASSERT_EQUAL_UINT64(12u, pl->size);
        TEST_ASSERT_EQUAL_UINT64(4u, pl->data.record.fields.data[1].offset);
        TEST_ASSERT_EQUAL_UINT64(8u, pw->align);
        TEST_ASSERT_EQUAL_UINT64(16u, pw->size);
        TEST_ASSERT_EQUAL_UINT64(8u, pw->data.record.fields.data[1].offset);

        SemanticOptions win64 = make_opts(SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_NORMAL);
        SemanticOptions mac64 = make_opts(SEMANTIC_OS_MACOS, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_DARWIN, SEMANTIC_BUILD_MODE_DEBUG, SEMANTIC_BUILD_KIND_NORMAL);
        assert_err_res(run_single_app(sm, ast, out, "@align(8192u) struct A { x: u8 }\n", win64), SEMANTIC_ERROR_INVALID_ALIGN_VALUE, "win64 align > 4096");
        assert_ok_res(run_single_app(sm, ast, out, "@align(32768u) struct A { x: u8 }\n", mac64), "macos align == 32768");
        assert_err_res(run_single_app(sm, ast, out, "@align(65536u) struct A { x: u8 }\n", mac64), SEMANTIC_ERROR_INVALID_ALIGN_VALUE, "macos align > 32768");
    }

    /* 2. Local let inference & lazy const chain in generics */
    {
        SemanticOptions opts = default_opts();
        const char *ok_local =
            "func f$[N: usize]() require (N >= 1u) {\n"
            "    let m = N * 2u;\n"
            "    let p = var @uninit(Array$[u8, m]);\n"
            "    let q = var 1u16;\n"
            "    set q = 2u16;\n"
            "}\n"
            "func use() { f$[4u](); }\n";
        assert_ok_res(run_single_app(sm, ast, out, ok_local, opts), "local let inference + generic lazy const");

        assert_err_res(
            run_single_app(sm, ast, out, "func g() {}\nfunc f() { let x = g(); }\n", opts),
            SEMANTIC_ERROR_VOID_OR_NEVER_VALUE_USE,
            "let x = void_call()"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "func die(): never { trap(\"die\"); }\nfunc f() { let x = die(); }\n", opts),
            SEMANTIC_ERROR_VOID_OR_NEVER_VALUE_USE,
            "let x = never_call()"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "func f$[T](n: usize) { let k = n + 1u; let a: Array$[u8, k] = @zeroed(Array$[u8, k]); }\n", opts),
            SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION,
            "generic def-check local let depending on runtime param"
        );
    }

    /* 3. Cross-project capability forwarding preserves caller visibility */
    {
        SemanticOptions opts = default_opts();
        TestUnitSpec core_u[1] = {{"core.ae", kMinimalCoreSource, false}};
        TestUnitSpec lib_u[1] = {{
            "lib.ae",
            "@public func call_f$[T](x: T): i32 require T::f(T): i32 { return T::f(x); }\n"
            "@public func forward_f$[T](x: T): i32 require T::f(T): i32 { return call_f$[T](x); }\n",
            false
        }};
        TestUnitSpec app_u[1] = {{
            "main.ae",
            "struct Secret { v: i32 }\n"
            "func Secret::f(x: Secret): i32 { return x.v + 1; }\n"
            "func run(): i32 { return lib::forward_f$[Secret](Secret{ v = 41 }); }\n",
            false
        }};
        SemanticProjectDepInput app_deps[1] = {{AE_STRING_VIEW_LIT("lib"), 1}};
        TestProjectSpec projs[3];
        memset(projs, 0, sizeof(projs));
        projs[0].project_key = "core"; projs[0].is_core = true; projs[0].units = core_u; projs[0].unit_count = 1;
        projs[1].project_key = "lib"; projs[1].units = lib_u; projs[1].unit_count = 1;
        projs[2].project_key = "app"; projs[2].is_entry = true; projs[2].deps = app_deps; projs[2].dep_count = 1; projs[2].units = app_u; projs[2].unit_count = 1;
        assert_ok_res(run_projects(sm, ast, out, projs, 3, opts), "cross-project capability forwarding ok");
    }

    /* 4. Generic associated let: @static mutual self-ref & @thread_local rejected in static init */
    {
        SemanticOptions opts = default_opts();
        const char *ok_glet =
            "struct Node$[T] { next: &Node$[T], val: T }\n"
            "@static let Node$[T]::SELF: &Node$[T] = var Node$[T]{ next = Node$[T]::SELF, val = @zeroed(T) };\n"
            "func use(): &Node$[i32] { return Node$[i32]::SELF; }\n";
        assert_ok_res(run_single_app(sm, ast, out, ok_glet, opts), "generic assoc @static self-ref");

        const char *bad_gtls =
            "struct Holder$[T] { v: T }\n"
            "@thread_local let Holder$[T]::TLS: &T = var @zeroed(T);\n"
            "let BAD: &i32 = Holder$[i32]::TLS;\n";
        assert_err_res(run_single_app(sm, ast, out, bad_gtls, opts), SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER, "generic assoc @thread_local in static init");
    }

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_offset_usize_and_isize(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();

    /* 1. Positive: isize & usize across all 4 ref permissions, generics, and structs on 64-bit & 32-bit */
    {
        const char *ok_src =
            "struct Pair { a: u64, b: u32 }\n"
            "func advance$[T](p: &readonly T, n: usize, d: isize): &readonly T {\n"
            "    return @offset(@offset(p, n), d);\n"
            "}\n"
            "func test_all(rw: &u32, ro: &readonly u32, wo: &writeonly u32, na: &noaccess u32, pr: &Pair, n: usize, d: isize) {\n"
            "    let a: &u32 = @offset(rw, n);\n"
            "    let b: &u32 = @offset(a, d);\n"
            "    let c: &readonly u32 = @offset(ro, 0u);\n"
            "    let e: &readonly u32 = @offset(c, -1i);\n"
            "    let f: &writeonly u32 = @offset(wo, 2u);\n"
            "    let g: &writeonly u32 = @offset(f, -2i);\n"
            "    let h: &noaccess u32 = @offset(na, 3u);\n"
            "    let k: &noaccess u32 = @offset(h, -3i);\n"
            "    let p2: &readonly Pair = advance$[Pair](pr, n, d);\n"
            "    set b = *e;\n"
            "    set g = *p2.b;\n"
            "}\n";
        assert_ok_res(run_single_app(sm, ast, out, ok_src, default_opts()), "@offset usize+isize 64-bit ok");

        SemanticOptions opts32 = default_opts();
        opts32.target.arch = SEMANTIC_ARCH_X86;
        assert_ok_res(run_single_app(sm, ast, out, ok_src, opts32), "@offset usize+isize 32-bit ok");
    }

    /* 2. Negative: fixed-width ints (i32/u32/i64/u64), bool, symbolic T, incomplete pointee, perm escalation, const_eval */
    {
        SemanticOptions opts64 = default_opts();
        SemanticOptions opts32 = default_opts();
        opts32.target.arch = SEMANTIC_ARCH_X86;

        assert_err_res(
            run_single_app(sm, ast, out, "func f(p: &u8): &u8 { return @offset(p, 1); }\n", opts64),
            SEMANTIC_ERROR_TYPE_MISMATCH, "@offset rejects i32 on 64-bit"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "func f(p: &u8): &u8 { return @offset(p, 1); }\n", opts32),
            SEMANTIC_ERROR_TYPE_MISMATCH, "@offset rejects i32 on 32-bit"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "func f(p: &u8): &u8 { return @offset(p, 1u32); }\n", opts32),
            SEMANTIC_ERROR_TYPE_MISMATCH, "@offset rejects u32 on 32-bit"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "func f(p: &u8): &u8 { return @offset(p, 1u64); }\n", opts64),
            SEMANTIC_ERROR_TYPE_MISMATCH, "@offset rejects u64 on 64-bit"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "func f(p: &u8): &u8 { return @offset(p, 1i64); }\n", opts64),
            SEMANTIC_ERROR_TYPE_MISMATCH, "@offset rejects i64 on 64-bit"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "func f(p: &u8): &u8 { return @offset(p, true); }\n", opts64),
            SEMANTIC_ERROR_TYPE_MISMATCH, "@offset rejects bool"
        );
        assert_err_res(
            run_single_app(
                sm, ast, out,
                "func f$[N](p: &u8, n: N): &u8 require (@is_type(N, usize, isize)) { return @offset(p, n); }\n",
                opts64
            ),
            SEMANTIC_ERROR_TYPE_MISMATCH, "@offset rejects generic type param even with require"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "struct Inc;\nfunc f(p: &Inc): &Inc { return @offset(p, 1u); }\n", opts64),
            SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, "@offset rejects incomplete pointee with usize"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "func f(p: &readonly u8): &u8 { return @offset(p, 1u); }\n", opts64),
            SEMANTIC_ERROR_TYPE_MISMATCH, "@offset preserves readonly with usize"
        );
        assert_err_res(
            run_single_app(
                sm, ast, out,
                "@static let ARR: &Array$[u8, 4u] = var @zeroed(Array$[u8, 4u]);\n"
                "let BAD: &u8 = @offset(ARR[0u], 1u);\n",
                opts64
            ),
            SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, "@offset with usize forbidden in const/static init"
        );
    }

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_ascii_byte_literal(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();
    SemanticOptions opts = default_opts();

    /* Positive: u8 typing, const_eval, enum, @const arrays, require, and 'b' identifier coexistence */
    {
        const char *ok_src =
            "@const let MAGIC: &readonly Array$[u8, 4u] = var Array$[u8, 4u]{ b'A', b'E', b'K', b'V' };\n"
            "enum AsciiTok: u8 {\n"
            "    Nul = b'\\0',\n"
            "    Tab = b'\\t',\n"
            "    Lf = b'\\n',\n"
            "    Cr = b'\\r',\n"
            "    Quote = b'\\'',\n"
            "    DQuote = b'\"',\n"
            "    EscDQuote = b'\\\"',\n"
            "    Slash = b'\\\\',\n"
            "    Del = b'\\x7F',\n"
            "}\n"
            "func check_const$[N: usize](): usize\n"
            "    require (b'A' == 65u8 && b'0' == 48u8 && b'\\0' == 0u8 && b'\\n' == 10u8 && b'\\x7F' == 127u8 && N == 1u)\n"
            "{\n"
            "    return N;\n"
            "}\n"
            "func is_b(b: u8): bool {\n"
            "    let a = b'a';\n"
            "    let _n = check_const$[1u]();\n"
            "    return b == b'b' || b == a || b == (*MAGIC)[0u];\n"
            "}\n";
        assert_ok_res(run_single_app(sm, ast, out, ok_src, opts), "ascii byte literal positive");
    }

    /* Negative: type mismatches (not u32, not i8, not i32) and unary minus forbidden on u8 */
    {
        assert_err_res(
            run_single_app(sm, ast, out, "let X: u32 = b'A';\n", opts),
            SEMANTIC_ERROR_TYPE_MISMATCH, "b'A' is u8 not u32"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "let X: i8 = b'A';\n", opts),
            SEMANTIC_ERROR_TYPE_MISMATCH, "b'A' is u8 not i8"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "let X: i32 = b'A';\n", opts),
            SEMANTIC_ERROR_TYPE_MISMATCH, "b'A' is u8 not i32"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "let X: u8 = 'A';\n", opts),
            SEMANTIC_ERROR_TYPE_MISMATCH, "'A' remains u32 not u8"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "func f(): u8 { return -b'A'; }\n", opts),
            SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, "unary minus forbidden on b'A'"
        );
        assert_err_res(
            run_single_app(sm, ast, out, "let X: u8 = -b'A';\n", opts),
            SEMANTIC_ERROR_INVALID_OPERATOR_TYPES, "const unary minus forbidden on b'A'"
        );
    }

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_match_and_variant_shorthand(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();
    SemanticOptions opts = default_opts();

    /* Positive: exhaustive match, multi-case, else, sibling binding reuse, generic variant,
     * reference projection (&V / &readonly V), return completeness, loop break/continue, defer, const-eval is ::Case */
    {
        const char *ok_src =
            "variant Tok: u8 { Eof, Num: i32, Plus, Minus, Ident: usize }\n"
            "let C_IS: bool = Tok::Num{ 7 } is ::Num;\n"
            "func eval_tok(t: Tok): i32 {\n"
            "    match (t)\n"
            "    ::Num as n {\n"
            "        return n;\n"
            "    }\n"
            "    ::Plus, ::Minus {\n"
            "        return 1;\n"
            "    }\n"
            "    ::Ident as id {\n"
            "        return @itoi(i32, id);\n"
            "    }\n"
            "    ::Eof {\n"
            "        return 0;\n"
            "    }\n"
            "}\n"
            "func partial_else(t: Tok): i32 {\n"
            "    match (t)\n"
            "    ::Num as x {\n"
            "        return x;\n"
            "    }\n"
            "    ::Ident as x {\n"
            "        return @itoi(i32, x);\n"
            "    }\n"
            "    else {\n"
            "        return -1;\n"
            "    }\n"
            "}\n"
            "func mutate_tok_ref(p: &Tok) {\n"
            "    match (p)\n"
            "    ::Num as n {\n"
            "        set n = *n + 10;\n"
            "    }\n"
            "    ::Ident as id {\n"
            "        set id = *id + 1u;\n"
            "    }\n"
            "    else {}\n"
            "}\n"
            "func read_tok_ro(p: &readonly Tok): i32 {\n"
            "    match (p)\n"
            "    ::Num as n {\n"
            "        return *n;\n"
            "    }\n"
            "    else {\n"
            "        return 0;\n"
            "    }\n"
            "}\n"
            "func generic_match$[T](opt: Option$[T], fallback: T): T {\n"
            "    match (opt)\n"
            "    ::Some as val {\n"
            "        return val;\n"
            "    }\n"
            "    ::None {\n"
            "        return fallback;\n"
            "    }\n"
            "}\n"
            "func generic_match_ref$[T](opt: &Option$[T], replacement: T): bool {\n"
            "    match (opt)\n"
            "    ::Some as slot {\n"
            "        set slot = replacement;\n"
            "        return true;\n"
            "    }\n"
            "    ::None {\n"
            "        return false;\n"
            "    }\n"
            "}\n"
            "func generic_match_ro$[T](opt: &readonly Option$[T], fallback: T): T {\n"
            "    match (opt)\n"
            "    ::Some as slot {\n"
            "        return *slot;\n"
            "    }\n"
            "    ::None {\n"
            "        return fallback;\n"
            "    }\n"
            "}\n"
            "func match_in_loop_and_defer(t: Tok): i32 {\n"
            "    let acc = var 0;\n"
            "    while (*acc < 10) {\n"
            "        match (t)\n"
            "        ::Num as n {\n"
            "            defer set acc = *acc + n;\n"
            "            break;\n"
            "        }\n"
            "        else {\n"
            "            set acc = *acc + 1;\n"
            "            continue;\n"
            "        }\n"
            "    }\n"
            "    let o = var Option$[i32]::Some{ 5 };\n"
            "    let _ok = generic_match_ref$[i32](o, 8);\n"
            "    let g = generic_match$[i32](*o, 0) + generic_match_ro$[i32](o, 0);\n"
            "    return *acc + g + (if_bool_i32(C_IS));\n"
            "}\n"
            "func if_bool_i32(b: bool): i32 { if (b) { return 1; } return 0; }\n";
        assert_ok_res(run_single_app(sm, ast, out, ok_src, opts), "match value/ref & is ::Case positive");
    }

    /* Negative: non-variant scrutinee (int, &&V, generic T) and non-readable ref (&writeonly / &noaccess) */
    assert_err_res(
        run_single_app(sm, ast, out, "func f(x: i32) { match (x) ::A {} }\n", opts),
        SEMANTIC_ERROR_INVALID_MATCH, "match on i32"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A, B }\nfunc f(pp: &&V) { match (pp) ::A {} ::B {} }\n", opts),
        SEMANTIC_ERROR_INVALID_MATCH, "match rejects &&V double reference"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A, B }\nfunc f(p: &writeonly V) { match (p) ::A {} ::B {} }\n", opts),
        SEMANTIC_ERROR_REFERENCE_PERMISSION_DENIED, "match rejects &writeonly V"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A, B }\nfunc f(p: &noaccess V) { match (p) ::A {} ::B {} }\n", opts),
        SEMANTIC_ERROR_REFERENCE_PERMISSION_DENIED, "match rejects &noaccess V"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A: i32, B }\nfunc f(p: &readonly V) { match (p) ::A as x { set x = 1; } ::B {} }\n", opts),
        SEMANTIC_ERROR_REFERENCE_PERMISSION_DENIED, "match &readonly V projects &readonly payload"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "func f$[T](x: T) { match (x) ::A {} }\n", opts),
        SEMANTIC_ERROR_INVALID_MATCH, "match rejects generic param T"
    );

    /* Negative: unknown case, duplicate case, non-exhaustive, redundant else */
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A, B }\nfunc f(v: V) { match (v) ::A {} ::C {} }\n", opts),
        SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, "match unknown case"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A, B }\nfunc f(v: V) { match (v) ::A {} ::A {} ::B {} }\n", opts),
        SEMANTIC_ERROR_DUPLICATE_MATCH_CASE, "match duplicate across arms"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A, B }\nfunc f(v: V) { match (v) ::A, ::A {} ::B {} }\n", opts),
        SEMANTIC_ERROR_DUPLICATE_MATCH_CASE, "match duplicate in same arm"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A, B, C }\nfunc f(v: V) { match (v) ::A {} ::B {} }\n", opts),
        SEMANTIC_ERROR_NON_EXHAUSTIVE_MATCH, "match missing case"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A, B }\nfunc f(v: V) { match (v) ::A {} ::B {} else {} }\n", opts),
        SEMANTIC_ERROR_REDUNDANT_MATCH_ELSE, "match redundant else"
    );

    /* Negative: binding on unit case, binding in multi-case, shadowing, const use, missing return */
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A, B: i32 }\nfunc f(v: V) { match (v) ::A as x {} ::B {} }\n", opts),
        SEMANTIC_ERROR_INVALID_MATCH, "match binding on unit case"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A: i32, B: i32 }\nfunc f(v: V) { match (v) ::A as x, ::B {} }\n", opts),
        SEMANTIC_ERROR_INVALID_MATCH, "match binding on multi-case arm"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A: i32, B }\nfunc f(v: V, x: i32) { match (v) ::A as x {} ::B {} }\n", opts),
        SEMANTIC_ERROR_SHADOWING_FORBIDDEN, "match binding shadows param"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A: i32, B }\nfunc f(v: V) { match (v) ::A as x { let x = 1; } ::B {} }\n", opts),
        SEMANTIC_ERROR_SHADOWING_FORBIDDEN, "arm let shadows match binding"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A: usize, B }\nfunc f(v: V) { match (v) ::A as n { let _a = var @uninit(Array$[u8, n]); } ::B {} }\n", opts),
        SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, "match binding not compile-time constant"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A, B }\nfunc f(v: V): i32 { match (v) ::A { return 1; } ::B {} }\n", opts),
        SEMANTIC_ERROR_MISSING_RETURN, "match arm falls through"
    );

    /* Negative: is ::Case on ref, unknown case */
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A: i32 }\nfunc f(p: &V): bool { return p is ::A; }\n", opts),
        SEMANTIC_ERROR_INVALID_IS_OR_AS, "is ::Case rejects &V"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A: i32 }\nfunc f(p: &readonly V): bool { return p is ::A; }\n", opts),
        SEMANTIC_ERROR_INVALID_IS_OR_AS, "is ::Case rejects &readonly V"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "variant V: u8 { A: i32 }\nfunc f(v: V): bool { return v is ::Missing; }\n", opts),
        SEMANTIC_ERROR_UNKNOWN_FIELD_OR_CASE, "is ::Missing"
    );

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_storage_var_uninit_and_filled(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();
    SemanticOptions opts = default_opts();

    /* 1. Positive: top-level/assoc @static/@const/@thread_local + @export + local var + @uninit + @filled */
    {
        const char *ok_src =
            "struct Partial { buf: Array$[u8, 64u], len: usize }\n"
            "struct Box$[T] { v: T }\n"
            "@static let Box$[T]::SLOT: &T = var @zeroed(T);\n"
            "@export(\"g_cnt\") @static let G_CNT: &i32 = var 10;\n"
            "@export(\"g_ro\") @const let G_RO: &readonly i32 = var 42;\n"
            "@thread_local let G_TLS: &u64 = var 0_u64;\n"
            "let CONST_FILL: Array$[i32, 4u] = @filled(Array$[i32, 4u], 7);\n"
            "@const let BIG_ZERO_FILL: &readonly Array$[u8, 4096u] = var @filled(Array$[u8, 4096u], 0_u8);\n"
            "@const let PTR_FILL: &readonly Array$[&readonly i32, 4u] = var @filled(Array$[&readonly i32, 4u], G_CNT);\n"
            "func fill_gen$[T, N: usize](x: T): Array$[T, N]\n"
            "    require (N >= 1u)\n"
            "    require ((@filled(Array$[i32, 4u], 9))[2u] == 9)\n"
            "{\n"
            "    let a = var @filled(Array$[T, N], x);\n"
            "    let _u: T = @uninit(T);\n"
            "    return *a;\n"
            "}\n"
            "func run(): i32 {\n"
            "    let p = var Partial{ buf = @uninit(Array$[u8, 64u]), len = 0u };\n"
            "    set p.buf[0u] = 1_u8;\n"
            "    let raw_u = @uninit(i32);\n"
            "    let _discard = raw_u;\n"
            "    let arr = var @filled(Array$[i32, 4u], *G_RO);\n"
            "    let ro_arr = var @filled(Array$[&readonly i32, 2u], G_CNT);\n"
            "    let g = fill_gen$[i32, 3u](5);\n"
            "    let s = Box$[i32]::SLOT;\n"
            "    return (*arr)[0u] + *((*ro_arr)[1u]) + g[2u] + CONST_FILL[3u] + *s + @itoi(i32, (*BIG_ZERO_FILL)[0u]) + *((*PTR_FILL)[0u]);\n"
            "}\n";
        SemanticAnalyzeResult r = run_single_app(sm, ast, out, ok_src, opts);
        assert_ok_res(r, "storage var + @uninit + @filled positive");

        const SemanticGlobal *bz = find_global_by_dname(r.program, "BIG_ZERO_FILL");
        TEST_ASSERT_NOT_NULL(bz);
        TEST_ASSERT_EQUAL_INT(SEMANTIC_CONST_ZERO, bz->initializer.kind);

        const SemanticGlobal *gc = find_global_by_dname(r.program, "G_CNT");
        TEST_ASSERT_NOT_NULL(gc);
        TEST_ASSERT_EQUAL_INT(SEMANTIC_LINKAGE_EXPORT, gc->linkage);
        TEST_ASSERT_EQUAL_INT(SEMANTIC_GLOBAL_STATIC_MUT, gc->storage_kind);
    }

    /* 2. Negative: storage annotation rules & conflict matrix */
    assert_err_res(run_single_app(sm, ast, out, "@static func f() {}\n", opts), SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, "@static on func");
    assert_err_res(run_single_app(sm, ast, out, "@const struct S { a: i32 }\n", opts), SEMANTIC_ERROR_INVALID_ANNOTATION_TARGET, "@const on struct");
    assert_err_res(run_single_app(sm, ast, out, "@static(1) let X: &i32 = var 0;\n", opts), SEMANTIC_ERROR_INVALID_ANNOTATION_ARGS, "@static with args");
    assert_err_res(run_single_app(sm, ast, out, "@static @static let X: &i32 = var 0;\n", opts), SEMANTIC_ERROR_DUPLICATE_ANNOTATION, "duplicate @static");
    assert_err_res(run_single_app(sm, ast, out, "@static @const let X: &readonly i32 = var 0;\n", opts), SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS, "@static + @const");
    assert_err_res(run_single_app(sm, ast, out, "@const @thread_local let X: &readonly i32 = var 0;\n", opts), SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS, "@const + @thread_local");
    assert_err_res(run_single_app(sm, ast, out, "@import(\"c_g\") @static let X: &i32;\n", opts), SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS, "@import + @static");
    assert_err_res(run_single_app(sm, ast, out, "@export(\"tls_g\") @thread_local let X: &i32 = var 0;\n", opts), SEMANTIC_ERROR_CONFLICTING_ANNOTATIONS, "@export + @thread_local");
    assert_err_res(run_single_app(sm, ast, out, "@static let X: &i32 = 0;\n", opts), SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, "@static without var");
    assert_err_res(run_single_app(sm, ast, out, "@static let X: &i32;\n", opts), SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, "@static without init");
    assert_err_res(run_single_app(sm, ast, out, "@const let X: &i32 = var 0;\n", opts), SEMANTIC_ERROR_REFERENCE_PERMISSION_DENIED, "@const with &T");
    assert_err_res(run_single_app(sm, ast, out, "@static let S: &i32 = var 0;\n@export(\"alias_g\") let A: &i32 = S;\n", opts), SEMANTIC_ERROR_INVALID_FFI_DECL, "@export pure ref alias");
    assert_err_res(run_single_app(sm, ast, out, "struct B$[T] { v: T }\n@static let B$[T]::G: &T = @zeroed(T);\n", opts), SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, "generic assoc @static without var");
    assert_err_res(run_single_app(sm, ast, out, "struct B$[T] { v: T }\nlet B$[T]::G: &T = var @zeroed(T);\n", opts), SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, "generic assoc var without @static");

    /* 2b. Negative: `var` expression outside direct `let` initializer -> INVALID_STORAGE_PRIMITIVE (304) */
    assert_err_res(run_single_app(sm, ast, out, "func f() { let _x = (var 0); }\n", opts), SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, "parenthesized (var 0) in local let");
    assert_err_res(run_single_app(sm, ast, out, "func g(p: &i32) { let _p = p; }\nfunc f() { g(var 0); }\n", opts), SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, "var in call arg");
    assert_err_res(run_single_app(sm, ast, out, "func f() { let p = var 0; set p = var 1; }\n", opts), SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, "var in set rhs");
    assert_err_res(run_single_app(sm, ast, out, "func f(): &i32 { return var 0; }\n", opts), SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, "var in return");
    assert_err_res(run_single_app(sm, ast, out, "func f() { var 0; }\n", opts), SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, "var as expr stmt");
    assert_err_res(run_single_app(sm, ast, out, "func f() { let _p = var var 0; }\n", opts), SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, "nested var var");
    assert_err_res(run_single_app(sm, ast, out, "func f() { if (var true) {} }\n", opts), SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, "var in if condition");
    assert_err_res(run_single_app(sm, ast, out, "@static let X: &i32 = (var 0);\n", opts), SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, "parenthesized (var 0) in @static let");
    assert_err_res(run_single_app(sm, ast, out, "@static let X: &&i32 = var var 0;\n", opts), SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, "nested var var in @static let");
    assert_err_res(run_single_app(sm, ast, out, "let S: usize = @sizeof(Array$[u8, var 1u]);\n", opts), SEMANTIC_ERROR_INVALID_STORAGE_PRIMITIVE, "var in const expr");
    /* Positive: &&T / &&readonly T / &&func() in semantic type resolution */
    assert_ok_res(run_single_app(sm, ast, out, "func cb() {}\nfunc f(x: &&readonly i32, fp: &&func()) { let _a = **x; let _b = *fp; }\n", opts), "&&readonly i32 and &&func() in semantic");

    /* 3. Negative: removed old storage builtins -> UNKNOWN_BUILTIN (305) (note: @var() is a syntax error since `var` is a keyword) */
    assert_err_res(run_single_app(sm, ast, out, "func f() { let x = @var_uninit(i32); }\n", opts), SEMANTIC_ERROR_UNKNOWN_BUILTIN, "removed @var_uninit()");
    assert_err_res(run_single_app(sm, ast, out, "let X: &readonly i32 = @const(1);\n", opts), SEMANTIC_ERROR_UNKNOWN_BUILTIN, "removed @const()");
    assert_err_res(run_single_app(sm, ast, out, "let X: &i32 = @thread_local(1);\n", opts), SEMANTIC_ERROR_UNKNOWN_BUILTIN, "removed @thread_local()");

    /* 4. Negative: @uninit(T) rules */
    assert_err_res(run_single_app(sm, ast, out, "let BAD: i32 = @uninit(i32);\n", opts), SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, "@uninit in top-level const");
    assert_err_res(run_single_app(sm, ast, out, "@static let BAD: &i32 = var @uninit(i32);\n", opts), SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, "@uninit in @static init");
    assert_err_res(run_single_app(sm, ast, out, "func f() { let n: usize = @uninit(usize); let a = var @uninit(Array$[u8, n]); }\n", opts), SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, "@uninit in array length");
    assert_err_res(run_single_app(sm, ast, out, "struct Inc;\nfunc f() { let x = @uninit(Inc); }\n", opts), SEMANTIC_ERROR_INCOMPLETE_TYPE_MISUSE, "@uninit incomplete type");
    assert_err_res(run_single_app(sm, ast, out, "func f() { let x = @uninit(i32, i32); }\n", opts), SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, "@uninit bad arity");

    /* 5. Negative: @filled([N]T, elem) rules */
    assert_err_res(run_single_app(sm, ast, out, "func f() { let x = @filled(i32, 0); }\n", opts), SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, "@filled non-array type");
    assert_err_res(run_single_app(sm, ast, out, "func f() { let x = @filled(Array$[i32, 4u]); }\n", opts), SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS, "@filled missing elem");
    assert_err_res(run_single_app(sm, ast, out, "func f() { let x = @filled(Array$[i32, 4u], 1_u8); }\n", opts), SEMANTIC_ERROR_TYPE_MISMATCH, "@filled elem type mismatch");
    assert_err_res(run_single_app(sm, ast, out, "let BAD: Array$[i32, 4u] = @filled(Array$[i32, 4u], 1_u8);\n", opts), SEMANTIC_ERROR_TYPE_MISMATCH, "@filled const elem type mismatch");
    assert_err_res(run_single_app(sm, ast, out, "struct Secret { x: i32 }\n@public func f$[T]() require (@sizeof(Array$[u8, 1u]) == (@filled(Array$[Secret, 1u], @zeroed(Secret)))[0u].x) {}\n", opts), SEMANTIC_ERROR_PUBLIC_EXPOSES_INTERNAL, "@filled public require exposure");

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_receiver_method_call(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();
    SemanticOptions opts = default_opts();

    /* 1. Positive: values, refs, permission narrowing, multi-level ref stripping, incomplete struct,
     *    primitives, Simd, String literal, generic owner + generic method segment, require T::...,
     *    chaining, set target, ExprStmt, defer, and : never return completeness. */
    {
        const char *ok_src =
            "struct OpaqueHandle;\n"
            "func OpaqueHandle::tag(h: &noaccess OpaqueHandle): i32 { return 7; }\n"
            "struct Point { x: i32, y: i32 }\n"
            "let Point::ORIGIN: Point = Point{ x = 0, y = 0 };\n"
            "func Point::sum(p: Point): i32 { return p.x + p.y; }\n"
            "func Point::read_x(p: &readonly Point): i32 { return *(p.x); }\n"
            "func Point::reset(p: &Point) { set p.x = 0; set p.y = 0; }\n"
            "func Point::x_ref(p: &Point): &i32 { return p.x; }\n"
            "func Point::swap_ptr(pp: & &Point, next: &Point) { set pp = next; }\n"
            "func Point::scale(p: Point, k: i32): Point { return Point{ x = p.x * k, y = p.y * k }; }\n"
            "func Point::die(p: Point): never { trap(\"die\"); }\n"
            "struct Box$[T] { val: T }\n"
            "func Box$[T]::get(b: &readonly Box$[T]): T { return *(b.val); }\n"
            "func Box$[T]::set_val(b: &Box$[T], v: T) { set b.val = v; }\n"
            "func Box$[T]::pair$[U](b: &readonly Box$[T], u: U): U { let _v = *(b.val); return u; }\n"
            "struct Holder { pt: Point }\n"
            "func generic_eq$[T](a: T, b: T): bool require T::equal(T, T): bool {\n"
            "    return a->equal(b);\n"
            "}\n"
            "func generic_reset$[T](p: &T) require T::reset(&T) {\n"
            "    p->reset();\n"
            "}\n"
            "func generic_box$[T](b: &Box$[T], v: T): T {\n"
            "    b->set_val(v);\n"
            "    return b->get();\n"
            "}\n"
            "func never_ret(p: Point): i32 {\n"
            "    p->die();\n"
            "}\n"
            "func run(h: &noaccess OpaqueHandle): i32 {\n"
            "    let p = var Point{ x = 3, y = 4 };\n"
            "    let p2 = var Point{ x = 10, y = 20 };\n"
            "    let pp = var p;\n"
            "    pp->swap_ptr(p2);\n"
            "    let s1 = (*p)->scale(2)->sum();\n"
            "    let rx = p->read_x();\n"
            "    set p->x_ref() = 99;\n"
            "    defer p->reset();\n"
            "    let bx = var Box$[i32]{ val = 5 };\n"
            "    let gb = generic_box$[i32](bx, 11);\n"
            "    let pr = bx->pair$[i32](12);\n"
            "    let hd = var Holder{ pt = Point{ x = 1, y = 2 } };\n"
            "    let hx = hd.pt->read_x();\n"
            "    let arr = var Array$[Point, 2u]{ Point{ x = 1, y = 1 }, Point{ x = 2, y = 2 } };\n"
            "    let ax = arr[1u]->read_x();\n"
            "    let tz = u32::MAX->trailing_zeros();\n"
            "    let sl = \"hello\"->sub(1u, 3u);\n"
            "    let sv = Simd$[u32, 4u]::splat(2_u32);\n"
            "    let sv2 = sv->add(sv)->rotate_left$[1u]();\n"
            "    let eq = generic_eq$[u32](1_u32, 1_u32);\n"
            "    generic_reset$[Point](p2);\n"
            "    if (!eq) { return 0; }\n"
            "    return h->tag() + s1 + rx + gb + pr + hx + ax + @itoi(i32, tz) + @itoi(i32, sl.len) + @itoi(i32, sv2->extract(0u));\n"
            "}\n";
        SemanticAnalyzeResult r = run_single_app(sm, ast, out, ok_src, opts);
        assert_ok_res(r, "receiver method call positive");
    }

    /* 2. Cross-project: @internal type via generic require T::equal works; @internal direct method fails */
    {
        const char *lib_code =
            "@public struct PubBox { v: i32 }\n"
            "@public func PubBox::get(b: PubBox): i32 { return b.v; }\n"
            "@internal func PubBox::secret(b: PubBox): i32 { return b.v; }\n"
            "@public func check_eq$[T](a: T, b: T): bool require T::equal(T, T): bool {\n"
            "    return a->equal(b);\n"
            "}\n";
        const char *app_ok =
            "@internal struct PrivKey { k: i32 }\n"
            "@internal func PrivKey::equal(a: PrivKey, b: PrivKey): bool { return a.k == b.k; }\n"
            "func f(): i32 {\n"
            "    let b = lib::PubBox{ v = 42 };\n"
            "    if (lib::check_eq$[PrivKey](PrivKey{ k = 1 }, PrivKey{ k = 1 })) { return b->get(); }\n"
            "    return 0;\n"
            "}\n";
        const char *app_bad =
            "func f(): i32 {\n"
            "    let b = lib::PubBox{ v = 42 };\n"
            "    return b->secret();\n"
            "}\n";

        TestUnitSpec core_u[1] = {{"core.ae", kMinimalCoreSource, false}};
        TestUnitSpec lib_u[1] = {{"lib.ae", lib_code, false}};
        TestUnitSpec app_ok_u[1] = {{"main.ae", app_ok, false}};
        TestUnitSpec app_bad_u[1] = {{"main.ae", app_bad, false}};
        SemanticProjectDepInput deps[1] = {{ae_string_view_from_cstr("lib"), 1u}};

        TestProjectSpec projs[3];
        memset(projs, 0, sizeof(projs));
        projs[0].project_key = "core"; projs[0].is_core = true; projs[0].units = core_u; projs[0].unit_count = 1;
        projs[1].project_key = "lib";  projs[1].units = lib_u; projs[1].unit_count = 1;
        projs[2].project_key = "app";  projs[2].is_entry = true; projs[2].deps = deps; projs[2].dep_count = 1;
        projs[2].units = app_ok_u; projs[2].unit_count = 1;
        assert_ok_res(run_projects(sm, ast, out, projs, 3, opts), "cross-project receiver cap_req ok");

        projs[2].units = app_bad_u;
        assert_err_res(run_projects(sm, ast, out, projs, 3, opts), SEMANTIC_ERROR_INACCESSIBLE_SYMBOL, "cross-project internal method denied");
    }

    /* 3. Negative cases */
    assert_err_res(run_single_app(sm, ast, out,
        "struct P { x: i32 }\nfunc P::reset(p: &P) { set p.x = 0; }\nfunc f() { let p = P{ x = 1 }; p->reset(); }\n", opts),
        SEMANTIC_ERROR_TYPE_MISMATCH, "no auto-ref for value receiver");
    assert_err_res(run_single_app(sm, ast, out,
        "struct P { x: i32 }\nfunc P::get(p: P): i32 { return p.x; }\nfunc f(): i32 { let p = var P{ x = 1 }; return p->get(); }\n", opts),
        SEMANTIC_ERROR_TYPE_MISMATCH, "no auto-deref for ref receiver");
    assert_err_res(run_single_app(sm, ast, out,
        "struct P { x: i32 }\nfunc P::reset(p: &P) { set p.x = 0; }\nfunc f() { let p = var P{ x = 1 }; let pp = var p; pp->reset(); }\n", opts),
        SEMANTIC_ERROR_TYPE_MISMATCH, "no implicit deref on &&P -> &P");
    assert_err_res(run_single_app(sm, ast, out,
        "struct P { x: i32 }\nfunc P::reset(p: &P) { set p.x = 0; }\nfunc f(p: &readonly P) { p->reset(); }\n", opts),
        SEMANTIC_ERROR_TYPE_MISMATCH, "&readonly cannot widen to &");
    assert_err_res(run_single_app(sm, ast, out,
        "struct P { x: i32 }\nfunc P::zero(): P { return P{ x = 0 }; }\nfunc f(): P { let p = P{ x = 1 }; return p->zero(); }\n", opts),
        SEMANTIC_ERROR_ARGUMENT_COUNT_MISMATCH, "0-arg assoc func cannot take receiver");
    assert_err_res(run_single_app(sm, ast, out,
        "func f(): u32 { return 1_u32->MAX(); }\n", opts),
        SEMANTIC_ERROR_NOT_CALLABLE, "assoc let not callable via ->");
    assert_err_res(run_single_app(sm, ast, out,
        "enum Color: u8 { Red = 0_u8 }\nfunc f() { let c = Color::Red; let _x = c->Red(); }\n", opts),
        SEMANTIC_ERROR_UNRESOLVED_NAME, "enum member not callable via ->");
    assert_err_res(run_single_app(sm, ast, out,
        "variant Opt: u8 { None, Some: i32 }\nfunc f() { let o = Opt::None; let _x = o->None(); }\n", opts),
        SEMANTIC_ERROR_UNRESOLVED_NAME, "variant case not callable via ->");
    assert_err_res(run_single_app(sm, ast, out,
        "func f() { let a = Array$[i32, 2u]{ 1, 2 }; let _x = a->len(); }\n", opts),
        SEMANTIC_ERROR_TYPE_MISMATCH, "array value receiver does not auto-ref to &readonly Array");
    assert_err_res(run_single_app(sm, ast, out,
        "func f() { let a = var Array$[i32, 2u]{ 1, 2 }; let _x = a->missing_method(); }\n", opts),
        SEMANTIC_ERROR_UNRESOLVED_NAME, "array unknown assoc method");
    assert_err_res(run_single_app(sm, ast, out,
        "func cb() {}\nfunc f() { let fp: &func() = cb; let _x = fp->run(); }\n", opts),
        SEMANTIC_ERROR_NOT_CALLABLE, "func ref has no assoc methods");
    assert_err_res(run_single_app(sm, ast, out,
        "struct P { x: i32 }\nfunc P::reset(p: &P) { set p.x = 0; }\nfunc f() { let p = var P{ x = 1 }; let _x = p->reset(); }\n", opts),
        SEMANTIC_ERROR_VOID_OR_NEVER_VALUE_USE, "void method used as value");
    assert_err_res(run_single_app(sm, ast, out,
        "func f$[T](x: T) { x->missing(); }\n", opts),
        SEMANTIC_ERROR_UNRESOLVED_NAME, "generic T missing require capability");
    assert_err_res(run_single_app(sm, ast, out,
        "func f$[T](x: T) require T::go(T) { x->go$[i32](); }\n", opts),
        SEMANTIC_ERROR_GENERIC_ARG_COUNT_MISMATCH, "generic args on T capability method forbidden");
    assert_err_res(run_single_app(sm, ast, out,
        "let BAD: u32 = 1_u32->add(2_u32);\n", opts),
        SEMANTIC_ERROR_NOT_CONSTANT_EXPRESSION, "receiver method call in const expr forbidden");

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_array_generic_type(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();
    SemanticOptions opts = default_opts();

    /* 1. Nested struct arrays (must NOT trigger false 607 generic recursive instantiation),
          deferred pointer recursion, receiver methods, and standard contracts */
    {
        const char *ok_code =
            "struct Row { cells: Array$[u8, 16u] }\n"
            "struct Table { rows: Array$[Row, 7u] }\n"
            "struct Node { next: &Array$[Node, 4u], val: u64 }\n"
            "struct CWrap { data: Array$[i32, 4u] }\n"
            "func c_wrap(w: CWrap) cdecl: CWrap { return w; }\n"
            "func check_eq$[T](a: T, b: T): bool require T::equal(T, T): bool { return T::equal(a, b); }\n"
            "func check_hash$[T](x: T, h: &Hasher) require T::hash(T, &Hasher) { T::hash(x, h); }\n"
            "func check_fmt$[T](x: T, w: &Writer): Status require T::format(T, &Writer, String): Status {\n"
            "    return T::format(x, w, \"\");\n"
            "}\n"
            "func use_arrays(h: &Hasher, w: &Writer): usize {\n"
            "    let a = var Array$[u8, 4u]{ 1_u8, 2_u8, 3_u8, 4_u8 };\n"
            "    let b = var Array$[u8, 4u]{ 1_u8, 2_u8, 3_u8, 4_u8 };\n"
            "    let v = a->as_view();\n"
            "    let s = a->as_slice();\n"
            "    s->reverse();\n"
            "    let _eq = check_eq$[Array$[u8, 4u]](*a, *b);\n"
            "    check_hash$[Array$[u8, 4u]](*a, h);\n"
            "    let _st = check_fmt$[Array$[u8, 4u]](*a, w);\n"
            "    return Array$[u8, 4u]::LEN + a->len() + v.len;\n"
            "}\n";
        SemanticAnalyzeResult r = run_single_app(sm, ast, out, ok_code, opts);
        assert_ok_res(r, "Array$[T, N] nested struct, deferred ref recursion, contracts, receiver methods");
        const SemanticType *tbl = find_type_by_name(r.program, "Table");
        TEST_ASSERT_NOT_NULL(tbl);
        TEST_ASSERT_EQUAL_UINT64(112u, tbl->size);
        TEST_ASSERT_EQUAL_UINT64(1u, tbl->align);
        const SemanticType *node = find_type_by_name(r.program, "Node");
        TEST_ASSERT_NOT_NULL(node);
        TEST_ASSERT_EQUAL_UINT64(16u, node->size);
        TEST_ASSERT_EQUAL_UINT64(8u, node->align);
    }

    /* 2. Direct and mutual by-value layout cycles through Array$[T, N] */
    assert_err_res(
        run_single_app(sm, ast, out, "struct Bad { a: Array$[Bad, 2u] }\n", opts),
        SEMANTIC_ERROR_RECURSIVE_TYPE_LAYOUT,
        "direct Array by-value cycle"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "struct A { b: Array$[B, 2u] }\nstruct B { a: Array$[A, 2u] }\n", opts),
        SEMANTIC_ERROR_RECURSIVE_TYPE_LAYOUT,
        "mutual Array by-value cycle"
    );

    /* 3. Incomplete element type rejected in generic arg */
    assert_err_res(
        run_single_app(sm, ast, out, "func f(p: &Array$[Opaque, 4u]) { let _p = p; }\n", opts),
        SEMANTIC_ERROR_INCOMPLETE_TYPE_IN_GENERIC_ARG,
        "Array$[Opaque, 4u] rejected"
    );

    /* 4. Zero-length array rejected by require (N >= 1u) */
    assert_err_res(
        run_single_app(sm, ast, out, "struct Z { a: Array$[u8, 0u] }\n", opts),
        SEMANTIC_ERROR_STATIC_REQUIRE_FAILED,
        "Array$[u8, 0u] rejected"
    );

    /* 5. Direct C ABI return of Array$[T, N] rejected */
    assert_err_res(
        run_single_app(sm, ast, out, "func f() cdecl: Array$[i32, 4u] { return @zeroed(Array$[i32, 4u]); }\n", opts),
        SEMANTIC_ERROR_INVALID_C_ABI_TYPE,
        "C ABI direct Array return rejected"
    );

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

/* ========================================================================= */
/* S-01: Local bindings separated from path containers (subdir & dep key)    */
/* ========================================================================= */
static void test_semantic_s01_local_path_container_separation(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();
    SemanticOptions opts = default_opts();

    TestUnitSpec core_u[1] = {{"core.ae", kMinimalCoreSource, false}};
    TestUnitSpec dep_u[1] = {{
        "dep.ae",
        "@public struct Item { @public v: u32 }\n"
        "@public let MAX: usize = 4u;\n"
        "@public func make(): Item { return Item{ v = 10u32 }; }\n",
        false
    }};
    TestUnitSpec cfg_u[1] = {{
        "config/cfg.ae",
        "@public struct Cfg { @public port: u32 }\n"
        "@public let MAX_LEN: usize = 8u;\n"
        "@public func default(): Cfg { return Cfg{ port = 8080u32 }; }\n",
        false
    }};
    TestUnitSpec ok_units[3] = {
        cfg_u[0],
        {"main.ae",
         "variant Opt: u8 { None, Some: u32 }\n"
         "@import(\"ext_fn\") func ext_fn(config: u32, dep: u32) cdecl;\n"
         "func use_both(config: config::Cfg, dep: dep::Item): u32 {\n"
         "    let buf: Array$[u8, config::MAX_LEN] = @zeroed(Array$[u8, config::MAX_LEN]);\n"
         "    let d_buf: Array$[u8, dep::MAX] = @zeroed(Array$[u8, dep::MAX]);\n"
         "    let _b0: u8 = buf[0u];\n"
         "    let _d0: u8 = d_buf[0u];\n"
         "    return config.port + dep.v + config::default().port + dep::make().v;\n"
         "}\n"
         "func use_locals_and_match(): u32 {\n"
         "    let config: config::Cfg = config::default();\n"
         "    let dep: dep::Item = dep::make();\n"
         "    let o: Opt = Opt::Some{ 5u32 };\n"
         "    let sum = var (config.port + dep.v);\n"
         "    match (o) ::Some as x { set sum = *sum + x; } ::None {}\n"
         "    return *sum;\n"
         "}\n"
         "func match_binds_ns_name(): u32 {\n"
         "    let o: Opt = Opt::Some{ 7u32 };\n"
         "    match (o)\n"
         "    ::Some as config {\n"
         "        return config + config::default().port;\n"
         "    }\n"
         "    ::None {\n"
         "        return 0u32;\n"
         "    }\n"
         "}\n",
         false},
        {"other/use.ae",
         "func sub_fn(config: u32, dep: u32): u32 {\n"
         "    return config + dep + config::default().port + dep::make().v;\n"
         "}\n",
         false},
    };
    SemanticProjectDepInput app_deps[1] = {{AE_STRING_VIEW_LIT("dep"), 1}};
    TestProjectSpec projs[3];
    memset(projs, 0, sizeof(projs));
    projs[0].project_key = "core"; projs[0].is_core = true; projs[0].units = core_u; projs[0].unit_count = 1;
    projs[1].project_key = "dep"; projs[1].units = dep_u; projs[1].unit_count = 1;
    projs[2].project_key = "app"; projs[2].is_entry = true; projs[2].deps = app_deps; projs[2].dep_count = 1;
    projs[2].units = ok_units; projs[2].unit_count = 3;
    assert_ok_res(run_projects(sm, ast, out, projs, 3, opts), "S-01 local/param/import/match separated from subns & dep key");

    /* Negative 1: top-level decl in sub-ns still cannot shadow root subdir or dep key */
    TestUnitSpec bad_subns_decl[2] = {
        cfg_u[0],
        {"other/bad.ae", "let config: u32 = 1u32;\n", false},
    };
    projs[2].units = bad_subns_decl; projs[2].unit_count = 2;
    assert_err_res(run_projects(sm, ast, out, projs, 3, opts), SEMANTIC_ERROR_SHADOWING_FORBIDDEN, "S-01 subns decl cannot shadow root subdir");

    TestUnitSpec bad_dep_decl[2] = {
        cfg_u[0],
        {"other/bad.ae", "func dep() {}\n", false},
    };
    projs[2].units = bad_dep_decl; projs[2].unit_count = 2;
    assert_err_res(run_projects(sm, ast, out, projs, 3, opts), SEMANTIC_ERROR_SHADOWING_FORBIDDEN, "S-01 subns func cannot shadow dep key");

    /* Negative 2: generic param still cannot shadow root subdir or dep key */
    TestUnitSpec bad_gen_param[2] = {
        cfg_u[0],
        {"main.ae", "func g$[config]() {}\n", false},
    };
    projs[2].units = bad_gen_param; projs[2].unit_count = 2;
    assert_err_res(run_projects(sm, ast, out, projs, 3, opts), SEMANTIC_ERROR_SHADOWING_FORBIDDEN, "S-01 generic param cannot shadow root subdir");

    TestUnitSpec bad_gen_dep[2] = {
        cfg_u[0],
        {"main.ae", "func g$[dep]() {}\n", false},
    };
    projs[2].units = bad_gen_dep; projs[2].unit_count = 2;
    assert_err_res(run_projects(sm, ast, out, projs, 3, opts), SEMANTIC_ERROR_SHADOWING_FORBIDDEN, "S-01 generic param cannot shadow dep key");

    /* Negative 3: local binding still cannot shadow root decl/type/func, core root type, or outer local */
    assert_err_res(
        run_single_app(sm, ast, out, "func helper() {}\nfunc f() { let helper: u32 = 1u32; }\n", opts),
        SEMANTIC_ERROR_SHADOWING_FORBIDDEN, "S-01 local cannot shadow root func"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "func f() { let String: u32 = 1u32; }\n", opts),
        SEMANTIC_ERROR_SHADOWING_FORBIDDEN, "S-01 local cannot shadow core type"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "func f() { let x: u32 = 1u32; { let x: u32 = 2u32; } }\n", opts),
        SEMANTIC_ERROR_SHADOWING_FORBIDDEN, "S-01 local cannot shadow outer local"
    );

    /* Negative 4: local_only::foo still reports INVALID_VALUE_EXPRESSION (falls back to local when no path container) */
    assert_err_res(
        run_single_app(sm, ast, out, "func f() { let local_only: u32 = 1u32; let _x = local_only::foo; }\n", opts),
        SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION, "S-01 local_only::foo diagnostic preserved"
    );

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

static void test_semantic_builtin_is_null(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *ast = ae_arena_create();
    Arena *out = ae_arena_create();
    SemanticOptions opts = default_opts();

    /* 1. Positive: all reference permissions, incomplete pointee, func ref,
     *    generic &T and type-param require(@is_ref(T)), compile-time const eval. */
    {
        const char *ok_src =
            "struct Incomplete;\n"
            "@const let G_VAL: &readonly i32 = var 1;\n"
            "let C_NULL_DATA: bool = @is_null(@null(&i32));\n"
            "let C_NULL_RO: bool = @is_null(@null(&readonly Incomplete));\n"
            "let C_NULL_FN: bool = @is_null(@null(&func(i32): i32));\n"
            "let C_NONNULL_NUM: bool = @is_null(@bitcast(&i32, 16u));\n"
            "let C_ZERO_NUM: bool = @is_null(@bitcast(&i32, 0u));\n"
            "func helper(x: i32): i32 { return x + 1; }\n"
            "func gen_ptr$[T](p: &readonly T): bool { return @is_null(p); }\n"
            "func gen_ref_param$[R](p: R): bool require (@is_ref(R)) { return @is_null(p); }\n"
            "func run(inc: &Incomplete, wo: &writeonly i32, na: &noaccess i32, f: &func(i32): i32): bool {\n"
            "    let a = var 42;\n"
            "    let b = @is_null(a) || @is_null(G_VAL) || @is_null(inc) || @is_null(wo) || @is_null(na) || @is_null(f);\n"
            "    let c = gen_ptr$[i32](a) || gen_ref_param$[&i32](a) || gen_ref_param$[&func(i32): i32](helper);\n"
            "    return b || c || C_NULL_DATA || C_NULL_RO || C_NULL_FN || C_NONNULL_NUM || C_ZERO_NUM;\n"
            "}\n";
        SemanticAnalyzeResult r = run_single_app(sm, ast, out, ok_src, opts);
        assert_ok_res(r, "@is_null positive");
    }

    /* 2. Negative: non-ref value, type arg instead of value, wrong arity, relocatable const eval */
    assert_err_res(
        run_single_app(sm, ast, out, "func f(x: i32): bool { return @is_null(x); }\n", opts),
        SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS,
        "@is_null rejects non-ref value"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "let BAD: bool = @is_null(123);\n", opts),
        SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS,
        "@is_null const rejects non-ref"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "func f(): bool { return @is_null(&i32); }\n", opts),
        SEMANTIC_ERROR_INVALID_VALUE_EXPRESSION,
        "@is_null rejects type argument"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "func f(): bool { return @is_null(); }\n", opts),
        SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS,
        "@is_null rejects 0 args"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "func f(a: &i32, b: &i32): bool { return @is_null(a, b); }\n", opts),
        SEMANTIC_ERROR_INVALID_BUILTIN_ARGUMENTS,
        "@is_null rejects 2 args"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "@const let G: &readonly i32 = var 1;\nlet BAD: bool = @is_null(G);\n", opts),
        SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER,
        "@is_null const rejects relocatable global addr"
    );
    assert_err_res(
        run_single_app(sm, ast, out, "func helper() {}\nlet BAD: bool = @is_null(helper);\n", opts),
        SEMANTIC_ERROR_INVALID_STATIC_INITIALIZER,
        "@is_null const rejects relocatable func addr"
    );

    ae_arena_destroy(out);
    ae_arena_destroy(ast);
    ae_source_manager_destroy(sm);
}

int main(int argc, char **argv) {
    setvbuf(stdout, NULL, _IONBF, 0);
    g_exe_path = (argc > 0 && argv != NULL) ? argv[0] : "test_ae_semantic";
    if (argc >= 3 && strcmp(argv[1], "--death") == 0) {
        return run_death_case(argv[2]);
    }

    ensure_real_core_loaded();
    UNITY_BEGIN();
    RUN_TEST(test_semantic_api_01_header_and_isolation);
    RUN_TEST(test_semantic_api_02_preconditions_death);
    RUN_TEST(test_semantic_ns_01_namespaces_core_mount_visibility);
    RUN_TEST(test_semantic_ns_02_duplicates_shadowing_public_exposure);
    RUN_TEST(test_semantic_type_01_layouts_and_align);
    RUN_TEST(test_semantic_type_02_aggregates_incomplete_cycles_tags);
    RUN_TEST(test_semantic_const_01_consts_static_init_local_chain);
    RUN_TEST(test_semantic_const_02_floats_bitcast_union_zeroed);
    RUN_TEST(test_semantic_const_03_queries_location_embed_rodata);
    RUN_TEST(test_semantic_expr_01_literals_ops_composite_narrow_set);
    RUN_TEST(test_semantic_stmt_01_control_flow_defer_reachability);
    RUN_TEST(test_semantic_gen_01_def_check_and_instantiation);
    RUN_TEST(test_semantic_gen_02_requires_capabilities_cycles);
    RUN_TEST(test_semantic_gen_02_extra_cycle_and_visibility);
    RUN_TEST(test_semantic_ffi_01_imports_exports_libraries);
    RUN_TEST(test_semantic_ffi_02_conflicts_c_abi_entry);
    RUN_TEST(test_semantic_core_01_full_real_core_and_negative_contracts);
    RUN_TEST(test_semantic_audit_regressions);
    RUN_TEST(test_semantic_test_annotations);
    RUN_TEST(test_semantic_simd_and_mask);
    RUN_TEST(test_semantic_generic_error_dedup_and_scale);
    RUN_TEST(test_semantic_cold_noinline_and_target_feature);
    RUN_TEST(test_semantic_edge_comprehensive_pass);
    RUN_TEST(test_semantic_zeroed_scalar_and_neg_float);
    RUN_TEST(test_semantic_stage2_forward_const_types);
    RUN_TEST(test_semantic_generic_def_check_dependent_types);
    RUN_TEST(test_semantic_short_circuit_bitcast_and_union);
    RUN_TEST(test_semantic_bodyless_duplicate_or_shadowing_params);
    RUN_TEST(test_semantic_stage2_func_and_import_edges);
    RUN_TEST(test_semantic_targets_locals_and_capability_forwarding);
    RUN_TEST(test_semantic_offset_usize_and_isize);
    RUN_TEST(test_semantic_ascii_byte_literal);
    RUN_TEST(test_semantic_match_and_variant_shorthand);
    RUN_TEST(test_semantic_storage_var_uninit_and_filled);
    RUN_TEST(test_semantic_receiver_method_call);
    RUN_TEST(test_semantic_array_generic_type);
    RUN_TEST(test_semantic_s01_local_path_container_separation);
    RUN_TEST(test_semantic_builtin_is_null);
    int rc = UNITY_END();
    destroy_real_core();
    return rc;
}
