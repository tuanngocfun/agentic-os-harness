#include "ulib.h"

int main(int argc, char **argv) {
    (void)argv;
    if (argc != 1) {
        fprintf(STDERR, "usage: id\n");
        return 1;
    }
    int uid = getuid();
    if (uid < 0) {
        report("id", "getuid", uid);
        return 1;
    }
    printf("uid=%d\n", uid);
    return 0;
}
