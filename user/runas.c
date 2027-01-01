#include "ulib.h"

/* Split temporarily so parse_uint can check the whole field for overflow.
 * Keep the original argument intact for error messages. */
static int parse_field(char **rest, char separator, uint32_t *value) {
    char *field = *rest;
    char *end = strchr(field, separator);
    if (end) {
        *end = '\0';
    }
    int valid = parse_uint(field, value);
    if (end) {
        *end = separator;
    }
    *rest = end ? end + 1 : NULL;
    return valid;
}

static int parse_identity(char *text, uint32_t *uid, uint32_t *gid,
                          uint32_t *groups, uint32_t *count) {
    *gid = 0;
    *count = 0;
    if (!parse_field(&text, ':', uid) || *uid > FILE_UID_MAX) {
        return 0;
    }
    if (text && (!parse_field(&text, ',', gid) || *gid > FILE_GID_MAX)) {
        return 0;
    }
    uint64_t seen = 1ULL << *gid;
    while (text) {
        uint32_t group;
        if (!parse_field(&text, ',', &group) || !group || group > FILE_GID_MAX ||
            (seen & (1ULL << group))) {
            return 0;
        }
        seen |= 1ULL << group;
        groups[(*count)++] = group;
    }
    return 1;
}

int main(int argc, char **argv) {
    uint32_t uid;
    uint32_t gid;
    uint32_t groups[FILE_GID_MAX];
    uint32_t count;
    char path[64];
    int error;

    if (argc < 3 || !parse_identity(argv[1], &uid, &gid, groups, &count) ||
        !argv[2][0]) {
        fprintf(STDERR, "usage: runas UID[:GID[,GID...]] COMMAND [ARG...]\n");
        return 1;
    }
    if (!make_path(argv[2], path, sizeof(path))) {
        fprintf(STDERR, "runas: command name is too long\n");
        return 1;
    }

    /* Replace inherited memberships, including when no list was supplied.
     * Complete both group changes before giving up UID 0. */
    error = getgroups(0, NULL);
    if (error >= 0 && (error || count)) {
        error = setgroups(count, groups);
    }
    if (error >= 0) {
        error = getgid();
    }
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
