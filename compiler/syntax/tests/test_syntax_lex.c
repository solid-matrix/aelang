#include <string.h>

#include "test_syntax_helpers.h"

/* Direct Source (bypasses SourceManager BOM stripping) for raw hex tests */
static void assert_direct_err_bytes(
    const uint8_t *bytes,
    size_t len,
    SyntaxDiagnosticCode expected_code,
    size_t expected_begin,
    size_t expected_end,
    const char *label
) {
    Arena *arena = ae_arena_create();
    uint8_t buf[64];
    TEST_ASSERT_TRUE(len < sizeof(buf));
    if (len > 0) {
        memcpy(buf, bytes, len);
    }
    buf[len] = 0;
    const size_t ls[1] = {0};
    Source src = {"direct.ae", {buf, len}, ls, 1};
    SyntaxParseResult r = ae_syntax_parse(&src, arena);
    TEST_ASSERT_NULL_MESSAGE(r.program, label);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(1, r.diagnostics.count, label);
    Diagnostic d = r.diagnostics.data[0];
    TEST_ASSERT_EQUAL_INT_MESSAGE(DIAGNOSTIC_STAGE_PARSE, d.stage, label);
    TEST_ASSERT_EQUAL_INT_MESSAGE(DIAGNOSTIC_SEVERITY_ERROR, d.severity, label);
    TEST_ASSERT_EQUAL_PTR_MESSAGE(&src, d.source, label);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE((DiagnosticCode)expected_code, d.code, label);
    test_assert_span(d.span, expected_begin, expected_end, label);
    ae_arena_destroy(arena);
}

/* Source Bytes & Encoding (13) */
static void test_source_bytes(void) {
    test_assert_ok_str("");
    test_assert_ok_str(" \t\r\n");
    test_assert_ok_str("///\xE4\xB8\xAD");

    const uint8_t s04[] = {0xFF, 0x41};
    const uint8_t s05[] = {0xC0, 0xAF};
    const uint8_t s06[] = {0xED, 0xA0, 0x80};
    const uint8_t s07[] = {0xE2, 0x82};
    const uint8_t s08[] = {0xF0, 0x90, 0x80, 0x41};
    const uint8_t s09[] = {0x2F, 0x2F, 0x00};
    const uint8_t s10[] = {0x2F, 0x2F, 0xFF};
    const uint8_t s11[] = {0xEF, 0xBB, 0xBF};
    const uint8_t s12[] = {0x6C, 0x65, 0x74, 0x20, 0x78, 0x3A, 0x54, 0x3D, 0x22, 0x00, 0x22, 0x3B};
    const uint8_t s13[] = {0xEF, 0xBB, 0xBF, 0x6C, 0x65, 0x74, 0x20, 0x78, 0x3A, 0x54, 0x3B};

    assert_direct_err_bytes(s04, sizeof(s04), SYNTAX_ERROR_INVALID_UTF8, 0, 1, "SOURCE-004");
    assert_direct_err_bytes(s05, sizeof(s05), SYNTAX_ERROR_INVALID_UTF8, 0, 1, "SOURCE-005");
    assert_direct_err_bytes(s06, sizeof(s06), SYNTAX_ERROR_INVALID_UTF8, 0, 1, "SOURCE-006");
    assert_direct_err_bytes(s07, sizeof(s07), SYNTAX_ERROR_INVALID_UTF8, 0, 2, "SOURCE-007");
    assert_direct_err_bytes(s08, sizeof(s08), SYNTAX_ERROR_INVALID_UTF8, 0, 3, "SOURCE-008");
    assert_direct_err_bytes(s09, sizeof(s09), SYNTAX_ERROR_EMBEDDED_NUL, 2, 3, "SOURCE-009");
    assert_direct_err_bytes(s10, sizeof(s10), SYNTAX_ERROR_INVALID_UTF8, 2, 3, "SOURCE-010");
    assert_direct_err_bytes(s11, sizeof(s11), SYNTAX_ERROR_INVALID_CHARACTER, 0, 3, "SOURCE-011");
    assert_direct_err_bytes(s12, sizeof(s12), SYNTAX_ERROR_EMBEDDED_NUL, 9, 10, "SOURCE-012");

    /* SOURCE-013: BOM stripped by common SourceManager */
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    SyntaxParseResult r = test_parse_bytes(sm, arena, "bom.ae", s13, sizeof(s13), NULL);
    TEST_ASSERT_NOT_NULL(r.program);
    test_assert_span(r.program->header.span, 0, 8, "SOURCE-013 prog");
    test_assert_span(r.program->declarations.data[0]->span, 0, 8, "SOURCE-013 decl");
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

/* Lexical Boundaries (24) */
static void test_lex(void) {
    static const struct {
        const char *input;
        const char *name;
    } ok_cases[] = {
        {"let x:T;", "x"},
        {"let\tx:T;", "x"},
        {"let\vx:T;", "x"},
        {"let\fx:T;", "x"},
        {"let\rx:T;", "x"},
        {"let\nx:T;", "x"},
        {"let\r\nx:T;", "x"},
        {"let//ok\nx:T;", "x"},
        {"let///ok\r\nx:T;", "x"},
        {"////doc\nlet x:T;", "x"},
        {"let _:T;", "_"},
        {"let a0:T;", "a0"},
        {"let _0:T;", "_0"},
        {"let letx:T;", "letx"},
        {"let Let:T;", "Let"},
        {"let func9:T;", "func9"},
        {"let true:T;", "true"},
        {"let false:T;", "false"},
    };
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    for (size_t i = 0; i < sizeof(ok_cases) / sizeof(ok_cases[0]); ++i) {
        char path[32];
        snprintf(path, sizeof(path), "lex_%zu.ae", i);
        SyntaxParseResult r = test_parse_str(sm, arena, path, ok_cases[i].input, NULL);
        TEST_ASSERT_NOT_NULL_MESSAGE(r.program, ok_cases[i].input);
        TEST_ASSERT_EQUAL_size_t(1, r.program->declarations.count);
        const SyntaxLetDecl *d = (const SyntaxLetDecl *)r.program->declarations.data[0];
        test_assert_ident(d->name, ok_cases[i].name, ok_cases[i].input);
    }
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);

    test_assert_err_str("let if:T;", SYNTAX_ERROR_EXPECTED_IDENTIFIER, 4, 4);
    test_assert_err_str("let \xE4\xB8\xAD:T;", SYNTAX_ERROR_INVALID_CHARACTER, 4, 7);
    test_assert_err_str("let x:T\n", SYNTAX_ERROR_EXPECTED_SEMICOLON, 8, 8);
    test_assert_err_str("/*a*/", SYNTAX_ERROR_EXPECTED_DECLARATION, 0, 0);
}

/* Numbers (31) */
static void test_numbers(void) {
    static const struct {
        const char *lit;
        SyntaxKind kind;
    } ok_nums[] = {
        {"0", SYNTAX_KIND_INTEGER_LITERAL_EXPR},
        {"123", SYNTAX_KIND_INTEGER_LITERAL_EXPR},
        {"0b_1_0", SYNTAX_KIND_INTEGER_LITERAL_EXPR},
        {"0o77", SYNTAX_KIND_INTEGER_LITERAL_EXPR},
        {"0x_FF_u8", SYNTAX_KIND_INTEGER_LITERAL_EXPR},
        {"0x1E3", SYNTAX_KIND_INTEGER_LITERAL_EXPR},
        {"0x1_f32", SYNTAX_KIND_INTEGER_LITERAL_EXPR},
        {"123_u32", SYNTAX_KIND_INTEGER_LITERAL_EXPR},
        {"42i", SYNTAX_KIND_INTEGER_LITERAL_EXPR},
        {"99u", SYNTAX_KIND_INTEGER_LITERAL_EXPR},
        {"9999999999999999999999999999999999", SYNTAX_KIND_INTEGER_LITERAL_EXPR},
        {"1i8", SYNTAX_KIND_INTEGER_LITERAL_EXPR},
        {"1i16", SYNTAX_KIND_INTEGER_LITERAL_EXPR},
        {"1i32", SYNTAX_KIND_INTEGER_LITERAL_EXPR},
        {"1i64", SYNTAX_KIND_INTEGER_LITERAL_EXPR},
        {"1u16", SYNTAX_KIND_INTEGER_LITERAL_EXPR},
        {"1u64", SYNTAX_KIND_INTEGER_LITERAL_EXPR},
        {"1f32", SYNTAX_KIND_FLOAT_LITERAL_EXPR},
        {"2_f64", SYNTAX_KIND_FLOAT_LITERAL_EXPR},
        {"1.0", SYNTAX_KIND_FLOAT_LITERAL_EXPR},
        {"1.25e-2", SYNTAX_KIND_FLOAT_LITERAL_EXPR},
        {"1e+2", SYNTAX_KIND_FLOAT_LITERAL_EXPR},
        {"1e1_0", SYNTAX_KIND_FLOAT_LITERAL_EXPR},
        {"1.2_3_f32", SYNTAX_KIND_FLOAT_LITERAL_EXPR},
    };
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    for (size_t i = 0; i < sizeof(ok_nums) / sizeof(ok_nums[0]); ++i) {
        char code[128];
        char path[32];
        snprintf(code, sizeof(code), "let x: T = %s;", ok_nums[i].lit);
        snprintf(path, sizeof(path), "num_%zu.ae", i);
        SyntaxParseResult r = test_parse_str(sm, arena, path, code, NULL);
        TEST_ASSERT_NOT_NULL_MESSAGE(r.program, code);
        const SyntaxLetDecl *d = (const SyntaxLetDecl *)r.program->declarations.data[0];
        TEST_ASSERT_EQUAL_INT_MESSAGE(ok_nums[i].kind, d->initializer->kind, code);
        StringView raw = (ok_nums[i].kind == SYNTAX_KIND_INTEGER_LITERAL_EXPR)
                             ? ((const SyntaxIntegerLiteralExpr *)d->initializer)->raw_value
                             : ((const SyntaxFloatLiteralExpr *)d->initializer)->raw_value;
        TEST_ASSERT_TRUE_MESSAGE(
            ae_string_view_equal(raw, ae_string_view_from_cstr(ok_nums[i].lit)),
            code
        );
    }
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);

    test_assert_err_str("let x:T=01;", SYNTAX_ERROR_LEADING_ZERO, 8, 10);
    test_assert_err_str("let x:T=0x;", SYNTAX_ERROR_MISSING_DIGITS, 8, 10);
    test_assert_err_str("let x:T=0o8;", SYNTAX_ERROR_INVALID_DIGIT, 8, 11);
    test_assert_err_str("let x:T=1E3;", SYNTAX_ERROR_INVALID_EXPONENT, 8, 11);
    test_assert_err_str("let x:T=1__2;", SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, 8, 12);
    test_assert_err_str("let x:T=1u8z;", SYNTAX_ERROR_INVALID_NUMERIC_ADJACENCY, 8, 12);
    test_assert_err_str("let x:T=0xZZ;", SYNTAX_ERROR_INVALID_DIGIT, 8, 12);
}

/* Rune & String Literals (26) */
static void test_literals(void) {
    static const struct {
        const char *lit;
        SyntaxKind kind;
    } ok_lits[] = {
        {"'a'", SYNTAX_KIND_RUNE_LITERAL_EXPR},
        {"'\xE4\xB8\xAD'", SYNTAX_KIND_RUNE_LITERAL_EXPR},
        {"'\xF0\x9F\x98\x80'", SYNTAX_KIND_RUNE_LITERAL_EXPR},
        {"'\\0'", SYNTAX_KIND_RUNE_LITERAL_EXPR},
        {"'\\x7F'", SYNTAX_KIND_RUNE_LITERAL_EXPR},
        {"'\\u{10FFFF}'", SYNTAX_KIND_RUNE_LITERAL_EXPR},
        {"'\\n'", SYNTAX_KIND_RUNE_LITERAL_EXPR},
        {"'\\''", SYNTAX_KIND_RUNE_LITERAL_EXPR},
        {"\"\"", SYNTAX_KIND_STRING_LITERAL_EXPR},
        {"\"//\"", SYNTAX_KIND_STRING_LITERAL_EXPR},
        {"\"a\\tb\"", SYNTAX_KIND_STRING_LITERAL_EXPR},
        {"\"\xE4\xB8\xAD\"", SYNTAX_KIND_STRING_LITERAL_EXPR},
        {"\"\\\\\"", SYNTAX_KIND_STRING_LITERAL_EXPR},
        {"\"\\u{0}\"", SYNTAX_KIND_STRING_LITERAL_EXPR},
        {"\"\\\"\"", SYNTAX_KIND_STRING_LITERAL_EXPR},
    };
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    for (size_t i = 0; i < sizeof(ok_lits) / sizeof(ok_lits[0]); ++i) {
        char code[128];
        char path[32];
        snprintf(code, sizeof(code), "let x: T = %s;", ok_lits[i].lit);
        snprintf(path, sizeof(path), "lit_%zu.ae", i);
        SyntaxParseResult r = test_parse_str(sm, arena, path, code, NULL);
        TEST_ASSERT_NOT_NULL_MESSAGE(r.program, code);
        const SyntaxLetDecl *d = (const SyntaxLetDecl *)r.program->declarations.data[0];
        TEST_ASSERT_EQUAL_INT_MESSAGE(ok_lits[i].kind, d->initializer->kind, code);
        StringView raw = (ok_lits[i].kind == SYNTAX_KIND_RUNE_LITERAL_EXPR)
                             ? ((const SyntaxRuneLiteralExpr *)d->initializer)->raw_value
                             : ((const SyntaxStringLiteralExpr *)d->initializer)->raw_value;
        TEST_ASSERT_TRUE_MESSAGE(
            ae_string_view_equal(raw, ae_string_view_from_cstr(ok_lits[i].lit)),
            code
        );
    }
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);

    test_assert_err_str("let x:T='ab';", SYNTAX_ERROR_MULTIPLE_RUNE_VALUES, 8, 12);
    test_assert_err_str("let x:T='';", SYNTAX_ERROR_EMPTY_RUNE, 8, 10);
    test_assert_err_str("let x:T='\\xFF';", SYNTAX_ERROR_INVALID_HEX_ESCAPE, 9, 13);
    test_assert_err_str("let x:T=\"\\u{110000}\";", SYNTAX_ERROR_INVALID_UNICODE_SCALAR, 9, 19);
    test_assert_err_str("let x:T=\"\\u{0000000}\";", SYNTAX_ERROR_INVALID_UNICODE_ESCAPE, 9, 20);
    test_assert_err_str("let x:T=\"a\nb\";", SYNTAX_ERROR_UNTERMINATED_STRING, 8, 10);
    test_assert_err_str("let x:T=\"\\z\";", SYNTAX_ERROR_INVALID_ESCAPE, 9, 11);
    test_assert_err_str("let x:T='\\a';", SYNTAX_ERROR_INVALID_ESCAPE, 9, 11);
    test_assert_err_str("let x:T=\"\\b\";", SYNTAX_ERROR_INVALID_ESCAPE, 9, 11);
    test_assert_err_str("let x:T=\"\\f\";", SYNTAX_ERROR_INVALID_ESCAPE, 9, 11);
    test_assert_err_str("let x:T=\"\\v\";", SYNTAX_ERROR_INVALID_ESCAPE, 9, 11);
}

static void test_comment_collection(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();

    /* 1. Default ae_syntax_parse (collect_comments = false) leaves comments empty */
    const char *code =
        "// header line 1\n"
        "// header line 2\n"
        "\n"
        "/// Doc for Foo\n"
        "//// Extra slash is also doc\n"
        "@public struct Foo$[T] {\n"
        "    x: T, // inline field comment\n"
        "}\n"
        "\n"
        "/// Associated function (exercises is_associated_prefix lookahead)\n"
        "@public func Foo$[T]::get(self: &readonly Foo$[T]): T {\n"
        "    let s = \"// not a comment\";\n"
        "    let r = '/';\n"
        "    return *(self.x); // inline return\n"
        "}\n"
        "// trailing EOF comment\n";

    const Source *src = ae_source_manager_add_buffer(sm, "comments.ae", ae_string_view_from_cstr(code));

    SyntaxParseResult r_off = ae_syntax_parse(src, arena);
    TEST_ASSERT_NOT_NULL(r_off.program);
    TEST_ASSERT_EQUAL_UINT64(0u, r_off.program->comments.count);
    TEST_ASSERT_NULL(r_off.program->comments.data);

    SyntaxParseResult r_ex_off = ae_syntax_parse_ex(src, false, arena);
    TEST_ASSERT_NOT_NULL(r_ex_off.program);
    TEST_ASSERT_EQUAL_UINT64(0u, r_ex_off.program->comments.count);

    /* 2. ae_syntax_parse_ex(src, true, arena) collects all 8 comments with exact metadata & zero lookahead duplicates */
    SyntaxParseResult r_on = ae_syntax_parse_ex(src, true, arena);
    TEST_ASSERT_NOT_NULL(r_on.program);
    TEST_ASSERT_EQUAL_UINT64(8u, r_on.program->comments.count);

    const SyntaxComment *cs = r_on.program->comments.data;
    /* [0]: "// header line 1" on line 1 */
    TEST_ASSERT_EQUAL_UINT32(1u, cs[0].line);
    TEST_ASSERT_FALSE(cs[0].is_doc);
    TEST_ASSERT_FALSE(cs[0].is_inline);
    TEST_ASSERT_FALSE(cs[0].blank_before);

    /* [1]: "// header line 2" on line 2 */
    TEST_ASSERT_EQUAL_UINT32(2u, cs[1].line);
    TEST_ASSERT_FALSE(cs[1].is_doc);
    TEST_ASSERT_FALSE(cs[1].is_inline);
    TEST_ASSERT_FALSE(cs[1].blank_before);

    /* [2]: "/// Doc for Foo" on line 4 (after blank line 3) */
    TEST_ASSERT_EQUAL_UINT32(4u, cs[2].line);
    TEST_ASSERT_TRUE(cs[2].is_doc);
    TEST_ASSERT_FALSE(cs[2].is_inline);
    TEST_ASSERT_TRUE(cs[2].blank_before);

    /* [3]: "//// Extra slash is also doc" on line 5 */
    TEST_ASSERT_EQUAL_UINT32(5u, cs[3].line);
    TEST_ASSERT_TRUE(cs[3].is_doc);
    TEST_ASSERT_FALSE(cs[3].is_inline);
    TEST_ASSERT_FALSE(cs[3].blank_before);

    /* [4]: "// inline field comment" on line 7 */
    TEST_ASSERT_EQUAL_UINT32(7u, cs[4].line);
    TEST_ASSERT_FALSE(cs[4].is_doc);
    TEST_ASSERT_TRUE(cs[4].is_inline);
    TEST_ASSERT_FALSE(cs[4].blank_before);

    /* [5]: "/// Associated function..." on line 10 (after blank line 9) */
    TEST_ASSERT_EQUAL_UINT32(10u, cs[5].line);
    TEST_ASSERT_TRUE(cs[5].is_doc);
    TEST_ASSERT_FALSE(cs[5].is_inline);
    TEST_ASSERT_TRUE(cs[5].blank_before);

    /* [6]: "// inline return" on line 14 */
    TEST_ASSERT_EQUAL_UINT32(14u, cs[6].line);
    TEST_ASSERT_FALSE(cs[6].is_doc);
    TEST_ASSERT_TRUE(cs[6].is_inline);
    TEST_ASSERT_FALSE(cs[6].blank_before);

    /* [7]: "// trailing EOF comment" on line 16 (no blank line after '}') */
    TEST_ASSERT_EQUAL_UINT32(16u, cs[7].line);
    TEST_ASSERT_FALSE(cs[7].is_doc);
    TEST_ASSERT_FALSE(cs[7].is_inline);
    TEST_ASSERT_FALSE(cs[7].blank_before);

    /* 3. Comment-only file with CRLF */
    const char *only_cm = "\r\n// c1\r\n\r\n/// c2";
    const Source *src2 = ae_source_manager_add_buffer(sm, "only_cm.ae", ae_string_view_from_cstr(only_cm));
    SyntaxParseResult r2 = ae_syntax_parse_ex(src2, true, arena);
    TEST_ASSERT_NOT_NULL(r2.program);
    TEST_ASSERT_EQUAL_UINT64(0u, r2.program->declarations.count);
    TEST_ASSERT_EQUAL_UINT64(2u, r2.program->comments.count);
    TEST_ASSERT_EQUAL_UINT32(2u, r2.program->comments.data[0].line);
    TEST_ASSERT_FALSE(r2.program->comments.data[0].blank_before);
    TEST_ASSERT_EQUAL_UINT32(4u, r2.program->comments.data[1].line);
    TEST_ASSERT_TRUE(r2.program->comments.data[1].is_doc);
    TEST_ASSERT_TRUE(r2.program->comments.data[1].blank_before);

    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

void run_syntax_lex_tests(void) {
    RUN_TEST(test_source_bytes);
    RUN_TEST(test_lex);
    RUN_TEST(test_numbers);
    RUN_TEST(test_literals);
    RUN_TEST(test_comment_collection);
}
