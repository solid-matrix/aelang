#include <ae/common/memory.h>
#include <ae/common/memory.h>
#include <ae/common/slice.h>
#include <ae/common/slice.h>
#include <ae/common/vector.h>
#include <ae/common/vector.h>
#include <ae/common/string_view.h>
#include <ae/common/string_view.h>
#include <ae/common/source.h>
#include <ae/common/source.h>
#include <ae/common/diagnostic.h>
#include <ae/common/diagnostic.h>
#include <ae/common/hash_table.h>
#include <ae/common/hash_table.h>

#include <errno.h>
#include <stdalign.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/wait.h>
#include <unistd.h>
#endif

#include <unity.h>

struct StringView;
struct Diagnostic;

typedef struct DummyNode {
    int id;
} DummyNode;

AE_SLICE_DECLARE(IntSlice, int_slice, int);
AE_SLICE_DEFINE(IntSlice, int_slice, int)

AE_VECTOR_DECLARE(IntVector, int_vector, int);
AE_VECTOR_DEFINE(IntVector, int_vector, int)

AE_SLICE_DECLARE(NodePtrSlice, node_ptr_slice, const DummyNode *);
AE_SLICE_DEFINE(NodePtrSlice, node_ptr_slice, const DummyNode *)

AE_VECTOR_DECLARE(NodePtrVector, node_ptr_vector, const DummyNode *);
AE_VECTOR_DEFINE(NodePtrVector, node_ptr_vector, const DummyNode *)

AE_SLICE_DEFINE_STATIC(LocalIntSlice, local_int_slice, int)
AE_VECTOR_DEFINE_STATIC(LocalNodePtrVector, local_node_ptr_vector, const DummyNode *)

static const char *g_exe_path = NULL;

void setUp(void) {}
void tearDown(void) {}

static int run_death_case(const char *name) {
#ifdef _WIN32
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX | SEM_NOOPENFILEERRORBOX);
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
    Arena *arena = ae_arena_create();
    int arr[3] = {1, 2, 3};
    IntSlice slice = int_slice_make(arr, 3);
    IntVector vec = int_vector_make(arena);
    StringView sv = AE_STRING_VIEW_LIT("abc");
    SourceLocation loc = {0, 0};

    if (strcmp(name, "malloc_zero") == 0) { (void)ae_malloc(0); }
    else if (strcmp(name, "calloc_zero_cnt") == 0) { (void)ae_calloc(0, 4); }
    else if (strcmp(name, "calloc_zero_sz") == 0) { (void)ae_calloc(4, 0); }
    else if (strcmp(name, "mallocn_overflow") == 0) { (void)ae_mallocn(SIZE_MAX, 2); }
    else if (strcmp(name, "realloc_zero") == 0) {
        void *p = ae_malloc(4);
        (void)ae_realloc(p, 0);
    }
    else if (strcmp(name, "arena_null") == 0) { (void)ae_arena_malloc(NULL, 4); }
    else if (strcmp(name, "arena_zero") == 0) { (void)ae_arena_malloc(arena, 0); }
    else if (strcmp(name, "arena_mallocn_overflow") == 0) { (void)ae_arena_mallocn(arena, SIZE_MAX, 2); }
    else if (strcmp(name, "arena_realloc_zero") == 0) {
        void *p = ae_arena_malloc(arena, 4);
        (void)ae_arena_realloc(arena, p, 0);
    }
    else if (strcmp(name, "memdup_null_arena") == 0) { (void)ae_arena_memdup(NULL, arr, 4); }
    else if (strcmp(name, "memdup_null_src") == 0) { (void)ae_arena_memdup(arena, NULL, 4); }
    else if (strcmp(name, "memdup_zero") == 0) { (void)ae_arena_memdup(arena, arr, 0); }
    else if (strcmp(name, "strndup_null_arena") == 0) { (void)ae_arena_strndup(NULL, "a", 1); }
    else if (strcmp(name, "strndup_null_src") == 0) { (void)ae_arena_strndup(arena, NULL, 1); }
    else if (strcmp(name, "strndup_overflow") == 0) { (void)ae_arena_strndup(arena, "a", SIZE_MAX); }
    else if (strcmp(name, "slice_make_null") == 0) { (void)int_slice_make(NULL, 1); }
    else if (strcmp(name, "slice_sub_rev") == 0) { (void)int_slice_subslice(slice, 2, 1); }
    else if (strcmp(name, "slice_sub_oob") == 0) { (void)int_slice_subslice(slice, 0, 4); }
    else if (strcmp(name, "slice_sub_invalid") == 0) {
        IntSlice bad = {NULL, 1};
        (void)int_slice_subslice(bad, 0, 0);
    }
    else if (strcmp(name, "slice_first_invalid") == 0) {
        IntSlice bad = {NULL, 1};
        (void)int_slice_first(bad);
    }
    else if (strcmp(name, "slice_last_invalid") == 0) {
        IntSlice bad = {NULL, 1};
        (void)int_slice_last(bad);
    }
    else if (strcmp(name, "slice_clone_invalid") == 0) {
        IntSlice bad = {NULL, 1};
        (void)int_slice_clone(arena, bad);
    }
    else if (strcmp(name, "slice_clone_null_arena") == 0) {
        (void)int_slice_clone(NULL, int_slice_make(NULL, 0));
    }
    else if (strcmp(name, "vec_make_null_arena") == 0) { (void)int_vector_make(NULL); }
    else if (strcmp(name, "vec_pop_empty") == 0) { (void)int_vector_pop(&vec); }
    else if (strcmp(name, "vec_append_null") == 0) { int_vector_append(&vec, NULL, 1); }
    else if (strcmp(name, "vec_push_null") == 0) { int_vector_push(NULL, 1); }
    else if (strcmp(name, "vec_reserve_overflow") == 0) { int_vector_reserve(&vec, SIZE_MAX); }
    else if (strcmp(name, "sv_from_cstr_null") == 0) { (void)ae_string_view_from_cstr(NULL); }
    else if (strcmp(name, "sv_subview_null_out") == 0) { (void)ae_string_view_subview(sv, 0, 1, NULL); }
    else if (strcmp(name, "sv_find_null_out") == 0) { (void)ae_string_view_find(sv, sv, NULL); }
    else if (strcmp(name, "src_loc_null_src") == 0) { (void)ae_source_get_location(NULL, 0, &loc); }
    else if (strcmp(name, "src_loc_null_out") == 0) {
        SourceManager *sm = ae_source_manager_create();
        const Source *s = ae_source_manager_add_buffer(sm, "x.ae", sv);
        (void)ae_source_get_location(s, 0, NULL);
    }
    else if (strcmp(name, "src_loc_null_content") == 0) {
        size_t ls[1] = {0};
        Source bad = {"x.ae", {NULL, 0}, ls, 1, NULL};
        (void)ae_source_get_location(&bad, 0, &loc);
    }
    else if (strcmp(name, "src_loc_null_lines") == 0) {
        Source bad = {"x.ae", sv, NULL, 1, NULL};
        (void)ae_source_get_location(&bad, 0, &loc);
    }
    else if (strcmp(name, "src_loc_zero_lines") == 0) {
        size_t ls[1] = {0};
        Source bad = {"x.ae", sv, ls, 0, NULL};
        (void)ae_source_get_location(&bad, 0, &loc);
    }
    else if (strcmp(name, "span_make_rev") == 0) { (void)ae_span_make(5, 2); }
    else if (strcmp(name, "span_merge_invalid") == 0) {
        Span bad = {5, 2};
        Span ok = {1, 3};
        (void)ae_span_merge(bad, ok);
    }

    ae_arena_destroy(arena);
    return 0; /* Should not reach here */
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

static void test_api_diagnostic_slice_empty(void) {
    DiagnosticSlice s = ae_diagnostic_slice_make(NULL, 0);
    TEST_ASSERT_NULL(s.data);
    TEST_ASSERT_EQUAL_size_t(0, s.count);
    TEST_ASSERT_TRUE(ae_diagnostic_slice_is_empty(s));

    Arena *arena = ae_arena_create();
    DiagnosticVector dv = ae_diagnostic_vector_make(arena);
    TEST_ASSERT_TRUE(ae_diagnostic_vector_is_empty(&dv));

    /* Verify DEFINE_STATIC works while only calling a subset of generated functions */
    int arr[2] = {11, 22};
    LocalIntSlice ls = local_int_slice_make(arr, 2);
    TEST_ASSERT_EQUAL_INT(11, *local_int_slice_first(ls));
    DummyNode n = {42};
    LocalNodePtrVector lv = local_node_ptr_vector_make(arena);
    local_node_ptr_vector_push(&lv, &n);
    TEST_ASSERT_EQUAL_PTR(&n, lv.data[0]);

    ae_arena_destroy(arena);
}

static void test_memory_heap_and_arena_basic(void) {
    uint8_t *h1 = (uint8_t *)ae_malloc(8);
    uint8_t *h2 = (uint8_t *)ae_malloc(8);
    TEST_ASSERT_NOT_NULL(h1);
    TEST_ASSERT_NOT_NULL(h2);
    TEST_ASSERT_TRUE((uintptr_t)h1 % alignof(max_align_t) == 0);
    TEST_ASSERT_TRUE((uintptr_t)h2 % alignof(max_align_t) == 0);
    TEST_ASSERT_TRUE(h1 + 8 <= h2 || h2 + 8 <= h1);
    ae_free(h1);
    ae_free(h2);
    ae_free(NULL);

    uint8_t *hc = (uint8_t *)ae_calloc(4, 2);
    for (size_t i = 0; i < 8; ++i) {
        TEST_ASSERT_EQUAL_UINT8(0, hc[i]);
    }
    ae_free(hc);

    uint8_t *hr = (uint8_t *)ae_realloc(NULL, 4);
    hr[0] = 1;
    hr[1] = 2;
    hr[2] = 3;
    hr[3] = 4;
    hr = (uint8_t *)ae_realloc(hr, 8);
    TEST_ASSERT_EQUAL_UINT8(1, hr[0]);
    TEST_ASSERT_EQUAL_UINT8(2, hr[1]);
    TEST_ASSERT_EQUAL_UINT8(3, hr[2]);
    TEST_ASSERT_EQUAL_UINT8(4, hr[3]);
    hr = (uint8_t *)ae_realloc(hr, 2);
    TEST_ASSERT_EQUAL_UINT8(1, hr[0]);
    TEST_ASSERT_EQUAL_UINT8(2, hr[1]);
    ae_free(hr);

    Arena *a1 = ae_arena_create();
    Arena *a2 = ae_arena_create();
    uint8_t *p1 = (uint8_t *)ae_arena_malloc(a1, 8);
    uint8_t *p2 = (uint8_t *)ae_arena_malloc(a1, 8);
    TEST_ASSERT_TRUE(p1 + 8 <= p2 || p2 + 8 <= p1);

    uint8_t *ac = (uint8_t *)ae_arena_calloc(a1, 4, 2);
    for (size_t i = 0; i < 8; ++i) {
        TEST_ASSERT_EQUAL_UINT8(0, ac[i]);
    }

    uint8_t *ar = (uint8_t *)ae_arena_realloc(a1, NULL, 4);
    ar[0] = 1;
    ar[1] = 2;
    ar[2] = 3;
    ar[3] = 4;
    ar = (uint8_t *)ae_arena_realloc(a1, ar, 8);
    TEST_ASSERT_EQUAL_UINT8(4, ar[3]);
    ar = (uint8_t *)ae_arena_realloc(a1, ar, 2);
    TEST_ASSERT_EQUAL_UINT8(1, ar[0]);
    TEST_ASSERT_EQUAL_UINT8(2, ar[1]);

    int *v2 = (int *)ae_arena_malloc(a2, sizeof(int));
    *v2 = 777;
    ae_arena_destroy(a1);
    TEST_ASSERT_EQUAL_INT(777, *v2);
    ae_arena_destroy(a2);
    ae_arena_destroy(NULL);
}

static void test_memory_arena_dup(void) {
    Arena *arena = ae_arena_create();

    uint8_t src[4] = {10, 20, 30, 40};
    uint8_t *dup = (uint8_t *)ae_arena_memdup(arena, src, sizeof(src));
    src[0] = 99;
    TEST_ASSERT_NOT_EQUAL(src, dup);
    TEST_ASSERT_EQUAL_UINT8(10, dup[0]);
    TEST_ASSERT_EQUAL_UINT8(40, dup[3]);

    const char embedded[3] = {'A', '\0', 'B'};
    char *s = ae_arena_strndup(arena, embedded, 3);
    TEST_ASSERT_EQUAL_CHAR('A', s[0]);
    TEST_ASSERT_EQUAL_CHAR('\0', s[1]);
    TEST_ASSERT_EQUAL_CHAR('B', s[2]);
    TEST_ASSERT_EQUAL_CHAR('\0', s[3]);

    char *empty = ae_arena_strndup(arena, NULL, 0);
    TEST_ASSERT_NOT_NULL(empty);
    TEST_ASSERT_EQUAL_CHAR('\0', empty[0]);

    ae_arena_destroy(arena);
}

static void test_slice_operations(void) {
    int a[3] = {7, 8, 9};

    IntSlice e1 = int_slice_make(NULL, 0);
    IntSlice e2 = int_slice_make(a, 0);
    TEST_ASSERT_NULL(e1.data);
    TEST_ASSERT_NULL(e2.data);
    TEST_ASSERT_TRUE(int_slice_is_empty(e1));
    TEST_ASSERT_NULL(int_slice_first(e1));
    TEST_ASSERT_NULL(int_slice_last(e1));

    IntSlice s = int_slice_make(a, 3);
    IntSlice sub = int_slice_subslice(s, 1, 3);
    TEST_ASSERT_EQUAL_PTR(a + 1, sub.data);
    TEST_ASSERT_EQUAL_size_t(2, sub.count);
    TEST_ASSERT_EQUAL_PTR(a + 1, int_slice_first(sub));
    TEST_ASSERT_EQUAL_PTR(a + 2, int_slice_last(sub));

    IntSlice full = int_slice_subslice(s, 0, 3);
    TEST_ASSERT_EQUAL_PTR(a, full.data);
    IntSlice tail_empty = int_slice_subslice(s, 3, 3);
    TEST_ASSERT_NULL(tail_empty.data);
    TEST_ASSERT_EQUAL_size_t(0, tail_empty.count);
    IntSlice empty_sub = int_slice_subslice(e1, 0, 0);
    TEST_ASSERT_NULL(empty_sub.data);
    TEST_ASSERT_EQUAL_size_t(0, empty_sub.count);

    Arena *arena = ae_arena_create();
    DummyNode n1 = {1};
    DummyNode n2 = {2};
    const DummyNode *ptrs[2] = {&n1, &n2};
    NodePtrSlice ps = node_ptr_slice_make(ptrs, 2);
    NodePtrSlice cloned = node_ptr_slice_clone(arena, ps);
    TEST_ASSERT_NOT_EQUAL(ps.data, cloned.data);
    TEST_ASSERT_EQUAL_size_t(2, cloned.count);
    TEST_ASSERT_EQUAL_PTR(&n1, cloned.data[0]);
    TEST_ASSERT_EQUAL_PTR(&n2, cloned.data[1]);

    NodePtrSlice cloned_same = node_ptr_slice_clone(arena, cloned);
    TEST_ASSERT_NOT_EQUAL(cloned.data, cloned_same.data);
    TEST_ASSERT_EQUAL_PTR(&n1, cloned_same.data[0]);

    NodePtrSlice empty_clone = node_ptr_slice_clone(arena, node_ptr_slice_make(NULL, 0));
    TEST_ASSERT_NULL(empty_clone.data);
    TEST_ASSERT_EQUAL_size_t(0, empty_clone.count);

    ae_arena_destroy(arena);
}

static void test_vector_operations(void) {
    Arena *a = ae_arena_create();
    Arena *b = ae_arena_create();

    IntVector v = int_vector_make(a);
    TEST_ASSERT_EQUAL_PTR(a, v.arena);
    TEST_ASSERT_NULL(v.data);
    TEST_ASSERT_EQUAL_size_t(0, v.count);
    TEST_ASSERT_EQUAL_size_t(0, v.capacity);
    TEST_ASSERT_TRUE(int_vector_is_empty(&v));
    TEST_ASSERT_NULL(int_vector_first(&v));
    TEST_ASSERT_NULL(int_vector_last(&v));

    int_vector_push(&v, 10);
    int_vector_push(&v, 20);
    int_vector_push(&v, 30);
    TEST_ASSERT_EQUAL_size_t(3, v.count);
    TEST_ASSERT_TRUE(v.capacity >= 3);
    TEST_ASSERT_EQUAL_INT(10, v.data[0]);
    TEST_ASSERT_EQUAL_INT(30, v.data[2]);

    int *old_data = v.data;
    size_t old_cap = v.capacity;
    int_vector_clear(&v);
    TEST_ASSERT_EQUAL_size_t(0, v.count);
    TEST_ASSERT_EQUAL_PTR(old_data, v.data);
    TEST_ASSERT_EQUAL_size_t(old_cap, v.capacity);

    int_vector_reserve(&v, 8);
    old_data = v.data;
    old_cap = v.capacity;
    int_vector_reserve(&v, 0);
    int_vector_reserve(&v, 4);
    int_vector_reserve(&v, old_cap);
    TEST_ASSERT_EQUAL_PTR(old_data, v.data);
    TEST_ASSERT_EQUAL_size_t(old_cap, v.capacity);

    int_vector_push(&v, 1);
    int extra[2] = {2, 3};
    int_vector_append(&v, extra, 2);
    int_vector_append(&v, NULL, 0);
    int_vector_append(&v, extra, 0);
    *int_vector_first(&v) = 4;
    *int_vector_last(&v) = 5;
    TEST_ASSERT_EQUAL_INT(4, v.data[0]);
    TEST_ASSERT_EQUAL_INT(2, v.data[1]);
    TEST_ASSERT_EQUAL_INT(5, v.data[2]);
    TEST_ASSERT_EQUAL_INT(2, extra[0]);
    TEST_ASSERT_EQUAL_INT(3, extra[1]);

    TEST_ASSERT_EQUAL_INT(5, int_vector_pop(&v));
    TEST_ASSERT_EQUAL_size_t(2, v.count);
    TEST_ASSERT_EQUAL_PTR(old_data, v.data);

    int_vector_shrink_to_fit(&v);
    TEST_ASSERT_EQUAL_size_t(2, v.capacity);
    int *shrunk_data = v.data;
    int_vector_shrink_to_fit(&v);
    TEST_ASSERT_EQUAL_PTR(shrunk_data, v.data);

    IntVector cloned = int_vector_clone(b, &v);
    TEST_ASSERT_EQUAL_PTR(b, cloned.arena);
    TEST_ASSERT_EQUAL_size_t(2, cloned.count);
    TEST_ASSERT_EQUAL_size_t(2, cloned.capacity);
    TEST_ASSERT_NOT_EQUAL(v.data, cloned.data);
    cloned.data[0] = 99;
    TEST_ASSERT_EQUAL_INT(4, v.data[0]);

    int_vector_clear(&v);
    int_vector_shrink_to_fit(&v);
    TEST_ASSERT_EQUAL_size_t(2, v.capacity);
    IntVector empty_clone = int_vector_clone(b, &v);
    TEST_ASSERT_EQUAL_PTR(b, empty_clone.arena);
    TEST_ASSERT_NULL(empty_clone.data);
    TEST_ASSERT_EQUAL_size_t(0, empty_clone.count);
    TEST_ASSERT_EQUAL_size_t(0, empty_clone.capacity);

    ae_arena_destroy(a);
    ae_arena_destroy(b);
}

static void test_string_view_operations(void) {
    static const StringView lit_func = AE_STRING_VIEW_LIT("func");
    static const StringView lit_empty = AE_STRING_VIEW_LIT("");
    TEST_ASSERT_EQUAL_size_t(4, lit_func.length);
    TEST_ASSERT_EQUAL_size_t(0, lit_empty.length);
    TEST_ASSERT_TRUE(ae_string_view_equal(lit_func, ae_string_view_from_cstr("func")));

    const char *empty_cstr = "";
    StringView v_empty_c = ae_string_view_from_cstr(empty_cstr);
    StringView v_null = {NULL, 0};
    TEST_ASSERT_EQUAL_PTR((const uint8_t *)empty_cstr, v_empty_c.data);
    TEST_ASSERT_EQUAL_size_t(0, v_empty_c.length);
    TEST_ASSERT_TRUE(ae_string_view_equal(v_empty_c, v_null));
    TEST_ASSERT_EQUAL_INT(0, ae_string_view_compare(v_empty_c, v_null));

    const uint8_t raw[4] = {'A', 0x00, 'B', 0x00};
    StringView v_cstr = ae_string_view_from_cstr((const char *)raw);
    StringView v_raw = {raw, 3};
    TEST_ASSERT_EQUAL_size_t(1, v_cstr.length);
    size_t pos = 99;
    TEST_ASSERT_TRUE(ae_string_view_find(v_raw, AE_STRING_VIEW_LIT("B"), &pos));
    TEST_ASSERT_EQUAL_size_t(2, pos);

    StringView sub = {raw, 1};
    TEST_ASSERT_TRUE(ae_string_view_subview(v_raw, 3, 0, &sub));
    TEST_ASSERT_EQUAL_PTR(raw + 3, sub.data);
    TEST_ASSERT_EQUAL_size_t(0, sub.length);

    TEST_ASSERT_TRUE(ae_string_view_subview(v_null, 0, 0, &sub));
    TEST_ASSERT_NULL(sub.data);
    TEST_ASSERT_EQUAL_size_t(0, sub.length);

    StringView sentinel = {raw, 2};
    TEST_ASSERT_FALSE(ae_string_view_subview(v_raw, 2, 2, &sentinel));
    TEST_ASSERT_EQUAL_PTR(raw, sentinel.data);
    TEST_ASSERT_EQUAL_size_t(2, sentinel.length);
    TEST_ASSERT_FALSE(ae_string_view_subview(v_raw, 1, SIZE_MAX, &sentinel));
    TEST_ASSERT_EQUAL_size_t(2, sentinel.length);

    pos = 42;
    TEST_ASSERT_TRUE(ae_string_view_find(AE_STRING_VIEW_LIT("ababa"), v_null, &pos));
    TEST_ASSERT_EQUAL_size_t(0, pos);
    pos = 42;
    TEST_ASSERT_FALSE(ae_string_view_find(AE_STRING_VIEW_LIT("ababa"), AE_STRING_VIEW_LIT("z"), &pos));
    TEST_ASSERT_EQUAL_size_t(42, pos);
    TEST_ASSERT_TRUE(ae_string_view_find(AE_STRING_VIEW_LIT("ababa"), AE_STRING_VIEW_LIT("aba"), &pos));
    TEST_ASSERT_EQUAL_size_t(0, pos);

    TEST_ASSERT_TRUE(ae_string_view_starts_with(v_raw, v_null));
    TEST_ASSERT_TRUE(ae_string_view_ends_with(v_raw, v_null));
    const uint8_t b80[1] = {0x80};
    const uint8_t b7f[1] = {0x7F};
    TEST_ASSERT_TRUE(ae_string_view_compare((StringView){b80, 1}, (StringView){b7f, 1}) > 0);
    TEST_ASSERT_TRUE(ae_string_view_compare(v_null, v_raw) < 0);

    TEST_ASSERT_FALSE(ae_string_view_is_valid((StringView){NULL, 1}));
}

static void test_source_manager_and_locations(void) {
    SourceManager *m1 = ae_source_manager_create();
    SourceManager *m2 = ae_source_manager_create();

    char mutable_path[] = "a.ae";
    uint8_t mutable_bytes[3] = {'l', 'e', 't'};
    const Source *s1 = ae_source_manager_add_buffer(m1, mutable_path, (StringView){mutable_bytes, 3});
    TEST_ASSERT_NOT_NULL(s1);
    mutable_path[0] = 'z';
    mutable_bytes[0] = 'X';
    TEST_ASSERT_EQUAL_STRING("a.ae", s1->path);
    TEST_ASSERT_EQUAL_UINT8('l', s1->content.data[0]);
    TEST_ASSERT_EQUAL_UINT8(0, s1->content.data[s1->content.length]);
    TEST_ASSERT_EQUAL_PTR(s1, ae_source_manager_find_file(m1, "a.ae"));

    const Source *s_upper = ae_source_manager_add_buffer(m1, "A.ae", AE_STRING_VIEW_LIT("let"));
    const Source *s_dot = ae_source_manager_add_buffer(m1, "./a.ae", AE_STRING_VIEW_LIT("let"));
    const Source *s_m2 = ae_source_manager_add_buffer(m2, "a.ae", AE_STRING_VIEW_LIT("let"));
    TEST_ASSERT_NOT_NULL(s_upper);
    TEST_ASSERT_NOT_NULL(s_dot);
    TEST_ASSERT_NOT_NULL(s_m2);
    TEST_ASSERT_NOT_EQUAL(s1, s_upper);
    TEST_ASSERT_NOT_EQUAL(s1, s_dot);

    /* COMMON-SOURCE-004: BOM handling */
    const uint8_t bom_only[3] = {0xEF, 0xBB, 0xBF};
    const uint8_t double_bom[7] = {0xEF, 0xBB, 0xBF, 0xEF, 0xBB, 0xBF, 'a'};
    const uint8_t mid_bom[4] = {'a', 0xEF, 0xBB, 0xBF};
    const uint8_t partial_bom[2] = {0xEF, 0xBB};
    const Source *sb1 = ae_source_manager_add_buffer(m1, "bom1.ae", (StringView){bom_only, 3});
    const Source *sb2 = ae_source_manager_add_buffer(m1, "bom2.ae", (StringView){double_bom, 7});
    const Source *sb3 = ae_source_manager_add_buffer(m1, "bom3.ae", (StringView){mid_bom, 4});
    const Source *sb4 = ae_source_manager_add_buffer(m1, "bom4.ae", (StringView){partial_bom, 2});
    TEST_ASSERT_EQUAL_size_t(0, sb1->content.length);
    TEST_ASSERT_EQUAL_size_t(4, sb2->content.length);
    TEST_ASSERT_EQUAL_size_t(4, sb3->content.length);
    TEST_ASSERT_EQUAL_size_t(2, sb4->content.length);

    /* COMMON-SOURCE-005: embedded NUL and empty file */
    const uint8_t emb[3] = {'A', 0x00, 'B'};
    const Source *s_emb = ae_source_manager_add_buffer(m1, "emb.ae", (StringView){emb, 3});
    const Source *s_empty = ae_source_manager_add_buffer(m1, "empty.ae", (StringView){NULL, 0});
    TEST_ASSERT_EQUAL_size_t(3, s_emb->content.length);
    TEST_ASSERT_EQUAL_UINT8(0x00, s_emb->content.data[1]);
    TEST_ASSERT_EQUAL_size_t(0, s_empty->content.length);
    TEST_ASSERT_EQUAL_size_t(1, s_empty->line_count);
    TEST_ASSERT_EQUAL_size_t(0, s_empty->line_starts[0]);
    SourceLocation empty_eof = {0, 0};
    TEST_ASSERT_TRUE(ae_source_get_location(s_empty, 0, &empty_eof));
    TEST_ASSERT_EQUAL_size_t(1, empty_eof.line);
    TEST_ASSERT_EQUAL_size_t(1, empty_eof.column);

    /* COMMON-SOURCE-006 / 007 / 009 */
    errno = 0;
    TEST_ASSERT_NULL(ae_source_manager_add_buffer(m1, "a.ae", (StringView){NULL, 1}));
    TEST_ASSERT_EQUAL_INT(EINVAL, errno);
    errno = 0;
    TEST_ASSERT_NULL(ae_source_manager_add_buffer(NULL, "x.ae", AE_STRING_VIEW_LIT("x")));
    TEST_ASSERT_EQUAL_INT(EINVAL, errno);
    errno = 0;
    TEST_ASSERT_NULL(ae_source_manager_add_buffer(m1, "", AE_STRING_VIEW_LIT("x")));
    TEST_ASSERT_EQUAL_INT(EINVAL, errno);

    errno = 0;
    TEST_ASSERT_NULL(ae_source_manager_add_buffer(m1, "a.ae", AE_STRING_VIEW_LIT("x")));
    TEST_ASSERT_EQUAL_INT(EEXIST, errno);

    errno = 12345;
    TEST_ASSERT_EQUAL_PTR(s1, ae_source_manager_find_file(m1, "a.ae"));
    TEST_ASSERT_EQUAL_INT(12345, errno);
    TEST_ASSERT_NULL(ae_source_manager_find_file(m1, "missing.ae"));
    TEST_ASSERT_EQUAL_INT(12345, errno);
    TEST_ASSERT_NULL(ae_source_manager_find_file(m1, ""));
    TEST_ASSERT_EQUAL_INT(12345, errno);
    TEST_ASSERT_NULL(ae_source_manager_find_file(NULL, "a.ae"));
    TEST_ASSERT_EQUAL_INT(12345, errno);

    /* COMMON-SOURCE-010: a\r\nb\nc\r */
    const Source *sl = ae_source_manager_add_buffer(m1, "lines.ae", AE_STRING_VIEW_LIT("a\r\nb\nc\r"));
    TEST_ASSERT_EQUAL_size_t(7, sl->content.length);
    TEST_ASSERT_EQUAL_size_t(4, sl->line_count);
    TEST_ASSERT_EQUAL_size_t(0, sl->line_starts[0]);
    TEST_ASSERT_EQUAL_size_t(3, sl->line_starts[1]);
    TEST_ASSERT_EQUAL_size_t(5, sl->line_starts[2]);
    TEST_ASSERT_EQUAL_size_t(7, sl->line_starts[3]);

    const size_t exp_line[8] = {1, 1, 1, 2, 2, 3, 3, 4};
    const size_t exp_col[8] = {1, 2, 3, 1, 2, 1, 2, 1};
    for (size_t off = 0; off <= 7; ++off) {
        SourceLocation loc = {0, 0};
        TEST_ASSERT_TRUE(ae_source_get_location(sl, off, &loc));
        TEST_ASSERT_EQUAL_size_t(exp_line[off], loc.line);
        TEST_ASSERT_EQUAL_size_t(exp_col[off], loc.column);
    }

    /* COMMON-SOURCE-011: UTF-8 byte columns */
    const uint8_t utf8_zhong_a[4] = {0xE4, 0xB8, 0xAD, 'A'};
    const Source *su = ae_source_manager_add_buffer(m1, "utf8.ae", (StringView){utf8_zhong_a, 4});
    for (size_t off = 0; off <= 4; ++off) {
        SourceLocation loc = {0, 0};
        TEST_ASSERT_TRUE(ae_source_get_location(su, off, &loc));
        TEST_ASSERT_EQUAL_size_t(1, loc.line);
        TEST_ASSERT_EQUAL_size_t(off + 1, loc.column);
    }

    SourceLocation out_of_bounds = {9, 9};
    TEST_ASSERT_FALSE(ae_source_get_location(su, 5, &out_of_bounds));
    TEST_ASSERT_EQUAL_size_t(9, out_of_bounds.line);
    TEST_ASSERT_EQUAL_size_t(9, out_of_bounds.column);

    /* COMMON-SOURCE-014: Span helpers */
    Span sp1 = ae_span_make(4, 7);
    Span sp2 = ae_span_make(1, 3);
    Span sp_zero = ae_span_make(3, 3);
    TEST_ASSERT_EQUAL_size_t(3, sp_zero.begin);
    TEST_ASSERT_EQUAL_size_t(3, sp_zero.end);
    Span merged = ae_span_merge(sp1, sp2);
    TEST_ASSERT_EQUAL_size_t(1, merged.begin);
    TEST_ASSERT_EQUAL_size_t(7, merged.end);

    /* COMMON-SOURCE-008 & 003 & 007: missing file -> create -> load -> delete -> EEXIST */
    const char *tmp_path = "test_common_tmp_retry.ae";
    (void)remove(tmp_path);
    errno = 0;
    TEST_ASSERT_NULL(ae_source_manager_load_file(m1, tmp_path));
    TEST_ASSERT_NOT_EQUAL_INT(0, errno);
    TEST_ASSERT_NULL(ae_source_manager_find_file(m1, tmp_path));

    FILE *fp = fopen(tmp_path, "wb");
    TEST_ASSERT_NOT_NULL(fp);
    const uint8_t file_bytes[6] = {0xEF, 0xBB, 0xBF, 'a', '\n', 'b'};
    TEST_ASSERT_EQUAL_size_t(6, fwrite(file_bytes, 1, 6, fp));
    TEST_ASSERT_EQUAL_INT(0, fclose(fp));

    const Source *loaded = ae_source_manager_load_file(m1, tmp_path);
    const Source *buffered = ae_source_manager_add_buffer(m1, "buf_equiv.ae", (StringView){file_bytes, 6});
    TEST_ASSERT_NOT_NULL(loaded);
    TEST_ASSERT_NOT_NULL(buffered);
    TEST_ASSERT_EQUAL_size_t(buffered->content.length, loaded->content.length);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(buffered->content.data, loaded->content.data, loaded->content.length);
    TEST_ASSERT_EQUAL_size_t(buffered->line_count, loaded->line_count);
    TEST_ASSERT_EQUAL_size_t(buffered->line_starts[1], loaded->line_starts[1]);
    (void)remove(tmp_path);

    errno = 0;
    TEST_ASSERT_NULL(ae_source_manager_load_file(m1, tmp_path));
    TEST_ASSERT_EQUAL_INT(EEXIST, errno);

    /* COMMON-SOURCE-015: directory path rejected */
    errno = 0;
    TEST_ASSERT_NULL(ae_source_manager_load_file(m1, "."));
    TEST_ASSERT_NOT_EQUAL_INT(0, errno);
    TEST_ASSERT_NULL(ae_source_manager_find_file(m1, "."));

    ae_source_manager_destroy(m1);
    TEST_ASSERT_EQUAL_PTR(s_m2, ae_source_manager_find_file(m2, "a.ae"));
    ae_source_manager_destroy(m2);
    ae_source_manager_destroy(NULL);
}

static void test_diagnostic_values_and_slice(void) {
    TEST_ASSERT_EQUAL_INT(0, DIAGNOSTIC_STAGE_DRIVER);
    TEST_ASSERT_EQUAL_INT(1, DIAGNOSTIC_STAGE_PROJECT);
    TEST_ASSERT_EQUAL_INT(2, DIAGNOSTIC_STAGE_PARSE);
    TEST_ASSERT_EQUAL_INT(3, DIAGNOSTIC_STAGE_SEMANTIC);
    TEST_ASSERT_EQUAL_INT(4, DIAGNOSTIC_STAGE_IR);
    TEST_ASSERT_EQUAL_INT(5, DIAGNOSTIC_STAGE_LINK);
    TEST_ASSERT_EQUAL_INT(0, DIAGNOSTIC_SEVERITY_ERROR);
    TEST_ASSERT_EQUAL_INT(1, DIAGNOSTIC_SEVERITY_WARNING);
    TEST_ASSERT_EQUAL_INT(2, DIAGNOSTIC_SEVERITY_INFO);
    TEST_ASSERT_EQUAL_size_t(sizeof(uint16_t), sizeof(DiagnosticCode));

    Arena *arena = ae_arena_create();
    DiagnosticVector vec = ae_diagnostic_vector_make(arena);
    Diagnostic d0 = {
        DIAGNOSTIC_STAGE_PARSE, DIAGNOSTIC_SEVERITY_ERROR, 1, NULL, {0, 0}, {NULL, 0}
    };
    Diagnostic d1 = {
        DIAGNOSTIC_STAGE_PROJECT, DIAGNOSTIC_SEVERITY_WARNING, 2, NULL, {0, 0},
        AE_STRING_VIEW_LIT("duplicate key")
    };
    ae_diagnostic_vector_push(&vec, d0);
    ae_diagnostic_vector_push(&vec, d1);
    ae_diagnostic_vector_push(&vec, d0);

    DiagnosticSlice slice = ae_diagnostic_slice_make(vec.data, vec.count);
    DiagnosticSlice cloned = ae_diagnostic_slice_clone(arena, slice);
    TEST_ASSERT_NOT_EQUAL(slice.data, cloned.data);
    TEST_ASSERT_EQUAL_size_t(3, cloned.count);
    TEST_ASSERT_EQUAL_UINT16(1, cloned.data[0].code);
    TEST_ASSERT_NULL(cloned.data[0].message.data);
    TEST_ASSERT_EQUAL_size_t(0, cloned.data[0].message.length);
    TEST_ASSERT_EQUAL_UINT16(2, cloned.data[1].code);
    TEST_ASSERT_TRUE(ae_string_view_equal(
        cloned.data[1].message, AE_STRING_VIEW_LIT("duplicate key")
    ));
    TEST_ASSERT_EQUAL_UINT16(1, cloned.data[2].code);
    ae_arena_destroy(arena);
}

static void test_all_abort_preconditions(void) {
    static const char *const cases[] = {
        "malloc_zero",
        "calloc_zero_cnt",
        "calloc_zero_sz",
        "mallocn_overflow",
        "realloc_zero",
        "arena_null",
        "arena_zero",
        "arena_mallocn_overflow",
        "arena_realloc_zero",
        "memdup_null_arena",
        "memdup_null_src",
        "memdup_zero",
        "strndup_null_arena",
        "strndup_null_src",
        "strndup_overflow",
        "slice_make_null",
        "slice_sub_rev",
        "slice_sub_oob",
        "slice_sub_invalid",
        "slice_first_invalid",
        "slice_last_invalid",
        "slice_clone_invalid",
        "slice_clone_null_arena",
        "vec_make_null_arena",
        "vec_pop_empty",
        "vec_append_null",
        "vec_push_null",
        "vec_reserve_overflow",
        "sv_from_cstr_null",
        "sv_subview_null_out",
        "sv_find_null_out",
        "src_loc_null_src",
        "src_loc_null_out",
        "src_loc_null_content",
        "src_loc_null_lines",
        "src_loc_zero_lines",
        "span_make_rev",
        "span_merge_invalid",
    };
    size_t n = sizeof(cases) / sizeof(cases[0]);
    for (size_t i = 0; i < n; ++i) {
        assert_aborts(cases[i]);
    }
}

static bool test_u32_eq(const void *ctx, uint32_t existing, const void *key) {
    const uint32_t *arr = (const uint32_t *)ctx;
    uint32_t target = *(const uint32_t *)key;
    return arr[existing] == target;
}

static void test_hash_index_operations(void) {
    Arena *arena = ae_arena_create();
    AeHashIndex map = ae_hash_index_make(arena);

    /* Empty table lookup */
    uint32_t keys[1024];
    uint32_t probe = 42u;
    TEST_ASSERT_EQUAL_UINT32(AE_HASH_INDEX_EMPTY, ae_hash_index_find(&map, ae_hash_u32(AE_FNV1A_64_OFFSET, probe), &probe, test_u32_eq, keys));

    /* Deterministic hash repeatability */
    StringView sv = AE_STRING_VIEW_LIT("deterministic_key");
    TEST_ASSERT_EQUAL_UINT64(ae_hash_sv(sv), ae_hash_sv(AE_STRING_VIEW_LIT("deterministic_key")));

    /* Insert 512 entries with growth & duplicate rejection */
    for (uint32_t i = 0; i < 512u; ++i) {
        keys[i] = i * 7u + 3u;
        uint64_t h = ae_hash_u32(AE_FNV1A_64_OFFSET, keys[i]);
        uint32_t existing = AE_HASH_INDEX_EMPTY;
        TEST_ASSERT_TRUE(ae_hash_index_insert(&map, h, &keys[i], i, test_u32_eq, keys, &existing));
        TEST_ASSERT_FALSE(ae_hash_index_insert(&map, h, &keys[i], i + 1000u, test_u32_eq, keys, &existing));
        TEST_ASSERT_EQUAL_UINT32(i, existing);
    }
    TEST_ASSERT_EQUAL_UINT64(512u, map.count);
    for (uint32_t i = 0; i < 512u; ++i) {
        uint64_t h = ae_hash_u32(AE_FNV1A_64_OFFSET, keys[i]);
        TEST_ASSERT_EQUAL_UINT32(i, ae_hash_index_find(&map, h, &keys[i], test_u32_eq, keys));
    }

    /* Forced hash collisions (all same hash = 0x12345678) + tombstone removal + compaction */
    AeHashIndex cmap = ae_hash_index_make(arena);
    for (uint32_t i = 0; i < 40u; ++i) {
        keys[i] = 1000u + i;
        TEST_ASSERT_TRUE(ae_hash_index_insert(&cmap, UINT64_C(0x12345678), &keys[i], i, test_u32_eq, keys, NULL));
    }
    for (uint32_t i = 0; i < 40u; i += 2u) {
        TEST_ASSERT_TRUE(ae_hash_index_remove(&cmap, UINT64_C(0x12345678), &keys[i], test_u32_eq, keys));
        TEST_ASSERT_FALSE(ae_hash_index_remove(&cmap, UINT64_C(0x12345678), &keys[i], test_u32_eq, keys));
    }
    TEST_ASSERT_EQUAL_UINT64(20u, cmap.count);
    for (uint32_t i = 0; i < 40u; ++i) {
        uint32_t found = ae_hash_index_find(&cmap, UINT64_C(0x12345678), &keys[i], test_u32_eq, keys);
        if ((i & 1u) == 0u) {
            TEST_ASSERT_EQUAL_UINT32(AE_HASH_INDEX_EMPTY, found);
        } else {
            TEST_ASSERT_EQUAL_UINT32(i, found);
        }
    }
    /* Repeated insert/remove churn must compact tombstones without unbounded growth */
    size_t cap_before = cmap.capacity;
    for (uint32_t round = 0; round < 100u; ++round) {
        keys[500u + round] = 9000u + round;
        uint64_t h = ae_hash_u32(AE_FNV1A_64_OFFSET, keys[500u + round]);
        TEST_ASSERT_TRUE(ae_hash_index_insert(&cmap, h, &keys[500u + round], 500u + round, test_u32_eq, keys, NULL));
        TEST_ASSERT_TRUE(ae_hash_index_remove(&cmap, h, &keys[500u + round], test_u32_eq, keys));
    }
    TEST_ASSERT_EQUAL_UINT64(20u, cmap.count);
    TEST_ASSERT_EQUAL_UINT64(cap_before, cmap.capacity);

    ae_hash_index_clear(&cmap);
    TEST_ASSERT_EQUAL_UINT64(0u, cmap.count);
    TEST_ASSERT_EQUAL_UINT32(AE_HASH_INDEX_EMPTY, ae_hash_index_find(&cmap, UINT64_C(0x12345678), &keys[1], test_u32_eq, keys));

    ae_arena_destroy(arena);
}

int main(int argc, char **argv) {
    g_exe_path = argv[0];
    if (argc == 3 && strcmp(argv[1], "--death") == 0) {
        return run_death_case(argv[2]);
    }
    UNITY_BEGIN();
    RUN_TEST(test_api_diagnostic_slice_empty);
    RUN_TEST(test_memory_heap_and_arena_basic);
    RUN_TEST(test_memory_arena_dup);
    RUN_TEST(test_slice_operations);
    RUN_TEST(test_vector_operations);
    RUN_TEST(test_string_view_operations);
    RUN_TEST(test_source_manager_and_locations);
    RUN_TEST(test_diagnostic_values_and_slice);
    RUN_TEST(test_hash_index_operations);
    RUN_TEST(test_all_abort_preconditions);
    return UNITY_END();
}
