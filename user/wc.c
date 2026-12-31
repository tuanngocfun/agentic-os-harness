/* Lines, words, and bytes of a file or of standard input. */
#include "ulib.h"

int main(int argc, char **argv) {
    /* Batch four file sectors per lookup. Keep streams at 512 bytes. */
    char buffer[2048];
    uint32_t lines = 0;
    uint32_t words = 0;
    uint32_t bytes = 0;
    int in_word = 0;
    int fd = STDIN;
    int count;

    if (argc > 2) {
        fprintf(STDERR, "usage: wc [FILE]\n");
        return 1;
    }
    if (argc > 1) {
        char path[64];

        fd = make_path(argv[1], path, sizeof(path)) ? open(path, O_RDONLY) :
                                                      (int)SYSCALL_ENOENT;
        if (fd < 0) {
            report("wc", argv[1], fd);
            return 1;
        }
    }
    while ((count = read(fd, buffer, argc > 1 ? sizeof(buffer) : 512)) > 0) {
        bytes += (uint32_t)count;
        for (int i = 0; i < count; i++) {
            char c = buffer[i];
            int space = c == ' ' || c == '\t' || c == '\n';

            lines += c == '\n';
            words += !space && !in_word;
            in_word = !space;
        }
    }
    if (count < 0) {
        report("wc", argc > 1 ? argv[1] : "input", count);
        return 1;
    }
    printf("%u %u %u\n", lines, words, bytes);
    return 0;
}
