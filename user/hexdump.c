#include "ulib.h"

static void print_hex(uint32_t value, int digits) {
    for (int shift = (digits - 1) * 4; shift >= 0; shift -= 4) {
        printf("%c", "0123456789abcdef"[(value >> shift) & 0xF]);
    }
}

int main(int argc, char **argv) {
    unsigned char row[16];
    char path[64];
    uint32_t offset = 0;
    int fd;
    int count;

    if (argc != 2) {
        fprintf(STDERR, "usage: hexdump FILE\n");
        return 1;
    }
    fd = make_path(argv[1], path, sizeof(path)) ? open(path, O_RDONLY) :
                                                  (int)SYSCALL_ENOENT;
    if (fd < 0) {
        report("hexdump", argv[1], fd);
        return 1;
    }
    while ((count = read(fd, row, sizeof(row))) > 0) {
        print_hex(offset, 8);
        for (int i = 0; i < 16; i++) {
            printf(" ");
            if (i < count) {
                print_hex(row[i], 2);
            } else {
                printf("  ");
            }
        }
        printf("  ");
        for (int i = 0; i < count; i++) {
            printf("%c", row[i] >= 32 && row[i] < 127 ? row[i] : '.');
        }
        printf("\n");
        offset += (uint32_t)count;
    }
    if (count < 0) {
        report("hexdump", argv[1], count);
        return 1;
    }
    return 0;
}
