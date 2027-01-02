#include "cli_internal.h"

#include <stdio.h>
#include <string.h>

static bool parse_subcommand_name(const char *s, CliCommand *out) {
    if (strcmp(s, "init") == 0) { *out = CLI_CMD_INIT; return true; }
    if (strcmp(s, "fmt") == 0) { *out = CLI_CMD_FMT; return true; }
    if (strcmp(s, "doc") == 0) { *out = CLI_CMD_DOC; return true; }
    if (strcmp(s, "check") == 0) { *out = CLI_CMD_CHECK; return true; }
    if (strcmp(s, "build") == 0) { *out = CLI_CMD_BUILD; return true; }
    if (strcmp(s, "run") == 0) { *out = CLI_CMD_RUN; return true; }
    if (strcmp(s, "test") == 0) { *out = CLI_CMD_TEST; return true; }
    if (strcmp(s, "clean") == 0) { *out = CLI_CMD_CLEAN; return true; }
    if (strcmp(s, "version") == 0) { *out = CLI_CMD_VERSION; return true; }
    if (strcmp(s, "help") == 0) { *out = CLI_CMD_HELP; return true; }
    return false;
}

static bool parse_u64_decimal(const char *s, uint64_t *out) {
    if (s == NULL || s[0] == '\0') return false;
    uint64_t acc = 0;
    for (const char *p = s; *p != '\0'; ++p) {
        if (*p < '0' || *p > '9') return false;
        uint64_t d = (uint64_t)(*p - '0');
        if (acc > (UINT64_MAX - d) / 10u) return false;
        acc = acc * 10u + d;
    }
    *out = acc;
    return true;
}

static bool parse_emit_list(const char *val, IrEmitFlags *io_flags, char *err_buf, size_t err_buf_sz) {
    if (val == NULL || val[0] == '\0') {
        snprintf(err_buf, err_buf_sz, "--emit requires a non-empty comma-separated list (ir,bc,obj,asm)");
        return false;
    }
    const char *p = val;
    for (;;) {
        const char *comma = strchr(p, ',');
        size_t len = (comma != NULL) ? (size_t)(comma - p) : strlen(p);
        if (len == 0) {
            snprintf(err_buf, err_buf_sz, "empty item in --emit list '%s'", val);
            return false;
        }
        if (len == 2 && memcmp(p, "ir", 2) == 0) {
            *io_flags |= IR_EMIT_LLVM_IR;
        } else if (len == 2 && memcmp(p, "bc", 2) == 0) {
            *io_flags |= IR_EMIT_BITCODE;
        } else if (len == 3 && memcmp(p, "obj", 3) == 0) {
            *io_flags |= IR_EMIT_OBJECT;
        } else if (len == 3 && memcmp(p, "asm", 3) == 0) {
            *io_flags |= IR_EMIT_ASSEMBLY;
        } else {
            snprintf(err_buf, err_buf_sz, "unknown --emit kind '%.*s' (expected ir, bc, obj, or asm)", (int)len, p);
            return false;
        }
        if (comma == NULL) break;
        p = comma + 1;
    }
    return true;
}

static bool match_opt_with_value(
    const char *arg,
    const char *long_name,
    const char *short_name,
    int argc,
    const char *const *argv,
    int *io_idx,
    const char **out_val,
    bool *out_missing_val
) {
    *out_val = NULL;
    *out_missing_val = false;

    if (short_name != NULL && strcmp(arg, short_name) == 0) {
        if (*io_idx + 1 >= argc) {
            *out_missing_val = true;
            return true;
        }
        *io_idx += 1;
        *out_val = argv[*io_idx];
        return true;
    }

    size_t nlen = strlen(long_name);
    if (strcmp(arg, long_name) == 0) {
        if (*io_idx + 1 >= argc) {
            *out_missing_val = true;
            return true;
        }
        *io_idx += 1;
        *out_val = argv[*io_idx];
        return true;
    }
    if (strncmp(arg, long_name, nlen) == 0 && arg[nlen] == '=') {
        *out_val = arg + nlen + 1;
        return true;
    }
    return false;
}

bool cli_parse_args(
    int argc,
    const char *const *argv,
    CliOptions *out_opts,
    char *err_buf,
    size_t err_buf_sz
) {
    memset(out_opts, 0, sizeof(*out_opts));
    out_opts->mode = PROJECT_BUILD_MODE_DEBUG;
    out_opts->debug_info = IR_DEBUG_INFO_DEFAULT;
    out_opts->diag_format = CLI_DIAG_FORMAT_TEXT;
    out_opts->color_mode = CLI_COLOR_AUTO;
    out_opts->test_jobs = 1u;
    out_opts->test_timeout_ms = 0u;

    if (argc <= 1) {
        snprintf(err_buf, err_buf_sz, "missing subcommand; run 'ae help' for usage");
        return false;
    }

    const char *first = argv[1];
    if (strcmp(first, "-h") == 0 || strcmp(first, "--help") == 0) {
        if (argc > 2) {
            snprintf(err_buf, err_buf_sz, "unexpected argument '%s' after '%s'", argv[2], first);
            return false;
        }
        out_opts->command = CLI_CMD_HELP;
        out_opts->help_target = CLI_CMD_NONE;
        return true;
    }
    if (strcmp(first, "--version") == 0) {
        if (argc > 2) {
            snprintf(err_buf, err_buf_sz, "unexpected argument '%s' after '--version'", argv[2]);
            return false;
        }
        out_opts->command = CLI_CMD_VERSION;
        return true;
    }

    CliCommand cmd = CLI_CMD_NONE;
    if (!parse_subcommand_name(first, &cmd)) {
        snprintf(err_buf, err_buf_sz, "unknown subcommand '%s'; run 'ae help' for usage", first);
        return false;
    }
    out_opts->command = cmd;

    bool seen_project = false;
    bool seen_mode = false;
    bool seen_debug_info = false;
    bool seen_target = false;
    bool seen_cpu = false;
    bool seen_static = false;
    bool seen_core = false;
    bool seen_runtime = false;
    bool seen_sysroot = false;
    bool seen_repo = false;
    bool seen_diag_fmt = false;
    bool seen_color = false;
    bool seen_help_sub = false;
    bool seen_filter = false;
    bool seen_list = false;
    bool seen_isolate = false;
    bool seen_nocapture = false;
    bool seen_jobs = false;
    bool seen_timeout = false;
    bool seen_init_path = false;
    bool seen_init_name = false;
    bool seen_init_lib = false;
    bool seen_fmt_check = false;
    bool seen_fmt_stdin = false;

    for (int i = 2; i < argc; ++i) {
        const char *arg = argv[i];

        if (strcmp(arg, "--") == 0) {
            if (cmd != CLI_CMD_RUN) {
                if (i + 1 < argc) {
                    snprintf(err_buf, err_buf_sz, "passthrough arguments after '--' are only allowed for 'ae run'");
                    return false;
                }
                break;
            }
            out_opts->run_args = (i + 1 < argc) ? &argv[i + 1] : NULL;
            out_opts->run_arg_count = (i + 1 < argc) ? (size_t)(argc - (i + 1)) : 0u;
            break;
        }

        if (strcmp(arg, "-h") == 0 || strcmp(arg, "--help") == 0) {
            out_opts->help_target = (cmd == CLI_CMD_HELP) ? CLI_CMD_NONE : cmd;
            out_opts->command = CLI_CMD_HELP;
            return true;
        }

        if (cmd == CLI_CMD_HELP && arg[0] != '-') {
            if (seen_help_sub) {
                snprintf(err_buf, err_buf_sz, "unexpected extra argument '%s' for 'ae help'", arg);
                return false;
            }
            CliCommand target_cmd = CLI_CMD_NONE;
            if (!parse_subcommand_name(arg, &target_cmd)) {
                snprintf(err_buf, err_buf_sz, "unknown subcommand '%s' in 'ae help'", arg);
                return false;
            }
            out_opts->help_target = target_cmd;
            seen_help_sub = true;
            continue;
        }

        if (cmd == CLI_CMD_INIT && arg[0] != '-') {
            if (arg[0] == '\0') {
                snprintf(err_buf, err_buf_sz, "directory path for 'ae init' must not be empty");
                return false;
            }
            if (seen_init_path) {
                snprintf(err_buf, err_buf_sz, "unexpected extra positional argument '%s' for 'ae init'", arg);
                return false;
            }
            out_opts->init_path = arg;
            seen_init_path = true;
            continue;
        }

        if (cmd == CLI_CMD_FMT && arg[0] != '-') {
            if (arg[0] == '\0') {
                snprintf(err_buf, err_buf_sz, "path argument for 'ae fmt' must not be empty");
                return false;
            }
            if (out_opts->fmt_path_count >= sizeof(out_opts->fmt_paths) / sizeof(out_opts->fmt_paths[0])) {
                snprintf(err_buf, err_buf_sz, "too many path arguments for 'ae fmt' (max 256)");
                return false;
            }
            out_opts->fmt_paths[out_opts->fmt_path_count++] = arg;
            continue;
        }

        if (cmd == CLI_CMD_DOC && arg[0] != '-') {
            if (arg[0] == '\0') {
                snprintf(err_buf, err_buf_sz, "query target for 'ae doc' must not be empty");
                return false;
            }
            if (out_opts->doc_query_count >= sizeof(out_opts->doc_queries) / sizeof(out_opts->doc_queries[0])) {
                snprintf(err_buf, err_buf_sz, "too many query targets for 'ae doc' (max 256)");
                return false;
            }
            out_opts->doc_queries[out_opts->doc_query_count++] = arg;
            continue;
        }

        const char *val = NULL;
        bool missing = false;

        if (strcmp(arg, "--check") == 0) {
            if (cmd == CLI_CMD_FMT) {
                if (seen_fmt_check) {
                    snprintf(err_buf, err_buf_sz, "duplicate option '--check'");
                    return false;
                }
                seen_fmt_check = true;
                out_opts->fmt_check = true;
                continue;
            }
            snprintf(err_buf, err_buf_sz, "option '--check' is only valid for 'fmt'");
            return false;
        }

        if (strcmp(arg, "--stdin") == 0) {
            if (cmd != CLI_CMD_FMT) {
                snprintf(err_buf, err_buf_sz, "option '--stdin' is only valid for 'fmt'");
                return false;
            }
            if (seen_fmt_stdin) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--stdin'");
                return false;
            }
            seen_fmt_stdin = true;
            out_opts->fmt_stdin = true;
            continue;
        }

        if (strcmp(arg, "--lib") == 0) {
            if (cmd != CLI_CMD_INIT) {
                snprintf(err_buf, err_buf_sz, "option '--lib' is only valid for 'init'");
                return false;
            }
            if (seen_init_lib) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--lib'");
                return false;
            }
            seen_init_lib = true;
            out_opts->init_lib = true;
            continue;
        }

        if (match_opt_with_value(arg, "--name", NULL, argc, argv, &i, &val, &missing)) {
            if (cmd != CLI_CMD_INIT) {
                snprintf(err_buf, err_buf_sz, "option '--name' is only valid for 'init'");
                return false;
            }
            if (missing || val[0] == '\0') {
                snprintf(err_buf, err_buf_sz, "option '--name' requires a non-empty project name");
                return false;
            }
            if (seen_init_name) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--name'");
                return false;
            }
            seen_init_name = true;
            out_opts->init_name = val;
            continue;
        }

        if (match_opt_with_value(arg, "--project", "-p", argc, argv, &i, &val, &missing)) {
            if (cmd != CLI_CMD_CHECK && cmd != CLI_CMD_BUILD && cmd != CLI_CMD_RUN &&
                cmd != CLI_CMD_TEST && cmd != CLI_CMD_CLEAN && cmd != CLI_CMD_DOC) {
                snprintf(err_buf, err_buf_sz, "option '--project' is not valid for this subcommand");
                return false;
            }
            if (missing || val[0] == '\0') {
                snprintf(err_buf, err_buf_sz, "option '--project' requires a non-empty path");
                return false;
            }
            if (seen_project) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--project'");
                return false;
            }
            seen_project = true;
            out_opts->project_path = val;
            continue;
        }

        if (match_opt_with_value(arg, "--mode", NULL, argc, argv, &i, &val, &missing)) {
            if (cmd != CLI_CMD_CHECK && cmd != CLI_CMD_BUILD && cmd != CLI_CMD_RUN &&
                cmd != CLI_CMD_TEST && cmd != CLI_CMD_DOC) {
                snprintf(err_buf, err_buf_sz, "option '--mode' is not valid for this subcommand");
                return false;
            }
            if (missing) {
                snprintf(err_buf, err_buf_sz, "option '--mode' requires a value ('debug' or 'release')");
                return false;
            }
            if (seen_mode) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--mode'");
                return false;
            }
            if (strcmp(val, "debug") == 0) {
                out_opts->mode = PROJECT_BUILD_MODE_DEBUG;
            } else if (strcmp(val, "release") == 0) {
                out_opts->mode = PROJECT_BUILD_MODE_RELEASE;
            } else {
                snprintf(err_buf, err_buf_sz, "invalid --mode '%s' (expected 'debug' or 'release')", val);
                return false;
            }
            seen_mode = true;
            continue;
        }

        if (match_opt_with_value(arg, "--debug-info", NULL, argc, argv, &i, &val, &missing)) {
            if (cmd != CLI_CMD_CHECK && cmd != CLI_CMD_BUILD && cmd != CLI_CMD_RUN &&
                cmd != CLI_CMD_TEST) {
                snprintf(err_buf, err_buf_sz, "option '--debug-info' is not valid for this subcommand");
                return false;
            }
            if (missing) {
                snprintf(err_buf, err_buf_sz, "option '--debug-info' requires 'none', 'line-tables', or 'full'");
                return false;
            }
            if (seen_debug_info) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--debug-info'");
                return false;
            }
            if (strcmp(val, "none") == 0) {
                out_opts->debug_info = IR_DEBUG_INFO_NONE;
            } else if (strcmp(val, "line-tables") == 0) {
                out_opts->debug_info = IR_DEBUG_INFO_LINE_TABLES;
            } else if (strcmp(val, "full") == 0) {
                out_opts->debug_info = IR_DEBUG_INFO_FULL;
            } else {
                snprintf(err_buf, err_buf_sz, "invalid --debug-info '%s' (expected 'none', 'line-tables', or 'full')", val);
                return false;
            }
            seen_debug_info = true;
            continue;
        }

        if (match_opt_with_value(arg, "--target", NULL, argc, argv, &i, &val, &missing)) {
            if (cmd != CLI_CMD_CHECK && cmd != CLI_CMD_BUILD && cmd != CLI_CMD_RUN &&
                cmd != CLI_CMD_TEST && cmd != CLI_CMD_DOC) {
                snprintf(err_buf, err_buf_sz, "option '--target' is not valid for this subcommand");
                return false;
            }
            if (missing || val[0] == '\0') {
                snprintf(err_buf, err_buf_sz, "option '--target' requires a target triple");
                return false;
            }
            if (seen_target) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--target'");
                return false;
            }
            seen_target = true;
            out_opts->target_str = val;
            continue;
        }

        if (match_opt_with_value(arg, "--cpu", NULL, argc, argv, &i, &val, &missing)) {
            if (cmd != CLI_CMD_CHECK && cmd != CLI_CMD_BUILD && cmd != CLI_CMD_RUN &&
                cmd != CLI_CMD_TEST) {
                snprintf(err_buf, err_buf_sz, "option '--cpu' is not valid for this subcommand");
                return false;
            }
            if (missing || val[0] == '\0') {
                snprintf(err_buf, err_buf_sz, "option '--cpu' requires a non-empty CPU profile");
                return false;
            }
            if (seen_cpu) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--cpu'");
                return false;
            }
            seen_cpu = true;
            out_opts->cpu_str = val;
            continue;
        }

        if (match_opt_with_value(arg, "--filter", NULL, argc, argv, &i, &val, &missing)) {
            if (cmd != CLI_CMD_TEST) {
                snprintf(err_buf, err_buf_sz, "option '--filter' is only valid for 'test'");
                return false;
            }
            if (missing || val[0] == '\0') {
                snprintf(err_buf, err_buf_sz, "option '--filter' requires a non-empty substring");
                return false;
            }
            if (seen_filter) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--filter'");
                return false;
            }
            seen_filter = true;
            out_opts->test_filter = val;
            continue;
        }

        if (strcmp(arg, "--list") == 0) {
            if (cmd != CLI_CMD_TEST) {
                snprintf(err_buf, err_buf_sz, "option '--list' is only valid for 'test'");
                return false;
            }
            if (seen_list) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--list'");
                return false;
            }
            seen_list = true;
            out_opts->test_list = true;
            continue;
        }

        if (strcmp(arg, "--isolate") == 0) {
            if (cmd != CLI_CMD_TEST) {
                snprintf(err_buf, err_buf_sz, "option '--isolate' is only valid for 'test'");
                return false;
            }
            if (seen_isolate) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--isolate'");
                return false;
            }
            seen_isolate = true;
            out_opts->test_isolate = true;
            continue;
        }

        if (strcmp(arg, "--nocapture") == 0) {
            if (cmd != CLI_CMD_TEST) {
                snprintf(err_buf, err_buf_sz, "option '--nocapture' is only valid for 'test'");
                return false;
            }
            if (seen_nocapture) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--nocapture'");
                return false;
            }
            seen_nocapture = true;
            out_opts->test_nocapture = true;
            continue;
        }

        if (match_opt_with_value(arg, "--jobs", "-j", argc, argv, &i, &val, &missing)) {
            if (cmd != CLI_CMD_TEST) {
                snprintf(err_buf, err_buf_sz, "option '--jobs' is only valid for 'test'");
                return false;
            }
            if (missing) {
                snprintf(err_buf, err_buf_sz, "option '--jobs' requires a positive integer");
                return false;
            }
            if (seen_jobs) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--jobs'");
                return false;
            }
            uint64_t jv = 0;
            if (!parse_u64_decimal(val, &jv) || jv == 0u || jv > 256u) {
                snprintf(err_buf, err_buf_sz, "invalid --jobs '%s' (expected integer in 1..256)", val);
                return false;
            }
            seen_jobs = true;
            out_opts->test_jobs = (uint32_t)jv;
            continue;
        }

        if (match_opt_with_value(arg, "--timeout", NULL, argc, argv, &i, &val, &missing)) {
            if (cmd != CLI_CMD_TEST) {
                snprintf(err_buf, err_buf_sz, "option '--timeout' is only valid for 'test'");
                return false;
            }
            if (missing) {
                snprintf(err_buf, err_buf_sz, "option '--timeout' requires a non-negative millisecond value");
                return false;
            }
            if (seen_timeout) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--timeout'");
                return false;
            }
            uint64_t tv = 0;
            if (!parse_u64_decimal(val, &tv) || tv > 86400000u) {
                snprintf(err_buf, err_buf_sz, "invalid --timeout '%s' (expected milliseconds in 0..86400000)", val);
                return false;
            }
            seen_timeout = true;
            out_opts->test_timeout_ms = tv;
            continue;
        }

        if (strcmp(arg, "--static") == 0) {
            if (cmd != CLI_CMD_CHECK && cmd != CLI_CMD_BUILD) {
                snprintf(err_buf, err_buf_sz, "option '--static' is only valid for 'check' and 'build'");
                return false;
            }
            if (seen_static) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--static'");
                return false;
            }
            seen_static = true;
            out_opts->emit_static_lib = true;
            continue;
        }

        if (match_opt_with_value(arg, "--emit", NULL, argc, argv, &i, &val, &missing)) {
            if (cmd != CLI_CMD_BUILD) {
                snprintf(err_buf, err_buf_sz, "option '--emit' is only valid for 'build'");
                return false;
            }
            if (missing) {
                snprintf(err_buf, err_buf_sz, "option '--emit' requires a value (ir,bc,obj,asm)");
                return false;
            }
            if (!parse_emit_list(val, &out_opts->emit_flags, err_buf, err_buf_sz)) {
                return false;
            }
            continue;
        }

        if (match_opt_with_value(arg, "--core-dir", NULL, argc, argv, &i, &val, &missing)) {
            if (cmd != CLI_CMD_CHECK && cmd != CLI_CMD_BUILD && cmd != CLI_CMD_RUN &&
                cmd != CLI_CMD_TEST && cmd != CLI_CMD_VERSION) {
                snprintf(err_buf, err_buf_sz, "option '--core-dir' is not valid for this subcommand");
                return false;
            }
            if (missing || val[0] == '\0') {
                snprintf(err_buf, err_buf_sz, "option '--core-dir' requires a non-empty path");
                return false;
            }
            if (seen_core) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--core-dir'");
                return false;
            }
            seen_core = true;
            out_opts->core_dir = val;
            continue;
        }

        if (match_opt_with_value(arg, "--runtime-dir", NULL, argc, argv, &i, &val, &missing)) {
            if (cmd != CLI_CMD_CHECK && cmd != CLI_CMD_BUILD && cmd != CLI_CMD_RUN &&
                cmd != CLI_CMD_TEST && cmd != CLI_CMD_VERSION) {
                snprintf(err_buf, err_buf_sz, "option '--runtime-dir' is not valid for this subcommand");
                return false;
            }
            if (missing || val[0] == '\0') {
                snprintf(err_buf, err_buf_sz, "option '--runtime-dir' requires a non-empty path");
                return false;
            }
            if (seen_runtime) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--runtime-dir'");
                return false;
            }
            seen_runtime = true;
            out_opts->runtime_dir = val;
            continue;
        }

        if (match_opt_with_value(arg, "--sysroot-dir", NULL, argc, argv, &i, &val, &missing)) {
            if (cmd != CLI_CMD_CHECK && cmd != CLI_CMD_BUILD && cmd != CLI_CMD_RUN &&
                cmd != CLI_CMD_TEST && cmd != CLI_CMD_VERSION) {
                snprintf(err_buf, err_buf_sz, "option '--sysroot-dir' is not valid for this subcommand");
                return false;
            }
            if (missing || val[0] == '\0') {
                snprintf(err_buf, err_buf_sz, "option '--sysroot-dir' requires a non-empty path");
                return false;
            }
            if (seen_sysroot) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--sysroot-dir'");
                return false;
            }
            seen_sysroot = true;
            out_opts->sysroot_dir = val;
            continue;
        }

        if (match_opt_with_value(arg, "--repo-dir", NULL, argc, argv, &i, &val, &missing)) {
            if (cmd != CLI_CMD_CHECK && cmd != CLI_CMD_BUILD && cmd != CLI_CMD_RUN &&
                cmd != CLI_CMD_TEST && cmd != CLI_CMD_VERSION) {
                snprintf(err_buf, err_buf_sz, "option '--repo-dir' is not valid for this subcommand");
                return false;
            }
            if (missing || val[0] == '\0') {
                snprintf(err_buf, err_buf_sz, "option '--repo-dir' requires a non-empty path");
                return false;
            }
            if (seen_repo) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--repo-dir'");
                return false;
            }
            seen_repo = true;
            out_opts->repo_dir = val;
            continue;
        }

        if (match_opt_with_value(arg, "--diag-format", NULL, argc, argv, &i, &val, &missing)) {
            if (cmd == CLI_CMD_DOC) {
                snprintf(err_buf, err_buf_sz, "option '--diag-format' is not valid for 'doc'");
                return false;
            }
            if (missing) {
                snprintf(err_buf, err_buf_sz, "option '--diag-format' requires 'text' or 'jsonl'");
                return false;
            }
            if (seen_diag_fmt) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--diag-format'");
                return false;
            }
            if (strcmp(val, "text") == 0) {
                out_opts->diag_format = CLI_DIAG_FORMAT_TEXT;
            } else if (strcmp(val, "jsonl") == 0) {
                out_opts->diag_format = CLI_DIAG_FORMAT_JSONL;
            } else {
                snprintf(err_buf, err_buf_sz, "invalid --diag-format '%s' (expected 'text' or 'jsonl')", val);
                return false;
            }
            seen_diag_fmt = true;
            continue;
        }

        if (match_opt_with_value(arg, "--color", NULL, argc, argv, &i, &val, &missing)) {
            if (cmd == CLI_CMD_DOC) {
                snprintf(err_buf, err_buf_sz, "option '--color' is not valid for 'doc'");
                return false;
            }
            if (missing) {
                snprintf(err_buf, err_buf_sz, "option '--color' requires 'auto', 'always', or 'never'");
                return false;
            }
            if (seen_color) {
                snprintf(err_buf, err_buf_sz, "duplicate option '--color'");
                return false;
            }
            if (strcmp(val, "auto") == 0) {
                out_opts->color_mode = CLI_COLOR_AUTO;
            } else if (strcmp(val, "always") == 0) {
                out_opts->color_mode = CLI_COLOR_ALWAYS;
            } else if (strcmp(val, "never") == 0) {
                out_opts->color_mode = CLI_COLOR_NEVER;
            } else {
                snprintf(err_buf, err_buf_sz, "invalid --color '%s' (expected 'auto', 'always', or 'never')", val);
                return false;
            }
            seen_color = true;
            continue;
        }

        if (arg[0] == '-') {
            snprintf(err_buf, err_buf_sz, "unknown option '%s'", arg);
        } else {
            snprintf(err_buf, err_buf_sz, "unexpected positional argument '%s'", arg);
        }
        return false;
    }

    if (cmd == CLI_CMD_FMT && out_opts->fmt_stdin) {
        if (out_opts->fmt_path_count > 0u) {
            snprintf(err_buf, err_buf_sz, "option '--stdin' cannot be combined with path arguments");
            return false;
        }
        if (out_opts->fmt_check) {
            snprintf(err_buf, err_buf_sz, "option '--stdin' cannot be combined with '--check'");
            return false;
        }
    }

    return true;
}

void cli_print_help(FILE *out, CliCommand cmd) {
    switch (cmd) {
    case CLI_CMD_INIT:
        fprintf(out,
                "Usage: ae init [path] [options]\n\n"
                "Initialize a new aelang project scaffold (project.ae.toml, src/, test/).\n\n"
                "Arguments:\n"
                "  [path]                          Target project directory (default: .)\n\n"
                "Options:\n"
                "  --lib                           Generate a library template (src/lib.ae, no @entry)\n"
                "  --name <name>                   Set project name and build.output (default: derived from directory)\n"
                "  --diag-format <text|jsonl>      Diagnostic format (default: text)\n"
                "  --color <auto|always|never>     ANSI color mode for text diagnostics (default: auto)\n"
                "  -h, --help                      Show this help\n");
        break;
    case CLI_CMD_FMT:
        fprintf(out,
                "Usage: ae fmt [paths...] [options]\n\n"
                "Format aelang source files according to the canonical style.\n\n"
                "Arguments:\n"
                "  [paths...]                      Files or directories to format (default: current project)\n\n"
                "Options:\n"
                "  --check                         Check formatting without modifying files (exit 1 if changes needed)\n"
                "  --stdin                         Read source from stdin and write formatted output to stdout\n"
                "  --diag-format <text|jsonl>      Diagnostic format (default: text)\n"
                "  --color <auto|always|never>     ANSI color mode for text diagnostics (default: auto)\n"
                "  -h, --help                      Show this help\n");
        break;
    case CLI_CMD_DOC:
        fprintf(out,
                "Usage: ae doc [targets...] [options]\n\n"
                "Query and print public API documentation for core and project dependencies.\n\n"
                "Arguments:\n"
                "  [targets...]                    One or more paths to query (default: root scope)\n\n"
                "Options:\n"
                "  -p, --project <path>            Project directory or project.ae.toml (default: .)\n"
                "  --target <os>-<arch>-<abi>      Target triple for conditional selection (default: host)\n"
                "  --mode <debug|release>          Build mode for conditional selection (default: debug)\n"
                "  -h, --help                      Show this help\n");
        break;
    case CLI_CMD_CHECK:
        fprintf(out,
                "Usage: ae check [options]\n\n"
                "Validate project configuration, syntax, semantics, and deployment conflicts without writing outputs.\n\n"
                "Options:\n"
                "  -p, --project <path>            Project directory or project.ae.toml (default: .)\n"
                "  --mode <debug|release>          Build mode (default: debug)\n"
                "  --debug-info <none|line-tables|full>\n"
                "                                  Debug info level (default: full in debug, none in release)\n"
                "  --target <os>-<arch>-<abi>      Target triple (default: host)\n"
                "  --cpu <profile>                 Target CPU profile: baseline, native, or LLVM CPU name (default: baseline)\n"
                "  --static                        Check non-entry project as static library\n"
                "  --core-dir <path>               Override core library directory\n"
                "  --runtime-dir <path>            Override runtime library directory\n"
                "  --sysroot-dir <path>            Override target sysroot directory\n"
                "  --repo-dir <path>               Override project repository root directory\n"
                "  --diag-format <text|jsonl>      Diagnostic format (default: text)\n"
                "  --color <auto|always|never>     ANSI color mode for text diagnostics (default: auto)\n"
                "  -h, --help                      Show this help\n");
        break;
    case CLI_CMD_BUILD:
        fprintf(out,
                "Usage: ae build [options]\n\n"
                "Compile, archive/link, and deploy the entry project.\n\n"
                "Options:\n"
                "  -p, --project <path>            Project directory or project.ae.toml (default: .)\n"
                "  --mode <debug|release>          Build mode (default: debug)\n"
                "  --debug-info <none|line-tables|full>\n"
                "                                  Debug info level (default: full in debug, none in release)\n"
                "  --target <os>-<arch>-<abi>      Target triple (default: host)\n"
                "  --cpu <profile>                 Target CPU profile: baseline, native, or LLVM CPU name (default: baseline)\n"
                "  --static                        Build non-entry project as static library\n"
                "  --emit <ir,bc,obj,asm>          Emit extra debug artifacts into obj/\n"
                "  --core-dir <path>               Override core library directory\n"
                "  --runtime-dir <path>            Override runtime library directory\n"
                "  --sysroot-dir <path>            Override target sysroot directory\n"
                "  --repo-dir <path>               Override project repository root directory\n"
                "  --diag-format <text|jsonl>      Diagnostic format (default: text)\n"
                "  --color <auto|always|never>     ANSI color mode for text diagnostics (default: auto)\n"
                "  -h, --help                      Show this help\n");
        break;
    case CLI_CMD_RUN:
        fprintf(out,
                "Usage: ae run [options] [-- <args>...]\n\n"
                "Build and run an executable entry project on the host platform.\n\n"
                "Options:\n"
                "  -p, --project <path>            Project directory or project.ae.toml (default: .)\n"
                "  --mode <debug|release>          Build mode (default: debug)\n"
                "  --debug-info <none|line-tables|full>\n"
                "                                  Debug info level (default: full in debug, none in release)\n"
                "  --target <os>-<arch>-<abi>      Host-compatible target triple (default: host)\n"
                "  --cpu <profile>                 Target CPU profile: baseline, native, or LLVM CPU name (default: baseline)\n"
                "  --core-dir <path>               Override core library directory\n"
                "  --runtime-dir <path>            Override runtime library directory\n"
                "  --sysroot-dir <path>            Override target sysroot directory\n"
                "  --repo-dir <path>               Override project repository root directory\n"
                "  --diag-format <text|jsonl>      Diagnostic format (default: text)\n"
                "  --color <auto|always|never>     ANSI color mode for text diagnostics (default: auto)\n"
                "  -h, --help                      Show this help\n");
        break;
    case CLI_CMD_TEST:
        fprintf(out,
                "Usage: ae test [options]\n\n"
                "Build and run @test functions in the entry project with subprocess isolation.\n\n"
                "Options:\n"
                "  -p, --project <path>            Project directory or project.ae.toml (default: .)\n"
                "  --mode <debug|release>          Build mode (default: debug)\n"
                "  --debug-info <none|line-tables|full>\n"
                "                                  Debug info level (default: full in debug, none in release)\n"
                "  --target <os>-<arch>-<abi>      Target triple (default: host)\n"
                "  --cpu <profile>                 Target CPU profile: baseline, native, or LLVM CPU name (default: baseline)\n"
                "  --filter <substr>               Only run tests whose qualified name contains <substr>\n"
                "  --list                          List matched tests without linking or executing\n"
                "  --isolate                       Run every normal test in its own isolated subprocess\n"
                "  --nocapture                     Print captured stdout/stderr even for passing tests\n"
                "  -j, --jobs <N>                  Maximum parallel test subprocesses (default: 1)\n"
                "  --timeout <ms>                  Per-subprocess timeout in milliseconds (default: 0 = none)\n"
                "  --core-dir <path>               Override core library directory\n"
                "  --runtime-dir <path>            Override runtime library directory\n"
                "  --sysroot-dir <path>            Override target sysroot directory\n"
                "  --repo-dir <path>               Override project repository root directory\n"
                "  --diag-format <text|jsonl>      Output and diagnostic format (default: text)\n"
                "  --color <auto|always|never>     ANSI color mode for text output (default: auto)\n"
                "  -h, --help                      Show this help\n");
        break;
    case CLI_CMD_CLEAN:
        fprintf(out,
                "Usage: ae clean [options]\n\n"
                "Remove the entry project's build output directory.\n\n"
                "Options:\n"
                "  -p, --project <path>            Project directory or project.ae.toml (default: .)\n"
                "  --diag-format <text|jsonl>      Diagnostic format (default: text)\n"
                "  --color <auto|always|never>     ANSI color mode for text diagnostics (default: auto)\n"
                "  -h, --help                      Show this help\n");
        break;
    case CLI_CMD_VERSION:
        fprintf(out,
                "Usage: ae version [options]\n\n"
                "Print toolchain version, default host target, and resolved AE_HOME/core/repo paths.\n\n"
                "Options:\n"
                "  --core-dir <path>               Override core library directory\n"
                "  --runtime-dir <path>            Override runtime library directory\n"
                "  --sysroot-dir <path>            Override target sysroot directory\n"
                "  --repo-dir <path>               Override project repository root directory\n"
                "  -h, --help                      Show this help\n");
        break;
    case CLI_CMD_NONE:
    case CLI_CMD_HELP:
    default:
        fprintf(out,
                "Usage: ae <subcommand> [options] [-- <args>...]\n\n"
                "aelang Toolchain (" AE_VERSION_STRING ")\n\n"
                "Subcommands:\n"
                "  init        Initialize a new aelang project scaffold\n"
                "  fmt         Format aelang source files according to canonical style\n"
                "  doc         Query and print public API docs for core and project dependencies\n"
                "  check       Validate configuration, syntax, semantics, and deployment conflicts\n"
                "  build       Compile, archive/link, and deploy project outputs\n"
                "  run         Build and execute an executable entry project\n"
                "  test        Build and run @test functions in the entry project\n"
                "  clean       Remove the entry project's build directory\n"
                "  version     Print version, host target, and resolved AE_HOME paths\n"
                "  help        Show help for ae or a subcommand\n\n"
                "Environment:\n"
                "  AE_HOME  Toolchain root directory (bin/, core/, runtime/, sysroot/, repo/)\n"
                "  NO_COLOR    Disable ANSI colors in text diagnostics when non-empty\n\n"
                "Run 'ae help <subcommand>' for subcommand options.\n");
        break;
    }
}
