#ifndef AE_DOC_DOC_H
#define AE_DOC_DOC_H

#include <stdbool.h>
#include <stddef.h>

#include <ae/common/diagnostic.h>
#include <ae/common/memory.h>
#include <ae/common/slice.h>
#include <ae/common/source.h>
#include <ae/common/string_view.h>
#include <ae/syntax/syntax.h>

typedef enum DocDiagnosticCode {
    DOC_WARN_MISPLACED_DOC = 1, /* '///' inside declaration or inline at end of code line */
    DOC_WARN_DANGLING_DOC = 2,  /* '///' not immediately preceding a top-level declaration */
} DocDiagnosticCode;

typedef struct DocUnitInput {
    const Source *source;
    const SyntaxProgram *ast; /* Parsed with ae_syntax_parse_ex(src, true, arena) */
    StringView rel_path;      /* Normalized relative path under sources.dir using '/' */
} DocUnitInput;

typedef struct DocOverviewInput {
    StringView ns_rel;   /* "" for root namespace, "io", "io/windows", ... */
    StringView markdown; /* Raw UTF-8 bytes of <ns>/doc.md */
} DocOverviewInput;

AE_SLICE_DECLARE(DocUnitInputSlice, ae_doc_unit_input_slice, DocUnitInput);
AE_SLICE_DECLARE(DocOverviewInputSlice, ae_doc_overview_input_slice, DocOverviewInput);

typedef struct DocOptions {
    StringView title;         /* Project display title (typically [build].output) */
    StringView target_triple; /* Target triple shown in generated Markdown headers */
    bool include_internal;    /* Include @internal declarations and private fields */
    bool check_only;          /* Validate doc comments only; emit no Markdown files */
} DocOptions;

typedef struct DocFile {
    StringView rel_path; /* Output filename relative to doc dir ("doc.md", "<ns>.doc.md") */
    StringView content;  /* Canonical UTF-8 LF Markdown content */
} DocFile;

AE_SLICE_DECLARE(DocFileSlice, ae_doc_file_slice, DocFile);

typedef struct DocGenerateResult {
    bool ok;                     /* false iff check_only && diagnostics.count > 0 */
    DocFileSlice files;          /* Populated iff !check_only */
    DiagnosticSlice diagnostics; /* Coalesced warning diagnostics (DOC_WARN_*) */
} DocGenerateResult;

DocGenerateResult ae_doc_generate(
    DocUnitInputSlice units,
    DocOverviewInputSlice overviews,
    const DocOptions *options,
    Arena *result_arena
);

#endif
