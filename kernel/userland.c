#include "userland.h"
#include "ata.h"
#include "console.h"
#include "partition.h"
#include "pipe.h"
#include "process.h"
#include "ramdisk.h"
#include "scheduler.h"
#include "serial.h"
#include "syscall.h"
#include "vfs.h"
#include <stddef.h>

#define INIT_PATH "/init"

static int persistent_root;

/*
 * A damaged filesystem is reported and left exactly as it was. Formatting it
 * here would destroy data that could still be recovered.
 */
static int mount_disk_root(void) {
    if (ata_init() == 0) {
        serial_puts("ATA_NO_DISK\n");
        return 0;
    }
    for (int i = 0; i < ATA_MAX_DRIVES; i++) {
        struct block_device *part = partition_open_simplefs(ata_get_device(i));

        if (!part) {
            continue;
        }
        if (vfs_init(part) == VFS_SUCCESS && vfs_mount() == VFS_SUCCESS) {
            serial_puts("ROOT_DISK_OK\n");
            return 1;
        }
        serial_puts("ROOT_DISK_DAMAGED\n");
    }
    return 0;
}

int root_mount(void) {
    persistent_root = mount_disk_root();
    if (persistent_root) {
        return 1;
    }
    serial_puts("ROOT_RAMDISK\n");
    return vfs_init(ramdisk_get_device()) == VFS_SUCCESS &&
           vfs_format() == VFS_SUCCESS && vfs_mount() == VFS_SUCCESS;
}

int root_is_persistent(void) {
    return persistent_root;
}

static __attribute__((noreturn)) void idle_loop(void) {
    while (1) {
        asm volatile("sti; hlt");
    }
}

void userland_start(void) {
    struct process *init;
    struct process *idle;

    asm volatile("cli");
    process_init();
    scheduler_init();
    pipe_init();

    init = process_spawn_kernel(INIT_PATH);
    if (!init) {
        serial_puts("USERLAND_UNAVAILABLE\n");
        asm volatile("sti");
        return;
    }
    init->is_protected = 1;

    idle = process_create_preemptive((uint32_t)idle_loop);
    if (!idle) {
        serial_puts("USERLAND_UNAVAILABLE\n");
        process_destroy(init);
        asm volatile("sti");
        return;
    }
    idle->is_protected = 1;
    process_set_name(idle, "idle");

    console_init();
    for (int fd = 0; fd < 3; fd++) {
        (void)process_fd_install_typed(init, PROCESS_FD_CONSOLE, 0, 0);
    }

    serial_puts("USERLAND_START\n");
    scheduler_set_idle(idle);
    scheduler_add(init);
    scheduler_set_preemption_enabled(1);

    /* The first timer tick switches to init; this stack is never used again. */
    while (1) {
        asm volatile("sti; hlt");
    }
}
