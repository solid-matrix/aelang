#include "ir_internal.h"

#include <stdio.h>
#include <string.h>

bool ae_ir_has_embedded_archive(void) {
    return false;
}

bool ae_ir_has_embedded_lld(void) {
    return false;
}

static bool stub_in_list(const char *s, const char *const *list, size_t count) {
    for (size_t i = 0u; i < count; ++i) {
        if (strcmp(s, list[i]) == 0) return true;
    }
    return false;
}

static bool stub_has_feature_token(const char *features, const char *feature) {
    if (features == NULL || feature == NULL || feature[0] == '\0') return false;
    size_t flen = strlen(feature);
    const char *p = features;
    while (*p != '\0') {
        const char *comma = strchr(p, ',');
        size_t tok_len = comma != NULL ? (size_t)(comma - p) : strlen(p);
        if (tok_len == flen + 1u && p[0] == '+' && memcmp(p + 1, feature, flen) == 0) {
            return true;
        }
        if (comma == NULL) break;
        p = comma + 1;
    }
    return false;
}

bool ir_llvm_is_cpu_valid(const char *triple, const char *cpu) {
    if (triple == NULL || cpu == NULL || cpu[0] == '\0') return false;
    static const char *const kX86Cpus[] = {
        "generic", "i686", "pentium4", "core2",
        "x86-64", "x86-64-v2", "x86-64-v3", "x86-64-v4",
        "nehalem", "westmere", "sandybridge", "ivybridge", "haswell",
        "broadwell", "skylake", "skylake-avx512", "icelake-client",
        "icelake-server", "tigerlake", "alderlake", "sapphirerapids",
        "znver1", "znver2", "znver3", "znver4", "znver5",
    };
    static const char *const kArm64Cpus[] = {
        "generic",
        "apple-m1", "apple-m2", "apple-m3", "apple-m4",
        "neoverse-n1", "neoverse-n2", "neoverse-v1", "neoverse-v2",
        "cortex-a53", "cortex-a55", "cortex-a72", "cortex-a76",
        "cortex-a78", "cortex-x1", "cortex-x2",
    };
    if (strncmp(triple, "aarch64", 7) == 0 || strncmp(triple, "arm64", 5) == 0) {
        return stub_in_list(cpu, kArm64Cpus, sizeof(kArm64Cpus) / sizeof(kArm64Cpus[0]));
    }
    return stub_in_list(cpu, kX86Cpus, sizeof(kX86Cpus) / sizeof(kX86Cpus[0]));
}

bool ir_llvm_has_feature(const char *triple, const char *cpu, const char *features, const char *feature) {
    if (triple == NULL || feature == NULL || feature[0] == '\0') return false;
    if (stub_has_feature_token(features, feature)) return true;
    if (cpu == NULL || cpu[0] == '\0') return false;

    static const char *const kFmaCpus[] = {
        "x86-64-v3", "x86-64-v4",
        "haswell", "broadwell", "skylake", "skylake-avx512", "icelake-client",
        "icelake-server", "tigerlake", "alderlake", "sapphirerapids",
        "znver1", "znver2", "znver3", "znver4", "znver5",
    };
    static const char *const kSse41Cpus[] = {
        "x86-64-v2", "x86-64-v3", "x86-64-v4",
        "nehalem", "westmere", "sandybridge", "ivybridge", "haswell",
        "broadwell", "skylake", "skylake-avx512", "icelake-client",
        "icelake-server", "tigerlake", "alderlake", "sapphirerapids",
        "znver1", "znver2", "znver3", "znver4", "znver5",
    };

    if (strcmp(feature, "sse2") == 0) {
        return strncmp(triple, "x86_64", 6) == 0 || strcmp(cpu, "pentium4") == 0 || strcmp(cpu, "core2") == 0;
    }
    if (strcmp(feature, "fma") == 0) {
        return stub_in_list(cpu, kFmaCpus, sizeof(kFmaCpus) / sizeof(kFmaCpus[0]));
    }
    if (strcmp(feature, "sse4.1") == 0) {
        return stub_in_list(cpu, kSse41Cpus, sizeof(kSse41Cpus) / sizeof(kSse41Cpus[0]));
    }
    if (strcmp(feature, "ssse3") == 0) {
        return strcmp(cpu, "core2") == 0 ||
               stub_in_list(cpu, kSse41Cpus, sizeof(kSse41Cpus) / sizeof(kSse41Cpus[0]));
    }
    return false;
}

static uint64_t stub_apply_feature_tokens(uint64_t mask, const char *features, SemanticArch arch) {
    if (features == NULL || features[0] == '\0') return mask;
    const char *p = features;
    while (*p != '\0') {
        const char *comma = strchr(p, ',');
        size_t tok_len = comma != NULL ? (size_t)(comma - p) : strlen(p);
        if (tok_len > 1u && (p[0] == '+' || p[0] == '-')) {
            bool enable = (p[0] == '+');
            const char *name = p + 1;
            size_t nlen = tok_len - 1u;
            uint64_t bit = 0ull;
            if (arch == SEMANTIC_ARCH_X86 || arch == SEMANTIC_ARCH_X86_64) {
                if (nlen == 4u && memcmp(name, "sse2", 4u) == 0) bit = (uint64_t)SEMANTIC_FEATURE_SSE2;
                else if (nlen == 5u && memcmp(name, "ssse3", 5u) == 0) bit = (uint64_t)SEMANTIC_FEATURE_SSSE3;
                else if (nlen == 6u && memcmp(name, "sse4.1", 6u) == 0) bit = (uint64_t)SEMANTIC_FEATURE_SSE4_1;
                else if (nlen == 6u && memcmp(name, "sse4.2", 6u) == 0) bit = (uint64_t)SEMANTIC_FEATURE_SSE4_2;
                else if (nlen == 6u && memcmp(name, "popcnt", 6u) == 0) bit = (uint64_t)SEMANTIC_FEATURE_POPCNT;
                else if (nlen == 5u && memcmp(name, "lzcnt", 5u) == 0) bit = (uint64_t)SEMANTIC_FEATURE_LZCNT;
                else if (nlen == 3u && memcmp(name, "bmi", 3u) == 0) bit = (uint64_t)SEMANTIC_FEATURE_BMI1;
                else if (nlen == 4u && memcmp(name, "bmi2", 4u) == 0) bit = (uint64_t)SEMANTIC_FEATURE_BMI2;
                else if (nlen == 3u && memcmp(name, "avx", 3u) == 0) bit = (uint64_t)SEMANTIC_FEATURE_AVX;
                else if (nlen == 4u && memcmp(name, "avx2", 4u) == 0) bit = (uint64_t)SEMANTIC_FEATURE_AVX2;
                else if (nlen == 3u && memcmp(name, "fma", 3u) == 0) bit = (uint64_t)SEMANTIC_FEATURE_FMA;
                else if (nlen == 3u && memcmp(name, "aes", 3u) == 0) bit = (uint64_t)SEMANTIC_FEATURE_AES;
                else if (nlen == 6u && memcmp(name, "pclmul", 6u) == 0) bit = (uint64_t)SEMANTIC_FEATURE_PCLMULQDQ;
                else if (nlen == 7u && memcmp(name, "avx512f", 7u) == 0) bit = (uint64_t)SEMANTIC_FEATURE_AVX512F;
            } else if (arch == SEMANTIC_ARCH_AARCH64) {
                if (nlen == 3u && memcmp(name, "crc", 3u) == 0) bit = (uint64_t)SEMANTIC_FEATURE_CRC;
                else if (nlen == 3u && memcmp(name, "aes", 3u) == 0) {
                    bit = (uint64_t)SEMANTIC_FEATURE_AES | (uint64_t)SEMANTIC_FEATURE_PMULL;
                } else if (nlen == 4u && memcmp(name, "sha2", 4u) == 0) bit = (uint64_t)SEMANTIC_FEATURE_SHA2;
                else if (nlen == 7u && memcmp(name, "dotprod", 7u) == 0) bit = (uint64_t)SEMANTIC_FEATURE_DOTPROD;
            }
            if (bit != 0ull) {
                if (enable) mask |= bit;
                else mask &= ~bit;
            }
        }
        if (comma == NULL) break;
        p = comma + 1;
    }
    return mask;
}

uint64_t ir_llvm_query_feature_mask(
    const char *triple,
    const char *cpu,
    const char *features,
    SemanticArch arch
) {
    uint64_t mask = 0ull;
    if (arch == SEMANTIC_ARCH_AARCH64) {
        mask |= (uint64_t)SEMANTIC_FEATURE_NEON | (uint64_t)SEMANTIC_FEATURE_FMA;
        if (cpu != NULL) {
            static const char *const kArm64CrcOnly[] = {"cortex-a53", "cortex-a72"};
            static const char *const kArm64Modern[] = {
                "apple-m1", "apple-m2", "apple-m3", "apple-m4",
                "neoverse-n1", "neoverse-n2", "neoverse-v1", "neoverse-v2",
                "cortex-a55", "cortex-a76", "cortex-a78", "cortex-x1", "cortex-x2",
            };
            static const char *const kArm64Crypto[] = {
                "apple-m1", "apple-m2", "apple-m3", "apple-m4",
            };
            if (stub_in_list(cpu, kArm64CrcOnly, sizeof(kArm64CrcOnly) / sizeof(kArm64CrcOnly[0]))) {
                mask |= (uint64_t)SEMANTIC_FEATURE_CRC;
            }
            if (stub_in_list(cpu, kArm64Modern, sizeof(kArm64Modern) / sizeof(kArm64Modern[0]))) {
                mask |= (uint64_t)SEMANTIC_FEATURE_CRC | (uint64_t)SEMANTIC_FEATURE_DOTPROD;
            }
            if (stub_in_list(cpu, kArm64Crypto, sizeof(kArm64Crypto) / sizeof(kArm64Crypto[0]))) {
                mask |= (uint64_t)SEMANTIC_FEATURE_AES | (uint64_t)SEMANTIC_FEATURE_PMULL |
                        (uint64_t)SEMANTIC_FEATURE_SHA2;
            }
        }
        return stub_apply_feature_tokens(mask, features, arch);
    }

    if (arch == SEMANTIC_ARCH_X86 || arch == SEMANTIC_ARCH_X86_64) {
        const uint64_t v2 = (uint64_t)SEMANTIC_FEATURE_SSE2 | (uint64_t)SEMANTIC_FEATURE_SSSE3 |
                            (uint64_t)SEMANTIC_FEATURE_SSE4_1 | (uint64_t)SEMANTIC_FEATURE_SSE4_2 |
                            (uint64_t)SEMANTIC_FEATURE_POPCNT;
        const uint64_t v3 = v2 | (uint64_t)SEMANTIC_FEATURE_LZCNT | (uint64_t)SEMANTIC_FEATURE_BMI1 |
                            (uint64_t)SEMANTIC_FEATURE_BMI2 | (uint64_t)SEMANTIC_FEATURE_AVX |
                            (uint64_t)SEMANTIC_FEATURE_AVX2 | (uint64_t)SEMANTIC_FEATURE_FMA;
        const uint64_t crypto = (uint64_t)SEMANTIC_FEATURE_AES | (uint64_t)SEMANTIC_FEATURE_PCLMULQDQ;

        if (arch == SEMANTIC_ARCH_X86_64 || (triple != NULL && strncmp(triple, "x86_64", 6) == 0)) {
            mask |= (uint64_t)SEMANTIC_FEATURE_SSE2;
        }
        if (cpu != NULL) {
            static const char *const kV2Cpus[] = {"x86-64-v2", "nehalem"};
            static const char *const kWestmere[] = {"westmere"};
            static const char *const kAvxCpus[] = {"sandybridge", "ivybridge"};
            static const char *const kV3CryptoCpus[] = {
                "haswell", "broadwell", "skylake", "alderlake", "znver1", "znver2", "znver3",
            };
            static const char *const kV4CryptoCpus[] = {
                "skylake-avx512", "icelake-client", "icelake-server",
                "tigerlake", "sapphirerapids", "znver4", "znver5",
            };
            if (strcmp(cpu, "pentium4") == 0) {
                mask |= (uint64_t)SEMANTIC_FEATURE_SSE2;
            } else if (strcmp(cpu, "core2") == 0) {
                mask |= (uint64_t)SEMANTIC_FEATURE_SSE2 | (uint64_t)SEMANTIC_FEATURE_SSSE3;
            } else if (stub_in_list(cpu, kV2Cpus, sizeof(kV2Cpus) / sizeof(kV2Cpus[0]))) {
                mask |= v2;
            } else if (stub_in_list(cpu, kWestmere, sizeof(kWestmere) / sizeof(kWestmere[0]))) {
                mask |= v2 | crypto;
            } else if (stub_in_list(cpu, kAvxCpus, sizeof(kAvxCpus) / sizeof(kAvxCpus[0]))) {
                mask |= v2 | (uint64_t)SEMANTIC_FEATURE_AVX | crypto;
            } else if (strcmp(cpu, "x86-64-v3") == 0) {
                mask |= v3;
            } else if (stub_in_list(cpu, kV3CryptoCpus, sizeof(kV3CryptoCpus) / sizeof(kV3CryptoCpus[0]))) {
                mask |= v3 | crypto;
            } else if (strcmp(cpu, "x86-64-v4") == 0) {
                mask |= v3 | (uint64_t)SEMANTIC_FEATURE_AVX512F;
            } else if (stub_in_list(cpu, kV4CryptoCpus, sizeof(kV4CryptoCpus) / sizeof(kV4CryptoCpus[0]))) {
                mask |= v3 | crypto | (uint64_t)SEMANTIC_FEATURE_AVX512F;
            }
        }
        return stub_apply_feature_tokens(mask, features, arch);
    }

    return mask;
}

bool ae_ir_write_archive(
    IrArchiveKind kind,
    const char *out_path,
    const char *const *obj_paths,
    size_t obj_count,
    char *err_buf,
    size_t err_cap
) {
    (void)kind;
    (void)out_path;
    (void)obj_paths;
    (void)obj_count;
    if (err_buf != NULL && err_cap > 0u) {
        snprintf(err_buf, err_cap, "embedded archive writer is unavailable in dynamic LLVM builds");
    }
    return false;
}

bool ae_ir_create_coff_import_lib(
    IrCoffMachine machine,
    bool is_mingw,
    const char *def_path,
    const char *out_lib_path,
    char *err_buf,
    size_t err_cap
) {
    (void)machine;
    (void)is_mingw;
    (void)def_path;
    (void)out_lib_path;
    if (err_buf != NULL && err_cap > 0u) {
        snprintf(err_buf, err_cap, "embedded COFF import library generator is unavailable in dynamic LLVM builds");
    }
    return false;
}

bool ae_ir_lld_link(
    IrLldFlavor flavor,
    const char *const *argv,
    size_t argc,
    Arena *arena,
    char **out_output,
    size_t *out_output_len
) {
    (void)flavor;
    (void)argv;
    (void)argc;
    if (out_output != NULL) *out_output = NULL;
    if (out_output_len != NULL) *out_output_len = 0u;
    if (arena != NULL && out_output != NULL) {
        const char *msg = "embedded LLD is unavailable in dynamic LLVM builds";
        size_t len = strlen(msg);
        *out_output = ae_arena_strndup(arena, msg, len);
        if (out_output_len != NULL) *out_output_len = len;
    }
    return false;
}
