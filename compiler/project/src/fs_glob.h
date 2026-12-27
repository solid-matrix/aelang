#ifndef AE_PROJECT_INTERNAL_FS_GLOB_H
#define AE_PROJECT_INTERNAL_FS_GLOB_H

#include <stdbool.h>
#include <stddef.h>

#include <ae/common/memory.h>
#include <ae/common/source.h>
#include <ae/common/string_view.h>
#include <ae/common/vector.h>

AE_VECTOR_DECLARE(StringViewVector, sv_vector, StringView);

bool ae_project_is_valid_ident(StringView s);
bool ae_project_is_keyword(StringView s);
bool ae_project_is_valid_output_name(StringView s);
bool ae_project_is_valid_system_lib_name(StringView s);
bool ae_project_is_valid_utf8(const uint8_t *data, size_t len);

/* Restricted relative path validation & normalization (returns false on invalid path). */
bool ae_project_normalize_rel_path(
    Arena *arena,
    StringView raw,
    bool allow_dot,
    StringView *out_norm
);

bool ae_project_path_is_within(StringView parent, StringView child);
bool ae_project_dirs_overlap(StringView dir_a, StringView dir_b);
bool ae_project_path_equal_ci(StringView a, StringView b);
bool ae_project_path_equal_host(StringView a, StringView b);
int ae_project_sv_cmp(StringView a, StringView b);

StringView ae_project_path_join(Arena *arena, StringView base, StringView rel);
StringView ae_project_path_dirname(StringView path);
StringView ae_project_path_basename(StringView path);

typedef struct ProjectFileId {
    uint64_t volume;
    uint64_t index;
} ProjectFileId;

const Source *ae_project_fs_load_config(Arena *scratch, SourceManager *sm, const char *path);
bool ae_project_fs_file_id(const char *path, ProjectFileId *out);
bool ae_project_fs_resolve_parent(Arena *arena, StringView path, StringView *out);

/* Host filesystem operations (all returned paths use '/' separators). */
bool ae_project_fs_realpath(Arena *arena, const char *path, StringView *out_real);
bool ae_project_fs_is_regular_file(const char *path);
bool ae_project_fs_is_directory(const char *path);

/* Recursively collect regular files under `base_dir` without following directory symlinks.
 * Any directory whose normalized absolute path equals an entry in `skip_dirs` is not entered.
 * Collected relative paths are sorted in unsigned-byte lexicographical order. */
bool ae_project_fs_collect_files(
    Arena *arena,
    StringView base_dir,
    const StringView *skip_dirs,
    size_t skip_dir_count,
    StringViewVector *out_rel_files
);

/* Glob pattern validation, literal prefix extraction & matching. */
bool ae_project_glob_validate(Arena *arena, StringView raw_pattern, bool *out_is_negated, StringView *out_body);
StringView ae_project_glob_literal_prefix(StringView pattern);
bool ae_project_glob_match(StringView pattern, StringView rel_path);

#endif
