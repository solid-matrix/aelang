#ifndef AE_COMMON_SOURCE_H
#define AE_COMMON_SOURCE_H

#include <stdbool.h>
#include <stddef.h>

#include <ae/common/string_view.h>

typedef struct SourceManager SourceManager;

typedef struct Source {
    const char *path;
    StringView content;

    const size_t *line_starts;
    size_t line_count;
    const char *virtual_path;
} Source;

typedef struct Span {
    size_t begin;
    size_t end;
} Span;

typedef struct SourceLocation {
    size_t line;
    size_t column;
} SourceLocation;

SourceManager *ae_source_manager_create(void);
void ae_source_manager_destroy(SourceManager *manager);

const Source *ae_source_manager_load_file(
    SourceManager *manager,
    const char *path
);

const Source *ae_source_manager_add_buffer(
    SourceManager *manager,
    const char *path,
    StringView content
);

const Source *ae_source_manager_find_file(
    const SourceManager *manager,
    const char *path
);

void ae_source_set_virtual_path(
    SourceManager *manager,
    const Source *source,
    const char *virtual_path
);

const char *ae_source_display_path(const Source *source);

bool ae_source_get_location(
    const Source *source,
    size_t offset,
    SourceLocation *out
);

Span ae_span_make(size_t begin, size_t end);
Span ae_span_merge(Span lhs, Span rhs);

#endif
