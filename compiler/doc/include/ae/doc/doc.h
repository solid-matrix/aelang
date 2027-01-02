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

AE_SLICE_DECLARE(DocUnitInputSlice, ae_doc_unit_input_slice, DocUnitInput);
AE_SLICE_DECLARE(DocOverviewInputSlice, ae_doc_overview_input_slice, DocOverviewInput);

typedef struct DocPackageInput {
    StringView dep_key;              /* Empty "" for implicit core; dependency key for external deps */
    bool is_core;                    /* True iff this package is the implicit core library */
    bool is_test_dep;                /* True iff activated only via when = { test = true } */
    DocUnitInputSlice units;         /* Selected [source] units for current target/mode */
    DocOverviewInputSlice overviews; /* Optional <ns>/doc.txt files (ignored for core root) */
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
