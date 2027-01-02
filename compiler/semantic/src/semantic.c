#include "sema_internal.h"

#include <stdlib.h>
#include <string.h>

/* ========================================================================= */
/* Input contract precondition validation (aborts on violation per §3.1)     */
/* ========================================================================= */
static bool is_valid_rel_path(StringView rp) {
    if (!ae_string_view_is_valid(rp) || rp.length == 0) return false;
    if (rp.data[0] == '/' || rp.data[rp.length - 1] == '/') return false;
    size_t seg_start = 0;
    for (size_t i = 0; i <= rp.length; ++i) {
        if (i < rp.length && rp.data[i] == '\\') return false;
        if (i == rp.length || rp.data[i] == '/') {
            size_t slen = i - seg_start;
            if (slen == 0) return false;
            if ((slen == 1 && rp.data[seg_start] == '.') ||
                (slen == 2 && rp.data[seg_start] == '.' && rp.data[seg_start + 1] == '.')) {
                return false;
            }
            seg_start = i + 1;
        }
    }
    return true;
}

static bool has_dep_cycle_dfs(
    const SemanticInput *input,
    uint32_t u,
    uint8_t *color
) {
    color[u] = 1;
    const SemanticProjectDepInputSlice deps = input->projects.data[u].dependencies;
    for (size_t i = 0; i < deps.count; ++i) {
        uint32_t v = deps.data[i].target_project_id;
        if (color[v] == 1) return true;
        if (color[v] == 0 && has_dep_cycle_dfs(input, v, color)) return true;
    }
    color[u] = 2;
    return false;
}

static void validate_inputs_or_abort(
    const SemanticInput *input,
    const SemanticOptions *options,
    Arena *result_arena,
    SemanticTargetLayout *out_layout,
    uint32_t *out_core_id,
    uint32_t *out_runtime_id,
    uint32_t *out_entry_id
) {
    if (input == NULL || options == NULL || result_arena == NULL) abort();
    if (input->projects.count == 0 || input->projects.data == NULL) abort();
    if (options->mode != SEMANTIC_BUILD_MODE_DEBUG && options->mode != SEMANTIC_BUILD_MODE_RELEASE) abort();
    if (options->kind != SEMANTIC_BUILD_KIND_NORMAL && options->kind != SEMANTIC_BUILD_KIND_TEST) abort();
    if (options->debug_info != SEMANTIC_DEBUG_INFO_DEFAULT &&
        options->debug_info != SEMANTIC_DEBUG_INFO_NONE &&
        options->debug_info != SEMANTIC_DEBUG_INFO_ENABLED) {
        abort();
    }
    if (!sema_resolve_target_layout(options->target, out_layout)) abort();

    size_t pcount = input->projects.count;
    if (pcount > UINT32_MAX - 1u) abort();

    uint32_t core_count = 0;
    uint32_t runtime_count = 0;
    uint32_t entry_count = 0;
    *out_core_id = 0;
    *out_runtime_id = UINT32_MAX;
    *out_entry_id = 0;

    for (size_t i = 0; i < pcount; ++i) {
        const SemanticProjectInput *p = &input->projects.data[i];
        if (p->project_id != (uint32_t)i) abort();
        if (p->is_core && p->is_runtime) abort();
        if (!ae_string_view_is_valid(p->project_key) || p->project_key.length == 0) abort();
        for (size_t c = 0; c < p->project_key.length; ++c) {
            if (p->project_key.data[c] < 0x20u || p->project_key.data[c] > 0x7Eu) abort();
        }
        for (size_t j = 0; j < i; ++j) {
            if (ae_string_view_equal(p->project_key, input->projects.data[j].project_key)) abort();
        }
        if (p->is_core) {
            core_count += 1;
            *out_core_id = (uint32_t)i;
        }
        if (p->is_runtime) {
            runtime_count += 1;
            *out_runtime_id = (uint32_t)i;
            if (p->dependencies.count > 0) abort();
        }
        if (p->is_entry) {
            entry_count += 1;
            *out_entry_id = (uint32_t)i;
        }

        if (p->dependencies.count > 0 && p->dependencies.data == NULL) abort();
        for (size_t d = 0; d < p->dependencies.count; ++d) {
            const SemanticProjectDepInput *dep = &p->dependencies.data[d];
            if (!ae_string_view_is_valid(dep->dep_key) || dep->dep_key.length == 0) abort();
            if (dep->target_project_id >= pcount || dep->target_project_id == (uint32_t)i) abort();
            for (size_t prev = 0; prev < d; ++prev) {
                if (ae_string_view_equal(dep->dep_key, p->dependencies.data[prev].dep_key)) abort();
            }
        }

        if (p->embeds.count > 0 && p->embeds.data == NULL) abort();
        for (size_t e = 0; e < p->embeds.count; ++e) {
            const SemanticEmbedInput *emb = &p->embeds.data[e];
            if (!ae_string_view_is_valid(emb->key) || emb->key.length == 0) abort();
            if (!ae_string_view_is_valid(emb->bytes)) abort();
            for (size_t prev = 0; prev < e; ++prev) {
                if (ae_string_view_equal(emb->key, p->embeds.data[prev].key)) abort();
            }
        }

        if (p->libraries.count > 0 && p->libraries.data == NULL) abort();
        for (size_t l = 0; l < p->libraries.count; ++l) {
            const SemanticLibraryInput *lib = &p->libraries.data[l];
            if (!ae_string_view_is_valid(lib->key) || lib->key.length == 0) abort();
            if (lib->kind != SEMANTIC_LIBRARY_STATIC &&
                lib->kind != SEMANTIC_LIBRARY_DYNAMIC &&
                lib->kind != SEMANTIC_LIBRARY_FRAMEWORK) {
                abort();
            }
            for (size_t prev = 0; prev < l; ++prev) {
                if (ae_string_view_equal(lib->key, p->libraries.data[prev].key)) abort();
            }
        }

        if (p->units.count > 0 && p->units.data == NULL) abort();
        for (size_t u = 0; u < p->units.count; ++u) {
            const SemanticUnitInput *unit = &p->units.data[u];
            if (unit->source == NULL || unit->ast == NULL) abort();
            if (!is_valid_rel_path(unit->rel_path)) abort();
            if (unit->is_test_unit && (options->kind != SEMANTIC_BUILD_KIND_TEST || !p->is_entry)) {
                abort();
            }
        }
    }

    if (core_count != 1 || runtime_count > 1 || entry_count != 1) abort();

    /* No project may declare a dependency on the hidden runtime package */
    if (*out_runtime_id != UINT32_MAX) {
        for (size_t i = 0; i < pcount; ++i) {
            const SemanticProjectDepInputSlice deps = input->projects.data[i].dependencies;
            for (size_t d = 0; d < deps.count; ++d) {
                if (deps.data[d].target_project_id == *out_runtime_id) abort();
            }
        }
    }

    /* Check project dependency graph is acyclic */
    uint8_t *color = (uint8_t *)ae_calloc(pcount, sizeof(uint8_t));
    bool cycle = false;
    for (uint32_t i = 0; i < (uint32_t)pcount; ++i) {
        if (color[i] == 0 && has_dep_cycle_dfs(input, i, color)) {
            cycle = true;
            break;
        }
    }
    ae_free(color);
    if (cycle) abort();
}

/* ========================================================================= */
/* Deterministic diagnostic sorting, dedup & SemanticProgram freezing        */
/* ========================================================================= */
static int compare_diag_entries(const void *pa, const void *pb) {
    const SemaDiagEntry *a = (const SemaDiagEntry *)pa;
    const SemaDiagEntry *b = (const SemaDiagEntry *)pb;

    if (a->stage_order != b->stage_order) return (a->stage_order < b->stage_order) ? -1 : 1;
    if (a->project_id != b->project_id) return (a->project_id < b->project_id) ? -1 : 1;
    if (a->unit_index != b->unit_index) return (a->unit_index < b->unit_index) ? -1 : 1;
    if (a->diag.span.begin != b->diag.span.begin) return (a->diag.span.begin < b->diag.span.begin) ? -1 : 1;
    if (a->diag.span.end != b->diag.span.end) return (a->diag.span.end < b->diag.span.end) ? -1 : 1;
    if (a->diag.code != b->diag.code) return (a->diag.code < b->diag.code) ? -1 : 1;
    if (a->seq != b->seq) return (a->seq < b->seq) ? -1 : 1;
    return 0;
}

static uint64_t hash_diag_dedup_key(const Diagnostic *d) {
    uint64_t h = AE_FNV1A_64_OFFSET;
    h = ae_hash_u32(h, (uint32_t)d->severity);
    h = ae_hash_u32(h, (uint32_t)d->code);
    h = ae_hash_ptr(h, d->source);
    h = ae_hash_u64(h, (uint64_t)d->span.begin);
    h = ae_hash_u64(h, (uint64_t)d->span.end);
    if (d->message.data != NULL && d->message.length > 0) {
        h = ae_hash_bytes(h, d->message.data, d->message.length);
    }
    return h;
}

static bool diag_dedup_eq(const void *eq_ctx, uint32_t existing_idx, const void *key) {
    const SemaDiagEntry *entries = (const SemaDiagEntry *)eq_ctx;
    const Diagnostic *a = &entries[existing_idx].diag;
    const Diagnostic *b = (const Diagnostic *)key;
    return a->severity == b->severity &&
           a->code == b->code &&
           a->source == b->source &&
           a->span.begin == b->span.begin &&
           a->span.end == b->span.end &&
           ae_string_view_equal(a->message, b->message);
}

static void sort_diagnostics(Arena *scratch, SemaDiagEntryVector *diags) {
    if (diags->count <= 1) {
        return;
    }
    qsort(diags->data, diags->count, sizeof(SemaDiagEntry), compare_diag_entries);

    AeHashIndex seen = ae_hash_index_make(scratch);
    ae_hash_index_reserve(&seen, diags->count);
    size_t write_idx = 0;
    for (size_t i = 0; i < diags->count; ++i) {
        const Diagnostic *d = &diags->data[i].diag;
        uint64_t h = hash_diag_dedup_key(d);
        if (ae_hash_index_insert(&seen, h, d, (uint32_t)write_idx, diag_dedup_eq, diags->data, NULL)) {
            if (write_idx != i) {
                diags->data[write_idx] = diags->data[i];
            }
            write_idx += 1;
        }
    }
    diags->count = write_idx;
}

static SemanticFunctionId resolve_rt_hook_id(
    SemaContext *ctx,
    const SemaSymbol *sym,
    SemanticCallConv exp_cc,
    size_t exp_params,
    const SemanticTypeId *exp_ptids,
    SemanticReturnKind exp_rk,
    SemanticTypeId exp_rtid
) {
    if (sym == NULL || sym->kind != SEMA_SYM_FUNC || sym->is_generic ||
        !sym->sig_resolved || sym->func_id >= ctx->functions.count) {
        return SEMANTIC_INVALID_ID;
    }
    const SemanticFunction *fn = &ctx->functions.data[sym->func_id];
    const SemanticType *ft = &ctx->types.data[fn->signature_type_id];
    if (fn->body == NULL || ft->kind != SEMANTIC_TYPE_FUNCTION ||
        ft->data.func_info.call_conv != exp_cc ||
        ft->data.func_info.parameter_types.count != exp_params ||
        ft->data.func_info.return_kind != exp_rk) {
        return SEMANTIC_INVALID_ID;
    }
    if (exp_rk == SEMANTIC_RETURN_VALUE && ft->data.func_info.return_type_id != exp_rtid) {
        return SEMANTIC_INVALID_ID;
    }
    for (size_t i = 0; i < exp_params; ++i) {
        if (ft->data.func_info.parameter_types.data[i] != exp_ptids[i]) {
            return SEMANTIC_INVALID_ID;
        }
    }
    return sym->func_id;
}

static SemanticProgram *freeze_program(SemaContext *ctx) {
    SemanticProgram *prog = (SemanticProgram *)ae_arena_calloc(ctx->result_arena, 1, sizeof(SemanticProgram));
    prog->target = ctx->target;
    prog->mode = ctx->options->mode;
    prog->kind = ctx->options->kind;
    prog->debug_info_enabled = ctx->debug_info_enabled;
    prog->core_types = ctx->core_types;
    prog->project_count = ctx->project_count;
    prog->runtime_project_id = ctx->runtime_project_id;
    prog->has_entry = ctx->has_entry;
    prog->entry_function_id = ctx->has_entry ? ctx->entry_func_id : SEMANTIC_INVALID_ID;
    prog->rt_trap_id = SEMANTIC_INVALID_ID;
    prog->rt_trap_at_id = SEMANTIC_INVALID_ID;
    prog->rt_test_fail_id = SEMANTIC_INVALID_ID;
    prog->rt_test_abort_id = SEMANTIC_INVALID_ID;
    prog->rt_test_log_id = SEMANTIC_INVALID_ID;
    prog->rt_test_main_id = SEMANTIC_INVALID_ID;

    if (ctx->runtime_project_id != UINT32_MAX) {
        SemanticTypeId ro_u8 = sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_READONLY, ctx->core_types.type_u8);
        SemanticTypeId ro_ro_u8 = sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_READONLY, ro_u8);
        SemanticTypeId fn_void = sema_intern_func(ctx, NULL, 0, SEMANTIC_CALL_CONV_DEFAULT, SEMANTIC_RETURN_NONE, SEMANTIC_INVALID_ID);
        SemanticTypeId ro_fn_void = sema_intern_ref(ctx, SYNTAX_REFERENCE_MODIFIER_READONLY, fn_void);

        SemanticTypeId msg_p[2] = {ro_u8, ctx->core_types.type_usize};
        prog->rt_trap_id = resolve_rt_hook_id(
            ctx, ctx->rt_trap_sym, SEMANTIC_CALL_CONV_CDECL, 2, msg_p, SEMANTIC_RETURN_NEVER, SEMANTIC_INVALID_ID
        );
        prog->rt_test_fail_id = resolve_rt_hook_id(
            ctx, ctx->rt_test_fail_sym, SEMANTIC_CALL_CONV_CDECL, 2, msg_p, SEMANTIC_RETURN_NONE, SEMANTIC_INVALID_ID
        );
        prog->rt_test_abort_id = resolve_rt_hook_id(
            ctx, ctx->rt_test_abort_sym, SEMANTIC_CALL_CONV_CDECL, 2, msg_p, SEMANTIC_RETURN_NEVER, SEMANTIC_INVALID_ID
        );
        prog->rt_test_log_id = resolve_rt_hook_id(
            ctx, ctx->rt_test_log_sym, SEMANTIC_CALL_CONV_CDECL, 2, msg_p, SEMANTIC_RETURN_NONE, SEMANTIC_INVALID_ID
        );

        SemanticTypeId trap_at_p[4] = {ro_u8, ctx->core_types.type_usize, ro_u8, ctx->core_types.type_usize};
        prog->rt_trap_at_id = resolve_rt_hook_id(
            ctx, ctx->rt_trap_at_sym, SEMANTIC_CALL_CONV_CDECL, 4, trap_at_p, SEMANTIC_RETURN_NEVER, SEMANTIC_INVALID_ID
        );

        SemanticTypeId tmain_p[5] = {ctx->core_types.type_i32, ro_ro_u8, ro_fn_void, ro_u8, ctx->core_types.type_usize};
        prog->rt_test_main_id = resolve_rt_hook_id(
            ctx, ctx->rt_test_main_sym, SEMANTIC_CALL_CONV_CDECL, 5, tmain_p, SEMANTIC_RETURN_VALUE, ctx->core_types.type_i32
        );
    }

    /* Copy top-level vectors into result_arena (all inner slices/strings/exprs/stmts are already in result_arena) */
    if (ctx->types.count > 0) {
        SemanticType *tcopy = (SemanticType *)ae_arena_memdup(
            ctx->result_arena, ctx->types.data, ctx->types.count * sizeof(SemanticType)
        );
        prog->types = ae_semantic_type_slice_make(tcopy, ctx->types.count);
    }
    if (ctx->rodata.count > 0) {
        SemanticRodata *rcopy = (SemanticRodata *)ae_arena_memdup(
            ctx->result_arena, ctx->rodata.data, ctx->rodata.count * sizeof(SemanticRodata)
        );
        prog->rodata = ae_semantic_rodata_slice_make(rcopy, ctx->rodata.count);
    }
    if (ctx->globals.count > 0) {
        SemanticGlobal *gcopy = (SemanticGlobal *)ae_arena_memdup(
            ctx->result_arena, ctx->globals.data, ctx->globals.count * sizeof(SemanticGlobal)
        );
        prog->globals = ae_semantic_global_slice_make(gcopy, ctx->globals.count);
    }
    if (ctx->functions.count > 0) {
        SemanticFunction *fcopy = (SemanticFunction *)ae_arena_memdup(
            ctx->result_arena, ctx->functions.data, ctx->functions.count * sizeof(SemanticFunction)
        );
        prog->functions = ae_semantic_function_slice_make(fcopy, ctx->functions.count);
    }
    if (ctx->tests.count > 0) {
        SemanticTestCase *tccopy = (SemanticTestCase *)ae_arena_memdup(
            ctx->result_arena, ctx->tests.data, ctx->tests.count * sizeof(SemanticTestCase)
        );
        prog->tests = ae_semantic_test_case_slice_make(tccopy, ctx->tests.count);
    }

    return prog;
}

/* ========================================================================= */
/* Public entry point                                                        */
/* ========================================================================= */
SemanticAnalyzeResult ae_semantic_analyze(
    const SemanticInput *input,
    const SemanticOptions *options,
    Arena *result_arena
) {
    SemanticTargetLayout layout;
    uint32_t core_id = 0;
    uint32_t runtime_id = UINT32_MAX;
    uint32_t entry_id = 0;
    validate_inputs_or_abort(input, options, result_arena, &layout, &core_id, &runtime_id, &entry_id);

    Arena *scratch = ae_arena_create();
    SemaContext ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.input = input;
    ctx.options = options;
    ctx.target = layout;
    ctx.target_feature_mask = (options->target_feature_mask != 0ull)
                                  ? options->target_feature_mask
                                  : ae_semantic_baseline_feature_mask(options->target);
    ctx.debug_info_enabled =
        (options->debug_info == SEMANTIC_DEBUG_INFO_ENABLED) ||
        (options->debug_info == SEMANTIC_DEBUG_INFO_DEFAULT &&
         options->mode == SEMANTIC_BUILD_MODE_DEBUG);
    ctx.result_arena = result_arena;
    ctx.scratch = scratch;
    ctx.project_count = (uint32_t)input->projects.count;
    ctx.core_project_id = core_id;
    ctx.runtime_project_id = runtime_id;
    ctx.entry_project_id = entry_id;
    ctx.entry_func_id = SEMANTIC_INVALID_ID;

    ctx.core_types.type_bool = SEMANTIC_INVALID_ID;
    ctx.core_types.type_i8 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_i16 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_i32 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_i64 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_isize = SEMANTIC_INVALID_ID;
    ctx.core_types.type_u8 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_u16 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_u32 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_u64 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_usize = SEMANTIC_INVALID_ID;
    ctx.core_types.type_f32 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_f64 = SEMANTIC_INVALID_ID;
    ctx.core_types.type_string = SEMANTIC_INVALID_ID;
    ctx.core_types.type_u8_view = SEMANTIC_INVALID_ID;

    ctx.diagnostics = sema_diag_entry_vec_make(scratch);
    ctx.types = sema_type_vec_make(scratch);
    ctx.type_intern_index = ae_hash_index_make(scratch);
    ctx.type_origins = sema_type_origin_vec_make(scratch);
    ctx.type_origin_index = ae_hash_index_make(scratch);
    ctx.sym_types = sema_symtype_vec_make(scratch);
    ctx.sym_type_index = ae_hash_index_make(scratch);
    ctx.rodata = sema_rodata_vec_make(scratch);
    ctx.rodata_index = ae_hash_index_make(scratch);
    ctx.globals = sema_global_vec_make(scratch);
    ctx.functions = sema_func_vec_make(scratch);
    ctx.test_syms = sema_sym_vec_make(scratch);
    ctx.tests = sema_test_vec_make(scratch);
    ctx.gtype_insts = sema_gtype_inst_vec_make(scratch);
    ctx.gtype_inst_index = ae_hash_index_make(scratch);
    ctx.gglobal_insts = sema_gglobal_inst_vec_make(scratch);
    ctx.gglobal_inst_index = ae_hash_index_make(scratch);
    ctx.gfunc_insts = sema_gfunc_inst_vec_make(scratch);
    ctx.gfunc_inst_index = ae_hash_index_make(scratch);
    ctx.failed_generic_decls = sema_func_decl_vec_make(scratch);
    ctx.failed_generic_decl_index = ae_hash_index_make(scratch);
    ctx.type_expand_stack = sema_expand_stack_make(scratch);
    ctx.req_check_stack = sema_req_stack_make(scratch);
    ctx.ext_syms = sema_ext_sym_vec_make(scratch);
    ctx.ext_sym_index = ae_hash_index_make(scratch);
    ctx.pending_cabi = sema_pending_cabi_vec_make(scratch);
    ctx.pending_ginst_layouts = sema_pending_ginst_vec_make(scratch);
    ctx.stage2_layouts_done = false;

    /* Stage 1 -> barrier -> Stage 2 -> barrier -> Stage 3 -> barrier -> Stage 4 -> Stage 5 -> Stage 6 */
    sema_stage1_collect(&ctx);
    if (ctx.error_count == 0) {
        sema_stage2_types_and_core(&ctx);
    }
    if (ctx.error_count == 0) {
        sema_stage3_consts_and_ffi(&ctx);
    }
    if (ctx.error_count == 0) {
        sema_stage4_generic_def_checks(&ctx);
        sema_stage5_check_bodies(&ctx);
        sema_stage6_entry_and_freeze(&ctx, NULL);
    }

    sort_diagnostics(scratch, &ctx.diagnostics);

    SemanticAnalyzeResult res;
    memset(&res, 0, sizeof(res));
    if (ctx.diagnostics.count > 0) {
        Diagnostic *darr = (Diagnostic *)ae_arena_mallocn(result_arena, ctx.diagnostics.count, sizeof(Diagnostic));
        for (size_t i = 0; i < ctx.diagnostics.count; ++i) {
            darr[i] = ctx.diagnostics.data[i].diag;
        }
        res.diagnostics = ae_diagnostic_slice_make(darr, ctx.diagnostics.count);
    }
    if (ctx.error_count == 0) {
        res.program = freeze_program(&ctx);
    } else {
        res.program = NULL;
    }

    ae_arena_destroy(scratch);
    return res;
}
