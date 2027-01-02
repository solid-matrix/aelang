#include "project_internal.h"

AE_SLICE_DEFINE(ProjectDependencySlice, ae_project_dependency_slice, ProjectDependency)
AE_SLICE_DEFINE(ProjectEmbedSlice, ae_project_embed_slice, ProjectEmbed)
AE_SLICE_DEFINE(ProjectFileSlice, ae_project_file_slice, ProjectFile)
AE_SLICE_DEFINE(ProjectLibrarySlice, ae_project_library_slice, ProjectLibrary)
AE_SLICE_DEFINE(ProjectCopyMappingSlice, ae_project_copy_mapping_slice, ProjectCopyMapping)
AE_SLICE_DEFINE(ProjectSlice, ae_project_slice, const Project *)

AE_VECTOR_DEFINE(GlobItemVector, glob_item_vector, GlobItem)
AE_VECTOR_DEFINE(SelectRuleVector, select_rule_vector, ParsedSelectRule)
AE_VECTOR_DEFINE(LibraryRuleVector, lib_rule_vector, ParsedLibraryRule)
AE_VECTOR_DEFINE(TargetPatternVector, target_pat_vector, TargetPattern)
AE_VECTOR_DEFINE(DepDeclVector, dep_decl_vector, ParsedDepDecl)
AE_VECTOR_DEFINE(EmbedDeclVector, embed_decl_vector, ParsedEmbedDecl)
AE_VECTOR_DEFINE(ActiveDepEdgeVector, active_dep_vector, ActiveDepEdge)
AE_VECTOR_DEFINE(ParsedProjectPtrVector, parsed_proj_vector, ParsedProject *)
AE_VECTOR_DEFINE(ProjectDependencyVector, proj_dep_vector, ProjectDependency)
AE_VECTOR_DEFINE(ProjectEmbedVector, proj_embed_vector, ProjectEmbed)
AE_VECTOR_DEFINE(ProjectFileVector, proj_file_vector, ProjectFile)
AE_VECTOR_DEFINE(ProjectLibraryVector, proj_lib_vector, ProjectLibrary)
AE_VECTOR_DEFINE(ProjectCopyMappingVector, proj_copy_vector, ProjectCopyMapping)
AE_VECTOR_DEFINE(ProjectPtrVector, proj_ptr_vector, const Project *)
AE_VECTOR_DEFINE(InternalCopyVector, internal_copy_vector, InternalCopyItem)

void loader_fail(
    Loader *l,
    ProjectDiagnosticCode code,
    const Source *source,
    Span span
) {
    if (l->has_error) {
        return;
    }
    l->has_error = true;
    l->error.stage = DIAGNOSTIC_STAGE_PROJECT;
    l->error.severity = DIAGNOSTIC_SEVERITY_ERROR;
    l->error.code = (DiagnosticCode)code;
    l->error.source = source;
    l->error.span = source != NULL ? span : (Span){0, 0};
    l->error.message = (StringView){NULL, 0};
}

Span line_span_in_source(const Source *src, int lineno) {
    if (src == NULL || lineno <= 0 || (size_t)lineno > src->line_count) {
        return (Span){0, 0};
    }
    size_t idx = (size_t)(lineno - 1);
    size_t begin = src->line_starts[idx];
    size_t end = (idx + 1 < src->line_count) ? src->line_starts[idx + 1] : src->content.length;
    while (end > begin && (src->content.data[end - 1] == '\n' || src->content.data[end - 1] == '\r')) {
        --end;
    }
    return ae_span_make(begin, end);
}

StringView dup_sv(Arena *arena, StringView s) {
    if (!s.length) return (StringView){0};
    char *copy = ae_arena_strndup(arena, (const char *)s.data, s.length);
    return (StringView){(const uint8_t *)copy, s.length};
}

static void validate_options_or_abort(const ProjectLoadOptions *opts) {
    if (opts->target.os < PROJECT_OS_LINUX || opts->target.os > PROJECT_OS_MACOS) abort();
    if (opts->target.arch < PROJECT_ARCH_X86 || opts->target.arch > PROJECT_ARCH_AARCH64) abort();
    if (opts->target.abi < PROJECT_ABI_GNU || opts->target.abi > PROJECT_ABI_DARWIN) abort();
    if (opts->mode < PROJECT_BUILD_MODE_DEBUG || opts->mode > PROJECT_BUILD_MODE_RELEASE) abort();
    if (opts->kind < PROJECT_BUILD_KIND_NORMAL || opts->kind > PROJECT_BUILD_KIND_TEST) abort();
    if (!ae_string_view_is_valid(opts->repo_root)) abort();
}

void set_site(Loader *l, const Source *src, StringView field, StringView path) {
    l->primary = (ProjectErrorSite){ae_string_view_from_cstr(src->path), field, path};
}

static ProjectErrorSite clone_site(Arena *a, ProjectErrorSite site) {
    return (ProjectErrorSite){dup_sv(a, site.config_path), dup_sv(a, site.field), dup_sv(a, site.path)};
}

static StringView run_directory(Arena *a, StringView output, const ProjectLoadOptions *opts) {
    static const char *const os[] = {"linux", "windows", "macos"};
    static const char *const arch[] = {"x86", "x86_64", "aarch64"};
    static const char *const abi[] = {"gnu", "musl", "msvc", "darwin"};
    char suffix[64];
    ProjectTarget t = opts->target;
    snprintf(suffix, sizeof(suffix), "%s-%s-%s/%s/%s", os[t.os], arch[t.arch], abi[t.abi],
             opts->mode == PROJECT_BUILD_MODE_DEBUG ? "debug" : "release",
             opts->kind == PROJECT_BUILD_KIND_TEST ? "test" : "out");
    return ae_project_path_join(a, output, ae_string_view_from_cstr(suffix));
}

static bool collides(const ProjectLoadOptions *opts, StringView a, StringView b) {
    if (ae_project_dirs_overlap(a, b)) return true;
    if (opts->target.os != PROJECT_OS_WINDOWS && opts->target.os != PROJECT_OS_MACOS) return false;
    StringView shorter = a.length <= b.length ? a : b;
    StringView longer = a.length <= b.length ? b : a;
    return (shorter.length == longer.length || longer.data[shorter.length] == '/') &&
           ae_project_path_equal_ci(shorter, (StringView){longer.data, shorter.length});
}

typedef struct Destination {
    StringView path;
    StringView real;
    ProjectErrorSite site;
    ProjectFileId id;
    bool exists;
} Destination;

static bool check_destinations(Loader *l, const ProjectGraph *graph) {
    const Project *entry = graph->entry_project;
    bool test = l->options->kind == PROJECT_BUILD_KIND_TEST;
    size_t n = graph->all_copy_mappings.count;
    Destination *items = ae_arena_calloc(l->scratch, n + 1, sizeof(*items));
    size_t count = 0;
    if (test) {
        const char *suffix = l->options->target.os == PROJECT_OS_WINDOWS ? "-test.exe" : "-test";
        size_t length = entry->build_output.length + strlen(suffix);
        char *name = ae_arena_malloc(l->scratch, length + 1);
        snprintf(name, length + 1, "%s%s", (const char *)entry->build_output.data, suffix);
        items[count++].path = ae_string_view_from_cstr(name);
    }
    for (size_t i = 0; i < n; ++i) items[count++].path = graph->all_copy_mappings.data[i].dst_rel_path;

    StringView run;
    set_site(l, entry->config_source, AE_STRING_VIEW_LIT("build.dir"), graph->run_dir);
    if (!ae_project_fs_resolve_parent(l->scratch, graph->run_dir, &run)) {
        loader_fail(l, PROJECT_ERROR_FILE_ACCESS, entry->config_source, (Span){0});
        return false;
    }
    if (run.length <= l->real_output.length || !ae_project_dirs_overlap(run, l->real_output)) {
        loader_fail(l, PROJECT_ERROR_PATH_ESCAPES_ROOT, entry->config_source, (Span){0});
        return false;
    }
    if (!n) return true;
    for (size_t i = 0; i < count; ++i) {
        Destination *d = &items[i];
        const Source *src = entry->config_source;
        StringView field = AE_STRING_VIEW_LIT("build.output");
        if (!test || i) {
            ProjectCopyMapping m = graph->all_copy_mappings.data[i - (test ? 1 : 0)];
            src = m.config_source;
            char *buf = ae_arena_malloc(l->scratch, 64);
            snprintf(buf, 64, "copy_to_output.select[%zu]", m.rule_index);
            field = ae_string_view_from_cstr(buf);
        }
        StringView abs = ae_project_path_join(l->scratch, graph->run_dir, d->path);
        set_site(l, src, field, abs);
        d->site = l->primary;
        if (!ae_project_fs_resolve_parent(l->scratch, abs, &d->real)) {
            loader_fail(l, PROJECT_ERROR_FILE_ACCESS, src, (Span){0});
            return false;
        }
        if (d->real.length <= run.length || !ae_project_dirs_overlap(run, d->real)) {
            loader_fail(l, PROJECT_ERROR_PATH_ESCAPES_ROOT, src, (Span){0});
            return false;
        }
        d->exists = ae_project_fs_file_id((const char *)abs.data, &d->id);
        for (size_t j = 0; j < i; ++j) {
            const Destination *other = &items[j];
            if (collides(l->options, d->path, other->path) || collides(l->options, d->real, other->real) ||
                (d->exists && other->exists && d->id.index == other->id.index && d->id.volume == other->id.volume)) {
                l->related = other->site;
                loader_fail(l, test && j == 0 ? PROJECT_ERROR_COPY_ARTIFACT_CONFLICT : PROJECT_ERROR_COPY_TARGET_CONFLICT,
                            src, (Span){0});
                return false;
            }
        }
    }
    return true;
}

static const ProjectGraph *assemble(Loader *l, const size_t *topo_order) {
    Arena *scratch = l->scratch;
    Arena *result_arena = l->result_arena;
    size_t topo_count = l->loaded.count;
    /* Allocate final Project structs in result_arena indexed by loaded index */
    Project **final_by_loaded = (Project **)ae_arena_calloc(scratch, l->loaded.count, sizeof(Project *));
    for (size_t i = 0; i < topo_count; ++i) {
        size_t idx = topo_order[i];
        final_by_loaded[idx] = (Project *)ae_arena_calloc(result_arena, 1, sizeof(Project));
    }

    ProjectPtrVector final_projects = proj_ptr_vector_make(scratch);
    ProjectCopyMappingVector all_copies = proj_copy_vector_make(scratch);

    for (size_t i = 0; i < topo_count; ++i) {
        size_t idx = topo_order[i];
        const ParsedProject *pp = l->loaded.data[idx];
        bool is_entry = (idx == 0);
        Project *fp = final_by_loaded[idx];

        fp->config_source = pp->config_source;
        fp->name = dup_sv(result_arena, pp->name);
        fp->version = dup_sv(result_arena, pp->version);
        fp->root_dir = dup_sv(result_arena, pp->root_dir);
        fp->sources_dir = dup_sv(result_arena, pp->sources_dir);
        fp->doc_output = dup_sv(result_arena, pp->doc_output);
        fp->build_output = dup_sv(result_arena, pp->build_output);
        fp->build_dir = dup_sv(result_arena, pp->build_dir);
        fp->is_entry = is_entry;
        fp->windows_subsystem = pp->windows_subsystem;
        if (!select_inputs(l, pp, fp)) return NULL;
        for (size_t j = 0; j < fp->copy_mappings.count; ++j) proj_copy_vector_push(&all_copies, fp->copy_mappings.data[j]);
        /* Active direct dependencies sorted by key */
        if (pp->active_deps.count > 0) {
            ProjectDependencyVector dvec = proj_dep_vector_make(scratch);
            for (size_t e = 0; e < pp->active_deps.count; ++e) {
                proj_dep_vector_push(
                    &dvec,
                    (ProjectDependency){
                        dup_sv(result_arena, pp->active_deps.data[e].key),
                        final_by_loaded[pp->active_deps.data[e].target_idx],
                    }
                );
            }
            fp->dependencies = ae_project_dependency_slice_clone(
                result_arena, ae_project_dependency_slice_make(dvec.data, dvec.count)
            );
        }

        proj_ptr_vector_push(&final_projects, fp);
    }

    ProjectGraph *graph = (ProjectGraph *)ae_arena_calloc(result_arena, 1, sizeof(ProjectGraph));
    graph->entry_project = final_by_loaded[0];
    graph->projects = ae_project_slice_clone(
        result_arena, ae_project_slice_make(final_projects.data, final_projects.count)
    );
    if (all_copies.count > 0) {
        graph->all_copy_mappings = ae_project_copy_mapping_slice_clone(
            result_arena, ae_project_copy_mapping_slice_make(all_copies.data, all_copies.count)
        );
    }
    graph->output_root = dup_sv(result_arena, l->output_root);
    graph->run_dir = run_directory(result_arena, graph->output_root, l->options);
    return check_destinations(l, graph) ? graph : NULL;
}

ProjectLoadResult ae_project_load(
    const char *config_path,
    const ProjectLoadOptions *options,
    SourceManager *source_manager,
    Arena *result_arena
) {
    if (config_path == NULL || options == NULL || source_manager == NULL || result_arena == NULL) {
        abort();
    }
    validate_options_or_abort(options);

    Arena *scratch = ae_arena_create();
    Loader loader = {
        .options = options,
        .sm = source_manager,
        .result_arena = result_arena,
        .scratch = scratch,
        .loaded = parsed_proj_vector_make(scratch),
        .has_error = false,
    };

    ProjectLoadResult result = {0};
    size_t *order = NULL;
    if (!valid_repo_root(options->repo_root)) {
        loader.primary = (ProjectErrorSite){ae_string_view_from_cstr(config_path),
                                            AE_STRING_VIEW_LIT("repo_root"), options->repo_root};
        loader_fail(&loader, PROJECT_ERROR_INVALID_REPO_PATH, NULL, (Span){0});
    } else if (load_and_parse_project(&loader, config_path, true) >= 0 && resolve_graph(&loader, &order)) {
        result.graph = assemble(&loader, order);
    }
    if (!result.graph) {
        if (!loader.has_error) abort();
        Diagnostic *error = ae_arena_malloc(result_arena, sizeof(*error));
        *error = loader.error;
        result.diagnostics = ae_diagnostic_slice_make(error, 1);
        result.primary = clone_site(result_arena, loader.primary);
        result.related = clone_site(result_arena, loader.related);
    }
    ae_arena_destroy(scratch);
    return result;
}
