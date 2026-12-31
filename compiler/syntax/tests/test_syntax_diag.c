#include <string.h>

#include "test_syntax_helpers.h"

/* Error Priorities (20) */
static void test_error_priorities(void) {
    test_assert_err_str("let x: i32 = ;\nlet y:T=0xZZ;", SYNTAX_ERROR_EXPECTED_EXPRESSION, 13, 13);
    test_assert_err_str("let x:T=0b2; let y i32;", SYNTAX_ERROR_INVALID_DIGIT, 8, 11);
    test_assert_err_str("let x:T=1   ", SYNTAX_ERROR_EXPECTED_SEMICOLON, 12, 12);
    test_assert_err_str("let x:T=1 // end", SYNTAX_ERROR_EXPECTED_SEMICOLON, 16, 16);
    test_assert_err_str("let x:T=;", SYNTAX_ERROR_EXPECTED_EXPRESSION, 8, 8);
    test_assert_err_str("let x:T=1+;", SYNTAX_ERROR_EXPECTED_EXPRESSION, 10, 10);
    test_assert_err_str("let x:T=@ f();", SYNTAX_ERROR_INVALID_AT_ADJACENCY, 9, 10);
    test_assert_err_str("let x:T=1 < 2 <= 3;", SYNTAX_ERROR_CHAINED_COMPARISON, 14, 16);
    test_assert_err_str("let x:T=T{1,x=2};", SYNTAX_ERROR_MIXED_COMPOSITE_ELEMENTS, 12, 13);
    test_assert_err_str("let x:T=f(x,);", SYNTAX_ERROR_TRAILING_COMMA, 11, 12);
    test_assert_err_str("let x:T=\"\\q", SYNTAX_ERROR_INVALID_ESCAPE, 9, 11);
    test_assert_err_str("let x:T=0xFF_;", SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, 8, 13);
    test_assert_err_str("func f(){return 1", SYNTAX_ERROR_EXPECTED_SEMICOLON, 17, 17);
    test_assert_err_str("func f(){return 1;", SYNTAX_ERROR_EXPECTED_RIGHT_BRACE, 18, 18);
    test_assert_err_str("let x:T=@f(1,);", SYNTAX_ERROR_TRAILING_COMMA, 12, 13);
    test_assert_err_str("let x:T=1e+; #", SYNTAX_ERROR_INVALID_EXPONENT, 8, 11);
    test_assert_err_str("let x:T=0b12+4;", SYNTAX_ERROR_INVALID_DIGIT, 8, 12);
    test_assert_err_str("let x:T=1; let y:T=; #", SYNTAX_ERROR_EXPECTED_EXPRESSION, 19, 19);
    test_assert_err_str("let x:T=@//c\nfoo;", SYNTAX_ERROR_INVALID_AT_ADJACENCY, 9, 13);
    test_assert_err_str("let x:T=@ 123;", SYNTAX_ERROR_EXPECTED_IDENTIFIER, 10, 10);
}

/* All 46 Diagnostic Codes (46) */
static void test_all_diag_codes(void) {
    {
        const uint8_t b[] = {0xFF};
        test_assert_err_bytes(b, sizeof(b), SYNTAX_ERROR_INVALID_UTF8, 0, 1, "DIAG-001");
    }
    {
        const uint8_t b[] = {0x00};
        test_assert_err_bytes(b, sizeof(b), SYNTAX_ERROR_EMBEDDED_NUL, 0, 1, "DIAG-002");
    }
    test_assert_err_str("#", SYNTAX_ERROR_INVALID_CHARACTER, 0, 1);
    test_assert_err_str("let x: T = @ foo;", SYNTAX_ERROR_INVALID_AT_ADJACENCY, 12, 13);
    test_assert_err_str("let x: T = 1e2e3;", SYNTAX_ERROR_INVALID_NUMBER, 11, 16);
    test_assert_err_str("let x: T = 0XFF;", SYNTAX_ERROR_INVALID_NUMERIC_PREFIX, 11, 15);
    test_assert_err_str("let x: T = 0b;", SYNTAX_ERROR_MISSING_DIGITS, 11, 13);
    test_assert_err_str("let x: T = 0b102;", SYNTAX_ERROR_INVALID_DIGIT, 11, 16);
    test_assert_err_str("let x: T = 012;", SYNTAX_ERROR_LEADING_ZERO, 11, 14);
    test_assert_err_str("let x: T = 1__0;", SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, 11, 15);
    test_assert_err_str("let x: T = 1e+;", SYNTAX_ERROR_INVALID_EXPONENT, 11, 14);
    test_assert_err_str("let x: T = 123_u128;", SYNTAX_ERROR_INVALID_NUMERIC_SUFFIX, 11, 19);
    test_assert_err_str("let x: T = 123abc;", SYNTAX_ERROR_INVALID_NUMERIC_ADJACENCY, 11, 17);
    test_assert_err_str("let x: T = 'a", SYNTAX_ERROR_UNTERMINATED_RUNE, 11, 13);
    test_assert_err_str("let x: T = ''", SYNTAX_ERROR_EMPTY_RUNE, 11, 13);
    test_assert_err_str("let x: T = 'ab'", SYNTAX_ERROR_MULTIPLE_RUNE_VALUES, 11, 15);
    test_assert_err_str("let x: T = \"abc", SYNTAX_ERROR_UNTERMINATED_STRING, 11, 15);
    test_assert_err_str("let x: T = \"\\q\";", SYNTAX_ERROR_INVALID_ESCAPE, 12, 14);
    test_assert_err_str("let x: T = \"\\x80\";", SYNTAX_ERROR_INVALID_HEX_ESCAPE, 12, 16);
    test_assert_err_str("let x: T = \"\\u{}\";", SYNTAX_ERROR_INVALID_UNICODE_ESCAPE, 12, 16);
    test_assert_err_str("let x: T = \"\\u{D800}\";", SYNTAX_ERROR_INVALID_UNICODE_SCALAR, 12, 20);
    test_assert_err_str("let x: T = b'a", SYNTAX_ERROR_UNTERMINATED_BYTE, 11, 14);
    test_assert_err_str("let x: T = b''", SYNTAX_ERROR_EMPTY_BYTE, 11, 14);
    test_assert_err_str("let x: T = b'ab'", SYNTAX_ERROR_MULTIPLE_BYTE_VALUES, 11, 16);
    test_assert_err_str("let x: T = b'\xE4\xB8\xAD'", SYNTAX_ERROR_NON_ASCII_BYTE, 13, 16);
    test_assert_err_str("struct S =", SYNTAX_ERROR_UNEXPECTED_TOKEN, 9, 10);
    test_assert_err_str("struct S", SYNTAX_ERROR_UNEXPECTED_EOF, 8, 8);
    test_assert_err_str("let : T;", SYNTAX_ERROR_EXPECTED_IDENTIFIER, 4, 4);
    test_assert_err_str("let x:T", SYNTAX_ERROR_EXPECTED_SEMICOLON, 7, 7);
    test_assert_err_str("let x i32;", SYNTAX_ERROR_EXPECTED_COLON, 6, 6);
    test_assert_err_str("func f(a:T b:U);", SYNTAX_ERROR_EXPECTED_COMMA, 11, 11);
    test_assert_err_str("func f(){let x:T;}", SYNTAX_ERROR_EXPECTED_EQUAL, 16, 16);
    test_assert_err_str("func f;", SYNTAX_ERROR_EXPECTED_LEFT_PAREN, 6, 6);
    test_assert_err_str("func f(a:T;", SYNTAX_ERROR_EXPECTED_RIGHT_PAREN, 10, 10);
    test_assert_err_str("let x:T=a[1;", SYNTAX_ERROR_EXPECTED_RIGHT_BRACKET, 11, 11);
    test_assert_err_str("func f(){if(x) return;}", SYNTAX_ERROR_EXPECTED_LEFT_BRACE, 15, 15);
    test_assert_err_str("func f(){", SYNTAX_ERROR_EXPECTED_RIGHT_BRACE, 9, 9);
    test_assert_err_str("func f() require A b();", SYNTAX_ERROR_EXPECTED_DOUBLE_COLON, 19, 19);
    test_assert_err_str("return;", SYNTAX_ERROR_EXPECTED_DECLARATION, 0, 0);
    test_assert_err_str("struct S$[];", SYNTAX_ERROR_EXPECTED_GENERIC_PARAMETER, 10, 10);
    test_assert_err_str("let x:T$[];", SYNTAX_ERROR_EXPECTED_GENERIC_ARGUMENT, 9, 9);
    test_assert_err_str("let x: ;", SYNTAX_ERROR_EXPECTED_TYPE, 7, 7);
    test_assert_err_str("let x:T=@f(,);", SYNTAX_ERROR_EXPECTED_TYPE_OR_EXPR, 11, 11);
    test_assert_err_str("let x: i32 = ;", SYNTAX_ERROR_EXPECTED_EXPRESSION, 13, 13);
    test_assert_err_str("let x: T = a < b < c;", SYNTAX_ERROR_CHAINED_COMPARISON, 17, 18);
    test_assert_err_str("let x: T = T{x=1,2};", SYNTAX_ERROR_MIXED_COMPOSITE_ELEMENTS, 17, 18);
    test_assert_err_str("let x: T = f(a,);", SYNTAX_ERROR_TRAILING_COMMA, 14, 15);
    test_assert_err_str("func f(){defer }", SYNTAX_ERROR_EXPECTED_STATEMENT, 15, 15);

    /* DIAG-046: NESTING_TOO_DEEP */
    {
        const size_t depth = 1100;
        const char *prefix = "let x: T = ";
        size_t prefix_len = strlen(prefix);
        size_t total = prefix_len + depth + 1 + depth + 1;
        char *buf = (char *)ae_malloc(total + 1);
        memcpy(buf, prefix, prefix_len);
        memset(buf + prefix_len, '(', depth);
        buf[prefix_len + depth] = '0';
        memset(buf + prefix_len + depth + 1, ')', depth);
        buf[prefix_len + 2 * depth + 1] = ';';
        buf[total] = '\0';

        SourceManager *sm = ae_source_manager_create();
        Arena *arena = ae_arena_create();
        SyntaxParseResult r = test_parse_str(sm, arena, "deep.ae", buf, NULL);
        TEST_ASSERT_NULL(r.program);
        TEST_ASSERT_EQUAL_size_t(1, r.diagnostics.count);
        TEST_ASSERT_EQUAL_UINT16(SYNTAX_ERROR_NESTING_TOO_DEEP, r.diagnostics.data[0].code);
        ae_arena_destroy(arena);
        ae_source_manager_destroy(sm);
        ae_free(buf);
    }
}

static void test_signature_and_expression_errors(void) {
    test_assert_err_str("func f![T]();", SYNTAX_ERROR_EXPECTED_LEFT_PAREN, 6, 6);
    test_assert_err_str("variant V { A }", SYNTAX_ERROR_EXPECTED_COLON, 10, 10);
    test_assert_err_str("func f() require ();", SYNTAX_ERROR_EXPECTED_EXPRESSION, 18, 18);
    test_assert_err_str("let x:never;", SYNTAX_ERROR_EXPECTED_TYPE, 6, 6);
    test_assert_err_str("let never:T;", SYNTAX_ERROR_EXPECTED_IDENTIFIER, 4, 4);
    test_assert_err_str("func f(){trap \"bad\";}", SYNTAX_ERROR_EXPECTED_SEMICOLON, 14, 14);
    test_assert_err_str("let x:T=v as ::X.a;", SYNTAX_ERROR_EXPECTED_SEMICOLON, 16, 16);
    test_assert_err_str("let x:T=v is V::X;", SYNTAX_ERROR_EXPECTED_DOUBLE_COLON, 13, 13);
    test_assert_err_str("let x:T=v as V::X;", SYNTAX_ERROR_EXPECTED_DOUBLE_COLON, 13, 13);
    test_assert_err_str("func f(){match (v) { ::A {} }}", SYNTAX_ERROR_EXPECTED_DOUBLE_COLON, 19, 19);
    test_assert_err_str("func f(){match (v) ::A, {}}", SYNTAX_ERROR_TRAILING_COMMA, 22, 23);
    test_assert_err_str("func f(){match (v) ::A as {}}", SYNTAX_ERROR_EXPECTED_IDENTIFIER, 26, 26);
    test_assert_err_str("func f(){match (v) else {}}", SYNTAX_ERROR_EXPECTED_DOUBLE_COLON, 19, 19);
    test_assert_err_str("let x:T=A$[U,];", SYNTAX_ERROR_TRAILING_COMMA, 12, 13);
    test_assert_err_str("let x:T=$;", SYNTAX_ERROR_INVALID_CHARACTER, 8, 9);
    test_assert_err_str("struct S$T;", SYNTAX_ERROR_INVALID_CHARACTER, 8, 9);
    test_assert_err_str("let A$T;", SYNTAX_ERROR_INVALID_CHARACTER, 5, 6);
    test_assert_err_str("func A $ [ T ] :: f();", SYNTAX_ERROR_INVALID_CHARACTER, 7, 8);
    test_assert_err_str("let x: Array $ [u8, 4u];", SYNTAX_ERROR_INVALID_CHARACTER, 13, 14);
    test_assert_err_str("func f() require (a < b < c);", SYNTAX_ERROR_CHAINED_COMPARISON, 24, 25);
    test_assert_err_str("let x: T = @foo;", SYNTAX_ERROR_EXPECTED_LEFT_PAREN, 15, 15);
    test_assert_err_str("let x:T=@f;", SYNTAX_ERROR_EXPECTED_LEFT_PAREN, 10, 10);
    test_assert_err_str("struct S require T::f();", SYNTAX_ERROR_EXPECTED_LEFT_PAREN, 17, 17);
    test_assert_err_str("let x:&never;", SYNTAX_ERROR_EXPECTED_TYPE, 7, 7);
    test_assert_err_str("func f():;", SYNTAX_ERROR_EXPECTED_TYPE, 9, 9);
    test_assert_err_str("variant V:;", SYNTAX_ERROR_EXPECTED_TYPE, 10, 10);
}

static void assert_deep_nesting_error(const char *prefix, const char *open_rep, const char *mid, const char *close_rep, const char *suffix, const char *label) {
    const size_t depth = 1050u;
    size_t plen = strlen(prefix), olen = strlen(open_rep), mlen = strlen(mid), clen = strlen(close_rep), slen = strlen(suffix);
    size_t total = plen + depth * olen + mlen + depth * clen + slen;
    char *buf = (char *)ae_malloc(total + 1u);
    size_t pos = 0;
    memcpy(buf + pos, prefix, plen); pos += plen;
    for (size_t i = 0; i < depth; ++i) { memcpy(buf + pos, open_rep, olen); pos += olen; }
    memcpy(buf + pos, mid, mlen); pos += mlen;
    for (size_t i = 0; i < depth; ++i) { memcpy(buf + pos, close_rep, clen); pos += clen; }
    memcpy(buf + pos, suffix, slen); pos += slen;
    buf[pos] = '\0';

    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    SyntaxParseResult r = test_parse_str(sm, arena, label, buf, NULL);
    TEST_ASSERT_NULL_MESSAGE(r.program, label);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(1u, r.diagnostics.count, label);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(SYNTAX_ERROR_NESTING_TOO_DEEP, r.diagnostics.data[0].code, label);
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
    ae_free(buf);
}

static void test_parser_edge_diagnostics(void) {
    /* All 23 reserved keywords rejected as identifier */
    static const char *const kKeywords[23] = {
        "func", "struct", "union", "variant", "enum",
        "let", "var", "set", "require",
        "if", "else", "match", "while", "defer",
        "break", "continue", "return", "never",
        "readonly", "writeonly", "noaccess",
        "is", "as"
    };
    for (size_t i = 0; i < 23u; ++i) {
        char buf[64];
        snprintf(buf, sizeof(buf), "let %s: T;", kKeywords[i]);
        test_assert_err_str(buf, SYNTAX_ERROR_EXPECTED_IDENTIFIER, 4, 4);
    }

    /* `var` expression syntax edges (lowest precedence; semantic restricts placement to direct let init) */
    test_assert_err_str("func f(){let x = var;}", SYNTAX_ERROR_EXPECTED_EXPRESSION, 20, 20);
    test_assert_err_str("let X: &i32 = var;", SYNTAX_ERROR_EXPECTED_EXPRESSION, 17, 17);
    test_assert_err_str("let x: T = a + var 1;", SYNTAX_ERROR_EXPECTED_EXPRESSION, 15, 15);
    test_assert_err_str("func f(){let x = @var(1);}", SYNTAX_ERROR_EXPECTED_IDENTIFIER, 18, 18);

    /* Associated prefix disambiguation error cases */
    test_assert_err_str("func A$[]::f();", SYNTAX_ERROR_EXPECTED_GENERIC_PARAMETER, 8, 8);
    test_assert_err_str("func A$[T,]::f();", SYNTAX_ERROR_TRAILING_COMMA, 9, 10);
    test_assert_err_str("let A$[]::x:T;", SYNTAX_ERROR_EXPECTED_IDENTIFIER, 7, 7);
    test_assert_err_str("let A$[T,]::x:T;", SYNTAX_ERROR_TRAILING_COMMA, 8, 9);

    /* Receiver method call `->` error cases */
    test_assert_err_str("func f(){a->foo;}", SYNTAX_ERROR_EXPECTED_LEFT_PAREN, 15, 15);
    test_assert_err_str("func f(){a->();}", SYNTAX_ERROR_EXPECTED_IDENTIFIER, 12, 12);
    test_assert_err_str("func f(){a->foo(1,);}", SYNTAX_ERROR_TRAILING_COMMA, 17, 18);
    test_assert_err_str("func f(){a->foo$[]();}", SYNTAX_ERROR_EXPECTED_GENERIC_ARGUMENT, 17, 17);
    test_assert_err_str("func f(){let x = ->a();}", SYNTAX_ERROR_EXPECTED_EXPRESSION, 17, 17);

    /* Deep nesting protection across all recursive grammar constructs */
    assert_deep_nesting_error("let x:T=", "a[", "1", "]", ";", "deep_idx.ae");
    assert_deep_nesting_error("let x:", "& ", "T", "", ";", "deep_ref.ae");
    assert_deep_nesting_error("let x:", "&&", "T", "", ";", "deep_amp_amp.ae");
    assert_deep_nesting_error("let x:T=", "var ", "0", "", ";", "deep_var.ae");
    assert_deep_nesting_error("let x:T=", "-", "1", "", ";", "deep_unary.ae");
    assert_deep_nesting_error("let x:", "T$[", "U", "]", ";", "deep_gen.ae");
    assert_deep_nesting_error("let x:T=", "@f(", "1", ")", ";", "deep_at.ae");
    assert_deep_nesting_error("func f()", "{", "", "}", "", "deep_blk.ae");
    assert_deep_nesting_error("func f(){", "defer ", "return;", "", "}", "deep_defer.ae");
    assert_deep_nesting_error("func f(){if(a){}", "else if(a){}", "", "", "}", "deep_elif.ae");
    assert_deep_nesting_error("func f(){", "match(a)::A{", "", "}", "}", "deep_match.ae");
    assert_deep_nesting_error("let x:T=", "f(", "1", ")", ";", "deep_call.ae");
    assert_deep_nesting_error("let x:T=", "a->f(", "1", ")", ";", "deep_mc.ae");
    assert_deep_nesting_error("let x:T=", "T{", "1", "}", ";", "deep_comp.ae");
}

static void test_diag_binary_plus_not_expr_start(void) {
    /* Binary-only '+' is NOT an expression start (must match '/' behavior everywhere) */
    test_assert_err_str("func f(){+1;}", SYNTAX_ERROR_EXPECTED_STATEMENT, 9, 9);
    test_assert_err_str("func f(){defer +1;}", SYNTAX_ERROR_EXPECTED_STATEMENT, 15, 15);
    test_assert_err_str("let x:T$[+];", SYNTAX_ERROR_EXPECTED_GENERIC_ARGUMENT, 9, 9);
    test_assert_err_str("let x:T=@f(+);", SYNTAX_ERROR_EXPECTED_TYPE_OR_EXPR, 11, 11);
    test_assert_err_str("let x:T$[&i32 +];", SYNTAX_ERROR_EXPECTED_RIGHT_BRACKET, 14, 14);
    test_assert_err_str("let x:T=@f(&i32 +);", SYNTAX_ERROR_EXPECTED_RIGHT_PAREN, 16, 16);
}

static void test_diag_composite_error_priority(void) {
    /* Composite literal error priority: lexical errors and EOF must NOT be masked as MIXED_COMPOSITE_ELEMENTS (602) */
    test_assert_err_str("let x:T=T{a=1,#};", SYNTAX_ERROR_INVALID_CHARACTER, 14, 15);
    test_assert_err_str("let x:T=T{#};", SYNTAX_ERROR_INVALID_CHARACTER, 10, 11);
    {
        const uint8_t bad_utf8[] = {'l','e','t',' ','x',':','T','=','T','{','a','=','1',',',0xFF,'}',';'};
        test_assert_err_bytes(bad_utf8, sizeof(bad_utf8), SYNTAX_ERROR_INVALID_UTF8, 14, 15, "COMP-UTF8");
        const uint8_t bad_nul[] = {'l','e','t',' ','x',':','T','=','T','{','a','=','1',',',0x00,'}',';'};
        test_assert_err_bytes(bad_nul, sizeof(bad_nul), SYNTAX_ERROR_EMBEDDED_NUL, 14, 15, "COMP-NUL");
        const uint8_t bad_peek_utf8[] = {'l','e','t',' ','x',':','T','=','T','{','a','=','1',',','b','/','/',0xFF,'\n','=','2','}',';'};
        test_assert_err_bytes(bad_peek_utf8, sizeof(bad_peek_utf8), SYNTAX_ERROR_INVALID_UTF8, 17, 18, "COMP-PEEK-UTF8");
    }
    test_assert_err_str("let x:T=T{a=1,", SYNTAX_ERROR_EXPECTED_RIGHT_BRACE, 14, 14);
    test_assert_err_str("let x:T=T{1,", SYNTAX_ERROR_EXPECTED_RIGHT_BRACE, 12, 12);
    test_assert_err_str("let x:T=T{", SYNTAX_ERROR_EXPECTED_RIGHT_BRACE, 10, 10);
    test_assert_err_str("let x:T=T{a=1,,b=2};", SYNTAX_ERROR_EXPECTED_IDENTIFIER, 14, 14);
    test_assert_err_str("let x:T=T{1,,2};", SYNTAX_ERROR_EXPECTED_EXPRESSION, 12, 12);
    test_assert_err_str("let x:T=T{a=1,b};", SYNTAX_ERROR_MIXED_COMPOSITE_ELEMENTS, 14, 15);
    test_assert_err_str("let x:T=T{1,a=#};", SYNTAX_ERROR_MIXED_COMPOSITE_ELEMENTS, 12, 13);
}

static void test_diag_type_body_eof(void) {
    /* EOF right after '{' or trailing comma in struct/union/variant/enum bodies expects '}' */
    test_assert_err_str("struct S {", SYNTAX_ERROR_EXPECTED_RIGHT_BRACE, 10, 10);
    test_assert_err_str("struct S { a: i32,", SYNTAX_ERROR_EXPECTED_RIGHT_BRACE, 18, 18);
    test_assert_err_str("union U {", SYNTAX_ERROR_EXPECTED_RIGHT_BRACE, 9, 9);
    test_assert_err_str("union U { a: i32,", SYNTAX_ERROR_EXPECTED_RIGHT_BRACE, 17, 17);
    test_assert_err_str("variant V: u8 {", SYNTAX_ERROR_EXPECTED_RIGHT_BRACE, 15, 15);
    test_assert_err_str("variant V: u8 { A,", SYNTAX_ERROR_EXPECTED_RIGHT_BRACE, 18, 18);
    test_assert_err_str("enum E: u8 {", SYNTAX_ERROR_EXPECTED_RIGHT_BRACE, 12, 12);
    test_assert_err_str("enum E: u8 { A,", SYNTAX_ERROR_EXPECTED_RIGHT_BRACE, 15, 15);
}

void run_syntax_diag_tests(void) {
    RUN_TEST(test_signature_and_expression_errors);
    RUN_TEST(test_error_priorities);
    RUN_TEST(test_all_diag_codes);
    RUN_TEST(test_parser_edge_diagnostics);
    RUN_TEST(test_diag_binary_plus_not_expr_start);
    RUN_TEST(test_diag_composite_error_priority);
    RUN_TEST(test_diag_type_body_eof);
}
