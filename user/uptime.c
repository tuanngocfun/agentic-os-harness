#include "ulib.h"

int main(void) {
    struct sys_sysinfo info;
    int error = sysinfo(&info);

    if (error < 0) {
        report("uptime", "sysinfo", error);
        return 1;
    }
    printf("up %u seconds, %u processes\n", info.uptime_ticks / 100,
           info.process_count);
    return 0;
}
