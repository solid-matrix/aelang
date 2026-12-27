#ifndef AE_COMMON_STRING_VIEW_H
#define AE_COMMON_STRING_VIEW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct StringView {
    const uint8_t *data;
    size_t length;
} StringView;

#define AE_STRING_VIEW_LIT(literal) \
    ((StringView){ .data = (const uint8_t *)("" literal), .length = sizeof("" literal) - 1 })

StringView ae_string_view_from_cstr(const char *cstr);

bool ae_string_view_is_valid(StringView view);
bool ae_string_view_is_empty(StringView view);

bool ae_string_view_subview(
    StringView view,
    size_t offset,
    size_t length,
    StringView *out
);

bool ae_string_view_equal(StringView lhs, StringView rhs);
int ae_string_view_compare(StringView lhs, StringView rhs);

bool ae_string_view_starts_with(StringView view, StringView prefix);
bool ae_string_view_ends_with(StringView view, StringView suffix);

bool ae_string_view_find(
    StringView view,
    StringView needle,
    size_t *out_offset
);

#endif
