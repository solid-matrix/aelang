#ifndef AE_COMMON_HASH_TABLE_H
#define AE_COMMON_HASH_TABLE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <ae/common/memory.h>
#include <ae/common/string_view.h>

/* Deterministic FNV-1a 64-bit hash helpers (zero random seed).
 * Used strictly for index lookup acceleration; callers always iterate their
 * original dense arrays so compiler output remains 100% bit-deterministic. */
#define AE_FNV1A_64_OFFSET UINT64_C(14695981039346656037)
#define AE_FNV1A_64_PRIME  UINT64_C(1099511628211)

static inline uint64_t ae_hash_bytes(uint64_t h, const void *data, size_t len) {
    const uint8_t *p = (const uint8_t *)data;
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)p[i];
        h *= AE_FNV1A_64_PRIME;
    }
    return h;
}

static inline uint64_t ae_hash_u32(uint64_t h, uint32_t v) {
    h ^= (uint64_t)(v & 0xFFu);
    h *= AE_FNV1A_64_PRIME;
    h ^= (uint64_t)((v >> 8) & 0xFFu);
    h *= AE_FNV1A_64_PRIME;
    h ^= (uint64_t)((v >> 16) & 0xFFu);
    h *= AE_FNV1A_64_PRIME;
    h ^= (uint64_t)((v >> 24) & 0xFFu);
    h *= AE_FNV1A_64_PRIME;
    return h;
}

static inline uint64_t ae_hash_u64(uint64_t h, uint64_t v) {
    h = ae_hash_u32(h, (uint32_t)(v & 0xFFFFFFFFu));
    return ae_hash_u32(h, (uint32_t)(v >> 32));
}

static inline uint64_t ae_hash_ptr(uint64_t h, const void *p) {
    return ae_hash_u64(h, (uint64_t)(uintptr_t)p);
}

static inline uint64_t ae_hash_sv(StringView sv) {
    uint64_t h = AE_FNV1A_64_OFFSET;
    if (sv.data != NULL && sv.length > 0) {
        h = ae_hash_bytes(h, sv.data, sv.length);
    }
    return h;
}

#define AE_HASH_INDEX_EMPTY     UINT32_MAX
#define AE_HASH_INDEX_TOMBSTONE (UINT32_MAX - 1u)

typedef struct AeHashSlot {
    uint64_t hash;
    uint32_t value;
} AeHashSlot;

/* Arena-backed open-addressing index table mapping arbitrary keys (compared via callback
 * against caller's dense vector) to dense uint32_t indices. Stores full 64-bit hashes so
 * rehashing needs zero callbacks and probes reject mismatches before dereferencing keys. */
typedef struct AeHashIndex {
    Arena *arena;
    AeHashSlot *slots;
    size_t capacity; /* 0 or power of two >= 8 */
    size_t count;    /* Live entries */
    size_t used;     /* Live entries + tombstones */
} AeHashIndex;

typedef bool (*AeHashIndexEqFn)(const void *ctx, uint32_t existing_value, const void *key);

AeHashIndex ae_hash_index_make(Arena *arena);
void ae_hash_index_clear(AeHashIndex *table);
void ae_hash_index_reserve(AeHashIndex *table, size_t min_entries);

uint32_t ae_hash_index_find(
    const AeHashIndex *table,
    uint64_t hash,
    const void *key,
    AeHashIndexEqFn eq,
    const void *eq_ctx
);

/* Fast insert when caller has already checked that key is absent.
 * Aborts if value is AE_HASH_INDEX_EMPTY or AE_HASH_INDEX_TOMBSTONE. */
void ae_hash_index_insert_unique(AeHashIndex *table, uint64_t hash, uint32_t value);

/* Inserts new_value if no equal key exists (returns true); otherwise leaves table unchanged,
 * writes the existing value to *out_existing (if non-NULL), and returns false. */
bool ae_hash_index_insert(
    AeHashIndex *table,
    uint64_t hash,
    const void *key,
    uint32_t new_value,
    AeHashIndexEqFn eq,
    const void *eq_ctx,
    uint32_t *out_existing
);

/* Removes matching entry (marks TOMBSTONE). Returns true if found and removed. */
bool ae_hash_index_remove(
    AeHashIndex *table,
    uint64_t hash,
    const void *key,
    AeHashIndexEqFn eq,
    const void *eq_ctx
);

#endif
