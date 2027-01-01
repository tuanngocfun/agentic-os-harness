#ifndef ULIB_H
#define ULIB_H

/*
 * The runtime every user program links against: system call wrappers plus the
 * few string, formatting, and memory helpers they need.
 *
 * Wrappers return the kernel's value as a signed int, so errors are negative
 * and compare equal to the SYSCALL_E* codes when cast to uint32_t.
 */

#include "syscall.h"
#include "udp.h"
#include <stddef.h>
#include <stdint.h>

#define STDIN  0
#define STDOUT 1
#define STDERR 2

#define O_RDONLY  SYS_O_RDONLY
#define O_WRONLY  SYS_O_WRONLY
#define O_RDWR    SYS_O_RDWR
#define O_CREAT   SYS_O_CREAT
#define O_TRUNC   SYS_O_TRUNC
#define O_CLOEXEC SYS_O_CLOEXEC

int syscall3(uint32_t number, uint32_t a, uint32_t b, uint32_t c);

__attribute__((noreturn)) void exit(int status);
int fork(void);
/* Create a job leader (group = 0) or another stage in a child-led job.
 * Only the terminal owner may start a new foreground job. */
int fork_job(int group, int foreground);
int exec(const char *path, char *const argv[]);
/* status may be NULL. Pass pid -1 to wait for any child. */
int waitpid(int pid, uint32_t *status, uint32_t options);
int getpid(void);
int getuid(void);
int getgid(void);
/* UID 0 may set a primary group (1..63) or select no group (0). */
int setgid(uint32_t gid);
/* Sorted supplementary GIDs. Capacity 0 queries the count. */
int getgroups(uint32_t capacity, uint32_t *groups);
/* UID 0 may replace the list with distinct IDs 1..63. Count 0 clears it. */
int setgroups(uint32_t count, const uint32_t *groups);
/* Only uid 0 can change identity. Dropping privileges is irreversible. */
int setuid(uint32_t uid);
int kill(int pid, int signal);

/* SIGINT, SIGTERM, SIGCHLD, SIGUSR1, SIGUSR2 and SIGALRM. A handler interrupts a call
 * with EINTR. Another handler runs only after the first one returns. */
typedef void (*sighandler_t)(int);
typedef uint32_t sigset_t;
#define SIG_DFL ((sighandler_t)SIGNAL_DEFAULT)
#define SIG_IGN ((sighandler_t)SIGNAL_IGNORE)
#define SIG_ERR ((sighandler_t)-1)
sighandler_t signal(int signum, sighandler_t handler);
/* Use 1u << signum. NULL set queries only. SIGKILL is never blocked. */
int sigprocmask(int how, const sigset_t *set, sigset_t *oldset);
sigset_t sigpending_mask(void);
int setpgid(int pid, int pgid);
int tcsetpgrp(int pgid);
/* One SIGALRM after this many seconds, or cancel with zero. Returns the
 * previous time left rounded up to whole seconds. Replaces any old alarm. */
int alarm(uint32_t seconds);
int sleep_ms(uint32_t milliseconds);
int yield(void);

/* One UDP port per process. Bind 0 for an ephemeral port. Send returns
 * EAGAIN during ARP resolution, receive returns EAGAIN on an empty queue. */
int udp_node(void);
int udp_bind(uint32_t port);
int udp_send(const struct udp_datagram *packet);
int udp_recv(struct udp_datagram *packet);
void udp_close(void);

int open(const char *path, uint32_t flags);
int close(int fd);
/* Both retry when the kernel asks the caller to try again. */
int read(int fd, void *buffer, uint32_t count);
int write(int fd, const void *buffer, uint32_t count);
/* Never wait for pipe capacity, pipe data or console input. */
int try_read(int fd, void *buffer, uint32_t count);
int try_write(int fd, const void *buffer, uint32_t count);
/* One positional read at a time. A request of 1..AIO_READ_MAX bytes ends
 * at the first sector boundary or EOF. It never changes the open offset.
 * Result returns EAGAIN until ready. E2BIG and EFAULT allow a retry. */
int aio_read_start(int fd, uint32_t offset, uint32_t count);
int aio_read_result(void *buffer, uint32_t capacity);
int aio_read_cancel(void);
/* Writes everything or returns a negative error. */
int write_all(int fd, const void *buffer, uint32_t count);
int lseek(int fd, int32_t offset, uint32_t whence);
int dup2(int old_fd, int new_fd);
int pipe(int fds[2]);
/*
 * Wait for POLLIN/POLLOUT on at most POLL_MAX_FDS entries. Negative fds
 * are ignored. POLLHUP, POLLERR and POLLNVAL need no subscription.
 * Zero timeout checks once, a negative timeout waits indefinitely.
 */
int poll(struct pollfd *fds, uint32_t nfds, int timeout_ms);

/* select supports ordinary reads/writes. There is no urgent-data channel. */
#define FD_SETSIZE POLL_MAX_FDS
typedef struct { uint32_t bits; } fd_set;
struct timeval { int32_t tv_sec, tv_usec; };

static inline uint32_t fd_bit(int fd) {
    return (uint32_t)fd < FD_SETSIZE ? 1u << fd : 0;
}

#define FD_ZERO(set) ((set)->bits = 0)
#define FD_SET(fd, set) ((set)->bits |= fd_bit(fd))
#define FD_CLR(fd, set) ((set)->bits &= ~fd_bit(fd))
#define FD_ISSET(fd, set) (((set)->bits & fd_bit(fd)) != 0)

/* NULL timeout waits indefinitely. The timeout is left unchanged.
 * exceptfds must be empty or NULL. On error all sets are unchanged. */
int select(int nfds, fd_set *readfds, fd_set *writefds, fd_set *exceptfds,
           const struct timeval *timeout);

int unlink(const char *path);
/* Requires a closed destination and enough free space for the whole copy. */
int copyfile(const char *source, const char *target);
int readdir(uint32_t index, struct sys_dirent *entry);
int stat(const char *path, struct syscall_file_stat *out);
int chmod(const char *path, uint32_t mode);
int sync(void);

int procinfo(uint32_t index, struct sys_procinfo *info);
int sysinfo(struct sys_sysinfo *info);
int reboot(uint32_t command);
void clear_screen(void);

/* Exclusive foreground VGA. Blit tightly packed RGB332 pixels in row order.
 * The display returns to text on close, exit, exec or foreground loss. */
int gfx_open(void);
int gfx_blit(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
             const uint8_t *pixels);
int gfx_close(void);

size_t strlen(const char *s);
int strcmp(const char *a, const char *b);
int strncmp(const char *a, const char *b, size_t n);
char *strchr(const char *s, char c);
void *memcpy(void *dest, const void *src, size_t n);
void *memmove(void *dest, const void *src, size_t n);
void *memset(void *dest, int value, size_t n);
int memcmp(const void *a, const void *b, size_t n);
/* 1 and the value on success, 0 when `text` is not a plain decimal number. */
int parse_uint(const char *text, uint32_t *value);

/*
 * Supports %s %c %d %u %x %% with an optional '-' and width. No format
 * attribute: uint32_t is unsigned long on this target, which would demand %lu.
 */
/* Ends the program with status 1 when standard output cannot be written. */
void fprintf(int fd, const char *format, ...);
#define printf(...) fprintf(STDOUT, __VA_ARGS__)

const char *error_text(int error);
/* "<program>: <subject>: <reason>" on standard error. */
void report(const char *program, const char *subject, int error);

/* Turn "note.txt" into "/note.txt". Returns 0 when it does not fit. */
int make_path(const char *name, char *out, uint32_t size);

/* Single-threaded, 16-byte aligned heap. Do not mix with direct brk changes
 * or call from a signal handler. Zero size and failed requests return NULL. */
void *alloc(uint32_t size);
/* Pass NULL or a live pointer from alloc, once. Reused storage is uninitialized. */
void dealloc(void *ptr);

#endif
