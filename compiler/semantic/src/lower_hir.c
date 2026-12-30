#include "sema_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

StringView sema_make_qualified_name(
    Arena *arena,
    const SemaNamespace *ns,
    const SemaSymbol *owner_type_sym,
    StringView decl_name
) {
    bool has_ns = (ns != NULL && ns->full_path.length > 0);
    bool has_owner = (owner_type_sym != NULL && owner_type_sym->name.length > 0);

    if (has_ns && has_owner) {
        return sema_arena_printf(
            arena, "%.*s::%.*s::%.*s",
            (int)ns->full_path.length, (const char *)ns->full_path.data,
            (int)owner_type_sym->name.length, (const char *)owner_type_sym->name.data,
            (int)decl_name.length, (const char *)decl_name.data
        );
    }
    if (has_ns) {
        return sema_arena_printf(
            arena, "%.*s::%.*s",
            (int)ns->full_path.length, (const char *)ns->full_path.data,
            (int)decl_name.length, (const char *)decl_name.data
        );
    }
    if (has_owner) {
        return sema_arena_printf(
            arena, "%.*s::%.*s",
            (int)owner_type_sym->name.length, (const char *)owner_type_sym->name.data,
            (int)decl_name.length, (const char *)decl_name.data
        );
    }
    return ae_string_view_clone(arena, decl_name);
}

static size_t append_str(char *buf, size_t cap, size_t pos, const char *s, size_t len) {
    for (size_t i = 0; i < len; ++i) {
        if (pos + 1 < cap) buf[pos] = s[i];
        pos += 1;
    }
    return pos;
}

static size_t append_mangled_part(char *buf, size_t cap, size_t pos, StringView sv) {
    char num[32];
    int n = snprintf(num, sizeof(num), "_%zu_", sv.length);
    if (n > 0) pos = append_str(buf, cap, pos, num, (size_t)n);
    for (size_t i = 0; i < sv.length; ++i) {
        uint8_t c = sv.data[i];
        char ch = ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                   (c >= '0' && c <= '9') || c == '_')
                      ? (char)c
                      : '_';
        if (pos + 1 < cap) buf[pos] = ch;
        pos += 1;
    }
    return pos;
}

StringView sema_make_internal_link_name(
    SemaContext *ctx,
    uint32_t project_id,
    const SemaNamespace *ns,
    const SemaSymbol *owner_type_sym,
    StringView decl_name,
    const SemaGenericArg *args,
    size_t arg_count
) {
    StringView pkey = ctx->projects[project_id].input->project_key;
    char stack_buf[512];
    size_t cap = sizeof(stack_buf);
    char *buf = stack_buf;

    for (int pass = 0; pass < 2; ++pass) {
        size_t pos = 0;
        pos = append_str(buf, cap, pos, "_AE", 3);
        pos = append_mangled_part(buf, cap, pos, pkey);
        if (ns != NULL && ns->full_path.length > 0) {
            pos = append_str(buf, cap, pos, "_N", 2);
            pos = append_mangled_part(buf, cap, pos, ns->full_path);
        }
        if (owner_type_sym != NULL) {
            pos = append_str(buf, cap, pos, "_T", 2);
            pos = append_mangled_part(buf, cap, pos, owner_type_sym->name);
        }
        pos = append_str(buf, cap, pos, "_D", 2);
        pos = append_mangled_part(buf, cap, pos, decl_name);
        if (arg_count > 0 && args != NULL) {
            pos = append_str(buf, cap, pos, "_G", 2);
            for (size_t i = 0; i < arg_count; ++i) {
                char tmp[64];
                int n = 0;
                if (args[i].is_const) {
                    n = snprintf(tmp, sizeof(tmp), "_c%llu", (unsigned long long)args[i].const_usize);
                } else {
                    n = snprintf(tmp, sizeof(tmp), "_t%u", (unsigned)args[i].type_id);
                }
                if (n > 0) pos = append_str(buf, cap, pos, tmp, (size_t)n);
            }
        }
        if (pass == 0) {
            if (pos < cap) {
                buf[pos] = '\0';
                return ae_string_view_clone(ctx->result_arena, ae_string_view_make((const uint8_t *)buf, pos));
            }
            cap = pos + 1;
            buf = (char *)ae_arena_malloc(ctx->result_arena, cap);
        } else {
            buf[pos] = '\0';
            return ae_string_view_make((const uint8_t *)buf, pos);
        }
    }
    return (StringView){NULL, 0};
}

StringView sema_format_location_string(
    Arena *arena,
    const Source *source,
    Span span,
    StringView qualified_name,
    StringView prefix_msg,
    bool has_prefix
) {
    SourceLocation loc = {1, 1};
    if (source != NULL) {
        (void)ae_source_get_location(source, span.begin, &loc);
    }
    if (has_prefix) {
        return sema_arena_printf(
            arena, "%.*s[%zu,%zu]: %.*s",
            (int)qualified_name.length, qualified_name.data ? (const char *)qualified_name.data : "",
            loc.line, loc.column,
            (int)prefix_msg.length, prefix_msg.data ? (const char *)prefix_msg.data : ""
        );
    }
    return sema_arena_printf(
        arena, "%.*s[%zu,%zu]",
        (int)qualified_name.length, qualified_name.data ? (const char *)qualified_name.data : "",
        loc.line, loc.column
    );
}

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

void sema_sort_diagnostics(Arena *scratch, SemaDiagEntryVector *diags) {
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

SemanticProgram *sema_freeze_program(SemaContext *ctx) {
    SemanticProgram *prog = (SemanticProgram *)ae_arena_calloc(ctx->result_arena, 1, sizeof(SemanticProgram));
    prog->target = ctx->target;
    prog->mode = ctx->options->mode;
    prog->kind = ctx->options->kind;
    prog->core_types = ctx->core_types;
    prog->project_count = ctx->project_count;
    prog->has_entry = ctx->has_entry;
    prog->entry_function_id = ctx->has_entry ? ctx->entry_func_id : SEMANTIC_INVALID_ID;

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
