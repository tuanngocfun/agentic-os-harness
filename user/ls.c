#include "ulib.h"

int main(void) {
    struct sys_dirent entry;

    for (uint32_t i = 0; readdir(i, &entry) == 0; i++) {
        if (entry.name[0]) {
            printf("%7u  %s\n", entry.size, entry.name);
        }
    }
    return 0;
}
