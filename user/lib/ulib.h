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
int exec(const char *path, char *const argv[]);
/* status may be NULL. Pass pid -1 to wait for any child. */
int waitpid(int pid, uint32_t *status, uint32_t options);
int getpid(void);
int kill(int pid, int signal);
int setpgid(int pid, int pgid);
int tcsetpgrp(int pgid);
int sleep_ms(uint32_t milliseconds);
int yield(void);

int open(const char *path, uint32_t flags);
int close(int fd);
/* Both retry when the kernel asks the caller to try again. */
int read(int fd, void *buffer, uint32_t count);
int write(int fd, const void *buffer, uint32_t count);
/* Writes everything or returns a negative error. */
int write_all(int fd, const void *buffer, uint32_t count);
int lseek(int fd, int32_t offset, uint32_t whence);
int dup2(int old_fd, int new_fd);
int pipe(int fds[2]);
int unlink(const char *path);
/* Requires a closed destination and enough free space for the whole copy. */
int copyfile(const char *source, const char *target);
int readdir(uint32_t index, struct sys_dirent *entry);
int stat(const char *path, struct syscall_file_stat *out);
int sync(void);

int procinfo(uint32_t index, struct sys_procinfo *info);
int sysinfo(struct sys_sysinfo *info);
int reboot(uint32_t command);
void clear_screen(void);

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

/* Memory from the heap, never returned before exit. NULL when out of memory. */
void *alloc(uint32_t size);

#endif
