#include "cli_internal.h"

#include <stdio.h>
#include <string.h>

static const char *llvm_triple_for_target(ProjectTarget t) {
    if (t.os == PROJECT_OS_LINUX) {
        bool musl = (t.abi == PROJECT_ABI_MUSL);
        if (t.arch == PROJECT_ARCH_X86) return musl ? "i686-unknown-linux-musl" : "i686-unknown-linux-gnu";
        if (t.arch == PROJECT_ARCH_AARCH64) return musl ? "aarch64-unknown-linux-musl" : "aarch64-unknown-linux-gnu";
        return musl ? "x86_64-unknown-linux-musl" : "x86_64-unknown-linux-gnu";
    }
    if (t.os == PROJECT_OS_WINDOWS) {
        bool gnu = (t.abi == PROJECT_ABI_GNU);
        if (t.arch == PROJECT_ARCH_X86) return gnu ? "i686-w64-windows-gnu" : "i686-pc-windows-msvc";
        if (t.arch == PROJECT_ARCH_AARCH64) return gnu ? "aarch64-w64-windows-gnu" : "aarch64-pc-windows-msvc";
        return gnu ? "x86_64-w64-windows-gnu" : "x86_64-pc-windows-msvc";
    }
    if (t.arch == PROJECT_ARCH_AARCH64) return "arm64-apple-darwin";
    return "x86_64-apple-darwin";
}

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
    char *out = (char *)solid_arena_calloc(arena, cap, 1u);
    snprintf(out, cap, "%s%s%s", prefix, base_output, suffix);
    return out;
}

char *cli_find_runtime_lib(
    Arena *arena,
    CliTargetSpec target,
    const CliResolvedPaths *paths
) {
    const char *rt_name = (target.proj_target.os == PROJECT_OS_WINDOWS &&
                           target.proj_target.abi == PROJECT_ABI_MSVC)
                              ? "solid_rt.lib"
                              : "libsolid_rt.a";

    /* 1. Primary: <solid_home>/lib/<target>/<rt_name> */
    char *cand = cli_path_join(arena, paths->runtime_dir, rt_name);
    if (cli_file_exists(cand)) return cand;

    /* 2. Build-tree sibling fallback: <exe_dir>/../lib/<target>/<rt_name> */
    char *exe_parent = cli_path_dirname(arena, paths->exe_dir);
    char *alt_lib = cli_path_join(arena, exe_parent, "lib");
    char *alt_dir = cli_path_join(arena, alt_lib, target.triple);
    char *alt_cand = cli_path_join(arena, alt_dir, rt_name);
    if (cli_file_exists(alt_cand)) return alt_cand;

    return NULL;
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
    } else if (proc->captured_output != NULL && proc->captured_len > 0) {
        size_t trim = proc->captured_len;
        while (trim > 0 && (proc->captured_output[trim - 1] == '\n' ||
                            proc->captured_output[trim - 1] == '\r' ||
                            proc->captured_output[trim - 1] == ' ')) {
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
        size_t nc = (*cap == 0) ? 32u : (*cap * 2u);
        const char **na = (const char **)solid_malloc(nc * sizeof(const char *));
        if (*cnt > 0) memcpy(na, *arr, *cnt * sizeof(const char *));
        solid_free(*arr);
        *arr = na;
        *cap = nc;
    }
    (*arr)[(*cnt)++] = val;
}

static char *fmt_arena(Arena *arena, const char *prefix, const char *body) {
    size_t lp = strlen(prefix);
    size_t lb = strlen(body);
    char *s = (char *)solid_arena_calloc(arena, lp + lb + 1u, 1u);
    memcpy(s, prefix, lp);
    memcpy(s + lp, body, lb);
    s[lp + lb] = '\0';
    return s;
}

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

    const char **argv = NULL;
    size_t argc = 0;
    size_t cap = 0;
    char *tool = NULL;

    if (is_msvc) {
        bool is_lld_lib = false;
        tool = cli_find_executable(arena, "llvm-lib", paths->exe_dir, paths->solid_home);
        if (tool == NULL) {
            tool = cli_find_executable(arena, "lld-link", paths->exe_dir, paths->solid_home);
            if (tool != NULL) is_lld_lib = true;
        }
        if (tool == NULL) {
            tool = cli_find_executable(arena, "lib", paths->exe_dir, paths->solid_home);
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
        for (size_t i = 0; i < obj_count; ++i) {
            push_arg(&argv, &argc, &cap, obj_paths[i]);
        }
    } else {
        tool = cli_find_executable(arena, "llvm-ar", paths->exe_dir, paths->solid_home);
        if (tool == NULL) {
            tool = cli_find_executable(arena, "ar", paths->exe_dir, paths->solid_home);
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
        push_arg(&argv, &argc, &cap, "rcs");
        push_arg(&argv, &argc, &cap, tmp_lib);
        for (size_t i = 0; i < obj_count; ++i) {
            push_arg(&argv, &argc, &cap, obj_paths[i]);
        }
    }

    CliProcessResult pr = cli_run_process(arena, argv, argc, NULL, true);
    solid_free(argv);

    if (!pr.spawned || pr.exit_code != 0) {
        cli_remove_file_if_exists(tmp_lib);
        emit_tool_failure(dctx, CLI_ERROR_ARCHIVE_FAILED, "static archiving", tool, &pr);
        return false;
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

static void push_link_inputs(
    Arena *arena,
    const char ***argv,
    size_t *argc,
    size_t *cap,
    const CliLinkInputItem *inputs,
    size_t count,
    bool msvc_raw_linker
) {
    for (size_t i = 0; i < count; ++i) {
        if (inputs[i].kind == CLI_LINK_INPUT_FILE) {
            push_arg(argv, argc, cap, inputs[i].value);
        } else if (inputs[i].kind == CLI_LINK_INPUT_FRAMEWORK) {
            push_arg(argv, argc, cap, "-framework");
            push_arg(argv, argc, cap, inputs[i].value);
        } else if (msvc_raw_linker) {
            size_t sl = strlen(inputs[i].value) + 5u;
            char *buf = (char *)solid_arena_calloc(arena, sl, 1u);
            snprintf(buf, sl, "%s.lib", inputs[i].value);
            push_arg(argv, argc, cap, buf);
        } else {
            push_arg(argv, argc, cap, fmt_arena(arena, "-l", inputs[i].value));
        }
    }
}

bool cli_link_artifact(
    Arena *arena,
    const CliDiagContext *dctx,
    const CliLinkRequest *req
) {
    ProjectTarget pt = req->target.proj_target;
    const char *triple = llvm_triple_for_target(pt);

    /* Stage link outputs in a sibling staging directory using exact final basenames
     * so COFF DLL import libraries record the exact final DLL name, while preserving atomic swap. */
    char *out_dir = cli_path_dirname(arena, req->out_primary_path);
    char *stage_dir = cli_path_join(arena, out_dir, ".solid_stage");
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

    const char **argv = NULL;
    size_t argc = 0;
    size_t cap = 0;
    char *tool = NULL;

    if (pt.os == PROJECT_OS_WINDOWS && pt.abi == PROJECT_ABI_MSVC) {
        char *clang = cli_find_executable(arena, "clang", req->paths->exe_dir, req->paths->solid_home);
        char *lld = cli_find_executable(arena, "lld-link", req->paths->exe_dir, req->paths->solid_home);

        if (clang != NULL) {
            tool = clang;
            push_arg(&argv, &argc, &cap, tool);
            push_arg(&argv, &argc, &cap, fmt_arena(arena, "--target=", triple));
            if (lld != NULL) {
                push_arg(&argv, &argc, &cap, "-fuse-ld=lld");
            }
            if (req->artifact_type == CLI_ARTIFACT_DYLIB) {
                push_arg(&argv, &argc, &cap, "-shared");
            }
            push_link_inputs(arena, &argv, &argc, &cap, req->inputs, req->input_count, false);
            push_arg(&argv, &argc, &cap, req->runtime_lib_path);
            push_arg(&argv, &argc, &cap, "-lkernel32");
            push_arg(&argv, &argc, &cap, "-o");
            push_arg(&argv, &argc, &cap, stage_primary);

            if (req->artifact_type == CLI_ARTIFACT_EXE) {
                if (req->windows_subsystem == PROJECT_WINDOWS_SUBSYSTEM_GUI) {
                    push_arg(&argv, &argc, &cap, "-Wl,/SUBSYSTEM:WINDOWS");
                    push_arg(&argv, &argc, &cap, "-Wl,/ENTRY:mainCRTStartup");
                } else {
                    push_arg(&argv, &argc, &cap, "-Wl,/SUBSYSTEM:CONSOLE");
                }
            } else if (req->artifact_type == CLI_ARTIFACT_DYLIB) {
                if (req->has_entry_exports && stage_implib != NULL) {
                    push_arg(&argv, &argc, &cap, fmt_arena(arena, "-Wl,/IMPLIB:", stage_implib));
                } else {
                    push_arg(&argv, &argc, &cap, "-Wl,/NOIMPLIB");
                }
            }
        } else {
            tool = (lld != NULL)
                       ? lld
                       : cli_find_executable(arena, "link", req->paths->exe_dir, req->paths->solid_home);
            if (tool == NULL) {
                (void)cli_remove_dir_recursive(stage_dir);
                cli_diag_emit_simple(
                    dctx, DIAGNOSTIC_STAGE_LINK, DIAGNOSTIC_SEVERITY_ERROR,
                    CLI_ERROR_TOOL_NOT_FOUND,
                    "no Windows MSVC linker found (tried clang, lld-link, link)"
                );
                return false;
            }
            push_arg(&argv, &argc, &cap, tool);
            push_arg(&argv, &argc, &cap, "/NOLOGO");
            push_arg(&argv, &argc, &cap, "/DEFAULTLIB:libcmt");
            push_arg(&argv, &argc, &cap, "/DEFAULTLIB:oldnames");
            push_arg(&argv, &argc, &cap, fmt_arena(arena, "/OUT:", stage_primary));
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
            push_arg(&argv, &argc, &cap, req->runtime_lib_path);
            push_arg(&argv, &argc, &cap, "kernel32.lib");
        }
    } else if (pt.os == PROJECT_OS_WINDOWS && pt.abi == PROJECT_ABI_GNU) {
        tool = cli_find_executable(arena, "clang", req->paths->exe_dir, req->paths->solid_home);
        bool is_clang = (tool != NULL);
        if (tool == NULL) {
            tool = cli_find_executable(arena, "gcc", req->paths->exe_dir, req->paths->solid_home);
        }
        if (tool == NULL) {
            (void)cli_remove_dir_recursive(stage_dir);
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_LINK, DIAGNOSTIC_SEVERITY_ERROR,
                CLI_ERROR_TOOL_NOT_FOUND, "no Windows GNU linker found (tried clang, gcc)"
            );
            return false;
        }
        push_arg(&argv, &argc, &cap, tool);
        if (is_clang) push_arg(&argv, &argc, &cap, fmt_arena(arena, "--target=", triple));
        if (req->artifact_type == CLI_ARTIFACT_DYLIB) {
            push_arg(&argv, &argc, &cap, "-shared");
        }
        push_link_inputs(arena, &argv, &argc, &cap, req->inputs, req->input_count, false);
        push_arg(&argv, &argc, &cap, req->runtime_lib_path);
        push_arg(&argv, &argc, &cap, "-lkernel32");
        if (req->artifact_type == CLI_ARTIFACT_EXE) {
            push_arg(&argv, &argc, &cap,
                     req->windows_subsystem == PROJECT_WINDOWS_SUBSYSTEM_GUI ? "-mwindows" : "-mconsole");
        }
        push_arg(&argv, &argc, &cap, "-o");
        push_arg(&argv, &argc, &cap, stage_primary);
    } else if (pt.os == PROJECT_OS_LINUX) {
        tool = cli_find_executable(arena, "clang", req->paths->exe_dir, req->paths->solid_home);
        bool is_clang = (tool != NULL);
        if (tool == NULL) {
            tool = cli_find_executable(arena, "cc", req->paths->exe_dir, req->paths->solid_home);
        }
        if (tool == NULL) {
            (void)cli_remove_dir_recursive(stage_dir);
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_LINK, DIAGNOSTIC_SEVERITY_ERROR,
                CLI_ERROR_TOOL_NOT_FOUND, "no Linux linker driver found (tried clang, cc)"
            );
            return false;
        }
        push_arg(&argv, &argc, &cap, tool);
        if (is_clang) push_arg(&argv, &argc, &cap, fmt_arena(arena, "--target=", triple));
        if (req->artifact_type == CLI_ARTIFACT_DYLIB) {
            char soname[256];
            snprintf(soname, sizeof(soname), "-Wl,-soname,lib%s.so", req->output_base_name);
            push_arg(&argv, &argc, &cap, "-shared");
            push_arg(&argv, &argc, &cap, cli_arena_strdup(arena, soname));
        }
        push_link_inputs(arena, &argv, &argc, &cap, req->inputs, req->input_count, false);
        push_arg(&argv, &argc, &cap, req->runtime_lib_path);
        push_arg(&argv, &argc, &cap, "-Wl,-rpath,$ORIGIN");
        push_arg(&argv, &argc, &cap, "-o");
        push_arg(&argv, &argc, &cap, stage_primary);
    } else {
        /* macOS */
        tool = cli_find_executable(arena, "clang", req->paths->exe_dir, req->paths->solid_home);
        bool is_clang = (tool != NULL);
        if (tool == NULL) {
            tool = cli_find_executable(arena, "cc", req->paths->exe_dir, req->paths->solid_home);
        }
        if (tool == NULL) {
            (void)cli_remove_dir_recursive(stage_dir);
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_LINK, DIAGNOSTIC_SEVERITY_ERROR,
                CLI_ERROR_TOOL_NOT_FOUND, "no macOS linker driver found (tried clang, cc)"
            );
            return false;
        }
        push_arg(&argv, &argc, &cap, tool);
        if (is_clang) push_arg(&argv, &argc, &cap, fmt_arena(arena, "--target=", triple));
        if (req->artifact_type == CLI_ARTIFACT_DYLIB) {
            char iname[256];
            snprintf(iname, sizeof(iname), "-Wl,-install_name,@rpath/lib%s.dylib", req->output_base_name);
            push_arg(&argv, &argc, &cap, "-dynamiclib");
            push_arg(&argv, &argc, &cap, cli_arena_strdup(arena, iname));
        }
        push_link_inputs(arena, &argv, &argc, &cap, req->inputs, req->input_count, false);
        push_arg(&argv, &argc, &cap, req->runtime_lib_path);
        push_arg(&argv, &argc, &cap, "-Wl,-rpath,@loader_path");
        push_arg(&argv, &argc, &cap, "-o");
        push_arg(&argv, &argc, &cap, stage_primary);
    }

    CliProcessResult pr = cli_run_process(arena, argv, argc, NULL, true);
    solid_free(argv);

    if (!pr.spawned || pr.exit_code != 0) {
        (void)cli_remove_dir_recursive(stage_dir);
        emit_tool_failure(dctx, CLI_ERROR_LINK_FAILED, "linking", tool, &pr);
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
    (void)cli_remove_dir_recursive(stage_dir);

    if (!move_ok) {
        cli_diag_emit_simple(
            dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
            CLI_ERROR_IO_FAILED, "failed to move linked output into out/ directory"
        );
        return false;
    }
    return true;
}
