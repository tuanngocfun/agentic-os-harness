#include "ulib.h"

int main(void) {
    struct sys_dirent entry;
    int error;

    for (uint32_t i = 0; (error = readdir(i, &entry)) == 0; i++) {
        if (entry.name[0]) {
            printf("%7u  %s\n", entry.size, entry.name);
        }
    }
    if ((uint32_t)error != SYSCALL_ENOENT) {
        report("ls", "directory", error);
        return 1;
    }
    return 0;
}
