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
static uint32_t unreadable = NO_FAULT;
enum dir_fault { DIR_OK, DIR_STORED, DIR_UNREADABLE };
static enum dir_fault directory_fault;

static int disk_read(struct block_device *dev, uint32_t lba, void *buffer) {
    if (lba >= dev->sector_count) {
        return BLKDEV_EINVAL;
    }
    if (lba == unreadable) {
        return BLKDEV_EIO;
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
    if (lba == SIMPLEFS_DIR_START && directory_fault != DIR_OK) {
        if (directory_fault == DIR_STORED) {
            memcpy(disk + lba * SECTOR_SIZE, buffer, SECTOR_SIZE);
        } else {
            unreadable = lba;
        }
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

static int op_copy_new(void) {
    return simplefs_copyfile("/gap", "/fresh");
}

static int op_copy_replace(void) {
    return simplefs_copyfile("/gap", "/old");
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

/* Starts and ends inside a sector and replaces three whole ones between. */
#define OVERWRITE_START 300u
#define OVERWRITE_SIZE 2000u
/* Starts inside the old data and ends well past it. */
#define ACROSS_START 1100u

static int op_overwrite(void) {
    return simplefs_write("/old", OVERWRITE_START, new_data, OVERWRITE_SIZE);
}

static int op_overwrite_grow(void) {
    return simplefs_write("/old", ACROSS_START, new_data, sizeof(new_data));
}

static int op_overwrite_moving(void) {
    return simplefs_write("/blocked", ACROSS_START, new_data,
                          sizeof(new_data));
}

struct operation {
    const char *name;
    int (*run)(void);
    /* Bytes of "/old" that a failure may leave replaced, sector by sector. */
    uint32_t start;
    uint32_t end;
};

static const char *const files[] = {"/old", "/blocked", "/wall"};

/*
 * Each file has its old size and contents, except that every sector's share of
 * the range being replaced may be wholly new instead.
 */
static int file_is_intact(const char *path, const struct operation *op) {
    uint8_t buffer[sizeof(old_data) + 1];
    uint32_t start = strcmp(path, "/old") == 0 ? op->start : 0;
    uint32_t end = strcmp(path, "/old") == 0 ? op->end : 0;
    uint32_t next;

    if (simplefs_read(path, 0, buffer, sizeof(buffer)) !=
            (int)sizeof(old_data) ||
        memcmp(buffer, old_data, start) != 0 ||
        memcmp(buffer + end, old_data + end, sizeof(old_data) - end) != 0) {
        return 0;
    }
    for (; start < end; start = next) {
        next = (start / SECTOR_SIZE + 1) * SECTOR_SIZE;
        if (next > end) {
            next = end;
        }
        if (memcmp(buffer + start, old_data + start, next - start) != 0 &&
            memcmp(buffer + start, new_data, next - start) != 0) {
            return 0;
        }
    }
    return 1;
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
static int try_fault(const struct operation *op, uint32_t fault,
                     const char *image) {
    const char *name = op->name;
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
    failed = op->run() < 0;
    if (writes <= fault) {
        require(!failed, name, fault, "failed without a fault");
        return 0;
    }
    require(failed, name, fault, "lost write was reported as success");
    if (fail_forever) {
        require(op->run() < 0, name, fault, "second try did not fail");
    }
    fail_at = NO_FAULT;

    for (int i = 0; i < 3; i++) {
        require(file_is_intact(files[i], op), name, fault, "file was damaged");
    }

    require(simplefs_stat("/fresh", &info) == VFS_ENOENT, name, fault,
            "failed operation created a file");
    /* Reuse whatever is considered free; it must not belong to a file. */
    simplefs_usage(&total, &free_live);
    require(simplefs_open("/probe", VFS_O_CREAT, NULL) == VFS_SUCCESS &&
                simplefs_write("/probe", 0, new_data, sizeof(new_data)) ==
                    (int)sizeof(new_data),
            name, fault, "cannot write afterwards");
    for (int i = 0; i < 3; i++) {
        require(file_is_intact(files[i], op), name, fault,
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
                    info.size == sizeof(old_data) &&
                    file_is_intact(files[i], op),
                name, fault, "file changed after mounting again");
    }
    require(op->run() >= 0, name, fault, "cannot be repeated afterwards");
    return 1;
}

static void check_copy(const char *image) {
    const char *name = "copy";
    struct simplefs_file_info src;
    struct simplefs_file_info dst;
    uint32_t total;
    uint32_t before;
    uint32_t after;
    uint8_t data[1501];
    uint8_t original[100];
    uint8_t copied[1501];

    fail_at = NO_FAULT;
    require(load(image) && simplefs_mount(&device) == VFS_SUCCESS &&
            simplefs_stat("/b", &src) == VFS_SUCCESS &&
            simplefs_stat("/a", &dst) == VFS_SUCCESS &&
            simplefs_read("/b", 0, data, sizeof(data)) == 1500 &&
            simplefs_read("/a", 0, original, sizeof(original)) == 100,
            name, 0, "setup");
    simplefs_usage(&total, &before);

    /* Stop midway through reading the source, after the first data write. */
    unreadable = src.start_sector + 1;
    require(simplefs_copyfile("/b", "/a") == VFS_EIO,
            name, 0, "lost read reported as success");
    unreadable = NO_FAULT;
    simplefs_usage(&total, &after);
    require(before == after &&
            simplefs_read("/a", 0, copied, sizeof(copied)) == 100 &&
            memcmp(copied, original, sizeof(original)) == 0,
            name, 0, "mid-copy read error damaged target or leaked space");

    /* Overwriting an existing file should not need a second directory slot. */
    for (int i = 0; i < SIMPLEFS_MAX_FILES - 4; i++) {
        char path[16];
        snprintf(path, sizeof(path), "/file%d", i);
        require(simplefs_open(path, VFS_O_CREAT, NULL) == VFS_SUCCESS,
                name, 0, "fill directory");
    }
    require(simplefs_copyfile("/b", "/new") == VFS_ENOSPC &&
            simplefs_copyfile("/b", "/a") == VFS_SUCCESS,
            name, 0, "copy with full directory");
    simplefs_usage(&total, &after);
    require(after == before + dst.allocated_sectors - src.allocated_sectors &&
            simplefs_mount(&device) == VFS_SUCCESS &&
            simplefs_read("/a", 0, copied, sizeof(copied)) == 1500 &&
            memcmp(copied, data, 1500) == 0,
            name, 0, "overwritten file or space accounting incorrect");
    puts("[PASS] copy handles mid-file read errors and a full directory");
}

/* An error need not mean that the disk kept the old directory. */
static void check_directory_error(const char *image, enum dir_fault fault) {
    const char *name = "uncertain directory update";
    struct simplefs_file_info info;

    require(load(image) && simplefs_mount(&device) == VFS_SUCCESS,
            name, 0, "setup");
    directory_fault = fault;
    require(simplefs_copyfile("/b", "/a") == VFS_EIO,
            name, 0, "lost error");
    directory_fault = DIR_OK;
    unreadable = NO_FAULT;
    require(simplefs_open("/probe", VFS_O_CREAT, NULL) == VFS_EIO &&
            simplefs_write("/c", 0, new_data, sizeof(new_data)) == VFS_EIO,
            name, 0, "stale allocation map still usable");
    require(simplefs_mount(&device) == VFS_SUCCESS &&
            simplefs_stat("/a", &info) == VFS_SUCCESS &&
            info.size == (fault == DIR_STORED ? 1500u : 100u) &&
            simplefs_copyfile("/b", "/probe") == VFS_SUCCESS &&
            simplefs_mount(&device) == VFS_SUCCESS,
            name, 0, "remount did not recover a consistent disk");
}

static int file_mode_is(const char *path, uint32_t uid, uint32_t gid,
                        uint32_t mode) {
    struct simplefs_file_info info;

    return simplefs_stat(path, &info) == VFS_SUCCESS &&
           FILE_UID(info.flags) == uid && FILE_GID(info.flags) == gid &&
           FILE_MODE(info.flags) == mode;
}

static int check_access(uint32_t uid, uint32_t gid, uint32_t rights) {
    return simplefs_open_as("/owned", VFS_O_RDONLY, uid, gid, NULL) ==
               ((rights & 4) ? VFS_SUCCESS : VFS_EPERM) &&
           simplefs_open_as("/owned", VFS_O_WRONLY, uid, gid, NULL) ==
               ((rights & 2) ? VFS_SUCCESS : VFS_EPERM) &&
           simplefs_open_as("/owned", VFS_O_RDWR, uid, gid, NULL) ==
               ((rights & 6) == 6 ? VFS_SUCCESS : VFS_EPERM) &&
           simplefs_check_exec("/owned", uid, gid) ==
               ((rights & 1) ? VFS_SUCCESS : VFS_EPERM);
}

static void check_modes(const char *image) {
    const char *name = "file permissions";
    const uint32_t owner = FILE_UID_MAX;
    const uint32_t group = FILE_GID_MAX;
    const uint32_t other = 17;
    const uint32_t create = VFS_O_CREAT | VFS_O_WRONLY;
    uint32_t before;

    fail_at = NO_FAULT;
    fail_forever = 0;
    require(load(image) && simplefs_mount(&device) == VFS_SUCCESS &&
            file_mode_is("/a", 0, 0, 0755) &&
            simplefs_check_exec("/a", other, group) == VFS_SUCCESS &&
            simplefs_open_as("/a", VFS_O_WRONLY, other, 0, NULL) == VFS_EPERM,
            name, 0, "legacy file defaults");
    /* Old tagged files have no GID. Two zeroes never confer group rights. */
    require(simplefs_open_as("/oldmode", create, owner, 0, NULL) == VFS_SUCCESS &&
            simplefs_chmod("/oldmode", 0670, owner) == VFS_SUCCESS &&
            simplefs_mount(&device) == VFS_SUCCESS &&
            file_mode_is("/oldmode", owner, 0, 0670) &&
            simplefs_open_as("/oldmode", VFS_O_RDONLY, other, 0, NULL) == VFS_EPERM &&
            simplefs_check_exec("/oldmode", other, 0) == VFS_EPERM &&
            simplefs_unlink("/oldmode") == VFS_SUCCESS,
            name, 0, "group zero granted access");
    require(simplefs_open_as("/owned", create, owner, group, NULL) == VFS_SUCCESS &&
            file_mode_is("/owned", owner, group, 0644) &&
            simplefs_write("/owned", 0, "old", 3) == 3,
            name, 0, "creator or default mode");
    /* Include conflicting classes to check precedence, not only grants. */
    for (uint32_t mode = 0; mode <= 0777; mode++) {
        require(simplefs_chmod("/owned", mode, owner) == VFS_SUCCESS &&
                file_mode_is("/owned", owner, group, mode) &&
                check_access(owner, group, mode >> 6) &&
                check_access(owner, 0, mode >> 6) &&
                check_access(other, group, (mode >> 3) & 7) &&
                check_access(other, 1, mode & 7) &&
                check_access(other, 0, mode & 7) && check_access(0, group, 7),
                name, mode, "unexpected access rights");
    }
    require(simplefs_chmod("/owned", 0600, 0) == VFS_SUCCESS,
            name, 0, "root chmod");
    before = writes;
    require(simplefs_open_as("/bad", create, owner + 1, 0, NULL) == VFS_EINVAL &&
            simplefs_open_as("/bad", create, owner, group + 1, NULL) == VFS_EINVAL &&
            simplefs_check_exec("/owned", owner, group + 1) == VFS_EINVAL &&
            simplefs_copyfile_as("/a", "/new", owner, group + 1) == VFS_EINVAL &&
            simplefs_chmod("/owned", 01000, owner) == VFS_EINVAL &&
            simplefs_chmod("/owned", 0777, other) == VFS_EPERM &&
            simplefs_unlink_as("/owned", other) == VFS_EPERM &&
            simplefs_open_as("/owned", create | VFS_O_TRUNC, other, group, NULL) ==
                VFS_EPERM &&
            simplefs_copyfile_as("/owned", "/new", other, group) == VFS_EPERM &&
            simplefs_copyfile_as("/a", "/owned", other, group) == VFS_EPERM &&
            writes == before,
            name, 0, "refused operation changed the disk");

    fail_at = writes;
    require(simplefs_chmod("/owned", 0777, owner) == VFS_EIO,
            name, fail_at, "failed chmod looked successful");
    fail_at = NO_FAULT;
    require(simplefs_mount(&device) == VFS_SUCCESS &&
            file_mode_is("/owned", owner, group, 0600) &&
            check_access(other, group, 0),
            name, 0, "failed chmod changed permissions on remount");

    require(simplefs_copyfile_as("/a", "/copy", other, 1) == VFS_SUCCESS &&
            simplefs_chmod("/owned", 0602, owner) == VFS_SUCCESS &&
            simplefs_copyfile_as("/copy", "/owned", other, 1) == VFS_SUCCESS &&
            simplefs_mount(&device) == VFS_SUCCESS &&
            file_mode_is("/copy", other, 1, 0644) &&
            file_mode_is("/owned", owner, group, 0602),
            name, 0, "copy ownership or mode after remount");
    require(simplefs_unlink_as("/owned", owner) == VFS_SUCCESS &&
            simplefs_unlink("/copy") == VFS_SUCCESS,
            name, 0, "owner or root cannot unlink");
    puts("[PASS] all 512 modes for owner, group, other and root, legacy files and failed chmod");
}

static int run_faults(const char *image) {
    static const struct operation operations[] = {
        {"truncate", op_truncate, 0, 0},
        {"create", op_create, 0, 0},
        {"copy to new file", op_copy_new, 0, 0},
        {"replace by copying", op_copy_replace, 0, 0},
        {"grow in place", op_grow, 0, 0},
        {"grow by moving", op_grow_moving, 0, 0},
        {"unlink", op_unlink, 0, 0},
        {"overwrite", op_overwrite, OVERWRITE_START,
         OVERWRITE_START + OVERWRITE_SIZE},
        {"overwrite and grow", op_overwrite_grow, ACROSS_START,
         sizeof(old_data)},
        {"overwrite and move", op_overwrite_moving, 0, 0},
    };
    uint32_t cases = 0;

    for (size_t i = 0; i < sizeof(old_data); i++) {
        old_data[i] = (uint8_t)(i % 251);
    }
    memset(new_data, 0xEE, sizeof(new_data));
    for (size_t i = 0; i < sizeof(operations) / sizeof(operations[0]); i++) {
        for (fail_forever = 0; fail_forever < 2; fail_forever++) {
            uint32_t fault = 0;

            while (try_fault(&operations[i], fault, image)) {
                fault++;
            }
            require(fault > 0, operations[i].name, 0, "wrote nothing");
            cases += fault;
        }
    }
    printf("[PASS] %u failed writes left files and free space intact\n", cases);
    check_modes(image);
    check_copy(image);
    check_directory_error(image, DIR_STORED);
    check_directory_error(image, DIR_UNREADABLE);
    puts("[PASS] uncertain directory writes block further use until remount");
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
