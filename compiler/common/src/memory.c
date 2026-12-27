#include <ae/common/memory.h>

#include <stdalign.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include <mimalloc.h>

#define AE_FUNDAMENTAL_ALIGN alignof(max_align_t)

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

void *ae_malloc(size_t size) {
    if (size == 0) {
        abort();
    }
    void *ptr = mi_malloc_aligned(size, AE_FUNDAMENTAL_ALIGN);
    if (ptr == NULL) {
        abort();
    }
    return ptr;
}

void *ae_calloc(size_t count, size_t size) {
    (void)checked_mul(count, size);
    void *ptr = mi_calloc_aligned(count, size, AE_FUNDAMENTAL_ALIGN);
    if (ptr == NULL) {
        abort();
    }
    return ptr;
}

void *ae_realloc(void *ptr, size_t size) {
    if (size == 0) {
        abort();
    }
    void *next = mi_realloc_aligned(ptr, size, AE_FUNDAMENTAL_ALIGN);
    if (next == NULL) {
        abort();
    }
    return next;
}

void *ae_mallocn(size_t count, size_t size) {
    size_t total = checked_mul(count, size);
    return ae_malloc(total);
}

void *ae_reallocn(void *ptr, size_t count, size_t size) {
    size_t total = checked_mul(count, size);
    return ae_realloc(ptr, total);
}

void ae_free(void *ptr) {
    if (ptr == NULL) {
        return;
    }
    mi_free(ptr);
}

Arena *ae_arena_create(void) {
    Arena *arena = (Arena *)ae_malloc(sizeof(Arena));
    mi_heap_t *heap = mi_heap_new();
    if (heap == NULL) {
        ae_free(arena);
        abort();
    }
    arena->heap = heap;
    return arena;
}

void ae_arena_destroy(Arena *arena) {
    if (arena == NULL) {
        return;
    }
    mi_heap_destroy(arena->heap);
    ae_free(arena);
}

void *ae_arena_malloc(Arena *arena, size_t size) {
    if (arena == NULL || size == 0) {
        abort();
    }
    void *ptr = mi_heap_malloc_aligned(arena->heap, size, AE_FUNDAMENTAL_ALIGN);
    if (ptr == NULL) {
        abort();
    }
    return ptr;
}

void *ae_arena_calloc(Arena *arena, size_t count, size_t size) {
    if (arena == NULL) {
        abort();
    }
    (void)checked_mul(count, size);
    void *ptr = mi_heap_calloc_aligned(arena->heap, count, size, AE_FUNDAMENTAL_ALIGN);
    if (ptr == NULL) {
        abort();
    }
    return ptr;
}

void *ae_arena_realloc(Arena *arena, void *ptr, size_t new_size) {
    if (arena == NULL || new_size == 0) {
        abort();
    }
    void *next = mi_heap_realloc_aligned(arena->heap, ptr, new_size, AE_FUNDAMENTAL_ALIGN);
    if (next == NULL) {
        abort();
    }
    return next;
}

void *ae_arena_mallocn(Arena *arena, size_t count, size_t size) {
    if (arena == NULL) {
        abort();
    }
    size_t total = checked_mul(count, size);
    return ae_arena_malloc(arena, total);
}

void *ae_arena_reallocn(Arena *arena, void *ptr, size_t count, size_t size) {
    if (arena == NULL) {
        abort();
    }
    size_t total = checked_mul(count, size);
    return ae_arena_realloc(arena, ptr, total);
}

void *ae_arena_memdup(Arena *arena, const void *src, size_t size) {
    if (arena == NULL || src == NULL || size == 0) {
        abort();
    }
    void *copy = ae_arena_malloc(arena, size);
    memcpy(copy, src, size);
    return copy;
}

char *ae_arena_strndup(Arena *arena, const char *src, size_t length) {
    if (arena == NULL || length == SIZE_MAX) {
        abort();
    }
    if (length > 0 && src == NULL) {
        abort();
    }
    char *copy = (char *)ae_arena_malloc(arena, length + 1);
    if (length > 0) {
        memcpy(copy, src, length);
    }
    copy[length] = '\0';
    return copy;
}
