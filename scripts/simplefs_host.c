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

#define MAX_DISK_SECTORS (SIMPLEFS_MAX_SECTORS + 1)
#define NO_FAULT 0xFFFFFFFFu

static uint8_t disk[MAX_DISK_SECTORS * SECTOR_SIZE];
static uint8_t pristine[sizeof(disk)];
static uint32_t reads;
static uint32_t writes;
static uint32_t flushes;
static uint32_t fail_flush = NO_FAULT;
/* During write-back tests, pristine holds only acknowledged flushes. */
static int write_back;

/* Record atomic sector commands for the bounded power-cut model below. */
static struct {
    uint32_t lba;
    uint8_t data[SECTOR_SIZE];
} events[32];
static uint32_t event_count;
static int recording;

static void record(uint32_t lba, const void *data) {
    if (recording) {
        if (event_count >= sizeof(events) / sizeof(events[0])) {
            abort();
        }
        events[event_count].lba = lba;
        if (data) {
            memcpy(events[event_count].data, data, SECTOR_SIZE);
        }
        event_count++;
    }
}

static int disk_flush(struct block_device *dev) {
    if (flushes++ == fail_flush) {
        return BLKDEV_EIO;
    }
    if (write_back) {
        memcpy(pristine, disk, dev->sector_count * SECTOR_SIZE);
    }
    record(NO_FAULT, NULL);
    return BLKDEV_SUCCESS;
}

static uint32_t fail_at = NO_FAULT;
static int fail_forever;
static uint32_t unreadable = NO_FAULT;
enum dir_fault { DIR_OK, DIR_STORED, DIR_UNREADABLE };
static enum dir_fault directory_fault;

static int disk_read(struct block_device *dev, uint32_t lba, void *buffer) {
    if (lba >= dev->sector_count) {
        return BLKDEV_EINVAL;
    }
    reads++;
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
    record(lba, buffer);
    memcpy(disk + lba * SECTOR_SIZE, buffer, SECTOR_SIZE);
    return BLKDEV_SUCCESS;
}

static struct block_device device = {
    .type = BLKDEV_TYPE_ATA,
    .sector_size = SECTOR_SIZE,
    .read_sector = disk_read,
    .write_sector = disk_write,
    .flush = disk_flush,
};

static int load(const char *path) {
    FILE *file = fopen(path, "rb");
    size_t size;

    if (!file) {
        perror(path);
        return 0;
    }
    size = fread(disk, 1, sizeof(disk), file);
    fclose(file);
    device.sector_count = (uint32_t)(size / SECTOR_SIZE);
    memcpy(pristine, disk, size);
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
        if (writes != 0 || memcmp(disk, pristine, device.sector_count * SECTOR_SIZE)) {
            fprintf(stderr, "%s: mount wrote to the disk\n", paths[i]);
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
};

static const char *const files[] = {"/old", "/blocked", "/wall"};

static int file_is_intact(const char *path) {
    uint8_t buffer[sizeof(old_data) + 1];

    return simplefs_read(path, 0, buffer, sizeof(buffer)) == (int)sizeof(old_data) &&
           memcmp(buffer, old_data, sizeof(old_data)) == 0;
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
        require(file_is_intact(files[i]), name, fault, "file was damaged");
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
        require(file_is_intact(files[i]), name, fault,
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
                    file_is_intact(files[i]),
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
    for (int i = 0; i < SIMPLEFS_V1_MAX_FILES - 4; i++) {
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

static struct file_identity identity(uint32_t uid, uint32_t gid) {
    return (struct file_identity){uid, gid, 0};
}

static int check_access(struct file_identity who, uint32_t rights) {
    return simplefs_open_as("/owned", VFS_O_RDONLY, who, NULL) ==
               ((rights & 4) ? VFS_SUCCESS : VFS_EPERM) &&
           simplefs_open_as("/owned", VFS_O_WRONLY, who, NULL) ==
               ((rights & 2) ? VFS_SUCCESS : VFS_EPERM) &&
           simplefs_open_as("/owned", VFS_O_RDWR, who, NULL) ==
               ((rights & 6) == 6 ? VFS_SUCCESS : VFS_EPERM) &&
           simplefs_check_exec("/owned", who) ==
               ((rights & 1) ? VFS_SUCCESS : VFS_EPERM);
}

static void check_modes(const char *image) {
    const char *name = "file permissions";
    const uint32_t owner = FILE_UID_MAX;
    const uint32_t group = FILE_GID_MAX;
    const uint32_t other = 17;
    const uint32_t create = VFS_O_CREAT | VFS_O_WRONLY;
    const uint64_t groups = (1ULL << 1) | (1ULL << 31) | (1ULL << 32) | (1ULL << 63);
    const struct file_identity member = {other, 2, groups};
    const struct file_identity nonmember = {other, 2, 1ULL << 31};
    const struct file_identity owner_member = {owner, 2, groups};
    uint32_t before;

    fail_at = NO_FAULT;
    fail_forever = 0;
    require(load(image) && simplefs_mount(&device) == VFS_SUCCESS &&
            file_mode_is("/a", 0, 0, 0755) &&
            simplefs_check_exec("/a", identity(other, group)) == VFS_SUCCESS &&
            simplefs_open_as("/a", VFS_O_WRONLY, identity(other, 0), NULL) == VFS_EPERM,
            name, 0, "legacy file defaults");
    /* Old tagged files have no GID. Two zeroes never confer group rights. */
    require(simplefs_open_as("/oldmode", create, identity(owner, 0), NULL) == VFS_SUCCESS &&
            simplefs_chmod("/oldmode", 0670, owner) == VFS_SUCCESS &&
            simplefs_mount(&device) == VFS_SUCCESS &&
            file_mode_is("/oldmode", owner, 0, 0670) &&
            simplefs_open_as("/oldmode", VFS_O_RDONLY, identity(other, 0), NULL) == VFS_EPERM &&
            simplefs_check_exec("/oldmode", identity(other, 0)) == VFS_EPERM &&
            simplefs_open_as("/oldmode", VFS_O_RDONLY, member, NULL) == VFS_EPERM &&
            simplefs_unlink("/oldmode") == VFS_SUCCESS,
            name, 0, "group zero granted access");
    require(simplefs_open_as("/owned", create, identity(owner, group), NULL) == VFS_SUCCESS &&
            file_mode_is("/owned", owner, group, 0644) &&
            simplefs_write("/owned", 0, "old", 3) == 3,
            name, 0, "creator or default mode");
    /* Include conflicting classes to check precedence, not only grants. */
    for (uint32_t mode = 0; mode <= 0777; mode++) {
        require(simplefs_chmod("/owned", mode, owner) == VFS_SUCCESS &&
                file_mode_is("/owned", owner, group, mode) &&
                check_access(identity(owner, group), mode >> 6) &&
                check_access(identity(owner, 0), mode >> 6) &&
                check_access(identity(other, group), (mode >> 3) & 7) &&
                check_access(member, (mode >> 3) & 7) &&
                check_access(nonmember, mode & 7) &&
                check_access(owner_member, mode >> 6) &&
                check_access(identity(other, 1), mode & 7) &&
                check_access(identity(other, 0), mode & 7) &&
                check_access(identity(0, group), 7),
                name, mode, "unexpected access rights");
    }
    /* The destination needs a different group than the source. */
    require(simplefs_open_as("/target", create, identity(owner, 1), NULL) == VFS_SUCCESS &&
            simplefs_chmod("/target", 0020, owner) == VFS_SUCCESS &&
            simplefs_chmod("/owned", 0040, owner) == VFS_SUCCESS &&
            simplefs_copyfile_as("/owned", "/target", member) == VFS_SUCCESS &&
            file_mode_is("/target", owner, 1, 0020) &&
            simplefs_copyfile_as("/owned", "/new", member) == VFS_SUCCESS &&
            file_mode_is("/new", other, 2, 0644) &&
            simplefs_unlink("/new") == VFS_SUCCESS,
            name, 0, "supplementary copy rights and destination IDs");
    before = writes;
    require(simplefs_copyfile_as("/owned", "/target", identity(other, 1)) == VFS_EPERM &&
            simplefs_copyfile_as("/owned", "/target", identity(other, group)) == VFS_EPERM &&
            simplefs_open_as("/owned", create | VFS_O_TRUNC, member, NULL) == VFS_EPERM &&
            writes == before, name, 0, "copy or truncate ignored a missing permission");
    require(simplefs_unlink("/target") == VFS_SUCCESS &&
            simplefs_chmod("/owned", 0600, 0) == VFS_SUCCESS,
            name, 0, "root chmod");
    before = writes;
    require(simplefs_open_as("/bad", create, identity(owner + 1, 0), NULL) == VFS_EINVAL &&
            simplefs_open_as("/bad", create, identity(owner, group + 1), NULL) == VFS_EINVAL &&
            simplefs_check_exec("/owned", identity(owner, group + 1)) == VFS_EINVAL &&
            simplefs_copyfile_as("/a", "/new", identity(owner, group + 1)) == VFS_EINVAL &&
            simplefs_chmod("/owned", 01000, owner) == VFS_EINVAL &&
            simplefs_chmod("/owned", 0777, other) == VFS_EPERM &&
            simplefs_unlink_as("/owned", other) == VFS_EPERM &&
            simplefs_open_as("/owned", create | VFS_O_TRUNC, identity(other, group), NULL) ==
                VFS_EPERM &&
            simplefs_copyfile_as("/owned", "/new", identity(other, group)) == VFS_EPERM &&
            simplefs_copyfile_as("/a", "/owned", identity(other, group)) == VFS_EPERM &&
            writes == before,
            name, 0, "refused operation changed the disk");

    fail_at = writes;
    require(simplefs_chmod("/owned", 0777, owner) == VFS_EIO,
            name, fail_at, "failed chmod looked successful");
    fail_at = NO_FAULT;
    require(simplefs_mount(&device) == VFS_SUCCESS &&
            file_mode_is("/owned", owner, group, 0600) &&
            check_access(identity(other, group), 0),
            name, 0, "failed chmod changed permissions on remount");

    require(simplefs_copyfile_as("/a", "/copy", identity(other, 1)) == VFS_SUCCESS &&
            simplefs_chmod("/owned", 0602, owner) == VFS_SUCCESS &&
            simplefs_copyfile_as("/copy", "/owned", identity(other, 1)) == VFS_SUCCESS &&
            simplefs_mount(&device) == VFS_SUCCESS &&
            file_mode_is("/copy", other, 1, 0644) &&
            file_mode_is("/owned", owner, group, 0602),
            name, 0, "copy ownership or mode after remount");
    require(simplefs_unlink_as("/owned", owner) == VFS_SUCCESS &&
            simplefs_unlink("/copy") == VFS_SUCCESS,
            name, 0, "owner or root cannot unlink");
    puts("[PASS] all 512 modes for owner, primary and supplementary groups, "
         "other and root, legacy files and failed chmod");
}

/* Set up two durable files with free sectors after /old. */
static void prepare_disk(uint32_t available) {
    device.sector_count = SIMPLEFS_V1_DATA_START + 2 + 6 + available;
    memset(disk, 0xAC, device.sector_count * SECTOR_SIZE);
    require(simplefs_format(&device) == VFS_SUCCESS &&
            simplefs_open("/gap", VFS_O_CREAT, NULL) == VFS_SUCCESS &&
            simplefs_write("/gap", 0, new_data, 700) == 700 &&
            simplefs_open("/old", VFS_O_CREAT, NULL) == VFS_SUCCESS &&
            simplefs_write("/old", 0, old_data, sizeof(old_data)) ==
                (int)sizeof(old_data) &&
            disk_flush(&device) == BLKDEV_SUCCESS,
            "staged write", 0, "setup");
    writes = flushes = 0;
}

static void check_directory_reads(uint32_t sectors, unsigned slots) {
    const char *name = "directory lookup";
    struct simplefs_file_info info;
    char path[16];

    device.sector_count = sectors;
    require(simplefs_format(&device) == VFS_SUCCESS &&
            simplefs_open("/gap", VFS_O_CREAT, NULL) == VFS_SUCCESS,
            name, 0, "setup");
    for (unsigned slot = 1; slot < slots; slot++) {
        snprintf(path, sizeof(path), "/file%u", slot);
        require(simplefs_open(path, VFS_O_CREAT, NULL) == VFS_SUCCESS,
                name, slot, "create");
        reads = 0;
        require(simplefs_stat(path, &info) == VFS_SUCCESS &&
                reads == 1 + slot / 8, name, slot, "expected one read per sector");
    }
    reads = 0;
    require(simplefs_stat("/missing", &info) == VFS_ENOENT &&
            reads == slots / 8, name, 0, "miss");
    require(simplefs_open("/extra", VFS_O_CREAT, NULL) == VFS_ENOSPC,
            name, 0, "full directory");
    unreadable = SIMPLEFS_DIR_START + 1;
    reads = 0;
    require(simplefs_stat("/gap", &info) == VFS_SUCCESS && reads == 1,
            name, 0, "read past match");
    require(simplefs_stat(path, &info) == VFS_EIO,
            name, 0, "failed read treated as a missing entry");
    unreadable = NO_FAULT;
    require(simplefs_unlink("/file16") == VFS_SUCCESS &&
            simplefs_open("/extra", VFS_O_CREAT, NULL) == VFS_SUCCESS &&
            simplefs_mount(&device) == VFS_SUCCESS &&
            simplefs_stat("/extra", &info) == VFS_SUCCESS &&
            simplefs_stat("/file16", &info) == VFS_ENOENT,
            name, 0, "reuse after deletion");
    printf("[PASS] %u slots, one read per directory sector until a match or error\n", slots);
}

static void check_staging_errors(void) {
    const char *name = "staged write";
    struct simplefs_file_info info;
    uint32_t total;
    uint32_t free_sectors;

    struct block_device missing = device;
    missing.flush = NULL;
    prepare_disk(5);
    require(simplefs_mount(&missing) == VFS_EINVAL && !writes,
            name, 0, "mounted a persistent disk without flush support");
    prepare_disk(5);
    require(simplefs_write("/old", 1, new_data, 1) == VFS_ENOSPC &&
            !writes && file_is_intact("/old"),
            name, 0, "fell back to an in-place overwrite");
    prepare_disk(6);
    require(simplefs_stat("/old", &info) == VFS_SUCCESS,
            name, 0, "missing file");
    unreadable = info.start_sector + 5;
    require(op_overwrite() == VFS_EIO, name, 0, "lost read error");
    unreadable = NO_FAULT;
    fail_flush = flushes;
    require(op_overwrite() == VFS_EIO && file_is_intact("/old"),
            name, 0, "lost data flush or damaged old bytes");
    simplefs_usage(&total, &free_sectors);
    require(free_sectors == 6, name, 0, "reservation leaked");

    fail_flush = flushes + 1;
    require(op_overwrite() == VFS_EIO &&
            simplefs_open("/probe", VFS_O_CREAT, NULL) == VFS_EIO,
            name, 1, "uncertain publication allowed reuse");
    fail_flush = flushes;
    require(simplefs_mount(&device) == VFS_EIO, name, 1, "ignored dirty remount");
    fail_flush = NO_FAULT;
    require(simplefs_mount(&device) == VFS_SUCCESS &&
            simplefs_stat("/old", &info) == VFS_SUCCESS &&
            simplefs_write("/old", info.size + 5, "Z", 1) == 1,
            name, 1, "cannot recover");
    uint8_t tail[6];
    require(simplefs_read("/old", info.size, tail, sizeof(tail)) == 6 &&
            memcmp(tail, "\0\0\0\0\0Z", 6) == 0,
            name, 1, "gap was not zero-filled");
    puts("[PASS] staging space, read errors, failed barriers, remount and zeroed gaps");
}

/* Compare writes around sector boundaries and EOF with a byte array. */
static void check_write_boundaries(void) {
    static const uint32_t edges[] = {
        0, 1, 511, 512, 513, 1023, 1024, 1025, 2999, 3000, 3001
    };
    uint8_t expected[sizeof(old_data) + sizeof(new_data)];
    uint8_t actual[sizeof(expected)];
    uint32_t cases = 0;

    for (size_t i = 0; i < sizeof(edges) / sizeof(edges[0]); i++) {
        for (size_t j = 0; j < sizeof(edges) / sizeof(edges[0]); j++) {
            uint32_t offset = edges[i];
            uint32_t count = edges[j];
            uint32_t size = sizeof(old_data);

            prepare_disk(14);
            memset(expected, 0, sizeof(expected));
            memcpy(expected, old_data, sizeof(old_data));
            memcpy(expected + offset, new_data, count);
            if (count && offset + count > size) {
                size = offset + count;
            }
            require(simplefs_write("/old", offset, new_data, count) == (int)count &&
                    simplefs_mount(&device) == VFS_SUCCESS &&
                    simplefs_read("/old", 0, actual, sizeof(actual)) == (int)size &&
                    memcmp(expected, actual, size) == 0,
                    "write boundaries", cases, "wrong contents after remount");
            cases++;
        }
    }
    printf("[PASS] %u remounted sector and EOF boundary writes\n", cases);
}

static int op_patch_byte(void) {
    return simplefs_write("/old", 1, new_data, 1);
}

static int op_append(void) {
    return simplefs_write("/old", sizeof(old_data), new_data, 700);
}

/* Drop volatile writes before remounting. Mount itself issues a flush,
 * so remounting the live disk alone would hide a missing commit barrier. */
static int cold_mount(void) {
    memcpy(disk, pristine, device.sector_count * SECTOR_SIZE);
    return simplefs_mount(&device) == VFS_SUCCESS;
}

static void check_durable_returns(void) {
    const char *name = "durable return";
    struct simplefs_file_info info;
    uint8_t data[701];

    write_back = 1;
    prepare_disk(6);
    require(simplefs_open_as("/fresh", VFS_O_CREAT, identity(42, 7), NULL) == VFS_SUCCESS &&
            cold_mount() && file_mode_is("/fresh", 42, 7, 0644),
            name, 0, "new file lost");
    require(simplefs_chmod("/fresh", 0640, 42) == VFS_SUCCESS &&
            cold_mount() && file_mode_is("/fresh", 42, 7, 0640),
            name, 1, "mode change lost");

    uint32_t old_writes = writes;
    uint32_t old_flushes = flushes;
    require(simplefs_chmod("/fresh", 0640, 42) == VFS_SUCCESS &&
            simplefs_open("/fresh", VFS_O_TRUNC, NULL) == VFS_SUCCESS &&
            writes == old_writes && flushes == old_flushes,
            name, 2, "unchanged metadata caused a write or flush");
    require(op_append() == 700 && cold_mount() &&
            simplefs_read("/old", sizeof(old_data), data, sizeof(data)) == 700 &&
            !memcmp(data, new_data, 700),
            name, 3, "appended bytes lost");
    require(simplefs_copyfile("/gap", "/copy") == VFS_SUCCESS && cold_mount() &&
            simplefs_read("/copy", 0, data, sizeof(data)) == 700 &&
            !memcmp(data, new_data, 700),
            name, 4, "new copy lost");
    require(simplefs_unlink("/fresh") == VFS_SUCCESS && cold_mount() &&
            simplefs_stat("/fresh", &info) == VFS_ENOENT,
            name, 5, "empty file reappeared");
    write_back = 0;
    puts("[PASS] create, chmod, append, copy and unlink survive immediate power loss");
}

static void check_uncertain_append(void) {
    const char *name = "uncertain append";
    uint8_t data[sizeof(old_data) + 701];

    write_back = 1;
    for (uint32_t lost = 0; lost < 2; lost++) {
        prepare_disk(8);
        require(simplefs_chmod("/old", 0600, 0) == VFS_SUCCESS,
                name, lost, "setup");
        fail_flush = flushes + 1;  /* Data made it. The new length may not. */
        require(op_append() == VFS_EIO &&
                simplefs_open("/probe", VFS_O_CREAT, NULL) == VFS_EIO,
                name, lost, "failed publication allowed further use");
        fail_flush = flushes;
        require(simplefs_mount(&device) == VFS_EIO &&
                simplefs_read("/old", 0, data, sizeof(data)) == VFS_EIO,
                name, lost, "failed mount allowed access");
        fail_flush = NO_FAULT;
        require(lost ? cold_mount() : simplefs_mount(&device) == VFS_SUCCESS,
                name, lost, "recovery failed");

        uint32_t total;
        uint32_t available;
        simplefs_usage(&total, &available);
        require(available == (lost ? 8u : 6u) &&
                file_mode_is("/old", 0, 0, 0600) &&
                simplefs_open("/probe", VFS_O_CREAT, NULL) == VFS_SUCCESS &&
                simplefs_write("/probe", 0, old_data, sizeof(old_data)) == (int)sizeof(old_data) &&
                cold_mount(), name, lost, "incorrect space or mode after recovery");
        int size = simplefs_read("/old", 0, data, sizeof(data));
        require(size == (int)sizeof(old_data) + (lost ? 0 : 700) &&
                !memcmp(data, old_data, sizeof(old_data)) &&
                (lost || !memcmp(data + sizeof(old_data), new_data, 700)),
                name, lost, "stale length or reused live sectors");
    }
    write_back = 0;
    puts("[PASS] failed length flush recovers both old and new versions on remount");
}

static void apply_event(uint8_t *image, uint32_t index) {
    memcpy(image + events[index].lba * SECTOR_SIZE, events[index].data, SECTOR_SIZE);
}

/*
 * Between successful flushes, any subset of completed atomic sector writes
 * might have reached stable storage. Every shorter prefix is also a subset.
 * Replaying selected writes in issue order respects same-sector ordering.
 */
static uint32_t check_cuts(const char *name, int (*run)(void),
                           const uint8_t *expected, int size) {
    uint8_t probe[sizeof(old_data)];
    uint8_t actual[sizeof(old_data) + 701];
    uint32_t first = 0;
    uint32_t cases = 0;
    struct simplefs_file_info old;
    struct simplefs_file_info reused;

    prepare_disk(14);
    uint32_t bytes = device.sector_count * SECTOR_SIZE;
    memcpy(pristine, disk, bytes);
    memset(probe, 0x33, sizeof(probe));
    require(simplefs_stat("/old", &old) == VFS_SUCCESS, name, 0, "setup");
    event_count = 0;
    recording = 1;
    require(run() >= 0 && simplefs_read("/old", 0, actual, sizeof(actual)) == size &&
            (size <= 0 || memcmp(actual, expected, (size_t)size) == 0),
            name, 0, "incorrect committed contents");
    uint32_t committed = event_count;
    require(committed > 0 && events[committed - 1].lba == NO_FAULT,
            name, 0, "returned before the final flush");
    printf("[IO] %s: sector writes=%u, flushes=%u\n", name, writes, flushes);
    if (run == op_append) {
        require(writes == 4 && flushes == 2, name, 0, "unexpected append I/O cost");
    } else {
        if (run == op_overwrite || run == op_patch_byte) {
            require(writes == 7 && flushes == 2, name, 0, "unexpected patch I/O cost");
        }
        /* Immediately overwrite the old run with unrelated contents. */
        require(simplefs_open("/probe", VFS_O_CREAT, NULL) == VFS_SUCCESS &&
                simplefs_write("/probe", 0, probe, sizeof(probe)) == (int)sizeof(probe) &&
                simplefs_stat("/probe", &reused) == VFS_SUCCESS &&
                reused.start_sector == old.start_sector, name, 0, "no reuse");
    }
    recording = 0;

    for (uint32_t last = 0; last <= event_count; last++) {
        if (last < event_count && events[last].lba != NO_FAULT) {
            continue;
        }
        require(last - first <= 12, name, last, "too many pending writes");
        for (uint32_t mask = 0; mask < (1u << (last - first)); mask++) {
            memcpy(disk, pristine, bytes);
            for (uint32_t i = first; i < last; i++) {
                if (mask & (1u << (i - first))) {
                    apply_event(disk, i);
                }
            }
            require(simplefs_mount(&device) == VFS_SUCCESS, name, cases,
                    "cannot mount after power cut");
            int n = simplefs_read("/old", 0, actual, sizeof(actual));
            require((first < committed && n == (int)sizeof(old_data) &&
                     !memcmp(actual, old_data, sizeof(old_data))) ||
                    (n == size && (size <= 0 || !memcmp(actual, expected, (size_t)size))),
                    name, cases, "mixed file after power cut");
            n = simplefs_read("/probe", 0, actual, sizeof(actual));
            require(n == VFS_ENOENT || n == 0 ||
                    (n == (int)sizeof(probe) && !memcmp(actual, probe, sizeof(probe))),
                    name, cases, "mixed probe after power cut");
            require(simplefs_read("/gap", 0, actual, sizeof(actual)) == 700 &&
                    !memcmp(actual, new_data, 700), name, cases, "neighbor changed");
            cases++;
        }
        for (uint32_t i = first; i < last; i++) {
            apply_event(pristine, i);
        }
        first = last + 1;
    }
    return cases;
}

static void check_power_cuts(void) {
    uint8_t expected[sizeof(old_data) + 700];
    uint32_t cases = 0;

    memcpy(expected, old_data, sizeof(old_data));
    memcpy(expected + sizeof(old_data), new_data, 700);
    cases += check_cuts("append 700 to 3000", op_append, expected, sizeof(expected));
    expected[1] = new_data[0];
    cases += check_cuts("patch 1 of 3000", op_patch_byte, expected, sizeof(old_data));
    expected[1] = old_data[1];
    memcpy(expected + OVERWRITE_START, new_data, OVERWRITE_SIZE);
    cases += check_cuts("patch 2000 of 3000", op_overwrite, expected, sizeof(old_data));
    cases += check_cuts("copy over", op_copy_replace, new_data, 700);
    cases += check_cuts("truncate", op_truncate, NULL, 0);
    cases += check_cuts("unlink", op_unlink, NULL, VFS_ENOENT);
    printf("[PASS] %u power-cut snapshots preserve whole file versions and safe reuse\n", cases);
}

/* The old file occupies the third-to-last sector. Replacing it with two
 * sectors exercises both the final bitmap bit and the last directory slot. */
static const uint8_t v2_replacement[2 * SECTOR_SIZE] = {
    [0] = 0xA2, [SECTOR_SIZE] = 0x8B, [2 * SECTOR_SIZE - 1] = 0xCD
};

static void check_v2_remount(int committed, uint32_t fault) {
    const char *name = "v2 recovery";
    char slot[SIMPLEFS_NAME_MAX];
    struct simplefs_file_info info;
    uint8_t actual[2 * SECTOR_SIZE];
    uint32_t total, available;
    uint32_t size = committed ? sizeof(actual) : SECTOR_SIZE;

    require(simplefs_mount(&device) == VFS_SUCCESS &&
            simplefs_entry_at(SIMPLEFS_MAX_FILES - 1, slot, &info) == VFS_SUCCESS &&
            !strcmp(slot, "last") && file_mode_is("/last", 42, 63, 0640) &&
            info.start_sector == SIMPLEFS_MAX_SECTORS - (committed ? 2 : 3) &&
            info.size == size && info.allocated_sectors == size / SECTOR_SIZE,
            name, fault, "wrong slot, permissions or extent");
    simplefs_usage(&total, &available);
    require(total == SIMPLEFS_MAX_SECTORS && available == (committed ? 1u : 2u),
            name, fault, "incorrect free space");
    /* Consume every free sector and check the recovered allocation map. */
    size_t bytes = available * SECTOR_SIZE;
    require(simplefs_write("/f1", 0, old_data + 1, bytes) == (int)bytes &&
            simplefs_mount(&device) == VFS_SUCCESS &&
            simplefs_read("/last", 0, actual, sizeof(actual)) == (int)size &&
            !memcmp(actual, committed ? v2_replacement : old_data, size),
            name, fault, "live file overwritten on reuse");
    simplefs_usage(&total, &available);
    require(available == 0, name, fault, "space left after filling disk");
}

static void check_v2_recovery(void) {
    const char *name = "v2 recovery";
    uint32_t end = SIMPLEFS_MAX_SECTORS;
    uint32_t fill = (end - SIMPLEFS_DIR_START - SIMPLEFS_DIR_SECTORS - 3) * SECTOR_SIZE;

    device.sector_count = end;
    memset(disk, 0xAC, end * SECTOR_SIZE);
    require(simplefs_format(&device) == VFS_SUCCESS, name, 0, "format");
    for (unsigned i = 0; i < SIMPLEFS_MAX_FILES - 1; i++) {
        char path[16];
        snprintf(path, sizeof(path), "/f%u", i);
        require(simplefs_open(path, VFS_O_CREAT, NULL) == VFS_SUCCESS, name, i, "create");
    }
    require(simplefs_write("/f0", fill - 1, "X", 1) == 1 &&
            simplefs_open_as("/last", VFS_O_CREAT, identity(42, 63), NULL) == VFS_SUCCESS &&
            simplefs_chmod("/last", 0640, 42) == VFS_SUCCESS &&
            simplefs_write("/last", 0, old_data, SECTOR_SIZE) == SECTOR_SIZE,
            name, 0, "populate");
    memcpy(pristine, disk, end * SECTOR_SIZE);

    /* Fail each of two data writes, the metadata write, then each barrier. */
    for (uint32_t i = 0; i < 5; i++) {
        require(cold_mount(), name, i, "restore fixture");
        writes = flushes = 0;
        fail_at = i < 3 ? i : NO_FAULT;
        fail_flush = i < 3 ? NO_FAULT : i - 3;
        require(simplefs_write("/last", 0, v2_replacement, sizeof(v2_replacement)) ==
                    VFS_EIO,
                name, i, "lost fault");
        fail_at = fail_flush = NO_FAULT;
        /* A warm remount keeps a directory write whose flush failed. */
        check_v2_remount(i == 4, i);
    }

    require(cold_mount(), name, 0, "restore fixture");
    event_count = 0;
    recording = 1;
    require(simplefs_write("/last", 0, v2_replacement, sizeof(v2_replacement)) ==
                (int)sizeof(v2_replacement),
            name, 0, "replace");
    recording = 0;
    require(event_count == 5 && events[0].lba == end - 2 && events[1].lba == end - 1 &&
            events[2].lba == NO_FAULT &&
            events[3].lba == SIMPLEFS_DIR_START + SIMPLEFS_DIR_SECTORS - 1 &&
            events[4].lba == NO_FAULT, name, 0, "publication order");
    /* All four data subsets before the first flush. Once both data sectors
     * are durable, the directory sector selects the old or the new version. */
    for (uint32_t mask = 0; mask < 5; mask++) {
        memcpy(disk, pristine, end * SECTOR_SIZE);
        for (uint32_t i = 0; i < 2; i++) {
            if (mask == 4 || (mask & (1u << i))) {
                apply_event(disk, i);
            }
        }
        if (mask == 4) {
            apply_event(disk, 3);
        }
        check_v2_remount(mask == 4, mask);
    }
    puts("[PASS] v2 slot 128 and final sector recover across 5 I/O faults and 5 power-cut images");
}

static int run_faults(const char *image) {
    static const struct operation operations[] = {
        {"truncate", op_truncate},
        {"create", op_create},
        {"copy to new file", op_copy_new},
        {"replace by copying", op_copy_replace},
        {"grow in place", op_grow},
        {"grow by moving", op_grow_moving},
        {"unlink", op_unlink},
        {"overwrite", op_overwrite},
        {"overwrite and grow", op_overwrite_grow},
        {"overwrite and move", op_overwrite_moving},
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
    check_directory_reads(SIMPLEFS_V1_MAX_SECTORS, SIMPLEFS_V1_MAX_FILES);
    check_directory_reads(SIMPLEFS_MAX_SECTORS, SIMPLEFS_MAX_FILES);
    check_staging_errors();
    check_write_boundaries();
    check_durable_returns();
    check_uncertain_append();
    check_power_cuts();
    check_v2_recovery();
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
