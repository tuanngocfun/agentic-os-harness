/* Lines, words, and bytes of a file or of standard input. */
#include "ulib.h"

int main(int argc, char **argv) {
    static char buffer[512];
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
    count = read(fd, buffer, sizeof(buffer));
    while (count > 0) {
        bytes += (uint32_t)count;
        /* Overlap the next file sector with counting this one. Standard
         * input may be a pipe or terminal and always uses ordinary read. */
        int ahead = argc > 1 && count == (int)sizeof(buffer);
        if (ahead) {
            int status = aio_read_start(fd, bytes, sizeof(buffer));
            if (status < 0) {
                count = status;
                break;
            }
        }
        for (int i = 0; i < count; i++) {
            char c = buffer[i];
            int space = c == ' ' || c == '\t' || c == '\n';

            lines += c == '\n';
            words += !space && !in_word;
            in_word = !space;
        }
        if (ahead) {
            while ((uint32_t)(count = aio_read_result(buffer, sizeof(buffer))) ==
                   SYSCALL_EAGAIN) {
                (void)yield();
            }
        } else {
            count = argc > 1 ? 0 : read(fd, buffer, sizeof(buffer));
        }
    }
    if (count < 0) {
        report("wc", argc > 1 ? argv[1] : "input", count);
        return 1;
    }
    printf("%u %u %u\n", lines, words, bytes);
    return 0;
}
