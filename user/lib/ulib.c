#include "ulib.h"
#include <stdarg.h>

int syscall3(uint32_t number, uint32_t a, uint32_t b, uint32_t c) {
    int result;

    asm volatile("int $0x80"
                 : "=a"(result)
                 : "a"(number), "b"(a), "c"(b), "d"(c)
                 : "memory", "cc");
    return result;
}

void exit(int status) {
    while (1) {
        (void)syscall3(SYS_EXIT, (uint32_t)status, 0, 0);
    }
}

int udp_node(void) {
    return syscall3(SYS_UDP_NODE, 0, 0, 0);
}

int udp_bind(uint32_t port) {
    return syscall3(SYS_UDP_BIND, port, 0, 0);
}

int udp_send(const struct udp_datagram *packet) {
    return syscall3(SYS_UDP_SEND, (uint32_t)packet, 0, 0);
}

int udp_recv(struct udp_datagram *packet) {
    return syscall3(SYS_UDP_RECV, (uint32_t)packet, 0, 0);
}

void udp_close(void) {
    (void)syscall3(SYS_UDP_CLOSE, 0, 0, 0);
}

int fork(void) {
    return syscall3(SYS_FORK, 0, 0, 0);
}

int fork_job(int group, int foreground) {
    return syscall3(SYS_FORK_JOB, (uint32_t)group, (uint32_t)foreground, 0);
}

int exec(const char *path, char *const argv[]) {
    return syscall3(SYS_EXEC, (uint32_t)path, (uint32_t)argv, 0);
}

int waitpid(int pid, uint32_t *status, uint32_t options) {
    int result;

    do {
        result = syscall3(SYS_WAITPID, (uint32_t)pid, (uint32_t)status,
                          options);
    } while ((uint32_t)result == SYSCALL_EAGAIN);
    return result;
}

int getpid(void) {
    return syscall3(SYS_GETPID, 0, 0, 0);
}

int getuid(void) {
    return syscall3(SYS_GETUID, 0, 0, 0);
}

int getgid(void) {
    return syscall3(SYS_GETGID, 0, 0, 0);
}

int setgid(uint32_t gid) {
    return syscall3(SYS_SETGID, gid, 0, 0);
}

int getgroups(uint32_t capacity, uint32_t *groups) {
    return syscall3(SYS_GETGROUPS, capacity, (uint32_t)groups, 0);
}

int setgroups(uint32_t count, const uint32_t *groups) {
    return syscall3(SYS_SETGROUPS, count, (uint32_t)groups, 0);
}

int setuid(uint32_t uid) {
    return syscall3(SYS_SETUID, uid, 0, 0);
}

int kill(int pid, int signal) {
    return syscall3(SYS_KILL, (uint32_t)pid, (uint32_t)signal, 0);
}

/* Entered directly from the kernel with an ordinary i386 call frame. */
static void signal_trampoline(int signum, sighandler_t handler) {
    handler(signum);
    (void)syscall3(SYS_SIGRETURN, 0, 0, 0);
    __builtin_trap();
}

sighandler_t signal(int signum, sighandler_t handler) {
    uint32_t old = (uint32_t)syscall3(SYS_SIGNAL, (uint32_t)signum,
                                      (uint32_t)handler, (uint32_t)signal_trampoline);
    return old >= USER_SPACE_END ? SIG_ERR : (sighandler_t)old;
}

int sigprocmask(int how, const sigset_t *set, sigset_t *oldset) {
    return syscall3(SYS_SIGPROCMASK, (uint32_t)how, (uint32_t)set, (uint32_t)oldset);
}

sigset_t sigpending_mask(void) {
    return (sigset_t)syscall3(SYS_SIGPENDING, 0, 0, 0);
}

int setpgid(int pid, int pgid) {
    return syscall3(SYS_SETPGID, (uint32_t)pid, (uint32_t)pgid, 0);
}

int tcsetpgrp(int pgid) {
    return syscall3(SYS_TCSETPGRP, (uint32_t)pgid, 0, 0);
}

int alarm(uint32_t seconds) {
    return syscall3(SYS_ALARM, seconds, 0, 0);
}

int sleep_ms(uint32_t milliseconds) {
    return syscall3(SYS_SLEEP, milliseconds, 0, 0);
}

int yield(void) {
    return syscall3(SYS_YIELD, 0, 0, 0);
}

int open(const char *path, uint32_t flags) {
    return syscall3(SYS_OPEN, (uint32_t)path, flags, 0);
}

int close(int fd) {
    return syscall3(SYS_CLOSE, (uint32_t)fd, 0, 0);
}

int read(int fd, void *buffer, uint32_t count) {
    int result;

    do {
        result = syscall3(SYS_READ, (uint32_t)fd, (uint32_t)buffer, count);
    } while ((uint32_t)result == SYSCALL_EAGAIN);
    return result;
}

int write(int fd, const void *buffer, uint32_t count) {
    int result;

    do {
        result = syscall3(SYS_WRITE, (uint32_t)fd, (uint32_t)buffer, count);
    } while ((uint32_t)result == SYSCALL_EAGAIN);
    return result;
}

int try_read(int fd, void *buffer, uint32_t count) {
    return syscall3(SYS_TRY_READ, (uint32_t)fd, (uint32_t)buffer, count);
}

int try_write(int fd, const void *buffer, uint32_t count) {
    return syscall3(SYS_TRY_WRITE, (uint32_t)fd, (uint32_t)buffer, count);
}

int aio_read_start(int fd, uint32_t offset, uint32_t count) {
    return syscall3(SYS_AIO_READ_START, (uint32_t)fd, offset, count);
}

int aio_read_result(void *buffer, uint32_t capacity) {
    return syscall3(SYS_AIO_READ_RESULT, (uint32_t)buffer, capacity, 0);
}

int aio_read_cancel(void) {
    return syscall3(SYS_AIO_READ_CANCEL, 0, 0, 0);
}

int write_all(int fd, const void *buffer, uint32_t count) {
    const char *bytes = buffer;
    uint32_t done = 0;

    while (done < count) {
        int result = write(fd, bytes + done, count - done);
        if (result < 0) {
            return result;
        }
        if (result == 0) {
            return (int)SYSCALL_EIO;
        }
        done += (uint32_t)result;
    }
    return (int)done;
}

int lseek(int fd, int32_t offset, uint32_t whence) {
    return syscall3(SYS_LSEEK, (uint32_t)fd, (uint32_t)offset, whence);
}

int dup2(int old_fd, int new_fd) {
    return syscall3(SYS_DUP2, (uint32_t)old_fd, (uint32_t)new_fd, 0);
}

int pipe(int fds[2]) {
    return syscall3(SYS_PIPE, (uint32_t)&fds[0], (uint32_t)&fds[1], 0);
}

int poll(struct pollfd *fds, uint32_t nfds, int timeout_ms) {
    return syscall3(SYS_POLL, (uint32_t)fds, nfds, (uint32_t)timeout_ms);
}

int select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds,
           const struct timeval *timeout) {
    struct pollfd entries[FD_SETSIZE];
    fd_set readable = {0}, writable = {0};
    uint32_t count = 0;
    int milliseconds = -1;
    int ready = 0;

    if ((uint32_t)nfds > FD_SETSIZE || (exceptfds && exceptfds->bits)) {
        return (int)SYSCALL_EINVAL;
    }
    if (timeout) {
        if (timeout->tv_sec < 0 || timeout->tv_sec > INT32_MAX / 1000 ||
            timeout->tv_usec < 0 || timeout->tv_usec >= 1000000) {
            return (int)SYSCALL_EINVAL;
        }
        uint32_t ms = (uint32_t)timeout->tv_sec * 1000 +
                      ((uint32_t)timeout->tv_usec + 999) / 1000;
        if (ms > INT32_MAX) {
            return (int)SYSCALL_EINVAL;
        }
        milliseconds = (int)ms;
    }
    for (int fd = 0; fd < nfds; fd++) {
        int events = 0;
        if (readfds && FD_ISSET(fd, readfds)) {
            events |= POLLIN;
        }
        if (writefds && FD_ISSET(fd, writefds)) {
            events |= POLLOUT;
        }
        if (events) {
            entries[count++] = (struct pollfd){fd, events, 0};
        }
    }
    int result = poll(entries, count, milliseconds);
    if (result < 0) {
        return result;
    }
    for (uint32_t i = 0; i < count; i++) {
        const struct pollfd *p = &entries[i];
        if (p->revents & POLLNVAL) {
            return (int)SYSCALL_EBADF;
        }
        /* EOF and errors can also be collected without blocking. Count
         * each set bit, including a descriptor ready in both sets. */
        if ((p->events & POLLIN) && (p->revents & (POLLIN | POLLHUP | POLLERR))) {
            FD_SET(p->fd, &readable);
            ready++;
        }
        if ((p->events & POLLOUT) && (p->revents & (POLLOUT | POLLERR | POLLHUP))) {
            FD_SET(p->fd, &writable);
            ready++;
        }
    }
    if (readfds) {
        *readfds = readable;
    }
    if (writefds) {
        *writefds = writable;
    }
    return ready;
}

int unlink(const char *path) {
    return syscall3(SYS_UNLINK, (uint32_t)path, 0, 0);
}

int copyfile(const char *source, const char *target) {
    return syscall3(SYS_COPYFILE, (uint32_t)source, (uint32_t)target, 0);
}

int readdir(uint32_t index, struct sys_dirent *entry) {
    return syscall3(SYS_READDIR, index, (uint32_t)entry, 0);
}

int stat(const char *path, struct syscall_file_stat *out) {
    return syscall3(SYS_STAT, (uint32_t)path, (uint32_t)out, 0);
}

int chmod(const char *path, uint32_t mode) {
    return syscall3(SYS_CHMOD, (uint32_t)path, mode, 0);
}

int sync(void) {
    return syscall3(SYS_SYNC, 0, 0, 0);
}

int procinfo(uint32_t index, struct sys_procinfo *info) {
    return syscall3(SYS_PROCINFO, index, (uint32_t)info, 0);
}

int sysinfo(struct sys_sysinfo *info) {
    return syscall3(SYS_SYSINFO, (uint32_t)info, 0, 0);
}

int reboot(uint32_t command) {
    return syscall3(SYS_REBOOT, command, 0, 0);
}

int gfx_open(void) {
    return syscall3(SYS_GFX_OPEN, 0, 0, 0);
}

int gfx_blit(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
             const uint8_t *pixels) {
    if ((x | y | width | height) > UINT16_MAX) {
        return SYSCALL_EINVAL;
    }
    return syscall3(SYS_GFX_BLIT, x | (y << 16), width | (height << 16),
                    (uint32_t)pixels);
}

int gfx_close(void) {
    return syscall3(SYS_GFX_CLOSE, 0, 0, 0);
}

void clear_screen(void) {
    (void)syscall3(SYS_CLEAR, 0, 0, 0);
}

size_t strlen(const char *s) {
    size_t length = 0;

    while (s[length]) {
        length++;
    }
    return length;
}

int strcmp(const char *a, const char *b) {
    while (*a && *a == *b) {
        a++;
        b++;
    }
    return (unsigned char)*a - (unsigned char)*b;
}

int strncmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] != b[i] || !a[i]) {
            return (unsigned char)a[i] - (unsigned char)b[i];
        }
    }
    return 0;
}

char *strchr(const char *s, char c) {
    for (; *s; s++) {
        if (*s == c) {
            return (char *)s;
        }
    }
    return c == '\0' ? (char *)s : NULL;
}

void *memcpy(void *dest, const void *src, size_t n) {
    unsigned char *out = dest;
    const unsigned char *in = src;

    for (size_t i = 0; i < n; i++) {
        out[i] = in[i];
    }
    return dest;
}

void *memmove(void *dest, const void *src, size_t n) {
    unsigned char *out = dest;
    const unsigned char *in = src;

    if (out <= in) {
        return memcpy(dest, src, n);
    }
    while (n > 0) {
        n--;
        out[n] = in[n];
    }
    return dest;
}

void *memset(void *dest, int value, size_t n) {
    unsigned char *out = dest;

    for (size_t i = 0; i < n; i++) {
        out[i] = (unsigned char)value;
    }
    return dest;
}

int memcmp(const void *a, const void *b, size_t n) {
    const unsigned char *x = a;
    const unsigned char *y = b;

    for (size_t i = 0; i < n; i++) {
        if (x[i] != y[i]) {
            return x[i] - y[i];
        }
    }
    return 0;
}

int parse_uint(const char *text, uint32_t *value) {
    uint32_t result = 0;

    if (!*text) {
        return 0;
    }
    for (; *text; text++) {
        uint32_t digit = (uint32_t)(*text - '0');
        if (*text < '0' || *text > '9' ||
            result > (0xFFFFFFFFu - digit) / 10) {
            return 0;
        }
        result = result * 10 + digit;
    }
    *value = result;
    return 1;
}

/* Output is gathered so one fprintf is one write in the common case. */
struct sink {
    int fd;
    uint32_t used;
    char data[128];
};

static void sink_flush(struct sink *sink) {
    if (sink->used > 0) {
        int error = write_all(sink->fd, sink->data, sink->used);

        sink->used = 0;
        /* Lost output must not look like success. */
        if (error < 0 && sink->fd == STDOUT) {
            /* The reader of a pipe is allowed to stop early. */
            if ((uint32_t)error != SYSCALL_EPIPE) {
                fprintf(STDERR, "write error: %s\n", error_text(error));
            }
            exit(1);
        }
    }
}

static void sink_put(struct sink *sink, char c) {
    if (sink->used == sizeof(sink->data)) {
        sink_flush(sink);
    }
    sink->data[sink->used++] = c;
}

static void sink_field(struct sink *sink, const char *text, uint32_t length,
                       uint32_t width, int left) {
    uint32_t padding = width > length ? width - length : 0;

    for (uint32_t i = 0; !left && i < padding; i++) {
        sink_put(sink, ' ');
    }
    for (uint32_t i = 0; i < length; i++) {
        sink_put(sink, text[i]);
    }
    for (uint32_t i = 0; left && i < padding; i++) {
        sink_put(sink, ' ');
    }
}

static void sink_number(struct sink *sink, uint32_t value, uint32_t base,
                        int negative, uint32_t width, int left) {
    char digits[12];
    uint32_t start = sizeof(digits);

    do {
        digits[--start] = "0123456789abcdef"[value % base];
        value /= base;
    } while (value > 0);
    if (negative) {
        digits[--start] = '-';
    }
    sink_field(sink, digits + start, sizeof(digits) - start, width, left);
}

void fprintf(int fd, const char *format, ...) {
    struct sink sink;
    va_list args;

    sink.fd = fd;
    sink.used = 0;
    va_start(args, format);
    for (; *format; format++) {
        uint32_t width = 0;
        int left = 0;

        if (*format != '%') {
            sink_put(&sink, *format);
            continue;
        }
        format++;
        if (*format == '-') {
            left = 1;
            format++;
        }
        while (*format >= '0' && *format <= '9') {
            width = width * 10 + (uint32_t)(*format++ - '0');
        }
        switch (*format) {
            case 's': {
                const char *text = va_arg(args, const char *);
                sink_field(&sink, text, strlen(text), width, left);
                break;
            }
            case 'c':
                sink_put(&sink, (char)va_arg(args, int));
                break;
            case 'd': {
                int value = va_arg(args, int);
                uint32_t size = value < 0 ? 0u - (uint32_t)value :
                                            (uint32_t)value;
                sink_number(&sink, size, 10, value < 0, width, left);
                break;
            }
            case 'u':
                sink_number(&sink, va_arg(args, uint32_t), 10, 0, width, left);
                break;
            case 'x':
                sink_number(&sink, va_arg(args, uint32_t), 16, 0, width, left);
                break;
            case '%':
                sink_put(&sink, '%');
                break;
            default:
                /* A format mistake: show it rather than guess. */
                sink_put(&sink, '%');
                if (!*format) {
                    format--;
                } else {
                    sink_put(&sink, *format);
                }
                break;
        }
    }
    va_end(args);
    sink_flush(&sink);
}

const char *error_text(int error) {
    switch ((uint32_t)error) {
        case SYSCALL_EINVAL: return "invalid argument";
        case SYSCALL_EFAULT: return "bad address";
        case SYSCALL_EPERM:  return "not permitted";
        case SYSCALL_ENOSYS: return "not supported";
        case SYSCALL_ENOENT: return "no such file";
        case SYSCALL_ENOSPC: return "no space left";
        case SYSCALL_EIO:    return "input/output error";
        case SYSCALL_EMFILE: return "too many open files";
        case SYSCALL_EBADF:  return "bad file descriptor";
        case SYSCALL_ECHILD: return "no child process";
        case SYSCALL_ENOMEM: return "out of memory";
        case SYSCALL_E2BIG:  return "argument list too long";
        case SYSCALL_EPIPE:  return "broken pipe";
        case SYSCALL_EINTR:  return "interrupted by signal";
        case SYSCALL_ESRCH:  return "no such process";
        case SYSCALL_ENODEV: return "device unavailable";
        case SYSCALL_EBUSY:  return "file is in use";
        default:             return "unknown error";
    }
}

void report(const char *program, const char *subject, int error) {
    fprintf(STDERR, "%s: %s: %s\n", program, subject, error_text(error));
}

int make_path(const char *name, char *out, uint32_t size) {
    uint32_t length = strlen(name);
    uint32_t start = 0;

    if (name[0] != '/') {
        if (size == 0) {
            return 0;
        }
        out[start++] = '/';
    }
    if (length + 1 > size - start) {
        return 0;
    }
    memcpy(out + start, name, length + 1);
    return 1;
}
