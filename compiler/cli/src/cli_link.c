#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#endif

#include "cli_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

const char *cli_obj_extension(ProjectTarget target) {
    if (target.os == PROJECT_OS_WINDOWS && target.abi == PROJECT_ABI_MSVC) {
        return ".obj";
    }
    return ".o";
}

const char *cli_static_lib_prefix(ProjectTarget target) {
    if (target.os == PROJECT_OS_WINDOWS && target.abi == PROJECT_ABI_MSVC) {
        return "";
    }
    return "lib";
}

const char *cli_static_lib_suffix(ProjectTarget target) {
    if (target.os == PROJECT_OS_WINDOWS && target.abi == PROJECT_ABI_MSVC) {
        return ".lib";
    }
    return ".a";
}

char *cli_format_artifact_name(
    Arena *arena,
    ProjectTarget target,
    CliArtifactType kind,
    const char *base_output
) {
    const char *prefix = "";
    const char *suffix = "";

    switch (kind) {
    case CLI_ARTIFACT_EXE:
        suffix = (target.os == PROJECT_OS_WINDOWS) ? ".exe" : "";
        break;
    case CLI_ARTIFACT_DYLIB:
        if (target.os == PROJECT_OS_WINDOWS) {
            suffix = ".dll";
        } else if (target.os == PROJECT_OS_MACOS) {
            prefix = "lib";
            suffix = ".dylib";
        } else {
            prefix = "lib";
            suffix = ".so";
        }
        break;
    case CLI_ARTIFACT_STATIC_LIB:
        prefix = cli_static_lib_prefix(target);
        suffix = cli_static_lib_suffix(target);
        break;
    }

    size_t cap = strlen(prefix) + strlen(base_output) + strlen(suffix) + 1u;
    char *out = (char *)ae_arena_calloc(arena, cap, 1u);
    snprintf(out, cap, "%s%s%s", prefix, base_output, suffix);
    return out;
}

static void emit_text_failure(
    const CliDiagContext *dctx,
    CliDiagnosticCode code,
    const char *label,
    const char *detail,
    size_t detail_len
) {
    char msg[1024];
    if (detail != NULL && detail_len > 0u) {
        size_t trim = detail_len;
        while (trim > 0u && (detail[trim - 1u] == '\n' || detail[trim - 1u] == '\r' || detail[trim - 1u] == ' ')) {
            --trim;
        }
        if (trim > 768u) trim = 768u;
        snprintf(msg, sizeof(msg), "%s failed: %.*s", label, (int)trim, detail);
    } else {
        snprintf(msg, sizeof(msg), "%s failed", label);
    }
    cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_LINK, DIAGNOSTIC_SEVERITY_ERROR, (DiagnosticCode)code, msg);
}

static void emit_tool_failure(
    const CliDiagContext *dctx,
    CliDiagnosticCode code,
    const char *label,
    const char *tool,
    const CliProcessResult *proc
) {
    char msg[1024];
    if (!proc->spawned) {
        snprintf(msg, sizeof(msg), "%s failed to spawn tool '%s'", label, tool);
    } else if (proc->captured_output != NULL && proc->captured_len > 0u) {
        size_t trim = proc->captured_len;
        while (trim > 0u && (proc->captured_output[trim - 1u] == '\n' ||
                             proc->captured_output[trim - 1u] == '\r' ||
                             proc->captured_output[trim - 1u] == ' ')) {
            --trim;
        }
        if (trim > 768u) trim = 768u;
        snprintf(msg, sizeof(msg), "%s failed (exit %d): %.*s", label, proc->exit_code, (int)trim, proc->captured_output);
    } else {
        snprintf(msg, sizeof(msg), "%s failed with exit code %d (%s)", label, proc->exit_code, tool);
    }
    cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_LINK, DIAGNOSTIC_SEVERITY_ERROR, (DiagnosticCode)code, msg);
}

static void push_arg(const char ***arr, size_t *cnt, size_t *cap, const char *val) {
    if (*cnt == *cap) {
        size_t nc = (*cap == 0u) ? 32u : (*cap * 2u);
        const char **na = (const char **)ae_malloc(nc * sizeof(const char *));
        if (*cnt > 0u) memcpy(na, *arr, *cnt * sizeof(const char *));
        ae_free(*arr);
        *arr = na;
        *cap = nc;
    }
    (*arr)[(*cnt)++] = val;
}

static char *fmt_arena(Arena *arena, const char *prefix, const char *body) {
    size_t lp = strlen(prefix);
    size_t lb = strlen(body);
    char *s = (char *)ae_arena_calloc(arena, lp + lb + 1u, 1u);
    memcpy(s, prefix, lp);
    memcpy(s + lp, body, lb);
    s[lp + lb] = '\0';
    return s;
}

/* ========================================================================= */
/* Static archiving: in-process LLVM WriteArchive first, external fallback   */
/* ========================================================================= */
bool cli_archive_static_lib(
    Arena *arena,
    const CliDiagContext *dctx,
    CliTargetSpec target,
    const CliResolvedPaths *paths,
    const char *out_lib_path,
    const char *const *obj_paths,
    size_t obj_count
) {
    bool is_msvc = (target.proj_target.os == PROJECT_OS_WINDOWS &&
                    target.proj_target.abi == PROJECT_ABI_MSVC);

    char *tmp_lib = fmt_arena(arena, out_lib_path, ".tmp");
    cli_remove_file_if_exists(tmp_lib);

    if (ae_ir_has_embedded_archive()) {
        IrArchiveKind ak = IR_ARCHIVE_GNU;
        if (is_msvc) {
            ak = IR_ARCHIVE_COFF;
        } else if (target.proj_target.os == PROJECT_OS_MACOS) {
            ak = IR_ARCHIVE_DARWIN;
        }
        char err[512];
        err[0] = '\0';
        if (!ae_ir_write_archive(ak, tmp_lib, obj_paths, obj_count, err, sizeof(err))) {
            cli_remove_file_if_exists(tmp_lib);
            emit_text_failure(dctx, CLI_ERROR_ARCHIVE_FAILED, "static archiving", err, strlen(err));
            return false;
        }
    } else {
        const char **argv = NULL;
        size_t argc = 0u;
        size_t cap = 0u;
        char *tool = NULL;

        if (is_msvc) {
            bool is_lld_lib = false;
            tool = cli_find_executable(arena, "llvm-lib", paths->exe_dir, paths->ae_home);
            if (tool == NULL) {
                tool = cli_find_executable(arena, "lld-link", paths->exe_dir, paths->ae_home);
                if (tool != NULL) is_lld_lib = true;
            }
            if (tool == NULL) {
                tool = cli_find_executable(arena, "lib", paths->exe_dir, paths->ae_home);
            }
            if (tool == NULL) {
                cli_diag_emit_simple(
                    dctx, DIAGNOSTIC_STAGE_LINK, DIAGNOSTIC_SEVERITY_ERROR,
                    CLI_ERROR_TOOL_NOT_FOUND,
                    "no MSVC static archiver found (tried llvm-lib, lld-link, lib)"
                );
                return false;
            }
            push_arg(&argv, &argc, &cap, tool);
            if (is_lld_lib) push_arg(&argv, &argc, &cap, "/lib");
            push_arg(&argv, &argc, &cap, "/nologo");
            push_arg(&argv, &argc, &cap, fmt_arena(arena, "/out:", tmp_lib));
            for (size_t i = 0u; i < obj_count; ++i) {
                push_arg(&argv, &argc, &cap, obj_paths[i]);
            }
        } else {
            tool = cli_find_executable(arena, "llvm-ar", paths->exe_dir, paths->ae_home);
            if (tool == NULL) {
                tool = cli_find_executable(arena, "ar", paths->exe_dir, paths->ae_home);
            }
            if (tool == NULL) {
                cli_diag_emit_simple(
                    dctx, DIAGNOSTIC_STAGE_LINK, DIAGNOSTIC_SEVERITY_ERROR,
                    CLI_ERROR_TOOL_NOT_FOUND,
                    "no static archiver found (tried llvm-ar, ar)"
                );
                return false;
            }
            push_arg(&argv, &argc, &cap, tool);
            if (target.proj_target.os == PROJECT_OS_MACOS && strstr(tool, "llvm-ar") != NULL) {
                push_arg(&argv, &argc, &cap, "--format=darwin");
            }
            push_arg(&argv, &argc, &cap, "rcs");
            push_arg(&argv, &argc, &cap, tmp_lib);
            for (size_t i = 0u; i < obj_count; ++i) {
                push_arg(&argv, &argc, &cap, obj_paths[i]);
            }
        }

        CliProcessResult pr = cli_run_process(arena, argv, argc, NULL, true);
        ae_free(argv);

        if (!pr.spawned || pr.exit_code != 0) {
            cli_remove_file_if_exists(tmp_lib);
            emit_tool_failure(dctx, CLI_ERROR_ARCHIVE_FAILED, "static archiving", tool, &pr);
            return false;
        }
    }

    if (!cli_rename_replace(tmp_lib, out_lib_path)) {
        cli_remove_file_if_exists(tmp_lib);
        char msg[512];
        snprintf(msg, sizeof(msg), "failed to move archived library to '%s'", out_lib_path);
        cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_IO_FAILED, msg);
        return false;
    }
    return true;
}

/* Natural numeric-aware version string comparison (e.g. "14.44.35207" > "14.9.30000"). */
int cli_compare_version_strings(const char *a, const char *b) {
    if (a == NULL && b == NULL) return 0;
    if (a == NULL) return -1;
    if (b == NULL) return 1;

    while (*a != '\0' || *b != '\0') {
        bool da = (*a >= '0' && *a <= '9');
        bool db = (*b >= '0' && *b <= '9');
        if (da && db) {
            const char *a_raw_start = a;
            const char *b_raw_start = b;
            while (*a == '0') ++a;
            while (*b == '0') ++b;
            const char *a_sig = a;
            const char *b_sig = b;
            while (*a >= '0' && *a <= '9') ++a;
            while (*b >= '0' && *b <= '9') ++b;
            size_t a_sig_len = (size_t)(a - a_sig);
            size_t b_sig_len = (size_t)(b - b_sig);
            if (a_sig_len != b_sig_len) {
                return (a_sig_len < b_sig_len) ? -1 : 1;
            }
            if (a_sig_len > 0u) {
                int cmp = memcmp(a_sig, b_sig, a_sig_len);
                if (cmp != 0) return (cmp < 0) ? -1 : 1;
            }
            /* Numerically equal: break ties deterministically by raw digit length */
            size_t a_raw_len = (size_t)(a - a_raw_start);
            size_t b_raw_len = (size_t)(b - b_raw_start);
            if (a_raw_len != b_raw_len) {
                return (a_raw_len < b_raw_len) ? -1 : 1;
            }
        } else {
            unsigned char ca = (unsigned char)*a;
            unsigned char cb = (unsigned char)*b;
            if (ca != cb) return (ca < cb) ? -1 : 1;
            if (ca == '\0') break;
            ++a;
            ++b;
        }
    }
    return 0;
}

/* ========================================================================= */
/* Native MSVC / Windows SDK library path discovery (zero clang dependency)  */
/* ========================================================================= */
#ifdef _WIN32
static char *find_newest_subdir(Arena *arena, const char *parent_dir, const char *required_prefix) {
    char *pattern = cli_path_join(arena, parent_dir, "*");
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return NULL;

    char best[260];
    best[0] = '\0';
    size_t plen = required_prefix ? strlen(required_prefix) : 0u;

    do {
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0u) continue;
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
        if (plen > 0u && strncmp(fd.cFileName, required_prefix, plen) != 0) continue;
        if (best[0] == '\0' || cli_compare_version_strings(fd.cFileName, best) > 0) {
            snprintf(best, sizeof(best), "%s", fd.cFileName);
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);

    if (best[0] == '\0') return NULL;
    return cli_path_join(arena, parent_dir, best);
}
#endif

static void collect_msvc_libpaths(
    Arena *arena,
    ProjectArch arch,
    const char ***argv,
    size_t *argc,
    size_t *cap
) {
    const char *arch_dir = "x64";
    if (arch == PROJECT_ARCH_X86) arch_dir = "x86";
    else if (arch == PROJECT_ARCH_AARCH64) arch_dir = "arm64";

    /* 1. Explicit AE_MSVC_SYSROOT (e.g. xwin layout: crt/lib/<arch>, sdk/lib/ucrt/<arch>, sdk/lib/um/<arch>) */
    const char *msvc_sysroot = getenv("AE_MSVC_SYSROOT");
    if (msvc_sysroot != NULL && msvc_sysroot[0] != '\0') {
        char *crt = cli_path_join(arena, msvc_sysroot, fmt_arena(arena, "crt/lib/", arch_dir));
        char *ucrt = cli_path_join(arena, msvc_sysroot, fmt_arena(arena, "sdk/lib/ucrt/", arch_dir));
        char *um = cli_path_join(arena, msvc_sysroot, fmt_arena(arena, "sdk/lib/um/", arch_dir));
        if (cli_dir_exists(crt)) push_arg(argv, argc, cap, fmt_arena(arena, "/LIBPATH:", crt));
        if (cli_dir_exists(ucrt)) push_arg(argv, argc, cap, fmt_arena(arena, "/LIBPATH:", ucrt));
        if (cli_dir_exists(um)) push_arg(argv, argc, cap, fmt_arena(arena, "/LIBPATH:", um));
        return;
    }

    /* 2. LIB environment variable (e.g. VS Developer Prompt) */
    bool found_any = false;
    const char *env_lib = getenv("LIB");
    if (env_lib != NULL && env_lib[0] != '\0') {
        const char *p = env_lib;
        while (*p != '\0') {
            const char *semi = strchr(p, ';');
            size_t len = semi ? (size_t)(semi - p) : strlen(p);
            if (len > 0u) {
                char *dir = ae_arena_strndup(arena, p, len);
                if (cli_dir_exists(dir)) {
                    push_arg(argv, argc, cap, fmt_arena(arena, "/LIBPATH:", dir));
                    found_any = true;
                }
            }
            if (!semi) break;
            p = semi + 1;
        }
    }
    if (found_any) return;

#ifdef _WIN32
    /* 3. Native scan of Visual Studio & Windows Kits 10 installations */
    static const char *const kVsRoots[] = {
        "C:/Program Files/Microsoft Visual Studio/2026",
        "C:/Program Files/Microsoft Visual Studio/18",
        "C:/Program Files/Microsoft Visual Studio/2022",
        "C:/Program Files/Microsoft Visual Studio/2019",
        "C:/Program Files (x86)/Microsoft Visual Studio/2022",
        "C:/Program Files (x86)/Microsoft Visual Studio/2019",
    };
    static const char *const kVsEditions[] = {
        "Enterprise", "Professional", "Community", "BuildTools", "Preview",
    };

    bool found_vc = false;
    for (size_t r = 0u; !found_vc && r < sizeof(kVsRoots) / sizeof(kVsRoots[0]); ++r) {
        if (!cli_dir_exists(kVsRoots[r])) continue;
        for (size_t e = 0u; !found_vc && e < sizeof(kVsEditions) / sizeof(kVsEditions[0]); ++e) {
            char *ed = cli_path_join(arena, kVsRoots[r], kVsEditions[e]);
            char *msvc_root = cli_path_join(arena, ed, "VC/Tools/MSVC");
            if (!cli_dir_exists(msvc_root)) continue;
            char *ver_dir = find_newest_subdir(arena, msvc_root, NULL);
            if (ver_dir == NULL) continue;
            char *vc_lib = cli_path_join(arena, ver_dir, fmt_arena(arena, "lib/", arch_dir));
            if (cli_dir_exists(vc_lib)) {
                push_arg(argv, argc, cap, fmt_arena(arena, "/LIBPATH:", vc_lib));
                found_vc = true;
            }
        }
    }

    const char *kits_root = "C:/Program Files (x86)/Windows Kits/10/Lib";
    if (cli_dir_exists(kits_root)) {
        char *sdk_ver = find_newest_subdir(arena, kits_root, "10.");
        if (sdk_ver != NULL) {
            char *ucrt_lib = cli_path_join(arena, sdk_ver, fmt_arena(arena, "ucrt/", arch_dir));
            char *um_lib = cli_path_join(arena, sdk_ver, fmt_arena(arena, "um/", arch_dir));
            if (cli_dir_exists(ucrt_lib)) push_arg(argv, argc, cap, fmt_arena(arena, "/LIBPATH:", ucrt_lib));
            if (cli_dir_exists(um_lib)) push_arg(argv, argc, cap, fmt_arena(arena, "/LIBPATH:", um_lib));
        }
    }
#endif
}

/* ========================================================================= */
/* macOS SDK root discovery (for Apple frameworks & non-libSystem syslibs)   */
/* ========================================================================= */
static bool is_valid_macos_sdk_dir(Arena *arena, const char *dir) {
    if (dir == NULL || dir[0] == '\0') return false;
    /* ld64.lld treats a trailing `-syslibroot /` as clearing all syslibroots */
    bool all_slash = true;
    for (const char *p = dir; *p != '\0'; ++p) {
        if (*p != '/' && *p != '\\') {
            all_slash = false;
            break;
        }
    }
    if (all_slash || !cli_dir_exists(dir)) return false;
    char *usr_lib = cli_path_join(arena, dir, "usr/lib");
    char *fw_dir = cli_path_join(arena, dir, "System/Library/Frameworks");
    return cli_dir_exists(usr_lib) || cli_dir_exists(fw_dir);
}

static char *normalize_sdk_path(Arena *arena, const char *raw) {
    size_t len = strlen(raw);
    while (len > 1u && (raw[len - 1u] == '/' || raw[len - 1u] == '\\')) {
        --len;
    }
    char *out = ae_arena_strndup(arena, raw, len);
#ifdef _WIN32
    for (size_t i = 0u; i < len; ++i) {
        if (out[i] == '\\') out[i] = '/';
    }
#endif
    return out;
}

static char *find_macos_sdk_root(Arena *arena) {
    /* 1. Explicit AE_MACOS_SDK (works on all hosts, including cross-compilation) */
    const char *env_ae = getenv("AE_MACOS_SDK");
    if (is_valid_macos_sdk_dir(arena, env_ae)) {
        return normalize_sdk_path(arena, env_ae);
    }

    /* 2. Standard SDKROOT environment variable */
    const char *env_sdkroot = getenv("SDKROOT");
    if (is_valid_macos_sdk_dir(arena, env_sdkroot)) {
        return normalize_sdk_path(arena, env_sdkroot);
    }

#ifdef __APPLE__
    /* 3. Standard Apple SDK paths on macOS hosts (zero external subprocess cost) */
    static const char *const kMacOsSdkPaths[] = {
        "/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk",
        "/Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk",
    };
    for (size_t i = 0u; i < sizeof(kMacOsSdkPaths) / sizeof(kMacOsSdkPaths[0]); ++i) {
        if (is_valid_macos_sdk_dir(arena, kMacOsSdkPaths[i])) {
            return normalize_sdk_path(arena, kMacOsSdkPaths[i]);
        }
    }

    /* 4. Fallback to xcrun for custom xcode-select installations */
    if (cli_file_exists("/usr/bin/xcrun")) {
        const char *xc_argv[] = {"/usr/bin/xcrun", "--sdk", "macosx", "--show-sdk-path"};
        CliProcessResult pr = cli_run_process(arena, xc_argv, 4u, NULL, true);
        if (pr.spawned && pr.exit_code == 0 && pr.captured_output != NULL && pr.captured_len > 0u) {
            size_t len = pr.captured_len;
            while (len > 0u && (pr.captured_output[len - 1u] == '\n' ||
                                pr.captured_output[len - 1u] == '\r' ||
                                pr.captured_output[len - 1u] == ' ' ||
                                pr.captured_output[len - 1u] == '\t')) {
                --len;
            }
            if (len > 0u) {
                char *cand = ae_arena_strndup(arena, pr.captured_output, len);
                if (is_valid_macos_sdk_dir(arena, cand)) {
                    return normalize_sdk_path(arena, cand);
                }
            }
        }
    }
#endif
    return NULL;
}

/* ========================================================================= */
/* Unified LLD runner: in-process embedded LLD first, external lld fallback  */
/* ========================================================================= */
static bool invoke_lld(
    Arena *arena,
    const CliDiagContext *dctx,
    const CliResolvedPaths *paths,
    IrLldFlavor flavor,
    const char *const *argv,
    size_t argc
) {
    if (ae_ir_has_embedded_lld()) {
        char *out_text = NULL;
        size_t out_len = 0u;
        if (!ae_ir_lld_link(flavor, argv, argc, arena, &out_text, &out_len)) {
            emit_text_failure(dctx, CLI_ERROR_LINK_FAILED, "linking", out_text, out_len);
            return false;
        }
        return true;
    }

    /* Dynamic LLVM dev-build fallback: invoke external lld-link / ld.lld / ld64.lld / lld */
    const char *primary_tool = "ld.lld";
    const char *flavor_flag = "gnu";
    switch (flavor) {
    case IR_LLD_COFF:
        primary_tool = "lld-link";
        flavor_flag = "link";
        break;
    case IR_LLD_MACHO:
        primary_tool = "ld64.lld";
        flavor_flag = "darwin";
        break;
    case IR_LLD_MINGW:
    case IR_LLD_ELF:
    default:
        primary_tool = "ld.lld";
        flavor_flag = "gnu";
        break;
    }

    bool use_generic_lld = false;
    bool is_ms_link = false;
    char *tool = cli_find_executable(arena, primary_tool, paths->exe_dir, paths->ae_home);
    if (tool == NULL) {
        tool = cli_find_executable(arena, "lld", paths->exe_dir, paths->ae_home);
        if (tool != NULL) use_generic_lld = true;
    }
    if (tool == NULL && flavor == IR_LLD_COFF) {
        tool = cli_find_executable(arena, "link", paths->exe_dir, paths->ae_home);
        if (tool != NULL) is_ms_link = true;
    }
    if (tool == NULL) {
        char msg[256];
        snprintf(msg, sizeof(msg), "no native linker found (tried embedded lld, %s, lld)", primary_tool);
        cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_LINK, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_TOOL_NOT_FOUND, msg);
        return false;
    }

    const char **proc_argv = NULL;
    size_t proc_argc = 0u;
    size_t proc_cap = 0u;
    push_arg(&proc_argv, &proc_argc, &proc_cap, tool);
    if (use_generic_lld) {
        push_arg(&proc_argv, &proc_argc, &proc_cap, "-flavor");
        push_arg(&proc_argv, &proc_argc, &proc_cap, flavor_flag);
    }
    for (size_t i = 0u; i < argc; ++i) {
        if (is_ms_link && strcmp(argv[i], "/OPT:SAFEICF") == 0) {
            /* Microsoft link.exe does not accept LLD's /OPT:SAFEICF; stay safe with /OPT:NOICF */
            push_arg(&proc_argv, &proc_argc, &proc_cap, "/OPT:NOICF");
        } else {
            push_arg(&proc_argv, &proc_argc, &proc_cap, argv[i]);
        }
    }

    CliProcessResult pr = cli_run_process(arena, proc_argv, proc_argc, NULL, true);
    ae_free(proc_argv);

    if (!pr.spawned || pr.exit_code != 0) {
        emit_tool_failure(dctx, CLI_ERROR_LINK_FAILED, "linking", tool, &pr);
        return false;
    }
    return true;
}

static void push_link_inputs(
    Arena *arena,
    const char ***argv,
    size_t *argc,
    size_t *cap,
    const CliLinkInputItem *inputs,
    size_t count,
    bool msvc_coff
) {
    for (size_t i = 0u; i < count; ++i) {
        if (inputs[i].kind == CLI_LINK_INPUT_FILE) {
            push_arg(argv, argc, cap, inputs[i].value);
        } else if (inputs[i].kind == CLI_LINK_INPUT_FRAMEWORK) {
            push_arg(argv, argc, cap, "-framework");
            push_arg(argv, argc, cap, inputs[i].value);
        } else if (msvc_coff) {
            size_t sl = strlen(inputs[i].value) + 5u;
            char *buf = (char *)ae_arena_calloc(arena, sl, 1u);
            snprintf(buf, sl, "%s.lib", inputs[i].value);
            push_arg(argv, argc, cap, buf);
        } else {
            push_arg(argv, argc, cap, fmt_arena(arena, "-l", inputs[i].value));
        }
    }
}

static bool require_sysroot_file(
    Arena *arena,
    const CliDiagContext *dctx,
    const char *target_sysroot,
    const char *rel_file,
    const char *triple
) {
    char *full = cli_path_join(arena, target_sysroot, rel_file);
    if (cli_file_exists(full)) return true;
    char msg[512];
    snprintf(
        msg, sizeof(msg),
        "sysroot for '%s' is missing '%s' (expected under '%s'; set AE_HOME, pass --sysroot-dir, or run compiler/scripts/build-sysroot.py)",
        triple, rel_file, target_sysroot
    );
    cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_LINK, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_SYSROOT_NOT_FOUND, msg);
    return false;
}

bool cli_link_artifact(
    Arena *arena,
    const CliDiagContext *dctx,
    const CliLinkRequest *req
) {
    ProjectTarget pt = req->target.proj_target;

    /* Stage link outputs in a sibling staging directory using exact final basenames
     * so COFF DLL import libraries record the exact final DLL name, while preserving atomic swap. */
    char *out_dir = cli_path_dirname(arena, req->out_primary_path);
    char *stage_dir = cli_path_join(arena, out_dir, ".ae_stage");
    if (!cli_mkdir_p(stage_dir)) {
        cli_diag_emit_simple(
            dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
            CLI_ERROR_IO_FAILED, "failed to create temporary link staging directory"
        );
        return false;
    }

    const char *primary_base = strrchr(req->out_primary_path, '/');
    primary_base = (primary_base != NULL) ? (primary_base + 1) : req->out_primary_path;
    char *stage_primary = cli_path_join(arena, stage_dir, primary_base);
    cli_remove_file_if_exists(stage_primary);

    char *stage_implib = NULL;
    if (req->out_implib_path != NULL && req->has_entry_exports) {
        const char *imp_base = strrchr(req->out_implib_path, '/');
        imp_base = (imp_base != NULL) ? (imp_base + 1) : req->out_implib_path;
        stage_implib = cli_path_join(arena, stage_dir, imp_base);
        cli_remove_file_if_exists(stage_implib);
    }

    const char *pdb_base = NULL;
    char *stage_pdb = NULL;
    if (req->out_pdb_path != NULL) {
        pdb_base = strrchr(req->out_pdb_path, '/');
        pdb_base = (pdb_base != NULL) ? (pdb_base + 1) : req->out_pdb_path;
        stage_pdb = cli_path_join(arena, stage_dir, pdb_base);
        cli_remove_file_if_exists(stage_pdb);
    }

    char *target_sysroot = cli_path_join(arena, req->paths->sysroot_dir, req->target.triple);

    const char **argv = NULL;
    size_t argc = 0u;
    size_t cap = 0u;
    IrLldFlavor flavor = IR_LLD_ELF;
    bool ok = false;

    if (pt.os == PROJECT_OS_WINDOWS && pt.abi == PROJECT_ABI_MSVC) {
        flavor = IR_LLD_COFF;
        const char *machine = "/MACHINE:X64";
        if (pt.arch == PROJECT_ARCH_X86) machine = "/MACHINE:X86";
        else if (pt.arch == PROJECT_ARCH_AARCH64) machine = "/MACHINE:ARM64";

        push_arg(&argv, &argc, &cap, "/NOLOGO");
        push_arg(&argv, &argc, &cap, machine);
        push_arg(&argv, &argc, &cap, "/OPT:REF");
        push_arg(&argv, &argc, &cap, req->is_release ? "/OPT:SAFEICF" : "/OPT:NOICF");
        collect_msvc_libpaths(arena, pt.arch, &argv, &argc, &cap);
        push_arg(&argv, &argc, &cap, "/DEFAULTLIB:libcmt");
        push_arg(&argv, &argc, &cap, "/DEFAULTLIB:oldnames");
        push_arg(&argv, &argc, &cap, fmt_arena(arena, "/OUT:", stage_primary));
        if (stage_pdb != NULL && pdb_base != NULL) {
            push_arg(&argv, &argc, &cap, "/DEBUG");
            push_arg(&argv, &argc, &cap, fmt_arena(arena, "/PDB:", stage_pdb));
            push_arg(&argv, &argc, &cap, fmt_arena(arena, "/PDBALTPATH:", pdb_base));
            push_arg(&argv, &argc, &cap, "/PDBSOURCEPATH:.");
        }

        if (req->artifact_type == CLI_ARTIFACT_EXE) {
            if (req->windows_subsystem == PROJECT_WINDOWS_SUBSYSTEM_GUI) {
                push_arg(&argv, &argc, &cap, "/SUBSYSTEM:WINDOWS");
                push_arg(&argv, &argc, &cap, "/ENTRY:mainCRTStartup");
            } else {
                push_arg(&argv, &argc, &cap, "/SUBSYSTEM:CONSOLE");
            }
        } else if (req->artifact_type == CLI_ARTIFACT_DYLIB) {
            push_arg(&argv, &argc, &cap, "/DLL");
            if (req->has_entry_exports && stage_implib != NULL) {
                push_arg(&argv, &argc, &cap, fmt_arena(arena, "/IMPLIB:", stage_implib));
            } else {
                push_arg(&argv, &argc, &cap, "/NOIMPLIB");
            }
        }

        push_link_inputs(arena, &argv, &argc, &cap, req->inputs, req->input_count, true);
        push_arg(&argv, &argc, &cap, "kernel32.lib");
        ok = invoke_lld(arena, dctx, req->paths, flavor, argv, argc);
    } else if (pt.os == PROJECT_OS_WINDOWS && pt.abi == PROJECT_ABI_GNU) {
        flavor = IR_LLD_MINGW;
        const char *crt_entry = (req->artifact_type == CLI_ARTIFACT_DYLIB) ? "dllcrt2.o" : "crt2.o";
        if (!require_sysroot_file(arena, dctx, target_sysroot, crt_entry, req->target.triple) ||
            !require_sysroot_file(arena, dctx, target_sysroot, "libucrtbase.a", req->target.triple) ||
            !require_sysroot_file(arena, dctx, target_sysroot, "libkernel32.a", req->target.triple) ||
            !require_sysroot_file(arena, dctx, target_sysroot, "libclang_rt.builtins.a", req->target.triple)) {
            ae_free(argv);
            (void)cli_remove_dir_recursive(stage_dir);
            return false;
        }

        const char *emul = "i386pep";
        if (pt.arch == PROJECT_ARCH_X86) emul = "i386pe";
        else if (pt.arch == PROJECT_ARCH_AARCH64) emul = "arm64pe";

        push_arg(&argv, &argc, &cap, "-m");
        push_arg(&argv, &argc, &cap, emul);
        push_arg(&argv, &argc, &cap, "-Bdynamic");
        push_arg(&argv, &argc, &cap, "--gc-sections");
        if (req->is_release) {
            push_arg(&argv, &argc, &cap, "--icf=safe");
        }
        push_arg(&argv, &argc, &cap, "-L");
        push_arg(&argv, &argc, &cap, target_sysroot);

        if (req->artifact_type == CLI_ARTIFACT_DYLIB) {
            push_arg(&argv, &argc, &cap, "--shared");
        } else {
            push_arg(&argv, &argc, &cap, "--subsystem");
            if (req->windows_subsystem == PROJECT_WINDOWS_SUBSYSTEM_GUI) {
                push_arg(&argv, &argc, &cap, "windows");
                push_arg(&argv, &argc, &cap, "-e");
                push_arg(&argv, &argc, &cap, (pt.arch == PROJECT_ARCH_X86) ? "_mainCRTStartup" : "mainCRTStartup");
            } else {
                push_arg(&argv, &argc, &cap, "console");
            }
        }

        push_arg(&argv, &argc, &cap, "-o");
        push_arg(&argv, &argc, &cap, stage_primary);
        push_arg(&argv, &argc, &cap, cli_path_join(arena, target_sysroot, crt_entry));

        char *crtbegin = cli_path_join(arena, target_sysroot, "crtbegin.o");
        if (cli_file_exists(crtbegin)) push_arg(&argv, &argc, &cap, crtbegin);

        push_link_inputs(arena, &argv, &argc, &cap, req->inputs, req->input_count, false);

        push_arg(&argv, &argc, &cap, "--start-group");
        push_arg(&argv, &argc, &cap, "-lmingw32");
        push_arg(&argv, &argc, &cap, "-lclang_rt.builtins");
        push_arg(&argv, &argc, &cap, "-lmingwex");
        push_arg(&argv, &argc, &cap, "-lmoldname");
        push_arg(&argv, &argc, &cap, "-lucrtbase");
        push_arg(&argv, &argc, &cap, "-ladvapi32");
        push_arg(&argv, &argc, &cap, "-lshell32");
        push_arg(&argv, &argc, &cap, "-luser32");
        push_arg(&argv, &argc, &cap, "-lkernel32");
        push_arg(&argv, &argc, &cap, "--end-group");

        char *crtend = cli_path_join(arena, target_sysroot, "crtend.o");
        if (cli_file_exists(crtend)) push_arg(&argv, &argc, &cap, crtend);

        ok = invoke_lld(arena, dctx, req->paths, flavor, argv, argc);
    } else if (pt.os == PROJECT_OS_LINUX && pt.abi == PROJECT_ABI_MUSL) {
        flavor = IR_LLD_ELF;
        bool is_dylib = (req->artifact_type == CLI_ARTIFACT_DYLIB);
        if ((!is_dylib && !require_sysroot_file(arena, dctx, target_sysroot, "crt1.o", req->target.triple)) ||
            !require_sysroot_file(arena, dctx, target_sysroot, "crti.o", req->target.triple) ||
            !require_sysroot_file(arena, dctx, target_sysroot, "crtn.o", req->target.triple) ||
            (!is_dylib && !require_sysroot_file(arena, dctx, target_sysroot, "libc.a", req->target.triple)) ||
            !require_sysroot_file(arena, dctx, target_sysroot, "libclang_rt.builtins.a", req->target.triple)) {
            ae_free(argv);
            (void)cli_remove_dir_recursive(stage_dir);
            return false;
        }

        const char *emul = "elf_x86_64";
        if (pt.arch == PROJECT_ARCH_X86) emul = "elf_i386";
        else if (pt.arch == PROJECT_ARCH_AARCH64) emul = "aarch64linux";

        push_arg(&argv, &argc, &cap, "-m");
        push_arg(&argv, &argc, &cap, emul);
        push_arg(&argv, &argc, &cap, "--eh-frame-hdr");
        push_arg(&argv, &argc, &cap, "--gc-sections");
        if (req->is_release) {
            push_arg(&argv, &argc, &cap, "--icf=safe");
        }
        push_arg(&argv, &argc, &cap, "-z");
        push_arg(&argv, &argc, &cap, "noexecstack");
        push_arg(&argv, &argc, &cap, "-L");
        push_arg(&argv, &argc, &cap, target_sysroot);

        if (is_dylib) {
            /* Do NOT statically link libc.a into a musl shared library: duplicating musl
             * internals (TLS/malloc/__libc) inside a DSO conflicts with the host musl loader.
             * Resolve libc symbols dynamically from the host process and hide compiler-rt. */
            char soname[256];
            snprintf(soname, sizeof(soname), "lib%s.so", req->output_base_name);
            push_arg(&argv, &argc, &cap, "-shared");
            push_arg(&argv, &argc, &cap, "-soname");
            push_arg(&argv, &argc, &cap, cli_arena_strdup(arena, soname));
            push_arg(&argv, &argc, &cap, "-rpath");
            push_arg(&argv, &argc, &cap, "$ORIGIN");
            push_arg(&argv, &argc, &cap, "--exclude-libs=ALL");
        } else {
            push_arg(&argv, &argc, &cap, "-Bstatic");
        }

        push_arg(&argv, &argc, &cap, "-o");
        push_arg(&argv, &argc, &cap, stage_primary);

        if (!is_dylib) {
            push_arg(&argv, &argc, &cap, cli_path_join(arena, target_sysroot, "crt1.o"));
        }
        push_arg(&argv, &argc, &cap, cli_path_join(arena, target_sysroot, "crti.o"));

        push_link_inputs(arena, &argv, &argc, &cap, req->inputs, req->input_count, false);

        if (is_dylib) {
            push_arg(&argv, &argc, &cap, cli_path_join(arena, target_sysroot, "libclang_rt.builtins.a"));
        } else {
            push_arg(&argv, &argc, &cap, "--start-group");
            push_arg(&argv, &argc, &cap, cli_path_join(arena, target_sysroot, "libc.a"));
            push_arg(&argv, &argc, &cap, cli_path_join(arena, target_sysroot, "libclang_rt.builtins.a"));
            push_arg(&argv, &argc, &cap, "--end-group");
        }
        push_arg(&argv, &argc, &cap, cli_path_join(arena, target_sysroot, "crtn.o"));

        ok = invoke_lld(arena, dctx, req->paths, flavor, argv, argc);
    } else if (pt.os == PROJECT_OS_LINUX && pt.abi == PROJECT_ABI_GNU) {
        flavor = IR_LLD_ELF;
        if (!require_sysroot_file(arena, dctx, target_sysroot, "Scrt1.o", req->target.triple) ||
            !require_sysroot_file(arena, dctx, target_sysroot, "crti.o", req->target.triple) ||
            !require_sysroot_file(arena, dctx, target_sysroot, "crtn.o", req->target.triple) ||
            !require_sysroot_file(arena, dctx, target_sysroot, "libc.so.6", req->target.triple) ||
            !require_sysroot_file(arena, dctx, target_sysroot, "libclang_rt.builtins.a", req->target.triple)) {
            ae_free(argv);
            (void)cli_remove_dir_recursive(stage_dir);
            return false;
        }

        const char *emul = "elf_x86_64";
        const char *interp = "/lib64/ld-linux-x86-64.so.2";
        if (pt.arch == PROJECT_ARCH_X86) {
            emul = "elf_i386";
            interp = "/lib/ld-linux.so.2";
        } else if (pt.arch == PROJECT_ARCH_AARCH64) {
            emul = "aarch64linux";
            interp = "/lib/ld-linux-aarch64.so.1";
        }

        push_arg(&argv, &argc, &cap, "-m");
        push_arg(&argv, &argc, &cap, emul);
        push_arg(&argv, &argc, &cap, "--eh-frame-hdr");
        push_arg(&argv, &argc, &cap, "--gc-sections");
        if (req->is_release) {
            push_arg(&argv, &argc, &cap, "--icf=safe");
        }
        push_arg(&argv, &argc, &cap, "-z");
        push_arg(&argv, &argc, &cap, "noexecstack");
        push_arg(&argv, &argc, &cap, "-rpath");
        push_arg(&argv, &argc, &cap, "$ORIGIN");
        push_arg(&argv, &argc, &cap, "-L");
        push_arg(&argv, &argc, &cap, target_sysroot);

        if (req->artifact_type == CLI_ARTIFACT_DYLIB) {
            char soname[256];
            snprintf(soname, sizeof(soname), "lib%s.so", req->output_base_name);
            push_arg(&argv, &argc, &cap, "-shared");
            push_arg(&argv, &argc, &cap, "-soname");
            push_arg(&argv, &argc, &cap, cli_arena_strdup(arena, soname));
        } else {
            push_arg(&argv, &argc, &cap, "-pie");
            push_arg(&argv, &argc, &cap, "-dynamic-linker");
            push_arg(&argv, &argc, &cap, interp);
        }

        push_arg(&argv, &argc, &cap, "-o");
        push_arg(&argv, &argc, &cap, stage_primary);

        if (req->artifact_type == CLI_ARTIFACT_EXE) {
            push_arg(&argv, &argc, &cap, cli_path_join(arena, target_sysroot, "Scrt1.o"));
        }
        push_arg(&argv, &argc, &cap, cli_path_join(arena, target_sysroot, "crti.o"));

        push_link_inputs(arena, &argv, &argc, &cap, req->inputs, req->input_count, false);

        push_arg(&argv, &argc, &cap, "--as-needed");
        push_arg(&argv, &argc, &cap, cli_path_join(arena, target_sysroot, "libc.so.6"));
        char *libm_so = cli_path_join(arena, target_sysroot, "libm.so.6");
        if (cli_file_exists(libm_so)) push_arg(&argv, &argc, &cap, libm_so);
        push_arg(&argv, &argc, &cap, "--no-as-needed");
        push_arg(&argv, &argc, &cap, cli_path_join(arena, target_sysroot, "libclang_rt.builtins.a"));
        push_arg(&argv, &argc, &cap, cli_path_join(arena, target_sysroot, "crtn.o"));

        ok = invoke_lld(arena, dctx, req->paths, flavor, argv, argc);
    } else {
        /* macOS (Darwin) */
        flavor = IR_LLD_MACHO;
        if (!require_sysroot_file(arena, dctx, target_sysroot, "usr/lib/libSystem.tbd", req->target.triple) ||
            !require_sysroot_file(arena, dctx, target_sysroot, "libclang_rt.builtins.a", req->target.triple)) {
            ae_free(argv);
            (void)cli_remove_dir_recursive(stage_dir);
            return false;
        }

        bool is_arm64 = (pt.arch == PROJECT_ARCH_AARCH64);
        bool needs_macos_sdk = false;
        for (size_t i = 0u; i < req->input_count; ++i) {
            if (req->inputs[i].kind == CLI_LINK_INPUT_FRAMEWORK) {
                needs_macos_sdk = true;
                break;
            }
            if (req->inputs[i].kind == CLI_LINK_INPUT_SYSTEM_LIB &&
                strcmp(req->inputs[i].value, "System") != 0) {
                needs_macos_sdk = true;
                break;
            }
        }
        char *macos_sdk = needs_macos_sdk ? find_macos_sdk_root(arena) : NULL;

        push_arg(&argv, &argc, &cap, "-arch");
        push_arg(&argv, &argc, &cap, is_arm64 ? "arm64" : "x86_64");
        push_arg(&argv, &argc, &cap, "-platform_version");
        push_arg(&argv, &argc, &cap, "macos");
        push_arg(&argv, &argc, &cap, is_arm64 ? "11.0.0" : "10.15.0");
        push_arg(&argv, &argc, &cap, "14.0.0");
        push_arg(&argv, &argc, &cap, "-syslibroot");
        push_arg(&argv, &argc, &cap, target_sysroot);
        if (macos_sdk != NULL) {
            push_arg(&argv, &argc, &cap, "-syslibroot");
            push_arg(&argv, &argc, &cap, macos_sdk);
        }
        push_arg(&argv, &argc, &cap, "-rpath");
        push_arg(&argv, &argc, &cap, "@loader_path");
        push_arg(&argv, &argc, &cap, "-rpath");
        push_arg(&argv, &argc, &cap, "@loader_path/../Frameworks");
        push_arg(&argv, &argc, &cap, "-dead_strip");
        if (req->is_release) {
            push_arg(&argv, &argc, &cap, "--icf=safe");
        }
        if (is_arm64) {
            push_arg(&argv, &argc, &cap, "-adhoc_codesign");
        }
        if (req->artifact_type == CLI_ARTIFACT_DYLIB) {
            char iname[256];
            snprintf(iname, sizeof(iname), "@rpath/lib%s.dylib", req->output_base_name);
            push_arg(&argv, &argc, &cap, "-dylib");
            push_arg(&argv, &argc, &cap, "-install_name");
            push_arg(&argv, &argc, &cap, cli_arena_strdup(arena, iname));
        }

        push_arg(&argv, &argc, &cap, "-o");
        push_arg(&argv, &argc, &cap, stage_primary);

        push_link_inputs(arena, &argv, &argc, &cap, req->inputs, req->input_count, false);

        push_arg(&argv, &argc, &cap, cli_path_join(arena, target_sysroot, "libclang_rt.builtins.a"));
        push_arg(&argv, &argc, &cap, "-lSystem");

        ok = invoke_lld(arena, dctx, req->paths, flavor, argv, argc);
        if (!ok && needs_macos_sdk && macos_sdk == NULL) {
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_LINK, DIAGNOSTIC_SEVERITY_INFO,
                CLI_ERROR_SYSROOT_NOT_FOUND,
                "no macOS SDK found for Apple frameworks or non-System libraries; "
                "set AE_MACOS_SDK or SDKROOT (or install Xcode Command Line Tools on macOS)"
            );
        }
    }

    ae_free(argv);

    if (!ok) {
        (void)cli_remove_dir_recursive(stage_dir);
        return false;
    }

    bool move_ok = cli_rename_replace(stage_primary, req->out_primary_path);
    if (move_ok && stage_implib != NULL && req->out_implib_path != NULL && cli_file_exists(stage_implib)) {
        move_ok = cli_rename_replace(stage_implib, req->out_implib_path);
    } else if (move_ok && req->artifact_type == CLI_ARTIFACT_DYLIB &&
               pt.os == PROJECT_OS_WINDOWS && pt.abi == PROJECT_ABI_MSVC &&
               !req->has_entry_exports && req->out_implib_path != NULL) {
        /* Remove stale .lib if exports were deleted since previous build */
        cli_remove_file_if_exists(req->out_implib_path);
    }
    if (move_ok && stage_pdb != NULL && req->out_pdb_path != NULL) {
        move_ok = cli_rename_replace(stage_pdb, req->out_pdb_path);
    }
    (void)cli_remove_dir_recursive(stage_dir);

    if (!move_ok) {
        cli_diag_emit_simple(
            dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
            CLI_ERROR_IO_FAILED, "failed to move linked output into out/ directory"
        );
        return false;
    }

#if defined(__APPLE__)
    if (pt.os == PROJECT_OS_MACOS) {
        size_t dcap = strlen(req->out_primary_path) + 6u;
        char *dsym_path = (char *)ae_arena_calloc(arena, dcap, 1u);
        snprintf(dsym_path, dcap, "%s.dSYM", req->out_primary_path);
        if (req->emit_dsym) {
            const char *d_argv[4] = {"dsymutil", req->out_primary_path, "-o", dsym_path};
            CliCaptureResult dres = cli_run_process_captured(d_argv, 4u, NULL, 60000u);
            cli_capture_result_free(&dres);
        } else if (cli_dir_exists(dsym_path)) {
            (void)cli_remove_dir_recursive(dsym_path);
        }
    }
#endif
    return true;
}
