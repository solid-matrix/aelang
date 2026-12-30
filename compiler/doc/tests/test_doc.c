#include <ae/doc/doc.h>

#include <ae/common/memory.h>
#include <ae/common/source.h>
#include <ae/syntax/syntax.h>

#include <string.h>
#include <unity.h>

void setUp(void) {}
void tearDown(void) {}

static const DocFile *find_doc_file(DocFileSlice files, const char *rel_path) {
    StringView target = ae_string_view_from_cstr(rel_path);
    for (size_t i = 0u; i < files.count; ++i) {
        if (ae_string_view_equal(files.data[i].rel_path, target)) {
            return &files.data[i];
        }
    }
    return NULL;
}

static bool sv_contains(StringView hay, const char *needle) {
    if (needle == NULL || needle[0] == '\0') return true;
    size_t nlen = strlen(needle);
    if (hay.data == NULL || hay.length < nlen) return false;
    for (size_t i = 0u; i + nlen <= hay.length; ++i) {
        if (memcmp(hay.data + i, needle, nlen) == 0) return true;
    }
    return false;
}

static void test_doc_basic_namespaces_and_visibility(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();

    const char *root_src_code =
        "/// Bounded counter.\n"
        "///\n"
        "/// ## Details\n"
        "/// Keeps `n` bounded.\n"
        "///\n"
        "/// ```ae\n"
        "/// # not a heading\n"
        "/// ```\n"
        "@public\n"
        "struct Counter {\n"
        "    limit: usize,\n"
        "    @internal cur: usize,\n"
        "}\n"
        "\n"
        "/// Construct a counter.\n"
        "@public @cold @noinline\n"
        "func Counter::make(limit: usize): Counter {\n"
        "    return Counter{ limit = limit, cur = 0u };\n"
        "}\n"
        "\n"
        "/// Private helper.\n"
        "@internal\n"
        "func hidden_helper(): usize {\n"
        "    return 1u;\n"
        "}\n"
        "\n"
        "@test\n"
        "func test_ignored() {}\n";

    const char *io_src_code =
        "/// Flush stream | pipe.\n"
        "@public\n"
        "func flush(): bool {\n"
        "    return true;\n"
        "}\n";

    const char *priv_ns_code =
        "/// Only internal.\n"
        "func secret(): usize {\n"
        "    return 0u;\n"
        "}\n";

    const Source *s_root = ae_source_manager_add_buffer(sm, "lib.ae", ae_string_view_from_cstr(root_src_code));
    const Source *s_io = ae_source_manager_add_buffer(sm, "io/stream.ae", ae_string_view_from_cstr(io_src_code));
    const Source *s_priv = ae_source_manager_add_buffer(sm, "secret/priv.ae", ae_string_view_from_cstr(priv_ns_code));

    SyntaxParseResult pr_root = ae_syntax_parse_ex(s_root, true, arena);
    SyntaxParseResult pr_io = ae_syntax_parse_ex(s_io, true, arena);
    SyntaxParseResult pr_priv = ae_syntax_parse_ex(s_priv, true, arena);
    TEST_ASSERT_NOT_NULL(pr_root.program);
    TEST_ASSERT_NOT_NULL(pr_io.program);
    TEST_ASSERT_NOT_NULL(pr_priv.program);

    DocUnitInput units[3] = {
        {s_root, pr_root.program, ae_string_view_from_cstr("lib.ae")},
        {s_io, pr_io.program, ae_string_view_from_cstr("io/stream.ae")},
        {s_priv, pr_priv.program, ae_string_view_from_cstr("secret/priv.ae")},
    };
    DocOverviewInput overviews[2] = {
        {ae_string_view_from_cstr(""), ae_string_view_from_cstr("Root overview.\r\n\r\n## Architecture\r\n")},
        {ae_string_view_from_cstr("io"), ae_string_view_from_cstr("Streaming I/O.\n")},
    };

    /* 1. Public-only mode */
    {
        DocOptions opts;
        memset(&opts, 0, sizeof(opts));
        opts.title = ae_string_view_from_cstr("demo_lib");
        opts.target_triple = ae_string_view_from_cstr("linux-x86_64-gnu");
        opts.include_internal = false;
        opts.check_only = false;

        DocGenerateResult res = ae_doc_generate(
            ae_doc_unit_input_slice_make(units, 3u),
            ae_doc_overview_input_slice_make(overviews, 2u),
            &opts,
            arena
        );
        TEST_ASSERT_TRUE(res.ok);
        TEST_ASSERT_EQUAL_UINT64(0u, res.diagnostics.count);
        TEST_ASSERT_EQUAL_UINT64(2u, res.files.count);

        const DocFile *f_root = find_doc_file(res.files, "doc.md");
        const DocFile *f_io = find_doc_file(res.files, "io.doc.md");
        TEST_ASSERT_NOT_NULL(f_root);
        TEST_ASSERT_NOT_NULL(f_io);
        TEST_ASSERT_NULL(find_doc_file(res.files, "secret.doc.md"));

        /* Root overview, heading shift (+2 on struct doc => #### Details), fence preserved, @cold/@noinline omitted */
        TEST_ASSERT_TRUE(sv_contains(f_root->content, "# demo_lib"));
        TEST_ASSERT_TRUE(sv_contains(f_root->content, "Root overview."));
        TEST_ASSERT_TRUE(sv_contains(f_root->content, "| `io` | [io.doc.md](./io.doc.md) | Streaming I/O. |"));
        TEST_ASSERT_TRUE(sv_contains(f_root->content, "#### Details"));
        TEST_ASSERT_TRUE(sv_contains(f_root->content, "# not a heading"));
        TEST_ASSERT_TRUE(sv_contains(f_root->content, "// private fields"));
        TEST_ASSERT_TRUE(sv_contains(f_root->content, "func Counter::make(limit: usize): Counter"));
        TEST_ASSERT_FALSE(sv_contains(f_root->content, "@cold"));
        TEST_ASSERT_FALSE(sv_contains(f_root->content, "@noinline"));
        TEST_ASSERT_FALSE(sv_contains(f_root->content, "hidden_helper"));
        TEST_ASSERT_FALSE(sv_contains(f_root->content, "test_ignored"));

        /* Sub-namespace table pipe escaping */
        TEST_ASSERT_TRUE(sv_contains(f_io->content, "Flush stream \\| pipe."));
    }

    /* 2. Include-internal mode exports secret.doc.md and private fields */
    {
        DocOptions opts;
        memset(&opts, 0, sizeof(opts));
        opts.title = ae_string_view_from_cstr("demo_lib");
        opts.target_triple = ae_string_view_from_cstr("linux-x86_64-gnu");
        opts.include_internal = true;
        opts.check_only = false;

        DocGenerateResult res = ae_doc_generate(
            ae_doc_unit_input_slice_make(units, 3u),
            ae_doc_overview_input_slice_make(overviews, 2u),
            &opts,
            arena
        );
        TEST_ASSERT_TRUE(res.ok);
        TEST_ASSERT_EQUAL_UINT64(3u, res.files.count);

        const DocFile *f_root = find_doc_file(res.files, "doc.md");
        const DocFile *f_sec = find_doc_file(res.files, "secret.doc.md");
        TEST_ASSERT_NOT_NULL(f_root);
        TEST_ASSERT_NOT_NULL(f_sec);
        TEST_ASSERT_TRUE(sv_contains(f_root->content, "hidden_helper"));
        TEST_ASSERT_TRUE(sv_contains(f_root->content, "@internal cur: usize,"));
        TEST_ASSERT_TRUE(sv_contains(f_sec->content, "secret"));
    }

    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_doc_warnings_and_check_only(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();

    const char *bad_code =
        "/// Dangling block line 1\n"
        "/// Dangling block line 2\n"
        "\n"
        "/// Attached doc\n"
        "@public\n"
        "func foo(): i32 { /// inline misplaced\n"
        "    let x = 1;\n"
        "    /// inside body misplaced 1\n"
        "    /// inside body misplaced 2\n"
        "    return x;\n"
        "}\n"
        "/// Trailing dangling doc\n";

    const Source *src = ae_source_manager_add_buffer(sm, "warn.ae", ae_string_view_from_cstr(bad_code));
    SyntaxParseResult pr = ae_syntax_parse_ex(src, true, arena);
    TEST_ASSERT_NOT_NULL(pr.program);

    DocUnitInput units[1] = {
        {src, pr.program, ae_string_view_from_cstr("warn.ae")},
    };

    /* 1. check_only = true fails with 4 coalesced warnings and emits zero files */
    {
        DocOptions opts;
        memset(&opts, 0, sizeof(opts));
        opts.title = ae_string_view_from_cstr("warn_pkg");
        opts.target_triple = ae_string_view_from_cstr("linux-x86_64-gnu");
        opts.check_only = true;

        DocGenerateResult res = ae_doc_generate(
            ae_doc_unit_input_slice_make(units, 1u),
            ae_doc_overview_input_slice_make(NULL, 0u),
            &opts,
            arena
        );
        TEST_ASSERT_FALSE(res.ok);
        TEST_ASSERT_EQUAL_UINT64(0u, res.files.count);
        TEST_ASSERT_EQUAL_UINT64(4u, res.diagnostics.count);
        TEST_ASSERT_EQUAL_INT(DOC_WARN_DANGLING_DOC, (int)res.diagnostics.data[0].code);
        TEST_ASSERT_EQUAL_INT(DOC_WARN_MISPLACED_DOC, (int)res.diagnostics.data[1].code);
        TEST_ASSERT_EQUAL_INT(DOC_WARN_MISPLACED_DOC, (int)res.diagnostics.data[2].code);
        TEST_ASSERT_EQUAL_INT(DOC_WARN_DANGLING_DOC, (int)res.diagnostics.data[3].code);
    }

    /* 2. check_only = false still produces doc.md alongside the 4 warnings */
    {
        DocOptions opts;
        memset(&opts, 0, sizeof(opts));
        opts.title = ae_string_view_from_cstr("warn_pkg");
        opts.target_triple = ae_string_view_from_cstr("linux-x86_64-gnu");
        opts.check_only = false;

        DocGenerateResult res = ae_doc_generate(
            ae_doc_unit_input_slice_make(units, 1u),
            ae_doc_overview_input_slice_make(NULL, 0u),
            &opts,
            arena
        );
        TEST_ASSERT_TRUE(res.ok);
        TEST_ASSERT_EQUAL_UINT64(4u, res.diagnostics.count);
        TEST_ASSERT_EQUAL_UINT64(1u, res.files.count);
        TEST_ASSERT_TRUE(sv_contains(res.files.data[0].content, "Attached doc"));
    }

    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_doc_basic_namespaces_and_visibility);
    RUN_TEST(test_doc_warnings_and_check_only);
    return UNITY_END();
}
