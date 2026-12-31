#include "ulib.h"

/* Three octal digits, with an optional leading zero. */
static int parse_mode(const char *text, uint32_t *mode) {
    if (text[0] == '0' && strlen(text) == 4) {
        text++;
    }
    *mode = 0;
    for (int i = 0; i < 3; i++) {
        if (text[i] < '0' || text[i] > '7') {
            return 0;
        }
        *mode = *mode * 8 + (uint32_t)(text[i] - '0');
    }
    return text[3] == '\0';
}

int main(int argc, char **argv) {
    uint32_t mode;
    char path[64];
    int error;

    if (argc != 3 || !parse_mode(argv[1], &mode)) {
        fprintf(STDERR, "usage: chmod MODE FILE (three octal digits)\n");
        return 1;
    }
    if (!make_path(argv[2], path, sizeof(path))) {
        fprintf(STDERR, "chmod: file name is too long\n");
        return 1;
    }
    error = chmod(path, mode);
    if (error < 0) {
        report("chmod", argv[2], error);
        return 1;
    }
    return 0;
}
