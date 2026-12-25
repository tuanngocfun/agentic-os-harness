#include "ulib.h"

int main(void) {
    struct sys_sysinfo info;
    int error = sysinfo(&info);

    if (error < 0) {
        report("free", "sysinfo", error);
        return 1;
    }
    printf("Memory: %u KB free of %u KB\n", info.free_frames * 4,
           info.total_frames * 4);
    printf("Disk:   %u KB free of %u KB (%s)\n", info.disk_free_sectors / 2,
           info.disk_sectors / 2,
           info.persistent ? "persistent" : "ramdisk, lost at power off");
    return 0;
}
