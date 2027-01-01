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

/* A private blkdebug image fails the first flush after creating /ut.patch. */
static int test_overwrite_error(void) {
    static char original[512];
    static char data[512];
    int fd = open("/ut.patch", O_RDWR);
    int size = read(fd, original, sizeof(original));

    check("read original", fd >= 0 && size > 1 && size < (int)sizeof(original) &&
          original[1] != 'X');
    check("failed overwrite keeps offset",
          lseek(fd, 1, SYS_SEEK_SET) == 1 &&
          is_error(write(fd, "X", 1), SYSCALL_EIO) &&
          lseek(fd, 0, SYS_SEEK_CUR) == 1);
    check("failed overwrite keeps contents",
          size > 1 && lseek(fd, 0, SYS_SEEK_SET) == 0 &&
          read(fd, data, sizeof(data)) == size &&
          memcmp(data, original, (size_t)size) == 0);

    original[1] = 'X';
    check("overwrite retry succeeds",
          size > 1 && lseek(fd, 1, SYS_SEEK_SET) == 1 &&
          write(fd, "X", 1) == 1 && lseek(fd, 0, SYS_SEEK_SET) == 0 &&
          read(fd, data, sizeof(data)) == size &&
          memcmp(data, original, (size_t)size) == 0);
    (void)close(fd);
    return failures;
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
    /* One more block than the whole disk could hold must reach ENOSPC. */
    for (uint32_t i = 0; i <= before.disk_sectors / (sizeof(block) / 512u) && result >= 0; i++) {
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

/* A dropped uid applies to future opens, even within the same process.
 * File descriptions passed by a privileged caller retain their access. */
static void test_credentials(void) {
    struct syscall_file_stat info;
    uint32_t status = 1;
    int fd = open("/ut.perm", O_RDWR | O_CREAT | O_TRUNC);

    check("uid range", getuid() == 0 &&
          is_error(setuid(FILE_UID_MAX + 1), SYSCALL_EINVAL) && getuid() == 0);
    check("group range", getgid() == 0 &&
          is_error(setgid(FILE_GID_MAX + 1), SYSCALL_EINVAL) &&
          is_error(setgid(UINT32_MAX), SYSCALL_EINVAL) && getgid() == 0);
    check("chmod validates mode", is_error(chmod("/ut.perm", 01000),
                                           SYSCALL_EINVAL));
    check("root private file", fd >= 0 && write(fd, "old", 3) == 3 &&
          chmod("/ut.perm", 0600) == 0 && stat("/ut.perm", &info) == 0 &&
          FILE_UID(info.flags) == 0 && FILE_MODE(info.flags) == 0600);
    int child = fork();
    if (child == 0) {
        if (setgid(FILE_GID_MAX) || getgid() != (int)FILE_GID_MAX ||
            setuid(51) || getuid() != 51 || setuid(51) ||
            !is_error(setgid(1), SYSCALL_EPERM) ||
            !is_error(setgid(0), SYSCALL_EPERM) ||
            getgid() != (int)FILE_GID_MAX ||
            !is_error(setuid(52), SYSCALL_EPERM) ||
            !is_error(setuid(0), SYSCALL_EPERM)) {
            exit(1);
        }
        if (!is_error(open("/ut.perm", O_RDONLY), SYSCALL_EPERM) ||
            !is_error(open("/ut.perm", O_WRONLY | O_CREAT | O_TRUNC),
                      SYSCALL_EPERM) ||
            !is_error(chmod("/ut.perm", 0777), SYSCALL_EPERM)) {
            exit(2);
        }
        if (write(fd, "!", 1) != 1) {
            exit(3);
        }
        int peer = fork();
        if (peer == 0) {
            (void)sleep_ms(30000);
            exit(1);
        }
        exit(peer > 0 && kill(peer, SIGTERM) == 0 &&
             waitpid(peer, &status, 0) == peer && WTERMSIG(status) == SIGTERM
                 ? 0 : 4);
    }
    check("dropped uid and same-user signal",
          child > 0 && waitpid(child, &status, 0) == child && status == 0);
    (void)close(fd);
    check("denied truncation preserves data, inherited fd still writes",
          getuid() == 0 && getgid() == 0 && holds_text("/ut.perm", "old!"));
    check("remove private file", unlink("/ut.perm") == 0);
}

static void test_supplementary_groups(void) {
    const uint32_t chosen[] = {63, 1, 32, 31};
    const uint32_t sorted[] = {1, 31, 32, 63};
    uint32_t input[FILE_GID_MAX];
    uint32_t output[FILE_GID_MAX];
    uint32_t status = 1;

    for (uint32_t i = 0; i < FILE_GID_MAX; i++) {
        input[i] = FILE_GID_MAX - i;
    }
    int ok = getgroups(0, NULL) == 0 && setgroups(FILE_GID_MAX, input) == 0 &&
             getgroups(0, NULL) == (int)FILE_GID_MAX &&
             getgroups(FILE_GID_MAX, output) == (int)FILE_GID_MAX;
    for (uint32_t i = 0; ok && i < FILE_GID_MAX; i++) {
        ok = output[i] == i + 1;
    }
    check("all supplementary groups round trip", ok);

    output[0] = 0;
    output[4] = 99;
    check("bounded group query", setgroups(4, chosen) == 0 &&
          getgroups(0, NULL) == 4 && is_error(getgroups(3, output), SYSCALL_EINVAL) &&
          output[0] == 0 && is_error(getgroups(4, NULL), SYSCALL_EFAULT) &&
          getgroups(FILE_GID_MAX, output) == 4 && !memcmp(output, sorted, sizeof(sorted)) &&
          output[4] == 99 && getgid() == 0);

    const uint32_t bad[] = {0, 7, FILE_GID_MAX + 1, UINT32_MAX};
    input[0] = 7;
    ok = is_error(setgroups(UINT32_MAX, input), SYSCALL_EINVAL) &&
         is_error(setgroups(FILE_GID_MAX + 1, input), SYSCALL_EINVAL) &&
         is_error(setgroups(1, NULL), SYSCALL_EFAULT);
    for (uint32_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        input[1] = bad[i];
        ok &= is_error(setgroups(2, input), SYSCALL_EINVAL);
    }
    check("bad groups leave credentials unchanged",
          ok && getgroups(4, output) == 4 && !memcmp(output, sorted, sizeof(sorted)));

    int child = fork();
    if (child == 0) {
        if (getgroups(4, output) != 4 || memcmp(output, sorted, sizeof(sorted)) ||
            setgroups(1, input) || setgid(5) || setuid(51)) {
            exit(1);
        }
        exit(is_error(setgroups(0, NULL), SYSCALL_EPERM) &&
             is_error(setgroups(4, chosen), SYSCALL_EPERM) &&
             getgroups(1, output) == 1 && output[0] == 7 && getgid() == 5 ? 0 : 2);
    }
    check("only root can replace or clear groups",
          child > 0 && waitpid(child, &status, 0) == child && status == 0 &&
          getgroups(4, output) == 4 && !memcmp(output, sorted, sizeof(sorted)) &&
          getgid() == 0);
    check("root clears supplementary groups",
          setgroups(0, NULL) == 0 && getgroups(0, NULL) == 0);
}

/* A job in the background must not take what is typed at the shell. */
static void test_background_input(void) {
    uint32_t status = 1;
    int parent = getpid();
    int child = fork();

    if (child == 0) {
        char byte;
        struct pollfd input = {STDIN, POLLIN, 0};

        struct pollfd output = {STDOUT, POLLOUT, 0};
        if (setpgid(0, 0) != 0) {
            exit(255);
        }
        int result = 0;
        if (!is_error(read(STDIN, &byte, 1), SYSCALL_EIO) ||
            !is_error(try_read(STDIN, &byte, 1), SYSCALL_EIO)) {
            result |= 1;
        }
        if (!is_error(syscall3(SYS_GETCHAR, 0, 0, 0), SYSCALL_EIO)) {
            result |= 2;
        }
        if (poll(&input, 1, 0) != 1 || input.revents != POLLERR ||
            poll(&output, 1, 0) != 1 || output.revents != POLLERR) {
            result |= 4;
        }
        if (!is_error(write(STDOUT, "x", 1), SYSCALL_EIO) ||
            !is_error(try_write(STDERR, "x", 1), SYSCALL_EIO) ||
            !is_error(syscall3(SYS_PUTS, (uint32_t)"x", 0, 0), SYSCALL_EIO) ||
            !is_error(syscall3(SYS_CLEAR, 0, 0, 0), SYSCALL_EIO)) {
            result |= 8;
        }
        if (!is_error(setpgid(0, parent), SYSCALL_EPERM) ||
            !is_error(tcsetpgrp(0), SYSCALL_EPERM)) {
            result |= 16;
        }
        exit(result);
    }
    if (child <= 0 || waitpid(child, &status, 0) != child) {
        check("background child reaped", 0);
        return;
    }
    check("background read is refused",
          WIFEXITED(status) && (WEXITSTATUS(status) & 1) == 0);
    check("background key poll is refused",
          WIFEXITED(status) && (WEXITSTATUS(status) & 2) == 0);
    check("background poll reports a terminal error",
          WIFEXITED(status) && (WEXITSTATUS(status) & 4) == 0);
    check("background output and clear are refused",
          WIFEXITED(status) && (WEXITSTATUS(status) & 8) == 0);
    check("background child cannot join foreground or take ownership",
          WIFEXITED(status) && (WEXITSTATUS(status) & 16) == 0);

    int own = fork_job(0, 1);
    if (!own) {
        exit(1);
    }
    int join = fork_job(parent, 0);
    if (!join) {
        exit(1);
    }
    check("only a controller launches a foreground job",
          is_error(own, SYSCALL_EPERM) && is_error(join, SYSCALL_EPERM));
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

static int collect_read(void *buffer, uint32_t size) {
    int status;
    while ((uint32_t)(status = aio_read_result(buffer, size)) == SYSCALL_EAGAIN) {
        (void)yield();
    }
    return status;
}

/* The blkdebug read-error scenario rejects readme.txt's data sector. */
static int test_aio_error(void) {
    int fd = open("/readme.txt", O_RDONLY);
    char byte = 'x';
    check("async data error reaches caller",
          fd >= 0 && aio_read_start(fd, 0, 1) == 0 &&
          is_error(collect_read(&byte, 1), SYSCALL_EIO) && byte == 'x' &&
          is_error(aio_read_cancel(), SYSCALL_EINVAL));
    (void)close(fd);
    return failures;
}

static int test_udp_lifetime(void) {
    struct udp_datagram packet = { .node = 2, .port = 6100, .size = 1 };

    int local = udp_node();
    if (local == 2) {
        packet.node = 1;
    }
    if (local < 1 || !is_error(udp_bind(65536), SYSCALL_EINVAL) ||
        !is_error(udp_bind(53), SYSCALL_EINVAL) ||
        !is_error(udp_send(&packet), SYSCALL_EBADF) ||
        !is_error(udp_recv(&packet), SYSCALL_EBADF) ||
        udp_bind(6100) != 6100 || !is_error(udp_bind(6200), SYSCALL_EBUSY) ||
        !is_error(udp_send(NULL), SYSCALL_EFAULT) ||
        !is_error(udp_recv(&packet), SYSCALL_EAGAIN)) {
        return 1;
    }
    packet.size = UDP_MAX_DATA + 1;
    if (!is_error(udp_send(&packet), SYSCALL_EINVAL)) {
        return 1;
    }
    packet.size = 1;
    packet.port += 65536;
    if (!is_error(udp_send(&packet), SYSCALL_EINVAL)) {
        return 1;
    }
    packet.port = 6100;
    int child = fork();
    if (!child) {
        char *args[] = {"usertests", "udp-exec", NULL};
        if (!is_error(udp_send(&packet), SYSCALL_EBADF) ||
            !is_error(udp_bind(6100), SYSCALL_EBUSY) || udp_bind(6200) != 6200) {
            exit(1);
        }
        (void)exec("/usertests", args);
        exit(2);
    }
    uint32_t status;
    if (child < 0 || waitpid(child, &status, 0) != child || status ||
        !is_error(udp_bind(6200), SYSCALL_EBUSY)) {
        return 1;
    }
    udp_close();
    if (udp_bind(6100) != 6100) {
        return 1;
    }
    udp_close();
    /* The exec child exited while holding this port. */
    if (udp_bind(6200) != 6200) {
        return 1;
    }
    printf("UDP lifetime verified\n");
    return 0;
}

static int datagram_io(struct udp_datagram *packet, int send) {
    for (int i = 0; i < 500; i++) {
        int result = send ? udp_send(packet) : udp_recv(packet);
        if (!is_error(result, SYSCALL_EAGAIN)) {
            return result;
        }
        (void)sleep_ms(10);
    }
    return -1;
}

/* Exercise odd, even and maximum lengths across several NIC ring wraps. */
static int test_udp_series(int server) {
    static const unsigned sizes[] = {0, 1, 17, 221, 509, 510, 511, 512};
    struct udp_datagram packet;
    unsigned port = server ? 6100 : 6200;
    if (udp_node() != (server ? 2 : 1) || udp_bind(port) != (int)port) {
        return 1;
    }
    if (server) {
        printf("UDP ready\n");
    }
    for (unsigned i = 0; i < 48; i++) {
        unsigned size = sizes[i % 8];
        if (!server) {
            packet.node = 2;
            packet.port = 6100;
            packet.size = size;
            for (unsigned j = 0; j < size; j++) {
                packet.data[j] = (uint8_t)(i * 37 + j);
            }
            if (datagram_io(&packet, 1) != (int)size) {
                return 1;
            }
        }
        /* Retrying after a failed copyout must return this same packet. */
        if (!i && !is_error(datagram_io(NULL, 0), SYSCALL_EFAULT)) {
            return 1;
        }
        memset(&packet, 0xff, sizeof(packet));
        if (datagram_io(&packet, 0) != (int)size || packet.size != size ||
            packet.node != (server ? 1u : 2u) ||
            packet.port != (server ? 6200u : 6100u)) {
            return 1;
        }
        for (unsigned j = 0; j < size; j++) {
            if (packet.data[j] != (uint8_t)(i * 37 + j)) {
                return 1;
            }
        }
        if (server && datagram_io(&packet, 1) != (int)size) {
            return 1;
        }
    }
    printf("48 datagrams verified\n");
    return 0;
}

static void test_async_read(void) {
    char data[521];
    char out[16];
    uint32_t status;
    const char *path = "/ut.aio";
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    memset(data, 'A', sizeof(data));
    memcpy(data + 512, "BCDEFGHIJ", 9);
    check("async fixture", fd >= 0 && write(fd, data, sizeof(data)) == sizeof(data));
    check("async requires a readable regular file",
          is_error(aio_read_start(fd, 0, 1), SYSCALL_EBADF) &&
          is_error(aio_read_start(STDIN, 0, 1), SYSCALL_EBADF));
    (void)close(fd);
    fd = open(path, O_RDWR);
    check("async count limits", fd >= 0 &&
          is_error(aio_read_start(fd, 0, 0), SYSCALL_EINVAL) &&
          is_error(aio_read_start(fd, 0, AIO_READ_MAX + 1), SYSCALL_EINVAL));
    check("async sector boundary and busy slot",
          aio_read_start(fd, 510, 12) == 0 &&
          is_error(aio_read_start(fd, 0, 1), SYSCALL_EBUSY) &&
          collect_read(out, sizeof(out)) == 2 && !memcmp(out, "AA", 2) &&
          lseek(fd, 0, SYS_SEEK_CUR) == 0);
    check("async retry after short or invalid buffer",
          aio_read_start(fd, 512, 12) == 0 &&
          is_error(collect_read(out, 8), SYSCALL_E2BIG) &&
          is_error(collect_read(NULL, 9), SYSCALL_EFAULT) &&
          collect_read(out, sizeof(out)) == 9 && !memcmp(out, data + 512, 9) &&
          is_error(aio_read_result(out, 9), SYSCALL_EINVAL));
    check("async EOF and cancel",
          aio_read_start(fd, UINT32_MAX, 1) == 0 && collect_read(NULL, 0) == 0 &&
          aio_read_start(fd, 0, 512) == 0 && aio_read_cancel() == 0 &&
          is_error(aio_read_cancel(), SYSCALL_EINVAL));
    check("async result after sleep", aio_read_start(fd, 512, 1) == 0 &&
          sleep_ms(30) == 0 && collect_read(out, 1) == 1 && out[0] == 'B');
    check("async submission before fork", aio_read_start(fd, 513, 1) == 0);
    int child = fork();
    if (!child) {
        char *args[] = {"usertests", "aio-exec", NULL};
        if (!is_error(aio_read_result(out, 1), SYSCALL_EINVAL) ||
            aio_read_start(fd, 514, 1) != 0) {
            exit(1);
        }
        (void)exec("/usertests", args);
        exit(2);
    }
    check("async private across fork and cleared by exec",
          child > 0 && waitpid(child, &status, 0) == child && status == 0 &&
          collect_read(out, 1) == 1 && out[0] == 'C');
    check("async snapshot survives replacement and close",
          aio_read_start(fd, 0, 1) == 0 && write(fd, "z", 1) == 1 &&
          close(fd) == 0 && unlink(path) == 0 &&
          collect_read(out, 1) == 1 && out[0] == 'A');
}

/* Check that a failed small write makes no partial change to the pipe. */
static void test_nonblocking_io(void) {
    static char block[4096];
    char byte;
    int fds[2];

    if (pipe(fds) < 0) {
        check("nonblocking pipe setup", 0);
        return;
    }
    check("empty input returns immediately",
          is_error(try_read(fds[0], &byte, 1), SYSCALL_EAGAIN) &&
          is_error(try_read(STDIN, &byte, 1), SYSCALL_EAGAIN));
    check("full output returns immediately",
          try_write(fds[1], block, sizeof(block)) == (int)sizeof(block) &&
          is_error(try_write(fds[1], "x", 1), SYSCALL_EAGAIN));
    check("small writes are all or nothing",
          try_read(fds[0], &byte, 1) == 1 &&
          is_error(try_write(fds[1], "xx", 2), SYSCALL_EAGAIN) &&
          try_write(fds[1], "z", 1) == 1 &&
          try_read(fds[0], block, sizeof(block)) == (int)sizeof(block) &&
          block[sizeof(block) - 1] == 'z');
    check("try I/O rejects wrong ends",
          is_error(try_write(fds[0], "x", 1), SYSCALL_EBADF) &&
          is_error(try_read(fds[1], &byte, 1), SYSCALL_EBADF));
    (void)close(fds[0]);
    check("nonblocking broken pipe",
          is_error(try_write(fds[1], "x", 1), SYSCALL_EPIPE));
    (void)close(fds[1]);
}

static void test_select(void) {
    const struct timeval now = {0, 0};
    const struct timeval tiny = {0, 1};
    const struct timeval invalid = {0, 1000000};
    const struct timeval overflow = {2147483, 647001};
    fd_set reads;
    fd_set writes;
    int fds[2];
    char byte;

    if (pipe(fds) < 0) {
        check("select pipe setup", 0);
        return;
    }
    FD_ZERO(&reads);
    FD_ZERO(&writes);
    FD_SET(fds[0], &reads);
    FD_SET(STDIN, &reads);
    FD_CLR(STDIN, &reads);
    FD_SET(fds[1], &writes);
    check("select ready sets", select(fds[1] + 1, &reads, &writes, NULL, &now) == 1 &&
          !FD_ISSET(fds[0], &reads) && FD_ISSET(fds[1], &writes));
    FD_SET(fds[0], &reads);
    check("select timeout clears the input set",
          select(fds[0] + 1, &reads, NULL, NULL, &tiny) == 0 &&
          !FD_ISSET(fds[0], &reads) && tiny.tv_usec == 1);
    FD_SET(fds[0], &reads);
    check("select counts ready bits",
          try_write(fds[1], "q", 1) == 1 &&
          select(FD_SETSIZE, &reads, &writes, NULL, NULL) == 2 &&
          FD_ISSET(fds[0], &reads) && FD_ISSET(fds[1], &writes) &&
          try_read(fds[0], &byte, 1) == 1 && byte == 'q');
    (void)close(fds[1]);
    check("select closed fd preserves input sets",
          is_error(select(FD_SETSIZE, &reads, &writes, NULL, &now), SYSCALL_EBADF) &&
          FD_ISSET(fds[0], &reads) && FD_ISSET(fds[1], &writes));
    check("select reports EOF as readable",
          select(FD_SETSIZE, &reads, NULL, NULL, &now) == 1 &&
          FD_ISSET(fds[0], &reads) && try_read(fds[0], &byte, 1) == 0);
    FD_ZERO(&writes);
    FD_SET(fds[0], &writes);
    check("hangup cannot appear as a timeout on an infinite wait",
          select(FD_SETSIZE, NULL, &writes, NULL, NULL) == 1 &&
          FD_ISSET(fds[0], &writes) &&
          is_error(try_write(fds[0], "x", 1), SYSCALL_EBADF));
    (void)close(fds[0]);
    int fd = open("/readme.txt", O_RDONLY);
    if (fd >= 0) {
        FD_ZERO(&reads);
        FD_SET(fd, &reads);
        writes = reads;
        check("select counts a file once per set",
              select(fd + 1, &reads, &writes, NULL, &now) == 2 &&
              FD_ISSET(fd, &reads) && FD_ISSET(fd, &writes));
        (void)close(fd);
    } else {
        check("select regular file setup", 0);
    }
    check("select bounds and unsupported events",
          is_error(select(-1, NULL, NULL, NULL, &now), SYSCALL_EINVAL) &&
          is_error(select(FD_SETSIZE + 1, NULL, NULL, NULL, &now), SYSCALL_EINVAL) &&
          is_error(select(0, NULL, NULL, NULL, &invalid), SYSCALL_EINVAL) &&
          is_error(select(0, NULL, NULL, NULL, &overflow), SYSCALL_EINVAL) &&
          is_error(select(FD_SETSIZE, NULL, NULL, &reads, &now), SYSCALL_EINVAL));
}

static void test_poll_descriptors(void) {
    int fd = open("/readme.txt", O_RDONLY);
    struct pollfd fds[POLL_MAX_FDS] = {
        {-1, POLLIN, -1}, {99, 0, 0}, {fd, POLLIN, 0},
        {fd, 0, -1}, {STDOUT, POLLOUT, 0}
    };

    check("poll ignores negative fds and reports invalid ones",
          poll(fds, 5, 0) == 3 && fds[0].revents == 0 &&
          fds[1].revents == POLLNVAL && fds[2].revents == POLLIN &&
          fds[3].revents == 0 && fds[4].revents == POLLOUT);
    char byte;
    check("poll file positioned at EOF", lseek(fd, 0, SYS_SEEK_END) > 0 &&
          try_read(fd, &byte, 1) == 0);
    for (uint32_t i = 0; i < POLL_MAX_FDS; i++) {
        fds[i] = (struct pollfd){fd, POLLIN, 0};
    }
    check("poll counts each entry at EOF",
          poll(fds, POLL_MAX_FDS, 0) == (int)POLL_MAX_FDS &&
          fds[POLL_MAX_FDS - 1].revents == POLLIN);
    (void)close(fd);
    check("poll reports a closed descriptor",
          poll(fds, 1, 0) == 1 && fds[0].revents == POLLNVAL);
    check("poll length bound",
          is_error(poll(fds, POLL_MAX_FDS + 1, 0), SYSCALL_EINVAL) &&
          is_error(poll(fds, UINT32_MAX, 0), SYSCALL_EINVAL));
}

static void test_poll_pipe(void) {
    static char data[4096];
    int fds[2];

    if (pipe(fds) < 0) {
        check("poll pipe creation", 0);
        return;
    }
    struct pollfd ends[] = {{fds[0], POLLIN, -1}, {fds[1], POLLOUT, -1}};
    check("poll empty pipe", poll(ends, 2, 0) == 1 &&
          !ends[0].revents && ends[1].revents == POLLOUT);
    check("poll full pipe", write(fds[1], data, sizeof(data)) == sizeof(data) &&
          poll(ends, 2, 0) == 1 && ends[0].revents == POLLIN && !ends[1].revents);
    check("poll after freeing one byte", read(fds[0], data, 1) == 1 &&
          poll(ends, 2, 0) == 2 && ends[1].revents == POLLOUT);
    (void)close(fds[1]);
    check("poll hangup preserves buffered input",
          poll(ends, 1, 0) == 1 && ends[0].revents == (POLLIN | POLLHUP) &&
          read(fds[0], data, sizeof(data)) == (int)sizeof(data) - 1);
    ends[0].events = 0;
    check("poll hangup needs no subscription",
          poll(ends, 1, 0) == 1 && ends[0].revents == POLLHUP);
    (void)close(fds[0]);

    if (pipe(fds) < 0) {
        check("poll closed reader setup", 0);
        return;
    }
    (void)close(fds[0]);
    struct pollfd output = {fds[1], 0, 0};
    check("poll no readers", poll(&output, 1, 0) == 1 &&
          output.revents == POLLERR);
    (void)close(fds[1]);
}

static void test_poll_wait(void) {
    struct sys_sysinfo before;
    struct sys_sysinfo after;
    int fds[2];
    uint32_t status = 1;
    char byte;

    if (pipe(fds) < 0) {
        check("poll wait setup", 0);
        return;
    }
    struct pollfd input[] = {{STDIN, POLLIN, -1}, {fds[0], POLLIN, -1}};
    (void)sysinfo(&before);
    int count = poll(input, 2, 41);
    (void)sysinfo(&after);
    check("poll timeout clears stale results",
          count == 0 && !input[0].revents && !input[1].revents &&
          after.uptime_ticks - before.uptime_ticks >= 6);
    check("poll without descriptors", poll(NULL, 0, 0) == 0 &&
          poll(NULL, 0, 10) == 0);

    int child = fork();
    if (child == 0) {
        (void)sleep_ms(50);
        exit(write(fds[1], "z", 1) == 1 ? 0 : 1);
    }
    (void)close(fds[1]);
    (void)sysinfo(&before);
    count = poll(input, 2, 5000);
    (void)sysinfo(&after);
    check("poll wakes for the second descriptor before the deadline",
          count == 1 && !input[0].revents && (input[1].revents & POLLIN) &&
          after.uptime_ticks - before.uptime_ticks < 500 &&
          read(fds[0], &byte, 1) == 1 && byte == 'z');
    check("polling child exited", child > 0 &&
          waitpid(child, &status, 0) == child && status == 0);
    (void)close(fds[0]);
}

/* The host driver supplies a line, then Ctrl-D, while poll sleeps. */
static int test_poll_console(void) {
    struct pollfd input = {STDIN, POLLIN, 0};
    char line[16];

    printf("waiting for line\n");
    check("poll console line", poll(&input, 1, -1) == 1 &&
          input.revents == POLLIN && read(STDIN, line, sizeof(line)) == 5 &&
          memcmp(line, "line\n", 5) == 0);
    printf("waiting for EOF\n");
    check("poll console EOF", poll(&input, 1, -1) == 1 &&
          input.revents == POLLIN && read(STDIN, line, sizeof(line)) == 0 &&
          poll(&input, 1, 0) == 0);
    return failures;
}

static volatile int caught;
static volatile int last_signal;
static volatile int signal_error;
static volatile int queue_again;
static volatile int in_handler;

static void catch_signal(int signum) {
    sigset_t mask = 0;
    if (in_handler || sigprocmask(0, NULL, &mask) || !(mask & (1u << signum))) {
        signal_error = 1;
    }
    in_handler = 1;
    caught++;
    last_signal = signum;
    if (queue_again) {
        queue_again = 0;
        if (kill(getpid(), SIGINT) || kill(getpid(), SIGINT) ||
            sigpending_mask() != (1u << SIGINT)) {
            signal_error = 1;
        }
    }
    in_handler = 0;
}

/* The old image ignored SIGINT, caught SIGTERM, blocked it, and sent one. */
static int after_signal_exec(void) {
    sigset_t mask;
    return !(sigprocmask(0, NULL, &mask) == 0 && mask == (1u << SIGTERM) &&
             sigpending_mask() == mask && signal(SIGINT, SIG_DFL) == SIG_IGN &&
             signal(SIGTERM, SIG_IGN) == SIG_DFL && sigpending_mask() == 0 &&
             is_error(syscall3(SYS_SIGRETURN, 0, 0, 0), SYSCALL_EINVAL));
}

static int child_blocked(int pid) {
    struct sys_procinfo info;
    for (int n = 0; n < 100; n++) {
        for (uint32_t i = 0; procinfo(i, &info) == 0; i++) {
            if (info.pid == (uint32_t)pid && info.state == 3 /* blocked */) {
                return 1;
            }
        }
        (void)yield();
    }
    return 0;
}

static void test_revoked_reader(void) {
    uint32_t status = 1;
    int child = fork();
    if (!child) {
        char byte = 'q';
        /* A retry by read() would mask an incorrect EAGAIN on wakeup. */
        int n = syscall3(SYS_READ, STDIN, (uint32_t)&byte, 1);
        exit(is_error(n, SYSCALL_EIO) && byte == 'q' ? 0 : 1);
    }
    int ok = child > 0 && child_blocked(child) && setpgid(child, 0) == 0;
    int result = 0;
    for (int n = 0; ok && n < 100; n++) {
        result = waitpid(child, &status, WNOHANG);
        if (result != 0) {
            break;
        }
        sleep_ms(10);
    }
    if (child > 0 && !result) {
        (void)kill(child, SIGKILL);
        (void)waitpid(child, &status, 0);
    }
    check("blocked reader loses access on group change",
          ok && result == child && status == 0);
}

/* The host kills our shell after observing the first line in a file.
 * Check the ownerless interval before init starts its next shell. */
static int orphan_console(void) {
    struct sys_procinfo info;
    uint32_t self = (uint32_t)getpid();
    char byte;
    printf("watching\n");
    for (int n = 0; n < 500; n++) {
        int orphan = 0;
        for (uint32_t i = 0; procinfo(i, &info) == 0; i++) {
            if (info.pid == self && !info.parent_pid) {
                orphan = 1;
            }
            if (!strcmp(info.name, "sh")) {
                orphan = 0;
                break;
            }
        }
        if (orphan) {
            if (!is_error(tcsetpgrp(0), SYSCALL_EPERM) ||
                !is_error(try_read(STDIN, &byte, 1), SYSCALL_EIO) ||
                !is_error(write(STDERR, "x", 1), SYSCALL_EIO)) {
                return 1;
            }
            printf("detached\n");
            return 0;
        }
        sleep_ms(10);
    }
    return 1;
}

static void test_signals(void) {
    sigset_t term = 1u << SIGTERM;
    sigset_t mask = term | (1u << SIGKILL);
    uint32_t status = 1;
    int fds[2];

    check("signal argument checks",
          signal(SIGKILL, SIG_IGN) == SIG_ERR &&
          signal(SIGSEGV, catch_signal) == SIG_ERR &&
          is_error(kill(getpid(), SIGSEGV), SYSCALL_EINVAL) &&
          signal(SIGINT, (sighandler_t)&mask) == SIG_ERR &&
          is_error(syscall3(SYS_SIGNAL, SIGINT, (uint32_t)catch_signal, 0), SYSCALL_EFAULT) &&
          is_error(syscall3(SYS_SIGRETURN, 0, 0, 0), SYSCALL_EINVAL) &&
          is_error(sigprocmask(3, &term, NULL), SYSCALL_EINVAL) &&
          is_error(sigprocmask(SIG_BLOCK, (sigset_t *)1, NULL), SYSCALL_EFAULT) &&
          is_error(sigprocmask(SIG_BLOCK, &term, (sigset_t *)1), SYSCALL_EFAULT));
    check("mask excludes kill and supports aliased sets",
          sigprocmask(SIG_SETMASK, &mask, &mask) == 0 && mask == 0 &&
          sigprocmask(0, NULL, &mask) == 0 && mask == term);
    check("masked signals coalesce",
          signal(SIGTERM, catch_signal) == SIG_DFL &&
          signal(SIGINT, catch_signal) == SIG_DFL &&
          kill(getpid(), SIGTERM) == 0 && kill(getpid(), SIGTERM) == 0 &&
          caught == 0 && sigpending_mask() == term);

    if (pipe(fds)) {
        check("signal test pipe", 0);
        return;
    }
    int child = fork();
    if (child == 0) {
        char c = '?';
        if (sigpending_mask() || sigprocmask(0, NULL, &mask) || mask != term) {
            exit(1);
        }
        int rc = read(fds[0], &c, 1);
        exit(!(is_error(rc, SYSCALL_EINTR) && c == '?' && caught == 1 &&
               last_signal == SIGINT && sigpending_mask() == term &&
               sigprocmask(SIG_UNBLOCK, &term, NULL) == 0 &&
               caught == 2 && last_signal == SIGTERM && !signal_error));
    }
    int ok = child > 0 && child_blocked(child) && kill(child, SIGTERM) == 0 &&
             child_blocked(child) && kill(child, SIGINT) == 0;
    if (!ok && child > 0) {
        (void)kill(child, SIGKILL);
    }
    check("masked child stays blocked and caught signal interrupts read",
          child > 0 && waitpid(child, &status, 0) == child && status == 0 && ok);
    (void)close(fds[0]);
    (void)close(fds[1]);

    child = fork();
    if (child == 0) {
        char *args[] = {"usertests", "signal-exec", NULL};
        if (signal(SIGINT, SIG_IGN) != catch_signal || kill(getpid(), SIGTERM)) {
            exit(1);
        }
        (void)exec("/usertests", args);
        exit(1);
    }
    check("exec resets caught signals and retains mask pending and ignore",
          child > 0 && waitpid(child, &status, 0) == child && status == 0);

    queue_again = 1;
    check("handler return restores masks and delivers deferred signal once",
          sigprocmask(SIG_UNBLOCK, &term, &mask) == 0 && mask == term &&
          sigprocmask(0, NULL, &mask) == 0 && !mask && !sigpending_mask() &&
          caught == 2 && last_signal == SIGINT && !signal_error);
    check("ignore discards pending and subsequent signals",
          sigprocmask(SIG_BLOCK, &term, NULL) == 0 && kill(getpid(), SIGTERM) == 0 &&
          sigpending_mask() == term && signal(SIGTERM, SIG_IGN) == catch_signal &&
          sigprocmask(SIG_UNBLOCK, &term, NULL) == 0 && kill(getpid(), SIGTERM) == 0 &&
          !sigpending_mask() && caught == 2 && signal(SIGTERM, SIG_DFL) == SIG_IGN &&
          signal(SIGINT, SIG_DFL) == catch_signal);

    check("install child handler", signal(SIGCHLD, catch_signal) == SIG_DFL);
    child = fork();
    if (child == 0) {
        mask = UINT32_MAX;
        (void)sigprocmask(SIG_SETMASK, &mask, NULL);
        (void)kill(getpid(), SIGKILL);
        exit(1);
    }
    check("kill bypasses mask and child handler preserves wait status",
          child > 0 && waitpid(child, &status, 0) == child && WTERMSIG(status) == SIGKILL &&
          caught == 3 && last_signal == SIGCHLD && !signal_error &&
          signal(SIGCHLD, SIG_DFL) == catch_signal);
}

/* The sender waits for its parent to actually block. No timing guess. */
static void test_interrupted_waits(void) {
    int parent = getpid();
    int ok = signal(SIGINT, catch_signal) == SIG_DFL;
    int initial = caught;

    for (int i = 0; ok && i < 3; i++) {
        uint32_t status = 0xcafe;
        int child = fork();
        if (child == 0) {
            exit(child_blocked(parent) && kill(parent, SIGINT) == 0 ? 23 : 1);
        }
        if (child < 0) {
            ok = 0;
            break;
        }
        int result = i == 0 ? waitpid(child, &status, 0) :
                     i == 1 ? poll(NULL, 0, 5000) : sleep_ms(5000);
        ok = is_error(result, SYSCALL_EINTR) && status == 0xcafe &&
             caught == initial + i + 1 && last_signal == SIGINT && !signal_error;
        if (waitpid(child, &status, 0) != child || status != W_EXITCODE(23, 0)) {
            ok = 0;
        }
    }
    check("interrupted wait poll and sleep preserve child status",
          signal(SIGINT, SIG_DFL) == catch_signal && ok);
}

static void test_user_signals(void) {
    int parent = getpid();
    int initial = caught;
    sigset_t mask = (1u << SIGUSR1) | (1u << SIGUSR2);
    check("user signals block and coalesce independently",
          signal(SIGUSR1, catch_signal) == SIG_DFL &&
          signal(SIGUSR2, catch_signal) == SIG_DFL &&
          sigprocmask(SIG_BLOCK, &mask, NULL) == 0 &&
          kill(parent, SIGUSR1) == 0 && kill(parent, SIGUSR2) == 0 &&
          kill(parent, SIGUSR1) == 0 && sigpending_mask() == mask &&
          caught == initial && sigprocmask(SIG_UNBLOCK, &mask, NULL) == 0 &&
          sigpending_mask() == 0 && caught == initial + 2 && !signal_error);
    uint32_t status;
    int child = fork();
    if (child == 0) {
        exit(!(setuid(71) == 0 && is_error(kill(parent, SIGUSR1), SYSCALL_EPERM) &&
               is_error(kill(parent, SIGUSR2), SYSCALL_EPERM) &&
               is_error(kill(parent, SIGALRM), SYSCALL_EPERM) &&
               kill(getpid(), SIGUSR2) == 0 && last_signal == SIGUSR2 &&
               caught == initial + 3));
    }
    check("user signal delivery respects UID",
          child > 0 && waitpid(child, &status, 0) == child && !status &&
          caught == initial + 2 && signal(SIGUSR1, SIG_DFL) == catch_signal &&
          signal(SIGUSR2, SIG_DFL) == catch_signal);
}

static void test_alarm(void) {
    int initial = caught;
    struct sys_sysinfo before, after;
    uint32_t status;
    sigset_t bit = 1u << SIGALRM;
    check("alarm range replace and cancel",
          signal(SIGALRM, catch_signal) == SIG_DFL && alarm(42949672) == 0 &&
          is_error(alarm(42949673), SYSCALL_EINVAL) &&
          alarm(1) == 42949672 && alarm(0) == 1 && alarm(0) == 0);
    /* A canceled timer in the parent must stay quiet while the child waits. */
    int child = fork();
    if (child == 0) {
        int ok = sigprocmask(SIG_BLOCK, &bit, NULL) == 0 && alarm(1) == 0 &&
                 sleep_ms(1100) == 0 && caught == initial && sigpending_mask() == bit &&
                 alarm(0) == 0 && sigprocmask(SIG_UNBLOCK, &bit, NULL) == 0 &&
                 last_signal == SIGALRM && caught == initial + 1;
        exit(!ok);
    }
    check("masked alarm stays pending while canceled parent stays quiet",
          child > 0 && waitpid(child, &status, 0) == child && !status && caught == initial);

    check("alarm interrupts a blocked poll once",
          sysinfo(&before) == 0 && alarm(1) == 0 &&
          is_error(poll(NULL, 0, 4000), SYSCALL_EINTR) &&
          sysinfo(&after) == 0 && after.uptime_ticks - before.uptime_ticks >= 100 &&
          after.uptime_ticks - before.uptime_ticks < 300 && !alarm(0) &&
          last_signal == SIGALRM && caught == initial + 1 && !signal_error);

    int armed = alarm(20);
    child = fork();
    if (child == 0) {
        char *args[] = {"usertests", "alarm-exec", NULL};
        if (alarm(1) == 0) {
            (void)exec("/usertests", args);
        }
        exit(1);
    }
    check("fork clears alarm and exec preserves it with default action",
          !armed && child > 0 && waitpid(child, &status, 0) == child &&
          WIFSIGNALED(status) && WTERMSIG(status) == SIGALRM && alarm(0) > 0 &&
          signal(SIGALRM, SIG_DFL) == catch_signal);
}

static int test_signal_console(void) {
    if (signal(SIGINT, catch_signal) != SIG_DFL) {
        return 1;
    }
    printf("waiting for interrupt\n");
    while (!caught) {
        /* Exercise delivery on the timer path without making system calls. */
    }
    check("caught Ctrl-C", caught == 1 && last_signal == SIGINT && !signal_error);
    return failures;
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

/* More cycles than process slots, pipe slots, or open file handles.
 * Leave the heap and descriptors live so exit and reap must recover them. */
static void test_exit_reclamation(void) {
    const uint32_t before = free_frames();
    int ok = before != 0;

    for (int cycle = 0; ok && cycle < 64; cycle++) {
        uint32_t status = 1;
        int pid = fork();
        if (pid == 0) {
            int fds[2];
            volatile unsigned char *pages = alloc(16 * 4096);
            if (!pages || pipe(fds) || open("/readme.txt", O_RDONLY) < 0) {
                exit(1);
            }
            for (int i = 0; i < 16; i++) {
                pages[i * 4096] = (unsigned char)(cycle + 1);
            }
            exit(0);
        }
        ok = pid > 0 && waitpid(pid, &status, 0) == pid && !status &&
             free_frames() == before;
    }
    check("64 exits release heap frames and descriptors", ok);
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

static uint32_t heap_break(void) {
    return (uint32_t)syscall3(SYS_BRK, 0, 0, 0);
}

static void test_heap_reuse(void) {
    uint32_t base = heap_break();
    uint32_t frames = free_frames();
    unsigned char *left = alloc(2048);
    unsigned char *right = alloc(2048);
    unsigned char *pin = alloc(4096);
    uint32_t high = heap_break();

    if (!left || !right || !pin) {
        check("heap setup", 0);
        return;
    }
    uintptr_t gap = (uintptr_t)left;
    pin[4095] = 73;
    uint32_t held = free_frames();
    dealloc(right);
    dealloc(left);
    /* Each cycle needs the two freed blocks combined, then split. */
    int ok = 1;
    for (int n = 0; ok && n < 4096; n++) {
        unsigned char *a = alloc(3000);
        unsigned char *b = alloc(1024);
        if (!a || !b) {
            ok = 0;
            break;
        }
        a[2999] = 47;
        b[1023] = 91;
        ok = (uintptr_t)a == gap && (uintptr_t)b + 1024 < (uintptr_t)pin &&
             a[2999] == 47 && pin[4095] == 73;
        dealloc(n & 1 ? a : b);
        dealloc(n & 1 ? b : a);
    }
    check("4096 heap cycles reuse a pinned gap", ok && heap_break() == high);

    uint32_t status = 1;
    int pid = fork();
    if (pid == 0) {
        pin[4095] = 11;
        dealloc(pin);
        exit(heap_break() == base ? 0 : 1);
    }
    check("fork isolates heap metadata and data",
          pid > 0 && waitpid(pid, &status, 0) == pid && status == 0 &&
          pin[4095] == 73 && heap_break() == high);
    dealloc(pin);
    check("heap trim releases pages", held != 0 && held < frames &&
          heap_break() == base && free_frames() == frames);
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
        SYS_PUTS, SYS_OPEN, SYS_UNLINK, SYS_EXEC, SYS_SYSINFO, SYS_PIPE,
        SYS_CHMOD};
    int ok = 1;

    for (uint32_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
        for (uint32_t j = 0; j < sizeof(with_pointer) / sizeof(uint32_t);
             j++) {
            ok &= refuses(with_pointer[j], bad[i], 0, 0);
        }
        ok &= refuses(SYS_POLL, bad[i], 1, 0);
        ok &= refuses(SYS_TRY_READ, STDIN, bad[i], 8);
        ok &= refuses(SYS_TRY_WRITE, STDOUT, bad[i], 8);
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
    check("poll requires writable results", refuses(SYS_POLL, 0x40000000, 1, 0));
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

/* Keep the display open across a failed exec. Successful exec must close
 * it, even though the replacement image runs as the same PID. */
static int test_graphics(void) {
    uint8_t stamp[9] = {0x1C};
    uint32_t status = 1;
    char *args[] = {"usertests", "graphics-after", NULL};

    check("exclusive foreground graphics", gfx_open() == 0 &&
          is_error(gfx_open(), SYSCALL_EBUSY));
    check("graphics bounds and pointers",
          is_error(gfx_blit(0, 0, 0, 1, stamp), SYSCALL_EINVAL) &&
          is_error(gfx_blit(65536, 0, 1, 1, stamp), SYSCALL_EINVAL) &&
          is_error(gfx_blit(319, 0, 2, 1, stamp), SYSCALL_EINVAL) &&
          is_error(gfx_blit(0, 199, 1, 2, stamp), SYSCALL_EINVAL) &&
          is_error(gfx_blit(0, 0, 1, 1, NULL), SYSCALL_EFAULT) &&
          is_error(gfx_blit(0, 0, 2, 1, (void *)0xBFFFFFFF), SYSCALL_EFAULT) &&
          gfx_blit(317, 197, 3, 3, stamp) == 0);
    int child = fork();
    if (!child) {
        exit(!(is_error(gfx_blit(0, 0, 1, 1, stamp), SYSCALL_EPERM) &&
               is_error(gfx_close(), SYSCALL_EPERM) &&
               is_error(gfx_open(), SYSCALL_EBUSY)));
    }
    check("graphics ownership stays with parent",
          child > 0 && waitpid(child, &status, 0) == child && status == 0 &&
          gfx_close() == 0 && is_error(gfx_close(), SYSCALL_EPERM));
    child = fork();
    if (!child) {
        exit(!(gfx_open() == 0 && setpgid(0, 0) == 0 &&
               is_error(gfx_blit(0, 0, 1, 1, stamp), SYSCALL_EPERM) &&
               is_error(gfx_close(), SYSCALL_EPERM) &&
               is_error(gfx_open(), SYSCALL_EPERM)));
    }
    check("background loses graphics",
          child > 0 && waitpid(child, &status, 0) == child && status == 0);
    check("failed exec keeps graphics",
          gfx_open() == 0 && is_error(exec("/nope", args), SYSCALL_ENOENT) &&
          gfx_blit(0, 0, 1, 1, stamp) == 0);
    if (!failures) {
        (void)exec("/usertests", args);
    }
    return 1;
}

/* Let the parent return to the shell while its child owns the screen.
 * The child can report success only after losing the still-open display. */
static int test_graphics_handoff(void) {
    int fds[2];
    uint8_t dot = 0x3f;
    if (pipe(fds)) {
        return 1;
    }
    int child = fork();
    if (child < 0) {
        return 1;
    }
    if (child) {
        (void)close(fds[1]);
        if (read(fds[0], &dot, 1) != 1) {
            return 1;
        }
        printf("child owns display\n");
        return 0;
    }
    (void)close(fds[0]);
    if (gfx_open() || gfx_blit(0, 0, 1, 1, &dot) || write(fds[1], &dot, 1) != 1) {
        return 1;
    }
    for (int i = 0; i < 200; i++) {
        (void)sleep_ms(10);
        if (is_error(gfx_blit(0, 0, 1, 1, &dot), SYSCALL_EPERM) &&
            is_error(gfx_close(), SYSCALL_EPERM) && is_error(gfx_open(), SYSCALL_EPERM)) {
            int fd = open("/gfx.done", O_WRONLY | O_CREAT | O_TRUNC);
            return fd < 0 || write(fd, "released\n", 9) != 9;
        }
    }
    return 1;
}

static int test_graphics_frame(void) {
    char key;
    uint8_t *frame = alloc(GFX_WIDTH * GFX_HEIGHT);
    if (!frame || gfx_open()) {
        return 1;
    }
    printf("screen open\n");
    if (read(STDIN, &key, 1) != 1) {
        return 1;
    }
    for (uint32_t i = 0; i < GFX_WIDTH * GFX_HEIGHT; i++) {
        frame[i] = (uint8_t)i;
    }
    if (gfx_blit(0, 0, GFX_WIDTH, GFX_HEIGHT, frame)) {
        return 1;
    }
    printf("frame ready\n");
    return read(STDIN, &key, 1) != 1;
}

int main(int argc, char **argv) {
    if (argc == 2 && strcmp(argv[1], "graphics-handoff") == 0) {
        return test_graphics_handoff();
    }
    if (argc == 2 && strcmp(argv[1], "graphics-frame") == 0) {
        return test_graphics_frame();
    }
    if (argc == 2 && strcmp(argv[1], "graphics") == 0) {
        return test_graphics();
    }
    if (argc == 2 && strcmp(argv[1], "graphics-after") == 0) {
        check("exec releases graphics",
              is_error(gfx_close(), SYSCALL_EPERM) && gfx_open() == 0);
        return failures; /* Exit while still holding the display. */
    }
    if (argc == 2 && strcmp(argv[1], "aio-exec") == 0) {
        return !is_error(aio_read_cancel(), SYSCALL_EINVAL);
    }
    if (argc == 2 && strcmp(argv[1], "aio-error") == 0) {
        return test_aio_error();
    }
    if (argc == 2 && strcmp(argv[1], "udp-life") == 0) {
        return test_udp_lifetime();
    }
    if (argc == 2 && strcmp(argv[1], "udp-exec") == 0) {
        return !is_error(udp_bind(6100), SYSCALL_EBUSY) || udp_bind(6200) != 6200;
    }
    if (argc == 2 && strcmp(argv[1], "udp-server") == 0) {
        return test_udp_series(1);
    }
    if (argc == 2 && strcmp(argv[1], "udp-client") == 0) {
        return test_udp_series(0);
    }
    if (argc == 2 && strcmp(argv[1], "overwrite-error") == 0) {
        return test_overwrite_error();
    }
    if (argc == 2 && strcmp(argv[1], "alarm-exec") == 0) {
        (void)sleep_ms(3000);
        return 1;
    }
    if (argc == 2 && strcmp(argv[1], "signal-exec") == 0) {
        return after_signal_exec();
    }
    if (argc == 2 && strcmp(argv[1], "ignore-int-shell") == 0) {
        char *args[] = {"sh", NULL};
        if (signal(SIGINT, SIG_IGN) != SIG_ERR) {
            (void)exec("/sh", args);
        }
        return 1;
    }
    if (argc == 2 && strcmp(argv[1], "orphan-console") == 0) {
        return orphan_console();
    }
    if (argc == 2 && strcmp(argv[1], "signal-console") == 0) {
        return test_signal_console();
    }
    if (argc == 2 && strcmp(argv[1], "poll-console") == 0) {
        return test_poll_console();
    }
    uint32_t before = free_frames();

    test_files();
    test_copyfile();
    test_growth();
    test_disk_full();
    test_descriptors();
    test_descriptor_limits();
    test_credentials();
    test_supplementary_groups();
    test_background_input();
    test_revoked_reader();
    test_pipe_stream();
    test_pipe_readers();
    test_async_read();
    test_nonblocking_io();
    test_select();
    test_poll_descriptors();
    test_poll_pipe();
    test_poll_wait();
    test_signals();
    test_interrupted_waits();
    test_user_signals();
    test_alarm();
    test_processes();
    test_fork_limit();
    test_memory();
    test_heap_reuse();
    test_exit_reclamation();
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
