#include "ulib.h"

int main(int argc, char **argv) {
    char source[64];
    char target[64];
    int error;

    if (argc != 3) {
        fprintf(STDERR, "usage: cp SOURCE TARGET\n");
        return 1;
    }
    if (!make_path(argv[1], source, sizeof(source)) ||
        !make_path(argv[2], target, sizeof(target))) {
        fprintf(STDERR, "cp: file name is too long\n");
        return 1;
    }
    if (strcmp(source, target) == 0) {
        fprintf(STDERR, "cp: source and target are the same file\n");
        return 1;
    }
    error = copyfile(source, target);
    if (error < 0) {
        fprintf(STDERR, "cp: %s to %s: %s\n", argv[1], argv[2],
                error_text(error));
        return 1;
    }
    return 0;
}
