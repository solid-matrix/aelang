#include <ae/common/source.h>

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/stat.h>
#endif

#include <ae/common/memory.h>
#include <ae/common/vector.h>

AE_VECTOR_DEFINE_STATIC(SourcePtrVector, source_ptr_vector, Source *)

struct SourceManager {
    Arena *arena;
    SourcePtrVector sources;
};

static const Source *register_bytes(
    SourceManager *manager,
    const char *path,
    const uint8_t *raw_data,
    size_t raw_length
) {
    size_t path_len = strlen(path);
    if (path_len == SIZE_MAX) {
        errno = EOVERFLOW;
        return NULL;
    }

    size_t bom_skip = 0;
    if (raw_length >= 3 && raw_data[0] == 0xEF && raw_data[1] == 0xBB &&
        raw_data[2] == 0xBF) {
        bom_skip = 3;
    }
    size_t content_len = raw_length - bom_skip;
    const uint8_t *content_src = raw_data != NULL ? raw_data + bom_skip : NULL;

    if (content_len == SIZE_MAX) {
        errno = EOVERFLOW;
        return NULL;
    }

    size_t line_count = 1;
    for (size_t i = 0; i < content_len; ++i) {
        uint8_t b = content_src[i];
        if (b == '\r') {
            if (i + 1 < content_len && content_src[i + 1] == '\n') {
                ++i;
            }
            if (line_count == SIZE_MAX) {
                errno = EOVERFLOW;
                return NULL;
            }
            ++line_count;
        } else if (b == '\n') {
            if (line_count == SIZE_MAX) {
                errno = EOVERFLOW;
                return NULL;
            }
            ++line_count;
        }
    }
    if (line_count > SIZE_MAX / sizeof(size_t)) {
        errno = EOVERFLOW;
        return NULL;
    }

    char *path_copy = ae_arena_strndup(manager->arena, path, path_len);

    uint8_t *buf = (uint8_t *)ae_arena_malloc(manager->arena, content_len + 1);
    if (content_len > 0) {
        memcpy(buf, content_src, content_len);
    }
    buf[content_len] = 0;

    size_t *line_starts = (size_t *)ae_arena_mallocn(
        manager->arena, line_count, sizeof(size_t)
    );
    line_starts[0] = 0;
    size_t line_idx = 1;
    for (size_t i = 0; i < content_len; ++i) {
        uint8_t b = buf[i];
        if (b == '\r') {
            if (i + 1 < content_len && buf[i + 1] == '\n') {
                ++i;
            }
            line_starts[line_idx++] = i + 1;
        } else if (b == '\n') {
            line_starts[line_idx++] = i + 1;
        }
    }

    Source *source = (Source *)ae_arena_malloc(manager->arena, sizeof(Source));
    source->path = path_copy;
    source->virtual_path = NULL;
    source->content.data = buf;
    source->content.length = content_len;
    source->line_starts = line_starts;
    source->line_count = line_count;

    source_ptr_vector_push(&manager->sources, source);
    return source;
}

SourceManager *ae_source_manager_create(void) {
    Arena *arena = ae_arena_create();
    SourceManager *manager = (SourceManager *)ae_malloc(sizeof(SourceManager));
    manager->arena = arena;
    manager->sources = source_ptr_vector_make(arena);
    return manager;
}

void ae_source_manager_destroy(SourceManager *manager) {
    if (manager == NULL) {
        return;
    }
    ae_arena_destroy(manager->arena);
    ae_free(manager);
}

const Source *ae_source_manager_find_file(
    const SourceManager *manager,
    const char *path
) {
    int saved_errno = errno;
    if (manager == NULL || path == NULL || path[0] == '\0') {
        errno = saved_errno;
        return NULL;
    }
    for (size_t i = 0; i < manager->sources.count; ++i) {
        const Source *src = manager->sources.data[i];
        if (strcmp(src->path, path) == 0) {
            errno = saved_errno;
            return src;
        }
    }
    errno = saved_errno;
    return NULL;
}

void ae_source_set_virtual_path(
    SourceManager *manager,
    const Source *source,
    const char *virtual_path
) {
    if (manager == NULL || source == NULL) {
        return;
    }
    Source *mut_src = NULL;
    for (size_t i = 0; i < manager->sources.count; ++i) {
        if (manager->sources.data[i] == source) {
            mut_src = manager->sources.data[i];
            break;
        }
    }
    if (mut_src == NULL) {
        return;
    }
    if (virtual_path == NULL || virtual_path[0] == '\0') {
        mut_src->virtual_path = NULL;
        return;
    }
    size_t len = strlen(virtual_path);
    mut_src->virtual_path = ae_arena_strndup(manager->arena, virtual_path, len);
}

const char *ae_source_display_path(const Source *source) {
    if (source == NULL) {
        return NULL;
    }
    if (source->virtual_path != NULL && source->virtual_path[0] != '\0') {
        return source->virtual_path;
    }
    return source->path;
}

const Source *ae_source_manager_add_buffer(
    SourceManager *manager,
    const char *path,
    StringView content
) {
    if (manager == NULL || path == NULL || path[0] == '\0') {
        errno = EINVAL;
        return NULL;
    }
    if (content.length > 0 && content.data == NULL) {
        errno = EINVAL;
        return NULL;
    }
    if (ae_source_manager_find_file(manager, path) != NULL) {
        errno = EEXIST;
        return NULL;
    }
    return register_bytes(manager, path, content.data, content.length);
}

const Source *ae_source_manager_load_file(
    SourceManager *manager,
    const char *path
) {
    if (manager == NULL || path == NULL || path[0] == '\0') {
        errno = EINVAL;
        return NULL;
    }
    if (ae_source_manager_find_file(manager, path) != NULL) {
        errno = EEXIST;
        return NULL;
    }

#ifdef _WIN32
    {
        DWORD attrs = GetFileAttributesA(path);
        if (attrs != INVALID_FILE_ATTRIBUTES &&
            (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0) {
            errno = EISDIR;
            return NULL;
        }
    }
#else
    {
        struct stat st;
        if (stat(path, &st) == 0 && S_ISDIR(st.st_mode)) {
            errno = EISDIR;
            return NULL;
        }
    }
#endif

    errno = 0;
    FILE *fp = fopen(path, "rb");
    if (fp == NULL) {
        if (errno == 0) {
            errno = EIO;
        }
        return NULL;
    }

    uint8_t *temp = NULL;
    size_t length = 0;
    size_t capacity = 0;
    uint8_t chunk[4096];

    for (;;) {
        errno = 0;
        size_t n = fread(chunk, 1, sizeof(chunk), fp);
        if (n > 0) {
            if (n > SIZE_MAX - length) {
                ae_free(temp);
                (void)fclose(fp);
                errno = EOVERFLOW;
                return NULL;
            }
            size_t needed = length + n;
            if (needed > capacity) {
                size_t next_cap = capacity == 0 ? 4096 : capacity;
                while (next_cap < needed) {
                    if (next_cap > SIZE_MAX / 2) {
                        next_cap = needed;
                        break;
                    }
                    next_cap *= 2;
                }
                temp = (uint8_t *)ae_realloc(temp, next_cap);
                capacity = next_cap;
            }
            memcpy(temp + length, chunk, n);
            length = needed;
        }
        if (n < sizeof(chunk)) {
            if (ferror(fp)) {
                int read_errno = errno != 0 ? errno : EIO;
                ae_free(temp);
                (void)fclose(fp);
                errno = read_errno;
                return NULL;
            }
            break;
        }
    }

    errno = 0;
    if (fclose(fp) != 0) {
        int close_errno = errno != 0 ? errno : EIO;
        ae_free(temp);
        errno = close_errno;
        return NULL;
    }

    const Source *result = register_bytes(manager, path, temp, length);
    int reg_errno = errno;
    ae_free(temp);
    if (result == NULL) {
        errno = reg_errno;
    }
    return result;
}

bool ae_source_get_location(
    const Source *source,
    size_t offset,
    SourceLocation *out
) {
    if (source == NULL || out == NULL || source->content.data == NULL ||
        source->line_starts == NULL || source->line_count == 0) {
        abort();
    }
    if (offset > source->content.length) {
        return false;
    }

    size_t lo = 0;
    size_t hi = source->line_count;
    while (lo + 1 < hi) {
        size_t mid = lo + (hi - lo) / 2;
        if (source->line_starts[mid] <= offset) {
            lo = mid;
        } else {
            hi = mid;
        }
    }

    out->line = lo + 1;
    out->column = (offset - source->line_starts[lo]) + 1;
    return true;
}

Span ae_span_make(size_t begin, size_t end) {
    if (begin > end) {
        abort();
    }
    Span span = {begin, end};
    return span;
}

Span ae_span_merge(Span lhs, Span rhs) {
    if (lhs.begin > lhs.end || rhs.begin > rhs.end) {
        abort();
    }
    Span span = {
        .begin = lhs.begin < rhs.begin ? lhs.begin : rhs.begin,
        .end = lhs.end > rhs.end ? lhs.end : rhs.end,
    };
    return span;
}
