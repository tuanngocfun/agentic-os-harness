#include "ulib.h"

int main(int argc, char **argv) {
    /* The exec limit includes each terminating NUL. Replacing those bytes
     * with spaces and a newline lets a redirected line commit in one write. */
    char line[EXEC_MAX_VECTOR_BYTES];
    uint32_t used = 0;

    for (int i = 1; i < argc; i++) {
        size_t length = strlen(argv[i]);
        if (i > 1) {
            line[used++] = ' ';
        }
        memcpy(line + used, argv[i], length);
        used += length;
    }
    line[used++] = '\n';
    int error = write_all(STDOUT, line, used);
    if (error < 0) {
        if ((uint32_t)error != SYSCALL_EPIPE) {
            fprintf(STDERR, "write error: %s\n", error_text(error));
        }
        return 1;
    }
    return 0;
}
