#ifndef AE_CLI_INTERNAL_H
#define AE_CLI_INTERNAL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#include <ae/common/diagnostic.h>
#include <ae/common/memory.h>
#include <ae/common/source.h>
#include <ae/common/string_view.h>
#include <ae/doc/doc.h>
#include <ae/fmt/fmt.h>
#include <ae/ir/ir.h>
#include <ae/project/project.h>
#include <ae/semantic/semantic.h>
#include <ae/syntax/syntax.h>

typedef enum CliCommand {
    CLI_CMD_NONE = 0,
    CLI_CMD_INIT,
    CLI_CMD_FMT,
    CLI_CMD_DOC,
    CLI_CMD_CHECK,
    CLI_CMD_BUILD,
    CLI_CMD_RUN,
    CLI_CMD_TEST,
    CLI_CMD_CLEAN,
    CLI_CMD_VERSION,
    CLI_CMD_HELP,
} CliCommand;

typedef enum CliDiagFormat {
    CLI_DIAG_FORMAT_TEXT = 0,
    CLI_DIAG_FORMAT_JSONL = 1,
} CliDiagFormat;

typedef enum CliColorMode {
    CLI_COLOR_AUTO = 0,
    CLI_COLOR_ALWAYS = 1,
    CLI_COLOR_NEVER = 2,
} CliColorMode;

typedef enum CliArtifactType {
    CLI_ARTIFACT_EXE = 0,
    CLI_ARTIFACT_DYLIB = 1,
    CLI_ARTIFACT_STATIC_LIB = 2,
} CliArtifactType;

typedef enum CliDiagnosticCode {
    /* DRIVER stage (1..99) */
    CLI_ERROR_INVALID_ARGS = 1,
    CLI_ERROR_UNSUPPORTED_TARGET = 2,
    CLI_ERROR_CORE_NOT_FOUND = 3,
    CLI_ERROR_IO_FAILED = 4,
    CLI_ERROR_NOT_RUNNABLE = 5,
    CLI_ERROR_RUN_FAILED = 6,
    CLI_ERROR_CLEAN_FAILED = 7,
    CLI_ERROR_DEPLOY_CONFLICT = 8,
    CLI_ERROR_ARTIFACT_NAME_CONFLICT = 9,
    CLI_ERROR_INIT_FAILED = 10,
    CLI_ERROR_RUNTIME_NOT_FOUND = 11,
    CLI_WARN_MISPLACED_DOC = 20,
    CLI_WARN_DANGLING_DOC = 21,

    /* LINK stage (100..199) */
    CLI_ERROR_TOOL_NOT_FOUND = 100,
    CLI_ERROR_ARCHIVE_FAILED = 102,
    CLI_ERROR_LINK_FAILED = 103,
    CLI_ERROR_SYSROOT_NOT_FOUND = 104,
} CliDiagnosticCode;

typedef struct CliOptions {
    CliCommand command;
    CliCommand help_target;
    const char *project_path;
    const char *target_str;
    const char *cpu_str;
    const char *core_dir;
    const char *runtime_dir;
    const char *sysroot_dir;
    const char *repo_dir;
    ProjectBuildMode mode;
    IrDebugInfoLevel debug_info;
    bool emit_static_lib;
    IrEmitFlags emit_flags;
    CliDiagFormat diag_format;
    CliColorMode color_mode;
    const char *const *run_args;
    size_t run_arg_count;
    /* ae test options */
    const char *test_filter;
    bool test_list;
    bool test_isolate;
    bool test_nocapture;
    uint32_t test_jobs;
    uint64_t test_timeout_ms;
    /* ae init options */
    const char *init_path;
    const char *init_name;
    bool init_lib;
    /* ae fmt options */
    const char *fmt_paths[256];
    size_t fmt_path_count;
    bool fmt_check;
    bool fmt_stdin;
    /* ae doc options */
    const char *doc_queries[256];
    size_t doc_query_count;
} CliOptions;

typedef struct CliEnv {
    const char *exe_path;
    const char *cwd;
    const char *env_ae_home;
    const char *env_no_color;
    bool stderr_is_tty;
    FILE *in_stream;
    FILE *out_stream;
    FILE *err_stream;
} CliEnv;

typedef struct CliTargetSpec {
    const char *triple;
    ProjectTarget proj_target;
    SemanticTarget sem_target;
} CliTargetSpec;

typedef struct CliResolvedPaths {
    char *exe_dir;
    char *ae_home;
    char *core_dir;
    char *runtime_dir;
    char *sysroot_dir;
    char *repo_dir;
} CliResolvedPaths;

typedef struct CliDisplayMapEntry {
    const Source *source;
    const char *display_path;
} CliDisplayMapEntry;

typedef struct CliDiagContext {
    CliDiagFormat format;
    bool use_color;
    FILE *err_stream;
    const CliDisplayMapEntry *display_map;
    size_t display_map_count;
} CliDiagContext;

typedef struct CliProcessResult {
    bool spawned;
    int exit_code;
    char *captured_output; /* Arena-allocated combined stdout+stderr when capture=true */
    size_t captured_len;
} CliProcessResult;

typedef struct CliCaptureResult {
    bool spawned;
    bool timed_out;
    bool signaled;
    int exit_code;
    char *stdout_data; /* Heap-allocated (ae_malloc), free via cli_capture_result_free */
    size_t stdout_len;
    char *stderr_data; /* Heap-allocated (ae_malloc), free via cli_capture_result_free */
    size_t stderr_len;
    uint64_t duration_ms;
} CliCaptureResult;

typedef enum CliLinkInputKind {
    CLI_LINK_INPUT_FILE = 0,
    CLI_LINK_INPUT_SYSTEM_LIB = 1,
    CLI_LINK_INPUT_FRAMEWORK = 2,
} CliLinkInputKind;

typedef struct CliLinkInputItem {
    CliLinkInputKind kind;
    const char *value;
} CliLinkInputItem;

typedef struct CliLinkRequest {
    CliTargetSpec target;
    CliArtifactType artifact_type;
    ProjectWindowsSubsystem windows_subsystem;
    const char *output_base_name; /* project build.output */
    const char *out_primary_path; /* Final artifact path in out/ */
    const char *out_implib_path;  /* Windows MSVC DLL implib path (NULL if none/no exports) */
    const char *out_pdb_path;     /* Windows MSVC debug PDB path (NULL if none or static lib) */
    bool emit_dsym;               /* macOS: generate <artifact>.dSYM bundle when debug info enabled */
    bool has_entry_exports;       /* Windows MSVC DLL: true => /IMPLIB, false => /NOIMPLIB */
    bool is_release;              /* Release mode enables safe identical code folding */
    const CliLinkInputItem *inputs;
    size_t input_count;
    const CliResolvedPaths *paths;
} CliLinkRequest;

/* ========================================================================= */
/* Entry point (main.c -> cli_pipeline.c)                                    */
/* ========================================================================= */
int ae_cli_run_with_env(int argc, const char *const *argv, const CliEnv *env);

/* ========================================================================= */
/* cli_args.c                                                                */
/* ========================================================================= */
bool cli_parse_args(
    int argc,
    const char *const *argv,
    CliOptions *out_opts,
    char *err_buf,
    size_t err_buf_sz
);
void cli_print_help(FILE *out, CliCommand cmd);

/* ========================================================================= */
/* cli_env.c                                                                 */
/* ========================================================================= */
CliTargetSpec cli_host_target(void);
bool cli_parse_target_triple(const char *str, CliTargetSpec *out_spec);
bool cli_target_runnable_on_host(CliTargetSpec target);
char *cli_arena_strdup(Arena *arena, const char *s);
char *cli_path_normalize_abs(Arena *arena, const char *cwd, const char *path);
char *cli_path_dirname(Arena *arena, const char *path);
char *cli_path_join(Arena *arena, const char *a, const char *b);
char *cli_path_real(Arena *arena, const char *path);
bool cli_file_exists(const char *path);
bool cli_dir_exists(const char *path);
bool cli_is_symlink_dir(const char *path);
bool cli_mkdir_p(const char *path);
bool cli_remove_dir_recursive(const char *path);
bool cli_write_file_bytes(const char *path, const uint8_t *data, size_t len);
uint8_t *cli_read_file_bytes(Arena *arena, const char *path, size_t *out_len);
bool cli_copy_file(const char *src_path, const char *dst_path);
bool cli_rename_replace(const char *tmp_path, const char *dst_path);
void cli_remove_file_if_exists(const char *path);
uint64_t cli_fnv1a_64(const uint8_t *data, size_t len);
bool cli_resolve_paths(
    Arena *arena,
    const CliEnv *env,
    const CliOptions *opts,
    CliTargetSpec target,
    CliResolvedPaths *out_paths,
    bool require_core,
    char *err_buf,
    size_t err_buf_sz
);

/* ========================================================================= */
/* cli_cache.c                                                               */
/* ========================================================================= */
typedef struct CliSha256 {
    uint32_t state[8];
    uint64_t total_len;
    uint8_t buf[64];
    size_t buf_len;
} CliSha256;

void cli_sha256_init(CliSha256 *ctx);
void cli_sha256_update(CliSha256 *ctx, const void *data, size_t len);
void cli_sha256_update_u32(CliSha256 *ctx, uint32_t v);
void cli_sha256_update_u64(CliSha256 *ctx, uint64_t v);
void cli_sha256_update_cstr(CliSha256 *ctx, const char *s);
void cli_sha256_update_sv(CliSha256 *ctx, StringView sv);
void cli_sha256_final_hex(CliSha256 *ctx, char out_hex[65]);
bool cli_cache_read_stamp_pair(
    Arena *arena,
    const char *stamp_path,
    char out_line1[65],
    char out_line2[65]
);
bool cli_cache_write_stamp_pair(
    const char *stamp_path,
    const char line1[65],
    const char *line2
);

/* ========================================================================= */
/* cli_diag.c                                                                */
/* ========================================================================= */
CliDiagContext cli_diag_ctx_make(const CliOptions *opts, const CliEnv *env);
void cli_diag_emit_one(const CliDiagContext *dctx, const Diagnostic *diag);
void cli_diag_emit_slice(const CliDiagContext *dctx, DiagnosticSlice diags);
void cli_diag_emit_simple(
    const CliDiagContext *dctx,
    DiagnosticStage stage,
    DiagnosticSeverity severity,
    DiagnosticCode code,
    const char *message
);

/* ========================================================================= */
/* cli_process.c                                                             */
/* ========================================================================= */
char *cli_find_executable(
    Arena *arena,
    const char *name,
    const char *exe_dir,
    const char *ae_home
);
CliProcessResult cli_run_process(
    Arena *arena,
    const char *const *argv,
    size_t argc,
    const char *cwd,
    bool capture_output
);
typedef struct CliStreamChunkInfo {
    bool is_stderr;
    const char *full_buf;
    size_t full_len;
    size_t added_offset;
    uint64_t now_ms;
} CliStreamChunkInfo;

/* Called whenever stdout/stderr receives new bytes (serialized across streams).
 * Return true to reset the per-test/inactivity timeout deadline to now_ms + timeout_ms. */
typedef bool (*CliStreamOnChunkFn)(void *user_ctx, const CliStreamChunkInfo *info);

uint64_t cli_monotonic_ms(void);
CliCaptureResult cli_run_process_streaming(
    const char *const *argv,
    size_t argc,
    const char *cwd,
    uint64_t timeout_ms,
    CliStreamOnChunkFn on_chunk,
    void *user_ctx
);
CliCaptureResult cli_run_process_captured(
    const char *const *argv,
    size_t argc,
    const char *cwd,
    uint64_t timeout_ms
);
void cli_capture_result_free(CliCaptureResult *res);

/* ========================================================================= */
/* cli_init.c                                                                */
/* ========================================================================= */
int cli_run_init_cmd(
    Arena *arena,
    const CliOptions *opts,
    const CliEnv *env,
    const CliDiagContext *dctx
);

/* ========================================================================= */
/* cli_fmt.c                                                                 */
/* ========================================================================= */
int cli_run_fmt_cmd(
    Arena *arena,
    const CliOptions *opts,
    const CliEnv *env,
    CliDiagContext *dctx
);

/* ========================================================================= */
/* cli_doc.c                                                                 */
/* ========================================================================= */
int cli_run_doc_cmd(
    Arena *arena,
    const CliOptions *opts,
    const CliEnv *env,
    const CliDiagContext *dctx
);

/* ========================================================================= */
/* cli_test.c                                                                */
/* ========================================================================= */
void cli_test_print_list(
    const SemanticProgram *prog,
    const CliOptions *opts,
    const CliEnv *env
);
int cli_test_execute(
    const SemanticProgram *prog,
    const char *test_exe_path,
    const CliOptions *opts,
    const CliEnv *env,
    const CliDiagContext *dctx
);

/* ========================================================================= */
/* cli_link.c                                                                */
/* ========================================================================= */
const char *cli_obj_extension(ProjectTarget target);
const char *cli_static_lib_prefix(ProjectTarget target);
const char *cli_static_lib_suffix(ProjectTarget target);
int cli_compare_version_strings(const char *a, const char *b);
char *cli_format_artifact_name(
    Arena *arena,
    ProjectTarget target,
    CliArtifactType kind,
    const char *base_output
);
bool cli_archive_static_lib(
    Arena *arena,
    const CliDiagContext *dctx,
    CliTargetSpec target,
    const CliResolvedPaths *paths,
    const char *out_lib_path,
    const char *const *obj_paths,
    size_t obj_count
);
bool cli_link_artifact(
    Arena *arena,
    const CliDiagContext *dctx,
    const CliLinkRequest *req
);

#endif
