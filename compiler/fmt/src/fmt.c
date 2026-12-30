#include <ae/fmt/fmt.h>
#include <ae/syntax/syntax.h>

#include <stdlib.h>
#include <string.h>

/* ========================================================================= */
/* Output byte buffer                                                        */
/* ========================================================================= */
typedef struct FmtBuf {
    char *data;
    size_t len;
    size_t cap;
} FmtBuf;

static void buf_reserve(FmtBuf *b, size_t extra) {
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

static void buf_putc(FmtBuf *b, char c) {
    buf_reserve(b, 1u);
    b->data[b->len++] = c;
}

static void buf_put_bytes(FmtBuf *b, const char *s, size_t n) {
    if (n == 0u) return;
    buf_reserve(b, n);
    memcpy(b->data + b->len, s, n);
    b->len += n;
}

static void buf_puts(FmtBuf *b, const char *s) {
    buf_put_bytes(b, s, strlen(s));
}

static void buf_put_sv(FmtBuf *b, StringView sv) {
    if (sv.length > 0u && sv.data != NULL) {
        buf_put_bytes(b, (const char *)sv.data, sv.length);
    }
}

static void buf_indent(FmtBuf *b, uint32_t level) {
    size_t spaces = (size_t)level * 4u;
    if (spaces == 0u) return;
    buf_reserve(b, spaces);
    memset(b->data + b->len, ' ', spaces);
    b->len += spaces;
}

/* ========================================================================= */
/* Comment stream & line index                                               */
/* ========================================================================= */
typedef struct FmtComment {
    size_t begin;
    size_t end; /* Trimmed of trailing horizontal whitespace and CR */
    uint32_t line;
    bool is_inline;
    bool blank_before;
} FmtComment;

typedef struct FmtCtx {
    const uint8_t *src;
    size_t src_len;
    Arena *scratch;

    size_t *line_starts; /* 0-indexed: line_starts[line - 1] = byte offset of line */
    size_t line_count;

    FmtComment *comments;
    size_t comment_count;
    size_t comment_idx;

    FmtBuf out;
} FmtCtx;

static void scan_lines_and_comments(FmtCtx *f) {
    size_t ls_cap = 256u;
    size_t *ls = (size_t *)ae_malloc(ls_cap * sizeof(size_t));
    size_t ls_cnt = 0u;

    size_t cm_cap = 64u;
    FmtComment *cm = (FmtComment *)ae_malloc(cm_cap * sizeof(FmtComment));
    size_t cm_cnt = 0u;

    size_t i = 0u;
    /* Skip UTF-8 BOM if present */
    if (f->src_len >= 3u && f->src[0] == 0xEFu && f->src[1] == 0xBBu && f->src[2] == 0xBFu) {
        i = 3u;
    }

    ls[ls_cnt++] = 0u;
    uint32_t line = 1u;
    bool line_has_code = false;
    uint32_t last_nonempty_line = 0u;

    while (i < f->src_len) {
        uint8_t c = f->src[i];

        if (c == '\n') {
            ++i;
            ++line;
            line_has_code = false;
            if (ls_cnt == ls_cap) {
                ls_cap *= 2u;
                size_t *nls = (size_t *)ae_malloc(ls_cap * sizeof(size_t));
                memcpy(nls, ls, ls_cnt * sizeof(size_t));
                ae_free(ls);
                ls = nls;
            }
            ls[ls_cnt++] = i;
            continue;
        }

        if (c == ' ' || c == '\t' || c == '\v' || c == '\f' || c == '\r') {
            ++i;
            continue;
        }

        /* String literal */
        if (c == '"') {
            line_has_code = true;
            last_nonempty_line = line;
            ++i;
            while (i < f->src_len) {
                uint8_t sc = f->src[i++];
                if (sc == '\\' && i < f->src_len) {
                    ++i;
                } else if (sc == '"') {
                    break;
                }
            }
            continue;
        }

        /* Rune literal */
        if (c == '\'') {
            line_has_code = true;
            last_nonempty_line = line;
            ++i;
            while (i < f->src_len) {
                uint8_t rc = f->src[i++];
                if (rc == '\\' && i < f->src_len) {
                    ++i;
                } else if (rc == '\'') {
                    break;
                }
            }
            continue;
        }

        /* Line or doc comment */
        if (c == '/' && i + 1u < f->src_len && f->src[i + 1u] == '/') {
            size_t cbegin = i;
            i += 2u;
            while (i < f->src_len && f->src[i] != '\n' && f->src[i] != '\r') {
                ++i;
            }
            size_t cend = i;
            while (cend > cbegin + 2u &&
                   (f->src[cend - 1u] == ' ' || f->src[cend - 1u] == '\t' || f->src[cend - 1u] == '\r')) {
                --cend;
            }
            if (cm_cnt == cm_cap) {
                cm_cap *= 2u;
                FmtComment *ncm = (FmtComment *)ae_malloc(cm_cap * sizeof(FmtComment));
                memcpy(ncm, cm, cm_cnt * sizeof(FmtComment));
                ae_free(cm);
                cm = ncm;
            }
            cm[cm_cnt].begin = cbegin;
            cm[cm_cnt].end = cend;
            cm[cm_cnt].line = line;
            cm[cm_cnt].is_inline = line_has_code;
            cm[cm_cnt].blank_before = (last_nonempty_line > 0u && line > last_nonempty_line + 1u);
            cm_cnt += 1u;
            last_nonempty_line = line;
            continue;
        }

        line_has_code = true;
        last_nonempty_line = line;
        ++i;
    }

    f->line_starts = ls;
    f->line_count = ls_cnt;
    f->comments = cm;
    f->comment_count = cm_cnt;
    f->comment_idx = 0u;
}

static uint32_t line_of_offset(const FmtCtx *f, size_t off) {
    if (f->line_count == 0u) return 1u;
    size_t lo = 0u;
    size_t hi = f->line_count;
    while (lo + 1u < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        if (f->line_starts[mid] <= off) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return (uint32_t)(lo + 1u);
}

static bool has_comment_in_range(const FmtCtx *f, size_t begin, size_t end) {
    if (begin >= end) return false;
    /* Binary search comments starting from comment_idx */
    size_t lo = f->comment_idx;
    size_t hi = f->comment_count;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2u;
        if (f->comments[mid].begin < begin) {
            lo = mid + 1u;
        } else {
            hi = mid;
        }
    }
    return lo < f->comment_count && f->comments[lo].begin < end;
}

static bool has_newline_in_range(const FmtCtx *f, size_t begin, size_t end) {
    if (begin >= end || begin >= f->src_len) return false;
    if (end > f->src_len) end = f->src_len;
    for (size_t i = begin; i < end; ++i) {
        if (f->src[i] == '\n') return true;
    }
    return false;
}

static size_t find_char_forward(const FmtCtx *f, size_t from, size_t limit, char target) {
    if (limit > f->src_len) limit = f->src_len;
    size_t i = from;
    while (i < limit) {
        uint8_t c = f->src[i];
        if (c == '"') {
            ++i;
            while (i < limit) {
                uint8_t sc = f->src[i++];
                if (sc == '\\' && i < limit) ++i;
                else if (sc == '"') break;
            }
            continue;
        }
        if (c == '\'') {
            ++i;
            while (i < limit) {
                uint8_t rc = f->src[i++];
                if (rc == '\\' && i < limit) ++i;
                else if (rc == '\'') break;
            }
            continue;
        }
        if (c == '/' && i + 1u < limit && f->src[i + 1u] == '/') {
            i += 2u;
            while (i < limit && f->src[i] != '\n') ++i;
            continue;
        }
        if ((char)c == target) return i;
        ++i;
    }
    return limit;
}

static bool gap_has_newline_or_comment(const FmtCtx *f, size_t a, size_t b) {
    return has_newline_in_range(f, a, b) || has_comment_in_range(f, a, b);
}

static bool list_should_multiline(
    const FmtCtx *f,
    size_t open_off,
    size_t close_off,
    SyntaxNodeSlice items,
    bool allow_trailing_comma
) {
    if (open_off >= close_off) return false;
    if (items.count == 0u) {
        return has_comment_in_range(f, open_off + 1u, close_off);
    }
    if (gap_has_newline_or_comment(f, open_off + 1u, items.data[0]->span.begin)) {
        return true;
    }
    for (size_t i = 0u; i + 1u < items.count; ++i) {
        if (gap_has_newline_or_comment(f, items.data[i]->span.end, items.data[i + 1u]->span.begin)) {
            return true;
        }
    }
    size_t last_end = items.data[items.count - 1u]->span.end;
    if (gap_has_newline_or_comment(f, last_end, close_off)) {
        return true;
    }
    if (allow_trailing_comma) {
        if (find_char_forward(f, last_end, close_off, ',') < close_off) {
            return true;
        }
    }
    return false;
}

/* ========================================================================= */
/* Comment emission primitives                                               */
/* ========================================================================= */
static void emit_trailing_inline_comment(FmtCtx *f, size_t anchor_end_off) {
    if (f->comment_idx >= f->comment_count) return;
    const FmtComment *c = &f->comments[f->comment_idx];
    uint32_t anchor_line = line_of_offset(f, anchor_end_off > 0u ? anchor_end_off - 1u : 0u);
    if (c->is_inline && c->line == anchor_line) {
        buf_putc(&f->out, ' ');
        buf_put_bytes(&f->out, (const char *)(f->src + c->begin), c->end - c->begin);
        f->comment_idx += 1u;
    }
}

/* Emit all unconsumed comments starting strictly before `up_to_off` at `indent`.
 * Returns the 1-based line number of the last emitted comment, or 0 if none emitted.
 * If `allow_leading_blank` is true and the first emitted comment had `blank_before`,
 * emits one blank line before it (unless already at start of output). */
static uint32_t emit_leading_comments(
    FmtCtx *f,
    size_t up_to_off,
    uint32_t indent,
    bool allow_leading_blank
) {
    uint32_t last_line = 0u;
    bool first = true;
    while (f->comment_idx < f->comment_count && f->comments[f->comment_idx].begin < up_to_off) {
        const FmtComment *c = &f->comments[f->comment_idx++];
        if (f->out.len > 0u) {
            if (first ? (allow_leading_blank && c->blank_before) : c->blank_before) {
                buf_putc(&f->out, '\n');
            }
        }
        buf_indent(&f->out, indent);
        buf_put_bytes(&f->out, (const char *)(f->src + c->begin), c->end - c->begin);
        buf_putc(&f->out, '\n');
        last_line = c->line;
        first = false;
    }
    return last_line;
}

/* ========================================================================= */
/* Forward declarations                                                      */
/* ========================================================================= */
static void fmt_node(FmtCtx *f, const SyntaxNode *node, uint32_t indent);
static void fmt_expr(FmtCtx *f, const SyntaxNode *node, uint32_t indent, uint32_t bin_chain_indent, bool in_bin_chain);
static void fmt_stmt(FmtCtx *f, const SyntaxNode *node, uint32_t indent);
static void fmt_block(FmtCtx *f, const SyntaxBlockStmt *blk, uint32_t indent);

/* ========================================================================= */
/* Operator & annotation helpers                                             */
/* ========================================================================= */
static const char *binary_op_str(SyntaxOperator op) {
    switch (op) {
    case SYNTAX_OPERATOR_ADD: return "+";
    case SYNTAX_OPERATOR_SUBTRACT: return "-";
    case SYNTAX_OPERATOR_MULTIPLY: return "*";
    case SYNTAX_OPERATOR_DIVIDE: return "/";
    case SYNTAX_OPERATOR_REMAINDER: return "%";
    case SYNTAX_OPERATOR_BITWISE_AND: return "&";
    case SYNTAX_OPERATOR_BITWISE_OR: return "|";
    case SYNTAX_OPERATOR_BITWISE_XOR: return "^";
    case SYNTAX_OPERATOR_SHIFT_LEFT: return "<<";
    case SYNTAX_OPERATOR_SHIFT_RIGHT: return ">>";
    case SYNTAX_OPERATOR_EQUAL: return "==";
    case SYNTAX_OPERATOR_NOT_EQUAL: return "!=";
    case SYNTAX_OPERATOR_LESS: return "<";
    case SYNTAX_OPERATOR_GREATER: return ">";
    case SYNTAX_OPERATOR_LESS_EQUAL: return "<=";
    case SYNTAX_OPERATOR_GREATER_EQUAL: return ">=";
    case SYNTAX_OPERATOR_LOGICAL_AND: return "&&";
    case SYNTAX_OPERATOR_LOGICAL_OR: return "||";
    default: return "?";
    }
}

static const char *unary_op_str(SyntaxOperator op) {
    switch (op) {
    case SYNTAX_OPERATOR_NEGATIVE: return "-";
    case SYNTAX_OPERATOR_LOGICAL_NOT: return "!";
    case SYNTAX_OPERATOR_BITWISE_NOT: return "~";
    case SYNTAX_OPERATOR_DEREFERENCE: return "*";
    default: return "?";
    }
}

/* Generic paren/bracket list emitter (no trailing comma allowed by grammar).
 * `open_str` is "(" or "$[", `close_ch` is ')' or ']'. */
static void fmt_delimited_list(
    FmtCtx *f,
    const char *open_str,
    char close_ch,
    size_t open_off,
    size_t close_off,
    SyntaxNodeSlice items,
    uint32_t indent
) {
    bool multi = list_should_multiline(f, open_off, close_off, items, false);
    buf_puts(&f->out, open_str);
    if (!multi) {
        for (size_t i = 0u; i < items.count; ++i) {
            if (i > 0u) buf_puts(&f->out, ", ");
            fmt_node(f, items.data[i], indent);
        }
        buf_putc(&f->out, close_ch);
        return;
    }

    emit_trailing_inline_comment(f, open_off + 1u);
    buf_putc(&f->out, '\n');

    uint32_t item_indent = indent + 1u;
    uint32_t prev_end_line = line_of_offset(f, open_off);

    for (size_t i = 0u; i < items.count; ++i) {
        const SyntaxNode *item = items.data[i];
        uint32_t lc = emit_leading_comments(f, item->span.begin, item_indent, i > 0u);
        uint32_t item_begin_line = line_of_offset(f, item->span.begin);
        if (lc > 0u) {
            if (item_begin_line > lc + 1u) buf_putc(&f->out, '\n');
        } else if (i > 0u && item_begin_line > prev_end_line + 1u) {
            buf_putc(&f->out, '\n');
        }

        buf_indent(&f->out, item_indent);
        fmt_node(f, item, item_indent);
        if (i + 1u < items.count) {
            buf_putc(&f->out, ',');
        }
        emit_trailing_inline_comment(f, item->span.end);
        buf_putc(&f->out, '\n');
        prev_end_line = line_of_offset(f, item->span.end > 0u ? item->span.end - 1u : 0u);
    }

    (void)emit_leading_comments(f, close_off, item_indent, items.count > 0u);
    buf_indent(&f->out, indent);
    buf_putc(&f->out, close_ch);
}

static void fmt_annotation(FmtCtx *f, const SyntaxAnnotation *ann, uint32_t indent) {
    buf_putc(&f->out, '@');
    buf_put_sv(&f->out, ann->name->value);
    if (ann->has_argument_list) {
        size_t open_p = find_char_forward(f, ann->name->header.span.end, ann->header.span.end, '(');
        size_t close_p = ann->header.span.end - 1u;
        fmt_delimited_list(f, "(", ')', open_p, close_p, ann->arguments, indent);
    }
}

/* Format inline annotations preceding a member/parameter at `indent`.
 * Keeps all annotations on the same line separated by 1 space unless a comment lies between them. */
static void fmt_inline_annotations(
    FmtCtx *f,
    SyntaxNodeSlice anns,
    size_t next_token_off,
    uint32_t indent
) {
    if (anns.count == 0u) return;
    for (size_t i = 0u; i < anns.count; ++i) {
        const SyntaxAnnotation *ann = (const SyntaxAnnotation *)anns.data[i];
        if (i > 0u) {
            size_t prev_end = anns.data[i - 1u]->span.end;
            if (has_comment_in_range(f, prev_end, ann->header.span.begin)) {
                emit_trailing_inline_comment(f, prev_end);
                buf_putc(&f->out, '\n');
                (void)emit_leading_comments(f, ann->header.span.begin, indent, false);
                buf_indent(&f->out, indent);
            } else {
                buf_putc(&f->out, ' ');
            }
        }
        fmt_annotation(f, ann, indent);
    }
    size_t last_end = anns.data[anns.count - 1u]->span.end;
    if (has_comment_in_range(f, last_end, next_token_off)) {
        emit_trailing_inline_comment(f, last_end);
        buf_putc(&f->out, '\n');
        (void)emit_leading_comments(f, next_token_off, indent, false);
        buf_indent(&f->out, indent);
    } else {
        buf_putc(&f->out, ' ');
    }
}

/* Format top-level declaration annotations: all annotations share one line separated by
 * a single space, followed by a newline before the declaration keyword. */
static void fmt_decl_annotations(
    FmtCtx *f,
    SyntaxNodeSlice anns,
    size_t next_token_off
) {
    if (anns.count == 0u) return;
    for (size_t i = 0u; i < anns.count; ++i) {
        const SyntaxAnnotation *ann = (const SyntaxAnnotation *)anns.data[i];
        if (i > 0u) {
            size_t prev_end = anns.data[i - 1u]->span.end;
            if (has_comment_in_range(f, prev_end, ann->header.span.begin)) {
                emit_trailing_inline_comment(f, prev_end);
                buf_putc(&f->out, '\n');
                (void)emit_leading_comments(f, ann->header.span.begin, 0u, false);
            } else {
                buf_putc(&f->out, ' ');
            }
        }
        fmt_annotation(f, ann, 0u);
    }
    size_t last_end = anns.data[anns.count - 1u]->span.end;
    emit_trailing_inline_comment(f, last_end);
    buf_putc(&f->out, '\n');
    (void)emit_leading_comments(f, next_token_off, 0u, false);
}

static void fmt_named(FmtCtx *f, const SyntaxNamed *named, uint32_t indent) {
    for (size_t i = 0u; i < named->segments.count; ++i) {
        if (i > 0u) buf_puts(&f->out, "::");
        const SyntaxNameSegment *seg = (const SyntaxNameSegment *)named->segments.data[i];
        buf_put_sv(&f->out, seg->identifier->value);
        if (seg->generic_arguments.count > 0u) {
            size_t open_br = find_char_forward(f, seg->identifier->header.span.end, seg->header.span.end, '[');
            size_t close_br = seg->header.span.end - 1u;
            fmt_delimited_list(f, "$[", ']', open_br, close_br, seg->generic_arguments, indent);
        }
    }
}

static void fmt_associated(FmtCtx *f, const SyntaxAssociated *assoc) {
    buf_put_sv(&f->out, assoc->type_name->value);
    if (assoc->generic_names.count > 0u) {
        buf_puts(&f->out, "$[");
        for (size_t i = 0u; i < assoc->generic_names.count; ++i) {
            if (i > 0u) buf_puts(&f->out, ", ");
            const SyntaxIdentifier *id = (const SyntaxIdentifier *)assoc->generic_names.data[i];
            buf_put_sv(&f->out, id->value);
        }
        buf_putc(&f->out, ']');
    }
}

static void fmt_return_tail(
    FmtCtx *f,
    const SyntaxIdentifier *call_conv,
    SyntaxReturnKind ret_kind,
    const SyntaxNode *ret_type,
    uint32_t indent
) {
    if (call_conv != NULL) {
        buf_putc(&f->out, ' ');
        buf_put_sv(&f->out, call_conv->value);
    }
    if (ret_kind == SYNTAX_RETURN_TYPE && ret_type != NULL) {
        buf_puts(&f->out, ": ");
        fmt_node(f, ret_type, indent);
    } else if (ret_kind == SYNTAX_RETURN_NEVER) {
        buf_puts(&f->out, ": never");
    }
}

static void fmt_require_clause(FmtCtx *f, const SyntaxNode *req, uint32_t indent) {
    if (req->kind == SYNTAX_KIND_STATIC_REQUIRE) {
        const SyntaxStaticRequire *sr = (const SyntaxStaticRequire *)req;
        buf_puts(&f->out, "require (");
        fmt_expr(f, sr->condition, indent, indent + 1u, false);
        buf_putc(&f->out, ')');
    } else if (req->kind == SYNTAX_KIND_CAPABILITY_REQUIRE) {
        const SyntaxCapabilityRequire *cr = (const SyntaxCapabilityRequire *)req;
        buf_puts(&f->out, "require ");
        buf_put_sv(&f->out, cr->type_name->value);
        buf_puts(&f->out, "::");
        buf_put_sv(&f->out, cr->function_name->value);
        size_t open_p = find_char_forward(f, cr->function_name->header.span.end, cr->header.span.end, '(');
        size_t after_last = (cr->parameter_types.count > 0u)
                                ? cr->parameter_types.data[cr->parameter_types.count - 1u]->span.end
                                : (open_p + 1u);
        size_t close_p = find_char_forward(f, after_last, cr->header.span.end, ')');
        fmt_delimited_list(f, "(", ')', open_p, close_p, cr->parameter_types, indent);
        fmt_return_tail(f, cr->calling_convention, cr->return_kind, cr->return_type, indent);
    }
}

/* ========================================================================= */
/* Types & Aux nodes                                                         */
/* ========================================================================= */
static void fmt_type(FmtCtx *f, const SyntaxNode *node, uint32_t indent) {
    switch (node->kind) {
    case SYNTAX_KIND_NAMED:
        fmt_named(f, (const SyntaxNamed *)node, indent);
        break;

    case SYNTAX_KIND_REFERENCE_TYPE: {
        const SyntaxReferenceType *rt = (const SyntaxReferenceType *)node;
        buf_putc(&f->out, '&');
        switch (rt->modifier) {
        case SYNTAX_REFERENCE_MODIFIER_READONLY:
            buf_puts(&f->out, "readonly ");
            break;
        case SYNTAX_REFERENCE_MODIFIER_WRITEONLY:
            buf_puts(&f->out, "writeonly ");
            break;
        case SYNTAX_REFERENCE_MODIFIER_NOACCESS:
            buf_puts(&f->out, "noaccess ");
            break;
        case SYNTAX_REFERENCE_MODIFIER_READWRITE:
        default:
            /* Separate consecutive '&' (both &T and &func start with '&') so lexer never sees '&&' */
            if (rt->referenced_type->kind == SYNTAX_KIND_REFERENCE_TYPE ||
                rt->referenced_type->kind == SYNTAX_KIND_FUNC_TYPE) {
                buf_putc(&f->out, ' ');
            }
            break;
        }
        fmt_type(f, rt->referenced_type, indent);
        break;
    }

    case SYNTAX_KIND_ARRAY_TYPE: {
        const SyntaxArrayType *at = (const SyntaxArrayType *)node;
        buf_putc(&f->out, '[');
        fmt_expr(f, at->length, indent, indent + 1u, false);
        buf_putc(&f->out, ']');
        fmt_type(f, at->element_type, indent);
        break;
    }

    case SYNTAX_KIND_FUNC_TYPE: {
        const SyntaxFuncType *ft = (const SyntaxFuncType *)node;
        buf_puts(&f->out, "&func");
        size_t open_p = find_char_forward(f, ft->header.span.begin, ft->header.span.end, '(');
        size_t after_last = (ft->parameter_types.count > 0u)
                                ? ft->parameter_types.data[ft->parameter_types.count - 1u]->span.end
                                : (open_p + 1u);
        size_t close_p = find_char_forward(f, after_last, ft->header.span.end, ')');
        fmt_delimited_list(f, "(", ')', open_p, close_p, ft->parameter_types, indent);
        fmt_return_tail(f, ft->calling_convention, ft->return_kind, ft->return_type, indent);
        break;
    }

    default:
        break;
    }
}

/* ========================================================================= */
/* Expressions                                                               */
/* ========================================================================= */
static bool binary_chain_has_break(const FmtCtx *f, const SyntaxBinaryExpr *bin) {
    if (gap_has_newline_or_comment(f, bin->left->span.end, bin->right->span.begin)) {
        return true;
    }
    if (bin->left->kind == SYNTAX_KIND_BINARY_EXPR) {
        const SyntaxBinaryExpr *lb = (const SyntaxBinaryExpr *)bin->left;
        if (lb->op == bin->op) {
            return binary_chain_has_break(f, lb);
        }
    }
    return false;
}

static void fmt_composite_literal(FmtCtx *f, const SyntaxCompositeLiteralExpr *lit, uint32_t indent) {
    fmt_node(f, lit->type, indent);
    size_t open_b = find_char_forward(f, lit->type->span.end, lit->header.span.end, '{');
    size_t close_b = lit->header.span.end - 1u;

    if (lit->elements.count == 0u && !has_comment_in_range(f, open_b + 1u, close_b)) {
        buf_puts(&f->out, "{}");
        return;
    }

    bool multi = list_should_multiline(f, open_b, close_b, lit->elements, true);
    if (!multi) {
        /* Style A: Type{ elem1, elem2 } */
        buf_puts(&f->out, "{ ");
        for (size_t i = 0u; i < lit->elements.count; ++i) {
            if (i > 0u) buf_puts(&f->out, ", ");
            fmt_node(f, lit->elements.data[i], indent);
        }
        buf_puts(&f->out, " }");
        return;
    }

    buf_putc(&f->out, '{');
    emit_trailing_inline_comment(f, open_b + 1u);
    buf_putc(&f->out, '\n');

    uint32_t elem_indent = indent + 1u;
    uint32_t prev_end_line = line_of_offset(f, open_b);

    for (size_t i = 0u; i < lit->elements.count; ++i) {
        const SyntaxNode *elem = lit->elements.data[i];
        uint32_t lc = emit_leading_comments(f, elem->span.begin, elem_indent, i > 0u);
        uint32_t elem_begin_line = line_of_offset(f, elem->span.begin);
        if (lc > 0u) {
            if (elem_begin_line > lc + 1u) buf_putc(&f->out, '\n');
        } else if (i > 0u && elem_begin_line > prev_end_line + 1u) {
            buf_putc(&f->out, '\n');
        }

        buf_indent(&f->out, elem_indent);
        fmt_node(f, elem, elem_indent);
        buf_putc(&f->out, ',');
        emit_trailing_inline_comment(f, elem->span.end);
        buf_putc(&f->out, '\n');
        prev_end_line = line_of_offset(f, elem->span.end > 0u ? elem->span.end - 1u : 0u);
    }

    (void)emit_leading_comments(f, close_b, elem_indent, lit->elements.count > 0u);
    buf_indent(&f->out, indent);
    buf_putc(&f->out, '}');
}

static void fmt_expr(FmtCtx *f, const SyntaxNode *node, uint32_t indent, uint32_t bin_chain_indent, bool in_bin_chain) {
    switch (node->kind) {
    case SYNTAX_KIND_INTEGER_LITERAL_EXPR:
        buf_put_sv(&f->out, ((const SyntaxIntegerLiteralExpr *)node)->raw_value);
        break;
    case SYNTAX_KIND_FLOAT_LITERAL_EXPR:
        buf_put_sv(&f->out, ((const SyntaxFloatLiteralExpr *)node)->raw_value);
        break;
    case SYNTAX_KIND_RUNE_LITERAL_EXPR:
        buf_put_sv(&f->out, ((const SyntaxRuneLiteralExpr *)node)->raw_value);
        break;
    case SYNTAX_KIND_STRING_LITERAL_EXPR:
        buf_put_sv(&f->out, ((const SyntaxStringLiteralExpr *)node)->raw_value);
        break;
    case SYNTAX_KIND_NAMED:
        fmt_named(f, (const SyntaxNamed *)node, indent);
        break;

    case SYNTAX_KIND_COMPOSITE_LITERAL_EXPR:
        fmt_composite_literal(f, (const SyntaxCompositeLiteralExpr *)node, indent);
        break;

    case SYNTAX_KIND_BUILTIN_EXPR: {
        const SyntaxBuiltinExpr *bi = (const SyntaxBuiltinExpr *)node;
        buf_putc(&f->out, '@');
        buf_put_sv(&f->out, bi->name->value);
        size_t open_p = find_char_forward(f, bi->name->header.span.end, bi->header.span.end, '(');
        size_t close_p = bi->header.span.end - 1u;
        fmt_delimited_list(f, "(", ')', open_p, close_p, bi->arguments, indent);
        break;
    }

    case SYNTAX_KIND_PARENTHESIZED_EXPR: {
        const SyntaxParenthesizedExpr *pe = (const SyntaxParenthesizedExpr *)node;
        size_t open_p = pe->header.span.begin;
        size_t close_p = pe->header.span.end - 1u;
        bool multi = gap_has_newline_or_comment(f, open_p + 1u, pe->expression->span.begin) ||
                     gap_has_newline_or_comment(f, pe->expression->span.end, close_p);
        if (!multi) {
            buf_putc(&f->out, '(');
            fmt_expr(f, pe->expression, indent, indent + 1u, false);
            buf_putc(&f->out, ')');
        } else {
            buf_putc(&f->out, '(');
            emit_trailing_inline_comment(f, open_p + 1u);
            buf_putc(&f->out, '\n');
            uint32_t inner_indent = indent + 1u;
            (void)emit_leading_comments(f, pe->expression->span.begin, inner_indent, false);
            buf_indent(&f->out, inner_indent);
            fmt_expr(f, pe->expression, inner_indent, inner_indent + 1u, false);
            emit_trailing_inline_comment(f, pe->expression->span.end);
            buf_putc(&f->out, '\n');
            (void)emit_leading_comments(f, close_p, inner_indent, true);
            buf_indent(&f->out, indent);
            buf_putc(&f->out, ')');
        }
        break;
    }

    case SYNTAX_KIND_UNARY_EXPR: {
        const SyntaxUnaryExpr *ue = (const SyntaxUnaryExpr *)node;
        buf_puts(&f->out, unary_op_str(ue->op));
        fmt_expr(f, ue->operand, indent, indent + 1u, false);
        break;
    }

    case SYNTAX_KIND_BINARY_EXPR: {
        const SyntaxBinaryExpr *be = (const SyntaxBinaryExpr *)node;
        uint32_t cont_indent = in_bin_chain ? bin_chain_indent : (indent + 1u);
        bool left_same_op = (be->left->kind == SYNTAX_KIND_BINARY_EXPR &&
                             ((const SyntaxBinaryExpr *)be->left)->op == be->op);
        bool chain_broken = in_bin_chain || binary_chain_has_break(f, be);
        bool here_broken = gap_has_newline_or_comment(f, be->left->span.end, be->right->span.begin);

        fmt_expr(f, be->left, indent, cont_indent, left_same_op && chain_broken);

        if (here_broken) {
            emit_trailing_inline_comment(f, be->left->span.end);
            buf_putc(&f->out, '\n');
            (void)emit_leading_comments(f, be->right->span.begin, cont_indent, false);
            buf_indent(&f->out, cont_indent);
            buf_puts(&f->out, binary_op_str(be->op));
            buf_putc(&f->out, ' ');
            fmt_expr(f, be->right, cont_indent, cont_indent + 1u, false);
        } else {
            buf_putc(&f->out, ' ');
            buf_puts(&f->out, binary_op_str(be->op));
            buf_putc(&f->out, ' ');
            fmt_expr(f, be->right, indent, cont_indent, false);
        }
        break;
    }

    case SYNTAX_KIND_IS_EXPR: {
        const SyntaxIsExpr *ie = (const SyntaxIsExpr *)node;
        fmt_expr(f, ie->expression, indent, bin_chain_indent, false);
        buf_puts(&f->out, " is ");
        fmt_named(f, ie->target, indent);
        break;
    }

    case SYNTAX_KIND_AS_EXPR: {
        const SyntaxAsExpr *ae = (const SyntaxAsExpr *)node;
        fmt_expr(f, ae->expression, indent, bin_chain_indent, false);
        buf_puts(&f->out, " as ");
        fmt_named(f, ae->target, indent);
        break;
    }

    case SYNTAX_KIND_DOT_EXPR: {
        const SyntaxDotExpr *de = (const SyntaxDotExpr *)node;
        fmt_expr(f, de->expression, indent, bin_chain_indent, false);
        if (gap_has_newline_or_comment(f, de->expression->span.end, de->member->header.span.begin)) {
            uint32_t cont_indent = indent + 1u;
            emit_trailing_inline_comment(f, de->expression->span.end);
            buf_putc(&f->out, '\n');
            (void)emit_leading_comments(f, de->member->header.span.begin, cont_indent, false);
            buf_indent(&f->out, cont_indent);
        }
        buf_putc(&f->out, '.');
        buf_put_sv(&f->out, de->member->value);
        break;
    }

    case SYNTAX_KIND_INDEX_EXPR: {
        const SyntaxIndexExpr *ix = (const SyntaxIndexExpr *)node;
        fmt_expr(f, ix->expression, indent, bin_chain_indent, false);
        buf_putc(&f->out, '[');
        fmt_expr(f, ix->index, indent, indent + 1u, false);
        buf_putc(&f->out, ']');
        break;
    }

    case SYNTAX_KIND_CALL_EXPR: {
        const SyntaxCallExpr *ce = (const SyntaxCallExpr *)node;
        fmt_expr(f, ce->callee, indent, bin_chain_indent, false);
        size_t open_p = ce->op_span.begin;
        size_t close_p = ce->header.span.end - 1u;
        fmt_delimited_list(f, "(", ')', open_p, close_p, ce->arguments, indent);
        break;
    }

    default:
        break;
    }
}

/* ========================================================================= */
/* Statements & blocks                                                       */
/* ========================================================================= */
static void fmt_block(FmtCtx *f, const SyntaxBlockStmt *blk, uint32_t indent) {
    size_t open_b = blk->header.span.begin;
    size_t close_b = blk->header.span.end - 1u;

    if (blk->statements.count == 0u && !has_comment_in_range(f, open_b + 1u, close_b)) {
        buf_puts(&f->out, "{}");
        return;
    }

    buf_putc(&f->out, '{');
    emit_trailing_inline_comment(f, open_b + 1u);
    buf_putc(&f->out, '\n');

    uint32_t inner_indent = indent + 1u;
    uint32_t prev_end_line = line_of_offset(f, open_b);

    for (size_t i = 0u; i < blk->statements.count; ++i) {
        const SyntaxNode *st = blk->statements.data[i];
        uint32_t lc = emit_leading_comments(f, st->span.begin, inner_indent, i > 0u);
        uint32_t st_begin_line = line_of_offset(f, st->span.begin);
        if (lc > 0u) {
            if (st_begin_line > lc + 1u) buf_putc(&f->out, '\n');
        } else if (i > 0u && st_begin_line > prev_end_line + 1u) {
            buf_putc(&f->out, '\n');
        }

        buf_indent(&f->out, inner_indent);
        fmt_stmt(f, st, inner_indent);
        emit_trailing_inline_comment(f, st->span.end);
        buf_putc(&f->out, '\n');
        prev_end_line = line_of_offset(f, st->span.end > 0u ? st->span.end - 1u : 0u);
    }

    (void)emit_leading_comments(f, close_b, inner_indent, blk->statements.count > 0u);
    buf_indent(&f->out, indent);
    buf_putc(&f->out, '}');
}

static void fmt_stmt(FmtCtx *f, const SyntaxNode *node, uint32_t indent) {
    switch (node->kind) {
    case SYNTAX_KIND_BLOCK_STMT:
        fmt_block(f, (const SyntaxBlockStmt *)node, indent);
        break;

    case SYNTAX_KIND_LET_STMT: {
        const SyntaxLetStmt *ls = (const SyntaxLetStmt *)node;
        buf_puts(&f->out, "let ");
        buf_put_sv(&f->out, ls->name->value);
        if (ls->type != NULL) {
            buf_puts(&f->out, ": ");
            fmt_type(f, ls->type, indent);
        }
        buf_puts(&f->out, " = ");
        fmt_expr(f, ls->initializer, indent, indent + 1u, false);
        buf_putc(&f->out, ';');
        break;
    }

    case SYNTAX_KIND_SET_STMT: {
        const SyntaxSetStmt *ss = (const SyntaxSetStmt *)node;
        buf_puts(&f->out, "set ");
        fmt_expr(f, ss->lhs, indent, indent + 1u, false);
        buf_puts(&f->out, " = ");
        fmt_expr(f, ss->rhs, indent, indent + 1u, false);
        buf_putc(&f->out, ';');
        break;
    }

    case SYNTAX_KIND_IF_STMT: {
        const SyntaxIfStmt *is = (const SyntaxIfStmt *)node;
        buf_puts(&f->out, "if (");
        fmt_expr(f, is->condition, indent, indent + 1u, false);
        buf_puts(&f->out, ") ");
        fmt_block(f, is->then_branch, indent);
        if (is->else_branch != NULL) {
            size_t then_end = is->then_branch->header.span.end;
            size_t else_begin = is->else_branch->span.begin;
            if (has_comment_in_range(f, then_end, else_begin)) {
                emit_trailing_inline_comment(f, then_end);
                buf_putc(&f->out, '\n');
                (void)emit_leading_comments(f, else_begin, indent, false);
                buf_indent(&f->out, indent);
                buf_puts(&f->out, "else ");
            } else {
                buf_puts(&f->out, " else ");
            }
            if (is->else_branch->kind == SYNTAX_KIND_IF_STMT) {
                fmt_stmt(f, is->else_branch, indent);
            } else {
                fmt_block(f, (const SyntaxBlockStmt *)is->else_branch, indent);
            }
        }
        break;
    }

    case SYNTAX_KIND_WHILE_STMT: {
        const SyntaxWhileStmt *ws = (const SyntaxWhileStmt *)node;
        buf_puts(&f->out, "while (");
        fmt_expr(f, ws->condition, indent, indent + 1u, false);
        buf_puts(&f->out, ") ");
        fmt_block(f, ws->body, indent);
        break;
    }

    case SYNTAX_KIND_DEFER_STMT: {
        const SyntaxDeferStmt *ds = (const SyntaxDeferStmt *)node;
        buf_puts(&f->out, "defer ");
        fmt_stmt(f, ds->statement, indent);
        break;
    }

    case SYNTAX_KIND_BREAK_STMT:
        buf_puts(&f->out, "break;");
        break;

    case SYNTAX_KIND_CONTINUE_STMT:
        buf_puts(&f->out, "continue;");
        break;

    case SYNTAX_KIND_RETURN_STMT: {
        const SyntaxReturnStmt *rs = (const SyntaxReturnStmt *)node;
        if (rs->value != NULL) {
            buf_puts(&f->out, "return ");
            fmt_expr(f, rs->value, indent, indent + 1u, false);
            buf_putc(&f->out, ';');
        } else {
            buf_puts(&f->out, "return;");
        }
        break;
    }

    case SYNTAX_KIND_EXPR_STMT: {
        const SyntaxExprStmt *es = (const SyntaxExprStmt *)node;
        fmt_expr(f, es->expression, indent, indent + 1u, false);
        buf_putc(&f->out, ';');
        break;
    }

    default:
        break;
    }
}

/* ========================================================================= */
/* Top-level declarations                                                    */
/* ========================================================================= */
static void fmt_member_body(
    FmtCtx *f,
    size_t open_b,
    size_t close_b,
    SyntaxNodeSlice members,
    bool has_requires
) {
    if (members.count == 0u && !has_comment_in_range(f, open_b + 1u, close_b)) {
        if (has_requires) {
            buf_puts(&f->out, "\n{}");
        } else {
            buf_puts(&f->out, " {}");
        }
        return;
    }

    if (has_requires) {
        buf_puts(&f->out, "\n{");
    } else {
        buf_puts(&f->out, " {");
    }
    emit_trailing_inline_comment(f, open_b + 1u);
    buf_putc(&f->out, '\n');

    uint32_t prev_end_line = line_of_offset(f, open_b);
    for (size_t i = 0u; i < members.count; ++i) {
        const SyntaxNode *m = members.data[i];
        uint32_t lc = emit_leading_comments(f, m->span.begin, 1u, i > 0u);
        uint32_t m_begin_line = line_of_offset(f, m->span.begin);
        if (lc > 0u) {
            if (m_begin_line > lc + 1u) buf_putc(&f->out, '\n');
        } else if (i > 0u && m_begin_line > prev_end_line + 1u) {
            buf_putc(&f->out, '\n');
        }

        buf_indent(&f->out, 1u);
        fmt_node(f, m, 1u);
        buf_putc(&f->out, ',');
        emit_trailing_inline_comment(f, m->span.end);
        buf_putc(&f->out, '\n');
        prev_end_line = line_of_offset(f, m->span.end > 0u ? m->span.end - 1u : 0u);
    }

    (void)emit_leading_comments(f, close_b, 1u, members.count > 0u);
    buf_putc(&f->out, '}');
}

static void fmt_require_list(FmtCtx *f, SyntaxNodeSlice reqs, size_t prev_end_off) {
    uint32_t prev_end = (uint32_t)prev_end_off;
    (void)prev_end;
    size_t cursor_end = prev_end_off;
    for (size_t i = 0u; i < reqs.count; ++i) {
        const SyntaxNode *req = reqs.data[i];
        emit_trailing_inline_comment(f, cursor_end);
        buf_putc(&f->out, '\n');
        (void)emit_leading_comments(f, req->span.begin, 1u, false);
        buf_indent(&f->out, 1u);
        fmt_require_clause(f, req, 1u);
        cursor_end = req->span.end;
    }
}

static void fmt_decl(FmtCtx *f, const SyntaxNode *node) {
    switch (node->kind) {
    case SYNTAX_KIND_STRUCT_DECL:
    case SYNTAX_KIND_UNION_DECL: {
        bool is_struct = (node->kind == SYNTAX_KIND_STRUCT_DECL);
        const SyntaxStructDecl *sd = (const SyntaxStructDecl *)node;
        /* SyntaxUnionDecl has identical layout to SyntaxStructDecl, access fields explicitly for clarity */
        SyntaxNodeSlice anns = is_struct ? sd->annotations : ((const SyntaxUnionDecl *)node)->annotations;
        const SyntaxIdentifier *name = is_struct ? sd->name : ((const SyntaxUnionDecl *)node)->name;
        SyntaxNodeSlice gparams = is_struct ? sd->generic_parameters : ((const SyntaxUnionDecl *)node)->generic_parameters;
        SyntaxNodeSlice reqs = is_struct ? sd->require_clauses : ((const SyntaxUnionDecl *)node)->require_clauses;
        SyntaxNodeSlice fields = is_struct ? sd->fields : ((const SyntaxUnionDecl *)node)->fields;
        bool has_body = is_struct ? sd->has_body : ((const SyntaxUnionDecl *)node)->has_body;

        size_t kw_off = (anns.count > 0u)
                            ? find_char_forward(f, anns.data[anns.count - 1u]->span.end, name->header.span.begin, is_struct ? 's' : 'u')
                            : node->span.begin;
        fmt_decl_annotations(f, anns, kw_off);
        buf_puts(&f->out, is_struct ? "struct " : "union ");
        buf_put_sv(&f->out, name->value);

        size_t after_hdr = name->header.span.end;
        if (gparams.count > 0u) {
            size_t open_br = find_char_forward(f, name->header.span.end, gparams.data[0]->span.begin, '[');
            size_t close_br = find_char_forward(f, gparams.data[gparams.count - 1u]->span.end, node->span.end, ']');
            fmt_delimited_list(f, "$[", ']', open_br, close_br, gparams, 0u);
            after_hdr = close_br + 1u;
        }
        if (reqs.count > 0u) {
            fmt_require_list(f, reqs, after_hdr);
            after_hdr = reqs.data[reqs.count - 1u]->span.end;
        }
        if (!has_body) {
            buf_putc(&f->out, ';');
        } else {
            size_t open_b = find_char_forward(f, after_hdr, node->span.end, '{');
            size_t close_b = node->span.end - 1u;
            fmt_member_body(f, open_b, close_b, fields, reqs.count > 0u);
        }
        break;
    }

    case SYNTAX_KIND_VARIANT_DECL: {
        const SyntaxVariantDecl *vd = (const SyntaxVariantDecl *)node;
        size_t kw_off = (vd->annotations.count > 0u)
                            ? find_char_forward(f, vd->annotations.data[vd->annotations.count - 1u]->span.end, vd->name->header.span.begin, 'v')
                            : node->span.begin;
        fmt_decl_annotations(f, vd->annotations, kw_off);
        buf_puts(&f->out, "variant ");
        buf_put_sv(&f->out, vd->name->value);

        if (vd->generic_parameters.count > 0u) {
            size_t open_br = find_char_forward(f, vd->name->header.span.end, vd->generic_parameters.data[0]->span.begin, '[');
            size_t close_br = find_char_forward(f, vd->generic_parameters.data[vd->generic_parameters.count - 1u]->span.end, vd->tag_type->span.begin, ']');
            fmt_delimited_list(f, "$[", ']', open_br, close_br, vd->generic_parameters, 0u);
        }
        buf_puts(&f->out, ": ");
        fmt_type(f, vd->tag_type, 0u);

        size_t after_hdr = vd->tag_type->span.end;
        if (vd->require_clauses.count > 0u) {
            fmt_require_list(f, vd->require_clauses, after_hdr);
            after_hdr = vd->require_clauses.data[vd->require_clauses.count - 1u]->span.end;
        }
        if (!vd->has_body) {
            buf_putc(&f->out, ';');
        } else {
            size_t open_b = find_char_forward(f, after_hdr, node->span.end, '{');
            size_t close_b = node->span.end - 1u;
            fmt_member_body(f, open_b, close_b, vd->cases, vd->require_clauses.count > 0u);
        }
        break;
    }

    case SYNTAX_KIND_ENUM_DECL: {
        const SyntaxEnumDecl *ed = (const SyntaxEnumDecl *)node;
        size_t kw_off = (ed->annotations.count > 0u)
                            ? find_char_forward(f, ed->annotations.data[ed->annotations.count - 1u]->span.end, ed->name->header.span.begin, 'e')
                            : node->span.begin;
        fmt_decl_annotations(f, ed->annotations, kw_off);
        buf_puts(&f->out, "enum ");
        buf_put_sv(&f->out, ed->name->value);
        buf_puts(&f->out, ": ");
        fmt_type(f, ed->underlying_type, 0u);
        if (!ed->has_body) {
            buf_putc(&f->out, ';');
        } else {
            size_t open_b = find_char_forward(f, ed->underlying_type->span.end, node->span.end, '{');
            size_t close_b = node->span.end - 1u;
            fmt_member_body(f, open_b, close_b, ed->members, false);
        }
        break;
    }

    case SYNTAX_KIND_LET_DECL: {
        const SyntaxLetDecl *ld = (const SyntaxLetDecl *)node;
        size_t first_target = (ld->associated != NULL) ? ld->associated->header.span.begin : ld->name->header.span.begin;
        size_t kw_off = (ld->annotations.count > 0u)
                            ? find_char_forward(f, ld->annotations.data[ld->annotations.count - 1u]->span.end, first_target, 'l')
                            : node->span.begin;
        fmt_decl_annotations(f, ld->annotations, kw_off);
        buf_puts(&f->out, "let ");
        if (ld->associated != NULL) {
            fmt_associated(f, ld->associated);
            buf_puts(&f->out, "::");
        }
        buf_put_sv(&f->out, ld->name->value);
        buf_puts(&f->out, ": ");
        fmt_type(f, ld->type, 0u);
        if (ld->initializer != NULL) {
            buf_puts(&f->out, " = ");
            fmt_expr(f, ld->initializer, 0u, 1u, false);
        }
        buf_putc(&f->out, ';');
        break;
    }

    case SYNTAX_KIND_FUNC_DECL: {
        const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)node;
        size_t first_target = (fd->associated != NULL) ? fd->associated->header.span.begin : fd->name->header.span.begin;
        size_t kw_off = (fd->annotations.count > 0u)
                            ? find_char_forward(f, fd->annotations.data[fd->annotations.count - 1u]->span.end, first_target, 'f')
                            : node->span.begin;
        fmt_decl_annotations(f, fd->annotations, kw_off);
        buf_puts(&f->out, "func ");
        if (fd->associated != NULL) {
            fmt_associated(f, fd->associated);
            buf_puts(&f->out, "::");
        }
        buf_put_sv(&f->out, fd->name->value);

        size_t after_name = fd->name->header.span.end;
        if (fd->generic_parameters.count > 0u) {
            size_t open_br = find_char_forward(f, after_name, fd->generic_parameters.data[0]->span.begin, '[');
            size_t close_br = find_char_forward(
                f,
                fd->generic_parameters.data[fd->generic_parameters.count - 1u]->span.end,
                node->span.end,
                ']'
            );
            fmt_delimited_list(f, "$[", ']', open_br, close_br, fd->generic_parameters, 0u);
            after_name = close_br + 1u;
        }

        size_t params_limit = (fd->body != NULL) ? fd->body->header.span.begin : node->span.end;
        size_t open_p = find_char_forward(f, after_name, params_limit, '(');
        size_t after_last_param = (fd->parameters.count > 0u)
                                      ? fd->parameters.data[fd->parameters.count - 1u]->span.end
                                      : (open_p + 1u);
        size_t close_p = find_char_forward(f, after_last_param, params_limit, ')');
        fmt_delimited_list(f, "(", ')', open_p, close_p, fd->parameters, 0u);

        fmt_return_tail(f, fd->calling_convention, fd->return_kind, fd->return_type, 0u);

        size_t after_sig = close_p + 1u;
        if (fd->return_type != NULL) after_sig = fd->return_type->span.end;
        else if (fd->calling_convention != NULL) after_sig = fd->calling_convention->header.span.end;

        if (fd->require_clauses.count > 0u) {
            fmt_require_list(f, fd->require_clauses, after_sig);
            after_sig = fd->require_clauses.data[fd->require_clauses.count - 1u]->span.end;
        }

        if (fd->body == NULL) {
            buf_putc(&f->out, ';');
        } else {
            if (fd->require_clauses.count > 0u) {
                emit_trailing_inline_comment(f, after_sig);
                buf_putc(&f->out, '\n');
                (void)emit_leading_comments(f, fd->body->header.span.begin, 0u, false);
            } else {
                buf_putc(&f->out, ' ');
            }
            fmt_block(f, fd->body, 0u);
        }
        break;
    }

    default:
        break;
    }
}

/* Dispatch helper for nodes that appear inside generic lists / member lists */
static void fmt_node(FmtCtx *f, const SyntaxNode *node, uint32_t indent) {
    switch (node->kind) {
    case SYNTAX_KIND_GENERIC_PARAMETER: {
        const SyntaxGenericParameter *gp = (const SyntaxGenericParameter *)node;
        fmt_inline_annotations(f, gp->annotations, gp->name->header.span.begin, indent);
        buf_put_sv(&f->out, gp->name->value);
        if (gp->type != NULL) {
            buf_puts(&f->out, ": ");
            fmt_type(f, gp->type, indent);
        }
        break;
    }

    case SYNTAX_KIND_CALL_PARAMETER: {
        const SyntaxCallParameter *cp = (const SyntaxCallParameter *)node;
        fmt_inline_annotations(f, cp->annotations, cp->name->header.span.begin, indent);
        buf_put_sv(&f->out, cp->name->value);
        buf_puts(&f->out, ": ");
        fmt_type(f, cp->type, indent);
        break;
    }

    case SYNTAX_KIND_FIELD: {
        const SyntaxField *fl = (const SyntaxField *)node;
        fmt_inline_annotations(f, fl->annotations, fl->name->header.span.begin, indent);
        buf_put_sv(&f->out, fl->name->value);
        buf_puts(&f->out, ": ");
        fmt_type(f, fl->type, indent);
        break;
    }

    case SYNTAX_KIND_VARIANT_CASE: {
        const SyntaxVariantCase *vc = (const SyntaxVariantCase *)node;
        fmt_inline_annotations(f, vc->annotations, vc->name->header.span.begin, indent);
        buf_put_sv(&f->out, vc->name->value);
        if (vc->payload_type != NULL) {
            buf_puts(&f->out, ": ");
            fmt_type(f, vc->payload_type, indent);
        }
        break;
    }

    case SYNTAX_KIND_ENUM_MEMBER: {
        const SyntaxEnumMember *em = (const SyntaxEnumMember *)node;
        fmt_inline_annotations(f, em->annotations, em->name->header.span.begin, indent);
        buf_put_sv(&f->out, em->name->value);
        if (em->value != NULL) {
            buf_puts(&f->out, " = ");
            fmt_expr(f, em->value, indent, indent + 1u, false);
        }
        break;
    }

    case SYNTAX_KIND_NAMED_ELEMENT: {
        const SyntaxNamedElement *ne = (const SyntaxNamedElement *)node;
        buf_put_sv(&f->out, ne->name->value);
        buf_puts(&f->out, " = ");
        fmt_expr(f, ne->value, indent, indent + 1u, false);
        break;
    }

    case SYNTAX_KIND_REFERENCE_TYPE:
    case SYNTAX_KIND_ARRAY_TYPE:
    case SYNTAX_KIND_FUNC_TYPE:
        fmt_type(f, node, indent);
        break;

    default:
        fmt_expr(f, node, indent, indent + 1u, false);
        break;
    }
}

static bool decl_has_body(const SyntaxNode *d) {
    switch (d->kind) {
    case SYNTAX_KIND_STRUCT_DECL: return ((const SyntaxStructDecl *)d)->has_body;
    case SYNTAX_KIND_UNION_DECL: return ((const SyntaxUnionDecl *)d)->has_body;
    case SYNTAX_KIND_VARIANT_DECL: return ((const SyntaxVariantDecl *)d)->has_body;
    case SYNTAX_KIND_ENUM_DECL: return ((const SyntaxEnumDecl *)d)->has_body;
    case SYNTAX_KIND_FUNC_DECL: return ((const SyntaxFuncDecl *)d)->body != NULL;
    case SYNTAX_KIND_LET_DECL:
    default:
        return false;
    }
}

static bool has_parse_error(DiagnosticSlice diags) {
    for (size_t i = 0u; i < diags.count; ++i) {
        if (diags.data[i].severity == DIAGNOSTIC_SEVERITY_ERROR) return true;
    }
    return false;
}

/* ========================================================================= */
/* Public entry point                                                        */
/* ========================================================================= */
FmtResult ae_fmt_source(const Source *source, Arena *result_arena) {
    if (source == NULL || result_arena == NULL) {
        abort();
    }

    FmtResult res;
    memset(&res, 0, sizeof(res));

    Arena *scratch = ae_arena_create();
    SyntaxParseResult pr = ae_syntax_parse(source, scratch);
    if (pr.program == NULL || has_parse_error(pr.diagnostics)) {
        if (pr.diagnostics.count > 0u) {
            Diagnostic *dcopy = (Diagnostic *)ae_arena_calloc(result_arena, pr.diagnostics.count, sizeof(Diagnostic));
            for (size_t i = 0u; i < pr.diagnostics.count; ++i) {
                dcopy[i] = pr.diagnostics.data[i];
                if (dcopy[i].message.length > 0u && dcopy[i].message.data != NULL) {
                    char *m = ae_arena_strndup(result_arena, (const char *)dcopy[i].message.data, dcopy[i].message.length);
                    dcopy[i].message = (StringView){(const uint8_t *)m, dcopy[i].message.length};
                }
            }
            res.diagnostics = ae_diagnostic_slice_make(dcopy, pr.diagnostics.count);
        }
        ae_arena_destroy(scratch);
        return res;
    }

    FmtCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.src = source->content.data;
    ctx.src_len = source->content.length;
    ctx.scratch = scratch;
    scan_lines_and_comments(&ctx);

    const SyntaxProgram *prog = pr.program;
    uint32_t prev_end_line = 0u;
    bool prev_had_body = false;

    for (size_t i = 0u; i < prog->declarations.count; ++i) {
        const SyntaxNode *decl = prog->declarations.data[i];
        bool cur_has_body = decl_has_body(decl);

        /* Determine whether a mandatory blank line separates previous decl and this decl/its comments */
        bool need_blank = (i > 0u) && (prev_had_body || cur_has_body);

        /* Check if there are leading comments before `decl` */
        bool has_lead_cm = (ctx.comment_idx < ctx.comment_count &&
                            ctx.comments[ctx.comment_idx].begin < decl->span.begin);

        if (has_lead_cm) {
            if (need_blank && !ctx.comments[ctx.comment_idx].blank_before && ctx.out.len > 0u) {
                buf_putc(&ctx.out, '\n');
            }
            uint32_t last_cm_line = emit_leading_comments(&ctx, decl->span.begin, 0u, i > 0u);
            uint32_t decl_begin_line = line_of_offset(&ctx, decl->span.begin);
            if (decl_begin_line > last_cm_line + 1u) {
                buf_putc(&ctx.out, '\n');
            }
        } else if (i > 0u) {
            uint32_t decl_begin_line = line_of_offset(&ctx, decl->span.begin);
            if (need_blank || decl_begin_line > prev_end_line + 1u) {
                buf_putc(&ctx.out, '\n');
            }
        }

        fmt_decl(&ctx, decl);
        emit_trailing_inline_comment(&ctx, decl->span.end);
        buf_putc(&ctx.out, '\n');
        prev_end_line = line_of_offset(&ctx, decl->span.end > 0u ? decl->span.end - 1u : 0u);
        prev_had_body = cur_has_body;
    }

    /* Emit any trailing comments at EOF */
    if (ctx.comment_idx < ctx.comment_count) {
        bool allow_blank = (ctx.out.len > 0u);
        if (allow_blank && prev_had_body && !ctx.comments[ctx.comment_idx].blank_before) {
            buf_putc(&ctx.out, '\n');
        }
        (void)emit_leading_comments(&ctx, ctx.src_len + 1u, 0u, allow_blank);
    }

    if (ctx.out.len > 0u) {
        char *copy = ae_arena_strndup(result_arena, ctx.out.data, ctx.out.len);
        res.formatted = (StringView){(const uint8_t *)copy, ctx.out.len};
    } else {
        res.formatted = (StringView){NULL, 0u};
    }
    res.ok = true;
    res.changed = !ae_string_view_equal(source->content, res.formatted);

    ae_free(ctx.out.data);
    ae_free(ctx.line_starts);
    ae_free(ctx.comments);
    ae_arena_destroy(scratch);
    return res;
}

/* ========================================================================= */
/* Documentation signature formatter                                         */
/* ========================================================================= */
static bool slice_has_annotation(SyntaxNodeSlice anns, const char *name) {
    StringView target = ae_string_view_from_cstr(name);
    for (size_t i = 0u; i < anns.count; ++i) {
        const SyntaxAnnotation *ann = (const SyntaxAnnotation *)anns.data[i];
        if (ae_string_view_equal(ann->name->value, target)) {
            return true;
        }
    }
    return false;
}

static bool expr_is_public_doc_initializer(const SyntaxNode *expr) {
    if (expr == NULL) return false;
    switch (expr->kind) {
    case SYNTAX_KIND_INTEGER_LITERAL_EXPR:
    case SYNTAX_KIND_FLOAT_LITERAL_EXPR:
    case SYNTAX_KIND_RUNE_LITERAL_EXPR:
    case SYNTAX_KIND_STRING_LITERAL_EXPR:
    case SYNTAX_KIND_NAMED:
    case SYNTAX_KIND_REFERENCE_TYPE:
    case SYNTAX_KIND_ARRAY_TYPE:
    case SYNTAX_KIND_FUNC_TYPE:
        return true;

    case SYNTAX_KIND_UNARY_EXPR:
        return expr_is_public_doc_initializer(((const SyntaxUnaryExpr *)expr)->operand);

    case SYNTAX_KIND_BINARY_EXPR: {
        const SyntaxBinaryExpr *be = (const SyntaxBinaryExpr *)expr;
        return expr_is_public_doc_initializer(be->left) &&
               expr_is_public_doc_initializer(be->right);
    }

    case SYNTAX_KIND_PARENTHESIZED_EXPR:
        return expr_is_public_doc_initializer(((const SyntaxParenthesizedExpr *)expr)->expression);

    case SYNTAX_KIND_BUILTIN_EXPR: {
        const SyntaxBuiltinExpr *bi = (const SyntaxBuiltinExpr *)expr;
        StringView bn = bi->name->value;
        if (ae_string_view_equal(bn, AE_STRING_VIEW_LIT("const")) ||
            ae_string_view_equal(bn, AE_STRING_VIEW_LIT("static")) ||
            ae_string_view_equal(bn, AE_STRING_VIEW_LIT("thread_local")) ||
            ae_string_view_equal(bn, AE_STRING_VIEW_LIT("var")) ||
            ae_string_view_equal(bn, AE_STRING_VIEW_LIT("var_uninit")) ||
            ae_string_view_equal(bn, AE_STRING_VIEW_LIT("embed")) ||
            ae_string_view_equal(bn, AE_STRING_VIEW_LIT("location")) ||
            ae_string_view_equal(bn, AE_STRING_VIEW_LIT("function")) ||
            ae_string_view_equal(bn, AE_STRING_VIEW_LIT("line")) ||
            ae_string_view_equal(bn, AE_STRING_VIEW_LIT("column"))) {
            return false;
        }
        for (size_t i = 0u; i < bi->arguments.count; ++i) {
            if (!expr_is_public_doc_initializer(bi->arguments.data[i])) {
                return false;
            }
        }
        return true;
    }

    default:
        return false;
    }
}

static void fmt_sig_member_body(
    FmtCtx *f,
    SyntaxNodeSlice members,
    bool is_struct_or_union,
    bool include_internal_fields,
    bool has_requires
) {
    size_t visible_cnt = 0u;
    bool has_hidden = false;
    for (size_t i = 0u; i < members.count; ++i) {
        if (is_struct_or_union && !include_internal_fields) {
            const SyntaxField *fl = (const SyntaxField *)members.data[i];
            if (slice_has_annotation(fl->annotations, "internal")) {
                has_hidden = true;
                continue;
            }
        }
        visible_cnt += 1u;
    }

    if (visible_cnt == 0u && !has_hidden) {
        buf_puts(&f->out, has_requires ? "\n{}" : " {}");
        return;
    }

    buf_puts(&f->out, has_requires ? "\n{\n" : " {\n");
    for (size_t i = 0u; i < members.count; ++i) {
        const SyntaxNode *m = members.data[i];
        if (is_struct_or_union && !include_internal_fields) {
            const SyntaxField *fl = (const SyntaxField *)m;
            if (slice_has_annotation(fl->annotations, "internal")) {
                continue;
            }
        }
        buf_indent(&f->out, 1u);
        fmt_node(f, m, 1u);
        buf_puts(&f->out, ",\n");
    }
    if (has_hidden) {
        buf_indent(&f->out, 1u);
        buf_puts(&f->out, "// private fields\n");
    }
    buf_putc(&f->out, '}');
}

static void fmt_doc_func_annotations(FmtCtx *f, SyntaxNodeSlice anns) {
    bool emitted = false;
    for (size_t i = 0u; i < anns.count; ++i) {
        const SyntaxAnnotation *ann = (const SyntaxAnnotation *)anns.data[i];
        StringView nm = ann->name->value;
        if (ae_string_view_equal(nm, AE_STRING_VIEW_LIT("cold")) ||
            ae_string_view_equal(nm, AE_STRING_VIEW_LIT("noinline"))) {
            continue;
        }
        if (emitted) buf_putc(&f->out, ' ');
        fmt_annotation(f, ann, 0u);
        emitted = true;
    }
    if (emitted) buf_putc(&f->out, '\n');
}

StringView ae_fmt_decl_signature(
    const Source *source,
    const SyntaxNode *decl,
    bool include_internal_fields,
    Arena *result_arena
) {
    if (source == NULL || decl == NULL || result_arena == NULL) {
        abort();
    }

    Arena *scratch = ae_arena_create();
    FmtCtx ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.src = source->content.data;
    ctx.src_len = source->content.length;
    ctx.scratch = scratch;
    /* Intentionally leave comments empty so no source comments leak into doc signatures */

    switch (decl->kind) {
    case SYNTAX_KIND_STRUCT_DECL:
    case SYNTAX_KIND_UNION_DECL: {
        bool is_struct = (decl->kind == SYNTAX_KIND_STRUCT_DECL);
        const SyntaxStructDecl *sd = (const SyntaxStructDecl *)decl;
        SyntaxNodeSlice anns = is_struct ? sd->annotations : ((const SyntaxUnionDecl *)decl)->annotations;
        const SyntaxIdentifier *name = is_struct ? sd->name : ((const SyntaxUnionDecl *)decl)->name;
        SyntaxNodeSlice gparams = is_struct ? sd->generic_parameters : ((const SyntaxUnionDecl *)decl)->generic_parameters;
        SyntaxNodeSlice reqs = is_struct ? sd->require_clauses : ((const SyntaxUnionDecl *)decl)->require_clauses;
        SyntaxNodeSlice fields = is_struct ? sd->fields : ((const SyntaxUnionDecl *)decl)->fields;
        bool has_body = is_struct ? sd->has_body : ((const SyntaxUnionDecl *)decl)->has_body;

        size_t kw_off = (anns.count > 0u)
                            ? find_char_forward(&ctx, anns.data[anns.count - 1u]->span.end, name->header.span.begin, is_struct ? 's' : 'u')
                            : decl->span.begin;
        fmt_decl_annotations(&ctx, anns, kw_off);
        buf_puts(&ctx.out, is_struct ? "struct " : "union ");
        buf_put_sv(&ctx.out, name->value);

        size_t after_hdr = name->header.span.end;
        if (gparams.count > 0u) {
            size_t open_br = find_char_forward(&ctx, name->header.span.end, gparams.data[0]->span.begin, '[');
            size_t close_br = find_char_forward(&ctx, gparams.data[gparams.count - 1u]->span.end, decl->span.end, ']');
            fmt_delimited_list(&ctx, "$[", ']', open_br, close_br, gparams, 0u);
            after_hdr = close_br + 1u;
        }
        if (reqs.count > 0u) {
            fmt_require_list(&ctx, reqs, after_hdr);
        }
        if (!has_body) {
            buf_putc(&ctx.out, ';');
        } else {
            fmt_sig_member_body(&ctx, fields, true, include_internal_fields, reqs.count > 0u);
        }
        break;
    }

    case SYNTAX_KIND_VARIANT_DECL: {
        const SyntaxVariantDecl *vd = (const SyntaxVariantDecl *)decl;
        size_t kw_off = (vd->annotations.count > 0u)
                            ? find_char_forward(&ctx, vd->annotations.data[vd->annotations.count - 1u]->span.end, vd->name->header.span.begin, 'v')
                            : decl->span.begin;
        fmt_decl_annotations(&ctx, vd->annotations, kw_off);
        buf_puts(&ctx.out, "variant ");
        buf_put_sv(&ctx.out, vd->name->value);

        if (vd->generic_parameters.count > 0u) {
            size_t open_br = find_char_forward(&ctx, vd->name->header.span.end, vd->generic_parameters.data[0]->span.begin, '[');
            size_t close_br = find_char_forward(&ctx, vd->generic_parameters.data[vd->generic_parameters.count - 1u]->span.end, vd->tag_type->span.begin, ']');
            fmt_delimited_list(&ctx, "$[", ']', open_br, close_br, vd->generic_parameters, 0u);
        }
        buf_puts(&ctx.out, ": ");
        fmt_type(&ctx, vd->tag_type, 0u);

        if (vd->require_clauses.count > 0u) {
            fmt_require_list(&ctx, vd->require_clauses, vd->tag_type->span.end);
        }
        if (!vd->has_body) {
            buf_putc(&ctx.out, ';');
        } else {
            fmt_sig_member_body(&ctx, vd->cases, false, true, vd->require_clauses.count > 0u);
        }
        break;
    }

    case SYNTAX_KIND_ENUM_DECL: {
        const SyntaxEnumDecl *ed = (const SyntaxEnumDecl *)decl;
        size_t kw_off = (ed->annotations.count > 0u)
                            ? find_char_forward(&ctx, ed->annotations.data[ed->annotations.count - 1u]->span.end, ed->name->header.span.begin, 'e')
                            : decl->span.begin;
        fmt_decl_annotations(&ctx, ed->annotations, kw_off);
        buf_puts(&ctx.out, "enum ");
        buf_put_sv(&ctx.out, ed->name->value);
        buf_puts(&ctx.out, ": ");
        fmt_type(&ctx, ed->underlying_type, 0u);
        if (!ed->has_body) {
            buf_putc(&ctx.out, ';');
        } else {
            fmt_sig_member_body(&ctx, ed->members, false, true, false);
        }
        break;
    }

    case SYNTAX_KIND_LET_DECL: {
        const SyntaxLetDecl *ld = (const SyntaxLetDecl *)decl;
        size_t first_target = (ld->associated != NULL) ? ld->associated->header.span.begin : ld->name->header.span.begin;
        size_t kw_off = (ld->annotations.count > 0u)
                            ? find_char_forward(&ctx, ld->annotations.data[ld->annotations.count - 1u]->span.end, first_target, 'l')
                            : decl->span.begin;
        fmt_decl_annotations(&ctx, ld->annotations, kw_off);
        buf_puts(&ctx.out, "let ");
        if (ld->associated != NULL) {
            fmt_associated(&ctx, ld->associated);
            buf_puts(&ctx.out, "::");
        }
        buf_put_sv(&ctx.out, ld->name->value);
        buf_puts(&ctx.out, ": ");
        fmt_type(&ctx, ld->type, 0u);
        if (ld->initializer != NULL &&
            (include_internal_fields || expr_is_public_doc_initializer(ld->initializer))) {
            buf_puts(&ctx.out, " = ");
            fmt_expr(&ctx, ld->initializer, 0u, 1u, false);
        }
        buf_putc(&ctx.out, ';');
        break;
    }

    case SYNTAX_KIND_FUNC_DECL: {
        const SyntaxFuncDecl *fd = (const SyntaxFuncDecl *)decl;
        fmt_doc_func_annotations(&ctx, fd->annotations);
        buf_puts(&ctx.out, "func ");
        if (fd->associated != NULL) {
            fmt_associated(&ctx, fd->associated);
            buf_puts(&ctx.out, "::");
        }
        buf_put_sv(&ctx.out, fd->name->value);

        size_t after_name = fd->name->header.span.end;
        if (fd->generic_parameters.count > 0u) {
            size_t open_br = find_char_forward(&ctx, after_name, fd->generic_parameters.data[0]->span.begin, '[');
            size_t close_br = find_char_forward(
                &ctx,
                fd->generic_parameters.data[fd->generic_parameters.count - 1u]->span.end,
                decl->span.end,
                ']'
            );
            fmt_delimited_list(&ctx, "$[", ']', open_br, close_br, fd->generic_parameters, 0u);
            after_name = close_br + 1u;
        }

        size_t params_limit = (fd->body != NULL) ? fd->body->header.span.begin : decl->span.end;
        size_t open_p = find_char_forward(&ctx, after_name, params_limit, '(');
        size_t after_last_param = (fd->parameters.count > 0u)
                                      ? fd->parameters.data[fd->parameters.count - 1u]->span.end
                                      : (open_p + 1u);
        size_t close_p = find_char_forward(&ctx, after_last_param, params_limit, ')');
        fmt_delimited_list(&ctx, "(", ')', open_p, close_p, fd->parameters, 0u);

        fmt_return_tail(&ctx, fd->calling_convention, fd->return_kind, fd->return_type, 0u);

        size_t after_sig = close_p + 1u;
        if (fd->return_type != NULL) after_sig = fd->return_type->span.end;
        else if (fd->calling_convention != NULL) after_sig = fd->calling_convention->header.span.end;

        if (fd->require_clauses.count > 0u) {
            fmt_require_list(&ctx, fd->require_clauses, after_sig);
        }
        break;
    }

    default:
        break;
    }

    StringView out = {NULL, 0u};
    if (ctx.out.len > 0u) {
        char *copy = ae_arena_strndup(result_arena, ctx.out.data, ctx.out.len);
        out = (StringView){(const uint8_t *)copy, ctx.out.len};
    }
    ae_free(ctx.out.data);
    ae_arena_destroy(scratch);
    return out;
}
