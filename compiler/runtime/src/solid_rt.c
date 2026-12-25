/*
 * SOLID-LANG minimal target runtime (solid_rt).
 * Zero heap allocation, zero stdio buffering/locks, zero static constructors.
 */
#include <stddef.h>
#include <stdint.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <errno.h>
#include <unistd.h>
#endif

#ifdef _WIN32
__declspec(noreturn)
#else
__attribute__((noreturn, visibility("hidden")))
#endif
void __solid_trap(const uint8_t *msg_ptr, size_t msg_len);

#ifdef _WIN32
static void write_all_win32(HANDLE h, const uint8_t *data, size_t len) {
    size_t written_total = 0;
    while (written_total < len) {
        size_t rem = len - written_total;
        DWORD chunk = (rem > 0x7FFFFFFFu) ? 0x7FFFFFFFu : (DWORD)rem;
        DWORD wrote = 0;
        if (!WriteFile(h, data + written_total, chunk, &wrote, NULL) || wrote == 0) {
            break;
        }
        written_total += (size_t)wrote;
    }
}

__declspec(noreturn) void __solid_trap(const uint8_t *msg_ptr, size_t msg_len) {
    HANDLE err_h = GetStdHandle(STD_ERROR_HANDLE);
    if (err_h != NULL && err_h != INVALID_HANDLE_VALUE) {
        if (msg_ptr != NULL && msg_len > 0) {
            write_all_win32(err_h, msg_ptr, msg_len);
        }
        const uint8_t nl = (uint8_t)'\n';
        write_all_win32(err_h, &nl, 1u);
    }
    TerminateProcess(GetCurrentProcess(), 134u);
    for (;;) {
    }
}
#else
static void write_all_posix(int fd, const uint8_t *data, size_t len) {
    size_t written_total = 0;
    while (written_total < len) {
        ssize_t n = write(fd, data + written_total, len - written_total);
        if (n < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (n == 0) break;
        written_total += (size_t)n;
    }
}

__attribute__((noreturn, visibility("hidden"))) void __solid_trap(const uint8_t *msg_ptr, size_t msg_len) {
    if (msg_ptr != NULL && msg_len > 0) {
        write_all_posix(STDERR_FILENO, msg_ptr, msg_len);
    }
    const uint8_t nl = (uint8_t)'\n';
    write_all_posix(STDERR_FILENO, &nl, 1u);
    _exit(134);
}
#endif
