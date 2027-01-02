#include <ae/doc/doc.h>
#include <ae/fmt/fmt.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

AE_SLICE_DEFINE(DocUnitInputSlice, ae_doc_unit_input_slice, DocUnitInput)
AE_SLICE_DEFINE(DocOverviewInputSlice, ae_doc_overview_input_slice, DocOverviewInput)
AE_SLICE_DEFINE(DocDepMappingInputSlice, ae_doc_dep_mapping_input_slice, DocDepMappingInput)
AE_SLICE_DEFINE(DocPackageInputSlice, ae_doc_package_input_slice, DocPackageInput)
AE_SLICE_DEFINE(DocQuerySlice, ae_doc_query_slice, StringView)

/* ========================================================================= */
/* Growable UTF-8 text buffer                                                */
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

static char *doc_arena_strdup(Arena *arena, const char *s) {
    if (s == NULL) return ae_arena_strndup(arena, "", 0u);
    return ae_arena_strndup(arena, s, strlen(s));
}

/* ========================================================================= */
/* Text normalization & top-level /// doc comment extraction                 */
/* ========================================================================= */
static StringView normalize_doc_bytes(Arena *arena, const uint8_t *raw, size_t raw_len) {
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
    while (end > start &&
           (b.data[end - 1u] == '\n' || b.data[end - 1u] == ' ' || b.data[end - 1u] == '\t')) {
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

static size_t doc_comment_trimmed_end(const uint8_t *data, const SyntaxComment *c) {
    size_t cbegin = c->span.begin;
    size_t cend = c->span.end;
    size_t min_end = cbegin + (c->is_doc ? 3u : 2u);
    while (cend > min_end && (data[cend - 1u] == ' ' || data[cend - 1u] == '\t')) {
        --cend;
    }
    return cend;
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

    StringView res = normalize_doc_bytes(arena, (const uint8_t *)b.data, b.len);
    ae_free(b.data);
    return res;
}

static void extract_unit_docs(
    Arena *scratch,
    const Source *src,
    const SyntaxProgram *ast,
    StringView *out_decl_docs
) {
    const SyntaxComment *comments = ast->comments.data;
    size_t comment_cnt = ast->comments.count;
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
            out_decl_docs[k] = build_doc_block(scratch, src, comments, first_idx, last_gap);
        }

        prev_decl_end = decl->span.end;
    }
}

/* ========================================================================= */
/* AST declaration helpers & primitive type table                            */
/* ========================================================================= */
static const char *const kPrimitiveOrder[] = {
    "bool",
    "i8", "i16", "i32", "i64", "isize",
    "u8", "u16", "u32", "u64", "usize",
    "f32", "f64",
};

static bool is_primitive_type_name(StringView name) {
    for (size_t i = 0u; i < sizeof(kPrimitiveOrder) / sizeof(kPrimitiveOrder[0]); ++i) {
        if (ae_string_view_equal(name, ae_string_view_from_cstr(kPrimitiveOrder[i]))) {
            return true;
        }
    }
    return false;
}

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

/* ========================================================================= */
/* In-memory namespace tree                                                  */
/* ========================================================================= */
typedef struct DocNamespace DocNamespace;

typedef struct DocPackageRuntime {
    DocNamespace *base_ns;
    bool is_core;
    bool is_test_dep;
    DocDepMappingInputSlice deps;
} DocPackageRuntime;

typedef struct DocItem {
    const Source *source;
    const SyntaxNode *decl;
    const DocNamespace *owner_ns;
    StringView name;
    StringView owner_type; /* Non-empty for associated let/func */
    StringView doc_body;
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
    bool is_primitive;
    DocItem type_item; /* For is_primitive, type_item.name holds the primitive name and decl == NULL */
    DocItemVec assoc_lets;
    DocItemVec assoc_funcs;
} DocTypeGroup;

struct DocNamespace {
    char *segment;      /* Single segment name ("" for root, "ds", "windows", ...) */
    char *full_display; /* Qualified display path ("" for root, "ds", "os::windows", ...) */
    bool is_dep_root;   /* Direct external dependency root under root_ns */
    bool is_test_dep;   /* Belongs to a when = { test = true } dependency */
    bool visible;       /* Computed during finalize: non-empty or is_dep_root */
    const DocPackageRuntime *pkg;
    StringView overview_text;

    /* All non-@test, non-associated top-level decl names (public + internal) for scope lookup */
    StringView *all_decl_names;
    size_t all_decl_name_count;
    size_t all_decl_name_cap;

    DocTypeGroup *types;
    size_t type_count;
    size_t type_cap;

    DocItemVec pending_assoc_lets;
    DocItemVec pending_assoc_funcs;
    DocItemVec free_lets;
    DocItemVec free_funcs;

    DocNamespace **children;
    size_t child_count;
    size_t child_cap;
};

static void ns_push_all_decl_name(DocNamespace *ns, StringView name) {
    if (name.length == 0u || name.data == NULL) return;
    for (size_t i = 0u; i < ns->all_decl_name_count; ++i) {
        if (ae_string_view_equal(ns->all_decl_names[i], name)) return;
    }
    if (ns->all_decl_name_count == ns->all_decl_name_cap) {
        size_t ncap = (ns->all_decl_name_cap == 0u) ? 8u : (ns->all_decl_name_cap * 2u);
        StringView *nd = (StringView *)ae_malloc(ncap * sizeof(StringView));
        if (ns->all_decl_name_count > 0u) {
            memcpy(nd, ns->all_decl_names, ns->all_decl_name_count * sizeof(StringView));
        }
        ae_free(ns->all_decl_names);
        ns->all_decl_names = nd;
        ns->all_decl_name_cap = ncap;
    }
    ns->all_decl_names[ns->all_decl_name_count++] = name;
}

static bool ns_has_any_decl_name(const DocNamespace *ns, StringView name) {
    if (ns == NULL) return false;
    for (size_t i = 0u; i < ns->all_decl_name_count; ++i) {
        if (ae_string_view_equal(ns->all_decl_names[i], name)) return true;
    }
    return false;
}

static bool ns_has_own_child_ns(const DocNamespace *base, bool is_core, StringView seg) {
    if (base == NULL) return false;
    for (size_t i = 0u; i < base->child_count; ++i) {
        const DocNamespace *ch = base->children[i];
        if (is_core && ch->is_dep_root) continue;
        if (ae_string_view_equal(ae_string_view_from_cstr(ch->segment), seg)) return true;
    }
    return false;
}

static DocTypeGroup *ns_push_type(DocNamespace *ns, DocItem item, bool is_primitive) {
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
    g->is_primitive = is_primitive;
    g->type_item = item;
    return g;
}

static DocNamespace *ns_find_or_create_child(
    Arena *arena,
    DocNamespace *parent,
    StringView seg,
    bool is_dep_root,
    bool is_test_dep,
    const DocPackageRuntime *pkg
) {
    for (size_t i = 0u; i < parent->child_count; ++i) {
        DocNamespace *ch = parent->children[i];
        if (ae_string_view_equal(ae_string_view_from_cstr(ch->segment), seg)) {
            if (is_dep_root) ch->is_dep_root = true;
            if (ch->pkg == NULL && pkg != NULL) ch->pkg = pkg;
            return ch;
        }
    }

    if (parent->child_count == parent->child_cap) {
        size_t ncap = (parent->child_cap == 0u) ? 8u : (parent->child_cap * 2u);
        DocNamespace **nl = (DocNamespace **)ae_malloc(ncap * sizeof(DocNamespace *));
        if (parent->child_count > 0u) memcpy(nl, parent->children, parent->child_count * sizeof(DocNamespace *));
        ae_free(parent->children);
        parent->children = nl;
        parent->child_cap = ncap;
    }

    DocNamespace *ch = (DocNamespace *)ae_arena_calloc(arena, 1u, sizeof(DocNamespace));
    ch->segment = ae_arena_strndup(arena, (const char *)seg.data, seg.length);
    if (parent->full_display[0] == '\0') {
        ch->full_display = ch->segment;
    } else {
        size_t plen = strlen(parent->full_display);
        size_t flen = plen + 2u + seg.length;
        char *buf = (char *)ae_arena_calloc(arena, flen + 1u, 1u);
        memcpy(buf, parent->full_display, plen);
        buf[plen] = ':';
        buf[plen + 1u] = ':';
        if (seg.length > 0u) memcpy(buf + plen + 2u, seg.data, seg.length);
        ch->full_display = buf;
    }
    ch->is_dep_root = is_dep_root;
    ch->is_test_dep = is_test_dep;
    ch->pkg = pkg;
    parent->children[parent->child_count++] = ch;
    return ch;
}

static DocNamespace *ns_walk_rel_dir(
    Arena *arena,
    DocNamespace *base,
    StringView ns_rel,
    bool is_test_dep,
    const DocPackageRuntime *pkg
) {
    DocNamespace *cur = base;
    size_t pos = 0u;
    while (pos < ns_rel.length) {
        while (pos < ns_rel.length && ns_rel.data[pos] == '/') ++pos;
        if (pos >= ns_rel.length) break;
        size_t start = pos;
        while (pos < ns_rel.length && ns_rel.data[pos] != '/') ++pos;
        StringView seg = {ns_rel.data + start, pos - start};
        cur = ns_find_or_create_child(arena, cur, seg, false, is_test_dep, pkg);
    }
    return cur;
}

static StringView extract_ns_rel_dir(StringView rel_path) {
    if (rel_path.length == 0u || rel_path.data == NULL) {
        return (StringView){NULL, 0u};
    }
    size_t last_slash = rel_path.length;
    for (size_t i = 0u; i < rel_path.length; ++i) {
        if (rel_path.data[i] == '/') last_slash = i;
    }
    if (last_slash == rel_path.length || last_slash == 0u) {
        return (StringView){NULL, 0u};
    }
    return (StringView){rel_path.data, last_slash};
}

static void ns_free_recursive(DocNamespace *ns) {
    ae_free(ns->all_decl_names);
    for (size_t i = 0u; i < ns->type_count; ++i) {
        ae_free(ns->types[i].assoc_lets.data);
        ae_free(ns->types[i].assoc_funcs.data);
    }
    ae_free(ns->types);
    ae_free(ns->pending_assoc_lets.data);
    ae_free(ns->pending_assoc_funcs.data);
    ae_free(ns->free_lets.data);
    ae_free(ns->free_funcs.data);
    for (size_t i = 0u; i < ns->child_count; ++i) {
        ns_free_recursive(ns->children[i]);
    }
    ae_free(ns->children);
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

static int cmp_doc_child_ns(const void *a, const void *b) {
    const DocNamespace *na = *(const DocNamespace *const *)a;
    const DocNamespace *nb = *(const DocNamespace *const *)b;
    if (na->is_test_dep != nb->is_test_dep) {
        return na->is_test_dep ? 1 : -1;
    }
    return strcmp(na->segment, nb->segment);
}

static DocTypeGroup *find_or_create_owner_type(DocNamespace *ns, StringView owner_name) {
    for (size_t t = 0u; t < ns->type_count; ++t) {
        if (ae_string_view_equal(ns->types[t].type_item.name, owner_name)) {
            return &ns->types[t];
        }
    }
    if (is_primitive_type_name(owner_name)) {
        DocItem prim_item;
        memset(&prim_item, 0, sizeof(prim_item));
        prim_item.name = owner_name;
        return ns_push_type(ns, prim_item, true);
    }
    return NULL;
}

static bool finalize_ns_recursive(DocNamespace *ns) {
    /* Attach associated lets and funcs in source declaration order */
    for (size_t j = 0u; j < ns->pending_assoc_lets.count; ++j) {
        DocItem it = ns->pending_assoc_lets.data[j];
        DocTypeGroup *owner = find_or_create_owner_type(ns, it.owner_type);
        if (owner != NULL) {
            div_push(&owner->assoc_lets, it);
        }
    }
    for (size_t j = 0u; j < ns->pending_assoc_funcs.count; ++j) {
        DocItem it = ns->pending_assoc_funcs.data[j];
        DocTypeGroup *owner = find_or_create_owner_type(ns, it.owner_type);
        if (owner != NULL) {
            div_push(&owner->assoc_funcs, it);
        }
    }

    if (ns->type_count > 1u) {
        qsort(ns->types, ns->type_count, sizeof(DocTypeGroup), cmp_doc_type_group);
    }
    if (ns->free_funcs.count > 1u) {
        qsort(ns->free_funcs.data, ns->free_funcs.count, sizeof(DocItem), cmp_doc_item);
    }
    if (ns->free_lets.count > 1u) {
        qsort(ns->free_lets.data, ns->free_lets.count, sizeof(DocItem), cmp_doc_item);
    }

    bool any_visible_child = false;
    for (size_t i = 0u; i < ns->child_count; ++i) {
        if (finalize_ns_recursive(ns->children[i])) {
            any_visible_child = true;
        }
    }
    if (ns->child_count > 1u) {
        qsort(ns->children, ns->child_count, sizeof(DocNamespace *), cmp_doc_child_ns);
    }

    bool has_direct = (ns->overview_text.length > 0u ||
                       ns->type_count > 0u ||
                       ns->free_funcs.count > 0u ||
                       ns->free_lets.count > 0u);
    ns->visible = ns->is_dep_root || has_direct || any_visible_child;
    return ns->visible;
}

/* ========================================================================= */
/* Query resolution                                                          */
/* ========================================================================= */
typedef enum DocTargetKind {
    DOC_TARGET_NOT_FOUND = 0,
    DOC_TARGET_NAMESPACE,
    DOC_TARGET_TYPE,
    DOC_TARGET_FUNC,
    DOC_TARGET_VALUE,
} DocTargetKind;

typedef struct DocResolvedTarget {
    DocTargetKind kind;
    bool is_test_dep;
    const DocNamespace *ns;
    const DocTypeGroup *type_group;
    const DocItem *item;
} DocResolvedTarget;

static const DocNamespace *find_visible_child_ns(const DocNamespace *parent, StringView seg) {
    for (size_t i = 0u; i < parent->child_count; ++i) {
        const DocNamespace *ch = parent->children[i];
        if (!ch->visible) continue;
        if (ae_string_view_equal(ae_string_view_from_cstr(ch->segment), seg)) {
            return ch;
        }
    }
    return NULL;
}

static const DocTypeGroup *find_type_in_ns(const DocNamespace *ns, StringView name) {
    for (size_t i = 0u; i < ns->type_count; ++i) {
        if (ae_string_view_equal(ns->types[i].type_item.name, name)) {
            return &ns->types[i];
        }
    }
    return NULL;
}

static const DocItem *find_item_in_vec(const DocItemVec *v, StringView name) {
    for (size_t i = 0u; i < v->count; ++i) {
        if (ae_string_view_equal(v->data[i].name, name)) {
            return &v->data[i];
        }
    }
    return NULL;
}

static DocResolvedTarget resolve_query(const DocNamespace *root_ns, StringView query) {
    DocResolvedTarget not_found;
    memset(&not_found, 0, sizeof(not_found));
    not_found.kind = DOC_TARGET_NOT_FOUND;

    if (query.length == 0u || query.data == NULL) {
        return not_found;
    }

    /* Split query by "::" into non-empty segments */
    StringView segs[64];
    size_t seg_cnt = 0u;
    size_t pos = 0u;
    while (pos <= query.length) {
        size_t start = pos;
        while (pos < query.length) {
            if (pos + 1u < query.length && query.data[pos] == ':' && query.data[pos + 1u] == ':') {
                break;
            }
            ++pos;
        }
        if (pos == start || seg_cnt >= 64u) {
            return not_found;
        }
        segs[seg_cnt++] = (StringView){query.data + start, pos - start};
        if (pos == query.length) break;
        pos += 2u;
        if (pos == query.length) {
            /* Trailing "::" */
            return not_found;
        }
    }

    /* Disallow "." and explicit "core" / "core::..." prefixes */
    if (ae_string_view_equal(segs[0], AE_STRING_VIEW_LIT(".")) ||
        ae_string_view_equal(segs[0], AE_STRING_VIEW_LIT("core"))) {
        return not_found;
    }

    /* Walk down visible child namespaces as far as segments match */
    const DocNamespace *cur = root_ns;
    size_t matched = 0u;
    while (matched < seg_cnt) {
        const DocNamespace *ch = find_visible_child_ns(cur, segs[matched]);
        if (ch == NULL) break;
        cur = ch;
        matched += 1u;
    }

    size_t rem = seg_cnt - matched;
    if (rem == 0u) {
        DocResolvedTarget r = not_found;
        r.kind = DOC_TARGET_NAMESPACE;
        r.is_test_dep = cur->is_test_dep;
        r.ns = cur;
        return r;
    }

    if (rem == 1u) {
        StringView leaf = segs[matched];
        const DocTypeGroup *tg = find_type_in_ns(cur, leaf);
        if (tg != NULL) {
            DocResolvedTarget r = not_found;
            r.kind = DOC_TARGET_TYPE;
            r.is_test_dep = cur->is_test_dep;
            r.type_group = tg;
            return r;
        }
        const DocItem *fn = find_item_in_vec(&cur->free_funcs, leaf);
        if (fn != NULL) {
            DocResolvedTarget r = not_found;
            r.kind = DOC_TARGET_FUNC;
            r.is_test_dep = cur->is_test_dep;
            r.item = fn;
            return r;
        }
        const DocItem *lt = find_item_in_vec(&cur->free_lets, leaf);
        if (lt != NULL) {
            DocResolvedTarget r = not_found;
            r.kind = DOC_TARGET_VALUE;
            r.is_test_dep = cur->is_test_dep;
            r.item = lt;
            return r;
        }
        return not_found;
    }

    if (rem == 2u) {
        const DocTypeGroup *tg = find_type_in_ns(cur, segs[matched]);
        if (tg == NULL) return not_found;
        StringView member = segs[matched + 1u];
        const DocItem *fn = find_item_in_vec(&tg->assoc_funcs, member);
        if (fn != NULL) {
            DocResolvedTarget r = not_found;
            r.kind = DOC_TARGET_FUNC;
            r.is_test_dep = cur->is_test_dep;
            r.item = fn;
            return r;
        }
        const DocItem *lt = find_item_in_vec(&tg->assoc_lets, member);
        if (lt != NULL) {
            DocResolvedTarget r = not_found;
            r.kind = DOC_TARGET_VALUE;
            r.is_test_dep = cur->is_test_dep;
            r.item = lt;
            return r;
        }
    }

    return not_found;
}

/* ========================================================================= */
/* Output rendering                                                          */
/* ========================================================================= */
static void render_doc_comment(DocBuf *b, StringView doc_body) {
    if (doc_body.length == 0u || doc_body.data == NULL) return;
    const char *p = (const char *)doc_body.data;
    size_t len = doc_body.length;
    size_t pos = 0u;
    while (pos <= len) {
        size_t ls = pos;
        while (pos < len && p[pos] != '\n') ++pos;
        size_t ll = pos - ls;
        if (ll == 0u) {
            db_puts(b, "///\n");
        } else {
            db_puts(b, "/// ");
            db_put_bytes(b, p + ls, ll);
            db_putc(b, '\n');
        }
        if (pos == len) break;
        ++pos;
    }
}

static void render_indented_overview(DocBuf *b, StringView md) {
    if (md.length == 0u || md.data == NULL) return;
    const char *p = (const char *)md.data;
    size_t len = md.length;
    size_t pos = 0u;
    while (pos <= len) {
        size_t ls = pos;
        while (pos < len && p[pos] != '\n') ++pos;
        size_t ll = pos - ls;
        if (ll > 0u) {
            db_puts(b, "  ");
            db_put_bytes(b, p + ls, ll);
        }
        db_putc(b, '\n');
        if (pos == len) break;
        ++pos;
    }
}

typedef struct DocQueryNotes {
    const DocDepMappingInput **missing_deps;
    size_t missing_count;
    size_t missing_cap;
    const DocDepMappingInput **test_only_deps;
    size_t test_only_count;
    size_t test_only_cap;
} DocQueryNotes;

static void notes_free(DocQueryNotes *n) {
    ae_free(n->missing_deps);
    ae_free(n->test_only_deps);
    memset(n, 0, sizeof(*n));
}

static void notes_push_unique_missing(DocQueryNotes *n, const DocDepMappingInput *dm) {
    if (n == NULL || dm == NULL) return;
    for (size_t i = 0u; i < n->missing_count; ++i) {
        if (ae_string_view_equal(n->missing_deps[i]->dep_key_in_pkg, dm->dep_key_in_pkg)) return;
    }
    if (n->missing_count == n->missing_cap) {
        size_t ncap = (n->missing_cap == 0u) ? 4u : (n->missing_cap * 2u);
        const DocDepMappingInput **nl = (const DocDepMappingInput **)ae_malloc(ncap * sizeof(const DocDepMappingInput *));
        if (n->missing_count > 0u) memcpy(nl, n->missing_deps, n->missing_count * sizeof(const DocDepMappingInput *));
        ae_free(n->missing_deps);
        n->missing_deps = nl;
        n->missing_cap = ncap;
    }
    n->missing_deps[n->missing_count++] = dm;
}

static void notes_push_unique_test_only(DocQueryNotes *n, const DocDepMappingInput *dm) {
    if (n == NULL || dm == NULL) return;
    for (size_t i = 0u; i < n->test_only_count; ++i) {
        if (ae_string_view_equal(n->test_only_deps[i]->entry_dep_key, dm->entry_dep_key)) return;
    }
    if (n->test_only_count == n->test_only_cap) {
        size_t ncap = (n->test_only_cap == 0u) ? 4u : (n->test_only_cap * 2u);
        const DocDepMappingInput **nl = (const DocDepMappingInput **)ae_malloc(ncap * sizeof(const DocDepMappingInput *));
        if (n->test_only_count > 0u) memcpy(nl, n->test_only_deps, n->test_only_count * sizeof(const DocDepMappingInput *));
        ae_free(n->test_only_deps);
        n->test_only_deps = nl;
        n->test_only_cap = ncap;
    }
    n->test_only_deps[n->test_only_count++] = dm;
}

static void render_query_notes(DocBuf *b, const DocQueryNotes *notes) {
    if (notes == NULL) return;
    for (size_t i = 0u; i < notes->missing_count; ++i) {
        const DocDepMappingInput *dm = notes->missing_deps[i];
        db_puts(b, "// missing direct dependency <dep:");
        db_put_sv(b, dm->dep_key_in_pkg);
        db_putc(b, '>');
        if (dm->missing_dep_hint.length > 0u) {
            db_puts(b, ": ");
            db_put_sv(b, dm->missing_dep_hint);
        }
        db_putc(b, '\n');
    }
    for (size_t i = 0u; i < notes->test_only_count; ++i) {
        const DocDepMappingInput *dm = notes->test_only_deps[i];
        db_puts(b, "// note: direct dependency '");
        db_put_sv(b, dm->entry_dep_key);
        db_puts(b, "' is test-only (when = { test = true })\n");
    }
}

typedef struct DocRewriteCtx {
    Arena *scratch;
    const DocNamespace *ns;
    const StringView *gparams;
    size_t gparam_count;
    DocQueryNotes *notes;
} DocRewriteCtx;

static FmtNamedRewriteResult doc_named_rewriter(void *user_ctx, const SyntaxNamed *named) {
    FmtNamedRewriteResult no_rw = {false, {NULL, 0u}, 0u};
    const DocRewriteCtx *rctx = (const DocRewriteCtx *)user_ctx;
    if (rctx == NULL || named == NULL || named->segments.count == 0u) return no_rw;

    const SyntaxNameSegment *first = (const SyntaxNameSegment *)named->segments.data[0];
    StringView seg0 = first->identifier->value;

    /* 1. Enclosing declaration generic parameters (type or const param) */
    for (size_t i = 0u; i < rctx->gparam_count; ++i) {
        if (ae_string_view_equal(rctx->gparams[i], seg0)) {
            return no_rw;
        }
    }

    const DocNamespace *ns = rctx->ns;
    const DocPackageRuntime *pkg = (ns != NULL) ? ns->pkg : NULL;
    if (ns == NULL || pkg == NULL) return no_rw;

    /* 2. Current namespace direct declarations (NOT child sub-namespaces) */
    if (ns_has_any_decl_name(ns, seg0)) {
        if (ns->full_display[0] != '\0') {
            return (FmtNamedRewriteResult){true, ae_string_view_from_cstr(ns->full_display), 0u};
        }
        return no_rw;
    }

    /* 3. Package root table: own root decls, own root sub-namespaces, own direct dep keys */
    const DocNamespace *base = pkg->base_ns;
    if (ns_has_any_decl_name(base, seg0) || ns_has_own_child_ns(base, pkg->is_core, seg0)) {
        if (base->full_display[0] != '\0') {
            return (FmtNamedRewriteResult){true, ae_string_view_from_cstr(base->full_display), 0u};
        }
        return no_rw;
    }

    if (!pkg->is_core && named->segments.count > 1u) {
        for (size_t i = 0u; i < pkg->deps.count; ++i) {
            const DocDepMappingInput *dm = &pkg->deps.data[i];
            if (ae_string_view_equal(dm->dep_key_in_pkg, seg0)) {
                if (dm->entry_dep_key.length > 0u) {
                    if (!pkg->is_test_dep && dm->entry_dep_is_test_only) {
                        notes_push_unique_test_only(rctx->notes, dm);
                    }
                    return (FmtNamedRewriteResult){true, dm->entry_dep_key, 1u};
                }
                notes_push_unique_missing(rctx->notes, dm);
                size_t dlen = dm->dep_key_in_pkg.length;
                char *tag = (char *)ae_arena_calloc(rctx->scratch, dlen + 7u, 1u);
                memcpy(tag, "<dep:", 5u);
                memcpy(tag + 5u, dm->dep_key_in_pkg.data, dlen);
                tag[5u + dlen] = '>';
                return (FmtNamedRewriteResult){true, (StringView){(const uint8_t *)tag, dlen + 6u}, 1u};
            }
        }
    }

    /* 4. Core mounted root symbol or sub-namespace -> unchanged in entry project perspective */
    return no_rw;
}

static size_t collect_decl_gparams(
    Arena *scratch,
    const SyntaxNode *decl,
    StringView **out_names
) {
    *out_names = NULL;
    if (decl == NULL) return 0u;

    SyntaxNodeSlice gparams = {NULL, 0u};
    SyntaxNodeSlice assoc_names = {NULL, 0u};

    switch (decl->kind) {
    case SYNTAX_KIND_STRUCT_DECL:
        gparams = ((const SyntaxStructDecl *)decl)->generic_parameters;
        break;
    case SYNTAX_KIND_UNION_DECL:
        gparams = ((const SyntaxUnionDecl *)decl)->generic_parameters;
        break;
    case SYNTAX_KIND_VARIANT_DECL:
        gparams = ((const SyntaxVariantDecl *)decl)->generic_parameters;
        break;
    case SYNTAX_KIND_LET_DECL: {
        const SyntaxLetDecl *ld = (const SyntaxLetDecl *)decl;
        if (ld->associated != NULL) assoc_names = ld->associated->generic_names;
        break;
    }
    case SYNTAX_KIND_FUNC_DECL: {
        const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)decl;
        if (fd->associated != NULL) assoc_names = fd->associated->generic_names;
        gparams = fd->generic_parameters;
        break;
    }
    default:
        break;
    }

    size_t total = assoc_names.count + gparams.count;
    if (total == 0u) return 0u;
    StringView *arr = (StringView *)ae_arena_calloc(scratch, total, sizeof(StringView));
    size_t idx = 0u;
    for (size_t i = 0u; i < assoc_names.count; ++i) {
        const SyntaxIdentifier *id = (const SyntaxIdentifier *)assoc_names.data[i];
        arr[idx++] = id->value;
    }
    for (size_t i = 0u; i < gparams.count; ++i) {
        const SyntaxGenericParameter *gp = (const SyntaxGenericParameter *)gparams.data[i];
        arr[idx++] = gp->name->value;
    }
    *out_names = arr;
    return idx;
}

static void render_single_decl(
    Arena *scratch,
    DocBuf *b,
    const DocItem *item,
    bool header_only,
    DocQueryNotes *notes
) {
    render_doc_comment(b, item->doc_body);
    StringView *gparams = NULL;
    size_t gparam_cnt = collect_decl_gparams(scratch, item->decl, &gparams);
    DocRewriteCtx rctx = {scratch, item->owner_ns, gparams, gparam_cnt, notes};
    StringView sig = ae_fmt_decl_signature_ex(
        item->source, item->decl, header_only, doc_named_rewriter, &rctx, scratch
    );
    db_put_sv(b, sig);
    db_putc(b, '\n');
}

static void render_namespace_content(
    Arena *scratch,
    DocBuf *b,
    const DocNamespace *ns,
    bool is_root,
    DocQueryNotes *notes
) {
    bool wrote_any = false;

    /* 1. Own doc.txt overview (never on root/core) */
    if (!is_root && ns->overview_text.length > 0u) {
        db_put_sv(b, ns->overview_text);
        db_putc(b, '\n');
        wrote_any = true;
    }

    /* 2. Primitive type hosts (if any exist in this namespace, e.g. root/core) */
    {
        bool has_prim = false;
        for (size_t i = 0u; i < sizeof(kPrimitiveOrder) / sizeof(kPrimitiveOrder[0]); ++i) {
            StringView pname = ae_string_view_from_cstr(kPrimitiveOrder[i]);
            const DocTypeGroup *tg = find_type_in_ns(ns, pname);
            if (tg != NULL && tg->is_primitive) {
                if (!has_prim) {
                    if (wrote_any) db_putc(b, '\n');
                    db_puts(b, "// primitive types: ");
                    has_prim = true;
                } else {
                    db_puts(b, ", ");
                }
                db_put_sv(b, pname);
            }
        }
        if (has_prim) {
            db_putc(b, '\n');
            wrote_any = true;
        }
    }

    /* 3. Named @public types (full /// + header only) */
    for (size_t i = 0u; i < ns->type_count; ++i) {
        const DocTypeGroup *tg = &ns->types[i];
        if (tg->is_primitive) continue;
        if (wrote_any) db_putc(b, '\n');
        render_single_decl(scratch, b, &tg->type_item, true, notes);
        wrote_any = true;
    }

    /* 4. Non-associated @public functions (full /// + full signature) */
    for (size_t i = 0u; i < ns->free_funcs.count; ++i) {
        if (wrote_any) db_putc(b, '\n');
        render_single_decl(scratch, b, &ns->free_funcs.data[i], false, notes);
        wrote_any = true;
    }

    /* 5. Non-associated @public lets (full /// + type declaration) */
    for (size_t i = 0u; i < ns->free_lets.count; ++i) {
        if (wrote_any) db_putc(b, '\n');
        render_single_decl(scratch, b, &ns->free_lets.data[i], false, notes);
        wrote_any = true;
    }

    /* 6. Direct child namespaces at the end, separated by ------ (including before first) */
    for (size_t i = 0u; i < ns->child_count; ++i) {
        const DocNamespace *ch = ns->children[i];
        if (!ch->visible) continue;
        if (wrote_any) db_putc(b, '\n');
        db_puts(b, "------\nnamespace ");
        if (ch->is_test_dep) {
            db_puts(b, "[test] ");
        }
        db_puts(b, ch->full_display);
        db_puts(b, "::\n");
        render_indented_overview(b, ch->overview_text);
        wrote_any = true;
    }
}

static void render_type_content(
    Arena *scratch,
    DocBuf *b,
    const DocTypeGroup *tg,
    DocQueryNotes *notes
) {
    bool wrote_any = false;

    if (!tg->is_primitive) {
        render_single_decl(scratch, b, &tg->type_item, false, notes);
        wrote_any = true;
    }

    for (size_t i = 0u; i < tg->assoc_lets.count; ++i) {
        if (wrote_any) db_putc(b, '\n');
        render_single_decl(scratch, b, &tg->assoc_lets.data[i], false, notes);
        wrote_any = true;
    }

    for (size_t i = 0u; i < tg->assoc_funcs.count; ++i) {
        if (wrote_any) db_putc(b, '\n');
        render_single_decl(scratch, b, &tg->assoc_funcs.data[i], false, notes);
        wrote_any = true;
    }
}

static const char *target_kind_label(DocTargetKind k) {
    switch (k) {
    case DOC_TARGET_NAMESPACE: return "namespace";
    case DOC_TARGET_TYPE: return "type";
    case DOC_TARGET_FUNC: return "func";
    case DOC_TARGET_VALUE: return "value";
    default: return "";
    }
}

/* ========================================================================= */
/* Public entry point                                                        */
/* ========================================================================= */
DocQueryResult ae_doc_query(
    DocPackageInputSlice packages,
    DocQuerySlice queries,
    Arena *result_arena
) {
    if (result_arena == NULL) {
        abort();
    }
    if ((packages.count > 0u && packages.data == NULL) ||
        (queries.count > 0u && queries.data == NULL)) {
        abort();
    }

    Arena *scratch = ae_arena_create();

    DocNamespace *root_ns = (DocNamespace *)ae_arena_calloc(scratch, 1u, sizeof(DocNamespace));
    root_ns->segment = doc_arena_strdup(scratch, "");
    root_ns->full_display = doc_arena_strdup(scratch, "");

    DocPackageRuntime *pkg_rts = (packages.count > 0u)
                                     ? (DocPackageRuntime *)ae_arena_calloc(scratch, packages.count, sizeof(DocPackageRuntime))
                                     : NULL;

    /* 1. Build unified namespace tree (core at root + external deps under dep_key) */
    for (size_t p = 0u; p < packages.count; ++p) {
        const DocPackageInput *pkg = &packages.data[p];
        DocPackageRuntime *rt = &pkg_rts[p];
        rt->is_core = pkg->is_core;
        rt->is_test_dep = pkg->is_test_dep;
        rt->deps = pkg->deps;

        DocNamespace *base_ns = root_ns;
        if (!pkg->is_core) {
            if (pkg->dep_key.length == 0u || pkg->dep_key.data == NULL) continue;
            base_ns = ns_find_or_create_child(scratch, root_ns, pkg->dep_key, true, pkg->is_test_dep, rt);
        } else {
            root_ns->pkg = rt;
        }
        rt->base_ns = base_ns;

        for (size_t u = 0u; u < pkg->units.count; ++u) {
            const DocUnitInput *unit = &pkg->units.data[u];
            if (unit->source == NULL || unit->ast == NULL) continue;

            StringView ns_rel = extract_ns_rel_dir(unit->rel_path);
            DocNamespace *ns = ns_walk_rel_dir(scratch, base_ns, ns_rel, pkg->is_test_dep, rt);

            size_t dcnt = unit->ast->declarations.count;
            StringView *decl_docs = (dcnt > 0u)
                                        ? (StringView *)ae_arena_calloc(scratch, dcnt, sizeof(StringView))
                                        : NULL;
            extract_unit_docs(scratch, unit->source, unit->ast, decl_docs);

            for (size_t k = 0u; k < dcnt; ++k) {
                const SyntaxNode *decl = unit->ast->declarations.data[k];
                SyntaxNodeSlice anns = decl_annotations(decl);
                if (decl_has_annotation(anns, "test")) continue;

                /* Record every non-associated top-level decl name (public + internal) for scope lookup */
                bool is_assoc = false;
                if (decl->kind == SYNTAX_KIND_LET_DECL && ((const SyntaxLetDecl *)decl)->associated != NULL) {
                    is_assoc = true;
                } else if (decl->kind == SYNTAX_KIND_FUNC_DECL && ((const SyntaxFuncDecl *)decl)->associated != NULL) {
                    is_assoc = true;
                }
                StringView dname = decl_name(decl);
                if (!is_assoc) {
                    ns_push_all_decl_name(ns, dname);
                }

                if (!decl_has_annotation(anns, "public")) continue;

                DocItem item;
                memset(&item, 0, sizeof(item));
                item.source = unit->source;
                item.decl = decl;
                item.owner_ns = ns;
                item.name = dname;
                item.doc_body = decl_docs[k];

                switch (decl->kind) {
                case SYNTAX_KIND_STRUCT_DECL:
                case SYNTAX_KIND_UNION_DECL:
                case SYNTAX_KIND_VARIANT_DECL:
                case SYNTAX_KIND_ENUM_DECL:
                    (void)ns_push_type(ns, item, false);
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

        for (size_t ov = 0u; ov < pkg->overviews.count; ++ov) {
            const DocOverviewInput *oi = &pkg->overviews.data[ov];
            if (pkg->is_core && oi->ns_rel.length == 0u) continue;
            StringView norm = normalize_doc_bytes(scratch, oi->text.data, oi->text.length);
            if (norm.length == 0u) continue;
            DocNamespace *ns = ns_walk_rel_dir(scratch, base_ns, oi->ns_rel, pkg->is_test_dep, rt);
            ns->overview_text = norm;
        }
    }

    (void)finalize_ns_recursive(root_ns);

    /* 2. Render root namespace (0 queries) or batch query results */
    DocBuf out = {NULL, 0u, 0u};

    if (queries.count == 0u) {
        DocQueryNotes notes;
        memset(&notes, 0, sizeof(notes));
        render_namespace_content(scratch, &out, root_ns, true, &notes);
        render_query_notes(&out, &notes);
        notes_free(&notes);
    } else {
        for (size_t i = 0u; i < queries.count; ++i) {
            if (i > 0u) db_putc(&out, '\n');
            StringView q = queries.data[i];
            DocResolvedTarget tgt = resolve_query(root_ns, q);
            if (tgt.kind == DOC_TARGET_NOT_FOUND) {
                db_puts(&out, "=== ");
                db_put_sv(&out, q);
                db_puts(&out, " ===\nNot found.\n");
                continue;
            }
            db_puts(&out, "=== ");
            if (tgt.is_test_dep) {
                db_puts(&out, "[test] ");
            }
            db_put_sv(&out, q);
            db_puts(&out, " (");
            db_puts(&out, target_kind_label(tgt.kind));
            db_puts(&out, ") ===\n");

            DocQueryNotes notes;
            memset(&notes, 0, sizeof(notes));
            switch (tgt.kind) {
            case DOC_TARGET_NAMESPACE:
                render_namespace_content(scratch, &out, tgt.ns, false, &notes);
                break;
            case DOC_TARGET_TYPE:
                render_type_content(scratch, &out, tgt.type_group, &notes);
                break;
            case DOC_TARGET_FUNC:
            case DOC_TARGET_VALUE:
                render_single_decl(scratch, &out, tgt.item, false, &notes);
                break;
            default:
                break;
            }
            render_query_notes(&out, &notes);
            notes_free(&notes);
        }
    }

    DocQueryResult res;
    memset(&res, 0, sizeof(res));
    if (out.len > 0u) {
        char *copy = ae_arena_strndup(result_arena, out.data, out.len);
        res.output = (StringView){(const uint8_t *)copy, out.len};
    }

    ae_free(out.data);
    ns_free_recursive(root_ns);
    ae_arena_destroy(scratch);
    return res;
}
