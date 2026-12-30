#include "sema_internal.h"

#include <stdlib.h>

bool sema_resolve_target_layout(SemanticTarget target, SemanticTargetLayout *out_layout) {
    SemanticTargetLayout l;
    l.target = target;
    l.endianness = SEMANTIC_ENDIAN_LITTLE;
    l.align_i16 = 2;
    l.align_i32 = 4;
    l.align_f32 = 4;
    l.max_atomic_size = 8;

    switch (target.os) {
    case SEMANTIC_OS_LINUX:
        if (target.abi != SEMANTIC_ABI_GNU && target.abi != SEMANTIC_ABI_MUSL) {
            return false;
        }
        l.max_align = (uint64_t)1u << 29;
        switch (target.arch) {
        case SEMANTIC_ARCH_X86:
            l.pointer_size = 4;
            l.pointer_align = 4;
            l.align_i64 = 4;
            l.align_f64 = 4;
            l.max_type_size = (uint64_t)INT32_MAX;
            break;
        case SEMANTIC_ARCH_X86_64:
        case SEMANTIC_ARCH_AARCH64:
            l.pointer_size = 8;
            l.pointer_align = 8;
            l.align_i64 = 8;
            l.align_f64 = 8;
            l.max_type_size = (uint64_t)INT64_MAX;
            break;
        default:
            return false;
        }
        *out_layout = l;
        return true;

    case SEMANTIC_OS_WINDOWS:
        if (target.abi != SEMANTIC_ABI_MSVC && target.abi != SEMANTIC_ABI_GNU) {
            return false;
        }
        l.max_align = 4096u; /* Windows PE default SectionAlignment is 4096 (1 page); COFF 8192 is not guaranteed at runtime */
        switch (target.arch) {
        case SEMANTIC_ARCH_X86:
            l.pointer_size = 4;
            l.pointer_align = 4;
            l.align_i64 = 8;
            l.align_f64 = 8;
            l.max_type_size = (uint64_t)INT32_MAX;
            break;
        case SEMANTIC_ARCH_X86_64:
        case SEMANTIC_ARCH_AARCH64:
            l.pointer_size = 8;
            l.pointer_align = 8;
            l.align_i64 = 8;
            l.align_f64 = 8;
            l.max_type_size = (uint64_t)INT64_MAX;
            break;
        default:
            return false;
        }
        *out_layout = l;
        return true;

    case SEMANTIC_OS_MACOS:
        if (target.abi != SEMANTIC_ABI_DARWIN) {
            return false;
        }
        l.max_align = 32768u; /* Mach-O 2^15 section alignment bound */
        switch (target.arch) {
        case SEMANTIC_ARCH_X86_64:
        case SEMANTIC_ARCH_AARCH64:
            l.pointer_size = 8;
            l.pointer_align = 8;
            l.align_i64 = 8;
            l.align_f64 = 8;
            l.max_type_size = (uint64_t)INT64_MAX;
            break;
        default:
            return false;
        }
        *out_layout = l;
        return true;

    default:
        return false;
    }
}

bool sema_target_supports_atomic(
    const SemanticTargetLayout *layout,
    uint64_t type_size
) {
    if (type_size != 1u && type_size != 2u && type_size != 4u && type_size != 8u) {
        return false;
    }
    return type_size <= (uint64_t)layout->max_atomic_size;
}

uint64_t ae_semantic_baseline_feature_mask(SemanticTarget target) {
    switch (target.arch) {
    case SEMANTIC_ARCH_X86:
    case SEMANTIC_ARCH_X86_64:
        return (uint64_t)SEMANTIC_FEATURE_SSE2;
    case SEMANTIC_ARCH_AARCH64:
        return (uint64_t)SEMANTIC_FEATURE_NEON | (uint64_t)SEMANTIC_FEATURE_FMA;
    default:
        return 0ull;
    }
}

bool ae_semantic_target_feature_bit(StringView name, uint64_t *out_bit) {
    static const struct {
        const char *name;
        uint64_t bit;
    } kFeatures[] = {
        {"sse2",      (uint64_t)SEMANTIC_FEATURE_SSE2},
        {"ssse3",     (uint64_t)SEMANTIC_FEATURE_SSSE3},
        {"sse4.1",    (uint64_t)SEMANTIC_FEATURE_SSE4_1},
        {"sse4.2",    (uint64_t)SEMANTIC_FEATURE_SSE4_2},
        {"popcnt",    (uint64_t)SEMANTIC_FEATURE_POPCNT},
        {"lzcnt",     (uint64_t)SEMANTIC_FEATURE_LZCNT},
        {"bmi1",      (uint64_t)SEMANTIC_FEATURE_BMI1},
        {"bmi2",      (uint64_t)SEMANTIC_FEATURE_BMI2},
        {"avx",       (uint64_t)SEMANTIC_FEATURE_AVX},
        {"avx2",      (uint64_t)SEMANTIC_FEATURE_AVX2},
        {"fma",       (uint64_t)SEMANTIC_FEATURE_FMA},
        {"aes",       (uint64_t)SEMANTIC_FEATURE_AES},
        {"pclmulqdq", (uint64_t)SEMANTIC_FEATURE_PCLMULQDQ},
        {"avx512f",   (uint64_t)SEMANTIC_FEATURE_AVX512F},
        {"neon",      (uint64_t)SEMANTIC_FEATURE_NEON},
        {"crc",       (uint64_t)SEMANTIC_FEATURE_CRC},
        {"pmull",     (uint64_t)SEMANTIC_FEATURE_PMULL},
        {"sha2",      (uint64_t)SEMANTIC_FEATURE_SHA2},
        {"dotprod",   (uint64_t)SEMANTIC_FEATURE_DOTPROD},
    };
    for (size_t i = 0u; i < sizeof(kFeatures) / sizeof(kFeatures[0]); ++i) {
        if (ae_string_view_equal(name, ae_string_view_from_cstr(kFeatures[i].name))) {
            if (out_bit != NULL) *out_bit = kFeatures[i].bit;
            return true;
        }
    }
    return false;
}
