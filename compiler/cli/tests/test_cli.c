#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "cli_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <unity.h>

/* ========================================================================= */
/* Test harness helpers                                                      */
/* ========================================================================= */
static char g_test_root[512];
static char g_fake_exe[512];
static char g_fake_home[512];
static int g_run_seq = 0;

static void make_path(char *dst, size_t dst_sz, const char *base, const char *rel) {
    if (rel == NULL || rel[0] == '\0') {
        snprintf(dst, dst_sz, "%s", base);
    } else {
        snprintf(dst, dst_sz, "%s/%s", base, rel);
    }
}

static void write_text_file(const char *path, const char *content) {
    Arena *a = ae_arena_create();
    char *dir = cli_path_dirname(a, path);
    TEST_ASSERT_TRUE_MESSAGE(cli_mkdir_p(dir), path);
    bool ok = cli_write_file_bytes(path, (const uint8_t *)content, strlen(content));
    ae_arena_destroy(a);
    TEST_ASSERT_TRUE_MESSAGE(ok, path);
}

typedef struct CliRunCapture {
    int rc;
    char *out_text;
    char *err_text;
} CliRunCapture;

static char *read_stream_file(Arena *arena, const char *path) {
    size_t len = 0;
    uint8_t *bytes = cli_read_file_bytes(arena, path, &len);
    if (bytes == NULL) return cli_arena_strdup(arena, "");
    return ae_arena_strndup(arena, (const char *)bytes, len);
}

static CliRunCapture run_cli(
    Arena *arena,
    int argc,
    const char *const *argv,
    const char *cwd,
    const char *ae_home,
    const char *no_color,
    bool stderr_tty
) {
    char out_path[512];
    char err_path[512];
    int seq = ++g_run_seq;
    snprintf(out_path, sizeof(out_path), "%s/_cap_out_%d.txt", g_test_root, seq);
    snprintf(err_path, sizeof(err_path), "%s/_cap_err_%d.txt", g_test_root, seq);

    FILE *fout = fopen(out_path, "wb");
    FILE *ferr = fopen(err_path, "wb");
    TEST_ASSERT_NOT_NULL(fout);
    TEST_ASSERT_NOT_NULL(ferr);

    CliEnv env;
    memset(&env, 0, sizeof(env));
    env.exe_path = g_fake_exe;
    env.cwd = (cwd != NULL) ? cwd : g_test_root;
    env.env_ae_home = ae_home;
    env.env_no_color = no_color;
    env.stderr_is_tty = stderr_tty;
    env.out_stream = fout;
    env.err_stream = ferr;

    /* Inject AE_SYSROOT_LIB_DIR for build/run/test commands when fake_home has no sysroot */
    bool need_sysroot = false;
    if (argc >= 2 && (strcmp(argv[1], "build") == 0 || strcmp(argv[1], "run") == 0 || strcmp(argv[1], "test") == 0)) {
        bool has_explicit = false;
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "--") == 0) break;
            if (strcmp(argv[i], "--sysroot-dir") == 0 || strncmp(argv[i], "--sysroot-dir=", 14) == 0) {
                has_explicit = true;
                break;
            }
        }
        if (!has_explicit && cli_dir_exists(AE_SYSROOT_LIB_DIR)) {
            need_sysroot = true;
        }
    }

    int rc = 1;
    if (need_sysroot) {
        const char **ext_argv = (const char **)ae_malloc((size_t)(argc + 2) * sizeof(const char *));
        int split = argc;
        for (int i = 2; i < argc; ++i) {
            if (strcmp(argv[i], "--") == 0) { split = i; break; }
        }
        int wi = 0;
        for (int i = 0; i < split; ++i) ext_argv[wi++] = argv[i];
        ext_argv[wi++] = "--sysroot-dir";
        ext_argv[wi++] = AE_SYSROOT_LIB_DIR;
        for (int i = split; i < argc; ++i) ext_argv[wi++] = argv[i];
        rc = ae_cli_run_with_env(wi, ext_argv, &env);
        ae_free(ext_argv);
    } else {
        rc = ae_cli_run_with_env(argc, argv, &env);
    }
    fclose(fout);
    fclose(ferr);

    CliRunCapture cap;
    cap.rc = rc;
    cap.out_text = read_stream_file(arena, out_path);
    cap.err_text = read_stream_file(arena, err_path);
    cli_remove_file_if_exists(out_path);
    cli_remove_file_if_exists(err_path);
    return cap;
}

static const char *host_exe_name(const char *base, char *buf, size_t sz) {
#ifdef _WIN32
    snprintf(buf, sz, "%s.exe", base);
#else
    snprintf(buf, sz, "%s", base);
#endif
    return buf;
}

static const char *host_dylib_name(const char *base, char *buf, size_t sz) {
#ifdef _WIN32
    snprintf(buf, sz, "%s.dll", base);
#elif defined(__APPLE__)
    snprintf(buf, sz, "lib%s.dylib", base);
#else
    snprintf(buf, sz, "lib%s.so", base);
#endif
    return buf;
}

static const char *host_static_lib_name(const char *base, char *buf, size_t sz) {
    ProjectTarget ht = cli_host_target().proj_target;
    snprintf(buf, sz, "%s%s%s", cli_static_lib_prefix(ht), base, cli_static_lib_suffix(ht));
    return buf;
}

static void assert_contains(const char *haystack, const char *needle, const char *ctx_msg) {
    if (strstr(haystack, needle) == NULL) {
        char msg[1024];
        snprintf(msg, sizeof(msg), "%s: expected substring '%s' in:\n%s", ctx_msg, needle, haystack);
        TEST_FAIL_MESSAGE(msg);
    }
}

void setUp(void) {
    /* Shared test root prepared once in main() */
}

void tearDown(void) {
}

/* ========================================================================= */
/* CLI-ARGS-01: Argument parsing & validation                                */
/* ========================================================================= */
static void test_cli_args_parsing_and_validation(void) {
    Arena *a = ae_arena_create();

    /* No subcommand */
    {
        const char *argv[] = {"ae"};
        CliRunCapture c = run_cli(a, 1, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "DRIVER-0001", "no subcommand");
    }

    /* Unknown subcommand */
    {
        const char *argv[] = {"ae", "frobnicate"};
        CliRunCapture c = run_cli(a, 2, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "DRIVER-0001", "unknown subcommand");
    }

    /* Removed --release rejected */
    {
        const char *argv[] = {"ae", "build", "--release"};
        CliRunCapture c = run_cli(a, 3, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "DRIVER-0001", "--release rejected");
    }

    /* Duplicate option rejected */
    {
        const char *argv[] = {"ae", "check", "--mode", "debug", "--mode=release"};
        CliRunCapture c = run_cli(a, 5, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "DRIVER-0001", "duplicate --mode");
    }

    /* Invalid --mode */
    {
        const char *argv[] = {"ae", "build", "--mode", "fast"};
        CliRunCapture c = run_cli(a, 4, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "DRIVER-0001", "bad --mode");
    }

    /* Invalid --emit */
    {
        const char *argv[] = {"ae", "build", "--emit", "ir,elf"};
        CliRunCapture c = run_cli(a, 4, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "DRIVER-0001", "bad --emit");
    }

    /* Invalid --target -> DRIVER-0002 */
    {
        const char *argv[] = {"ae", "check", "--target", "solaris-sparc-gnu"};
        CliRunCapture c = run_cli(a, 4, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "DRIVER-0002", "bad --target");
    }

    /* --static rejected on run / clean */
    {
        const char *argv1[] = {"ae", "clean", "--static"};
        CliRunCapture c1 = run_cli(a, 3, argv1, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c1.rc);
        assert_contains(c1.err_text, "DRIVER-0001", "--static on clean");

        const char *argv2[] = {"ae", "run", "--static"};
        CliRunCapture c2 = run_cli(a, 3, argv2, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c2.rc);
        assert_contains(c2.err_text, "DRIVER-0001", "--static on run");
    }

    /* '--' passthrough rejected on build, accepted in parser on run */
    {
        const char *argv[] = {"ae", "build", "--", "foo"};
        CliRunCapture c = run_cli(a, 4, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "DRIVER-0001", "'--' on build");

        CliOptions opts;
        char err_buf[256];
        const char *rargv[] = {"ae", "run", "-p", "myproj", "--", "--flag", "val"};
        TEST_ASSERT_TRUE(cli_parse_args(7, rargv, &opts, err_buf, sizeof(err_buf)));
        TEST_ASSERT_EQUAL_INT(CLI_CMD_RUN, opts.command);
        TEST_ASSERT_EQUAL_STRING("myproj", opts.project_path);
        TEST_ASSERT_EQUAL_UINT(2u, opts.run_arg_count);
        TEST_ASSERT_EQUAL_STRING("--flag", opts.run_args[0]);
        TEST_ASSERT_EQUAL_STRING("val", opts.run_args[1]);
    }

    /* Help and version shortcuts */
    {
        const char *a1[] = {"ae", "-h"};
        CliRunCapture c1 = run_cli(a, 2, a1, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(0, c1.rc);
        assert_contains(c1.out_text, "ae <subcommand>", "-h output");

        const char *a2[] = {"ae", "help", "build"};
        CliRunCapture c2 = run_cli(a, 3, a2, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(0, c2.rc);
        assert_contains(c2.out_text, "ae build", "help build");

        const char *a3[] = {"ae", "--version"};
        CliRunCapture c3 = run_cli(a, 2, a3, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(0, c3.rc);
        assert_contains(c3.out_text, "ae " AE_VERSION_STRING, "--version");
    }

    ae_arena_destroy(a);
}

/* ========================================================================= */
/* CLI-ENV-01: AE_HOME, fallback, --core-dir/--repo-dir, version          */
/* ========================================================================= */
static void test_cli_env_and_version(void) {
    Arena *a = ae_arena_create();

    /* Version with explicit AE_HOME */
    {
        const char *argv[] = {"ae", "version"};
        CliRunCapture c = run_cli(a, 2, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(0, c.rc);
        assert_contains(c.out_text, "ae " AE_VERSION_STRING, "version header");
        assert_contains(c.out_text, "host: " AE_HOST_TARGET_STR, "host triple");
        assert_contains(c.out_text, "ae_home: ", "ae_home line");
        assert_contains(c.out_text, "core: ", "core line");
        assert_contains(c.out_text, "runtime: ", "runtime line");
        assert_contains(c.out_text, "repo: ", "repo line");
    }

    /* --core-dir, --runtime-dir and --repo-dir override AE_HOME */
    {
        char custom_core[512];
        char custom_runtime[512];
        char custom_repo[512];
        make_path(custom_core, sizeof(custom_core), g_test_root, "ovr_core");
        make_path(custom_runtime, sizeof(custom_runtime), g_test_root, "ovr_runtime");
        make_path(custom_repo, sizeof(custom_repo), g_test_root, "ovr_repo");

        const char *argv[] = {
            "ae", "version", "--core-dir", custom_core,
            "--runtime-dir", custom_runtime, "--repo-dir", custom_repo
        };
        CliRunCapture c = run_cli(a, 8, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(0, c.rc);
        assert_contains(c.out_text, "ovr_core", "core override");
        assert_contains(c.out_text, "ovr_runtime", "runtime override");
        assert_contains(c.out_text, "ovr_repo", "repo override");
    }

    /* Unset AE_HOME falls back to <exe_dir>/.. */
    {
        CliEnv env;
        memset(&env, 0, sizeof(env));
        env.exe_path = AE_BUILD_ROOT_DIR "/bin/ae";
        env.cwd = g_test_root;
        env.env_ae_home = NULL;

        CliOptions opts;
        memset(&opts, 0, sizeof(opts));
        opts.command = CLI_CMD_VERSION;

        CliResolvedPaths paths;
        char err_buf[256];
        TEST_ASSERT_TRUE(cli_resolve_paths(a, &env, &opts, cli_host_target(), &paths, false, err_buf, sizeof(err_buf)));
        TEST_ASSERT_NOT_NULL(strstr(paths.core_dir, "/core"));
        TEST_ASSERT_NOT_NULL(strstr(paths.runtime_dir, "/runtime"));
        TEST_ASSERT_NOT_NULL(strstr(paths.repo_dir, "/repo"));
    }

    /* Missing core library -> DRIVER-0003; missing runtime library -> DRIVER-0011 */
    {
        char empty_home[512];
        char proj_dir[512];
        char cfg[512];
        char src[512];
        make_path(empty_home, sizeof(empty_home), g_test_root, "empty_home");
        make_path(proj_dir, sizeof(proj_dir), g_test_root, "env_missing_core_proj");
        make_path(cfg, sizeof(cfg), proj_dir, "project.ae.toml");
        make_path(src, sizeof(src), proj_dir, "src/main.ae");
        TEST_ASSERT_TRUE(cli_mkdir_p(empty_home));
        write_text_file(cfg, "[source]\ndir = \"src\"\n");
        write_text_file(src, "@entry func main() {}\n");

        const char *argv[] = {"ae", "check", "-p", proj_dir};
        CliRunCapture c = run_cli(a, 4, argv, g_test_root, empty_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "DRIVER-0003", "missing core");

        const char *argv_rt[] = {
            "ae", "check", "-p", proj_dir,
            "--core-dir", AE_CORE_LIB_DIR,
            "--runtime-dir", empty_home
        };
        CliRunCapture crt = run_cli(a, 8, argv_rt, g_test_root, empty_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, crt.rc);
        assert_contains(crt.err_text, "DRIVER-0011", "missing runtime");
    }

    ae_arena_destroy(a);
}

/* ========================================================================= */
/* CLI-DIAG-01: Text snippet, ANSI color + NO_COLOR, JSONL escaping          */
/* ========================================================================= */
static void test_cli_diagnostics_text_and_jsonl(void) {
    Arena *a = ae_arena_create();

    char proj_dir[512];
    char cfg[512];
    char src[512];
    make_path(proj_dir, sizeof(proj_dir), g_test_root, "diag_proj");
    make_path(cfg, sizeof(cfg), proj_dir, "project.ae.toml");
    make_path(src, sizeof(src), proj_dir, "src/main.ae");
    write_text_file(cfg, "[source]\ndir = \"src\"\n");
    write_text_file(src, "@entry func main() {\n    let x: i32 = @;\n}\n");

    /* Text snippet + caret + portable relative path + no color when non-TTY */
    {
        const char *argv[] = {"ae", "check", "-p", proj_dir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 6, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "error[PARSE-", "syntax error header");
        assert_contains(c.err_text, "src/main.ae:2:", "portable relative path");
        assert_contains(c.err_text, "let x: i32 = @;", "source snippet line");
        assert_contains(c.err_text, "^", "caret underline");
        TEST_ASSERT_NULL(strstr(c.err_text, "\x1b["));
    }

    /* Color priority: --color=always overrides NO_COLOR and non-TTY */
    {
        const char *argv[] = {"ae", "check", "-p", proj_dir, "--core-dir", AE_CORE_LIB_DIR, "--color=always"};
        CliRunCapture c = run_cli(a, 7, argv, g_test_root, g_fake_home, "1", false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "\x1b[", "--color=always emits ANSI");
    }

    /* --color=auto on TTY with NO_COLOR=NULL emits ANSI; with NO_COLOR="1" suppresses; with NO_COLOR="" emits ANSI */
    {
        const char *argv[] = {"ae", "check", "-p", proj_dir, "--core-dir", AE_CORE_LIB_DIR, "--color=auto"};
        CliRunCapture c_tty = run_cli(a, 7, argv, g_test_root, g_fake_home, NULL, true);
        assert_contains(c_tty.err_text, "\x1b[", "auto+tty emits ANSI");

        CliRunCapture c_nc = run_cli(a, 7, argv, g_test_root, g_fake_home, "1", true);
        TEST_ASSERT_NULL(strstr(c_nc.err_text, "\x1b["));

        CliRunCapture c_empty_nc = run_cli(a, 7, argv, g_test_root, g_fake_home, "", true);
        assert_contains(c_empty_nc.err_text, "\x1b[", "empty NO_COLOR does not disable color");
    }

    /* --color=never suppresses ANSI even on TTY */
    {
        const char *argv[] = {"ae", "check", "-p", proj_dir, "--core-dir", AE_CORE_LIB_DIR, "--color=never"};
        CliRunCapture c = run_cli(a, 7, argv, g_test_root, g_fake_home, NULL, true);
        TEST_ASSERT_NULL(strstr(c.err_text, "\x1b["));
    }

    /* JSONL format with location and locationless (null path) + JSON escaping */
    {
        const char *argv[] = {"ae", "check", "-p", proj_dir, "--core-dir", AE_CORE_LIB_DIR, "--diag-format=jsonl"};
        CliRunCapture c = run_cli(a, 7, argv, g_test_root, g_fake_home, NULL, true);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        TEST_ASSERT_NULL(strstr(c.err_text, "\x1b["));
        assert_contains(c.err_text, "\"stage\":\"PARSE\"", "jsonl stage");
        assert_contains(c.err_text, "\"severity\":\"error\"", "jsonl severity");
        assert_contains(c.err_text, "\"path\":\"src/main.ae\"", "jsonl path");
        assert_contains(c.err_text, "\"line\":2", "jsonl line");
    }

    {
        /* Locationless error in JSONL -> "path":null, plus direct escaping check */
        char jpath[512];
        make_path(jpath, sizeof(jpath), g_test_root, "_jsonl_esc.txt");
        FILE *fp = fopen(jpath, "wb");
        TEST_ASSERT_NOT_NULL(fp);

        CliDiagContext dctx;
        memset(&dctx, 0, sizeof(dctx));
        dctx.format = CLI_DIAG_FORMAT_JSONL;
        dctx.use_color = false;
        dctx.err_stream = fp;

        cli_diag_emit_simple(
            &dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_WARNING,
            CLI_ERROR_INVALID_ARGS, "quote \" slash \\ nl\ntab\t"
        );
        fclose(fp);

        char *txt = read_stream_file(a, jpath);
        cli_remove_file_if_exists(jpath);
        assert_contains(txt, "\"severity\":\"warning\"", "warning severity");
        assert_contains(txt, "\"stage\":\"DRIVER\",\"code\":1", "driver code");
        assert_contains(txt, "\"path\":null", "null path");
        assert_contains(txt, "quote \\\" slash \\\\ nl\\ntab\\t", "json escapes");
    }

    ae_arena_destroy(a);
}

/* ========================================================================= */
/* CLI-CHECK-01: check creates no build/, reports errors & deploy conflicts  */
/* ========================================================================= */
static void test_cli_check_and_deploy_conflicts(void) {
    Arena *a = ae_arena_create();

    /* Valid check -> rc=0 and NO build/ directory created */
    {
        char pdir[512], cfg[512], src[512], bdir[512];
        make_path(pdir, sizeof(pdir), g_test_root, "check_ok");
        make_path(cfg, sizeof(cfg), pdir, "project.ae.toml");
        make_path(src, sizeof(src), pdir, "src/main.ae");
        make_path(bdir, sizeof(bdir), pdir, "build");
        write_text_file(cfg, "[build]\noutput = \"okapp\"\n[source]\ndir = \"src\"\n");
        write_text_file(src, "@entry func main() {\n    let x: i32 = 1_i32 + 2_i32;\n    let _: i32 = x;\n}\n");

        const char *argv[] = {"ae", "check", "-p", pdir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 6, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);
        TEST_ASSERT_FALSE_MESSAGE(cli_dir_exists(bdir), "ae check must not create build/");
    }

    /* Semantic error reported */
    {
        char pdir[512], cfg[512], src[512];
        make_path(pdir, sizeof(pdir), g_test_root, "check_sem_err");
        make_path(cfg, sizeof(cfg), pdir, "project.ae.toml");
        make_path(src, sizeof(src), pdir, "src/main.ae");
        write_text_file(cfg, "[source]\ndir = \"src\"\n");
        write_text_file(src, "@entry func main() {\n    let x: i32 = true;\n}\n");

        const char *argv[] = {"ae", "check", "--project", pdir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 6, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "SEMANTIC-", "semantic error");
    }

    /* Entry artifact vs [copy_to_output] conflict -> DRIVER-0008 */
    {
        char pdir[512], cfg[512], src[512], conflict_file[512], exename[64];
        host_exe_name("clashapp", exename, sizeof(exename));
        make_path(pdir, sizeof(pdir), g_test_root, "check_conflict_exe");
        make_path(cfg, sizeof(cfg), pdir, "project.ae.toml");
        make_path(src, sizeof(src), pdir, "src/main.ae");
        snprintf(conflict_file, sizeof(conflict_file), "%s/assets/%s", pdir, exename);

        char toml[512];
        snprintf(
            toml, sizeof(toml),
            "[build]\noutput = \"clashapp\"\n"
            "[source]\ndir = \"src\"\n"
            "[copy_to_output]\nselect = [{ files = \"assets/*\", strip_prefix = \"assets\" }]\n"
        );
        write_text_file(cfg, toml);
        write_text_file(src, "@entry func main() {}\n");
        write_text_file(conflict_file, "dummy");

        const char *argv[] = {"ae", "check", "-p", pdir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 6, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "DRIVER-0008", "copy_to_output exe conflict");
    }

    /* Windows MSVC: non-entry dylib reserved <output>.lib vs [copy_to_output] -> DRIVER-0008.
     * Under windows-x86_64-gnu, no .lib implib is reserved so the same check succeeds. */
    {
        char pdir[512], cfg[512], src[512], conflict_file[512];
        make_path(pdir, sizeof(pdir), g_test_root, "check_conflict_implib");
        make_path(cfg, sizeof(cfg), pdir, "project.ae.toml");
        make_path(src, sizeof(src), pdir, "src/lib.ae");
        make_path(conflict_file, sizeof(conflict_file), pdir, "assets/clashlib.lib");
        write_text_file(
            cfg,
            "[build]\noutput = \"clashlib\"\n"
            "[source]\ndir = \"src\"\n"
            "[copy_to_output]\nselect = [{ files = \"assets/*\", strip_prefix = \"assets\" }]\n"
        );
        write_text_file(src, "@public func f(): i32 { return 1_i32; }\n");
        write_text_file(conflict_file, "dummy");

        const char *argv_msvc[] = {
            "ae", "check", "-p", pdir, "--target", "windows-x86_64-msvc", "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture c_msvc = run_cli(a, 8, argv_msvc, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c_msvc.rc);
        assert_contains(c_msvc.err_text, "DRIVER-0008", "reserved implib conflict");

        const char *argv_gnu[] = {
            "ae", "check", "-p", pdir, "--target", "windows-x86_64-gnu", "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture c_gnu = run_cli(a, 8, argv_gnu, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(0, c_gnu.rc);
    }

    ae_arena_destroy(a);
}

/* ========================================================================= */
/* CLI-E2E-01: Multi-project (path + repo dep), embeds, deploy, --emit, run  */
/* ========================================================================= */
static void test_cli_e2e_build_run_multi_project(void) {
    Arena *a = ae_arena_create();

    char ws[512], repo_dir[512], repo_pkg[512], local_dep[512], app_dir[512];
    make_path(ws, sizeof(ws), g_test_root, "e2e_multi");
    make_path(repo_dir, sizeof(repo_dir), ws, "repo");
    make_path(repo_pkg, sizeof(repo_pkg), repo_dir, "math/pkg");
    make_path(local_dep, sizeof(local_dep), ws, "local_dep");
    make_path(app_dir, sizeof(app_dir), ws, "app");

    /* Repo dependency: math/pkg */
    {
        char cfg[512], src[512];
        make_path(cfg, sizeof(cfg), repo_pkg, "project.ae.toml");
        make_path(src, sizeof(src), repo_pkg, "src/math.ae");
        write_text_file(cfg, "[build]\noutput = \"mathpkg\"\n[source]\ndir = \"src\"\n");
        write_text_file(src, "@public func add_ten(x: i32): i32 { return x + 10_i32; }\n");
    }

    /* Local path dependency: local_dep */
    {
        char cfg[512], src[512];
        make_path(cfg, sizeof(cfg), local_dep, "project.ae.toml");
        make_path(src, sizeof(src), local_dep, "src/local.ae");
        write_text_file(cfg, "[build]\noutput = \"localdep\"\n[source]\ndir = \"src\"\n");
        write_text_file(src, "@public func mul_two(x: i32): i32 { return x * 2_i32; }\n");
    }

    /* Entry project: app */
    {
        char cfg[512], src[512], prim_src[512], emb[512], dep_asset[512];
        make_path(cfg, sizeof(cfg), app_dir, "project.ae.toml");
        make_path(src, sizeof(src), app_dir, "src/main.ae");
        make_path(prim_src, sizeof(prim_src), app_dir, "src/prim_checks.ae");
        make_path(emb, sizeof(emb), app_dir, "data/banner.txt");
        make_path(dep_asset, sizeof(dep_asset), app_dir, "assets/config.txt");

        write_text_file(
            cfg,
            "[build]\noutput = \"multiapp\"\n"
            "[dependency]\n"
            "select = [\n"
            "    { key = \"ldep\", path = \"../local_dep\" },\n"
            "    { key = \"rdep\", repo = \"math/pkg\" },\n"
            "]\n"
            "[embed]\n"
            "select = [{ key = \"banner\", path = \"data/banner.txt\" }]\n"
            "[copy_to_output]\n"
            "select = [{ files = \"assets/*.txt\", strip_prefix = \"assets\" }]\n"
            "[source]\ndir = \"src\"\n"
        );
        write_text_file(emb, "AE_OK!");
        write_text_file(dep_asset, "deployed=true\n");
        write_text_file(
            src,
            "@entry func main() {\n"
            "    let a: i32 = rdep::add_ten(11_i32);\n"
            "    let b: i32 = ldep::mul_two(a);\n"
            "    if (b != 42_i32) {\n"
            "        trap(\"math mismatch\");\n"
            "    }\n"
            "    let raw: View$[u8] = @embed(\"banner\");\n"
            "    if (raw.len != 6u) {\n"
            "        trap(\"embed len mismatch\");\n"
            "    }\n"
            "    let first: u8 = *View$[u8]::at(raw, 0u);\n"
            "    let last: u8 = *View$[u8]::at(raw, 5u);\n"
            "    if (first != 65_u8 || last != 33_u8) {\n"
            "        trap(\"embed byte mismatch\");\n"
            "    }\n"
            "    let p2_32: &f32 = var 2.0_f32;\n"
            "    let p2_64: &f64 = var 2.0_f64;\n"
            "    let pnz_32: &f32 = var -0.0_f32;\n"
            "    let pnz_64: &f64 = var -0.0_f64;\n"
            "    let pneg_32: &f32 = var -1.0_f32;\n"
            "    let pneg_64: &f64 = var -1.0_f64;\n"
            "    let psub_32: &f32 = var f32::from_bits(2_u32);\n"
            "    let psub_64: &f64 = var f64::from_bits(1_u64);\n"
            "    let v2_32: f32 = Memory::volatile_load$[f32](p2_32);\n"
            "    let v2_64: f64 = Memory::volatile_load$[f64](p2_64);\n"
            "    let vnz_32: f32 = Memory::volatile_load$[f32](pnz_32);\n"
            "    let vnz_64: f64 = Memory::volatile_load$[f64](pnz_64);\n"
            "    let vneg_32: f32 = Memory::volatile_load$[f32](pneg_32);\n"
            "    let vneg_64: f64 = Memory::volatile_load$[f64](pneg_64);\n"
            "    let vsub_32: f32 = Memory::volatile_load$[f32](psub_32);\n"
            "    let vsub_64: f64 = Memory::volatile_load$[f64](psub_64);\n"
            "    if (Intrinsics::sqrt_f32(4.0_f32) != 2.0_f32 || Intrinsics::sqrt_f64(9.0_f64) != 3.0_f64) {\n"
            "        trap(\"sqrt basic mismatch\");\n"
            "    }\n"
            "    if (f32::to_bits(Intrinsics::sqrt_f32(v2_32)) != 0x3FB5_04F3_u32 ||\n"
            "        f64::to_bits(Intrinsics::sqrt_f64(v2_64)) != 0x3FF6_A09E_667F_3BCD_u64) {\n"
            "        trap(\"sqrt ulp mismatch\");\n"
            "    }\n"
            "    if (f32::to_bits(Intrinsics::sqrt_f32(vnz_32)) != 0x8000_0000_u32 ||\n"
            "        f64::to_bits(Intrinsics::sqrt_f64(vnz_64)) != 0x8000_0000_0000_0000_u64 ||\n"
            "        f64::to_bits(Intrinsics::sqrt_f64(0.0_f64)) != 0_u64) {\n"
            "        trap(\"sqrt zero sign mismatch\");\n"
            "    }\n"
            "    if (Intrinsics::sqrt_f64(f64::INF) != f64::INF || Intrinsics::sqrt_f32(f32::INF) != f32::INF ||\n"
            "        !f64::is_nan(Intrinsics::sqrt_f64(vneg_64)) || !f32::is_nan(Intrinsics::sqrt_f32(vneg_32)) ||\n"
            "        !f64::is_nan(Intrinsics::sqrt_f64(f64::NAN)) || !f32::is_nan(Intrinsics::sqrt_f32(f32::NAN))) {\n"
            "        trap(\"sqrt special mismatch\");\n"
            "    }\n"
            "    if (f32::to_bits(Intrinsics::sqrt_f32(vsub_32)) != 0x1A80_0000_u32 ||\n"
            "        f64::to_bits(Intrinsics::sqrt_f64(vsub_64)) != 0x1E60_0000_0000_0000_u64) {\n"
            "        trap(\"sqrt subnormal mismatch\");\n"
            "    }\n"
            "    if (!String::equal(@file(), \"src/main.ae\")) {\n"
            "        trap(\"canonical @file() mismatch\");\n"
            "    }\n"
            "    check_core_primitives();\n"
            "}\n"
        );
        write_text_file(
            prim_src,
            "func check_core_primitives() {\n"
            "    let pm_max: &u64 = var u64::MAX;\n"
            "    let pm_hi1: &u64 = var 0x8000_0000_0000_0001_u64;\n"
            "    let pm_hi3: &u64 = var 0x8000_0000_0000_0003_u64;\n"
            "    let pm_zero: &u64 = var 0_u64;\n"
            "    let pm_two: &u64 = var 2_u64;\n"
            "    let vm_max: u64 = Memory::volatile_load$[u64](pm_max);\n"
            "    let vm_hi1: u64 = Memory::volatile_load$[u64](pm_hi1);\n"
            "    let vm_hi3: u64 = Memory::volatile_load$[u64](pm_hi3);\n"
            "    let vm_zero: u64 = Memory::volatile_load$[u64](pm_zero);\n"
            "    let vm_two: u64 = Memory::volatile_load$[u64](pm_two);\n"
            "    if (Intrinsics::mul_high_u64(vm_zero, vm_max) != 0_u64 ||\n"
            "        Intrinsics::mul_high_u64(vm_max, 1_u64) != 0_u64 ||\n"
            "        Intrinsics::mul_high_u64(vm_max, vm_max) != 0xFFFF_FFFF_FFFF_FFFE_u64 ||\n"
            "        Intrinsics::mul_high_u64(vm_hi1, vm_hi1) != 0x4000_0000_0000_0001_u64 ||\n"
            "        Intrinsics::mul_high_u64(vm_max, vm_hi3) != 0x8000_0000_0000_0002_u64 ||\n"
            "        Intrinsics::mul_high_u64(vm_hi1, vm_two) != 1_u64) {\n"
            "        trap(\"Intrinsics::mul_high_u64 mismatch\");\n"
            "    }\n"
            "    let cm_ok = u64::checked_mul(0xFFFF_FFFF_u64, 0x1_0000_0001_u64);\n"
            "    if (!(cm_ok is ::Value) || cm_ok->value_or_trap() != u64::MAX) {\n"
            "        trap(\"u64::checked_mul exact max mismatch\");\n"
            "    }\n"
            "    let cm_ov1 = u64::checked_mul(vm_max, vm_two);\n"
            "    let cm_ov2 = u64::checked_mul(1_u64 << 32u, 1_u64 << 32u);\n"
            "    if (!(cm_ov1 is ::Error) || cm_ov1->error_or_trap().kind != ErrorKind::Overflow ||\n"
            "        !(cm_ov2 is ::Error) || cm_ov2->error_or_trap().kind != ErrorKind::Overflow) {\n"
            "        trap(\"u64::checked_mul overflow mismatch\");\n"
            "    }\n"
            "    let secret = var Array$[u8, 8u]{ 0xAA_u8, 0xBB_u8, 0xCC_u8, 0xDD_u8, 0xEE_u8, 0xFF_u8, 0x11_u8, 0x22_u8 };\n"
            "    Memory::volatile_zero_bytes(secret[0u], 8u);\n"
            "    Memory::volatile_zero_bytes(@null(&writeonly u8), 0u);\n"
            "    let zi = var 0u;\n"
            "    while (*zi < 8u) {\n"
            "        if (Memory::volatile_load$[u8](@offset(secret[0u], @itoi(isize, *zi))) != 0_u8) {\n"
            "            trap(\"Memory::volatile_zero_bytes mismatch\");\n"
            "        }\n"
            "        set zi = *zi + 1u;\n"
            "    }\n"
            "}\n"
        );
    }

    /* Build in debug mode with --emit ir,bc,obj,asm */
    {
        const char *argv[] = {
            "ae", "build", "-p", app_dir,
            "--core-dir", AE_CORE_LIB_DIR,
            "--repo-dir", repo_dir,
            "--emit", "ir,bc,obj,asm",
        };
        CliRunCapture c = run_cli(a, 10, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);

        char exename[64], out_exe[512], out_cfg[512], obj_ll[512], obj_bc[512], obj_s[512], out_ll[512];
        host_exe_name("multiapp", exename, sizeof(exename));
        snprintf(out_exe, sizeof(out_exe), "%s/build/%s/debug/out/%s", app_dir, AE_HOST_TARGET_STR, exename);
        snprintf(out_cfg, sizeof(out_cfg), "%s/build/%s/debug/out/config.txt", app_dir, AE_HOST_TARGET_STR);
        snprintf(obj_ll, sizeof(obj_ll), "%s/build/%s/debug/obj/multiapp.ll", app_dir, AE_HOST_TARGET_STR);
        snprintf(obj_bc, sizeof(obj_bc), "%s/build/%s/debug/obj/multiapp.bc", app_dir, AE_HOST_TARGET_STR);
        snprintf(obj_s, sizeof(obj_s), "%s/build/%s/debug/obj/multiapp.s", app_dir, AE_HOST_TARGET_STR);
        snprintf(out_ll, sizeof(out_ll), "%s/build/%s/debug/out/multiapp.ll", app_dir, AE_HOST_TARGET_STR);

        TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(out_exe), "built debug exe exists");
        TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(out_cfg), "copy_to_output deployed");
        TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(obj_ll), "obj/multiapp.ll exists");
        TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(obj_bc), "obj/multiapp.bc exists");
        TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(obj_s), "obj/multiapp.s exists");
        TEST_ASSERT_FALSE_MESSAGE(cli_file_exists(out_ll), "--emit files must NOT pollute out/");

        /* Verify dep/ static archives exist with <pre><output>-<hash16><suf> naming */
        char dep_lib[512];
        char *abs_local = cli_path_real(a, local_dep);
        TEST_ASSERT_NOT_NULL(abs_local);
        uint64_t h = cli_fnv1a_64((const uint8_t *)abs_local, strlen(abs_local));
        ProjectTarget ht = cli_host_target().proj_target;
        snprintf(
            dep_lib, sizeof(dep_lib), "%s/build/%s/debug/dep/%slocaldep-%016llx%s",
            app_dir, AE_HOST_TARGET_STR, cli_static_lib_prefix(ht), (unsigned long long)h, cli_static_lib_suffix(ht)
        );
        TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(dep_lib), dep_lib);
    }

    /* Run in debug mode (with passthrough args after --) */
    {
        const char *argv[] = {
            "ae", "run", "-p", app_dir,
            "--core-dir", AE_CORE_LIB_DIR,
            "--repo-dir", repo_dir,
            "--", "--hello", "world",
        };
        CliRunCapture c = run_cli(a, 11, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);
    }

    /* Run in release mode (verifies release optimization + embedded @__ae_trap runtime) */
    {
        const char *argv[] = {
            "ae", "run", "-p", app_dir,
            "--mode", "release",
            "--core-dir", AE_CORE_LIB_DIR,
            "--repo-dir", repo_dir,
        };
        CliRunCapture c = run_cli(a, 10, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);
        char exename[64], rel_exe[512];
        host_exe_name("multiapp", exename, sizeof(exename));
        snprintf(rel_exe, sizeof(rel_exe), "%s/build/%s/release/out/%s", app_dir, AE_HOST_TARGET_STR, exename);
        TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(rel_exe), "release exe exists");
    }

    ae_arena_destroy(a);
}

/* ========================================================================= */
/* CLI-E2E-02: Runtime trap (explicit + auto) in debug and release           */
/* ========================================================================= */
static void test_cli_e2e_trap_debug_and_release(void) {
    Arena *a = ae_arena_create();

    /* Explicit trap("boom_explicit") in debug (with backtrace) AND release (no backtrace) */
    {
        char pdir[512], cfg[512], src[512];
        make_path(pdir, sizeof(pdir), g_test_root, "e2e_trap_explicit");
        make_path(cfg, sizeof(cfg), pdir, "project.ae.toml");
        make_path(src, sizeof(src), pdir, "src/main.ae");
        write_text_file(cfg, "[build]\noutput = \"trapexp\"\n[source]\ndir = \"src\"\n");
        write_text_file(
            src,
            "@noinline func explode(): never {\n"
            "    trap(\"boom_explicit\");\n"
            "}\n"
            "@entry func main(): never {\n"
            "    explode();\n"
            "}\n"
        );

        const char *modes[2] = {"debug", "release"};
        for (int m = 0; m < 2; ++m) {
            const char *bargv[] = {
                "ae", "build", "-p", pdir,
                "--mode", modes[m],
                "--core-dir", AE_CORE_LIB_DIR,
            };
            CliRunCapture bc = run_cli(a, 8, bargv, g_test_root, g_fake_home, NULL, false);
            TEST_ASSERT_EQUAL_INT_MESSAGE(0, bc.rc, bc.err_text);

            char exename[64], exe_path[512];
            host_exe_name("trapexp", exename, sizeof(exename));
            snprintf(exe_path, sizeof(exe_path), "%s/build/%s/%s/out/%s", pdir, AE_HOST_TARGET_STR, modes[m], exename);
            const char *run_v[1] = {exe_path};
            CliProcessResult pr = cli_run_process(a, run_v, 1u, pdir, true);
            TEST_ASSERT_TRUE(pr.spawned);
            TEST_ASSERT_EQUAL_INT(134, pr.exit_code);
            TEST_ASSERT_NOT_NULL(pr.captured_output);
            assert_contains(pr.captured_output, "trap: boom_explicit", "trap message in stderr");
            assert_contains(pr.captured_output, "at src/main.ae:2:5 in explode", "canonical virtual path + line:col");
            if (m == 0) {
                assert_contains(pr.captured_output, "stack backtrace:", "debug trap must emit backtrace");
                assert_contains(pr.captured_output, "src/main.ae:2", "debug backtrace includes explode line");
                assert_contains(pr.captured_output, "src/main.ae:5", "debug backtrace includes main caller line");
                TEST_ASSERT_NULL_MESSAGE(strstr(pr.captured_output, "__ae_rt_print_backtrace"), "backtrace must hide internal wrapper");
                TEST_ASSERT_NULL_MESSAGE(strstr(pr.captured_output, "__ae_trap_at"), "backtrace must hide __ae_trap_at");
            } else {
                TEST_ASSERT_NULL_MESSAGE(strstr(pr.captured_output, "stack backtrace:"), "release default must omit backtrace");
            }

            /* Also verify ae run forwards exit code 134 */
            const char *rargv[] = {
                "ae", "run", "-p", pdir,
                "--mode", modes[m],
                "--core-dir", AE_CORE_LIB_DIR,
            };
            CliRunCapture rc = run_cli(a, 8, rargv, g_test_root, g_fake_home, NULL, false);
            TEST_ASSERT_EQUAL_INT(134, rc.rc);
        }

        /* Release + --debug-info line-tables: @debug_info() becomes true and invalidates runtime.o cache */
        {
            const char *bargv[] = {
                "ae", "build", "-p", pdir,
                "--mode", "release",
                "--debug-info", "line-tables",
                "--core-dir", AE_CORE_LIB_DIR,
            };
            CliRunCapture bc = run_cli(a, 10, bargv, g_test_root, g_fake_home, NULL, false);
            TEST_ASSERT_EQUAL_INT_MESSAGE(0, bc.rc, bc.err_text);

            char exename[64], exe_path[512];
            host_exe_name("trapexp", exename, sizeof(exename));
            snprintf(exe_path, sizeof(exe_path), "%s/build/%s/release/out/%s", pdir, AE_HOST_TARGET_STR, exename);
            const char *run_v[1] = {exe_path};
            CliProcessResult pr = cli_run_process(a, run_v, 1u, pdir, true);
            TEST_ASSERT_TRUE(pr.spawned);
            TEST_ASSERT_EQUAL_INT(134, pr.exit_code);
            TEST_ASSERT_NOT_NULL(pr.captured_output);
            assert_contains(pr.captured_output, "trap: boom_explicit", "release+line-tables trap message");
            assert_contains(pr.captured_output, "stack backtrace:", "release+line-tables must emit backtrace");
            assert_contains(pr.captured_output, "src/main.ae:2", "release+line-tables backtrace includes explode line");
        }
    }

    /* Automatic runtime trap (array bounds / divide-by-zero) in debug AND release */
    {
        char pdir[512], cfg[512], src[512];
        make_path(pdir, sizeof(pdir), g_test_root, "e2e_trap_auto");
        make_path(cfg, sizeof(cfg), pdir, "project.ae.toml");
        make_path(src, sizeof(src), pdir, "src/main.ae");
        write_text_file(cfg, "[build]\noutput = \"trapauto\"\n[source]\ndir = \"src\"\n");
        write_text_file(
            src,
            "func do_div(a: i32, b: i32): i32 {\n"
            "    return a / b;\n"
            "}\n"
            "@entry func main() {\n"
            "    let zero: &i32 = var 0_i32;\n"
            "    let v: i32 = do_div(10_i32, *zero);\n"
            "    let _: i32 = v;\n"
            "}\n"
        );

        const char *modes[2] = {"debug", "release"};
        for (int m = 0; m < 2; ++m) {
            const char *bargv[] = {
                "ae", "build", "-p", pdir,
                "--mode", modes[m],
                "--core-dir", AE_CORE_LIB_DIR,
            };
            CliRunCapture bc = run_cli(a, 8, bargv, g_test_root, g_fake_home, NULL, false);
            TEST_ASSERT_EQUAL_INT_MESSAGE(0, bc.rc, bc.err_text);

            char exename[64], exe_path[512];
            host_exe_name("trapauto", exename, sizeof(exename));
            snprintf(exe_path, sizeof(exe_path), "%s/build/%s/%s/out/%s", pdir, AE_HOST_TARGET_STR, modes[m], exename);
            const char *run_v[1] = {exe_path};
            CliProcessResult pr = cli_run_process(a, run_v, 1u, pdir, true);
            TEST_ASSERT_TRUE(pr.spawned);
            TEST_ASSERT_EQUAL_INT(134, pr.exit_code);
            TEST_ASSERT_NOT_NULL(pr.captured_output);
            assert_contains(pr.captured_output, "division by zero", "auto div-by-zero trap");
        }
    }

    ae_arena_destroy(a);
}

/* ========================================================================= */
/* CLI-E2E-03: Library modes (dylib no-export, --static) & not-runnable      */
/* ========================================================================= */
static void test_cli_e2e_library_modes_and_not_runnable(void) {
    Arena *a = ae_arena_create();

    /* Non-entry library without @export */
    char libdir[512], cfg[512], src[512];
    make_path(libdir, sizeof(libdir), g_test_root, "e2e_noexp_lib");
    make_path(cfg, sizeof(cfg), libdir, "project.ae.toml");
    make_path(src, sizeof(src), libdir, "src/lib.ae");
    write_text_file(cfg, "[build]\noutput = \"noexplib\"\n[source]\ndir = \"src\"\n");
    write_text_file(src, "@public func internal_helper(x: i32): i32 { return x + 1_i32; }\n");

    /* Default build -> dynamic library; on Windows MSVC, NO .lib when zero exports */
    {
        const char *argv[] = {"ae", "build", "-p", libdir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 6, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);

        char dname[64], dpath[512];
        host_dylib_name("noexplib", dname, sizeof(dname));
        snprintf(dpath, sizeof(dpath), "%s/build/%s/debug/out/%s", libdir, AE_HOST_TARGET_STR, dname);
        TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(dpath), "dylib exists");

#ifdef _WIN32
        char implib[512];
        snprintf(implib, sizeof(implib), "%s/build/%s/debug/out/noexplib.lib", libdir, AE_HOST_TARGET_STR);
        TEST_ASSERT_FALSE_MESSAGE(cli_file_exists(implib), "empty-export MSVC DLL must NOT emit .lib");
#endif
    }

    /* --static -> self-contained static library (including core calls) linked by another aelang executable */
    {
        char slibdir[512], scfg[512], ssrc[512];
        make_path(slibdir, sizeof(slibdir), g_test_root, "e2e_ae_slib");
        make_path(scfg, sizeof(scfg), slibdir, "project.ae.toml");
        make_path(ssrc, sizeof(ssrc), slibdir, "src/lib.ae");
        write_text_file(scfg, "[build]\noutput = \"solslib\"\n[source]\ndir = \"src\"\n");
        write_text_file(
            ssrc,
            "@export(\"solslib_check\")\n"
            "func solslib_check(x: i32) cdecl: i32 {\n"
            "    if (String::equal(\"ok\", \"ok\")) { return x + 7_i32; }\n"
            "    return 0_i32;\n"
            "}\n"
        );

        const char *bargv[] = {"ae", "build", "-p", slibdir, "--static", "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture bc = run_cli(a, 7, bargv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, bc.rc, bc.err_text);

        char sname[64], spath[512];
        host_static_lib_name("solslib", sname, sizeof(sname));
        snprintf(spath, sizeof(spath), "%s/build/%s/debug/out/%s", slibdir, AE_HOST_TARGET_STR, sname);
        TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(spath), "static lib exists");

        char sapp[512], acfg[512], asrc[512], avend[512], avlib[512];
        make_path(sapp, sizeof(sapp), g_test_root, "e2e_ae_slib_host");
        make_path(acfg, sizeof(acfg), sapp, "project.ae.toml");
        make_path(asrc, sizeof(asrc), sapp, "src/main.ae");
        make_path(avend, sizeof(avend), sapp, "vendor");
        TEST_ASSERT_TRUE(cli_mkdir_p(avend));
        snprintf(avlib, sizeof(avlib), "%s/%s", avend, sname);
        TEST_ASSERT_TRUE(cli_copy_file(spath, avlib));

        char atoml[512];
        snprintf(
            atoml, sizeof(atoml),
            "[build]\noutput = \"slibhost\"\n"
            "[library]\nselect = [{ key = \"sl\", kind = \"static\", path = \"vendor/%s\" }]\n"
            "[source]\ndir = \"src\"\n",
            sname
        );
        write_text_file(acfg, atoml);
        write_text_file(
            asrc,
            "@import(sl, \"solslib_check\")\n"
            "func solslib_check(x: i32) cdecl: i32;\n"
            "@entry func main() {\n"
            "    if (!String::equal(\"a\", \"a\") || solslib_check(35_i32) != 42_i32) {\n"
            "        trap(\"slib mismatch\");\n"
            "    }\n"
            "}\n"
        );
        const char *rargv[] = {"ae", "run", "-p", sapp, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture rc = run_cli(a, 6, rargv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, rc.rc, rc.err_text);
    }

    /* ae run on library project -> DRIVER-0005 */
    {
        const char *argv[] = {"ae", "run", "-p", libdir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 6, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "DRIVER-0005", "run on library");
    }

    /* ae run on foreign target -> DRIVER-0005 */
    {
#ifdef _WIN32
        const char *foreign = "linux-aarch64-gnu";
#else
        const char *foreign = "windows-x86_64-msvc";
#endif
        const char *argv[] = {"ae", "run", "-p", libdir, "--target", foreign, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 8, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "DRIVER-0005", "run on foreign target");
    }

    /* Host runnability matrix (same-arch, x86-on-x64 for Windows WoW64 & Linux IA32, foreign arch rejected) */
    {
        CliTargetSpec host = cli_host_target();
        TEST_ASSERT_TRUE(cli_target_runnable_on_host(host));

        CliTargetSpec spec;
        if (host.proj_target.os == PROJECT_OS_WINDOWS && host.proj_target.arch == PROJECT_ARCH_X86_64) {
            TEST_ASSERT_TRUE(cli_parse_target_triple("windows-x86-gnu", &spec));
            TEST_ASSERT_TRUE(cli_target_runnable_on_host(spec));
            TEST_ASSERT_TRUE(cli_parse_target_triple("windows-x86-msvc", &spec));
            TEST_ASSERT_TRUE(cli_target_runnable_on_host(spec));
            TEST_ASSERT_TRUE(cli_parse_target_triple("windows-aarch64-gnu", &spec));
            TEST_ASSERT_FALSE(cli_target_runnable_on_host(spec));
        } else if (host.proj_target.os == PROJECT_OS_LINUX && host.proj_target.arch == PROJECT_ARCH_X86_64) {
            TEST_ASSERT_TRUE(cli_parse_target_triple("linux-x86-gnu", &spec));
            TEST_ASSERT_TRUE(cli_target_runnable_on_host(spec));
            TEST_ASSERT_TRUE(cli_parse_target_triple("linux-x86-musl", &spec));
            TEST_ASSERT_TRUE(cli_target_runnable_on_host(spec));
            TEST_ASSERT_TRUE(cli_parse_target_triple("linux-aarch64-gnu", &spec));
            TEST_ASSERT_FALSE(cli_target_runnable_on_host(spec));
        }
    }

    /* --static on an @entry project -> DRIVER-0001 */
    {
        char adir[512], acfg[512], asrc[512];
        make_path(adir, sizeof(adir), g_test_root, "e2e_static_on_entry");
        make_path(acfg, sizeof(acfg), adir, "project.ae.toml");
        make_path(asrc, sizeof(asrc), adir, "src/main.ae");
        write_text_file(acfg, "[source]\ndir = \"src\"\n");
        write_text_file(asrc, "@entry func main() {}\n");

        const char *argv[] = {"ae", "build", "-p", adir, "--static", "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 7, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "DRIVER-0001", "--static on @entry");
    }

    ae_arena_destroy(a);
}

/* ========================================================================= */
/* CLI-E2E-04: Real dynamic library export/import/load + Windows GUI         */
/* ========================================================================= */
static void test_cli_e2e_dynamic_library_interop_and_gui(void) {
    Arena *a = ae_arena_create();

    /* Project A: dynlib exporting dynlib_compute(a, b) = a * 10 + b */
    char libdir[512], lcfg[512], lsrc[512];
    make_path(libdir, sizeof(libdir), g_test_root, "e2e_dynlib");
    make_path(lcfg, sizeof(lcfg), libdir, "project.ae.toml");
    make_path(lsrc, sizeof(lsrc), libdir, "src/lib.ae");
    write_text_file(lcfg, "[build]\noutput = \"dynlib\"\n[source]\ndir = \"src\"\n");
    write_text_file(
        lsrc,
        "@export(\"dynlib_compute\")\n"
        "func compute(a: i32, b: i32) cdecl: i32 {\n"
        "    return a * 10_i32 + b;\n"
        "}\n"
    );

    {
        const char *argv[] = {"ae", "build", "-p", libdir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 6, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);
    }

    char dname[64], built_dylib[512];
    host_dylib_name("dynlib", dname, sizeof(dname));
    snprintf(built_dylib, sizeof(built_dylib), "%s/build/%s/debug/out/%s", libdir, AE_HOST_TARGET_STR, dname);
    TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(built_dylib), "built dynlib exists");

    bool is_host_msvc = (cli_host_target().proj_target.os == PROJECT_OS_WINDOWS &&
                         cli_host_target().proj_target.abi == PROJECT_ABI_MSVC);
    if (is_host_msvc) {
        char built_implib[512];
        snprintf(built_implib, sizeof(built_implib), "%s/build/%s/debug/out/dynlib.lib", libdir, AE_HOST_TARGET_STR);
        TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(built_implib), "built dynlib.lib exists");
    }

    /* Project B: dynapp linking dynlib dynamically + deploying it into out/ */
    char appdir[512], acfg[512], asrc[512], vendor_dir[512];
    make_path(appdir, sizeof(appdir), g_test_root, "e2e_dynapp");
    make_path(acfg, sizeof(acfg), appdir, "project.ae.toml");
    make_path(asrc, sizeof(asrc), appdir, "src/main.ae");
    make_path(vendor_dir, sizeof(vendor_dir), appdir, "vendor");
    TEST_ASSERT_TRUE(cli_mkdir_p(vendor_dir));

    char vendored_dylib[512];
    snprintf(vendored_dylib, sizeof(vendored_dylib), "%s/%s", vendor_dir, dname);
    TEST_ASSERT_TRUE(cli_copy_file(built_dylib, vendored_dylib));

    char link_rel[128];
    if (is_host_msvc) {
        char built_implib[512], vendored_implib[512];
        snprintf(built_implib, sizeof(built_implib), "%s/build/%s/debug/out/dynlib.lib", libdir, AE_HOST_TARGET_STR);
        snprintf(vendored_implib, sizeof(vendored_implib), "%s/dynlib.lib", vendor_dir);
        TEST_ASSERT_TRUE(cli_copy_file(built_implib, vendored_implib));
        snprintf(link_rel, sizeof(link_rel), "vendor/dynlib.lib");
    } else {
        snprintf(link_rel, sizeof(link_rel), "vendor/%s", dname);
    }

    char app_toml[1024];
    snprintf(
        app_toml, sizeof(app_toml),
        "[build]\noutput = \"dynapp\"\n"
        "[library]\n"
        "select = [{ key = \"dynlib\", kind = \"dynamic\", path = \"%s\" }]\n"
        "[copy_to_output]\n"
        "select = [{ files = \"vendor/%s\", strip_prefix = \"vendor\" }]\n"
        "[source]\ndir = \"src\"\n",
        link_rel, dname
    );
    write_text_file(acfg, app_toml);
    write_text_file(
        asrc,
        "@import(dynlib, \"dynlib_compute\")\n"
        "func dynlib_compute(a: i32, b: i32) cdecl: i32;\n"
        "@entry func main() {\n"
        "    let res: i32 = dynlib_compute(4_i32, 2_i32);\n"
        "    if (res != 42_i32) {\n"
        "        trap(\"dylib compute mismatch\");\n"
        "    }\n"
        "}\n"
    );

    /* Build & run dynapp directly with ZERO PATH/LD_LIBRARY_PATH modification */
    {
        const char *argv[] = {"ae", "run", "-p", appdir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 6, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);

        char deployed_dylib[512];
        snprintf(deployed_dylib, sizeof(deployed_dylib), "%s/build/%s/debug/out/%s", appdir, AE_HOST_TARGET_STR, dname);
        TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(deployed_dylib), "dynlib deployed into out/");
    }

#ifdef _WIN32
    /* Windows GUI subsystem build + run */
    {
        char gdir[512], gcfg[512], gsrc[512];
        make_path(gdir, sizeof(gdir), g_test_root, "e2e_win_gui");
        make_path(gcfg, sizeof(gcfg), gdir, "project.ae.toml");
        make_path(gsrc, sizeof(gsrc), gdir, "src/main.ae");
        write_text_file(
            gcfg,
            "[build]\noutput = \"guiapp\"\nwindows_subsystem = \"gui\"\n"
            "[library]\n"
            "select = [{ key = \"k32\", kind = \"dynamic\", system = \"kernel32\" }]\n"
            "[source]\ndir = \"src\"\n"
        );
        write_text_file(
            gsrc,
            "@import(k32, \"GetCurrentProcessId\")\n"
            "func get_pid() system: u32;\n"
            "@entry func main() {\n"
            "    if (get_pid() == 0_u32) {\n"
            "        trap(\"unexpected zero pid\");\n"
            "    }\n"
            "}\n"
        );

        const char *argv[] = {"ae", "run", "-p", gdir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 6, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);

        char gexe[512];
        snprintf(gexe, sizeof(gexe), "%s/build/%s/debug/out/guiapp.exe", gdir, AE_HOST_TARGET_STR);
        TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(gexe), "guiapp.exe exists");
    }
#endif

    ae_arena_destroy(a);
}

/* ========================================================================= */
/* CLI-E2E-05: Zero-dependency cross-compilation matrix                      */
/* ========================================================================= */
static void test_cli_e2e_cross_compile_matrix(void) {
    if (!cli_dir_exists(AE_SYSROOT_LIB_DIR)) {
        return;
    }
    Arena *a = ae_arena_create();

    char pdir[512], cfg[512], src[512];
    make_path(pdir, sizeof(pdir), g_test_root, "e2e_xcompile");
    make_path(cfg, sizeof(cfg), pdir, "project.ae.toml");
    make_path(src, sizeof(src), pdir, "src/main.ae");
    write_text_file(cfg, "[build]\noutput = \"xapp\"\n[source]\ndir = \"src\"\n");
    write_text_file(
        src,
        "@entry func main() {\n"
        "    if (!String::equal(\"aelang\", \"aelang\")) {\n"
        "        trap(\"unreachable\");\n"
        "    }\n"
        "}\n"
    );

    typedef struct CrossCase {
        const char *triple;
        const char *out_name;
        uint8_t magic[4];
        size_t magic_len;
    } CrossCase;

    static const CrossCase kCases[] = {
        {"linux-x86_64-musl",    "xapp",     {0x7Fu, 'E', 'L', 'F'},     4u},
        {"linux-aarch64-musl",   "xapp",     {0x7Fu, 'E', 'L', 'F'},     4u},
        {"linux-x86_64-gnu",     "xapp",     {0x7Fu, 'E', 'L', 'F'},     4u},
        {"windows-x86_64-gnu",   "xapp.exe", {'M', 'Z', 0u, 0u},         2u},
        {"windows-aarch64-gnu",  "xapp.exe", {'M', 'Z', 0u, 0u},         2u},
        {"macos-aarch64-darwin", "xapp",     {0xCFu, 0xFAu, 0xEDu, 0xFEu}, 4u},
    };

    for (size_t i = 0u; i < sizeof(kCases) / sizeof(kCases[0]); ++i) {
        const char *argv[] = {
            "ae", "build", "-p", pdir,
            "--target", kCases[i].triple,
            "--mode", "release",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture c = run_cli(a, 10, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);

        char out_path[512];
        snprintf(out_path, sizeof(out_path), "%s/build/%s/release/out/%s", pdir, kCases[i].triple, kCases[i].out_name);
        size_t len = 0u;
        uint8_t *bytes = cli_read_file_bytes(a, out_path, &len);
        TEST_ASSERT_NOT_NULL_MESSAGE(bytes, kCases[i].triple);
        TEST_ASSERT_TRUE_MESSAGE(len >= kCases[i].magic_len, kCases[i].triple);
        TEST_ASSERT_EQUAL_UINT8_ARRAY_MESSAGE(kCases[i].magic, bytes, kCases[i].magic_len, kCases[i].triple);
    }

#ifdef _WIN32
    /* Also verify native Windows MSVC target via embedded lld-link + native VS/WinSDK probe (zero clang) */
    {
#if defined(_M_ARM64) || defined(__aarch64__)
        const char *msvc_target = "windows-aarch64-msvc";
#elif defined(_M_X64) || defined(__x86_64__)
        const char *msvc_target = "windows-x86_64-msvc";
#else
        const char *msvc_target = "windows-x86-msvc";
#endif
        const char *argv[] = {
            "ae", "run", "-p", pdir,
            "--target", msvc_target,
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture c = run_cli(a, 8, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);
    }
#endif

    ae_arena_destroy(a);
}

static bool bytes_contain_str(const uint8_t *haystack, size_t haystack_len, const char *needle) {
    size_t nlen = strlen(needle);
    if (nlen == 0u || haystack == NULL || haystack_len < nlen) return false;
    for (size_t i = 0u; i + nlen <= haystack_len; ++i) {
        if (memcmp(haystack + i, needle, nlen) == 0) return true;
    }
    return false;
}

static void test_set_env_var(const char *name, const char *value) {
#ifdef _WIN32
    _putenv_s(name, value != NULL ? value : "");
#else
    if (value != NULL) {
        setenv(name, value, 1);
    } else {
        unsetenv(name);
    }
#endif
}

/* ========================================================================= */
/* CLI-MACOS-SDK-01: macOS Frameworks rpath + AE_MACOS_SDK / SDKROOT linking */
/* ========================================================================= */
static void test_cli_macos_sdk_and_rpath(void) {
    Arena *a = ae_arena_create();

    /* Save existing env vars so we never pollute host environment */
    const char *orig_ae_sdk_raw = getenv("AE_MACOS_SDK");
    const char *orig_sdkroot_raw = getenv("SDKROOT");
    char *orig_ae_sdk = orig_ae_sdk_raw ? cli_arena_strdup(a, orig_ae_sdk_raw) : NULL;
    char *orig_sdkroot = orig_sdkroot_raw ? cli_arena_strdup(a, orig_sdkroot_raw) : NULL;

    /* Build a minimal synthetic macOS SDK with chained framework re-export + system dylib TBD */
    char sdk_dir[512], cocoa_tbd[512], appkit_tbd[512], objc_tbd[512];
    make_path(sdk_dir, sizeof(sdk_dir), g_test_root, "mock_macos_sdk");
    make_path(cocoa_tbd, sizeof(cocoa_tbd), sdk_dir, "System/Library/Frameworks/MockCocoa.framework/MockCocoa.tbd");
    make_path(appkit_tbd, sizeof(appkit_tbd), sdk_dir, "System/Library/Frameworks/MockAppKit.framework/Versions/C/MockAppKit.tbd");
    make_path(objc_tbd, sizeof(objc_tbd), sdk_dir, "usr/lib/libmockobjc.tbd");

    write_text_file(
        cocoa_tbd,
        "--- !tapi-tbd\n"
        "tbd-version: 4\n"
        "targets: [ x86_64-macos, arm64-macos ]\n"
        "install-name: '/System/Library/Frameworks/MockCocoa.framework/Versions/A/MockCocoa'\n"
        "reexported-libraries:\n"
        "  - targets: [ x86_64-macos, arm64-macos ]\n"
        "    libraries: [ '/System/Library/Frameworks/MockAppKit.framework/Versions/C/MockAppKit' ]\n"
        "...\n"
    );
    write_text_file(
        appkit_tbd,
        "--- !tapi-tbd\n"
        "tbd-version: 4\n"
        "targets: [ x86_64-macos, arm64-macos ]\n"
        "install-name: '/System/Library/Frameworks/MockAppKit.framework/Versions/C/MockAppKit'\n"
        "exports:\n"
        "  - targets: [ x86_64-macos, arm64-macos ]\n"
        "    symbols: [ _mock_appkit_window_create ]\n"
        "...\n"
    );
    write_text_file(
        objc_tbd,
        "--- !tapi-tbd\n"
        "tbd-version: 4\n"
        "targets: [ x86_64-macos, arm64-macos ]\n"
        "install-name: '/usr/lib/libmockobjc.A.dylib'\n"
        "exports:\n"
        "  - targets: [ x86_64-macos, arm64-macos ]\n"
        "    symbols: [ _mock_objc_msgSend ]\n"
        "...\n"
    );

    char pdir[512], cfg[512], src[512];
    make_path(pdir, sizeof(pdir), g_test_root, "e2e_macos_sdk");
    make_path(cfg, sizeof(cfg), pdir, "project.ae.toml");
    make_path(src, sizeof(src), pdir, "src/main.ae");
    write_text_file(
        cfg,
        "[build]\n"
        "output = \"macgui\"\n"
        "[source]\n"
        "dir = \"src\"\n"
        "[library]\n"
        "select = [\n"
        "    { key = \"cocoa\", kind = \"framework\", system = \"MockCocoa\", when = { os = \"macos\" } },\n"
        "    { key = \"objc\",  kind = \"dynamic\",   system = \"mockobjc\",  when = { os = \"macos\" } },\n"
        "]\n"
    );
    write_text_file(
        src,
        "@import(cocoa, \"mock_appkit_window_create\")\n"
        "func mock_appkit_window_create() cdecl: i32;\n"
        "@import(objc, \"mock_objc_msgSend\")\n"
        "func mock_objc_msgSend(v: i32) cdecl: i32;\n"
        "@entry func main() {\n"
        "    let w = mock_appkit_window_create();\n"
        "    let _ = mock_objc_msgSend(w);\n"
        "}\n"
    );

    /* 1. Without AE_MACOS_SDK / SDKROOT: linking MockCocoa fails (and hints AE_MACOS_SDK on non-Apple hosts) */
    test_set_env_var("AE_MACOS_SDK", NULL);
    test_set_env_var("SDKROOT", NULL);
    {
        const char *argv[] = {
            "ae", "build", "-p", pdir,
            "--target", "macos-aarch64-darwin",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture c = run_cli(a, 8, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
#ifndef __APPLE__
        assert_contains(c.err_text, "AE_MACOS_SDK", "missing macOS SDK hint");
#endif
    }

    /* 2. With AE_MACOS_SDK: macos-aarch64-darwin resolves framework, re-export, syslib, libSystem, and both rpaths */
    test_set_env_var("AE_MACOS_SDK", sdk_dir);
    test_set_env_var("SDKROOT", NULL);
    {
        const char *argv[] = {
            "ae", "build", "-p", pdir,
            "--target", "macos-aarch64-darwin",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture c = run_cli(a, 8, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);

        char out_path[512];
        snprintf(out_path, sizeof(out_path), "%s/build/macos-aarch64-darwin/debug/out/macgui", pdir);
        size_t len = 0u;
        uint8_t *bytes = cli_read_file_bytes(a, out_path, &len);
        TEST_ASSERT_NOT_NULL(bytes);
        TEST_ASSERT_TRUE(len >= 4u);
        static const uint8_t kMachO64[4] = {0xCFu, 0xFAu, 0xEDu, 0xFEu};
        TEST_ASSERT_EQUAL_UINT8_ARRAY(kMachO64, bytes, 4u);
        TEST_ASSERT_TRUE_MESSAGE(bytes_contain_str(bytes, len, "@loader_path"), "missing @loader_path rpath");
        TEST_ASSERT_TRUE_MESSAGE(
            bytes_contain_str(bytes, len, "@loader_path/../Frameworks"),
            "missing @loader_path/../Frameworks rpath"
        );
        TEST_ASSERT_TRUE_MESSAGE(
            bytes_contain_str(bytes, len, "/System/Library/Frameworks/MockCocoa.framework/Versions/A/MockCocoa"),
            "missing linked MockCocoa framework"
        );
        TEST_ASSERT_TRUE_MESSAGE(
            bytes_contain_str(bytes, len, "/usr/lib/libmockobjc.A.dylib"),
            "missing linked libmockobjc dylib"
        );
        TEST_ASSERT_TRUE_MESSAGE(
            bytes_contain_str(bytes, len, "/usr/lib/libSystem.B.dylib"),
            "missing linked libSystem"
        );
    }

    /* 3. With SDKROOT fallback (AE_MACOS_SDK unset): macos-x86_64-darwin links cleanly */
    test_set_env_var("AE_MACOS_SDK", NULL);
    test_set_env_var("SDKROOT", sdk_dir);
    {
        const char *argv[] = {
            "ae", "build", "-p", pdir,
            "--target", "macos-x86_64-darwin",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture c = run_cli(a, 8, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);

        char out_path[512];
        snprintf(out_path, sizeof(out_path), "%s/build/macos-x86_64-darwin/debug/out/macgui", pdir);
        size_t len = 0u;
        uint8_t *bytes = cli_read_file_bytes(a, out_path, &len);
        TEST_ASSERT_NOT_NULL(bytes);
        TEST_ASSERT_TRUE_MESSAGE(
            bytes_contain_str(bytes, len, "@loader_path/../Frameworks"),
            "missing @loader_path/../Frameworks rpath on x86_64"
        );
    }

    /* Restore original environment */
    test_set_env_var("AE_MACOS_SDK", orig_ae_sdk);
    test_set_env_var("SDKROOT", orig_sdkroot);

    ae_arena_destroy(a);
}

/* ========================================================================= */
/* CLI-CLEAN-01: Clean existing, non-existent, and invalid config            */
/* ========================================================================= */
static void test_cli_clean(void) {
    Arena *a = ae_arena_create();

    /* Existing build.dir removed while src/ stays intact */
    {
        char pdir[512], cfg[512], src[512], bdir[512], bfile[512];
        make_path(pdir, sizeof(pdir), g_test_root, "clean_ok");
        make_path(cfg, sizeof(cfg), pdir, "project.ae.toml");
        make_path(src, sizeof(src), pdir, "src/main.ae");
        make_path(bdir, sizeof(bdir), pdir, "build");
        make_path(bfile, sizeof(bfile), pdir, "build/debug/out/artifact.tmp");
        write_text_file(cfg, "[source]\ndir = \"src\"\n");
        write_text_file(src, "@entry func main() {}\n");
        write_text_file(bfile, "stale");
        TEST_ASSERT_TRUE(cli_dir_exists(bdir));

        const char *argv[] = {"ae", "clean", "-p", pdir};
        CliRunCapture c = run_cli(a, 4, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);
        TEST_ASSERT_FALSE_MESSAGE(cli_dir_exists(bdir), "build/ removed");
        TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(src), "src/main.ae preserved");

        /* Second clean on non-existent build.dir succeeds cleanly */
        CliRunCapture c2 = run_cli(a, 4, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c2.rc, c2.err_text);
    }

    /* Invalid config fails without touching existing files */
    {
        char pdir[512], cfg[512], keep[512];
        make_path(pdir, sizeof(pdir), g_test_root, "clean_bad");
        make_path(cfg, sizeof(cfg), pdir, "project.ae.toml");
        make_path(keep, sizeof(keep), pdir, "build/keep.txt");
        write_text_file(cfg, "[build]\nunknown_key = 123\n");
        write_text_file(keep, "do_not_delete");

        const char *argv[] = {"ae", "clean", "-p", pdir};
        CliRunCapture c = run_cli(a, 4, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(keep), "invalid config must not delete build/");
    }

    ae_arena_destroy(a);
}

/* ========================================================================= */
/* CLI-TEST-01: Full `ae test` E2E matrix (batch, isolate, traps, timeout)   */
/* ========================================================================= */
static void test_cli_e2e_test_framework(void) {
    Arena *a = ae_arena_create();

    /* 1. Argument validation & cross-target rejection */
#if defined(__APPLE__)
    const char *foreign_target = "linux-x86_64-gnu";
#else
    const char *foreign_target = "macos-aarch64-darwin";
#endif
    {
        const char *a1[] = {"ae", "build", "--filter", "foo"};
        CliRunCapture c1 = run_cli(a, 4, a1, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c1.rc);
        assert_contains(c1.err_text, "DRIVER-0001", "--filter rejected on build");

        const char *a2[] = {"ae", "test", "-j", "0"};
        CliRunCapture c2 = run_cli(a, 4, a2, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c2.rc);
        assert_contains(c2.err_text, "DRIVER-0001", "-j 0 rejected");

        const char *a3[] = {"ae", "test", "--timeout", "abc"};
        CliRunCapture c3 = run_cli(a, 4, a3, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c3.rc);
        assert_contains(c3.err_text, "DRIVER-0001", "non-numeric --timeout rejected");

        const char *a4[] = {"ae", "test", "--target", foreign_target, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c4 = run_cli(a, 6, a4, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c4.rc);
        assert_contains(c4.err_text, "DRIVER-0005", "cross-target ae test without --list rejected");
    }

    char ws[512], repo_dir[512], testing_pkg[512], app_dir[512];
    make_path(ws, sizeof(ws), g_test_root, "e2e_test_fw");
    make_path(repo_dir, sizeof(repo_dir), ws, "repo");
    make_path(testing_pkg, sizeof(testing_pkg), repo_dir, "ae/testing");
    make_path(app_dir, sizeof(app_dir), ws, "app");

    /* Minimal ae/testing repo dep using compiler-emitted __ae_test_* hooks */
    {
        char cfg[512], src[512];
        make_path(cfg, sizeof(cfg), testing_pkg, "project.ae.toml");
        make_path(src, sizeof(src), testing_pkg, "src/testing.ae");
        write_text_file(cfg, "[build]\noutput = \"ae_testing\"\n[source]\ndir = \"src\"\n");
        write_text_file(
            src,
            "@import(\"__ae_test_fail\") func raw_fail(p: &readonly u8, n: usize) cdecl;\n"
            "@import(\"__ae_test_abort\") func raw_abort(p: &readonly u8, n: usize) cdecl: never;\n"
            "@import(\"__ae_test_log\") func raw_log(p: &readonly u8, n: usize) cdecl;\n"
            "@public func assert(cond: bool, msg: String) { if (!cond) { raw_abort(msg.data, msg.len); } }\n"
            "@public func expect(cond: bool, msg: String) { if (!cond) { raw_fail(msg.data, msg.len); } }\n"
            "@public func log(msg: String) { raw_log(msg.data, msg.len); }\n"
        );
    }

    /* Entry project with @entry, inline @test in src/, [test], when={test=true} dep & copy_to_output */
    {
        char cfg[512], main_ae[512], t_pass[512], t_fail[512], asset[512];
        make_path(cfg, sizeof(cfg), app_dir, "project.ae.toml");
        make_path(main_ae, sizeof(main_ae), app_dir, "src/main.ae");
        make_path(t_pass, sizeof(t_pass), app_dir, "tests/sub/suite_pass.ae");
        make_path(t_fail, sizeof(t_fail), app_dir, "tests/suite_fail.ae");
        make_path(asset, sizeof(asset), app_dir, "fixtures/hello.txt");

        write_text_file(
            cfg,
            "[build]\noutput = \"tapp\"\n"
            "[dependency]\nselect = [\n"
            "  { key = \"testing\", repo = \"ae/testing\", when = { test = true } },\n"
            "]\n"
            "[copy_to_output]\nselect = [\n"
            "  { files = \"fixtures/*\", strip_prefix = \"fixtures\", when = { test = true } },\n"
            "]\n"
            "[source]\ndir = \"src\"\n"
            "[test]\ndir = \"tests\"\nselect = [{ files = \"**/*.ae\" }]\n"
        );
        write_text_file(asset, "fixture_ok");
        write_text_file(
            main_ae,
            "func add(a: i32, b: i32): i32 { return a + b; }\n"
            "@entry func main() { let _x: i32 = add(1_i32, 2_i32); }\n"
            "@test func inline_pass() {\n"
            "    testing::assert(add(2_i32, 3_i32) == 5_i32, \"\");\n"
            "    testing::log(\"inline_ok_log\");\n"
            "}\n"
        );
        write_text_file(
            t_pass,
            "@test func ok_batch_1() {\n"
            "    testing::expect(add(10_i32, 20_i32) == 30_i32, \"\");\n"
            "}\n"
            "@test @expect_trap(\"div zero\") func ok_trap_msg() {\n"
            "    trap(\"div zero\");\n"
            "}\n"
            "@test @expect_trap func ok_trap_any() {\n"
            "    trap(\"anything\");\n"
            "}\n"
        );
        write_text_file(
            t_fail,
            "@test func fail_expect_multi() {\n"
            "    testing::expect(false, \"first_expect_err\");\n"
            "    testing::expect(false, \"second_expect_err\");\n"
            "}\n"
            "@test func fail_assert_abort() {\n"
            "    testing::assert(false, \"fatal_assert_err\");\n"
            "}\n"
            "@test func fail_unexpected_trap() {\n"
            "    trap(\"surprise_trap_err\");\n"
            "}\n"
            "@test func ok_after_batch_failures() {\n"
            "    testing::assert(true, \"\");\n"
            "}\n"
            "@test @expect_trap(\"wanted_sub\") func fail_trap_wrong_msg() {\n"
            "    trap(\"actual_other_msg\");\n"
            "}\n"
            "@test @expect_trap func fail_trap_returned_ok() {\n"
            "    let _x: i32 = 1_i32;\n"
            "}\n"
            "@test @expect_trap func fail_trap_hit_assert() {\n"
            "    testing::assert(false, \"precondition_failed\");\n"
            "}\n"
        );

        /* 2. Normal `ae run` MUST succeed ignoring inline @test and test-only dep */
        {
            const char *argv[] = {"ae", "run", "-p", app_dir, "--core-dir", AE_CORE_LIB_DIR, "--repo-dir", repo_dir};
            CliRunCapture c = run_cli(a, (int)(sizeof(argv) / sizeof(argv[0])), argv, g_test_root, g_fake_home, NULL, false);
            TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text[0] ? c.err_text : c.out_text);
        }

        /* 3. Cross-target `ae test --list` works without linking/running */
        {
            const char *argv[] = {
                "ae", "test", "-p", app_dir, "--list", "--target", foreign_target,
                "--core-dir", AE_CORE_LIB_DIR, "--repo-dir", repo_dir
            };
            CliRunCapture c = run_cli(a, (int)(sizeof(argv) / sizeof(argv[0])), argv, g_test_root, g_fake_home, NULL, false);
            TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text[0] ? c.err_text : c.out_text);
            assert_contains(c.out_text, "inline_pass\n", "list inline_pass");
            assert_contains(c.out_text, "sub::ok_trap_msg [expect_trap(\"div zero\")]\n", "list expect_trap msg");
            assert_contains(c.out_text, "sub::ok_trap_any [expect_trap]\n", "list expect_trap any");
        }

        /* 4. Filtered passing subset -> exit 0, --nocapture shows log, fixture deployed in test/ */
        {
            const char *argv[] = {
                "ae", "test", "-p", app_dir, "--filter", "ok_", "--nocapture",
                "--core-dir", AE_CORE_LIB_DIR, "--repo-dir", repo_dir
            };
            CliRunCapture c = run_cli(a, (int)(sizeof(argv) / sizeof(argv[0])), argv, g_test_root, g_fake_home, NULL, false);
            TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text[0] ? c.err_text : c.out_text);
            assert_contains(c.out_text, "4 passed; 0 failed", "filtered passing subset count");

            char dep_fixture[512];
            snprintf(dep_fixture, sizeof(dep_fixture), "%s/build/%s/debug/test/hello.txt", app_dir, cli_host_target().triple);
            TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(dep_fixture), "test/ copy_to_output deployed");
        }

        /* 5. Full mixed pass+fail suite in default batch mode: verifies auto-resume + all failure kinds! */
        {
            const char *argv[] = {
                "ae", "test", "-p", app_dir, "--diag-format=jsonl",
                "--core-dir", AE_CORE_LIB_DIR, "--repo-dir", repo_dir
            };
            CliRunCapture c = run_cli(a, (int)(sizeof(argv) / sizeof(argv[0])), argv, g_test_root, g_fake_home, NULL, false);
            TEST_ASSERT_EQUAL_INT_MESSAGE(1, c.rc, c.err_text[0] ? c.err_text : c.out_text);
            /* 5 pass: inline_pass, sub::ok_batch_1, sub::ok_trap_msg, sub::ok_trap_any, ok_after_batch_failures
             * 6 fail: fail_expect_multi, fail_assert_abort, fail_unexpected_trap,
             *         fail_trap_wrong_msg, fail_trap_returned_ok, fail_trap_hit_assert */
            assert_contains(c.out_text, "\"total\":11,\"passed\":5,\"failed\":6,\"timeout\":0,\"crashed\":0", "jsonl summary");
            assert_contains(c.out_text, "first_expect_err", "expect #1 recorded");
            assert_contains(c.out_text, "second_expect_err", "expect #2 also recorded");
            assert_contains(c.out_text, "fatal_assert_err", "assert stderr attributed");
            assert_contains(c.out_text, "surprise_trap_err", "unexpected trap stderr attributed");
            assert_contains(c.out_text, "\"name\":\"ok_after_batch_failures\",\"status\":\"pass\"", "batch auto-resumed");
            assert_contains(c.out_text, "trap message did not contain 'wanted_sub'", "trap msg mismatch");
            assert_contains(c.out_text, "expected trap, but test returned normally", "trap returned ok");
            assert_contains(c.out_text, "test assertion failed (not a trap)", "assert does not satisfy @expect_trap");
        }

        /* 6. Parallel --isolate -j 3 produces identical pass/fail summary */
        {
            const char *argv[] = {
                "ae", "test", "-p", app_dir, "--isolate", "-j", "3", "--diag-format=jsonl",
                "--core-dir", AE_CORE_LIB_DIR, "--repo-dir", repo_dir
            };
            CliRunCapture c = run_cli(a, (int)(sizeof(argv) / sizeof(argv[0])), argv, g_test_root, g_fake_home, NULL, false);
            TEST_ASSERT_EQUAL_INT_MESSAGE(1, c.rc, c.err_text[0] ? c.err_text : c.out_text);
            assert_contains(c.out_text, "\"total\":11,\"passed\":5,\"failed\":6,\"timeout\":0,\"crashed\":0", "parallel isolate summary");
        }
    }

    /* 7. Timeout enforcement on infinite loop test */
    {
        char tdir[512], cfg[512], src[512];
        make_path(tdir, sizeof(tdir), ws, "timeout_app");
        make_path(cfg, sizeof(cfg), tdir, "project.ae.toml");
        make_path(src, sizeof(src), tdir, "src/main.ae");
        write_text_file(cfg, "[build]\noutput = \"hang\"\n[source]\ndir = \"src\"\n");
        write_text_file(
            src,
            "@test func hang_forever() { let x = var 0_u64; while (true) { set x = *x + 1_u64; } }\n"
            "@test func quick_ok() {}\n"
        );
        const char *argv[] = {
            "ae", "test", "-p", tdir, "--isolate", "--timeout", "150", "--diag-format=jsonl",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture c = run_cli(a, (int)(sizeof(argv) / sizeof(argv[0])), argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(1, c.rc, c.err_text[0] ? c.err_text : c.out_text);
        assert_contains(c.out_text, "\"name\":\"hang_forever\",\"status\":\"timeout\"", "hang timed out");
        assert_contains(c.out_text, "\"name\":\"quick_ok\",\"status\":\"pass\"", "quick_ok still passed");
        assert_contains(c.out_text, "\"total\":2,\"passed\":1,\"failed\":0,\"timeout\":1,\"crashed\":0", "timeout summary");
    }

    /* 8. Zero-test project succeeds with 0 tests run */
    {
        char zdir[512], cfg[512], src[512];
        make_path(zdir, sizeof(zdir), ws, "zero_app");
        make_path(cfg, sizeof(cfg), zdir, "project.ae.toml");
        make_path(src, sizeof(src), zdir, "src/lib.ae");
        write_text_file(cfg, "[build]\noutput = \"zapp\"\n[source]\ndir = \"src\"\n");
        write_text_file(src, "@public func f(): i32 { return 1_i32; }\n");
        const char *argv[] = {"ae", "test", "-p", zdir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, (int)(sizeof(argv) / sizeof(argv[0])), argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text[0] ? c.err_text : c.out_text);
        assert_contains(c.out_text, "0 passed; 0 failed", "zero tests pass");
    }

    /* 9. Regression: entry_is_core (ae test & ae build directly on core project) */
    {
        char cdir[512], ccfg[512], csrc_dir[512], ctest_ae[512], real_core_cfg[512];
        make_path(cdir, sizeof(cdir), ws, "self_core");
        make_path(ccfg, sizeof(ccfg), cdir, "project.ae.toml");
        make_path(csrc_dir, sizeof(csrc_dir), cdir, "src");
        make_path(ctest_ae, sizeof(ctest_ae), cdir, "test/self.test.ae");
        make_path(real_core_cfg, sizeof(real_core_cfg), AE_CORE_LIB_DIR, "project.ae.toml");
        TEST_ASSERT_TRUE(cli_mkdir_p(csrc_dir));

        SourceManager *sm = ae_source_manager_create();
        ProjectLoadOptions plo;
        memset(&plo, 0, sizeof(plo));
        plo.target = cli_host_target().proj_target;
        plo.mode = PROJECT_BUILD_MODE_DEBUG;
        plo.kind = PROJECT_BUILD_KIND_NORMAL;
        plo.repo_root = ae_string_view_from_cstr(repo_dir);
        ProjectLoadResult plr = ae_project_load(real_core_cfg, &plo, sm, a);
        TEST_ASSERT_NOT_NULL(plr.graph);
        const Project *real_core = plr.graph->entry_project;
        for (size_t i = 0; i < real_core->sources.count; ++i) {
            const ProjectFile *pf = &real_core->sources.data[i];
            char *src_abs = ae_arena_strndup(a, (const char *)pf->abs_path.data, pf->abs_path.length);
            char *rel = ae_arena_strndup(a, (const char *)pf->rel_path.data, pf->rel_path.length);
            char dst_abs[512];
            snprintf(dst_abs, sizeof(dst_abs), "%s/%s", csrc_dir, rel);
            TEST_ASSERT_TRUE_MESSAGE(cli_copy_file(src_abs, dst_abs), dst_abs);
        }
        ae_source_manager_destroy(sm);

        write_text_file(ccfg, "[source]\ndir = \"src\"\n\n[test]\ndir = \"test\"\n");
        write_text_file(
            ctest_ae,
            "@test func core_self_ok() {\n"
            "    if (!String::equal(\"core\", \"core\")) { trap(\"mismatch\"); }\n"
            "}\n"
            "@test @expect_trap(\"self_boom\") func core_self_trap() {\n"
            "    trap(\"self_boom\");\n"
            "}\n"
        );

        const char *targv[] = {"ae", "test", "-p", cdir, "--core-dir", cdir, "--runtime-dir", AE_RUNTIME_LIB_DIR};
        CliRunCapture tc = run_cli(a, 8, targv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, tc.rc, tc.err_text[0] ? tc.err_text : tc.out_text);
        assert_contains(tc.out_text, "2 passed; 0 failed", "entry_is_core ae test passed");

        const char *bargv[] = {"ae", "build", "-p", cdir, "--core-dir", cdir, "--runtime-dir", AE_RUNTIME_LIB_DIR};
        CliRunCapture bc = run_cli(a, 8, bargv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, bc.rc, bc.err_text[0] ? bc.err_text : bc.out_text);
    }

    ae_arena_destroy(a);
}

static bool init_cli_test_root(void) {
    char raw_root[512];
#ifdef _WIN32
    char raw_tmp[512];
    DWORD n = GetTempPathA((DWORD)sizeof(raw_tmp), raw_tmp);
    if (n > 0 && n < sizeof(raw_tmp)) {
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
        snprintf(raw_root, sizeof(raw_root), "%s/ae_cli_test_%lu", norm, (unsigned long)GetCurrentProcessId());
    } else {
        snprintf(raw_root, sizeof(raw_root), "%s/cli_test_tmp", AE_BUILD_ROOT_DIR);
    }
#else
    const char *base = getenv("TMPDIR");
    if (base == NULL || base[0] == '\0') base = "/tmp";
    size_t len = strlen(base);
    while (len > 1 && base[len - 1] == '/') --len;
    snprintf(raw_root, sizeof(raw_root), "%.*s/ae_cli_test_%lu", (int)len, base, (unsigned long)getpid());
#endif
    (void)cli_remove_dir_recursive(raw_root);
    if (!cli_mkdir_p(raw_root)) {
        return false;
    }
    Arena *a = ae_arena_create();
    char *real = cli_path_real(a, raw_root);
    if (real != NULL && strlen(real) < sizeof(g_test_root)) {
        snprintf(g_test_root, sizeof(g_test_root), "%s", real);
    } else {
        snprintf(g_test_root, sizeof(g_test_root), "%s", raw_root);
    }
    ae_arena_destroy(a);
    return true;
}

/* ========================================================================= */
/* CLI-INIT-01: ae init (app, --lib, ., --name, fallback, conflict safety)   */
/* ========================================================================= */
static void test_cli_init(void) {
    Arena *a = ae_arena_create();

    char ws[512], repo_dir[512], testing_pkg[512];
    make_path(ws, sizeof(ws), g_test_root, "init_suite");
    make_path(repo_dir, sizeof(repo_dir), ws, "repo");
    make_path(testing_pkg, sizeof(testing_pkg), repo_dir, "ae/testing");
    TEST_ASSERT_TRUE(cli_mkdir_p(ws));

    /* Minimal ae/testing in temp repo matching official assert_eq$[T] signature */
    {
        char cfg[512], src[512];
        make_path(cfg, sizeof(cfg), testing_pkg, "project.ae.toml");
        make_path(src, sizeof(src), testing_pkg, "src/testing.ae");
        write_text_file(cfg, "[build]\noutput = \"ae_testing\"\n[source]\ndir = \"src\"\n");
        write_text_file(
            src,
            "@import(\"__ae_test_abort\") func raw_abort(p: &readonly u8, n: usize) cdecl: never;\n"
            "@public func assert_eq$[T](actual: T, expected: T, msg: String)\n"
            "    require T::equal(T, T): bool\n"
            "{\n"
            "    if (!T::equal(actual, expected)) { raw_abort(msg.data, msg.len); }\n"
            "}\n"
        );
    }

    /* 1. Argument validation & help */
    {
        const char *a1[] = {"ae", "help", "init"};
        CliRunCapture c1 = run_cli(a, 3, a1, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(0, c1.rc);
        assert_contains(c1.out_text, "Usage: ae init", "help init");

        const char *a2[] = {"ae", "build", "--lib"};
        CliRunCapture c2 = run_cli(a, 3, a2, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c2.rc);
        assert_contains(c2.err_text, "DRIVER-0001", "--lib rejected on build");

        const char *a3[] = {"ae", "init", "a", "b"};
        CliRunCapture c3 = run_cli(a, 4, a3, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c3.rc);
        assert_contains(c3.err_text, "DRIVER-0001", "extra positional rejected");

        const char *a4[] = {"ae", "init", "bad_name_dir", "--name", ".bad"};
        CliRunCapture c4 = run_cli(a, 5, a4, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c4.rc);
        assert_contains(c4.err_text, "DRIVER-0001", "leading dot --name rejected");
        TEST_ASSERT_FALSE(cli_dir_exists(cli_path_join(a, ws, "bad_name_dir")));

        const char *a5[] = {"ae", "init", "bad_con_dir", "--name", "CON"};
        CliRunCapture c5 = run_cli(a, 5, a5, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c5.rc);
        assert_contains(c5.err_text, "DRIVER-0001", "reserved device --name rejected");
    }

    /* 2. Default application template -> check, run (no repo needed), test (with repo testing), no .gitignore */
    {
        char app_dir[512];
        make_path(app_dir, sizeof(app_dir), ws, "my-app");
        const char *iargv[] = {"ae", "init", "my-app"};
        CliRunCapture ci = run_cli(a, 3, iargv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, ci.rc, ci.err_text);
        assert_contains(ci.out_text, "Initialized aelang application 'my-app'", "init app stdout");
        TEST_ASSERT_TRUE(cli_file_exists(cli_path_join(a, app_dir, "project.ae.toml")));
        TEST_ASSERT_TRUE(cli_file_exists(cli_path_join(a, app_dir, "src/main.ae")));
        TEST_ASSERT_TRUE(cli_file_exists(cli_path_join(a, app_dir, "test/main.test.ae")));
        TEST_ASSERT_FALSE(cli_file_exists(cli_path_join(a, app_dir, ".gitignore")));

        /* Normal check & run succeed even without repo (testing is gated by when={test=true}) */
        const char *cargv[] = {"ae", "check", "-p", app_dir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture cc = run_cli(a, 6, cargv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cc.rc, cc.err_text);

        const char *rargv[] = {"ae", "run", "-p", app_dir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture cr = run_cli(a, 6, rargv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cr.rc, cr.err_text);

        /* ae test runs generated test/main.test.ae via ae/testing */
        const char *targv[] = {"ae", "test", "-p", app_dir, "--core-dir", AE_CORE_LIB_DIR, "--repo-dir", repo_dir};
        CliRunCapture ct = run_cli(a, 8, targv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, ct.rc, ct.err_text[0] ? ct.err_text : ct.out_text);
        assert_contains(ct.out_text, "1 passed; 0 failed", "init app test passed");

        /* Re-running ae init in existing project refuses to overwrite */
        CliRunCapture cdup = run_cli(a, 3, iargv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, cdup.rc);
        assert_contains(cdup.err_text, "DRIVER-0010", "refuse overwrite existing project");
    }

    /* 3. Library template (--lib) in current directory '.' with explicit --name */
    {
        char lib_dir[512];
        make_path(lib_dir, sizeof(lib_dir), ws, "my_lib_dir");
        TEST_ASSERT_TRUE(cli_mkdir_p(lib_dir));
        const char *iargv[] = {"ae", "init", "--lib", "--name", "mylib"};
        CliRunCapture ci = run_cli(a, 5, iargv, lib_dir, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, ci.rc, ci.err_text);
        assert_contains(ci.out_text, "Initialized aelang library 'mylib'", "init lib stdout");
        TEST_ASSERT_TRUE(cli_file_exists(cli_path_join(a, lib_dir, "project.ae.toml")));
        TEST_ASSERT_TRUE(cli_file_exists(cli_path_join(a, lib_dir, "src/lib.ae")));
        TEST_ASSERT_TRUE(cli_file_exists(cli_path_join(a, lib_dir, "test/lib.test.ae")));
        TEST_ASSERT_FALSE(cli_file_exists(cli_path_join(a, lib_dir, "src/main.ae")));

        const char *bargv[] = {"ae", "build", "-p", lib_dir, "--static", "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture cb = run_cli(a, 7, bargv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cb.rc, cb.err_text);

        const char *targv[] = {"ae", "test", "-p", lib_dir, "--core-dir", AE_CORE_LIB_DIR, "--repo-dir", repo_dir};
        CliRunCapture ct = run_cli(a, 8, targv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, ct.rc, ct.err_text[0] ? ct.err_text : ct.out_text);
        assert_contains(ct.out_text, "1 passed; 0 failed", "init lib test passed");
    }

    /* 4. Non-ASCII / reserved directory name falls back safely to 'app' / 'lib', and partial conflict writes nothing */
    {
        char cdir[512];
        make_path(cdir, sizeof(cdir), ws, "partial_conflict");
        write_text_file(cli_path_join(a, cdir, "src/main.ae"), "// existing user code\n");
        const char *iargv[] = {"ae", "init", "partial_conflict"};
        CliRunCapture ci = run_cli(a, 3, iargv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, ci.rc);
        assert_contains(ci.err_text, "DRIVER-0010", "partial conflict refused");
        /* Pre-check prevented writing project.ae.toml or test/main.test.ae */
        TEST_ASSERT_FALSE(cli_file_exists(cli_path_join(a, cdir, "project.ae.toml")));
        TEST_ASSERT_FALSE(cli_file_exists(cli_path_join(a, cdir, "test/main.test.ae")));

        const char *rargv[] = {"ae", "init", "___", "--lib"};
        CliRunCapture cr = run_cli(a, 4, rargv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cr.rc, cr.err_text);
        assert_contains(cr.out_text, "Initialized aelang library 'lib'", "invalid dir name falls back to 'lib'");

        /* Fresh ae init scaffold must already pass ae fmt --check cleanly */
        const char *fargv[] = {"ae", "fmt", "--check"};
        CliRunCapture cf = run_cli(a, 3, fargv, cli_path_join(a, ws, "my-app"), g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cf.rc, cf.out_text[0] ? cf.out_text : cf.err_text);
    }

    ae_arena_destroy(a);
}

/* ========================================================================= */
/* CLI-FMT-01: ae fmt (files, dir, project, --check, --stdin, syntax error)  */
/* ========================================================================= */
static void test_cli_fmt(void) {
    Arena *a = ae_arena_create();

    char ws[512];
    make_path(ws, sizeof(ws), g_test_root, "fmt_suite");
    TEST_ASSERT_TRUE(cli_mkdir_p(ws));

    /* 1. Argument validation & help */
    {
        const char *a1[] = {"ae", "help", "fmt"};
        CliRunCapture c1 = run_cli(a, 3, a1, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(0, c1.rc);
        assert_contains(c1.out_text, "Usage: ae fmt", "help fmt");

        const char *a2[] = {"ae", "fmt", "--stdin", "--check"};
        CliRunCapture c2 = run_cli(a, 4, a2, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c2.rc);
        assert_contains(c2.err_text, "DRIVER-0001", "--stdin + --check rejected");

        const char *a3[] = {"ae", "fmt", "--stdin", "a.ae"};
        CliRunCapture c3 = run_cli(a, 4, a3, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c3.rc);
        assert_contains(c3.err_text, "DRIVER-0001", "--stdin + path rejected");

        const char *a4[] = {"ae", "fmt"};
        CliRunCapture c4 = run_cli(a, 2, a4, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c4.rc);
        assert_contains(c4.err_text, "DRIVER-0004", "no paths outside project fails");
    }

    /* 2. Project mode + --check + in-place format + skips build/ */
    {
        char pdir[512], cfg[512], src[512], bld[512];
        make_path(pdir, sizeof(pdir), ws, "proj");
        make_path(cfg, sizeof(cfg), pdir, "project.ae.toml");
        make_path(src, sizeof(src), pdir, "src/main.ae");
        make_path(bld, sizeof(bld), pdir, "build/gen.ae");
        write_text_file(cfg, "[source]\ndir = \"src\"\n");
        write_text_file(src, "@entry\nfunc main(){if(true){return;}}\n");
        write_text_file(bld, "func broken( {"); /* inside build/: must be skipped! */

        const char *chk[] = {"ae", "fmt", "--check"};
        CliRunCapture c1 = run_cli(a, 3, chk, pdir, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c1.rc);
        assert_contains(c1.out_text, "src/main.ae", "--check lists unformatted file");

        const char *run[] = {"ae", "fmt"};
        CliRunCapture c2 = run_cli(a, 2, run, pdir, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c2.rc, c2.err_text);

        CliRunCapture c3 = run_cli(a, 3, chk, pdir, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c3.rc, c3.out_text);

        char *formatted = read_stream_file(a, src);
        TEST_ASSERT_EQUAL_STRING(
            "@entry\n"
            "func main() {\n"
            "    if (true) {\n"
            "        return;\n"
            "    }\n"
            "}\n",
            formatted
        );
    }

    /* 3. Standalone file with syntax error: reports PARSE diagnostic and leaves file untouched */
    {
        char bad[512];
        make_path(bad, sizeof(bad), ws, "broken.ae");
        const char *orig = "func broken( {\n";
        write_text_file(bad, orig);

        const char *argv[] = {"ae", "fmt", bad, "--diag-format=jsonl"};
        CliRunCapture c = run_cli(a, 4, argv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "\"stage\":\"PARSE\"", "syntax error diag");
        TEST_ASSERT_EQUAL_STRING(orig, read_stream_file(a, bad));
    }

    /* 4. --stdin mode */
    {
        char in_path[512], out_path[512], err_path[512];
        make_path(in_path, sizeof(in_path), ws, "_stdin.ae");
        make_path(out_path, sizeof(out_path), ws, "_stdout.ae");
        make_path(err_path, sizeof(err_path), ws, "_stderr.txt");
        write_text_file(in_path, "@public\nfunc f(x:i32):i32{return x+1_i32;}\n");

        FILE *fin = fopen(in_path, "rb");
        FILE *fout = fopen(out_path, "wb");
        FILE *ferr = fopen(err_path, "wb");
        TEST_ASSERT_NOT_NULL(fin);
        TEST_ASSERT_NOT_NULL(fout);
        TEST_ASSERT_NOT_NULL(ferr);

        CliEnv env;
        memset(&env, 0, sizeof(env));
        env.exe_path = g_fake_exe;
        env.cwd = ws;
        env.env_ae_home = g_fake_home;
        env.in_stream = fin;
        env.out_stream = fout;
        env.err_stream = ferr;

        const char *argv[] = {"ae", "fmt", "--stdin"};
        int rc = ae_cli_run_with_env(3, argv, &env);
        fclose(fin);
        fclose(fout);
        fclose(ferr);

        TEST_ASSERT_EQUAL_INT(0, rc);
        TEST_ASSERT_EQUAL_STRING(
            "@public\n"
            "func f(x: i32): i32 {\n"
            "    return x + 1_i32;\n"
            "}\n",
            read_stream_file(a, out_path)
        );
    }

    /* 5. COMP-06: Real subprocess `ae fmt --stdin` over OS pipes must stay strictly binary
     * (no CRLF translation on Windows and no silent EOF truncation on comment byte 0x1A). */
    {
        static const uint8_t kRawIn[] =
            "// before\x1A" "after\n"
            "func main(){return;}\n";
        static const uint8_t kRawExp[] =
            "// before\x1A" "after\n"
            "func main() {\n"
            "    return;\n"
            "}\n";
        const size_t in_len = sizeof(kRawIn) - 1u;
        const size_t exp_len = sizeof(kRawExp) - 1u;
        uint8_t got[256];
        size_t got_len = 0u;
        int proc_rc = -1;

#ifdef _WIN32
        char ae_bin[512];
        snprintf(ae_bin, sizeof(ae_bin), "%s/bin/ae.exe", AE_BUILD_ROOT_DIR);
        char cmdline[640];
        snprintf(cmdline, sizeof(cmdline), "\"%s\" fmt --stdin", ae_bin);

        SECURITY_ATTRIBUTES sa;
        memset(&sa, 0, sizeof(sa));
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;

        HANDLE in_rd = NULL, in_wr = NULL, out_rd = NULL, out_wr = NULL;
        TEST_ASSERT_TRUE(CreatePipe(&in_rd, &in_wr, &sa, 0) != 0);
        TEST_ASSERT_TRUE(CreatePipe(&out_rd, &out_wr, &sa, 0) != 0);
        TEST_ASSERT_TRUE(SetHandleInformation(in_wr, HANDLE_FLAG_INHERIT, 0) != 0);
        TEST_ASSERT_TRUE(SetHandleInformation(out_rd, HANDLE_FLAG_INHERIT, 0) != 0);

        STARTUPINFOA si;
        PROCESS_INFORMATION pi;
        memset(&si, 0, sizeof(si));
        memset(&pi, 0, sizeof(pi));
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = in_rd;
        si.hStdOutput = out_wr;
        si.hStdError = GetStdHandle(STD_ERROR_HANDLE);

        BOOL ok = CreateProcessA(NULL, cmdline, NULL, NULL, TRUE, 0, NULL, ws, &si, &pi);
        CloseHandle(in_rd);
        CloseHandle(out_wr);
        TEST_ASSERT_TRUE_MESSAGE(ok != 0, cmdline);

        DWORD nw = 0;
        TEST_ASSERT_TRUE(WriteFile(in_wr, kRawIn, (DWORD)in_len, &nw, NULL) != 0);
        TEST_ASSERT_EQUAL_UINT32((uint32_t)in_len, (uint32_t)nw);
        CloseHandle(in_wr);

        for (;;) {
            DWORD nr = 0;
            if (!ReadFile(out_rd, got + got_len, (DWORD)(sizeof(got) - got_len), &nr, NULL) || nr == 0) {
                break;
            }
            got_len += (size_t)nr;
        }
        CloseHandle(out_rd);

        WaitForSingleObject(pi.hProcess, 10000);
        DWORD exit_code = 1;
        GetExitCodeProcess(pi.hProcess, &exit_code);
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        proc_rc = (int)exit_code;
#else
        char ae_bin[512];
        snprintf(ae_bin, sizeof(ae_bin), "%s/bin/ae", AE_BUILD_ROOT_DIR);
        int in_pipe[2], out_pipe[2];
        TEST_ASSERT_EQUAL_INT(0, pipe(in_pipe));
        TEST_ASSERT_EQUAL_INT(0, pipe(out_pipe));
        pid_t pid = fork();
        TEST_ASSERT_TRUE(pid >= 0);
        if (pid == 0) {
            dup2(in_pipe[0], STDIN_FILENO);
            dup2(out_pipe[1], STDOUT_FILENO);
            close(in_pipe[0]);
            close(in_pipe[1]);
            close(out_pipe[0]);
            close(out_pipe[1]);
            char arg_fmt[] = "fmt";
            char arg_stdin[] = "--stdin";
            char *const cargv[] = {ae_bin, arg_fmt, arg_stdin, NULL};
            execv(ae_bin, cargv);
            _exit(127);
        }
        close(in_pipe[0]);
        close(out_pipe[1]);
        ssize_t nw = write(in_pipe[1], kRawIn, in_len);
        TEST_ASSERT_EQUAL_INT((int)in_len, (int)nw);
        close(in_pipe[1]);
        for (;;) {
            ssize_t nr = read(out_pipe[0], got + got_len, sizeof(got) - got_len);
            if (nr <= 0) break;
            got_len += (size_t)nr;
        }
        close(out_pipe[0]);
        int st = 0;
        waitpid(pid, &st, 0);
        proc_rc = WIFEXITED(st) ? WEXITSTATUS(st) : -1;
#endif
        TEST_ASSERT_EQUAL_INT(0, proc_rc);
        TEST_ASSERT_EQUAL_size_t(exp_len, got_len);
        TEST_ASSERT_EQUAL_UINT8_ARRAY(kRawExp, got, exp_len);
        for (size_t i = 0; i < got_len; ++i) {
            TEST_ASSERT_NOT_EQUAL_UINT8(0x0Du, got[i]);
        }
    }

    ae_arena_destroy(a);
}

/* ========================================================================= */
/* CLI-DOC-01: ae doc batch query & printer, visibility, doc.txt & CLI opts  */
/* ========================================================================= */
static void test_cli_doc(void) {
    Arena *a = ae_arena_create();

    char ws[512], doc_home[512], app_dir[512], dep_dir[512], test_dep_dir[512];
    make_path(ws, sizeof(ws), g_test_root, "doc_suite");
    make_path(doc_home, sizeof(doc_home), ws, "home");
    make_path(app_dir, sizeof(app_dir), ws, "app");
    make_path(dep_dir, sizeof(dep_dir), ws, "dep_lib");
    make_path(test_dep_dir, sizeof(test_dep_dir), doc_home, "repo/ae/testing");
    TEST_ASSERT_TRUE(cli_mkdir_p(ws));

    /* 1. Help & strict minimal option validation */
    {
        const char *hargv[] = {"ae", "help", "doc"};
        CliRunCapture ch = run_cli(a, 3, hargv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(0, ch.rc);
        assert_contains(ch.out_text, "Usage: ae doc [targets...] [options]", "help doc usage");
        TEST_ASSERT_NULL(strstr(ch.out_text, "--check"));
        TEST_ASSERT_NULL(strstr(ch.out_text, "--internal"));
        TEST_ASSERT_NULL(strstr(ch.out_text, "--core-dir"));
        TEST_ASSERT_NULL(strstr(ch.out_text, "--repo-dir"));

        const char *h2[] = {"ae", "doc", "--help"};
        CliRunCapture ch2 = run_cli(a, 3, h2, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(0, ch2.rc);
        assert_contains(ch2.out_text, "Usage: ae doc [targets...] [options]", "doc --help");

        const char *bad_opts[][4] = {
            {"ae", "doc", "--check", NULL},
            {"ae", "doc", "--internal", NULL},
            {"ae", "doc", "--core-dir", "x"},
            {"ae", "doc", "--repo-dir", "x"},
            {"ae", "doc", "--sysroot-dir", "x"},
            {"ae", "doc", "--diag-format", "jsonl"},
            {"ae", "doc", "--color", "never"},
            {"ae", "doc", "-o", "out_doc"},
            {"ae", "build", "--internal", NULL},
        };
        for (size_t i = 0u; i < sizeof(bad_opts) / sizeof(bad_opts[0]); ++i) {
            int ac = (bad_opts[i][3] != NULL) ? 4 : 3;
            CliRunCapture cb = run_cli(a, ac, bad_opts[i], ws, g_fake_home, NULL, false);
            TEST_ASSERT_EQUAL_INT_MESSAGE(1, cb.rc, bad_opts[i][2]);
            assert_contains(cb.err_text, "DRIVER-0001", bad_opts[i][2]);
        }
    }

    /* 2. Build self-contained AE_HOME (mini core + repo/ae/testing), local dep, and broken entry app */
    {
        /* Mini core under doc_home/core */
        write_text_file(cli_path_join(a, doc_home, "core/project.ae.toml"), "[source]\ndir = \"src\"\n");
        write_text_file(
            cli_path_join(a, doc_home, "core/src/doc.txt"),
            "Core root doc must never be shown.\n"
        );
        write_text_file(
            cli_path_join(a, doc_home, "core/src/string.ae"),
            "/// UTF-8 string view.\n"
            "@public\n"
            "struct String {\n"
            "    data: &readonly u8,\n"
            "    len: usize,\n"
            "}\n"
            "\n"
            "/// Terminate process immediately.\n"
            "@public @intrinsic\n"
            "func trap(message: String): never;\n"
            "\n"
            "/// Maximum u32 value.\n"
            "@public\n"
            "let u32::MAX: u32 = 4294967295_u32;\n"
        );

        /* External local dep with normal & conditional sub-namespaces */
        write_text_file(
            cli_path_join(a, dep_dir, "project.ae.toml"),
            "[build]\noutput = \"dep_lib\"\n"
            "[source]\ndir = \"src\"\n"
            "select = [\n"
            "    { files = [\"**/*.ae\", \"!**/*.windows.ae\"] },\n"
            "    { when = { os = \"windows\" }, files = \"**/*.windows.ae\" },\n"
            "]\n"
        );
        write_text_file(
            cli_path_join(a, dep_dir, "src/doc.txt"),
            "General-purpose data containers.\n"
        );
        write_text_file(
            cli_path_join(a, dep_dir, "src/lib.ae"),
            "/// Incomplete opaque tag.\n"
            "@public\n"
            "struct OpaqueTag;\n"
            "\n"
            "/// Bounded counter.\n"
            "/// Ownership: value type, no destroy required.\n"
            "@public\n"
            "struct Counter {\n"
            "    limit: usize,\n"
            "    @internal current: usize,\n"
            "}\n"
            "\n"
            "/// Default counter limit.\n"
            "@public\n"
            "let Counter::DEFAULT_LIMIT: usize = 16u;\n"
            "\n"
            "/// Construct a counter.\n"
            "/// Traps: if `limit == 0u`.\n"
            "@public @cold\n"
            "func Counter::make(limit: usize): Counter {\n"
            "    return Counter{ limit = limit, current = 0u };\n"
            "}\n"
            "\n"
            "/// Fully private struct.\n"
            "@public\n"
            "struct HiddenBox {\n"
            "    @internal raw: usize,\n"
            "}\n"
            "\n"
            "/// Access mode.\n"
            "@public\n"
            "enum Mode: u8 {\n"
            "    Read = 0_u8,\n"
            "    Write = 1_u8,\n"
            "}\n"
            "\n"
            "/// Result value.\n"
            "@public\n"
            "variant Val: u8 {\n"
            "    Empty,\n"
            "    Num: i32,\n"
            "}\n"
            "\n"
            "@internal\n"
            "func secret_fn(): usize { return 1u; }\n"
        );
        write_text_file(cli_path_join(a, dep_dir, "src/io/doc.txt"), "Streaming I/O.\n");
        write_text_file(
            cli_path_join(a, dep_dir, "src/io/stream.ae"),
            "/// Flush all buffers.\n"
            "@public\n"
            "func flush_all(): bool { return true; }\n"
        );
        write_text_file(cli_path_join(a, dep_dir, "src/io/windows/doc.txt"), "Win32 bindings.\n");
        write_text_file(
            cli_path_join(a, dep_dir, "src/io/windows/win.windows.ae"),
            "/// Windows constant.\n"
            "@public\n"
            "let WIN_ID: u32 = 7_u32;\n"
        );

        /* Repo test dependency (when = { test = true }) */
        write_text_file(cli_path_join(a, test_dep_dir, "project.ae.toml"), "[source]\ndir = \"src\"\n");
        write_text_file(cli_path_join(a, test_dep_dir, "src/doc.txt"), "Unit test helpers.\n");
        write_text_file(
            cli_path_join(a, test_dep_dir, "src/assert.ae"),
            "/// Assert condition holds.\n"
            "@public\n"
            "func assert_ok(cond: bool) {}\n"
        );

        /* Entry app intentionally has broken syntax in src/main.ae — ae doc must NOT parse it! */
        write_text_file(
            cli_path_join(a, app_dir, "project.ae.toml"),
            "[build]\noutput = \"app\"\n"
            "[dependency]\n"
            "select = [\n"
            "    { key = \"dep\", path = \"../dep_lib\" },\n"
            "    { key = \"testing\", repo = \"ae/testing\", when = { test = true } },\n"
            "]\n"
        );
        write_text_file(
            cli_path_join(a, app_dir, "src/main.ae"),
            "THIS IS INTENTIONALLY BROKEN SYNTAX {{{ @@@\n"
        );

        /* 2a. Root query `ae doc` (no args): no === header, core decls first, then ------ dep namespaces */
        const char *root_argv[] = {"ae", "doc", "-p", app_dir};
        CliRunCapture croot = run_cli(a, 4, root_argv, ws, doc_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, croot.rc, croot.err_text);
        TEST_ASSERT_NULL(strstr(croot.out_text, "==="));
        TEST_ASSERT_NULL(strstr(croot.out_text, "Core root doc"));
        assert_contains(croot.out_text, "// primitive types: u32\n", "root primitive types");
        assert_contains(croot.out_text, "/// UTF-8 string view.\n@public\nstruct String;\n", "root String header");
        assert_contains(croot.out_text, "/// Terminate process immediately.\n@public @intrinsic\nfunc trap(message: String): never;\n", "root trap");
        assert_contains(croot.out_text, "------\nnamespace dep::\n  General-purpose data containers.\n", "root dep ns");
        assert_contains(croot.out_text, "------\nnamespace [test] testing::\n  Unit test helpers.\n", "root test dep ns");
        /* Must write zero files into app_dir/doc */
        TEST_ASSERT_FALSE(cli_dir_exists(cli_path_join(a, app_dir, "doc")));

        /* 2b. Conditional --target selection for dep::io */
        const char *win_argv[] = {"ae", "doc", "dep::io", "-p", app_dir, "--target", "windows-x86_64-gnu"};
        CliRunCapture cwin = run_cli(a, 7, win_argv, ws, doc_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cwin.rc, cwin.err_text);
        assert_contains(cwin.out_text, "=== dep::io (namespace) ===\nStreaming I/O.\n", "dep::io header");
        assert_contains(cwin.out_text, "------\nnamespace dep::io::windows::\n  Win32 bindings.\n", "windows sub-ns present");

        const char *lin_argv[] = {"ae", "doc", "dep::io", "-p", app_dir, "--target", "linux-x86_64-gnu"};
        CliRunCapture clin = run_cli(a, 7, lin_argv, ws, doc_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, clin.rc, clin.err_text);
        TEST_ASSERT_NULL(strstr(clin.out_text, "dep::io::windows"));

        /* 2c. Batch query mixing core, normal dep, test dep, types, values, funcs, and Not found. */
        const char *batch_argv[] = {
            "ae", "doc", "-p", app_dir,
            "String", "u32::MAX", "dep::Counter", "dep::HiddenBox", "dep::OpaqueTag",
            "dep::Mode", "dep::Val", "dep::Counter::make",
            "testing::assert_ok", "core::String", ".", "dep::Missing"
        };
        CliRunCapture cb = run_cli(a, 16, batch_argv, ws, doc_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cb.rc, cb.err_text);
        assert_contains(cb.out_text, "=== String (type) ===\n/// UTF-8 string view.\n@public\nstruct String {\n    data: &readonly u8,\n    len: usize,\n}\n", "String type");
        assert_contains(cb.out_text, "=== u32::MAX (value) ===\n/// Maximum u32 value.\n@public\nlet u32::MAX: u32;\n", "u32::MAX value");
        TEST_ASSERT_NULL(strstr(cb.out_text, "4294967295"));
        assert_contains(cb.out_text, "=== dep::Counter (type) ===\n", "Counter type");
        assert_contains(cb.out_text, "    limit: usize,\n}\n", "Counter public field only");
        TEST_ASSERT_NULL(strstr(cb.out_text, "current: usize"));
        TEST_ASSERT_NULL(strstr(cb.out_text, "private fields"));
        assert_contains(cb.out_text, "=== dep::HiddenBox (type) ===\n/// Fully private struct.\n@public\nstruct HiddenBox {}\n", "HiddenBox empty braces");
        assert_contains(cb.out_text, "=== dep::OpaqueTag (type) ===\n/// Incomplete opaque tag.\n@public\nstruct OpaqueTag;\n", "OpaqueTag incomplete");
        assert_contains(cb.out_text, "=== dep::Mode (type) ===\n/// Access mode.\n@public\nenum Mode: u8 {\n    Read = 0_u8,\n    Write = 1_u8,\n}\n", "Mode enum raw source");
        assert_contains(cb.out_text, "=== dep::Val (type) ===\n/// Result value.\n@public\nvariant Val: u8 {\n    Empty,\n    Num: i32,\n}\n", "Val variant");
        assert_contains(cb.out_text, "=== dep::Counter::make (func) ===\n/// Construct a counter.\n/// Traps: if `limit == 0u`.\n@public\nfunc Counter::make(limit: usize): dep::Counter;\n", "Counter::make omits @cold and qualifies return type");
        assert_contains(cb.out_text, "=== [test] testing::assert_ok (func) ===\n/// Assert condition holds.\n@public\nfunc assert_ok(cond: bool);\n", "testing [test] prefix");
        assert_contains(cb.out_text, "=== core::String ===\nNot found.\n", "core:: unsupported");
        assert_contains(cb.out_text, "=== . ===\nNot found.\n", "dot unsupported");
        assert_contains(cb.out_text, "=== dep::Missing ===\nNot found.\n", "missing not found");

        /* 2d. Entry-perspective semantic qualification across transitive deps:
         *     svc uses key `m1` -> model (which app mounts as `m2`),
         *     `rx` -> repo `ae/extra` (NOT in app),
         *     `lx` -> local `../local_extra` (NOT in app). */
        char model_dir[512], svc_dir[512], local_extra_dir[512], repo_extra_dir[512], app2_dir[512];
        make_path(model_dir, sizeof(model_dir), ws, "model_pkg");
        make_path(svc_dir, sizeof(svc_dir), ws, "svc_pkg");
        make_path(local_extra_dir, sizeof(local_extra_dir), ws, "local_extra");
        make_path(repo_extra_dir, sizeof(repo_extra_dir), doc_home, "repo/ae/extra");
        make_path(app2_dir, sizeof(app2_dir), ws, "app2");

        write_text_file(cli_path_join(a, model_dir, "project.ae.toml"), "[source]\ndir = \"src\"\n");
        write_text_file(cli_path_join(a, model_dir, "src/lib.ae"), "@public\nstruct Item { id: u32 }\n");
        write_text_file(cli_path_join(a, local_extra_dir, "project.ae.toml"), "[source]\ndir = \"src\"\n");
        write_text_file(cli_path_join(a, local_extra_dir, "src/lib.ae"), "@public\nstruct LocalVal { v: u32 }\n");
        write_text_file(cli_path_join(a, repo_extra_dir, "project.ae.toml"), "[source]\ndir = \"src\"\n");
        write_text_file(cli_path_join(a, repo_extra_dir, "src/lib.ae"), "@public\nstruct RepoVal { v: u32 }\n");

        write_text_file(
            cli_path_join(a, svc_dir, "project.ae.toml"),
            "[source]\ndir = \"src\"\n"
            "[dependency]\n"
            "select = [\n"
            "    { key = \"m1\", path = \"../model_pkg\" },\n"
            "    { key = \"rx\", repo = \"ae/extra\" },\n"
            "    { key = \"lx\", path = \"../local_extra\" },\n"
            "]\n"
        );
        write_text_file(cli_path_join(a, svc_dir, "src/root.ae"), "@public\nstruct Cfg { n: u32 }\n");
        write_text_file(
            cli_path_join(a, svc_dir, "src/net/api.ae"),
            "@public\nstruct Resp { ok: bool }\n"
            "/// Connect and return response.\n"
            "@public\n"
            "func connect(cfg: Cfg, item: m1::Item, rv: rx::RepoVal, lv: lx::LocalVal): Resp {\n"
            "    return Resp{ ok = true };\n"
            "}\n"
        );
        write_text_file(
            cli_path_join(a, app2_dir, "project.ae.toml"),
            "[build]\noutput = \"app2\"\n"
            "[dependency]\n"
            "select = [\n"
            "    { key = \"svc\", path = \"../svc_pkg\" },\n"
            "    { key = \"m2\", path = \"../model_pkg\" },\n"
            "]\n"
        );
        write_text_file(cli_path_join(a, app2_dir, "src/main.ae"), "BROKEN SYNTAX {{{\n");

        const char *q2_argv[] = {"ae", "doc", "-p", app2_dir, "svc::net::connect"};
        CliRunCapture cq2 = run_cli(a, 5, q2_argv, ws, doc_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cq2.rc, cq2.err_text);
        assert_contains(
            cq2.out_text,
            "=== svc::net::connect (func) ===\n"
            "/// Connect and return response.\n"
            "@public\n"
            "func connect(cfg: svc::Cfg, item: m2::Item, rv: <dep:rx>::RepoVal, lv: <dep:lx>::LocalVal): svc::net::Resp;\n",
            "entry-perspective rewritten signature"
        );
        assert_contains(cq2.out_text, "// missing direct dependency <dep:rx>: repo = \"ae/extra\"\n", "missing repo dep hint");
        assert_contains(cq2.out_text, "// missing direct dependency <dep:lx>: path = \"../local_extra\"\n", "missing local path dep hint");
    }

    /* 3. Real-world smoke test against real repo core via AE_HOME = parent(AE_CORE_LIB_DIR) */
    {
        char *real_home = cli_path_dirname(a, AE_CORE_LIB_DIR);
        const char *rargv[] = {"ae", "doc", "-p", AE_CORE_LIB_DIR, "String", "u32::MAX", "trap"};
        CliRunCapture cr = run_cli(a, 7, rargv, ws, real_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cr.rc, cr.err_text);
        assert_contains(cr.out_text, "=== String (type) ===\n", "real core String");
        assert_contains(cr.out_text, "=== u32::MAX (value) ===\n", "real core u32::MAX");
        assert_contains(cr.out_text, "=== trap (func) ===\n", "real core trap");
    }

    ae_arena_destroy(a);
}

static void test_cli_cpu_option(void) {
    Arena *a = ae_arena_create();
    char pdir[512], cfg[512], src[512];
    make_path(pdir, sizeof(pdir), g_test_root, "cpu_opt_proj");
    make_path(cfg, sizeof(cfg), pdir, "project.ae.toml");
    make_path(src, sizeof(src), pdir, "src/lib.ae");
    write_text_file(cfg, "[build]\noutput = \"cpulib\"\n[source]\ndir = \"src\"\n");
    write_text_file(
        src,
        "@export(\"fma8\")\n"
        "func fma8(pa: &readonly f32, pb: &readonly f32, pc: &readonly f32, out: &writeonly f32) cdecl {\n"
        "    let a = Simd$[f32, 8u]::unaligned_load(pa);\n"
        "    let b = Simd$[f32, 8u]::unaligned_load(pb);\n"
        "    let c = Simd$[f32, 8u]::unaligned_load(pc);\n"
        "    Simd$[f32, 8u]::unaligned_store(Simd$[f32, 8u]::mul_add(a, b, c), out);\n"
        "}\n"
    );

    /* Valid --cpu baseline and --cpu x86-64-v3 */
    {
        const char *argv[] = {"ae", "check", "-p", pdir, "--static", "--target", "linux-x86_64-musl", "--cpu", "baseline", "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 11, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);
    }
    {
        const char *argv[] = {"ae", "build", "-p", pdir, "--static", "--mode", "release", "--target", "linux-x86_64-musl", "--cpu=x86-64-v3", "--emit", "asm", "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 14, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);
        char asm_path[512];
        snprintf(asm_path, sizeof(asm_path), "%s/build/linux-x86_64-musl/release/obj/cpulib.s", pdir);
        char *asm_txt = read_stream_file(a, asm_path);
        assert_contains(asm_txt, "vfmadd", "x86-64-v3 emits vfmadd");
        assert_contains(asm_txt, "%ymm", "x86-64-v3 emits ymm");
    }

    /* Invalid CPU rejected at DRIVER stage */
    {
        const char *argv[] = {"ae", "check", "-p", pdir, "--static", "--target", "linux-x86_64-musl", "--cpu", "bogus-cpu", "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 11, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "unsupported CPU", "invalid cpu diagnostic");
    }

    /* Duplicate --cpu rejected */
    {
        const char *argv[] = {"ae", "check", "-p", pdir, "--cpu", "baseline", "--cpu", "x86-64-v3", "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 10, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "duplicate option '--cpu'", "duplicate cpu diagnostic");
    }

#if defined(__x86_64__) || defined(_M_X64)
    /* Cross-arch --cpu native rejected */
    {
        const char *argv[] = {"ae", "check", "-p", pdir, "--static", "--target", "linux-aarch64-musl", "--cpu", "native", "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 11, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "native", "cross-arch native cpu diagnostic");
    }
#elif defined(__aarch64__) || defined(_M_ARM64)
    /* Cross-arch --cpu native rejected */
    {
        const char *argv[] = {"ae", "check", "-p", pdir, "--static", "--target", "linux-x86_64-musl", "--cpu", "native", "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 11, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        assert_contains(c.err_text, "native", "cross-arch native cpu diagnostic");
    }
#endif

    ae_arena_destroy(a);
}

static bool jsonl_extract_case_field_u64(
    const char *jsonl,
    const char *case_name,
    const char *field_key,
    uint64_t *out_val
) {
    if (jsonl == NULL || case_name == NULL || field_key == NULL) return false;
    char name_pat[256];
    snprintf(name_pat, sizeof(name_pat), "\"name\":\"%s\"", case_name);
    const char *line = strstr(jsonl, name_pat);
    if (line == NULL) return false;
    const char *line_end = strchr(line, '\n');
    const char *fk = strstr(line, field_key);
    if (fk == NULL || (line_end != NULL && fk > line_end)) return false;
    fk += strlen(field_key);
    char *endp = NULL;
    unsigned long long v = strtoull(fk, &endp, 10);
    if (endp == fk) return false;
    *out_val = (uint64_t)v;
    return true;
}

static bool jsonl_case_has_substr(const char *jsonl, const char *case_name, const char *needle) {
    if (jsonl == NULL || case_name == NULL || needle == NULL) return false;
    char name_pat[256];
    snprintf(name_pat, sizeof(name_pat), "\"name\":\"%s\"", case_name);
    const char *line = strstr(jsonl, name_pat);
    if (line == NULL) return false;
    const char *line_end = strchr(line, '\n');
    const char *hit = strstr(line, needle);
    return hit != NULL && (line_end == NULL || hit < line_end);
}

/* ========================================================================= */
/* Batch 13B-1: Numeric version compare, musl dylib, and safe ICF semantics  */
/* ========================================================================= */
static void test_cli_link_version_musl_dylib_and_icf(void) {
    /* 1. Natural numeric version comparison (fixes "14.9" > "14.44" lexical bug) */
    TEST_ASSERT_TRUE(cli_compare_version_strings("14.44.35207", "14.9.30000") > 0);
    TEST_ASSERT_TRUE(cli_compare_version_strings("14.9.30000", "14.44.35207") < 0);
    TEST_ASSERT_TRUE(cli_compare_version_strings("10.0.26100.0", "10.0.9999.0") > 0);
    TEST_ASSERT_TRUE(cli_compare_version_strings("14.52.36000", "14.44.35207") > 0);
    TEST_ASSERT_TRUE(cli_compare_version_strings("1.2.3", "1.10.0") < 0);
    TEST_ASSERT_EQUAL_INT(0, cli_compare_version_strings("10.0.19041.0", "10.0.19041.0"));

    Arena *a = ae_arena_create();

    /* 2. Linux musl DYLIB (-shared) must link cleanly without bundling static libc.a */
    if (cli_dir_exists(AE_SYSROOT_LIB_DIR)) {
        char pdir[512], cfg[512], src[512];
        make_path(pdir, sizeof(pdir), g_test_root, "musl_dylib_proj");
        make_path(cfg, sizeof(cfg), pdir, "project.ae.toml");
        make_path(src, sizeof(src), pdir, "src/lib.ae");
        write_text_file(cfg, "[build]\noutput = \"muslmod\"\n[source]\ndir = \"src\"\n");
        write_text_file(
            src,
            "@export(\"musl_add\")\n"
            "func musl_add(a: i32, b: i32) cdecl: i32 {\n"
            "    if (a == 0_i32 && b == 0_i32) { trap(\"zero\"); }\n"
            "    return a + b;\n"
            "}\n"
        );
        const char *argv[] = {
            "ae", "build", "-p", pdir,
            "--target", "linux-x86_64-musl",
            "--mode", "release",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture c = run_cli(a, 10, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);

        char so_path[512];
        snprintf(so_path, sizeof(so_path), "%s/build/linux-x86_64-musl/release/out/libmuslmod.so", pdir);
        size_t len = 0u;
        uint8_t *bytes = cli_read_file_bytes(a, so_path, &len);
        TEST_ASSERT_NOT_NULL(bytes);
        TEST_ASSERT_TRUE(len >= 20u);
        static const uint8_t kElf[4] = {0x7Fu, 'E', 'L', 'F'};
        TEST_ASSERT_EQUAL_UINT8_ARRAY(kElf, bytes, 4u);
        /* e_type == ET_DYN (3) in little-endian ELF header offset 16..17 */
        TEST_ASSERT_EQUAL_UINT8(3u, bytes[16]);
        TEST_ASSERT_EQUAL_UINT8(0u, bytes[17]);
        /* Must NOT embed static musl libc startup/internal state */
        TEST_ASSERT_FALSE_MESSAGE(
            bytes_contain_str(bytes, len, "__libc_start_main"),
            "musl dylib must not statically bundle libc.a"
        );
    }

    /* 3. Safe ICF in --mode release must NEVER merge writable @static or address-taken funcs */
    {
        char pdir[512], cfg[512], src[512];
        make_path(pdir, sizeof(pdir), g_test_root, "safe_icf_proj");
        make_path(cfg, sizeof(cfg), pdir, "project.ae.toml");
        make_path(src, sizeof(src), pdir, "src/main.ae");
        write_text_file(cfg, "[build]\noutput = \"icfapp\"\n[source]\ndir = \"src\"\n");
        write_text_file(
            src,
            "@static let G1: &i32 = var 0_i32;\n"
            "@static let G2: &i32 = var 0_i32;\n"
            "func f_one(): i32 { return 77_i32; }\n"
            "func f_two(): i32 { return 77_i32; }\n"
            "@entry func main() {\n"
            "    if (G1 == G2) { trap(\"writable static globals folded\"); }\n"
            "    set G1 = 99_i32;\n"
            "    if (*G2 != 0_i32) { trap(\"G2 aliased G1\"); }\n"
            "    let p1: &func(): i32 = f_one;\n"
            "    let p2: &func(): i32 = f_two;\n"
            "    if (p1 == p2) { trap(\"address-taken funcs folded\"); }\n"
            "    if (p1() + p2() != 154_i32) { trap(\"bad sum\"); }\n"
            "}\n"
        );
        const char *argv[] = {"ae", "run", "-p", pdir, "--mode", "release", "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 8, argv, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);

#ifdef _WIN32
        /* Also test native Windows MSVC lld-link /OPT:SAFEICF */
#if defined(_M_ARM64) || defined(__aarch64__)
        const char *msvc_target = "windows-aarch64-msvc";
#elif defined(_M_X64) || defined(__x86_64__)
        const char *msvc_target = "windows-x86_64-msvc";
#else
        const char *msvc_target = "windows-x86-msvc";
#endif
        const char *argv_msvc[] = {
            "ae", "run", "-p", pdir, "--mode", "release",
            "--target", msvc_target, "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture cm = run_cli(a, 10, argv_msvc, g_test_root, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cm.rc, cm.err_text);
#endif
    }

    ae_arena_destroy(a);
}

/* ========================================================================= */
/* Batch 13B-2: Streaming ae test timing, per-test timeout reset & stderr    */
/* ========================================================================= */
static void test_cli_test_streaming_timing_and_timeout_reset(void) {
    Arena *a = ae_arena_create();
    char ws[512], repo_dir[512], testing_pkg[512], app_dir[512];
    make_path(ws, sizeof(ws), g_test_root, "stream_test_ws");
    make_path(repo_dir, sizeof(repo_dir), ws, "repo");
    make_path(testing_pkg, sizeof(testing_pkg), repo_dir, "ae/testing");
    make_path(app_dir, sizeof(app_dir), ws, "app");

    /* Minimal testing dep */
    {
        char cfg[512], src[512];
        make_path(cfg, sizeof(cfg), testing_pkg, "project.ae.toml");
        make_path(src, sizeof(src), testing_pkg, "src/testing.ae");
        write_text_file(cfg, "[build]\noutput = \"ae_testing\"\n[source]\ndir = \"src\"\n");
        write_text_file(
            src,
            "@import(\"__ae_test_fail\") func raw_fail(p: &readonly u8, n: usize) cdecl;\n"
            "@public func expect(cond: bool, msg: String) { if (!cond) { raw_fail(msg.data, msg.len); } }\n"
        );
    }

    /* Batch with 3 sleeps (~220ms each, total ~660ms > 450ms per-test timeout!) + fast tests */
    {
        char cfg[512], src[512];
        make_path(cfg, sizeof(cfg), app_dir, "project.ae.toml");
        make_path(src, sizeof(src), app_dir, "src/main.ae");
#ifdef _WIN32
        write_text_file(
            cfg,
            "[build]\noutput = \"stapp\"\n"
            "[dependency]\nselect = [{ key = \"testing\", repo = \"ae/testing\", when = { test = true } }]\n"
            "[library]\nselect = [{ key = \"k32\", kind = \"dynamic\", system = \"kernel32\" }]\n"
            "[source]\ndir = \"src\"\n"
        );
        write_text_file(
            src,
            "@import(k32, \"Sleep\") func os_sleep(ms: u32) system;\n"
            "func sleep_ms(ms: u32) { os_sleep(ms); }\n"
            "@test func t1_fast() { let _x: i32 = 1_i32; }\n"
            "@test func t2_sleep_a() { sleep_ms(220_u32); }\n"
            "@test func t3_sleep_b() { sleep_ms(220_u32); }\n"
            "@test func t4_sleep_c() { sleep_ms(220_u32); }\n"
            "@test func t5_expect_err() { testing::expect(false, \"t5_stderr_preserved\"); }\n"
        );
#else
        write_text_file(
            cfg,
            "[build]\noutput = \"stapp\"\n"
            "[dependency]\nselect = [{ key = \"testing\", repo = \"ae/testing\", when = { test = true } }]\n"
            "[source]\ndir = \"src\"\n"
        );
        write_text_file(
            src,
            "@import(\"usleep\") func c_usleep(usec: u32) cdecl: i32;\n"
            "func sleep_ms(ms: u32) { let _r = c_usleep(ms * 1000_u32); }\n"
            "@test func t1_fast() { let _x: i32 = 1_i32; }\n"
            "@test func t2_sleep_a() { sleep_ms(220_u32); }\n"
            "@test func t3_sleep_b() { sleep_ms(220_u32); }\n"
            "@test func t4_sleep_c() { sleep_ms(220_u32); }\n"
            "@test func t5_expect_err() { testing::expect(false, \"t5_stderr_preserved\"); }\n"
        );
#endif

        /* Run in a single batch (-j 1) with --timeout 500: total batch time > 660ms,
         * so old batch-wide timeout would have killed t3/t4; per-test reset lets t1..t4 all PASS! */
        const char *argv[] = {
            "ae", "test", "-p", app_dir, "-j", "1",
            "--timeout", "500", "--diag-format=jsonl",
            "--core-dir", AE_CORE_LIB_DIR, "--repo-dir", repo_dir
        };
        CliRunCapture c = run_cli(a, (int)(sizeof(argv) / sizeof(argv[0])), argv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc); /* t5_expect_err fails intentionally */
        TEST_ASSERT_TRUE_MESSAGE(jsonl_case_has_substr(c.out_text, "t1_fast", "\"status\":\"pass\""), c.out_text);
        TEST_ASSERT_TRUE_MESSAGE(jsonl_case_has_substr(c.out_text, "t2_sleep_a", "\"status\":\"pass\""), c.out_text);
        TEST_ASSERT_TRUE_MESSAGE(jsonl_case_has_substr(c.out_text, "t3_sleep_b", "\"status\":\"pass\""), c.out_text);
        TEST_ASSERT_TRUE_MESSAGE(jsonl_case_has_substr(c.out_text, "t4_sleep_c", "\"status\":\"pass\""), c.out_text);
        TEST_ASSERT_TRUE_MESSAGE(jsonl_case_has_substr(c.out_text, "t5_expect_err", "\"status\":\"fail\""), c.out_text);
        TEST_ASSERT_TRUE_MESSAGE(jsonl_case_has_substr(c.out_text, "t5_expect_err", "t5_stderr_preserved"), c.out_text);

        /* Verify true per-test timing (not avg_ms!), tolerating single-marker VM preemption jitter
         * under heavily loaded CI runners (e.g. macos-15-intel running ctest -j 8):
         * - fast sibling stays well under avg_ms (< 100ms)
         * - each 220ms sleep case records a real non-trivial duration (>= 60ms)
         * - combined slow durations (>= 450ms) and peak slow duration (>= 150ms) reflect actual sleeps */
        uint64_t d_fast = 9999u, d_slow_a = 0u, d_slow_b = 0u, d_slow_c = 0u;
        TEST_ASSERT_TRUE(jsonl_extract_case_field_u64(c.out_text, "t1_fast", "\"duration_ms\":", &d_fast));
        TEST_ASSERT_TRUE(jsonl_extract_case_field_u64(c.out_text, "t2_sleep_a", "\"duration_ms\":", &d_slow_a));
        TEST_ASSERT_TRUE(jsonl_extract_case_field_u64(c.out_text, "t3_sleep_b", "\"duration_ms\":", &d_slow_b));
        TEST_ASSERT_TRUE(jsonl_extract_case_field_u64(c.out_text, "t4_sleep_c", "\"duration_ms\":", &d_slow_c));
        uint64_t d_slow_sum = d_slow_a + d_slow_b + d_slow_c;
        uint64_t d_slow_max = d_slow_a;
        if (d_slow_b > d_slow_max) d_slow_max = d_slow_b;
        if (d_slow_c > d_slow_max) d_slow_max = d_slow_c;
        TEST_ASSERT_TRUE_MESSAGE(d_fast < 100u, c.out_text);
        TEST_ASSERT_TRUE_MESSAGE(d_slow_a >= 60u && d_slow_b >= 60u && d_slow_c >= 60u, c.out_text);
        TEST_ASSERT_TRUE_MESSAGE(d_slow_max >= 150u, c.out_text);
        TEST_ASSERT_TRUE_MESSAGE(d_slow_sum >= 450u, c.out_text);
    }

    /* Also verify an actually hanging test inside a batch times out while subsequent test still passes */
    {
        char hdir[512], cfg[512], src[512];
        make_path(hdir, sizeof(hdir), ws, "hang_app");
        make_path(cfg, sizeof(cfg), hdir, "project.ae.toml");
        make_path(src, sizeof(src), hdir, "src/main.ae");
#ifdef _WIN32
        write_text_file(
            cfg,
            "[build]\noutput = \"happ\"\n"
            "[library]\nselect = [{ key = \"k32\", kind = \"dynamic\", system = \"kernel32\" }]\n"
            "[source]\ndir = \"src\"\n"
        );
        write_text_file(
            src,
            "@import(k32, \"Sleep\") func os_sleep(ms: u32) system;\n"
            "@test func t_before() { let _a: i32 = 1_i32; }\n"
            "@test func t_hang() { os_sleep(3000_u32); }\n"
            "@test func t_after() { let _b: i32 = 2_i32; }\n"
        );
#else
        write_text_file(cfg, "[build]\noutput = \"happ\"\n[source]\ndir = \"src\"\n");
        write_text_file(
            src,
            "@import(\"usleep\") func c_usleep(usec: u32) cdecl: i32;\n"
            "@test func t_before() { let _a: i32 = 1_i32; }\n"
            "@test func t_hang() { let _r = c_usleep(3000000_u32); }\n"
            "@test func t_after() { let _b: i32 = 2_i32; }\n"
        );
#endif
        const char *argv[] = {
            "ae", "test", "-p", hdir, "-j", "1",
            "--timeout", "250", "--diag-format=jsonl",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture c = run_cli(a, (int)(sizeof(argv) / sizeof(argv[0])), argv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, c.rc);
        TEST_ASSERT_TRUE_MESSAGE(jsonl_case_has_substr(c.out_text, "t_before", "\"status\":\"pass\""), c.out_text);
        TEST_ASSERT_TRUE_MESSAGE(jsonl_case_has_substr(c.out_text, "t_hang", "\"status\":\"timeout\""), c.out_text);
        TEST_ASSERT_TRUE_MESSAGE(jsonl_case_has_substr(c.out_text, "t_after", "\"status\":\"pass\""), c.out_text);
    }

    ae_arena_destroy(a);
}

/* ========================================================================= */
/* Batch 13B-3: SHA-256 vectors + project-local incremental obj/link cache   */
/* ========================================================================= */
static void test_cli_incremental_cache_and_invalidation(void) {
    /* 1. Verify FIPS 180-4 SHA-256 vectors */
    {
        CliSha256 h;
        char hex[65];
        cli_sha256_init(&h);
        cli_sha256_final_hex(&h, hex);
        TEST_ASSERT_EQUAL_STRING("e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855", hex);

        cli_sha256_init(&h);
        cli_sha256_update(&h, "abc", 3u);
        cli_sha256_final_hex(&h, hex);
        TEST_ASSERT_EQUAL_STRING("ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", hex);
    }

    Arena *a = ae_arena_create();
    char ws[512], dep_dir[512], app_dir[512];
    make_path(ws, sizeof(ws), g_test_root, "inc_cache_ws");
    make_path(dep_dir, sizeof(dep_dir), ws, "mylib");
    make_path(app_dir, sizeof(app_dir), ws, "myapp");

    char dep_cfg[512], dep_src[512], app_cfg[512], app_src[512];
    make_path(dep_cfg, sizeof(dep_cfg), dep_dir, "project.ae.toml");
    make_path(dep_src, sizeof(dep_src), dep_dir, "src/lib.ae");
    make_path(app_cfg, sizeof(app_cfg), app_dir, "project.ae.toml");
    make_path(app_src, sizeof(app_src), app_dir, "src/main.ae");

    write_text_file(dep_cfg, "[build]\noutput = \"mylib\"\n[source]\ndir = \"src\"\n");
    write_text_file(
        dep_src,
        "@public func base_val(): i32 { return 40_i32; }\n"
        "@public func extra_val(): i32 { return 100_i32; }\n"
    );
    write_text_file(
        app_cfg,
        "[build]\noutput = \"myapp\"\n"
        "[dependency]\nselect = [{ key = \"mylib\", path = \"../mylib\" }]\n"
        "[source]\ndir = \"src\"\n"
    );
    write_text_file(
        app_src,
        "@entry func main() {\n"
        "    if (mylib::base_val() != 40_i32) { trap(\"bad base\"); }\n"
        "}\n"
    );

    const char *obj_ext = cli_obj_extension(cli_host_target().proj_target);
    char obj_dir[512], dep_stamp[512], dep_obj[512], entry_obj[512], entry_stamp[512], link_stamp[512];
    snprintf(obj_dir, sizeof(obj_dir), "%s/build/%s/debug/obj", app_dir, AE_HOST_TARGET_STR);
    snprintf(dep_stamp, sizeof(dep_stamp), "%s/dep_2.sha256", obj_dir);
    snprintf(dep_obj, sizeof(dep_obj), "%s/dep_2%s", obj_dir, obj_ext);
    snprintf(entry_obj, sizeof(entry_obj), "%s/myapp%s", obj_dir, obj_ext);
    snprintf(entry_stamp, sizeof(entry_stamp), "%s/myapp.sha256", obj_dir);
    snprintf(link_stamp, sizeof(link_stamp), "%s/myapp.link.sha256", obj_dir);

    /* 2. Cold build 1: populates obj/ stamps and runs cleanly */
    {
        const char *argv[] = {"ae", "run", "-p", app_dir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 6, argv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);
    }
    TEST_ASSERT_TRUE(cli_file_exists(dep_stamp));
    TEST_ASSERT_TRUE(cli_file_exists(entry_stamp));
    TEST_ASSERT_TRUE(cli_file_exists(link_stamp));

    char dep_fine_1[65], dep_whole_1[65], entry_h_1[65];
    TEST_ASSERT_TRUE(cli_cache_read_stamp_pair(a, dep_stamp, dep_fine_1, dep_whole_1));
    TEST_ASSERT_TRUE(cli_cache_read_stamp_pair(a, entry_stamp, entry_h_1, NULL));

    /* 3. Warm build 2 (no changes): stamps unchanged and runs cleanly */
    {
        const char *argv[] = {"ae", "run", "-p", app_dir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 6, argv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);
    }

    /* 4. Edit ONLY entry (same calls into mylib): dep fine hash MUST stay identical (dep skipped!) */
    write_text_file(
        app_src,
        "@entry func main() {\n"
        "    let v: i32 = mylib::base_val() + 2_i32;\n"
        "    if (v != 42_i32) { trap(\"bad v2\"); }\n"
        "}\n"
    );
    {
        const char *argv[] = {"ae", "run", "-p", app_dir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 6, argv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);
    }
    char dep_fine_2[65], dep_whole_2[65], entry_h_2[65];
    TEST_ASSERT_TRUE(cli_cache_read_stamp_pair(a, dep_stamp, dep_fine_2, dep_whole_2));
    TEST_ASSERT_TRUE(cli_cache_read_stamp_pair(a, entry_stamp, entry_h_2, NULL));
    TEST_ASSERT_EQUAL_STRING_MESSAGE(dep_fine_1, dep_fine_2, "unchanged dep fine stamp must stay cached");
    TEST_ASSERT_TRUE_MESSAGE(strcmp(dep_whole_1, dep_whole_2) != 0, "whole stamp must update after entry edit");
    TEST_ASSERT_TRUE_MESSAGE(strcmp(entry_h_1, entry_h_2) != 0, "entry stamp must invalidate on entry edit");

    /* 5. Reachability change: entry starts calling previously pruned mylib::extra_val() -> dep MUST rebuild */
    write_text_file(
        app_src,
        "@entry func main() {\n"
        "    if (mylib::base_val() + mylib::extra_val() != 140_i32) { trap(\"bad reach\"); }\n"
        "}\n"
    );
    {
        const char *argv[] = {"ae", "run", "-p", app_dir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 6, argv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);
    }
    char dep_fine_3[65], dep_whole_3[65];
    TEST_ASSERT_TRUE(cli_cache_read_stamp_pair(a, dep_stamp, dep_fine_3, dep_whole_3));
    TEST_ASSERT_TRUE_MESSAGE(strcmp(dep_fine_2, dep_fine_3) != 0, "dep stamp must invalidate when reachable set grows");

    /* 6. Dep source edit -> both dep and entry rebuild cleanly */
    write_text_file(
        dep_src,
        "@public func base_val(): i32 { return 40_i32; }\n"
        "@public func extra_val(): i32 { return 200_i32; }\n"
    );
    write_text_file(
        app_src,
        "@entry func main() {\n"
        "    if (mylib::base_val() + mylib::extra_val() != 240_i32) { trap(\"bad dep edit\"); }\n"
        "}\n"
    );
    {
        const char *argv[] = {"ae", "run", "-p", app_dir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 6, argv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);
    }

    /* 7. Cold vs warm object byte-for-byte identity */
    size_t warm_e_len = 0u, warm_d_len = 0u;
    uint8_t *warm_e = cli_read_file_bytes(a, entry_obj, &warm_e_len);
    uint8_t *warm_d = cli_read_file_bytes(a, dep_obj, &warm_d_len);
    TEST_ASSERT_NOT_NULL(warm_e);
    TEST_ASSERT_NOT_NULL(warm_d);
    {
        const char *cln[] = {"ae", "clean", "-p", app_dir};
        CliRunCapture cc = run_cli(a, 4, cln, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(0, cc.rc);

        const char *bld[] = {"ae", "build", "-p", app_dir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture cb = run_cli(a, 6, bld, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cb.rc, cb.err_text);
    }
    size_t cold_e_len = 0u, cold_d_len = 0u;
    uint8_t *cold_e = cli_read_file_bytes(a, entry_obj, &cold_e_len);
    uint8_t *cold_d = cli_read_file_bytes(a, dep_obj, &cold_d_len);
    TEST_ASSERT_EQUAL_UINT64((uint64_t)warm_e_len, (uint64_t)cold_e_len);
    TEST_ASSERT_EQUAL_MEMORY(warm_e, cold_e, warm_e_len);
    TEST_ASSERT_EQUAL_UINT64((uint64_t)warm_d_len, (uint64_t)cold_d_len);
    TEST_ASSERT_EQUAL_MEMORY(warm_d, cold_d, warm_d_len);

    /* 8. Regression: generic symbol stability across TypeId shifts + layout invalidation for dep generics */
    write_text_file(
        dep_src,
        "struct DepItem { a: u64, b: u64 }\n"
        "@public func zero_dep_item(): u64 {\n"
        "    let it = var DepItem{ a = 1_u64, b = 2_u64 };\n"
        "    Memory::zero$[DepItem](it, 1u);\n"
        "    return *it.a + *it.b;\n"
        "}\n"
        "@public func size_of_arg$[T](p: &readonly T): usize {\n"
        "    let _p = p;\n"
        "    return @sizeof(T);\n"
        "}\n"
    );
    write_text_file(
        app_src,
        "struct AppBox { x: u32 }\n"
        "@entry func main() {\n"
        "    let b = var AppBox{ x = 7_u32 };\n"
        "    if (mylib::zero_dep_item() != 0_u64) { trap(\"bad zero\"); }\n"
        "    if (mylib::size_of_arg$[AppBox](b) != 4u) { trap(\"bad size 4\"); }\n"
        "}\n"
    );
    {
        const char *argv[] = {"ae", "run", "-p", app_dir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 6, argv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);
    }
    char dep_fine_g1[65];
    TEST_ASSERT_TRUE(cli_cache_read_stamp_pair(a, dep_stamp, dep_fine_g1, NULL));

    /* 8a. Add unrelated entry types that shift DepItem's TypeId -> dep fine stamp MUST stay cached & link cleanly! */
    write_text_file(
        app_src,
        "struct NoiseA { a: u8 }\n"
        "struct NoiseB { a: u16, b: u32 }\n"
        "struct NoiseC$[T] { v: T }\n"
        "struct AppBox { x: u32 }\n"
        "@entry func main() {\n"
        "    let n1 = var NoiseA{ a = 1_u8 };\n"
        "    let n2 = var NoiseB{ a = 2_u16, b = 3_u32 };\n"
        "    let n3 = var NoiseC$[u64]{ v = 4_u64 };\n"
        "    Memory::zero$[NoiseA](n1, 1u);\n"
        "    Memory::zero$[NoiseB](n2, 1u);\n"
        "    Memory::zero$[NoiseC$[u64]](n3, 1u);\n"
        "    let b = var AppBox{ x = 7_u32 };\n"
        "    if (mylib::zero_dep_item() != 0_u64) { trap(\"bad zero\"); }\n"
        "    if (mylib::size_of_arg$[AppBox](b) != 4u) { trap(\"bad size 4\"); }\n"
        "}\n"
    );
    {
        const char *argv[] = {"ae", "run", "-p", app_dir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 6, argv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);
    }
    char dep_fine_g2[65];
    TEST_ASSERT_TRUE(cli_cache_read_stamp_pair(a, dep_stamp, dep_fine_g2, NULL));
    TEST_ASSERT_EQUAL_STRING_MESSAGE(dep_fine_g1, dep_fine_g2, "dep fine stamp must stay cached when entry shifts TypeIds");

    /* 8b. Change AppBox layout (4 -> 16 bytes) without editing mylib:
     * monomorphized generics are emitted into entry.o, so entry rebuilds with 16 bytes while mylib stays cached! */
    write_text_file(
        app_src,
        "struct NoiseA { a: u8 }\n"
        "struct NoiseB { a: u16, b: u32 }\n"
        "struct NoiseC$[T] { v: T }\n"
        "struct AppBox { x: u32, y: u64 }\n"
        "@entry func main() {\n"
        "    let b = var AppBox{ x = 7_u32, y = 9_u64 };\n"
        "    if (mylib::zero_dep_item() != 0_u64) { trap(\"bad zero\"); }\n"
        "    if (mylib::size_of_arg$[AppBox](b) != 16u) { trap(\"bad size 16\"); }\n"
        "}\n"
    );
    {
        const char *argv[] = {"ae", "run", "-p", app_dir, "--core-dir", AE_CORE_LIB_DIR};
        CliRunCapture c = run_cli(a, 6, argv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c.rc, c.err_text);
    }
    char dep_fine_g3[65];
    TEST_ASSERT_TRUE(cli_cache_read_stamp_pair(a, dep_stamp, dep_fine_g3, NULL));
    TEST_ASSERT_EQUAL_STRING_MESSAGE(dep_fine_g2, dep_fine_g3, "unchanged non-generic mylib stays cached while entry monomorphization updates");

    ae_arena_destroy(a);
}

/* ========================================================================= */
/* Batch 10B: End-to-end DWARF sections, MSVC PDB output & conflict checks   */
/* ========================================================================= */
static void test_cli_debug_info_and_msvc_pdb(void) {
    Arena *a = ae_arena_create();
    char ws[512], app_dir[512], cfg[512], src[512];
    make_path(ws, sizeof(ws), g_test_root, "dbg_info_ws");
    make_path(app_dir, sizeof(app_dir), ws, "dbgapp");
    make_path(cfg, sizeof(cfg), app_dir, "project.ae.toml");
    make_path(src, sizeof(src), app_dir, "src/main.ae");

    write_text_file(cfg, "[build]\noutput = \"dbgapp\"\n[source]\ndir = \"src\"\n");
    write_text_file(
        src,
        "@noinline @export(\"dbg_compute\") func compute(a: i32, b: i32) cdecl: i32 {\n"
        "    let sum = var a + b;\n"
        "    return *sum;\n"
        "}\n"
        "@entry func main() {\n"
        "    if (compute(20_i32, 22_i32) != 42_i32) { trap(\"bad\"); }\n"
        "}\n"
        "@test func test_compute() {\n"
        "    if (compute(3_i32, 4_i32) != 7_i32) { trap(\"bad test\"); }\n"
        "}\n"
    );

    /* 1. Linux ELF debug binary contains .debug_info and .debug_line; release does NOT */
    if (cli_dir_exists(AE_SYSROOT_LIB_DIR)) {
        const char *argv_dbg[] = {
            "ae", "build", "-p", app_dir,
            "--target", "linux-x86_64-musl",
            "--mode", "debug",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture cd = run_cli(a, 10, argv_dbg, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cd.rc, cd.err_text);

        char elf_dbg[512];
        snprintf(elf_dbg, sizeof(elf_dbg), "%s/build/linux-x86_64-musl/debug/out/dbgapp", app_dir);
        size_t dlen = 0u;
        uint8_t *dbytes = cli_read_file_bytes(a, elf_dbg, &dlen);
        TEST_ASSERT_NOT_NULL(dbytes);
        TEST_ASSERT_TRUE_MESSAGE(bytes_contain_str(dbytes, dlen, ".debug_info"), "ELF debug missing .debug_info");
        TEST_ASSERT_TRUE_MESSAGE(bytes_contain_str(dbytes, dlen, ".debug_line"), "ELF debug missing .debug_line");
        TEST_ASSERT_FALSE_MESSAGE(bytes_contain_str(dbytes, dlen, "dbg_info_ws"), "ELF debug must not leak host workspace path");

        const char *argv_rel[] = {
            "ae", "build", "-p", app_dir,
            "--target", "linux-x86_64-musl",
            "--mode", "release",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture cr = run_cli(a, 10, argv_rel, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cr.rc, cr.err_text);

        char elf_rel[512];
        snprintf(elf_rel, sizeof(elf_rel), "%s/build/linux-x86_64-musl/release/out/dbgapp", app_dir);
        size_t rlen = 0u;
        uint8_t *rbytes = cli_read_file_bytes(a, elf_rel, &rlen);
        TEST_ASSERT_NOT_NULL(rbytes);
        TEST_ASSERT_FALSE_MESSAGE(bytes_contain_str(rbytes, rlen, ".debug_info"), "ELF release must not contain .debug_info");
        TEST_ASSERT_FALSE_MESSAGE(bytes_contain_str(rbytes, rlen, ".debug_line"), "ELF release must not contain .debug_line");

        /* Release with --debug-info=line-tables DOES emit .debug_line and zero host paths */
        const char *argv_lt[] = {
            "ae", "build", "-p", app_dir,
            "--target", "linux-x86_64-musl",
            "--mode", "release",
            "--debug-info", "line-tables",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture clt = run_cli(a, 12, argv_lt, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, clt.rc, clt.err_text);
        size_t ltlen = 0u;
        uint8_t *ltbytes = cli_read_file_bytes(a, elf_rel, &ltlen);
        TEST_ASSERT_NOT_NULL(ltbytes);
        TEST_ASSERT_TRUE_MESSAGE(bytes_contain_str(ltbytes, ltlen, ".debug_line"), "ELF release line-tables missing .debug_line");
        TEST_ASSERT_FALSE_MESSAGE(bytes_contain_str(ltbytes, ltlen, "dbg_info_ws"), "ELF line-tables must not leak host workspace path");
    }

    /* 2. [copy_to_output] conflict check reserves <output>.pdb in windows-*-msvc debug mode ONLY */
    {
        char cdir[512], ccfg[512], csrc[512], cfile[512];
        make_path(cdir, sizeof(cdir), ws, "pdb_conflict");
        make_path(ccfg, sizeof(ccfg), cdir, "project.ae.toml");
        make_path(csrc, sizeof(csrc), cdir, "src/main.ae");
        make_path(cfile, sizeof(cfile), cdir, "res/dbgapp.pdb");
        write_text_file(
            ccfg,
            "[build]\noutput = \"dbgapp\"\n"
            "[source]\ndir = \"src\"\n"
            "[copy_to_output]\nselect = [{ files = [\"res/dbgapp.pdb\"], strip_prefix = \"res\" }]\n"
        );
        write_text_file(csrc, "@entry func main() {}\n");
        write_text_file(cfile, "dummy");

        /* MSVC debug -> MUST fail with DRIVER-0008 (DEPLOY_CONFLICT) */
        const char *argv_bad[] = {
            "ae", "check", "-p", cdir,
            "--target", "windows-x86_64-msvc",
            "--mode", "debug",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture cbad = run_cli(a, 10, argv_bad, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT(1, cbad.rc);
        assert_contains(cbad.err_text, "DRIVER-0008", "MSVC debug must reserve <output>.pdb");
        assert_contains(cbad.err_text, "dbgapp.pdb", "conflict message mentions pdb name");

        /* MSVC release -> NO pdb reserved, check passes */
        const char *argv_rel[] = {
            "ae", "check", "-p", cdir,
            "--target", "windows-x86_64-msvc",
            "--mode", "release",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture crel = run_cli(a, 10, argv_rel, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, crel.rc, crel.err_text);

        /* Windows GNU debug -> uses DWARF, NO pdb reserved, check passes */
        const char *argv_gnu[] = {
            "ae", "check", "-p", cdir,
            "--target", "windows-x86_64-gnu",
            "--mode", "debug",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture cgnu = run_cli(a, 10, argv_gnu, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cgnu.rc, cgnu.err_text);
    }

#ifdef _WIN32
    /* 3. Native Windows MSVC debug build produces <output>.pdb + basename-only RSDS path + test PDB + cache recovery */
    {
#if defined(_M_ARM64) || defined(__aarch64__)
        const char *msvc_target = "windows-aarch64-msvc";
#elif defined(_M_X64) || defined(__x86_64__)
        const char *msvc_target = "windows-x86_64-msvc";
#else
        const char *msvc_target = "windows-x86-msvc";
#endif
        const char *argv_run[] = {
            "ae", "run", "-p", app_dir,
            "--target", msvc_target,
            "--mode", "debug",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture crun = run_cli(a, 10, argv_run, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, crun.rc, crun.err_text);

        char exe_path[512], pdb_path[512];
        snprintf(exe_path, sizeof(exe_path), "%s/build/%s/debug/out/dbgapp.exe", app_dir, msvc_target);
        snprintf(pdb_path, sizeof(pdb_path), "%s/build/%s/debug/out/dbgapp.pdb", app_dir, msvc_target);
        TEST_ASSERT_TRUE(cli_file_exists(exe_path));
        TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(pdb_path), "MSVC debug exe must emit dbgapp.pdb");

        /* PE binary must embed deterministic basename 'dbgapp.pdb' and NEVER leak '.ae_stage' or host paths */
        size_t elen = 0u;
        uint8_t *ebytes = cli_read_file_bytes(a, exe_path, &elen);
        TEST_ASSERT_NOT_NULL(ebytes);
        TEST_ASSERT_TRUE_MESSAGE(bytes_contain_str(ebytes, elen, "dbgapp.pdb"), "PE missing RSDS pdb basename");
        TEST_ASSERT_FALSE_MESSAGE(bytes_contain_str(ebytes, elen, ".ae_stage"), "PE leaked .ae_stage path");
        size_t plen = 0u;
        uint8_t *pbytes = cli_read_file_bytes(a, pdb_path, &plen);
        TEST_ASSERT_NOT_NULL(pbytes);
        TEST_ASSERT_TRUE_MESSAGE(
            bytes_contain_str(pbytes, plen, "src\\main.ae") || bytes_contain_str(pbytes, plen, "src/main.ae"),
            "PDB missing canonical virtual source path"
        );
        TEST_ASSERT_FALSE_MESSAGE(
            bytes_contain_str(pbytes, plen, "dbgapp\\src\\main.ae") ||
                bytes_contain_str(pbytes, plen, "dbgapp/src/main.ae"),
            "PDB must not leak host source file path"
        );

        /* Deleting .pdb must trigger link cache miss and regenerate .pdb */
        cli_remove_file_if_exists(pdb_path);
        TEST_ASSERT_FALSE(cli_file_exists(pdb_path));
        const char *argv_bld[] = {
            "ae", "build", "-p", app_dir,
            "--target", msvc_target,
            "--mode", "debug",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture cbld = run_cli(a, 10, argv_bld, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cbld.rc, cbld.err_text);
        TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(pdb_path), "warm rebuild must restore deleted .pdb");

        /* Release build produces NO .pdb */
        const char *argv_mrel[] = {
            "ae", "build", "-p", app_dir,
            "--target", msvc_target,
            "--mode", "release",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture cmrel = run_cli(a, 10, argv_mrel, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cmrel.rc, cmrel.err_text);
        char rel_pdb[512];
        snprintf(rel_pdb, sizeof(rel_pdb), "%s/build/%s/release/out/dbgapp.pdb", app_dir, msvc_target);
        TEST_ASSERT_FALSE_MESSAGE(cli_file_exists(rel_pdb), "MSVC release must not emit .pdb");

        /* Test build emits test/dbgapp_test.pdb */
        const char *argv_tst[] = {
            "ae", "test", "-p", app_dir,
            "--target", msvc_target,
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture ctst = run_cli(a, 8, argv_tst, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, ctst.rc, ctst.err_text);
        char test_pdb[512];
        snprintf(test_pdb, sizeof(test_pdb), "%s/build/%s/debug/test/dbgapp_test.pdb", app_dir, msvc_target);
        TEST_ASSERT_TRUE_MESSAGE(cli_file_exists(test_pdb), "MSVC debug test must emit dbgapp_test.pdb");
    }
#endif

    ae_arena_destroy(a);
}

static void test_cli_cold_noinline_and_target_feature(void) {
    Arena *a = ae_arena_create();

    char ws[512], pdir[512], cfg[512], src[512];
    make_path(ws, sizeof(ws), g_test_root, "feat_hint_suite");
    make_path(pdir, sizeof(pdir), ws, "app");
    make_path(cfg, sizeof(cfg), pdir, "project.ae.toml");
    make_path(src, sizeof(src), pdir, "src/main.ae");

    write_text_file(cfg, "[build]\noutput = \"featapp\"\n[source]\ndir = \"src\"\n");
    write_text_file(
        src,
        "/// Slow helper with optimization hints.\n"
        "@public @export(\"slow_add\") @cold @noinline\n"
        "func slow_add(x: i32) cdecl: i32 {\n"
        "    return x + 10;\n"
        "}\n"
        "\n"
        "@public @export(\"query_avx2\")\n"
        "func query_avx2() cdecl: i32 {\n"
        "    if (@target_feature(\"avx2\")) {\n"
        "        return 1;\n"
        "    }\n"
        "    return 0;\n"
        "}\n"
        "\n"
        "@entry\n"
        "func main() {\n"
        "    if (slow_add(query_avx2()) < 10) {\n"
        "        trap(\"bad\");\n"
        "    }\n"
        "}\n"
    );

    /* 1. ae doc omits @cold and @noinline when querying dependency function signatures */
    {
        char consumer_dir[512];
        make_path(consumer_dir, sizeof(consumer_dir), ws, "feat_consumer");
        write_text_file(
            cli_path_join(a, consumer_dir, "project.ae.toml"),
            "[build]\noutput = \"consumer\"\n"
            "[dependency]\nselect = [{ key = \"featlib\", path = \"../app\" }]\n"
        );
        write_text_file(cli_path_join(a, consumer_dir, "src/main.ae"), "@entry func main() {}\n");

        char *real_home = cli_path_dirname(a, AE_CORE_LIB_DIR);
        const char *dargv[] = {"ae", "doc", "-p", consumer_dir, "featlib::slow_add"};
        CliRunCapture cd = run_cli(a, 5, dargv, ws, real_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cd.rc, cd.err_text);
        assert_contains(cd.out_text, "=== featlib::slow_add (func) ===\n", "ae doc header");
        assert_contains(cd.out_text, "func slow_add(x: i32) cdecl: i32;", "ae doc includes slow_add");
        TEST_ASSERT_NULL_MESSAGE(strstr(cd.out_text, "@cold"), "ae doc must omit @cold");
        TEST_ASSERT_NULL_MESSAGE(strstr(cd.out_text, "@noinline"), "ae doc must omit @noinline");
    }

    /* 2. Cross-compile linux-x86_64-musl with --cpu baseline vs --cpu x86-64-v3 --emit ir */
    {
        const char *b_base[] = {
            "ae", "build", "-p", pdir,
            "--target", "linux-x86_64-musl",
            "--mode", "release",
            "--cpu", "baseline",
            "--emit", "ir",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture c1 = run_cli(a, 14, b_base, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c1.rc, c1.err_text);

        char ll_path[512];
        snprintf(ll_path, sizeof(ll_path), "%s/build/linux-x86_64-musl/release/obj/featapp.ll", pdir);
        char *ll1 = read_stream_file(a, ll_path);
        TEST_ASSERT_NOT_NULL(ll1);
        assert_contains(ll1, "cold", "baseline IR includes cold attribute");
        assert_contains(ll1, "noinline", "baseline IR includes noinline attribute");
        assert_contains(ll1, "ret i32 0", "baseline query_avx2 returns 0");

        /* Switching to --cpu x86-64-v3 must invalidate cache and flip @target_feature("avx2") */
        const char *b_v3[] = {
            "ae", "build", "-p", pdir,
            "--target", "linux-x86_64-musl",
            "--mode", "release",
            "--cpu", "x86-64-v3",
            "--emit", "ir",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture c2 = run_cli(a, 14, b_v3, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, c2.rc, c2.err_text);

        char *ll2 = read_stream_file(a, ll_path);
        TEST_ASSERT_NOT_NULL(ll2);
        assert_contains(ll2, "ret i32 1", "x86-64-v3 query_avx2 returns 1");
        TEST_ASSERT_TRUE_MESSAGE(strcmp(ll1, ll2) != 0, "switching --cpu must regenerate IR with different feature mask");
    }

    /* 3. Host run with --cpu baseline succeeds cleanly */
    {
        const char *rargv[] = {
            "ae", "run", "-p", pdir,
            "--mode", "release",
            "--cpu", "baseline",
            "--core-dir", AE_CORE_LIB_DIR
        };
        CliRunCapture cr = run_cli(a, 10, rargv, ws, g_fake_home, NULL, false);
        TEST_ASSERT_EQUAL_INT_MESSAGE(0, cr.rc, cr.err_text);
    }

    ae_arena_destroy(a);
}

int main(void) {
    setvbuf(stdout, NULL, _IONBF, 0);
    setvbuf(stderr, NULL, _IONBF, 0);
    if (!init_cli_test_root()) {
        fprintf(stderr, "Failed to create test root\n");
        return 1;
    }
    snprintf(g_fake_exe, sizeof(g_fake_exe), "%s/bin/ae", AE_BUILD_ROOT_DIR);
    snprintf(g_fake_home, sizeof(g_fake_home), "%s/fake_home", g_test_root);

    UNITY_BEGIN();
    RUN_TEST(test_cli_args_parsing_and_validation);
    RUN_TEST(test_cli_env_and_version);
    RUN_TEST(test_cli_diagnostics_text_and_jsonl);
    RUN_TEST(test_cli_init);
    RUN_TEST(test_cli_fmt);
    RUN_TEST(test_cli_doc);
    RUN_TEST(test_cli_check_and_deploy_conflicts);
    RUN_TEST(test_cli_e2e_build_run_multi_project);
    RUN_TEST(test_cli_e2e_trap_debug_and_release);
    RUN_TEST(test_cli_e2e_library_modes_and_not_runnable);
    RUN_TEST(test_cli_e2e_dynamic_library_interop_and_gui);
    RUN_TEST(test_cli_e2e_cross_compile_matrix);
    RUN_TEST(test_cli_macos_sdk_and_rpath);
    RUN_TEST(test_cli_e2e_test_framework);
    RUN_TEST(test_cli_cpu_option);
    RUN_TEST(test_cli_link_version_musl_dylib_and_icf);
    RUN_TEST(test_cli_test_streaming_timing_and_timeout_reset);
    RUN_TEST(test_cli_incremental_cache_and_invalidation);
    RUN_TEST(test_cli_debug_info_and_msvc_pdb);
    RUN_TEST(test_cli_cold_noinline_and_target_feature);
    RUN_TEST(test_cli_clean);
    int res = UNITY_END();

    (void)cli_remove_dir_recursive(g_test_root);
    return res;
}
