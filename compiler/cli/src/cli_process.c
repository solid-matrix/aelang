#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/wait.h>
#include <time.h>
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
    wchar_t *buf = (wchar_t *)ae_malloc((size_t)need * sizeof(wchar_t));
    if (MultiByteToWideChar(CP_UTF8, 0, s, -1, buf, need) <= 0) {
        ae_free(buf);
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
        char *nb = (char *)ae_malloc(ncap);
        if (*len > 0) memcpy(nb, *buf, *len);
        ae_free(*buf);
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
        char *with_exe = (char *)ae_arena_calloc(arena, clen + 5u, 1u);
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
    const char *ae_home
) {
    if (name == NULL || name[0] == '\0') return NULL;

    /* 1. Next to ae executable */
    char *hit = probe_tool_in_dir(arena, exe_dir, name);
    if (hit != NULL) return hit;

    /* 2. <ae_home>/bin */
    if (ae_home != NULL && ae_home[0] != '\0') {
        char *sh_bin = cli_path_join(arena, ae_home, "bin");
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
                char *dir = ae_arena_strndup(arena, seg_s, seg_l);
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
    ae_free(cmd_utf8);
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
            ae_free(wcmd);
            ae_free(wcwd);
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
    ae_free(wcmd);
    ae_free(wcwd);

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
                char *nb = (char *)ae_malloc(na);
                if (cap_len > 0) memcpy(nb, cap_buf, cap_len);
                ae_free(cap_buf);
                cap_buf = nb;
                cap_alloc = na;
            }
            memcpy(cap_buf + cap_len, chunk, (size_t)got);
            cap_len += (size_t)got;
        }
        CloseHandle(pipe_r);
        if (cap_len > 0) {
            res.captured_output = ae_arena_strndup(arena, cap_buf, cap_len);
            res.captured_len = cap_len;
        }
        ae_free(cap_buf);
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

    char **cargv = (char **)ae_malloc((argc + 1u) * sizeof(char *));
    for (size_t i = 0; i < argc; ++i) {
        const char *s = argv[i] ? argv[i] : "";
        size_t sl = strlen(s);
        cargv[i] = (char *)ae_malloc(sl + 1u);
        memcpy(cargv[i], s, sl + 1u);
    }
    cargv[argc] = NULL;

    pid_t pid = fork();
    if (pid < 0) {
        for (size_t i = 0; i < argc; ++i) ae_free(cargv[i]);
        ae_free(cargv);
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

    for (size_t i = 0; i < argc; ++i) ae_free(cargv[i]);
    ae_free(cargv);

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
                char *nb = (char *)ae_malloc(na);
                if (cap_len > 0) memcpy(nb, cap_buf, cap_len);
                ae_free(cap_buf);
                cap_buf = nb;
                cap_alloc = na;
            }
            memcpy(cap_buf + cap_len, chunk, (size_t)got);
            cap_len += (size_t)got;
        }
        close(pipefd[0]);
        if (cap_len > 0) {
            res.captured_output = ae_arena_strndup(arena, cap_buf, cap_len);
            res.captured_len = cap_len;
        }
        ae_free(cap_buf);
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

/* ========================================================================= */
/* Monotonic clock & separate stdout/stderr capture with timeout (ae test)   */
/* ========================================================================= */
#ifdef _WIN32
static INIT_ONCE g_win_qpc_once = INIT_ONCE_STATIC_INIT;
static LARGE_INTEGER g_win_qpc_freq;

static BOOL CALLBACK init_win_qpc_freq(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    if (!QueryPerformanceFrequency(&g_win_qpc_freq)) {
        g_win_qpc_freq.QuadPart = 0;
    }
    return TRUE;
}
#endif

uint64_t cli_monotonic_ms(void) {
#ifdef _WIN32
    InitOnceExecuteOnce(&g_win_qpc_once, init_win_qpc_freq, NULL, NULL);
    if (g_win_qpc_freq.QuadPart > 0) {
        LARGE_INTEGER now;
        if (QueryPerformanceCounter(&now)) {
            uint64_t ticks = (uint64_t)now.QuadPart;
            uint64_t freq = (uint64_t)g_win_qpc_freq.QuadPart;
            return (ticks / freq) * 1000u + ((ticks % freq) * 1000u) / freq;
        }
    }
    return (uint64_t)GetTickCount64();
#else
    struct timespec ts;
    if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) return 0u;
    return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000L);
#endif
}

void cli_capture_result_free(CliCaptureResult *res) {
    if (res == NULL) return;
    ae_free(res->stdout_data);
    ae_free(res->stderr_data);
    res->stdout_data = NULL;
    res->stdout_len = 0;
    res->stderr_data = NULL;
    res->stderr_len = 0;
}

static void cap_buf_append(char **buf, size_t *len, size_t *cap, const char *data, size_t n) {
    if (n == 0) return;
    if (*len + n + 1u > *cap) {
        size_t nc = (*cap == 0) ? 4096u : (*cap * 2u);
        while (nc < *len + n + 1u) nc *= 2u;
        char *nb = (char *)ae_malloc(nc);
        if (*len > 0) memcpy(nb, *buf, *len);
        ae_free(*buf);
        *buf = nb;
        *cap = nc;
    }
    memcpy(*buf + *len, data, n);
    *len += n;
    (*buf)[*len] = '\0';
}

#ifdef _WIN32
static INIT_ONCE g_win_spawn_lock_once = INIT_ONCE_STATIC_INIT;
static CRITICAL_SECTION g_win_spawn_cs;

static BOOL CALLBACK init_win_spawn_cs(PINIT_ONCE once, PVOID param, PVOID *ctx) {
    (void)once;
    (void)param;
    (void)ctx;
    InitializeCriticalSection(&g_win_spawn_cs);
    return TRUE;
}

typedef struct WinStreamShared {
    CRITICAL_SECTION lock;
    HANDLE reset_event;
    uint64_t timeout_ms;
    uint64_t deadline_ms;
    CliStreamOnChunkFn on_chunk;
    void *user_ctx;
} WinStreamShared;

typedef struct WinPipeReaderCtx {
    HANDLE handle;
    bool is_stderr;
    WinStreamShared *shared;
    char *buf;
    size_t len;
    size_t cap;
} WinPipeReaderCtx;

static DWORD WINAPI win_pipe_reader_thread(LPVOID arg) {
    WinPipeReaderCtx *rc = (WinPipeReaderCtx *)arg;
    char chunk[4096];
    DWORD got = 0;
    while (ReadFile(rc->handle, chunk, sizeof(chunk), &got, NULL) && got > 0) {
        EnterCriticalSection(&rc->shared->lock);
        size_t added_offset = rc->len;
        cap_buf_append(&rc->buf, &rc->len, &rc->cap, chunk, (size_t)got);
        if (rc->shared->on_chunk != NULL) {
            uint64_t now = cli_monotonic_ms();
            CliStreamChunkInfo info;
            info.is_stderr = rc->is_stderr;
            info.full_buf = rc->buf;
            info.full_len = rc->len;
            info.added_offset = added_offset;
            info.now_ms = now;
            if (rc->shared->on_chunk(rc->shared->user_ctx, &info) && rc->shared->timeout_ms > 0u) {
                rc->shared->deadline_ms = now + rc->shared->timeout_ms;
                if (rc->shared->reset_event != NULL) {
                    SetEvent(rc->shared->reset_event);
                }
            }
        }
        LeaveCriticalSection(&rc->shared->lock);
    }
    return 0;
}
#endif

CliCaptureResult cli_run_process_streaming(
    const char *const *argv,
    size_t argc,
    const char *cwd,
    uint64_t timeout_ms,
    CliStreamOnChunkFn on_chunk,
    void *user_ctx
) {
    CliCaptureResult res;
    memset(&res, 0, sizeof(res));
    if (argv == NULL || argc == 0 || argv[0] == NULL) return res;

    uint64_t t0 = cli_monotonic_ms();

#ifdef _WIN32
    char *cmd_utf8 = NULL;
    size_t cmd_len = 0;
    size_t cmd_cap = 0;
    for (size_t i = 0; i < argc; ++i) {
        append_quoted_arg(&cmd_utf8, &cmd_len, &cmd_cap, argv[i] ? argv[i] : "");
    }
    wchar_t *wcmd = proc_utf8_to_wide(cmd_utf8);
    ae_free(cmd_utf8);
    wchar_t *wcwd = (cwd != NULL && cwd[0] != '\0') ? proc_utf8_to_wide(cwd) : NULL;

    InitOnceExecuteOnce(&g_win_spawn_lock_once, init_win_spawn_cs, NULL, NULL);

    SECURITY_ATTRIBUTES sa;
    memset(&sa, 0, sizeof(sa));
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE out_r = NULL, out_w = NULL;
    HANDLE err_r = NULL, err_w = NULL;
    PROCESS_INFORMATION pi;
    memset(&pi, 0, sizeof(pi));
    BOOL ok = FALSE;

    /* Serialize pipe creation + CreateProcessW so parallel workers cannot inherit each other's write ends */
    EnterCriticalSection(&g_win_spawn_cs);
    if (CreatePipe(&out_r, &out_w, &sa, 0) && CreatePipe(&err_r, &err_w, &sa, 0)) {
        SetHandleInformation(out_r, HANDLE_FLAG_INHERIT, 0);
        SetHandleInformation(err_r, HANDLE_FLAG_INHERIT, 0);

        STARTUPINFOW si;
        memset(&si, 0, sizeof(si));
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
        si.hStdOutput = out_w;
        si.hStdError = err_w;

        ok = CreateProcessW(NULL, wcmd, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, wcwd, &si, &pi);
    }
    if (out_w != NULL) CloseHandle(out_w);
    if (err_w != NULL) CloseHandle(err_w);
    LeaveCriticalSection(&g_win_spawn_cs);

    ae_free(wcmd);
    ae_free(wcwd);

    if (!ok) {
        if (out_r != NULL) CloseHandle(out_r);
        if (err_r != NULL) CloseHandle(err_r);
        res.duration_ms = cli_monotonic_ms() - t0;
        return res;
    }

    res.spawned = true;

    WinStreamShared shared;
    memset(&shared, 0, sizeof(shared));
    InitializeCriticalSection(&shared.lock);
    shared.reset_event = CreateEventW(NULL, FALSE, FALSE, NULL);
    shared.timeout_ms = timeout_ms;
    shared.deadline_ms = (timeout_ms > 0u) ? (t0 + timeout_ms) : 0u;
    shared.on_chunk = on_chunk;
    shared.user_ctx = user_ctx;

    WinPipeReaderCtx out_ctx;
    WinPipeReaderCtx err_ctx;
    memset(&out_ctx, 0, sizeof(out_ctx));
    memset(&err_ctx, 0, sizeof(err_ctx));
    out_ctx.handle = out_r;
    out_ctx.is_stderr = false;
    out_ctx.shared = &shared;
    err_ctx.handle = err_r;
    err_ctx.is_stderr = true;
    err_ctx.shared = &shared;

    HANDLE th_out = CreateThread(NULL, 0, win_pipe_reader_thread, &out_ctx, 0, NULL);
    HANDLE th_err = CreateThread(NULL, 0, win_pipe_reader_thread, &err_ctx, 0, NULL);

    for (;;) {
        DWORD wait_ms = INFINITE;
        if (timeout_ms > 0u) {
            EnterCriticalSection(&shared.lock);
            uint64_t dl = shared.deadline_ms;
            LeaveCriticalSection(&shared.lock);
            uint64_t now = cli_monotonic_ms();
            if (now >= dl) {
                res.timed_out = true;
                TerminateProcess(pi.hProcess, 137u);
                WaitForSingleObject(pi.hProcess, 5000u);
                break;
            }
            uint64_t rem = dl - now;
            wait_ms = (rem >= 0xFFFFFFFEu) ? 0xFFFFFFFDu : (DWORD)rem;
        }

        if (shared.reset_event != NULL && timeout_ms > 0u) {
            HANDLE waits[2] = {pi.hProcess, shared.reset_event};
            DWORD wr = WaitForMultipleObjects(2u, waits, FALSE, wait_ms);
            if (wr == WAIT_OBJECT_0) {
                break;
            }
            if (wr == WAIT_OBJECT_0 + 1u) {
                continue;
            }
            if (wr == WAIT_TIMEOUT) {
                EnterCriticalSection(&shared.lock);
                uint64_t dl = shared.deadline_ms;
                LeaveCriticalSection(&shared.lock);
                if (cli_monotonic_ms() >= dl) {
                    res.timed_out = true;
                    TerminateProcess(pi.hProcess, 137u);
                    WaitForSingleObject(pi.hProcess, 5000u);
                    break;
                }
                continue;
            }
            break;
        } else {
            DWORD wr = WaitForSingleObject(pi.hProcess, wait_ms);
            if (wr == WAIT_TIMEOUT) {
                res.timed_out = true;
                TerminateProcess(pi.hProcess, 137u);
                WaitForSingleObject(pi.hProcess, 5000u);
            }
            break;
        }
    }

    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    if (th_out != NULL) {
        WaitForSingleObject(th_out, 5000u);
        CloseHandle(th_out);
    }
    if (th_err != NULL) {
        WaitForSingleObject(th_err, 5000u);
        CloseHandle(th_err);
    }
    CloseHandle(out_r);
    CloseHandle(err_r);
    if (shared.reset_event != NULL) CloseHandle(shared.reset_event);
    DeleteCriticalSection(&shared.lock);

    res.exit_code = (int)code;
    res.stdout_data = out_ctx.buf;
    res.stdout_len = out_ctx.len;
    res.stderr_data = err_ctx.buf;
    res.stderr_len = err_ctx.len;
    res.duration_ms = cli_monotonic_ms() - t0;
    return res;
#else
    int out_pipe[2] = {-1, -1};
    int err_pipe[2] = {-1, -1};
    if (pipe(out_pipe) != 0) {
        res.duration_ms = cli_monotonic_ms() - t0;
        return res;
    }
    if (pipe(err_pipe) != 0) {
        close(out_pipe[0]);
        close(out_pipe[1]);
        res.duration_ms = cli_monotonic_ms() - t0;
        return res;
    }

    fcntl(out_pipe[0], F_SETFD, FD_CLOEXEC);
    fcntl(out_pipe[1], F_SETFD, FD_CLOEXEC);
    fcntl(err_pipe[0], F_SETFD, FD_CLOEXEC);
    fcntl(err_pipe[1], F_SETFD, FD_CLOEXEC);

    char **cargv = (char **)ae_malloc((argc + 1u) * sizeof(char *));
    for (size_t i = 0; i < argc; ++i) {
        const char *s = argv[i] ? argv[i] : "";
        size_t sl = strlen(s);
        cargv[i] = (char *)ae_malloc(sl + 1u);
        memcpy(cargv[i], s, sl + 1u);
    }
    cargv[argc] = NULL;

    pid_t pid = fork();
    if (pid < 0) {
        for (size_t i = 0; i < argc; ++i) ae_free(cargv[i]);
        ae_free(cargv);
        close(out_pipe[0]);
        close(out_pipe[1]);
        close(err_pipe[0]);
        close(err_pipe[1]);
        res.duration_ms = cli_monotonic_ms() - t0;
        return res;
    }
    if (pid == 0) {
        setpgid(0, 0);
        if (cwd != NULL && cwd[0] != '\0') {
            if (chdir(cwd) != 0) _exit(127);
        }
        dup2(out_pipe[1], STDOUT_FILENO);
        dup2(err_pipe[1], STDERR_FILENO);
        close(out_pipe[0]);
        close(out_pipe[1]);
        close(err_pipe[0]);
        close(err_pipe[1]);
        execvp(cargv[0], cargv);
        _exit(127);
    }

    for (size_t i = 0; i < argc; ++i) ae_free(cargv[i]);
    ae_free(cargv);
    close(out_pipe[1]);
    close(err_pipe[1]);

    res.spawned = true;
    int f_out = fcntl(out_pipe[0], F_GETFL, 0);
    if (f_out >= 0) fcntl(out_pipe[0], F_SETFL, f_out | O_NONBLOCK);
    int f_err = fcntl(err_pipe[0], F_GETFL, 0);
    if (f_err >= 0) fcntl(err_pipe[0], F_SETFL, f_err | O_NONBLOCK);

    char *out_buf = NULL, *err_buf = NULL;
    size_t out_len = 0, out_cap = 0;
    size_t err_len = 0, err_cap = 0;
    bool out_open = true;
    bool err_open = true;
    uint64_t deadline_base = t0;
    char chunk[4096];

    while (out_open || err_open) {
        int poll_ms = -1;
        if (timeout_ms > 0u) {
            uint64_t now = cli_monotonic_ms();
            uint64_t elapsed = (now >= deadline_base) ? (now - deadline_base) : 0u;
            if (elapsed >= timeout_ms) {
                res.timed_out = true;
                kill(-pid, SIGKILL);
                kill(pid, SIGKILL);
                break;
            }
            uint64_t rem = timeout_ms - elapsed;
            poll_ms = (rem > 60000u) ? 60000 : (int)rem;
        }

        struct pollfd pfds[2];
        nfds_t nfds = 0;
        int out_slot = -1, err_slot = -1;
        if (out_open) {
            out_slot = (int)nfds;
            pfds[nfds].fd = out_pipe[0];
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds += 1u;
        }
        if (err_open) {
            err_slot = (int)nfds;
            pfds[nfds].fd = err_pipe[0];
            pfds[nfds].events = POLLIN;
            pfds[nfds].revents = 0;
            nfds += 1u;
        }

        int pr = poll(pfds, nfds, poll_ms);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (pr == 0) {
            continue;
        }

        if (out_slot >= 0 && (pfds[out_slot].revents & (POLLIN | POLLHUP | POLLERR))) {
            for (;;) {
                ssize_t got = read(out_pipe[0], chunk, sizeof(chunk));
                if (got > 0) {
                    size_t added_offset = out_len;
                    cap_buf_append(&out_buf, &out_len, &out_cap, chunk, (size_t)got);
                    if (on_chunk != NULL) {
                        uint64_t now = cli_monotonic_ms();
                        CliStreamChunkInfo info = {false, out_buf, out_len, added_offset, now};
                        if (on_chunk(user_ctx, &info)) {
                            deadline_base = now;
                        }
                    }
                } else if (got == 0) {
                    out_open = false;
                    break;
                } else {
                    if (errno == EINTR) continue;
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    out_open = false;
                    break;
                }
            }
        }
        if (err_slot >= 0 && (pfds[err_slot].revents & (POLLIN | POLLHUP | POLLERR))) {
            for (;;) {
                ssize_t got = read(err_pipe[0], chunk, sizeof(chunk));
                if (got > 0) {
                    size_t added_offset = err_len;
                    cap_buf_append(&err_buf, &err_len, &err_cap, chunk, (size_t)got);
                    if (on_chunk != NULL) {
                        uint64_t now = cli_monotonic_ms();
                        CliStreamChunkInfo info = {true, err_buf, err_len, added_offset, now};
                        if (on_chunk(user_ctx, &info)) {
                            deadline_base = now;
                        }
                    }
                } else if (got == 0) {
                    err_open = false;
                    break;
                } else {
                    if (errno == EINTR) continue;
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    err_open = false;
                    break;
                }
            }
        }
    }

    close(out_pipe[0]);
    close(err_pipe[0]);

    int status = 0;
    if (!res.timed_out && timeout_ms > 0u) {
        /* Guard against a child that closed stdout/stderr early and then hung */
        for (;;) {
            pid_t wr = waitpid(pid, &status, WNOHANG);
            if (wr == pid) break;
            if (wr < 0) {
                if (errno == EINTR) continue;
                break;
            }
            uint64_t now = cli_monotonic_ms();
            uint64_t elapsed = (now >= deadline_base) ? (now - deadline_base) : 0u;
            if (elapsed >= timeout_ms) {
                res.timed_out = true;
                kill(-pid, SIGKILL);
                kill(pid, SIGKILL);
                while (waitpid(pid, &status, 0) < 0) {
                    if (errno == EINTR) continue;
                    break;
                }
                break;
            }
            struct timespec ts = {0, 5000000L}; /* 5 ms */
            (void)nanosleep(&ts, NULL);
        }
    } else {
        while (waitpid(pid, &status, 0) < 0) {
            if (errno == EINTR) continue;
            break;
        }
    }
    if (WIFEXITED(status)) {
        res.exit_code = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        res.signaled = true;
        res.exit_code = 128 + WTERMSIG(status);
    } else {
        res.exit_code = 1;
    }
    res.stdout_data = out_buf;
    res.stdout_len = out_len;
    res.stderr_data = err_buf;
    res.stderr_len = err_len;
    res.duration_ms = cli_monotonic_ms() - t0;
    return res;
#endif
}

CliCaptureResult cli_run_process_captured(
    const char *const *argv,
    size_t argc,
    const char *cwd,
    uint64_t timeout_ms
) {
    return cli_run_process_streaming(argv, argc, cwd, timeout_ms, NULL, NULL);
}
