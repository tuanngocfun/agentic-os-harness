#include "ulib.h"

/* What was copied so far must not pass for the whole file. */
static int give_up(const char *name, int error, int out, const char *target) {
    report("cp", name, error);
    (void)close(out);
    error = unlink(target);
    if (error < 0) {
        report("cp", target, error);
    }
    return 1;
}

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
    /* Read first: a source that cannot be read must not cost the target. */
    count = read(in, buffer, sizeof(buffer));
    if (count < 0) {
        report("cp", argv[1], count);
        return 1;
    }
    out = open(target, O_WRONLY | O_CREAT | O_TRUNC);
    if (out < 0) {
        report("cp", argv[2], out);
        return 1;
    }
    while (count > 0) {
        int error = write_all(out, buffer, (uint32_t)count);
        if (error < 0) {
            return give_up(argv[2], error, out, target);
        }
        count = read(in, buffer, sizeof(buffer));
    }
    if (count < 0) {
        return give_up(argv[1], count, out, target);
    }
    return 0;
}
