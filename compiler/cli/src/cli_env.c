#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include "cli_internal.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ========================================================================= */
/* 14 supported target triples                                               */
/* ========================================================================= */
static const CliTargetSpec kSupportedTargets[14] = {
    {"linux-x86-gnu", {PROJECT_OS_LINUX, PROJECT_ARCH_X86, PROJECT_ABI_GNU}, {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU}},
    {"linux-x86-musl", {PROJECT_OS_LINUX, PROJECT_ARCH_X86, PROJECT_ABI_MUSL}, {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MUSL}},
    {"linux-x86_64-gnu", {PROJECT_OS_LINUX, PROJECT_ARCH_X86_64, PROJECT_ABI_GNU}, {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU}},
    {"linux-x86_64-musl", {PROJECT_OS_LINUX, PROJECT_ARCH_X86_64, PROJECT_ABI_MUSL}, {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MUSL}},
    {"linux-aarch64-gnu", {PROJECT_OS_LINUX, PROJECT_ARCH_AARCH64, PROJECT_ABI_GNU}, {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU}},
    {"linux-aarch64-musl", {PROJECT_OS_LINUX, PROJECT_ARCH_AARCH64, PROJECT_ABI_MUSL}, {SEMANTIC_OS_LINUX, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_MUSL}},
    {"windows-x86-msvc", {PROJECT_OS_WINDOWS, PROJECT_ARCH_X86, PROJECT_ABI_MSVC}, {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_MSVC}},
    {"windows-x86-gnu", {PROJECT_OS_WINDOWS, PROJECT_ARCH_X86, PROJECT_ABI_GNU}, {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86, SEMANTIC_ABI_GNU}},
    {"windows-x86_64-msvc", {PROJECT_OS_WINDOWS, PROJECT_ARCH_X86_64, PROJECT_ABI_MSVC}, {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_MSVC}},
    {"windows-x86_64-gnu", {PROJECT_OS_WINDOWS, PROJECT_ARCH_X86_64, PROJECT_ABI_GNU}, {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_GNU}},
    {"windows-aarch64-msvc", {PROJECT_OS_WINDOWS, PROJECT_ARCH_AARCH64, PROJECT_ABI_MSVC}, {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_MSVC}},
    {"windows-aarch64-gnu", {PROJECT_OS_WINDOWS, PROJECT_ARCH_AARCH64, PROJECT_ABI_GNU}, {SEMANTIC_OS_WINDOWS, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_GNU}},
    {"macos-x86_64-darwin", {PROJECT_OS_MACOS, PROJECT_ARCH_X86_64, PROJECT_ABI_DARWIN}, {SEMANTIC_OS_MACOS, SEMANTIC_ARCH_X86_64, SEMANTIC_ABI_DARWIN}},
    {"macos-aarch64-darwin", {PROJECT_OS_MACOS, PROJECT_ARCH_AARCH64, PROJECT_ABI_DARWIN}, {SEMANTIC_OS_MACOS, SEMANTIC_ARCH_AARCH64, SEMANTIC_ABI_DARWIN}},
};

bool cli_parse_target_triple(const char *str, CliTargetSpec *out_spec) {
    if (str == NULL) return false;
    for (size_t i = 0; i < sizeof(kSupportedTargets) / sizeof(kSupportedTargets[0]); ++i) {
        if (strcmp(str, kSupportedTargets[i].triple) == 0) {
            *out_spec = kSupportedTargets[i];
            return true;
        }
    }
    return false;
}

CliTargetSpec cli_host_target(void) {
    CliTargetSpec spec;
    if (cli_parse_target_triple(AE_HOST_TARGET_STR, &spec)) {
        return spec;
    }
    return kSupportedTargets[2]; /* fallback linux-x86_64-gnu */
}

bool cli_target_runnable_on_host(CliTargetSpec target) {
    CliTargetSpec host = cli_host_target();
    if (target.proj_target.os != host.proj_target.os) return false;
    if (target.proj_target.arch == host.proj_target.arch) return true;
    /* Windows x64 hosts can natively execute Windows x86 via WoW64 */
    if (host.proj_target.os == PROJECT_OS_WINDOWS &&
        host.proj_target.arch == PROJECT_ARCH_X86_64 &&
        target.proj_target.arch == PROJECT_ARCH_X86) {
        return true;
    }
    /* Linux x86_64 hosts can execute Linux x86 via IA32 emulation / binfmt */
    if (host.proj_target.os == PROJECT_OS_LINUX &&
        host.proj_target.arch == PROJECT_ARCH_X86_64 &&
        target.proj_target.arch == PROJECT_ARCH_X86) {
        return true;
    }
    return false;
}

/* ========================================================================= */
/* UTF-8 <-> UTF-16 helpers (Windows)                                        */
/* ========================================================================= */
#ifdef _WIN32
static wchar_t *utf8_to_wide_alloc(const char *s) {
    if (s == NULL) return NULL;
    int need = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (need <= 0) return NULL;
    wchar_t *buf = (wchar_t *)ae_malloc((size_t)need * sizeof(wchar_t));
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, buf, need) <= 0) {
        ae_free(buf);
        return NULL;
    }
    return buf;
}

static char *wide_to_utf8_arena(Arena *arena, const wchar_t *w) {
    if (w == NULL) return NULL;
    int need = WideCharToMultiByte(CP_UTF8, 0, w, -1, NULL, 0, NULL, NULL);
    if (need <= 0) return NULL;
    char *buf = (char *)ae_arena_calloc(arena, (size_t)need, 1u);
    if (WideCharToMultiByte(CP_UTF8, 0, w, -1, buf, need, NULL, NULL) <= 0) {
        return NULL;
    }
    for (char *p = buf; *p != '\0'; ++p) {
        if (*p == '\\') *p = '/';
    }
    return buf;
}
#endif

/* ========================================================================= */
/* Path normalization & filesystem utilities                                 */
/* ========================================================================= */
static bool is_abs_path(const char *p) {
    if (p == NULL || p[0] == '\0') return false;
#ifdef _WIN32
    if (isalpha((unsigned char)p[0]) && p[1] == ':' && (p[2] == '/' || p[2] == '\\')) {
        return true;
    }
    if ((p[0] == '/' && p[1] == '/') || (p[0] == '\\' && p[1] == '\\')) {
        return true;
    }
    return false;
#else
    return p[0] == '/';
#endif
}

static char *normalize_slashes_and_dots(Arena *arena, const char *raw) {
    size_t len = strlen(raw);
    char *work = (char *)ae_arena_calloc(arena, len + 2u, 1u);
    for (size_t i = 0; i < len; ++i) {
        work[i] = (raw[i] == '\\') ? '/' : raw[i];
    }

    char prefix[16];
    size_t prefix_len = 0;
    size_t idx = 0;

#ifdef _WIN32
    if (len >= 3 && isalpha((unsigned char)work[0]) && work[1] == ':' && work[2] == '/') {
        prefix[0] = (char)toupper((unsigned char)work[0]);
        prefix[1] = ':';
        prefix[2] = '/';
        prefix_len = 3;
        idx = 3;
    } else if (len >= 2 && work[0] == '/' && work[1] == '/') {
        prefix[0] = '/';
        prefix[1] = '/';
        prefix_len = 2;
        idx = 2;
    } else if (len >= 1 && work[0] == '/') {
        prefix[0] = '/';
        prefix_len = 1;
        idx = 1;
    }
#else
    if (len >= 1 && work[0] == '/') {
        prefix[0] = '/';
        prefix_len = 1;
        idx = 1;
    }
#endif

    typedef struct Seg {
        const char *ptr;
        size_t len;
    } Seg;

    size_t max_segs = len / 2u + 4u;
    Seg *segs = (Seg *)ae_arena_calloc(arena, max_segs, sizeof(Seg));
    size_t scnt = 0;

    while (idx < len) {
        while (idx < len && work[idx] == '/') ++idx;
        if (idx >= len) break;
        size_t start = idx;
        while (idx < len && work[idx] != '/') ++idx;
        size_t slen = idx - start;
        if (slen == 1 && work[start] == '.') {
            continue;
        }
        if (slen == 2 && work[start] == '.' && work[start + 1] == '.') {
            if (scnt > 0) {
                scnt -= 1;
            }
            continue;
        }
        segs[scnt].ptr = work + start;
        segs[scnt].len = slen;
        scnt += 1;
    }

    size_t out_cap = prefix_len + len + 4u;
    char *out = (char *)ae_arena_calloc(arena, out_cap, 1u);
    size_t pos = 0;
    if (prefix_len > 0) {
        memcpy(out, prefix, prefix_len);
        pos = prefix_len;
    }
    for (size_t i = 0; i < scnt; ++i) {
        if (i > 0) out[pos++] = '/';
        memcpy(out + pos, segs[i].ptr, segs[i].len);
        pos += segs[i].len;
    }
    if (pos == 0) {
        out[pos++] = '.';
    }
    out[pos] = '\0';
    return out;
}

char *cli_arena_strdup(Arena *arena, const char *s) {
    if (s == NULL) return ae_arena_strndup(arena, "", 0u);
    return ae_arena_strndup(arena, s, strlen(s));
}

char *cli_path_join(Arena *arena, const char *a, const char *b) {
    if (a == NULL || a[0] == '\0') return cli_arena_strdup(arena, b ? b : "");
    if (b == NULL || b[0] == '\0') return cli_arena_strdup(arena, a);
    size_t la = strlen(a);
    size_t lb = strlen(b);
    bool a_sep = (a[la - 1] == '/' || a[la - 1] == '\\');
    bool b_sep = (b[0] == '/' || b[0] == '\\');
    char *buf = (char *)ae_arena_calloc(arena, la + lb + 3u, 1u);
    memcpy(buf, a, la);
    size_t pos = la;
    if (!a_sep && !b_sep) {
        buf[pos++] = '/';
    } else if (a_sep && b_sep) {
        ++b;
        --lb;
    }
    memcpy(buf + pos, b, lb);
    buf[pos + lb] = '\0';
    return buf;
}

char *cli_path_normalize_abs(Arena *arena, const char *cwd, const char *path) {
    if (path == NULL || path[0] == '\0') {
        return normalize_slashes_and_dots(arena, cwd ? cwd : ".");
    }
    if (is_abs_path(path)) {
        return normalize_slashes_and_dots(arena, path);
    }
    char *joined = cli_path_join(arena, cwd ? cwd : ".", path);
    return normalize_slashes_and_dots(arena, joined);
}

char *cli_path_dirname(Arena *arena, const char *path) {
    if (path == NULL || path[0] == '\0') return cli_arena_strdup(arena, ".");
    size_t len = strlen(path);
    while (len > 1 && (path[len - 1] == '/' || path[len - 1] == '\\')) {
#ifdef _WIN32
        if (len == 3 && isalpha((unsigned char)path[0]) && path[1] == ':') break;
#endif
        --len;
    }
    size_t slash = len;
    while (slash > 0 && path[slash - 1] != '/' && path[slash - 1] != '\\') {
        --slash;
    }
    if (slash == 0) return cli_arena_strdup(arena, ".");
#ifdef _WIN32
    if (slash == 3 && isalpha((unsigned char)path[0]) && path[1] == ':') {
        return ae_arena_strndup(arena, path, 3u);
    }
#endif
    if (slash == 1) return ae_arena_strndup(arena, path, 1u);
    return ae_arena_strndup(arena, path, slash - 1u);
}

char *cli_path_real(Arena *arena, const char *path) {
    if (path == NULL || path[0] == '\0') return NULL;
#ifdef _WIN32
    wchar_t *wp = utf8_to_wide_alloc(path);
    if (wp == NULL) return NULL;
    HANDLE h = CreateFileW(
        wp, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL
    );
    ae_free(wp);
    if (h == INVALID_HANDLE_VALUE) return NULL;
    DWORD need = GetFinalPathNameByHandleW(h, NULL, 0, FILE_NAME_NORMALIZED);
    if (need == 0) {
        CloseHandle(h);
        return NULL;
    }
    wchar_t *wbuf = (wchar_t *)ae_malloc(((size_t)need + 2u) * sizeof(wchar_t));
    DWORD got = GetFinalPathNameByHandleW(h, wbuf, need + 1u, FILE_NAME_NORMALIZED);
    CloseHandle(h);
    if (got == 0) {
        ae_free(wbuf);
        return NULL;
    }
    const wchar_t *stripped = wbuf;
    if (wcsncmp(stripped, L"\\\\?\\UNC\\", 8) == 0) {
        /* Convert \\?\UNC\server\share to //server/share */
        wbuf[6] = L'/';
        wbuf[7] = L'/';
        stripped = wbuf + 6;
    } else if (wcsncmp(stripped, L"\\\\?\\", 4) == 0) {
        stripped += 4;
    }
    char *utf8 = wide_to_utf8_arena(arena, stripped);
    ae_free(wbuf);
    if (utf8 == NULL) return NULL;
    return normalize_slashes_and_dots(arena, utf8);
#else
    char *rp = realpath(path, NULL);
    if (rp == NULL) return NULL;
    char *res = normalize_slashes_and_dots(arena, rp);
    free(rp);
    return res;
#endif
}

bool cli_file_exists(const char *path) {
    if (path == NULL || path[0] == '\0') return false;
#ifdef _WIN32
    wchar_t *wp = utf8_to_wide_alloc(path);
    if (wp == NULL) return false;
    DWORD attrs = GetFileAttributesW(wp);
    ae_free(wp);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISREG(st.st_mode);
#endif
}

bool cli_dir_exists(const char *path) {
    if (path == NULL || path[0] == '\0') return false;
#ifdef _WIN32
    wchar_t *wp = utf8_to_wide_alloc(path);
    if (wp == NULL) return false;
    DWORD attrs = GetFileAttributesW(wp);
    ae_free(wp);
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
#else
    struct stat st;
    return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
#endif
}

bool cli_is_symlink_dir(const char *path) {
    if (path == NULL || path[0] == '\0') return false;
#ifdef _WIN32
    wchar_t *wp = utf8_to_wide_alloc(path);
    if (wp == NULL) return false;
    DWORD attrs = GetFileAttributesW(wp);
    ae_free(wp);
    return attrs != INVALID_FILE_ATTRIBUTES &&
           (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0 &&
           (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    struct stat st;
    return lstat(path, &st) == 0 && S_ISLNK(st.st_mode);
#endif
}

bool cli_mkdir_p(const char *path) {
    if (path == NULL || path[0] == '\0') return false;
    if (cli_dir_exists(path)) return true;

    size_t len = strlen(path);
    char *buf = (char *)ae_malloc(len + 1u);
    for (size_t i = 0; i < len; ++i) {
        buf[i] = (path[i] == '\\') ? '/' : path[i];
    }
    buf[len] = '\0';

    size_t start = 1u;
#ifdef _WIN32
    if (len >= 3 && isalpha((unsigned char)buf[0]) && buf[1] == ':' && buf[2] == '/') {
        start = 3u;
    }
#endif

    for (size_t i = start; i <= len; ++i) {
        if (buf[i] == '/' || buf[i] == '\0') {
            char saved = buf[i];
            buf[i] = '\0';
            if (buf[0] != '\0' && !cli_dir_exists(buf)) {
#ifdef _WIN32
                wchar_t *wp = utf8_to_wide_alloc(buf);
                BOOL ok = (wp != NULL) && (CreateDirectoryW(wp, NULL) || GetLastError() == ERROR_ALREADY_EXISTS);
                ae_free(wp);
                if (!ok) {
                    ae_free(buf);
                    return false;
                }
#else
                if (mkdir(buf, 0755) != 0 && errno != EEXIST) {
                    ae_free(buf);
                    return false;
                }
#endif
            }
            buf[i] = saved;
        }
    }
    ae_free(buf);
    return cli_dir_exists(path);
}

bool cli_remove_dir_recursive(const char *path) {
    if (path == NULL || path[0] == '\0') return false;
#ifdef _WIN32
    wchar_t *wp = utf8_to_wide_alloc(path);
    if (wp == NULL) return false;
    DWORD attrs = GetFileAttributesW(wp);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        ae_free(wp);
        return true;
    }
    if ((attrs & FILE_ATTRIBUTE_DIRECTORY) == 0) {
        BOOL ok = DeleteFileW(wp);
        ae_free(wp);
        return ok != 0;
    }
    /* Never traverse directory symlinks/junctions: remove link itself */
    if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        BOOL ok = RemoveDirectoryW(wp);
        ae_free(wp);
        return ok != 0;
    }

    size_t wlen = wcslen(wp);
    wchar_t *pat = (wchar_t *)ae_malloc((wlen + 4u) * sizeof(wchar_t));
    memcpy(pat, wp, wlen * sizeof(wchar_t));
    pat[wlen] = L'\\';
    pat[wlen + 1] = L'*';
    pat[wlen + 2] = L'\0';

    WIN32_FIND_DATAW fd;
    HANDLE fh = FindFirstFileW(pat, &fd);
    ae_free(pat);
    bool ok = true;
    if (fh != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
                continue;
            }
            Arena *tmp = ae_arena_create();
            char *child_name = wide_to_utf8_arena(tmp, fd.cFileName);
            char *child_path = cli_path_join(tmp, path, child_name ? child_name : "");
            if (!cli_remove_dir_recursive(child_path)) {
                ok = false;
            }
            ae_arena_destroy(tmp);
            if (!ok) break;
        } while (FindNextFileW(fh, &fd));
        FindClose(fh);
    }
    if (ok) {
        if (!RemoveDirectoryW(wp)) ok = false;
    }
    ae_free(wp);
    return ok;
#else
    struct stat st;
    if (lstat(path, &st) != 0) {
        return errno == ENOENT;
    }
    if (!S_ISDIR(st.st_mode)) {
        return unlink(path) == 0;
    }
    DIR *dir = opendir(path);
    if (dir == NULL) return false;
    bool ok = true;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) continue;
        Arena *tmp = ae_arena_create();
        char *child = cli_path_join(tmp, path, ent->d_name);
        if (!cli_remove_dir_recursive(child)) ok = false;
        ae_arena_destroy(tmp);
        if (!ok) break;
    }
    closedir(dir);
    if (ok && rmdir(path) != 0) ok = false;
    return ok;
#endif
}

bool cli_write_file_bytes(const char *path, const uint8_t *data, size_t len) {
    if (path == NULL) return false;
#ifdef _WIN32
    wchar_t *wp = utf8_to_wide_alloc(path);
    if (wp == NULL) return false;
    FILE *fp = _wfopen(wp, L"wb");
    ae_free(wp);
#else
    FILE *fp = fopen(path, "wb");
#endif
    if (fp == NULL) return false;
    bool ok = true;
    if (len > 0 && data != NULL) {
        if (fwrite(data, 1u, len, fp) != len) ok = false;
    }
    if (fclose(fp) != 0) ok = false;
    return ok;
}

uint8_t *cli_read_file_bytes(Arena *arena, const char *path, size_t *out_len) {
    *out_len = 0;
    if (path == NULL) return NULL;
#ifdef _WIN32
    wchar_t *wp = utf8_to_wide_alloc(path);
    if (wp == NULL) return NULL;
    FILE *fp = _wfopen(wp, L"rb");
    ae_free(wp);
#else
    FILE *fp = fopen(path, "rb");
#endif
    if (fp == NULL) return NULL;
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        return NULL;
    }
    long sz = ftell(fp);
    if (sz < 0) {
        fclose(fp);
        return NULL;
    }
    if (fseek(fp, 0, SEEK_SET) != 0) {
        fclose(fp);
        return NULL;
    }
    size_t ulen = (size_t)sz;
    uint8_t *buf = (uint8_t *)ae_arena_calloc(arena, ulen + 1u, 1u);
    if (ulen > 0) {
        if (fread(buf, 1u, ulen, fp) != ulen) {
            fclose(fp);
            return NULL;
        }
    }
    fclose(fp);
    *out_len = ulen;
    return buf;
}

bool cli_copy_file(const char *src_path, const char *dst_path) {
    if (src_path == NULL || dst_path == NULL) return false;
#ifdef _WIN32
    wchar_t *ws = utf8_to_wide_alloc(src_path);
    wchar_t *wd = utf8_to_wide_alloc(dst_path);
    if (ws == NULL || wd == NULL) {
        ae_free(ws);
        ae_free(wd);
        return false;
    }
    BOOL ok = CopyFileW(ws, wd, FALSE);
    ae_free(ws);
    ae_free(wd);
    return ok != 0;
#else
    FILE *in = fopen(src_path, "rb");
    if (in == NULL) return false;
    FILE *out = fopen(dst_path, "wb");
    if (out == NULL) {
        fclose(in);
        return false;
    }
    uint8_t buf[65536];
    bool ok = true;
    for (;;) {
        size_t n = fread(buf, 1u, sizeof(buf), in);
        if (n > 0) {
            if (fwrite(buf, 1u, n, out) != n) {
                ok = false;
                break;
            }
        }
        if (n < sizeof(buf)) {
            if (ferror(in)) ok = false;
            break;
        }
    }
    if (fclose(out) != 0) ok = false;
    fclose(in);
    return ok;
#endif
}

bool cli_rename_replace(const char *tmp_path, const char *dst_path) {
    if (tmp_path == NULL || dst_path == NULL) return false;
#ifdef _WIN32
    wchar_t *wt = utf8_to_wide_alloc(tmp_path);
    wchar_t *wd = utf8_to_wide_alloc(dst_path);
    if (wt == NULL || wd == NULL) {
        ae_free(wt);
        ae_free(wd);
        return false;
    }
    BOOL ok = MoveFileExW(wt, wd, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
    ae_free(wt);
    ae_free(wd);
    return ok != 0;
#else
    return rename(tmp_path, dst_path) == 0;
#endif
}

void cli_remove_file_if_exists(const char *path) {
    if (path == NULL || path[0] == '\0') return;
#ifdef _WIN32
    wchar_t *wp = utf8_to_wide_alloc(path);
    if (wp != NULL) {
        DeleteFileW(wp);
        ae_free(wp);
    }
#else
    (void)unlink(path);
#endif
}

uint64_t cli_fnv1a_64(const uint8_t *data, size_t len) {
    uint64_t h = UINT64_C(14695981039346656037);
    for (size_t i = 0; i < len; ++i) {
        h ^= (uint64_t)data[i];
        h *= UINT64_C(1099511628211);
    }
    return h;
}

/* ========================================================================= */
/* AE_HOME, core, and repo resolution                                        */
/* ========================================================================= */
bool cli_resolve_paths(
    Arena *arena,
    const CliEnv *env,
    const CliOptions *opts,
    CliTargetSpec target,
    CliResolvedPaths *out_paths,
    bool require_core,
    char *err_buf,
    size_t err_buf_sz
) {
    (void)target;
    memset(out_paths, 0, sizeof(*out_paths));

    const char *cwd = (env->cwd != NULL && env->cwd[0] != '\0') ? env->cwd : ".";
    char *exe_abs = cli_path_normalize_abs(arena, cwd, env->exe_path ? env->exe_path : "ae");
    out_paths->exe_dir = cli_path_dirname(arena, exe_abs);

    if (env->env_ae_home != NULL && env->env_ae_home[0] != '\0') {
        out_paths->ae_home = cli_path_normalize_abs(arena, cwd, env->env_ae_home);
    } else {
        /* Fallback: check <exe_dir>/core/project.ae.toml, else <exe_dir>/.. */
        char *direct_core = cli_path_join(arena, out_paths->exe_dir, "core/project.ae.toml");
        if (cli_file_exists(direct_core)) {
            out_paths->ae_home = out_paths->exe_dir;
        } else {
            out_paths->ae_home = cli_path_dirname(arena, out_paths->exe_dir);
        }
    }

    if (opts->core_dir != NULL && opts->core_dir[0] != '\0') {
        out_paths->core_dir = cli_path_normalize_abs(arena, cwd, opts->core_dir);
    } else {
        out_paths->core_dir = cli_path_join(arena, out_paths->ae_home, "core");
    }

    if (opts->runtime_dir != NULL && opts->runtime_dir[0] != '\0') {
        out_paths->runtime_dir = cli_path_normalize_abs(arena, cwd, opts->runtime_dir);
    } else if (opts->core_dir != NULL && opts->core_dir[0] != '\0') {
        char *core_parent = cli_path_dirname(arena, out_paths->core_dir);
        char *sib_rt = cli_path_join(arena, core_parent, "runtime");
        char *sib_toml = cli_path_join(arena, sib_rt, "project.ae.toml");
        if (cli_file_exists(sib_toml)) {
            out_paths->runtime_dir = sib_rt;
        } else {
            out_paths->runtime_dir = cli_path_join(arena, out_paths->ae_home, "runtime");
        }
    } else {
        out_paths->runtime_dir = cli_path_join(arena, out_paths->ae_home, "runtime");
    }

    if (opts->sysroot_dir != NULL && opts->sysroot_dir[0] != '\0') {
        out_paths->sysroot_dir = cli_path_normalize_abs(arena, cwd, opts->sysroot_dir);
    } else {
        out_paths->sysroot_dir = cli_path_join(arena, out_paths->ae_home, "sysroot");
    }

    if (opts->repo_dir != NULL && opts->repo_dir[0] != '\0') {
        out_paths->repo_dir = cli_path_normalize_abs(arena, cwd, opts->repo_dir);
    } else {
        out_paths->repo_dir = cli_path_join(arena, out_paths->ae_home, "repo");
    }

    if (require_core) {
        char *core_toml = cli_path_join(arena, out_paths->core_dir, "project.ae.toml");
        if (!cli_file_exists(core_toml)) {
            snprintf(
                err_buf, err_buf_sz,
                "core library not found at '%s' (expected project.ae.toml; set AE_HOME or pass --core-dir)",
                out_paths->core_dir
            );
            return false;
        }
    }

    return true;
}
