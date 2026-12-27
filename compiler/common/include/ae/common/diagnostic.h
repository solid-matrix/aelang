#ifndef AE_COMMON_DIAGNOSTIC_H
#define AE_COMMON_DIAGNOSTIC_H

#include <stdint.h>

#include <ae/common/source.h>
#include <ae/common/slice.h>
#include <ae/common/vector.h>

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

AE_SLICE_DECLARE(DiagnosticSlice, ae_diagnostic_slice, Diagnostic);
AE_VECTOR_DECLARE(DiagnosticVector, ae_diagnostic_vector, Diagnostic);

#endif
