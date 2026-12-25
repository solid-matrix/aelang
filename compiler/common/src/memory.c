#include <solid/common/memory.h>

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <mimalloc.h>

struct Arena {
    mi_heap_t *heap;
};

static size_t checked_mul(size_t count, size_t size) {
    if (count == 0 || size == 0) {
        abort();
    }
    if (count > SIZE_MAX / size) {
        abort();
    }
    return count * size;
}

void *solid_malloc(size_t size) {
    if (size == 0) {
        abort();
    }
    void *ptr = mi_malloc(size);
    if (ptr == NULL) {
        abort();
    }
    return ptr;
}

void *solid_calloc(size_t count, size_t size) {
    (void)checked_mul(count, size);
    void *ptr = mi_calloc(count, size);
    if (ptr == NULL) {
        abort();
    }
    return ptr;
}

void *solid_realloc(void *ptr, size_t size) {
    if (size == 0) {
        abort();
    }
    void *next = mi_realloc(ptr, size);
    if (next == NULL) {
        abort();
    }
    return next;
}

void *solid_mallocn(size_t count, size_t size) {
    size_t total = checked_mul(count, size);
    return solid_malloc(total);
}

void *solid_reallocn(void *ptr, size_t count, size_t size) {
    size_t total = checked_mul(count, size);
    return solid_realloc(ptr, total);
}

void solid_free(void *ptr) {
    if (ptr == NULL) {
        return;
    }
    mi_free(ptr);
}

Arena *solid_arena_create(void) {
    Arena *arena = (Arena *)solid_malloc(sizeof(Arena));
    mi_heap_t *heap = mi_heap_new();
    if (heap == NULL) {
        solid_free(arena);
        abort();
    }
    arena->heap = heap;
    return arena;
}

void solid_arena_destroy(Arena *arena) {
    if (arena == NULL) {
        return;
    }
    mi_heap_destroy(arena->heap);
    solid_free(arena);
}

void *solid_arena_malloc(Arena *arena, size_t size) {
    if (arena == NULL || size == 0) {
        abort();
    }
    void *ptr = mi_heap_malloc(arena->heap, size);
    if (ptr == NULL) {
        abort();
    }
    return ptr;
}

void *solid_arena_calloc(Arena *arena, size_t count, size_t size) {
    if (arena == NULL) {
        abort();
    }
    (void)checked_mul(count, size);
    void *ptr = mi_heap_calloc(arena->heap, count, size);
    if (ptr == NULL) {
        abort();
    }
    return ptr;
}

void *solid_arena_realloc(Arena *arena, void *ptr, size_t new_size) {
    if (arena == NULL || new_size == 0) {
        abort();
    }
    void *next = mi_heap_realloc(arena->heap, ptr, new_size);
    if (next == NULL) {
        abort();
    }
    return next;
}

void *solid_arena_mallocn(Arena *arena, size_t count, size_t size) {
    if (arena == NULL) {
        abort();
    }
    size_t total = checked_mul(count, size);
    return solid_arena_malloc(arena, total);
}

void *solid_arena_reallocn(Arena *arena, void *ptr, size_t count, size_t size) {
    if (arena == NULL) {
        abort();
    }
    size_t total = checked_mul(count, size);
    return solid_arena_realloc(arena, ptr, total);
}

void *solid_arena_memdup(Arena *arena, const void *src, size_t size) {
    if (arena == NULL || src == NULL || size == 0) {
        abort();
    }
    void *copy = solid_arena_malloc(arena, size);
    memcpy(copy, src, size);
    return copy;
}

char *solid_arena_strndup(Arena *arena, const char *src, size_t length) {
    if (arena == NULL || length == SIZE_MAX) {
        abort();
    }
    if (length > 0 && src == NULL) {
        abort();
    }
    char *copy = (char *)solid_arena_malloc(arena, length + 1);
    if (length > 0) {
        memcpy(copy, src, length);
    }
    copy[length] = '\0';
    return copy;
}
