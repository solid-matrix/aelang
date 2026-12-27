#ifndef AE_FMT_FMT_H
#define AE_FMT_FMT_H

#include <stdbool.h>

#include <ae/common/diagnostic.h>
#include <ae/common/memory.h>
#include <ae/common/source.h>
#include <ae/common/string_view.h>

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

#endif
