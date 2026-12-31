#include "ulib.h"

int main(int argc, char **argv) {
    uint32_t uid;
    char path[64];
    int error;

    if (argc < 3 || !parse_uint(argv[1], &uid) || uid > FILE_UID_MAX ||
        !argv[2][0]) {
        fprintf(STDERR, "usage: runas UID COMMAND [ARG...]\n");
        return 1;
    }
    if (!make_path(argv[2], path, sizeof(path))) {
        fprintf(STDERR, "runas: command name is too long\n");
        return 1;
    }
    error = setuid(uid);
    if (error < 0) {
        report("runas", argv[1], error);
        return 1;
    }
    error = exec(path, argv + 2);
    report("runas", argv[2], error);
    return 1;
}
