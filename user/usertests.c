/*
 * Checks of the system call interface from ring 3. Prints one line per check
 * and a final verdict; the exit status is the number of failures.
 */
#include "ulib.h"

static int failures;

static void check(const char *name, int ok) {
    printf("%s %s\n", ok ? "ok  " : "FAIL", name);
    failures += !ok;
}

static int is_error(int result, uint32_t error) {
    return (uint32_t)result == error;
}

static uint32_t free_frames(void) {
    struct sys_sysinfo info;

    return sysinfo(&info) == 0 ? info.free_frames : 0;
}

static void test_files(void) {
    char data[64];
    int fd = open("/ut.tmp", O_RDWR | O_CREAT | O_TRUNC);

    check("create file", fd >= 0);
    check("write file", write(fd, "hello world", 11) == 11);
    check("seek start", lseek(fd, 0, SYS_SEEK_SET) == 0);
    check("read back", read(fd, data, sizeof(data)) == 11 &&
                       memcmp(data, "hello world", 11) == 0);
    check("read at end", read(fd, data, sizeof(data)) == 0);
    check("seek end", lseek(fd, -5, SYS_SEEK_END) == 6);
    check("seek before start",
          is_error(lseek(fd, -7, SYS_SEEK_CUR), SYSCALL_EINVAL));
    check("seek past end", is_error(lseek(fd, 1, SYS_SEEK_END), SYSCALL_EINVAL));
    check("seek bad whence", is_error(lseek(fd, 0, 9), SYSCALL_EINVAL));
    check("unlink open file", is_error(unlink("/ut.tmp"), SYSCALL_EBUSY));
    check("close", close(fd) == 0);
    check("close twice", is_error(close(fd), SYSCALL_EBADF));
    check("unlink", unlink("/ut.tmp") == 0);
    check("unlink missing", is_error(unlink("/ut.tmp"), SYSCALL_ENOENT));
    check("open missing", is_error(open("/ut.tmp", O_RDONLY), SYSCALL_ENOENT));
}

/* Interleaved appends force one file to move while the other stays put. */
static void test_growth(void) {
    static unsigned char block[700];
    static unsigned char back[700];
    struct sys_sysinfo before;
    struct sys_sysinfo after;
    int a;
    int b;
    int ok = 1;

    (void)sysinfo(&before);
    a = open("/ut.a", O_RDWR | O_CREAT | O_TRUNC);
    b = open("/ut.b", O_RDWR | O_CREAT | O_TRUNC);
    for (int i = 0; i < 20; i++) {
        memset(block, 'A' + i, sizeof(block));
        ok &= write_all(a, block, sizeof(block)) == (int)sizeof(block);
        memset(block, 'a' + i, sizeof(block));
        ok &= write_all(b, block, sizeof(block)) == (int)sizeof(block);
    }
    check("interleaved appends", ok);

    ok = lseek(a, 0, SYS_SEEK_SET) == 0 && lseek(b, 0, SYS_SEEK_SET) == 0;
    for (int i = 0; i < 20; i++) {
        memset(block, 'A' + i, sizeof(block));
        ok &= read(a, back, sizeof(back)) == (int)sizeof(back) &&
              memcmp(block, back, sizeof(back)) == 0;
        memset(block, 'a' + i, sizeof(block));
        ok &= read(b, back, sizeof(back)) == (int)sizeof(back) &&
              memcmp(block, back, sizeof(back)) == 0;
    }
    check("contents after growth", ok);
    (void)close(a);
    (void)close(b);
    (void)unlink("/ut.a");
    (void)unlink("/ut.b");
    (void)sysinfo(&after);
    check("disk space returned",
          before.disk_free_sectors == after.disk_free_sectors);
}

static void test_disk_full(void) {
    static unsigned char block[4096];
    struct sys_sysinfo before;
    struct sys_sysinfo after;
    int fd;
    int result = 0;

    (void)sysinfo(&before);
    fd = open("/ut.full", O_WRONLY | O_CREAT | O_TRUNC);
    for (int i = 0; i < 1024 && result >= 0; i++) {
        result = write(fd, block, sizeof(block));
    }
    check("disk full is reported", is_error(result, SYSCALL_ENOSPC));
    check("still usable when full", open("/readme.txt", O_RDONLY) >= 0);
    (void)close(fd);
    (void)close(fd + 1);
    check("remove big file", unlink("/ut.full") == 0);
    (void)sysinfo(&after);
    check("space returned after full",
          before.disk_free_sectors == after.disk_free_sectors);
}

static void test_descriptors(void) {
    char data[8];
    int fds[2];
    int fd = open("/readme.txt", O_RDONLY);

    check("dup2", dup2(fd, 9) == 9);
    (void)close(fd);
    check("copy outlives original", read(9, data, 7) == 7 &&
                                    memcmp(data, "Welcome", 7) == 0);
    check("dup2 bad source", is_error(dup2(12, 9), SYSCALL_EBADF));
    check("dup2 bad target", is_error(dup2(9, 99), SYSCALL_EBADF));
    check("dup2 onto itself", dup2(9, 9) == 9);
    (void)close(9);

    check("pipe", pipe(fds) == 0);
    check("seek on pipe", is_error(lseek(fds[0], 0, SYS_SEEK_SET),
                                   SYSCALL_EINVAL));
    (void)close(fds[0]);
    check("write without reader", is_error(write(fds[1], "x", 1),
                                           SYSCALL_EPIPE));
    (void)close(fds[1]);
}

static int holds_text(const char *path, const char *text) {
    char data[128];
    int fd = open(path, O_RDONLY);
    int count = read(fd, data, sizeof(data));

    (void)close(fd);
    return count == (int)strlen(text) &&
           memcmp(data, text, (size_t)count) == 0;
}

static int is_missing(const char *path) {
    struct syscall_file_stat info;

    return is_error(stat(path, &info), SYSCALL_ENOENT);
}

static void test_copyfile(void) {
    struct sys_sysinfo before;
    struct sys_sysinfo after;
    int fd;

    (void)sysinfo(&before);
    fd = open("/ut.src", O_WRONLY | O_CREAT | O_TRUNC);
    check("create copy source", fd >= 0 && write(fd, "one", 3) == 3);
    check("copy from an open file", copyfile("/ut.src", "/ut.dst") == 0);
    check("copy owns its data", write(fd, "two", 3) == 3 &&
          holds_text("/ut.dst", "one"));
    (void)close(fd);
    fd = open("/ut.dst", O_RDONLY);
    check("refuse to replace an open file",
          fd >= 0 && is_error(copyfile("/ut.src", "/ut.dst"), SYSCALL_EBUSY));
    (void)close(fd);
    check("refuse to copy to self",
          is_error(copyfile("/ut.dst", "/ut.dst"), SYSCALL_EINVAL));
    check("missing source", is_error(copyfile("/ut.none", "/ut.dst"),
                                     SYSCALL_ENOENT));
    check("refused copies leave the target intact", holds_text("/ut.dst", "one"));
    check("replace destination", copyfile("/ut.src", "/ut.dst") == 0 &&
          holds_text("/ut.dst", "onetwo"));
    fd = open("/ut.src", O_WRONLY | O_TRUNC);
    (void)close(fd);
    check("replace with empty file", copyfile("/ut.src", "/ut.dst") == 0 &&
          holds_text("/ut.dst", ""));
    (void)unlink("/ut.src");
    (void)unlink("/ut.dst");
    check("copies release space", sysinfo(&after) == 0 &&
          after.disk_free_sectors == before.disk_free_sectors);
}

static void make_kept_file(void) {
    int fd = open("/ut.keep", O_WRONLY | O_CREAT | O_TRUNC);

    (void)write(fd, "precious", 8);
    (void)close(fd);
    (void)unlink("/ut.new");
}

/* A refused open must not have emptied or created the file already. */
static int refuses_to_open(void) {
    return is_error(open("/ut.keep", O_WRONLY | O_TRUNC), SYSCALL_EMFILE) &&
           is_error(open("/ut.new", O_WRONLY | O_CREAT), SYSCALL_EMFILE);
}

static void test_descriptor_limits(void) {
    uint32_t status = 1;
    int opened[16];
    int fds[2];
    int count = 0;
    int child;
    int ok = 1;
    int fd;

    make_kept_file();

    /* Copies share one open file, so only this process runs out. */
    fd = open("/readme.txt", O_RDONLY);
    for (int i = 0; i < 16; i++) {
        if (is_error(lseek(i, 0, SYS_SEEK_CUR), SYSCALL_EBADF)) {
            ok &= dup2(fd, i) == i;
            opened[count++] = i;
        }
    }
    check("fill the descriptor table", ok && count > 0);
    check("open without a free descriptor", refuses_to_open());
    ok = 1;
    for (int i = 0; i < 20; i++) {
        ok &= is_error(pipe(fds), SYSCALL_EMFILE);
    }
    check("pipe without a free descriptor", ok);
    count--;
    (void)close(opened[count]);
    ok = 1;
    for (int i = 0; i < 20; i++) {
        ok &= is_error(pipe(fds), SYSCALL_EMFILE);
    }
    check("pipe with one free descriptor", ok);
    ok = open("/readme.txt", O_RDONLY) == opened[count];
    check("refused pipe kept no descriptor", ok);
    (void)close(opened[count]);
    while (count > 0) {
        (void)close(opened[--count]);
    }
    (void)close(fd);
    check("refused open kept the file", holds_text("/ut.keep", "precious"));
    check("refused open made no file", is_missing("/ut.new"));
    ok = pipe(fds) == 0;
    check("refused pipes were released", ok);
    (void)close(fds[0]);
    (void)close(fds[1]);

    /* Now fill the table all processes share. The child has room of its own. */
    make_kept_file();
    while (count < 12 && (fd = open("/readme.txt", O_RDONLY)) >= 0) {
        opened[count++] = fd;
    }
    child = fork();
    if (child == 0) {
        for (int i = 0; i < count; i++) {
            (void)close(opened[i]);
        }
        while ((fd = open("/readme.txt", O_RDONLY)) >= 0) {
        }
        exit(is_error(fd, SYSCALL_EMFILE) && dup2(STDIN, 15) == 15 &&
             close(15) == 0 && refuses_to_open() ? 0 : 1);
    }
    check("open with the shared table full",
          waitpid(child, &status, 0) == child && status == 0);
    while (count > 0) {
        (void)close(opened[--count]);
    }
    check("shared table kept the file", holds_text("/ut.keep", "precious"));
    check("shared table made no file", is_missing("/ut.new"));
    (void)unlink("/ut.new");
    check("remove the kept file", unlink("/ut.keep") == 0);
}

/* A job in the background must not take what is typed at the shell. */
static void test_background_input(void) {
    uint32_t status = 1;
    int child = fork();

    if (child == 0) {
        char byte;

        (void)setpgid(0, 0);
        exit((is_error(read(STDIN, &byte, 1), SYSCALL_EIO) ? 0 : 1) +
             (is_error(syscall3(SYS_GETCHAR, 0, 0, 0), SYSCALL_EIO) ? 0 : 2));
    }
    (void)waitpid(child, &status, 0);
    check("background read is refused",
          WIFEXITED(status) && (WEXITSTATUS(status) & 1) == 0);
    check("background key poll is refused",
          WIFEXITED(status) && (WEXITSTATUS(status) & 2) == 0);
}

/* More data than a pipe holds, so both ends must block and wake each other. */
static void test_pipe_stream(void) {
    static unsigned char block[1000];
    uint32_t status = 1;
    uint32_t total = 0;
    int fds[2];
    int child;
    int count;
    int ok = 1;

    (void)pipe(fds);
    child = fork();
    if (child == 0) {
        (void)close(fds[0]);
        for (uint32_t i = 0; i < 40; i++) {
            for (uint32_t j = 0; j < sizeof(block); j++) {
                block[j] = (unsigned char)((i * sizeof(block) + j) % 251);
            }
            if (write_all(fds[1], block, sizeof(block)) < 0) {
                exit(1);
            }
        }
        exit(0);
    }
    (void)close(fds[1]);
    while ((count = read(fds[0], block, sizeof(block))) > 0) {
        for (int i = 0; i < count; i++) {
            ok &= block[i] == (total + (uint32_t)i) % 251;
        }
        total += (uint32_t)count;
    }
    (void)close(fds[0]);
    check("pipe stream order", ok && total == 40000);
    check("pipe writer exit", waitpid(child, &status, 0) == child &&
                              status == 0);
}

/* Closing the last writer must reach every process blocked on the pipe. */
static void test_pipe_readers(void) {
    uint32_t status = 0;
    int children[2];
    int fds[2];
    int ok = 1;

    (void)pipe(fds);
    for (int i = 0; i < 2; i++) {
        children[i] = fork();
        if (children[i] == 0) {
            char byte;
            (void)close(fds[1]);
            exit(read(fds[0], &byte, 1));
        }
    }
    (void)sleep_ms(50);
    (void)close(fds[0]);
    (void)close(fds[1]);
    (void)sleep_ms(50);
    for (int i = 0; i < 2; i++) {
        ok &= waitpid(children[i], &status, WNOHANG) == children[i] &&
              status == 0;
        (void)kill(children[i], SIGKILL);
    }
    check("pipe end reaches all readers", ok);
    while (waitpid(-1, &status, WNOHANG) > 0) {
    }
}

static void test_processes(void) {
    struct sys_sysinfo start;
    struct sys_sysinfo end;
    uint32_t status = 0;
    int child = fork();

    if (child == 0) {
        exit(42);
    }
    check("exit status", waitpid(child, &status, 0) == child &&
                         WIFEXITED(status) && WEXITSTATUS(status) == 42);
    check("no children left", is_error(waitpid(-1, &status, 0),
                                       SYSCALL_ECHILD));

    (void)sysinfo(&start);
    (void)sleep_ms(200);
    (void)sysinfo(&end);
    check("sleep lasts long enough",
          end.uptime_ticks - start.uptime_ticks >= 20 &&
          end.uptime_ticks - start.uptime_ticks < 60);

    child = fork();
    if (child == 0) {
        (void)sleep_ms(1000000);
        exit(0);
    }
    (void)yield();
    check("kill blocked process", kill(child, SIGKILL) == 0 &&
                                  waitpid(child, &status, 0) == child &&
                                  WTERMSIG(status) == SIGKILL);
    child = fork();
    if (child == 0) {
        while (1) {
        }
    }
    check("kill busy process", kill(child, SIGTERM) == 0 &&
                               waitpid(child, &status, 0) == child &&
                               WTERMSIG(status) == SIGTERM);
    check("init is protected", is_error(kill(1, SIGKILL), SYSCALL_EPERM));
    check("setpgid on a stranger", is_error(setpgid(1, 1), SYSCALL_ESRCH));
    check("terminal has an owner", is_error(tcsetpgrp(0), SYSCALL_EPERM));
}

/* Run out of process slots, then make sure everything comes back. */
static void test_fork_limit(void) {
    uint32_t before = free_frames();
    int children[32];
    int count = 0;
    int refused = 0;

    while (count < 32) {
        int pid = fork();
        if (pid == 0) {
            (void)sleep_ms(1000000);
            exit(0);
        }
        if (pid < 0) {
            refused = is_error(pid, SYSCALL_ENOMEM);
            break;
        }
        children[count++] = pid;
    }
    check("fork limit is reported", refused && count > 4);
    for (int i = 0; i < count; i++) {
        (void)kill(children[i], SIGKILL);
        (void)waitpid(children[i], NULL, 0);
    }
    check("memory returned after forks", free_frames() == before);
}

static void test_memory(void) {
    volatile unsigned char stack[40000];
    uint32_t before;
    uint32_t base = (uint32_t)syscall3(SYS_BRK, 0, 0, 0);
    int fd;
    int zero = 1;

    /* The first page used is far below the initial one-page stack. */
    stack[0] = 1;
    stack[sizeof(stack) - 1] = 2;
    check("stack grows on demand", stack[0] == 1);

    before = free_frames();
    (void)syscall3(SYS_BRK, base + 64 * 4096, 0, 0);
    check("heap is lazy", free_frames() == before);
    for (uint32_t i = 0; i < 64; i++) {
        zero &= *(volatile uint32_t *)(base + i * 4096) == 0;
    }
    check("heap starts zeroed", zero);
    (void)syscall3(SYS_BRK, base, 0, 0);

    /* Untouched heap is valid memory, so the kernel must accept it. */
    (void)syscall3(SYS_BRK, base + 4096, 0, 0);
    fd = open("/ut.heap", O_WRONLY | O_CREAT | O_TRUNC);
    check("write from untouched heap",
          write(fd, (const void *)base, 100) == 100);
    (void)close(fd);
    (void)unlink("/ut.heap");
    (void)syscall3(SYS_BRK, base, 0, 0);
}

static int refuses(uint32_t number, uint32_t a, uint32_t b, uint32_t c) {
    int result = syscall3(number, a, b, c);

    if (is_error(result, SYSCALL_EFAULT)) {
        return 1;
    }
    printf("     call %u(%x, %x, %x) returned %d\n", number, a, b, c, result);
    return 0;
}

static void test_bad_pointers(void) {
    static const uint32_t bad[] = {0, 0x1000, 0x7FFFFFFF, 0xBFFFFFFE,
                                   0xC0000000, 0xFFFFFFFF};
    static const uint32_t with_pointer[] = {
        SYS_PUTS, SYS_OPEN, SYS_UNLINK, SYS_EXEC, SYS_SYSINFO, SYS_PIPE};
    int ok = 1;

    for (uint32_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        for (uint32_t j = 0; j < sizeof(with_pointer) / sizeof(uint32_t);
             j++) {
            ok &= refuses(with_pointer[j], bad[i], 0, 0);
        }
        ok &= refuses(SYS_READDIR, 0, bad[i], 0);
        ok &= refuses(SYS_PROCINFO, 0, bad[i], 0);
        ok &= refuses(SYS_WRITE, STDOUT, bad[i], 8);
        ok &= refuses(SYS_READ, STDIN, bad[i], 8);
        ok &= refuses(SYS_STAT, (uint32_t)"/init", bad[i], 0);
        ok &= refuses(SYS_COPYFILE, bad[i], (uint32_t)"/ut.dst", 0);
        ok &= refuses(SYS_COPYFILE, (uint32_t)"/init", bad[i], 0);
    }
    check("bad pointers are refused", ok);
    check("output into code is refused",
          is_error(syscall3(SYS_SYSINFO, 0x40000000, 0, 0), SYSCALL_EFAULT));
    check("huge length is refused",
          is_error(syscall3(SYS_WRITE, STDOUT, 0x40000000, 0xFFFFFFFF),
                   SYSCALL_EFAULT));
    check("unknown call", is_error(syscall3(SYS_MAX + 1, 0, 0, 0),
                                   SYSCALL_ENOSYS));
    check("test marker call is absent",
          is_error(syscall3(SYS_TEST_MARKER, 1, 0, 0), SYSCALL_ENOSYS));
    check("bad reboot command", is_error(reboot(77), SYSCALL_EINVAL));
    /* RT-USER-003 */
    check("key poll does not hang",
          is_error(syscall3(SYS_GETCHAR, 0, 0, 0), SYSCALL_EAGAIN));
}

/* A damaged program must be refused and leave the caller running. */
static void test_exec(void) {
    static char big[300];
    char *big_argv[] = {"echo", big, NULL};
    char *argv[] = {"x", NULL};
    int fd = open("/ut.bad", O_WRONLY | O_CREAT | O_TRUNC);

    (void)write(fd, "\177ELF garbage", 12);
    (void)close(fd);
    check("exec damaged file", is_error(exec("/ut.bad", argv),
                                        SYSCALL_EINVAL));
    check("exec text file", is_error(exec("/readme.txt", argv),
                                     SYSCALL_EINVAL));
    check("exec missing file", is_error(exec("/nope", argv), SYSCALL_ENOENT));
    memset(big, 'x', sizeof(big) - 1);
    check("exec long argument", is_error(exec("/echo", big_argv),
                                         SYSCALL_E2BIG));
    (void)unlink("/ut.bad");
}

/* A cut-off line would be a different command from the one that was meant. */
static void test_long_line(void) {
    char *argv[] = {"sh", 0};
    char line[300];
    int child;
    int fd = open("/ut.long", O_WRONLY | O_CREAT | O_TRUNC);

    memset(line, 'x', sizeof(line));
    memcpy(line, "echo ", 5);
    (void)write(fd, line, sizeof(line));
    (void)write(fd, "\necho after\n", 12);
    (void)close(fd);
    child = fork();
    if (child == 0) {
        (void)dup2(open("/ut.long", O_RDONLY), STDIN);
        fd = open("/ut.out", O_WRONLY | O_CREAT | O_TRUNC);
        (void)dup2(fd, STDOUT);
        (void)dup2(fd, STDERR);
        (void)exec("/sh", argv);
        exit(1);
    }
    (void)waitpid(child, 0, 0);
    check("shell refuses a line that is too long",
          holds_text("/ut.out", "Shell ready. Type 'help' for commands.\n"
                                "> sh: line is too long\n> after\n> \n"));
    (void)unlink("/ut.long");
    (void)unlink("/ut.out");
}

int main(void) {
    uint32_t before = free_frames();

    test_files();
    test_copyfile();
    test_growth();
    test_disk_full();
    test_descriptors();
    test_descriptor_limits();
    test_background_input();
    test_pipe_stream();
    test_pipe_readers();
    test_processes();
    test_fork_limit();
    test_memory();
    test_bad_pointers();
    test_exec();
    test_long_line();

    /* Stack pages touched above stay mapped until exit; nothing else may. */
    check("no kernel memory leak", before - free_frames() <= 12);

    if (failures == 0) {
        printf("usertests: all passed\n");
    } else {
        printf("usertests: %d FAILED\n", failures);
    }
    return failures;
}
