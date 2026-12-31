#include "simplefs.h"
#include "vfs.h"
#include "string.h"
#include <stddef.h>
#include <stdint.h>

struct simplefs_superblock {
    uint32_t magic;
    uint32_t version;
    uint32_t sector_size;
    uint32_t total_sectors;
    uint32_t dir_start;
    uint32_t dir_sectors;
    uint32_t data_start;
    uint32_t next_free_sector;
    uint32_t max_files;
};

struct simplefs_dir_entry {
    uint32_t used;
    char name[SIMPLEFS_NAME_MAX];
    uint32_t start_sector;
    uint32_t size_bytes;
    uint32_t allocated_sectors;
    uint32_t flags;
    uint32_t reserved[3];
};

#define SIMPLEFS_MAX_TRACKED_SECTORS 4096u

static struct block_device *simplefs_dev;
static struct simplefs_superblock simplefs_sb;
static int simplefs_mounted;
static uint8_t simplefs_sector_used[SIMPLEFS_MAX_TRACKED_SECTORS / 8];

static int simplefs_read_entry(uint32_t index, struct simplefs_dir_entry *entry);
static int simplefs_write_superblock(void);
static int simplefs_find_entry(const char *name, uint32_t *index_out,
                               struct simplefs_dir_entry *entry_out);

static uint32_t simplefs_min_u32(uint32_t a, uint32_t b) {
    return a < b ? a : b;
}

static uint32_t simplefs_sectors_for_bytes(uint32_t bytes) {
    if (bytes == 0) {
        return 0;
    }
    /* Written this way so sizes close to 4 GiB cannot wrap to zero sectors. */
    return (bytes - 1) / SECTOR_SIZE + 1;
}

static int simplefs_validate_dev(struct block_device *dev) {
    if (!dev || !dev->read_sector || !dev->write_sector) {
        return VFS_EINVAL;
    }
    if (dev->sector_size != SECTOR_SIZE ||
        dev->sector_count <= SIMPLEFS_DATA_START ||
        dev->sector_count > SIMPLEFS_MAX_TRACKED_SECTORS) {
        return VFS_EINVAL;
    }
    return VFS_SUCCESS;
}

static void simplefs_bitmap_clear_all(void) {
    memset(simplefs_sector_used, 0, sizeof(simplefs_sector_used));
}

static int simplefs_sector_is_used(uint32_t sector) {
    return (simplefs_sector_used[sector / 8] >> (sector % 8)) & 1u;
}

static void simplefs_sector_set(uint32_t sector) {
    simplefs_sector_used[sector / 8] |= (uint8_t)(1u << (sector % 8));
}

static void simplefs_sector_clear(uint32_t sector) {
    simplefs_sector_used[sector / 8] &= (uint8_t)~(1u << (sector % 8));
}

static int simplefs_mark_run_used(uint32_t start, uint32_t count) {
    if (count == 0) {
        return VFS_SUCCESS;
    }
    if (start < SIMPLEFS_DATA_START ||
        start >= simplefs_sb.total_sectors ||
        count > simplefs_sb.total_sectors - start) {
        return VFS_EIO;
    }

    for (uint32_t i = 0; i < count; i++) {
        uint32_t sector = start + i;
        if (simplefs_sector_is_used(sector)) {
            return VFS_EIO;
        }
        simplefs_sector_set(sector);
    }
    return VFS_SUCCESS;
}

static void simplefs_mark_run_free(uint32_t start, uint32_t count) {
    if (count == 0 ||
        start < SIMPLEFS_DATA_START ||
        start >= simplefs_sb.total_sectors ||
        count > simplefs_sb.total_sectors - start) {
        return;
    }

    for (uint32_t i = 0; i < count; i++) {
        simplefs_sector_clear(start + i);
    }
}

static int simplefs_name_is_dots(const char *name) {
    return strcmp(name, ".") == 0 || strcmp(name, "..") == 0;
}

/*
 * Directory entries come from disk, so nothing in them can be trusted yet.
 * tools/simplefs.py applies the same rules; scripts/simplefs_test.py compares
 * the two.
 */
static int simplefs_entry_valid(const struct simplefs_dir_entry *entry) {
    uint32_t length = 0;

    while (length < SIMPLEFS_NAME_MAX && entry->name[length]) {
        if (entry->name[length] == '/') {
            return 0;
        }
        length++;
    }
    return length > 0 && length < SIMPLEFS_NAME_MAX &&
           !simplefs_name_is_dots(entry->name) &&
           simplefs_sectors_for_bytes(entry->size_bytes) <=
               entry->allocated_sectors;
}

static int simplefs_rebuild_allocation_map(void) {
    struct simplefs_dir_entry entry;
    uint32_t high_water = SIMPLEFS_DATA_START;
    uint32_t first;

    simplefs_bitmap_clear_all();
    for (uint32_t i = 0; i < SIMPLEFS_DATA_START; i++) {
        simplefs_sector_set(i);
    }

    for (uint32_t i = 0; i < SIMPLEFS_MAX_FILES; i++) {
        int status = simplefs_read_entry(i, &entry);
        if (status != VFS_SUCCESS) {
            return status;
        }
        if (!entry.used) {
            continue;
        }
        if (!simplefs_entry_valid(&entry)) {
            return VFS_EIO;
        }
        /* The first match must be this entry, or its name is a repeat. */
        status = simplefs_find_entry(entry.name, &first, NULL);
        if (status != VFS_SUCCESS || first != i) {
            return VFS_EIO;
        }
        if (entry.allocated_sectors == 0) {
            continue;
        }
        if (entry.start_sector < SIMPLEFS_DATA_START ||
            entry.start_sector >= simplefs_sb.total_sectors ||
            entry.allocated_sectors > simplefs_sb.total_sectors - entry.start_sector) {
            return VFS_EIO;
        }
        status = simplefs_mark_run_used(entry.start_sector, entry.allocated_sectors);
        if (status != VFS_SUCCESS) {
            return status;
        }
        if (entry.start_sector + entry.allocated_sectors > high_water) {
            high_water = entry.start_sector + entry.allocated_sectors;
        }
    }

    simplefs_sb.next_free_sector = high_water;
    return simplefs_write_superblock();
}

static int simplefs_normalize_path(const char *path, char *name_out) {
    const char *name;
    uint32_t len = 0;

    if (!path || !name_out) {
        return VFS_EINVAL;
    }

    if (path[0] != '/') {
        return VFS_EINVAL;
    }

    name = path + 1;
    if (name[0] == '\0') {
        return VFS_EINVAL;
    }

    while (name[len]) {
        if (name[len] == '/') {
            return VFS_EINVAL;
        }
        if (len >= SIMPLEFS_NAME_MAX - 1) {
            return VFS_EINVAL;
        }
        name_out[len] = name[len];
        len++;
    }

    name_out[len] = '\0';
    return simplefs_name_is_dots(name_out) ? VFS_EINVAL : VFS_SUCCESS;
}

static int simplefs_write_superblock(void) {
    uint8_t sector[SECTOR_SIZE];

    memset(sector, 0, sizeof(sector));
    memcpy(sector, &simplefs_sb, sizeof(simplefs_sb));

    if (simplefs_dev->write_sector(simplefs_dev, 0, sector) != BLKDEV_SUCCESS) {
        return VFS_EIO;
    }
    return VFS_SUCCESS;
}

static int simplefs_read_entry(uint32_t index, struct simplefs_dir_entry *entry) {
    uint8_t sector[SECTOR_SIZE];
    uint32_t entries_per_sector = SECTOR_SIZE / sizeof(struct simplefs_dir_entry);
    uint32_t sector_lba = simplefs_sb.dir_start + (index / entries_per_sector);
    uint32_t sector_offset = (index % entries_per_sector) * sizeof(struct simplefs_dir_entry);

    if (!entry || index >= SIMPLEFS_MAX_FILES) {
        return VFS_EINVAL;
    }

    if (simplefs_dev->read_sector(simplefs_dev, sector_lba, sector) != BLKDEV_SUCCESS) {
        return VFS_EIO;
    }

    memcpy(entry, sector + sector_offset, sizeof(*entry));
    return VFS_SUCCESS;
}

static int simplefs_write_entry(uint32_t index, const struct simplefs_dir_entry *entry) {
    uint8_t sector[SECTOR_SIZE];
    uint8_t before[SECTOR_SIZE];
    uint32_t entries_per_sector = SECTOR_SIZE / sizeof(struct simplefs_dir_entry);
    uint32_t sector_lba = simplefs_sb.dir_start + (index / entries_per_sector);
    uint32_t sector_offset = (index % entries_per_sector) * sizeof(struct simplefs_dir_entry);

    if (!entry || index >= SIMPLEFS_MAX_FILES) {
        return VFS_EINVAL;
    }

    if (simplefs_dev->read_sector(simplefs_dev, sector_lba, sector) != BLKDEV_SUCCESS) {
        return VFS_EIO;
    }

    memcpy(before, sector, sizeof(before));
    memcpy(sector + sector_offset, entry, sizeof(*entry));

    if (simplefs_dev->write_sector(simplefs_dev, sector_lba, sector) != BLKDEV_SUCCESS) {
        /*
         * Callers roll back reservations on error. Only let them be reused
         * if we can prove the directory still names the original extents.
         * Otherwise a remount must rebuild the bitmap from the disk.
         */
        if (simplefs_dev->read_sector(simplefs_dev, sector_lba, sector) != BLKDEV_SUCCESS ||
            memcmp(before, sector, sizeof(before)) != 0) {
            simplefs_mounted = 0;
        }
        return VFS_EIO;
    }

    return VFS_SUCCESS;
}

static int simplefs_find_entry(const char *name, uint32_t *index_out, struct simplefs_dir_entry *entry_out) {
    struct simplefs_dir_entry entry;

    for (uint32_t i = 0; i < SIMPLEFS_MAX_FILES; i++) {
        int status = simplefs_read_entry(i, &entry);
        if (status != VFS_SUCCESS) {
            return status;
        }

        if (entry.used && strcmp(entry.name, name) == 0) {
            if (index_out) {
                *index_out = i;
            }
            if (entry_out) {
                *entry_out = entry;
            }
            return VFS_SUCCESS;
        }
    }

    return VFS_ENOENT;
}

static int simplefs_find_free_entry(uint32_t *index_out) {
    struct simplefs_dir_entry entry;

    if (!index_out) {
        return VFS_EINVAL;
    }

    for (uint32_t i = 0; i < SIMPLEFS_MAX_FILES; i++) {
        int status = simplefs_read_entry(i, &entry);
        if (status != VFS_SUCCESS) {
            return status;
        }
        if (!entry.used) {
            *index_out = i;
            return VFS_SUCCESS;
        }
    }

    return VFS_ENOSPC;
}

static int simplefs_allocate_sectors(uint32_t count, uint32_t *start_out) {
    if (!start_out) {
        return VFS_EINVAL;
    }

    if (count == 0) {
        *start_out = 0;
        return VFS_SUCCESS;
    }

    if (count > simplefs_sb.total_sectors - SIMPLEFS_DATA_START) {
        return VFS_ENOSPC;
    }

    for (uint32_t start = SIMPLEFS_DATA_START;
         start <= simplefs_sb.total_sectors - count;
         start++) {
        uint32_t run = 0;

        while (run < count && !simplefs_sector_is_used(start + run)) {
            run++;
        }

        if (run == count) {
            int status = simplefs_mark_run_used(start, count);
            if (status != VFS_SUCCESS) {
                return status;
            }
            *start_out = start;
            if (start + count > simplefs_sb.next_free_sector) {
                simplefs_sb.next_free_sector = start + count;
            }
            status = simplefs_write_superblock();
            if (status != VFS_SUCCESS) {
                simplefs_mark_run_free(start, count);
            }
            return status;
        }

        start += run;
    }

    return VFS_ENOSPC;
}

static int simplefs_zero_run(uint32_t start_sector, uint32_t count) {
    uint8_t sector[SECTOR_SIZE];

    memset(sector, 0, sizeof(sector));

    for (uint32_t i = 0; i < count; i++) {
        if (simplefs_dev->write_sector(simplefs_dev, start_sector + i, sector) != BLKDEV_SUCCESS) {
            return VFS_EIO;
        }
    }

    return VFS_SUCCESS;
}

static int simplefs_copy_file_data(const struct simplefs_dir_entry *entry, uint32_t new_start) {
    uint8_t sector[SECTOR_SIZE];
    uint32_t sectors = simplefs_sectors_for_bytes(entry->size_bytes);

    for (uint32_t i = 0; i < sectors; i++) {
        if (simplefs_dev->read_sector(simplefs_dev, entry->start_sector + i, sector) != BLKDEV_SUCCESS) {
            return VFS_EIO;
        }
        if (simplefs_dev->write_sector(simplefs_dev, new_start + i, sector) != BLKDEV_SUCCESS) {
            return VFS_EIO;
        }
    }

    return VFS_SUCCESS;
}

/* Grow a file without moving it when the sectors right after it are free. */
static int simplefs_extend_in_place(struct simplefs_dir_entry *entry,
                                    uint32_t required_sectors) {
    uint32_t tail = entry->start_sector + entry->allocated_sectors;
    uint32_t extra = required_sectors - entry->allocated_sectors;
    int status;

    if (entry->allocated_sectors == 0 || tail >= simplefs_sb.total_sectors ||
        extra > simplefs_sb.total_sectors - tail) {
        return VFS_ENOSPC;
    }
    for (uint32_t i = 0; i < extra; i++) {
        if (simplefs_sector_is_used(tail + i)) {
            return VFS_ENOSPC;
        }
    }

    status = simplefs_zero_run(tail, extra);
    if (status != VFS_SUCCESS) {
        return status;
    }
    status = simplefs_mark_run_used(tail, extra);
    if (status == VFS_SUCCESS) {
        entry->allocated_sectors = required_sectors;
    }
    return status;
}

static int simplefs_ensure_capacity(struct simplefs_dir_entry *entry, uint32_t required_sectors) {
    uint32_t new_start;
    int status;

    if (required_sectors <= entry->allocated_sectors) {
        return VFS_SUCCESS;
    }

    status = simplefs_extend_in_place(entry, required_sectors);
    if (status != VFS_ENOSPC) {
        return status;
    }

    status = simplefs_allocate_sectors(required_sectors, &new_start);
    if (status != VFS_SUCCESS) {
        return status;
    }

    status = simplefs_zero_run(new_start, required_sectors);
    if (status == VFS_SUCCESS && entry->size_bytes > 0 &&
        entry->allocated_sectors > 0) {
        status = simplefs_copy_file_data(entry, new_start);
    }
    if (status != VFS_SUCCESS) {
        simplefs_mark_run_free(new_start, required_sectors);
        return status;
    }

    entry->start_sector = new_start;
    entry->allocated_sectors = required_sectors;
    return VFS_SUCCESS;
}

static void simplefs_copy_name(char *dest, const char *src) {
    uint32_t i = 0;

    while (i < SIMPLEFS_NAME_MAX - 1 && src[i]) {
        dest[i] = src[i];
        i++;
    }
    dest[i] = '\0';
}

int simplefs_format(struct block_device *dev) {
    uint8_t sector[SECTOR_SIZE];
    int status;

    if (simplefs_validate_dev(dev) != VFS_SUCCESS) {
        return VFS_EINVAL;
    }

    simplefs_dev = dev;
    memset(&simplefs_sb, 0, sizeof(simplefs_sb));
    simplefs_sb.magic = SIMPLEFS_MAGIC;
    simplefs_sb.version = SIMPLEFS_VERSION;
    simplefs_sb.sector_size = SECTOR_SIZE;
    simplefs_sb.total_sectors = dev->sector_count;
    simplefs_sb.dir_start = SIMPLEFS_DIR_START;
    simplefs_sb.dir_sectors = SIMPLEFS_DIR_SECTORS;
    simplefs_sb.data_start = SIMPLEFS_DATA_START;
    simplefs_sb.next_free_sector = SIMPLEFS_DATA_START;
    simplefs_sb.max_files = SIMPLEFS_MAX_FILES;

    memset(sector, 0, sizeof(sector));
    memcpy(sector, &simplefs_sb, sizeof(simplefs_sb));
    if (dev->write_sector(dev, 0, sector) != BLKDEV_SUCCESS) {
        return VFS_EIO;
    }

    memset(sector, 0, sizeof(sector));
    for (uint32_t i = 0; i < SIMPLEFS_DIR_SECTORS; i++) {
        if (dev->write_sector(dev, SIMPLEFS_DIR_START + i, sector) != BLKDEV_SUCCESS) {
            return VFS_EIO;
        }
    }

    status = simplefs_rebuild_allocation_map();
    if (status != VFS_SUCCESS) {
        simplefs_mounted = 0;
        return status;
    }

    simplefs_mounted = 1;
    return VFS_SUCCESS;
}

int simplefs_mount(struct block_device *dev) {
    uint8_t sector[SECTOR_SIZE];

    simplefs_mounted = 0;
    if (simplefs_validate_dev(dev) != VFS_SUCCESS) {
        return VFS_EINVAL;
    }

    if (dev->read_sector(dev, 0, sector) != BLKDEV_SUCCESS) {
        return VFS_EIO;
    }

    memcpy(&simplefs_sb, sector, sizeof(simplefs_sb));
    if (simplefs_sb.magic != SIMPLEFS_MAGIC ||
        simplefs_sb.version != SIMPLEFS_VERSION ||
        simplefs_sb.sector_size != SECTOR_SIZE ||
        simplefs_sb.total_sectors != dev->sector_count ||
        simplefs_sb.dir_start != SIMPLEFS_DIR_START ||
        simplefs_sb.dir_sectors != SIMPLEFS_DIR_SECTORS ||
        simplefs_sb.data_start != SIMPLEFS_DATA_START ||
        simplefs_sb.max_files != SIMPLEFS_MAX_FILES ||
        simplefs_sb.next_free_sector < SIMPLEFS_DATA_START ||
        simplefs_sb.next_free_sector > dev->sector_count) {
        return VFS_EIO;
    }

    simplefs_dev = dev;
    int status = simplefs_rebuild_allocation_map();
    if (status != VFS_SUCCESS) {
        simplefs_mounted = 0;
        return status;
    }

    simplefs_mounted = 1;
    return VFS_SUCCESS;
}

static uint32_t simplefs_file_flags(uint32_t uid, uint32_t gid,
                                    uint32_t mode) {
    return FILE_MODE_TAG | (gid << 25) | (uid << 9) | mode;
}

/* Choose exactly one mode class. Membership never adds to owner rights. */
static int simplefs_allows(uint32_t flags, uint32_t uid, uint32_t gid,
                           uint32_t requested) {
    uint32_t mode = FILE_MODE(flags);

    if (uid == FILE_UID(flags)) {
        mode >>= 6;
    } else if (gid != 0 && gid == FILE_GID(flags)) {
        mode >>= 3;
    }
    return uid == 0 || (mode & requested) == requested;
}

int simplefs_check_exec(const char *path, uint32_t uid, uint32_t gid) {
    struct simplefs_file_info info;
    int status;

    if (uid > FILE_UID_MAX || gid > FILE_GID_MAX) {
        return VFS_EINVAL;
    }
    status = simplefs_stat(path, &info);
    if (status != VFS_SUCCESS) {
        return status;
    }
    return simplefs_allows(info.flags, uid, gid, 1) ? VFS_SUCCESS : VFS_EPERM;
}

int simplefs_open(const char *path, uint32_t flags, struct simplefs_file_info *out) {
    return simplefs_open_as(path, flags, 0, 0, out);
}

int simplefs_open_as(const char *path, uint32_t flags, uint32_t uid,
                     uint32_t gid, struct simplefs_file_info *out) {
    char name[SIMPLEFS_NAME_MAX];
    struct simplefs_dir_entry entry;
    uint32_t index;
    int status;

    if (!simplefs_mounted) {
        return VFS_EIO;
    }

    status = simplefs_normalize_path(path, name);
    if (status != VFS_SUCCESS) {
        return status;
    }

    if (uid > FILE_UID_MAX || gid > FILE_GID_MAX) {
        return VFS_EINVAL;
    }
    uint32_t requested = (flags & VFS_O_RDONLY ? 4u : 0u) |
                         (flags & (VFS_O_WRONLY | VFS_O_TRUNC) ? 2u : 0u);
    status = simplefs_find_entry(name, &index, &entry);
    if (status == VFS_ENOENT) {
        if ((flags & VFS_O_CREAT) == 0) {
            return VFS_ENOENT;
        }

        status = simplefs_find_free_entry(&index);
        if (status != VFS_SUCCESS) {
            return status;
        }

        memset(&entry, 0, sizeof(entry));
        entry.used = 1;
        entry.flags = simplefs_file_flags(uid, gid, 0644);
        simplefs_copy_name(entry.name, name);

        status = simplefs_write_entry(index, &entry);
        if (status != VFS_SUCCESS) {
            return status;
        }
    } else if (status != VFS_SUCCESS) {
        return status;
    } else if (!simplefs_allows(entry.flags, uid, gid, requested)) {
        return VFS_EPERM;
    } else if (flags & VFS_O_TRUNC) {
        uint32_t old_start = entry.start_sector;
        uint32_t old_count = entry.allocated_sectors;

        entry.start_sector = 0;
        entry.size_bytes = 0;
        entry.allocated_sectors = 0;
        status = simplefs_write_entry(index, &entry);
        if (status != VFS_SUCCESS) {
            return status;
        }
        /* Only now does the directory no longer point at these sectors. */
        simplefs_mark_run_free(old_start, old_count);
    }

    if (out) {
        out->start_sector = entry.start_sector;
        out->size = entry.size_bytes;
        out->allocated_sectors = entry.allocated_sectors;
        out->flags = entry.flags;
    }

    return VFS_SUCCESS;
}

int simplefs_read(const char *path, uint32_t offset, void *buffer, uint32_t count) {
    char name[SIMPLEFS_NAME_MAX];
    struct simplefs_dir_entry entry;
    uint8_t sector[SECTOR_SIZE];
    uint8_t *out = (uint8_t *)buffer;
    uint32_t done = 0;
    int status;

    if (!simplefs_mounted) {
        return VFS_EIO;
    }

    if (!buffer && count > 0) {
        return VFS_EINVAL;
    }

    status = simplefs_normalize_path(path, name);
    if (status != VFS_SUCCESS) {
        return status;
    }

    status = simplefs_find_entry(name, 0, &entry);
    if (status != VFS_SUCCESS) {
        return status;
    }

    if (offset >= entry.size_bytes || count == 0) {
        return 0;
    }

    count = simplefs_min_u32(count, entry.size_bytes - offset);
    while (done < count) {
        uint32_t absolute = offset + done;
        uint32_t sector_index = absolute / SECTOR_SIZE;
        uint32_t sector_offset = absolute % SECTOR_SIZE;
        uint32_t chunk = simplefs_min_u32(count - done, SECTOR_SIZE - sector_offset);

        if (simplefs_dev->read_sector(simplefs_dev, entry.start_sector + sector_index, sector) != BLKDEV_SUCCESS) {
            return VFS_EIO;
        }

        memcpy(out + done, sector + sector_offset, chunk);
        done += chunk;
    }

    return (int)done;
}

int simplefs_write(const char *path, uint32_t offset, const void *buffer, uint32_t count) {
    char name[SIMPLEFS_NAME_MAX];
    struct simplefs_dir_entry entry;
    uint8_t sector[SECTOR_SIZE];
    const uint8_t *in = (const uint8_t *)buffer;
    uint32_t index;
    uint32_t done = 0;
    uint32_t new_size;
    uint32_t required_sectors;
    uint32_t old_start_sector;
    uint32_t old_allocated_sectors;
    int status;

    if (!simplefs_mounted) {
        return VFS_EIO;
    }

    if (!buffer && count > 0) {
        return VFS_EINVAL;
    }

    if (count == 0) {
        return 0;
    }

    if (offset + count < offset) {
        return VFS_EINVAL;
    }

    status = simplefs_normalize_path(path, name);
    if (status != VFS_SUCCESS) {
        return status;
    }

    status = simplefs_find_entry(name, &index, &entry);
    if (status != VFS_SUCCESS) {
        return status;
    }

    old_start_sector = entry.start_sector;
    old_allocated_sectors = entry.allocated_sectors;
    new_size = offset + count;
    if (new_size < entry.size_bytes) {
        new_size = entry.size_bytes;
    }

    required_sectors = simplefs_sectors_for_bytes(new_size);
    status = simplefs_ensure_capacity(&entry, required_sectors);
    if (status != VFS_SUCCESS) {
        return status;
    }

    while (done < count) {
        uint32_t absolute = offset + done;
        uint32_t sector_index = absolute / SECTOR_SIZE;
        uint32_t sector_offset = absolute % SECTOR_SIZE;
        uint32_t chunk = simplefs_min_u32(count - done, SECTOR_SIZE - sector_offset);

        if (chunk != SECTOR_SIZE) {
            if (simplefs_dev->read_sector(simplefs_dev, entry.start_sector + sector_index, sector) != BLKDEV_SUCCESS) {
                status = VFS_EIO;
                goto release_new_sectors;
            }
        }

        memcpy(sector + sector_offset, in + done, chunk);

        if (simplefs_dev->write_sector(simplefs_dev, entry.start_sector + sector_index, sector) != BLKDEV_SUCCESS) {
            status = VFS_EIO;
            goto release_new_sectors;
        }

        done += chunk;
    }

    entry.size_bytes = new_size;
    status = simplefs_write_entry(index, &entry);
    if (status != VFS_SUCCESS) {
        goto release_new_sectors;
    }

    if (old_allocated_sectors > 0 && entry.start_sector != old_start_sector) {
        simplefs_mark_run_free(old_start_sector, old_allocated_sectors);
    }

    return (int)done;

release_new_sectors:
    /* The directory still points at the old extent, so only undo our growth. */
    if (entry.start_sector != old_start_sector) {
        simplefs_mark_run_free(entry.start_sector, entry.allocated_sectors);
    } else {
        simplefs_mark_run_free(old_start_sector + old_allocated_sectors,
                               entry.allocated_sectors - old_allocated_sectors);
    }
    return status;
}

int simplefs_stat(const char *path, struct simplefs_file_info *out) {
    char name[SIMPLEFS_NAME_MAX];
    struct simplefs_dir_entry entry;
    int status;

    if (!simplefs_mounted) {
        return VFS_EIO;
    }

    if (!out) {
        return VFS_EINVAL;
    }

    status = simplefs_normalize_path(path, name);
    if (status != VFS_SUCCESS) {
        return status;
    }

    status = simplefs_find_entry(name, 0, &entry);
    if (status != VFS_SUCCESS) {
        return status;
    }

    out->start_sector = entry.start_sector;
    out->size = entry.size_bytes;
    out->allocated_sectors = entry.allocated_sectors;
    out->flags = entry.flags;
    return VFS_SUCCESS;
}

int simplefs_copyfile(const char *source, const char *target) {
    return simplefs_copyfile_as(source, target, 0, 0);
}

/*
 * The old file keeps its sectors until all the new data is on disk. There is
 * no temporary filename to race with another process or to clean up on error.
 * Like the rest of SimpleFS, this assumes serialized access, not crash recovery.
 */
int simplefs_copyfile_as(const char *source, const char *target,
                         uint32_t uid, uint32_t gid) {
    char source_name[SIMPLEFS_NAME_MAX];
    char target_name[SIMPLEFS_NAME_MAX];
    struct simplefs_dir_entry src;
    struct simplefs_dir_entry dst;
    uint32_t index;
    uint32_t start;
    uint32_t count;
    int status;

    if (!simplefs_mounted) {
        return VFS_EIO;
    }
    if (uid > FILE_UID_MAX || gid > FILE_GID_MAX ||
        simplefs_normalize_path(source, source_name) != VFS_SUCCESS ||
        simplefs_normalize_path(target, target_name) != VFS_SUCCESS ||
        strcmp(source_name, target_name) == 0) {
        return VFS_EINVAL;
    }
    status = simplefs_find_entry(source_name, NULL, &src);
    if (status != VFS_SUCCESS) {
        return status;
    }
    if (!simplefs_allows(src.flags, uid, gid, 4)) {
        return VFS_EPERM;
    }
    status = simplefs_find_entry(target_name, &index, &dst);
    if (status == VFS_ENOENT) {
        status = simplefs_find_free_entry(&index);
        memset(&dst, 0, sizeof(dst));
        dst.used = 1;
        dst.flags = simplefs_file_flags(uid, gid, 0644);
        simplefs_copy_name(dst.name, target_name);
    } else if (status == VFS_SUCCESS &&
               !simplefs_allows(dst.flags, uid, gid, 2)) {
        return VFS_EPERM;
    }
    if (status != VFS_SUCCESS) {
        return status;
    }

    count = simplefs_sectors_for_bytes(src.size_bytes);
    status = simplefs_allocate_sectors(count, &start);
    if (status != VFS_SUCCESS) {
        return status;
    }
    status = simplefs_copy_file_data(&src, start);
    if (status == VFS_SUCCESS) {
        uint32_t old_start = dst.start_sector;
        uint32_t old_count = dst.allocated_sectors;

        dst.start_sector = start;
        dst.size_bytes = src.size_bytes;
        dst.allocated_sectors = count;
        status = simplefs_write_entry(index, &dst);
        if (status == VFS_SUCCESS) {
            simplefs_mark_run_free(old_start, old_count);
            return VFS_SUCCESS;
        }
    }
    simplefs_mark_run_free(start, count);
    return status;
}

static int simplefs_find_owned(const char *path, uint32_t uid, uint32_t *index,
                               struct simplefs_dir_entry *entry) {
    char name[SIMPLEFS_NAME_MAX];
    int status;

    if (!simplefs_mounted) {
        return VFS_EIO;
    }
    if (uid > FILE_UID_MAX ||
        simplefs_normalize_path(path, name) != VFS_SUCCESS) {
        return VFS_EINVAL;
    }
    status = simplefs_find_entry(name, index, entry);
    if (status == VFS_SUCCESS && uid != 0 && uid != FILE_UID(entry->flags)) {
        return VFS_EPERM;
    }
    return status;
}

int simplefs_chmod(const char *path, uint32_t mode, uint32_t uid) {
    struct simplefs_dir_entry entry;
    uint32_t index;
    int status;

    if (mode > 0777u) {
        return VFS_EINVAL;
    }
    status = simplefs_find_owned(path, uid, &index, &entry);
    if (status != VFS_SUCCESS) {
        return status;
    }
    entry.flags = simplefs_file_flags(FILE_UID(entry.flags),
                                     FILE_GID(entry.flags), mode);
    return simplefs_write_entry(index, &entry);
}

int simplefs_unlink(const char *path) {
    return simplefs_unlink_as(path, 0);
}

int simplefs_unlink_as(const char *path, uint32_t uid) {
    struct simplefs_dir_entry entry;
    struct simplefs_dir_entry empty;
    uint32_t index;
    int status = simplefs_find_owned(path, uid, &index, &entry);
    if (status != VFS_SUCCESS) {
        return status;
    }

    memset(&empty, 0, sizeof(empty));
    status = simplefs_write_entry(index, &empty);
    if (status != VFS_SUCCESS) {
        return status;
    }
    simplefs_mark_run_free(entry.start_sector, entry.allocated_sectors);
    return VFS_SUCCESS;
}

int simplefs_entry_at(uint32_t index, char *name_out,
                      struct simplefs_file_info *out) {
    struct simplefs_dir_entry entry;
    int status;

    if (!simplefs_mounted) {
        return VFS_EIO;
    }
    if (!name_out || !out) {
        return VFS_EINVAL;
    }
    if (index >= SIMPLEFS_MAX_FILES) {
        return VFS_ENOENT;
    }
    status = simplefs_read_entry(index, &entry);
    if (status != VFS_SUCCESS) {
        return status;
    }

    name_out[0] = '\0';
    memset(out, 0, sizeof(*out));
    if (entry.used) {
        simplefs_copy_name(name_out, entry.name);
        out->start_sector = entry.start_sector;
        out->size = entry.size_bytes;
        out->allocated_sectors = entry.allocated_sectors;
        out->flags = entry.flags;
    }
    return VFS_SUCCESS;
}

void simplefs_usage(uint32_t *total_sectors, uint32_t *free_sectors) {
    uint32_t free_count = 0;

    if (simplefs_mounted) {
        for (uint32_t i = SIMPLEFS_DATA_START; i < simplefs_sb.total_sectors;
             i++) {
            if (!simplefs_sector_is_used(i)) {
                free_count++;
            }
        }
    }
    *total_sectors = simplefs_mounted ? simplefs_sb.total_sectors : 0;
    *free_sectors = free_count;
}
