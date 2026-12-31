#include "ulib.h"

int main(int argc, char **argv) {
    struct sys_dirent entry;
    int error;
    int details = argc == 2 && strcmp(argv[1], "-l") == 0;

    if (argc != 1 && !details) {
        fprintf(STDERR, "usage: ls [-l]\n");
        return 1;
    }
    if (details) {
        printf("  UID:GID  MODE    BYTES  NAME\n");
    }
    for (uint32_t i = 0; (error = readdir(i, &entry)) == 0; i++) {
        if (!entry.name[0]) {
            continue;
        }
        if (!details) {
            printf("%7u  %s\n", entry.size, entry.name);
            continue;
        }

        char path[SYS_NAME_MAX + 1];
        struct syscall_file_stat info;
        error = make_path(entry.name, path, sizeof(path)) ?
            stat(path, &info) : (int)SYSCALL_EINVAL;
        if (error < 0) {
            report("ls", entry.name, error);
            return 1;
        }
        uint32_t mode = FILE_MODE(info.flags);
        uint32_t gid = FILE_GID(info.flags);
        if (gid) {
            printf("%5u:%-2u", FILE_UID(info.flags), gid);
        } else {
            printf("%5u   ", FILE_UID(info.flags));
        }
        printf("   %u%u%u  %7u  %s\n",
               (mode >> 6) & 7, (mode >> 3) & 7, mode & 7, info.size, entry.name);
    }
    if ((uint32_t)error != SYSCALL_ENOENT) {
        report("ls", "directory", error);
        return 1;
    }
    return 0;
}
