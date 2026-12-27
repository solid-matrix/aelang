#include "cli_internal.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

static bool is_windows_reserved_stem(const char *name) {
    /* Compare prefix before first '.' case-insensitively against CON/PRN/AUX/NUL/COM1..9/LPT1..9 */
    const char *dot = strchr(name, '.');
    size_t len = (dot != NULL) ? (size_t)(dot - name) : strlen(name);
    if (len < 3u || len > 4u) return false;

    char up[5];
    for (size_t i = 0; i < len; ++i) {
        up[i] = (char)toupper((unsigned char)name[i]);
    }
    up[len] = '\0';

    if (len == 3u) {
        return strcmp(up, "CON") == 0 ||
               strcmp(up, "PRN") == 0 ||
               strcmp(up, "AUX") == 0 ||
               strcmp(up, "NUL") == 0;
    }
    if ((memcmp(up, "COM", 3) == 0 || memcmp(up, "LPT", 3) == 0) &&
        up[3] >= '1' && up[3] <= '9') {
        return true;
    }
    return false;
}

static bool is_valid_project_output_name(const char *name) {
    if (name == NULL || name[0] == '\0' || name[0] == '.') return false;
    size_t len = strlen(name);
    if (len > 128u) return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)name[i];
        bool ok = (c >= 'A' && c <= 'Z') ||
                  (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') ||
                  c == '.' || c == '_' || c == '-';
        if (!ok) return false;
    }
    if (is_windows_reserved_stem(name)) return false;
    return true;
}

static char *derive_name_from_dir(Arena *arena, const char *abs_dir, bool is_lib) {
    const char *fallback = is_lib ? "lib" : "app";
    if (abs_dir == NULL || abs_dir[0] == '\0') {
        return cli_arena_strdup(arena, fallback);
    }

    size_t len = strlen(abs_dir);
    while (len > 1u && (abs_dir[len - 1u] == '/' || abs_dir[len - 1u] == '\\')) {
        --len;
    }
    size_t start = len;
    while (start > 0u && abs_dir[start - 1u] != '/' && abs_dir[start - 1u] != '\\') {
        --start;
    }
    size_t seg_len = len - start;
    if (seg_len == 0u) {
        return cli_arena_strdup(arena, fallback);
    }
    /* Ignore Windows drive root like "C:" */
    if (seg_len == 2u && isalpha((unsigned char)abs_dir[start]) && abs_dir[start + 1u] == ':') {
        return cli_arena_strdup(arena, fallback);
    }

    char buf[129];
    size_t wi = 0u;
    bool has_alnum = false;
    for (size_t i = 0; i < seg_len && wi < 128u; ++i) {
        unsigned char c = (unsigned char)abs_dir[start + i];
        bool is_alnum = (c >= 'A' && c <= 'Z') ||
                        (c >= 'a' && c <= 'z') ||
                        (c >= '0' && c <= '9');
        if (is_alnum) {
            buf[wi++] = (char)c;
            has_alnum = true;
        } else if (c == '.' || c == '_' || c == '-') {
            if (wi == 0u && c == '.') continue;
            buf[wi++] = (char)c;
        } else {
            if (wi > 0u && buf[wi - 1u] == '_') continue;
            buf[wi++] = '_';
        }
    }
    while (wi > 0u && buf[wi - 1u] == '_') --wi;
    buf[wi] = '\0';

    const char *trimmed = buf;
    while (*trimmed == '.' || *trimmed == '_') ++trimmed;
    if (!has_alnum || !is_valid_project_output_name(trimmed)) {
        return cli_arena_strdup(arena, fallback);
    }
    return cli_arena_strdup(arena, trimmed);
}

static bool path_exists_any(const char *path) {
    return cli_file_exists(path) || cli_dir_exists(path);
}

int cli_run_init_cmd(
    Arena *arena,
    const CliOptions *opts,
    const CliEnv *env,
    const CliDiagContext *dctx
) {
    const char *cwd = (env->cwd != NULL && env->cwd[0] != '\0') ? env->cwd : ".";
    const char *raw_path = (opts->init_path != NULL && opts->init_path[0] != '\0') ? opts->init_path : ".";
    char *abs_dir = cli_path_normalize_abs(arena, cwd, raw_path);

    /* Validate explicit --name strictly against project build.output rules */
    char *proj_name = NULL;
    if (opts->init_name != NULL) {
        if (!is_valid_project_output_name(opts->init_name)) {
            char msg[320];
            snprintf(
                msg, sizeof(msg),
                "invalid --name '%s' (must use ASCII letters, digits, '.', '_', '-', not start with '.', and not be a reserved device name)",
                opts->init_name
            );
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
                CLI_ERROR_INVALID_ARGS, msg
            );
            return 1;
        }
        proj_name = cli_arena_strdup(arena, opts->init_name);
    } else {
        proj_name = derive_name_from_dir(arena, abs_dir, opts->init_lib);
    }

    /* Reject if target path exists as a non-directory file */
    if (cli_file_exists(abs_dir)) {
        char msg[512];
        snprintf(msg, sizeof(msg), "cannot initialize project: '%s' exists and is not a directory", abs_dir);
        cli_diag_emit_simple(
            dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
            CLI_ERROR_INIT_FAILED, msg
        );
        return 1;
    }

    const char *src_rel = opts->init_lib ? "src/lib.ae" : "src/main.ae";
    const char *test_rel = opts->init_lib ? "tests/lib_test.ae" : "tests/main_test.ae";

    char *cfg_path = cli_path_join(arena, abs_dir, "project.ae.toml");
    char *src_dir = cli_path_join(arena, abs_dir, "src");
    char *tests_dir = cli_path_join(arena, abs_dir, "tests");
    char *src_path = cli_path_join(arena, abs_dir, src_rel);
    char *test_path = cli_path_join(arena, abs_dir, test_rel);

    /* Pre-check ALL target paths before touching the disk (zero mutation on conflict) */
    if (cli_file_exists(src_dir)) {
        char msg[512];
        snprintf(msg, sizeof(msg), "cannot initialize project: '%s' exists and is not a directory", src_dir);
        cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_INIT_FAILED, msg);
        return 1;
    }
    if (cli_file_exists(tests_dir)) {
        char msg[512];
        snprintf(msg, sizeof(msg), "cannot initialize project: '%s' exists and is not a directory", tests_dir);
        cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_INIT_FAILED, msg);
        return 1;
    }

    const char *check_paths[3] = {cfg_path, src_path, test_path};
    const char *check_rels[3] = {"project.ae.toml", src_rel, test_rel};
    for (size_t i = 0; i < 3u; ++i) {
        if (path_exists_any(check_paths[i])) {
            char msg[512];
            snprintf(
                msg, sizeof(msg),
                "refusing to overwrite existing '%s' in '%s'",
                check_rels[i], abs_dir
            );
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
                CLI_ERROR_INIT_FAILED, msg
            );
            return 1;
        }
    }

    /* Create directories */
    if (!cli_mkdir_p(src_dir) || !cli_mkdir_p(tests_dir)) {
        char msg[512];
        snprintf(msg, sizeof(msg), "failed to create project directories under '%s'", abs_dir);
        cli_diag_emit_simple(
            dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
            CLI_ERROR_IO_FAILED, msg
        );
        return 1;
    }

    /* Format project.ae.toml */
    char toml_buf[1024];
    int toml_len = snprintf(
        toml_buf, sizeof(toml_buf),
        "[project]\n"
        "name = \"%s\"\n"
        "version = \"0.1.0\"\n"
        "\n"
        "[build]\n"
        "output = \"%s\"\n"
        "\n"
        "[dependencies]\n"
        "select = [\n"
        "    { key = \"testing\", repo = \"aelang/testing\", when = { test = true } },\n"
        "]\n"
        "\n"
        "[sources]\n"
        "dir = \"src\"\n"
        "\n"
        "[tests]\n"
        "dir = \"tests\"\n"
        "select = [{ files = \"**/*.ae\" }]\n",
        proj_name, proj_name
    );
    if (toml_len <= 0 || (size_t)toml_len >= sizeof(toml_buf)) {
        cli_diag_emit_simple(
            dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
            CLI_ERROR_IO_FAILED, "failed to format project.ae.toml"
        );
        return 1;
    }

    const char *src_content = opts->init_lib
        ? "@public\n"
          "func add(a: i32, b: i32): i32 {\n"
          "    return a + b;\n"
          "}\n"
        : "func add(a: i32, b: i32): i32 {\n"
          "    return a + b;\n"
          "}\n"
          "\n"
          "@entry\n"
          "func main() {\n"
          "    let sum = add(20_i32, 22_i32);\n"
          "    if (sum != 42_i32) {\n"
          "        trap(@location(\"unexpected sum\"));\n"
          "    }\n"
          "}\n";

    const char *test_content =
        "@test\n"
        "func test_add() {\n"
        "    testing::assert_eq$[i32](add(2_i32, 3_i32), 5_i32, @location());\n"
        "}\n";

    if (!cli_write_file_bytes(cfg_path, (const uint8_t *)toml_buf, (size_t)toml_len) ||
        !cli_write_file_bytes(src_path, (const uint8_t *)src_content, strlen(src_content)) ||
        !cli_write_file_bytes(test_path, (const uint8_t *)test_content, strlen(test_content))) {
        char msg[512];
        snprintf(msg, sizeof(msg), "failed to write template files under '%s'", abs_dir);
        cli_diag_emit_simple(
            dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
            CLI_ERROR_IO_FAILED, msg
        );
        return 1;
    }

    FILE *out = (env->out_stream != NULL) ? env->out_stream : stdout;
    fprintf(
        out,
        "Initialized aelang %s '%s' in %s\n"
        "  project.ae.toml\n"
        "  %s\n"
        "  %s\n",
        opts->init_lib ? "library" : "application",
        proj_name,
        abs_dir,
        src_rel,
        test_rel
    );
    return 0;
}
