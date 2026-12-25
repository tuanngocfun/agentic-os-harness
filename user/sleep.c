#include "ulib.h"

int main(int argc, char **argv) {
    uint32_t seconds;
    int error;

    if (argc != 2 || !parse_uint(argv[1], &seconds) || seconds > 1000000u) {
        fprintf(STDERR, "usage: sleep SECONDS\n");
        return 1;
    }
    error = sleep_ms(seconds * 1000u);
    if (error < 0) {
        report("sleep", argv[1], error);
        return 1;
    }
    return 0;
}
