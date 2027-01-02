#include "cli_internal.h"

#include <stdio.h>
#include <string.h>

static char *doc_sv_to_cstr(Arena *arena, StringView sv) {
    if (sv.data == NULL || sv.length == 0u) return cli_arena_strdup(arena, "");
    return ae_arena_strndup(arena, (const char *)sv.data, sv.length);
}

static bool doc_has_error_diag(DiagnosticSlice diags) {
    for (size_t i = 0u; i < diags.count; ++i) {
        if (diags.data[i].severity == DIAGNOSTIC_SEVERITY_ERROR) return true;
    }
    return false;
}

static char *doc_resolve_entry_config(Arena *arena, const CliEnv *env, const CliOptions *opts) {
    const char *cwd = (env->cwd != NULL && env->cwd[0] != '\0') ? env->cwd : ".";
    const char *raw = (opts->project_path != NULL) ? opts->project_path : ".";
    char *abs = cli_path_normalize_abs(arena, cwd, raw);
    if (cli_dir_exists(abs)) {
        return cli_path_join(arena, abs, "project.ae.toml");
    }
    const char *base = strrchr(abs, '/');
    base = (base != NULL) ? (base + 1) : abs;
    if (!cli_file_exists(abs) && strcmp(base, "project.ae.toml") != 0) {
        return cli_path_join(arena, abs, "project.ae.toml");
    }
    return abs;
}

static bool doc_str_list_contains(char *const *list, size_t count, const char *s) {
    for (size_t i = 0u; i < count; ++i) {
        if (strcmp(list[i], s) == 0) return true;
    }
    return false;
}

static void doc_str_list_push_unique(
    Arena *arena,
    char ***io_list,
    size_t *io_count,
    size_t *io_cap,
    const char *s
) {
    if (doc_str_list_contains(*io_list, *io_count, s)) return;
    if (*io_count == *io_cap) {
        size_t ncap = (*io_cap == 0u) ? 8u : (*io_cap * 2u);
        char **nl = (char **)ae_malloc(ncap * sizeof(char *));
        if (*io_count > 0u) memcpy(nl, *io_list, *io_count * sizeof(char *));
        ae_free(*io_list);
        *io_list = nl;
        *io_cap = ncap;
    }
    (*io_list)[*io_count] = cli_arena_strdup(arena, s);
    *io_count += 1u;
}

static StringView query_first_segment(const char *q) {
    if (q == NULL || q[0] == '\0') return (StringView){NULL, 0u};
    const char *p = q;
    while (*p != '\0') {
        if (p[0] == ':' && p[1] == ':') break;
        ++p;
    }
    return (StringView){(const uint8_t *)q, (size_t)(p - q)};
}

static bool load_pkg_overviews(
    Arena *arena,
    const CliDiagContext *dctx,
    const Project *proj,
    bool root_only,
    bool skip_root_overview,
    DocOverviewInputSlice *out_overviews
) {
    char *proj_root = doc_sv_to_cstr(arena, proj->root_dir);
    char *src_rel = (proj->sources_dir.length > 0u)
                        ? doc_sv_to_cstr(arena, proj->sources_dir)
                        : cli_arena_strdup(arena, "src");
    char *src_root_abs = cli_path_normalize_abs(arena, proj_root, src_rel);

    char **ns_dirs = NULL;
    size_t ns_cnt = 0u;
    size_t ns_cap = 0u;

    if (!skip_root_overview) {
        doc_str_list_push_unique(arena, &ns_dirs, &ns_cnt, &ns_cap, "");
    }

    if (!root_only) {
        for (size_t u = 0u; u < proj->sources.count; ++u) {
            StringView rel = proj->sources.data[u].rel_path;
            for (size_t i = 0u; i < rel.length; ++i) {
                if (rel.data[i] == '/' && i > 0u) {
                    char *prefix = ae_arena_strndup(arena, (const char *)rel.data, i);
                    doc_str_list_push_unique(arena, &ns_dirs, &ns_cnt, &ns_cap, prefix);
                }
            }
        }
    }

    DocOverviewInput *ovs = (ns_cnt > 0u)
                                ? (DocOverviewInput *)ae_arena_calloc(arena, ns_cnt, sizeof(DocOverviewInput))
                                : NULL;
    size_t ov_cnt = 0u;
    bool ok = true;

    for (size_t i = 0u; i < ns_cnt; ++i) {
        const char *ns_rel = ns_dirs[i];
        char *ns_dir = (ns_rel[0] != '\0') ? cli_path_join(arena, src_root_abs, ns_rel) : src_root_abs;
        char *doc_txt_path = cli_path_join(arena, ns_dir, "doc.txt");
        if (cli_file_exists(doc_txt_path)) {
            size_t flen = 0u;
            uint8_t *fbytes = cli_read_file_bytes(arena, doc_txt_path, &flen);
            if (fbytes == NULL) {
                char msg[512];
                snprintf(msg, sizeof(msg), "failed to read namespace doc '%s'", doc_txt_path);
                cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_IO_FAILED, msg);
                ok = false;
                break;
            }
            ovs[ov_cnt].ns_rel = ae_string_view_from_cstr(ns_rel);
            ovs[ov_cnt].text = (flen > 0u) ? (StringView){fbytes, flen} : (StringView){NULL, 0u};
            ov_cnt += 1u;
        }
    }

    ae_free(ns_dirs);
    if (!ok) return false;
    *out_overviews = ae_doc_overview_input_slice_make(ovs, ov_cnt);
    return true;
}

static bool load_pkg_units(
    Arena *arena,
    SourceManager *sm,
    const CliDiagContext *dctx,
    const Project *proj,
    DocUnitInputSlice *out_units
) {
    size_t scnt = proj->sources.count;
    if (scnt == 0u) {
        *out_units = ae_doc_unit_input_slice_make(NULL, 0u);
        return true;
    }

    DocUnitInput *units = (DocUnitInput *)ae_arena_calloc(arena, scnt, sizeof(DocUnitInput));
    size_t ucnt = 0u;
    bool parse_failed = false;

    for (size_t i = 0u; i < scnt; ++i) {
        const ProjectFile *pf = &proj->sources.data[i];
        char *spath = doc_sv_to_cstr(arena, pf->abs_path);
        const Source *src = ae_source_manager_load_file(sm, spath);
        if (src == NULL) {
            char msg[512];
            snprintf(msg, sizeof(msg), "failed to read source file '%s'", spath);
            cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_IO_FAILED, msg);
            return false;
        }
        SyntaxParseResult pr = ae_syntax_parse_ex(src, true, arena);
        if (pr.diagnostics.count > 0u) {
            cli_diag_emit_slice(dctx, pr.diagnostics);
        }
        if (pr.program == NULL || doc_has_error_diag(pr.diagnostics)) {
            parse_failed = true;
            continue;
        }
        units[ucnt].source = src;
        units[ucnt].ast = pr.program;
        units[ucnt].rel_path = pf->rel_path;
        ucnt += 1u;
    }

    if (parse_failed) return false;
    *out_units = ae_doc_unit_input_slice_make(units, ucnt);
    return true;
}

typedef struct DocDepEntry {
    StringView dep_key;
    const Project *project;
    bool is_test_dep;
    bool need_parse;
} DocDepEntry;

/* ========================================================================= */
/* Standalone `ae doc` entry point (zero semantic analysis, zero disk write) */
/* ========================================================================= */
int cli_run_doc_cmd(
    Arena *arena,
    const CliOptions *opts,
    const CliEnv *env,
    const CliDiagContext *dctx
) {
    /* 1. Resolve target triple */
    CliTargetSpec target;
    if (opts->target_str != NULL) {
        if (!cli_parse_target_triple(opts->target_str, &target)) {
            char msg[256];
            snprintf(msg, sizeof(msg), "unsupported target triple '%s'", opts->target_str);
            cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_UNSUPPORTED_TARGET, msg);
            return 1;
        }
    } else {
        target = cli_host_target();
    }

    /* 2. Resolve AE_HOME, core, repo (strictly via AE_HOME / exe_dir fallback) */
    CliResolvedPaths paths;
    char err_buf[512];
    if (!cli_resolve_paths(arena, env, opts, target, &paths, true, err_buf, sizeof(err_buf))) {
        cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_CORE_NOT_FOUND, err_buf);
        return 1;
    }

    char *entry_cfg = doc_resolve_entry_config(arena, env, opts);
    char *core_cfg = cli_path_join(arena, paths.core_dir, "project.ae.toml");

    SourceManager *sm = ae_source_manager_create();
    int exit_code = 1;

    ProjectLoadOptions pl_opts;
    pl_opts.target = target.proj_target;
    pl_opts.mode = opts->mode;
    pl_opts.kind = PROJECT_BUILD_KIND_NORMAL;
    pl_opts.repo_root = ae_string_view_from_cstr(paths.repo_dir);

    /* 3. Load entry project normal graph + test graph (to discover when = { test = true } deps) */
    ProjectLoadResult norm_plr = ae_project_load(entry_cfg, &pl_opts, sm, arena);
    if (norm_plr.graph == NULL || doc_has_error_diag(norm_plr.diagnostics)) {
        cli_diag_emit_slice(dctx, norm_plr.diagnostics);
        goto cleanup;
    }

    ProjectLoadOptions test_pl_opts = pl_opts;
    test_pl_opts.kind = PROJECT_BUILD_KIND_TEST;
    ProjectLoadResult test_plr = ae_project_load(entry_cfg, &test_pl_opts, sm, arena);

    ProjectLoadResult core_plr = ae_project_load(core_cfg, &pl_opts, sm, arena);
    if (core_plr.graph == NULL || doc_has_error_diag(core_plr.diagnostics)) {
        cli_diag_emit_slice(dctx, core_plr.diagnostics);
        goto cleanup;
    }

    const Project *norm_entry = norm_plr.graph->entry_project;
    const Project *test_entry = (test_plr.graph != NULL && !doc_has_error_diag(test_plr.diagnostics))
                                    ? test_plr.graph->entry_project
                                    : NULL;
    const Project *core_proj = core_plr.graph->entry_project;

    /* 4. Merge direct dependencies (normal deps + test-only deps marked is_test_dep = true) */
    size_t max_deps = norm_entry->dependencies.count +
                      (test_entry != NULL ? test_entry->dependencies.count : 0u);
    DocDepEntry *deps = (max_deps > 0u)
                            ? (DocDepEntry *)ae_arena_calloc(arena, max_deps, sizeof(DocDepEntry))
                            : NULL;
    size_t dep_cnt = 0u;

    for (size_t i = 0u; i < norm_entry->dependencies.count; ++i) {
        deps[dep_cnt].dep_key = norm_entry->dependencies.data[i].key;
        deps[dep_cnt].project = norm_entry->dependencies.data[i].target;
        deps[dep_cnt].is_test_dep = false;
        deps[dep_cnt].need_parse = false;
        dep_cnt += 1u;
    }
    if (test_entry != NULL) {
        for (size_t i = 0u; i < test_entry->dependencies.count; ++i) {
            StringView tk = test_entry->dependencies.data[i].key;
            bool exists = false;
            for (size_t j = 0u; j < dep_cnt; ++j) {
                if (ae_string_view_equal(deps[j].dep_key, tk)) {
                    exists = true;
                    break;
                }
            }
            if (!exists) {
                deps[dep_cnt].dep_key = tk;
                deps[dep_cnt].project = test_entry->dependencies.data[i].target;
                deps[dep_cnt].is_test_dep = true;
                deps[dep_cnt].need_parse = false;
                dep_cnt += 1u;
            }
        }
    }

    /* 5. Determine lazily which packages need AST parsing */
    bool need_core_parse = (opts->doc_query_count == 0u);
    for (size_t qi = 0u; qi < opts->doc_query_count; ++qi) {
        StringView seg0 = query_first_segment(opts->doc_queries[qi]);
        if (seg0.length == 0u ||
            ae_string_view_equal(seg0, AE_STRING_VIEW_LIT(".")) ||
            ae_string_view_equal(seg0, AE_STRING_VIEW_LIT("core"))) {
            continue;
        }
        bool matched_dep = false;
        for (size_t d = 0u; d < dep_cnt; ++d) {
            if (ae_string_view_equal(deps[d].dep_key, seg0)) {
                deps[d].need_parse = true;
                matched_dep = true;
                break;
            }
        }
        if (!matched_dep) {
            need_core_parse = true;
        }
    }

    /* 6. Assemble DocPackageInput array (index 0 = core, 1..dep_cnt = direct dependencies) */
    size_t pkg_cnt = 1u + dep_cnt;
    DocPackageInput *pkgs = (DocPackageInput *)ae_arena_calloc(arena, pkg_cnt, sizeof(DocPackageInput));

    pkgs[0].dep_key = (StringView){NULL, 0u};
    pkgs[0].is_core = true;
    pkgs[0].is_test_dep = false;
    if (need_core_parse) {
        if (!load_pkg_units(arena, sm, dctx, core_proj, &pkgs[0].units)) {
            goto cleanup;
        }
        if (!load_pkg_overviews(arena, dctx, core_proj, false, true, &pkgs[0].overviews)) {
            goto cleanup;
        }
    }

    for (size_t d = 0u; d < dep_cnt; ++d) {
        DocPackageInput *pi = &pkgs[1u + d];
        pi->dep_key = deps[d].dep_key;
        pi->is_core = false;
        pi->is_test_dep = deps[d].is_test_dep;
        if (deps[d].need_parse) {
            if (!load_pkg_units(arena, sm, dctx, deps[d].project, &pi->units)) {
                goto cleanup;
            }
            if (!load_pkg_overviews(arena, dctx, deps[d].project, false, false, &pi->overviews)) {
                goto cleanup;
            }
        } else if (opts->doc_query_count == 0u) {
            /* Root view only needs each dependency's root src/doc.txt */
            if (!load_pkg_overviews(arena, dctx, deps[d].project, true, false, &pi->overviews)) {
                goto cleanup;
            }
        }
    }

    /* 7. Execute query & write straight to stdout */
    StringView *q_svs = (opts->doc_query_count > 0u)
                            ? (StringView *)ae_arena_calloc(arena, opts->doc_query_count, sizeof(StringView))
                            : NULL;
    for (size_t qi = 0u; qi < opts->doc_query_count; ++qi) {
        q_svs[qi] = ae_string_view_from_cstr(opts->doc_queries[qi]);
    }

    DocQueryResult res = ae_doc_query(
        ae_doc_package_input_slice_make(pkgs, pkg_cnt),
        ae_doc_query_slice_make(q_svs, opts->doc_query_count),
        arena
    );

    FILE *out = (env->out_stream != NULL) ? env->out_stream : stdout;
    if (res.output.length > 0u && res.output.data != NULL) {
        fwrite(res.output.data, 1u, res.output.length, out);
    }

    exit_code = 0;

cleanup:
    ae_source_manager_destroy(sm);
    return exit_code;
}
