#include "cli_internal.h"

#include <stdio.h>
#include <string.h>

static char *extract_ns_rel_dir(Arena *arena, StringView rel_path) {
    if (rel_path.length == 0u || rel_path.data == NULL) {
        return cli_arena_strdup(arena, "");
    }
    const char *p = (const char *)rel_path.data;
    size_t last_slash = rel_path.length;
    for (size_t i = 0u; i < rel_path.length; ++i) {
        if (p[i] == '/') last_slash = i;
    }
    if (last_slash == rel_path.length || last_slash == 0u) {
        return cli_arena_strdup(arena, "");
    }
    return ae_arena_strndup(arena, p, last_slash);
}

static bool ns_list_contains(char *const *list, size_t count, const char *ns_rel) {
    for (size_t i = 0u; i < count; ++i) {
        if (strcmp(list[i], ns_rel) == 0) return true;
    }
    return false;
}

/* ========================================================================= */
/* Entry point called from cli_pipeline.c after semantic analysis            */
/* ========================================================================= */
int cli_run_doc_emit(
    Arena *arena,
    const Project *entry_proj,
    const SemanticUnitInputSlice *entry_units,
    CliTargetSpec target,
    const CliOptions *opts,
    const CliDiagContext *dctx
) {
    /* 1. Filter non-test units & collect unique namespace relative dirs (root "" always included) */
    size_t max_units = entry_units->count;
    DocUnitInput *doc_units = (max_units > 0u)
                                  ? (DocUnitInput *)ae_arena_calloc(arena, max_units, sizeof(DocUnitInput))
                                  : NULL;
    size_t doc_unit_cnt = 0u;

    char **ns_dirs = (char **)ae_arena_calloc(arena, max_units + 1u, sizeof(char *));
    size_t ns_dir_cnt = 0u;
    ns_dirs[ns_dir_cnt++] = cli_arena_strdup(arena, "");

    for (size_t u = 0u; u < entry_units->count; ++u) {
        const SemanticUnitInput *unit = &entry_units->data[u];
        if (unit->is_test_unit || unit->source == NULL || unit->ast == NULL) continue;

        doc_units[doc_unit_cnt].source = unit->source;
        doc_units[doc_unit_cnt].ast = unit->ast;
        doc_units[doc_unit_cnt].rel_path = unit->rel_path;
        doc_unit_cnt += 1u;

        char *ns_rel = extract_ns_rel_dir(arena, unit->rel_path);
        if (!ns_list_contains(ns_dirs, ns_dir_cnt, ns_rel)) {
            ns_dirs[ns_dir_cnt++] = ns_rel;
        }
    }

    /* 2. Read optional <sources.dir>/doc.md and <sources.dir>/<ns>/doc.md overview files */
    char *entry_root = ae_arena_strndup(arena, (const char *)entry_proj->root_dir.data, entry_proj->root_dir.length);
    char *src_rel = (entry_proj->sources_dir.length > 0u)
                        ? ae_arena_strndup(arena, (const char *)entry_proj->sources_dir.data, entry_proj->sources_dir.length)
                        : cli_arena_strdup(arena, "src");
    char *src_root_abs = cli_path_normalize_abs(arena, entry_root, src_rel);

    DocOverviewInput *overviews = (DocOverviewInput *)ae_arena_calloc(arena, ns_dir_cnt, sizeof(DocOverviewInput));
    size_t ov_cnt = 0u;
    for (size_t i = 0u; i < ns_dir_cnt; ++i) {
        const char *ns_rel = ns_dirs[i];
        char *ns_dir = (ns_rel[0] != '\0') ? cli_path_join(arena, src_root_abs, ns_rel) : src_root_abs;
        char *doc_md_path = cli_path_join(arena, ns_dir, "doc.md");
        if (cli_file_exists(doc_md_path)) {
            size_t flen = 0u;
            uint8_t *fbytes = cli_read_file_bytes(arena, doc_md_path, &flen);
            if (fbytes == NULL) {
                char msg[512];
                snprintf(msg, sizeof(msg), "failed to read namespace doc '%s'", doc_md_path);
                cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_IO_FAILED, msg);
                return 1;
            }
            overviews[ov_cnt].ns_rel = ae_string_view_from_cstr(ns_rel);
            overviews[ov_cnt].markdown = (flen > 0u) ? (StringView){fbytes, flen} : (StringView){NULL, 0u};
            ov_cnt += 1u;
        }
    }

    /* 3. Run pure in-memory documentation generator */
    DocOptions doc_opts;
    memset(&doc_opts, 0, sizeof(doc_opts));
    doc_opts.title = entry_proj->build_output;
    doc_opts.target_triple = ae_string_view_from_cstr(target.triple);
    doc_opts.include_internal = opts->doc_internal;
    doc_opts.check_only = opts->doc_check;

    DocGenerateResult res = ae_doc_generate(
        ae_doc_unit_input_slice_make(doc_units, doc_unit_cnt),
        ae_doc_overview_input_slice_make(overviews, ov_cnt),
        &doc_opts,
        arena
    );

    /* 4. Emit warnings mapped to CLI driver warning codes (DRIVER-0020 / DRIVER-0021) */
    for (size_t i = 0u; i < res.diagnostics.count; ++i) {
        Diagnostic d = res.diagnostics.data[i];
        d.stage = DIAGNOSTIC_STAGE_DRIVER;
        if (d.code == (DiagnosticCode)DOC_WARN_MISPLACED_DOC) {
            d.code = (DiagnosticCode)CLI_WARN_MISPLACED_DOC;
        } else if (d.code == (DiagnosticCode)DOC_WARN_DANGLING_DOC) {
            d.code = (DiagnosticCode)CLI_WARN_DANGLING_DOC;
        }
        cli_diag_emit_one(dctx, &d);
    }

    /* 5. Under --check, do not create output dir or write files */
    if (opts->doc_check) {
        return res.ok ? 0 : 1;
    }

    /* 6. Determine output directory from [doc].output (default: "doc" under project root) */
    char *doc_out_rel = (entry_proj->doc_output.length > 0u)
                            ? ae_arena_strndup(
                                  arena,
                                  (const char *)entry_proj->doc_output.data,
                                  entry_proj->doc_output.length
                              )
                            : cli_arena_strdup(arena, "doc");
    char *out_dir = cli_path_normalize_abs(arena, entry_root, doc_out_rel);

    if (cli_file_exists(out_dir) || !cli_mkdir_p(out_dir)) {
        char msg[512];
        snprintf(msg, sizeof(msg), "failed to create doc output directory '%s'", out_dir);
        cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_IO_FAILED, msg);
        return 1;
    }

    /* 7. Write generated Markdown files */
    for (size_t i = 0u; i < res.files.count; ++i) {
        const DocFile *f = &res.files.data[i];
        char *rel_cstr = ae_arena_strndup(arena, (const char *)f->rel_path.data, f->rel_path.length);
        char *out_path = cli_path_join(arena, out_dir, rel_cstr);
        if (!cli_write_file_bytes(out_path, f->content.data, f->content.length)) {
            char msg[512];
            snprintf(msg, sizeof(msg), "failed to write '%s'", out_path);
            cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_IO_FAILED, msg);
            return 1;
        }
    }

    return 0;
}
