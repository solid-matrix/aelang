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
    Source src = {"direct.ae", {buf, len}, ls, 1, NULL};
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
        {"b'a'", SYNTAX_KIND_BYTE_LITERAL_EXPR},
        {"b'A'", SYNTAX_KIND_BYTE_LITERAL_EXPR},
        {"b'\"'", SYNTAX_KIND_BYTE_LITERAL_EXPR},
        {"b'\\0'", SYNTAX_KIND_BYTE_LITERAL_EXPR},
        {"b'\\n'", SYNTAX_KIND_BYTE_LITERAL_EXPR},
        {"b'\\r'", SYNTAX_KIND_BYTE_LITERAL_EXPR},
        {"b'\\t'", SYNTAX_KIND_BYTE_LITERAL_EXPR},
        {"b'\\\\'", SYNTAX_KIND_BYTE_LITERAL_EXPR},
        {"b'\\''", SYNTAX_KIND_BYTE_LITERAL_EXPR},
        {"b'\\\"'", SYNTAX_KIND_BYTE_LITERAL_EXPR},
        {"b'\\x00'", SYNTAX_KIND_BYTE_LITERAL_EXPR},
        {"b'\\x7F'", SYNTAX_KIND_BYTE_LITERAL_EXPR},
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
        StringView raw = (ok_lits[i].kind == SYNTAX_KIND_BYTE_LITERAL_EXPR)
                             ? ((const SyntaxByteLiteralExpr *)d->initializer)->raw_value
                             : ((ok_lits[i].kind == SYNTAX_KIND_RUNE_LITERAL_EXPR)
                                    ? ((const SyntaxRuneLiteralExpr *)d->initializer)->raw_value
                                    : ((const SyntaxStringLiteralExpr *)d->initializer)->raw_value);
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

    /* Byte literal errors & boundary disambiguation */
    test_assert_err_str("let x:T=b'';", SYNTAX_ERROR_EMPTY_BYTE, 8, 11);
    test_assert_err_str("let x:T=b'ab';", SYNTAX_ERROR_MULTIPLE_BYTE_VALUES, 8, 13);
    test_assert_err_str("let x:T=b'a", SYNTAX_ERROR_UNTERMINATED_BYTE, 8, 11);
    test_assert_err_str("let x:T=b'a\n';", SYNTAX_ERROR_UNTERMINATED_BYTE, 8, 11);
    test_assert_err_str("let x:T=b'\\", SYNTAX_ERROR_UNTERMINATED_BYTE, 8, 11);
    test_assert_err_str("let x:T=b'\xE4\xB8\xAD';", SYNTAX_ERROR_NON_ASCII_BYTE, 10, 13);
    test_assert_err_str("let x:T=b'a\xE4\xB8\xAD';", SYNTAX_ERROR_NON_ASCII_BYTE, 11, 14);
    test_assert_err_str("let x:T=b'\\u{41}';", SYNTAX_ERROR_INVALID_ESCAPE, 10, 12);
    test_assert_err_str("let x:T=b'\\u';", SYNTAX_ERROR_INVALID_ESCAPE, 10, 12);
    test_assert_err_str("let x:T=b'\\x80';", SYNTAX_ERROR_INVALID_HEX_ESCAPE, 10, 14);
    test_assert_err_str("let x:T=b'\\xFF';", SYNTAX_ERROR_INVALID_HEX_ESCAPE, 10, 14);
    test_assert_err_str("let x:T=b'\\a';", SYNTAX_ERROR_INVALID_ESCAPE, 10, 12);
    test_assert_err_str("let x:T=b 'a';", SYNTAX_ERROR_EXPECTED_SEMICOLON, 10, 10);
    test_assert_err_str("let x:T=B'a';", SYNTAX_ERROR_EXPECTED_SEMICOLON, 9, 9);
    test_assert_err_str("let x:T=b\"abc\";", SYNTAX_ERROR_EXPECTED_SEMICOLON, 9, 9);

    /* Identifier 'b' remains ordinary and coexists with b'x' */
    {
        SourceManager *sm2 = ae_source_manager_create();
        Arena *a2 = ae_arena_create();
        SyntaxParseResult br = test_parse_str(sm2, a2, "b_ident.ae", "func f(b: u8): bool { return b == b'b'; }", NULL);
        TEST_ASSERT_NOT_NULL(br.program);
        ae_arena_destroy(a2);
        ae_source_manager_destroy(sm2);
    }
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

static void test_lex_utf8_and_number_edges(void) {
    /* Valid UTF-8 boundary scalars in comments, runes, and strings */
    test_assert_ok_str("// \xC2\x80 \xDF\xBF \xE0\xA0\x80 \xED\x9F\xBF \xEE\x80\x80 \xEF\xBF\xBF \xF0\x90\x80\x80 \xF4\x8F\xBF\xBF\n");
    test_assert_ok_str("let a: T = '\xC2\x80'; let b: T = '\xDF\xBF'; let c: T = '\xE0\xA0\x80'; let d: T = '\xED\x9F\xBF';");
    test_assert_ok_str("let e: T = '\xEE\x80\x80'; let f: T = '\xF0\x90\x80\x80'; let g: T = '\xF4\x8F\xBF\xBF';");
    test_assert_ok_str("let s: T = \"\xC2\x80\xDF\xBF\xE0\xA0\x80\xED\x9F\xBF\xEE\x80\x80\xF0\x90\x80\x80\xF4\x8F\xBF\xBF\";");

    /* Invalid UTF-8 exact maximal-subpart spans */
    {
        const uint8_t u_cont[] = {0x80, 0x41};
        const uint8_t u_c1[] = {0xC1, 0x80};
        const uint8_t u_e0_overlong[] = {0xE0, 0x9F, 0x80};
        const uint8_t u_e0_trunc[] = {0xE0, 0xA0, 0x41};
        const uint8_t u_ed_trunc[] = {0xED, 0x9F, 0x41};
        const uint8_t u_f0_overlong[] = {0xF0, 0x8F, 0x80, 0x80};
        const uint8_t u_f4_high[] = {0xF4, 0x90, 0x80, 0x80};
        const uint8_t u_f4_trunc[] = {0xF4, 0x8F, 0x80, 0x41};
        const uint8_t u_f5[] = {0xF5, 0x80, 0x80, 0x80};
        assert_direct_err_bytes(u_cont, sizeof(u_cont), SYNTAX_ERROR_INVALID_UTF8, 0, 1, "UTF8-cont");
        assert_direct_err_bytes(u_c1, sizeof(u_c1), SYNTAX_ERROR_INVALID_UTF8, 0, 1, "UTF8-c1");
        assert_direct_err_bytes(u_e0_overlong, sizeof(u_e0_overlong), SYNTAX_ERROR_INVALID_UTF8, 0, 1, "UTF8-e0-overlong");
        assert_direct_err_bytes(u_e0_trunc, sizeof(u_e0_trunc), SYNTAX_ERROR_INVALID_UTF8, 0, 2, "UTF8-e0-trunc");
        assert_direct_err_bytes(u_ed_trunc, sizeof(u_ed_trunc), SYNTAX_ERROR_INVALID_UTF8, 0, 2, "UTF8-ed-trunc");
        assert_direct_err_bytes(u_f0_overlong, sizeof(u_f0_overlong), SYNTAX_ERROR_INVALID_UTF8, 0, 1, "UTF8-f0-overlong");
        assert_direct_err_bytes(u_f4_high, sizeof(u_f4_high), SYNTAX_ERROR_INVALID_UTF8, 0, 1, "UTF8-f4-high");
        assert_direct_err_bytes(u_f4_trunc, sizeof(u_f4_trunc), SYNTAX_ERROR_INVALID_UTF8, 0, 3, "UTF8-f4-trunc");
        assert_direct_err_bytes(u_f5, sizeof(u_f5), SYNTAX_ERROR_INVALID_UTF8, 0, 1, "UTF8-f5");
    }

    /* Double BOM via SourceManager: only first BOM is stripped, second BOM is INVALID_CHARACTER [0,3) */
    {
        const uint8_t dbl_bom[] = {0xEF, 0xBB, 0xBF, 0xEF, 0xBB, 0xBF, 'l', 'e', 't', ' ', 'x', ':', 'T', ';'};
        test_assert_err_bytes(dbl_bom, sizeof(dbl_bom), SYNTAX_ERROR_INVALID_CHARACTER, 0, 3, "DOUBLE-BOM");
    }

    /* Embedded NUL in rune, \x escape, \u escape, and after backslash */
    {
        const uint8_t nul_rune[] = {'l','e','t',' ','x',':','T','=','\'',0x00,'\'',';'};
        const uint8_t nul_hex[] = {'l','e','t',' ','x',':','T','=','"','\\','x','0',0x00,'"',';'};
        const uint8_t nul_uni[] = {'l','e','t',' ','x',':','T','=','"','\\','u','{','4',0x00,'}','"',';'};
        const uint8_t nul_esc[] = {'l','e','t',' ','x',':','T','=','"','\\',0x00,'"',';'};
        test_assert_err_bytes(nul_rune, sizeof(nul_rune), SYNTAX_ERROR_EMBEDDED_NUL, 9, 10, "NUL-rune");
        test_assert_err_bytes(nul_hex, sizeof(nul_hex), SYNTAX_ERROR_EMBEDDED_NUL, 12, 13, "NUL-hex");
        test_assert_err_bytes(nul_uni, sizeof(nul_uni), SYNTAX_ERROR_EMBEDDED_NUL, 13, 14, "NUL-uni");
        test_assert_err_bytes(nul_esc, sizeof(nul_esc), SYNTAX_ERROR_EMBEDDED_NUL, 10, 11, "NUL-esc");
    }

    /* Bare CR terminates rune & string literals */
    test_assert_err_str("let x:T='a\r';", SYNTAX_ERROR_UNTERMINATED_RUNE, 8, 10);
    test_assert_err_str("let x:T=\"a\r\";", SYNTAX_ERROR_UNTERMINATED_STRING, 8, 10);

    /* Escape edge cases: boundaries & priority */
    test_assert_ok_str("let x:T='\\x00'; let y:T='\\x7f'; let z:T=\"\\u{000041}\\u{D7FF}\\u{E000}\\u{10FFFF}\";");
    test_assert_err_str("let x:T='\\x0';", SYNTAX_ERROR_INVALID_HEX_ESCAPE, 9, 12);
    test_assert_err_str("let x:T='\\x0G';", SYNTAX_ERROR_INVALID_HEX_ESCAPE, 9, 13);
    test_assert_err_str("let x:T=\"\\x0\n\";", SYNTAX_ERROR_INVALID_HEX_ESCAPE, 9, 12);
    test_assert_err_str("let x:T=\"\\u\";", SYNTAX_ERROR_INVALID_UNICODE_ESCAPE, 9, 11);
    test_assert_err_str("let x:T=\"\\u41\";", SYNTAX_ERROR_INVALID_UNICODE_ESCAPE, 9, 12);
    test_assert_err_str("let x:T=\"\\u{41\";", SYNTAX_ERROR_INVALID_UNICODE_ESCAPE, 9, 14);
    test_assert_err_str("let x:T=\"\\u{41\n\";", SYNTAX_ERROR_INVALID_UNICODE_ESCAPE, 9, 14);
    test_assert_err_str("let x:T=\"\\u{41g}\";", SYNTAX_ERROR_INVALID_UNICODE_ESCAPE, 9, 16);
    test_assert_err_str("let x:T=\"\\u{D800g}\";", SYNTAX_ERROR_INVALID_UNICODE_ESCAPE, 9, 18);
    test_assert_err_str("let x:T=\"\\u{DFFF}\";", SYNTAX_ERROR_INVALID_UNICODE_SCALAR, 9, 17);
    test_assert_err_str("let x:T='\\", SYNTAX_ERROR_UNTERMINATED_RUNE, 8, 10);
    test_assert_err_str("let x:T=\"\\\n\";", SYNTAX_ERROR_UNTERMINATED_STRING, 8, 10);
    test_assert_err_str("let x:T='ab\\q';", SYNTAX_ERROR_INVALID_ESCAPE, 11, 13);

    /* Numeric edge cases (valid) */
    test_assert_ok_str("let a:T=0_u8; let b:T=0_i64; let c:T=0_f32; let d:T=0_f64; let e:T=0.0; let f:T=0e0; let g:T=0e+0; let h:T=0e-0;");
    test_assert_ok_str("let a:T=0b_0; let b:T=0o_0; let c:T=0x_0; let d:T=0x1_f32_u8; let e:T=1.5e+0_1_f64; let f:T=1_0_0_i; let g:T=1_0_0_u;");

    /* Numeric edge cases (invalid & exact spans) */
    test_assert_err_str("let x:T=0B1;", SYNTAX_ERROR_INVALID_NUMERIC_PREFIX, 8, 11);
    test_assert_err_str("let x:T=0O7;", SYNTAX_ERROR_INVALID_NUMERIC_PREFIX, 8, 11);
    test_assert_err_str("let x:T=0b;", SYNTAX_ERROR_MISSING_DIGITS, 8, 10);
    test_assert_err_str("let x:T=0o;", SYNTAX_ERROR_MISSING_DIGITS, 8, 10);
    test_assert_err_str("let x:T=0b_2;", SYNTAX_ERROR_INVALID_DIGIT, 8, 12);
    test_assert_err_str("let x:T=0x_z;", SYNTAX_ERROR_INVALID_DIGIT, 8, 12);
    test_assert_err_str("let x:T=00;", SYNTAX_ERROR_LEADING_ZERO, 8, 10);
    test_assert_err_str("let x:T=0_0;", SYNTAX_ERROR_LEADING_ZERO, 8, 11);
    test_assert_err_str("let x:T=0_1;", SYNTAX_ERROR_LEADING_ZERO, 8, 11);
    test_assert_err_str("let x:T=00.5;", SYNTAX_ERROR_LEADING_ZERO, 8, 12);
    test_assert_err_str("let x:T=0_0.5;", SYNTAX_ERROR_LEADING_ZERO, 8, 13);
    test_assert_err_str("let x:T=1_;", SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, 8, 10);
    test_assert_err_str("let x:T=1.2_;", SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, 8, 12);
    test_assert_err_str("let x:T=1_.2;", SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, 8, 12);
    test_assert_err_str("let x:T=1_e2;", SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, 8, 12);
    test_assert_err_str("let x:T=1.0_e2;", SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, 8, 14);
    test_assert_err_str("let x:T=1e_2;", SYNTAX_ERROR_INVALID_EXPONENT, 8, 12);
    test_assert_err_str("let x:T=1e+_2;", SYNTAX_ERROR_INVALID_EXPONENT, 8, 13);
    test_assert_err_str("let x:T=1e2_;", SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, 8, 12);
    test_assert_err_str("let x:T=1__i32;", SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, 8, 14);
    test_assert_err_str("let x:T=1.0__f32;", SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, 8, 16);
    test_assert_err_str("let x:T=0x_;", SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, 8, 11);
    test_assert_err_str("let x:T=0x__1;", SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, 8, 13);
    test_assert_err_str("let x:T=0x1__2;", SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, 8, 14);
    test_assert_err_str("let x:T=1e;", SYNTAX_ERROR_INVALID_EXPONENT, 8, 10);
    test_assert_err_str("let x:T=1e-;", SYNTAX_ERROR_INVALID_EXPONENT, 8, 11);
    test_assert_err_str("let x:T=1e+a;", SYNTAX_ERROR_INVALID_EXPONENT, 8, 12);
    test_assert_err_str("let x:T=1.0E2;", SYNTAX_ERROR_INVALID_EXPONENT, 8, 13);
    test_assert_err_str("let x:T=1_f16;", SYNTAX_ERROR_INVALID_NUMERIC_SUFFIX, 8, 13);
    test_assert_err_str("let x:T=1.0_i32;", SYNTAX_ERROR_INVALID_NUMERIC_SUFFIX, 8, 15);
    test_assert_err_str("let x:T=1e2_u32;", SYNTAX_ERROR_INVALID_NUMERIC_SUFFIX, 8, 15);
    test_assert_err_str("let x:T=0b1_f32;", SYNTAX_ERROR_INVALID_NUMERIC_SUFFIX, 8, 15);
    test_assert_err_str("let x:T=0o7_f64;", SYNTAX_ERROR_INVALID_NUMERIC_SUFFIX, 8, 15);
    test_assert_err_str("let x:T=0b1f32;", SYNTAX_ERROR_INVALID_NUMERIC_SUFFIX, 8, 14);
    test_assert_err_str("let x:T=1i32_foo;", SYNTAX_ERROR_INVALID_NUMERIC_ADJACENCY, 8, 16);
    test_assert_err_str("let x:T=1f32x;", SYNTAX_ERROR_INVALID_NUMERIC_ADJACENCY, 8, 13);
    test_assert_err_str("let x:T=1_i_x;", SYNTAX_ERROR_INVALID_NUMERIC_ADJACENCY, 8, 13);
    test_assert_err_str("let x:T=0x1_u8x;", SYNTAX_ERROR_INVALID_NUMERIC_ADJACENCY, 8, 15);
    test_assert_err_str("let x:T=1.0e+1e-2;", SYNTAX_ERROR_INVALID_NUMBER, 8, 17);

    /* '1.e5' and '1._2' stop decimal before '.' -> DotExpr */
    {
        SourceManager *sm = ae_source_manager_create();
        Arena *arena = ae_arena_create();
        SyntaxParseResult r = test_parse_str(sm, arena, "dot_e.ae", "let x:T=1.e5;", NULL);
        TEST_ASSERT_NOT_NULL(r.program);
        const SyntaxDotExpr *dot = (const SyntaxDotExpr *)((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_DOT_EXPR, dot->header.kind);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_INTEGER_LITERAL_EXPR, dot->expression->kind);
        test_assert_ident(dot->member, "e5", "1.e5 member");

        r = test_parse_str(sm, arena, "dot_u.ae", "let x:T=1._2;", NULL);
        TEST_ASSERT_NOT_NULL(r.program);
        dot = (const SyntaxDotExpr *)((const SyntaxLetDecl *)r.program->declarations.data[0])->initializer;
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_DOT_EXPR, dot->header.kind);
        TEST_ASSERT_EQUAL_INT(SYNTAX_KIND_INTEGER_LITERAL_EXPR, dot->expression->kind);
        test_assert_ident(dot->member, "_2", "1._2 member");
        ae_arena_destroy(arena);
        ae_source_manager_destroy(sm);
    }

    /* Comment collection with comments inside lookahead regions and bare CR */
    {
        SourceManager *sm = ae_source_manager_create();
        Arena *arena = ae_arena_create();
        const char *code =
            "let A // c1\r"
            "::x: T = T{ a // c2\r"
            "= 1 };\r";
        const Source *src = ae_source_manager_add_buffer(sm, "cr_lookahead.ae", ae_string_view_from_cstr(code));
        SyntaxParseResult r = ae_syntax_parse_ex(src, true, arena);
        TEST_ASSERT_NOT_NULL(r.program);
        TEST_ASSERT_EQUAL_size_t(2u, r.program->comments.count);
        TEST_ASSERT_EQUAL_UINT32(1u, r.program->comments.data[0].line);
        TEST_ASSERT_TRUE(r.program->comments.data[0].is_inline);
        TEST_ASSERT_EQUAL_UINT32(2u, r.program->comments.data[1].line);
        TEST_ASSERT_TRUE(r.program->comments.data[1].is_inline);
        ae_arena_destroy(arena);
        ae_source_manager_destroy(sm);
    }
}

static void test_lex_non_exponent_e_adjacency_span(void) {
    /* Non-exponent 'e' inside adjacent identifier MUST NOT swallow following '+2' / '-2' */
    test_assert_err_str("let x:T=1true+2;", SYNTAX_ERROR_INVALID_NUMERIC_ADJACENCY, 8, 13);
    test_assert_err_str("let x:T=1_size-2;", SYNTAX_ERROR_INVALID_DIGIT_SEPARATOR, 8, 14);
    test_assert_err_str("let x:T=1e2true+3;", SYNTAX_ERROR_INVALID_NUMERIC_ADJACENCY, 8, 15);
    test_assert_err_str("let x:T=1.5true-2;", SYNTAX_ERROR_INVALID_NUMERIC_ADJACENCY, 8, 15);
}

void run_syntax_lex_tests(void) {
    RUN_TEST(test_source_bytes);
    RUN_TEST(test_lex);
    RUN_TEST(test_numbers);
    RUN_TEST(test_literals);
    RUN_TEST(test_comment_collection);
    RUN_TEST(test_lex_utf8_and_number_edges);
    RUN_TEST(test_lex_non_exponent_e_adjacency_span);
}
