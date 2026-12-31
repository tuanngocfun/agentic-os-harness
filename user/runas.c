#include "ulib.h"

/* Without a group, even a grouped root shell starts the command with GID 0. */
static int parse_identity(char *text, uint32_t *uid, uint32_t *gid) {
    char *separator = strchr(text, ':');

    *gid = 0;
    if (separator) {
        if (!parse_uint(separator + 1, gid) || *gid > FILE_GID_MAX) {
            return 0;
        }
        *separator = '\0';
    }
    int valid = parse_uint(text, uid) && *uid <= FILE_UID_MAX;
    if (separator) {
        *separator = ':';
    }
    return valid;
}

int main(int argc, char **argv) {
    uint32_t uid;
    uint32_t gid;
    char path[64];
    int error;

    if (argc < 3 || !parse_identity(argv[1], &uid, &gid) || !argv[2][0]) {
        fprintf(STDERR, "usage: runas UID[:GID] COMMAND [ARG...]\n");
        return 1;
    }
    if (!make_path(argv[2], path, sizeof(path))) {
        fprintf(STDERR, "runas: command name is too long\n");
        return 1;
    }

    /* Set the group before dropping UID 0. Never exec on a partial change. */
    error = getgid();
    if (error >= 0 && (uint32_t)error != gid) {
        error = setgid(gid);
    }
    if (error >= 0) {
        error = setuid(uid);
    }
    if (error < 0) {
        report("runas", argv[1], error);
        return 1;
    }
    error = exec(path, argv + 2);
    report("runas", argv[2], error);
    return 1;
}
