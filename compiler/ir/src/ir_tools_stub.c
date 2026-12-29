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
