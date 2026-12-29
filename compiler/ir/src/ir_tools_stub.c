#include <ae/ir/ir.h>

#include <stdio.h>
#include <string.h>

bool ae_ir_has_embedded_archive(void) {
    return false;
}

bool ae_ir_has_embedded_lld(void) {
    return false;
}

bool ir_llvm_is_cpu_valid(const char *triple, const char *cpu) {
    (void)triple;
    return cpu != NULL && cpu[0] != '\0';
}

bool ir_llvm_has_feature(const char *triple, const char *cpu, const char *features, const char *feature) {
    (void)triple;
    (void)cpu;
    (void)features;
    (void)feature;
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
