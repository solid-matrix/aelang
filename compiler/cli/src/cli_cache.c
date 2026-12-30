#include "cli_internal.h"

#include <stdio.h>
#include <string.h>

/* Standard FIPS 180-4 SHA-256 for collision-free project-local build cache fingerprints. */
static const uint32_t kSha256K[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static inline uint32_t sha_rotr(uint32_t x, unsigned n) {
    return (x >> n) | (x << (32u - n));
}

static void sha256_transform(uint32_t state[8], const uint8_t block[64]) {
    uint32_t w[64];
    for (unsigned i = 0u; i < 16u; ++i) {
        w[i] = ((uint32_t)block[i * 4u + 0u] << 24) |
               ((uint32_t)block[i * 4u + 1u] << 16) |
               ((uint32_t)block[i * 4u + 2u] << 8) |
               ((uint32_t)block[i * 4u + 3u]);
    }
    for (unsigned i = 16u; i < 64u; ++i) {
        uint32_t s0 = sha_rotr(w[i - 15u], 7u) ^ sha_rotr(w[i - 15u], 18u) ^ (w[i - 15u] >> 3u);
        uint32_t s1 = sha_rotr(w[i - 2u], 17u) ^ sha_rotr(w[i - 2u], 19u) ^ (w[i - 2u] >> 10u);
        w[i] = w[i - 16u] + s0 + w[i - 7u] + s1;
    }

    uint32_t a = state[0];
    uint32_t b = state[1];
    uint32_t c = state[2];
    uint32_t d = state[3];
    uint32_t e = state[4];
    uint32_t f = state[5];
    uint32_t g = state[6];
    uint32_t h = state[7];

    for (unsigned i = 0u; i < 64u; ++i) {
        uint32_t S1 = sha_rotr(e, 6u) ^ sha_rotr(e, 11u) ^ sha_rotr(e, 25u);
        uint32_t ch = (e & f) ^ ((~e) & g);
        uint32_t t1 = h + S1 + ch + kSha256K[i] + w[i];
        uint32_t S0 = sha_rotr(a, 2u) ^ sha_rotr(a, 13u) ^ sha_rotr(a, 22u);
        uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
        uint32_t t2 = S0 + maj;

        h = g;
        g = f;
        f = e;
        e = d + t1;
        d = c;
        c = b;
        b = a;
        a = t1 + t2;
    }

    state[0] += a;
    state[1] += b;
    state[2] += c;
    state[3] += d;
    state[4] += e;
    state[5] += f;
    state[6] += g;
    state[7] += h;
}

void cli_sha256_init(CliSha256 *ctx) {
    ctx->state[0] = 0x6a09e667u;
    ctx->state[1] = 0xbb67ae85u;
    ctx->state[2] = 0x3c6ef372u;
    ctx->state[3] = 0xa54ff53au;
    ctx->state[4] = 0x510e527fu;
    ctx->state[5] = 0x9b05688cu;
    ctx->state[6] = 0x1f83d9abu;
    ctx->state[7] = 0x5be0cd19u;
    ctx->total_len = 0u;
    ctx->buf_len = 0u;
}

void cli_sha256_update(CliSha256 *ctx, const void *data, size_t len) {
    if (data == NULL || len == 0u) return;
    const uint8_t *p = (const uint8_t *)data;
    ctx->total_len += (uint64_t)len;

    if (ctx->buf_len > 0u) {
        size_t need = 64u - ctx->buf_len;
        size_t take = (len < need) ? len : need;
        memcpy(ctx->buf + ctx->buf_len, p, take);
        ctx->buf_len += take;
        p += take;
        len -= take;
        if (ctx->buf_len == 64u) {
            sha256_transform(ctx->state, ctx->buf);
            ctx->buf_len = 0u;
        }
    }

    while (len >= 64u) {
        sha256_transform(ctx->state, p);
        p += 64u;
        len -= 64u;
    }

    if (len > 0u) {
        memcpy(ctx->buf, p, len);
        ctx->buf_len = len;
    }
}

void cli_sha256_update_u32(CliSha256 *ctx, uint32_t v) {
    uint8_t le[4] = {
        (uint8_t)(v & 0xFFu),
        (uint8_t)((v >> 8) & 0xFFu),
        (uint8_t)((v >> 16) & 0xFFu),
        (uint8_t)((v >> 24) & 0xFFu),
    };
    cli_sha256_update(ctx, le, sizeof(le));
}

void cli_sha256_update_u64(CliSha256 *ctx, uint64_t v) {
    uint8_t le[8];
    for (unsigned i = 0u; i < 8u; ++i) {
        le[i] = (uint8_t)((v >> (i * 8u)) & 0xFFu);
    }
    cli_sha256_update(ctx, le, sizeof(le));
}

void cli_sha256_update_cstr(CliSha256 *ctx, const char *s) {
    if (s == NULL) {
        cli_sha256_update_u64(ctx, UINT64_MAX);
        return;
    }
    size_t len = strlen(s);
    cli_sha256_update_u64(ctx, (uint64_t)len);
    if (len > 0u) {
        cli_sha256_update(ctx, s, len);
    }
}

void cli_sha256_update_sv(CliSha256 *ctx, StringView sv) {
    cli_sha256_update_u64(ctx, (uint64_t)sv.length);
    if (sv.data != NULL && sv.length > 0u) {
        cli_sha256_update(ctx, sv.data, sv.length);
    }
}

void cli_sha256_final_hex(CliSha256 *ctx, char out_hex[65]) {
    uint64_t bit_len = ctx->total_len * 8u;
    uint8_t pad = 0x80u;
    cli_sha256_update(ctx, &pad, 1u);

    uint8_t zero[64];
    memset(zero, 0, sizeof(zero));
    if (ctx->buf_len > 56u) {
        cli_sha256_update(ctx, zero, 64u - ctx->buf_len);
    }
    if (ctx->buf_len < 56u) {
        cli_sha256_update(ctx, zero, 56u - ctx->buf_len);
    }

    uint8_t len_be[8];
    for (unsigned i = 0u; i < 8u; ++i) {
        len_be[i] = (uint8_t)((bit_len >> ((7u - i) * 8u)) & 0xFFu);
    }
    cli_sha256_update(ctx, len_be, sizeof(len_be));

    static const char kHex[] = "0123456789abcdef";
    for (unsigned i = 0u; i < 8u; ++i) {
        uint32_t w = ctx->state[i];
        out_hex[i * 8u + 0u] = kHex[(w >> 28) & 0xFu];
        out_hex[i * 8u + 1u] = kHex[(w >> 24) & 0xFu];
        out_hex[i * 8u + 2u] = kHex[(w >> 20) & 0xFu];
        out_hex[i * 8u + 3u] = kHex[(w >> 16) & 0xFu];
        out_hex[i * 8u + 4u] = kHex[(w >> 12) & 0xFu];
        out_hex[i * 8u + 5u] = kHex[(w >> 8) & 0xFu];
        out_hex[i * 8u + 6u] = kHex[(w >> 4) & 0xFu];
        out_hex[i * 8u + 7u] = kHex[w & 0xFu];
    }
    out_hex[64] = '\0';
}

bool cli_cache_read_stamp_pair(
    Arena *arena,
    const char *stamp_path,
    char out_line1[65],
    char out_line2[65]
) {
    out_line1[0] = '\0';
    if (out_line2 != NULL) out_line2[0] = '\0';
    size_t len = 0u;
    uint8_t *raw = cli_read_file_bytes(arena, stamp_path, &len);
    if (raw == NULL || len < 64u) return false;

    const char *s = (const char *)raw;
    const char *nl1 = (const char *)memchr(s, '\n', len);
    size_t l1 = (nl1 != NULL) ? (size_t)(nl1 - s) : len;
    if (l1 > 0u && s[l1 - 1u] == '\r') --l1;
    if (l1 != 64u) return false;
    memcpy(out_line1, s, 64u);
    out_line1[64] = '\0';

    if (out_line2 != NULL && nl1 != NULL) {
        size_t off2 = (size_t)(nl1 - s) + 1u;
        if (off2 < len) {
            size_t rem = len - off2;
            const char *nl2 = (const char *)memchr(s + off2, '\n', rem);
            size_t l2 = (nl2 != NULL) ? (size_t)(nl2 - (s + off2)) : rem;
            if (l2 > 0u && s[off2 + l2 - 1u] == '\r') --l2;
            if (l2 == 64u) {
                memcpy(out_line2, s + off2, 64u);
                out_line2[64] = '\0';
            }
        }
    }
    return true;
}

bool cli_cache_write_stamp_pair(
    const char *stamp_path,
    const char line1[65],
    const char *line2
) {
    char buf[160];
    int n = 0;
    if (line2 != NULL && line2[0] != '\0') {
        n = snprintf(buf, sizeof(buf), "%s\n%s\n", line1, line2);
    } else {
        n = snprintf(buf, sizeof(buf), "%s\n", line1);
    }
    if (n <= 0) return false;
    return cli_write_file_bytes(stamp_path, (const uint8_t *)buf, (size_t)n);
}
