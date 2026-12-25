#include "ulib.h"

int main(int argc, char **argv) {
    static char buffer[4096];
    char source[64];
    char target[64];
    int in;
    int out;
    int count;

    if (argc != 3) {
        fprintf(STDERR, "usage: cp SOURCE TARGET\n");
        return 1;
    }
    if (!make_path(argv[1], source, sizeof(source)) ||
        !make_path(argv[2], target, sizeof(target))) {
        fprintf(STDERR, "cp: file name is too long\n");
        return 1;
    }
    /* Opening the target truncates it, which would destroy the source. */
    if (strcmp(source, target) == 0) {
        fprintf(STDERR, "cp: source and target are the same file\n");
        return 1;
    }
    in = open(source, O_RDONLY);
    if (in < 0) {
        report("cp", argv[1], in);
        return 1;
    }
    out = open(target, O_WRONLY | O_CREAT | O_TRUNC);
    if (out < 0) {
        report("cp", argv[2], out);
        return 1;
    }
    while ((count = read(in, buffer, sizeof(buffer))) > 0) {
        int error = write_all(out, buffer, (uint32_t)count);
        if (error < 0) {
            report("cp", argv[2], error);
            return 1;
        }
    }
    if (count < 0) {
        report("cp", argv[1], count);
        return 1;
    }
    return 0;
}
