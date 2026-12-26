#ifndef SOLID_TESTS_CORE_FIXTURE_H
#define SOLID_TESTS_CORE_FIXTURE_H

#include <solid/common/memory.h>
#include <solid/common/source.h>
#include <solid/common/string_view.h>
#include <solid/project/project.h>
#include <solid/semantic/semantic.h>
#include <solid/syntax/syntax.h>

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

static inline bool solid_test_load_core_units(
    const char *core_dir,
    SourceManager *sm,
    Arena *arena,
    SemanticUnitInputSlice *out_units
) {
    if (core_dir == NULL || sm == NULL || arena == NULL || out_units == NULL) {
        return false;
    }

    char cfg_path[1024];
    int n = snprintf(cfg_path, sizeof(cfg_path), "%s/project.solid.toml", core_dir);
    if (n <= 0 || (size_t)n >= sizeof(cfg_path)) {
        return false;
    }

    ProjectLoadOptions pl_opts;
    memset(&pl_opts, 0, sizeof(pl_opts));
#if defined(_WIN32)
    pl_opts.target.os = PROJECT_OS_WINDOWS;
    pl_opts.target.abi = PROJECT_ABI_MSVC;
#elif defined(__APPLE__)
    pl_opts.target.os = PROJECT_OS_MACOS;
    pl_opts.target.abi = PROJECT_ABI_DARWIN;
#else
    pl_opts.target.os = PROJECT_OS_LINUX;
    pl_opts.target.abi = PROJECT_ABI_GNU;
#endif
#if defined(__aarch64__) || defined(_M_ARM64)
    pl_opts.target.arch = PROJECT_ARCH_AARCH64;
#elif defined(__i386__) || defined(_M_IX86)
    pl_opts.target.arch = PROJECT_ARCH_X86;
#else
    pl_opts.target.arch = PROJECT_ARCH_X86_64;
#endif
    pl_opts.mode = PROJECT_BUILD_MODE_DEBUG;
    pl_opts.kind = PROJECT_BUILD_KIND_NORMAL;
    pl_opts.repo_root = solid_string_view_from_cstr(core_dir);

    ProjectLoadResult plr = solid_project_load(cfg_path, &pl_opts, sm, arena);
    if (plr.graph == NULL || plr.graph->entry_project == NULL) {
        for (size_t i = 0; i < plr.diagnostics.count; ++i) {
            fprintf(
                stderr, "core_fixture: project diag code=%u\n",
                (unsigned)plr.diagnostics.data[i].code
            );
        }
        return false;
    }
    for (size_t i = 0; i < plr.diagnostics.count; ++i) {
        if (plr.diagnostics.data[i].severity == DIAGNOSTIC_SEVERITY_ERROR) {
            return false;
        }
    }

    ProjectFileSlice files = plr.graph->entry_project->sources;
    if (files.count == 0u) {
        return false;
    }

    SemanticUnitInput *units = (SemanticUnitInput *)solid_arena_calloc(
        arena, files.count, sizeof(SemanticUnitInput)
    );
    if (units == NULL) {
        return false;
    }

    for (size_t i = 0; i < files.count; ++i) {
        StringView abs_sv = files.data[i].abs_path;
        char *abs_cstr = (char *)solid_arena_calloc(arena, abs_sv.length + 1u, 1u);
        if (abs_cstr == NULL) {
            return false;
        }
        if (abs_sv.length > 0u) {
            memcpy(abs_cstr, abs_sv.data, abs_sv.length);
        }
        abs_cstr[abs_sv.length] = '\0';

        const Source *src = solid_source_manager_load_file(sm, abs_cstr);
        if (src == NULL) {
            return false;
        }
        SyntaxParseResult pr = solid_syntax_parse(src, arena);
        if (pr.program == NULL) {
            return false;
        }
        units[i].source = src;
        units[i].ast = pr.program;
        units[i].rel_path = files.data[i].rel_path;
        units[i].is_test_unit = false;
    }

    *out_units = solid_semantic_unit_input_slice_make(units, files.count);
    return true;
}

static inline size_t solid_test_find_core_unit(SemanticUnitInputSlice units, const char *rel_path) {
    StringView target = solid_string_view_from_cstr(rel_path);
    for (size_t i = 0; i < units.count; ++i) {
        if (solid_string_view_equal(units.data[i].rel_path, target)) {
            return i;
        }
    }
    return SIZE_MAX;
}

#endif
