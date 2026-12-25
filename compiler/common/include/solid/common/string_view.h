#ifndef SOLID_COMMON_STRING_VIEW_H
#define SOLID_COMMON_STRING_VIEW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct StringView {
    const uint8_t *data;
    size_t length;
} StringView;

#define SOLID_STRING_VIEW_LIT(literal) \
    ((StringView){ .data = (const uint8_t *)("" literal), .length = sizeof("" literal) - 1 })

StringView solid_string_view_from_cstr(const char *cstr);

bool solid_string_view_is_valid(StringView view);
bool solid_string_view_is_empty(StringView view);

bool solid_string_view_subview(
    StringView view,
    size_t offset,
    size_t length,
    StringView *out
);

bool solid_string_view_equal(StringView lhs, StringView rhs);
int solid_string_view_compare(StringView lhs, StringView rhs);

bool solid_string_view_starts_with(StringView view, StringView prefix);
bool solid_string_view_ends_with(StringView view, StringView suffix);

bool solid_string_view_find(
    StringView view,
    StringView needle,
    size_t *out_offset
);

#endif
