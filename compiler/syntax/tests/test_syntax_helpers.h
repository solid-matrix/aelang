#ifndef SOLID_SYNTAX_TEST_HELPERS_H
#define SOLID_SYNTAX_TEST_HELPERS_H

#include <solid/syntax/syntax.h>
#include <unity.h>

SyntaxParseResult test_parse_bytes(
    SourceManager *sm,
    Arena *arena,
    const char *path,
    const uint8_t *bytes,
    size_t len,
    const Source **out_source
);

SyntaxParseResult test_parse_str(
    SourceManager *sm,
    Arena *arena,
    const char *path,
    const char *text,
    const Source **out_source
);

void test_assert_ok_str(const char *text);

void test_assert_err_bytes(
    const uint8_t *bytes,
    size_t len,
    SyntaxDiagnosticCode expected_code,
    size_t expected_begin,
    size_t expected_end,
    const char *label
);

void test_assert_err_str(
    const char *text,
    SyntaxDiagnosticCode expected_code,
    size_t expected_begin,
    size_t expected_end
);

void test_assert_span(Span actual, size_t begin, size_t end, const char *label);
void test_assert_ident(const SyntaxIdentifier *id, const char *expected, const char *label);

/* Suite entry points */
void run_syntax_lex_tests(void);
void run_syntax_ast_tests(void);
void run_syntax_diag_tests(void);

#endif
