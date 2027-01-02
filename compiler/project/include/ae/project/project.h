#ifndef AE_PROJECT_PROJECT_H
#define AE_PROJECT_PROJECT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <ae/common/diagnostic.h>
#include <ae/common/memory.h>
#include <ae/common/slice.h>
#include <ae/common/source.h>
#include <ae/common/string_view.h>

typedef enum ProjectOs {
    PROJECT_OS_LINUX = 0,
    PROJECT_OS_WINDOWS = 1,
    PROJECT_OS_MACOS = 2,
} ProjectOs;

typedef enum ProjectArch {
    PROJECT_ARCH_X86 = 0,
    PROJECT_ARCH_X86_64 = 1,
    PROJECT_ARCH_AARCH64 = 2,
} ProjectArch;

typedef enum ProjectAbi {
    PROJECT_ABI_GNU = 0,
    PROJECT_ABI_MUSL = 1,
    PROJECT_ABI_MSVC = 2,
    PROJECT_ABI_DARWIN = 3,
} ProjectAbi;

typedef enum ProjectBuildMode {
    PROJECT_BUILD_MODE_DEBUG = 0,
    PROJECT_BUILD_MODE_RELEASE = 1,
} ProjectBuildMode;

typedef enum ProjectBuildKind {
    PROJECT_BUILD_KIND_NORMAL = 0,
    PROJECT_BUILD_KIND_TEST = 1,
} ProjectBuildKind;

typedef struct ProjectTarget {
    ProjectOs os;
    ProjectArch arch;
    ProjectAbi abi;
} ProjectTarget;

typedef enum ProjectWindowsSubsystem {
    PROJECT_WINDOWS_SUBSYSTEM_CONSOLE = 0,
    PROJECT_WINDOWS_SUBSYSTEM_GUI = 1,
} ProjectWindowsSubsystem;

typedef struct ProjectLoadOptions {
    ProjectTarget target;
    ProjectBuildMode mode;
    ProjectBuildKind kind;
    StringView repo_root;
} ProjectLoadOptions;

struct Project;

typedef struct ProjectDependency {
    StringView key;
    const struct Project *target;
} ProjectDependency;

typedef struct ProjectEmbed {
    StringView key;
    StringView abs_path;
    StringView rel_path;
} ProjectEmbed;

typedef struct ProjectFile {
    StringView abs_path;
    StringView rel_path;
} ProjectFile;

typedef enum ProjectLibraryKind {
    PROJECT_LIBRARY_STATIC = 0,
    PROJECT_LIBRARY_DYNAMIC = 1,
    PROJECT_LIBRARY_FRAMEWORK = 2,
} ProjectLibraryKind;

typedef enum ProjectLibrarySource {
    PROJECT_LIBRARY_SOURCE_PATH = 0,
    PROJECT_LIBRARY_SOURCE_SYSTEM = 1,
} ProjectLibrarySource;

typedef struct ProjectCopyMapping {
    StringView src_abs_path;
    StringView dst_rel_path;
    const Source *config_source;
    size_t rule_index;
} ProjectCopyMapping;

AE_SLICE_DECLARE(ProjectDependencySlice, ae_project_dependency_slice, ProjectDependency);
AE_SLICE_DECLARE(ProjectEmbedSlice, ae_project_embed_slice, ProjectEmbed);
AE_SLICE_DECLARE(ProjectFileSlice, ae_project_file_slice, ProjectFile);
AE_SLICE_DECLARE(ProjectCopyMappingSlice, ae_project_copy_mapping_slice, ProjectCopyMapping);

typedef struct ProjectLibrary {
    StringView key;
    ProjectLibraryKind kind;
    ProjectLibrarySource source;
    StringView abs_path;
    StringView rel_path;
    StringView system_name;
} ProjectLibrary;

AE_SLICE_DECLARE(ProjectLibrarySlice, ae_project_library_slice, ProjectLibrary);

typedef struct Project {
    const Source *config_source;
    StringView name;
    StringView version;
    StringView root_dir;
    StringView sources_dir;
    StringView doc_output;
    StringView build_output;
    StringView build_dir;
    ProjectWindowsSubsystem windows_subsystem;
    bool is_entry;
    ProjectDependencySlice dependencies;
    ProjectEmbedSlice embeds;
    ProjectFileSlice sources;
    ProjectFileSlice tests;
    ProjectLibrarySlice libraries;
    ProjectCopyMappingSlice copy_mappings;
} Project;

AE_SLICE_DECLARE(ProjectSlice, ae_project_slice, const Project *);

typedef struct ProjectGraph {
    const Project *entry_project;
    ProjectSlice projects;
    StringView output_root;
    StringView run_dir;
    ProjectCopyMappingSlice all_copy_mappings;
} ProjectGraph;

typedef enum ProjectDiagnosticCode {
    /* 1..99: File location, I/O, encoding & TOML syntax */
    PROJECT_ERROR_INVALID_CONFIG_PATH = 1,
    PROJECT_ERROR_CONFIG_NOT_FOUND = 2,
    PROJECT_ERROR_CONFIG_READ_FAILED = 3,
    PROJECT_ERROR_INVALID_UTF8 = 4,
    PROJECT_ERROR_TOML_SYNTAX = 5,

    /* 100..199: Top-level & strict table schema */
    PROJECT_ERROR_UNKNOWN_TOP_LEVEL_KEY = 100,
    PROJECT_ERROR_UNKNOWN_FIELD = 101,
    PROJECT_ERROR_MISSING_REQUIRED_FIELD = 102,
    PROJECT_ERROR_INVALID_FIELD_TYPE = 103,
    PROJECT_ERROR_INVALID_FIELD_VALUE = 104,
    PROJECT_ERROR_INVALID_OUTPUT_NAME = 105,

    /* 200..299: Target filtering & when conditions */
    PROJECT_ERROR_EMPTY_SUPPORTED_TARGETS = 200,
    PROJECT_ERROR_INVALID_TARGET_PATTERN = 201,
    PROJECT_ERROR_UNSUPPORTED_TARGET = 202,
    PROJECT_ERROR_INVALID_WHEN_CONDITION = 203,
    PROJECT_ERROR_NESTED_WHEN_NOT = 205,

    /* Embeds */
    PROJECT_ERROR_INVALID_EMBED_KEY = 700,
    PROJECT_ERROR_EMBED_NOT_FOUND = 701,
    PROJECT_ERROR_DUPLICATE_EMBED_KEY = 702,

    /* 400..499: Dependencies & graph */
    PROJECT_ERROR_INVALID_DEPENDENCY_KEY = 400,
    PROJECT_ERROR_DEPENDENCY_NOT_FOUND = 401,
    PROJECT_ERROR_DUPLICATE_DEPENDENCY_TARGET = 402,
    PROJECT_ERROR_DEPENDENCY_CYCLE = 403,
    PROJECT_ERROR_DEPENDENCY_LOCATION = 404,
    PROJECT_ERROR_INVALID_REPO_PATH = 405,
    PROJECT_ERROR_DUPLICATE_DEPENDENCY_KEY = 406,

    /* 500..599: Paths, directories, globs & source/test rules */
    PROJECT_ERROR_INVALID_RELATIVE_PATH = 500,
    PROJECT_ERROR_PATH_ESCAPES_ROOT = 501,
    PROJECT_ERROR_DIRECTORY_NOT_FOUND = 502,
    PROJECT_ERROR_DIRECTORY_OVERLAP = 503,
    PROJECT_ERROR_INVALID_GLOB_PATTERN = 504,
    PROJECT_ERROR_NON_AE_SOURCE_FILE = 505,
    PROJECT_ERROR_INVALID_NAMESPACE_DIR_NAME = 506,
    PROJECT_ERROR_DUPLICATE_SOURCE = 507,
    PROJECT_ERROR_INPUT_OUTPUT_CONFLICT = 508,
    PROJECT_ERROR_FILE_ACCESS = 509,
    PROJECT_ERROR_INVALID_PATH = 510,

    /* 600..699: Copy-to-output mapping & conflicts */
    PROJECT_ERROR_INVALID_COPY_RULE = 600,
    PROJECT_ERROR_STRIP_PREFIX_MISMATCH = 601,
    PROJECT_ERROR_COPY_TARGET_CONFLICT = 602,
    PROJECT_ERROR_COPY_ARTIFACT_CONFLICT = 603,

    /* 800..899: External native libraries */
    PROJECT_ERROR_INVALID_SYSTEM_LIBRARY_NAME = 800,
    PROJECT_ERROR_UNSUPPORTED_FRAMEWORK_TARGET = 801,
    PROJECT_ERROR_INVALID_LIBRARY_KEY = 802,
    PROJECT_ERROR_DUPLICATE_LIBRARY_KEY = 803,
    PROJECT_ERROR_LIBRARY_NOT_FOUND = 804,
    PROJECT_ERROR_INVALID_LIBRARY_RULE = 805,
} ProjectDiagnosticCode;

typedef struct ProjectErrorSite {
    StringView config_path;
    StringView field;
    StringView path;
} ProjectErrorSite;

typedef struct ProjectLoadResult {
    const ProjectGraph *graph;
    DiagnosticSlice diagnostics;
    ProjectErrorSite primary;
    ProjectErrorSite related;
} ProjectLoadResult;

ProjectLoadResult ae_project_load(
    const char *config_path,
    const ProjectLoadOptions *options,
    SourceManager *source_manager,
    Arena *result_arena
);

#endif
