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
