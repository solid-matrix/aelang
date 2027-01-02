#ifndef AE_IR_IR_H
#define AE_IR_IR_H

#include <stdbool.h>
#include <stdint.h>

#include <ae/common/diagnostic.h>
#include <ae/common/memory.h>
#include <ae/common/slice.h>
#include <ae/common/string_view.h>
#include <ae/semantic/semantic.h>

AE_SLICE_DECLARE(IrByteSlice, ae_ir_byte_slice, uint8_t);

typedef enum IrEmitFlag {
    IR_EMIT_LLVM_IR  = 1u << 0, /* UTF-8 LLVM IR text (.ll) */
    IR_EMIT_BITCODE  = 1u << 1, /* LLVM Bitcode (.bc) */
    IR_EMIT_OBJECT   = 1u << 2, /* Native object file (.o / .obj) */
    IR_EMIT_ASSEMBLY = 1u << 3, /* Native assembly text (.s) */
} IrEmitFlag;

typedef uint32_t IrEmitFlags;

typedef enum IrArtifactKind {
    IR_ARTIFACT_EXECUTABLE  = 0, /* Entry normal/test executable; @export stays link-unit internal */
    IR_ARTIFACT_STATIC_LIB  = 1, /* Dependency static archive; @export stays link-unit internal */
    IR_ARTIFACT_DYNAMIC_LIB = 2, /* Entry dynamic library; entry project's @export enters export table */
} IrArtifactKind;

typedef enum IrOptLevel {
    IR_OPT_DEFAULT = 0, /* Follows program->mode: DEBUG -> O0, RELEASE -> O2 */
    IR_OPT_O0      = 1,
    IR_OPT_O1      = 2,
    IR_OPT_O2      = 3,
    IR_OPT_O3      = 4,
} IrOptLevel;

typedef enum IrRelocMode {
    IR_RELOC_DEFAULT = 0, /* Platform default (PIC on Linux/macOS/Windows x64/ARM64) */
    IR_RELOC_STATIC  = 1,
    IR_RELOC_PIC     = 2,
} IrRelocMode;

typedef enum IrCodeModel {
    IR_CODE_MODEL_DEFAULT = 0,
    IR_CODE_MODEL_SMALL   = 1,
    IR_CODE_MODEL_MEDIUM  = 2,
    IR_CODE_MODEL_LARGE   = 3,
} IrCodeModel;

typedef enum IrDebugInfoLevel {
    IR_DEBUG_INFO_DEFAULT     = 0, /* Follows program->mode: DEBUG -> FULL, RELEASE -> NONE */
    IR_DEBUG_INFO_NONE        = 1, /* Emit zero debug metadata */
    IR_DEBUG_INFO_LINE_TABLES = 2, /* Emit functions, lines/cols, and inlinedAt only */
    IR_DEBUG_INFO_FULL        = 3, /* Emit full types, locals, globals, lexical blocks, and lines */
} IrDebugInfoLevel;

typedef struct IrEmitOptions {
    StringView module_name;    /* LLVM module name; defaults to "ae_module" when empty */
    StringView cpu;            /* Target CPU profile: empty/"baseline", "native", or LLVM CPU name */
    IrEmitFlags emit_flags;    /* Bitwise OR of IrEmitFlag, must be non-zero */
    IrArtifactKind artifact;   /* Controls @export dynamic export visibility */
    uint32_t emit_project_id;  /* SEMANTIC_INVALID_ID = whole-program single module; else emit one project */
    IrOptLevel opt_level;
    IrRelocMode reloc_mode;
    IrCodeModel code_model;
    IrDebugInfoLevel debug_info;
    bool verify_module;        /* Whether to run LLVMVerifyModule (recommended true in debug) */
    bool emit_entry_wrapper;   /* When program->has_entry, emit C ABI main() wrapper */
    bool emit_trap_runtime;    /* Emit target-native @__ae_trap definition inside this module */
    bool emit_test_runner;     /* Emit test runtime hooks (__ae_test_*) and test dispatcher main() */
    bool prune_unreachable;    /* Whole-program reachability pruning from @entry/@test/@export roots */
} IrEmitOptions;

typedef enum IrDiagnosticCode {
    IR_ERROR_UNSUPPORTED_TARGET     = 1, /* Target triple unavailable in linked LLVM */
    IR_ERROR_TARGET_MACHINE_FAILED  = 2, /* LLVMCreateTargetMachine failed */
    IR_ERROR_UNKNOWN_INTRINSIC      = 3, /* Unhandled SemanticIntrinsicKind */
    IR_ERROR_LAYOUT_MISMATCH        = 4, /* LLVM DataLayout size/offset differs from SemanticType */
    IR_ERROR_VERIFICATION_FAILED    = 5, /* LLVMVerifyModule reported invalid IR */
    IR_ERROR_PASS_PIPELINE_FAILED   = 6, /* LLVMRunPasses failed */
    IR_ERROR_OBJECT_EMIT_FAILED     = 7, /* Object/assembly emission failed */
    IR_ERROR_UNSUPPORTED_CONSTRUCT  = 8, /* Unexpected or unsupported HIR node */
} IrDiagnosticCode;

typedef struct IrOutput {
    StringView target_triple; /* Effective LLVM target triple */
    StringView data_layout;   /* Effective LLVM DataLayout string */
    StringView llvm_ir;       /* Populated when IR_EMIT_LLVM_IR set */
    IrByteSlice bitcode;      /* Populated when IR_EMIT_BITCODE set */
    IrByteSlice object;       /* Populated when IR_EMIT_OBJECT set */
    StringView assembly;      /* Populated when IR_EMIT_ASSEMBLY set */
} IrOutput;

typedef struct IrEmitResult {
    bool ok;
    IrOutput output;
    DiagnosticSlice diagnostics; /* On failure, Diagnostic.message holds LLVM/backend detail */
} IrEmitResult;

IrEmitResult ae_ir_emit(
    const SemanticProgram *program,
    const IrEmitOptions *options,
    Arena *result_arena
);

/* Reusable split-module emission session sharing LLVMTargetMachine, LLVMContext,
 * whole-program reachability, lowered LLVM types, and C ABI signatures across projects. */
typedef struct IrEmitSession IrEmitSession;

typedef struct IrSessionOptions {
    StringView cpu;
    IrOptLevel opt_level;
    IrRelocMode reloc_mode;
    IrCodeModel code_model;
    IrDebugInfoLevel debug_info;
    bool prune_unreachable;
    bool emit_entry_wrapper_any;
    bool emit_trap_runtime_any;
    bool emit_test_runner_any;
} IrSessionOptions;

IrEmitSession *ae_ir_session_create(
    const SemanticProgram *program,
    const IrSessionOptions *options,
    Arena *err_arena,
    DiagnosticSlice *out_diagnostics
);

const bool *ae_ir_session_fn_reachable(const IrEmitSession *session);
const bool *ae_ir_session_global_reachable(const IrEmitSession *session);

IrEmitResult ae_ir_session_emit(
    IrEmitSession *session,
    const IrEmitOptions *options,
    Arena *result_arena
);

void ae_ir_session_destroy(IrEmitSession *session);

bool ae_ir_validate_cpu(
    SemanticTarget target,
    StringView cpu,
    char *err_buf,
    size_t err_cap
);

bool ae_ir_query_target_feature_mask(
    SemanticTarget target,
    StringView cpu,
    uint64_t *out_mask,
    char *err_buf,
    size_t err_cap
);

/* ========================================================================= */
/* In-process archive, COFF import library, and LLD linker bridge            */
/* ========================================================================= */
typedef enum IrArchiveKind {
    IR_ARCHIVE_GNU    = 0, /* Linux / Windows-GNU (.a) */
    IR_ARCHIVE_COFF   = 1, /* Windows-MSVC (.lib) */
    IR_ARCHIVE_DARWIN = 2, /* macOS (.a) */
} IrArchiveKind;

typedef enum IrLldFlavor {
    IR_LLD_ELF    = 0, /* ld.lld (Linux ELF) */
    IR_LLD_COFF   = 1, /* lld-link (Windows COFF/MSVC) */
    IR_LLD_MINGW  = 2, /* ld.lld -m <i386pep|i386pe|arm64pe> (Windows GNU/MinGW) */
    IR_LLD_MACHO  = 3, /* ld64.lld (macOS Mach-O) */
} IrLldFlavor;

typedef enum IrCoffMachine {
    IR_COFF_MACHINE_AMD64 = 0,
    IR_COFF_MACHINE_I386  = 1,
    IR_COFF_MACHINE_ARM64 = 2,
} IrCoffMachine;

bool ae_ir_has_embedded_archive(void);
bool ae_ir_has_embedded_lld(void);

bool ae_ir_write_archive(
    IrArchiveKind kind,
    const char *out_path,
    const char *const *obj_paths,
    size_t obj_count,
    char *err_buf,
    size_t err_cap
);

bool ae_ir_create_coff_import_lib(
    IrCoffMachine machine,
    bool is_mingw,
    const char *def_path,
    const char *out_lib_path,
    char *err_buf,
    size_t err_cap
);

bool ae_ir_lld_link(
    IrLldFlavor flavor,
    const char *const *argv,
    size_t argc,
    Arena *arena,
    char **out_output,
    size_t *out_output_len
);

#endif
