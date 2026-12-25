#include "project_internal.h"

static bool inside(StringView root, StringView path) {
    return root.length <= path.length && solid_project_dirs_overlap(root, path);
}

static bool fail(Loader *l, const ParsedProject *p, ProjectDiagnosticCode code) {
    loader_fail(l, code, p->config_source, (Span){0});
    return false;
}

static bool conflict(Loader *l, const ParsedProject *p, const ParsedProject *owner, ProjectDiagnosticCode code) {
    l->related = (ProjectErrorSite){solid_string_view_from_cstr(owner->config_source->path),
                                    SOLID_STRING_VIEW_LIT("build.dir"), owner->build_dir};
    return fail(l, p, code);
}

static bool check_input(Loader *l, const ParsedProject *p, StringView abs, StringView local_output,
                        bool directory, bool active) {
    l->primary.path = abs;
    StringView real;
    if (!solid_project_fs_resolve_parent(l->scratch, abs, &real)) return fail(l, p, PROJECT_ERROR_FILE_ACCESS);
    if (!inside(p->root_dir, real)) return fail(l, p, PROJECT_ERROR_PATH_ESCAPES_ROOT);
    if (inside(local_output, real) || (directory && inside(real, local_output))) {
        return conflict(l, p, p, PROJECT_ERROR_DIRECTORY_OVERLAP);
    }
    if (active && (inside(l->output_root, abs) || inside(l->real_output, real) ||
                   (directory && (inside(abs, l->output_root) || inside(real, l->real_output))))) {
        return conflict(l, p, l->loaded.data[0], PROJECT_ERROR_INPUT_OUTPUT_CONFLICT);
    }
    return true;
}

static bool has_positive(const ParsedSelectRule *rule) {
    for (size_t i = 0; i < rule->files.count; ++i) {
        if (!rule->files.data[i].is_negated) return true;
    }
    return false;
}

static void ordered_set_apply_glob(
    StringViewVector *selected,
    const StringViewVector *all_files,
    GlobItem g
) {
    if (!g.is_negated) {
        for (size_t i = 0; i < all_files->count; ++i) {
            StringView f = all_files->data[i];
            if (!solid_project_glob_match(g.body, f)) continue;
            bool exists = false;
            for (size_t k = 0; k < selected->count; ++k) {
                if (solid_string_view_equal(selected->data[k], f)) {
                    exists = true;
                    break;
                }
            }
            if (!exists) {
                sv_vector_push(selected, f);
            }
        }
    } else {
        size_t w = 0;
        for (size_t k = 0; k < selected->count; ++k) {
            if (!solid_project_glob_match(g.body, selected->data[k])) {
                selected->data[w++] = selected->data[k];
            }
        }
        selected->count = w;
    }
}

static bool validate_sl_files_and_dirs(
    Loader *l,
    const Source *src,
    const StringViewVector *rel_files
) {
    for (size_t i = 0; i < rel_files->count; ++i) {
        StringView f = rel_files->data[i];
        l->primary.path = f;
        if (!solid_string_view_ends_with(f, SOLID_STRING_VIEW_LIT(".sl"))) {
            loader_fail(l, PROJECT_ERROR_NON_SL_SOURCE_FILE, src, (Span){0, 0});
            return false;
        }
        /* Validate every parent directory segment (excluding file name) */
        size_t pos = 0;
        for (;;) {
            size_t slash = SIZE_MAX;
            for (size_t k = pos; k < f.length; ++k) {
                if (f.data[k] == '/') {
                    slash = k;
                    break;
                }
            }
            if (slash == SIZE_MAX) {
                break; /* last segment is file name */
            }
            StringView seg = {f.data + pos, slash - pos};
            if (!solid_project_is_valid_ident(seg) || solid_project_is_keyword(seg)) {
                loader_fail(l, PROJECT_ERROR_INVALID_NAMESPACE_DIR_NAME, src, (Span){0, 0});
                return false;
            }
            pos = slash + 1;
        }
    }
    return true;
}


static bool copy_rules(Loader *l, const ParsedProject *p, bool is_entry, StringView real_dir,
                       StringViewVector all_files, InternalCopyVector *out_items) {
    for (size_t r = 0; r < p->copy_select.count; ++r) {
        const ParsedSelectRule *rule = &p->copy_select.data[r];
        if (!eval_when(&rule->when, l->options, is_entry)) {
            continue;
        }
        if (!has_positive(rule)) {
            size_t w = 0;
            for (size_t k = 0; k < out_items->count; ++k) {
                bool removed = false;
                for (size_t fi = 0; fi < rule->files.count; ++fi) {
                    if (solid_project_glob_match(rule->files.data[fi].body, out_items->data[k].src_rel)) {
                        removed = true;
                        break;
                    }
                }
                if (!removed) {
                    out_items->data[w++] = out_items->data[k];
                }
            }
            out_items->count = w;
            continue;
        }

        StringViewVector rule_sel = sv_vector_make(l->scratch);
        for (size_t fi = 0; fi < rule->files.count; ++fi) {
            ordered_set_apply_glob(&rule_sel, &all_files, rule->files.data[fi]);
        }

        for (size_t k = 0; k < rule_sel.count; ++k) {
            StringView rel = rule_sel.data[k];
            StringView mapped_rel = rel;
            if (rule->has_strip_prefix && !solid_string_view_equal(rule->strip_prefix, SOLID_STRING_VIEW_LIT("."))) {
                if (rel.length <= rule->strip_prefix.length ||
                    !solid_string_view_starts_with(rel, rule->strip_prefix) ||
                    rel.data[rule->strip_prefix.length] != '/') {
                    char *field = solid_arena_malloc(l->scratch, 64);
                    snprintf(field, 64, "copy_to_output.select[%zu]", r);
                    set_site(l, p->config_source, solid_string_view_from_cstr(field), rel);
                    loader_fail(l, PROJECT_ERROR_STRIP_PREFIX_MISMATCH, p->config_source, (Span){0, 0});
                    return false;
                }
                mapped_rel = (StringView){
                    rel.data + rule->strip_prefix.length + 1,
                    rel.length - rule->strip_prefix.length - 1,
                };
            }
            StringView dst_rel = solid_string_view_equal(rule->to, SOLID_STRING_VIEW_LIT("."))
                                     ? mapped_rel
                                     : solid_project_path_join(l->scratch, rule->to, mapped_rel);
            StringView src_abs = solid_project_path_join(l->scratch, real_dir, rel);
            internal_copy_vector_push(out_items, (InternalCopyItem){rel, src_abs, dst_rel, r});
        }
    }
    return true;
}


typedef struct Selection {
    StringView field;
    StringView dir;
    const SelectRuleVector *rules;
    bool enabled;
    ProjectFileSlice *files_out;
} Selection;

static bool select_source_group(Loader *l, const ParsedProject *p, Project *out, const Selection *group,
                                StringView local_output) {
    const SelectRuleVector *rules = group->rules;
    bool active = false;
    for (size_t r = 0; group->enabled && r < rules->count; ++r) {
        const ParsedSelectRule *rule = &rules->data[r];
        if (eval_when(&rule->when, l->options, out->is_entry) && has_positive(rule)) {
            active = true;
            break;
        }
    }
    StringView dir = solid_project_path_join(l->scratch, p->root_dir, group->dir);
    set_site(l, p->config_source, group->field, dir);
    if (!check_input(l, p, dir, local_output, true, active)) return false;
    if (!active) return true;
    if (!solid_project_fs_is_directory((const char *)dir.data)) return fail(l, p, PROJECT_ERROR_DIRECTORY_NOT_FOUND);

    StringViewVector files = sv_vector_make(l->scratch);
    if (!solid_project_fs_collect_files(l->scratch, dir, NULL, 0, &files)) {
        return fail(l, p, PROJECT_ERROR_FILE_ACCESS);
    }

    Arena *a = l->result_arena;
    StringViewVector selected = sv_vector_make(l->scratch);
    for (size_t r = 0; r < rules->count; ++r) {
        const ParsedSelectRule *rule = &rules->data[r];
        if (!eval_when(&rule->when, l->options, out->is_entry)) continue;
        for (size_t i = 0; i < rule->files.count; ++i) {
            ordered_set_apply_glob(&selected, &files, rule->files.data[i]);
        }
    }
    for (size_t i = 0; i < selected.count; ++i) {
        StringView abs = solid_project_path_join(l->scratch, dir, selected.data[i]);
        if (!check_input(l, p, abs, local_output, false, true)) return false;
    }
    if (!validate_sl_files_and_dirs(l, p->config_source, &selected)) return false;
    ProjectFileVector resolved_files = proj_file_vector_make(l->scratch);
    for (size_t i = 0; i < selected.count; ++i) {
        StringView rel = selected.data[i];
        StringView abs = solid_project_path_join(a, dir, rel);
        proj_file_vector_push(&resolved_files, (ProjectFile){abs, dup_sv(a, rel)});
    }
    *group->files_out = solid_project_file_slice_clone(a,
        solid_project_file_slice_make(resolved_files.data, resolved_files.count));
    return true;
}

static bool check_pattern_prefixes(
    Loader *l,
    const ParsedProject *p,
    StringView field,
    const GlobItemVector *files,
    StringView local_output,
    bool active
) {
    for (size_t fi = 0; fi < files->count; ++fi) {
        if (files->data[fi].is_negated) continue;
        StringView pfx = solid_project_glob_literal_prefix(files->data[fi].body);
        if (pfx.length == 0) continue;
        StringView abs_pfx = solid_project_path_join(l->scratch, p->root_dir, pfx);
        set_site(l, p->config_source, field, abs_pfx);
        StringView real_pfx;
        if (!solid_project_fs_resolve_parent(l->scratch, abs_pfx, &real_pfx)) {
            return fail(l, p, PROJECT_ERROR_FILE_ACCESS);
        }
        if (!inside(p->root_dir, real_pfx)) {
            return fail(l, p, PROJECT_ERROR_PATH_ESCAPES_ROOT);
        }
        if (inside(local_output, real_pfx)) {
            return conflict(l, p, p, PROJECT_ERROR_DIRECTORY_OVERLAP);
        }
        if (active && (inside(l->output_root, abs_pfx) || inside(l->real_output, real_pfx))) {
            return conflict(l, p, l->loaded.data[0], PROJECT_ERROR_INPUT_OUTPUT_CONFLICT);
        }
    }
    return true;
}

typedef struct SeenRuleKey {
    StringView key;
    size_t rule_index;
} SeenRuleKey;

static bool select_libraries(
    Loader *l,
    const ParsedProject *p,
    Project *out,
    StringView local_output
) {
    if (p->libraries_select.count == 0) {
        return true;
    }
    ProjectLibraryVector libs = proj_lib_vector_make(l->scratch);
    SeenRuleKey *seen = (SeenRuleKey *)solid_arena_calloc(
        l->scratch, p->libraries_select.count, sizeof(SeenRuleKey)
    );
    size_t seen_count = 0;
    Arena *a = l->result_arena;

    for (size_t r = 0; r < p->libraries_select.count; ++r) {
        const ParsedLibraryRule *rule = &p->libraries_select.data[r];
        char *field_buf = solid_arena_malloc(l->scratch, 64);
        snprintf(field_buf, 64, "libraries.select[%zu]", r);
        StringView field = solid_string_view_from_cstr(field_buf);
        bool active = eval_when(&rule->when, l->options, out->is_entry);
        StringView abs_path = {NULL, 0};

        if (rule->source == PROJECT_LIBRARY_SOURCE_PATH) {
            abs_path = solid_project_path_join(l->scratch, p->root_dir, rule->norm_rel_path);
            set_site(l, p->config_source, field, abs_path);
            if (!check_input(l, p, abs_path, local_output, false, active)) {
                return false;
            }
        }
        if (!active) {
            continue;
        }
        if (rule->key.length > 0) {
            for (size_t si = 0; si < seen_count; ++si) {
                if (solid_string_view_equal(seen[si].key, rule->key)) {
                    char *rel_field = solid_arena_malloc(l->scratch, 64);
                    snprintf(rel_field, 64, "libraries.select[%zu]", seen[si].rule_index);
                    set_site(l, p->config_source, field, rule->key);
                    l->related = (ProjectErrorSite){
                        solid_string_view_from_cstr(p->config_source->path),
                        solid_string_view_from_cstr(rel_field),
                        rule->key,
                    };
                    loader_fail(l, PROJECT_ERROR_DUPLICATE_LIBRARY_KEY, p->config_source,
                                line_span_in_source(p->config_source, rule->lineno));
                    return false;
                }
            }
            seen[seen_count++] = (SeenRuleKey){rule->key, r};
        }
        if (rule->kind == PROJECT_LIBRARY_FRAMEWORK && l->options->target.os != PROJECT_OS_MACOS) {
            set_site(l, p->config_source, field, (StringView){0});
            loader_fail(
                l,
                PROJECT_ERROR_UNSUPPORTED_FRAMEWORK_TARGET,
                p->config_source,
                line_span_in_source(p->config_source, rule->kind_lineno)
            );
            return false;
        }

        ProjectLibrary entry = {0};
        entry.key = dup_sv(a, rule->key);
        entry.kind = rule->kind;
        entry.source = rule->source;

        if (rule->source == PROJECT_LIBRARY_SOURCE_PATH) {
            if (!solid_project_fs_is_regular_file((const char *)abs_path.data)) {
                set_site(l, p->config_source, field, abs_path);
                loader_fail(
                    l,
                    PROJECT_ERROR_LIBRARY_NOT_FOUND,
                    p->config_source,
                    line_span_in_source(p->config_source, rule->lineno)
                );
                return false;
            }
            entry.abs_path = dup_sv(a, abs_path);
            entry.rel_path = dup_sv(a, rule->norm_rel_path);
        } else {
            entry.system_name = dup_sv(a, rule->system_name);
        }
        proj_lib_vector_push(&libs, entry);
    }

    out->libraries = solid_project_library_slice_clone(
        a, solid_project_library_slice_make(libs.data, libs.count)
    );
    return true;
}

static bool select_copy_to_output(
    Loader *l,
    const ParsedProject *p,
    Project *out,
    StringView output,
    StringView local_output
) {
    if (p->copy_select.count == 0) {
        return true;
    }
    bool any_active_pos = false;
    for (size_t r = 0; r < p->copy_select.count; ++r) {
        const ParsedSelectRule *rule = &p->copy_select.data[r];
        char *field_buf = solid_arena_malloc(l->scratch, 64);
        snprintf(field_buf, 64, "copy_to_output.select[%zu]", r);
        StringView field = solid_string_view_from_cstr(field_buf);
        bool active = eval_when(&rule->when, l->options, out->is_entry);
        if (!check_pattern_prefixes(l, p, field, &rule->files, local_output, active)) {
            return false;
        }
        if (active && has_positive(rule)) {
            any_active_pos = true;
        }
    }
    if (!any_active_pos) {
        return true;
    }
    set_site(l, p->config_source, SOLID_STRING_VIEW_LIT("copy_to_output"), p->root_dir);
    StringView skip_dirs[4] = {output, local_output, l->output_root, l->real_output};
    StringViewVector root_files = sv_vector_make(l->scratch);
    if (!solid_project_fs_collect_files(l->scratch, p->root_dir, skip_dirs, 4, &root_files)) {
        return fail(l, p, PROJECT_ERROR_FILE_ACCESS);
    }

    InternalCopyVector items = internal_copy_vector_make(l->scratch);
    if (!copy_rules(l, p, out->is_entry, p->root_dir, root_files, &items)) return false;
    ProjectCopyMappingVector mappings = proj_copy_vector_make(l->scratch);
    Arena *a = l->result_arena;
    for (size_t i = 0; i < items.count; ++i) {
        InternalCopyItem item = items.data[i];
        if (!check_input(l, p, item.src_abs, local_output, false, true)) return false;
        proj_copy_vector_push(&mappings, (ProjectCopyMapping){
            dup_sv(a, item.src_abs), dup_sv(a, item.dst_rel), p->config_source, item.rule_index});
    }
    out->copy_mappings = solid_project_copy_mapping_slice_clone(
        a, solid_project_copy_mapping_slice_make(mappings.data, mappings.count)
    );
    return true;
}

static int compare_project_embeds(const void *a, const void *b) {
    return solid_project_sv_cmp(((const ProjectEmbed *)a)->key, ((const ProjectEmbed *)b)->key);
}

static bool select_embeds(Loader *l, const ParsedProject *p, Project *out, StringView local_output) {
    if (p->embeds.count == 0) {
        return true;
    }
    ProjectEmbedVector embeds = proj_embed_vector_make(l->scratch);
    SeenRuleKey *seen = (SeenRuleKey *)solid_arena_calloc(
        l->scratch, p->embeds.count, sizeof(SeenRuleKey)
    );
    size_t seen_count = 0;

    for (size_t i = 0; i < p->embeds.count; ++i) {
        const ParsedEmbedDecl *e = &p->embeds.data[i];
        bool active = eval_when(&e->when, l->options, out->is_entry);
        char *field_buf = solid_arena_malloc(l->scratch, 64);
        snprintf(field_buf, 64, "embeds.select[%zu]", i);
        StringView field = solid_string_view_from_cstr(field_buf);
        StringView path = solid_project_path_join(l->scratch, p->root_dir, e->norm_rel_path);
        set_site(l, p->config_source, field, path);
        if (!check_input(l, p, path, local_output, false, active)) return false;
        if (!active) continue;
        for (size_t si = 0; si < seen_count; ++si) {
            if (solid_string_view_equal(seen[si].key, e->key)) {
                char *rel_field = solid_arena_malloc(l->scratch, 64);
                snprintf(rel_field, 64, "embeds.select[%zu]", seen[si].rule_index);
                set_site(l, p->config_source, field, e->key);
                l->related = (ProjectErrorSite){
                    solid_string_view_from_cstr(p->config_source->path),
                    solid_string_view_from_cstr(rel_field),
                    e->key,
                };
                loader_fail(l, PROJECT_ERROR_DUPLICATE_EMBED_KEY, p->config_source,
                            line_span_in_source(p->config_source, e->lineno));
                return false;
            }
        }
        seen[seen_count++] = (SeenRuleKey){e->key, i};
        if (!solid_project_fs_is_regular_file((const char *)path.data)) {
            loader_fail(l, PROJECT_ERROR_EMBED_NOT_FOUND, p->config_source,
                        line_span_in_source(p->config_source, e->lineno));
            return false;
        }
        proj_embed_vector_push(&embeds, (ProjectEmbed){
            dup_sv(l->result_arena, e->key),
            dup_sv(l->result_arena, path),
            dup_sv(l->result_arena, e->norm_rel_path),
        });
    }
    if (embeds.count > 1) {
        qsort(embeds.data, embeds.count, sizeof(ProjectEmbed), compare_project_embeds);
    }
    out->embeds = solid_project_embed_slice_clone(
        l->result_arena, solid_project_embed_slice_make(embeds.data, embeds.count)
    );
    return true;
}

typedef struct SourceIdentity {
    ProjectFileId id;
    ProjectErrorSite site;
} SourceIdentity;

static int compare_id(const void *left, const void *right) {
    const SourceIdentity *a = left, *b = right;
    if (a->id.volume != b->id.volume) return a->id.volume < b->id.volume ? -1 : 1;
    if (a->id.index != b->id.index) return a->id.index < b->id.index ? -1 : 1;
    return 0;
}

static bool unique_sources(Loader *l, const ParsedProject *p, const Project *out) {
    size_t n = out->sources.count + out->tests.count;
    if (n < 2) return true;
    SourceIdentity *ids = solid_arena_mallocn(l->scratch, n, sizeof(*ids));
    for (size_t i = 0; i < n; ++i) {
        bool test = i >= out->sources.count;
        StringView path = test ? out->tests.data[i - out->sources.count].abs_path : out->sources.data[i].abs_path;
        set_site(l, p->config_source, test ? SOLID_STRING_VIEW_LIT("tests") : SOLID_STRING_VIEW_LIT("sources"), path);
        ids[i].site = l->primary;
        if (!solid_project_fs_file_id((const char *)path.data, &ids[i].id)) return fail(l, p, PROJECT_ERROR_FILE_ACCESS);
    }
    qsort(ids, n, sizeof(*ids), compare_id);
    for (size_t i = 1; i < n; ++i) {
        if (!compare_id(&ids[i-1], &ids[i])) {
            l->primary = ids[i].site;
            l->related = ids[i-1].site;
            return fail(l, p, PROJECT_ERROR_DUPLICATE_SOURCE);
        }
    }
    return true;
}

bool select_inputs(Loader *l, const ParsedProject *p, Project *out) {
    StringView output = solid_project_path_join(l->scratch, p->root_dir, p->build_dir);
    set_site(l, p->config_source, SOLID_STRING_VIEW_LIT("build.dir"), output);
    StringView local_output;
    if (!solid_project_fs_resolve_parent(l->scratch, output, &local_output)) return fail(l, p, PROJECT_ERROR_FILE_ACCESS);
    if (!inside(p->root_dir, local_output)) return fail(l, p, PROJECT_ERROR_PATH_ESCAPES_ROOT);
    if (out->is_entry) {
        l->output_root = output;
        l->real_output = local_output;
    }
    StringView cfg = solid_string_view_from_cstr(p->config_source->path);
    set_site(l, p->config_source, SOLID_STRING_VIEW_LIT("project.solid.toml"), cfg);
    StringView real_cfg;
    if (!solid_project_fs_realpath(l->scratch, p->config_source->path, &real_cfg)) return fail(l, p, PROJECT_ERROR_FILE_ACCESS);
    if (inside(l->output_root, cfg) || inside(l->real_output, real_cfg)) {
        return conflict(l, p, l->loaded.data[0], PROJECT_ERROR_INPUT_OUTPUT_CONFLICT);
    }

    Selection groups[] = {
        {SOLID_STRING_VIEW_LIT("sources"), p->sources_dir, &p->sources_select, true, &out->sources},
        {SOLID_STRING_VIEW_LIT("tests"), p->tests_dir, &p->tests_select,
         out->is_entry && l->options->kind == PROJECT_BUILD_KIND_TEST, &out->tests},
    };
    for (size_t i = 0; i < sizeof(groups)/sizeof(groups[0]); ++i) {
        if (groups[i].dir.length && !select_source_group(l, p, out, &groups[i], local_output)) return false;
    }
    if (!unique_sources(l, p, out)) return false;

    if (!select_libraries(l, p, out, local_output)) return false;
    if (!select_copy_to_output(l, p, out, output, local_output)) return false;
    return select_embeds(l, p, out, local_output);
}
