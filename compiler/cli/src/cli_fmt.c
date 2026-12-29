#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <fcntl.h>
#include <io.h>
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#endif

#include "cli_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct FmtPathEntry {
    char *abs_path;
    char *display_path;
} FmtPathEntry;

typedef struct FmtPathVec {
    FmtPathEntry *data;
    size_t count;
    size_t cap;
} FmtPathVec;

static void fpv_push(FmtPathVec *v, char *abs_path, char *display_path) {
    if (v->count == v->cap) {
        size_t ncap = (v->cap == 0u) ? 32u : (v->cap * 2u);
        FmtPathEntry *nd = (FmtPathEntry *)ae_malloc(ncap * sizeof(FmtPathEntry));
        if (v->count > 0u) memcpy(nd, v->data, v->count * sizeof(FmtPathEntry));
        ae_free(v->data);
        v->data = nd;
        v->cap = ncap;
    }
    v->data[v->count].abs_path = abs_path;
    v->data[v->count].display_path = display_path;
    v->count += 1u;
}

static bool has_ae_extension(const char *name) {
    size_t len = strlen(name);
    return len > 3u && strcmp(name + len - 3u, ".ae") == 0;
}

static bool should_skip_dir_name(const char *name) {
    if (name[0] == '.') return true; /* Skip '.', '..', '.git', hidden dirs */
    if (strcmp(name, "build") == 0) return true;
    return false;
}

static int cmp_fmt_path_entry(const void *a, const void *b) {
    const FmtPathEntry *ea = (const FmtPathEntry *)a;
    const FmtPathEntry *eb = (const FmtPathEntry *)b;
    return strcmp(ea->abs_path, eb->abs_path);
}

static void collect_dir_ae_files(
    Arena *arena,
    FmtPathVec *out,
    const char *dir_abs,
    const char *dir_disp,
    bool skip_subprojects,
    bool is_root
) {
    if (!is_root && skip_subprojects) {
        char *sub_cfg = cli_path_join(arena, dir_abs, "project.ae.toml");
        if (cli_file_exists(sub_cfg)) return;
    }

#ifdef _WIN32
    char *pat = cli_path_join(arena, dir_abs, "*");
    int wlen = MultiByteToWideChar(CP_UTF8, 0, pat, -1, NULL, 0);
    if (wlen <= 0) return;
    wchar_t *wpat = (wchar_t *)ae_malloc((size_t)wlen * sizeof(wchar_t));
    MultiByteToWideChar(CP_UTF8, 0, pat, -1, wpat, wlen);

    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(wpat, &fd);
    ae_free(wpat);
    if (h == INVALID_HANDLE_VALUE) return;

    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
        int ulen = WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, NULL, 0, NULL, NULL);
        if (ulen <= 0) continue;
        char *name = (char *)ae_arena_calloc(arena, (size_t)ulen, 1u);
        WideCharToMultiByte(CP_UTF8, 0, fd.cFileName, -1, name, ulen, NULL, NULL);

        char *child_abs = cli_path_join(arena, dir_abs, name);
        char *child_disp = (dir_disp != NULL && dir_disp[0] != '\0' && strcmp(dir_disp, ".") != 0)
                               ? cli_path_join(arena, dir_disp, name)
                               : name;

        bool is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        bool is_reparse = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        if (is_dir) {
            if (!is_reparse && !should_skip_dir_name(name)) {
                collect_dir_ae_files(arena, out, child_abs, child_disp, skip_subprojects, false);
            }
        } else if (has_ae_extension(name)) {
            fpv_push(out, child_abs, child_disp);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
#else
    DIR *d = opendir(dir_abs);
    if (d == NULL) return;
    struct dirent *ent;
    while ((ent = readdir(d)) != NULL) {
        const char *name = ent->d_name;
        if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0) continue;

        char *child_abs = cli_path_join(arena, dir_abs, name);
        char *child_disp = (dir_disp != NULL && dir_disp[0] != '\0' && strcmp(dir_disp, ".") != 0)
                               ? cli_path_join(arena, dir_disp, name)
                               : cli_arena_strdup(arena, name);

        struct stat st;
        if (lstat(child_abs, &st) != 0) continue;
        if (S_ISDIR(st.st_mode)) {
            if (!should_skip_dir_name(name)) {
                collect_dir_ae_files(arena, out, child_abs, child_disp, skip_subprojects, false);
            }
        } else if (S_ISREG(st.st_mode) && has_ae_extension(name)) {
            fpv_push(out, child_abs, child_disp);
        }
    }
    closedir(d);
#endif
}

static uint8_t *read_all_stream(Arena *arena, FILE *fp, size_t *out_len) {
    size_t cap = 4096u;
    size_t len = 0u;
    uint8_t *buf = (uint8_t *)ae_malloc(cap);
    for (;;) {
        if (len == cap) {
            cap *= 2u;
            uint8_t *nb = (uint8_t *)ae_malloc(cap);
            memcpy(nb, buf, len);
            ae_free(buf);
            buf = nb;
        }
        size_t got = fread(buf + len, 1u, cap - len, fp);
        len += got;
        if (got == 0u) break;
    }
    uint8_t *res = (len > 0u) ? (uint8_t *)ae_arena_memdup(arena, buf, len) : NULL;
    ae_free(buf);
    *out_len = len;
    return res;
}

int cli_run_fmt_cmd(
    Arena *arena,
    const CliOptions *opts,
    const CliEnv *env,
    CliDiagContext *dctx
) {
    FILE *out = (env->out_stream != NULL) ? env->out_stream : stdout;

    /* Mode 1: --stdin */
    if (opts->fmt_stdin) {
        FILE *in = (env->in_stream != NULL) ? env->in_stream : stdin;
#ifdef _WIN32
        int prev_in_mode = -1;
        int prev_out_mode = -1;
        if (in == stdin) {
            prev_in_mode = _setmode(_fileno(stdin), _O_BINARY);
        }
        if (out == stdout) {
            prev_out_mode = _setmode(_fileno(stdout), _O_BINARY);
        }
#endif
        size_t len = 0u;
        uint8_t *bytes = read_all_stream(arena, in, &len);
        SourceManager *sm = ae_source_manager_create();
        const Source *src = ae_source_manager_add_buffer(sm, "<stdin>", (StringView){bytes, len});
        CliDisplayMapEntry dm = {src, "<stdin>"};
        dctx->display_map = &dm;
        dctx->display_map_count = 1u;

        FmtResult fr = ae_fmt_source(src, arena);
        int rc = 0;
        if (!fr.ok) {
            cli_diag_emit_slice(dctx, fr.diagnostics);
            rc = 1;
        } else if (fr.formatted.length > 0u && fr.formatted.data != NULL) {
            (void)fwrite(fr.formatted.data, 1u, fr.formatted.length, out);
            (void)fflush(out);
        }
#ifdef _WIN32
        if (prev_out_mode != -1) {
            (void)_setmode(_fileno(stdout), prev_out_mode);
        }
        if (prev_in_mode != -1) {
            (void)_setmode(_fileno(stdin), prev_in_mode);
        }
#endif
        dctx->display_map = NULL;
        dctx->display_map_count = 0u;
        ae_source_manager_destroy(sm);
        return rc;
    }

    const char *cwd = (env->cwd != NULL && env->cwd[0] != '\0') ? env->cwd : ".";
    FmtPathVec files = {NULL, 0u, 0u};

    if (opts->fmt_path_count == 0u) {
        /* Mode 3: No explicit paths -> require project.ae.toml in CWD */
        char *cwd_abs = cli_path_normalize_abs(arena, cwd, ".");
        char *cfg_path = cli_path_join(arena, cwd_abs, "project.ae.toml");
        if (!cli_file_exists(cfg_path)) {
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
                CLI_ERROR_IO_FAILED,
                "no paths specified and 'project.ae.toml' not found in current directory"
            );
            ae_free(files.data);
            return 1;
        }
        collect_dir_ae_files(arena, &files, cwd_abs, ".", true, true);
    } else {
        /* Mode 2: Explicit files or directories */
        for (size_t i = 0u; i < opts->fmt_path_count; ++i) {
            const char *raw = opts->fmt_paths[i];
            char *abs_p = cli_path_normalize_abs(arena, cwd, raw);
            if (cli_file_exists(abs_p)) {
                fpv_push(&files, abs_p, cli_arena_strdup(arena, raw));
            } else if (cli_dir_exists(abs_p)) {
                collect_dir_ae_files(arena, &files, abs_p, raw, false, true);
            } else {
                char msg[512];
                snprintf(msg, sizeof(msg), "path not found: '%s'", raw);
                cli_diag_emit_simple(
                    dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
                    CLI_ERROR_IO_FAILED, msg
                );
                ae_free(files.data);
                return 1;
            }
        }
    }

    /* Sort & deduplicate paths deterministically */
    if (files.count > 1u) {
        qsort(files.data, files.count, sizeof(FmtPathEntry), cmp_fmt_path_entry);
        size_t w = 1u;
        for (size_t i = 1u; i < files.count; ++i) {
            if (strcmp(files.data[i].abs_path, files.data[w - 1u].abs_path) != 0) {
                files.data[w++] = files.data[i];
            }
        }
        files.count = w;
    }

    SourceManager *sm = ae_source_manager_create();
    bool had_error = false;
    bool had_unformatted = false;

    for (size_t i = 0u; i < files.count; ++i) {
        const char *abs_p = files.data[i].abs_path;
        const char *disp_p = files.data[i].display_path;
        const Source *src = ae_source_manager_load_file(sm, abs_p);
        if (src == NULL) {
            char msg[512];
            snprintf(msg, sizeof(msg), "failed to read file '%s'", disp_p);
            cli_diag_emit_simple(
                dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
                CLI_ERROR_IO_FAILED, msg
            );
            had_error = true;
            continue;
        }

        CliDisplayMapEntry dm = {src, disp_p};
        dctx->display_map = &dm;
        dctx->display_map_count = 1u;

        Arena *file_arena = ae_arena_create();
        FmtResult fr = ae_fmt_source(src, file_arena);
        if (!fr.ok) {
            cli_diag_emit_slice(dctx, fr.diagnostics);
            had_error = true;
        } else if (fr.changed) {
            if (opts->fmt_check) {
                fprintf(out, "%s\n", disp_p);
                had_unformatted = true;
            } else {
                const uint8_t *bytes = (fr.formatted.data != NULL) ? fr.formatted.data : (const uint8_t *)"";
                if (!cli_write_file_bytes(abs_p, bytes, fr.formatted.length)) {
                    char msg[512];
                    snprintf(msg, sizeof(msg), "failed to write formatted file '%s'", disp_p);
                    cli_diag_emit_simple(
                        dctx, DIAGNOSTIC_STAGE_DRIVER, DIAGNOSTIC_SEVERITY_ERROR,
                        CLI_ERROR_IO_FAILED, msg
                    );
                    had_error = true;
                }
            }
        }

        dctx->display_map = NULL;
        dctx->display_map_count = 0u;
        ae_arena_destroy(file_arena);
    }

    ae_source_manager_destroy(sm);
    ae_free(files.data);

    if (had_error || (opts->fmt_check && had_unformatted)) {
        return 1;
    }
    return 0;
}
