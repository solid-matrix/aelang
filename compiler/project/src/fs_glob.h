#ifndef SOLID_PROJECT_INTERNAL_FS_GLOB_H
#define SOLID_PROJECT_INTERNAL_FS_GLOB_H

#include <stdbool.h>
#include <stddef.h>

#include <solid/common/memory.h>
#include <solid/common/source.h>
#include <solid/common/string_view.h>
#include <solid/common/vector.h>

SOLID_VECTOR_DECLARE(StringViewVector, sv_vector, StringView);

bool solid_project_is_valid_ident(StringView s);
bool solid_project_is_keyword(StringView s);
bool solid_project_is_valid_output_name(StringView s);
bool solid_project_is_valid_system_lib_name(StringView s);
bool solid_project_is_valid_utf8(const uint8_t *data, size_t len);

/* Restricted relative path validation & normalization (returns false on invalid path). */
bool solid_project_normalize_rel_path(
    Arena *arena,
    StringView raw,
    bool allow_dot,
    StringView *out_norm
);

bool solid_project_path_is_within(StringView parent, StringView child);
bool solid_project_dirs_overlap(StringView dir_a, StringView dir_b);
bool solid_project_path_equal_ci(StringView a, StringView b);
bool solid_project_path_equal_host(StringView a, StringView b);
int solid_project_sv_cmp(StringView a, StringView b);

StringView solid_project_path_join(Arena *arena, StringView base, StringView rel);
StringView solid_project_path_dirname(StringView path);
StringView solid_project_path_basename(StringView path);

typedef struct ProjectFileId {
    uint64_t volume;
    uint64_t index;
} ProjectFileId;

const Source *solid_project_fs_load_config(Arena *scratch, SourceManager *sm, const char *path);
bool solid_project_fs_file_id(const char *path, ProjectFileId *out);
bool solid_project_fs_resolve_parent(Arena *arena, StringView path, StringView *out);

/* Host filesystem operations (all returned paths use '/' separators). */
bool solid_project_fs_realpath(Arena *arena, const char *path, StringView *out_real);
bool solid_project_fs_is_regular_file(const char *path);
bool solid_project_fs_is_directory(const char *path);

/* Recursively collect regular files under `base_dir` without following directory symlinks.
 * Any directory whose normalized absolute path equals an entry in `skip_dirs` is not entered.
 * Collected relative paths are sorted in unsigned-byte lexicographical order. */
bool solid_project_fs_collect_files(
    Arena *arena,
    StringView base_dir,
    const StringView *skip_dirs,
    size_t skip_dir_count,
    StringViewVector *out_rel_files
);

/* Glob pattern validation, literal prefix extraction & matching. */
bool solid_project_glob_validate(Arena *arena, StringView raw_pattern, bool *out_is_negated, StringView *out_body);
StringView solid_project_glob_literal_prefix(StringView pattern);
bool solid_project_glob_match(StringView pattern, StringView rel_path);

#endif
