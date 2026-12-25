#ifndef SOLID_COMMON_SOURCE_H
#define SOLID_COMMON_SOURCE_H

#include <stdbool.h>
#include <stddef.h>

#include <solid/common/string_view.h>

typedef struct SourceManager SourceManager;

typedef struct Source {
    const char *path;
    StringView content;

    const size_t *line_starts;
    size_t line_count;
} Source;

typedef struct Span {
    size_t begin;
    size_t end;
} Span;

typedef struct SourceLocation {
    size_t line;
    size_t column;
} SourceLocation;

SourceManager *solid_source_manager_create(void);
void solid_source_manager_destroy(SourceManager *manager);

const Source *solid_source_manager_load_file(
    SourceManager *manager,
    const char *path
);

const Source *solid_source_manager_add_buffer(
    SourceManager *manager,
    const char *path,
    StringView content
);

const Source *solid_source_manager_find_file(
    const SourceManager *manager,
    const char *path
);

bool solid_source_get_location(
    const Source *source,
    size_t offset,
    SourceLocation *out
);

Span solid_span_make(size_t begin, size_t end);
Span solid_span_merge(Span lhs, Span rhs);

#endif
