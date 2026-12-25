#if !defined(_WIN32) && !defined(_XOPEN_SOURCE)
#define _XOPEN_SOURCE 700
#endif

#include "fs_glob.h"

#include <errno.h>
#include <limits.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dirent.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

SOLID_VECTOR_DEFINE(StringViewVector, sv_vector, StringView)

bool solid_project_is_valid_ident(StringView s) {
    if (s.length == 0) {
        return false;
    }
    uint8_t c0 = s.data[0];
    if (!((c0 >= 'A' && c0 <= 'Z') || (c0 >= 'a' && c0 <= 'z') || c0 == '_')) {
        return false;
    }
    for (size_t i = 1; i < s.length; ++i) {
        uint8_t c = s.data[i];
        if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
              (c >= '0' && c <= '9') || c == '_')) {
            return false;
        }
    }
    return true;
}

bool solid_project_is_keyword(StringView s) {
    static const StringView kws[] = {
        SOLID_STRING_VIEW_LIT("func"),
        SOLID_STRING_VIEW_LIT("struct"),
        SOLID_STRING_VIEW_LIT("union"),
        SOLID_STRING_VIEW_LIT("variant"),
        SOLID_STRING_VIEW_LIT("enum"),
        SOLID_STRING_VIEW_LIT("let"),
        SOLID_STRING_VIEW_LIT("if"),
        SOLID_STRING_VIEW_LIT("else"),
        SOLID_STRING_VIEW_LIT("while"),
        SOLID_STRING_VIEW_LIT("break"),
        SOLID_STRING_VIEW_LIT("continue"),
        SOLID_STRING_VIEW_LIT("return"),
        SOLID_STRING_VIEW_LIT("readonly"),
        SOLID_STRING_VIEW_LIT("writeonly"),
        SOLID_STRING_VIEW_LIT("noaccess"),
        SOLID_STRING_VIEW_LIT("set"),
        SOLID_STRING_VIEW_LIT("defer"),
        SOLID_STRING_VIEW_LIT("is"),
        SOLID_STRING_VIEW_LIT("as"),
        SOLID_STRING_VIEW_LIT("require"),
        SOLID_STRING_VIEW_LIT("never"),
    };
    for (size_t i = 0; i < sizeof(kws) / sizeof(kws[0]); ++i) {
        if (solid_string_view_equal(s, kws[i])) {
            return true;
        }
    }
    return false;
}

bool solid_project_is_valid_output_name(StringView s) {
    if (s.length == 0 || s.data[0] == '.') {
        return false;
    }
    for (size_t i = 0; i < s.length; ++i) {
        uint8_t c = s.data[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok) {
            return false;
        }
    }
    return true;
}

bool solid_project_is_valid_system_lib_name(StringView s) {
    if (s.length == 0 || s.data[0] == '.' || s.data[0] == '-') {
        return false;
    }
    for (size_t i = 0; i < s.length; ++i) {
        uint8_t c = s.data[i];
        bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-' || c == '+';
        if (!ok) {
            return false;
        }
    }
    return true;
}

static bool is_utf8_cont(uint8_t b) {
    return (b & 0xC0u) == 0x80u;
}

bool solid_project_is_valid_utf8(const uint8_t *data, size_t len) {
    size_t pos = 0;
    while (pos < len) {
        uint8_t b0 = data[pos];
        if (b0 <= 0x7F) {
            pos += 1;
        } else if (b0 >= 0xC2 && b0 <= 0xDF) {
            if (pos + 1 >= len || !is_utf8_cont(data[pos + 1])) return false;
            pos += 2;
        } else if (b0 == 0xE0) {
            if (pos + 2 >= len || data[pos + 1] < 0xA0 || data[pos + 1] > 0xBF ||
                !is_utf8_cont(data[pos + 2])) return false;
            pos += 3;
        } else if (b0 == 0xED) {
            if (pos + 2 >= len || data[pos + 1] < 0x80 || data[pos + 1] > 0x9F ||
                !is_utf8_cont(data[pos + 2])) return false;
            pos += 3;
        } else if ((b0 >= 0xE1 && b0 <= 0xEC) || (b0 >= 0xEE && b0 <= 0xEF)) {
            if (pos + 2 >= len || !is_utf8_cont(data[pos + 1]) || !is_utf8_cont(data[pos + 2])) {
                return false;
            }
            pos += 3;
        } else if (b0 == 0xF0) {
            if (pos + 3 >= len || data[pos + 1] < 0x90 || data[pos + 1] > 0xBF ||
                !is_utf8_cont(data[pos + 2]) || !is_utf8_cont(data[pos + 3])) return false;
            pos += 4;
        } else if (b0 >= 0xF1 && b0 <= 0xF3) {
            if (pos + 3 >= len || !is_utf8_cont(data[pos + 1]) ||
                !is_utf8_cont(data[pos + 2]) || !is_utf8_cont(data[pos + 3])) return false;
            pos += 4;
        } else if (b0 == 0xF4) {
            if (pos + 3 >= len || data[pos + 1] < 0x80 || data[pos + 1] > 0x8F ||
                !is_utf8_cont(data[pos + 2]) || !is_utf8_cont(data[pos + 3])) return false;
            pos += 4;
        } else {
            return false;
        }
    }
    return true;
}

static uint8_t ascii_lower(uint8_t c) {
    return (c >= 'A' && c <= 'Z') ? (uint8_t)(c - 'A' + 'a') : c;
}

bool solid_project_path_equal_ci(StringView a, StringView b) {
    if (a.length != b.length) {
        return false;
    }
    for (size_t i = 0; i < a.length; ++i) {
#ifdef _WIN32
        if (a.data[i] >= 128 || b.data[i] >= 128) {
            if (a.length > INT_MAX) return false;
            int n = (int)a.length;
            wchar_t *wa = malloc((size_t)n * sizeof(*wa));
            wchar_t *wb = malloc((size_t)n * sizeof(*wb));
            if (!wa || !wb) abort();
            int na = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)a.data, n, wa, n);
            int nb = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, (const char *)b.data, n, wb, n);
            bool equal = na && nb && CompareStringOrdinal(wa, na, wb, nb, TRUE) == CSTR_EQUAL;
            free(wa);
            free(wb);
            return equal;
        }
#endif
        if (ascii_lower(a.data[i]) != ascii_lower(b.data[i])) {
            return false;
        }
    }
    return true;
}

bool solid_project_path_equal_host(StringView a, StringView b) {
#ifdef _WIN32
    return solid_project_path_equal_ci(a, b);
#else
    return solid_string_view_equal(a, b);
#endif
}

int solid_project_sv_cmp(StringView a, StringView b) {
    return solid_string_view_compare(a, b);
}

bool solid_project_normalize_rel_path(
    Arena *arena,
    StringView raw,
    bool allow_dot,
    StringView *out_norm
) {
    if (raw.length == 0) {
        return false;
    }
#ifdef _WIN32
    if (memchr(raw.data, ':', raw.length)) return false;
#endif
    /* Reject backslashes, leading '/', Windows drive prefix "X:" across all hosts */
    if (raw.data[0] == '/') {
        return false;
    }
    if (raw.length >= 2 &&
        ((raw.data[0] >= 'A' && raw.data[0] <= 'Z') ||
         (raw.data[0] >= 'a' && raw.data[0] <= 'z')) &&
        raw.data[1] == ':') {
        return false;
    }
    for (size_t i = 0; i < raw.length; ++i) {
        if (raw.data[i] == 0 || raw.data[i] == '\\') {
            return false;
        }
    }

    StringViewVector segs = sv_vector_make(arena);
    size_t i = 0;
    while (i < raw.length) {
        while (i < raw.length && raw.data[i] == '/') {
            ++i;
        }
        if (i >= raw.length) {
            break;
        }
        size_t start = i;
        while (i < raw.length && raw.data[i] != '/') {
            ++i;
        }
        StringView seg = {raw.data + start, i - start};
        if (seg.length == 2 && seg.data[0] == '.' && seg.data[1] == '.') {
            return false;
        }
        if (seg.length == 1 && seg.data[0] == '.') {
            continue;
        }
        sv_vector_push(&segs, seg);
    }

    if (segs.count == 0) {
        if (!allow_dot) {
            return false;
        }
        *out_norm = SOLID_STRING_VIEW_LIT(".");
        return true;
    }

    size_t total = 0;
    for (size_t k = 0; k < segs.count; ++k) {
        total += segs.data[k].length + (k + 1 < segs.count ? 1 : 0);
    }
    char *buf = (char *)solid_arena_malloc(arena, total + 1);
    size_t off = 0;
    for (size_t k = 0; k < segs.count; ++k) {
        memcpy(buf + off, segs.data[k].data, segs.data[k].length);
        off += segs.data[k].length;
        if (k + 1 < segs.count) {
            buf[off++] = '/';
        }
    }
    buf[off] = '\0';
    *out_norm = (StringView){(const uint8_t *)buf, total};
    return true;
}

bool solid_project_path_is_within(StringView parent, StringView child) {
    if (solid_string_view_equal(parent, SOLID_STRING_VIEW_LIT("."))) {
        return true;
    }
    if (parent.length > child.length) {
        return false;
    }
    StringView head = {child.data, parent.length};
    if (!solid_project_path_equal_host(parent, head)) {
        return false;
    }
    return parent.length == child.length || (parent.length && parent.data[parent.length-1] == '/') || child.data[parent.length] == '/';
}

bool solid_project_dirs_overlap(StringView dir_a, StringView dir_b) {
    return solid_project_path_is_within(dir_a, dir_b) || solid_project_path_is_within(dir_b, dir_a);
}

StringView solid_project_path_join(Arena *arena, StringView base, StringView rel) {
    if (rel.length == 0 || solid_string_view_equal(rel, SOLID_STRING_VIEW_LIT("."))) {
        char *dup = solid_arena_strndup(arena, (const char *)base.data, base.length);
        return (StringView){(const uint8_t *)dup, base.length};
    }
    bool need_slash = (base.length > 0 && base.data[base.length - 1] != '/');
    size_t total = base.length + (need_slash ? 1 : 0) + rel.length;
    char *buf = (char *)solid_arena_malloc(arena, total + 1);
    size_t off = 0;
    if (base.length > 0) {
        memcpy(buf, base.data, base.length);
        off += base.length;
    }
    if (need_slash) {
        buf[off++] = '/';
    }
    memcpy(buf + off, rel.data, rel.length);
    off += rel.length;
    buf[off] = '\0';
    return (StringView){(const uint8_t *)buf, total};
}

StringView solid_project_path_dirname(StringView path) {
    size_t i = path.length;
    while (i > 0) {
        --i;
        if (path.data[i] == '/' || path.data[i] == '\\') {
            if (i == 0 || (i == 2 && path.data[1] == ':')) {
                return (StringView){path.data, i + 1};
            }
            return (StringView){path.data, i};
        }
    }
    return SOLID_STRING_VIEW_LIT(".");
}

StringView solid_project_path_basename(StringView path) {
    size_t i = path.length;
    while (i > 0) {
        --i;
        if (path.data[i] == '/' || path.data[i] == '\\') {
            return (StringView){path.data + i + 1, path.length - (i + 1)};
        }
    }
    return path;
}

#ifdef _WIN32
static wchar_t *wide_path(const char *path) {
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    if (!n) return NULL;
    wchar_t *buf = malloc((size_t)n * sizeof(*buf));
    if (!buf) abort();
    if (!MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, buf, n)) {
        free(buf);
        return NULL;
    }
    return buf;
}

static char *utf8_name(Arena *arena, const wchar_t *name) {
    int n = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, -1, NULL, 0, NULL, NULL);
    if (!n) return NULL;
    char *buf = solid_arena_malloc(arena, (size_t)n);
    return WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, name, -1, buf, n, NULL, NULL) ? buf : NULL;
}

static DWORD attributes(const char *path) {
    wchar_t *w = wide_path(path);
    DWORD attrs = w ? GetFileAttributesW(w) : INVALID_FILE_ATTRIBUTES;
    free(w);
    return attrs;
}

static HANDLE open_path(const char *path) {
    wchar_t *w = wide_path(path);
    if (!w) return INVALID_HANDLE_VALUE;
    HANDLE h = CreateFileW(w, 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            NULL, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, NULL);
    free(w);
    return h;
}
#endif

const Source *solid_project_fs_load_config(Arena *scratch, SourceManager *sm, const char *path) {
#ifdef _WIN32
    /* The CRT's narrow fopen uses the process code page, not necessarily UTF-8. */
    wchar_t *wide = wide_path(path);
    if (!wide) return NULL;
    HANDLE file = CreateFileW(wide, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    free(wide);
    if (file == INVALID_HANDLE_VALUE) return NULL;
    const Source *source = NULL;
    LARGE_INTEGER size;
    if (GetFileSizeEx(file, &size) && size.QuadPart >= 0 && size.QuadPart <= INT_MAX) {
        DWORD length = (DWORD)size.QuadPart;
        DWORD got;
        uint8_t *data = solid_arena_malloc(scratch, (size_t)length + 1);
        if (ReadFile(file, data, length, &got, NULL) && got == length) {
            source = solid_source_manager_add_buffer(sm, path, (StringView){data, length});
        }
    }
    CloseHandle(file);
    return source;
#else
    (void)scratch;
    return solid_source_manager_load_file(sm, path);
#endif
}

bool solid_project_fs_file_id(const char *path, ProjectFileId *out) {
#ifdef _WIN32
    HANDLE h = open_path(path);
    if (h == INVALID_HANDLE_VALUE) return false;
    BY_HANDLE_FILE_INFORMATION info;
    BOOL ok = GetFileInformationByHandle(h, &info);
    CloseHandle(h);
    if (!ok) return false;
    out->volume = info.dwVolumeSerialNumber;
    out->index = ((uint64_t)info.nFileIndexHigh << 32) | info.nFileIndexLow;
#else
    struct stat st;
    if (stat(path, &st) != 0) return false;
    out->volume = (uint64_t)st.st_dev;
    out->index = (uint64_t)st.st_ino;
#endif
    return true;
}

#ifdef _WIN32
static StringView normalize_slashes_and_strip_trailing(Arena *arena, const char *raw) {
    size_t len = strlen(raw);
    /* Strip Windows extended-length prefix \\?\ if present */
    if (len >= 4 && raw[0] == '\\' && raw[1] == '\\' && raw[2] == '?' && raw[3] == '\\') {
        raw += 4;
        len -= 4;
    }
    char *buf = (char *)solid_arena_malloc(arena, len + 1);
    for (size_t i = 0; i < len; ++i) {
        buf[i] = (raw[i] == '\\') ? '/' : raw[i];
    }
    while (len > 1 && buf[len - 1] == '/') {
        if (len == 3 && buf[1] == ':') {
            break; /* keep "C:/" */
        }
        --len;
    }
    buf[len] = '\0';
    return (StringView){(const uint8_t *)buf, len};
}

#endif

bool solid_project_fs_realpath(Arena *arena, const char *path, StringView *out_real) {
    if (path == NULL || path[0] == '\0') {
        return false;
    }
#ifdef _WIN32
    HANDLE h = open_path(path);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = GetFinalPathNameByHandleW(h, NULL, 0, FILE_NAME_NORMALIZED);
    wchar_t *buf = n ? solid_arena_mallocn(arena, n, sizeof(*buf)) : NULL;
    DWORD got = n ? GetFinalPathNameByHandleW(h, buf, n, FILE_NAME_NORMALIZED) : 0;
    CloseHandle(h);
    if (!got || got >= n) return false;
    if (wcsncmp(buf, L"\\\\?\\UNC\\", 8) == 0) {
        buf += 6;
        buf[0] = L'\\';
    }
    const char *name = utf8_name(arena, buf);
    if (!name) return false;
    *out_real = normalize_slashes_and_strip_trailing(arena, name);
    return true;
#else
    char resolved[PATH_MAX];
    if (realpath(path, resolved) == NULL) {
        return false;
    }
    size_t len = strlen(resolved);
    *out_real = (StringView){(const uint8_t *)solid_arena_strndup(arena, resolved, len), len};
    return true;
#endif
}

/* Resolve the longest existing prefix. A dangling link is not a missing directory. */
bool solid_project_fs_resolve_parent(Arena *arena, StringView path, StringView *out) {
    StringView prefix = path;
    for (;;) {
        const char *name = solid_arena_strndup(arena, (const char *)prefix.data, prefix.length);
#ifdef _WIN32
        bool exists = attributes(name) != INVALID_FILE_ATTRIBUTES;
        DWORD error = GetLastError();
        if (!exists && error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) return false;
#else
        struct stat st;
        bool exists = lstat(name, &st) == 0;
        if (!exists && errno != ENOENT && errno != ENOTDIR) return false;
#endif
        if (exists) {
            if (!solid_project_fs_realpath(arena, name, out)) return false;
            size_t pos = prefix.length;
            if (pos < path.length && path.data[pos] == '/') ++pos;
            if (pos < path.length) {
                *out = solid_project_path_join(arena, *out, (StringView){path.data + pos, path.length - pos});
            }
            return true;
        }
        StringView parent = solid_project_path_dirname(prefix);
        if (parent.length >= prefix.length) return false;
        prefix = parent;
    }
}

bool solid_project_fs_is_regular_file(const char *path) {
    if (path == NULL || path[0] == '\0') {
        return false;
    }
#ifdef _WIN32
    DWORD attrs = attributes(path);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        HANDLE h = open_path(path);
        if (h == INVALID_HANDLE_VALUE) {
            return false;
        }
        BY_HANDLE_FILE_INFORMATION info;
        BOOL ok = GetFileInformationByHandle(h, &info);
        CloseHandle(h);
        return ok && (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
    }
    return (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
#else
    struct stat st;
    if (stat(path, &st) != 0) {
        return false;
    }
    return S_ISREG(st.st_mode);
#endif
}

bool solid_project_fs_is_directory(const char *path) {
    if (path == NULL || path[0] == '\0') {
        return false;
    }
#ifdef _WIN32
    DWORD attrs = attributes(path);
    if (attrs == INVALID_FILE_ATTRIBUTES) {
        return false;
    }
    if ((attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) {
        HANDLE h = open_path(path);
        if (h == INVALID_HANDLE_VALUE) {
            return false;
        }
        BY_HANDLE_FILE_INFORMATION info;
        BOOL ok = GetFileInformationByHandle(h, &info);
        CloseHandle(h);
        return ok && (info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
    }
    return (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
#else
    struct stat st;
    if (stat(path, &st) != 0) {
        return false;
    }
    return S_ISDIR(st.st_mode);
#endif
}


static bool should_skip_dir(StringView dir_abs, const StringView *skip_dirs, size_t skip_dir_count) {
    for (size_t i = 0; i < skip_dir_count; ++i) {
        if (skip_dirs[i].length > 0 && solid_project_path_equal_host(dir_abs, skip_dirs[i])) {
            return true;
        }
    }
    return false;
}

static bool collect_files_recursive(
    Arena *arena,
    StringView cur_abs,
    StringView cur_rel,
    const StringView *skip_dirs,
    size_t skip_dir_count,
    StringViewVector *out_files
) {
#ifdef _WIN32
    StringView pattern = solid_project_path_join(arena, cur_abs, SOLID_STRING_VIEW_LIT("*"));
    WIN32_FIND_DATAW fd;
    wchar_t *w = wide_path((const char *)pattern.data);
    if (!w) return false;
    HANDLE h = FindFirstFileW(w, &fd);
    free(w);
    if (h == INVALID_HANDLE_VALUE) {
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    }
    bool ok = true;
    do {
        if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) {
            continue;
        }
        const char *file_name = utf8_name(arena, fd.cFileName);
        if (!file_name) { ok = false; break; }
        StringView name = solid_string_view_from_cstr(file_name);
        StringView child_abs = solid_project_path_join(arena, cur_abs, name);
        StringView child_rel = (cur_rel.length == 0)
                                   ? solid_project_path_join(arena, SOLID_STRING_VIEW_LIT(""), name)
                                   : solid_project_path_join(arena, cur_rel, name);
        bool is_reparse = (fd.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
        bool is_dir = (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
        if (is_dir && is_reparse) continue;
        if (is_reparse) {
            if (solid_project_fs_is_regular_file((const char *)child_abs.data)) {
                sv_vector_push(out_files, child_rel);
            }
        } else if (is_dir) {
            if (should_skip_dir(child_abs, skip_dirs, skip_dir_count)) {
                continue;
            }
            if (!collect_files_recursive(arena, child_abs, child_rel, skip_dirs, skip_dir_count, out_files)) {
                ok = false;
                break;
            }
        } else {
            sv_vector_push(out_files, child_rel);
        }
    } while (FindNextFileW(h, &fd));
    if (ok && GetLastError() != ERROR_NO_MORE_FILES) ok = false;
    FindClose(h);
    return ok;
#else
    DIR *dir = opendir((const char *)cur_abs.data);
    if (dir == NULL) {
        return false;
    }
    bool ok = true;
    struct dirent *ent;
    for (;;) {
        errno = 0;
        ent = readdir(dir);
        if (!ent) {
            if (errno) ok = false;
            break;
        }
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        StringView name = solid_string_view_from_cstr(ent->d_name);
        if (!solid_project_is_valid_utf8(name.data, name.length)) { ok = false; break; }
        StringView child_abs = solid_project_path_join(arena, cur_abs, name);
        StringView child_rel = (cur_rel.length == 0)
                                   ? solid_project_path_join(arena, SOLID_STRING_VIEW_LIT(""), name)
                                   : solid_project_path_join(arena, cur_rel, name);
        struct stat lst;
        if (lstat((const char *)child_abs.data, &lst) != 0) {
            ok = false;
            break;
        }
        if (S_ISLNK(lst.st_mode)) {
            struct stat st;
            if (stat((const char *)child_abs.data, &st) == 0 && S_ISREG(st.st_mode)) {
                sv_vector_push(out_files, child_rel);
            }
        } else if (S_ISDIR(lst.st_mode)) {
            if (should_skip_dir(child_abs, skip_dirs, skip_dir_count)) {
                continue;
            }
            if (!collect_files_recursive(arena, child_abs, child_rel, skip_dirs, skip_dir_count, out_files)) {
                ok = false;
                break;
            }
        } else if (S_ISREG(lst.st_mode)) {
            sv_vector_push(out_files, child_rel);
        }
    }
    closedir(dir);
    return ok;
#endif
}

static int cmp_sv_qsort(const void *a, const void *b) {
    const StringView *sa = (const StringView *)a;
    const StringView *sb = (const StringView *)b;
    return solid_string_view_compare(*sa, *sb);
}

bool solid_project_fs_collect_files(
    Arena *arena,
    StringView base_dir,
    const StringView *skip_dirs,
    size_t skip_dir_count,
    StringViewVector *out_rel_files
) {
    if (!collect_files_recursive(arena, base_dir, (StringView){NULL, 0}, skip_dirs, skip_dir_count, out_rel_files)) {
        return false;
    }
    if (out_rel_files->count > 1) {
        qsort(out_rel_files->data, out_rel_files->count, sizeof(StringView), cmp_sv_qsort);
    }
    return true;
}

StringView solid_project_glob_literal_prefix(StringView pattern) {
    size_t last_literal_end = 0;
    size_t i = 0;
    while (i < pattern.length) {
        bool has_wild = false;
        while (i < pattern.length && pattern.data[i] != '/') {
            if (pattern.data[i] == '*' || pattern.data[i] == '?') {
                has_wild = true;
            }
            ++i;
        }
        if (has_wild) {
            break;
        }
        last_literal_end = i;
        if (i < pattern.length && pattern.data[i] == '/') {
            ++i;
        }
    }
    if (last_literal_end == 0) {
        return (StringView){NULL, 0};
    }
    return (StringView){pattern.data, last_literal_end};
}

bool solid_project_glob_validate(Arena *arena, StringView raw_pattern, bool *out_is_negated, StringView *out_body) {
    *out_is_negated = false;
    if (raw_pattern.length == 0) {
        return false;
    }
    StringView body = raw_pattern;
    if (body.data[0] == '!') {
        *out_is_negated = true;
        body.data += 1;
        body.length -= 1;
        if (body.length == 0 || body.data[0] == '!') {
            return false; /* "!" or "!!..." */
        }
    }
    if (body.data[0] == '/' || body.data[body.length - 1] == '/') {
        return false;
    }
    if (body.length >= 2 &&
        ((body.data[0] >= 'A' && body.data[0] <= 'Z') ||
         (body.data[0] >= 'a' && body.data[0] <= 'z')) &&
        body.data[1] == ':') {
        return false;
    }
    for (size_t i = 0; i < body.length; ++i) {
        if (body.data[i] == 0 || body.data[i] == '\\') {
            return false;
        }
    }

    size_t i = 0;
    while (i < body.length) {
        size_t start = i;
        while (i < body.length && body.data[i] != '/') {
            ++i;
        }
        StringView seg = {body.data + start, i - start};
        if (seg.length == 0) {
            return false; /* "//" */
        }
        if ((seg.length == 1 && seg.data[0] == '.') ||
            (seg.length == 2 && seg.data[0] == '.' && seg.data[1] == '.')) {
            return false; /* "." or ".." */
        }
        /* Reject '**' mixed with other chars in the same segment */
        for (size_t k = 0; k + 1 < seg.length; ++k) {
            if (seg.data[k] == '*' && seg.data[k + 1] == '*') {
                if (seg.length != 2) {
                    return false;
                }
            }
        }
        if (i < body.length && body.data[i] == '/') {
            ++i;
        }
    }

    char *copy = solid_arena_strndup(arena, (const char *)body.data, body.length);
    *out_body = (StringView){(const uint8_t *)copy, body.length};
    return true;
}

/* Inputs are validated UTF-8. A wildcard advances one complete scalar. */
static size_t next_scalar(StringView text, size_t pos) {
    ++pos;
    while (pos < text.length && is_utf8_cont(text.data[pos])) ++pos;
    return pos;
}

static bool match_segment(StringView pattern, StringView name) {
    size_t pi = 0, si = 0;
    size_t resume = SIZE_MAX, matched = 0;
    while (si < name.length) {
        if (pi < pattern.length && pattern.data[pi] == '*') {
            resume = ++pi;
            matched = si;
        } else if (pi < pattern.length && pattern.data[pi] == '?') {
            ++pi;
            si = next_scalar(name, si);
        } else if (pi < pattern.length && pattern.data[pi] == name.data[si]) {
            ++pi;
            ++si;
        } else if (resume != SIZE_MAX && matched < name.length) {
            pi = resume;
            matched = next_scalar(name, matched);
            si = matched;
        } else {
            return false;
        }
    }
    while (pi < pattern.length && pattern.data[pi] == '*') ++pi;
    return pi == pattern.length;
}

static StringView next_segment(StringView path, size_t *offset) {
    size_t start = *offset;
    while (*offset < path.length && path.data[*offset] != '/') ++*offset;
    StringView segment = {path.data + start, *offset - start};
    if (*offset < path.length) ++*offset;
    return segment;
}

/* Backtrack only to the most recent **. No recursion or segment count limit. */
bool solid_project_glob_match(StringView pattern, StringView rel_path) {
    size_t pi = 0, si = 0;
    size_t resume = SIZE_MAX, matched = 0;
    while (si < rel_path.length) {
        if (pi < pattern.length) {
            StringView part = next_segment(pattern, &pi);
            if (solid_string_view_equal(part, SOLID_STRING_VIEW_LIT("**"))) {
                resume = pi;
                matched = si;
                continue;
            }
            if (match_segment(part, next_segment(rel_path, &si))) continue;
        }
        if (resume == SIZE_MAX || matched == rel_path.length) return false;
        (void)next_segment(rel_path, &matched);
        si = matched;
        pi = resume;
    }
    /* If a trailing ** was never entered, the preceding component was
     * a file, not a directory with matching descendants. */
    return pi == pattern.length;
}
