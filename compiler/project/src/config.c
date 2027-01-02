#include "project_internal.h"
#include <tomlc17.h>

static StringView toml_str_sv(Arena *arena, toml_datum_t d) {
    size_t len = d.u.str.len > 0 ? (size_t)d.u.str.len : 0;
    char *copy = ae_arena_strndup(arena, d.u.str.ptr, len);
    return (StringView){(const uint8_t *)copy, len};
}

static bool parse_os_token(StringView s, uint32_t *out_bit) {
    if (ae_string_view_equal(s, AE_STRING_VIEW_LIT("linux"))) { *out_bit = 1u << PROJECT_OS_LINUX; return true; }
    if (ae_string_view_equal(s, AE_STRING_VIEW_LIT("windows"))) { *out_bit = 1u << PROJECT_OS_WINDOWS; return true; }
    if (ae_string_view_equal(s, AE_STRING_VIEW_LIT("macos"))) { *out_bit = 1u << PROJECT_OS_MACOS; return true; }
    return false;
}

static bool parse_arch_token(StringView s, uint32_t *out_bit) {
    if (ae_string_view_equal(s, AE_STRING_VIEW_LIT("x86"))) { *out_bit = 1u << PROJECT_ARCH_X86; return true; }
    if (ae_string_view_equal(s, AE_STRING_VIEW_LIT("x86_64"))) { *out_bit = 1u << PROJECT_ARCH_X86_64; return true; }
    if (ae_string_view_equal(s, AE_STRING_VIEW_LIT("aarch64"))) { *out_bit = 1u << PROJECT_ARCH_AARCH64; return true; }
    return false;
}

static bool parse_abi_token(StringView s, uint32_t *out_bit) {
    if (ae_string_view_equal(s, AE_STRING_VIEW_LIT("gnu"))) { *out_bit = 1u << PROJECT_ABI_GNU; return true; }
    if (ae_string_view_equal(s, AE_STRING_VIEW_LIT("musl"))) { *out_bit = 1u << PROJECT_ABI_MUSL; return true; }
    if (ae_string_view_equal(s, AE_STRING_VIEW_LIT("msvc"))) { *out_bit = 1u << PROJECT_ABI_MSVC; return true; }
    if (ae_string_view_equal(s, AE_STRING_VIEW_LIT("darwin"))) { *out_bit = 1u << PROJECT_ABI_DARWIN; return true; }
    return false;
}

static bool parse_mode_token(StringView s, uint32_t *out_bit) {
    if (ae_string_view_equal(s, AE_STRING_VIEW_LIT("debug"))) { *out_bit = 1u << PROJECT_BUILD_MODE_DEBUG; return true; }
    if (ae_string_view_equal(s, AE_STRING_VIEW_LIT("release"))) { *out_bit = 1u << PROJECT_BUILD_MODE_RELEASE; return true; }
    return false;
}

static bool parse_string_or_array_mask(
    Loader *l,
    const Source *src,
    toml_datum_t d,
    bool (*parse_fn)(StringView, uint32_t *),
    uint32_t *out_mask
) {
    uint32_t mask = 0;
    if (d.type == TOML_STRING) {
        StringView sv = {(const uint8_t *)d.u.str.ptr, (size_t)d.u.str.len};
        uint32_t bit = 0;
        if (!parse_fn(sv, &bit)) {
            loader_fail(l, PROJECT_ERROR_INVALID_WHEN_CONDITION, src, line_span_in_source(src, d.lineno));
            return false;
        }
        *out_mask = bit;
        return true;
    }
    if (d.type == TOML_ARRAY) {
        if (d.u.arr.size == 0) {
            loader_fail(l, PROJECT_ERROR_INVALID_WHEN_CONDITION, src, line_span_in_source(src, d.lineno));
            return false;
        }
        for (int32_t i = 0; i < d.u.arr.size; ++i) {
            toml_datum_t el = d.u.arr.elem[i];
            if (el.type != TOML_STRING) {
                loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, el.lineno));
                return false;
            }
            StringView sv = {(const uint8_t *)el.u.str.ptr, (size_t)el.u.str.len};
            uint32_t bit = 0;
            if (!parse_fn(sv, &bit)) {
                loader_fail(l, PROJECT_ERROR_INVALID_WHEN_CONDITION, src, line_span_in_source(src, el.lineno));
                return false;
            }
            mask |= bit;
        }
        *out_mask = mask;
        return true;
    }
    loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, d.lineno));
    return false;
}

static bool parse_when_table(
    Loader *l,
    const ParsedProject *proj,
    toml_datum_t tab,
    bool inside_not,
    ParsedWhen *out
) {
    const Source *src = proj->config_source;
    memset(out, 0, sizeof(*out));

    if (tab.type != TOML_TABLE) {
        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, tab.lineno));
        return false;
    }
    if (tab.u.tab.size == 0) {
        loader_fail(l, PROJECT_ERROR_INVALID_WHEN_CONDITION, src, line_span_in_source(src, tab.lineno));
        return false;
    }
    out->present = true;

    for (int32_t i = 0; i < tab.u.tab.size; ++i) {
        StringView key = {(const uint8_t *)tab.u.tab.key[i], (size_t)tab.u.tab.len[i]};
        toml_datum_t val = tab.u.tab.value[i];
        if (ae_string_view_equal(key, AE_STRING_VIEW_LIT("os"))) {
            if (!parse_string_or_array_mask(l, src, val, parse_os_token, &out->os_mask)) return false;
        } else if (ae_string_view_equal(key, AE_STRING_VIEW_LIT("arch"))) {
            if (!parse_string_or_array_mask(l, src, val, parse_arch_token, &out->arch_mask)) return false;
        } else if (ae_string_view_equal(key, AE_STRING_VIEW_LIT("abi"))) {
            if (!parse_string_or_array_mask(l, src, val, parse_abi_token, &out->abi_mask)) return false;
        } else if (ae_string_view_equal(key, AE_STRING_VIEW_LIT("mode"))) {
            if (!parse_string_or_array_mask(l, src, val, parse_mode_token, &out->mode_mask)) return false;
        } else if (ae_string_view_equal(key, AE_STRING_VIEW_LIT("test"))) {
            if (val.type != TOML_BOOLEAN) {
                loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, val.lineno));
                return false;
            }
            out->has_test = true;
            out->test_val = val.u.boolean;
        } else if (ae_string_view_equal(key, AE_STRING_VIEW_LIT("not"))) {
            if (inside_not) {
                loader_fail(l, PROJECT_ERROR_NESTED_WHEN_NOT, src, line_span_in_source(src, val.lineno));
                return false;
            }
            ParsedWhen *sub = (ParsedWhen *)ae_arena_calloc(l->scratch, 1, sizeof(ParsedWhen));
            if (!parse_when_table(l, proj, val, true, sub)) return false;
            out->has_not = true;
            out->not_cond = sub;
        } else {
            loader_fail(l, PROJECT_ERROR_UNKNOWN_FIELD, src, line_span_in_source(src, val.lineno));
            return false;
        }
    }
    return true;
}

bool eval_when(
    const ParsedWhen *w,
    const ProjectLoadOptions *opts,
    bool is_entry
) {
    if (!w->present) {
        return true;
    }
    if (w->os_mask != 0 && (w->os_mask & (1u << opts->target.os)) == 0) return false;
    if (w->arch_mask != 0 && (w->arch_mask & (1u << opts->target.arch)) == 0) return false;
    if (w->abi_mask != 0 && (w->abi_mask & (1u << opts->target.abi)) == 0) return false;
    if (w->mode_mask != 0 && (w->mode_mask & (1u << opts->mode)) == 0) return false;
    if (w->has_test) {
        bool cur_test = (opts->kind == PROJECT_BUILD_KIND_TEST) && is_entry;
        if (cur_test != w->test_val) return false;
    }
    if (w->has_not) {
        if (eval_when(w->not_cond, opts, is_entry)) return false;
    }
    return true;
}

static bool parse_files_field(
    Loader *l,
    const Source *src,
    toml_datum_t val,
    GlobItemVector *out_files
) {
    if (val.type == TOML_STRING) {
        StringView raw = toml_str_sv(l->scratch, val);
        bool neg = false;
        StringView body = {NULL, 0};
        if (!ae_project_glob_validate(l->scratch, raw, &neg, &body)) {
            loader_fail(l, PROJECT_ERROR_INVALID_GLOB_PATTERN, src, line_span_in_source(src, val.lineno));
            return false;
        }
        glob_item_vector_push(out_files, (GlobItem){neg, body});
        return true;
    }
    if (val.type == TOML_ARRAY) {
        if (val.u.arr.size == 0) {
            loader_fail(l, PROJECT_ERROR_INVALID_FIELD_VALUE, src, line_span_in_source(src, val.lineno));
            return false;
        }
        for (int32_t i = 0; i < val.u.arr.size; ++i) {
            toml_datum_t el = val.u.arr.elem[i];
            if (el.type != TOML_STRING) {
                loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, el.lineno));
                return false;
            }
            StringView raw = toml_str_sv(l->scratch, el);
            bool neg = false;
            StringView body = {NULL, 0};
            if (!ae_project_glob_validate(l->scratch, raw, &neg, &body)) {
                loader_fail(l, PROJECT_ERROR_INVALID_GLOB_PATTERN, src, line_span_in_source(src, el.lineno));
                return false;
            }
            glob_item_vector_push(out_files, (GlobItem){neg, body});
        }
        return true;
    }
    loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, val.lineno));
    return false;
}

static bool parse_select_array(
    Loader *l,
    const ParsedProject *proj,
    toml_datum_t arr,
    bool is_copy_table,
    SelectRuleVector *out_rules
) {
    const Source *src = proj->config_source;
    if (arr.type != TOML_ARRAY) {
        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, arr.lineno));
        return false;
    }
    StringView table = l->primary.field;
    for (int32_t i = 0; i < arr.u.arr.size; ++i) {
        char *field = ae_arena_malloc(l->scratch, 64);
        snprintf(field, 64, "%s.select[%d]", (const char *)table.data, (int)i);
        l->primary.field = ae_string_view_from_cstr(field);
        toml_datum_t item = arr.u.arr.elem[i];
        if (item.type != TOML_TABLE) {
            loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, item.lineno));
            return false;
        }
        ParsedSelectRule rule;
        memset(&rule, 0, sizeof(rule));
        rule.files = glob_item_vector_make(l->scratch);
        rule.to = AE_STRING_VIEW_LIT(".");
        rule.lineno = item.lineno;
        bool has_files = false;

        for (int32_t j = 0; j < item.u.tab.size; ++j) {
            StringView k = {(const uint8_t *)item.u.tab.key[j], (size_t)item.u.tab.len[j]};
            toml_datum_t v = item.u.tab.value[j];
            if (ae_string_view_equal(k, AE_STRING_VIEW_LIT("files"))) {
                if (!parse_files_field(l, src, v, &rule.files)) return false;
                has_files = true;
            } else if (ae_string_view_equal(k, AE_STRING_VIEW_LIT("when"))) {
                if (!parse_when_table(l, proj, v, false, &rule.when)) return false;
            } else if (is_copy_table && ae_string_view_equal(k, AE_STRING_VIEW_LIT("strip_prefix"))) {
                if (v.type != TOML_STRING) {
                    loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, v.lineno));
                    return false;
                }
                StringView raw = toml_str_sv(l->scratch, v);
                if (!ae_project_normalize_rel_path(l->scratch, raw, true, &rule.strip_prefix)) {
                    loader_fail(
                        l,
                        PROJECT_ERROR_INVALID_RELATIVE_PATH,
                        src,
                        line_span_in_source(src, v.lineno)
                    );
                    return false;
                }
                rule.has_strip_prefix = true;
            } else if (is_copy_table && ae_string_view_equal(k, AE_STRING_VIEW_LIT("to"))) {
                if (v.type != TOML_STRING) {
                    loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, v.lineno));
                    return false;
                }
                StringView raw = toml_str_sv(l->scratch, v);
                if (!ae_project_normalize_rel_path(l->scratch, raw, true, &rule.to)) {
                    loader_fail(
                        l,
                        PROJECT_ERROR_INVALID_RELATIVE_PATH,
                        src,
                        line_span_in_source(src, v.lineno)
                    );
                    return false;
                }
                rule.has_to = true;
            } else {
                loader_fail(l, PROJECT_ERROR_UNKNOWN_FIELD, src, line_span_in_source(src, v.lineno));
                return false;
            }
        }
        if (!has_files) {
            loader_fail(l, PROJECT_ERROR_MISSING_REQUIRED_FIELD, src, line_span_in_source(src, item.lineno));
            return false;
        }
        if (is_copy_table) {
            bool all_negated = true;
            for (size_t fi = 0; fi < rule.files.count; ++fi) {
                if (!rule.files.data[fi].is_negated) {
                    all_negated = false;
                    break;
                }
            }
            if (all_negated && (rule.has_strip_prefix || rule.has_to)) {
                loader_fail(l, PROJECT_ERROR_INVALID_COPY_RULE, src, line_span_in_source(src, item.lineno));
                return false;
            }
        }
        select_rule_vector_push(out_rules, rule);
    }
    return true;
}

static bool parse_target_pattern(StringView s, TargetPattern *out) {
    /* Must be exact 3 segments separated by '-' */
    size_t d1 = SIZE_MAX;
    size_t d2 = SIZE_MAX;
    for (size_t i = 0; i < s.length; ++i) {
        if (s.data[i] == '-') {
            if (d1 == SIZE_MAX) d1 = i;
            else if (d2 == SIZE_MAX) d2 = i;
            else return false;
        }
    }
    if (d1 == SIZE_MAX || d2 == SIZE_MAX) {
        return false;
    }
    StringView p_os = {s.data, d1};
    StringView p_arch = {s.data + d1 + 1, d2 - d1 - 1};
    StringView p_abi = {s.data + d2 + 1, s.length - d2 - 1};

    uint32_t os_m = 0;
    uint32_t arch_m = 0;
    uint32_t abi_m = 0;

    if (ae_string_view_equal(p_os, AE_STRING_VIEW_LIT("*"))) os_m = 0xFFFFFFFFu;
    else if (!parse_os_token(p_os, &os_m)) return false;

    if (ae_string_view_equal(p_arch, AE_STRING_VIEW_LIT("*"))) arch_m = 0xFFFFFFFFu;
    else if (!parse_arch_token(p_arch, &arch_m)) return false;

    if (ae_string_view_equal(p_abi, AE_STRING_VIEW_LIT("*"))) abi_m = 0xFFFFFFFFu;
    else if (!parse_abi_token(p_abi, &abi_m)) return false;

    out->os_mask = os_m;
    out->arch_mask = arch_m;
    out->abi_mask = abi_m;
    return true;
}

static bool parse_dir_select_table(
    Loader *l,
    const ParsedProject *proj,
    toml_datum_t tab,
    bool required,
    bool is_copy_table,
    StringView *out_dir,
    SelectRuleVector *out_select
) {
    const Source *src = proj->config_source;
    if (tab.type != TOML_TABLE) {
        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, tab.lineno));
        return false;
    }
    bool got_dir = false;
    bool got_select = false;
    for (int32_t i = 0; i < tab.u.tab.size; ++i) {
        StringView k = {(const uint8_t *)tab.u.tab.key[i], (size_t)tab.u.tab.len[i]};
        toml_datum_t v = tab.u.tab.value[i];
        if (ae_string_view_equal(k, AE_STRING_VIEW_LIT("dir"))) {
            if (v.type != TOML_STRING) {
                loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, v.lineno));
                return false;
            }
            StringView raw = toml_str_sv(l->scratch, v);
            if (!ae_project_normalize_rel_path(l->scratch, raw, true, out_dir)) {
                loader_fail(
                    l,
                    PROJECT_ERROR_INVALID_RELATIVE_PATH,
                    src,
                    line_span_in_source(src, v.lineno)
                );
                return false;
            }
            got_dir = true;
        } else if (ae_string_view_equal(k, AE_STRING_VIEW_LIT("select"))) {
            select_rule_vector_clear(out_select);
            if (!parse_select_array(l, proj, v, is_copy_table, out_select)) {
                return false;
            }
            got_select = true;
        } else {
            loader_fail(l, PROJECT_ERROR_UNKNOWN_FIELD, src, line_span_in_source(src, v.lineno));
            return false;
        }
    }
    if (required && (!got_dir || !got_select)) {
        loader_fail(l, PROJECT_ERROR_MISSING_REQUIRED_FIELD, src, line_span_in_source(src, tab.lineno));
        return false;
    }
    return true;
}

static int compare_deps(const void *a, const void *b) {
    const ParsedDepDecl *da = (const ParsedDepDecl *)a;
    const ParsedDepDecl *db = (const ParsedDepDecl *)b;
    int cmp = ae_project_sv_cmp(da->key, db->key);
    if (cmp != 0) return cmp;
    if (da->rule_index < db->rule_index) return -1;
    if (da->rule_index > db->rule_index) return 1;
    return 0;
}

static bool parse_build(Loader *l, ParsedProject *proj, toml_datum_t table) {
    const Source *src = proj->config_source;
    if (table.type != TOML_TABLE) {
        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, table.lineno));
        return false;
    }
    for (int32_t i = 0; i < table.u.tab.size; ++i) {
        StringView k = {(const uint8_t *)table.u.tab.key[i], (size_t)table.u.tab.len[i]};
        set_site(l, src, dup_sv(l->scratch, k), (StringView){0});
        toml_datum_t v = table.u.tab.value[i];
        if (ae_string_view_equal(k, AE_STRING_VIEW_LIT("output"))) {
            if (v.type != TOML_STRING) {
                loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, v.lineno));
                return false;
            }
            StringView out_name = toml_str_sv(l->scratch, v);
            if (!ae_project_is_valid_output_name(out_name)) {
                loader_fail(l, PROJECT_ERROR_INVALID_OUTPUT_NAME, src, line_span_in_source(src, v.lineno));
                return false;
            }
            proj->build_output = out_name;
        } else if (ae_string_view_equal(k, AE_STRING_VIEW_LIT("dir"))) {
            if (v.type != TOML_STRING) {
                loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, v.lineno));
                return false;
            }
            StringView raw = toml_str_sv(l->scratch, v);
            if (!ae_project_normalize_rel_path(l->scratch, raw, true, &proj->build_dir)) {
                loader_fail(
                    l,
                    PROJECT_ERROR_INVALID_RELATIVE_PATH,
                    src,
                    line_span_in_source(src, v.lineno)
                );
                return false;
            }
        } else if (ae_string_view_equal(k, AE_STRING_VIEW_LIT("windows_subsystem"))) {
            if (v.type != TOML_STRING) {
                loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, v.lineno));
                return false;
            }
            StringView subsystem = toml_str_sv(l->scratch, v);
            if (ae_string_view_equal(subsystem, AE_STRING_VIEW_LIT("gui"))) {
                proj->windows_subsystem = PROJECT_WINDOWS_SUBSYSTEM_GUI;
            } else if (!ae_string_view_equal(subsystem, AE_STRING_VIEW_LIT("console"))) {
                loader_fail(l, PROJECT_ERROR_INVALID_FIELD_VALUE, src, line_span_in_source(src, v.lineno));
                return false;
            }
        } else if (ae_string_view_equal(k, AE_STRING_VIEW_LIT("supported_targets"))) {
            if (v.type != TOML_ARRAY) {
                loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, v.lineno));
                return false;
            }
            if (v.u.arr.size == 0) {
                loader_fail(l, PROJECT_ERROR_EMPTY_SUPPORTED_TARGETS, src, line_span_in_source(src, v.lineno));
                return false;
            }
            proj->has_supported_targets = true;
            for (int32_t j = 0; j < v.u.arr.size; ++j) {
                toml_datum_t el = v.u.arr.elem[j];
                if (el.type != TOML_STRING) {
                    loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, el.lineno));
                    return false;
                }
                TargetPattern tp = {0, 0, 0};
                if (!parse_target_pattern((StringView){(const uint8_t *)el.u.str.ptr, (size_t)el.u.str.len}, &tp)) {
                    loader_fail(l, PROJECT_ERROR_INVALID_TARGET_PATTERN, src, line_span_in_source(src, el.lineno));
                    return false;
                }
                target_pat_vector_push(&proj->supported_targets, tp);
            }
        } else {
            loader_fail(l, PROJECT_ERROR_UNKNOWN_FIELD, src, line_span_in_source(src, v.lineno));
            return false;
        }
    }
    return true;
}

static bool parse_doc(Loader *l, ParsedProject *proj, toml_datum_t table) {
    const Source *src = proj->config_source;
    if (table.type != TOML_TABLE) {
        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, table.lineno));
        return false;
    }
    for (int32_t i = 0; i < table.u.tab.size; ++i) {
        StringView k = {(const uint8_t *)table.u.tab.key[i], (size_t)table.u.tab.len[i]};
        set_site(l, src, dup_sv(l->scratch, k), (StringView){0});
        toml_datum_t v = table.u.tab.value[i];
        if (ae_string_view_equal(k, AE_STRING_VIEW_LIT("output"))) {
            if (v.type != TOML_STRING) {
                loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, v.lineno));
                return false;
            }
            StringView raw = toml_str_sv(l->scratch, v);
            if (!ae_project_normalize_rel_path(l->scratch, raw, false, &proj->doc_output)) {
                loader_fail(
                    l,
                    PROJECT_ERROR_INVALID_RELATIVE_PATH,
                    src,
                    line_span_in_source(src, v.lineno)
                );
                return false;
            }
        } else {
            loader_fail(l, PROJECT_ERROR_UNKNOWN_FIELD, src, line_span_in_source(src, v.lineno));
            return false;
        }
    }
    return true;
}

static bool parse_dependencies(Loader *l, ParsedProject *proj, toml_datum_t table) {
    const Source *src = proj->config_source;
    if (table.type != TOML_TABLE) {
        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, table.lineno));
        return false;
    }
    bool got_select = false;
    for (int32_t i = 0; i < table.u.tab.size; ++i) {
        StringView k = {(const uint8_t *)table.u.tab.key[i], (size_t)table.u.tab.len[i]};
        toml_datum_t v = table.u.tab.value[i];
        if (!ae_string_view_equal(k, AE_STRING_VIEW_LIT("select"))) {
            set_site(l, src, dup_sv(l->scratch, k), (StringView){0});
            loader_fail(l, PROJECT_ERROR_UNKNOWN_FIELD, src, line_span_in_source(src, v.lineno));
            return false;
        }
        if (v.type != TOML_ARRAY) {
            loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, v.lineno));
            return false;
        }
        dep_decl_vector_clear(&proj->deps);
        for (int32_t ri = 0; ri < v.u.arr.size; ++ri) {
            char *field = ae_arena_malloc(l->scratch, 64);
            snprintf(field, 64, "dependency.select[%d]", (int)ri);
            set_site(l, src, ae_string_view_from_cstr(field), (StringView){0});
            toml_datum_t item = v.u.arr.elem[ri];
            if (item.type != TOML_TABLE) {
                loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, item.lineno));
                return false;
            }
            ParsedDepDecl dep;
            memset(&dep, 0, sizeof(dep));
            dep.rule_index = (size_t)ri;
            dep.lineno = item.lineno;
            bool has_key = false;
            bool has_path = false;

            for (int32_t j = 0; j < item.u.tab.size; ++j) {
                StringView rk = {(const uint8_t *)item.u.tab.key[j], (size_t)item.u.tab.len[j]};
                toml_datum_t rv = item.u.tab.value[j];
                if (ae_string_view_equal(rk, AE_STRING_VIEW_LIT("key"))) {
                    if (rv.type != TOML_STRING) {
                        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, rv.lineno));
                        return false;
                    }
                    StringView dep_key = toml_str_sv(l->scratch, rv);
                    if (!ae_project_is_valid_ident(dep_key) || ae_project_is_keyword(dep_key)) {
                        loader_fail(l, PROJECT_ERROR_INVALID_DEPENDENCY_KEY, src, line_span_in_source(src, rv.lineno));
                        return false;
                    }
                    dep.key = dep_key;
                    has_key = true;
                } else if (ae_string_view_equal(rk, AE_STRING_VIEW_LIT("path")) ||
                           ae_string_view_equal(rk, AE_STRING_VIEW_LIT("repo"))) {
                    if (has_path) {
                        loader_fail(l, PROJECT_ERROR_DEPENDENCY_LOCATION, src, line_span_in_source(src, rv.lineno));
                        return false;
                    }
                    if (rv.type != TOML_STRING) {
                        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, rv.lineno));
                        return false;
                    }
                    dep.raw_path = toml_str_sv(l->scratch, rv);
                    dep.repo = ae_string_view_equal(rk, AE_STRING_VIEW_LIT("repo"));
                    if (dep.repo && !ae_project_normalize_rel_path(l->scratch, dep.raw_path, false,
                                                                   &dep.raw_path)) {
                        loader_fail(l, PROJECT_ERROR_INVALID_REPO_PATH, src, line_span_in_source(src, rv.lineno));
                        return false;
                    }
                    if (!valid_location(dep.raw_path)) {
                        loader_fail(l, PROJECT_ERROR_INVALID_PATH, src, line_span_in_source(src, rv.lineno));
                        return false;
                    }
                    has_path = true;
                } else if (ae_string_view_equal(rk, AE_STRING_VIEW_LIT("when"))) {
                    if (!parse_when_table(l, proj, rv, false, &dep.when)) {
                        return false;
                    }
                } else {
                    loader_fail(l, PROJECT_ERROR_UNKNOWN_FIELD, src, line_span_in_source(src, rv.lineno));
                    return false;
                }
            }
            if (!has_key) {
                loader_fail(l, PROJECT_ERROR_MISSING_REQUIRED_FIELD, src, line_span_in_source(src, item.lineno));
                return false;
            }
            if (!has_path) {
                loader_fail(l, PROJECT_ERROR_DEPENDENCY_LOCATION, src, line_span_in_source(src, item.lineno));
                return false;
            }
            dep_decl_vector_push(&proj->deps, dep);
        }
        got_select = true;
    }
    if (!got_select) {
        loader_fail(l, PROJECT_ERROR_MISSING_REQUIRED_FIELD, src, line_span_in_source(src, table.lineno));
        return false;
    }
    return true;
}

static bool parse_embeds(Loader *l, ParsedProject *proj, toml_datum_t tab) {
    const Source *src = proj->config_source;
    if (tab.type != TOML_TABLE) {
        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, tab.lineno));
        return false;
    }
    bool got_select = false;
    for (int32_t i = 0; i < tab.u.tab.size; ++i) {
        StringView k = {(const uint8_t *)tab.u.tab.key[i], (size_t)tab.u.tab.len[i]};
        toml_datum_t v = tab.u.tab.value[i];
        if (!ae_string_view_equal(k, AE_STRING_VIEW_LIT("select"))) {
            loader_fail(l, PROJECT_ERROR_UNKNOWN_FIELD, src, line_span_in_source(src, v.lineno));
            return false;
        }
        if (v.type != TOML_ARRAY) {
            loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, v.lineno));
            return false;
        }
        embed_decl_vector_clear(&proj->embeds);
        for (int32_t ri = 0; ri < v.u.arr.size; ++ri) {
            char *field = ae_arena_malloc(l->scratch, 64);
            snprintf(field, 64, "embed.select[%d]", (int)ri);
            l->primary.field = ae_string_view_from_cstr(field);
            toml_datum_t item = v.u.arr.elem[ri];
            if (item.type != TOML_TABLE) {
                loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, item.lineno));
                return false;
            }
            ParsedEmbedDecl em;
            memset(&em, 0, sizeof(em));
            em.lineno = item.lineno;
            bool has_key = false;
            bool has_path = false;
            for (int32_t j = 0; j < item.u.tab.size; ++j) {
                StringView rk = {(const uint8_t *)item.u.tab.key[j], (size_t)item.u.tab.len[j]};
                toml_datum_t rv = item.u.tab.value[j];
                if (ae_string_view_equal(rk, AE_STRING_VIEW_LIT("key"))) {
                    if (rv.type != TOML_STRING) {
                        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, rv.lineno));
                        return false;
                    }
                    StringView em_key = toml_str_sv(l->scratch, rv);
                    if (!ae_project_is_valid_ident(em_key)) {
                        loader_fail(l, PROJECT_ERROR_INVALID_EMBED_KEY, src, line_span_in_source(src, rv.lineno));
                        return false;
                    }
                    em.key = em_key;
                    has_key = true;
                } else if (ae_string_view_equal(rk, AE_STRING_VIEW_LIT("path"))) {
                    if (rv.type != TOML_STRING) {
                        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, rv.lineno));
                        return false;
                    }
                    StringView raw = toml_str_sv(l->scratch, rv);
                    if (!ae_project_normalize_rel_path(l->scratch, raw, false, &em.norm_rel_path)) {
                        loader_fail(
                            l,
                            PROJECT_ERROR_INVALID_RELATIVE_PATH,
                            src,
                            line_span_in_source(src, rv.lineno)
                        );
                        return false;
                    }
                    has_path = true;
                } else if (ae_string_view_equal(rk, AE_STRING_VIEW_LIT("when"))) {
                    if (!parse_when_table(l, proj, rv, false, &em.when)) {
                        return false;
                    }
                } else {
                    loader_fail(l, PROJECT_ERROR_UNKNOWN_FIELD, src, line_span_in_source(src, rv.lineno));
                    return false;
                }
            }
            if (!has_key || !has_path) {
                loader_fail(l, PROJECT_ERROR_MISSING_REQUIRED_FIELD, src, line_span_in_source(src, item.lineno));
                return false;
            }
            embed_decl_vector_push(&proj->embeds, em);
        }
        got_select = true;
    }
    if (!got_select) {
        loader_fail(l, PROJECT_ERROR_MISSING_REQUIRED_FIELD, src, line_span_in_source(src, tab.lineno));
        return false;
    }
    return true;
}

static bool parse_libraries(Loader *l, ParsedProject *proj, toml_datum_t tab) {
    const Source *src = proj->config_source;
    if (tab.type != TOML_TABLE) {
        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, tab.lineno));
        return false;
    }
    bool got_select = false;
    for (int32_t i = 0; i < tab.u.tab.size; ++i) {
        StringView k = {(const uint8_t *)tab.u.tab.key[i], (size_t)tab.u.tab.len[i]};
        toml_datum_t v = tab.u.tab.value[i];
        if (!ae_string_view_equal(k, AE_STRING_VIEW_LIT("select"))) {
            loader_fail(l, PROJECT_ERROR_UNKNOWN_FIELD, src, line_span_in_source(src, v.lineno));
            return false;
        }
        if (v.type != TOML_ARRAY) {
            loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, v.lineno));
            return false;
        }
        lib_rule_vector_clear(&proj->libraries_select);
        for (int32_t ri = 0; ri < v.u.arr.size; ++ri) {
            char *field = ae_arena_malloc(l->scratch, 64);
            snprintf(field, 64, "library.select[%d]", (int)ri);
            l->primary.field = ae_string_view_from_cstr(field);
            toml_datum_t item = v.u.arr.elem[ri];
            if (item.type != TOML_TABLE) {
                loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, item.lineno));
                return false;
            }
            ParsedLibraryRule rule;
            memset(&rule, 0, sizeof(rule));
            rule.lineno = item.lineno;
            bool has_kind = false;
            bool has_path = false;
            bool has_system = false;

            for (int32_t j = 0; j < item.u.tab.size; ++j) {
                StringView rk = {(const uint8_t *)item.u.tab.key[j], (size_t)item.u.tab.len[j]};
                toml_datum_t rv = item.u.tab.value[j];
                if (ae_string_view_equal(rk, AE_STRING_VIEW_LIT("key"))) {
                    if (rv.type != TOML_STRING) {
                        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, rv.lineno));
                        return false;
                    }
                    StringView key_sv = toml_str_sv(l->scratch, rv);
                    if (!ae_project_is_valid_ident(key_sv) || ae_project_is_keyword(key_sv)) {
                        loader_fail(l, PROJECT_ERROR_INVALID_LIBRARY_KEY, src, line_span_in_source(src, rv.lineno));
                        return false;
                    }
                    rule.key = key_sv;
                } else if (ae_string_view_equal(rk, AE_STRING_VIEW_LIT("kind"))) {
                    if (rv.type != TOML_STRING) {
                        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, rv.lineno));
                        return false;
                    }
                    StringView kind_sv = toml_str_sv(l->scratch, rv);
                    if (ae_string_view_equal(kind_sv, AE_STRING_VIEW_LIT("static"))) {
                        rule.kind = PROJECT_LIBRARY_STATIC;
                    } else if (ae_string_view_equal(kind_sv, AE_STRING_VIEW_LIT("dynamic"))) {
                        rule.kind = PROJECT_LIBRARY_DYNAMIC;
                    } else if (ae_string_view_equal(kind_sv, AE_STRING_VIEW_LIT("framework"))) {
                        rule.kind = PROJECT_LIBRARY_FRAMEWORK;
                    } else {
                        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_VALUE, src, line_span_in_source(src, rv.lineno));
                        return false;
                    }
                    rule.kind_lineno = rv.lineno;
                    has_kind = true;
                } else if (ae_string_view_equal(rk, AE_STRING_VIEW_LIT("path"))) {
                    if (rv.type != TOML_STRING) {
                        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, rv.lineno));
                        return false;
                    }
                    StringView raw = toml_str_sv(l->scratch, rv);
                    if (!ae_project_normalize_rel_path(l->scratch, raw, false, &rule.norm_rel_path)) {
                        loader_fail(
                            l,
                            PROJECT_ERROR_INVALID_RELATIVE_PATH,
                            src,
                            line_span_in_source(src, rv.lineno)
                        );
                        return false;
                    }
                    has_path = true;
                } else if (ae_string_view_equal(rk, AE_STRING_VIEW_LIT("system"))) {
                    if (rv.type != TOML_STRING) {
                        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, rv.lineno));
                        return false;
                    }
                    StringView name = toml_str_sv(l->scratch, rv);
                    if (!ae_project_is_valid_system_lib_name(name)) {
                        loader_fail(l, PROJECT_ERROR_INVALID_SYSTEM_LIBRARY_NAME, src, line_span_in_source(src, rv.lineno));
                        return false;
                    }
                    rule.system_name = name;
                    has_system = true;
                } else if (ae_string_view_equal(rk, AE_STRING_VIEW_LIT("when"))) {
                    if (!parse_when_table(l, proj, rv, false, &rule.when)) return false;
                } else {
                    loader_fail(l, PROJECT_ERROR_UNKNOWN_FIELD, src, line_span_in_source(src, rv.lineno));
                    return false;
                }
            }
            if (!has_kind) {
                loader_fail(l, PROJECT_ERROR_MISSING_REQUIRED_FIELD, src, line_span_in_source(src, item.lineno));
                return false;
            }
            if (has_path == has_system) {
                loader_fail(l, PROJECT_ERROR_INVALID_LIBRARY_RULE, src, line_span_in_source(src, item.lineno));
                return false;
            }
            if (rule.kind == PROJECT_LIBRARY_FRAMEWORK && has_path) {
                loader_fail(l, PROJECT_ERROR_INVALID_LIBRARY_RULE, src, line_span_in_source(src, item.lineno));
                return false;
            }
            rule.source = has_path ? PROJECT_LIBRARY_SOURCE_PATH : PROJECT_LIBRARY_SOURCE_SYSTEM;
            lib_rule_vector_push(&proj->libraries_select, rule);
        }
        got_select = true;
    }
    if (!got_select) {
        loader_fail(l, PROJECT_ERROR_MISSING_REQUIRED_FIELD, src, line_span_in_source(src, tab.lineno));
        return false;
    }
    return true;
}

static bool parse_copy_to_output(Loader *l, ParsedProject *proj, toml_datum_t tab) {
    const Source *src = proj->config_source;
    if (tab.type != TOML_TABLE) {
        loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, tab.lineno));
        return false;
    }
    bool got_select = false;
    for (int32_t i = 0; i < tab.u.tab.size; ++i) {
        StringView k = {(const uint8_t *)tab.u.tab.key[i], (size_t)tab.u.tab.len[i]};
        toml_datum_t v = tab.u.tab.value[i];
        if (!ae_string_view_equal(k, AE_STRING_VIEW_LIT("select"))) {
            loader_fail(l, PROJECT_ERROR_UNKNOWN_FIELD, src, line_span_in_source(src, v.lineno));
            return false;
        }
        select_rule_vector_clear(&proj->copy_select);
        if (!parse_select_array(l, proj, v, true, &proj->copy_select)) {
            return false;
        }
        got_select = true;
    }
    if (!got_select) {
        loader_fail(l, PROJECT_ERROR_MISSING_REQUIRED_FIELD, src, line_span_in_source(src, tab.lineno));
        return false;
    }
    return true;
}

static bool check_static_prefixes_against_build_dir(
    Loader *l,
    const ParsedProject *proj,
    const char *table_name,
    size_t rule_idx,
    int32_t lineno,
    const GlobItemVector *files
) {
    const Source *src = proj->config_source;
    for (size_t fi = 0; fi < files->count; ++fi) {
        if (files->data[fi].is_negated) continue;
        StringView pfx = ae_project_glob_literal_prefix(files->data[fi].body);
        if (pfx.length > 0 && ae_project_path_is_within(proj->build_dir, pfx)) {
            char *field = ae_arena_malloc(l->scratch, 64);
            snprintf(field, 64, "%s.select[%zu]", table_name, rule_idx);
            set_site(l, src, ae_string_view_from_cstr(field), pfx);
            l->related = (ProjectErrorSite){l->primary.config_path, AE_STRING_VIEW_LIT("build.dir"), proj->build_dir};
            loader_fail(l, PROJECT_ERROR_DIRECTORY_OVERLAP, src, line_span_in_source(src, lineno));
            return false;
        }
    }
    return true;
}

static bool parse_config(Loader *l, ParsedProject *proj, toml_datum_t top) {
    const Source *src = proj->config_source;
    for (int32_t i = 0; i < top.u.tab.size; ++i) {
        StringView key = {(const uint8_t *)top.u.tab.key[i], (size_t)top.u.tab.len[i]};
        toml_datum_t table = top.u.tab.value[i];
        set_site(l, src, dup_sv(l->scratch, key), (StringView){0});
        if (ae_string_view_equal(key, AE_STRING_VIEW_LIT("project"))) {
            if (table.type != TOML_TABLE) {
                loader_fail(l, PROJECT_ERROR_INVALID_FIELD_TYPE, src, line_span_in_source(src, table.lineno));
                return false;
            }
            for (int32_t j = 0; j < table.u.tab.size; ++j) {
                StringView pk = {(const uint8_t *)table.u.tab.key[j], (size_t)table.u.tab.len[j]};
                toml_datum_t pv = table.u.tab.value[j];
                if (ae_string_view_equal(pk, AE_STRING_VIEW_LIT("name")) && pv.type == TOML_STRING) {
                    proj->name = toml_str_sv(l->scratch, pv);
                } else if (ae_string_view_equal(pk, AE_STRING_VIEW_LIT("version")) && pv.type == TOML_STRING) {
                    proj->version = toml_str_sv(l->scratch, pv);
                }
            }
        } else if (ae_string_view_equal(key, AE_STRING_VIEW_LIT("build"))) {
            if (!parse_build(l, proj, table)) return false;
        } else if (ae_string_view_equal(key, AE_STRING_VIEW_LIT("doc"))) {
            if (!parse_doc(l, proj, table)) return false;
        } else if (ae_string_view_equal(key, AE_STRING_VIEW_LIT("dependency"))) {
            if (!parse_dependencies(l, proj, table)) return false;
        } else if (ae_string_view_equal(key, AE_STRING_VIEW_LIT("embed"))) {
            if (!parse_embeds(l, proj, table)) return false;
        } else if (ae_string_view_equal(key, AE_STRING_VIEW_LIT("source"))) {
            if (!parse_dir_select_table(l, proj, table, false, false, &proj->sources_dir, &proj->sources_select)) return false;
        } else if (ae_string_view_equal(key, AE_STRING_VIEW_LIT("test"))) {
            proj->has_test_table = true;
            if (!parse_dir_select_table(l, proj, table, false, false, &proj->tests_dir, &proj->tests_select)) return false;
        } else if (ae_string_view_equal(key, AE_STRING_VIEW_LIT("library"))) {
            if (!parse_libraries(l, proj, table)) return false;
        } else if (ae_string_view_equal(key, AE_STRING_VIEW_LIT("copy_to_output"))) {
            if (!parse_copy_to_output(l, proj, table)) return false;
        } else {
            loader_fail(l, PROJECT_ERROR_UNKNOWN_TOP_LEVEL_KEY, src, line_span_in_source(src, table.lineno));
            return false;
        }
    }

    const StringView dirs[] = {proj->sources_dir, proj->tests_dir};
    const StringView fields[] = {AE_STRING_VIEW_LIT("source.dir"), AE_STRING_VIEW_LIT("test.dir")};
    for (size_t i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i) {
        if (dirs[i].length && ae_project_dirs_overlap(proj->build_dir, dirs[i])) {
            set_site(l, src, fields[i], dirs[i]);
            l->related = (ProjectErrorSite){l->primary.config_path, AE_STRING_VIEW_LIT("build.dir"), proj->build_dir};
            loader_fail(l, PROJECT_ERROR_DIRECTORY_OVERLAP, src, (Span){0});
            return false;
        }
        if (dirs[i].length && ae_project_dirs_overlap(proj->doc_output, dirs[i])) {
            set_site(l, src, fields[i], dirs[i]);
            l->related = (ProjectErrorSite){l->primary.config_path, AE_STRING_VIEW_LIT("doc.output"), proj->doc_output};
            loader_fail(l, PROJECT_ERROR_DIRECTORY_OVERLAP, src, (Span){0});
            return false;
        }
    }
    if (ae_project_dirs_overlap(proj->build_dir, proj->doc_output)) {
        set_site(l, src, AE_STRING_VIEW_LIT("doc.output"), proj->doc_output);
        l->related = (ProjectErrorSite){l->primary.config_path, AE_STRING_VIEW_LIT("build.dir"), proj->build_dir};
        loader_fail(l, PROJECT_ERROR_DIRECTORY_OVERLAP, src, (Span){0});
        return false;
    }
    for (size_t i = 0; i < proj->embeds.count; ++i) {
        const ParsedEmbedDecl *e = &proj->embeds.data[i];
        if (ae_project_path_is_within(proj->build_dir, e->norm_rel_path)) {
            char *field = ae_arena_malloc(l->scratch, 64);
            snprintf(field, 64, "embed.select[%zu]", i);
            set_site(l, src, ae_string_view_from_cstr(field), e->norm_rel_path);
            l->related = (ProjectErrorSite){l->primary.config_path, AE_STRING_VIEW_LIT("build.dir"), proj->build_dir};
            loader_fail(l, PROJECT_ERROR_DIRECTORY_OVERLAP, src, line_span_in_source(src, e->lineno));
            return false;
        }
    }
    for (size_t i = 0; i < proj->libraries_select.count; ++i) {
        const ParsedLibraryRule *rule = &proj->libraries_select.data[i];
        if (rule->source == PROJECT_LIBRARY_SOURCE_PATH &&
            ae_project_path_is_within(proj->build_dir, rule->norm_rel_path)) {
            char *field = ae_arena_malloc(l->scratch, 64);
            snprintf(field, 64, "library.select[%zu]", i);
            set_site(l, src, ae_string_view_from_cstr(field), rule->norm_rel_path);
            l->related = (ProjectErrorSite){l->primary.config_path, AE_STRING_VIEW_LIT("build.dir"), proj->build_dir};
            loader_fail(l, PROJECT_ERROR_DIRECTORY_OVERLAP, src, line_span_in_source(src, rule->lineno));
            return false;
        }
    }
    for (size_t i = 0; i < proj->copy_select.count; ++i) {
        const ParsedSelectRule *rule = &proj->copy_select.data[i];
        if (!check_static_prefixes_against_build_dir(l, proj, "copy_to_output", i, rule->lineno, &rule->files)) {
            return false;
        }
    }
    if (proj->deps.count > 1) {
        qsort(proj->deps.data, proj->deps.count, sizeof(ParsedDepDecl), compare_deps);
    }
    return true;
}

static int find_loaded_project_by_root(const Loader *l, StringView root_dir) {
    for (size_t i = 0; i < l->loaded.count; ++i) {
        if (ae_project_path_equal_host(l->loaded.data[i]->root_dir, root_dir)) {
            return (int)i;
        }
    }
    return -1;
}

int load_and_parse_project(Loader *l, const char *raw_config_path, bool is_entry) {
    StringView raw_sv = ae_string_view_from_cstr(raw_config_path);
    if (is_entry) l->primary.config_path = raw_sv;
    if (raw_sv.length == 0) {
        loader_fail(l, is_entry ? PROJECT_ERROR_INVALID_CONFIG_PATH : PROJECT_ERROR_DEPENDENCY_NOT_FOUND, NULL, (Span){0, 0});
        return -1;
    }
    StringView base = ae_project_path_basename(raw_sv);
    if (!ae_string_view_equal(base, AE_STRING_VIEW_LIT("project.ae.toml"))) {
        loader_fail(l, PROJECT_ERROR_INVALID_CONFIG_PATH, NULL, (Span){0, 0});
        return -1;
    }
    if (!ae_project_fs_is_regular_file(raw_config_path)) {
        loader_fail(l, is_entry ? PROJECT_ERROR_CONFIG_NOT_FOUND : PROJECT_ERROR_DEPENDENCY_NOT_FOUND, NULL, (Span){0, 0});
        return -1;
    }

    StringView parent = dup_sv(l->scratch, ae_project_path_dirname(raw_sv));
    StringView root_dir;
    if (!ae_project_fs_realpath(l->scratch, (const char *)parent.data, &root_dir)) {
        loader_fail(l, PROJECT_ERROR_CONFIG_READ_FAILED, NULL, (Span){0, 0});
        return -1;
    }
    StringView real_cfg = ae_project_path_join(l->scratch, root_dir, base);
    l->primary = (ProjectErrorSite){.config_path = real_cfg};
    int existing = find_loaded_project_by_root(l, root_dir);
    if (existing >= 0) {
        return existing;
    }

    const Source *src = ae_source_manager_find_file(l->sm, (const char *)real_cfg.data);
    if (src == NULL) {
        src = ae_project_fs_load_config(l->scratch, l->sm, (const char *)real_cfg.data);
    }
    if (src == NULL) {
        loader_fail(l, PROJECT_ERROR_CONFIG_READ_FAILED, NULL, (Span){0, 0});
        return -1;
    }

    if (!ae_project_is_valid_utf8(src->content.data, src->content.length)) {
        loader_fail(l, PROJECT_ERROR_INVALID_UTF8, src, (Span){0, 0});
        return -1;
    }
    if (src->content.length > (size_t)INT_MAX) {
        loader_fail(l, PROJECT_ERROR_CONFIG_READ_FAILED, src, (Span){0, 0});
        return -1;
    }

    if (src->content.length && memchr(src->content.data, 0, src->content.length)) {
        loader_fail(l, PROJECT_ERROR_TOML_SYNTAX, src, (Span){0});
        return -1;
    }
    /* SourceManager has already stripped at most one leading UTF-8 BOM.
     * Any remaining leading BOM is a second BOM and must be rejected as TOML syntax error
     * before toml_parse(), which would otherwise strip another leading BOM. */
    if (src->content.length >= 3 && src->content.data[0] == 0xEF &&
        src->content.data[1] == 0xBB && src->content.data[2] == 0xBF) {
        loader_fail(l, PROJECT_ERROR_TOML_SYNTAX, src, ae_span_make(0, 3));
        return -1;
    }
    toml_result_t parsed = toml_parse((const char *)src->content.data, (int)src->content.length);
    if (!parsed.ok) {
        loader_fail(l, PROJECT_ERROR_TOML_SYNTAX, src, (Span){0, 0});
        toml_free(parsed);
        return -1;
    }

    ParsedProject *proj = (ParsedProject *)ae_arena_calloc(l->scratch, 1, sizeof(ParsedProject));
    proj->config_source = src;
    proj->root_dir = root_dir;
    proj->doc_output = AE_STRING_VIEW_LIT("doc");
    proj->build_output = AE_STRING_VIEW_LIT("output");
    proj->build_dir = AE_STRING_VIEW_LIT("build");
    proj->supported_targets = target_pat_vector_make(l->scratch);
    proj->deps = dep_decl_vector_make(l->scratch);
    proj->embeds = embed_decl_vector_make(l->scratch);
    proj->sources_dir = AE_STRING_VIEW_LIT("src");
    proj->sources_select = select_rule_vector_make(l->scratch);
    proj->tests_dir = AE_STRING_VIEW_LIT("test");
    proj->tests_select = select_rule_vector_make(l->scratch);
    proj->libraries_select = lib_rule_vector_make(l->scratch);
    proj->copy_select = select_rule_vector_make(l->scratch);
    proj->active_deps = active_dep_vector_make(l->scratch);

    /* Default source.select matches all .ae files recursively */
    {
        ParsedSelectRule def_rule;
        memset(&def_rule, 0, sizeof(def_rule));
        def_rule.files = glob_item_vector_make(l->scratch);
        glob_item_vector_push(&def_rule.files, (GlobItem){false, AE_STRING_VIEW_LIT("**/*.ae")});
        select_rule_vector_push(&proj->sources_select, def_rule);
    }

    /* Default test.select matches all *.test.ae files recursively */
    {
        ParsedSelectRule def_test_rule;
        memset(&def_test_rule, 0, sizeof(def_test_rule));
        def_test_rule.files = glob_item_vector_make(l->scratch);
        glob_item_vector_push(&def_test_rule.files, (GlobItem){false, AE_STRING_VIEW_LIT("**/*.test.ae")});
        select_rule_vector_push(&proj->tests_select, def_test_rule);
    }

    bool valid = parse_config(l, proj, parsed.toptab);
    toml_free(parsed);
    if (!valid) return -1;
    if (l->loaded.count >= INT_MAX) abort();
    int idx = (int)l->loaded.count;
    parsed_proj_vector_push(&l->loaded, proj);
    return idx;
}
