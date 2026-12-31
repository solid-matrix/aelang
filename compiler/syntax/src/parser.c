#include <ae/syntax/syntax.h>

#include <stdlib.h>

#include <ae/common/vector.h>

#include "scanner.h"

AE_SLICE_DEFINE(SyntaxNodeSlice, ae_syntax_node_slice, const SyntaxNode *)
AE_SLICE_DEFINE(SyntaxCommentSlice, ae_syntax_comment_slice, SyntaxComment)

AE_VECTOR_DEFINE_STATIC(SyntaxNodeVector, syntax_node_vector, const SyntaxNode *)

#define AE_SYNTAX_MAX_DEPTH 1024u

typedef struct Parser {
    const Source *source;
    Arena *arena;
    Arena *scratch;
    Scanner scanner;
    SyntaxCommentVector *comments; /* Non-NULL iff collect_comments == true */
    Token current;
    bool has_error;
    Diagnostic error;
    size_t depth;
} Parser;

static void advance(Parser *p) {
    if (p->current.kind == TOKEN_ERROR) {
        return;
    }
    p->current = ae_scanner_next(&p->scanner, p->comments);
}

static Token peek_next(const Parser *p) {
    return ae_scanner_peek_at(&p->scanner, 0);
}

static void fail_span(Parser *p, SyntaxDiagnosticCode code, Span span) {
    if (p->has_error) {
        return;
    }
    p->has_error = true;
    p->error.stage = DIAGNOSTIC_STAGE_PARSE;
    p->error.severity = DIAGNOSTIC_SEVERITY_ERROR;
    p->error.code = (DiagnosticCode)code;
    p->error.source = p->source;
    p->error.span = span;
    p->error.message = (StringView){NULL, 0};
}

static void fail_expected(Parser *p, SyntaxDiagnosticCode code) {
    if (p->has_error) {
        return;
    }
    if (p->current.kind == TOKEN_ERROR) {
        fail_span(p, p->current.error_code, p->current.span);
        return;
    }
    Span zero = {p->current.span.begin, p->current.span.begin};
    fail_span(p, code, zero);
}

static void fail_unexpected(Parser *p) {
    if (p->has_error) {
        return;
    }
    if (p->current.kind == TOKEN_ERROR) {
        fail_span(p, p->current.error_code, p->current.span);
        return;
    }
    if (p->current.kind == TOKEN_EOF) {
        fail_span(p, SYNTAX_ERROR_UNEXPECTED_EOF, p->current.span);
    } else {
        fail_span(p, SYNTAX_ERROR_UNEXPECTED_TOKEN, p->current.span);
    }
}

static bool enter_depth(Parser *p) {
    if (p->depth >= AE_SYNTAX_MAX_DEPTH) {
        fail_span(p, SYNTAX_ERROR_NESTING_TOO_DEEP, p->current.span);
        return false;
    }
    p->depth += 1;
    return true;
}

static void leave_depth(Parser *p) {
    p->depth -= 1;
}

static StringView slice_source(const Parser *p, Span span) {
    StringView v = {
        .data = p->source->content.data + span.begin,
        .length = span.end - span.begin,
    };
    return v;
}

static SyntaxNodeSlice finalize_nodes(Parser *p, const SyntaxNodeVector *vec) {
    if (vec->count == 0) {
        return ae_syntax_node_slice_make(NULL, 0);
    }
    SyntaxNodeSlice temp = ae_syntax_node_slice_make(vec->data, vec->count);
    return ae_syntax_node_slice_clone(p->arena, temp);
}

static bool expect_token(Parser *p, TokenKind kind, SyntaxDiagnosticCode err, Span *out_span) {
    if (p->current.kind == kind) {
        if (out_span != NULL) {
            *out_span = p->current.span;
        }
        advance(p);
        return true;
    }
    fail_expected(p, err);
    return false;
}

static const SyntaxIdentifier *make_identifier(Parser *p, Span span) {
    SyntaxIdentifier *id = (SyntaxIdentifier *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxIdentifier)
    );
    id->header.kind = SYNTAX_KIND_IDENTIFIER;
    id->header.span = span;
    id->value = slice_source(p, span);
    return id;
}

static const SyntaxIdentifier *parse_identifier(Parser *p) {
    Span span = {0, 0};
    if (!expect_token(p, TOKEN_IDENTIFIER, SYNTAX_ERROR_EXPECTED_IDENTIFIER, &span)) {
        return NULL;
    }
    return make_identifier(p, span);
}

/* Forward declarations */
static const SyntaxNode *parse_type(Parser *p);
static const SyntaxNode *parse_type_or_expr(Parser *p, SyntaxDiagnosticCode empty_err);
static const SyntaxNode *parse_expr(Parser *p);
static const SyntaxNode *parse_expr_from_primary(Parser *p, const SyntaxNode *primary);
static const SyntaxNode *parse_stmt(Parser *p);
static const SyntaxBlockStmt *parse_block_stmt(Parser *p);
static const SyntaxNamed *parse_named(Parser *p);

static bool is_type_start(TokenKind k) {
    return k == TOKEN_IDENTIFIER || k == TOKEN_AMP || k == TOKEN_LBRACKET;
}

static bool is_expr_start(TokenKind k) {
    switch (k) {
    case TOKEN_IDENTIFIER:
    case TOKEN_INT_LIT:
    case TOKEN_FLOAT_LIT:
    case TOKEN_BYTE_LIT:
    case TOKEN_RUNE_LIT:
    case TOKEN_STRING_LIT:
    case TOKEN_AT:
    case TOKEN_LPAREN:
    case TOKEN_LBRACKET:
    case TOKEN_MINUS:
    case TOKEN_BANG:
    case TOKEN_TILDE:
    case TOKEN_STAR:
        return true;
    default:
        return false;
    }
}

static bool is_type_or_expr_start(TokenKind k) {
    return is_type_start(k) || is_expr_start(k);
}

static bool is_stmt_start(TokenKind k) {
    switch (k) {
    case TOKEN_LBRACE:
    case TOKEN_KW_LET:
    case TOKEN_KW_SET:
    case TOKEN_KW_IF:
    case TOKEN_KW_MATCH:
    case TOKEN_KW_WHILE:
    case TOKEN_KW_DEFER:
    case TOKEN_KW_BREAK:
    case TOKEN_KW_CONTINUE:
    case TOKEN_KW_RETURN:
        return true;
    default:
        return is_expr_start(k);
    }
}

static bool is_comparison_op(TokenKind k) {
    return k == TOKEN_EQUAL_EQUAL || k == TOKEN_BANG_EQUAL ||
           k == TOKEN_LESS || k == TOKEN_GREATER ||
           k == TOKEN_LESS_EQUAL || k == TOKEN_GREATER_EQUAL;
}

static SyntaxOperator token_to_binary_op(TokenKind k) {
    switch (k) {
    case TOKEN_PLUS: return SYNTAX_OPERATOR_ADD;
    case TOKEN_MINUS: return SYNTAX_OPERATOR_SUBTRACT;
    case TOKEN_STAR: return SYNTAX_OPERATOR_MULTIPLY;
    case TOKEN_SLASH: return SYNTAX_OPERATOR_DIVIDE;
    case TOKEN_PERCENT: return SYNTAX_OPERATOR_REMAINDER;
    case TOKEN_AMP: return SYNTAX_OPERATOR_BITWISE_AND;
    case TOKEN_PIPE: return SYNTAX_OPERATOR_BITWISE_OR;
    case TOKEN_CARET: return SYNTAX_OPERATOR_BITWISE_XOR;
    case TOKEN_LESS_LESS: return SYNTAX_OPERATOR_SHIFT_LEFT;
    case TOKEN_GREATER_GREATER: return SYNTAX_OPERATOR_SHIFT_RIGHT;
    case TOKEN_EQUAL_EQUAL: return SYNTAX_OPERATOR_EQUAL;
    case TOKEN_BANG_EQUAL: return SYNTAX_OPERATOR_NOT_EQUAL;
    case TOKEN_LESS: return SYNTAX_OPERATOR_LESS;
    case TOKEN_GREATER: return SYNTAX_OPERATOR_GREATER;
    case TOKEN_LESS_EQUAL: return SYNTAX_OPERATOR_LESS_EQUAL;
    case TOKEN_GREATER_EQUAL: return SYNTAX_OPERATOR_GREATER_EQUAL;
    case TOKEN_AMP_AMP: return SYNTAX_OPERATOR_LOGICAL_AND;
    case TOKEN_PIPE_PIPE: return SYNTAX_OPERATOR_LOGICAL_OR;
    default: abort();
    }
}

static const SyntaxIdentifier *parse_at_name(Parser *p) {
    Span at = p->current.span;
    advance(p);
    if (p->current.kind == TOKEN_IDENTIFIER && p->current.span.begin != at.end) {
        fail_span(p, SYNTAX_ERROR_INVALID_AT_ADJACENCY, (Span){at.end, p->current.span.begin});
        return NULL;
    }
    return parse_identifier(p);
}

static bool parse_at_arguments(Parser *p, SyntaxNodeSlice *arguments, Span *end) {
    if (!expect_token(p, TOKEN_LPAREN, SYNTAX_ERROR_EXPECTED_LEFT_PAREN, NULL)) {
        return false;
    }
    if (!enter_depth(p)) return false;
    SyntaxNodeVector args = syntax_node_vector_make(p->scratch);
    if (p->current.kind != TOKEN_RPAREN) {
        for (;;) {
            const SyntaxNode *arg = parse_type_or_expr(p, SYNTAX_ERROR_EXPECTED_TYPE_OR_EXPR);
            if (arg == NULL) break;
            syntax_node_vector_push(&args, arg);
            if (p->current.kind != TOKEN_COMMA) {
                if (is_type_or_expr_start(p->current.kind)) {
                    fail_expected(p, SYNTAX_ERROR_EXPECTED_COMMA);
                }
                break;
            }
            Span comma = p->current.span;
            advance(p);
            if (p->current.kind == TOKEN_RPAREN) {
                fail_span(p, SYNTAX_ERROR_TRAILING_COMMA, comma);
                break;
            }
        }
    }
    leave_depth(p);
    if (p->has_error || !expect_token(p, TOKEN_RPAREN, SYNTAX_ERROR_EXPECTED_RIGHT_PAREN, end)) {
        return false;
    }
    *arguments = finalize_nodes(p, &args);
    return true;
}

static const SyntaxAnnotation *parse_annotation(Parser *p) {
    Span start = p->current.span;
    const SyntaxIdentifier *name = parse_at_name(p);
    if (name == NULL) return NULL;
    Span end = name->header.span;
    bool has_args = p->current.kind == TOKEN_LPAREN;
    SyntaxNodeSlice args = {NULL, 0};
    if (has_args && !parse_at_arguments(p, &args, &end)) return NULL;

    SyntaxAnnotation *node = ae_arena_calloc(p->arena, 1, sizeof(*node));
    node->header.kind = SYNTAX_KIND_ANNOTATION;
    node->header.span = ae_span_merge(start, end);
    node->name = name;
    node->arguments = args;
    node->has_argument_list = has_args;
    return node;
}

static const SyntaxNode *parse_builtin_expr(Parser *p) {
    Span start = p->current.span;
    const SyntaxIdentifier *name = parse_at_name(p);
    if (name == NULL) return NULL;
    Span end;
    SyntaxNodeSlice args;
    if (!parse_at_arguments(p, &args, &end)) return NULL;

    SyntaxBuiltinExpr *node = ae_arena_calloc(p->arena, 1, sizeof(*node));
    node->header.kind = SYNTAX_KIND_BUILTIN_EXPR;
    node->header.span = ae_span_merge(start, end);
    node->name = name;
    node->arguments = args;
    return &node->header;
}

static bool parse_annotations(Parser *p, SyntaxNodeSlice *out_slice, Span *out_first_span) {
    SyntaxNodeVector anns = syntax_node_vector_make(p->scratch);
    bool have_first = false;
    while (p->current.kind == TOKEN_AT) {
        const SyntaxAnnotation *annotation = parse_annotation(p);
        if (annotation == NULL) {
            return false;
        }
        if (!have_first && out_first_span != NULL) {
            *out_first_span = annotation->header.span;
            have_first = true;
        }
        syntax_node_vector_push(&anns, &annotation->header);
    }
    *out_slice = finalize_nodes(p, &anns);
    return true;
}

static const SyntaxNameSegment *parse_name_segment(Parser *p) {
    const SyntaxIdentifier *ident = parse_identifier(p);
    if (ident == NULL) {
        return NULL;
    }
    Span end_span = ident->header.span;
    SyntaxNodeVector gargs = syntax_node_vector_make(p->scratch);

    if (p->current.kind == TOKEN_DOLLAR) {
        advance(p); /* consume '$' */
        if (!expect_token(p, TOKEN_LBRACKET, SYNTAX_ERROR_EXPECTED_LEFT_BRACKET, NULL)) {
            return NULL;
        }
        if (p->current.kind == TOKEN_RBRACKET) {
            fail_expected(p, SYNTAX_ERROR_EXPECTED_GENERIC_ARGUMENT);
            return NULL;
        }
        for (;;) {
            const SyntaxNode *arg = parse_type_or_expr(
                p, SYNTAX_ERROR_EXPECTED_GENERIC_ARGUMENT
            );
            if (arg == NULL) {
                return NULL;
            }
            syntax_node_vector_push(&gargs, arg);
            if (p->current.kind == TOKEN_COMMA) {
                Span comma = p->current.span;
                advance(p);
                if (p->current.kind == TOKEN_RBRACKET) {
                    fail_span(p, SYNTAX_ERROR_TRAILING_COMMA, comma);
                    return NULL;
                }
                continue;
            }
            if (p->current.kind == TOKEN_RBRACKET) {
                break;
            }
            if (is_type_or_expr_start(p->current.kind)) {
                fail_expected(p, SYNTAX_ERROR_EXPECTED_COMMA);
            } else {
                fail_expected(p, SYNTAX_ERROR_EXPECTED_RIGHT_BRACKET);
            }
            return NULL;
        }
        if (!expect_token(p, TOKEN_RBRACKET, SYNTAX_ERROR_EXPECTED_RIGHT_BRACKET, &end_span)) {
            return NULL;
        }
    }

    SyntaxNameSegment *seg = (SyntaxNameSegment *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxNameSegment)
    );
    seg->header.kind = SYNTAX_KIND_NAME_SEGMENT;
    seg->header.span = ae_span_merge(ident->header.span, end_span);
    seg->identifier = ident;
    seg->generic_arguments = finalize_nodes(p, &gargs);
    return seg;
}

static const SyntaxNamed *parse_named(Parser *p) {
    if (!enter_depth(p)) {
        return NULL;
    }
    SyntaxNodeVector segs = syntax_node_vector_make(p->scratch);
    const SyntaxNameSegment *first = parse_name_segment(p);
    if (first == NULL) {
        leave_depth(p);
        return NULL;
    }
    syntax_node_vector_push(&segs, &first->header);
    Span end_span = first->header.span;

    while (p->current.kind == TOKEN_COLON_COLON) {
        advance(p);
        const SyntaxNameSegment *next = parse_name_segment(p);
        if (next == NULL) {
            leave_depth(p);
            return NULL;
        }
        syntax_node_vector_push(&segs, &next->header);
        end_span = next->header.span;
    }

    SyntaxNamed *named = (SyntaxNamed *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxNamed)
    );
    named->header.kind = SYNTAX_KIND_NAMED;
    named->header.span = ae_span_merge(first->header.span, end_span);
    named->segments = finalize_nodes(p, &segs);
    leave_depth(p);
    return named;
}

static const SyntaxArrayType *parse_array_type(Parser *p) {
    if (!enter_depth(p)) {
        return NULL;
    }
    Span lb_span = p->current.span;
    advance(p); /* consume '[' */

    const SyntaxNode *len_expr = parse_expr(p);
    if (len_expr == NULL) {
        leave_depth(p);
        return NULL;
    }
    if (!expect_token(p, TOKEN_RBRACKET, SYNTAX_ERROR_EXPECTED_RIGHT_BRACKET, NULL)) {
        leave_depth(p);
        return NULL;
    }
    const SyntaxNode *elem_type = parse_type(p);
    if (elem_type == NULL) {
        leave_depth(p);
        return NULL;
    }

    SyntaxArrayType *arr = (SyntaxArrayType *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxArrayType)
    );
    arr->header.kind = SYNTAX_KIND_ARRAY_TYPE;
    arr->header.span = ae_span_merge(lb_span, elem_type->span);
    arr->length = len_expr;
    arr->element_type = elem_type;
    leave_depth(p);
    return arr;
}

typedef struct SignatureTail {
    const SyntaxIdentifier *calling_convention;
    SyntaxReturnKind return_kind;
    const SyntaxNode *return_type;
    Span end;
} SignatureTail;

static bool parse_signature_tail(Parser *p, SignatureTail *tail) {
    *tail = (SignatureTail){0};
    if (!expect_token(p, TOKEN_RPAREN, SYNTAX_ERROR_EXPECTED_RIGHT_PAREN, &tail->end)) {
        return false;
    }
    if (p->current.kind == TOKEN_IDENTIFIER) {
        tail->calling_convention = parse_identifier(p);
        tail->end = tail->calling_convention->header.span;
    }
    if (p->current.kind != TOKEN_COLON) return true;
    advance(p);
    if (p->current.kind == TOKEN_KW_NEVER) {
        tail->return_kind = SYNTAX_RETURN_NEVER;
        tail->end = p->current.span;
        advance(p);
        return true;
    }
    tail->return_kind = SYNTAX_RETURN_TYPE;
    tail->return_type = parse_type(p);
    if (tail->return_type == NULL) return false;
    tail->end = tail->return_type->span;
    return true;
}

/* Function references and capability requirements take unnamed types. */
static bool parse_type_signature(Parser *p, SyntaxNodeSlice *types, SignatureTail *tail) {
    if (!expect_token(p, TOKEN_LPAREN, SYNTAX_ERROR_EXPECTED_LEFT_PAREN, NULL)) {
        return false;
    }

    SyntaxNodeVector ptypes = syntax_node_vector_make(p->scratch);
    if (p->current.kind != TOKEN_RPAREN) {
        for (;;) {
            const SyntaxNode *t = parse_type(p);
            if (t == NULL) return false;
            syntax_node_vector_push(&ptypes, t);
            if (p->current.kind == TOKEN_COMMA) {
                Span comma = p->current.span;
                advance(p);
                if (p->current.kind == TOKEN_RPAREN) {
                    fail_span(p, SYNTAX_ERROR_TRAILING_COMMA, comma);
                    return false;
                }
                continue;
            }
            if (p->current.kind == TOKEN_RPAREN) {
                break;
            }
            if (is_type_start(p->current.kind)) {
                fail_expected(p, SYNTAX_ERROR_EXPECTED_COMMA);
            } else {
                fail_expected(p, SYNTAX_ERROR_EXPECTED_RIGHT_PAREN);
            }
            return false;
        }
    }

    if (!parse_signature_tail(p, tail)) return false;
    *types = finalize_nodes(p, &ptypes);
    return true;
}

static const SyntaxFuncType *parse_func_type(Parser *p, Span amp_span) {
    advance(p); /* consume 'func' */
    SyntaxNodeSlice types;
    SignatureTail tail;
    if (!parse_type_signature(p, &types, &tail)) return NULL;

    SyntaxFuncType *ft = ae_arena_calloc(p->arena, 1, sizeof(*ft));
    ft->header.kind = SYNTAX_KIND_FUNC_TYPE;
    ft->header.span = ae_span_merge(amp_span, tail.end);
    ft->parameter_types = types;
    ft->calling_convention = tail.calling_convention;
    ft->return_kind = tail.return_kind;
    ft->return_type = tail.return_type;
    return ft;
}

static const SyntaxNode *parse_amp_type(Parser *p) {
    if (!enter_depth(p)) {
        return NULL;
    }
    Span amp_span = p->current.span;
    advance(p); /* consume '&' */

    if (p->current.kind == TOKEN_KW_FUNC) {
        const SyntaxFuncType *ft = parse_func_type(p, amp_span);
        leave_depth(p);
        return ft != NULL ? &ft->header : NULL;
    }

    SyntaxReferenceModifier mod = SYNTAX_REFERENCE_MODIFIER_READWRITE;
    if (p->current.kind == TOKEN_KW_READONLY) {
        mod = SYNTAX_REFERENCE_MODIFIER_READONLY;
        advance(p);
    } else if (p->current.kind == TOKEN_KW_WRITEONLY) {
        mod = SYNTAX_REFERENCE_MODIFIER_WRITEONLY;
        advance(p);
    } else if (p->current.kind == TOKEN_KW_NOACCESS) {
        mod = SYNTAX_REFERENCE_MODIFIER_NOACCESS;
        advance(p);
    }

    const SyntaxNode *target = parse_type(p);
    if (target == NULL) {
        leave_depth(p);
        return NULL;
    }

    SyntaxReferenceType *rt = (SyntaxReferenceType *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxReferenceType)
    );
    rt->header.kind = SYNTAX_KIND_REFERENCE_TYPE;
    rt->header.span = ae_span_merge(amp_span, target->span);
    rt->modifier = mod;
    rt->referenced_type = target;
    leave_depth(p);
    return &rt->header;
}

static const SyntaxNode *parse_type(Parser *p) {
    if (p->current.kind == TOKEN_AMP) {
        return parse_amp_type(p);
    }
    if (p->current.kind == TOKEN_LBRACKET) {
        const SyntaxArrayType *arr = parse_array_type(p);
        return arr != NULL ? &arr->header : NULL;
    }
    if (p->current.kind == TOKEN_IDENTIFIER) {
        const SyntaxNamed *named = parse_named(p);
        return named != NULL ? &named->header : NULL;
    }
    fail_expected(p, SYNTAX_ERROR_EXPECTED_TYPE);
    return NULL;
}

static const SyntaxCompositeLiteralExpr *parse_composite_literal_tail(
    Parser *p,
    const SyntaxNode *type_node
) {
    if (!enter_depth(p)) {
        return NULL;
    }
    advance(p); /* consume '{' */

    SyntaxNodeVector elems = syntax_node_vector_make(p->scratch);
    int mode = 0; /* 0 = undecided, 1 = named, 2 = positional */

    if (p->current.kind != TOKEN_RBRACE && p->current.kind != TOKEN_EOF) {
        for (;;) {
            if (p->current.kind == TOKEN_ERROR) {
                fail_span(p, p->current.error_code, p->current.span);
                leave_depth(p);
                return NULL;
            }
            Token next_tok = {TOKEN_EOF, {0, 0}, 0};
            if (p->current.kind == TOKEN_IDENTIFIER) {
                next_tok = peek_next(p);
            }
            bool is_named = (p->current.kind == TOKEN_IDENTIFIER &&
                             next_tok.kind == TOKEN_EQUAL);
            if (mode == 0) {
                mode = is_named ? 1 : 2;
            } else if (mode == 1 && !is_named) {
                if (p->current.kind == TOKEN_IDENTIFIER && next_tok.kind == TOKEN_ERROR) {
                    fail_span(p, next_tok.error_code, next_tok.span);
                } else if (is_expr_start(p->current.kind)) {
                    fail_span(p, SYNTAX_ERROR_MIXED_COMPOSITE_ELEMENTS, p->current.span);
                } else {
                    fail_expected(p, SYNTAX_ERROR_EXPECTED_IDENTIFIER);
                }
                leave_depth(p);
                return NULL;
            } else if (mode == 2 && is_named) {
                fail_span(p, SYNTAX_ERROR_MIXED_COMPOSITE_ELEMENTS, p->current.span);
                leave_depth(p);
                return NULL;
            }

            if (is_named) {
                const SyntaxIdentifier *name = make_identifier(p, p->current.span);
                advance(p); /* identifier */
                advance(p); /* '=' */
                const SyntaxNode *val = parse_expr(p);
                if (val == NULL) {
                    leave_depth(p);
                    return NULL;
                }
                SyntaxNamedElement *ne = (SyntaxNamedElement *)ae_arena_calloc(
                    p->arena, 1, sizeof(SyntaxNamedElement)
                );
                ne->header.kind = SYNTAX_KIND_NAMED_ELEMENT;
                ne->header.span = ae_span_merge(name->header.span, val->span);
                ne->name = name;
                ne->value = val;
                syntax_node_vector_push(&elems, &ne->header);
            } else {
                const SyntaxNode *elem = parse_expr(p);
                if (elem == NULL) {
                    leave_depth(p);
                    return NULL;
                }
                syntax_node_vector_push(&elems, elem);
            }

            if (p->current.kind == TOKEN_COMMA) {
                advance(p);
                if (p->current.kind == TOKEN_RBRACE || p->current.kind == TOKEN_EOF) {
                    break; /* trailing comma allowed */
                }
                continue;
            }
            if (p->current.kind == TOKEN_RBRACE) {
                break;
            }
            if (is_expr_start(p->current.kind)) {
                fail_expected(p, SYNTAX_ERROR_EXPECTED_COMMA);
            } else {
                fail_expected(p, SYNTAX_ERROR_EXPECTED_RIGHT_BRACE);
            }
            leave_depth(p);
            return NULL;
        }
    }

    Span rb_span = {0, 0};
    if (!expect_token(p, TOKEN_RBRACE, SYNTAX_ERROR_EXPECTED_RIGHT_BRACE, &rb_span)) {
        leave_depth(p);
        return NULL;
    }

    SyntaxCompositeLiteralExpr *lit = (SyntaxCompositeLiteralExpr *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxCompositeLiteralExpr)
    );
    lit->header.kind = SYNTAX_KIND_COMPOSITE_LITERAL_EXPR;
    lit->header.span = ae_span_merge(type_node->span, rb_span);
    lit->type = type_node;
    lit->elements = finalize_nodes(p, &elems);
    leave_depth(p);
    return lit;
}

static const SyntaxNode *parse_literal_expr(Parser *p) {
    Span sp = p->current.span;
    TokenKind kind = p->current.kind;
    advance(p);
    switch (kind) {
    case TOKEN_INT_LIT: {
        SyntaxIntegerLiteralExpr *lit = (SyntaxIntegerLiteralExpr *)ae_arena_calloc(
            p->arena, 1, sizeof(SyntaxIntegerLiteralExpr)
        );
        lit->header.kind = SYNTAX_KIND_INTEGER_LITERAL_EXPR;
        lit->header.span = sp;
        lit->raw_value = slice_source(p, sp);
        return &lit->header;
    }
    case TOKEN_FLOAT_LIT: {
        SyntaxFloatLiteralExpr *lit = (SyntaxFloatLiteralExpr *)ae_arena_calloc(
            p->arena, 1, sizeof(SyntaxFloatLiteralExpr)
        );
        lit->header.kind = SYNTAX_KIND_FLOAT_LITERAL_EXPR;
        lit->header.span = sp;
        lit->raw_value = slice_source(p, sp);
        return &lit->header;
    }
    case TOKEN_BYTE_LIT: {
        SyntaxByteLiteralExpr *lit = (SyntaxByteLiteralExpr *)ae_arena_calloc(
            p->arena, 1, sizeof(SyntaxByteLiteralExpr)
        );
        lit->header.kind = SYNTAX_KIND_BYTE_LITERAL_EXPR;
        lit->header.span = sp;
        lit->raw_value = slice_source(p, sp);
        return &lit->header;
    }
    case TOKEN_RUNE_LIT: {
        SyntaxRuneLiteralExpr *lit = (SyntaxRuneLiteralExpr *)ae_arena_calloc(
            p->arena, 1, sizeof(SyntaxRuneLiteralExpr)
        );
        lit->header.kind = SYNTAX_KIND_RUNE_LITERAL_EXPR;
        lit->header.span = sp;
        lit->raw_value = slice_source(p, sp);
        return &lit->header;
    }
    default: {
        SyntaxStringLiteralExpr *lit = (SyntaxStringLiteralExpr *)ae_arena_calloc(
            p->arena, 1, sizeof(SyntaxStringLiteralExpr)
        );
        lit->header.kind = SYNTAX_KIND_STRING_LITERAL_EXPR;
        lit->header.span = sp;
        lit->raw_value = slice_source(p, sp);
        return &lit->header;
    }
    }
}

static const SyntaxNode *parse_primary_expr(Parser *p) {
    switch (p->current.kind) {
    case TOKEN_INT_LIT:
    case TOKEN_FLOAT_LIT:
    case TOKEN_BYTE_LIT:
    case TOKEN_RUNE_LIT:
    case TOKEN_STRING_LIT:
        return parse_literal_expr(p);
    case TOKEN_AT:
        return parse_builtin_expr(p);
    case TOKEN_LPAREN: {
        if (!enter_depth(p)) {
            return NULL;
        }
        size_t lp_begin = p->current.span.begin;
        advance(p);
        const SyntaxNode *inner = parse_expr(p);
        if (inner == NULL) {
            leave_depth(p);
            return NULL;
        }
        if (p->current.kind != TOKEN_RPAREN) {
            fail_expected(p, SYNTAX_ERROR_EXPECTED_RIGHT_PAREN);
            leave_depth(p);
            return NULL;
        }
        size_t rp_end = p->current.span.end;
        advance(p);
        SyntaxParenthesizedExpr *pe = (SyntaxParenthesizedExpr *)ae_arena_calloc(
            p->arena, 1, sizeof(SyntaxParenthesizedExpr)
        );
        pe->header.kind = SYNTAX_KIND_PARENTHESIZED_EXPR;
        pe->header.span.begin = lp_begin;
        pe->header.span.end = rp_end;
        pe->expression = inner;
        leave_depth(p);
        return &pe->header;
    }
    case TOKEN_IDENTIFIER: {
        const SyntaxNamed *named = parse_named(p);
        if (named == NULL) {
            return NULL;
        }
        if (p->current.kind == TOKEN_LBRACE) {
            const SyntaxCompositeLiteralExpr *lit =
                parse_composite_literal_tail(p, &named->header);
            return lit != NULL ? &lit->header : NULL;
        }
        return &named->header;
    }
    case TOKEN_LBRACKET: {
        const SyntaxArrayType *arr = parse_array_type(p);
        if (arr == NULL) {
            return NULL;
        }
        if (p->current.kind != TOKEN_LBRACE) {
            fail_expected(p, SYNTAX_ERROR_EXPECTED_LEFT_BRACE);
            return NULL;
        }
        const SyntaxCompositeLiteralExpr *lit =
            parse_composite_literal_tail(p, &arr->header);
        return lit != NULL ? &lit->header : NULL;
    }
    default:
        fail_expected(p, SYNTAX_ERROR_EXPECTED_EXPRESSION);
        return NULL;
    }
}

static const SyntaxNode *parse_dot_tail(Parser *p, const SyntaxNode *expr) {
    advance(p); /* '.' */
    const SyntaxIdentifier *member = parse_identifier(p);
    if (member == NULL) {
        return NULL;
    }
    SyntaxDotExpr *dot = (SyntaxDotExpr *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxDotExpr)
    );
    dot->header.kind = SYNTAX_KIND_DOT_EXPR;
    dot->header.span.begin = expr->span.begin;
    dot->header.span.end = member->header.span.end;
    dot->expression = expr;
    dot->member = member;
    return &dot->header;
}

static const SyntaxNode *parse_call_tail(Parser *p, const SyntaxNode *expr) {
    if (!enter_depth(p)) {
        return NULL;
    }
    size_t open_begin = p->current.span.begin;
    size_t open_end = p->current.span.end;
    advance(p); /* '(' */
    SyntaxNodeVector args = syntax_node_vector_make(p->scratch);
    if (p->current.kind != TOKEN_RPAREN) {
        for (;;) {
            const SyntaxNode *arg = parse_expr(p);
            if (arg == NULL) {
                leave_depth(p);
                return NULL;
            }
            syntax_node_vector_push(&args, arg);
            if (p->current.kind == TOKEN_COMMA) {
                Span comma = p->current.span;
                advance(p);
                if (p->current.kind == TOKEN_RPAREN) {
                    fail_span(p, SYNTAX_ERROR_TRAILING_COMMA, comma);
                    leave_depth(p);
                    return NULL;
                }
                continue;
            }
            if (p->current.kind == TOKEN_RPAREN) {
                break;
            }
            if (is_expr_start(p->current.kind)) {
                fail_expected(p, SYNTAX_ERROR_EXPECTED_COMMA);
            } else {
                fail_expected(p, SYNTAX_ERROR_EXPECTED_RIGHT_PAREN);
            }
            leave_depth(p);
            return NULL;
        }
    }
    if (p->current.kind != TOKEN_RPAREN) {
        fail_expected(p, SYNTAX_ERROR_EXPECTED_RIGHT_PAREN);
        leave_depth(p);
        return NULL;
    }
    size_t rp_end = p->current.span.end;
    advance(p);
    SyntaxCallExpr *call = (SyntaxCallExpr *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxCallExpr)
    );
    call->header.kind = SYNTAX_KIND_CALL_EXPR;
    call->header.span.begin = expr->span.begin;
    call->header.span.end = rp_end;
    call->callee = expr;
    call->op_span.begin = open_begin;
    call->op_span.end = open_end;
    call->arguments = finalize_nodes(p, &args);
    leave_depth(p);
    return &call->header;
}

static const SyntaxNode *parse_index_tail(Parser *p, const SyntaxNode *expr) {
    if (!enter_depth(p)) {
        return NULL;
    }
    size_t open_begin = p->current.span.begin;
    size_t open_end = p->current.span.end;
    advance(p); /* '[' */
    const SyntaxNode *idx = parse_expr(p);
    if (idx == NULL) {
        leave_depth(p);
        return NULL;
    }
    if (p->current.kind != TOKEN_RBRACKET) {
        fail_expected(p, SYNTAX_ERROR_EXPECTED_RIGHT_BRACKET);
        leave_depth(p);
        return NULL;
    }
    size_t rb_end = p->current.span.end;
    advance(p);
    SyntaxIndexExpr *ie = (SyntaxIndexExpr *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxIndexExpr)
    );
    ie->header.kind = SYNTAX_KIND_INDEX_EXPR;
    ie->header.span.begin = expr->span.begin;
    ie->header.span.end = rb_end;
    ie->expression = expr;
    ie->op_span.begin = open_begin;
    ie->op_span.end = open_end;
    ie->index = idx;
    leave_depth(p);
    return &ie->header;
}

static const SyntaxNode *parse_method_call_tail(Parser *p, const SyntaxNode *receiver) {
    if (!enter_depth(p)) {
        return NULL;
    }
    Span arrow_span = p->current.span;
    advance(p); /* '->' */
    const SyntaxNameSegment *method = parse_name_segment(p);
    if (method == NULL) {
        leave_depth(p);
        return NULL;
    }
    if (p->current.kind != TOKEN_LPAREN) {
        fail_expected(p, SYNTAX_ERROR_EXPECTED_LEFT_PAREN);
        leave_depth(p);
        return NULL;
    }
    Span open_span = p->current.span;
    advance(p); /* '(' */
    SyntaxNodeVector args = syntax_node_vector_make(p->scratch);
    if (p->current.kind != TOKEN_RPAREN) {
        for (;;) {
            const SyntaxNode *arg = parse_expr(p);
            if (arg == NULL) {
                leave_depth(p);
                return NULL;
            }
            syntax_node_vector_push(&args, arg);
            if (p->current.kind == TOKEN_COMMA) {
                Span comma = p->current.span;
                advance(p);
                if (p->current.kind == TOKEN_RPAREN) {
                    fail_span(p, SYNTAX_ERROR_TRAILING_COMMA, comma);
                    leave_depth(p);
                    return NULL;
                }
                continue;
            }
            if (p->current.kind == TOKEN_RPAREN) {
                break;
            }
            if (is_expr_start(p->current.kind)) {
                fail_expected(p, SYNTAX_ERROR_EXPECTED_COMMA);
            } else {
                fail_expected(p, SYNTAX_ERROR_EXPECTED_RIGHT_PAREN);
            }
            leave_depth(p);
            return NULL;
        }
    }
    if (p->current.kind != TOKEN_RPAREN) {
        fail_expected(p, SYNTAX_ERROR_EXPECTED_RIGHT_PAREN);
        leave_depth(p);
        return NULL;
    }
    size_t rp_end = p->current.span.end;
    advance(p);
    SyntaxMethodCallExpr *mc = (SyntaxMethodCallExpr *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxMethodCallExpr)
    );
    mc->header.kind = SYNTAX_KIND_METHOD_CALL_EXPR;
    mc->header.span.begin = receiver->span.begin;
    mc->header.span.end = rp_end;
    mc->receiver = receiver;
    mc->arrow_span = arrow_span;
    mc->method = method;
    mc->op_span = open_span;
    mc->arguments = finalize_nodes(p, &args);
    leave_depth(p);
    return &mc->header;
}

static const SyntaxNode *parse_postfix_tail(Parser *p, const SyntaxNode *expr) {
    for (;;) {
        if (p->current.kind == TOKEN_DOT) {
            expr = parse_dot_tail(p, expr);
            if (expr == NULL) return NULL;
        } else if (p->current.kind == TOKEN_ARROW) {
            expr = parse_method_call_tail(p, expr);
            if (expr == NULL) return NULL;
        } else if (p->current.kind == TOKEN_LPAREN) {
            expr = parse_call_tail(p, expr);
            if (expr == NULL) return NULL;
        } else if (p->current.kind == TOKEN_LBRACKET) {
            expr = parse_index_tail(p, expr);
            if (expr == NULL) return NULL;
        } else {
            break;
        }
    }
    return expr;
}

static const SyntaxNode *parse_unary_expr(Parser *p) {
    SyntaxOperator op;
    switch (p->current.kind) {
    case TOKEN_MINUS: op = SYNTAX_OPERATOR_NEGATIVE; break;
    case TOKEN_BANG: op = SYNTAX_OPERATOR_LOGICAL_NOT; break;
    case TOKEN_TILDE: op = SYNTAX_OPERATOR_BITWISE_NOT; break;
    case TOKEN_STAR: op = SYNTAX_OPERATOR_DEREFERENCE; break;
    default: {
        const SyntaxNode *primary = parse_primary_expr(p);
        if (primary == NULL) {
            return NULL;
        }
        return parse_postfix_tail(p, primary);
    }
    }

    if (!enter_depth(p)) {
        return NULL;
    }
    size_t op_begin = p->current.span.begin;
    advance(p);
    const SyntaxNode *operand = parse_unary_expr(p);
    if (operand == NULL) {
        leave_depth(p);
        return NULL;
    }
    SyntaxUnaryExpr *u = (SyntaxUnaryExpr *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxUnaryExpr)
    );
    u->header.kind = SYNTAX_KIND_UNARY_EXPR;
    u->header.span.begin = op_begin;
    u->header.span.end = operand->span.end;
    u->op = op;
    u->operand = operand;
    leave_depth(p);
    return &u->header;
}

static const SyntaxNode *parse_cast_tail(Parser *p, const SyntaxNode *expr) {
    while (p->current.kind == TOKEN_KW_IS || p->current.kind == TOKEN_KW_AS) {
        Span op_span = p->current.span;
        bool is_op = (p->current.kind == TOKEN_KW_IS);
        advance(p);
        if (!expect_token(p, TOKEN_COLON_COLON, SYNTAX_ERROR_EXPECTED_DOUBLE_COLON, NULL)) {
            return NULL;
        }
        const SyntaxIdentifier *case_name = parse_identifier(p);
        if (case_name == NULL) {
            return NULL;
        }
        if (is_op) {
            SyntaxIsExpr *node = (SyntaxIsExpr *)ae_arena_calloc(
                p->arena, 1, sizeof(SyntaxIsExpr)
            );
            node->header.kind = SYNTAX_KIND_IS_EXPR;
            node->header.span = ae_span_merge(expr->span, case_name->header.span);
            node->expression = expr;
            node->op_span = op_span;
            node->case_name = case_name;
            expr = &node->header;
        } else {
            SyntaxAsExpr *node = (SyntaxAsExpr *)ae_arena_calloc(
                p->arena, 1, sizeof(SyntaxAsExpr)
            );
            node->header.kind = SYNTAX_KIND_AS_EXPR;
            node->header.span = ae_span_merge(expr->span, case_name->header.span);
            node->expression = expr;
            node->op_span = op_span;
            node->case_name = case_name;
            expr = &node->header;
        }
    }
    return expr;
}

static const SyntaxNode *parse_cast_expr(Parser *p) {
    const SyntaxNode *expr = parse_unary_expr(p);
    if (expr == NULL) {
        return NULL;
    }
    return parse_cast_tail(p, expr);
}

static const SyntaxNode *make_binary(
    Parser *p,
    const SyntaxNode *left,
    Token op,
    const SyntaxNode *right
) {
    SyntaxBinaryExpr *bin = (SyntaxBinaryExpr *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxBinaryExpr)
    );
    bin->header.kind = SYNTAX_KIND_BINARY_EXPR;
    bin->header.span = ae_span_merge(left->span, right->span);
    bin->left = left;
    bin->op = token_to_binary_op(op.kind);
    bin->op_span = op.span;
    bin->right = right;
    return &bin->header;
}

static const SyntaxNode *parse_mul_tail(Parser *p, const SyntaxNode *left) {
    while (p->current.kind == TOKEN_STAR || p->current.kind == TOKEN_SLASH ||
           p->current.kind == TOKEN_PERCENT) {
        Token op = p->current;
        advance(p);
        const SyntaxNode *right = parse_cast_expr(p);
        if (right == NULL) {
            return NULL;
        }
        left = make_binary(p, left, op, right);
    }
    return left;
}

static const SyntaxNode *parse_add_tail(Parser *p, const SyntaxNode *left) {
    while (p->current.kind == TOKEN_PLUS || p->current.kind == TOKEN_MINUS) {
        Token op = p->current;
        advance(p);
        const SyntaxNode *rhs = parse_cast_expr(p);
        if (rhs == NULL) return NULL;
        rhs = parse_mul_tail(p, rhs);
        if (rhs == NULL) return NULL;
        left = make_binary(p, left, op, rhs);
    }
    return left;
}

static const SyntaxNode *parse_shift_tail(Parser *p, const SyntaxNode *left) {
    while (p->current.kind == TOKEN_LESS_LESS || p->current.kind == TOKEN_GREATER_GREATER) {
        Token op = p->current;
        advance(p);
        const SyntaxNode *rhs = parse_cast_expr(p);
        if (rhs == NULL) return NULL;
        rhs = parse_mul_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_add_tail(p, rhs);
        if (rhs == NULL) return NULL;
        left = make_binary(p, left, op, rhs);
    }
    return left;
}

static const SyntaxNode *parse_bitand_tail(Parser *p, const SyntaxNode *left) {
    while (p->current.kind == TOKEN_AMP) {
        Token op = p->current;
        advance(p);
        const SyntaxNode *rhs = parse_cast_expr(p);
        if (rhs == NULL) return NULL;
        rhs = parse_mul_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_add_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_shift_tail(p, rhs);
        if (rhs == NULL) return NULL;
        left = make_binary(p, left, op, rhs);
    }
    return left;
}

static const SyntaxNode *parse_bitxor_tail(Parser *p, const SyntaxNode *left) {
    while (p->current.kind == TOKEN_CARET) {
        Token op = p->current;
        advance(p);
        const SyntaxNode *rhs = parse_cast_expr(p);
        if (rhs == NULL) return NULL;
        rhs = parse_mul_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_add_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_shift_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_bitand_tail(p, rhs);
        if (rhs == NULL) return NULL;
        left = make_binary(p, left, op, rhs);
    }
    return left;
}

static const SyntaxNode *parse_bitor_tail(Parser *p, const SyntaxNode *left) {
    while (p->current.kind == TOKEN_PIPE) {
        Token op = p->current;
        advance(p);
        const SyntaxNode *rhs = parse_cast_expr(p);
        if (rhs == NULL) return NULL;
        rhs = parse_mul_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_add_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_shift_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_bitand_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_bitxor_tail(p, rhs);
        if (rhs == NULL) return NULL;
        left = make_binary(p, left, op, rhs);
    }
    return left;
}

static const SyntaxNode *parse_relational_tail(Parser *p, const SyntaxNode *left) {
    if (is_comparison_op(p->current.kind)) {
        Token op = p->current;
        advance(p);
        const SyntaxNode *rhs = parse_cast_expr(p);
        if (rhs == NULL) return NULL;
        rhs = parse_mul_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_add_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_shift_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_bitand_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_bitxor_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_bitor_tail(p, rhs);
        if (rhs == NULL) return NULL;
        left = make_binary(p, left, op, rhs);
        if (is_comparison_op(p->current.kind)) {
            fail_span(p, SYNTAX_ERROR_CHAINED_COMPARISON, p->current.span);
            return NULL;
        }
    }
    return left;
}

static const SyntaxNode *parse_logand_tail(Parser *p, const SyntaxNode *left) {
    while (p->current.kind == TOKEN_AMP_AMP) {
        Token op = p->current;
        advance(p);
        const SyntaxNode *rhs = parse_cast_expr(p);
        if (rhs == NULL) return NULL;
        rhs = parse_mul_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_add_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_shift_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_bitand_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_bitxor_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_bitor_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_relational_tail(p, rhs);
        if (rhs == NULL) return NULL;
        left = make_binary(p, left, op, rhs);
    }
    return left;
}

static const SyntaxNode *parse_logor_tail(Parser *p, const SyntaxNode *left) {
    while (p->current.kind == TOKEN_PIPE_PIPE) {
        Token op = p->current;
        advance(p);
        const SyntaxNode *rhs = parse_cast_expr(p);
        if (rhs == NULL) return NULL;
        rhs = parse_mul_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_add_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_shift_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_bitand_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_bitxor_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_bitor_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_relational_tail(p, rhs);
        if (rhs == NULL) return NULL;
        rhs = parse_logand_tail(p, rhs);
        if (rhs == NULL) return NULL;
        left = make_binary(p, left, op, rhs);
    }
    return left;
}

static const SyntaxNode *parse_expr_from_primary(Parser *p, const SyntaxNode *primary) {
    const SyntaxNode *e = parse_postfix_tail(p, primary);
    if (e == NULL) return NULL;
    e = parse_cast_tail(p, e);
    if (e == NULL) return NULL;
    e = parse_mul_tail(p, e);
    if (e == NULL) return NULL;
    e = parse_add_tail(p, e);
    if (e == NULL) return NULL;
    e = parse_shift_tail(p, e);
    if (e == NULL) return NULL;
    e = parse_bitand_tail(p, e);
    if (e == NULL) return NULL;
    e = parse_bitxor_tail(p, e);
    if (e == NULL) return NULL;
    e = parse_bitor_tail(p, e);
    if (e == NULL) return NULL;
    e = parse_relational_tail(p, e);
    if (e == NULL) return NULL;
    e = parse_logand_tail(p, e);
    if (e == NULL) return NULL;
    return parse_logor_tail(p, e);
}

static const SyntaxNode *parse_expr(Parser *p) {
    const SyntaxNode *e = parse_unary_expr(p);
    if (e == NULL) return NULL;
    e = parse_cast_tail(p, e);
    if (e == NULL) return NULL;
    e = parse_mul_tail(p, e);
    if (e == NULL) return NULL;
    e = parse_add_tail(p, e);
    if (e == NULL) return NULL;
    e = parse_shift_tail(p, e);
    if (e == NULL) return NULL;
    e = parse_bitand_tail(p, e);
    if (e == NULL) return NULL;
    e = parse_bitxor_tail(p, e);
    if (e == NULL) return NULL;
    e = parse_bitor_tail(p, e);
    if (e == NULL) return NULL;
    e = parse_relational_tail(p, e);
    if (e == NULL) return NULL;
    e = parse_logand_tail(p, e);
    if (e == NULL) return NULL;
    return parse_logor_tail(p, e);
}

static const SyntaxNode *parse_type_or_expr(Parser *p, SyntaxDiagnosticCode empty_err) {
    if (p->current.kind == TOKEN_AMP) {
        return parse_amp_type(p);
    }
    if (p->current.kind == TOKEN_LBRACKET) {
        const SyntaxArrayType *arr = parse_array_type(p);
        if (arr == NULL) {
            return NULL;
        }
        if (p->current.kind == TOKEN_LBRACE) {
            const SyntaxCompositeLiteralExpr *lit =
                parse_composite_literal_tail(p, &arr->header);
            if (lit == NULL) {
                return NULL;
            }
            return parse_expr_from_primary(p, &lit->header);
        }
        return &arr->header;
    }
    if (!is_expr_start(p->current.kind)) {
        fail_expected(p, empty_err);
        return NULL;
    }
    return parse_expr(p);
}

/* Statements */

static const SyntaxBlockStmt *parse_block_stmt(Parser *p) {
    if (!enter_depth(p)) {
        return NULL;
    }
    if (p->current.kind != TOKEN_LBRACE) {
        fail_expected(p, SYNTAX_ERROR_EXPECTED_LEFT_BRACE);
        leave_depth(p);
        return NULL;
    }
    size_t lb_begin = p->current.span.begin;
    advance(p);
    SyntaxNodeVector stmts = syntax_node_vector_make(p->scratch);
    while (p->current.kind != TOKEN_RBRACE && p->current.kind != TOKEN_EOF) {
        const SyntaxNode *st = parse_stmt(p);
        if (st == NULL) {
            leave_depth(p);
            return NULL;
        }
        syntax_node_vector_push(&stmts, st);
    }
    if (p->current.kind != TOKEN_RBRACE) {
        fail_expected(p, SYNTAX_ERROR_EXPECTED_RIGHT_BRACE);
        leave_depth(p);
        return NULL;
    }
    size_t rb_end = p->current.span.end;
    advance(p);

    SyntaxBlockStmt *blk = (SyntaxBlockStmt *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxBlockStmt)
    );
    blk->header.kind = SYNTAX_KIND_BLOCK_STMT;
    blk->header.span.begin = lb_begin;
    blk->header.span.end = rb_end;
    blk->statements = finalize_nodes(p, &stmts);
    leave_depth(p);
    return blk;
}

static const SyntaxIfStmt *parse_if_stmt(Parser *p) {
    if (!enter_depth(p)) {
        return NULL;
    }
    size_t if_begin = p->current.span.begin;
    advance(p); /* 'if' */
    if (!expect_token(p, TOKEN_LPAREN, SYNTAX_ERROR_EXPECTED_LEFT_PAREN, NULL)) {
        leave_depth(p);
        return NULL;
    }
    const SyntaxNode *cond = parse_expr(p);
    if (cond == NULL) {
        leave_depth(p);
        return NULL;
    }
    if (!expect_token(p, TOKEN_RPAREN, SYNTAX_ERROR_EXPECTED_RIGHT_PAREN, NULL)) {
        leave_depth(p);
        return NULL;
    }
    const SyntaxBlockStmt *then_blk = parse_block_stmt(p);
    if (then_blk == NULL) {
        leave_depth(p);
        return NULL;
    }
    size_t end_pos = then_blk->header.span.end;
    const SyntaxNode *else_branch = NULL;
    if (p->current.kind == TOKEN_KW_ELSE) {
        advance(p);
        if (p->current.kind == TOKEN_KW_IF) {
            const SyntaxIfStmt *elif = parse_if_stmt(p);
            if (elif == NULL) {
                leave_depth(p);
                return NULL;
            }
            else_branch = &elif->header;
            end_pos = elif->header.span.end;
        } else {
            const SyntaxBlockStmt *eb = parse_block_stmt(p);
            if (eb == NULL) {
                leave_depth(p);
                return NULL;
            }
            else_branch = &eb->header;
            end_pos = eb->header.span.end;
        }
    }

    SyntaxIfStmt *node = (SyntaxIfStmt *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxIfStmt)
    );
    node->header.kind = SYNTAX_KIND_IF_STMT;
    node->header.span.begin = if_begin;
    node->header.span.end = end_pos;
    node->condition = cond;
    node->then_branch = then_blk;
    node->else_branch = else_branch;
    leave_depth(p);
    return node;
}

static const SyntaxNode *parse_let_stmt(Parser *p) {
    Span kw = p->current.span;
    advance(p);
    const SyntaxIdentifier *name = parse_identifier(p);
    if (name == NULL) return NULL;
    const SyntaxNode *type = NULL;
    if (p->current.kind == TOKEN_COLON) {
        advance(p);
        type = parse_type(p);
        if (type == NULL) return NULL;
    }
    if (!expect_token(p, TOKEN_EQUAL, SYNTAX_ERROR_EXPECTED_EQUAL, NULL)) return NULL;
    bool is_var_storage = false;
    Span var_span = {0, 0};
    if (p->current.kind == TOKEN_KW_VAR) {
        is_var_storage = true;
        var_span = p->current.span;
        advance(p);
    }
    const SyntaxNode *init = parse_expr(p);
    if (init == NULL) return NULL;
    Span semi = {0, 0};
    if (!expect_token(p, TOKEN_SEMICOLON, SYNTAX_ERROR_EXPECTED_SEMICOLON, &semi)) return NULL;

    SyntaxLetStmt *st = (SyntaxLetStmt *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxLetStmt)
    );
    st->header.kind = SYNTAX_KIND_LET_STMT;
    st->header.span = ae_span_merge(kw, semi);
    st->name = name;
    st->type = type;
    st->initializer = init;
    st->is_var_storage = is_var_storage;
    st->var_span = var_span;
    return &st->header;
}

static const SyntaxNode *parse_set_stmt(Parser *p) {
    Span kw = p->current.span;
    advance(p);
    const SyntaxNode *lhs = parse_expr(p);
    if (lhs == NULL) return NULL;
    if (!expect_token(p, TOKEN_EQUAL, SYNTAX_ERROR_EXPECTED_EQUAL, NULL)) return NULL;
    const SyntaxNode *rhs = parse_expr(p);
    if (rhs == NULL) return NULL;
    Span semi = {0, 0};
    if (!expect_token(p, TOKEN_SEMICOLON, SYNTAX_ERROR_EXPECTED_SEMICOLON, &semi)) return NULL;

    SyntaxSetStmt *st = (SyntaxSetStmt *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxSetStmt)
    );
    st->header.kind = SYNTAX_KIND_SET_STMT;
    st->header.span = ae_span_merge(kw, semi);
    st->lhs = lhs;
    st->rhs = rhs;
    return &st->header;
}

static const SyntaxMatchCase *parse_match_case(Parser *p) {
    Span cc_span = {0, 0};
    if (!expect_token(p, TOKEN_COLON_COLON, SYNTAX_ERROR_EXPECTED_DOUBLE_COLON, &cc_span)) {
        return NULL;
    }
    const SyntaxIdentifier *case_name = parse_identifier(p);
    if (case_name == NULL) {
        return NULL;
    }
    Span end_span = case_name->header.span;
    const SyntaxIdentifier *binding_name = NULL;
    if (p->current.kind == TOKEN_KW_AS) {
        advance(p);
        binding_name = parse_identifier(p);
        if (binding_name == NULL) {
            return NULL;
        }
        end_span = binding_name->header.span;
    }
    SyntaxMatchCase *mc = (SyntaxMatchCase *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxMatchCase)
    );
    mc->header.kind = SYNTAX_KIND_MATCH_CASE;
    mc->header.span = ae_span_merge(cc_span, end_span);
    mc->case_name = case_name;
    mc->binding_name = binding_name;
    return mc;
}

static const SyntaxMatchArm *parse_match_arm(Parser *p) {
    SyntaxNodeVector cases = syntax_node_vector_make(p->scratch);
    for (;;) {
        const SyntaxMatchCase *mc = parse_match_case(p);
        if (mc == NULL) {
            return NULL;
        }
        syntax_node_vector_push(&cases, &mc->header);
        if (p->current.kind != TOKEN_COMMA) {
            break;
        }
        Span comma = p->current.span;
        advance(p);
        if (p->current.kind == TOKEN_LBRACE) {
            fail_span(p, SYNTAX_ERROR_TRAILING_COMMA, comma);
            return NULL;
        }
    }
    const SyntaxBlockStmt *body = parse_block_stmt(p);
    if (body == NULL) {
        return NULL;
    }
    SyntaxMatchArm *arm = (SyntaxMatchArm *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxMatchArm)
    );
    arm->header.kind = SYNTAX_KIND_MATCH_ARM;
    arm->header.span = ae_span_merge(cases.data[0]->span, body->header.span);
    arm->cases = finalize_nodes(p, &cases);
    arm->body = body;
    return arm;
}

static const SyntaxNode *parse_match_stmt(Parser *p) {
    if (!enter_depth(p)) return NULL;
    size_t kw_begin = p->current.span.begin;
    advance(p); /* 'match' */
    if (!expect_token(p, TOKEN_LPAREN, SYNTAX_ERROR_EXPECTED_LEFT_PAREN, NULL)) {
        leave_depth(p);
        return NULL;
    }
    const SyntaxNode *expr = parse_expr(p);
    if (expr == NULL) {
        leave_depth(p);
        return NULL;
    }
    if (!expect_token(p, TOKEN_RPAREN, SYNTAX_ERROR_EXPECTED_RIGHT_PAREN, NULL)) {
        leave_depth(p);
        return NULL;
    }
    SyntaxNodeVector arms = syntax_node_vector_make(p->scratch);
    do {
        const SyntaxMatchArm *arm = parse_match_arm(p);
        if (arm == NULL) {
            leave_depth(p);
            return NULL;
        }
        syntax_node_vector_push(&arms, &arm->header);
    } while (p->current.kind == TOKEN_COLON_COLON);

    size_t end_pos = arms.data[arms.count - 1]->span.end;
    const SyntaxBlockStmt *else_branch = NULL;
    if (p->current.kind == TOKEN_KW_ELSE) {
        advance(p);
        else_branch = parse_block_stmt(p);
        if (else_branch == NULL) {
            leave_depth(p);
            return NULL;
        }
        end_pos = else_branch->header.span.end;
    }

    SyntaxMatchStmt *st = (SyntaxMatchStmt *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxMatchStmt)
    );
    st->header.kind = SYNTAX_KIND_MATCH_STMT;
    st->header.span.begin = kw_begin;
    st->header.span.end = end_pos;
    st->expression = expr;
    st->arms = finalize_nodes(p, &arms);
    st->else_branch = else_branch;
    leave_depth(p);
    return &st->header;
}

static const SyntaxNode *parse_while_stmt(Parser *p) {
    if (!enter_depth(p)) return NULL;
    size_t kw_begin = p->current.span.begin;
    advance(p);
    if (!expect_token(p, TOKEN_LPAREN, SYNTAX_ERROR_EXPECTED_LEFT_PAREN, NULL)) {
        leave_depth(p);
        return NULL;
    }
    const SyntaxNode *cond = parse_expr(p);
    if (cond == NULL) {
        leave_depth(p);
        return NULL;
    }
    if (!expect_token(p, TOKEN_RPAREN, SYNTAX_ERROR_EXPECTED_RIGHT_PAREN, NULL)) {
        leave_depth(p);
        return NULL;
    }
    const SyntaxBlockStmt *body = parse_block_stmt(p);
    if (body == NULL) {
        leave_depth(p);
        return NULL;
    }
    SyntaxWhileStmt *st = (SyntaxWhileStmt *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxWhileStmt)
    );
    st->header.kind = SYNTAX_KIND_WHILE_STMT;
    st->header.span.begin = kw_begin;
    st->header.span.end = body->header.span.end;
    st->condition = cond;
    st->body = body;
    leave_depth(p);
    return &st->header;
}

static const SyntaxNode *parse_defer_stmt(Parser *p) {
    if (!enter_depth(p)) return NULL;
    size_t kw_begin = p->current.span.begin;
    advance(p);
    if (!is_stmt_start(p->current.kind)) {
        fail_expected(p, SYNTAX_ERROR_EXPECTED_STATEMENT);
        leave_depth(p);
        return NULL;
    }
    const SyntaxNode *inner = parse_stmt(p);
    if (inner == NULL) {
        leave_depth(p);
        return NULL;
    }
    SyntaxDeferStmt *st = (SyntaxDeferStmt *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxDeferStmt)
    );
    st->header.kind = SYNTAX_KIND_DEFER_STMT;
    st->header.span.begin = kw_begin;
    st->header.span.end = inner->span.end;
    st->statement = inner;
    leave_depth(p);
    return &st->header;
}

static const SyntaxNode *parse_jump_or_expr_stmt(Parser *p) {
    switch (p->current.kind) {
    case TOKEN_KW_BREAK: {
        Span kw = p->current.span;
        advance(p);
        Span semi = {0, 0};
        if (!expect_token(p, TOKEN_SEMICOLON, SYNTAX_ERROR_EXPECTED_SEMICOLON, &semi)) return NULL;
        SyntaxBreakStmt *st = (SyntaxBreakStmt *)ae_arena_calloc(
            p->arena, 1, sizeof(SyntaxBreakStmt)
        );
        st->header.kind = SYNTAX_KIND_BREAK_STMT;
        st->header.span = ae_span_merge(kw, semi);
        return &st->header;
    }
    case TOKEN_KW_CONTINUE: {
        Span kw = p->current.span;
        advance(p);
        Span semi = {0, 0};
        if (!expect_token(p, TOKEN_SEMICOLON, SYNTAX_ERROR_EXPECTED_SEMICOLON, &semi)) return NULL;
        SyntaxContinueStmt *st = (SyntaxContinueStmt *)ae_arena_calloc(
            p->arena, 1, sizeof(SyntaxContinueStmt)
        );
        st->header.kind = SYNTAX_KIND_CONTINUE_STMT;
        st->header.span = ae_span_merge(kw, semi);
        return &st->header;
    }
    case TOKEN_KW_RETURN: {
        Span kw = p->current.span;
        advance(p);
        const SyntaxNode *val = NULL;
        if (p->current.kind != TOKEN_SEMICOLON) {
            val = parse_expr(p);
            if (val == NULL) return NULL;
        }
        Span semi = {0, 0};
        if (!expect_token(p, TOKEN_SEMICOLON, SYNTAX_ERROR_EXPECTED_SEMICOLON, &semi)) return NULL;
        SyntaxReturnStmt *st = (SyntaxReturnStmt *)ae_arena_calloc(
            p->arena, 1, sizeof(SyntaxReturnStmt)
        );
        st->header.kind = SYNTAX_KIND_RETURN_STMT;
        st->header.span = ae_span_merge(kw, semi);
        st->value = val;
        return &st->header;
    }
    default: {
        if (!is_expr_start(p->current.kind)) {
            fail_expected(p, SYNTAX_ERROR_EXPECTED_STATEMENT);
            return NULL;
        }
        const SyntaxNode *expr = parse_expr(p);
        if (expr == NULL) return NULL;
        Span semi = {0, 0};
        if (!expect_token(p, TOKEN_SEMICOLON, SYNTAX_ERROR_EXPECTED_SEMICOLON, &semi)) return NULL;
        SyntaxExprStmt *st = (SyntaxExprStmt *)ae_arena_calloc(
            p->arena, 1, sizeof(SyntaxExprStmt)
        );
        st->header.kind = SYNTAX_KIND_EXPR_STMT;
        st->header.span = ae_span_merge(expr->span, semi);
        st->expression = expr;
        return &st->header;
    }
    }
}

static const SyntaxNode *parse_stmt(Parser *p) {
    switch (p->current.kind) {
    case TOKEN_LBRACE: {
        const SyntaxBlockStmt *blk = parse_block_stmt(p);
        return blk != NULL ? &blk->header : NULL;
    }
    case TOKEN_KW_LET:
        return parse_let_stmt(p);
    case TOKEN_KW_SET:
        return parse_set_stmt(p);
    case TOKEN_KW_IF: {
        const SyntaxIfStmt *st = parse_if_stmt(p);
        return st != NULL ? &st->header : NULL;
    }
    case TOKEN_KW_MATCH:
        return parse_match_stmt(p);
    case TOKEN_KW_WHILE:
        return parse_while_stmt(p);
    case TOKEN_KW_DEFER:
        return parse_defer_stmt(p);
    default:
        return parse_jump_or_expr_stmt(p);
    }
}

/* Declarations */

static bool parse_generic_parameter_list(Parser *p, SyntaxNodeSlice *out_params) {
    if (p->current.kind != TOKEN_DOLLAR) {
        *out_params = ae_syntax_node_slice_make(NULL, 0);
        return true;
    }
    advance(p); /* '$' */
    if (!expect_token(p, TOKEN_LBRACKET, SYNTAX_ERROR_EXPECTED_LEFT_BRACKET, NULL)) {
        return false;
    }
    if (p->current.kind == TOKEN_RBRACKET) {
        fail_expected(p, SYNTAX_ERROR_EXPECTED_GENERIC_PARAMETER);
        return false;
    }
    SyntaxNodeVector params = syntax_node_vector_make(p->scratch);
    for (;;) {
        SyntaxNodeSlice anns = {NULL, 0};
        Span first_ann = {0, 0};
        bool has_anns = (p->current.kind == TOKEN_AT);
        if (!parse_annotations(p, &anns, &first_ann)) {
            return false;
        }
        if (p->current.kind != TOKEN_IDENTIFIER) {
            fail_expected(p, has_anns ? SYNTAX_ERROR_EXPECTED_IDENTIFIER
                                      : SYNTAX_ERROR_EXPECTED_GENERIC_PARAMETER);
            return false;
        }
        const SyntaxIdentifier *name = make_identifier(p, p->current.span);
        advance(p);
        Span start_span = has_anns ? first_ann : name->header.span;
        Span end_span = name->header.span;

        const SyntaxNode *type = NULL;
        if (p->current.kind == TOKEN_COLON) {
            advance(p);
            type = parse_type(p);
            if (type == NULL) return false;
            end_span = type->span;
        }

        SyntaxGenericParameter *gp = (SyntaxGenericParameter *)ae_arena_calloc(
            p->arena, 1, sizeof(SyntaxGenericParameter)
        );
        gp->header.kind = SYNTAX_KIND_GENERIC_PARAMETER;
        gp->header.span = ae_span_merge(start_span, end_span);
        gp->annotations = anns;
        gp->name = name;
        gp->type = type;
        syntax_node_vector_push(&params, &gp->header);

        if (p->current.kind == TOKEN_COMMA) {
            Span comma = p->current.span;
            advance(p);
            if (p->current.kind == TOKEN_RBRACKET) {
                fail_span(p, SYNTAX_ERROR_TRAILING_COMMA, comma);
                return false;
            }
            continue;
        }
        if (p->current.kind == TOKEN_RBRACKET) {
            break;
        }
        if (p->current.kind == TOKEN_IDENTIFIER || p->current.kind == TOKEN_AT) {
            fail_expected(p, SYNTAX_ERROR_EXPECTED_COMMA);
        } else {
            fail_expected(p, SYNTAX_ERROR_EXPECTED_RIGHT_BRACKET);
        }
        return false;
    }
    if (!expect_token(p, TOKEN_RBRACKET, SYNTAX_ERROR_EXPECTED_RIGHT_BRACKET, NULL)) {
        return false;
    }
    *out_params = finalize_nodes(p, &params);
    return true;
}

static bool is_associated_prefix(const Parser *p, bool allow_generic_after_name) {
    if (p->current.kind != TOKEN_IDENTIFIER) {
        return false;
    }
    Scanner copy = p->scanner;
    Token t1 = ae_scanner_next(&copy, NULL);
    if (t1.kind == TOKEN_COLON_COLON) {
        return true;
    }
    if (t1.kind != TOKEN_DOLLAR) {
        return false;
    }
    /* Only an associated binding can have '$' after its first name. */
    if (!allow_generic_after_name) return true;
    if (ae_scanner_next(&copy, NULL).kind != TOKEN_LBRACKET) return false;

    /* Only a plain identifier list can be shared with a generic function. */
    for (;;) {
        if (ae_scanner_next(&copy, NULL).kind != TOKEN_IDENTIFIER) return false;
        Token sep = ae_scanner_next(&copy, NULL);
        if (sep.kind == TOKEN_RBRACKET) {
            return ae_scanner_next(&copy, NULL).kind == TOKEN_COLON_COLON;
        }
        if (sep.kind != TOKEN_COMMA) return false;
    }
}

static const SyntaxAssociated *parse_associated(Parser *p) {
    const SyntaxIdentifier *type_name = parse_identifier(p);
    if (type_name == NULL) return NULL;
    Span end_span = type_name->header.span;
    SyntaxNodeVector gnames = syntax_node_vector_make(p->scratch);

    if (p->current.kind == TOKEN_DOLLAR) {
        advance(p);
        if (!expect_token(p, TOKEN_LBRACKET, SYNTAX_ERROR_EXPECTED_LEFT_BRACKET, NULL)) {
            return NULL;
        }
        if (p->current.kind == TOKEN_RBRACKET) {
            fail_expected(p, SYNTAX_ERROR_EXPECTED_IDENTIFIER);
            return NULL;
        }
        for (;;) {
            const SyntaxIdentifier *gn = parse_identifier(p);
            if (gn == NULL) return NULL;
            syntax_node_vector_push(&gnames, &gn->header);
            if (p->current.kind == TOKEN_COMMA) {
                Span comma = p->current.span;
                advance(p);
                if (p->current.kind == TOKEN_RBRACKET) {
                    fail_span(p, SYNTAX_ERROR_TRAILING_COMMA, comma);
                    return NULL;
                }
                continue;
            }
            if (p->current.kind == TOKEN_RBRACKET) {
                break;
            }
            if (p->current.kind == TOKEN_IDENTIFIER) {
                fail_expected(p, SYNTAX_ERROR_EXPECTED_COMMA);
            } else {
                fail_expected(p, SYNTAX_ERROR_EXPECTED_RIGHT_BRACKET);
            }
            return NULL;
        }
        if (!expect_token(p, TOKEN_RBRACKET, SYNTAX_ERROR_EXPECTED_RIGHT_BRACKET, &end_span)) {
            return NULL;
        }
    }

    if (!expect_token(p, TOKEN_COLON_COLON, SYNTAX_ERROR_EXPECTED_DOUBLE_COLON, NULL)) {
        return NULL;
    }

    SyntaxAssociated *assoc = (SyntaxAssociated *)ae_arena_calloc(
        p->arena, 1, sizeof(SyntaxAssociated)
    );
    assoc->header.kind = SYNTAX_KIND_ASSOCIATED;
    assoc->header.span = ae_span_merge(type_name->header.span, end_span);
    assoc->type_name = type_name;
    assoc->generic_names = finalize_nodes(p, &gnames);
    return assoc;
}

static bool parse_fields_body(Parser *p, SyntaxNodeSlice *out_fields, bool *out_has_body, Span *out_end) {
    if (p->current.kind == TOKEN_SEMICOLON) {
        *out_end = p->current.span;
        advance(p);
        *out_fields = ae_syntax_node_slice_make(NULL, 0);
        *out_has_body = false;
        return true;
    }
    if (p->current.kind != TOKEN_LBRACE) {
        fail_unexpected(p);
        return false;
    }
    advance(p); /* '{' */
    *out_has_body = true;

    SyntaxNodeVector fields = syntax_node_vector_make(p->scratch);
    while (p->current.kind != TOKEN_RBRACE && p->current.kind != TOKEN_EOF) {
        SyntaxNodeSlice anns = {NULL, 0};
        Span first_ann = {0, 0};
        bool has_anns = (p->current.kind == TOKEN_AT);
        if (!parse_annotations(p, &anns, &first_ann)) return false;
        const SyntaxIdentifier *fname = parse_identifier(p);
        if (fname == NULL) return false;
        if (!expect_token(p, TOKEN_COLON, SYNTAX_ERROR_EXPECTED_COLON, NULL)) return false;
        const SyntaxNode *ftype = parse_type(p);
        if (ftype == NULL) return false;

        SyntaxField *f = (SyntaxField *)ae_arena_calloc(p->arena, 1, sizeof(SyntaxField));
        f->header.kind = SYNTAX_KIND_FIELD;
        f->header.span = ae_span_merge(has_anns ? first_ann : fname->header.span, ftype->span);
        f->annotations = anns;
        f->name = fname;
        f->type = ftype;
        syntax_node_vector_push(&fields, &f->header);

        if (p->current.kind == TOKEN_COMMA) {
            advance(p);
            continue;
        }
        if (p->current.kind == TOKEN_RBRACE) {
            break;
        }
        if (p->current.kind == TOKEN_IDENTIFIER || p->current.kind == TOKEN_AT) {
            fail_expected(p, SYNTAX_ERROR_EXPECTED_COMMA);
        } else {
            fail_expected(p, SYNTAX_ERROR_EXPECTED_RIGHT_BRACE);
        }
        return false;
    }

    if (!expect_token(p, TOKEN_RBRACE, SYNTAX_ERROR_EXPECTED_RIGHT_BRACE, out_end)) {
        return false;
    }
    *out_fields = finalize_nodes(p, &fields);
    return true;
}

static const SyntaxNode *parse_static_require(Parser *p, Span keyword) {
    if (!expect_token(p, TOKEN_LPAREN, SYNTAX_ERROR_EXPECTED_LEFT_PAREN, NULL)) {
        return NULL;
    }
    const SyntaxNode *condition = parse_expr(p);
    if (condition == NULL) return NULL;
    Span end;
    if (!expect_token(p, TOKEN_RPAREN, SYNTAX_ERROR_EXPECTED_RIGHT_PAREN, &end)) {
        return NULL;
    }
    SyntaxStaticRequire *clause = ae_arena_calloc(p->arena, 1, sizeof(*clause));
    clause->header.kind = SYNTAX_KIND_STATIC_REQUIRE;
    clause->header.span = ae_span_merge(keyword, end);
    clause->condition = condition;
    return &clause->header;
}

static const SyntaxNode *parse_capability_require(Parser *p, Span keyword) {
    const SyntaxIdentifier *type_name = parse_identifier(p);
    if (type_name == NULL) return NULL;
    if (!expect_token(p, TOKEN_COLON_COLON, SYNTAX_ERROR_EXPECTED_DOUBLE_COLON, NULL)) {
        return NULL;
    }
    const SyntaxIdentifier *func_name = parse_identifier(p);
    if (func_name == NULL) return NULL;
    SyntaxNodeSlice types;
    SignatureTail tail;
    if (!parse_type_signature(p, &types, &tail)) return NULL;

    SyntaxCapabilityRequire *rc = ae_arena_calloc(p->arena, 1, sizeof(*rc));
    rc->header.kind = SYNTAX_KIND_CAPABILITY_REQUIRE;
    rc->header.span = ae_span_merge(keyword, tail.end);
    rc->type_name = type_name;
    rc->function_name = func_name;
    rc->parameter_types = types;
    rc->calling_convention = tail.calling_convention;
    rc->return_kind = tail.return_kind;
    rc->return_type = tail.return_type;
    return &rc->header;
}

static bool parse_requirements(Parser *p, bool allow_capabilities, SyntaxNodeSlice *out) {
    SyntaxNodeVector clauses = syntax_node_vector_make(p->scratch);
    while (p->current.kind == TOKEN_KW_REQUIRE) {
        Span keyword = p->current.span;
        advance(p);
        const SyntaxNode *clause;
        if (!allow_capabilities || p->current.kind == TOKEN_LPAREN) {
            clause = parse_static_require(p, keyword);
        } else if (p->current.kind == TOKEN_IDENTIFIER) {
            clause = parse_capability_require(p, keyword);
        } else {
            fail_unexpected(p);
            return false;
        }
        if (clause == NULL) return false;
        syntax_node_vector_push(&clauses, clause);
    }
    *out = finalize_nodes(p, &clauses);
    return true;
}

static const SyntaxNode *parse_decl(Parser *p) {
    SyntaxNodeSlice anns = {NULL, 0};
    Span first_ann = {0, 0};
    bool has_anns = (p->current.kind == TOKEN_AT);
    if (!parse_annotations(p, &anns, &first_ann)) {
        return NULL;
    }

    Span start_span = has_anns ? first_ann : p->current.span;

    switch (p->current.kind) {
    case TOKEN_KW_STRUCT:
    case TOKEN_KW_UNION: {
        bool is_struct = (p->current.kind == TOKEN_KW_STRUCT);
        advance(p);
        const SyntaxIdentifier *name = parse_identifier(p);
        if (name == NULL) return NULL;
        SyntaxNodeSlice gparams = {NULL, 0};
        if (!parse_generic_parameter_list(p, &gparams)) return NULL;
        SyntaxNodeSlice reqs;
        if (!parse_requirements(p, false, &reqs)) return NULL;
        SyntaxNodeSlice fields = {NULL, 0};
        bool has_body = false;
        Span end_span = {0, 0};
        if (!parse_fields_body(p, &fields, &has_body, &end_span)) return NULL;

        if (is_struct) {
            SyntaxStructDecl *d = (SyntaxStructDecl *)ae_arena_calloc(
                p->arena, 1, sizeof(SyntaxStructDecl)
            );
            d->header.kind = SYNTAX_KIND_STRUCT_DECL;
            d->header.span = ae_span_merge(start_span, end_span);
            d->annotations = anns;
            d->name = name;
            d->generic_parameters = gparams;
            d->require_clauses = reqs;
            d->fields = fields;
            d->has_body = has_body;
            return &d->header;
        }
        SyntaxUnionDecl *d = (SyntaxUnionDecl *)ae_arena_calloc(
            p->arena, 1, sizeof(SyntaxUnionDecl)
        );
        d->header.kind = SYNTAX_KIND_UNION_DECL;
        d->header.span = ae_span_merge(start_span, end_span);
        d->annotations = anns;
        d->name = name;
        d->generic_parameters = gparams;
        d->require_clauses = reqs;
        d->fields = fields;
        d->has_body = has_body;
        return &d->header;
    }
    case TOKEN_KW_VARIANT: {
        advance(p);
        const SyntaxIdentifier *name = parse_identifier(p);
        if (name == NULL) return NULL;
        SyntaxNodeSlice gparams = {NULL, 0};
        if (!parse_generic_parameter_list(p, &gparams)) return NULL;
        if (!expect_token(p, TOKEN_COLON, SYNTAX_ERROR_EXPECTED_COLON, NULL)) return NULL;
        const SyntaxNode *tag_type = parse_type(p);
        if (tag_type == NULL) return NULL;
        SyntaxNodeSlice reqs;
        if (!parse_requirements(p, false, &reqs)) return NULL;

        SyntaxNodeSlice cases = {NULL, 0};
        bool has_body = false;
        Span end_span = {0, 0};
        if (p->current.kind == TOKEN_SEMICOLON) {
            end_span = p->current.span;
            advance(p);
        } else if (p->current.kind == TOKEN_LBRACE) {
            advance(p);
            has_body = true;
            SyntaxNodeVector vec = syntax_node_vector_make(p->scratch);
            while (p->current.kind != TOKEN_RBRACE && p->current.kind != TOKEN_EOF) {
                SyntaxNodeSlice canns = {NULL, 0};
                Span cf = {0, 0};
                bool chas = (p->current.kind == TOKEN_AT);
                if (!parse_annotations(p, &canns, &cf)) return NULL;
                const SyntaxIdentifier *cname = parse_identifier(p);
                if (cname == NULL) return NULL;
                Span cend = cname->header.span;
                const SyntaxNode *payload = NULL;
                if (p->current.kind == TOKEN_COLON) {
                    advance(p);
                    payload = parse_type(p);
                    if (payload == NULL) return NULL;
                    cend = payload->span;
                }
                SyntaxVariantCase *vc = (SyntaxVariantCase *)ae_arena_calloc(
                    p->arena, 1, sizeof(SyntaxVariantCase)
                );
                vc->header.kind = SYNTAX_KIND_VARIANT_CASE;
                vc->header.span = ae_span_merge(chas ? cf : cname->header.span, cend);
                vc->annotations = canns;
                vc->name = cname;
                vc->payload_type = payload;
                syntax_node_vector_push(&vec, &vc->header);

                if (p->current.kind == TOKEN_COMMA) {
                    advance(p);
                    continue;
                }
                if (p->current.kind == TOKEN_RBRACE) {
                    break;
                }
                if (p->current.kind == TOKEN_IDENTIFIER || p->current.kind == TOKEN_AT) {
                    fail_expected(p, SYNTAX_ERROR_EXPECTED_COMMA);
                } else {
                    fail_expected(p, SYNTAX_ERROR_EXPECTED_RIGHT_BRACE);
                }
                return NULL;
            }
            if (!expect_token(p, TOKEN_RBRACE, SYNTAX_ERROR_EXPECTED_RIGHT_BRACE, &end_span)) {
                return NULL;
            }
            cases = finalize_nodes(p, &vec);
        } else {
            fail_unexpected(p);
            return NULL;
        }

        SyntaxVariantDecl *d = (SyntaxVariantDecl *)ae_arena_calloc(
            p->arena, 1, sizeof(SyntaxVariantDecl)
        );
        d->header.kind = SYNTAX_KIND_VARIANT_DECL;
        d->header.span = ae_span_merge(start_span, end_span);
        d->annotations = anns;
        d->name = name;
        d->generic_parameters = gparams;
        d->tag_type = tag_type;
        d->require_clauses = reqs;
        d->cases = cases;
        d->has_body = has_body;
        return &d->header;
    }
    case TOKEN_KW_ENUM: {
        advance(p);
        const SyntaxIdentifier *name = parse_identifier(p);
        if (name == NULL) return NULL;
        if (!expect_token(p, TOKEN_COLON, SYNTAX_ERROR_EXPECTED_COLON, NULL)) return NULL;
        const SyntaxNode *underlying = parse_type(p);
        if (underlying == NULL) return NULL;

        SyntaxNodeSlice members = {NULL, 0};
        bool has_body = false;
        Span end_span = {0, 0};
        if (p->current.kind == TOKEN_SEMICOLON) {
            end_span = p->current.span;
            advance(p);
        } else if (p->current.kind == TOKEN_LBRACE) {
            advance(p);
            has_body = true;
            SyntaxNodeVector vec = syntax_node_vector_make(p->scratch);
            while (p->current.kind != TOKEN_RBRACE && p->current.kind != TOKEN_EOF) {
                SyntaxNodeSlice manns = {NULL, 0};
                Span mf = {0, 0};
                bool mhas = (p->current.kind == TOKEN_AT);
                if (!parse_annotations(p, &manns, &mf)) return NULL;
                const SyntaxIdentifier *mname = parse_identifier(p);
                if (mname == NULL) return NULL;
                Span mend = mname->header.span;
                const SyntaxNode *val = NULL;
                if (p->current.kind == TOKEN_EQUAL) {
                    advance(p);
                    val = parse_expr(p);
                    if (val == NULL) return NULL;
                    mend = val->span;
                }
                SyntaxEnumMember *em = (SyntaxEnumMember *)ae_arena_calloc(
                    p->arena, 1, sizeof(SyntaxEnumMember)
                );
                em->header.kind = SYNTAX_KIND_ENUM_MEMBER;
                em->header.span = ae_span_merge(mhas ? mf : mname->header.span, mend);
                em->annotations = manns;
                em->name = mname;
                em->value = val;
                syntax_node_vector_push(&vec, &em->header);

                if (p->current.kind == TOKEN_COMMA) {
                    advance(p);
                    continue;
                }
                if (p->current.kind == TOKEN_RBRACE) {
                    break;
                }
                if (p->current.kind == TOKEN_IDENTIFIER || p->current.kind == TOKEN_AT) {
                    fail_expected(p, SYNTAX_ERROR_EXPECTED_COMMA);
                } else {
                    fail_expected(p, SYNTAX_ERROR_EXPECTED_RIGHT_BRACE);
                }
                return NULL;
            }
            if (!expect_token(p, TOKEN_RBRACE, SYNTAX_ERROR_EXPECTED_RIGHT_BRACE, &end_span)) {
                return NULL;
            }
            members = finalize_nodes(p, &vec);
        } else {
            fail_unexpected(p);
            return NULL;
        }

        SyntaxEnumDecl *d = (SyntaxEnumDecl *)ae_arena_calloc(
            p->arena, 1, sizeof(SyntaxEnumDecl)
        );
        d->header.kind = SYNTAX_KIND_ENUM_DECL;
        d->header.span = ae_span_merge(start_span, end_span);
        d->annotations = anns;
        d->name = name;
        d->underlying_type = underlying;
        d->members = members;
        d->has_body = has_body;
        return &d->header;
    }
    case TOKEN_KW_LET: {
        advance(p);
        const SyntaxAssociated *assoc = NULL;
        if (is_associated_prefix(p, false)) {
            assoc = parse_associated(p);
            if (assoc == NULL) return NULL;
        }
        const SyntaxIdentifier *name = parse_identifier(p);
        if (name == NULL) return NULL;
        if (!expect_token(p, TOKEN_COLON, SYNTAX_ERROR_EXPECTED_COLON, NULL)) return NULL;
        const SyntaxNode *type = parse_type(p);
        if (type == NULL) return NULL;
        const SyntaxNode *init = NULL;
        bool is_var_storage = false;
        Span var_span = {0, 0};
        if (p->current.kind == TOKEN_EQUAL) {
            advance(p);
            if (p->current.kind == TOKEN_KW_VAR) {
                is_var_storage = true;
                var_span = p->current.span;
                advance(p);
            }
            init = parse_expr(p);
            if (init == NULL) return NULL;
        }
        Span semi = {0, 0};
        if (!expect_token(p, TOKEN_SEMICOLON, SYNTAX_ERROR_EXPECTED_SEMICOLON, &semi)) {
            return NULL;
        }

        SyntaxLetDecl *d = (SyntaxLetDecl *)ae_arena_calloc(
            p->arena, 1, sizeof(SyntaxLetDecl)
        );
        d->header.kind = SYNTAX_KIND_LET_DECL;
        d->header.span = ae_span_merge(start_span, semi);
        d->annotations = anns;
        d->associated = assoc;
        d->name = name;
        d->type = type;
        d->initializer = init;
        d->is_var_storage = is_var_storage;
        d->var_span = var_span;
        return &d->header;
    }
    case TOKEN_KW_FUNC: {
        advance(p);
        const SyntaxAssociated *assoc = NULL;
        if (is_associated_prefix(p, true)) {
            assoc = parse_associated(p);
            if (assoc == NULL) return NULL;
        }
        const SyntaxIdentifier *name = parse_identifier(p);
        if (name == NULL) return NULL;
        SyntaxNodeSlice gparams = {NULL, 0};
        if (!parse_generic_parameter_list(p, &gparams)) return NULL;

        if (!expect_token(p, TOKEN_LPAREN, SYNTAX_ERROR_EXPECTED_LEFT_PAREN, NULL)) {
            return NULL;
        }
        SyntaxNodeVector params = syntax_node_vector_make(p->scratch);
        if (p->current.kind != TOKEN_RPAREN) {
            for (;;) {
                SyntaxNodeSlice panns = {NULL, 0};
                Span pf = {0, 0};
                bool phas = (p->current.kind == TOKEN_AT);
                if (!parse_annotations(p, &panns, &pf)) return NULL;
                const SyntaxIdentifier *pname = parse_identifier(p);
                if (pname == NULL) return NULL;
                if (!expect_token(p, TOKEN_COLON, SYNTAX_ERROR_EXPECTED_COLON, NULL)) return NULL;
                const SyntaxNode *ptype = parse_type(p);
                if (ptype == NULL) return NULL;

                SyntaxCallParameter *cp = (SyntaxCallParameter *)ae_arena_calloc(
                    p->arena, 1, sizeof(SyntaxCallParameter)
                );
                cp->header.kind = SYNTAX_KIND_CALL_PARAMETER;
                cp->header.span = ae_span_merge(phas ? pf : pname->header.span, ptype->span);
                cp->annotations = panns;
                cp->name = pname;
                cp->type = ptype;
                syntax_node_vector_push(&params, &cp->header);

                if (p->current.kind == TOKEN_COMMA) {
                    Span comma = p->current.span;
                    advance(p);
                    if (p->current.kind == TOKEN_RPAREN) {
                        fail_span(p, SYNTAX_ERROR_TRAILING_COMMA, comma);
                        return NULL;
                    }
                    continue;
                }
                if (p->current.kind == TOKEN_RPAREN) {
                    break;
                }
                if (p->current.kind == TOKEN_IDENTIFIER || p->current.kind == TOKEN_AT) {
                    fail_expected(p, SYNTAX_ERROR_EXPECTED_COMMA);
                } else {
                    fail_expected(p, SYNTAX_ERROR_EXPECTED_RIGHT_PAREN);
                }
                return NULL;
            }
        }
        SignatureTail tail;
        if (!parse_signature_tail(p, &tail)) return NULL;
        SyntaxNodeSlice reqs;
        if (!parse_requirements(p, true, &reqs)) return NULL;

        const SyntaxBlockStmt *body = NULL;
        Span end_span = {0, 0};
        if (p->current.kind == TOKEN_SEMICOLON) {
            end_span = p->current.span;
            advance(p);
        } else if (p->current.kind == TOKEN_LBRACE) {
            body = parse_block_stmt(p);
            if (body == NULL) return NULL;
            end_span = body->header.span;
        } else {
            fail_unexpected(p);
            return NULL;
        }

        SyntaxFuncDecl *d = (SyntaxFuncDecl *)ae_arena_calloc(
            p->arena, 1, sizeof(SyntaxFuncDecl)
        );
        d->header.kind = SYNTAX_KIND_FUNC_DECL;
        d->header.span = ae_span_merge(start_span, end_span);
        d->annotations = anns;
        d->associated = assoc;
        d->name = name;
        d->generic_parameters = gparams;
        d->parameters = finalize_nodes(p, &params);
        d->calling_convention = tail.calling_convention;
        d->return_kind = tail.return_kind;
        d->return_type = tail.return_type;
        d->require_clauses = reqs;
        d->body = body;
        return &d->header;
    }
    default:
        fail_expected(p, SYNTAX_ERROR_EXPECTED_DECLARATION);
        return NULL;
    }
}

SyntaxParseResult ae_syntax_parse_ex(
    const Source *source,
    bool collect_comments,
    Arena *result_arena
) {
    if (source == NULL || result_arena == NULL || source->content.data == NULL ||
        source->line_starts == NULL || source->line_count == 0) {
        abort();
    }

    Arena *scratch = ae_arena_create();
    SyntaxCommentVector comments = syntax_comment_vector_make(scratch);
    Parser p = {
        .source = source,
        .arena = result_arena,
        .scratch = scratch,
        .comments = collect_comments ? &comments : NULL,
        .has_error = false,
        .depth = 0,
    };
    ae_scanner_init(&p.scanner, source);
    p.current = ae_scanner_next(&p.scanner, p.comments);

    SyntaxNodeVector decls = syntax_node_vector_make(scratch);
    while (!p.has_error && p.current.kind != TOKEN_EOF) {
        if (p.current.kind == TOKEN_ERROR) {
            fail_span(&p, p.current.error_code, p.current.span);
            break;
        }
        const SyntaxNode *decl = parse_decl(&p);
        if (decl == NULL) {
            break;
        }
        syntax_node_vector_push(&decls, decl);
    }

    SyntaxParseResult result = {NULL, {NULL, 0}};
    if (p.has_error) {
        Diagnostic *diag = (Diagnostic *)ae_arena_malloc(
            result_arena, sizeof(Diagnostic)
        );
        *diag = p.error;
        result.program = NULL;
        result.diagnostics = ae_diagnostic_slice_make(diag, 1);
    } else {
        SyntaxProgram *prog = (SyntaxProgram *)ae_arena_calloc(
            result_arena, 1, sizeof(SyntaxProgram)
        );
        prog->header.kind = SYNTAX_KIND_PROGRAM;
        prog->header.span = ae_span_make(0, source->content.length);
        prog->declarations = finalize_nodes(&p, &decls);
        if (collect_comments && comments.count > 0) {
            SyntaxCommentSlice tmp = ae_syntax_comment_slice_make(comments.data, comments.count);
            prog->comments = ae_syntax_comment_slice_clone(result_arena, tmp);
        } else {
            prog->comments = ae_syntax_comment_slice_make(NULL, 0);
        }
        result.program = prog;
        result.diagnostics = ae_diagnostic_slice_make(NULL, 0);
    }

    ae_arena_destroy(scratch);
    return result;
}

SyntaxParseResult ae_syntax_parse(const Source *source, Arena *result_arena) {
    return ae_syntax_parse_ex(source, false, result_arena);
}
