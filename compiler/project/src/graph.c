#include "project_internal.h"

static bool path_is_absolute(StringView p) {
#ifdef _WIN32
    return (p.length >= 3 && p.data[1] == ':' && p.data[2] == '/') ||
           ae_string_view_starts_with(p, AE_STRING_VIEW_LIT("//"));
#else
    return p.length && p.data[0] == '/';
#endif
}

bool valid_location(StringView p) {
    if (!p.length || memchr(p.data, 0, p.length) || memchr(p.data, '\\', p.length)) return false;
#ifdef _WIN32
    if (p.data[0] == '/') {
        if (p.length < 5 || p.data[1] != '/' || p.data[2] == '/' || p.data[2] == '?' ||
            ae_string_view_starts_with(p, AE_STRING_VIEW_LIT("//./"))) return false;
        const uint8_t *slash = memchr(p.data + 2, '/', p.length - 2);
        if (!slash || slash + 1 == p.data + p.length || slash[1] == '/') return false;
    }
    if (p.length > 1 && p.data[1] == ':') {
        uint8_t c = p.data[0];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) || !path_is_absolute(p)) return false;
        return !memchr(p.data + 2, ':', p.length - 2);
    }
    if (memchr(p.data, ':', p.length)) return false;
#endif
    return true;
}

/* Validate the driver's path without probing an unused repository. */
bool valid_repo_root(StringView path) {
    if (!valid_location(path) || !path_is_absolute(path) ||
        !ae_project_is_valid_utf8(path.data, path.length)) return false;
#ifdef _WIN32
    /* Preserve the drive root or the two leading UNC separators. */
    size_t pos = path.data[0] == '/' ? 2 : 3;
#else
    size_t pos = 1;
#endif
    if (pos == path.length) return true;
    if (path.data[path.length - 1] == '/') return false;
    while (pos < path.length) {
        size_t begin = pos;
        while (pos < path.length && path.data[pos] != '/') ++pos;
        StringView part = {path.data + begin, pos - begin};
        if (!part.length || ae_string_view_equal(part, AE_STRING_VIEW_LIT(".")) ||
            ae_string_view_equal(part, AE_STRING_VIEW_LIT(".."))) return false;
        if (pos < path.length) ++pos;
    }
    return true;
}

/* Win32 normally folds ".." before following junctions. Resolve each
 * preceding directory first so a parent step starts at its real target. */
static bool resolve_location(Arena *scratch, StringView path, StringView *out) {
#ifdef _WIN32
    size_t start = 0;
    StringView base = {0};
    for (size_t i = 0; i + 2 < path.length; ++i) {
        if (path.data[i] != '/' || path.data[i + 1] != '.' || path.data[i + 2] != '.') continue;
        if (i + 3 != path.length && path.data[i + 3] != '/') continue;
        StringView part = {path.data + start, i + 1 - start};
        StringView prefix = ae_project_path_join(scratch, base, part);
        StringView resolved;
        if (!ae_project_fs_realpath(scratch, (const char *)prefix.data, &resolved) ||
            !ae_project_fs_is_directory((const char *)resolved.data)) return false;
        base = ae_project_path_join(scratch, resolved, AE_STRING_VIEW_LIT(".."));
        start = i + 3;
        i += 2;
    }
    if (start) {
        while (start < path.length && path.data[start] == '/') ++start;
        path = ae_project_path_join(scratch, base, (StringView){path.data + start, path.length - start});
    }
#endif
    return ae_project_fs_realpath(scratch, (const char *)path.data, out);
}

static bool dependency_root(Loader *l, const ParsedProject *p, const ParsedDepDecl *dep, StringView *root) {
    StringView base = p->root_dir;
    if (dep->repo) {
        if (!l->repo.length) {
            StringView raw = dup_sv(l->scratch, l->options->repo_root);
            if (!ae_project_fs_realpath(l->scratch, (const char *)raw.data, &l->repo) ||
                !ae_project_fs_is_directory((const char *)l->repo.data)) {
                l->primary.path = raw;
                loader_fail(l, PROJECT_ERROR_INVALID_REPO_PATH, p->config_source, (Span){0});
                return false;
            }
        }
        base = l->repo;
    }
    StringView path = path_is_absolute(dep->raw_path) ? dep->raw_path :
        ae_project_path_join(l->scratch, base, dep->raw_path);
    l->primary.path = path;
    if (!resolve_location(l->scratch, path, root) ||
        !ae_project_fs_is_directory((const char *)root->data)) {
        loader_fail(l, PROJECT_ERROR_DEPENDENCY_NOT_FOUND, p->config_source, (Span){0});
        return false;
    }
    if (dep->repo && (root->length <= base.length || !ae_project_dirs_overlap(base, *root))) {
        loader_fail(l, PROJECT_ERROR_INVALID_REPO_PATH, p->config_source, (Span){0});
        return false;
    }
    return true;
}

/* The loaded vector doubles as a FIFO. Sorted outgoing keys make first discovery
 * the shortest, lexicographically least path. '/' sorts before every key byte. */
static bool discover(Loader *l) {
    for (size_t i = 0; i < l->loaded.count; ++i) {
        ParsedProject *p = l->loaded.data[i];
        for (size_t j = 0; j < p->deps.count; ++j) {
            const ParsedDepDecl *dep = &p->deps.data[j];
            if (!eval_when(&dep->when, l->options, i == 0)) continue;
            for (size_t k = 0; k < p->active_deps.count; ++k) {
                ActiveDepEdge edge = p->active_deps.data[k];
                if (ae_string_view_equal(edge.key, dep->key)) {
                    char *field = ae_arena_malloc(l->scratch, 64);
                    char *rel_field = ae_arena_malloc(l->scratch, 64);
                    snprintf(field, 64, "dependencies.select[%zu]", dep->rule_index);
                    snprintf(rel_field, 64, "dependencies.select[%zu]", edge.rule_index);
                    set_site(l, p->config_source, ae_string_view_from_cstr(field), dep->key);
                    l->related = (ProjectErrorSite){
                        l->primary.config_path,
                        ae_string_view_from_cstr(rel_field),
                        edge.key,
                    };
                    loader_fail(l, PROJECT_ERROR_DUPLICATE_DEPENDENCY_KEY, p->config_source,
                                line_span_in_source(p->config_source, dep->lineno));
                    return false;
                }
            }
            set_site(l, p->config_source, dep->key, dep->raw_path);
            StringView root;
            if (!dependency_root(l, p, dep, &root)) return false;
            StringView cfg = ae_project_path_join(l->scratch, root, AE_STRING_VIEW_LIT("project.ae.toml"));
            size_t before = l->loaded.count;
            int target = load_and_parse_project(l, (const char *)cfg.data, false);
            if (target < 0) return false;
            if (before != l->loaded.count) {
                l->loaded.data[target]->key_path = ae_project_path_join(l->scratch, p->key_path, dep->key);
            }
            for (size_t k = 0; k < p->active_deps.count; ++k) {
                ActiveDepEdge edge = p->active_deps.data[k];
                if (edge.target_idx == (size_t)target) {
                    set_site(l, p->config_source, dep->key, root);
                    l->related = (ProjectErrorSite){l->primary.config_path, edge.key, root};
                    loader_fail(l, PROJECT_ERROR_DUPLICATE_DEPENDENCY_TARGET, p->config_source, (Span){0});
                    return false;
                }
            }
            active_dep_vector_push(&p->active_deps, (ActiveDepEdge){dep->key, (size_t)target, dep->rule_index});
        }
    }
    return true;
}

static bool check_supported_targets(Loader *l, const ParsedProject *p) {
    if (!p->has_supported_targets) {
        return true;
    }
    uint32_t os_b = 1u << l->options->target.os;
    uint32_t arch_b = 1u << l->options->target.arch;
    uint32_t abi_b = 1u << l->options->target.abi;
    for (size_t i = 0; i < p->supported_targets.count; ++i) {
        TargetPattern tp = p->supported_targets.data[i];
        if ((tp.os_mask & os_b) != 0 && (tp.arch_mask & arch_b) != 0 && (tp.abi_mask & abi_b) != 0) {
            return true;
        }
    }
    loader_fail(l, PROJECT_ERROR_UNSUPPORTED_TARGET, p->config_source, (Span){0, 0});
    return false;
}

/* Each unproduced vertex has a remaining incoming edge. Choose one per
 * vertex and walk n steps backwards to land on a cycle, not a tail. */
static void report_cycle(Loader *l, const bool *emitted) {
    size_t n = l->loaded.count;
    size_t *parent = ae_arena_calloc(l->scratch, n, sizeof(*parent));
    StringView *key = ae_arena_calloc(l->scratch, n, sizeof(*key));
    size_t v = 0;
    for (size_t i = 0; i < n; ++i) {
        if (emitted[i]) continue;
        v = i;
        const ParsedProject *p = l->loaded.data[i];
        for (size_t j = 0; j < p->active_deps.count; ++j) {
            ActiveDepEdge edge = p->active_deps.data[j];
            parent[edge.target_idx] = i;
            key[edge.target_idx] = edge.key;
        }
    }
    for (size_t step = 0; step < n; ++step) v = parent[v];
    const ParsedProject *p = l->loaded.data[parent[v]];
    const ParsedProject *target = l->loaded.data[v];
    set_site(l, p->config_source, key[v], target->root_dir);
    l->related = (ProjectErrorSite){ae_string_view_from_cstr(target->config_source->path),
                                    AE_STRING_VIEW_LIT("dependencies"), target->root_dir};
    loader_fail(l, PROJECT_ERROR_DEPENDENCY_CYCLE, p->config_source, (Span){0});
}

bool resolve_graph(Loader *l, size_t **out_order) {
    if (!discover(l)) return false;
    size_t n = l->loaded.count;
    size_t *indeg = (size_t *)ae_arena_calloc(l->scratch, n, sizeof(size_t));

    for (size_t i = 0; i < n; ++i) {
        ParsedProject *p = l->loaded.data[i];
        for (size_t e = 0; e < p->active_deps.count; ++e) {
            indeg[p->active_deps.data[e].target_idx] += 1;
        }
    }

    bool *emitted = (bool *)ae_arena_calloc(l->scratch, n, sizeof(bool));
    size_t *order = (size_t *)ae_arena_mallocn(l->scratch, n, sizeof(size_t));
    size_t out_n = 0;

    while (out_n < n) {
        size_t best = SIZE_MAX;
        for (size_t i = 0; i < n; ++i) {
            if (emitted[i] || indeg[i] != 0) {
                continue;
            }
            if (best == SIZE_MAX ||
                ae_project_sv_cmp(l->loaded.data[i]->key_path, l->loaded.data[best]->key_path) < 0) {
                best = i;
            }
        }
        if (best == SIZE_MAX) {
            report_cycle(l, emitted);
            return false;
        }
        emitted[best] = true;
        order[out_n++] = best;
        ParsedProject *u = l->loaded.data[best];
        for (size_t e = 0; e < u->active_deps.count; ++e) {
            indeg[u->active_deps.data[e].target_idx] -= 1;
        }
    }

    *out_order = order;
    for (size_t i = 0; i < n; ++i) {
        ParsedProject *p = l->loaded.data[order[i]];
        set_site(l, p->config_source, AE_STRING_VIEW_LIT("build.supported_targets"), (StringView){0});
        if (!check_supported_targets(l, p)) return false;
    }
    return true;
}
