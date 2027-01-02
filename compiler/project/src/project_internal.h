#ifndef AE_PROJECT_INTERNAL_H
#define AE_PROJECT_INTERNAL_H

#include <ae/project/project.h>

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <ae/common/vector.h>

#include "fs_glob.h"

/* Internal structures allocated in scratch arena */

typedef struct GlobItem {
    bool is_negated;
    StringView body;
} GlobItem;

AE_VECTOR_DECLARE(GlobItemVector, glob_item_vector, GlobItem);

typedef struct ParsedWhen {
    bool present;
    uint32_t os_mask;
    uint32_t arch_mask;
    uint32_t abi_mask;
    uint32_t mode_mask;
    bool has_test;
    bool test_val;
    bool has_not;
    struct ParsedWhen *not_cond;
} ParsedWhen;

typedef struct ParsedSelectRule {
    ParsedWhen when;
    GlobItemVector files;
    bool has_strip_prefix;
    StringView strip_prefix;
    bool has_to;
    StringView to;
    int32_t lineno;
} ParsedSelectRule;

AE_VECTOR_DECLARE(SelectRuleVector, select_rule_vector, ParsedSelectRule);

typedef struct ParsedLibraryRule {
    StringView key;
    ProjectLibraryKind kind;
    ProjectLibrarySource source;
    ParsedWhen when;
    StringView norm_rel_path;
    StringView system_name;
    int32_t lineno;
    int32_t kind_lineno;
} ParsedLibraryRule;

AE_VECTOR_DECLARE(LibraryRuleVector, lib_rule_vector, ParsedLibraryRule);

typedef struct TargetPattern {
    uint32_t os_mask;
    uint32_t arch_mask;
    uint32_t abi_mask;
} TargetPattern;

AE_VECTOR_DECLARE(TargetPatternVector, target_pat_vector, TargetPattern);

typedef struct ParsedDepDecl {
    StringView key;
    StringView raw_path;
    ParsedWhen when;
    bool repo;
    size_t rule_index;
    int32_t lineno;
} ParsedDepDecl;

AE_VECTOR_DECLARE(DepDeclVector, dep_decl_vector, ParsedDepDecl);

typedef struct ParsedEmbedDecl {
    StringView key;
    StringView norm_rel_path;
    ParsedWhen when;
    int32_t lineno;
} ParsedEmbedDecl;

AE_VECTOR_DECLARE(EmbedDeclVector, embed_decl_vector, ParsedEmbedDecl);

typedef struct ActiveDepEdge {
    StringView key;
    size_t target_idx;
    size_t rule_index;
} ActiveDepEdge;

AE_VECTOR_DECLARE(ActiveDepEdgeVector, active_dep_vector, ActiveDepEdge);

typedef struct ParsedProject {
    const Source *config_source;
    StringView name;
    StringView version;
    StringView root_dir;
    StringView doc_output;
    StringView build_output;
    StringView build_dir;
    bool has_supported_targets;
    TargetPatternVector supported_targets;
    ProjectWindowsSubsystem windows_subsystem;
    StringView key_path;
    DepDeclVector deps;
    EmbedDeclVector embeds;

    StringView sources_dir;
    SelectRuleVector sources_select;

    StringView tests_dir;
    SelectRuleVector tests_select;
    bool has_test_table;

    LibraryRuleVector libraries_select;

    SelectRuleVector copy_select;

    ActiveDepEdgeVector active_deps;
} ParsedProject;

AE_VECTOR_DECLARE(ParsedProjectPtrVector, parsed_proj_vector, ParsedProject *);

AE_VECTOR_DECLARE(ProjectDependencyVector, proj_dep_vector, ProjectDependency);

AE_VECTOR_DECLARE(ProjectEmbedVector, proj_embed_vector, ProjectEmbed);

AE_VECTOR_DECLARE(ProjectFileVector, proj_file_vector, ProjectFile);

AE_VECTOR_DECLARE(ProjectLibraryVector, proj_lib_vector, ProjectLibrary);

AE_VECTOR_DECLARE(ProjectCopyMappingVector, proj_copy_vector, ProjectCopyMapping);

AE_VECTOR_DECLARE(ProjectPtrVector, proj_ptr_vector, const Project *);

typedef struct InternalCopyItem {
    StringView src_rel;
    StringView src_abs;
    StringView dst_rel;
    size_t rule_index;
} InternalCopyItem;

AE_VECTOR_DECLARE(InternalCopyVector, internal_copy_vector, InternalCopyItem);

typedef struct Loader {
    const ProjectLoadOptions *options;
    SourceManager *sm;
    Arena *result_arena;
    Arena *scratch;
    ParsedProjectPtrVector loaded;
    bool has_error;
    Diagnostic error;
    ProjectErrorSite primary;
    ProjectErrorSite related;
    StringView output_root;
    StringView real_output;
    StringView repo;
} Loader;

void loader_fail(Loader *l, ProjectDiagnosticCode code, const Source *source, Span span);
Span line_span_in_source(const Source *src, int lineno);
StringView dup_sv(Arena *arena, StringView s);
bool eval_when(const ParsedWhen *w, const ProjectLoadOptions *opts, bool is_entry);
int load_and_parse_project(Loader *l, const char *raw_config_path, bool is_entry);
bool resolve_graph(Loader *l, size_t **order);
bool select_inputs(Loader *l, const ParsedProject *p, Project *out);
bool valid_location(StringView p);
bool valid_repo_root(StringView path);
void set_site(Loader *l, const Source *src, StringView field, StringView path);

#endif
