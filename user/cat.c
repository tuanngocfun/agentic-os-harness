#include "ulib.h"

static int copy_out(const char *name, int fd) {
    /* Amortize directory lookups and flushes over four file sectors. */
    char buffer[2048];
    int count;

    while ((count = read(fd, buffer, fd == STDIN ? 512 : sizeof(buffer))) > 0) {
        int error = write_all(STDOUT, buffer, (uint32_t)count);
        if (error < 0) {
            /* The reader of a pipe is allowed to stop early. */
            if ((uint32_t)error != SYSCALL_EPIPE) {
                report("cat", "output", error);
            }
            return 1;
        }
    }
    if (count < 0) {
        report("cat", name, count);
        return 1;
    }
    return 0;
}

int main(int argc, char **argv) {
    int failed = 0;

    if (argc < 2) {
        return copy_out("input", STDIN);
    }
    for (int i = 1; i < argc; i++) {
        char path[64];
        int fd = (int)SYSCALL_ENOENT;

        if (make_path(argv[i], path, sizeof(path))) {
            fd = open(path, O_RDONLY);
        }
        if (fd < 0) {
            report("cat", argv[i], fd);
            failed = 1;
            continue;
        }
        failed |= copy_out(argv[i], fd);
        (void)close(fd);
    }
    return failed;
}
