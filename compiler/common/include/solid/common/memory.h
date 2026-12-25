#ifndef SOLID_COMMON_MEMORY_H
#define SOLID_COMMON_MEMORY_H

#include <stddef.h>

typedef struct Arena Arena;

void *solid_malloc(size_t size);
void *solid_calloc(size_t count, size_t size);
void *solid_realloc(void *ptr, size_t size);
void *solid_mallocn(size_t count, size_t size);
void *solid_reallocn(void *ptr, size_t count, size_t size);
void solid_free(void *ptr);

Arena *solid_arena_create(void);
void solid_arena_destroy(Arena *arena);
void *solid_arena_malloc(Arena *arena, size_t size);
void *solid_arena_calloc(Arena *arena, size_t count, size_t size);
void *solid_arena_realloc(Arena *arena, void *ptr, size_t new_size);
void *solid_arena_mallocn(Arena *arena, size_t count, size_t size);
void *solid_arena_reallocn(Arena *arena, void *ptr, size_t count, size_t size);

void *solid_arena_memdup(Arena *arena, const void *src, size_t size);
char *solid_arena_strndup(Arena *arena, const char *src, size_t length);

#endif
