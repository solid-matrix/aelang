#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <errno.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "cli_internal.h"

#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
static wchar_t *proc_utf8_to_wide(const char *s) {
    if (s == NULL) return NULL;
    int need = MultiByteToWideChar(CP_UTF8, 0, s, -1, NULL, 0);
    if (need <= 0) return NULL;
    wchar_t *buf = (wchar_t *)solid_malloc((size_t)need * sizeof(wchar_t));
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, buf, need) <= 0) {
        solid_free(buf);
        return NULL;
    }
    return buf;
}

static bool has_exe_ext(const char *name) {
    size_t len = strlen(name);
    if (len < 4) return false;
    const char *tail = name + len - 4;
    return (tail[0] == '.') &&
           (tail[1] == 'e' || tail[1] == 'E') &&
           (tail[2] == 'x' || tail[2] == 'X') &&
           (tail[3] == 'e' || tail[3] == 'E');
}

/* Exact Windows CommandLineToArgvW quoting */
static void append_quoted_arg(char **buf, size_t *len, size_t *cap, const char *arg) {
    bool need_quotes = (arg[0] == '\0');
    for (const char *p = arg; *p != '\0'; ++p) {
        if (*p == ' ' || *p == '\t' || *p == '"' || *p == '\n' || *p == '\v') {
            need_quotes = true;
            break;
        }
    }

    size_t arg_len = strlen(arg);
    size_t worst = arg_len * 2u + 4u;
    if (*len + worst + 2u > *cap) {
        size_t ncap = (*cap == 0) ? 256u : (*cap * 2u);
        while (ncap < *len + worst + 2u) ncap *= 2u;
        char *nb = (char *)solid_malloc(ncap);
        if (*len > 0) memcpy(nb, *buf, *len);
        solid_free(*buf);
        *buf = nb;
        *cap = ncap;
    }

    if (*len > 0) {
        (*buf)[(*len)++] = ' ';
    }
    if (!need_quotes) {
        memcpy(*buf + *len, arg, arg_len);
        *len += arg_len;
        (*buf)[*len] = '\0';
        return;
    }

    (*buf)[(*len)++] = '"';
    size_t bs_count = 0;
    for (const char *p = arg; *p != '\0'; ++p) {
        if (*p == '\\') {
            bs_count += 1u;
        } else if (*p == '"') {
            for (size_t k = 0; k < bs_count * 2u + 1u; ++k) (*buf)[(*len)++] = '\\';
            (*buf)[(*len)++] = '"';
            bs_count = 0;
        } else {
            for (size_t k = 0; k < bs_count; ++k) (*buf)[(*len)++] = '\\';
            bs_count = 0;
            (*buf)[(*len)++] = *p;
        }
    }
    for (size_t k = 0; k < bs_count * 2u; ++k) (*buf)[(*len)++] = '\\';
    (*buf)[(*len)++] = '"';
    (*buf)[*len] = '\0';
}
#endif

static char *probe_tool_in_dir(Arena *arena, const char *dir, const char *name) {
    if (dir == NULL || dir[0] == '\0' || name == NULL || name[0] == '\0') return NULL;
#ifdef _WIN32
    char *cand = cli_path_join(arena, dir, name);
    if (!has_exe_ext(name)) {
        size_t clen = strlen(cand);
        char *with_exe = (char *)solid_arena_calloc(arena, clen + 5u, 1u);
        memcpy(with_exe, cand, clen);
        memcpy(with_exe + clen, ".exe", 5u);
        if (cli_file_exists(with_exe)) return with_exe;
    }
    if (cli_file_exists(cand)) return cand;
    return NULL;
#else
    char *cand = cli_path_join(arena, dir, name);
    if (access(cand, X_OK) == 0 && cli_file_exists(cand)) return cand;
    return NULL;
#endif
}

char *cli_find_executable(
    Arena *arena,
    const char *name,
    const char *exe_dir,
    const char *solid_home
) {
    if (name == NULL || name[0] == '\0') return NULL;

    /* 1. Next to solid executable */
    char *hit = probe_tool_in_dir(arena, exe_dir, name);
    if (hit != NULL) return hit;

    /* 2. <solid_home>/bin */
    if (solid_home != NULL && solid_home[0] != '\0') {
        char *sh_bin = cli_path_join(arena, solid_home, "bin");
        hit = probe_tool_in_dir(arena, sh_bin, name);
        if (hit != NULL) return hit;
    }

    /* 3. System PATH */
    const char *path_env = getenv("PATH");
    if (path_env == NULL) return NULL;
#ifdef _WIN32
    const char sep = ';';
#else
    const char sep = ':';
#endif
    const char *p = path_env;
    for (;;) {
        const char *end = strchr(p, sep);
        size_t len = (end != NULL) ? (size_t)(end - p) : strlen(p);
        if (len > 0) {
            /* Strip optional quotes on Windows PATH entries */
            const char *seg_s = p;
            size_t seg_l = len;
            if (seg_l >= 2 && seg_s[0] == '"' && seg_s[seg_l - 1] == '"') {
                seg_s += 1;
                seg_l -= 2;
            }
            if (seg_l > 0) {
                char *dir = solid_arena_strndup(arena, seg_s, seg_l);
                hit = probe_tool_in_dir(arena, dir, name);
                if (hit != NULL) return hit;
            }
        }
        if (end == NULL) break;
        p = end + 1;
    }
    return NULL;
}

CliProcessResult cli_run_process(
    Arena *arena,
    const char *const *argv,
    size_t argc,
    const char *cwd,
    bool capture_output
) {
    CliProcessResult res;
    memset(&res, 0, sizeof(res));
    if (argv == NULL || argc == 0 || argv[0] == NULL) {
        return res;
    }

#ifdef _WIN32
    char *cmd_utf8 = NULL;
    size_t cmd_len = 0;
    size_t cmd_cap = 0;
    for (size_t i = 0; i < argc; ++i) {
        append_quoted_arg(&cmd_utf8, &cmd_len, &cmd_cap, argv[i] ? argv[i] : "");
    }
    wchar_t *wcmd = proc_utf8_to_wide(cmd_utf8);
    solid_free(cmd_utf8);
    wchar_t *wcwd = (cwd != NULL && cwd[0] != '\0') ? proc_utf8_to_wide(cwd) : NULL;

    SECURITY_ATTRIBUTES sa;
    memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE pipe_r = NULL;
    HANDLE pipe_w = NULL;
    STARTUPINFOW si;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);

    if (capture_output) {
        if (!CreatePipe(&pipe_r, &pipe_w, &sa, 0)) {
            solid_free(wcmd);
            solid_free(wcwd);
            return res;
        }
        SetHandleInformation(pipe_r, HANDLE_FLAG_INHERIT, 0);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        si.hStdOutput = pipe_w;
        si.hStdError = pipe_w;
    }

    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));
    DWORD flags = capture_output ? CREATE_NO_WINDOW : 0u;
    BOOL ok = CreateProcessW(
        NULL, wcmd, NULL, NULL,
        capture_output ? TRUE : TRUE,
        flags, NULL, wcwd, &si, &pi
    );
    solid_free(wcmd);
    solid_free(wcwd);

    if (capture_output) {
        CloseHandle(pipe_w);
    }

    if (!ok) {
        if (pipe_r != NULL) CloseHandle(pipe_r);
        return res;
    }

    res.spawned = true;
    if (capture_output) {
        char *cap_buf = NULL;
        size_t cap_len = 0;
        size_t cap_alloc = 0;
        char chunk[4096];
        DWORD got = 0;
        while (ReadFile(pipe_r, chunk, sizeof(chunk), &got, NULL) && got > 0) {
            if (cap_len + (size_t)got + 1u > cap_alloc) {
                size_t na = (cap_alloc == 0) ? 4096u : (cap_alloc * 2u);
                while (na < cap_len + (size_t)got + 1u) na *= 2u;
                char *nb = (char *)solid_malloc(na);
                if (cap_len > 0) memcpy(nb, cap_buf, cap_len);
                solid_free(cap_buf);
                cap_buf = nb;
                cap_alloc = na;
            }
            memcpy(cap_buf + cap_len, chunk, (size_t)got);
            cap_len += (size_t)got;
        }
        CloseHandle(pipe_r);
        if (cap_len > 0) {
            res.captured_output = solid_arena_strndup(arena, cap_buf, cap_len);
            res.captured_len = cap_len;
        }
        solid_free(cap_buf);
    }

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    res.exit_code = (int)code;
    return res;
#else
    int pipefd[2] = {-1, -1};
    if (capture_output) {
        if (pipe(pipefd) != 0) return res;
    }

    char **cargv = (char **)solid_malloc((argc + 1u) * sizeof(char *));
    for (size_t i = 0; i < argc; ++i) {
        const char *s = argv[i] ? argv[i] : "";
        size_t sl = strlen(s);
        cargv[i] = (char *)solid_malloc(sl + 1u);
        memcpy(cargv[i], s, sl + 1u);
    }
    cargv[argc] = NULL;

    pid_t pid = fork();
    if (pid < 0) {
        for (size_t i = 0; i < argc; ++i) solid_free(cargv[i]);
        solid_free(cargv);
        if (capture_output) {
            close(pipefd[0]);
            close(pipefd[1]);
        }
        return res;
    }
    if (pid == 0) {
        if (cwd != NULL && cwd[0] != '\0') {
            if (chdir(cwd) != 0) _exit(127);
        }
        if (capture_output) {
            close(pipefd[0]);
            dup2(pipefd[1], STDOUT_FILENO);
            dup2(pipefd[1], STDERR_FILENO);
            close(pipefd[1]);
        }
        execvp(cargv[0], cargv);
        _exit(127);
    }

    for (size_t i = 0; i < argc; ++i) solid_free(cargv[i]);
    solid_free(cargv);

    res.spawned = true;
    if (capture_output) {
        close(pipefd[1]);
        char *cap_buf = NULL;
        size_t cap_len = 0;
        size_t cap_alloc = 0;
        char chunk[4096];
        for (;;) {
            ssize_t got = read(pipefd[0], chunk, sizeof(chunk));
            if (got < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (got == 0) break;
            if (cap_len + (size_t)got + 1u > cap_alloc) {
                size_t na = (cap_alloc == 0) ? 4096u : (cap_alloc * 2u);
                while (na < cap_len + (size_t)got + 1u) na *= 2u;
                char *nb = (char *)solid_malloc(na);
                if (cap_len > 0) memcpy(nb, cap_buf, cap_len);
                solid_free(cap_buf);
                cap_buf = nb;
                cap_alloc = na;
            }
            memcpy(cap_buf + cap_len, chunk, (size_t)got);
            cap_len += (size_t)got;
        }
        close(pipefd[0]);
        if (cap_len > 0) {
            res.captured_output = solid_arena_strndup(arena, cap_buf, cap_len);
            res.captured_len = cap_len;
        }
        solid_free(cap_buf);
    }

    int status = 0;
    while (waitpid(pid, &status, 0) < 0) {
        if (errno != EINTR) break;
    }
    if (WIFEXITED(status)) {
        res.exit_code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        res.exit_code = 128 + WTERMSIG(status);
    } else {
        res.exit_code = 1;
    }
    return res;
#endif
}
