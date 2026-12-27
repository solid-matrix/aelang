#include <ae/project/project.h>
#include <ae/project/project.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <direct.h>
#include <windows.h>
#else
#include <dirent.h>
#include <limits.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <unity.h>

static const char *g_exe_path = NULL;

void setUp(void) {}
void tearDown(void) {}

static void make_dir_one(const char *path) {
#ifdef _WIN32
    (void)_mkdir(path);
#else
    (void)mkdir(path, 0755);
#endif
}

static void make_dirs(const char *path) {
    char buf[1024];
    size_t len = strlen(path);
    TEST_ASSERT_TRUE(len < sizeof(buf));
    memcpy(buf, path, len + 1);
    for (size_t i = 1; i < len; ++i) {
        if (buf[i] == '/' || buf[i] == '\\') {
            char saved = buf[i];
            buf[i] = '\0';
            make_dir_one(buf);
            buf[i] = saved;
        }
    }
    make_dir_one(buf);
}

static void write_bytes_file(const char *path, const uint8_t *bytes, size_t clen) {
    char dir[1024];
    size_t len = strlen(path);
    TEST_ASSERT_TRUE(len < sizeof(dir));
    memcpy(dir, path, len + 1);
    for (size_t i = len; i > 0; --i) {
        if (dir[i - 1] == '/' || dir[i - 1] == '\\') {
            dir[i - 1] = '\0';
            make_dirs(dir);
            break;
        }
    }
    FILE *fp = fopen(path, "wb");
    TEST_ASSERT_NOT_NULL_MESSAGE(fp, path);
    if (clen > 0) {
        TEST_ASSERT_EQUAL_size_t(clen, fwrite(bytes, 1, clen, fp));
    }
    TEST_ASSERT_EQUAL_INT(0, fclose(fp));
}

static void write_text_file(const char *path, const char *content) {
    write_bytes_file(path, (const uint8_t *)content, strlen(content));
}

#ifdef _WIN32
#define ROOT_PREFIX "C:/"
#else
#define ROOT_PREFIX "/"
#endif

static void repository_path(char *root, size_t capacity, const char *relative) {
    char cwd[2048];
#ifdef _WIN32
    TEST_ASSERT_NOT_NULL(_getcwd(cwd, sizeof(cwd)));
#else
    TEST_ASSERT_NOT_NULL(getcwd(cwd, sizeof(cwd)));
#endif
    for (char *p = cwd; *p; ++p) if (*p == '\\') *p = '/';
    int n = snprintf(root, capacity, "%s/%s", cwd, relative);
    TEST_ASSERT_TRUE(n > 0 && (size_t)n < capacity);
}

static ProjectLoadOptions default_opts(void) {
    ProjectLoadOptions o;
    memset(&o, 0, sizeof(o));
    o.target.os = PROJECT_OS_WINDOWS;
    o.target.arch = PROJECT_ARCH_X86_64;
    o.target.abi = PROJECT_ABI_MSVC;
    o.mode = PROJECT_BUILD_MODE_DEBUG;
    o.kind = PROJECT_BUILD_KIND_NORMAL;
    o.repo_root = AE_STRING_VIEW_LIT(ROOT_PREFIX "ae-test-repository-not-present");
    return o;
}

static int run_death_case(const char *name) {
#ifdef _WIN32
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    ProjectLoadOptions opts = default_opts();

    if (strcmp(name, "null_path") == 0) {
        (void)ae_project_load(NULL, &opts, sm, arena);
    } else if (strcmp(name, "null_opts") == 0) {
        (void)ae_project_load("project.ae.toml", NULL, sm, arena);
    } else if (strcmp(name, "null_sm") == 0) {
        (void)ae_project_load("project.ae.toml", &opts, NULL, arena);
    } else if (strcmp(name, "null_arena") == 0) {
        (void)ae_project_load("project.ae.toml", &opts, sm, NULL);
    } else if (strcmp(name, "bad_view") == 0) {
        opts.repo_root = (StringView){NULL, 1};
        (void)ae_project_load("project.ae.toml", &opts, sm, arena);
    } else if (strcmp(name, "bad_enum") == 0) {
        opts.target.os = (ProjectOs)99;
        (void)ae_project_load("project.ae.toml", &opts, sm, arena);
    }

    ae_arena_destroy(arena);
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

    BOOL ok = CreateProcessA(
        NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi
    );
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
    if (pid == 0) {
        _exit(run_death_case(case_name));
    }
    int status = 0;
    TEST_ASSERT_EQUAL_INT(pid, waitpid(pid, &status, 0));
    TEST_ASSERT_TRUE_MESSAGE(WIFSIGNALED(status) || WEXITSTATUS(status) != 0, case_name);
#endif
}

static void assert_load_err(
    const char *cfg_path,
    const ProjectLoadOptions *opts,
    ProjectDiagnosticCode expected_code
) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    ProjectLoadResult r = ae_project_load(cfg_path, opts, sm, arena);
    TEST_ASSERT_NULL_MESSAGE(r.graph, cfg_path);
    TEST_ASSERT_EQUAL_size_t(1, r.diagnostics.count);
    TEST_ASSERT_EQUAL_INT(DIAGNOSTIC_STAGE_PROJECT, r.diagnostics.data[0].stage);
    TEST_ASSERT_EQUAL_INT(DIAGNOSTIC_SEVERITY_ERROR, r.diagnostics.data[0].severity);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE((DiagnosticCode)expected_code, r.diagnostics.data[0].code, cfg_path);
    TEST_ASSERT_NULL(r.diagnostics.data[0].message.data);
    TEST_ASSERT_EQUAL_size_t(0, r.diagnostics.data[0].message.length);
    if (expected_code == PROJECT_ERROR_COPY_TARGET_CONFLICT || expected_code == PROJECT_ERROR_COPY_ARTIFACT_CONFLICT ||
        expected_code == PROJECT_ERROR_DUPLICATE_SOURCE || expected_code == PROJECT_ERROR_DUPLICATE_DEPENDENCY_TARGET ||
        expected_code == PROJECT_ERROR_DUPLICATE_DEPENDENCY_KEY ||
        expected_code == PROJECT_ERROR_INPUT_OUTPUT_CONFLICT || expected_code == PROJECT_ERROR_DIRECTORY_OVERLAP ||
        expected_code == PROJECT_ERROR_DUPLICATE_EMBED_KEY || expected_code == PROJECT_ERROR_DUPLICATE_LIBRARY_KEY) {
        TEST_ASSERT_NOT_NULL(r.primary.config_path.data);
        TEST_ASSERT_NOT_NULL(r.related.config_path.data);
        TEST_ASSERT_NOT_NULL(r.related.field.data);
    }
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_api_and_death(void) {
    ProjectLoadResult (*fn)(const char *, const ProjectLoadOptions *, SourceManager *, Arena *) =
        ae_project_load;
    TEST_ASSERT_NOT_NULL(fn);

    assert_aborts("null_path");
    assert_aborts("null_opts");
    assert_aborts("null_sm");
    assert_aborts("null_arena");
    assert_aborts("bad_enum");
    assert_aborts("bad_view");

    ProjectLoadOptions opts = default_opts();
    assert_load_err("", &opts, PROJECT_ERROR_INVALID_CONFIG_PATH);
    assert_load_err("other.toml", &opts, PROJECT_ERROR_INVALID_CONFIG_PATH);
    assert_load_err("nonexistent_dir/project.ae.toml", &opts, PROJECT_ERROR_CONFIG_NOT_FOUND);
}

static void test_minimal_and_free_metadata(void) {
    /* PROJECT-MIN-001 */
    write_text_file("tmp_proj/min1/project.ae.toml", "");
    write_text_file("tmp_proj/min1/src/main.ae", "func main() {}");

    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    ProjectLoadOptions opts = default_opts();
    ProjectLoadResult r = ae_project_load("tmp_proj/min1/project.ae.toml", &opts, sm, arena);
    TEST_ASSERT_NOT_NULL(r.graph);
    TEST_ASSERT_EQUAL_size_t(0, r.diagnostics.count);
    TEST_ASSERT_EQUAL_size_t(1, r.graph->projects.count);
    TEST_ASSERT_TRUE(r.graph->entry_project->is_entry);
    TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->build_output, AE_STRING_VIEW_LIT("output")));
    TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->build_dir, AE_STRING_VIEW_LIT("build")));
    TEST_ASSERT_EQUAL_size_t(1, r.graph->entry_project->sources.count);
    TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->sources.data[0].rel_path, AE_STRING_VIEW_LIT("main.ae")));

    /* Re-calling with the same SourceManager reuses registered Source without EEXIST */
    ProjectLoadResult r2 = ae_project_load("tmp_proj/min1/project.ae.toml", &opts, sm, arena);
    TEST_ASSERT_NOT_NULL(r2.graph);
    TEST_ASSERT_EQUAL_PTR(r.graph->entry_project->config_source, r2.graph->entry_project->config_source);

    /* PROJECT-MIN-002: free [project] metadata */
    write_text_file(
        "tmp_proj/min2/project.ae.toml",
        "[project]\nname = 123\ncustom_flag = true\n[project.nested]\na = [1, 2]\n"
    );
    write_text_file("tmp_proj/min2/src/a.ae", "");
    ProjectLoadResult r3 = ae_project_load("tmp_proj/min2/project.ae.toml", &opts, sm, arena);
    TEST_ASSERT_NOT_NULL(r3.graph);

    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_schema_targets_and_when(void) {
    ProjectLoadOptions opts = default_opts();

    /* PROJECT-SCHEMA-001 */
    write_text_file("tmp_proj/sc1/project.ae.toml", "[extra]\na = 1\n");
    assert_load_err("tmp_proj/sc1/project.ae.toml", &opts, PROJECT_ERROR_UNKNOWN_TOP_LEVEL_KEY);

    write_text_file("tmp_proj/sc2/project.ae.toml", "[build]\nunknown = 1\n");
    assert_load_err("tmp_proj/sc2/project.ae.toml", &opts, PROJECT_ERROR_UNKNOWN_FIELD);

    write_text_file("tmp_proj/sc3/project.ae.toml", "[source]\nselect = [{}]\n");
    assert_load_err("tmp_proj/sc3/project.ae.toml", &opts, PROJECT_ERROR_MISSING_REQUIRED_FIELD);

    write_text_file("tmp_proj/sc4/project.ae.toml", "[build]\noutput = \".bad\"\n");
    assert_load_err("tmp_proj/sc4/project.ae.toml", &opts, PROJECT_ERROR_INVALID_OUTPUT_NAME);

    /* PROJECT-SCHEMA-002: static check even when `when` is false */
    write_text_file(
        "tmp_proj/sc5/project.ae.toml",
        "[source]\nselect = [{ when = { os = \"linux\" }, files = \"a**b.ae\" }]\n"
    );
    assert_load_err("tmp_proj/sc5/project.ae.toml", &opts, PROJECT_ERROR_INVALID_GLOB_PATTERN);

    /* PROJECT-TARGET-001 */
    write_text_file("tmp_proj/tg1/project.ae.toml", "[build]\nsupported_targets = []\n");
    assert_load_err("tmp_proj/tg1/project.ae.toml", &opts, PROJECT_ERROR_EMPTY_SUPPORTED_TARGETS);

    write_text_file("tmp_proj/tg2/project.ae.toml", "[build]\nsupported_targets = [\"linux-x86*-*\"]\n");
    assert_load_err("tmp_proj/tg2/project.ae.toml", &opts, PROJECT_ERROR_INVALID_TARGET_PATTERN);

    write_text_file("tmp_proj/tg3/project.ae.toml", "[build]\nsupported_targets = [\"linux-x86_64-gnu\"]\n");
    assert_load_err("tmp_proj/tg3/project.ae.toml", &opts, PROJECT_ERROR_UNSUPPORTED_TARGET);

    /* PROJECT-WHEN-001 */
    write_text_file("tmp_proj/wh1/project.ae.toml", "[source]\nselect = [{ when = {}, files = \"*.ae\" }]\n");
    assert_load_err("tmp_proj/wh1/project.ae.toml", &opts, PROJECT_ERROR_INVALID_WHEN_CONDITION);

    write_text_file(
        "tmp_proj/wh2/project.ae.toml",
        "[source]\nselect = [{ when = { not = { not = { os = \"linux\" } } }, files = \"*.ae\" }]\n"
    );
    assert_load_err("tmp_proj/wh2/project.ae.toml", &opts, PROJECT_ERROR_NESTED_WHEN_NOT);

    write_text_file(
        "tmp_proj/wh3/project.ae.toml",
        "[test]\ndir = \"tests\"\nselect = [{ when = { test = true }, files = \"*.ae\" }]\n"
    );
    write_text_file("tmp_proj/wh3/src/a.ae", "");
    opts.kind = PROJECT_BUILD_KIND_TEST;
    assert_load_err("tmp_proj/wh3/project.ae.toml", &opts, PROJECT_ERROR_DIRECTORY_NOT_FOUND);
}

static void test_dependencies(void) {
    ProjectLoadOptions opts = default_opts();
    write_text_file("tmp_proj/legacy/project.ae.toml", "[features]\nsimd = true\n");
    assert_load_err("tmp_proj/legacy/project.ae.toml", &opts, PROJECT_ERROR_UNKNOWN_TOP_LEVEL_KEY);

    write_text_file("tmp_proj/diam_ok/e/project.ae.toml", "");
    write_text_file("tmp_proj/diam_ok/e/src/e.ae", "");
    write_text_file("tmp_proj/diam_ok/e/native/e.lib", "libe");

    write_text_file(
        "tmp_proj/diam_ok/d/project.ae.toml",
        "[dependency]\nselect = [{ key = \"e\", path = \"../e\", when = { test = false } }]\n"
        "[test]\ndir = \"missing_tests\"\nselect = [{ files = \"**/*.ae\" }]\n"
        "[library]\nselect = [{ key = \"dlib\", kind = \"static\", path = \"native/d.lib\" }]\n"
    );
    write_text_file("tmp_proj/diam_ok/d/src/d.ae", "");
    write_text_file("tmp_proj/diam_ok/d/native/d.lib", "libd");

    write_text_file(
        "tmp_proj/diam_ok/b/project.ae.toml",
        "[dependency]\nselect = [{ key = \"d\", path = \"../d\" }]\n"
        "[library]\nselect = [{ key = \"blib\", kind = \"dynamic\", path = \"native/b.lib\" }]\n"
    );
    write_text_file("tmp_proj/diam_ok/b/src/b.ae", "");
    write_text_file("tmp_proj/diam_ok/b/native/b.lib", "libb");

    write_text_file(
        "tmp_proj/diam_ok/c/project.ae.toml",
        "[dependency]\n"
        "select = [\n"
        "    { key = \"d\", path = \"../d\" },\n"
        "    { key = \"only_test\", path = \"../nonexistent\", when = { test = true } },\n"
        "]\n"
    );
    write_text_file("tmp_proj/diam_ok/c/src/c.ae", "");

    write_text_file(
        "tmp_proj/diam_ok/a/project.ae.toml",
        "[dependency]\n"
        "select = [\n"
        "    { key = \"b\", path = \"../b\" },\n"
        "    { key = \"c\", path = \"../c\" },\n"
        "]\n"
        "[test]\ndir = \"tests\"\nselect = [{ files = \"**/*.ae\" }]\n"
    );
    write_text_file("tmp_proj/diam_ok/a/src/a.ae", "");
    write_text_file("tmp_proj/diam_ok/a/tests/a_test.ae", "");

    /* Test build: A has test=true (loads tests/a_test.ae), C has test=false (skips only_test), D skips missing_tests */
    opts.kind = PROJECT_BUILD_KIND_TEST;
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    ProjectLoadResult r = ae_project_load("tmp_proj/diam_ok/a/project.ae.toml", &opts, sm, arena);
    TEST_ASSERT_NOT_NULL(r.graph);
    /* Topo order: A, B, C, D, E */
    TEST_ASSERT_EQUAL_size_t(5, r.graph->projects.count);
    TEST_ASSERT_EQUAL_PTR(r.graph->entry_project, r.graph->projects.data[0]);
    TEST_ASSERT_EQUAL_size_t(2, r.graph->entry_project->dependencies.count);
    TEST_ASSERT_EQUAL_size_t(1, r.graph->entry_project->tests.count);
    /* B (projects[1]) has blib (dynamic), D (projects[3]) has dlib (static) */
    const Project *proj_b = r.graph->projects.data[1];
    const Project *proj_d = r.graph->projects.data[3];
    TEST_ASSERT_EQUAL_size_t(1, proj_b->libraries.count);
    TEST_ASSERT_TRUE(ae_string_view_equal(proj_b->libraries.data[0].key, AE_STRING_VIEW_LIT("blib")));
    TEST_ASSERT_EQUAL_INT(PROJECT_LIBRARY_DYNAMIC, proj_b->libraries.data[0].kind);
    TEST_ASSERT_EQUAL_INT(PROJECT_LIBRARY_SOURCE_PATH, proj_b->libraries.data[0].source);
    TEST_ASSERT_TRUE(ae_string_view_ends_with(proj_b->libraries.data[0].abs_path, AE_STRING_VIEW_LIT("native/b.lib")));
    TEST_ASSERT_TRUE(ae_string_view_equal(proj_b->libraries.data[0].rel_path, AE_STRING_VIEW_LIT("native/b.lib")));
    TEST_ASSERT_NULL(proj_b->libraries.data[0].system_name.data);
    TEST_ASSERT_EQUAL_size_t(1, proj_d->libraries.count);
    TEST_ASSERT_TRUE(ae_string_view_equal(proj_d->libraries.data[0].key, AE_STRING_VIEW_LIT("dlib")));
    TEST_ASSERT_EQUAL_INT(PROJECT_LIBRARY_STATIC, proj_d->libraries.data[0].kind);
    TEST_ASSERT_EQUAL_INT(PROJECT_LIBRARY_SOURCE_PATH, proj_d->libraries.data[0].source);
    TEST_ASSERT_TRUE(ae_string_view_equal(proj_d->libraries.data[0].rel_path, AE_STRING_VIEW_LIT("native/d.lib")));
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);

    /* PROJECT-DEP-001: keyword key, duplicate target, cycle, select schema & duplicate active key */
    opts = default_opts();
    write_text_file("tmp_proj/dep_err/kw/project.ae.toml", "[dependency]\nselect = [{ key = \"if\", path = \"../x\" }]\n");
    assert_load_err("tmp_proj/dep_err/kw/project.ae.toml", &opts, PROJECT_ERROR_INVALID_DEPENDENCY_KEY);

    write_text_file("tmp_proj/dep_err/t/project.ae.toml", "");
    write_text_file("tmp_proj/dep_err/t/src/t.ae", "");
    write_text_file("tmp_proj/dep_err/dup/project.ae.toml", "[dependency]\nselect = [{ key = \"x\", path = \"../t\" }, { key = \"y\", path = \"../t\" }]\n");
    assert_load_err("tmp_proj/dep_err/dup/project.ae.toml", &opts, PROJECT_ERROR_DUPLICATE_DEPENDENCY_TARGET);

    write_text_file("tmp_proj/dep_err/cyc_a/project.ae.toml", "[dependency]\nselect = [{ key = \"b\", path = \"../cyc_b\" }]\n");
    write_text_file("tmp_proj/dep_err/cyc_b/project.ae.toml", "[dependency]\nselect = [{ key = \"a\", path = \"../cyc_a\" }]\n");
    assert_load_err("tmp_proj/dep_err/cyc_a/project.ae.toml", &opts, PROJECT_ERROR_DEPENDENCY_CYCLE);

    /* DEP-14: missing select, legacy map key, missing rule key, empty select, mutually exclusive key reuse, duplicate active key */
    write_text_file("tmp_proj/dep_err/no_sel/project.ae.toml", "[dependency]\n");
    assert_load_err("tmp_proj/dep_err/no_sel/project.ae.toml", &opts, PROJECT_ERROR_MISSING_REQUIRED_FIELD);

    write_text_file("tmp_proj/dep_err/old_map/project.ae.toml", "[dependency]\nx = { path = \"../t\" }\n");
    assert_load_err("tmp_proj/dep_err/old_map/project.ae.toml", &opts, PROJECT_ERROR_UNKNOWN_FIELD);

    write_text_file("tmp_proj/dep_err/no_key/project.ae.toml", "[dependency]\nselect = [{ path = \"../t\" }]\n");
    assert_load_err("tmp_proj/dep_err/no_key/project.ae.toml", &opts, PROJECT_ERROR_MISSING_REQUIRED_FIELD);

    write_text_file("tmp_proj/dep_err/empty_sel/project.ae.toml", "[source]\nselect = []\n[dependency]\nselect = []\n");
    {
        SourceManager *sm2 = ae_source_manager_create();
        Arena *arena2 = ae_arena_create();
        ProjectLoadResult r2 = ae_project_load("tmp_proj/dep_err/empty_sel/project.ae.toml", &opts, sm2, arena2);
        TEST_ASSERT_NOT_NULL(r2.graph);
        TEST_ASSERT_EQUAL_size_t(0, r2.graph->entry_project->dependencies.count);
        ae_arena_destroy(arena2);
        ae_source_manager_destroy(sm2);
    }

    write_text_file("tmp_proj/dep_err/win_impl/project.ae.toml", "[build]\noutput = \"win_be\"\n[source]\nselect = []\n");
    write_text_file("tmp_proj/dep_err/unix_impl/project.ae.toml", "[build]\noutput = \"unix_be\"\n[source]\nselect = []\n");
    write_text_file(
        "tmp_proj/dep_err/cond_key/project.ae.toml",
        "[source]\nselect = []\n"
        "[dependency]\n"
        "select = [\n"
        "    { key = \"backend\", path = \"../win_impl\", when = { os = \"windows\" } },\n"
        "    { key = \"backend\", path = \"../unix_impl\", when = { not = { os = \"windows\" } } },\n"
        "]\n"
    );
    {
        SourceManager *sm2 = ae_source_manager_create();
        Arena *arena2 = ae_arena_create();
        ProjectLoadResult rw = ae_project_load("tmp_proj/dep_err/cond_key/project.ae.toml", &opts, sm2, arena2);
        TEST_ASSERT_NOT_NULL(rw.graph);
        TEST_ASSERT_EQUAL_size_t(1, rw.graph->entry_project->dependencies.count);
        TEST_ASSERT_TRUE(ae_string_view_equal(rw.graph->entry_project->dependencies.data[0].key, AE_STRING_VIEW_LIT("backend")));
        TEST_ASSERT_TRUE(ae_string_view_equal(rw.graph->entry_project->dependencies.data[0].target->build_output, AE_STRING_VIEW_LIT("win_be")));

        ProjectLoadOptions linux_opts = default_opts();
        linux_opts.target.os = PROJECT_OS_LINUX;
        linux_opts.target.abi = PROJECT_ABI_GNU;
        ProjectLoadResult rl = ae_project_load("tmp_proj/dep_err/cond_key/project.ae.toml", &linux_opts, sm2, arena2);
        TEST_ASSERT_NOT_NULL(rl.graph);
        TEST_ASSERT_EQUAL_size_t(1, rl.graph->entry_project->dependencies.count);
        TEST_ASSERT_TRUE(ae_string_view_equal(rl.graph->entry_project->dependencies.data[0].target->build_output, AE_STRING_VIEW_LIT("unix_be")));
        ae_arena_destroy(arena2);
        ae_source_manager_destroy(sm2);
    }

    write_text_file(
        "tmp_proj/dep_err/dup_key/project.ae.toml",
        "[source]\nselect = []\n"
        "[dependency]\n"
        "select = [\n"
        "    { key = \"backend\", path = \"../win_impl\" },\n"
        "    { key = \"backend\", path = \"../unix_impl\", when = { os = \"windows\" } },\n"
        "]\n"
    );
    assert_load_err("tmp_proj/dep_err/dup_key/project.ae.toml", &opts, PROJECT_ERROR_DUPLICATE_DEPENDENCY_KEY);
}

static void test_relocated_tree(void) {
    const char *configs[] = {"tmp_proj/move_a/project.ae.toml", "tmp_proj/move_b/project.ae.toml"};
    const char *contents = "[dependency]\nselect=[{key='z',path='first'},{key='a',path='last'}]\n";
    write_text_file(configs[0], contents);
    write_text_file(configs[1], contents);
    const char *roots[] = {"tmp_proj/move_a", "tmp_proj/move_b"};
    const char *parts[] = {"", "/first", "/last"};
    ProjectLoadOptions opts = default_opts();
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    const ProjectGraph *graphs[2];
    for (size_t i = 0; i < 2; ++i) {
        for (size_t j = 0; j < 3; ++j) {
            char path[128];
            if (j) {
                snprintf(path, sizeof(path), "%s%s/project.ae.toml", roots[i], parts[j]);
                write_text_file(path, "[library]\nselect=[{kind='static',path='lib/input.a'}]\n");
                snprintf(path, sizeof(path), "%s%s/lib/input.a", roots[i], parts[j]);
                write_text_file(path, "");
            }
            snprintf(path, sizeof(path), "%s%s/src/ns/file.ae", roots[i], parts[j]);
            write_text_file(path, "");
        }
        graphs[i] = ae_project_load(configs[i], &opts, sm, arena).graph;
        TEST_ASSERT_NOT_NULL(graphs[i]);
        TEST_ASSERT_EQUAL_size_t(3, graphs[i]->projects.count);
        TEST_ASSERT_EQUAL_size_t(1, graphs[i]->projects.data[1]->libraries.count);
        TEST_ASSERT_EQUAL_size_t(1, graphs[i]->projects.data[2]->libraries.count);
        TEST_ASSERT_TRUE(ae_string_view_ends_with(graphs[i]->projects.data[1]->libraries.data[0].abs_path,
                                                    AE_STRING_VIEW_LIT("/last/lib/input.a")));
        TEST_ASSERT_TRUE(ae_string_view_equal(graphs[i]->projects.data[1]->libraries.data[0].rel_path,
                                                 AE_STRING_VIEW_LIT("lib/input.a")));
        TEST_ASSERT_TRUE(ae_string_view_ends_with(graphs[i]->projects.data[2]->libraries.data[0].abs_path,
                                                    AE_STRING_VIEW_LIT("/first/lib/input.a")));
        TEST_ASSERT_TRUE(ae_string_view_equal(graphs[i]->projects.data[2]->libraries.data[0].rel_path,
                                                 AE_STRING_VIEW_LIT("lib/input.a")));
    }
    for (size_t j = 0; j < 3; ++j) {
        ProjectFileSlice a = graphs[0]->projects.data[j]->sources;
        ProjectFileSlice b = graphs[1]->projects.data[j]->sources;
        TEST_ASSERT_EQUAL_size_t(1, a.count);
        TEST_ASSERT_EQUAL_size_t(1, b.count);
        TEST_ASSERT_FALSE(ae_string_view_equal(a.data[0].abs_path, b.data[0].abs_path));
        TEST_ASSERT_TRUE(ae_string_view_equal(a.data[0].rel_path, b.data[0].rel_path));
        TEST_ASSERT_TRUE(ae_string_view_equal(a.data[0].rel_path, AE_STRING_VIEW_LIT("ns/file.ae")));
    }
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_repository_contract(void) {
    const char *cfg = "tmp_proj/contract/project.ae.toml";
    write_text_file(cfg, "[source]\nselect=[]\n[dependency]\nselect=[{key='x',repo='unused',when={test=true}}]\n");
    ProjectLoadOptions opts = default_opts();
    const StringView invalid[] = {
        {0}, AE_STRING_VIEW_LIT("relative"), AE_STRING_VIEW_LIT(ROOT_PREFIX "a//b"),
        AE_STRING_VIEW_LIT(ROOT_PREFIX "a/./b"), AE_STRING_VIEW_LIT(ROOT_PREFIX "a/../b"),
        AE_STRING_VIEW_LIT(ROOT_PREFIX "a/"), AE_STRING_VIEW_LIT(ROOT_PREFIX "a\0b"),
        AE_STRING_VIEW_LIT(ROOT_PREFIX "a\\b"),
#ifdef _WIN32
        AE_STRING_VIEW_LIT("D:repo"), AE_STRING_VIEW_LIT("/repo"),
        AE_STRING_VIEW_LIT("//server"), AE_STRING_VIEW_LIT("//?/D:/repo"),
#endif
    };
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    for (size_t i = 0; i < sizeof(invalid) / sizeof(invalid[0]); ++i) {
        opts.repo_root = invalid[i];
        ProjectLoadResult r = ae_project_load(cfg, &opts, sm, arena);
        TEST_ASSERT_NULL(r.graph);
        TEST_ASSERT_EQUAL_size_t(1, r.diagnostics.count);
        TEST_ASSERT_EQUAL_INT(PROJECT_ERROR_INVALID_REPO_PATH, r.diagnostics.data[0].code);
        TEST_ASSERT_NULL(r.diagnostics.data[0].source);
        TEST_ASSERT_TRUE(ae_string_view_equal(r.primary.field, AE_STRING_VIEW_LIT("repo_root")));
        TEST_ASSERT_TRUE(ae_string_view_equal(r.primary.path, invalid[i]));
    }
    const StringView valid[] = {AE_STRING_VIEW_LIT(ROOT_PREFIX), default_opts().repo_root,
#ifdef _WIN32
        AE_STRING_VIEW_LIT("//server/share/repository"),
#endif
    };
    for (size_t i = 0; i < sizeof(valid) / sizeof(valid[0]); ++i) {
        opts.repo_root = valid[i];
        TEST_ASSERT_NOT_NULL(ae_project_load(cfg, &opts, sm, arena).graph);
    }
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_static_path_checks(void) {
    ProjectLoadOptions opts = default_opts();
    const char *cfg = "tmp_proj/path_values/project.ae.toml";
    write_text_file(cfg, "[dependency]\nselect=[{key='a',path='',when={test=true}}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_PATH);
    write_text_file(cfg, "[dependency]\nselect=[{key='a',path=\"dir\\u0000bad\",when={test=true}}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_PATH);
    write_text_file(cfg, "[source]\nselect=[{files=\"*.ae\\u0000bad\",when={test=true}}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_GLOB_PATTERN);
    write_text_file(cfg, "[build]\nsupported_targets=['linux-*-*']\n[dependency]\nselect=[{key='self',path='.'}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_DEPENDENCY_CYCLE);

    write_text_file(cfg, "[source]\nselect=[]\n[embed]\nselect=[\n"
                         "{key='one',path='$HOME/data'},\n"
                         "{key='two',path='%USERPROFILE%/data'},\n"
                         "{key='three',path='~/data'}\n]\n");
    write_text_file("tmp_proj/path_values/$HOME/data", "");
    write_text_file("tmp_proj/path_values/%USERPROFILE%/data", "");
    write_text_file("tmp_proj/path_values/~/data", "");
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    ProjectLoadResult r = ae_project_load(cfg, &opts, sm, arena);
    TEST_ASSERT_NOT_NULL(r.graph);
    TEST_ASSERT_EQUAL_size_t(3, r.graph->entry_project->embeds.count);
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_link_boundaries(void) {
    const char *cfg = "tmp_proj/boundary/repo/project.ae.toml";
    const char *alias = "tmp_proj/boundary/repo/alias";
    make_dirs("tmp_proj/boundary/repo");
    write_text_file("tmp_proj/boundary/outside/project.ae.toml", "[source]\nselect=[]\n");
#ifdef _WIN32
    if (GetFileAttributesA(alias) == INVALID_FILE_ATTRIBUTES &&
        !CreateSymbolicLinkA(alias, "..\\outside", SYMBOLIC_LINK_FLAG_DIRECTORY | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        DWORD error = GetLastError();
        if (error == ERROR_PRIVILEGE_NOT_HELD || error == ERROR_ACCESS_DENIED || error == ERROR_NOT_SUPPORTED) {
            TEST_IGNORE_MESSAGE("Cannot create directory links on this host");
        }
        TEST_FAIL_MESSAGE("Cannot create repository link");
    }
#else
    if (symlink("../outside", alias) != 0) TEST_ASSERT_EQUAL_INT(EEXIST, errno);
#endif
    ProjectLoadOptions opts = default_opts();
    char root[2200];
    repository_path(root, sizeof(root), "tmp_proj/boundary/repo");
    opts.repo_root = ae_string_view_from_cstr(root);
    write_text_file(cfg, "[source]\nselect=[]\n[dependency]\nselect=[{key='a',repo='alias'}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_REPO_PATH);
    write_text_file(cfg, "[source]\nselect=[]\n[build]\ndir='alias/absent/build'\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_PATH_ESCAPES_ROOT);
}

static void test_repository_and_order(void) {
    ProjectLoadOptions opts = default_opts();
    const char *cfg = "tmp_proj/repository/app/project.ae.toml";
    write_text_file(cfg, "[build]\nwindows_subsystem='gui'\n[source]\nselect=[]\n"
                         "[dependency]\nselect=[\n"
                         "{key='z',path='../first'},\n"
                         "{key='a',repo='ae/pkg@0.0.10'},\n"
                         "{key='skip',repo='missing',when={test=true}}\n]\n");
    write_text_file("tmp_proj/repository/app/ae/pkg@0.0.10/project.ae.toml",
                    "[source]\nselect=[]\n[dependency]\nselect=[{key='x',path='../leaf'}]\n");
    write_text_file("tmp_proj/repository/app/ae/leaf/project.ae.toml","[source]\nselect=[]\n");
    write_text_file("tmp_proj/repository/first/project.ae.toml","[source]\nselect=[]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_REPO_PATH);
    char root[2200];
    repository_path(root, sizeof(root), "tmp_proj/repository/app");
    opts.repo_root = ae_string_view_from_cstr(root);
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    ProjectLoadResult r = ae_project_load(cfg, &opts, sm, arena);
    TEST_ASSERT_NOT_NULL(r.graph);
    TEST_ASSERT_EQUAL_size_t(4, r.graph->projects.count);
    const Project *entry = r.graph->entry_project;
    TEST_ASSERT_EQUAL_INT(PROJECT_WINDOWS_SUBSYSTEM_GUI, entry->windows_subsystem);
    TEST_ASSERT_EQUAL_PTR(entry->dependencies.data[0].target, r.graph->projects.data[1]);
    TEST_ASSERT_EQUAL_PTR(r.graph->projects.data[1]->dependencies.data[0].target, r.graph->projects.data[2]);
    TEST_ASSERT_EQUAL_PTR(entry->dependencies.data[1].target, r.graph->projects.data[3]);
    TEST_ASSERT_TRUE(ae_string_view_ends_with(r.graph->run_dir, AE_STRING_VIEW_LIT("/build/windows-x86_64-msvc/debug/out")));
    opts.mode = PROJECT_BUILD_MODE_RELEASE;
    ProjectLoadResult again = ae_project_load(cfg, &opts, sm, arena);
    TEST_ASSERT_NOT_NULL(again.graph);
    TEST_ASSERT_TRUE(ae_string_view_ends_with(again.graph->run_dir, AE_STRING_VIEW_LIT("/release/out")));
    TEST_ASSERT_TRUE(ae_string_view_ends_with(r.graph->run_dir, AE_STRING_VIEW_LIT("/debug/out")));
    TEST_ASSERT_EQUAL_PTR(entry->config_source, again.graph->entry_project->config_source);
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);

    write_text_file(cfg, "[dependency]\nselect=[{key='a',repo='ae/leaf'},{key='b',path='ae/./leaf'}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_DUPLICATE_DEPENDENCY_TARGET);
    write_text_file(cfg, "[dependency]\nselect=[{key='a',repo='.',when={test=true}}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_REPO_PATH);
    write_text_file(cfg, "[dependency]\nselect=[{key='a',repo='../app',when={test=true}}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_REPO_PATH);
    write_text_file(cfg, "[dependency]\nselect=[{key='a',repo='abc',path='foo',when={test=true}}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_DEPENDENCY_LOCATION);
    write_text_file(cfg, "[dependency]\nselect=[{key='a',when={test=true}}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_DEPENDENCY_LOCATION);
    write_text_file(cfg, "[dependency]\nselect=[{key='never',path='missing',when={test=true}}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_DEPENDENCY_KEY);
    write_text_file(cfg, "[dependency]\nselect=[{key='a',path='.',when={features={x=true}}}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_UNKNOWN_FIELD);
    write_text_file(cfg, "[dependency]\nselect=[{key='a',path='.'}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_DEPENDENCY_CYCLE);
}

static void test_shared_directories(void) {
    const char *cfg = "tmp_proj/shared/project.ae.toml";
    ProjectLoadOptions opts = default_opts();
    opts.kind = PROJECT_BUILD_KIND_TEST;
    write_text_file("tmp_proj/shared/src/lib.ae", "");
    write_text_file("tmp_proj/shared/src/spec.ae", "");
    write_text_file(cfg, "[source]\nselect=[{files='lib.ae'}]\n"
                         "[test]\ndir='src'\nselect=[{files='spec.ae',when={test=true}}]\n"
                         "[library]\nselect=[{kind='static',path='absent/a.a',when={test=false}}]\n"
                         "[copy_to_output]\nselect=[{files='absent/*',when={test=false}}]\n"
                         "[embed]\nselect=[{key='never',path='src/lib.ae'}]\n");
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    ProjectLoadResult r = ae_project_load(cfg, &opts, sm, arena);
    TEST_ASSERT_NOT_NULL(r.graph);
    TEST_ASSERT_EQUAL_size_t(1, r.graph->entry_project->sources.count);
    TEST_ASSERT_EQUAL_size_t(1, r.graph->entry_project->tests.count);
    TEST_ASSERT_EQUAL_size_t(1, r.graph->entry_project->embeds.count);
    TEST_ASSERT_TRUE(ae_string_view_ends_with(r.graph->run_dir, AE_STRING_VIEW_LIT("/debug/test")));
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
    write_text_file(cfg, "[test]\ndir='src'\nselect=[{files='spec.ae'}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_DUPLICATE_SOURCE);
    write_text_file(cfg, "[embed]\nselect=[{key='key',path='build/unused',when={test=false}}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_DIRECTORY_OVERLAP);
    write_text_file(cfg, "[build]\nwindows_subsystem='GUI'\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_FIELD_VALUE);
    write_text_file(cfg, "[source]\nselect=[{files='**',when={test=false}}]\n"
                         "[test]\ndir='missing'\nselect=[{files='*.ae',when={test=false}}]\n");
    sm = ae_source_manager_create();
    arena = ae_arena_create();
    r = ae_project_load(cfg, &opts, sm, arena);
    TEST_ASSERT_NOT_NULL(r.graph);
    TEST_ASSERT_NULL(r.graph->entry_project->sources.data);
    TEST_ASSERT_NULL(r.graph->entry_project->tests.data);
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_physical_alias(void) {
    const char *cfg = "tmp_proj/aliases/project.ae.toml";
    const char *file = "tmp_proj/aliases/src/a.ae";
    const char *alias = "tmp_proj/aliases/src/b.ae";
    write_text_file(cfg, "");
    write_text_file(file, "");
#ifdef _WIN32
    if (GetFileAttributesA(alias) == INVALID_FILE_ATTRIBUTES && !CreateHardLinkA(alias, file, NULL)) {
        DWORD error = GetLastError();
        if (error == ERROR_ACCESS_DENIED || error == ERROR_NOT_SUPPORTED) {
            TEST_IGNORE_MESSAGE("Hard links are not available in this test directory");
        }
        TEST_FAIL_MESSAGE("Could not create hard link");
    }
#else
    if (link(file, alias) != 0) {
        if (errno == EPERM || errno == EACCES || errno == ENOTSUP) {
            TEST_IGNORE_MESSAGE("Hard links are not available in this test directory");
        }
        TEST_ASSERT_EQUAL_INT(EEXIST, errno);
    }
#endif
    ProjectLoadOptions opts = default_opts();
    assert_load_err(cfg, &opts, PROJECT_ERROR_DUPLICATE_SOURCE);
}

static void test_unicode_selection(void) {
    ProjectLoadOptions opts = default_opts();
    const char *cfg = "tmp_proj/utf8/project.ae.toml";
    write_text_file(cfg, "[source]\nselect=[{files=['?.ae','assets/**']}]\n");
    write_text_file("tmp_proj/utf8/src/ab.ae", "");
    write_text_file("tmp_proj/utf8/src/assets", "");
    write_text_file("tmp_proj/utf8/src/a.AE", "");
#ifdef _WIN32
    FILE *file = _wfopen(L"tmp_proj/utf8/src/\u96ea.ae", L"wb");
    TEST_ASSERT_NOT_NULL(file);
    TEST_ASSERT_EQUAL_INT(0, fclose(file));
#else
    write_text_file("tmp_proj/utf8/src/\xe9\x9b\xaa.ae", "");
#endif
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    ProjectLoadResult r = ae_project_load(cfg, &opts, sm, arena);
    TEST_ASSERT_NOT_NULL(r.graph);
    ProjectFileSlice files = r.graph->entry_project->sources;
    TEST_ASSERT_EQUAL_size_t(1, files.count);
    TEST_ASSERT_TRUE(ae_string_view_equal(files.data[0].rel_path, AE_STRING_VIEW_LIT("\xe9\x9b\xaa.ae")));
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_shortest_key_path(void) {
    const char *cfg = "tmp_proj/shortest/project.ae.toml";
    write_text_file(cfg, "[source]\nselect=[]\n[dependency]\nselect=[\n"
                         "{key='z',path='direct'},{key='m',path='middle'},{key='a',path='parent'}]\n");
    write_text_file("tmp_proj/shortest/direct/project.ae.toml", "[source]\nselect=[]\n");
    write_text_file("tmp_proj/shortest/middle/project.ae.toml", "[source]\nselect=[]\n");
    write_text_file("tmp_proj/shortest/parent/project.ae.toml",
                    "[source]\nselect=[]\n[dependency]\nselect=[{key='b',path='../direct'}]\n");
    ProjectLoadOptions opts = default_opts();
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    ProjectLoadResult r = ae_project_load(cfg, &opts, sm, arena);
    TEST_ASSERT_NOT_NULL(r.graph);
    TEST_ASSERT_EQUAL_size_t(4, r.graph->projects.count);
    const ProjectDependency *edges = r.graph->entry_project->dependencies.data;
    TEST_ASSERT_EQUAL_PTR(edges[0].target, r.graph->projects.data[1]);
    TEST_ASSERT_EQUAL_PTR(edges[1].target, r.graph->projects.data[2]);
    TEST_ASSERT_EQUAL_PTR(edges[2].target, r.graph->projects.data[3]);
    TEST_ASSERT_EQUAL_PTR(edges[2].target, edges[0].target->dependencies.data[0].target);
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_output_isolation(void) {
    ProjectLoadOptions opts = default_opts();
    const char *cfg = "tmp_proj/isolation/project.ae.toml";
    /* Cross-project: entry build.dir covers dep's active [library] file -> 508 */
    write_text_file(cfg, "[build]\ndir='dep/native'\n[source]\nselect=[]\n[dependency]\nselect=[{key='d',path='dep'}]\n");
    write_text_file("tmp_proj/isolation/dep/project.ae.toml", "[source]\nselect=[]\n"
                     "[library]\nselect=[{kind='static',path='native/sub/nothing.a'}]\n");
    write_text_file("tmp_proj/isolation/dep/native/sub/nothing.a", "a");
    assert_load_err(cfg, &opts, PROJECT_ERROR_INPUT_OUTPUT_CONFLICT);

    /* Cross-project: entry build.dir covers dep's project.ae.toml -> 508 */
    write_text_file(cfg, "[build]\ndir='dep'\n[source]\nselect=[]\n[dependency]\nselect=[{key='d',path='dep'}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_INPUT_OUTPUT_CONFLICT);

    /* Static: [library] / [copy_to_output] path or positive pattern prefix inside build.dir -> 503 even when inactive */
    write_text_file(cfg, "[source]\nselect=[]\n[library]\nselect=[{kind='static',path='build/a.lib',when={os='linux'}}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_DIRECTORY_OVERLAP);
    write_text_file(cfg, "[source]\nselect=[]\n[copy_to_output]\nselect=[{files='build/**',when={os='linux'}}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_DIRECTORY_OVERLAP);

    /* Root traversal skips existing build/ directory (Run 1 == Run 2 idempotence) */
    write_text_file("tmp_proj/isolation/skip_bld/src/a.ae", "");
    write_text_file("tmp_proj/isolation/skip_bld/native/ok.dll", "dll");
    write_text_file("tmp_proj/isolation/skip_bld/build/windows-x86_64-msvc/debug/out/ok.dll", "old_artifact");
    write_text_file("tmp_proj/isolation/skip_bld/project.ae.toml",
                    "[copy_to_output]\nselect=[{files='**/*.dll',strip_prefix='native',to='.'}]\n");
    {
        SourceManager *sm = ae_source_manager_create();
        Arena *arena = ae_arena_create();
        ProjectLoadResult r = ae_project_load("tmp_proj/isolation/skip_bld/project.ae.toml", &opts, sm, arena);
        TEST_ASSERT_NOT_NULL(r.graph);
        TEST_ASSERT_EQUAL_size_t(1, r.graph->all_copy_mappings.count);
        TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->all_copy_mappings.data[0].dst_rel_path, AE_STRING_VIEW_LIT("ok.dll")));
        ae_arena_destroy(arena);
        ae_source_manager_destroy(sm);
    }

    write_text_file("tmp_proj/isolation/data/assets", "");
    write_text_file("tmp_proj/isolation/data/logo", "");
    write_text_file(cfg, "[source]\nselect=[]\n[copy_to_output]\n"
                         "select=[{files='data/assets',strip_prefix='data'},{files='data/logo',strip_prefix='data',to='ASSETS'}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_COPY_TARGET_CONFLICT);
    opts.kind = PROJECT_BUILD_KIND_TEST;
    write_text_file(cfg, "[source]\nselect=[]\n[copy_to_output]\n"
                         "select=[{files='data/logo',strip_prefix='data',to='output-test.exe'}]\n");
    assert_load_err(cfg, &opts, PROJECT_ERROR_COPY_ARTIFACT_CONFLICT);
}

static void test_sources_order_and_validation(void) {
    ProjectLoadOptions opts = default_opts();

    /* PROJECT-SRC-001: ordered set exclude & re-add moves to end */
    write_text_file(
        "tmp_proj/src_ord/project.ae.toml",
        "[source]\ndir = \"src\"\nselect = [\n"
        "  { files = [\"**/*.ae\", \"!a.ae\", \"a.ae\"] }\n"
        "]\n"
    );
    write_text_file("tmp_proj/src_ord/src/a.ae", "");
    write_text_file("tmp_proj/src_ord/src/b.ae", "");

    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    ProjectLoadResult r = ae_project_load("tmp_proj/src_ord/project.ae.toml", &opts, sm, arena);
    TEST_ASSERT_NOT_NULL(r.graph);
    TEST_ASSERT_EQUAL_size_t(2, r.graph->entry_project->sources.count);
    TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->sources.data[0].rel_path, AE_STRING_VIEW_LIT("b.ae")));
    TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->sources.data[1].rel_path, AE_STRING_VIEW_LIT("a.ae")));
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);

    /* PROJECT-SRC-002: non-.ae, invalid parent dir, keyword dir, dir overlap */
    write_text_file("tmp_proj/src_bad1/project.ae.toml", "[source]\nselect = [{ files = \"**/*\" }]\n");
    write_text_file("tmp_proj/src_bad1/src/readme.txt", "");
    assert_load_err("tmp_proj/src_bad1/project.ae.toml", &opts, PROJECT_ERROR_NON_AE_SOURCE_FILE);

    write_text_file("tmp_proj/src_bad2/project.ae.toml", "");
    write_text_file("tmp_proj/src_bad2/src/my-dir/a.ae", "");
    assert_load_err("tmp_proj/src_bad2/project.ae.toml", &opts, PROJECT_ERROR_INVALID_NAMESPACE_DIR_NAME);

    write_text_file("tmp_proj/src_bad3/project.ae.toml", "");
    write_text_file("tmp_proj/src_bad3/src/return/a.ae", "");
    assert_load_err("tmp_proj/src_bad3/project.ae.toml", &opts, PROJECT_ERROR_INVALID_NAMESPACE_DIR_NAME);

    write_text_file("tmp_proj/src_bad4/project.ae.toml", "[build]\ndir = \"src/out\"\n");
    assert_load_err("tmp_proj/src_bad4/project.ae.toml", &opts, PROJECT_ERROR_DIRECTORY_OVERLAP);

    write_text_file("tmp_proj/src_bad5/project.ae.toml", "[test]\ndir = \"build/tests\"\nselect = []\n");
    assert_load_err("tmp_proj/src_bad5/project.ae.toml", &opts, PROJECT_ERROR_DIRECTORY_OVERLAP);
}

static void test_copy_to_output_and_conflicts(void) {
    ProjectLoadOptions opts = default_opts();

    /* PROJECT-COPY-001: dir-less strip_prefix + to + pure exclusion + root file */
    write_text_file(
        "tmp_proj/cp_ok/project.ae.toml",
        "[copy_to_output]\nselect = [\n"
        "  { files = \"native/win/x64/*.dll\", strip_prefix = \"native/win/x64\", to = \".\" },\n"
        "  { files = \"assets/**\", strip_prefix = \".\" },\n"
        "  { files = \"!assets/skip.txt\" },\n"
        "  { files = \"LICENSE\" }\n"
        "]\n"
    );
    write_text_file("tmp_proj/cp_ok/src/a.ae", "");
    write_text_file("tmp_proj/cp_ok/native/win/x64/foo.dll", "dll");
    write_text_file("tmp_proj/cp_ok/assets/logo.png", "png");
    write_text_file("tmp_proj/cp_ok/assets/skip.txt", "skip");
    write_text_file("tmp_proj/cp_ok/LICENSE", "MIT");

    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    ProjectLoadResult r = ae_project_load("tmp_proj/cp_ok/project.ae.toml", &opts, sm, arena);
    TEST_ASSERT_NOT_NULL(r.graph);
    TEST_ASSERT_EQUAL_size_t(3, r.graph->all_copy_mappings.count);
    TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->all_copy_mappings.data[0].dst_rel_path, AE_STRING_VIEW_LIT("foo.dll")));
    TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->all_copy_mappings.data[1].dst_rel_path, AE_STRING_VIEW_LIT("assets/logo.png")));
    TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->all_copy_mappings.data[2].dst_rel_path, AE_STRING_VIEW_LIT("LICENSE")));
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);

    /* copy_to_output rejects dir (101) and missing select (102) */
    write_text_file("tmp_proj/cp_dir/project.ae.toml", "[copy_to_output]\ndir = \"rt\"\nselect = []\n");
    assert_load_err("tmp_proj/cp_dir/project.ae.toml", &opts, PROJECT_ERROR_UNKNOWN_FIELD);
    write_text_file("tmp_proj/cp_nosel/project.ae.toml", "[copy_to_output]\n");
    assert_load_err("tmp_proj/cp_nosel/project.ae.toml", &opts, PROJECT_ERROR_MISSING_REQUIRED_FIELD);

    /* strip_prefix mismatch (601) & pure exclusion with to (600) */
    write_text_file(
        "tmp_proj/cp_bad1/project.ae.toml",
        "[copy_to_output]\nselect = [{ files = \"other/a.dll\", strip_prefix = \"win/x64\" }]\n"
    );
    write_text_file("tmp_proj/cp_bad1/src/a.ae", "");
    write_text_file("tmp_proj/cp_bad1/other/a.dll", "dll");
    assert_load_err("tmp_proj/cp_bad1/project.ae.toml", &opts, PROJECT_ERROR_STRIP_PREFIX_MISMATCH);

    write_text_file(
        "tmp_proj/cp_bad2/project.ae.toml",
        "[copy_to_output]\nselect = [{ files = \"!a.dll\", to = \"sub\" }]\n"
    );
    assert_load_err("tmp_proj/cp_bad2/project.ae.toml", &opts, PROJECT_ERROR_INVALID_COPY_RULE);

    /* PROJECT-COPY-002: cross-project conflict (602) & test artifact conflict (603) */
    write_text_file(
        "tmp_proj/cp_conf/dep/project.ae.toml",
        "[copy_to_output]\nselect = [{ files = \"rt/a.dll\", strip_prefix = \"rt\" }]\n"
    );
    write_text_file("tmp_proj/cp_conf/dep/src/d.ae", "");
    write_text_file("tmp_proj/cp_conf/dep/rt/a.dll", "1");
    write_text_file(
        "tmp_proj/cp_conf/app/project.ae.toml",
        "[dependency]\nselect = [{ key = \"d\", path = \"../dep\" }]\n"
        "[copy_to_output]\nselect = [{ files = \"rt/A.dll\", strip_prefix = \"rt\" }]\n"
    );
    write_text_file("tmp_proj/cp_conf/app/src/a.ae", "");
    write_text_file("tmp_proj/cp_conf/app/rt/A.dll", "2");
    assert_load_err("tmp_proj/cp_conf/app/project.ae.toml", &opts, PROJECT_ERROR_COPY_TARGET_CONFLICT);

    write_text_file(
        "tmp_proj/cp_art/project.ae.toml",
        "[build]\noutput = \"myapp\"\n"
        "[copy_to_output]\nselect = [{ files = \"rt/myapp-test.exe\", strip_prefix = \"rt\" }]\n"
    );
    write_text_file("tmp_proj/cp_art/src/a.ae", "");
    write_text_file("tmp_proj/cp_art/rt/myapp-test.exe", "x");
    opts.kind = PROJECT_BUILD_KIND_TEST;
    assert_load_err("tmp_proj/cp_art/project.ae.toml", &opts, PROJECT_ERROR_COPY_ARTIFACT_CONFLICT);
}

static void test_embeds_table_and_validation(void) {
    ProjectLoadOptions opts = default_opts();

    /* Valid [embed] select: unconditional + active when + mutually exclusive same key +
     * multiple keys pointing to same file (EMBED-01) + inactive when (missing file skipped) */
    write_text_file(
        "tmp_proj/em_ok/project.ae.toml",
        "[embed]\nselect = [\n"
        "  { key = \"logo\", path = \"assets/logo.bin\" },\n"
        "  { key = \"logo_alias\", path = \"assets/logo.bin\" },\n"
        "  { key = \"banner\", path = \"assets/banner.txt\", when = { mode = \"debug\" } },\n"
        "  { key = \"shader\", path = \"assets/shader.dxil\", when = { os = \"windows\" } },\n"
        "  { key = \"shader\", path = \"assets/shader.spv\", when = { os = \"linux\" } },\n"
        "  { key = \"rel_only\", path = \"assets/missing_in_debug.bin\", when = { mode = \"release\" } },\n"
        "]\n"
    );
    write_text_file("tmp_proj/em_ok/src/a.ae", "");
    write_text_file("tmp_proj/em_ok/assets/logo.bin", "PNG");
    write_text_file("tmp_proj/em_ok/assets/banner.txt", "HI");
    write_text_file("tmp_proj/em_ok/assets/shader.dxil", "DXIL");
    write_text_file("tmp_proj/em_ok/assets/shader.spv", "SPV");

    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    ProjectLoadResult r = ae_project_load("tmp_proj/em_ok/project.ae.toml", &opts, sm, arena);
    TEST_ASSERT_NOT_NULL(r.graph);
    TEST_ASSERT_EQUAL_size_t(0, r.diagnostics.count);
    TEST_ASSERT_EQUAL_size_t(4, r.graph->entry_project->embeds.count);
    TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->embeds.data[0].key, AE_STRING_VIEW_LIT("banner")));
    TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->embeds.data[0].rel_path, AE_STRING_VIEW_LIT("assets/banner.txt")));
    TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->embeds.data[1].key, AE_STRING_VIEW_LIT("logo")));
    TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->embeds.data[1].rel_path, AE_STRING_VIEW_LIT("assets/logo.bin")));
    TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->embeds.data[2].key, AE_STRING_VIEW_LIT("logo_alias")));
    TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->embeds.data[2].rel_path, AE_STRING_VIEW_LIT("assets/logo.bin")));
    TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->embeds.data[3].key, AE_STRING_VIEW_LIT("shader")));
    TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->embeds.data[3].rel_path, AE_STRING_VIEW_LIT("assets/shader.dxil")));

    /* Switching target switches same embed key cleanly */
    opts.target.os = PROJECT_OS_LINUX;
    opts.target.abi = PROJECT_ABI_GNU;
    ProjectLoadResult r_lin = ae_project_load("tmp_proj/em_ok/project.ae.toml", &opts, sm, arena);
    TEST_ASSERT_NOT_NULL(r_lin.graph);
    TEST_ASSERT_EQUAL_size_t(4, r_lin.graph->entry_project->embeds.count);
    TEST_ASSERT_TRUE(ae_string_view_equal(r_lin.graph->entry_project->embeds.data[3].key, AE_STRING_VIEW_LIT("shader")));
    TEST_ASSERT_TRUE(ae_string_view_equal(r_lin.graph->entry_project->embeds.data[3].rel_path, AE_STRING_VIEW_LIT("assets/shader.spv")));
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
    opts = default_opts();

    /* Legacy map syntax / dir field rejected as 101; missing select rejected as 102 */
    write_text_file("tmp_proj/em_bad/src/a.ae", "");
    write_text_file("tmp_proj/em_bad/project.ae.toml", "[embed]\nlogo = { path = \"assets/logo.bin\" }\n");
    assert_load_err("tmp_proj/em_bad/project.ae.toml", &opts, PROJECT_ERROR_UNKNOWN_FIELD);

    write_text_file("tmp_proj/em_bad/project.ae.toml", "[embed]\ndir = \"assets\"\nselect = []\n");
    assert_load_err("tmp_proj/em_bad/project.ae.toml", &opts, PROJECT_ERROR_UNKNOWN_FIELD);

    write_text_file("tmp_proj/em_bad/project.ae.toml", "[embed]\n");
    assert_load_err("tmp_proj/em_bad/project.ae.toml", &opts, PROJECT_ERROR_MISSING_REQUIRED_FIELD);

    /* Non-table rule element rejected as 103; missing key/path rejected as 102 */
    write_text_file("tmp_proj/em_bad/project.ae.toml", "[embed]\nselect = [\"assets/logo.bin\"]\n");
    assert_load_err("tmp_proj/em_bad/project.ae.toml", &opts, PROJECT_ERROR_INVALID_FIELD_TYPE);

    write_text_file("tmp_proj/em_bad/project.ae.toml", "[embed]\nselect = [{ path = \"assets/logo.bin\" }]\n");
    assert_load_err("tmp_proj/em_bad/project.ae.toml", &opts, PROJECT_ERROR_MISSING_REQUIRED_FIELD);

    write_text_file("tmp_proj/em_bad/project.ae.toml", "[embed]\nselect = [{ key = \"logo\" }]\n");
    assert_load_err("tmp_proj/em_bad/project.ae.toml", &opts, PROJECT_ERROR_MISSING_REQUIRED_FIELD);

    /* Invalid key (empty or NUL) rejected statically as 700 even when inactive */
    write_text_file("tmp_proj/em_bad/project.ae.toml", "[embed]\nselect = [{ key = \"\", path = \"a.bin\", when = { os = \"linux\" } }]\n");
    assert_load_err("tmp_proj/em_bad/project.ae.toml", &opts, PROJECT_ERROR_INVALID_EMBED_KEY);

    write_text_file("tmp_proj/em_bad/project.ae.toml", "[embed]\nselect = [{ key = \"a\\u0000b\", path = \"a.bin\", when = { os = \"linux\" } }]\n");
    assert_load_err("tmp_proj/em_bad/project.ae.toml", &opts, PROJECT_ERROR_INVALID_EMBED_KEY);

    /* Duplicate active key rejected as 702 (with related location) */
    write_text_file("tmp_proj/em_bad/assets/a.bin", "a");
    write_text_file("tmp_proj/em_bad/assets/b.bin", "b");
    write_text_file(
        "tmp_proj/em_bad/project.ae.toml",
        "[embed]\nselect = [\n"
        "  { key = \"dup\", path = \"assets/a.bin\" },\n"
        "  { key = \"dup\", path = \"assets/b.bin\" },\n"
        "]\n"
    );
    assert_load_err("tmp_proj/em_bad/project.ae.toml", &opts, PROJECT_ERROR_DUPLICATE_EMBED_KEY);

    /* Restricted relative path with '..' or '.' rejected as 500 */
    write_text_file("tmp_proj/em_bad/project.ae.toml", "[embed]\nselect = [{ key = \"logo\", path = \"../outside.bin\" }]\n");
    assert_load_err("tmp_proj/em_bad/project.ae.toml", &opts, PROJECT_ERROR_INVALID_RELATIVE_PATH);

    write_text_file("tmp_proj/em_bad/project.ae.toml", "[embed]\nselect = [{ key = \"logo\", path = \"assets/../outside.bin\" }]\n");
    assert_load_err("tmp_proj/em_bad/project.ae.toml", &opts, PROJECT_ERROR_INVALID_RELATIVE_PATH);

    write_text_file("tmp_proj/em_bad/project.ae.toml", "[embed]\nselect = [{ key = \"logo\", path = \".\" }]\n");
    assert_load_err("tmp_proj/em_bad/project.ae.toml", &opts, PROJECT_ERROR_INVALID_RELATIVE_PATH);

    /* Missing active file or directory path rejected as 701 */
    write_text_file("tmp_proj/em_bad/project.ae.toml", "[embed]\nselect = [{ key = \"logo\", path = \"assets/nope.bin\" }]\n");
    assert_load_err("tmp_proj/em_bad/project.ae.toml", &opts, PROJECT_ERROR_EMBED_NOT_FOUND);

    write_text_file("tmp_proj/em_bad/project.ae.toml", "[embed]\nselect = [{ key = \"logo\", path = \"assets\" }]\n");
    assert_load_err("tmp_proj/em_bad/project.ae.toml", &opts, PROJECT_ERROR_EMBED_NOT_FOUND);

    /* Overlap with build.dir rejected as 503 */
    write_text_file("tmp_proj/em_bad/build/out.bin", "x");
    write_text_file("tmp_proj/em_bad/project.ae.toml", "[embed]\nselect = [{ key = \"logo\", path = \"build/out.bin\" }]\n");
    assert_load_err("tmp_proj/em_bad/project.ae.toml", &opts, PROJECT_ERROR_DIRECTORY_OVERLAP);

    /* Empty select = [] is valid */
    write_text_file("tmp_proj/em_bad/project.ae.toml", "[embed]\nselect = []\n");
    sm = ae_source_manager_create();
    arena = ae_arena_create();
    r = ae_project_load("tmp_proj/em_bad/project.ae.toml", &opts, sm, arena);
    TEST_ASSERT_NOT_NULL(r.graph);
    TEST_ASSERT_NULL(r.graph->entry_project->embeds.data);
    TEST_ASSERT_EQUAL_size_t(0, r.graph->entry_project->embeds.count);
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_bom_and_cross_host_paths(void) {
    ProjectLoadOptions opts = default_opts();

    /* CONFIG-13: single UTF-8 BOM accepted, double UTF-8 BOM rejected with 5 */
    {
        const uint8_t single_bom[] = "\xEF\xBB\xBF[build]\noutput = \"bom_ok\"\n";
        write_bytes_file("tmp_proj/bom1/project.ae.toml", single_bom, sizeof(single_bom) - 1);
        write_text_file("tmp_proj/bom1/src/a.ae", "");
        SourceManager *sm = ae_source_manager_create();
        Arena *arena = ae_arena_create();
        ProjectLoadResult r = ae_project_load("tmp_proj/bom1/project.ae.toml", &opts, sm, arena);
        TEST_ASSERT_NOT_NULL(r.graph);
        TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->build_output, AE_STRING_VIEW_LIT("bom_ok")));
        ae_arena_destroy(arena);
        ae_source_manager_destroy(sm);

        const uint8_t double_bom[] = "\xEF\xBB\xBF\xEF\xBB\xBF[build]\noutput = \"bom_bad\"\n";
        write_bytes_file("tmp_proj/bom2/project.ae.toml", double_bom, sizeof(double_bom) - 1);
        write_text_file("tmp_proj/bom2/src/a.ae", "");
        assert_load_err("tmp_proj/bom2/project.ae.toml", &opts, PROJECT_ERROR_TOML_SYNTAX);
    }

    /* CONFIG-14: restricted relative paths reject D:/src, backslashes, leading /, and '..' */
    {
        const char *cfg = "tmp_proj/rpath/project.ae.toml";
        write_text_file("tmp_proj/rpath/src/a.ae", "");

        write_text_file(cfg, "[source]\ndir = \"D:/src\"\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_RELATIVE_PATH);

        write_text_file(cfg, "[build]\ndir = \"src\\\\out\"\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_RELATIVE_PATH);

        write_text_file(cfg, "[embed]\nselect = [{ key = \"a\", path = \"/abs/file\" }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_RELATIVE_PATH);

        write_text_file(cfg, "[source]\ndir = \"a/../b\"\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_RELATIVE_PATH);

        write_text_file(cfg, "[library]\nselect = [{ kind = \"static\", path = \"D:/a.lib\", when = { os = \"linux\" } }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_RELATIVE_PATH);

        write_text_file(cfg, "[library]\nselect = [{ kind = \"static\", path = \"../a.lib\", when = { os = \"linux\" } }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_RELATIVE_PATH);

        write_text_file(cfg, "[library]\nselect = [{ kind = \"static\", path = \"a\\\\b.lib\", when = { os = \"linux\" } }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_RELATIVE_PATH);

        write_text_file(cfg, "[library]\nselect = [{ kind = \"static\", path = \".\", when = { os = \"linux\" } }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_RELATIVE_PATH);
    }
}

static void test_glob_rules_and_ae_case(void) {
    ProjectLoadOptions opts = default_opts();

    // FILES-17: literal [a-z] / {a,b}, assets/** excludes regular file assets, standalone ** matches all
    {
        const char *cfg = "tmp_proj/glob17/project.ae.toml";
        write_text_file("tmp_proj/glob17/src/[a-z].ae", "");
        write_text_file("tmp_proj/glob17/src/{a,b}.ae", "");
        write_text_file("tmp_proj/glob17/src/a.ae", "");
        write_text_file("tmp_proj/glob17/src/assets", "");
        write_text_file("tmp_proj/glob17/src/sub/deep.ae", "");

        write_text_file(cfg, "[source]\nselect = [{ files = [\"[a-z].ae\", \"{a,b}.ae\", \"assets/**\"] }]\n");
        SourceManager *sm = ae_source_manager_create();
        Arena *arena = ae_arena_create();
        ProjectLoadResult r = ae_project_load(cfg, &opts, sm, arena);
        TEST_ASSERT_NOT_NULL(r.graph);
        TEST_ASSERT_EQUAL_size_t(2, r.graph->entry_project->sources.count);
        TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->sources.data[0].rel_path, AE_STRING_VIEW_LIT("[a-z].ae")));
        TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->sources.data[1].rel_path, AE_STRING_VIEW_LIT("{a,b}.ae")));
        ae_arena_destroy(arena);
        ae_source_manager_destroy(sm);

        write_text_file("tmp_proj/glob17_all/project.ae.toml", "[source]\nselect = [{ files = \"**\" }]\n");
        write_text_file("tmp_proj/glob17_all/src/top.ae", "");
        write_text_file("tmp_proj/glob17_all/src/nested/leaf.ae", "");
        sm = ae_source_manager_create();
        arena = ae_arena_create();
        r = ae_project_load("tmp_proj/glob17_all/project.ae.toml", &opts, sm, arena);
        TEST_ASSERT_NOT_NULL(r.graph);
        TEST_ASSERT_EQUAL_size_t(2, r.graph->entry_project->sources.count);
        TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->sources.data[0].rel_path, AE_STRING_VIEW_LIT("nested/leaf.ae")));
        TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->sources.data[1].rel_path, AE_STRING_VIEW_LIT("top.ae")));
        ae_arena_destroy(arena);
        ae_source_manager_destroy(sm);
    }

    /* FILES-18: forbidden glob forms -> 504; uppercase .AE selected by ** -> 505 */
    {
        const char *cfg = "tmp_proj/glob18/project.ae.toml";
        write_text_file("tmp_proj/glob18/src/A.AE", "");

        static const char *const bad_globs[] = {
            "a/",
            "./a.ae",
            "a//b.ae",
            "!../a.ae",
            "a\\\\b.ae",
            "D:/a.ae",
            ".",
            "/a.ae",
        };
        for (size_t i = 0; i < sizeof(bad_globs) / sizeof(bad_globs[0]); ++i) {
            char buf[128];
            snprintf(buf, sizeof(buf), "[source]\nselect = [{ files = \"%s\" }]\n", bad_globs[i]);
            write_text_file(cfg, buf);
            assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_GLOB_PATTERN);
        }

        write_text_file(cfg, "[source]\nselect = [{ files = \"**\" }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_NON_AE_SOURCE_FILE);
    }
}

static void test_libraries(void) {
    /* LIB-01: unified [library] with 1-rule-1-library `path` / `system`, static/dynamic/framework,
     * anonymous link-only libs, cross-platform shared key under mutually exclusive `when`,
     * and cross-project topological preservation */
    {
        write_text_file("tmp_proj/lib1/dep/native/dep_win.lib", "w");
        write_text_file("tmp_proj/lib1/dep/native/libdep_mac.a", "m");
        write_text_file(
            "tmp_proj/lib1/dep/project.ae.toml",
            "[source]\nselect = []\n"
            "[library]\n"
            "select = [\n"
            "  { key = \"core_c\", kind = \"static\", path = \"native/dep_win.lib\", when = { os = \"windows\" } },\n"
            "  { key = \"core_c\", kind = \"static\", path = \"native/libdep_mac.a\", when = { os = \"macos\" } },\n"
            "  { kind = \"dynamic\", system = \"m\" },\n"
            "  { kind = \"dynamic\", system = \"c++\" },\n"
            "  { key = \"sec\", kind = \"framework\", system = \"Security\", when = { os = \"macos\" } },\n"
            "]\n"
        );

        write_text_file("tmp_proj/lib1/app/native/sqlite3.lib", "s");
        write_text_file("tmp_proj/lib1/app/native/libsqlite3.dylib", "d");
        write_text_file(
            "tmp_proj/lib1/app/project.ae.toml",
            "[source]\nselect = []\n"
            "[dependency]\nselect = [{ key = \"dep\", path = \"../dep\" }]\n"
            "[library]\n"
            "select = [\n"
            "  { key = \"sqlite\", kind = \"dynamic\", path = \"native/sqlite3.lib\", when = { os = \"windows\" } },\n"
            "  { key = \"sqlite\", kind = \"dynamic\", path = \"native/libsqlite3.dylib\", when = { os = \"macos\" } },\n"
            "  { key = \"sqlite\", kind = \"dynamic\", system = \"sqlite3\", when = { os = \"linux\" } },\n"
            "  { key = \"uuid\", kind = \"static\", system = \"uuid\", when = { os = \"windows\" } },\n"
            "  { key = \"kernel32\", kind = \"dynamic\", system = \"kernel32\", when = { os = \"windows\" } },\n"
            "  { key = \"cf\", kind = \"framework\", system = \"CoreFoundation\", when = { os = \"macos\" } },\n"
            "  { key = \"metal\", kind = \"framework\", system = \"Metal\", when = { os = \"macos\" } },\n"
            "  { kind = \"dynamic\", system = \"m\" },\n"
            "]\n"
        );

        /* macOS check */
        ProjectLoadOptions opts = default_opts();
        opts.target.os = PROJECT_OS_MACOS;
        opts.target.arch = PROJECT_ARCH_AARCH64;
        opts.target.abi = PROJECT_ABI_DARWIN;

        SourceManager *sm = ae_source_manager_create();
        Arena *arena = ae_arena_create();
        ProjectLoadResult r = ae_project_load("tmp_proj/lib1/app/project.ae.toml", &opts, sm, arena);
        TEST_ASSERT_NOT_NULL(r.graph);
        TEST_ASSERT_EQUAL_size_t(2, r.graph->projects.count);
        const Project *app = r.graph->projects.data[0];
        const Project *dep = r.graph->projects.data[1];

        TEST_ASSERT_EQUAL_size_t(4, app->libraries.count);
        TEST_ASSERT_TRUE(ae_string_view_equal(app->libraries.data[0].key, AE_STRING_VIEW_LIT("sqlite")));
        TEST_ASSERT_EQUAL_INT(PROJECT_LIBRARY_DYNAMIC, app->libraries.data[0].kind);
        TEST_ASSERT_EQUAL_INT(PROJECT_LIBRARY_SOURCE_PATH, app->libraries.data[0].source);
        TEST_ASSERT_TRUE(ae_string_view_ends_with(app->libraries.data[0].abs_path, AE_STRING_VIEW_LIT("native/libsqlite3.dylib")));
        TEST_ASSERT_TRUE(ae_string_view_equal(app->libraries.data[0].rel_path, AE_STRING_VIEW_LIT("native/libsqlite3.dylib")));
        TEST_ASSERT_NULL(app->libraries.data[0].system_name.data);

        TEST_ASSERT_TRUE(ae_string_view_equal(app->libraries.data[1].key, AE_STRING_VIEW_LIT("cf")));
        TEST_ASSERT_EQUAL_INT(PROJECT_LIBRARY_FRAMEWORK, app->libraries.data[1].kind);
        TEST_ASSERT_EQUAL_INT(PROJECT_LIBRARY_SOURCE_SYSTEM, app->libraries.data[1].source);
        TEST_ASSERT_NULL(app->libraries.data[1].abs_path.data);
        TEST_ASSERT_NULL(app->libraries.data[1].rel_path.data);
        TEST_ASSERT_TRUE(ae_string_view_equal(app->libraries.data[1].system_name, AE_STRING_VIEW_LIT("CoreFoundation")));

        TEST_ASSERT_TRUE(ae_string_view_equal(app->libraries.data[2].key, AE_STRING_VIEW_LIT("metal")));
        TEST_ASSERT_EQUAL_INT(PROJECT_LIBRARY_FRAMEWORK, app->libraries.data[2].kind);
        TEST_ASSERT_TRUE(ae_string_view_equal(app->libraries.data[2].system_name, AE_STRING_VIEW_LIT("Metal")));

        TEST_ASSERT_NULL(app->libraries.data[3].key.data);
        TEST_ASSERT_EQUAL_size_t(0, app->libraries.data[3].key.length);
        TEST_ASSERT_EQUAL_INT(PROJECT_LIBRARY_SOURCE_SYSTEM, app->libraries.data[3].source);
        TEST_ASSERT_TRUE(ae_string_view_equal(app->libraries.data[3].system_name, AE_STRING_VIEW_LIT("m")));

        TEST_ASSERT_EQUAL_size_t(4, dep->libraries.count);
        TEST_ASSERT_TRUE(ae_string_view_equal(dep->libraries.data[0].key, AE_STRING_VIEW_LIT("core_c")));
        TEST_ASSERT_EQUAL_INT(PROJECT_LIBRARY_STATIC, dep->libraries.data[0].kind);
        TEST_ASSERT_TRUE(ae_string_view_equal(dep->libraries.data[0].rel_path, AE_STRING_VIEW_LIT("native/libdep_mac.a")));
        TEST_ASSERT_TRUE(ae_string_view_equal(dep->libraries.data[1].system_name, AE_STRING_VIEW_LIT("m")));
        TEST_ASSERT_TRUE(ae_string_view_equal(dep->libraries.data[2].system_name, AE_STRING_VIEW_LIT("c++")));
        TEST_ASSERT_TRUE(ae_string_view_equal(dep->libraries.data[3].key, AE_STRING_VIEW_LIT("sec")));

        /* Windows check: inactive macOS frameworks skipped cleanly; static system lib `uuid` + dynamic `kernel32` */
        opts.target.os = PROJECT_OS_WINDOWS;
        opts.target.arch = PROJECT_ARCH_X86_64;
        opts.target.abi = PROJECT_ABI_MSVC;
        ProjectLoadResult r_win = ae_project_load("tmp_proj/lib1/app/project.ae.toml", &opts, sm, arena);
        TEST_ASSERT_NOT_NULL(r_win.graph);
        const Project *app_win = r_win.graph->entry_project;
        TEST_ASSERT_EQUAL_size_t(4, app_win->libraries.count);
        TEST_ASSERT_TRUE(ae_string_view_equal(app_win->libraries.data[0].rel_path, AE_STRING_VIEW_LIT("native/sqlite3.lib")));
        TEST_ASSERT_TRUE(ae_string_view_equal(app_win->libraries.data[1].key, AE_STRING_VIEW_LIT("uuid")));
        TEST_ASSERT_EQUAL_INT(PROJECT_LIBRARY_STATIC, app_win->libraries.data[1].kind);
        TEST_ASSERT_EQUAL_INT(PROJECT_LIBRARY_SOURCE_SYSTEM, app_win->libraries.data[1].source);
        TEST_ASSERT_TRUE(ae_string_view_equal(app_win->libraries.data[1].system_name, AE_STRING_VIEW_LIT("uuid")));
        TEST_ASSERT_TRUE(ae_string_view_equal(app_win->libraries.data[2].key, AE_STRING_VIEW_LIT("kernel32")));
        TEST_ASSERT_EQUAL_INT(PROJECT_LIBRARY_DYNAMIC, app_win->libraries.data[2].kind);
        TEST_ASSERT_TRUE(ae_string_view_equal(app_win->libraries.data[2].system_name, AE_STRING_VIEW_LIT("kernel32")));

        ae_arena_destroy(arena);
        ae_source_manager_destroy(sm);
    }

    /* LIB-02 & LIB-03 errors */
    {
        ProjectLoadOptions opts = default_opts();
        const char *cfg = "tmp_proj/lib_err/project.ae.toml";
        write_text_file("tmp_proj/lib_err/src/a.ae", "");
        make_dirs("tmp_proj/lib_err/native_dir");

        /* Old table names rejected as unknown top-level keys */
        write_text_file(cfg, "[link_libraries]\nselect = []\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_UNKNOWN_TOP_LEVEL_KEY);
        write_text_file(cfg, "[system_libraries]\nselect = []\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_UNKNOWN_TOP_LEVEL_KEY);

        /* LIB-02: dir & legacy files forbidden (101), missing select/kind (102), array path/system (103),
         * invalid kind (104), path/system XOR (805), framework+path (805) */
        write_text_file(cfg, "[library]\ndir = \"native\"\nselect = []\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_UNKNOWN_FIELD);

        write_text_file(cfg, "[library]\nselect = [{ kind = \"static\", files = \"native/a.lib\" }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_UNKNOWN_FIELD);

        write_text_file(cfg, "[library]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_MISSING_REQUIRED_FIELD);

        write_text_file(cfg, "[library]\nselect = [{ system = \"m\" }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_MISSING_REQUIRED_FIELD);

        write_text_file(cfg, "[library]\nselect = [{ kind = \"dynamic\", system = [\"m\"] }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_FIELD_TYPE);

        write_text_file(cfg, "[library]\nselect = [{ kind = \"static\", path = [\"a.lib\"] }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_FIELD_TYPE);

        write_text_file(cfg, "[library]\nselect = [{ kind = \"shared\", system = \"m\" }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_FIELD_VALUE);

        write_text_file(cfg, "[library]\nselect = [{ kind = \"dynamic\" }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_LIBRARY_RULE);

        write_text_file(cfg, "[library]\nselect = [{ kind = \"dynamic\", path = \"a.lib\", system = \"m\" }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_LIBRARY_RULE);

        write_text_file(cfg, "[library]\nselect = [{ kind = \"framework\", path = \"a.dylib\", when = { os = \"macos\" } }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_LIBRARY_RULE);

        /* LIB-03: invalid key (802), invalid system name (800), framework on non-macOS (801),
         * duplicate active key (803), missing or directory active path (804) */
        write_text_file(cfg, "[library]\nselect = [{ key = \"never\", kind = \"dynamic\", system = \"m\", when = { os = \"linux\" } }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_LIBRARY_KEY);

        write_text_file(cfg, "[library]\nselect = [{ key = \"bad-key\", kind = \"dynamic\", system = \"m\" }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_LIBRARY_KEY);

        static const char *const bad_names[] = {"-lm", ".foo", "a/b", "a\\\\b", "a b", ""};
        for (size_t i = 0; i < sizeof(bad_names) / sizeof(bad_names[0]); ++i) {
            char buf[192];
            snprintf(buf, sizeof(buf),
                     "[library]\nselect = [{ when = { os = \"linux\" }, kind = \"dynamic\", system = \"%s\" }]\n",
                     bad_names[i]);
            write_text_file(cfg, buf);
            assert_load_err(cfg, &opts, PROJECT_ERROR_INVALID_SYSTEM_LIBRARY_NAME);
        }

        write_text_file(cfg, "[library]\nselect = [{ key = \"cocoa\", kind = \"framework\", system = \"Cocoa\" }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_UNSUPPORTED_FRAMEWORK_TARGET);

        opts.target.os = PROJECT_OS_LINUX;
        opts.target.abi = PROJECT_ABI_GNU;
        assert_load_err(cfg, &opts, PROJECT_ERROR_UNSUPPORTED_FRAMEWORK_TARGET);

        write_text_file(
            cfg,
            "[library]\nselect = [\n"
            "  { key = \"dup\", kind = \"dynamic\", system = \"m\" },\n"
            "  { key = \"dup\", kind = \"dynamic\", system = \"dl\" },\n"
            "]\n"
        );
        assert_load_err(cfg, &opts, PROJECT_ERROR_DUPLICATE_LIBRARY_KEY);

        /* Active missing path or directory path -> 804 */
        write_text_file(cfg, "[library]\nselect = [{ key = \"miss\", kind = \"static\", path = \"native/missing.a\" }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_LIBRARY_NOT_FOUND);

        write_text_file(cfg, "[library]\nselect = [{ key = \"dir\", kind = \"static\", path = \"native_dir\" }]\n");
        assert_load_err(cfg, &opts, PROJECT_ERROR_LIBRARY_NOT_FOUND);

        /* Inactive missing path is allowed */
        write_text_file(cfg, "[library]\nselect = [{ key = \"miss\", kind = \"static\", path = \"native/missing.a\", when = { os = \"windows\" } }]\n");
        SourceManager *sm = ae_source_manager_create();
        Arena *arena = ae_arena_create();
        ProjectLoadResult r_inact = ae_project_load(cfg, &opts, sm, arena);
        TEST_ASSERT_NOT_NULL(r_inact.graph);
        TEST_ASSERT_EQUAL_size_t(0, r_inact.graph->entry_project->libraries.count);

        /* Empty select = [] is valid */
        write_text_file(cfg, "[library]\nselect = []\n");
        ProjectLoadResult r = ae_project_load(cfg, &opts, sm, arena);
        TEST_ASSERT_NOT_NULL(r.graph);
        TEST_ASSERT_NULL(r.graph->entry_project->libraries.data);
        TEST_ASSERT_EQUAL_size_t(0, r.graph->entry_project->libraries.count);
        ae_arena_destroy(arena);
        ae_source_manager_destroy(sm);
    }
}

static void test_copy_strip_full_and_macos_ci(void) {
    /* OUTPUT-05: strip_prefix cannot strip full filename */
    {
        ProjectLoadOptions opts = default_opts();
        const char *cfg = "tmp_proj/cp_full/project.ae.toml";
        write_text_file("tmp_proj/cp_full/src/a.ae", "");
        write_text_file("tmp_proj/cp_full/rt/win/a.dll", "x");
        write_text_file(
            cfg,
            "[copy_to_output]\nselect = [{ files = \"rt/win/a.dll\", strip_prefix = \"rt/win/a.dll\" }]\n"
        );
        assert_load_err(cfg, &opts, PROJECT_ERROR_STRIP_PREFIX_MISMATCH);
    }

    /* OUTPUT-07: macOS target enforces case-insensitive deploy conflict check */
    {
        ProjectLoadOptions opts = default_opts();
        opts.target.os = PROJECT_OS_MACOS;
        opts.target.arch = PROJECT_ARCH_AARCH64;
        opts.target.abi = PROJECT_ABI_DARWIN;
        const char *cfg = "tmp_proj/cp_mac/project.ae.toml";
        write_text_file("tmp_proj/cp_mac/src/a.ae", "");
        write_text_file("tmp_proj/cp_mac/rt/a.bin", "1");
        write_text_file("tmp_proj/cp_mac/rt/b.bin", "2");
        write_text_file(
            cfg,
            "[copy_to_output]\n"
            "select = [\n"
            "  { files = \"rt/a.bin\", strip_prefix = \"rt\", to = \"Assets\" },\n"
            "  { files = \"rt/b.bin\", strip_prefix = \"rt\", to = \"assets/a.bin\" },\n"
            "]\n"
        );
        assert_load_err(cfg, &opts, PROJECT_ERROR_COPY_TARGET_CONFLICT);

        write_text_file(
            cfg,
            "[copy_to_output]\n"
            "select = [\n"
            "  { files = \"rt/a.bin\", strip_prefix = \"rt\", to = \"Data\" },\n"
            "  { files = \"rt/a.bin\", strip_prefix = \"rt\", to = \"data\" },\n"
            "]\n"
        );
        assert_load_err(cfg, &opts, PROJECT_ERROR_COPY_TARGET_CONFLICT);
    }
}

static bool create_file_symlink_or_ignore(const char *link_path, const char *target_path) {
#ifdef _WIN32
    if (GetFileAttributesA(link_path) != INVALID_FILE_ATTRIBUTES) {
        return true;
    }
    if (!CreateSymbolicLinkA(link_path, target_path, SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE)) {
        DWORD error = GetLastError();
        if (error == ERROR_PRIVILEGE_NOT_HELD || error == ERROR_ACCESS_DENIED || error == ERROR_NOT_SUPPORTED) {
            TEST_IGNORE_MESSAGE("Cannot create file symlinks on this host");
            return false;
        }
        TEST_FAIL_MESSAGE("Cannot create file symlink");
        return false;
    }
    return true;
#else
    if (symlink(target_path, link_path) != 0) {
        TEST_ASSERT_EQUAL_INT(EEXIST, errno);
    }
    return true;
#endif
}

static void test_file_symlink_boundaries(void) {
    ProjectLoadOptions opts = default_opts();
#ifdef _WIN32
    const char *outside_rel = "..\\..\\outside.bin";
    const char *inside_rel = "..\\internal\\ok.ae";
#else
    const char *outside_rel = "../../outside.bin";
    const char *inside_rel = "../internal/ok.ae";
#endif

    /* EMBED-05: embed symlink pointing outside project root -> 501 */
    write_text_file("tmp_proj/fsym/outside.bin", "secret");
    write_text_file("tmp_proj/fsym/proj/src/main.ae", "");
    write_text_file("tmp_proj/fsym/proj/internal/ok.ae", "");
    make_dirs("tmp_proj/fsym/proj/assets");
    if (!create_file_symlink_or_ignore("tmp_proj/fsym/proj/assets/ext.bin", outside_rel)) {
        return;
    }
    write_text_file(
        "tmp_proj/fsym/proj/project.ae.toml",
        "[embed]\nselect = [{ key = \"ext\", path = \"assets/ext.bin\" }]\n"
    );
    assert_load_err("tmp_proj/fsym/proj/project.ae.toml", &opts, PROJECT_ERROR_PATH_ESCAPES_ROOT);

    /* LIB symlink pointing outside project root -> 501 */
    write_text_file(
        "tmp_proj/fsym/proj/project.ae.toml",
        "[library]\nselect = [{ key = \"ext\", kind = \"static\", path = \"assets/ext.bin\" }]\n"
    );
    assert_load_err("tmp_proj/fsym/proj/project.ae.toml", &opts, PROJECT_ERROR_PATH_ESCAPES_ROOT);

    /* FILES-16: unselected escaping file symlink is allowed; selected escaping symlink -> 501; in-root symlink allowed */
    if (!create_file_symlink_or_ignore("tmp_proj/fsym/proj/src/ext_unused.txt", outside_rel)) {
        return;
    }
    if (!create_file_symlink_or_ignore("tmp_proj/fsym/proj/src/in_root.ae", inside_rel)) {
        return;
    }
    write_text_file(
        "tmp_proj/fsym/proj/project.ae.toml",
        "[source]\nselect = [{ files = \"**/*.ae\" }]\n"
    );
    {
        SourceManager *sm = ae_source_manager_create();
        Arena *arena = ae_arena_create();
        ProjectLoadResult r = ae_project_load("tmp_proj/fsym/proj/project.ae.toml", &opts, sm, arena);
        TEST_ASSERT_NOT_NULL(r.graph);
        TEST_ASSERT_EQUAL_size_t(2, r.graph->entry_project->sources.count);
        ae_arena_destroy(arena);
        ae_source_manager_destroy(sm);
    }

    write_text_file(
        "tmp_proj/fsym/proj_sel/project.ae.toml",
        "[source]\nselect = [{ files = \"**/*.ae\" }]\n"
    );
    make_dirs("tmp_proj/fsym/proj_sel/src");
    if (!create_file_symlink_or_ignore("tmp_proj/fsym/proj_sel/src/ext_selected.ae", outside_rel)) {
        return;
    }
    assert_load_err("tmp_proj/fsym/proj_sel/project.ae.toml", &opts, PROJECT_ERROR_PATH_ESCAPES_ROOT);
}

static void test_doc_table_and_singular_keys(void) {
    ProjectLoadOptions opts = default_opts();

    /* Default doc.output is "doc" when [doc] is omitted */
    write_text_file("tmp_proj/doc_cfg/default/project.ae.toml", "");
    write_text_file("tmp_proj/doc_cfg/default/src/main.ae", "");
    {
        SourceManager *sm = ae_source_manager_create();
        Arena *arena = ae_arena_create();
        ProjectLoadResult r = ae_project_load("tmp_proj/doc_cfg/default/project.ae.toml", &opts, sm, arena);
        TEST_ASSERT_NOT_NULL(r.graph);
        TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->doc_output, AE_STRING_VIEW_LIT("doc")));
        ae_arena_destroy(arena);
        ae_source_manager_destroy(sm);
    }

    /* Custom [doc].output normalized cleanly */
    write_text_file("tmp_proj/doc_cfg/custom/project.ae.toml", "[doc]\noutput = \"docs/api/\"\n");
    write_text_file("tmp_proj/doc_cfg/custom/src/main.ae", "");
    {
        SourceManager *sm = ae_source_manager_create();
        Arena *arena = ae_arena_create();
        ProjectLoadResult r = ae_project_load("tmp_proj/doc_cfg/custom/project.ae.toml", &opts, sm, arena);
        TEST_ASSERT_NOT_NULL(r.graph);
        TEST_ASSERT_TRUE(ae_string_view_equal(r.graph->entry_project->doc_output, AE_STRING_VIEW_LIT("docs/api")));
        ae_arena_destroy(arena);
        ae_source_manager_destroy(sm);
    }

    /* Invalid [doc] field / type / "." / ".." / overlap with source.dir & build.dir */
    write_text_file("tmp_proj/doc_cfg/bad/src/main.ae", "");
    write_text_file("tmp_proj/doc_cfg/bad/project.ae.toml", "[doc]\ndir = \"doc\"\n");
    assert_load_err("tmp_proj/doc_cfg/bad/project.ae.toml", &opts, PROJECT_ERROR_UNKNOWN_FIELD);

    write_text_file("tmp_proj/doc_cfg/bad/project.ae.toml", "[doc]\noutput = 123\n");
    assert_load_err("tmp_proj/doc_cfg/bad/project.ae.toml", &opts, PROJECT_ERROR_INVALID_FIELD_TYPE);

    write_text_file("tmp_proj/doc_cfg/bad/project.ae.toml", "[doc]\noutput = \".\"\n");
    assert_load_err("tmp_proj/doc_cfg/bad/project.ae.toml", &opts, PROJECT_ERROR_INVALID_RELATIVE_PATH);

    write_text_file("tmp_proj/doc_cfg/bad/project.ae.toml", "[doc]\noutput = \"../outside\"\n");
    assert_load_err("tmp_proj/doc_cfg/bad/project.ae.toml", &opts, PROJECT_ERROR_INVALID_RELATIVE_PATH);

    write_text_file("tmp_proj/doc_cfg/bad/project.ae.toml", "[doc]\noutput = \"src\"\n");
    assert_load_err("tmp_proj/doc_cfg/bad/project.ae.toml", &opts, PROJECT_ERROR_DIRECTORY_OVERLAP);

    write_text_file("tmp_proj/doc_cfg/bad/project.ae.toml", "[doc]\noutput = \"build/doc\"\n");
    assert_load_err("tmp_proj/doc_cfg/bad/project.ae.toml", &opts, PROJECT_ERROR_DIRECTORY_OVERLAP);

    /* Legacy plural top-level table names must be rejected */
    write_text_file("tmp_proj/doc_cfg/bad/project.ae.toml", "[sources]\ndir = \"src\"\n");
    assert_load_err("tmp_proj/doc_cfg/bad/project.ae.toml", &opts, PROJECT_ERROR_UNKNOWN_TOP_LEVEL_KEY);
    write_text_file("tmp_proj/doc_cfg/bad/project.ae.toml", "[dependencies]\nselect = []\n");
    assert_load_err("tmp_proj/doc_cfg/bad/project.ae.toml", &opts, PROJECT_ERROR_UNKNOWN_TOP_LEVEL_KEY);
    write_text_file("tmp_proj/doc_cfg/bad/project.ae.toml", "[docs]\noutput = \"doc\"\n");
    assert_load_err("tmp_proj/doc_cfg/bad/project.ae.toml", &opts, PROJECT_ERROR_UNKNOWN_TOP_LEVEL_KEY);
}

static void test_default_test_table(void) {
    ProjectLoadOptions test_opts = default_opts();
    test_opts.kind = PROJECT_BUILD_KIND_TEST;
    ProjectLoadOptions norm_opts = default_opts();

    // 1. Omitted [test] with existing test/ selects only **/*.test.ae in TEST build, none in NORMAL build
    write_text_file("tmp_proj/def_test/auto/project.ae.toml", "");
    write_text_file("tmp_proj/def_test/auto/src/main.ae", "");
    write_text_file("tmp_proj/def_test/auto/test/a.test.ae", "");
    write_text_file("tmp_proj/def_test/auto/test/sub/b.test.ae", "");
    write_text_file("tmp_proj/def_test/auto/test/helper.ae", "");
    write_text_file("tmp_proj/def_test/auto/test/notes.txt", "ignored");
    {
        SourceManager *sm = ae_source_manager_create();
        Arena *arena = ae_arena_create();
        ProjectLoadResult rt = ae_project_load("tmp_proj/def_test/auto/project.ae.toml", &test_opts, sm, arena);
        TEST_ASSERT_NOT_NULL(rt.graph);
        TEST_ASSERT_EQUAL_size_t(2, rt.graph->entry_project->tests.count);
        TEST_ASSERT_TRUE(ae_string_view_equal(rt.graph->entry_project->tests.data[0].rel_path, AE_STRING_VIEW_LIT("a.test.ae")));
        TEST_ASSERT_TRUE(ae_string_view_equal(rt.graph->entry_project->tests.data[1].rel_path, AE_STRING_VIEW_LIT("sub/b.test.ae")));

        ProjectLoadResult rn = ae_project_load("tmp_proj/def_test/auto/project.ae.toml", &norm_opts, sm, arena);
        TEST_ASSERT_NOT_NULL(rn.graph);
        TEST_ASSERT_EQUAL_size_t(0, rn.graph->entry_project->tests.count);
        ae_arena_destroy(arena);
        ae_source_manager_destroy(sm);
    }

    /* 2. Omitted [test] with NO test/ directory succeeds in TEST build with 0 test files */
    write_text_file("tmp_proj/def_test/no_dir/project.ae.toml", "");
    write_text_file("tmp_proj/def_test/no_dir/src/main.ae", "");
    {
        SourceManager *sm = ae_source_manager_create();
        Arena *arena = ae_arena_create();
        ProjectLoadResult rt = ae_project_load("tmp_proj/def_test/no_dir/project.ae.toml", &test_opts, sm, arena);
        TEST_ASSERT_NOT_NULL(rt.graph);
        TEST_ASSERT_EQUAL_size_t(0, rt.graph->entry_project->tests.count);
        ae_arena_destroy(arena);
        ae_source_manager_destroy(sm);
    }

    /* 3. Explicit empty [test] requires test/ to exist in TEST build (allowed missing in NORMAL build) */
    write_text_file("tmp_proj/def_test/explicit_missing/project.ae.toml", "[test]\n");
    write_text_file("tmp_proj/def_test/explicit_missing/src/main.ae", "");
    {
        SourceManager *sm = ae_source_manager_create();
        Arena *arena = ae_arena_create();
        ProjectLoadResult rn = ae_project_load("tmp_proj/def_test/explicit_missing/project.ae.toml", &norm_opts, sm, arena);
        TEST_ASSERT_NOT_NULL(rn.graph);
        ae_arena_destroy(arena);
        ae_source_manager_destroy(sm);
    }
    assert_load_err("tmp_proj/def_test/explicit_missing/project.ae.toml", &test_opts, PROJECT_ERROR_DIRECTORY_NOT_FOUND);

    // 4. Explicit [test] with only dir uses default **/*.test.ae
    write_text_file("tmp_proj/def_test/dir_only/project.ae.toml", "[test]\ndir = \"spec\"\n");
    write_text_file("tmp_proj/def_test/dir_only/src/main.ae", "");
    write_text_file("tmp_proj/def_test/dir_only/spec/ok.test.ae", "");
    write_text_file("tmp_proj/def_test/dir_only/spec/util.ae", "");
    {
        SourceManager *sm = ae_source_manager_create();
        Arena *arena = ae_arena_create();
        ProjectLoadResult rt = ae_project_load("tmp_proj/def_test/dir_only/project.ae.toml", &test_opts, sm, arena);
        TEST_ASSERT_NOT_NULL(rt.graph);
        TEST_ASSERT_EQUAL_size_t(1, rt.graph->entry_project->tests.count);
        TEST_ASSERT_TRUE(ae_string_view_equal(rt.graph->entry_project->tests.data[0].rel_path, AE_STRING_VIEW_LIT("ok.test.ae")));
        ae_arena_destroy(arena);
        ae_source_manager_destroy(sm);
    }

    /* 5. Explicit [test] with only select uses default dir = "test" */
    write_text_file("tmp_proj/def_test/sel_only/project.ae.toml", "[test]\nselect = [{ files = \"**/*.ae\" }]\n");
    write_text_file("tmp_proj/def_test/sel_only/src/main.ae", "");
    write_text_file("tmp_proj/def_test/sel_only/test/ok.test.ae", "");
    write_text_file("tmp_proj/def_test/sel_only/test/util.ae", "");
    {
        SourceManager *sm = ae_source_manager_create();
        Arena *arena = ae_arena_create();
        ProjectLoadResult rt = ae_project_load("tmp_proj/def_test/sel_only/project.ae.toml", &test_opts, sm, arena);
        TEST_ASSERT_NOT_NULL(rt.graph);
        TEST_ASSERT_EQUAL_size_t(2, rt.graph->entry_project->tests.count);
        ae_arena_destroy(arena);
        ae_source_manager_destroy(sm);
    }

    /* 6. Overlap with default test.dir ("test") is rejected statically even when [test] is omitted */
    write_text_file("tmp_proj/def_test/overlap/src/main.ae", "");
    write_text_file("tmp_proj/def_test/overlap/project.ae.toml", "[build]\ndir = \"test\"\n");
    assert_load_err("tmp_proj/def_test/overlap/project.ae.toml", &norm_opts, PROJECT_ERROR_DIRECTORY_OVERLAP);
    write_text_file("tmp_proj/def_test/overlap/project.ae.toml", "[doc]\noutput = \"test\"\n");
    assert_load_err("tmp_proj/def_test/overlap/project.ae.toml", &norm_opts, PROJECT_ERROR_DIRECTORY_OVERLAP);
}

static void remove_tree_safe(const char *path) {
#ifdef _WIN32
    DWORD attr = GetFileAttributesA(path);
    if (attr == INVALID_FILE_ATTRIBUTES) return;
    if ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0 && (attr & FILE_ATTRIBUTE_REPARSE_POINT) == 0) {
        char pat[1024];
        int n = snprintf(pat, sizeof(pat), "%s/*", path);
        if (n > 0 && (size_t)n < sizeof(pat)) {
            WIN32_FIND_DATAA fd;
            HANDLE h = FindFirstFileA(pat, &fd);
            if (h != INVALID_HANDLE_VALUE) {
                do {
                    if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
                    char child[1024];
                    int cn = snprintf(child, sizeof(child), "%s/%s", path, fd.cFileName);
                    if (cn > 0 && (size_t)cn < sizeof(child)) {
                        remove_tree_safe(child);
                    }
                } while (FindNextFileA(h, &fd));
                FindClose(h);
            }
        }
        (void)RemoveDirectoryA(path);
    } else if ((attr & FILE_ATTRIBUTE_DIRECTORY) != 0) {
        (void)RemoveDirectoryA(path);
    } else {
        (void)SetFileAttributesA(path, FILE_ATTRIBUTE_NORMAL);
        (void)DeleteFileA(path);
    }
#else
    struct stat st;
    if (lstat(path, &st) != 0) return;
    if (S_ISDIR(st.st_mode)) {
        DIR *d = opendir(path);
        if (d != NULL) {
            struct dirent *ent;
            while ((ent = readdir(d)) != NULL) {
                if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
                char child[1024];
                int cn = snprintf(child, sizeof(child), "%s/%s", path, ent->d_name);
                if (cn > 0 && (size_t)cn < sizeof(child)) {
                    remove_tree_safe(child);
                }
            }
            closedir(d);
        }
        (void)rmdir(path);
    } else {
        (void)unlink(path);
    }
#endif
}

static bool init_native_temp_workdir(char *out_dir, size_t out_cap) {
#ifdef _WIN32
    char raw_tmp[512];
    DWORD n = GetTempPathA((DWORD)sizeof(raw_tmp), raw_tmp);
    if (n == 0 || n >= sizeof(raw_tmp)) return false;
    char long_tmp[512];
    DWORD ln = GetLongPathNameA(raw_tmp, long_tmp, (DWORD)sizeof(long_tmp));
    const char *base = (ln > 0 && ln < sizeof(long_tmp)) ? long_tmp : raw_tmp;
    char norm[512];
    snprintf(norm, sizeof(norm), "%s", base);
    size_t len = strlen(norm);
    for (size_t i = 0; i < len; ++i) {
        if (norm[i] == '\\') norm[i] = '/';
    }
    while (len > 1 && norm[len - 1] == '/') norm[--len] = '\0';
    int wn = snprintf(out_dir, out_cap, "%s/ae_proj_test_%lu", norm, (unsigned long)GetCurrentProcessId());
    if (wn <= 0 || (size_t)wn >= out_cap) return false;
#else
    const char *base = getenv("TMPDIR");
    if (base == NULL || base[0] == '\0') base = "/tmp";
    size_t len = strlen(base);
    while (len > 1 && base[len - 1] == '/') --len;
    int wn = snprintf(out_dir, out_cap, "%.*s/ae_proj_test_%lu", (int)len, base, (unsigned long)getpid());
    if (wn <= 0 || (size_t)wn >= out_cap) return false;
#endif
    remove_tree_safe(out_dir);
    make_dirs(out_dir);
    return true;
}

int main(int argc, char **argv) {
    char abs_exe[1024];
#ifdef _WIN32
    if (_fullpath(abs_exe, argv[0], sizeof(abs_exe)) != NULL) {
        g_exe_path = abs_exe;
    } else {
        g_exe_path = argv[0];
    }
#else
    if (realpath(argv[0], abs_exe) != NULL) {
        g_exe_path = abs_exe;
    } else {
        g_exe_path = argv[0];
    }
#endif
    if (argc == 3 && strcmp(argv[1], "--death") == 0) {
        return run_death_case(argv[2]);
    }

    char orig_cwd[1024];
    bool has_orig_cwd = false;
    char tmp_workdir[1024];
    bool has_tmp_workdir = false;
#ifdef _WIN32
    has_orig_cwd = (_getcwd(orig_cwd, sizeof(orig_cwd)) != NULL);
    if (init_native_temp_workdir(tmp_workdir, sizeof(tmp_workdir)) && _chdir(tmp_workdir) == 0) {
        has_tmp_workdir = true;
    }
#else
    has_orig_cwd = (getcwd(orig_cwd, sizeof(orig_cwd)) != NULL);
    if (init_native_temp_workdir(tmp_workdir, sizeof(tmp_workdir)) && chdir(tmp_workdir) == 0) {
        has_tmp_workdir = true;
    }
#endif

    UNITY_BEGIN();
    RUN_TEST(test_api_and_death);
    RUN_TEST(test_minimal_and_free_metadata);
    RUN_TEST(test_schema_targets_and_when);
    RUN_TEST(test_dependencies);
    RUN_TEST(test_relocated_tree);
    RUN_TEST(test_repository_contract);
    RUN_TEST(test_static_path_checks);
    RUN_TEST(test_link_boundaries);
    RUN_TEST(test_repository_and_order);
    RUN_TEST(test_shared_directories);
    RUN_TEST(test_physical_alias);
    RUN_TEST(test_unicode_selection);
    RUN_TEST(test_shortest_key_path);
    RUN_TEST(test_output_isolation);
    RUN_TEST(test_sources_order_and_validation);
    RUN_TEST(test_copy_to_output_and_conflicts);
    RUN_TEST(test_embeds_table_and_validation);
    RUN_TEST(test_bom_and_cross_host_paths);
    RUN_TEST(test_glob_rules_and_ae_case);
    RUN_TEST(test_libraries);
    RUN_TEST(test_copy_strip_full_and_macos_ci);
    RUN_TEST(test_file_symlink_boundaries);
    RUN_TEST(test_doc_table_and_singular_keys);
    RUN_TEST(test_default_test_table);
    int res = UNITY_END();

    if (has_tmp_workdir) {
        if (has_orig_cwd) {
#ifdef _WIN32
            (void)_chdir(orig_cwd);
#else
            (void)chdir(orig_cwd);
#endif
        }
        remove_tree_safe(tmp_workdir);
    }
    return res;
}
