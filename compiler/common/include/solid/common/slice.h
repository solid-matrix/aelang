#ifndef SOLID_COMMON_SLICE_H
#define SOLID_COMMON_SLICE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

#include <solid/common/memory.h>

#define SOLID_SLICE_DECLARE(Name, prefix, Type)                    \
    typedef struct Name {                                          \
        Type const *data;                                          \
        size_t count;                                              \
    } Name;                                                        \
                                                                   \
    Name prefix##_make(Type const *data, size_t count);            \
    Name prefix##_subslice(Name slice, size_t begin, size_t end);  \
    bool prefix##_is_empty(Name slice);                            \
    Type const *prefix##_first(Name slice);                        \
    Type const *prefix##_last(Name slice);                         \
    Name prefix##_clone(Arena *arena, Name slice)

#define SOLID_SLICE_DEFINE_IMPL_(linkage, Name, prefix, Type)              \
    linkage Name prefix##_make(Type const *data, size_t count) {           \
        if (count == 0) {                                                  \
            Name empty = {NULL, 0};                                        \
            return empty;                                                  \
        }                                                                  \
        if (data == NULL) {                                                \
            abort();                                                       \
        }                                                                  \
        Name result = {data, count};                                       \
        return result;                                                     \
    }                                                                      \
                                                                           \
    linkage Name prefix##_subslice(Name slice, size_t begin, size_t end) { \
        if (begin > end || end > slice.count) {                            \
            abort();                                                       \
        }                                                                  \
        if (begin == end) {                                                \
            if (slice.count > 0 && slice.data == NULL) {                   \
                abort();                                                   \
            }                                                              \
            Name empty = {NULL, 0};                                        \
            return empty;                                                  \
        }                                                                  \
        if (slice.data == NULL) {                                          \
            abort();                                                       \
        }                                                                  \
        Name result = {slice.data + begin, end - begin};                   \
        return result;                                                     \
    }                                                                      \
                                                                           \
    linkage bool prefix##_is_empty(Name slice) {                           \
        return slice.count == 0;                                           \
    }                                                                      \
                                                                           \
    linkage Type const *prefix##_first(Name slice) {                       \
        if (slice.count == 0) {                                            \
            return NULL;                                                   \
        }                                                                  \
        if (slice.data == NULL) {                                          \
            abort();                                                       \
        }                                                                  \
        return &slice.data[0];                                             \
    }                                                                      \
                                                                           \
    linkage Type const *prefix##_last(Name slice) {                        \
        if (slice.count == 0) {                                            \
            return NULL;                                                   \
        }                                                                  \
        if (slice.data == NULL) {                                          \
            abort();                                                       \
        }                                                                  \
        return &slice.data[slice.count - 1];                               \
    }                                                                      \
                                                                           \
    linkage Name prefix##_clone(Arena *arena, Name slice) {                \
        if (arena == NULL) {                                               \
            abort();                                                       \
        }                                                                  \
        if (slice.count == 0) {                                            \
            Name empty = {NULL, 0};                                        \
            return empty;                                                  \
        }                                                                  \
        if (slice.data == NULL) {                                          \
            abort();                                                       \
        }                                                                  \
        Type *copy = (Type *)solid_arena_mallocn(                          \
            arena, slice.count, sizeof(Type)                               \
        );                                                                 \
        memcpy(copy, slice.data, slice.count * sizeof(Type));              \
        Name result = {copy, slice.count};                                 \
        return result;                                                     \
    }

#if defined(__GNUC__) || defined(__clang__)
#define SOLID_SLICE_STATIC_LINKAGE_ __attribute__((unused)) static inline
#else
#define SOLID_SLICE_STATIC_LINKAGE_ static inline
#endif

#define SOLID_SLICE_DEFINE(Name, prefix, Type) \
    SOLID_SLICE_DEFINE_IMPL_(, Name, prefix, Type)

#define SOLID_SLICE_DEFINE_STATIC(Name, prefix, Type) \
    typedef struct Name {                             \
        Type const *data;                             \
        size_t count;                                 \
    } Name;                                           \
    SOLID_SLICE_DEFINE_IMPL_(SOLID_SLICE_STATIC_LINKAGE_, Name, prefix, Type)

#endif
