#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <io.h>
#include <windows.h>
#else
#include <limits.h>
#include <unistd.h>
#ifdef __APPLE__
#include <mach-o/dyld.h>
#endif
#endif

#include "cli_internal.h"

#include <stdio.h>
#include <stdlib.h>

static char *get_host_exe_path(Arena *arena, const char *argv0) {
#ifdef _WIN32
    wchar_t wbuf[32768];
    DWORD len = GetModuleFileNameW(NULL, wbuf, (DWORD)(sizeof(wbuf) / sizeof(wbuf[0])));
    if (len > 0 && len < (DWORD)(sizeof(wbuf) / sizeof(wbuf[0]))) {
        int need = WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, NULL, 0, NULL, NULL);
        if (need > 0) {
            char *utf8 = (char *)solid_arena_calloc(arena, (size_t)need, 1u);
            if (WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, utf8, need, NULL, NULL) > 0) {
                return utf8;
            }
        }
    }
    return cli_arena_strdup(arena, argv0 ? argv0 : "solid");
#elif defined(__APPLE__)
    uint32_t sz = 0;
    (void)_NSGetExecutablePath(NULL, &sz);
    if (sz > 0) {
        char *buf = (char *)solid_arena_calloc(arena, (size_t)sz + 1u, 1u);
        if (_NSGetExecutablePath(buf, &sz) == 0) {
            return buf;
        }
    }
    return cli_arena_strdup(arena, argv0 ? argv0 : "solid");
#else
    char buf[4096];
    ssize_t n = readlink("/proc/self/exe", buf, sizeof(buf) - 1u);
    if (n > 0) {
        buf[n] = '\0';
        return cli_arena_strdup(arena, buf);
    }
    return cli_arena_strdup(arena, argv0 ? argv0 : "solid");
#endif
}

static char *get_host_cwd(Arena *arena) {
#ifdef _WIN32
    DWORD need = GetCurrentDirectoryW(0, NULL);
    if (need > 0) {
        wchar_t *wbuf = (wchar_t *)solid_malloc(((size_t)need + 1u) * sizeof(wchar_t));
        DWORD got = GetCurrentDirectoryW(need, wbuf);
        if (got > 0) {
            int u8 = WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, NULL, 0, NULL, NULL);
            if (u8 > 0) {
                char *utf8 = (char *)solid_arena_calloc(arena, (size_t)u8, 1u);
                if (WideCharToMultiByte(CP_UTF8, 0, wbuf, -1, utf8, u8, NULL, NULL) > 0) {
                    solid_free(wbuf);
                    return utf8;
                }
            }
        }
        solid_free(wbuf);
    }
    return cli_arena_strdup(arena, ".");
#else
    char buf[4096];
    if (getcwd(buf, sizeof(buf)) != NULL) {
        return cli_arena_strdup(arena, buf);
    }
    return cli_arena_strdup(arena, ".");
#endif
}

int main(int argc, char **argv) {
#ifdef _WIN32
    SetConsoleOutputCP(CP_UTF8);
#endif
    Arena *boot = solid_arena_create();

    CliEnv env;
    env.exe_path = get_host_exe_path(boot, (argc > 0) ? argv[0] : "solid");
    env.cwd = get_host_cwd(boot);
    env.env_solid_home = getenv("SOLID_HOME");
    env.env_no_color = getenv("NO_COLOR");
#ifdef _WIN32
    env.stderr_is_tty = (_isatty(_fileno(stderr)) != 0);
#else
    env.stderr_is_tty = (isatty(STDERR_FILENO) != 0);
#endif
    env.out_stream = stdout;
    env.err_stream = stderr;

    int rc = solid_cli_run_with_env(argc, (const char *const *)argv, &env);
    solid_arena_destroy(boot);
    return rc;
}
