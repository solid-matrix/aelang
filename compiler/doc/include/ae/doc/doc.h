#ifndef AE_DOC_DOC_H
#define AE_DOC_DOC_H

#include <stdbool.h>
#include <stddef.h>

#include <ae/common/memory.h>
#include <ae/common/slice.h>
#include <ae/common/source.h>
#include <ae/common/string_view.h>
#include <ae/syntax/syntax.h>

typedef struct DocUnitInput {
    const Source *source;
    const SyntaxProgram *ast; /* Parsed with ae_syntax_parse_ex(src, true, arena) */
    StringView rel_path;      /* Normalized relative path under sources.dir using '/' */
} DocUnitInput;

typedef struct DocOverviewInput {
    StringView ns_rel;   /* "" for package root, "windows", "simd", ... */
    StringView text;     /* Raw UTF-8 bytes of <ns>/doc.txt */
} DocOverviewInput;

typedef struct DocDepMappingInput {
    StringView dep_key_in_pkg;   /* Dependency key declared in this package (e.g. "c1") */
    StringView entry_dep_key;    /* Matching direct dependency key in entry project (e.g. "c2"), or empty if absent */
    bool entry_dep_is_test_only; /* True iff matched entry dep is test-only while this pkg is non-test */
    StringView missing_dep_hint; /* Hint when absent, e.g. `repo = "ae/c"` or `path = "../c"` */
} DocDepMappingInput;

AE_SLICE_DECLARE(DocUnitInputSlice, ae_doc_unit_input_slice, DocUnitInput);
AE_SLICE_DECLARE(DocOverviewInputSlice, ae_doc_overview_input_slice, DocOverviewInput);
AE_SLICE_DECLARE(DocDepMappingInputSlice, ae_doc_dep_mapping_input_slice, DocDepMappingInput);

typedef struct DocPackageInput {
    StringView dep_key;              /* Empty "" for implicit core; dependency key for external deps */
    bool is_core;                    /* True iff this package is the implicit core library */
    bool is_test_dep;                /* True iff activated only via when = { test = true } */
    DocUnitInputSlice units;         /* Selected [source] units for current target/mode */
    DocOverviewInputSlice overviews; /* Optional <ns>/doc.txt files (ignored for core root) */
    DocDepMappingInputSlice deps;    /* Package's direct dependencies mapped into entry project's namespace */
} DocPackageInput;

AE_SLICE_DECLARE(DocPackageInputSlice, ae_doc_package_input_slice, DocPackageInput);
AE_SLICE_DECLARE(DocQuerySlice, ae_doc_query_slice, StringView);

typedef struct DocQueryResult {
    StringView output; /* Canonical UTF-8 LF text ready for stdout */
} DocQueryResult;

/* Build in-memory documentation index from the provided packages (core mounted at
 * root + external dependencies mounted under their dep_key) and execute zero or
 * more batch queries. Empty `queries` prints the root namespace directly. */
DocQueryResult ae_doc_query(
    DocPackageInputSlice packages,
    DocQuerySlice queries,
    Arena *result_arena
);

#endif
