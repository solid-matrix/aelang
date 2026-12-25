#include <solid/syntax/syntax.h>
#include <solid/syntax/syntax.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "test_syntax_helpers.h"

static const char *g_exe_path = NULL;

void setUp(void) {}
void tearDown(void) {}

SyntaxParseResult test_parse_bytes(
    SourceManager *sm,
    Arena *arena,
    const char *path,
    const uint8_t *bytes,
    size_t len,
    const Source **out_source
) {
    const Source *src = solid_source_manager_add_buffer(sm, path, (StringView){bytes, len});
    TEST_ASSERT_NOT_NULL(src);
    if (out_source != NULL) {
        *out_source = src;
    }
    return solid_syntax_parse(src, arena);
}

SyntaxParseResult test_parse_str(
    SourceManager *sm,
    Arena *arena,
    const char *path,
    const char *text,
    const Source **out_source
) {
    return test_parse_bytes(sm, arena, path, (const uint8_t *)text, strlen(text), out_source);
}

void test_assert_ok_str(const char *text) {
    SourceManager *sm = solid_source_manager_create();
    Arena *arena = solid_arena_create();
    const Source *src = NULL;
    SyntaxParseResult r = test_parse_str(sm, arena, "ok.sl", text, &src);
    TEST_ASSERT_NOT_NULL_MESSAGE(r.program, text);
    TEST_ASSERT_NULL(r.diagnostics.data);
    TEST_ASSERT_EQUAL_size_t(0, r.diagnostics.count);
    TEST_ASSERT_EQUAL_size_t(0, r.program->header.span.begin);
    TEST_ASSERT_EQUAL_size_t(src->content.length, r.program->header.span.end);
    solid_arena_destroy(arena);
    solid_source_manager_destroy(sm);
}

void test_assert_err_bytes(
    const uint8_t *bytes,
    size_t len,
    SyntaxDiagnosticCode expected_code,
    size_t expected_begin,
    size_t expected_end,
    const char *label
) {
    SourceManager *sm = solid_source_manager_create();
    Arena *arena = solid_arena_create();
    const Source *src = NULL;
    SyntaxParseResult r = test_parse_bytes(sm, arena, "err.sl", bytes, len, &src);
    TEST_ASSERT_NULL_MESSAGE(r.program, label);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(1, r.diagnostics.count, label);
    TEST_ASSERT_NOT_NULL_MESSAGE(r.diagnostics.data, label);
    Diagnostic d = r.diagnostics.data[0];
    TEST_ASSERT_EQUAL_INT_MESSAGE(DIAGNOSTIC_STAGE_PARSE, d.stage, label);
    TEST_ASSERT_EQUAL_INT_MESSAGE(DIAGNOSTIC_SEVERITY_ERROR, d.severity, label);
    TEST_ASSERT_EQUAL_PTR_MESSAGE(src, d.source, label);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE((DiagnosticCode)expected_code, d.code, label);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(expected_begin, d.span.begin, label);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(expected_end, d.span.end, label);
    TEST_ASSERT_NULL_MESSAGE(d.message.data, label);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(0, d.message.length, label);
    solid_arena_destroy(arena);
    solid_source_manager_destroy(sm);
}

void test_assert_err_str(
    const char *text,
    SyntaxDiagnosticCode expected_code,
    size_t expected_begin,
    size_t expected_end
) {
    test_assert_err_bytes(
        (const uint8_t *)text,
        strlen(text),
        expected_code,
        expected_begin,
        expected_end,
        text
    );
}

void test_assert_span(Span actual, size_t begin, size_t end, const char *label) {
    TEST_ASSERT_EQUAL_size_t_MESSAGE(begin, actual.begin, label);
    TEST_ASSERT_EQUAL_size_t_MESSAGE(end, actual.end, label);
}

void test_assert_ident(const SyntaxIdentifier *id, const char *expected, const char *label) {
    TEST_ASSERT_NOT_NULL_MESSAGE(id, label);
    TEST_ASSERT_EQUAL_INT_MESSAGE(SYNTAX_KIND_IDENTIFIER, id->header.kind, label);
    TEST_ASSERT_TRUE_MESSAGE(
        solid_string_view_equal(id->value, solid_string_view_from_cstr(expected)),
        label
    );
}

static int run_death_case(const char *name) {
#ifdef _WIN32
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    Arena *arena = solid_arena_create();
    const uint8_t empty_buf[1] = {0};
    const size_t line0[1] = {0};
    Source valid_empty = {"empty.sl", {empty_buf, 0}, line0, 1};

    if (strcmp(name, "api_003_null_source") == 0) {
        (void)solid_syntax_parse(NULL, arena);
    } else if (strcmp(name, "api_004_null_arena") == 0) {
        (void)solid_syntax_parse(&valid_empty, NULL);
    } else if (strcmp(name, "api_005_null_content_data") == 0) {
        Source bad = {"bad.sl", {NULL, 0}, line0, 1};
        (void)solid_syntax_parse(&bad, arena);
    } else if (strcmp(name, "api_006_null_line_starts") == 0) {
        Source bad = {"bad.sl", {empty_buf, 0}, NULL, 1};
        (void)solid_syntax_parse(&bad, arena);
    } else if (strcmp(name, "api_007_zero_line_count") == 0) {
        Source bad = {"bad.sl", {empty_buf, 0}, line0, 0};
        (void)solid_syntax_parse(&bad, arena);
    }

    solid_arena_destroy(arena);
    return 0;
}

static void assert_aborts(const char *case_name) {
#ifdef _WIN32
    char cmd[1024];
    int n = snprintf(cmd, sizeof(cmd), "\"%s\" --death %s", g_exe_path, case_name);
    TEST_ASSERT_TRUE(n > 0 && (size_t)n < sizeof(cmd));

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    memset(&pi, 0, sizeof(pi));
    si.cb = sizeof(si);

    BOOL ok = CreateProcessA(
        NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi
    );
    TEST_ASSERT_TRUE_MESSAGE(ok, case_name);
    WaitForSingleObject(pi.hProcess, 10000);
    DWORD exit_code = 0;
    GetExitCodeProcess(pi.hProcess, &exit_code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    TEST_ASSERT_NOT_EQUAL_UINT32_MESSAGE(0u, (uint32_t)exit_code, case_name);
#else
    pid_t pid = fork();
    TEST_ASSERT_TRUE(pid >= 0);
    if (pid == 0) {
        _exit(run_death_case(case_name));
    }
    int status = 0;
    TEST_ASSERT_EQUAL_INT(pid, waitpid(pid, &status, 0));
    TEST_ASSERT_TRUE_MESSAGE(WIFSIGNALED(status) || WEXITSTATUS(status) != 0, case_name);
#endif
}

/* API & Lifecycle (12) */
static void test_api(void) {
    /* SYNTAX-API-001 (header included twice above) & API-002 */
    SyntaxParseResult (*fn)(const Source *, Arena *) = solid_syntax_parse;
    TEST_ASSERT_NOT_NULL(fn);

    /* SYNTAX-API-003..007 */
    assert_aborts("api_003_null_source");
    assert_aborts("api_004_null_arena");
    assert_aborts("api_005_null_content_data");
    assert_aborts("api_006_null_line_starts");
    assert_aborts("api_007_zero_line_count");

    /* SYNTAX-API-008: self-constructed valid empty Source */
    {
        Arena *arena = solid_arena_create();
        const uint8_t nul[1] = {0};
        const size_t ls[1] = {0};
        Source custom = {"custom.sl", {nul, 0}, ls, 1};
        SyntaxParseResult r = solid_syntax_parse(&custom, arena);
        TEST_ASSERT_NOT_NULL(r.program);
        test_assert_span(r.program->header.span, 0, 0, "API-008");
        TEST_ASSERT_EQUAL_size_t(0, r.program->declarations.count);
        TEST_ASSERT_NULL(r.diagnostics.data);
        solid_arena_destroy(arena);
    }

    /* SYNTAX-API-009..012 */
    {
        SourceManager *sm = solid_source_manager_create();
        Arena *arena = solid_arena_create();
        int *existing = (int *)solid_arena_malloc(arena, sizeof(int));
        *existing = 4242;

        SyntaxParseResult r9 = test_parse_str(sm, arena, "a9.sl", "struct S;", NULL);
        TEST_ASSERT_NOT_NULL(r9.program);
        TEST_ASSERT_EQUAL_INT(4242, *existing);

        SyntaxParseResult r10a = test_parse_str(sm, arena, "a10a.sl", "let x:T;", NULL);
        const SyntaxNode *saved_ptr = r10a.program->declarations.data[0];
        SyntaxParseResult r10b = test_parse_str(sm, arena, "a10b.sl", "let y:T;", NULL);
        TEST_ASSERT_EQUAL_PTR(saved_ptr, r10a.program->declarations.data[0]);
        test_assert_ident(((const SyntaxLetDecl *)r10a.program->declarations.data[0])->name, "x", "API-010a");
        test_assert_ident(((const SyntaxLetDecl *)r10b.program->declarations.data[0])->name, "y", "API-010b");

        const Source *s11 = NULL;
        SyntaxParseResult r11 = test_parse_str(sm, arena, "a11.sl", "let x:;", &s11);
        TEST_ASSERT_NULL(r11.program);
        TEST_ASSERT_EQUAL_UINT16(SYNTAX_ERROR_EXPECTED_TYPE, r11.diagnostics.data[0].code);
        test_assert_span(r11.diagnostics.data[0].span, 6, 6, "API-011");
        TEST_ASSERT_EQUAL_PTR(s11, r11.diagnostics.data[0].source);

        SyntaxParseResult r12a = test_parse_str(sm, arena, "a12a.sl", "return;", NULL);
        SyntaxParseResult r12b = test_parse_str(sm, arena, "a12b.sl", "", NULL);
        TEST_ASSERT_NULL(r12a.program);
        TEST_ASSERT_EQUAL_UINT16(SYNTAX_ERROR_EXPECTED_DECLARATION, r12a.diagnostics.data[0].code);
        TEST_ASSERT_NOT_NULL(r12b.program);
        TEST_ASSERT_EQUAL_size_t(0, r12b.program->declarations.count);

        solid_arena_destroy(arena);
        solid_source_manager_destroy(sm);
    }
}

/* Thread worker for SYNTAX-STABILITY-004 */
typedef struct ThreadParseArg {
    const Source *source;
    bool ok;
} ThreadParseArg;

#ifdef _WIN32
static DWORD WINAPI thread_parse_worker(LPVOID param) {
    ThreadParseArg *arg = (ThreadParseArg *)param;
    Arena *arena = solid_arena_create();
    SyntaxParseResult r = solid_syntax_parse(arg->source, arena);
    arg->ok = (r.program != NULL && r.program->declarations.count == 1 &&
               r.diagnostics.count == 0);
    solid_arena_destroy(arena);
    return 0;
}
#else
static void *thread_parse_worker(void *param) {
    ThreadParseArg *arg = (ThreadParseArg *)param;
    Arena *arena = solid_arena_create();
    SyntaxParseResult r = solid_syntax_parse(arg->source, arena);
    arg->ok = (r.program != NULL && r.program->declarations.count == 1 &&
               r.diagnostics.count == 0);
    solid_arena_destroy(arena);
    return NULL;
}
#endif

/* Stability & Independence (7) */
static void test_stability(void) {
    SourceManager *sm = solid_source_manager_create();

    /* STABILITY-001 */
    {
        const Source *s = solid_source_manager_add_buffer(sm, "st1.sl", SOLID_STRING_VIEW_LIT("let x:T=1;"));
        Arena *a = solid_arena_create();
        Arena *b = solid_arena_create();
        SyntaxParseResult ra = solid_syntax_parse(s, a);
        SyntaxParseResult rb = solid_syntax_parse(s, b);
        TEST_ASSERT_NOT_NULL(ra.program);
        TEST_ASSERT_NOT_NULL(rb.program);
        TEST_ASSERT_EQUAL_size_t(ra.program->declarations.count, rb.program->declarations.count);
        solid_arena_destroy(a);
        solid_arena_destroy(b);
    }

    /* STABILITY-002 & 003 */
    {
        const Source *s2 = solid_source_manager_add_buffer(sm, "st2.sl", SOLID_STRING_VIEW_LIT("let x:T=;"));
        const Source *s3 = solid_source_manager_add_buffer(sm, "st3.sl", SOLID_STRING_VIEW_LIT("let x:T=;"));
        Arena *a = solid_arena_create();
        SyntaxParseResult r2a = solid_syntax_parse(s2, a);
        SyntaxParseResult r2b = solid_syntax_parse(s2, a);
        SyntaxParseResult r3 = solid_syntax_parse(s3, a);
        TEST_ASSERT_EQUAL_PTR(s2, r2a.diagnostics.data[0].source);
        TEST_ASSERT_EQUAL_PTR(s2, r2b.diagnostics.data[0].source);
        TEST_ASSERT_EQUAL_PTR(s3, r3.diagnostics.data[0].source);
        TEST_ASSERT_EQUAL_UINT16(600, r2a.diagnostics.data[0].code);
        TEST_ASSERT_EQUAL_UINT16(600, r3.diagnostics.data[0].code);
        solid_arena_destroy(a);
    }

    /* STABILITY-004: concurrent parse of shared read-only Source */
    {
        const Source *s4 = solid_source_manager_add_buffer(sm, "st4.sl", SOLID_STRING_VIEW_LIT("let x:T;"));
        ThreadParseArg t1 = {s4, false};
        ThreadParseArg t2 = {s4, false};
#ifdef _WIN32
        HANDLE h1 = CreateThread(NULL, 0, thread_parse_worker, &t1, 0, NULL);
        HANDLE h2 = CreateThread(NULL, 0, thread_parse_worker, &t2, 0, NULL);
        TEST_ASSERT_NOT_NULL(h1);
        TEST_ASSERT_NOT_NULL(h2);
        WaitForSingleObject(h1, 10000);
        WaitForSingleObject(h2, 10000);
        CloseHandle(h1);
        CloseHandle(h2);
#else
        pthread_t h1, h2;
        TEST_ASSERT_EQUAL_INT(0, pthread_create(&h1, NULL, thread_parse_worker, &t1));
        TEST_ASSERT_EQUAL_INT(0, pthread_create(&h2, NULL, thread_parse_worker, &t2));
        TEST_ASSERT_EQUAL_INT(0, pthread_join(h1, NULL));
        TEST_ASSERT_EQUAL_INT(0, pthread_join(h2, NULL));
#endif
        TEST_ASSERT_TRUE(t1.ok);
        TEST_ASSERT_TRUE(t2.ok);
    }

    /* STABILITY-005 */
    {
        Arena *a = solid_arena_create();
        SyntaxParseResult r1 = test_parse_str(sm, a, "st5a.sl", "", NULL);
        SyntaxParseResult r2 = test_parse_str(sm, a, "st5b.sl", "return;", NULL);
        SyntaxParseResult r3 = test_parse_str(sm, a, "st5c.sl", "", NULL);
        TEST_ASSERT_NOT_NULL(r1.program);
        TEST_ASSERT_NULL(r2.program);
        TEST_ASSERT_EQUAL_UINT16(400, r2.diagnostics.data[0].code);
        TEST_ASSERT_NOT_NULL(r3.program);
        solid_arena_destroy(a);
    }

    /* STABILITY-006 */
    {
        const Source *sa = solid_source_manager_add_buffer(sm, "st6a.sl", SOLID_STRING_VIEW_LIT("let x:T=a+a;"));
        const Source *sb = solid_source_manager_add_buffer(sm, "st6b.sl", SOLID_STRING_VIEW_LIT("let x:T=a+a;"));
        Arena *arena = solid_arena_create();
        SyntaxParseResult ra = solid_syntax_parse(sa, arena);
        SyntaxParseResult rb = solid_syntax_parse(sb, arena);
        const SyntaxBinaryExpr *ba = (const SyntaxBinaryExpr *)((const SyntaxLetDecl *)ra.program->declarations.data[0])->initializer;
        const SyntaxBinaryExpr *bb = (const SyntaxBinaryExpr *)((const SyntaxLetDecl *)rb.program->declarations.data[0])->initializer;
        TEST_ASSERT_NOT_EQUAL(ba->left, ba->right);
        const SyntaxNamed *na_l = (const SyntaxNamed *)ba->left;
        const SyntaxNamed *nb_l = (const SyntaxNamed *)bb->left;
        const SyntaxNameSegment *sega = (const SyntaxNameSegment *)na_l->segments.data[0];
        const SyntaxNameSegment *segb = (const SyntaxNameSegment *)nb_l->segments.data[0];
        TEST_ASSERT_EQUAL_PTR(sa->content.data + sega->identifier->header.span.begin, sega->identifier->value.data);
        TEST_ASSERT_EQUAL_PTR(sb->content.data + segb->identifier->header.span.begin, segb->identifier->value.data);
        solid_arena_destroy(arena);
    }

    /* STABILITY-007 */
    {
        const Source *sa = solid_source_manager_add_buffer(sm, "st7a.sl", SOLID_STRING_VIEW_LIT("struct S;"));
        const Source *sb = solid_source_manager_add_buffer(sm, "st7b.sl", SOLID_STRING_VIEW_LIT("struct S;"));
        Arena *aa = solid_arena_create();
        Arena *ab = solid_arena_create();
        (void)solid_syntax_parse(sa, aa);
        SyntaxParseResult rb = solid_syntax_parse(sb, ab);
        solid_arena_destroy(aa);
        TEST_ASSERT_NOT_NULL(rb.program);
        TEST_ASSERT_EQUAL_size_t(1, rb.program->declarations.count);
        TEST_ASSERT_EQUAL_UINT8('s', sa->content.data[0]);
        solid_arena_destroy(ab);
    }

    solid_source_manager_destroy(sm);
}

static void test_core_corpus(void) {
    static const char *const core_files[] = {
#include "syntax_corpus.inc"
    };

    SourceManager *sm = solid_source_manager_create();
    Arena *arena = solid_arena_create();
    size_t count = sizeof(core_files) / sizeof(core_files[0]);

    for (size_t i = 0; i < count; ++i) {
        const char *path = core_files[i];
        const Source *src = solid_source_manager_load_file(sm, path);
        TEST_ASSERT_NOT_NULL_MESSAGE(src, path);

        SyntaxParseResult r = solid_syntax_parse(src, arena);
        TEST_ASSERT_NOT_NULL_MESSAGE(r.program, path);
        TEST_ASSERT_NULL(r.diagnostics.data);
        TEST_ASSERT_EQUAL_size_t(0, r.diagnostics.count);
        test_assert_span(r.program->header.span, 0, src->content.length, path);
    }

    solid_arena_destroy(arena);
    solid_source_manager_destroy(sm);
}

int main(int argc, char **argv) {
    g_exe_path = argv[0];
    if (argc == 3 && strcmp(argv[1], "--death") == 0) {
        return run_death_case(argv[2]);
    }
    UNITY_BEGIN();
    RUN_TEST(test_api);
    run_syntax_lex_tests();
    run_syntax_ast_tests();
    run_syntax_diag_tests();
    RUN_TEST(test_stability);
    RUN_TEST(test_core_corpus);
    return UNITY_END();
}
