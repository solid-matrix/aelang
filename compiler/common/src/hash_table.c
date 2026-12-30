#include <ae/common/hash_table.h>

#include <stdlib.h>

static void hash_index_rehash(AeHashIndex *table, size_t new_cap) {
    if (table == NULL || table->arena == NULL || new_cap < 8u || (new_cap & (new_cap - 1u)) != 0u) {
        abort();
    }
    AeHashSlot *new_slots = (AeHashSlot *)ae_arena_mallocn(table->arena, new_cap, sizeof(AeHashSlot));
    for (size_t i = 0; i < new_cap; ++i) {
        new_slots[i].hash = 0;
        new_slots[i].value = AE_HASH_INDEX_EMPTY;
    }

    size_t mask = new_cap - 1u;
    size_t live = 0;
    if (table->slots != NULL && table->capacity > 0) {
        for (size_t i = 0; i < table->capacity; ++i) {
            uint32_t v = table->slots[i].value;
            if (v == AE_HASH_INDEX_EMPTY || v == AE_HASH_INDEX_TOMBSTONE) {
                continue;
            }
            uint64_t h = table->slots[i].hash;
            size_t idx = (size_t)h & mask;
            while (new_slots[idx].value != AE_HASH_INDEX_EMPTY) {
                idx = (idx + 1u) & mask;
            }
            new_slots[idx].hash = h;
            new_slots[idx].value = v;
            live += 1u;
        }
    }

    table->slots = new_slots;
    table->capacity = new_cap;
    table->count = live;
    table->used = live;
}

static void hash_index_ensure_space(AeHashIndex *table) {
    if (table->capacity == 0u) {
        hash_index_rehash(table, 8u);
        return;
    }
    /* Keep load factor (live + tombstones) strictly below ~70% */
    if ((table->used + 1u) * 10u < table->capacity * 7u) {
        return;
    }
    /* If tombstones dominate, compact in-place at the same capacity; otherwise double */
    if ((table->count + 1u) * 10u < table->capacity * 5u) {
        hash_index_rehash(table, table->capacity);
        return;
    }
    if (table->capacity > SIZE_MAX / 2u) {
        abort();
    }
    hash_index_rehash(table, table->capacity * 2u);
}

AeHashIndex ae_hash_index_make(Arena *arena) {
    if (arena == NULL) {
        abort();
    }
    AeHashIndex t = {arena, NULL, 0, 0, 0};
    return t;
}

void ae_hash_index_clear(AeHashIndex *table) {
    if (table == NULL || table->arena == NULL) {
        abort();
    }
    if (table->slots != NULL && table->capacity > 0u) {
        for (size_t i = 0; i < table->capacity; ++i) {
            table->slots[i].hash = 0;
            table->slots[i].value = AE_HASH_INDEX_EMPTY;
        }
    }
    table->count = 0;
    table->used = 0;
}

void ae_hash_index_reserve(AeHashIndex *table, size_t min_entries) {
    if (table == NULL || table->arena == NULL) {
        abort();
    }
    if (min_entries == 0u) {
        return;
    }
    size_t cap = table->capacity == 0u ? 8u : table->capacity;
    while (min_entries * 10u >= cap * 7u) {
        if (cap > SIZE_MAX / 2u) {
            abort();
        }
        cap *= 2u;
    }
    if (cap > table->capacity) {
        hash_index_rehash(table, cap);
    }
}

uint32_t ae_hash_index_find(
    const AeHashIndex *table,
    uint64_t hash,
    const void *key,
    AeHashIndexEqFn eq,
    const void *eq_ctx
) {
    if (table == NULL || eq == NULL) {
        abort();
    }
    if (table->count == 0u || table->capacity == 0u || table->slots == NULL) {
        return AE_HASH_INDEX_EMPTY;
    }
    size_t mask = table->capacity - 1u;
    size_t idx = (size_t)hash & mask;
    for (;;) {
        AeHashSlot s = table->slots[idx];
        if (s.value == AE_HASH_INDEX_EMPTY) {
            return AE_HASH_INDEX_EMPTY;
        }
        if (s.value != AE_HASH_INDEX_TOMBSTONE && s.hash == hash && eq(eq_ctx, s.value, key)) {
            return s.value;
        }
        idx = (idx + 1u) & mask;
    }
}

void ae_hash_index_insert_unique(AeHashIndex *table, uint64_t hash, uint32_t value) {
    if (table == NULL || table->arena == NULL ||
        value == AE_HASH_INDEX_EMPTY || value == AE_HASH_INDEX_TOMBSTONE) {
        abort();
    }
    hash_index_ensure_space(table);
    size_t mask = table->capacity - 1u;
    size_t idx = (size_t)hash & mask;
    for (;;) {
        uint32_t cur = table->slots[idx].value;
        if (cur == AE_HASH_INDEX_EMPTY || cur == AE_HASH_INDEX_TOMBSTONE) {
            table->slots[idx].hash = hash;
            table->slots[idx].value = value;
            table->count += 1u;
            if (cur == AE_HASH_INDEX_EMPTY) {
                table->used += 1u;
            }
            return;
        }
        idx = (idx + 1u) & mask;
    }
}

bool ae_hash_index_insert(
    AeHashIndex *table,
    uint64_t hash,
    const void *key,
    uint32_t new_value,
    AeHashIndexEqFn eq,
    const void *eq_ctx,
    uint32_t *out_existing
) {
    if (table == NULL || table->arena == NULL || eq == NULL ||
        new_value == AE_HASH_INDEX_EMPTY || new_value == AE_HASH_INDEX_TOMBSTONE) {
        abort();
    }
    hash_index_ensure_space(table);
    size_t mask = table->capacity - 1u;
    size_t idx = (size_t)hash & mask;
    size_t first_tomb = SIZE_MAX;
    for (;;) {
        AeHashSlot s = table->slots[idx];
        if (s.value == AE_HASH_INDEX_EMPTY) {
            size_t dst = (first_tomb != SIZE_MAX) ? first_tomb : idx;
            table->slots[dst].hash = hash;
            table->slots[dst].value = new_value;
            table->count += 1u;
            if (first_tomb == SIZE_MAX) {
                table->used += 1u;
            }
            return true;
        }
        if (s.value == AE_HASH_INDEX_TOMBSTONE) {
            if (first_tomb == SIZE_MAX) {
                first_tomb = idx;
            }
        } else if (s.hash == hash && eq(eq_ctx, s.value, key)) {
            if (out_existing != NULL) {
                *out_existing = s.value;
            }
            return false;
        }
        idx = (idx + 1u) & mask;
    }
}

bool ae_hash_index_remove(
    AeHashIndex *table,
    uint64_t hash,
    const void *key,
    AeHashIndexEqFn eq,
    const void *eq_ctx
) {
    if (table == NULL || eq == NULL) {
        abort();
    }
    if (table->count == 0u || table->capacity == 0u || table->slots == NULL) {
        return false;
    }
    size_t mask = table->capacity - 1u;
    size_t idx = (size_t)hash & mask;
    for (;;) {
        AeHashSlot s = table->slots[idx];
        if (s.value == AE_HASH_INDEX_EMPTY) {
            return false;
        }
        if (s.value != AE_HASH_INDEX_TOMBSTONE && s.hash == hash && eq(eq_ctx, s.value, key)) {
            table->slots[idx].value = AE_HASH_INDEX_TOMBSTONE;
            table->count -= 1u;
            return true;
        }
        idx = (idx + 1u) & mask;
    }
}
