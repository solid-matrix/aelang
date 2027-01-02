#include <ae/doc/doc.h>

#include <ae/common/memory.h>
#include <ae/common/source.h>
#include <ae/syntax/syntax.h>

#include <string.h>
#include <unity.h>

void setUp(void) {}
void tearDown(void) {}

static bool sv_contains(StringView hay, const char *needle) {
    if (needle == NULL || needle[0] == '\0') return true;
    size_t nlen = strlen(needle);
    if (hay.data == NULL || hay.length < nlen) return false;
    for (size_t i = 0u; i + nlen <= hay.length; ++i) {
        if (memcmp(hay.data + i, needle, nlen) == 0) return true;
    }
    return false;
}

static DocUnitInput parse_unit(SourceManager *sm, Arena *arena, const char *rel, const char *code) {
    const Source *s = ae_source_manager_add_buffer(sm, rel, ae_string_view_from_cstr(code));
    TEST_ASSERT_NOT_NULL(s);
    SyntaxParseResult pr = ae_syntax_parse_ex(s, true, arena);
    TEST_ASSERT_NOT_NULL(pr.program);
    DocUnitInput u;
    u.source = s;
    u.ast = pr.program;
    u.rel_path = ae_string_view_from_cstr(rel);
    return u;
}

static void test_doc_root_and_namespace_isomorphism(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();

    DocUnitInput core_units[2] = {
        parse_unit(sm, arena, "string.ae",
            "/// UTF-8 string view.\n"
            "@public\n"
            "struct String {\n"
            "    data: &readonly u8,\n"
            "    len: usize,\n"
            "}\n"
            "\n"
            "/// Return byte length.\n"
            "@public\n"
            "func String::len(s: String): usize { return s.len; }\n"
            "\n"
            "/// Terminate process immediately.\n"
            "@public @intrinsic\n"
            "func trap(message: String): never;\n"
            "\n"
            "@internal\n"
            "func core_secret() {}\n"),
        parse_unit(sm, arena, "u32.ae",
            "/// Maximum u32 value.\n"
            "@public\n"
            "let u32::MAX: u32 = 4294967295_u32;\n"
            "\n"
            "/// Checked addition.\n"
            "@public\n"
            "func u32::checked_add(a: u32, b: u32): u32 { return a + b; }\n"),
    };
    DocOverviewInput core_ovs[1] = {
        {ae_string_view_from_cstr(""), ae_string_view_from_cstr("Ignored core root doc.\n")},
    };

    DocUnitInput ds_units[1] = {
        parse_unit(sm, arena, "hash_map.ae",
            "/// Open-addressed hash map.\n"
            "///\n"
            "/// Ownership: call `destroy` to free.\n"
            "@public\n"
            "struct HashMap$[K, V] {\n"
            "    @internal cap: usize,\n"
            "}\n"
            "\n"
            "/// Create an empty map.\n"
            "@public\n"
            "func HashMap$[K, V]::new(): HashMap$[K, V] { return HashMap$[K, V]{ cap = 0u }; }\n"
            "\n"
            "/// Insert entry.\n"
            "/// Errors: `OutOfMemory` on growth failure.\n"
            "@public\n"
            "func HashMap$[K, V]::insert(m: &HashMap$[K, V], k: K, v: V): bool\n"
            "    require K::equal(K, K): bool\n"
            "{ return true; }\n"),
    };
    DocOverviewInput ds_ovs[1] = {
        {ae_string_view_from_cstr(""), ae_string_view_from_cstr("Explicit-allocator data structures.\n")},
    };

    DocUnitInput os_units[2] = {
        parse_unit(sm, arena, "file.ae",
            "/// Opaque handle.\n"
            "@public\n"
            "struct Entropy;\n"
            "\n"
            "/// File access mode.\n"
            "@public\n"
            "enum FileAccess: u8 {\n"
            "    Read = 0_u8,\n"
            "    Write = 1_u8,\n"
            "}\n"
            "\n"
            "/// Seek position.\n"
            "@public\n"
            "variant SeekPos: u8 {\n"
            "    Start: u64,\n"
            "    End: i64,\n"
            "}\n"),
        parse_unit(sm, arena, "windows/console.ae",
            "/// Standard error handle constant.\n"
            "@public\n"
            "let STD_ERROR_HANDLE: u32 = 0xFFFF_FFF4_u32;\n"),
    };
    DocOverviewInput os_ovs[2] = {
        {ae_string_view_from_cstr(""), ae_string_view_from_cstr("Cross-platform OS abstractions.\n")},
        {ae_string_view_from_cstr("windows"), ae_string_view_from_cstr("Win32 platform bindings.\n")},
    };

    DocUnitInput test_units[1] = {
        parse_unit(sm, arena, "assert.ae",
            "/// Assert condition is true.\n"
            "@public\n"
            "func assert(cond: bool, msg: String) {}\n"),
    };
    DocOverviewInput test_ovs[1] = {
        {ae_string_view_from_cstr(""), ae_string_view_from_cstr("Unit test assertions.\n")},
    };

    DocPackageInput pkgs[4];
    memset(pkgs, 0, sizeof(pkgs));
    pkgs[0] = (DocPackageInput){
        AE_STRING_VIEW_LIT(""), true, false,
        ae_doc_unit_input_slice_make(core_units, 2u),
        ae_doc_overview_input_slice_make(core_ovs, 1u),
        ae_doc_dep_mapping_input_slice_make(NULL, 0u),
    };
    pkgs[1] = (DocPackageInput){
        AE_STRING_VIEW_LIT("ds"), false, false,
        ae_doc_unit_input_slice_make(ds_units, 1u),
        ae_doc_overview_input_slice_make(ds_ovs, 1u),
        ae_doc_dep_mapping_input_slice_make(NULL, 0u),
    };
    pkgs[2] = (DocPackageInput){
        AE_STRING_VIEW_LIT("os"), false, false,
        ae_doc_unit_input_slice_make(os_units, 2u),
        ae_doc_overview_input_slice_make(os_ovs, 2u),
        ae_doc_dep_mapping_input_slice_make(NULL, 0u),
    };
    pkgs[3] = (DocPackageInput){
        AE_STRING_VIEW_LIT("testing"), false, true,
        ae_doc_unit_input_slice_make(test_units, 1u),
        ae_doc_overview_input_slice_make(test_ovs, 1u),
        ae_doc_dep_mapping_input_slice_make(NULL, 0u),
    };
    DocPackageInputSlice pslice = ae_doc_package_input_slice_make(pkgs, 4u);

    /* 1. Root query (0 args): no === header, core root doc ignored, core decls + ------ dep namespaces at end */
    {
        DocQueryResult r = ae_doc_query(pslice, ae_doc_query_slice_make(NULL, 0u), arena);
        TEST_ASSERT_FALSE(sv_contains(r.output, "==="));
        TEST_ASSERT_FALSE(sv_contains(r.output, "Ignored core root doc"));
        TEST_ASSERT_FALSE(sv_contains(r.output, "core_secret"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "// primitive types: u32\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "/// UTF-8 string view.\n@public\nstruct String;\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "/// Terminate process immediately.\n@public @intrinsic\nfunc trap(message: String): never;\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "------\nnamespace ds::\n  Explicit-allocator data structures.\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "------\nnamespace os::\n  Cross-platform OS abstractions.\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "------\nnamespace [test] testing::\n  Unit test assertions.\n"));
        /* Header-only: String fields must not expand in root namespace view */
        TEST_ASSERT_FALSE(sv_contains(r.output, "data: &readonly u8"));
        /* Sub-namespaces come after declarations */
        const char *p_trap = strstr((const char *)r.output.data, "func trap");
        const char *p_sep = strstr((const char *)r.output.data, "------\nnamespace ds::");
        TEST_ASSERT_NOT_NULL(p_trap);
        TEST_ASSERT_NOT_NULL(p_sep);
        TEST_ASSERT_TRUE(p_trap < p_sep);
    }

    /* 2. Namespace query (os): full docs for types (header-only) + ------ sub-namespace at end */
    {
        StringView q[1] = {AE_STRING_VIEW_LIT("os")};
        DocQueryResult r = ae_doc_query(pslice, ae_doc_query_slice_make(q, 1u), arena);
        TEST_ASSERT_TRUE(sv_contains(r.output, "=== os (namespace) ===\nCross-platform OS abstractions.\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "/// Opaque handle.\n@public\nstruct Entropy;\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "/// File access mode.\n@public\nenum FileAccess: u8;\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "/// Seek position.\n@public\nvariant SeekPos: u8;\n"));
        TEST_ASSERT_FALSE(sv_contains(r.output, "Read = 0_u8"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "------\nnamespace os::windows::\n  Win32 platform bindings.\n"));
    }

    /* 3. Type queries: incomplete struct, private-field struct {}, enum, variant, primitive host */
    {
        StringView q[5] = {
            AE_STRING_VIEW_LIT("os::Entropy"),
            AE_STRING_VIEW_LIT("ds::HashMap"),
            AE_STRING_VIEW_LIT("os::FileAccess"),
            AE_STRING_VIEW_LIT("os::SeekPos"),
            AE_STRING_VIEW_LIT("u32"),
        };
        DocQueryResult r = ae_doc_query(pslice, ae_doc_query_slice_make(q, 5u), arena);
        TEST_ASSERT_TRUE(sv_contains(r.output, "=== os::Entropy (type) ===\n/// Opaque handle.\n@public\nstruct Entropy;\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "=== ds::HashMap (type) ===\n/// Open-addressed hash map.\n///\n/// Ownership: call `destroy` to free.\n@public\nstruct HashMap$[K, V] {}\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "func HashMap$[K, V]::new(): ds::HashMap$[K, V];\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "/// Errors: `OutOfMemory` on growth failure.\n@public\nfunc HashMap$[K, V]::insert(m: &ds::HashMap$[K, V], k: K, v: V): bool"));
        TEST_ASSERT_FALSE(sv_contains(r.output, "private fields"));
        /* Associated functions stay in source order: new before insert */
        const char *p_new = strstr((const char *)r.output.data, "HashMap$[K, V]::new");
        const char *p_ins = strstr((const char *)r.output.data, "HashMap$[K, V]::insert");
        TEST_ASSERT_NOT_NULL(p_new);
        TEST_ASSERT_NOT_NULL(p_ins);
        TEST_ASSERT_TRUE(p_new < p_ins);

        TEST_ASSERT_TRUE(sv_contains(r.output, "=== os::FileAccess (type) ===\n/// File access mode.\n@public\nenum FileAccess: u8 {\n    Read = 0_u8,\n    Write = 1_u8,\n}\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "=== os::SeekPos (type) ===\n/// Seek position.\n@public\nvariant SeekPos: u8 {\n    Start: u64,\n    End: i64,\n}\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "=== u32 (type) ===\n/// Maximum u32 value.\n@public\nlet u32::MAX: u32;\n"));
        TEST_ASSERT_FALSE(sv_contains(r.output, "4294967295"));
    }

    /* 4. Single func/value, [test] prefix, core:: / . rejection, and Not found. */
    {
        StringView q[7] = {
            AE_STRING_VIEW_LIT("u32::MAX"),
            AE_STRING_VIEW_LIT("os::windows::STD_ERROR_HANDLE"),
            AE_STRING_VIEW_LIT("testing::assert"),
            AE_STRING_VIEW_LIT("ds::HashMap::insert"),
            AE_STRING_VIEW_LIT("core::String"),
            AE_STRING_VIEW_LIT("."),
            AE_STRING_VIEW_LIT("ds::Missing"),
        };
        DocQueryResult r = ae_doc_query(pslice, ae_doc_query_slice_make(q, 7u), arena);
        TEST_ASSERT_TRUE(sv_contains(r.output, "=== u32::MAX (value) ===\n/// Maximum u32 value.\n@public\nlet u32::MAX: u32;\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "=== os::windows::STD_ERROR_HANDLE (value) ===\n/// Standard error handle constant.\n@public\nlet STD_ERROR_HANDLE: u32;\n"));
        TEST_ASSERT_FALSE(sv_contains(r.output, "0xFFFF_FFF4"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "=== [test] testing::assert (func) ===\n/// Assert condition is true.\n@public\nfunc assert(cond: bool, msg: String);\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "=== ds::HashMap::insert (func) ===\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "=== core::String ===\nNot found.\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "=== . ===\nNot found.\n"));
        TEST_ASSERT_TRUE(sv_contains(r.output, "=== ds::Missing ===\nNot found.\n"));
    }

    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_doc_empty_and_strict_comment_attachment(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();

    /* Blank line breaks /// attachment; internal-only sub-namespace is pruned */
    DocUnitInput dep_units[2] = {
        parse_unit(sm, arena, "lib.ae",
            "/// Detached comment.\n"
            "\n"
            "@public\n"
            "func bare_fn(): bool { return true; }\n"),
        parse_unit(sm, arena, "priv/secret.ae",
            "/// Hidden.\n"
            "@internal\n"
            "func secret() {}\n"),
    };
    DocPackageInput pkgs[2];
    memset(pkgs, 0, sizeof(pkgs));
    pkgs[0] = (DocPackageInput){
        AE_STRING_VIEW_LIT("dep"), false, false,
        ae_doc_unit_input_slice_make(dep_units, 2u),
        ae_doc_overview_input_slice_make(NULL, 0u),
        ae_doc_dep_mapping_input_slice_make(NULL, 0u),
    };
    pkgs[1] = (DocPackageInput){
        AE_STRING_VIEW_LIT("empty_dep"), false, false,
        ae_doc_unit_input_slice_make(NULL, 0u),
        ae_doc_overview_input_slice_make(NULL, 0u),
        ae_doc_dep_mapping_input_slice_make(NULL, 0u),
    };
    DocPackageInputSlice pslice = ae_doc_package_input_slice_make(pkgs, 2u);

    StringView q[3] = {
        AE_STRING_VIEW_LIT("dep"),
        AE_STRING_VIEW_LIT("dep::priv"),
        AE_STRING_VIEW_LIT("empty_dep"),
    };
    DocQueryResult r = ae_doc_query(pslice, ae_doc_query_slice_make(q, 3u), arena);
    TEST_ASSERT_TRUE(sv_contains(r.output, "=== dep (namespace) ===\n@public\nfunc bare_fn(): bool;\n"));
    TEST_ASSERT_FALSE(sv_contains(r.output, "Detached comment"));
    TEST_ASSERT_FALSE(sv_contains(r.output, "namespace dep::priv::"));
    TEST_ASSERT_TRUE(sv_contains(r.output, "=== dep::priv ===\nNot found.\n"));
    TEST_ASSERT_TRUE(sv_contains(r.output, "=== empty_dep (namespace) ===\n"));

    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

static void test_doc_entry_perspective_qualification(void) {
    SourceManager *sm = ae_source_manager_create();
    Arena *arena = ae_arena_create();

    DocUnitInput b_units[3] = {
        parse_unit(sm, arena, "root.ae",
            "@public\n"
            "struct Config {\n"
            "    retries: u32,\n"
            "}\n"
            "\n"
            "@internal\n"
            "let BUF_CAP: usize = 64u;\n"),
        parse_unit(sm, arena, "util/buf.ae",
            "@public\n"
            "struct Buf {\n"
            "    data: Array$[u8, BUF_CAP],\n"
            "}\n"),
        parse_unit(sm, arena, "net/client.ae",
            "@public\n"
            "struct Response {\n"
            "    status: u32,\n"
            "}\n"
            "\n"
            "@public\n"
            "struct Client {\n"
            "    cfg: Config,\n"
            "    buf: util::Buf,\n"
            "    item: c1::Item,\n"
            "    miss1: u1::Extra,\n"
            "    miss2: u1::Other,\n"
            "}\n"
            "\n"
            "@public\n"
            "func Client::connect$[T](self: &Client, payload: T, tok: t1::Token): Result$[Response]\n"
            "    require T::encode(T, &c1::Writer): Config\n"
            "{ return Result$[Response]::Ok{ Response{ status = 200u32 } }; }\n"
            "\n"
            "@public\n"
            "enum Code: u8 {\n"
            "    Ok = 0_u8,\n"
            "    Next = Ok + 1_u8,\n"
            "}\n"),
    };

    DocDepMappingInput b_deps[3] = {
        {AE_STRING_VIEW_LIT("c1"), AE_STRING_VIEW_LIT("c2"), false, {NULL, 0u}},
        {AE_STRING_VIEW_LIT("t1"), AE_STRING_VIEW_LIT("t2"), true, {NULL, 0u}},
        {AE_STRING_VIEW_LIT("u1"), {NULL, 0u}, false, AE_STRING_VIEW_LIT("repo = \"ae/missing\"")},
    };

    DocPackageInput pkgs[1];
    memset(pkgs, 0, sizeof(pkgs));
    pkgs[0] = (DocPackageInput){
        AE_STRING_VIEW_LIT("b"), false, false,
        ae_doc_unit_input_slice_make(b_units, 3u),
        ae_doc_overview_input_slice_make(NULL, 0u),
        ae_doc_dep_mapping_input_slice_make(b_deps, 3u),
    };
    DocPackageInputSlice pslice = ae_doc_package_input_slice_make(pkgs, 1u);

    StringView q[3] = {
        AE_STRING_VIEW_LIT("b::net::Client"),
        AE_STRING_VIEW_LIT("b::util::Buf"),
        AE_STRING_VIEW_LIT("b::net::Code"),
    };
    DocQueryResult r = ae_doc_query(pslice, ae_doc_query_slice_make(q, 3u), arena);

    /* Root decl -> b::Config, root subns -> b::util::Buf, c1 -> c2, missing u1 -> <dep:u1> */
    TEST_ASSERT_TRUE(sv_contains(r.output, "    cfg: b::Config,\n"));
    TEST_ASSERT_TRUE(sv_contains(r.output, "    buf: b::util::Buf,\n"));
    TEST_ASSERT_TRUE(sv_contains(r.output, "    item: c2::Item,\n"));
    TEST_ASSERT_TRUE(sv_contains(r.output, "    miss1: <dep:u1>::Extra,\n"));
    TEST_ASSERT_TRUE(sv_contains(r.output, "    miss2: <dep:u1>::Other,\n"));
    /* Same-ns type -> b::net::Client & b::net::Response, core Result stays Result, generic T stays T */
    TEST_ASSERT_TRUE(sv_contains(
        r.output,
        "func Client::connect$[T](self: &b::net::Client, payload: T, tok: t2::Token): Result$[b::net::Response]\n"
        "    require T::encode(T, &c2::Writer): b::Config;\n"
    ));
    /* Missing dep hint appears once (deduplicated) + test-only note for t2 */
    const char *m1 = strstr((const char *)r.output.data, "// missing direct dependency <dep:u1>: repo = \"ae/missing\"\n");
    TEST_ASSERT_NOT_NULL(m1);
    TEST_ASSERT_NULL(strstr(m1 + 1, "// missing direct dependency <dep:u1>"));
    TEST_ASSERT_TRUE(sv_contains(r.output, "// note: direct dependency 't2' is test-only (when = { test = true })\n"));
    /* Internal root const BUF_CAP in array length qualified to b::BUF_CAP */
    TEST_ASSERT_TRUE(sv_contains(r.output, "    data: Array$[u8, b::BUF_CAP],\n"));
    /* Enum member expressions remain verbatim AST (sibling Ok is NOT rewritten to b::net::Ok) */
    TEST_ASSERT_TRUE(sv_contains(r.output, "    Next = Ok + 1_u8,\n"));

    ae_arena_destroy(arena);
    ae_source_manager_destroy(sm);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_doc_root_and_namespace_isomorphism);
    RUN_TEST(test_doc_empty_and_strict_comment_attachment);
    RUN_TEST(test_doc_entry_perspective_qualification);
    return UNITY_END();
}
