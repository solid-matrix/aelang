#ifndef AE_FMT_FMT_H
#define AE_FMT_FMT_H

#include <stdbool.h>

#include <ae/common/diagnostic.h>
#include <ae/common/memory.h>
#include <ae/common/source.h>
#include <ae/common/string_view.h>
#include <ae/syntax/syntax.h>

typedef struct FmtResult {
    bool ok;
    StringView formatted;        /* Canonical UTF-8 LF source allocated in result_arena when ok == true */
    bool changed;                /* True iff formatted bytes differ from source->content */
    DiagnosticSlice diagnostics; /* PARSE diagnostics allocated in result_arena when ok == false */
} FmtResult;

FmtResult ae_fmt_source(
    const Source *source,
    Arena *result_arena
);

/* Format a single top-level declaration as a clean documentation signature
 * (canonical ae fmt style, no comments, no function body).
 * When include_internal_fields is false, @internal fields of struct/union
 * are omitted and replaced by a trailing `// private fields` marker, and
 * non-trivial let initializers that may reference private items are omitted. */
StringView ae_fmt_decl_signature(
    const Source *source,
    const SyntaxNode *decl,
    bool include_internal_fields,
    Arena *result_arena
);

#endif
