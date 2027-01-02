#include <ae/fmt/fmt.h>
#include <ae/syntax/syntax.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

#include <unity.h>

void setUp(void) {}
void tearDown(void) {}

static void assert_fmt_eq(const char *input, const char *expected) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    const Source *src = ae_source_manager_add_buffer(sm, "test.ae", ae_string_view_from_cstr(input));
    TEST_ASSERT_NOT_NULL(src);

    FmtResult r1 = ae_fmt_source(src, arena);
    TEST_ASSERT_TRUE_MESSAGE(r1.ok, "first ae_fmt_source failed");
    StringView exp_sv = ae_string_view_from_cstr(expected);
    if (!ae_string_view_equal(r1.formatted, exp_sv)) {
        fprintf(stderr, "=== EXPECTED ===\n%s=== ACTUAL ===\n%.*s================\n",
                expected, (int)r1.formatted.length, r1.formatted.data ? (const char *)r1.formatted.data : "");
        TEST_FAIL_MESSAGE("formatted output mismatch");
    }

    /* Strictly verify idempotency: fmt(fmt(x)) == fmt(x) and changed == false */
    const Source *src2 = ae_source_manager_add_buffer(sm, "test2.ae", r1.formatted);
    FmtResult r2 = ae_fmt_source(src2, arena);
    TEST_ASSERT_TRUE_MESSAGE(r2.ok, "second ae_fmt_source failed");
    TEST_ASSERT_FALSE_MESSAGE(r2.changed, "ae_fmt must be strictly idempotent");
    TEST_ASSERT_TRUE(ae_string_view_equal(r1.formatted, r2.formatted));

    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_fmt_empty_bom_and_crlf(void) {
    assert_fmt_eq("", "");
    assert_fmt_eq("   \t\r\n\r\n  ", "");
    assert_fmt_eq("\xEF\xBB\xBF@public\r\nstruct Opaque;\r\n", "@public\nstruct Opaque;\n");
}

static void test_fmt_annotations_and_types(void) {
    assert_fmt_eq(
        "@public\n"
        "@intrinsic\n"
        "func Atomic::fence_acquire();\n"
        "@public\n"
        "@intrinsic\n"
        "func Atomic::load_relaxed $[ T ] ( ptr : & readonly T ) : T\n"
        "require (@is_type(T,u32)||@is_ref(T));\n",
        "@public @intrinsic\n"
        "func Atomic::fence_acquire();\n"
        "@public @intrinsic\n"
        "func Atomic::load_relaxed$[T](ptr: &readonly T): T\n"
        "    require (@is_type(T, u32) || @is_ref(T));\n"
    );

    /* Nested references (&&T, &&func, &&readonly T) normalize to canonical `& &...` */
    assert_fmt_eq(
        "@public struct Refs { a: &&T, b: &&func(i32) cdecl: never, c: &readonly &u8, d: Array$[ u8 , 4u ], e: &&readonly u8 }\n",
        "@public\n"
        "struct Refs {\n"
        "    a: & &T,\n"
        "    b: & &func(i32) cdecl: never,\n"
        "    c: &readonly &u8,\n"
        "    d: Array$[u8, 4u],\n"
        "    e: & &readonly u8,\n"
        "}\n"
    );

    /* Enum, variant, empty body, static require on struct */
    assert_fmt_eq(
        "@public enum Empty: u32 {}\n"
        "@public struct Box$[T, N: usize] require (N > 0u) { data: Array$[T, N] }\n"
        "@public variant Opt$[T]: u8 { None, Some: T }\n",
        "@public\n"
        "enum Empty: u32 {}\n"
        "\n"
        "@public\n"
        "struct Box$[T, N: usize]\n"
        "    require (N > 0u)\n"
        "{\n"
        "    data: Array$[T, N],\n"
        "}\n"
        "\n"
        "@public\n"
        "variant Opt$[T]: u8 {\n"
        "    None,\n"
        "    Some: T,\n"
        "}\n"
    );
}

static void test_fmt_control_flow_and_composites(void) {
    /* Single-statement if/else always expands to multi-line; Style A composite literals */
    assert_fmt_eq(
        "@public\n"
        "func check(x: i32): Error {\n"
        "if(x==0_i32){return Error{code=0_u32,kind=ErrorKind::Unknown};}\n"
        "else if(x<0_i32){return Error{\n"
        "code=1_u32,\n"
        "kind=ErrorKind::InvalidInput\n"
        "};} else { return Error{}; }\n"
        "}\n",
        "@public\n"
        "func check(x: i32): Error {\n"
        "    if (x == 0_i32) {\n"
        "        return Error{ code = 0_u32, kind = ErrorKind::Unknown };\n"
        "    } else if (x < 0_i32) {\n"
        "        return Error{\n"
        "            code = 1_u32,\n"
        "            kind = ErrorKind::InvalidInput,\n"
        "        };\n"
        "    } else {\n"
        "        return Error{};\n"
        "    }\n"
        "}\n"
    );

    /* Trailing comma on single-line composite triggers multi-line expansion */
    assert_fmt_eq(
        "func mk(): Pair { return Pair{ a = 1_i32, b = 2_i32, }; }\n",
        "func mk(): Pair {\n"
        "    return Pair{\n"
        "        a = 1_i32,\n"
        "        b = 2_i32,\n"
        "    };\n"
        "}\n"
    );

    /* Multi-line binary chain normalizes operator to start of line without stair-stepping */
    assert_fmt_eq(
        "func ok(a: i32, b: i32, c: i32): bool {\n"
        "    return a > 0_i32 &&\n"
        "      b > 0_i32 &&\n"
        "        c > 0_i32;\n"
        "}\n",
        "func ok(a: i32, b: i32, c: i32): bool {\n"
        "    return a > 0_i32\n"
        "        && b > 0_i32\n"
        "        && c > 0_i32;\n"
        "}\n"
    );

    /* Multi-line parameter list keeps one param per line without trailing comma; nested multiline composite in @const stays clean */
    assert_fmt_eq(
        "@public @const let D: &readonly Dom = var Dom{\n"
        "name=\"core\",\n"
        "id=1_u32,\n"
        "};\n"
        "@internal func proc(\n"
        "ctx: &Opaque, op: u8,\n"
        "len: usize): &u8 {\n"
        "    defer close(ctx);\n"
        "    return @null(&u8);\n"
        "}\n",
        "@public @const\n"
        "let D: &readonly Dom = var Dom{\n"
        "    name = \"core\",\n"
        "    id = 1_u32,\n"
        "};\n"
        "\n"
        "@internal\n"
        "func proc(\n"
        "    ctx: &Opaque,\n"
        "    op: u8,\n"
        "    len: usize\n"
        "): &u8 {\n"
        "    defer close(ctx);\n"
        "    return @null(&u8);\n"
        "}\n"
    );
}

static void test_fmt_comments_and_blank_lines(void) {
    assert_fmt_eq(
        "// File header comment\n"
        "\n"
        "\n"
        "/// Doc comment on add\n"
        "@public\n"
        "func add(a: i32, b: i32): i32 {\n"
        "\n"
        "    // step 1\n"
        "    let s = a + b;   // inline note   \n"
        "\n"
        "\n"
        "    // step 2\n"
        "    return s;\n"
        "\n"
        "}\n"
        "// trailing EOF comment\n",
        "// File header comment\n"
        "\n"
        "/// Doc comment on add\n"
        "@public\n"
        "func add(a: i32, b: i32): i32 {\n"
        "    // step 1\n"
        "    let s = a + b; // inline note\n"
        "\n"
        "    // step 2\n"
        "    return s;\n"
        "}\n"
        "\n"
        "// trailing EOF comment\n"
    );
}

static void test_fmt_syntax_error_fails_cleanly(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    const Source *src = ae_source_manager_add_buffer(sm, "bad.ae", AE_STRING_VIEW_LIT("func broken( { }"));
    FmtResult r = ae_fmt_source(src, arena);
    TEST_ASSERT_FALSE(r.ok);
    TEST_ASSERT_TRUE(r.diagnostics.count > 0u);
    TEST_ASSERT_EQUAL_INT(DIAGNOSTIC_STAGE_PARSE, r.diagnostics.data[0].stage);
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void verify_file_fmt_idempotent(const char *path) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    const Source *src = ae_source_manager_load_file(sm, path);
    TEST_ASSERT_NOT_NULL_MESSAGE(src, path);

    FmtResult r1 = ae_fmt_source(src, arena);
    TEST_ASSERT_TRUE_MESSAGE(r1.ok, path);

    /* Re-parse formatted output to guarantee valid syntax */
    const Source *src2 = ae_source_manager_add_buffer(sm, "<formatted>", r1.formatted);
    SyntaxParseResult pr = ae_syntax_parse(src2, arena);
    TEST_ASSERT_NOT_NULL_MESSAGE(pr.program, path);
    for (size_t i = 0u; i < pr.diagnostics.count; ++i) {
        TEST_ASSERT_NOT_EQUAL_INT_MESSAGE(DIAGNOSTIC_SEVERITY_ERROR, pr.diagnostics.data[i].severity, path);
    }

    /* Idempotency check */
    FmtResult r2 = ae_fmt_source(src2, arena);
    TEST_ASSERT_TRUE_MESSAGE(r2.ok, path);
    if (r2.changed) {
        fprintf(stderr, "Non-idempotent formatting on %s\n", path);
        TEST_FAIL_MESSAGE("ae_fmt not idempotent on real core file");
    }

    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static size_t walk_and_verify_core(const char *dir) {
    size_t count = 0u;
#ifdef _WIN32
    char pat[1024];
    snprintf(pat, sizeof(pat), "%s/*", dir);
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0u;
    do {
        if (strcmp(fd.cFileName, ".") == 0 || strcmp(fd.cFileName, "..") == 0) continue;
        char child[1024];
        snprintf(child, sizeof(child), "%s/%s", dir, fd.cFileName);
        if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            count += walk_and_verify_core(child);
        } else {
            size_t nl = strlen(fd.cFileName);
            if (nl > 3u && strcmp(fd.cFileName + nl - 3u, ".ae") == 0) {
                verify_file_fmt_idempotent(child);
                count += 1u;
            }
        }
    } while (FindNextFileA(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir);
    if (d == NULL) return 0u;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        char child[1024];
        snprintf(child, sizeof(child), "%s/%s", dir, ent->d_name);
        struct stat st;
        if (stat(child, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            count += walk_and_verify_core(child);
        } else {
            size_t nl = strlen(ent->d_name);
            if (nl > 3u && strcmp(ent->d_name + nl - 3u, ".ae") == 0) {
                verify_file_fmt_idempotent(child);
                count += 1u;
            }
        }
    }
    closedir(d);
#endif
    return count;
}

static void test_fmt_real_core_idempotent(void) {
    char core_src[1024];
    snprintf(core_src, sizeof(core_src), "%s/src", AE_CORE_LIB_DIR);
    size_t n = walk_and_verify_core(core_src);
    TEST_ASSERT_TRUE_MESSAGE(n >= 30u, "expected at least 30 core .ae files");
}

static void test_fmt_decl_signature(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    const char *code =
        "@public\n"
        "struct Box$[T] {\n"
        "    // leading comment inside struct\n"
        "    data: &T,\n"
        "    @internal cap: usize,\n"
        "}\n"
        "\n"
        "@public\n"
        "func Box$[T]::get(self: &readonly Box$[T]): T\n"
        "    require T::equal(T, T): bool\n"
        "{\n"
        "    return *(self.data);\n"
        "}\n"
        "\n"
        "@public\n"
        "let MAX_N: usize = 64u;\n"
        "\n"
        "@public\n"
        "let PRIV_INIT: Box$[u8] = Box$[u8]{ data = @bitcast(&u8, 0u), cap = 0u };\n";

    const Source *src = ae_source_manager_add_buffer(sm, "sig.ae", ae_string_view_from_cstr(code));
    SyntaxParseResult pr = ae_syntax_parse(src, arena);
    TEST_ASSERT_NOT_NULL(pr.program);
    TEST_ASSERT_EQUAL_UINT64(4u, pr.program->declarations.count);

    /* Public struct omits @internal fields cleanly without placeholder comments */
    StringView s_pub = ae_fmt_decl_signature(src, pr.program->declarations.data[0], false, arena);
    TEST_ASSERT_EQUAL_STRING(
        "@public\n"
        "struct Box$[T] {\n"
        "    data: &T,\n"
        "}",
        (const char *)s_pub.data
    );

    /* Header-only mode omits struct body and ends with ';' */
    StringView s_hdr = ae_fmt_decl_signature(src, pr.program->declarations.data[0], true, arena);
    TEST_ASSERT_EQUAL_STRING(
        "@public\n"
        "struct Box$[T];",
        (const char *)s_hdr.data
    );

    /* Function signature omits body, keeps require clauses, and ends with ';' */
    StringView f_sig = ae_fmt_decl_signature(src, pr.program->declarations.data[1], false, arena);
    TEST_ASSERT_EQUAL_STRING(
        "@public\n"
        "func Box$[T]::get(self: &readonly Box$[T]): T\n"
        "    require T::equal(T, T): bool;",
        (const char *)f_sig.data
    );

    /* All let signatures omit initializers and terminate with ';' */
    StringView l_simple = ae_fmt_decl_signature(src, pr.program->declarations.data[2], false, arena);
    TEST_ASSERT_EQUAL_STRING(
        "@public\n"
        "let MAX_N: usize;",
        (const char *)l_simple.data
    );
    StringView l_comp = ae_fmt_decl_signature(src, pr.program->declarations.data[3], false, arena);
    TEST_ASSERT_EQUAL_STRING(
        "@public\n"
        "let PRIV_INIT: Box$[u8];",
        (const char *)l_comp.data
    );

    /* @cold / @noinline are preserved by ae_fmt_source but omitted from ae_fmt_decl_signature */
    {
        const char *hint_code =
            "@public @cold @noinline\n"
            "func grow_slow(x: usize): usize {\n"
            "    return x + 1u;\n"
            "}\n"
            "\n"
            "@cold\n"
            "func private_slow() {}\n";
        const Source *hsrc = ae_source_manager_add_buffer(sm, "hints.ae", ae_string_view_from_cstr(hint_code));
        FmtResult fr = ae_fmt_source(hsrc, arena);
        TEST_ASSERT_TRUE(fr.ok);
        TEST_ASSERT_EQUAL_STRING(hint_code, (const char *)fr.formatted.data);

        SyntaxParseResult hpr = ae_syntax_parse(hsrc, arena);
        TEST_ASSERT_NOT_NULL(hpr.program);
        TEST_ASSERT_EQUAL_UINT64(2u, hpr.program->declarations.count);

        StringView sig_pub = ae_fmt_decl_signature(hsrc, hpr.program->declarations.data[0], false, arena);
        TEST_ASSERT_EQUAL_STRING(
            "@public\n"
            "func grow_slow(x: usize): usize;",
            (const char *)sig_pub.data
        );

        StringView sig_priv = ae_fmt_decl_signature(hsrc, hpr.program->declarations.data[1], false, arena);
        TEST_ASSERT_EQUAL_STRING(
            "func private_slow();",
            (const char *)sig_priv.data
        );
    }

    /* ASCII byte literals are preserved verbatim by fmt & public doc signatures */
    {
        const char *byte_code =
            "@public\n"
            "let MAGIC_A: u8 = b'A';\n"
            "\n"
            "@public\n"
            "let NEWLINE: u8 = b'\\n';\n"
            "\n"
            "@public\n"
            "let MAX_ASCII: u8 = b'\\x7F';\n";
        const Source *bsrc = ae_source_manager_add_buffer(sm, "bytes.ae", ae_string_view_from_cstr(byte_code));
        FmtResult bfr = ae_fmt_source(bsrc, arena);
        TEST_ASSERT_TRUE(bfr.ok);
        TEST_ASSERT_EQUAL_STRING(byte_code, (const char *)bfr.formatted.data);

        SyntaxParseResult bpr = ae_syntax_parse(bsrc, arena);
        TEST_ASSERT_NOT_NULL(bpr.program);
        StringView sig0 = ae_fmt_decl_signature(bsrc, bpr.program->declarations.data[0], false, arena);
        TEST_ASSERT_EQUAL_STRING("@public\nlet MAGIC_A: u8;", (const char *)sig0.data);
        StringView sig1 = ae_fmt_decl_signature(bsrc, bpr.program->declarations.data[1], false, arena);
        TEST_ASSERT_EQUAL_STRING("@public\nlet NEWLINE: u8;", (const char *)sig1.data);
    }

    /* match statement and ::Case shorthand for is */
    {
        const char *match_in =
            "func f(r: Result$[i32, Error]): i32 {\n"
            "    if(r is ::Error){return 0;}\n"
            "    match(r)\n"
            "    // value arm\n"
            "    ::Value as val { return val; }\n"
            "    ::A,::B { return 1; }\n"
            "    // fallback\n"
            "    else{return 2;}\n"
            "}\n";
        const char *match_want =
            "func f(r: Result$[i32, Error]): i32 {\n"
            "    if (r is ::Error) {\n"
            "        return 0;\n"
            "    }\n"
            "    match (r)\n"
            "    // value arm\n"
            "    ::Value as val {\n"
            "        return val;\n"
            "    }\n"
            "    ::A, ::B {\n"
            "        return 1;\n"
            "    }\n"
            "    // fallback\n"
            "    else {\n"
            "        return 2;\n"
            "    }\n"
            "}\n";
        const Source *msrc = ae_source_manager_add_buffer(sm, "match_fmt.ae", ae_string_view_from_cstr(match_in));
        FmtResult mfr = ae_fmt_source(msrc, arena);
        TEST_ASSERT_TRUE(mfr.ok);
        TEST_ASSERT_EQUAL_STRING(match_want, (const char *)mfr.formatted.data);

        const Source *msrc2 = ae_source_manager_add_buffer(sm, "match_fmt2.ae", mfr.formatted);
        FmtResult mfr2 = ae_fmt_source(msrc2, arena);
        TEST_ASSERT_TRUE(mfr2.ok);
        TEST_ASSERT_FALSE(mfr2.changed);
    }

    /* Storage `var` + `@static`/`@const`/`@thread_local` + `@uninit`/`@filled` formatting & doc signatures */
    {
        const char *st_in =
            "@public\n"
            "@const\n"
            "let ZERO: &readonly i32 = var 0_i32;\n"
            "@public @static let CNT: &i32 = var 1_i32;\n"
            "@thread_local let TLS: &u64 = var 0_u64;\n"
            "func f() {\n"
            "    let a = var 42_i32;\n"
            "    let b: &Array$[u8, 4u] = var @uninit(Array$[u8, 4u]);\n"
            "    let c = var @filled(Array$[u8, 4u], 0xFF_u8);\n"
            "}\n";
        const char *st_want =
            "@public @const\n"
            "let ZERO: &readonly i32 = var 0_i32;\n"
            "@public @static\n"
            "let CNT: &i32 = var 1_i32;\n"
            "@thread_local\n"
            "let TLS: &u64 = var 0_u64;\n"
            "\n"
            "func f() {\n"
            "    let a = var 42_i32;\n"
            "    let b: &Array$[u8, 4u] = var @uninit(Array$[u8, 4u]);\n"
            "    let c = var @filled(Array$[u8, 4u], 0xFF_u8);\n"
            "}\n";
        const Source *stsrc = ae_source_manager_add_buffer(sm, "storage_fmt.ae", ae_string_view_from_cstr(st_in));
        FmtResult stfr = ae_fmt_source(stsrc, arena);
        TEST_ASSERT_TRUE(stfr.ok);
        TEST_ASSERT_EQUAL_STRING(st_want, (const char *)stfr.formatted.data);

        const Source *stsrc2 = ae_source_manager_add_buffer(sm, "storage_fmt2.ae", stfr.formatted);
        FmtResult stfr2 = ae_fmt_source(stsrc2, arena);
        TEST_ASSERT_TRUE(stfr2.ok);
        TEST_ASSERT_FALSE(stfr2.changed);

        SyntaxParseResult stpr = ae_syntax_parse(stsrc2, arena);
        TEST_ASSERT_NOT_NULL(stpr.program);
        /* Public doc omits initializer */
        StringView z_pub = ae_fmt_decl_signature(stsrc2, stpr.program->declarations.data[0], false, arena);
        TEST_ASSERT_EQUAL_STRING("@public @const\nlet ZERO: &readonly i32;", (const char *)z_pub.data);
    }

    /* Receiver method call `->` formatting (single-line, generic args, multiline chains, defer, set) */
    {
        const char *mc_in =
            "func f(list: &List$[i32], alloc: Allocator) {\n"
            "    defer list -> destroy();\n"
            "    let _p = alloc -> alloc$[i32](4u);\n"
            "    set list -> at(0u) = 42;\n"
            "    let _a = list -> as_view() -> sub(0u, 2u);\n"
            "    let _b = list\n"
            "        // chain comment\n"
            "        -> as_view()\n"
            "        -> sub(0u, 2u);\n"
            "}\n";
        const char *mc_want =
            "func f(list: &List$[i32], alloc: Allocator) {\n"
            "    defer list->destroy();\n"
            "    let _p = alloc->alloc$[i32](4u);\n"
            "    set list->at(0u) = 42;\n"
            "    let _a = list->as_view()->sub(0u, 2u);\n"
            "    let _b = list\n"
            "        // chain comment\n"
            "        ->as_view()\n"
            "        ->sub(0u, 2u);\n"
            "}\n";
        const Source *mcsrc = ae_source_manager_add_buffer(sm, "mc_fmt.ae", ae_string_view_from_cstr(mc_in));
        FmtResult mcfr = ae_fmt_source(mcsrc, arena);
        TEST_ASSERT_TRUE(mcfr.ok);
        TEST_ASSERT_EQUAL_STRING(mc_want, (const char *)mcfr.formatted.data);

        const Source *mcsrc2 = ae_source_manager_add_buffer(sm, "mc_fmt2.ae", mcfr.formatted);
        FmtResult mcfr2 = ae_fmt_source(mcsrc2, arena);
        TEST_ASSERT_TRUE(mcfr2.ok);
        TEST_ASSERT_FALSE(mcfr2.changed);
    }

    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static FmtNamedRewriteResult test_sig_rewriter(void *ctx, const SyntaxNamed *named) {
    (void)ctx;
    FmtNamedRewriteResult no_rw = {false, {NULL, 0u}, 0u};
    if (named == NULL || named->segments.count == 0u) return no_rw;
    const SyntaxNameSegment *first = (const SyntaxNameSegment *)named->segments.data[0];
    if (ae_string_view_equal(first->identifier->value, AE_STRING_VIEW_LIT("Item"))) {
        return (FmtNamedRewriteResult){true, AE_STRING_VIEW_LIT("b::net"), 0u};
    }
    if (named->segments.count > 1u &&
        ae_string_view_equal(first->identifier->value, AE_STRING_VIEW_LIT("c1"))) {
        return (FmtNamedRewriteResult){true, AE_STRING_VIEW_LIT("c2"), 1u};
    }
    return no_rw;
}

static void test_fmt_decl_signature_ex_rewrite(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();
    const char *src_txt =
        "@public\n"
        "func make(a: &Item, b: c1::Sub::Node$[Item]): c1::Out { return c1::Out{}; }\n";
    const Source *src = ae_source_manager_add_buffer(sm, "rw.ae", ae_string_view_from_cstr(src_txt));
    SyntaxParseResult pr = ae_syntax_parse(src, arena);
    TEST_ASSERT_NOT_NULL(pr.program);
    StringView got = ae_fmt_decl_signature_ex(
        src, pr.program->declarations.data[0], false, test_sig_rewriter, NULL, arena
    );
    TEST_ASSERT_EQUAL_STRING(
        "@public\nfunc make(a: &b::net::Item, b: c2::Sub::Node$[b::net::Item]): c2::Out;",
        (const char *)got.data
    );
    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_fmt_empty_bom_and_crlf);
    RUN_TEST(test_fmt_annotations_and_types);
    RUN_TEST(test_fmt_control_flow_and_composites);
    RUN_TEST(test_fmt_comments_and_blank_lines);
    RUN_TEST(test_fmt_syntax_error_fails_cleanly);
    RUN_TEST(test_fmt_real_core_idempotent);
    RUN_TEST(test_fmt_decl_signature);
    RUN_TEST(test_fmt_decl_signature_ex_rewrite);
    return UNITY_END();
}
