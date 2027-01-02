#include "cli_internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *sv_to_cstr(Arena *arena, StringView sv) {
    if (sv.data == NULL || sv.length == 0) return cli_arena_strdup(arena, "");
    return ae_arena_strndup(arena, (const char *)sv.data, sv.length);
}

static bool has_error_diag(DiagnosticSlice diags) {
    for (size_t i = 0; i < diags.count; ++i) {
        if (diags.data[i].severity == DIAGNOSTIC_SEVERITY_ERROR) return true;
    }
    return false;
}

static bool path_is_case_insensitive(ProjectTarget target) {
#if defined(_WIN32) || defined(__APPLE__)
    (void)target;
    return true;
#else
    return target.os == PROJECT_OS_WINDOWS || target.os == PROJECT_OS_MACOS;
#endif
}

static bool str_eq_path(const char *a, const char *b, bool ci) {
    if (!ci) return strcmp(a, b) == 0;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

/* True if a == b, or one is a complete directory prefix of the other */
static bool paths_conflict_rel(const char *a, const char *b, bool ci) {
    if (str_eq_path(a, b, ci)) return true;
    size_t la = strlen(a);
    size_t lb = strlen(b);
    if (la < lb && b[la] == '/') {
        char *sub = (char *)ae_malloc(la + 1u);
        memcpy(sub, b, la);
        sub[la] = '\0';
        bool eq = str_eq_path(a, sub, ci);
        ae_free(sub);
        if (eq) return true;
    }
    if (lb < la && a[lb] == '/') {
        char *sub = (char *)ae_malloc(lb + 1u);
        memcpy(sub, a, lb);
        sub[lb] = '\0';
        bool eq = str_eq_path(b, sub, ci);
        ae_free(sub);
        if (eq) return true;
    }
    return false;
}

/* True if child == parent or child is strictly inside parent */
static bool path_is_within(const char *parent, const char *child, bool ci) {
    if (parent == NULL || child == NULL) return false;
    size_t lp = strlen(parent);
    size_t lc = strlen(child);
    while (lp > 1 && parent[lp - 1] == '/') --lp;
    if (lc < lp) return false;
    for (size_t i = 0; i < lp; ++i) {
        char ca = parent[i];
        char cb = child[i];
        if (ci) {
            ca = (char)tolower((unsigned char)ca);
            cb = (char)tolower((unsigned char)cb);
        }
        if (ca != cb) return false;
    }
    if (lc == lp) return true;
    return child[lp] == '/';
}

static bool path_is_strictly_within(const char *parent, const char *child, bool ci) {
    if (!path_is_within(parent, child, ci)) return false;
    size_t lp = strlen(parent);
    size_t lc = strlen(child);
    while (lp > 1 && parent[lp - 1] == '/') --lp;
    while (lc > 1 && child[lc - 1] == '/') --lc;
    return lc > lp;
}

static char *resolve_entry_config_path(Arena *arena, const CliEnv *env, const CliOptions *opts) {
    const char *cwd = (env->cwd != NULL && env->cwd[0] != '\0') ? env->cwd : ".";
    const char *raw = (opts->project_path != NULL) ? opts->project_path : ".";
    char *abs = cli_path_normalize_abs(arena, cwd, raw);
    if (cli_dir_exists(abs)) {
        return cli_path_join(arena, abs, "project.ae.toml");
    }
    /* If path does not end in project.ae.toml and isn't an existing file, still join project.ae.toml
     * so ae_project_load reports a clear CONFIG_NOT_FOUND for directory inputs. */
    const char *base = strrchr(abs, '/');
    base = (base != NULL) ? (base + 1) : abs;
    if (!cli_file_exists(abs) && strcmp(base, "project.ae.toml") != 0) {
        return cli_path_join(arena, abs, "project.ae.toml");
    }
    return abs;
}

static bool verify_core_isolation(
    const CliDiagContext *dctx,
    const ProjectGraph *entry_graph,
    const ProjectGraph *core_graph,
    ProjectTarget target
) {
    if (core_graph->projects.count != 1u || core_graph->entry_project->dependencies.count != 0u) {
        cli_diag_emit_simple(
            dctx, DIAGNOSTIC_STAGE_PROJECT, DIAGNOSTIC_SEVERITY_ERROR,
            PROJECT_ERROR_INVALID_FIELD_VALUE,
            "core library must not declare active dependencies"
        );
        return false;
    }
    bool ci = path_is_case_insensitive(target);
    Arena *tmp = ae_arena_create();
    char *out_root = sv_to_cstr(tmp, entry_graph->output_root);
    const Project *core = core_graph->entry_project;
    bool ok = true;

    if (core->config_source != NULL && core->config_source->path != NULL) {
        if (path_is_within(out_root, core->config_source->path, ci)) {
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_PROJECT, DIAGNOSTIC_SEVERITY_ERROR,
                PROJECT_ERROR_INPUT_OUTPUT_CONFLICT,
                "entry output directory overlaps core project.ae.toml"
            );
            ok = false;
        }
    }
    for (size_t i = 0; ok && i < core->sources.count; ++i) {
        char *sp = sv_to_cstr(tmp, core->sources.data[i].abs_path);
        if (path_is_within(out_root, sp, ci)) {
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_PROJECT, DIAGNOSTIC_SEVERITY_ERROR,
                PROJECT_ERROR_INPUT_OUTPUT_CONFLICT,
                "entry output directory overlaps core source files"
            );
            ok = false;
        }
    }
    ae_arena_destroy(tmp);
    return ok;
}

static bool verify_runtime_isolation(
    const CliDiagContext *dctx,
    const ProjectGraph *entry_graph,
    const ProjectGraph *rt_graph,
    const Project *core_proj,
    ProjectTarget target
) {
    if (rt_graph->projects.count != 1u || rt_graph->entry_project->dependencies.count != 0u) {
        cli_diag_emit_simple(
            dctx, DIAGNOSTIC_STAGE_PROJECT, DIAGNOSTIC_SEVERITY_ERROR,
            PROJECT_ERROR_INVALID_FIELD_VALUE,
            "runtime library must not declare active dependencies"
        );
        return false;
    }
    bool ci = path_is_case_insensitive(target);
    Arena *tmp = ae_arena_create();
    char *out_root = sv_to_cstr(tmp, entry_graph->output_root);
    const Project *rt = rt_graph->entry_project;
    char *rt_root = sv_to_cstr(tmp, rt->root_dir);
    char *core_root = sv_to_cstr(tmp, core_proj->root_dir);
    bool ok = true;

    if (str_eq_path(rt_root, core_root, ci)) {
        cli_diag_emit_simple(
            dctx, DIAGNOSTIC_STAGE_PROJECT, DIAGNOSTIC_SEVERITY_ERROR,
            PROJECT_ERROR_INVALID_FIELD_VALUE,
            "runtime library directory must be distinct from core library directory"
        );
        ok = false;
    }
    for (size_t i = 0; ok && i < entry_graph->projects.count; ++i) {
        const Project *ep = entry_graph->projects.data[i];
        char *ep_root = sv_to_cstr(tmp, ep->root_dir);
        if (str_eq_path(ep_root, rt_root, ci)) {
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_PROJECT, DIAGNOSTIC_SEVERITY_ERROR,
                PROJECT_ERROR_INVALID_FIELD_VALUE,
                "projects must not declare runtime as a dependency"
            );
            ok = false;
        }
    }
    if (ok && rt->config_source != NULL && rt->config_source->path != NULL) {
        if (path_is_within(out_root, rt->config_source->path, ci)) {
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_PROJECT, DIAGNOSTIC_SEVERITY_ERROR,
                PROJECT_ERROR_INPUT_OUTPUT_CONFLICT,
                "entry output directory overlaps runtime project.ae.toml"
            );
            ok = false;
        }
    }
    for (size_t i = 0; ok && i < rt->sources.count; ++i) {
        char *sp = sv_to_cstr(tmp, rt->sources.data[i].abs_path);
        if (path_is_within(out_root, sp, ci)) {
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_PROJECT, DIAGNOSTIC_SEVERITY_ERROR,
                PROJECT_ERROR_INPUT_OUTPUT_CONFLICT,
                "entry output directory overlaps runtime source files"
            );
            ok = false;
        }
    }
    ae_arena_destroy(tmp);
    return ok;
}

/* ========================================================================= */
/* Subcommand: version                                                       */
/* ========================================================================= */
static int run_version_cmd(Arena *arena, const CliOptions *opts, const CliEnv *env) {
    CliTargetSpec host = cli_host_target();
    CliResolvedPaths paths;
    char err_buf[512];
    (void)cli_resolve_paths(arena, env, opts, host, &paths, false, err_buf, sizeof(err_buf));

    FILE *out = (env->out_stream != NULL) ? env->out_stream : stdout;
    fprintf(out, "ae %s\n", AE_VERSION_STRING);
    fprintf(out, "host: %s\n", host.triple);
    fprintf(out, "ae_home: %s\n", paths.ae_home ? paths.ae_home : "");
    fprintf(out, "core: %s\n", paths.core_dir ? paths.core_dir : "");
    fprintf(out, "runtime: %s\n", paths.runtime_dir ? paths.runtime_dir : "");
    fprintf(out, "sysroot: %s\n", paths.sysroot_dir ? paths.sysroot_dir : "");
    fprintf(out, "repo: %s\n", paths.repo_dir ? paths.repo_dir : "");
    return 0;
}

static void hash_build_env_header(
    CliSha256 *h,
    CliTargetSpec target,
    const CliOptions *opts,
    IrDebugInfoLevel eff_debug_info,
    uint64_t target_feature_mask,
    CliArtifactType art_type,
    bool is_test,
    bool whole_program_module,
    bool verify_module
) {
    cli_sha256_update_cstr(h, "AE-OBJ-CACHE-V6");
    cli_sha256_update_cstr(h, AE_VERSION_STRING);
    cli_sha256_update_cstr(h, AE_HOST_TARGET_STR);
    cli_sha256_update_u32(h, (uint32_t)sizeof(void *));
    cli_sha256_update_u32(h, verify_module ? 1u : 0u);
    cli_sha256_update_cstr(h, target.triple);
    cli_sha256_update_cstr(h, opts->cpu_str != NULL ? opts->cpu_str : "");
    cli_sha256_update_u64(h, target_feature_mask);
    cli_sha256_update_u32(h, (uint32_t)opts->mode);
    cli_sha256_update_u32(h, (uint32_t)eff_debug_info);
    cli_sha256_update_u32(h, (uint32_t)art_type);
    cli_sha256_update_u32(h, is_test ? 1u : 0u);
    cli_sha256_update_u32(h, whole_program_module ? 1u : 0u);
}

static void compute_project_content_hash(
    const Project *p,
    const char *proj_key,
    const SemanticProjectInput *sp,
    char out_hex[65]
) {
    CliSha256 h;
    cli_sha256_init(&h);
    cli_sha256_update_cstr(&h, proj_key);
    if (p->config_source != NULL) {
        cli_sha256_update_sv(&h, p->config_source->content);
    } else {
        cli_sha256_update_u64(&h, UINT64_MAX);
    }
    cli_sha256_update_u64(&h, (uint64_t)sp->units.count);
    for (size_t u = 0u; u < sp->units.count; ++u) {
        const SemanticUnitInput *unit = &sp->units.data[u];
        cli_sha256_update_sv(&h, unit->rel_path);
        cli_sha256_update_u32(&h, unit->is_test_unit ? 1u : 0u);
        cli_sha256_update_sv(&h, unit->source->content);
    }
    cli_sha256_update_u64(&h, (uint64_t)sp->embeds.count);
    for (size_t e = 0u; e < sp->embeds.count; ++e) {
        cli_sha256_update_sv(&h, sp->embeds.data[e].key);
        cli_sha256_update_sv(&h, sp->embeds.data[e].bytes);
    }
    cli_sha256_update_u64(&h, (uint64_t)sp->libraries.count);
    for (size_t l = 0u; l < sp->libraries.count; ++l) {
        cli_sha256_update_sv(&h, sp->libraries.data[l].key);
        cli_sha256_update_u32(&h, (uint32_t)sp->libraries.data[l].kind);
    }
    cli_sha256_update_u64(&h, (uint64_t)sp->dependencies.count);
    for (size_t d = 0u; d < sp->dependencies.count; ++d) {
        cli_sha256_update_sv(&h, sp->dependencies.data[d].dep_key);
        cli_sha256_update_u32(&h, sp->dependencies.data[d].target_project_id);
    }
    cli_sha256_final_hex(&h, out_hex);
}

static void compute_dep_closure_hash(
    Arena *arena,
    size_t root_pid,
    size_t total_projs,
    const SemanticProjectInput *sem_projs,
    char (*proj_content_hex)[65],
    char out_hex[65]
) {
    bool *vis = (bool *)ae_arena_calloc(arena, total_projs, sizeof(bool));
    size_t *queue = (size_t *)ae_arena_calloc(arena, total_projs, sizeof(size_t));
    size_t head = 0u, tail = 0u;

    /* Every project implicitly mounts core (pid == 0) */
    vis[0] = true;
    queue[tail++] = 0u;
    if (!vis[root_pid]) {
        vis[root_pid] = true;
        queue[tail++] = root_pid;
    }
    while (head < tail) {
        size_t cur = queue[head++];
        const SemanticProjectDepInputSlice deps = sem_projs[cur].dependencies;
        for (size_t d = 0u; d < deps.count; ++d) {
            uint32_t tgt = deps.data[d].target_project_id;
            if (tgt < total_projs && !vis[tgt]) {
                vis[tgt] = true;
                queue[tail++] = tgt;
            }
        }
    }

    CliSha256 h;
    cli_sha256_init(&h);
    cli_sha256_update_u64(&h, (uint64_t)root_pid);
    for (size_t pid = 0u; pid < total_projs; ++pid) {
        if (vis[pid]) {
            cli_sha256_update_u64(&h, (uint64_t)pid);
            cli_sha256_update(&h, proj_content_hex[pid], 64u);
        }
    }
    cli_sha256_final_hex(&h, out_hex);
}

/* Structural dep-fine hashing helpers: independent of unstable sequential TypeId/FuncId/GlobalId/RodataId
 * while catching layout, folded-constant, and cross-project generic argument changes. */
typedef struct DepHashCtx {
    const SemanticProgram *prog;
    CliSha256 *h;
    uint8_t *type_vis;
    uint32_t *type_ord;
    uint32_t next_type_ord;
} DepHashCtx;

static void hash_dep_type(DepHashCtx *c, SemanticTypeId tid) {
    if (tid == SEMANTIC_INVALID_ID || tid >= c->prog->types.count) {
        cli_sha256_update_u32(c->h, 0xFFFF0000u);
        return;
    }
    if (c->type_vis[tid]) {
        cli_sha256_update_u32(c->h, 0xFFFF0001u);
        cli_sha256_update_u32(c->h, c->type_ord[tid]);
        return;
    }
    c->type_vis[tid] = 1u;
    c->type_ord[tid] = c->next_type_ord++;
    const SemanticType *t = &c->prog->types.data[tid];
    cli_sha256_update_u32(c->h, (uint32_t)t->kind);
    cli_sha256_update_u64(c->h, t->size);
    cli_sha256_update_u64(c->h, t->align);
    cli_sha256_update_u32(c->h, (t->is_complete ? 1u : 0u) | (t->is_intrinsic ? 2u : 0u));
    switch (t->kind) {
    case SEMANTIC_TYPE_STRUCT:
    case SEMANTIC_TYPE_UNION:
        cli_sha256_update_u64(c->h, (uint64_t)t->data.record.fields.count);
        for (size_t i = 0; i < t->data.record.fields.count; ++i) {
            cli_sha256_update_u64(c->h, t->data.record.fields.data[i].offset);
            hash_dep_type(c, t->data.record.fields.data[i].type_id);
        }
        break;
    case SEMANTIC_TYPE_ENUM:
        hash_dep_type(c, t->data.enum_info.underlying_type_id);
        break;
    case SEMANTIC_TYPE_VARIANT:
        cli_sha256_update_u64(c->h, t->data.variant_info.payload_offset);
        hash_dep_type(c, t->data.variant_info.tag_type_id);
        cli_sha256_update_u64(c->h, (uint64_t)t->data.variant_info.cases.count);
        for (size_t i = 0; i < t->data.variant_info.cases.count; ++i) {
            cli_sha256_update_u64(c->h, t->data.variant_info.cases.data[i].tag_value);
            hash_dep_type(c, t->data.variant_info.cases.data[i].payload_type_id);
        }
        break;
    case SEMANTIC_TYPE_ARRAY:
        cli_sha256_update_u64(c->h, t->data.array_info.length);
        hash_dep_type(c, t->data.array_info.element_type_id);
        break;
    case SEMANTIC_TYPE_SIMD:
    case SEMANTIC_TYPE_SIMD_MASK:
        cli_sha256_update_u32(c->h, t->data.simd_info.lane_count);
        hash_dep_type(c, t->data.simd_info.element_type_id);
        break;
    case SEMANTIC_TYPE_REFERENCE:
        cli_sha256_update_u32(c->h, (uint32_t)t->data.ref_info.modifier);
        hash_dep_type(c, t->data.ref_info.pointee_type_id);
        break;
    case SEMANTIC_TYPE_FUNCTION:
        cli_sha256_update_u32(c->h, (uint32_t)t->data.func_info.call_conv);
        cli_sha256_update_u32(c->h, (uint32_t)t->data.func_info.return_kind);
        cli_sha256_update_u64(c->h, (uint64_t)t->data.func_info.parameter_types.count);
        for (size_t i = 0; i < t->data.func_info.parameter_types.count; ++i) {
            hash_dep_type(c, t->data.func_info.parameter_types.data[i]);
        }
        if (t->data.func_info.return_kind == SEMANTIC_RETURN_VALUE) {
            hash_dep_type(c, t->data.func_info.return_type_id);
        }
        break;
    default:
        break;
    }
}

static void hash_dep_const(DepHashCtx *c, const SemanticConstValue *cv) {
    cli_sha256_update_u32(c->h, (uint32_t)cv->kind);
    hash_dep_type(c, cv->type_id);
    switch (cv->kind) {
    case SEMANTIC_CONST_ZERO:
    case SEMANTIC_CONST_NULL_REF:
        break;
    case SEMANTIC_CONST_BOOL:
        cli_sha256_update_u32(c->h, cv->data.bool_val ? 1u : 0u);
        break;
    case SEMANTIC_CONST_INT:
        cli_sha256_update_u64(c->h, cv->data.int_bits);
        break;
    case SEMANTIC_CONST_FLOAT:
        cli_sha256_update_u64(c->h, cv->data.float_bits);
        break;
    case SEMANTIC_CONST_NUMERIC_ADDR:
        cli_sha256_update_u64(c->h, cv->data.addr_bits);
        break;
    case SEMANTIC_CONST_RODATA_PTR:
        cli_sha256_update_u64(c->h, cv->data.rodata_ptr.byte_offset);
        if (cv->data.rodata_ptr.rodata_id < c->prog->rodata.count) {
            cli_sha256_update_sv(c->h, c->prog->rodata.data[cv->data.rodata_ptr.rodata_id].bytes);
        }
        break;
    case SEMANTIC_CONST_GLOBAL_ADDR:
        cli_sha256_update_u64(c->h, cv->data.global_addr.byte_offset);
        if (cv->data.global_addr.global_id < c->prog->globals.count) {
            const SemanticGlobal *tg = &c->prog->globals.data[cv->data.global_addr.global_id];
            cli_sha256_update_sv(c->h, tg->link_name);
            cli_sha256_update_u32(c->h, (uint32_t)tg->linkage);
        }
        break;
    case SEMANTIC_CONST_FUNC_ADDR:
        if (cv->data.func_id < c->prog->functions.count) {
            const SemanticFunction *tf = &c->prog->functions.data[cv->data.func_id];
            cli_sha256_update_sv(c->h, tf->link_name);
            cli_sha256_update_u32(c->h, (uint32_t)tf->linkage);
        }
        break;
    case SEMANTIC_CONST_COMPOSITE:
        cli_sha256_update_u32(c->h, cv->data.composite.variant_case_index);
        cli_sha256_update_u32(c->h, cv->data.composite.union_field_index);
        cli_sha256_update_u64(c->h, (uint64_t)cv->data.composite.elements.count);
        for (size_t i = 0; i < cv->data.composite.elements.count; ++i) {
            hash_dep_const(c, &cv->data.composite.elements.data[i]);
        }
        break;
    }
}

static void hash_dep_expr(DepHashCtx *c, const SemanticExpr *e) {
    if (e == NULL) {
        cli_sha256_update_u32(c->h, 0xFFFE0000u);
        return;
    }
    cli_sha256_update_u32(c->h, (uint32_t)e->kind);
    hash_dep_type(c, e->type_id);
    switch (e->kind) {
    case SEMANTIC_EXPR_CONST:
        hash_dep_const(c, &e->data.const_val);
        break;
    case SEMANTIC_EXPR_LOCAL_REF:
        cli_sha256_update_u32(c->h, e->data.local_id);
        break;
    case SEMANTIC_EXPR_GLOBAL_REF:
        if (e->data.global_id < c->prog->globals.count) {
            const SemanticGlobal *tg = &c->prog->globals.data[e->data.global_id];
            cli_sha256_update_sv(c->h, tg->link_name);
            cli_sha256_update_u32(c->h, (uint32_t)tg->linkage);
        }
        break;
    case SEMANTIC_EXPR_FUNC_REF:
        if (e->data.func_id < c->prog->functions.count) {
            const SemanticFunction *tf = &c->prog->functions.data[e->data.func_id];
            cli_sha256_update_sv(c->h, tf->link_name);
            cli_sha256_update_u32(c->h, (uint32_t)tf->linkage);
            hash_dep_type(c, tf->signature_type_id);
        }
        break;
    case SEMANTIC_EXPR_UNARY:
        cli_sha256_update_u32(c->h, (uint32_t)e->data.unary.op);
        hash_dep_expr(c, e->data.unary.operand);
        break;
    case SEMANTIC_EXPR_BINARY:
        cli_sha256_update_u32(c->h, (uint32_t)e->data.binary.op);
        hash_dep_expr(c, e->data.binary.left);
        hash_dep_expr(c, e->data.binary.right);
        break;
    case SEMANTIC_EXPR_FIELD_ACCESS:
        cli_sha256_update_u32(c->h, e->data.field_access.field_index);
        cli_sha256_update_u32(c->h, e->data.field_access.is_ref_projection ? 1u : 0u);
        hash_dep_expr(c, e->data.field_access.base);
        break;
    case SEMANTIC_EXPR_INDEX:
        cli_sha256_update_u32(c->h, e->data.index_expr.is_ref_projection ? 1u : 0u);
        hash_dep_expr(c, e->data.index_expr.base);
        hash_dep_expr(c, e->data.index_expr.index);
        break;
    case SEMANTIC_EXPR_CALL:
        hash_dep_expr(c, e->data.call.callee);
        cli_sha256_update_u64(c->h, (uint64_t)e->data.call.arguments.count);
        for (size_t i = 0; i < e->data.call.arguments.count; ++i) {
            hash_dep_expr(c, e->data.call.arguments.data[i]);
        }
        break;
    case SEMANTIC_EXPR_VARIANT_IS:
        cli_sha256_update_u32(c->h, e->data.variant_op.case_index);
        hash_dep_expr(c, e->data.variant_op.base);
        break;
    case SEMANTIC_EXPR_COMPOSITE:
        cli_sha256_update_u32(c->h, e->data.composite.variant_case_index);
        cli_sha256_update_u64(c->h, (uint64_t)e->data.composite.items.count);
        for (size_t i = 0; i < e->data.composite.items.count; ++i) {
            cli_sha256_update_u32(c->h, e->data.composite.items.data[i].target_index);
            hash_dep_expr(c, e->data.composite.items.data[i].value);
        }
        break;
    case SEMANTIC_EXPR_BUILTIN:
        cli_sha256_update_u32(c->h, (uint32_t)e->data.builtin.op);
        hash_dep_expr(c, e->data.builtin.operand);
        hash_dep_expr(c, e->data.builtin.second_operand);
        break;
    case SEMANTIC_EXPR_UNINIT:
        break;
    case SEMANTIC_EXPR_ARRAY_FILL:
        hash_dep_expr(c, e->data.array_fill.element);
        break;
    }
}

static void hash_dep_stmt(DepHashCtx *c, const SemanticStmt *s) {
    if (s == NULL) {
        cli_sha256_update_u32(c->h, 0xFFFD0000u);
        return;
    }
    cli_sha256_update_u32(c->h, (uint32_t)s->kind);
    switch (s->kind) {
    case SEMANTIC_STMT_BLOCK:
        cli_sha256_update_u64(c->h, (uint64_t)s->data.block.statements.count);
        for (size_t i = 0; i < s->data.block.statements.count; ++i) {
            hash_dep_stmt(c, s->data.block.statements.data[i]);
        }
        break;
    case SEMANTIC_STMT_LOCAL_INIT:
        cli_sha256_update_u32(c->h, s->data.local_init.local_id);
        hash_dep_expr(c, s->data.local_init.initializer);
        break;
    case SEMANTIC_STMT_SET:
        hash_dep_expr(c, s->data.set_stmt.lhs);
        hash_dep_expr(c, s->data.set_stmt.rhs);
        break;
    case SEMANTIC_STMT_IF:
        hash_dep_expr(c, s->data.if_stmt.condition);
        hash_dep_stmt(c, s->data.if_stmt.then_block);
        hash_dep_stmt(c, s->data.if_stmt.else_branch);
        break;
    case SEMANTIC_STMT_MATCH:
        hash_dep_expr(c, s->data.match_stmt.scrutinee);
        cli_sha256_update_u32(c->h, s->data.match_stmt.is_ref_projection ? 1u : 0u);
        cli_sha256_update_u64(c->h, (uint64_t)s->data.match_stmt.arms.count);
        for (size_t i = 0; i < s->data.match_stmt.arms.count; ++i) {
            const SemanticMatchArm *arm = &s->data.match_stmt.arms.data[i];
            cli_sha256_update_u32(c->h, arm->case_count);
            for (uint32_t k = 0; k < arm->case_count; ++k) {
                cli_sha256_update_u32(c->h, arm->case_indices[k]);
            }
            cli_sha256_update_u32(c->h, arm->has_binding ? 1u : 0u);
            if (arm->has_binding) cli_sha256_update_u32(c->h, arm->binding_local);
            hash_dep_stmt(c, arm->body_block);
        }
        hash_dep_stmt(c, s->data.match_stmt.else_block);
        break;
    case SEMANTIC_STMT_WHILE:
        hash_dep_expr(c, s->data.while_stmt.condition);
        hash_dep_stmt(c, s->data.while_stmt.body_block);
        break;
    case SEMANTIC_STMT_DEFER:
        hash_dep_stmt(c, s->data.defer_stmt.statement);
        break;
    case SEMANTIC_STMT_BREAK:
    case SEMANTIC_STMT_CONTINUE:
        break;
    case SEMANTIC_STMT_RETURN:
        hash_dep_expr(c, s->data.return_stmt.value);
        break;
    case SEMANTIC_STMT_EXPR:
        hash_dep_expr(c, s->data.expr_stmt.expression);
        break;
    }
}

static int cmp_sv_lex(StringView a, StringView b) {
    size_t n = a.length < b.length ? a.length : b.length;
    if (n > 0) {
        int r = memcmp(a.data, b.data, n);
        if (r != 0) return r;
    }
    if (a.length < b.length) return -1;
    if (a.length > b.length) return 1;
    return 0;
}

static int cmp_fn_link_name(const void *pa, const void *pb) {
    const SemanticFunction *a = *(const SemanticFunction *const *)pa;
    const SemanticFunction *b = *(const SemanticFunction *const *)pb;
    return cmp_sv_lex(a->link_name, b->link_name);
}

static int cmp_gl_link_name(const void *pa, const void *pb) {
    const SemanticGlobal *a = *(const SemanticGlobal *const *)pa;
    const SemanticGlobal *b = *(const SemanticGlobal *const *)pb;
    return cmp_sv_lex(a->link_name, b->link_name);
}

/* ========================================================================= */
/* Subcommand: clean                                                         */
/* ========================================================================= */
static int run_clean_cmd(Arena *arena, const CliOptions *opts, const CliEnv *env, const CliDiagContext *dctx) {
    CliTargetSpec host = cli_host_target();
    CliResolvedPaths paths;
    char err_buf[512];
    (void)cli_resolve_paths(arena, env, opts, host, &paths, false, err_buf, sizeof(err_buf));

    char *cfg_path = resolve_entry_config_path(arena, env, opts);
    SourceManager *sm = ae_source_manager_create();

    ProjectLoadOptions pl_opts;
    pl_opts.target = host.proj_target;
    pl_opts.mode = PROJECT_BUILD_MODE_DEBUG;
    pl_opts.kind = PROJECT_BUILD_KIND_NORMAL;
    pl_opts.repo_root = ae_string_view_from_cstr(paths.repo_dir);

    ProjectLoadResult plr = ae_project_load(cfg_path, &pl_opts, sm, arena);
    if (plr.graph == NULL || has_error_diag(plr.diagnostics)) {
        cli_diag_emit_slice(dctx, plr.diagnostics);
        ae_source_manager_destroy(sm);
        return 1;
    }

    const Project *entry = plr.graph->entry_project;
    char *entry_root = sv_to_cstr(arena, entry->root_dir);
    char *bdir_rel = sv_to_cstr(arena, entry->build_dir);
    char *bdir_abs = cli_path_normalize_abs(arena, entry_root, bdir_rel);
    bool ci = path_is_case_insensitive(host.proj_target);

    if (!path_is_strictly_within(entry_root, bdir_abs, ci)) {
        cli_diag_emit_simple(
            dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
            CLI_ERROR_CLEAN_FAILED, "refusing to remove build.dir outside project root"
        );
        ae_source_manager_destroy(sm);
        return 1;
    }

    if (cli_dir_exists(bdir_abs) || cli_file_exists(bdir_abs)) {
        if (cli_is_symlink_dir(bdir_abs)) {
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
                CLI_ERROR_CLEAN_FAILED, "refusing to clean symlinked build.dir"
            );
            ae_source_manager_destroy(sm);
            return 1;
        }
        char *real_root = cli_path_real(arena, entry_root);
        char *real_bdir = cli_path_real(arena, bdir_abs);
        if (real_root == NULL || real_bdir == NULL || !path_is_strictly_within(real_root, real_bdir, ci)) {
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
                CLI_ERROR_CLEAN_FAILED, "refusing to remove build.dir whose real path escapes project root"
            );
            ae_source_manager_destroy(sm);
            return 1;
        }
        if (!cli_remove_dir_recursive(bdir_abs)) {
            char msg[512];
            snprintf(msg, sizeof(msg), "failed to remove build directory '%s'", bdir_abs);
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
                CLI_ERROR_CLEAN_FAILED, msg
            );
            ae_source_manager_destroy(sm);
            return 1;
        }
    }

    ae_source_manager_destroy(sm);
    return 0;
}

/* ========================================================================= */
/* Subcommands: check / build / run                                          */
/* ========================================================================= */
typedef struct DisplayMapVec {
    CliDisplayMapEntry *data;
    size_t count;
    size_t cap;
} DisplayMapVec;

static void dmap_push(DisplayMapVec *v, const Source *src, const char *display_path) {
    if (src == NULL || display_path == NULL) return;
    if (v->count == v->cap) {
        size_t nc = (v->cap == 0) ? 64u : (v->cap * 2u);
        CliDisplayMapEntry *na = (CliDisplayMapEntry *)ae_malloc(nc * sizeof(CliDisplayMapEntry));
        if (v->count > 0) memcpy(na, v->data, v->count * sizeof(CliDisplayMapEntry));
        ae_free(v->data);
        v->data = na;
        v->cap = nc;
    }
    v->data[v->count].source = src;
    v->data[v->count].display_path = display_path;
    v->count += 1u;
}

static SemanticLibraryKind to_sem_lib_kind(ProjectLibraryKind k) {
    switch (k) {
    case PROJECT_LIBRARY_STATIC: return SEMANTIC_LIBRARY_STATIC;
    case PROJECT_LIBRARY_DYNAMIC: return SEMANTIC_LIBRARY_DYNAMIC;
    case PROJECT_LIBRARY_FRAMEWORK: return SEMANTIC_LIBRARY_FRAMEWORK;
    }
    return SEMANTIC_LIBRARY_STATIC;
}

static int run_compile_pipeline(
    Arena *arena,
    const CliOptions *opts,
    const CliEnv *env,
    CliDiagContext *dctx
) {
    /* 1. Target resolution & run host-compatibility precheck */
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

    bool is_test = (opts->command == CLI_CMD_TEST);

    if ((opts->command == CLI_CMD_RUN || (is_test && !opts->test_list)) && !cli_target_runnable_on_host(target)) {
        char msg[256];
        snprintf(msg, sizeof(msg), "cannot run target '%s' on host '%s'", target.triple, cli_host_target().triple);
        cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_NOT_RUNNABLE, msg);
        return 1;
    }

    uint64_t target_feature_mask = 0ull;
    {
        char cpu_err[256];
        StringView cpu_sv = opts->cpu_str != NULL
                                ? ae_string_view_from_cstr(opts->cpu_str)
                                : (StringView){NULL, 0};
        if (!ae_ir_query_target_feature_mask(target.sem_target, cpu_sv, &target_feature_mask, cpu_err, sizeof(cpu_err))) {
            cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_INVALID_ARGS, cpu_err);
            return 1;
        }
    }

    /* 2. Resolve AE_HOME, core, repo */
    CliResolvedPaths paths;
    char err_buf[512];
    if (!cli_resolve_paths(arena, env, opts, target, &paths, true, err_buf, sizeof(err_buf))) {
        cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_CORE_NOT_FOUND, err_buf);
        return 1;
    }

    /* 3. Load entry project graph, core project & hidden runtime package */
    char *entry_cfg = resolve_entry_config_path(arena, env, opts);
    char *core_cfg = cli_path_join(arena, paths.core_dir, "project.ae.toml");
    char *runtime_cfg = cli_path_join(arena, paths.runtime_dir, "project.ae.toml");
    if (!cli_file_exists(runtime_cfg)) {
        char rt_err[512];
        snprintf(
            rt_err, sizeof(rt_err),
            "runtime library not found at '%s' (expected project.ae.toml; set AE_HOME or pass --runtime-dir)",
            paths.runtime_dir
        );
        cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_RUNTIME_NOT_FOUND, rt_err);
        return 1;
    }

    SourceManager *sm = ae_source_manager_create();
    DisplayMapVec dmap = {NULL, 0, 0};
    int exit_code = 1;

    ProjectLoadOptions pl_opts;
    pl_opts.target = target.proj_target;
    pl_opts.mode = opts->mode;
    pl_opts.kind = is_test ? PROJECT_BUILD_KIND_TEST : PROJECT_BUILD_KIND_NORMAL;
    pl_opts.repo_root = ae_string_view_from_cstr(paths.repo_dir);

    ProjectLoadResult entry_plr = ae_project_load(entry_cfg, &pl_opts, sm, arena);
    if (entry_plr.graph == NULL || has_error_diag(entry_plr.diagnostics)) {
        cli_diag_emit_slice(dctx, entry_plr.diagnostics);
        goto cleanup;
    }
    cli_diag_emit_slice(dctx, entry_plr.diagnostics);

    ProjectLoadOptions core_pl_opts = pl_opts;
    core_pl_opts.kind = PROJECT_BUILD_KIND_NORMAL;
    ProjectLoadResult core_plr = ae_project_load(core_cfg, &core_pl_opts, sm, arena);
    if (core_plr.graph == NULL || has_error_diag(core_plr.diagnostics)) {
        cli_diag_emit_slice(dctx, core_plr.diagnostics);
        goto cleanup;
    }
    ProjectLoadResult rt_plr = ae_project_load(runtime_cfg, &core_pl_opts, sm, arena);
    if (rt_plr.graph == NULL || has_error_diag(rt_plr.diagnostics)) {
        cli_diag_emit_slice(dctx, rt_plr.diagnostics);
        goto cleanup;
    }
    const ProjectGraph *graph = entry_plr.graph;
    const Project *core_proj = core_plr.graph->entry_project;
    const Project *rt_proj = rt_plr.graph->entry_project;
    bool ci_sys = path_is_case_insensitive(target.proj_target);

    /* Detect whether entry project IS core itself or runtime itself. */
    bool entry_is_core = str_eq_path(
        sv_to_cstr(arena, graph->entry_project->root_dir),
        sv_to_cstr(arena, core_proj->root_dir),
        ci_sys
    );
    bool entry_is_runtime = str_eq_path(
        sv_to_cstr(arena, graph->entry_project->root_dir),
        sv_to_cstr(arena, rt_proj->root_dir),
        ci_sys
    );

    if (entry_is_core) {
        if (graph->projects.count != 1u || graph->entry_project->dependencies.count != 0u) {
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_PROJECT, DIAGNOSTIC_SEVERITY_ERROR,
                PROJECT_ERROR_INVALID_FIELD_VALUE,
                "core library must not declare active dependencies"
            );
            goto cleanup;
        }
        if (!verify_runtime_isolation(dctx, entry_plr.graph, rt_plr.graph, graph->entry_project, target.proj_target)) {
            goto cleanup;
        }
    } else if (entry_is_runtime) {
        if (graph->projects.count != 1u || graph->entry_project->dependencies.count != 0u) {
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_PROJECT, DIAGNOSTIC_SEVERITY_ERROR,
                PROJECT_ERROR_INVALID_FIELD_VALUE,
                "runtime library must not declare active dependencies"
            );
            goto cleanup;
        }
        if (!verify_core_isolation(dctx, entry_plr.graph, core_plr.graph, target.proj_target)) {
            goto cleanup;
        }
    } else {
        if (!verify_core_isolation(dctx, entry_plr.graph, core_plr.graph, target.proj_target)) {
            goto cleanup;
        }
        if (!verify_runtime_isolation(dctx, entry_plr.graph, rt_plr.graph, core_proj, target.proj_target)) {
            goto cleanup;
        }
    }

    /* Layout:
     *  - entry_is_core:    pid 0 = core (entry), pid 1 = runtime
     *  - entry_is_runtime: pid 0 = core,         pid 1 = runtime (entry)
     *  - normal:           pid 0 = core,         pid 1..N = graph->projects, pid N+1 = runtime */
    size_t total_projs = (entry_is_core || entry_is_runtime) ? 2u : (1u + graph->projects.count + 1u);

    const Project **proj_table = (const Project **)ae_arena_calloc(arena, total_projs, sizeof(const Project *));
    char **proj_keys = (char **)ae_arena_calloc(arena, total_projs, sizeof(char *));
    char **proj_vlabels = (char **)ae_arena_calloc(arena, total_projs, sizeof(char *));
    proj_table[0] = entry_is_core ? graph->entry_project : core_proj;
    proj_keys[0] = cli_arena_strdup(arena, "core");
    proj_vlabels[0] = cli_arena_strdup(arena, "core");

    uint32_t entry_sem_id = entry_is_core ? 0u : 1u;
    uint32_t runtime_sem_id = (uint32_t)(total_projs - 1u);

    if (entry_is_runtime) {
        proj_table[1] = graph->entry_project;
        proj_keys[1] = cli_arena_strdup(arena, "runtime");
        proj_vlabels[1] = cli_arena_strdup(arena, "");
        entry_sem_id = 1u;
        runtime_sem_id = 1u;
    } else if (entry_is_core) {
        proj_table[1] = rt_proj;
        proj_keys[1] = cli_arena_strdup(arena, "runtime");
        proj_vlabels[1] = cli_arena_strdup(arena, "runtime");
        entry_sem_id = 0u;
        runtime_sem_id = 1u;
    } else {
        for (size_t i = 0; i < graph->projects.count; ++i) {
            const Project *p = graph->projects.data[i];
            size_t pid = i + 1u;
            proj_table[pid] = p;
            if (p->is_entry) {
                entry_sem_id = (uint32_t)pid;
                proj_keys[pid] = cli_arena_strdup(arena, "entry");
                proj_vlabels[pid] = cli_arena_strdup(arena, "");
            } else {
                uint64_t h = cli_fnv1a_64(p->root_dir.data, p->root_dir.length);
                char kb[64];
                snprintf(kb, sizeof(kb), "dep_%016llx", (unsigned long long)h);
                proj_keys[pid] = cli_arena_strdup(arena, kb);

                /* Human- & AI-readable deterministic package label for Canonical Virtual Paths (@<label>/...) */
                const char *base_lbl = NULL;
                if (p->name.length > 0u) {
                    base_lbl = sv_to_cstr(arena, p->name);
                } else if (p->build_output.length > 0u &&
                           !ae_string_view_equal(p->build_output, AE_STRING_VIEW_LIT("output"))) {
                    base_lbl = sv_to_cstr(arena, p->build_output);
                } else if (p->root_dir.length > 0u) {
                    const char *rd = sv_to_cstr(arena, p->root_dir);
                    const char *sl = strrchr(rd, '/');
                    base_lbl = (sl != NULL && sl[1] != '\0') ? (sl + 1) : rd;
                } else {
                    base_lbl = "dep";
                }
                char cand[128];
                snprintf(cand, sizeof(cand), "%s", base_lbl);
                bool dup = false;
                for (size_t k = 0; k < pid; ++k) {
                    if (proj_vlabels[k] != NULL && strcmp(proj_vlabels[k], cand) == 0) {
                        dup = true;
                        break;
                    }
                }
                if (dup && p->version.length > 0u) {
                    char *ver = sv_to_cstr(arena, p->version);
                    snprintf(cand, sizeof(cand), "%s-%s", base_lbl, ver);
                    dup = false;
                    for (size_t k = 0; k < pid; ++k) {
                        if (proj_vlabels[k] != NULL && strcmp(proj_vlabels[k], cand) == 0) {
                            dup = true;
                            break;
                        }
                    }
                }
                unsigned disambig = 2u;
                while (dup) {
                    snprintf(cand, sizeof(cand), "%s-%u", base_lbl, disambig++);
                    dup = false;
                    for (size_t k = 0; k < pid; ++k) {
                        if (proj_vlabels[k] != NULL && strcmp(proj_vlabels[k], cand) == 0) {
                            dup = true;
                            break;
                        }
                    }
                }
                proj_vlabels[pid] = cli_arena_strdup(arena, cand);
            }
        }
        proj_table[runtime_sem_id] = rt_proj;
        proj_keys[runtime_sem_id] = cli_arena_strdup(arena, "runtime");
        proj_vlabels[runtime_sem_id] = cli_arena_strdup(arena, "runtime");
    }

    /* 4. Load & parse all selected .ae files + read active [embed] bytes */
    SemanticProjectInput *sem_projs = (SemanticProjectInput *)ae_arena_calloc(
        arena, total_projs, sizeof(SemanticProjectInput)
    );
    bool parse_failed = false;

    for (size_t pid = 0; pid < total_projs; ++pid) {
        const Project *p = proj_table[pid];
        bool is_entry_proj = (pid == (size_t)entry_sem_id);
        sem_projs[pid].project_id = (uint32_t)pid;
        sem_projs[pid].project_key = ae_string_view_from_cstr(proj_keys[pid]);
        sem_projs[pid].is_core = (pid == 0u);
        sem_projs[pid].is_runtime = (pid == (size_t)runtime_sem_id);
        sem_projs[pid].is_entry = is_entry_proj;

        if (p->config_source != NULL) {
            char *cfg_disp = NULL;
            if (is_entry_proj) {
                cfg_disp = cli_arena_strdup(arena, "project.ae.toml");
            } else {
                size_t cl = 1u + strlen(proj_vlabels[pid]) + 1u + strlen("project.ae.toml") + 1u;
                cfg_disp = (char *)ae_arena_calloc(arena, cl, 1u);
                snprintf(cfg_disp, cl, "@%s/project.ae.toml", proj_vlabels[pid]);
            }
            ae_source_set_virtual_path(sm, p->config_source, cfg_disp);
            dmap_push(&dmap, p->config_source, cfg_disp);
        }

        /* Dependencies (do NOT inject synthetic 'core' dep; semantic mounts core automatically) */
        if (pid > 0 && p->dependencies.count > 0) {
            SemanticProjectDepInput *deps = (SemanticProjectDepInput *)ae_arena_calloc(
                arena, p->dependencies.count, sizeof(SemanticProjectDepInput)
            );
            for (size_t d = 0; d < p->dependencies.count; ++d) {
                deps[d].dep_key = p->dependencies.data[d].key;
                uint32_t target_id = 0u;
                for (size_t k = 1; k < total_projs; ++k) {
                    if (proj_table[k] == p->dependencies.data[d].target) {
                        target_id = (uint32_t)k;
                        break;
                    }
                }
                deps[d].target_project_id = target_id;
            }
            sem_projs[pid].dependencies = ae_semantic_proj_dep_slice_make(deps, p->dependencies.count);
        }

        /* Named libraries only (anonymous libs omitted from semantic input) */
        size_t named_lib_cnt = 0;
        for (size_t l = 0; l < p->libraries.count; ++l) {
            if (p->libraries.data[l].key.length > 0) named_lib_cnt += 1u;
        }
        if (named_lib_cnt > 0) {
            SemanticLibraryInput *slibs = (SemanticLibraryInput *)ae_arena_calloc(
                arena, named_lib_cnt, sizeof(SemanticLibraryInput)
            );
            size_t wi = 0;
            for (size_t l = 0; l < p->libraries.count; ++l) {
                if (p->libraries.data[l].key.length > 0) {
                    slibs[wi].key = p->libraries.data[l].key;
                    slibs[wi].kind = to_sem_lib_kind(p->libraries.data[l].kind);
                    wi += 1u;
                }
            }
            sem_projs[pid].libraries = ae_semantic_lib_input_slice_make(slibs, named_lib_cnt);
        }

        /* Active embeds */
        if (p->embeds.count > 0) {
            SemanticEmbedInput *sembs = (SemanticEmbedInput *)ae_arena_calloc(
                arena, p->embeds.count, sizeof(SemanticEmbedInput)
            );
            for (size_t e = 0; e < p->embeds.count; ++e) {
                char *epath = sv_to_cstr(arena, p->embeds.data[e].abs_path);
                size_t elen = 0;
                uint8_t *ebytes = cli_read_file_bytes(arena, epath, &elen);
                if (ebytes == NULL) {
                    char msg[512];
                    snprintf(msg, sizeof(msg), "failed to read embed file '%s'", epath);
                    cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_IO_FAILED, msg);
                    goto cleanup;
                }
                sembs[e].key = p->embeds.data[e].key;
                sembs[e].bytes = (elen > 0) ? (StringView){ebytes, elen} : (StringView){NULL, 0};
            }
            sem_projs[pid].embeds = ae_semantic_embed_input_slice_make(sembs, p->embeds.count);
        }

        /* Sources (+ entry project [test] in test builds) */
        size_t test_file_cnt = (is_test && is_entry_proj) ? p->tests.count : 0u;
        size_t total_units = p->sources.count + test_file_cnt;
        if (total_units > 0) {
            SemanticUnitInput *units = (SemanticUnitInput *)ae_arena_calloc(
                arena, total_units, sizeof(SemanticUnitInput)
            );
            for (size_t u = 0; u < total_units; ++u) {
                bool is_test_u = (u >= p->sources.count);
                const ProjectFile *pf = is_test_u
                                            ? &p->tests.data[u - p->sources.count]
                                            : &p->sources.data[u];
                char *spath = sv_to_cstr(arena, pf->abs_path);
                const Source *src = ae_source_manager_load_file(sm, spath);
                if (src == NULL) {
                    char msg[512];
                    snprintf(msg, sizeof(msg), "failed to read source file '%s'", spath);
                    cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_IO_FAILED, msg);
                    goto cleanup;
                }

                char *rpath = sv_to_cstr(arena, pf->rel_path);
                char *proj_rel = rpath;
                if (pf->abs_path.length > p->root_dir.length) {
                    const char *ap = (const char *)pf->abs_path.data;
                    size_t rl = p->root_dir.length;
                    while (rl > 0 && p->root_dir.data[rl - 1u] == '/') --rl;
                    if (pf->abs_path.length > rl + 1u &&
                        memcmp(ap, p->root_dir.data, rl) == 0 &&
                        ap[rl] == '/') {
                        proj_rel = ae_arena_strndup(
                            arena, ap + rl + 1u, pf->abs_path.length - (rl + 1u)
                        );
                    }
                }
                char *disp = NULL;
                if (is_entry_proj) {
                    disp = proj_rel;
                } else {
                    size_t dl = 1u + strlen(proj_vlabels[pid]) + 1u + strlen(proj_rel) + 1u;
                    disp = (char *)ae_arena_calloc(arena, dl, 1u);
                    snprintf(disp, dl, "@%s/%s", proj_vlabels[pid], proj_rel);
                }
                ae_source_set_virtual_path(sm, src, disp);
                dmap_push(&dmap, src, disp);

                SyntaxParseResult pr = ae_syntax_parse_ex(src, false, arena);
                dctx->display_map = dmap.data;
                dctx->display_map_count = dmap.count;
                if (pr.diagnostics.count > 0) {
                    cli_diag_emit_slice(dctx, pr.diagnostics);
                }
                if (pr.program == NULL || has_error_diag(pr.diagnostics)) {
                    parse_failed = true;
                }
                units[u].source = src;
                units[u].ast = pr.program;
                units[u].rel_path = pf->rel_path;
                units[u].is_test_unit = is_test_u;
            }
            sem_projs[pid].units = ae_semantic_unit_input_slice_make(units, total_units);
        }
    }

    dctx->display_map = dmap.data;
    dctx->display_map_count = dmap.count;
    if (parse_failed) {
        goto cleanup;
    }

    /* 5. Full-program semantic analysis & monomorphization */
    IrDebugInfoLevel eff_debug_info =
        (opts->debug_info != IR_DEBUG_INFO_DEFAULT)
            ? opts->debug_info
            : ((opts->mode == PROJECT_BUILD_MODE_DEBUG) ? IR_DEBUG_INFO_FULL : IR_DEBUG_INFO_NONE);

    SemanticInput sem_in;
    sem_in.projects = ae_semantic_proj_input_slice_make(sem_projs, total_projs);

    SemanticOptions sem_opts;
    memset(&sem_opts, 0, sizeof(sem_opts));
    sem_opts.target = target.sem_target;
    sem_opts.mode = (opts->mode == PROJECT_BUILD_MODE_RELEASE)
                        ? SEMANTIC_BUILD_MODE_RELEASE
                        : SEMANTIC_BUILD_MODE_DEBUG;
    sem_opts.kind = is_test ? SEMANTIC_BUILD_KIND_TEST : SEMANTIC_BUILD_KIND_NORMAL;
    sem_opts.debug_info = (eff_debug_info != IR_DEBUG_INFO_NONE)
                              ? SEMANTIC_DEBUG_INFO_ENABLED
                              : SEMANTIC_DEBUG_INFO_NONE;
    sem_opts.target_feature_mask = target_feature_mask;

    SemanticAnalyzeResult sem_res = ae_semantic_analyze(&sem_in, &sem_opts, arena);
    if (sem_res.diagnostics.count > 0) {
        cli_diag_emit_slice(dctx, sem_res.diagnostics);
    }
    if (sem_res.program == NULL || has_error_diag(sem_res.diagnostics)) {
        goto cleanup;
    }

    const SemanticProgram *prog = sem_res.program;

    if (is_test && opts->test_list) {
        cli_test_print_list(prog, opts, env);
        exit_code = 0;
        goto cleanup;
    }

    /* 6. Artifact finalization & pre-codegen deployment conflict check */
    if (opts->command == CLI_CMD_RUN && !prog->has_entry) {
        cli_diag_emit_simple(
            dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
            CLI_ERROR_NOT_RUNNABLE, "cannot run a library project (entry project has no @entry function)"
        );
        goto cleanup;
    }
    if (opts->emit_static_lib && prog->has_entry) {
        cli_diag_emit_simple(
            dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
            CLI_ERROR_INVALID_ARGS, "'--static' is only valid for non-entry library projects"
        );
        goto cleanup;
    }

    CliArtifactType art_type = CLI_ARTIFACT_EXE;
    if (!is_test && !prog->has_entry) {
        art_type = opts->emit_static_lib ? CLI_ARTIFACT_STATIC_LIB : CLI_ARTIFACT_DYLIB;
    }

    char *base_output = sv_to_cstr(arena, graph->entry_project->build_output);
    char *artifact_base = base_output;
    if (is_test) {
        size_t tbl = strlen(base_output) + 6u;
        artifact_base = (char *)ae_arena_calloc(arena, tbl, 1u);
        snprintf(artifact_base, tbl, "%s_test", base_output);
    }
    char *primary_name = cli_format_artifact_name(arena, target.proj_target, art_type, artifact_base);
    char *reserved_implib_name = NULL;
    if (art_type == CLI_ARTIFACT_DYLIB &&
        target.proj_target.os == PROJECT_OS_WINDOWS &&
        target.proj_target.abi == PROJECT_ABI_MSVC) {
        size_t nl = strlen(base_output) + 5u;
        reserved_implib_name = (char *)ae_arena_calloc(arena, nl, 1u);
        snprintf(reserved_implib_name, nl, "%s.lib", base_output);
    }
    char *reserved_pdb_name = NULL;
    if (art_type != CLI_ARTIFACT_STATIC_LIB &&
        eff_debug_info != IR_DEBUG_INFO_NONE &&
        target.proj_target.os == PROJECT_OS_WINDOWS &&
        target.proj_target.abi == PROJECT_ABI_MSVC) {
        size_t nl = strlen(artifact_base) + 5u;
        reserved_pdb_name = (char *)ae_arena_calloc(arena, nl, 1u);
        snprintf(reserved_pdb_name, nl, "%s.pdb", artifact_base);
    }

    bool ci_paths = path_is_case_insensitive(target.proj_target);
    for (size_t i = 0; i < graph->all_copy_mappings.count; ++i) {
        char *dst_rel = sv_to_cstr(arena, graph->all_copy_mappings.data[i].dst_rel_path);
        if (paths_conflict_rel(primary_name, dst_rel, ci_paths)) {
            char msg[512];
            snprintf(msg, sizeof(msg), "copy_to_output target '%s' conflicts with entry artifact '%s'", dst_rel, primary_name);
            cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_DEPLOY_CONFLICT, msg);
            goto cleanup;
        }
        if (reserved_implib_name != NULL && paths_conflict_rel(reserved_implib_name, dst_rel, ci_paths)) {
            char msg[512];
            snprintf(msg, sizeof(msg), "copy_to_output target '%s' conflicts with reserved import library '%s'", dst_rel, reserved_implib_name);
            cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_DEPLOY_CONFLICT, msg);
            goto cleanup;
        }
        if (reserved_pdb_name != NULL && paths_conflict_rel(reserved_pdb_name, dst_rel, ci_paths)) {
            char msg[512];
            snprintf(msg, sizeof(msg), "copy_to_output target '%s' conflicts with reserved debug symbol file '%s'", dst_rel, reserved_pdb_name);
            cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_DEPLOY_CONFLICT, msg);
            goto cleanup;
        }
    }

    if (opts->command == CLI_CMD_CHECK) {
        exit_code = 0;
        goto cleanup;
    }

    /* 7. Create output directories under <build.dir>/<target>/<mode>/: out/, dep/, obj/ */
    char *run_dir = sv_to_cstr(arena, graph->run_dir);
    char *mode_dir = cli_path_dirname(arena, run_dir);
    char *deps_dir = cli_path_join(arena, mode_dir, "dep");
    char *obj_dir = cli_path_join(arena, mode_dir, "obj");

    if (!cli_mkdir_p(run_dir) || !cli_mkdir_p(deps_dir) || !cli_mkdir_p(obj_dir)) {
        cli_diag_emit_simple(
            dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
            CLI_ERROR_IO_FAILED, "failed to create build output directories"
        );
        goto cleanup;
    }

    const char *obj_ext = cli_obj_extension(target.proj_target);
    const char *lib_pre = cli_static_lib_prefix(target.proj_target);
    const char *lib_suf = cli_static_lib_suffix(target.proj_target);

    /* 8. Emit object files with project-local incremental caching under obj/:
     *    - STATIC_LIB (--static) and RELEASE builds emit a whole-program single LLVM module
     *      (unlocking cross-project inlining / Full-LTO-grade O2 optimization & zero dep/ archiving).
     *    - DEBUG EXE / DYLIB builds emit per-project split objects & archive dep/ static libraries,
     *      sharing ONE IrEmitSession (single TargetMachine, single reachability pass, single type lowering). */
    bool whole_program_module = (art_type == CLI_ARTIFACT_STATIC_LIB) ||
                                (opts->mode == PROJECT_BUILD_MODE_RELEASE);
#ifdef NDEBUG
    bool verify_ir = false;
#else
    bool verify_ir = true;
#endif

    char (*proj_content_hex)[65] = (char (*)[65])ae_arena_calloc(arena, total_projs, 65u);
    for (size_t pid = 0u; pid < total_projs; ++pid) {
        compute_project_content_hash(proj_table[pid], proj_keys[pid], &sem_projs[pid], proj_content_hex[pid]);
    }

    char whole_inputs_hex[65];
    {
        CliSha256 wh;
        cli_sha256_init(&wh);
        hash_build_env_header(&wh, target, opts, eff_debug_info, target_feature_mask, art_type, is_test, whole_program_module, verify_ir);
        cli_sha256_update_u64(&wh, (uint64_t)total_projs);
        cli_sha256_update_u32(&wh, entry_sem_id);
        for (size_t pid = 0u; pid < total_projs; ++pid) {
            cli_sha256_update(&wh, proj_content_hex[pid], 64u);
        }
        cli_sha256_final_hex(&wh, whole_inputs_hex);
    }

    char **proj_artifact_paths = (char **)ae_arena_calloc(arena, total_projs, sizeof(char *));
    char **used_dep_names = (char **)ae_arena_calloc(arena, total_projs, sizeof(char *));
    size_t used_dep_cnt = 0;

    char **dep_obj_paths = (char **)ae_arena_calloc(arena, total_projs, sizeof(char *));
    char **dep_lib_paths = (char **)ae_arena_calloc(arena, total_projs, sizeof(char *));
    char **dep_stamp_paths = (char **)ae_arena_calloc(arena, total_projs, sizeof(char *));
    bool *dep_fast_hit = (bool *)ae_arena_calloc(arena, total_projs, sizeof(bool));
    char (*dep_saved_fine)[65] = (char (*)[65])ae_arena_calloc(arena, total_projs, 65u);
    bool need_ir_session = false;

    if (!whole_program_module) {
        for (size_t pid = 0u; pid < total_projs; ++pid) {
            if (pid == (size_t)entry_sem_id) continue;
            const Project *dp = proj_table[pid];
            bool is_rt_obj = (pid == (size_t)runtime_sem_id);

            char obj_name[128];
            if (is_rt_obj) {
                snprintf(obj_name, sizeof(obj_name), "runtime%s", obj_ext);
            } else {
                snprintf(obj_name, sizeof(obj_name), "dep_%zu%s", pid, obj_ext);
            }
            dep_obj_paths[pid] = cli_path_join(arena, obj_dir, obj_name);

            char stamp_name[128];
            if (is_rt_obj) {
                snprintf(stamp_name, sizeof(stamp_name), "runtime.sha256");
            } else {
                snprintf(stamp_name, sizeof(stamp_name), "dep_%zu.sha256", pid);
            }
            dep_stamp_paths[pid] = cli_path_join(arena, obj_dir, stamp_name);

            if (!is_rt_obj) {
                /* Deterministic collision-safe dep/ archive filename: <pre><output>-<hash16><suf> */
                char *dep_base = sv_to_cstr(arena, dp->build_output);
                uint64_t rhash = cli_fnv1a_64(dp->root_dir.data, dp->root_dir.length);
                char cand_name[256];
                snprintf(cand_name, sizeof(cand_name), "%s%s-%016llx%s", lib_pre, dep_base, (unsigned long long)rhash, lib_suf);

                unsigned suffix_idx = 2u;
                for (;;) {
                    bool collides = false;
                    for (size_t k = 0; k < used_dep_cnt; ++k) {
                        if (str_eq_path(used_dep_names[k], cand_name, ci_paths)) {
                            collides = true;
                            break;
                        }
                    }
                    if (!collides) break;
                    if (suffix_idx > 1000u) {
                        cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_ARTIFACT_NAME_CONFLICT, "unable to resolve dep/ archive name collision");
                        goto cleanup;
                    }
                    snprintf(cand_name, sizeof(cand_name), "%s%s-%016llx-%u%s", lib_pre, dep_base, (unsigned long long)rhash, suffix_idx++, lib_suf);
                }
                used_dep_names[used_dep_cnt++] = cli_arena_strdup(arena, cand_name);
                dep_lib_paths[pid] = cli_path_join(arena, deps_dir, cand_name);
            }

            char s_l1[65], s_l2[65];
            if (cli_cache_read_stamp_pair(arena, dep_stamp_paths[pid], s_l1, s_l2)) {
                memcpy(dep_saved_fine[pid], s_l1, 65u);
                bool out_exists = is_rt_obj
                                      ? cli_file_exists(dep_obj_paths[pid])
                                      : (cli_file_exists(dep_obj_paths[pid]) && cli_file_exists(dep_lib_paths[pid]));
                if (strcmp(s_l2, whole_inputs_hex) == 0 && out_exists) {
                    dep_fast_hit[pid] = true;
                    proj_artifact_paths[pid] = is_rt_obj ? dep_obj_paths[pid] : dep_lib_paths[pid];
                }
            }
            if (!dep_fast_hit[pid]) {
                need_ir_session = true;
            }
        }
    }

    char entry_obj_name[256];
    snprintf(entry_obj_name, sizeof(entry_obj_name), "%s%s", artifact_base, obj_ext);
    char *entry_obj_path = cli_path_join(arena, obj_dir, entry_obj_name);

    char entry_stamp_name[256];
    snprintf(entry_stamp_name, sizeof(entry_stamp_name), "%s.sha256", artifact_base);
    char *entry_stamp_path = cli_path_join(arena, obj_dir, entry_stamp_name);

    char *entry_ll_path = NULL;
    char *entry_bc_path = NULL;
    char *entry_asm_path = NULL;
    if ((opts->emit_flags & IR_EMIT_LLVM_IR) != 0u) {
        char fn[256];
        snprintf(fn, sizeof(fn), "%s.ll", base_output);
        entry_ll_path = cli_path_join(arena, obj_dir, fn);
    }
    if ((opts->emit_flags & IR_EMIT_BITCODE) != 0u) {
        char fn[256];
        snprintf(fn, sizeof(fn), "%s.bc", base_output);
        entry_bc_path = cli_path_join(arena, obj_dir, fn);
    }
    if ((opts->emit_flags & IR_EMIT_ASSEMBLY) != 0u) {
        char fn[256];
        snprintf(fn, sizeof(fn), "%s.s", base_output);
        entry_asm_path = cli_path_join(arena, obj_dir, fn);
    }

    char entry_hex[65];
    {
        CliSha256 eh;
        cli_sha256_init(&eh);
        cli_sha256_update_cstr(&eh, "ENTRY-OBJ");
        cli_sha256_update(&eh, whole_inputs_hex, 64u);
        cli_sha256_update_u32(&eh, (uint32_t)opts->emit_flags);
        cli_sha256_update_cstr(&eh, base_output);
        cli_sha256_update_cstr(&eh, artifact_base);
        cli_sha256_final_hex(&eh, entry_hex);
    }

    bool entry_cache_hit = false;
    {
        char e_l1[65];
        if (cli_cache_read_stamp_pair(arena, entry_stamp_path, e_l1, NULL) &&
            strcmp(e_l1, entry_hex) == 0 &&
            cli_file_exists(entry_obj_path) &&
            (entry_ll_path == NULL || cli_file_exists(entry_ll_path)) &&
            (entry_bc_path == NULL || cli_file_exists(entry_bc_path)) &&
            (entry_asm_path == NULL || cli_file_exists(entry_asm_path))) {
            entry_cache_hit = true;
            proj_artifact_paths[entry_sem_id] = entry_obj_path;
        } else {
            need_ir_session = true;
        }
    }

    bool any_obj_rebuilt = false;
    IrEmitSession *ir_sess = NULL;

    if (need_ir_session) {
        IrSessionOptions sopts;
        memset(&sopts, 0, sizeof(sopts));
        sopts.cpu = opts->cpu_str != NULL ? ae_string_view_from_cstr(opts->cpu_str) : (StringView){NULL, 0};
        sopts.opt_level = IR_OPT_DEFAULT;
        sopts.reloc_mode = IR_RELOC_DEFAULT;
        sopts.code_model = IR_CODE_MODEL_DEFAULT;
        sopts.debug_info = eff_debug_info;
        sopts.prune_unreachable = true;
        sopts.emit_entry_wrapper_any = (!is_test && art_type == CLI_ARTIFACT_EXE);
        sopts.emit_trap_runtime_any = true;
        sopts.emit_test_runner_any = is_test;

        DiagnosticSlice sess_diags = ae_diagnostic_slice_make(NULL, 0u);
        ir_sess = ae_ir_session_create(prog, &sopts, arena, &sess_diags);
        if (ir_sess == NULL) {
            cli_diag_emit_slice(dctx, sess_diags);
            goto cleanup;
        }
    }

    /* 8a. Dependency projects (split-module DEBUG EXE / DYLIB builds only) */
    if (!whole_program_module) {
        const bool *fn_reach = ae_ir_session_fn_reachable(ir_sess);
        const bool *glob_reach = ae_ir_session_global_reachable(ir_sess);

        for (size_t pid = 0u; pid < total_projs; ++pid) {
            if (pid == (size_t)entry_sem_id) continue;
            if (dep_fast_hit[pid]) continue;
            bool is_rt_obj = (pid == (size_t)runtime_sem_id);
            char *art_out_path = is_rt_obj ? dep_obj_paths[pid] : dep_lib_paths[pid];

            char dep_closure_hex[65];
            compute_dep_closure_hash(arena, pid, total_projs, sem_projs, proj_content_hex, dep_closure_hex);

            char dep_fine_hex[65];
            {
                CliSha256 dh;
                cli_sha256_init(&dh);
                hash_build_env_header(&dh, target, opts, eff_debug_info, target_feature_mask, art_type, is_test, whole_program_module, verify_ir);
                cli_sha256_update_cstr(&dh, is_rt_obj ? "RT-FINE" : "DEP-FINE");
                cli_sha256_update_u64(&dh, (uint64_t)pid);
                cli_sha256_update_cstr(&dh, art_out_path);
                cli_sha256_update(&dh, dep_closure_hex, 64u);

                const SemanticFunction **dep_fns = (const SemanticFunction **)ae_arena_calloc(
                    arena, prog->functions.count > 0 ? prog->functions.count : 1u, sizeof(const SemanticFunction *)
                );
                size_t dep_fn_cnt = 0u;
                for (size_t f = 0u; f < prog->functions.count; ++f) {
                    const SemanticFunction *fn = &prog->functions.data[f];
                    if (fn->project_id != (uint32_t)pid) continue;
                    if (fn_reach != NULL && !fn_reach[f]) continue;
                    dep_fns[dep_fn_cnt++] = fn;
                }
                if (dep_fn_cnt > 1u) {
                    qsort(dep_fns, dep_fn_cnt, sizeof(const SemanticFunction *), cmp_fn_link_name);
                }

                const SemanticGlobal **dep_gls = (const SemanticGlobal **)ae_arena_calloc(
                    arena, prog->globals.count > 0 ? prog->globals.count : 1u, sizeof(const SemanticGlobal *)
                );
                size_t dep_gl_cnt = 0u;
                for (size_t g = 0u; g < prog->globals.count; ++g) {
                    const SemanticGlobal *gl = &prog->globals.data[g];
                    if (gl->project_id != (uint32_t)pid) continue;
                    if (glob_reach != NULL && !glob_reach[g]) continue;
                    dep_gls[dep_gl_cnt++] = gl;
                }
                if (dep_gl_cnt > 1u) {
                    qsort(dep_gls, dep_gl_cnt, sizeof(const SemanticGlobal *), cmp_gl_link_name);
                }

                DepHashCtx dctx_h;
                dctx_h.prog = prog;
                dctx_h.h = &dh;
                dctx_h.type_vis = (uint8_t *)ae_arena_calloc(
                    arena, prog->types.count > 0 ? prog->types.count : 1u, sizeof(uint8_t)
                );
                dctx_h.type_ord = (uint32_t *)ae_arena_calloc(
                    arena, prog->types.count > 0 ? prog->types.count : 1u, sizeof(uint32_t)
                );
                dctx_h.next_type_ord = 0u;

                cli_sha256_update_u64(&dh, (uint64_t)dep_fn_cnt);
                for (size_t f = 0u; f < dep_fn_cnt; ++f) {
                    const SemanticFunction *fn = dep_fns[f];
                    cli_sha256_update_u32(&dh, 1u);
                    cli_sha256_update_sv(&dh, fn->link_name);
                    cli_sha256_update_u32(&dh, (uint32_t)fn->linkage);
                    cli_sha256_update_u32(&dh, (fn->body != NULL ? 1u : 0u) |
                                               (fn->is_cold ? 2u : 0u) |
                                               (fn->is_noinline ? 4u : 0u));
                    hash_dep_type(&dctx_h, fn->signature_type_id);
                    if (fn->linkage == SEMANTIC_LINKAGE_INTRINSIC) {
                        cli_sha256_update_u32(&dh, (uint32_t)fn->intrinsic.kind);
                        cli_sha256_update_u32(&dh, (uint32_t)fn->intrinsic.success_order);
                        cli_sha256_update_u32(&dh, (uint32_t)fn->intrinsic.failure_order);
                        cli_sha256_update_u64(&dh, fn->intrinsic.const_arg);
                        hash_dep_type(&dctx_h, fn->intrinsic.target_type_id);
                        hash_dep_type(&dctx_h, fn->intrinsic.aux_type_id);
                    }
                    cli_sha256_update_u64(&dh, (uint64_t)fn->locals.count);
                    for (size_t l = 0u; l < fn->locals.count; ++l) {
                        const SemanticLocal *loc = &fn->locals.data[l];
                        cli_sha256_update_u32(&dh, (loc->is_parameter ? 1u : 0u) |
                                                   (loc->is_stack_storage ? 2u : 0u));
                        hash_dep_type(&dctx_h, loc->type_id);
                        hash_dep_type(&dctx_h, loc->storage_type_id);
                    }
                    if (fn->body != NULL) {
                        hash_dep_stmt(&dctx_h, fn->body);
                    }
                }

                cli_sha256_update_u64(&dh, (uint64_t)dep_gl_cnt);
                for (size_t g = 0u; g < dep_gl_cnt; ++g) {
                    const SemanticGlobal *gl = dep_gls[g];
                    cli_sha256_update_u32(&dh, 2u);
                    cli_sha256_update_sv(&dh, gl->link_name);
                    cli_sha256_update_u32(&dh, (uint32_t)gl->linkage);
                    cli_sha256_update_u32(&dh, (uint32_t)gl->storage_kind);
                    cli_sha256_update_u32(&dh, gl->has_initializer ? 1u : 0u);
                    hash_dep_type(&dctx_h, gl->type_id);
                    hash_dep_type(&dctx_h, gl->storage_type_id);
                    if (gl->has_initializer) {
                        hash_dep_const(&dctx_h, &gl->initializer);
                    }
                }
                cli_sha256_final_hex(&dh, dep_fine_hex);
            }

            bool out_exists = is_rt_obj
                                  ? cli_file_exists(dep_obj_paths[pid])
                                  : (cli_file_exists(dep_obj_paths[pid]) && cli_file_exists(dep_lib_paths[pid]));
            if (dep_saved_fine[pid][0] != '\0' &&
                strcmp(dep_saved_fine[pid], dep_fine_hex) == 0 &&
                out_exists) {
                (void)cli_cache_write_stamp_pair(dep_stamp_paths[pid], dep_fine_hex, whole_inputs_hex);
                proj_artifact_paths[pid] = art_out_path;
                continue;
            }

            IrEmitOptions ir_opts;
            memset(&ir_opts, 0, sizeof(ir_opts));
            ir_opts.module_name = ae_string_view_from_cstr(proj_keys[pid]);
            ir_opts.cpu = opts->cpu_str != NULL ? ae_string_view_from_cstr(opts->cpu_str) : (StringView){NULL, 0};
            ir_opts.emit_flags = IR_EMIT_OBJECT;
            ir_opts.artifact = (art_type == CLI_ARTIFACT_DYLIB) ? IR_ARTIFACT_DYNAMIC_LIB : IR_ARTIFACT_EXECUTABLE;
            ir_opts.emit_project_id = (uint32_t)pid;
            ir_opts.opt_level = IR_OPT_DEFAULT;
            ir_opts.reloc_mode = IR_RELOC_DEFAULT;
            ir_opts.code_model = IR_CODE_MODEL_DEFAULT;
            ir_opts.debug_info = eff_debug_info;
            ir_opts.verify_module = verify_ir;
            ir_opts.emit_entry_wrapper = false;
            ir_opts.emit_trap_runtime = is_rt_obj;
            ir_opts.prune_unreachable = true;

            Arena *ir_arena = ae_arena_create();
            IrEmitResult ir_res = ae_ir_session_emit(ir_sess, &ir_opts, ir_arena);
            if (!ir_res.ok || ir_res.output.object.count == 0) {
                cli_diag_emit_slice(dctx, ir_res.diagnostics);
                ae_arena_destroy(ir_arena);
                ae_ir_session_destroy(ir_sess);
                goto cleanup;
            }

            if (!cli_write_file_bytes(dep_obj_paths[pid], ir_res.output.object.data, ir_res.output.object.count)) {
                ae_arena_destroy(ir_arena);
                ae_ir_session_destroy(ir_sess);
                cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_IO_FAILED, "failed to write dependency object file");
                goto cleanup;
            }
            ae_arena_destroy(ir_arena);

            if (!is_rt_obj) {
                const char *objs_one[1] = {dep_obj_paths[pid]};
                if (!cli_archive_static_lib(arena, dctx, target, &paths, dep_lib_paths[pid], objs_one, 1u)) {
                    ae_ir_session_destroy(ir_sess);
                    goto cleanup;
                }
            }
            (void)cli_cache_write_stamp_pair(dep_stamp_paths[pid], dep_fine_hex, whole_inputs_hex);
            proj_artifact_paths[pid] = art_out_path;
            any_obj_rebuilt = true;
        }
    }

    /* 8b. Entry project IR emission (+ optional --emit debug artifacts into obj/) */
    if (!entry_cache_hit) {
        IrEmitOptions ir_opts;
        memset(&ir_opts, 0, sizeof(ir_opts));
        ir_opts.module_name = ae_string_view_from_cstr(base_output);
        ir_opts.cpu = opts->cpu_str != NULL ? ae_string_view_from_cstr(opts->cpu_str) : (StringView){NULL, 0};
        ir_opts.emit_flags = IR_EMIT_OBJECT | opts->emit_flags;
        ir_opts.artifact = (art_type == CLI_ARTIFACT_EXE)
                               ? IR_ARTIFACT_EXECUTABLE
                               : (art_type == CLI_ARTIFACT_DYLIB ? IR_ARTIFACT_DYNAMIC_LIB : IR_ARTIFACT_STATIC_LIB);
        ir_opts.emit_project_id = whole_program_module ? SEMANTIC_INVALID_ID : entry_sem_id;
        ir_opts.opt_level = IR_OPT_DEFAULT;
        ir_opts.reloc_mode = IR_RELOC_DEFAULT;
        ir_opts.code_model = IR_CODE_MODEL_DEFAULT;
        ir_opts.debug_info = eff_debug_info;
        ir_opts.verify_module = verify_ir;
        ir_opts.emit_entry_wrapper = (!is_test && art_type == CLI_ARTIFACT_EXE);
        ir_opts.emit_trap_runtime = whole_program_module || (entry_sem_id == runtime_sem_id);
        ir_opts.emit_test_runner = is_test;
        ir_opts.prune_unreachable = true;

        Arena *ir_arena = ae_arena_create();
        IrEmitResult ir_res = ae_ir_session_emit(ir_sess, &ir_opts, ir_arena);
        if (!ir_res.ok || ir_res.output.object.count == 0) {
            cli_diag_emit_slice(dctx, ir_res.diagnostics);
            ae_arena_destroy(ir_arena);
            ae_ir_session_destroy(ir_sess);
            goto cleanup;
        }

        if (!cli_write_file_bytes(entry_obj_path, ir_res.output.object.data, ir_res.output.object.count)) {
            ae_arena_destroy(ir_arena);
            ae_ir_session_destroy(ir_sess);
            cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_IO_FAILED, "failed to write entry object file");
            goto cleanup;
        }
        proj_artifact_paths[entry_sem_id] = entry_obj_path;

        if (entry_ll_path != NULL) {
            if (!cli_write_file_bytes(entry_ll_path, ir_res.output.llvm_ir.data, ir_res.output.llvm_ir.length)) {
                ae_arena_destroy(ir_arena);
                ae_ir_session_destroy(ir_sess);
                cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_IO_FAILED, "failed to write .ll debug output");
                goto cleanup;
            }
        }
        if (entry_bc_path != NULL) {
            if (!cli_write_file_bytes(entry_bc_path, ir_res.output.bitcode.data, ir_res.output.bitcode.count)) {
                ae_arena_destroy(ir_arena);
                ae_ir_session_destroy(ir_sess);
                cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_IO_FAILED, "failed to write .bc debug output");
                goto cleanup;
            }
        }
        if (entry_asm_path != NULL) {
            if (!cli_write_file_bytes(entry_asm_path, ir_res.output.assembly.data, ir_res.output.assembly.length)) {
                ae_arena_destroy(ir_arena);
                ae_ir_session_destroy(ir_sess);
                cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_IO_FAILED, "failed to write .s debug output");
                goto cleanup;
            }
        }
        ae_arena_destroy(ir_arena);
        (void)cli_cache_write_stamp_pair(entry_stamp_path, entry_hex, NULL);
        any_obj_rebuilt = true;
    }

    if (ir_sess != NULL) {
        ae_ir_session_destroy(ir_sess);
        ir_sess = NULL;
    }

    /* 9. Final archive or native link (cached via link stamp under obj/) */
    char *out_primary_path = cli_path_join(arena, run_dir, primary_name);
    char link_stamp_name[256];
    snprintf(link_stamp_name, sizeof(link_stamp_name), "%s.link.sha256", artifact_base);
    char *link_stamp_path = cli_path_join(arena, obj_dir, link_stamp_name);

    if (art_type == CLI_ARTIFACT_STATIC_LIB) {
        char link_hex[65];
        CliSha256 lh;
        cli_sha256_init(&lh);
        cli_sha256_update_cstr(&lh, "ARCHIVE-V1");
        cli_sha256_update(&lh, entry_hex, 64u);
        cli_sha256_update_cstr(&lh, out_primary_path);
        cli_sha256_final_hex(&lh, link_hex);

        char l_l1[65];
        bool archive_hit = !any_obj_rebuilt &&
                           cli_cache_read_stamp_pair(arena, link_stamp_path, l_l1, NULL) &&
                           strcmp(l_l1, link_hex) == 0 &&
                           cli_file_exists(out_primary_path);
        if (!archive_hit) {
            const char *objs_one[1] = {proj_artifact_paths[entry_sem_id]};
            if (!cli_archive_static_lib(arena, dctx, target, &paths, out_primary_path, objs_one, 1u)) {
                goto cleanup;
            }
            (void)cli_cache_write_stamp_pair(link_stamp_path, link_hex, NULL);
        }
    } else {
        /* Assemble inputs in strict topological order: entry -> deps -> core,
         * each project followed immediately by its own active [library] in select order. */
        size_t max_inputs = total_projs;
        for (size_t i = 0; i < total_projs; ++i) {
            max_inputs += proj_table[i]->libraries.count;
        }
        CliLinkInputItem *linputs = (CliLinkInputItem *)ae_arena_calloc(
            arena, max_inputs > 0 ? max_inputs : 1u, sizeof(CliLinkInputItem)
        );
        size_t licnt = 0;

        /* Order:
         *  - entry_is_core: core (pid=0, entry .o) -> runtime (pid=1, .o)
         *  - otherwise:     entry (pid=1) -> deps (pid=2..N) -> runtime (.o) -> core (pid=0, .a)
         * Passing runtime as an object file before core.a ensures single-pass acyclic linking. */
        for (size_t step = 0; step < total_projs; ++step) {
            size_t pid = entry_is_core ? step : ((step + 1u < total_projs) ? (step + 1u) : 0u);
            const Project *p = proj_table[pid];
            if (proj_artifact_paths[pid] != NULL) {
                linputs[licnt].kind = CLI_LINK_INPUT_FILE;
                linputs[licnt].value = proj_artifact_paths[pid];
                licnt += 1u;
            }

            for (size_t l = 0; l < p->libraries.count; ++l) {
                const ProjectLibrary *lib = &p->libraries.data[l];
                if (lib->source == PROJECT_LIBRARY_SOURCE_PATH) {
                    linputs[licnt].kind = CLI_LINK_INPUT_FILE;
                    linputs[licnt].value = sv_to_cstr(arena, lib->abs_path);
                    licnt += 1u;
                } else if (lib->kind == PROJECT_LIBRARY_FRAMEWORK) {
                    linputs[licnt].kind = CLI_LINK_INPUT_FRAMEWORK;
                    linputs[licnt].value = sv_to_cstr(arena, lib->system_name);
                    licnt += 1u;
                } else {
                    linputs[licnt].kind = CLI_LINK_INPUT_SYSTEM_LIB;
                    linputs[licnt].value = sv_to_cstr(arena, lib->system_name);
                    licnt += 1u;
                }
            }
        }

        bool has_entry_exports = false;
        for (size_t f = 0; f < prog->functions.count; ++f) {
            if (prog->functions.data[f].linkage == SEMANTIC_LINKAGE_EXPORT &&
                prog->functions.data[f].is_entry_project) {
                has_entry_exports = true;
                break;
            }
        }
        if (!has_entry_exports) {
            for (size_t g = 0; g < prog->globals.count; ++g) {
                if (prog->globals.data[g].linkage == SEMANTIC_LINKAGE_EXPORT &&
                    prog->globals.data[g].is_entry_project) {
                    has_entry_exports = true;
                    break;
                }
            }
        }

        CliLinkRequest lreq;
        memset(&lreq, 0, sizeof(lreq));
        lreq.target = target;
        lreq.artifact_type = art_type;
        lreq.windows_subsystem = is_test
                                     ? PROJECT_WINDOWS_SUBSYSTEM_CONSOLE
                                     : graph->entry_project->windows_subsystem;
        lreq.output_base_name = artifact_base;
        lreq.out_primary_path = out_primary_path;
        lreq.out_implib_path = (reserved_implib_name != NULL) ? cli_path_join(arena, run_dir, reserved_implib_name) : NULL;
        lreq.out_pdb_path = (reserved_pdb_name != NULL) ? cli_path_join(arena, run_dir, reserved_pdb_name) : NULL;
        lreq.emit_dsym = (target.proj_target.os == PROJECT_OS_MACOS && eff_debug_info != IR_DEBUG_INFO_NONE);
        lreq.has_entry_exports = has_entry_exports;
        lreq.is_release = (opts->mode == PROJECT_BUILD_MODE_RELEASE);
        lreq.inputs = linputs;
        lreq.input_count = licnt;
        lreq.paths = &paths;

        char link_hex[65];
        bool ext_libs_readable = true;
        {
            CliSha256 lh;
            cli_sha256_init(&lh);
            cli_sha256_update_cstr(&lh, "LINK-V2");
            cli_sha256_update(&lh, whole_inputs_hex, 64u);
            cli_sha256_update_u32(&lh, (uint32_t)lreq.windows_subsystem);
            cli_sha256_update_cstr(&lh, lreq.output_base_name);
            cli_sha256_update_cstr(&lh, lreq.out_primary_path);
            cli_sha256_update_cstr(&lh, lreq.out_implib_path);
            cli_sha256_update_cstr(&lh, lreq.out_pdb_path);
            cli_sha256_update_u32(&lh, lreq.emit_dsym ? 1u : 0u);
            cli_sha256_update_u32(&lh, lreq.has_entry_exports ? 1u : 0u);
            cli_sha256_update_u32(&lh, lreq.is_release ? 1u : 0u);
            cli_sha256_update_cstr(&lh, paths.sysroot_dir);
            cli_sha256_update_cstr(&lh, getenv("AE_MSVC_SYSROOT"));
            cli_sha256_update_cstr(&lh, getenv("LIB"));
            cli_sha256_update_cstr(&lh, getenv("AE_MACOS_SDK"));
            cli_sha256_update_cstr(&lh, getenv("SDKROOT"));
            cli_sha256_update_u64(&lh, (uint64_t)licnt);
            for (size_t i = 0u; i < licnt; ++i) {
                cli_sha256_update_u32(&lh, (uint32_t)linputs[i].kind);
                cli_sha256_update_cstr(&lh, linputs[i].value);
                if (linputs[i].kind == CLI_LINK_INPUT_FILE) {
                    bool is_proj_art = false;
                    for (size_t pid = 0u; pid < total_projs; ++pid) {
                        if (proj_artifact_paths[pid] == linputs[i].value) {
                            is_proj_art = true;
                            break;
                        }
                    }
                    if (!is_proj_art) {
                        size_t flen = 0u;
                        uint8_t *fbytes = cli_read_file_bytes(arena, linputs[i].value, &flen);
                        if (fbytes == NULL) {
                            ext_libs_readable = false;
                        } else {
                            cli_sha256_update_u64(&lh, (uint64_t)flen);
                            cli_sha256_update(&lh, fbytes, flen);
                        }
                    }
                }
            }
            cli_sha256_final_hex(&lh, link_hex);
        }

        bool need_implib = (lreq.out_implib_path != NULL && lreq.has_entry_exports);
        bool need_pdb = (lreq.out_pdb_path != NULL);
        bool dsym_ready = true;
#if defined(__APPLE__)
        if (lreq.emit_dsym) {
            size_t dcap = strlen(out_primary_path) + 6u;
            char *dpath = (char *)ae_arena_calloc(arena, dcap, 1u);
            snprintf(dpath, dcap, "%s.dSYM", out_primary_path);
            dsym_ready = cli_dir_exists(dpath);
        }
#endif
        char l_l1[65];
        bool link_hit = !any_obj_rebuilt && ext_libs_readable &&
                        cli_cache_read_stamp_pair(arena, link_stamp_path, l_l1, NULL) &&
                        strcmp(l_l1, link_hex) == 0 &&
                        cli_file_exists(out_primary_path) &&
                        (!need_implib || cli_file_exists(lreq.out_implib_path)) &&
                        (!need_pdb || cli_file_exists(lreq.out_pdb_path)) &&
                        dsym_ready;
        if (!link_hit) {
            if (!cli_link_artifact(arena, dctx, &lreq)) {
                goto cleanup;
            }
            if (ext_libs_readable) {
                (void)cli_cache_write_stamp_pair(link_stamp_path, link_hex, NULL);
            }
        }
    }

    /* 10. Deploy [copy_to_output] files safely into run_dir (out/) */
    char *real_run_dir = cli_path_real(arena, run_dir);
    for (size_t i = 0; i < graph->all_copy_mappings.count; ++i) {
        char *src_abs = sv_to_cstr(arena, graph->all_copy_mappings.data[i].src_abs_path);
        char *dst_rel = sv_to_cstr(arena, graph->all_copy_mappings.data[i].dst_rel_path);
        char *dst_abs = cli_path_join(arena, run_dir, dst_rel);
        char *dst_parent = cli_path_dirname(arena, dst_abs);

        if (!cli_mkdir_p(dst_parent)) {
            char msg[512];
            snprintf(msg, sizeof(msg), "failed to create deploy parent directory '%s'", dst_parent);
            cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_IO_FAILED, msg);
            goto cleanup;
        }

        char *real_parent = cli_path_real(arena, dst_parent);
        if (real_run_dir == NULL || real_parent == NULL || !path_is_within(real_run_dir, real_parent, ci_paths)) {
            char msg[512];
            snprintf(msg, sizeof(msg), "deploy destination '%s' escapes output run directory", dst_rel);
            cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_DEPLOY_CONFLICT, msg);
            goto cleanup;
        }

        if (!cli_copy_file(src_abs, dst_abs)) {
            char msg[512];
            snprintf(msg, sizeof(msg), "failed to copy '%s' to '%s'", src_abs, dst_abs);
            cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_IO_FAILED, msg);
            goto cleanup;
        }
    }

    /* 11. If 'ae test', execute discovered tests via subprocess runner */
    if (is_test) {
        exit_code = cli_test_execute(prog, out_primary_path, opts, env, dctx);
        goto cleanup;
    }

    /* 12. If 'ae run', execute built binary in caller's CWD and forward exit code */
    if (opts->command == CLI_CMD_RUN) {
        size_t run_argc = 1u + opts->run_arg_count;
        const char **run_argv = (const char **)ae_arena_calloc(arena, run_argc, sizeof(const char *));
        run_argv[0] = out_primary_path;
        for (size_t i = 0; i < opts->run_arg_count; ++i) {
            run_argv[i + 1u] = opts->run_args[i];
        }
        CliProcessResult rp = cli_run_process(arena, run_argv, run_argc, env->cwd, false);
        if (!rp.spawned) {
            char msg[512];
            snprintf(msg, sizeof(msg), "failed to execute built binary '%s'", out_primary_path);
            cli_diag_emit_simple(dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_RUN_FAILED, msg);
            goto cleanup;
        }
        exit_code = rp.exit_code;
        goto cleanup;
    }

    exit_code = 0;

cleanup:
    ae_free(dmap.data);
    ae_source_manager_destroy(sm);
    return exit_code;
}

int ae_cli_run_with_env(int argc, const char *const *argv, const CliEnv *env) {
    CliOptions opts;
    char err_buf[512];
    if (!cli_parse_args(argc, argv, &opts, err_buf, sizeof(err_buf))) {
        /* Respect --diag-format=jsonl even on parse error if already parsed */
        CliDiagContext dctx = cli_diag_ctx_make(&opts, env);
        cli_diag_emit_simple(&dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR, CLI_ERROR_INVALID_ARGS, err_buf);
        return 1;
    }

    if (opts.command == CLI_CMD_HELP) {
        FILE *out = (env->out_stream != NULL) ? env->out_stream : stdout;
        cli_print_help(out, opts.help_target);
        return 0;
    }

    Arena *arena = ae_arena_create();
    CliDiagContext dctx = cli_diag_ctx_make(&opts, env);
    int rc = 1;

    switch (opts.command) {
    case CLI_CMD_INIT:
        rc = cli_run_init_cmd(arena, &opts, env, &dctx);
        break;
    case CLI_CMD_FMT:
        rc = cli_run_fmt_cmd(arena, &opts, env, &dctx);
        break;
    case CLI_CMD_VERSION:
        rc = run_version_cmd(arena, &opts, env);
        break;
    case CLI_CMD_CLEAN:
        rc = run_clean_cmd(arena, &opts, env, &dctx);
        break;
    case CLI_CMD_DOC:
        rc = cli_run_doc_cmd(arena, &opts, env, &dctx);
        break;
    case CLI_CMD_CHECK:
    case CLI_CMD_BUILD:
    case CLI_CMD_RUN:
    case CLI_CMD_TEST:
        rc = run_compile_pipeline(arena, &opts, env, &dctx);
        break;
    case CLI_CMD_NONE:
    case CLI_CMD_HELP:
        rc = 0;
        break;
    }

    ae_arena_destroy(arena);
    return rc;
}
