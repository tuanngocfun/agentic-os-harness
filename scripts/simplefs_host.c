/*
 * Runs the kernel's own kernel/simplefs.c on the host against a disk in memory.
 *
 *   simplefs_host mount IMAGE...   print "ok" or "bad" for each image
 *   simplefs_host faults IMAGE     fail every write in turn and check the result
 */
#include "simplefs.h"
#include "vfs.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_DISK_SECTORS 5000u
#define NO_FAULT 0xFFFFFFFFu

static uint8_t disk[MAX_DISK_SECTORS * SECTOR_SIZE];
static uint8_t pristine[sizeof(disk)];
static uint32_t writes;
static uint32_t fail_at = NO_FAULT;
static int fail_forever;

static int disk_read(struct block_device *dev, uint32_t lba, void *buffer) {
    if (lba >= dev->sector_count) {
        return BLKDEV_EINVAL;
    }
    memcpy(buffer, disk + lba * SECTOR_SIZE, SECTOR_SIZE);
    return BLKDEV_SUCCESS;
}

static int disk_write(struct block_device *dev, uint32_t lba,
                      const void *buffer) {
    uint32_t number = writes++;

    if (lba >= dev->sector_count) {
        return BLKDEV_EINVAL;
    }
    if (number == fail_at || (fail_forever && number > fail_at)) {
        return BLKDEV_EIO;
    }
    memcpy(disk + lba * SECTOR_SIZE, buffer, SECTOR_SIZE);
    return BLKDEV_SUCCESS;
}

static struct block_device device = {
    .sector_size = SECTOR_SIZE,
    .read_sector = disk_read,
    .write_sector = disk_write,
};

static int load(const char *path) {
    FILE *file = fopen(path, "rb");
    size_t size;

    if (!file) {
        perror(path);
        return 0;
    }
    memset(disk, 0, sizeof(disk));
    size = fread(disk, 1, sizeof(disk), file);
    fclose(file);
    device.sector_count = (uint32_t)(size / SECTOR_SIZE);
    memcpy(pristine, disk, sizeof(disk));
    writes = 0;
    return 1;
}

static int mount_all(int count, char **paths) {
    for (int i = 0; i < count; i++) {
        int status;

        if (!load(paths[i])) {
            return 1;
        }
        status = simplefs_mount(&device);
        if (status != VFS_SUCCESS &&
            memcmp(disk, pristine, sizeof(disk)) != 0) {
            fprintf(stderr, "%s: rejected but modified\n", paths[i]);
            return 1;
        }
        puts(status == VFS_SUCCESS ? "ok" : "bad");
    }
    return 0;
}

static uint8_t old_data[3000];
static uint8_t new_data[6000];

static int op_truncate(void) {
    return simplefs_open("/old", VFS_O_CREAT | VFS_O_TRUNC, NULL);
}

static int op_create(void) {
    return simplefs_open("/fresh", VFS_O_CREAT, NULL);
}

static int op_grow(void) {
    return simplefs_write("/old", sizeof(old_data), new_data, sizeof(new_data));
}

static int op_grow_moving(void) {
    /* "/wall" sits right behind "/blocked", so growing it needs a new place. */
    return simplefs_write("/blocked", sizeof(old_data), new_data,
                          sizeof(new_data));
}

static int op_unlink(void) {
    return simplefs_unlink("/old");
}

static int holds_old_data(const char *path) {
    uint8_t buffer[sizeof(old_data)];

    return simplefs_read(path, 0, buffer, sizeof(buffer)) ==
               (int)sizeof(buffer) &&
           memcmp(buffer, old_data, sizeof(buffer)) == 0;
}

static void die(const char *name, uint32_t fault, const char *what) {
    fprintf(stderr, "%s, write %u failing%s: %s\n", name, fault,
            fail_forever ? " and all later ones" : "", what);
    exit(1);
}

static void require(int condition, const char *name, uint32_t fault,
                    const char *what) {
    if (!condition) {
        die(name, fault, what);
    }
}

/* Returns 0 once the operation finishes before reaching the failing write. */
static int try_fault(const char *name, int (*operation)(void), uint32_t fault,
                     const char *image) {
    static const char *const files[] = {"/old", "/blocked", "/wall"};
    struct simplefs_file_info info;
    uint32_t total;
    uint32_t free_live;
    uint32_t free_mounted;
    int failed;

    fail_at = NO_FAULT;
    if (!load(image) || simplefs_mount(&device) != VFS_SUCCESS) {
        die(name, fault, "cannot mount the test image");
    }
    for (int i = 0; i < 3; i++) {
        require(simplefs_open(files[i], VFS_O_CREAT, NULL) == VFS_SUCCESS &&
                    simplefs_write(files[i], 0, old_data, sizeof(old_data)) ==
                        (int)sizeof(old_data),
                name, fault, "setup");
    }
    /* Leave "/old" at the end, where it can grow in place. */
    require(simplefs_unlink("/old") == VFS_SUCCESS &&
                simplefs_open("/old", VFS_O_CREAT, NULL) == VFS_SUCCESS &&
                simplefs_open("/gap", VFS_O_CREAT, NULL) == VFS_SUCCESS &&
                simplefs_write("/gap", 0, new_data, sizeof(old_data)) > 0 &&
                simplefs_write("/old", 0, old_data, sizeof(old_data)) > 0,
            name, fault, "setup");

    writes = 0;
    fail_at = fault;
    failed = operation() < 0;
    if (writes <= fault) {
        require(!failed, name, fault, "failed without a fault");
        return 0;
    }
    fail_at = NO_FAULT;
    require(failed, name, fault, "lost write was reported as success");

    for (int i = 0; i < 3; i++) {
        require(holds_old_data(files[i]), name, fault, "file was damaged");
    }

    /* Reuse whatever is considered free; it must not belong to a file. */
    simplefs_usage(&total, &free_live);
    require(simplefs_open("/probe", VFS_O_CREAT, NULL) == VFS_SUCCESS &&
                simplefs_write("/probe", 0, new_data, sizeof(new_data)) ==
                    (int)sizeof(new_data),
            name, fault, "cannot write afterwards");
    for (int i = 0; i < 3; i++) {
        require(holds_old_data(files[i]), name, fault,
                "file was overwritten afterwards");
    }
    require(simplefs_unlink("/probe") == VFS_SUCCESS, name, fault, "unlink");

    /* What the kernel believes must agree with what is on the disk. */
    require(simplefs_mount(&device) == VFS_SUCCESS, name, fault,
            "disk no longer mounts");
    simplefs_usage(&total, &free_mounted);
    require(free_live == free_mounted, name, fault, "sectors were leaked");
    for (int i = 0; i < 3; i++) {
        require(simplefs_stat(files[i], &info) == VFS_SUCCESS &&
                    info.size == sizeof(old_data) && holds_old_data(files[i]),
                name, fault, "file changed after mounting again");
    }
    return 1;
}

static int run_faults(const char *image) {
    static const struct {
        const char *name;
        int (*run)(void);
    } operations[] = {
        {"truncate", op_truncate},       {"create", op_create},
        {"grow in place", op_grow},      {"grow by moving", op_grow_moving},
        {"unlink", op_unlink},
    };
    uint32_t cases = 0;

    for (size_t i = 0; i < sizeof(old_data); i++) {
        old_data[i] = (uint8_t)(i % 251);
    }
    memset(new_data, 0xEE, sizeof(new_data));
    for (size_t i = 0; i < sizeof(operations) / sizeof(operations[0]); i++) {
        for (fail_forever = 0; fail_forever < 2; fail_forever++) {
            uint32_t fault = 0;

            while (try_fault(operations[i].name, operations[i].run, fault,
                             image)) {
                fault++;
            }
            require(fault > 0, operations[i].name, 0, "wrote nothing");
            cases += fault;
        }
    }
    printf("[PASS] %u failed writes left files and free space intact\n", cases);
    return 0;
}

int main(int argc, char **argv) {
    if (argc >= 3 && strcmp(argv[1], "mount") == 0) {
        return mount_all(argc - 2, argv + 2);
    }
    if (argc == 3 && strcmp(argv[1], "faults") == 0) {
        return run_faults(argv[2]);
    }
    fprintf(stderr, "usage: simplefs_host mount IMAGE... | faults IMAGE\n");
    return 2;
}
