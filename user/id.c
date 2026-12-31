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
    int gid = getgid();
    if (gid < 0) {
        report("id", "getgid", gid);
        return 1;
    }
    if (gid) {
        printf("uid=%d gid=%d\n", uid, gid);
    } else {
        printf("uid=%d\n", uid);
    }
    return 0;
}
