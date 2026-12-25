#ifndef SOLID_COMMON_VECTOR_H
#define SOLID_COMMON_VECTOR_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <solid/common/memory.h>

#define SOLID_VECTOR_DECLARE(Name, prefix, Type)                        \
    typedef struct Name {                                               \
        Arena *arena;                                                   \
        Type *data;                                                     \
        size_t count;                                                   \
        size_t capacity;                                                \
    } Name;                                                             \
                                                                        \
    Name prefix##_make(Arena *arena);                                   \
    void prefix##_reserve(Name *vector, size_t capacity);               \
    void prefix##_push(Name *vector, Type item);                        \
    Type prefix##_pop(Name *vector);                                    \
    void prefix##_append(Name *vector, Type const *data, size_t count); \
    void prefix##_clear(Name *vector);                                  \
    bool prefix##_is_empty(const Name *vector);                         \
    Type *prefix##_first(Name *vector);                                 \
    Type *prefix##_last(Name *vector);                                  \
    void prefix##_shrink_to_fit(Name *vector);                          \
    Name prefix##_clone(Arena *arena, const Name *vector)

#define SOLID_VECTOR_DEFINE_IMPL_(linkage, Name, prefix, Type)                \
    linkage Name prefix##_make(Arena *arena) {                                \
        if (arena == NULL) {                                                  \
            abort();                                                          \
        }                                                                     \
        Name vector = {arena, NULL, 0, 0};                                    \
        return vector;                                                        \
    }                                                                         \
                                                                              \
    linkage void prefix##_reserve(Name *vector, size_t capacity) {            \
        if (vector == NULL || vector->arena == NULL) {                        \
            abort();                                                          \
        }                                                                     \
        if (capacity <= vector->capacity) {                                   \
            return;                                                           \
        }                                                                     \
        Type *new_data = (Type *)solid_arena_reallocn(                        \
            vector->arena, vector->data, capacity, sizeof(Type)               \
        );                                                                    \
        vector->data = new_data;                                              \
        vector->capacity = capacity;                                          \
    }                                                                         \
                                                                              \
    linkage void prefix##_push(Name *vector, Type item) {                     \
        if (vector == NULL || vector->arena == NULL) {                        \
            abort();                                                          \
        }                                                                     \
        if (vector->count == SIZE_MAX) {                                      \
            abort();                                                          \
        }                                                                     \
        size_t needed = vector->count + 1;                                    \
        if (needed > vector->capacity) {                                      \
            size_t new_cap = vector->capacity == 0 ? 8 : vector->capacity;    \
            while (new_cap < needed) {                                        \
                if (new_cap > SIZE_MAX / 2) {                                 \
                    new_cap = needed;                                         \
                    break;                                                    \
                }                                                             \
                new_cap *= 2;                                                 \
            }                                                                 \
            prefix##_reserve(vector, new_cap);                                \
        }                                                                     \
        vector->data[vector->count] = item;                                   \
        vector->count += 1;                                                   \
    }                                                                         \
                                                                              \
    linkage Type prefix##_pop(Name *vector) {                                 \
        if (vector == NULL || vector->arena == NULL || vector->count == 0) {  \
            abort();                                                          \
        }                                                                     \
        vector->count -= 1;                                                   \
        return vector->data[vector->count];                                   \
    }                                                                         \
                                                                              \
    linkage void prefix##_append(Name *vector, Type const *data, size_t count) { \
        if (vector == NULL || vector->arena == NULL) {                        \
            abort();                                                          \
        }                                                                     \
        if (count == 0) {                                                     \
            return;                                                           \
        }                                                                     \
        if (data == NULL) {                                                   \
            abort();                                                          \
        }                                                                     \
        if (count > SIZE_MAX - vector->count) {                               \
            abort();                                                          \
        }                                                                     \
        size_t needed = vector->count + count;                                \
        if (needed > vector->capacity) {                                      \
            size_t new_cap = vector->capacity == 0 ? 8 : vector->capacity;    \
            while (new_cap < needed) {                                        \
                if (new_cap > SIZE_MAX / 2) {                                 \
                    new_cap = needed;                                         \
                    break;                                                    \
                }                                                             \
                new_cap *= 2;                                                 \
            }                                                                 \
            prefix##_reserve(vector, new_cap);                                \
        }                                                                     \
        memcpy(vector->data + vector->count, data, count * sizeof(Type));     \
        vector->count = needed;                                               \
    }                                                                         \
                                                                              \
    linkage void prefix##_clear(Name *vector) {                               \
        if (vector == NULL || vector->arena == NULL) {                        \
            abort();                                                          \
        }                                                                     \
        vector->count = 0;                                                    \
    }                                                                         \
                                                                              \
    linkage bool prefix##_is_empty(const Name *vector) {                      \
        if (vector == NULL || vector->arena == NULL) {                        \
            abort();                                                          \
        }                                                                     \
        return vector->count == 0;                                            \
    }                                                                         \
                                                                              \
    linkage Type *prefix##_first(Name *vector) {                              \
        if (vector == NULL || vector->arena == NULL) {                        \
            abort();                                                          \
        }                                                                     \
        if (vector->count == 0) {                                             \
            return NULL;                                                      \
        }                                                                     \
        return &vector->data[0];                                              \
    }                                                                         \
                                                                              \
    linkage Type *prefix##_last(Name *vector) {                               \
        if (vector == NULL || vector->arena == NULL) {                        \
            abort();                                                          \
        }                                                                     \
        if (vector->count == 0) {                                             \
            return NULL;                                                      \
        }                                                                     \
        return &vector->data[vector->count - 1];                              \
    }                                                                         \
                                                                              \
    linkage void prefix##_shrink_to_fit(Name *vector) {                       \
        if (vector == NULL || vector->arena == NULL) {                        \
            abort();                                                          \
        }                                                                     \
        if (vector->count == 0 || vector->capacity == vector->count) {        \
            return;                                                           \
        }                                                                     \
        Type *new_data = (Type *)solid_arena_reallocn(                        \
            vector->arena, vector->data, vector->count, sizeof(Type)          \
        );                                                                    \
        vector->data = new_data;                                              \
        vector->capacity = vector->count;                                     \
    }                                                                         \
                                                                              \
    linkage Name prefix##_clone(Arena *arena, const Name *vector) {           \
        if (arena == NULL || vector == NULL || vector->arena == NULL) {       \
            abort();                                                          \
        }                                                                     \
        if (vector->count == 0) {                                             \
            Name empty = {arena, NULL, 0, 0};                                 \
            return empty;                                                     \
        }                                                                     \
        Type *copy = (Type *)solid_arena_mallocn(                             \
            arena, vector->count, sizeof(Type)                                \
        );                                                                    \
        memcpy(copy, vector->data, vector->count * sizeof(Type));             \
        Name result = {arena, copy, vector->count, vector->count};            \
        return result;                                                        \
    }

#if defined(__GNUC__) || defined(__clang__)
#define SOLID_VECTOR_STATIC_LINKAGE_ __attribute__((unused)) static inline
#else
#define SOLID_VECTOR_STATIC_LINKAGE_ static inline
#endif

#define SOLID_VECTOR_DEFINE(Name, prefix, Type) \
    SOLID_VECTOR_DEFINE_IMPL_(, Name, prefix, Type)

#define SOLID_VECTOR_DEFINE_STATIC(Name, prefix, Type) \
    typedef struct Name {                              \
        Arena *arena;                                  \
        Type *data;                                    \
        size_t count;                                  \
        size_t capacity;                               \
    } Name;                                            \
    SOLID_VECTOR_DEFINE_IMPL_(SOLID_VECTOR_STATIC_LINKAGE_, Name, prefix, Type)

#endif
