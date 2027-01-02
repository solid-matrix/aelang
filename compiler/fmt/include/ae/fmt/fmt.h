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

typedef struct FmtNamedRewriteResult {
    bool rewrite;         /* When true, emit prefix before segment[skip_segments..] */
    StringView prefix;    /* Exact prefix text (e.g. "b::net", "c2", "<dep:c1>") */
    size_t skip_segments; /* Leading segments of SyntaxNamed consumed by prefix */
} FmtNamedRewriteResult;

typedef FmtNamedRewriteResult (*FmtNamedRewriteFn)(
    void *user_ctx,
    const SyntaxNamed *named
);

/* Format a single top-level declaration as a clean public documentation signature
 * (canonical ae fmt style, no comments, no function body, no let initializer).
 * Complete struct/union declarations include only non-@internal fields (empty `{}`
 * when all fields are @internal); enum and variant declarations include all
 * members/cases verbatim from AST. When header_only is true, type declarations
 * omit `{ ... }` and terminate with `;`. */
StringView ae_fmt_decl_signature(
    const Source *source,
    const SyntaxNode *decl,
    bool header_only,
    Arena *result_arena
);

StringView ae_fmt_decl_signature_ex(
    const Source *source,
    const SyntaxNode *decl,
    bool header_only,
    FmtNamedRewriteFn named_rewriter,
    void *named_rewriter_ctx,
    Arena *result_arena
);

#endif
