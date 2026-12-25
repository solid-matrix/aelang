#ifndef SOLID_SYNTAX_INTERNAL_SCANNER_H
#define SOLID_SYNTAX_INTERNAL_SCANNER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <solid/syntax/syntax.h>

typedef enum TokenKind {
    TOKEN_EOF = 0,
    TOKEN_ERROR,

    TOKEN_IDENTIFIER,
    TOKEN_INT_LIT,
    TOKEN_FLOAT_LIT,
    TOKEN_RUNE_LIT,
    TOKEN_STRING_LIT,

    // Keywords
    TOKEN_KW_FUNC,
    TOKEN_KW_STRUCT,
    TOKEN_KW_UNION,
    TOKEN_KW_VARIANT,
    TOKEN_KW_ENUM,
    TOKEN_KW_LET,
    TOKEN_KW_IF,
    TOKEN_KW_ELSE,
    TOKEN_KW_WHILE,
    TOKEN_KW_BREAK,
    TOKEN_KW_CONTINUE,
    TOKEN_KW_RETURN,
    TOKEN_KW_NEVER,
    TOKEN_KW_READONLY,
    TOKEN_KW_WRITEONLY,
    TOKEN_KW_NOACCESS,
    TOKEN_KW_SET,
    TOKEN_KW_DEFER,
    TOKEN_KW_IS,
    TOKEN_KW_AS,
    TOKEN_KW_REQUIRE,

    // Operators and punctuation
    TOKEN_PLUS,          // +
    TOKEN_MINUS,         // -
    TOKEN_STAR,          // *
    TOKEN_SLASH,         // /
    TOKEN_PERCENT,       // %
    TOKEN_EQUAL_EQUAL,   // ==
    TOKEN_BANG_EQUAL,    // !=
    TOKEN_LESS,          // <
    TOKEN_GREATER,       // >
    TOKEN_LESS_EQUAL,    // <=
    TOKEN_GREATER_EQUAL, // >=
    TOKEN_LESS_LESS,     // <<
    TOKEN_GREATER_GREATER, // >>
    TOKEN_TILDE,         // ~
    TOKEN_AMP,           // &
    TOKEN_PIPE,          // |
    TOKEN_CARET,         // ^
    TOKEN_BANG,          // !
    TOKEN_AMP_AMP,       // &&
    TOKEN_PIPE_PIPE,     // ||
    TOKEN_LPAREN,        // (
    TOKEN_RPAREN,        // )
    TOKEN_LBRACKET,      // [
    TOKEN_RBRACKET,      // ]
    TOKEN_LBRACE,        // {
    TOKEN_RBRACE,        // }
    TOKEN_DOT,           // .
    TOKEN_COMMA,         // ,
    TOKEN_COLON,         // :
    TOKEN_COLON_COLON,   // ::
    TOKEN_SEMICOLON,     // ;
    TOKEN_EQUAL,         // =
    TOKEN_DOLLAR,        // $
    TOKEN_AT,            // @
} TokenKind;

typedef struct Token {
    TokenKind kind;
    Span span;
    SyntaxDiagnosticCode error_code;
} Token;

typedef struct Scanner {
    const uint8_t *data;
    size_t length;
    size_t pos;
} Scanner;

void solid_scanner_init(Scanner *scanner, const Source *source);
Token solid_scanner_next(Scanner *scanner);
Token solid_scanner_peek_at(const Scanner *scanner, size_t lookahead_index);

#endif
