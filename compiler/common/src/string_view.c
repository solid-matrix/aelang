#include <solid/common/string_view.h>

#include <stdlib.h>
#include <string.h>

static void require_valid_view(StringView view) {
    if (!solid_string_view_is_valid(view)) {
        abort();
    }
}

StringView solid_string_view_from_cstr(const char *cstr) {
    if (cstr == NULL) {
        abort();
    }
    StringView view = {
        .data = (const uint8_t *)cstr,
        .length = strlen(cstr),
    };
    return view;
}

bool solid_string_view_is_valid(StringView view) {
    return view.length == 0 || view.data != NULL;
}

bool solid_string_view_is_empty(StringView view) {
    require_valid_view(view);
    return view.length == 0;
}

bool solid_string_view_subview(
    StringView view,
    size_t offset,
    size_t length,
    StringView *out
) {
    require_valid_view(view);
    if (out == NULL) {
        abort();
    }
    if (offset > view.length || length > view.length - offset) {
        return false;
    }
    if (view.data == NULL) {
        out->data = NULL;
        out->length = 0;
    } else {
        out->data = view.data + offset;
        out->length = length;
    }
    return true;
}

bool solid_string_view_equal(StringView lhs, StringView rhs) {
    require_valid_view(lhs);
    require_valid_view(rhs);
    if (lhs.length != rhs.length) {
        return false;
    }
    if (lhs.length == 0) {
        return true;
    }
    return memcmp(lhs.data, rhs.data, lhs.length) == 0;
}

int solid_string_view_compare(StringView lhs, StringView rhs) {
    require_valid_view(lhs);
    require_valid_view(rhs);
    size_t min_len = lhs.length < rhs.length ? lhs.length : rhs.length;
    if (min_len > 0) {
        int cmp = memcmp(lhs.data, rhs.data, min_len);
        if (cmp != 0) {
            return cmp;
        }
    }
    if (lhs.length < rhs.length) {
        return -1;
    }
    if (lhs.length > rhs.length) {
        return 1;
    }
    return 0;
}

bool solid_string_view_starts_with(StringView view, StringView prefix) {
    require_valid_view(view);
    require_valid_view(prefix);
    if (prefix.length > view.length) {
        return false;
    }
    if (prefix.length == 0) {
        return true;
    }
    return memcmp(view.data, prefix.data, prefix.length) == 0;
}

bool solid_string_view_ends_with(StringView view, StringView suffix) {
    require_valid_view(view);
    require_valid_view(suffix);
    if (suffix.length > view.length) {
        return false;
    }
    if (suffix.length == 0) {
        return true;
    }
    return memcmp(
               view.data + (view.length - suffix.length),
               suffix.data,
               suffix.length
           ) == 0;
}

bool solid_string_view_find(
    StringView view,
    StringView needle,
    size_t *out_offset
) {
    require_valid_view(view);
    require_valid_view(needle);
    if (out_offset == NULL) {
        abort();
    }
    if (needle.length == 0) {
        *out_offset = 0;
        return true;
    }
    if (needle.length > view.length) {
        return false;
    }
    size_t last_start = view.length - needle.length;
    for (size_t i = 0; i <= last_start; ++i) {
        if (view.data[i] == needle.data[0] &&
            memcmp(view.data + i, needle.data, needle.length) == 0) {
            *out_offset = i;
            return true;
        }
    }
    return false;
}
