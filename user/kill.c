#include "ulib.h"

int main(int argc, char **argv) {
    int signal = SIGTERM;
    int first = 1;
    int failed = 0;

    if (argc > 1 && strcmp(argv[1], "-9") == 0) {
        signal = SIGKILL;
        first = 2;
    }
    if (first >= argc) {
        fprintf(STDERR, "usage: kill [-9] PID...\n");
        return 1;
    }
    for (int i = first; i < argc; i++) {
        uint32_t pid;
        int error = parse_uint(argv[i], &pid) ? kill((int)pid, signal) :
                                                (int)SYSCALL_EINVAL;
        if (error < 0) {
            report("kill", argv[i], error);
            failed = 1;
        }
    }
    return failed;
}
