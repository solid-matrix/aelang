#include <ae/doc/doc.h>
#include <ae/fmt/fmt.h>

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

AE_SLICE_DEFINE(DocUnitInputSlice, ae_doc_unit_input_slice, DocUnitInput)
AE_SLICE_DEFINE(DocOverviewInputSlice, ae_doc_overview_input_slice, DocOverviewInput)
AE_SLICE_DEFINE(DocFileSlice, ae_doc_file_slice, DocFile)

static char *doc_arena_strdup(Arena *arena, const char *s) {
    if (s == NULL) return ae_arena_strndup(arena, "", 0u);
    return ae_arena_strndup(arena, s, strlen(s));
}

/* ========================================================================= */
/* Growable UTF-8 Markdown buffer                                            */
/* ========================================================================= */
typedef struct DocBuf {
    char *data;
    size_t len;
    size_t cap;
} DocBuf;

static void db_reserve(DocBuf *b, size_t extra) {
    if (b->len + extra <= b->cap) return;
    size_t ncap = (b->cap == 0u) ? 4096u : b->cap;
    while (ncap < b->len + extra) {
        ncap *= 2u;
    }
    char *nd = (char *)ae_malloc(ncap);
    if (b->len > 0u) memcpy(nd, b->data, b->len);
    ae_free(b->data);
    b->data = nd;
    b->cap = ncap;
}

static void db_putc(DocBuf *b, char c) {
    db_reserve(b, 1u);
    b->data[b->len++] = c;
}

static void db_put_bytes(DocBuf *b, const char *s, size_t n) {
    if (n == 0u || s == NULL) return;
    db_reserve(b, n);
    memcpy(b->data + b->len, s, n);
    b->len += n;
}

static void db_puts(DocBuf *b, const char *s) {
    if (s == NULL) return;
    db_put_bytes(b, s, strlen(s));
}

static void db_put_sv(DocBuf *b, StringView sv) {
    if (sv.length > 0u && sv.data != NULL) {
        db_put_bytes(b, (const char *)sv.data, sv.length);
    }
}

static void db_put_gfm_slug(DocBuf *b, const char *s, size_t n) {
    for (size_t i = 0u; i < n; ++i) {
        unsigned char c = (unsigned char)s[i];
        if (c >= 'A' && c <= 'Z') {
            db_putc(b, (char)(c + ('a' - 'A')));
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' || c == '-') {
            db_putc(b, (char)c);
        } else if (c == ' ') {
            db_putc(b, '-');
        } else if (c >= 0x80u) {
            db_putc(b, (char)c);
        }
    }
}

static void db_put_escaped_cell(DocBuf *b, StringView sv) {
    if (sv.length == 0u || sv.data == NULL) {
        db_puts(b, "—");
        return;
    }
    size_t start = 0u;
    size_t end = sv.length;
    while (start < end && (sv.data[start] == ' ' || sv.data[start] == '\t' ||
                           sv.data[start] == '\n' || sv.data[start] == '\r')) {
        ++start;
    }
    while (end > start && (sv.data[end - 1u] == ' ' || sv.data[end - 1u] == '\t' ||
                           sv.data[end - 1u] == '\n' || sv.data[end - 1u] == '\r')) {
        --end;
    }
    if (start >= end) {
        db_puts(b, "—");
        return;
    }
    for (size_t i = start; i < end; ++i) {
        unsigned char c = sv.data[i];
        if (c == '|') {
            db_puts(b, "\\|");
        } else if (c == '\n' || c == '\r' || c == '\t') {
            db_putc(b, ' ');
        } else {
            db_putc(b, (char)c);
        }
    }
}

/* Emit CommonMark text while shifting ATX headings (#..######) by `shift` levels
 * (clamped to 6), ignoring fenced code blocks (``` / ~~~). */
static void db_put_shifted_markdown(DocBuf *b, StringView md, uint32_t shift) {
    if (md.length == 0u || md.data == NULL) return;
    const char *p = (const char *)md.data;
    size_t len = md.length;
    size_t pos = 0u;
    bool in_fence = false;
    char fence_ch = 0;
    size_t fence_len = 0u;

    while (pos < len) {
        size_t line_start = pos;
        while (pos < len && p[pos] != '\n') {
            ++pos;
        }
        size_t line_end = pos;
        bool has_nl = (pos < len && p[pos] == '\n');
        if (has_nl) ++pos;

        size_t l = line_end - line_start;
        const char *line = p + line_start;

        /* Check up to 3 leading spaces */
        size_t sp = 0u;
        while (sp < l && sp < 3u && line[sp] == ' ') {
            ++sp;
        }

        /* Track fenced code blocks */
        if (sp < l && (line[sp] == '`' || line[sp] == '~')) {
            char ch = line[sp];
            size_t run = 0u;
            while (sp + run < l && line[sp + run] == ch) {
                ++run;
            }
            if (run >= 3u) {
                if (!in_fence) {
                    bool valid_open = true;
                    if (ch == '`') {
                        for (size_t k = sp + run; k < l; ++k) {
                            if (line[k] == '`') {
                                valid_open = false;
                                break;
                            }
                        }
                    }
                    if (valid_open) {
                        in_fence = true;
                        fence_ch = ch;
                        fence_len = run;
                    }
                } else if (ch == fence_ch && run >= fence_len) {
                    bool only_ws = true;
                    for (size_t k = sp + run; k < l; ++k) {
                        if (line[k] != ' ' && line[k] != '\t') {
                            only_ws = false;
                            break;
                        }
                    }
                    if (only_ws) {
                        in_fence = false;
                        fence_ch = 0;
                        fence_len = 0u;
                    }
                }
                db_put_bytes(b, line, l);
                if (has_nl) db_putc(b, '\n');
                continue;
            }
        }

        if (!in_fence && shift > 0u && sp < l && line[sp] == '#') {
            size_t h = 0u;
            while (sp + h < l && h < 6u && line[sp + h] == '#') {
                ++h;
            }
            if (h > 0u && (sp + h == l || line[sp + h] == ' ' || line[sp + h] == '\t')) {
                uint32_t new_h = (uint32_t)h + shift;
                if (new_h > 6u) new_h = 6u;
                for (uint32_t k = 0u; k < new_h; ++k) {
                    db_putc(b, '#');
                }
                db_put_bytes(b, line + sp + h, l - (sp + h));
                if (has_nl) db_putc(b, '\n');
                continue;
            }
        }

        db_put_bytes(b, line, l);
        if (has_nl) db_putc(b, '\n');
    }
}

/* ========================================================================= */
/* Text normalization & summary extraction                                   */
/* ========================================================================= */
static StringView normalize_markdown_bytes(Arena *arena, const uint8_t *raw, size_t raw_len) {
    if (raw == NULL || raw_len == 0u) return (StringView){NULL, 0u};

    size_t i = 0u;
    if (raw_len >= 3u && raw[0] == 0xEFu && raw[1] == 0xBBu && raw[2] == 0xBFu) {
        i = 3u;
    }

    DocBuf b = {NULL, 0u, 0u};
    while (i < raw_len) {
        uint8_t c = raw[i++];
        if (c == '\r') {
            if (i < raw_len && raw[i] == '\n') ++i;
            db_putc(&b, '\n');
        } else {
            db_putc(&b, (char)c);
        }
    }

    size_t start = 0u;
    size_t end = b.len;
    while (start < end) {
        size_t ls = start;
        while (ls < end && (b.data[ls] == ' ' || b.data[ls] == '\t')) ++ls;
        if (ls < end && b.data[ls] == '\n') {
            start = ls + 1u;
        } else if (ls == end) {
            start = end;
        } else {
            break;
        }
    }
    while (end > start && (b.data[end - 1u] == '\n' || b.data[end - 1u] == ' ' || b.data[end - 1u] == '\t')) {
        --end;
    }

    StringView res = {NULL, 0u};
    if (end > start) {
        char *copy = ae_arena_strndup(arena, b.data + start, end - start);
        res = (StringView){(const uint8_t *)copy, end - start};
    }
    ae_free(b.data);
    return res;
}

static bool line_starts_block_break(const char *line, size_t len) {
    size_t sp = 0u;
    while (sp < len && (line[sp] == ' ' || line[sp] == '\t')) ++sp;
    if (sp == len) return true;
    char c = line[sp];
    if (c == '#') return true;
    if (len - sp >= 3u && ((c == '`' && line[sp + 1u] == '`' && line[sp + 2u] == '`') ||
                           (c == '~' && line[sp + 1u] == '~' && line[sp + 2u] == '~'))) {
        return true;
    }
    if ((c == '-' || c == '*' || c == '+') && sp + 1u < len && line[sp + 1u] == ' ') {
        return true;
    }
    if (c == '>' && (sp + 1u == len || line[sp + 1u] == ' ')) {
        return true;
    }
    return false;
}

static StringView extract_summary_paragraph(Arena *arena, StringView md) {
    if (md.length == 0u || md.data == NULL) return (StringView){NULL, 0u};

    const char *p = (const char *)md.data;
    size_t len = md.length;
    size_t pos = 0u;
    DocBuf b = {NULL, 0u, 0u};
    bool started = false;

    while (pos < len) {
        size_t ls = pos;
        while (pos < len && p[pos] != '\n') ++pos;
        size_t le = pos;
        if (pos < len && p[pos] == '\n') ++pos;

        size_t t0 = ls;
        size_t t1 = le;
        while (t0 < t1 && (p[t0] == ' ' || p[t0] == '\t')) ++t0;
        while (t1 > t0 && (p[t1 - 1u] == ' ' || p[t1 - 1u] == '\t')) --t1;

        if (t0 == t1) {
            if (started) break;
            continue;
        }
        if (line_starts_block_break(p + t0, t1 - t0)) {
            if (started) break;
            continue;
        }

        if (started) db_putc(&b, ' ');
        db_put_bytes(&b, p + t0, t1 - t0);
        started = true;
    }

    StringView res = {NULL, 0u};
    if (b.len > 0u) {
        char *copy = ae_arena_strndup(arena, b.data, b.len);
        res = (StringView){(const uint8_t *)copy, b.len};
    }
    ae_free(b.data);
    return res;
}

/* ========================================================================= */
/* Top-level /// attachment & warning collection (reusing ae_syntax comments)*/
/* ========================================================================= */
static size_t doc_comment_trimmed_end(const uint8_t *data, const SyntaxComment *c) {
    size_t cbegin = c->span.begin;
    size_t cend = c->span.end;
    size_t min_end = cbegin + (c->is_doc ? 3u : 2u);
    while (cend > min_end && (data[cend - 1u] == ' ' || data[cend - 1u] == '\t')) {
        --cend;
    }
    return cend;
}

static bool offset_inside_any_decl(const SyntaxProgram *ast, size_t off) {
    for (size_t i = 0u; i < ast->declarations.count; ++i) {
        Span sp = ast->declarations.data[i]->span;
        if (off >= sp.begin && off < sp.end) return true;
        if (sp.begin > off) break;
    }
    return false;
}

static StringView build_doc_block(
    Arena *arena,
    const Source *src,
    const SyntaxComment *comments,
    size_t first_idx,
    size_t last_idx
) {
    DocBuf b = {NULL, 0u, 0u};
    const uint8_t *data = src->content.data;

    for (size_t idx = first_idx; idx <= last_idx; ++idx) {
        if (idx > first_idx) db_putc(&b, '\n');
        size_t pos = comments[idx].span.begin + 3u;
        size_t end = doc_comment_trimmed_end(data, &comments[idx]);
        if (pos < end && data[pos] == ' ') {
            ++pos;
        }
        if (pos < end) {
            db_put_bytes(&b, (const char *)(data + pos), end - pos);
        }
    }

    StringView res = normalize_markdown_bytes(arena, (const uint8_t *)b.data, b.len);
    ae_free(b.data);
    return res;
}

static void extract_unit_docs(
    Arena *scratch,
    Arena *out_arena,
    const Source *src,
    const SyntaxProgram *ast,
    StringView *out_decl_docs,
    DiagnosticVector *io_diags
) {
    const SyntaxComment *comments = ast->comments.data;
    size_t comment_cnt = ast->comments.count;
    bool *attached = (comment_cnt > 0u)
                         ? (bool *)ae_arena_calloc(scratch, comment_cnt, sizeof(bool))
                         : NULL;

    size_t decl_cnt = ast->declarations.count;
    size_t prev_decl_end = 0u;

    for (size_t k = 0u; k < decl_cnt; ++k) {
        out_decl_docs[k] = (StringView){NULL, 0u};
        const SyntaxNode *decl = ast->declarations.data[k];
        SourceLocation dloc = {0u, 0u};
        if (!ae_source_get_location(src, decl->span.begin, &dloc) || dloc.line <= 1u) {
            prev_decl_end = decl->span.end;
            continue;
        }

        /* Find last comment strictly in [prev_decl_end, decl->span.begin) */
        size_t last_gap = comment_cnt;
        for (size_t ci = 0u; ci < comment_cnt; ++ci) {
            if (comments[ci].span.begin >= decl->span.begin) break;
            if (comments[ci].span.begin >= prev_decl_end) {
                last_gap = ci;
            }
        }

        if (last_gap < comment_cnt &&
            comments[last_gap].is_doc &&
            !comments[last_gap].is_inline &&
            (size_t)comments[last_gap].line == dloc.line - 1u) {
            size_t first_idx = last_gap;
            size_t expected_line = dloc.line - 1u;
            while (first_idx > 0u) {
                const SyntaxComment *prev = &comments[first_idx - 1u];
                if (prev->span.begin < prev_decl_end) break;
                if (!prev->is_doc || prev->is_inline) break;
                if ((size_t)prev->line + 1u != expected_line) break;
                first_idx -= 1u;
                expected_line -= 1u;
            }
            for (size_t ci = first_idx; ci <= last_gap; ++ci) {
                attached[ci] = true;
            }
            out_decl_docs[k] = build_doc_block(scratch, src, comments, first_idx, last_gap);
        }

        prev_decl_end = decl->span.end;
    }

    /* Emit coalesced warnings for all unattached /// comments */
    const uint8_t *data = src->content.data;
    size_t ci = 0u;
    while (ci < comment_cnt) {
        if (!comments[ci].is_doc || attached[ci]) {
            ++ci;
            continue;
        }
        bool is_misplaced = comments[ci].is_inline || offset_inside_any_decl(ast, comments[ci].span.begin);
        Span warn_span = ae_span_make(
            comments[ci].span.begin,
            doc_comment_trimmed_end(data, &comments[ci])
        );
        uint32_t prev_line = comments[ci].line;
        ++ci;
        /* Coalesce consecutive unattached /// lines of the same category into one warning */
        while (ci < comment_cnt && comments[ci].is_doc && !attached[ci]) {
            bool cur_misplaced = comments[ci].is_inline || offset_inside_any_decl(ast, comments[ci].span.begin);
            if (cur_misplaced != is_misplaced || comments[ci].line != prev_line + 1u) {
                break;
            }
            prev_line = comments[ci].line;
            ++ci;
        }

        const char *msg_lit = is_misplaced
                                  ? "misplaced doc comment: '///' is only allowed immediately above top-level declarations"
                                  : "dangling doc comment is not attached to any top-level declaration";
        size_t msg_len = strlen(msg_lit);
        char *msg_copy = ae_arena_strndup(out_arena, msg_lit, msg_len);

        Diagnostic d;
        d.stage = DIAGNOSTIC_STAGE_DRIVER;
        d.severity = DIAGNOSTIC_SEVERITY_WARNING;
        d.code = (DiagnosticCode)(is_misplaced ? DOC_WARN_MISPLACED_DOC : DOC_WARN_DANGLING_DOC);
        d.source = src;
        d.span = warn_span;
        d.message = (StringView){(const uint8_t *)msg_copy, msg_len};
        ae_diagnostic_vector_push(io_diags, d);
    }
}

/* ========================================================================= */
/* Declaration metadata extraction & namespace data model                    */
/* ========================================================================= */
static bool decl_has_annotation(SyntaxNodeSlice anns, const char *name) {
    StringView target = ae_string_view_from_cstr(name);
    for (size_t i = 0u; i < anns.count; ++i) {
        const SyntaxAnnotation *ann = (const SyntaxAnnotation *)anns.data[i];
        if (ae_string_view_equal(ann->name->value, target)) return true;
    }
    return false;
}

static SyntaxNodeSlice decl_annotations(const SyntaxNode *decl) {
    switch (decl->kind) {
    case SYNTAX_KIND_STRUCT_DECL: return ((const SyntaxStructDecl *)decl)->annotations;
    case SYNTAX_KIND_UNION_DECL: return ((const SyntaxUnionDecl *)decl)->annotations;
    case SYNTAX_KIND_VARIANT_DECL: return ((const SyntaxVariantDecl *)decl)->annotations;
    case SYNTAX_KIND_ENUM_DECL: return ((const SyntaxEnumDecl *)decl)->annotations;
    case SYNTAX_KIND_LET_DECL: return ((const SyntaxLetDecl *)decl)->annotations;
    case SYNTAX_KIND_FUNC_DECL: return ((const SyntaxFuncDecl *)decl)->annotations;
    default: return (SyntaxNodeSlice){NULL, 0u};
    }
}

static StringView decl_name(const SyntaxNode *decl) {
    switch (decl->kind) {
    case SYNTAX_KIND_STRUCT_DECL: return ((const SyntaxStructDecl *)decl)->name->value;
    case SYNTAX_KIND_UNION_DECL: return ((const SyntaxUnionDecl *)decl)->name->value;
    case SYNTAX_KIND_VARIANT_DECL: return ((const SyntaxVariantDecl *)decl)->name->value;
    case SYNTAX_KIND_ENUM_DECL: return ((const SyntaxEnumDecl *)decl)->name->value;
    case SYNTAX_KIND_LET_DECL: return ((const SyntaxLetDecl *)decl)->name->value;
    case SYNTAX_KIND_FUNC_DECL: return ((const SyntaxFuncDecl *)decl)->name->value;
    default: return (StringView){NULL, 0u};
    }
}

static const char *type_decl_keyword(SyntaxKind k) {
    switch (k) {
    case SYNTAX_KIND_STRUCT_DECL: return "struct";
    case SYNTAX_KIND_UNION_DECL: return "union";
    case SYNTAX_KIND_VARIANT_DECL: return "variant";
    case SYNTAX_KIND_ENUM_DECL: return "enum";
    default: return "type";
    }
}

typedef struct DocItem {
    const Source *source;
    const SyntaxNode *decl;
    StringView name;
    StringView owner_type; /* Non-empty for associated let/func */
    bool is_public;
    StringView doc_body;
    StringView summary;
} DocItem;

typedef struct DocItemVec {
    DocItem *data;
    size_t count;
    size_t cap;
} DocItemVec;

static void div_push(DocItemVec *v, DocItem item) {
    if (v->count == v->cap) {
        size_t ncap = (v->cap == 0u) ? 8u : (v->cap * 2u);
        DocItem *nd = (DocItem *)ae_malloc(ncap * sizeof(DocItem));
        if (v->count > 0u) memcpy(nd, v->data, v->count * sizeof(DocItem));
        ae_free(v->data);
        v->data = nd;
        v->cap = ncap;
    }
    v->data[v->count++] = item;
}

typedef struct DocTypeGroup {
    DocItem type_item;
    DocItemVec assoc_lets;
    DocItemVec assoc_funcs;
} DocTypeGroup;

typedef struct DocNamespace {
    char *ns_rel;      /* "" for root, "io", "io/windows" */
    char *ns_display;  /* "" for root, "io", "io::windows" */
    char *out_file;    /* "doc.md" for root, "io.doc.md", "io.windows.doc.md" */
    StringView overview_md;
    StringView overview_summary;

    DocTypeGroup *types;
    size_t type_count;
    size_t type_cap;

    DocItemVec pending_assoc_lets;
    DocItemVec pending_assoc_funcs;
    DocItemVec free_lets;
    DocItemVec free_funcs;
} DocNamespace;

static void ns_push_type(DocNamespace *ns, DocItem item) {
    if (ns->type_count == ns->type_cap) {
        size_t ncap = (ns->type_cap == 0u) ? 8u : (ns->type_cap * 2u);
        DocTypeGroup *nd = (DocTypeGroup *)ae_malloc(ncap * sizeof(DocTypeGroup));
        if (ns->type_count > 0u) memcpy(nd, ns->types, ns->type_count * sizeof(DocTypeGroup));
        ae_free(ns->types);
        ns->types = nd;
        ns->type_cap = ncap;
    }
    DocTypeGroup *g = &ns->types[ns->type_count++];
    memset(g, 0, sizeof(*g));
    g->type_item = item;
}

static void ns_free(DocNamespace *ns) {
    for (size_t i = 0u; i < ns->type_count; ++i) {
        ae_free(ns->types[i].assoc_lets.data);
        ae_free(ns->types[i].assoc_funcs.data);
    }
    ae_free(ns->types);
    ae_free(ns->pending_assoc_lets.data);
    ae_free(ns->pending_assoc_funcs.data);
    ae_free(ns->free_lets.data);
    ae_free(ns->free_funcs.data);
}

static bool ns_has_items(const DocNamespace *ns) {
    return ns->type_count > 0u || ns->free_lets.count > 0u || ns->free_funcs.count > 0u;
}

static int cmp_sv(StringView a, StringView b) {
    size_t m = (a.length < b.length) ? a.length : b.length;
    if (m > 0u) {
        int r = memcmp(a.data, b.data, m);
        if (r != 0) return r;
    }
    if (a.length < b.length) return -1;
    if (a.length > b.length) return 1;
    return 0;
}

static int cmp_doc_item(const void *a, const void *b) {
    const DocItem *ia = (const DocItem *)a;
    const DocItem *ib = (const DocItem *)b;
    return cmp_sv(ia->name, ib->name);
}

static int cmp_doc_type_group(const void *a, const void *b) {
    const DocTypeGroup *ga = (const DocTypeGroup *)a;
    const DocTypeGroup *gb = (const DocTypeGroup *)b;
    return cmp_sv(ga->type_item.name, gb->type_item.name);
}

static int cmp_doc_ns_ptr(const void *a, const void *b) {
    const DocNamespace *na = *(const DocNamespace *const *)a;
    const DocNamespace *nb = *(const DocNamespace *const *)b;
    return strcmp(na->ns_display, nb->ns_display);
}

static char *extract_ns_rel(Arena *arena, StringView rel_path) {
    if (rel_path.length == 0u || rel_path.data == NULL) {
        return doc_arena_strdup(arena, "");
    }
    const char *p = (const char *)rel_path.data;
    size_t last_slash = rel_path.length;
    for (size_t i = 0u; i < rel_path.length; ++i) {
        if (p[i] == '/') last_slash = i;
    }
    if (last_slash == rel_path.length || last_slash == 0u) {
        return doc_arena_strdup(arena, "");
    }
    return ae_arena_strndup(arena, p, last_slash);
}

static char *make_ns_display(Arena *arena, const char *ns_rel) {
    if (ns_rel == NULL || ns_rel[0] == '\0') return doc_arena_strdup(arena, "");
    DocBuf b = {NULL, 0u, 0u};
    for (const char *p = ns_rel; *p != '\0'; ++p) {
        if (*p == '/') {
            db_puts(&b, "::");
        } else {
            db_putc(&b, *p);
        }
    }
    char *res = ae_arena_strndup(arena, b.data, b.len);
    ae_free(b.data);
    return res;
}

static char *make_ns_out_file(Arena *arena, const char *ns_rel) {
    if (ns_rel == NULL || ns_rel[0] == '\0') return doc_arena_strdup(arena, "doc.md");
    DocBuf b = {NULL, 0u, 0u};
    for (const char *p = ns_rel; *p != '\0'; ++p) {
        db_putc(&b, (*p == '/') ? '.' : *p);
    }
    db_puts(&b, ".doc.md");
    char *res = ae_arena_strndup(arena, b.data, b.len);
    ae_free(b.data);
    return res;
}

static DocNamespace *find_or_create_ns(
    Arena *arena,
    DocNamespace ***io_list,
    size_t *io_count,
    size_t *io_cap,
    const char *ns_rel
) {
    for (size_t i = 0u; i < *io_count; ++i) {
        if (strcmp((*io_list)[i]->ns_rel, ns_rel) == 0) {
            return (*io_list)[i];
        }
    }
    if (*io_count == *io_cap) {
        size_t ncap = (*io_cap == 0u) ? 8u : (*io_cap * 2u);
        DocNamespace **nl = (DocNamespace **)ae_malloc(ncap * sizeof(DocNamespace *));
        if (*io_count > 0u) memcpy(nl, *io_list, *io_count * sizeof(DocNamespace *));
        ae_free(*io_list);
        *io_list = nl;
        *io_cap = ncap;
    }
    DocNamespace *ns = (DocNamespace *)ae_arena_calloc(arena, 1u, sizeof(DocNamespace));
    ns->ns_rel = doc_arena_strdup(arena, ns_rel);
    ns->ns_display = make_ns_display(arena, ns_rel);
    ns->out_file = make_ns_out_file(arena, ns_rel);
    (*io_list)[*io_count] = ns;
    *io_count += 1u;
    return ns;
}

/* ========================================================================= */
/* Markdown rendering                                                        */
/* ========================================================================= */
static void render_item_section(
    Arena *scratch,
    DocBuf *b,
    const DocItem *item,
    const char *heading_prefix,
    const char *label_prefix,
    uint32_t doc_heading_shift,
    bool include_internal
) {
    db_puts(b, heading_prefix);
    db_puts(b, " `");
    if (label_prefix != NULL && label_prefix[0] != '\0') {
        db_puts(b, label_prefix);
    }
    db_put_sv(b, item->name);
    db_putc(b, '`');
    if (include_internal && !item->is_public) {
        db_puts(b, " *(internal)*");
    }
    db_puts(b, "\n\n```ae\n");
    StringView sig = ae_fmt_decl_signature(item->source, item->decl, include_internal, scratch);
    db_put_sv(b, sig);
    db_puts(b, "\n```\n");
    if (item->doc_body.length > 0u) {
        db_putc(b, '\n');
        db_put_shifted_markdown(b, item->doc_body, doc_heading_shift);
        db_putc(b, '\n');
    }
    db_putc(b, '\n');
}

static void render_namespace_body(
    Arena *scratch,
    DocBuf *b,
    const DocNamespace *ns,
    bool include_internal
) {
    if (!ns_has_items(ns)) return;

    /* Index section */
    db_puts(b, "## Index\n\n");
    if (ns->type_count > 0u) {
        db_puts(b, "### Types\n\n");
        db_puts(b, "| Name | Kind | Summary |\n| --- | --- | --- |\n");
        for (size_t i = 0u; i < ns->type_count; ++i) {
            const DocItem *ti = &ns->types[i].type_item;
            const char *kw = type_decl_keyword(ti->decl->kind);
            db_puts(b, "| [`");
            db_put_sv(b, ti->name);
            db_puts(b, "`](#");
            db_put_gfm_slug(b, kw, strlen(kw));
            db_putc(b, '-');
            db_put_gfm_slug(b, (const char *)ti->name.data, ti->name.length);
            if (include_internal && !ti->is_public) {
                db_puts(b, "-internal");
            }
            db_puts(b, ") | `");
            db_puts(b, kw);
            db_puts(b, "` | ");
            db_put_escaped_cell(b, ti->summary);
            db_puts(b, " |\n");
        }
        db_putc(b, '\n');
    }

    if (ns->free_lets.count > 0u) {
        db_puts(b, "### Constants\n\n");
        db_puts(b, "| Name | Summary |\n| --- | --- |\n");
        for (size_t i = 0u; i < ns->free_lets.count; ++i) {
            const DocItem *li = &ns->free_lets.data[i];
            db_puts(b, "| [`");
            db_put_sv(b, li->name);
            db_puts(b, "`](#");
            db_put_gfm_slug(b, (const char *)li->name.data, li->name.length);
            if (include_internal && !li->is_public) {
                db_puts(b, "-internal");
            }
            db_puts(b, ") | ");
            db_put_escaped_cell(b, li->summary);
            db_puts(b, " |\n");
        }
        db_putc(b, '\n');
    }

    if (ns->free_funcs.count > 0u) {
        db_puts(b, "### Functions\n\n");
        db_puts(b, "| Name | Summary |\n| --- | --- |\n");
        for (size_t i = 0u; i < ns->free_funcs.count; ++i) {
            const DocItem *fi = &ns->free_funcs.data[i];
            db_puts(b, "| [`");
            db_put_sv(b, fi->name);
            db_puts(b, "`](#");
            db_put_gfm_slug(b, (const char *)fi->name.data, fi->name.length);
            if (include_internal && !fi->is_public) {
                db_puts(b, "-internal");
            }
            db_puts(b, ") | ");
            db_put_escaped_cell(b, fi->summary);
            db_puts(b, " |\n");
        }
        db_putc(b, '\n');
    }

    /* Types detail */
    if (ns->type_count > 0u) {
        db_puts(b, "## Types\n\n");
        for (size_t i = 0u; i < ns->type_count; ++i) {
            const DocTypeGroup *tg = &ns->types[i];
            const char *kw = type_decl_keyword(tg->type_item.decl->kind);
            char lbl_prefix[32];
            snprintf(lbl_prefix, sizeof(lbl_prefix), "%s ", kw);
            render_item_section(scratch, b, &tg->type_item, "###", lbl_prefix, 2u, include_internal);

            /* Prefix "<Type>::" for associated bindings & functions */
            size_t tlen = tg->type_item.name.length;
            char *assoc_pfx = (char *)ae_arena_calloc(scratch, tlen + 3u, 1u);
            if (tlen > 0u) memcpy(assoc_pfx, tg->type_item.name.data, tlen);
            assoc_pfx[tlen] = ':';
            assoc_pfx[tlen + 1u] = ':';

            for (size_t j = 0u; j < tg->assoc_lets.count; ++j) {
                render_item_section(scratch, b, &tg->assoc_lets.data[j], "####", assoc_pfx, 3u, include_internal);
            }
            for (size_t j = 0u; j < tg->assoc_funcs.count; ++j) {
                render_item_section(scratch, b, &tg->assoc_funcs.data[j], "####", assoc_pfx, 3u, include_internal);
            }
        }
    }

    /* Namespace-level bindings */
    if (ns->free_lets.count > 0u) {
        db_puts(b, "## Constants\n\n");
        for (size_t i = 0u; i < ns->free_lets.count; ++i) {
            render_item_section(scratch, b, &ns->free_lets.data[i], "###", NULL, 2u, include_internal);
        }
    }

    /* Namespace-level functions */
    if (ns->free_funcs.count > 0u) {
        db_puts(b, "## Functions\n\n");
        for (size_t i = 0u; i < ns->free_funcs.count; ++i) {
            render_item_section(scratch, b, &ns->free_funcs.data[i], "###", NULL, 2u, include_internal);
        }
    }
}

static StringView render_root_doc_md(
    Arena *scratch,
    Arena *out_arena,
    StringView title,
    StringView target_triple,
    const DocNamespace *root_ns,
    DocNamespace *const *sub_ns_list,
    size_t sub_ns_count,
    bool include_internal
) {
    DocBuf b = {NULL, 0u, 0u};

    db_puts(&b, "# ");
    db_put_sv(&b, title);
    db_puts(&b, "\n\n> Target: `");
    db_put_sv(&b, target_triple);
    db_putc(&b, '`');
    if (include_internal) {
        db_puts(&b, " | Visibility: `all (including internal)`");
    }
    db_puts(&b, "\n\n");

    if (root_ns->overview_md.length > 0u) {
        db_put_shifted_markdown(&b, root_ns->overview_md, 0u);
        db_puts(&b, "\n\n");
    }

    if (sub_ns_count > 0u) {
        db_puts(&b, "## Namespaces\n\n");
        db_puts(&b, "| Namespace | Document | Summary |\n| --- | --- | --- |\n");
        for (size_t i = 0u; i < sub_ns_count; ++i) {
            const DocNamespace *sub = sub_ns_list[i];
            db_puts(&b, "| `");
            db_puts(&b, sub->ns_display);
            db_puts(&b, "` | [");
            db_puts(&b, sub->out_file);
            db_puts(&b, "](./");
            db_puts(&b, sub->out_file);
            db_puts(&b, ") | ");
            db_put_escaped_cell(&b, sub->overview_summary);
            db_puts(&b, " |\n");
        }
        db_putc(&b, '\n');
    }

    render_namespace_body(scratch, &b, root_ns, include_internal);

    /* Ensure single trailing LF */
    while (b.len > 1u && b.data[b.len - 1u] == '\n' && b.data[b.len - 2u] == '\n') {
        b.len -= 1u;
    }
    if (b.len == 0u || b.data[b.len - 1u] != '\n') {
        db_putc(&b, '\n');
    }

    char *copy = ae_arena_strndup(out_arena, b.data, b.len);
    StringView res = {(const uint8_t *)copy, b.len};
    ae_free(b.data);
    return res;
}

static StringView render_sub_ns_doc_md(
    Arena *scratch,
    Arena *out_arena,
    StringView project_title,
    StringView target_triple,
    const DocNamespace *ns,
    bool include_internal
) {
    DocBuf b = {NULL, 0u, 0u};

    db_puts(&b, "# ");
    db_puts(&b, ns->ns_display);
    db_puts(&b, "\n\n> Project: [");
    db_put_sv(&b, project_title);
    db_puts(&b, "](./doc.md) | Target: `");
    db_put_sv(&b, target_triple);
    db_putc(&b, '`');
    if (include_internal) {
        db_puts(&b, " | Visibility: `all (including internal)`");
    }
    db_puts(&b, "\n\n");

    if (ns->overview_md.length > 0u) {
        db_put_shifted_markdown(&b, ns->overview_md, 0u);
        db_puts(&b, "\n\n");
    }

    render_namespace_body(scratch, &b, ns, include_internal);

    while (b.len > 1u && b.data[b.len - 1u] == '\n' && b.data[b.len - 2u] == '\n') {
        b.len -= 1u;
    }
    if (b.len == 0u || b.data[b.len - 1u] != '\n') {
        db_putc(&b, '\n');
    }

    char *copy = ae_arena_strndup(out_arena, b.data, b.len);
    StringView res = {(const uint8_t *)copy, b.len};
    ae_free(b.data);
    return res;
}

/* ========================================================================= */
/* Public entry point                                                        */
/* ========================================================================= */
DocGenerateResult ae_doc_generate(
    DocUnitInputSlice units,
    DocOverviewInputSlice overviews,
    const DocOptions *options,
    Arena *result_arena
) {
    if (options == NULL || result_arena == NULL) {
        abort();
    }
    if ((units.count > 0u && units.data == NULL) ||
        (overviews.count > 0u && overviews.data == NULL)) {
        abort();
    }

    Arena *scratch = ae_arena_create();
    DiagnosticVector diags = ae_diagnostic_vector_make(scratch);

    DocNamespace **ns_list = NULL;
    size_t ns_count = 0u;
    size_t ns_cap = 0u;

    /* Root namespace always exists */
    DocNamespace *root_ns = find_or_create_ns(scratch, &ns_list, &ns_count, &ns_cap, "");

    /* 1. Extract /// doc comments & collect items per namespace */
    for (size_t u = 0u; u < units.count; ++u) {
        const DocUnitInput *unit = &units.data[u];
        if (unit->source == NULL || unit->ast == NULL) continue;

        char *ns_rel = extract_ns_rel(scratch, unit->rel_path);
        DocNamespace *ns = find_or_create_ns(scratch, &ns_list, &ns_count, &ns_cap, ns_rel);

        size_t dcnt = unit->ast->declarations.count;
        StringView *decl_docs = (dcnt > 0u)
                                    ? (StringView *)ae_arena_calloc(scratch, dcnt, sizeof(StringView))
                                    : NULL;
        extract_unit_docs(scratch, result_arena, unit->source, unit->ast, decl_docs, &diags);

        for (size_t k = 0u; k < dcnt; ++k) {
            const SyntaxNode *decl = unit->ast->declarations.data[k];
            SyntaxNodeSlice anns = decl_annotations(decl);
            if (decl_has_annotation(anns, "test")) continue;

            bool is_pub = decl_has_annotation(anns, "public");
            if (!options->include_internal && !is_pub) continue;

            DocItem item;
            memset(&item, 0, sizeof(item));
            item.source = unit->source;
            item.decl = decl;
            item.name = decl_name(decl);
            item.is_public = is_pub;
            item.doc_body = decl_docs[k];
            item.summary = extract_summary_paragraph(scratch, decl_docs[k]);

            switch (decl->kind) {
            case SYNTAX_KIND_STRUCT_DECL:
            case SYNTAX_KIND_UNION_DECL:
            case SYNTAX_KIND_VARIANT_DECL:
            case SYNTAX_KIND_ENUM_DECL:
                ns_push_type(ns, item);
                break;

            case SYNTAX_KIND_LET_DECL: {
                const SyntaxLetDecl *ld = (const SyntaxLetDecl *)decl;
                if (ld->associated != NULL) {
                    item.owner_type = ld->associated->type_name->value;
                    div_push(&ns->pending_assoc_lets, item);
                } else {
                    div_push(&ns->free_lets, item);
                }
                break;
            }

            case SYNTAX_KIND_FUNC_DECL: {
                const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)decl;
                if (fd->associated != NULL) {
                    item.owner_type = fd->associated->type_name->value;
                    div_push(&ns->pending_assoc_funcs, item);
                } else {
                    div_push(&ns->free_funcs, item);
                }
                break;
            }

            default:
                break;
            }
        }
    }

    /* 2. Attach associated decls to owner types and sort deterministically */
    for (size_t i = 0u; i < ns_count; ++i) {
        DocNamespace *ns = ns_list[i];

        for (size_t j = 0u; j < ns->pending_assoc_lets.count; ++j) {
            DocItem it = ns->pending_assoc_lets.data[j];
            for (size_t t = 0u; t < ns->type_count; ++t) {
                if (ae_string_view_equal(ns->types[t].type_item.name, it.owner_type)) {
                    div_push(&ns->types[t].assoc_lets, it);
                    break;
                }
            }
        }
        for (size_t j = 0u; j < ns->pending_assoc_funcs.count; ++j) {
            DocItem it = ns->pending_assoc_funcs.data[j];
            for (size_t t = 0u; t < ns->type_count; ++t) {
                if (ae_string_view_equal(ns->types[t].type_item.name, it.owner_type)) {
                    div_push(&ns->types[t].assoc_funcs, it);
                    break;
                }
            }
        }

        if (ns->type_count > 1u) {
            qsort(ns->types, ns->type_count, sizeof(DocTypeGroup), cmp_doc_type_group);
        }
        for (size_t t = 0u; t < ns->type_count; ++t) {
            if (ns->types[t].assoc_lets.count > 1u) {
                qsort(ns->types[t].assoc_lets.data, ns->types[t].assoc_lets.count, sizeof(DocItem), cmp_doc_item);
            }
            if (ns->types[t].assoc_funcs.count > 1u) {
                qsort(ns->types[t].assoc_funcs.data, ns->types[t].assoc_funcs.count, sizeof(DocItem), cmp_doc_item);
            }
        }
        if (ns->free_lets.count > 1u) {
            qsort(ns->free_lets.data, ns->free_lets.count, sizeof(DocItem), cmp_doc_item);
        }
        if (ns->free_funcs.count > 1u) {
            qsort(ns->free_funcs.data, ns->free_funcs.count, sizeof(DocItem), cmp_doc_item);
        }
    }

    /* 3. Attach caller-supplied namespace overview Markdown bytes */
    for (size_t ov = 0u; ov < overviews.count; ++ov) {
        const DocOverviewInput *oi = &overviews.data[ov];
        for (size_t i = 0u; i < ns_count; ++i) {
            DocNamespace *ns = ns_list[i];
            if (ae_string_view_equal(oi->ns_rel, ae_string_view_from_cstr(ns->ns_rel))) {
                ns->overview_md = normalize_markdown_bytes(scratch, oi->markdown.data, oi->markdown.length);
                ns->overview_summary = extract_summary_paragraph(scratch, ns->overview_md);
                break;
            }
        }
    }

    DocGenerateResult res;
    memset(&res, 0, sizeof(res));
    if (diags.count > 0u) {
        DiagnosticSlice tmp = ae_diagnostic_slice_make(diags.data, diags.count);
        res.diagnostics = ae_diagnostic_slice_clone(result_arena, tmp);
    }

    /* 4. Under check_only, skip Markdown rendering */
    if (options->check_only) {
        res.ok = (res.diagnostics.count == 0u);
        for (size_t k = 0u; k < ns_count; ++k) ns_free(ns_list[k]);
        ae_free(ns_list);
        ae_arena_destroy(scratch);
        return res;
    }

    /* 5. Filter & sort exported sub-namespaces */
    DocNamespace **sub_list = (ns_count > 1u)
                                  ? (DocNamespace **)ae_malloc(ns_count * sizeof(DocNamespace *))
                                  : NULL;
    size_t sub_count = 0u;
    for (size_t i = 0u; i < ns_count; ++i) {
        DocNamespace *ns = ns_list[i];
        if (ns == root_ns) continue;
        if (ns_has_items(ns)) {
            sub_list[sub_count++] = ns;
        }
    }
    if (sub_count > 1u) {
        qsort(sub_list, sub_count, sizeof(DocNamespace *), cmp_doc_ns_ptr);
    }

    /* 6. Render doc.md + each <ns>.doc.md into result_arena */
    size_t file_count = 1u + sub_count;
    DocFile *files = (DocFile *)ae_arena_calloc(result_arena, file_count, sizeof(DocFile));

    {
        char *root_name = ae_arena_strndup(result_arena, "doc.md", 6u);
        files[0].rel_path = (StringView){(const uint8_t *)root_name, 6u};
        files[0].content = render_root_doc_md(
            scratch, result_arena, options->title, options->target_triple,
            root_ns, sub_list, sub_count, options->include_internal
        );
    }

    for (size_t i = 0u; i < sub_count; ++i) {
        const DocNamespace *sub = sub_list[i];
        size_t nlen = strlen(sub->out_file);
        char *fname = ae_arena_strndup(result_arena, sub->out_file, nlen);
        files[1u + i].rel_path = (StringView){(const uint8_t *)fname, nlen};
        files[1u + i].content = render_sub_ns_doc_md(
            scratch, result_arena, options->title, options->target_triple,
            sub, options->include_internal
        );
    }

    res.ok = true;
    res.files = ae_doc_file_slice_make(files, file_count);

    ae_free(sub_list);
    for (size_t k = 0u; k < ns_count; ++k) ns_free(ns_list[k]);
    ae_free(ns_list);
    ae_arena_destroy(scratch);
    return res;
}
