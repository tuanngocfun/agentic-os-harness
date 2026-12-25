#include "ulib.h"

int main(int argc, char **argv) {
    int failed = 0;

    if (argc < 2) {
        fprintf(STDERR, "usage: rm FILE...\n");
        return 1;
    }
    for (int i = 1; i < argc; i++) {
        char path[64];
        int error = make_path(argv[i], path, sizeof(path)) ?
            unlink(path) : (int)SYSCALL_ENOENT;
        if (error < 0) {
            report("rm", argv[i], error);
            failed = 1;
        }
    }
    return failed;
}
