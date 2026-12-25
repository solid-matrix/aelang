#ifndef SOLID_COMMON_DIAGNOSTIC_H
#define SOLID_COMMON_DIAGNOSTIC_H

#include <stdint.h>

#include <solid/common/source.h>
#include <solid/common/slice.h>
#include <solid/common/vector.h>

typedef uint16_t DiagnosticCode;

typedef enum DiagnosticStage {
    DIAGNOSTIC_STAGE_DRIVER = 0,
    DIAGNOSTIC_STAGE_PROJECT = 1,
    DIAGNOSTIC_STAGE_PARSE = 2,
    DIAGNOSTIC_STAGE_SEMANTIC = 3,
    DIAGNOSTIC_STAGE_IR = 4,
    DIAGNOSTIC_STAGE_LINK = 5,
} DiagnosticStage;

typedef enum DiagnosticSeverity {
    DIAGNOSTIC_SEVERITY_ERROR = 0,
    DIAGNOSTIC_SEVERITY_WARNING = 1,
    DIAGNOSTIC_SEVERITY_INFO = 2,
} DiagnosticSeverity;

typedef struct Diagnostic {
    DiagnosticStage stage;
    DiagnosticSeverity severity;
    DiagnosticCode code;
    const Source *source; /* NULL when there is no source location. */
    Span span;            /* {0, 0} when source is NULL. */
    StringView message;   /* Optional UTF-8 detail; {NULL, 0} when omitted. */
} Diagnostic;

SOLID_SLICE_DECLARE(DiagnosticSlice, solid_diagnostic_slice, Diagnostic);
SOLID_VECTOR_DECLARE(DiagnosticVector, solid_diagnostic_vector, Diagnostic);

#endif
