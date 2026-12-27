#ifndef AE_COMMON_MEMORY_H
#define AE_COMMON_MEMORY_H

#include <stddef.h>

typedef struct Arena Arena;

void *ae_malloc(size_t size);
void *ae_calloc(size_t count, size_t size);
void *ae_realloc(void *ptr, size_t size);
void *ae_mallocn(size_t count, size_t size);
void *ae_reallocn(void *ptr, size_t count, size_t size);
void ae_free(void *ptr);

Arena *ae_arena_create(void);
void ae_arena_destroy(Arena *arena);
void *ae_arena_malloc(Arena *arena, size_t size);
void *ae_arena_calloc(Arena *arena, size_t count, size_t size);
void *ae_arena_realloc(Arena *arena, void *ptr, size_t new_size);
void *ae_arena_mallocn(Arena *arena, size_t count, size_t size);
void *ae_arena_reallocn(Arena *arena, void *ptr, size_t count, size_t size);

void *ae_arena_memdup(Arena *arena, const void *src, size_t size);
char *ae_arena_strndup(Arena *arena, const char *src, size_t length);

#endif
