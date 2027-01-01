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
    uint32_t groups[FILE_GID_MAX];
    int count = getgroups(FILE_GID_MAX, groups);
    if (count < 0) {
        report("id", "getgroups", count);
        return 1;
    }
    /* Each GID has at most two digits. Batch the list so redirection does
     * not force a separate disk flush for every group. */
    char list[3 * FILE_GID_MAX];
    char *end = list;
    for (int i = 0; i < count; i++) {
        if (i) {
            *end++ = ',';
        }
        if (groups[i] >= 10) {
            *end++ = '0' + groups[i] / 10;
        }
        *end++ = '0' + groups[i] % 10;
    }
    *end = '\0';
    const char *label = count ? " groups=" : "";
    if (gid) {
        printf("uid=%d gid=%d%s%s\n", uid, gid, label, list);
    } else {
        printf("uid=%d%s%s\n", uid, label, list);
    }
    return 0;
}
