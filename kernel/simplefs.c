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

_Static_assert(sizeof(struct simplefs_superblock) == 36, "SimpleFS superblock layout");
_Static_assert(sizeof(struct simplefs_dir_entry) == 64, "SimpleFS entry layout");

static struct block_device *simplefs_dev;
static struct simplefs_superblock simplefs_sb;
static int simplefs_mounted;
static uint8_t simplefs_sector_used[SIMPLEFS_MAX_SECTORS / 8];

static int simplefs_read_entry(uint32_t index, struct simplefs_dir_entry *entry);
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
    if (!dev || !dev->read_sector || !dev->write_sector ||
        (!dev->flush && dev->type != BLKDEV_TYPE_RAMDISK)) {
        return VFS_EINVAL;
    }
    if (dev->sector_size != SECTOR_SIZE ||
        dev->sector_count <= SIMPLEFS_V1_DATA_START ||
        dev->sector_count > SIMPLEFS_MAX_SECTORS) {
        return VFS_EINVAL;
    }
    return VFS_SUCCESS;
}

/* Derive bounds from the partition, never from an unchecked superblock.
 * V2 retains the entry layout and flags, and adds twelve directory sectors. */
static void simplefs_layout(uint32_t sectors) {
    int legacy = sectors <= SIMPLEFS_V1_MAX_SECTORS;
    simplefs_sb.magic = SIMPLEFS_MAGIC;
    simplefs_sb.version = legacy ? 1 : 2;
    simplefs_sb.sector_size = SECTOR_SIZE;
    simplefs_sb.total_sectors = sectors;
    simplefs_sb.dir_start = SIMPLEFS_DIR_START;
    simplefs_sb.dir_sectors = legacy ? SIMPLEFS_V1_DIR_SECTORS : SIMPLEFS_DIR_SECTORS;
    simplefs_sb.data_start = simplefs_sb.dir_start + simplefs_sb.dir_sectors;
    simplefs_sb.next_free_sector = simplefs_sb.data_start;
    simplefs_sb.max_files = legacy ? SIMPLEFS_V1_MAX_FILES : SIMPLEFS_MAX_FILES;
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
    if (start < simplefs_sb.data_start ||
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
        start < simplefs_sb.data_start ||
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
    uint32_t first;

    simplefs_bitmap_clear_all();
    for (uint32_t i = 0; i < simplefs_sb.data_start; i++) {
        simplefs_sector_set(i);
    }

    for (uint32_t i = 0; i < simplefs_sb.max_files; i++) {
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
        if (entry.start_sector < simplefs_sb.data_start ||
            entry.start_sector >= simplefs_sb.total_sectors ||
            entry.allocated_sectors > simplefs_sb.total_sectors - entry.start_sector) {
            return VFS_EIO;
        }
        status = simplefs_mark_run_used(entry.start_sector, entry.allocated_sectors);
        if (status != VFS_SUCCESS) {
            return status;
        }
    }

    /* The legacy next_free_sector field is only a hint. Rebuild the exact
     * allocation map in memory without rewriting the disk at mount. */
    return VFS_SUCCESS;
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

static int simplefs_read_entry(uint32_t index, struct simplefs_dir_entry *entry) {
    uint8_t sector[SECTOR_SIZE];
    uint32_t entries_per_sector = SECTOR_SIZE / sizeof(struct simplefs_dir_entry);
    uint32_t sector_lba = simplefs_sb.dir_start + (index / entries_per_sector);
    uint32_t sector_offset = (index % entries_per_sector) * sizeof(struct simplefs_dir_entry);

    if (!entry || index >= simplefs_sb.max_files) {
        return VFS_EINVAL;
    }

    if (simplefs_dev->read_sector(simplefs_dev, sector_lba, sector) != BLKDEV_SUCCESS) {
        return VFS_EIO;
    }

    memcpy(entry, sector + sector_offset, sizeof(*entry));
    return VFS_SUCCESS;
}

static int simplefs_flush(struct block_device *dev) {
    if (dev->flush && dev->flush(dev) != BLKDEV_SUCCESS) {
        return VFS_EIO;
    }
    return VFS_SUCCESS;
}

static int simplefs_write_entry(uint32_t index, const struct simplefs_dir_entry *entry) {
    uint8_t sector[SECTOR_SIZE];
    uint8_t before[SECTOR_SIZE];
    uint32_t entries_per_sector = SECTOR_SIZE / sizeof(struct simplefs_dir_entry);
    uint32_t sector_lba = simplefs_sb.dir_start + (index / entries_per_sector);
    uint32_t sector_offset = (index % entries_per_sector) * sizeof(struct simplefs_dir_entry);

    if (!entry || index >= simplefs_sb.max_files) {
        return VFS_EINVAL;
    }

    if (simplefs_dev->read_sector(simplefs_dev, sector_lba, sector) != BLKDEV_SUCCESS) {
        return VFS_EIO;
    }

    if (memcmp(sector + sector_offset, entry, sizeof(*entry)) == 0) {
        return VFS_SUCCESS;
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

    /* Success commits the name, mode and length, even if the old sectors
     * stay in use. A failed flush leaves the published version uncertain.
     * Stop access until a remount can rebuild the bitmap from stable data. */
    if (simplefs_flush(simplefs_dev) != VFS_SUCCESS) {
        simplefs_mounted = 0;
        return VFS_EIO;
    }

    return VFS_SUCCESS;
}

/* Read each directory sector at most once per search. A null name asks
 * for the first free slot. Nothing is cached across filesystem operations. */
static int simplefs_find_entry(const char *name, uint32_t *index_out,
                               struct simplefs_dir_entry *entry_out) {
    enum { PER_SECTOR = SECTOR_SIZE / sizeof(struct simplefs_dir_entry) };
    struct simplefs_dir_entry entries[PER_SECTOR];
    _Static_assert(sizeof(entries) == SECTOR_SIZE, "directory sector layout");
    _Static_assert(PER_SECTOR * SIMPLEFS_V1_DIR_SECTORS == SIMPLEFS_V1_MAX_FILES &&
                   PER_SECTOR * SIMPLEFS_DIR_SECTORS == SIMPLEFS_MAX_FILES,
                   "directory size");

    for (uint32_t i = 0; i < simplefs_sb.dir_sectors; i++) {
        uint32_t lba = simplefs_sb.dir_start + i;
        if (simplefs_dev->read_sector(simplefs_dev, lba, entries) != BLKDEV_SUCCESS) {
            return VFS_EIO;
        }
        for (uint32_t j = 0; j < PER_SECTOR; j++) {
            const struct simplefs_dir_entry *entry = &entries[j];
            if (name ? (!entry->used || strcmp(entry->name, name) != 0) : entry->used) {
                continue;
            }
            if (index_out) {
                *index_out = i * PER_SECTOR + j;
            }
            if (entry_out) {
                *entry_out = *entry;
            }
            return VFS_SUCCESS;
        }
    }
    return name ? VFS_ENOENT : VFS_ENOSPC;
}

static int simplefs_allocate_sectors(uint32_t count, uint32_t *start_out) {
    if (!start_out) {
        return VFS_EINVAL;
    }

    if (count == 0) {
        *start_out = 0;
        return VFS_SUCCESS;
    }

    if (count > simplefs_sb.total_sectors - simplefs_sb.data_start) {
        return VFS_ENOSPC;
    }

    for (uint32_t start = simplefs_sb.data_start;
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
            return VFS_SUCCESS;
        }

        start += run;
    }

    return VFS_ENOSPC;
}

/*
 * Construct the new contents one sector at a time. A fresh run needs the
 * entire file. An in-place append only touches the old tail and added sectors.
 * Preserve visible bytes, zero gaps and padding, and write each sector once.
 * A copy has no patch (count == 0).
 */
static int simplefs_write_data(const struct simplefs_dir_entry *old,
                               uint32_t start, uint32_t offset,
                               const uint8_t *data, uint32_t count) {
    uint8_t sector[SECTOR_SIZE];
    uint32_t end = offset + count;
    uint32_t size = end > old->size_bytes ? end : old->size_bytes;
    uint32_t first = start == old->start_sector ? old->size_bytes / SECTOR_SIZE : 0;

    for (uint32_t i = first; i < simplefs_sectors_for_bytes(size); i++) {
        uint32_t pos = i * SECTOR_SIZE;
        uint32_t keep = pos < old->size_bytes ?
                        simplefs_min_u32(SECTOR_SIZE, old->size_bytes - pos) : 0;

        if (keep && (offset > pos || end < pos + keep) &&
            simplefs_dev->read_sector(simplefs_dev, old->start_sector + i,
                                      sector) != BLKDEV_SUCCESS) {
            return VFS_EIO;
        }
        memset(sector + keep, 0, SECTOR_SIZE - keep);
        if (offset < pos + SECTOR_SIZE && end > pos) {
            uint32_t from = offset > pos ? offset : pos;
            uint32_t to = simplefs_min_u32(pos + SECTOR_SIZE, end);

            memcpy(sector + (from - pos), data + (from - offset), to - from);
        }
        if (simplefs_dev->write_sector(simplefs_dev, start + i, sector) != BLKDEV_SUCCESS) {
            return VFS_EIO;
        }
    }

    /* Publish a new start or length only after its contents are durable. */
    return size ? simplefs_flush(simplefs_dev) : VFS_SUCCESS;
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

    status = simplefs_mark_run_used(tail, extra);
    if (status == VFS_SUCCESS) {
        entry->allocated_sectors = required_sectors;
    }
    return status;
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

    simplefs_mounted = 0;
    if (simplefs_validate_dev(dev) != VFS_SUCCESS) {
        return VFS_EINVAL;
    }

    simplefs_dev = dev;
    simplefs_layout(dev->sector_count);

    memset(sector, 0, sizeof(sector));
    memcpy(sector, &simplefs_sb, sizeof(simplefs_sb));
    if (dev->write_sector(dev, 0, sector) != BLKDEV_SUCCESS) {
        return VFS_EIO;
    }

    memset(sector, 0, sizeof(sector));
    for (uint32_t i = 0; i < simplefs_sb.dir_sectors; i++) {
        if (dev->write_sector(dev, SIMPLEFS_DIR_START + i, sector) != BLKDEV_SUCCESS) {
            return VFS_EIO;
        }
    }

    if (simplefs_flush(dev) != VFS_SUCCESS ||
        simplefs_rebuild_allocation_map() != VFS_SUCCESS) {
        return VFS_EIO;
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

    /* Resolve a warm remount's pending writes before reading metadata. */
    if (simplefs_flush(dev) != VFS_SUCCESS ||
        dev->read_sector(dev, 0, sector) != BLKDEV_SUCCESS) {
        return VFS_EIO;
    }

    struct simplefs_superblock on_disk;
    memcpy(&on_disk, sector, sizeof(on_disk));
    simplefs_layout(dev->sector_count);
    /* Only the hint may vary. Never trust it for allocation. */
    if (on_disk.next_free_sector < simplefs_sb.data_start ||
        on_disk.next_free_sector > dev->sector_count) {
        return VFS_EIO;
    }
    on_disk.next_free_sector = simplefs_sb.next_free_sector;
    if (memcmp(&on_disk, &simplefs_sb, sizeof(on_disk)) != 0) {
        return VFS_EIO;
    }

    simplefs_dev = dev;
    if (simplefs_rebuild_allocation_map() != VFS_SUCCESS) {
        return VFS_EIO;
    }

    simplefs_mounted = 1;
    return VFS_SUCCESS;
}

static uint32_t simplefs_file_flags(uint32_t uid, uint32_t gid,
                                    uint32_t mode) {
    return FILE_MODE_TAG | (gid << 25) | (uid << 9) | mode;
}

static int simplefs_identity_valid(struct file_identity who) {
    return who.uid <= FILE_UID_MAX && who.gid <= FILE_GID_MAX &&
           !(who.supplementary & 1u);
}

/* Choose exactly one mode class. Membership never adds to owner rights. */
static int simplefs_allows(uint32_t flags, struct file_identity who,
                           uint32_t requested) {
    uint32_t mode = FILE_MODE(flags);
    uint32_t group = FILE_GID(flags);

    if (who.uid == FILE_UID(flags)) {
        mode >>= 6;
    } else if (group && (who.gid == group || (who.supplementary & (1ULL << group)))) {
        mode >>= 3;
    }
    return who.uid == 0 || (mode & requested) == requested;
}

int simplefs_check_exec(const char *path, struct file_identity who) {
    struct simplefs_file_info info;
    int status;

    if (!simplefs_identity_valid(who)) {
        return VFS_EINVAL;
    }
    status = simplefs_stat(path, &info);
    if (status != VFS_SUCCESS) {
        return status;
    }
    return simplefs_allows(info.flags, who, 1) ? VFS_SUCCESS : VFS_EPERM;
}

int simplefs_open(const char *path, uint32_t flags, struct simplefs_file_info *out) {
    return simplefs_open_as(path, flags, (struct file_identity){0}, out);
}

int simplefs_open_as(const char *path, uint32_t flags,
                     struct file_identity who, struct simplefs_file_info *out) {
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

    if (!simplefs_identity_valid(who)) {
        return VFS_EINVAL;
    }
    uint32_t requested = (flags & VFS_O_RDONLY ? 4u : 0u) |
                         (flags & (VFS_O_WRONLY | VFS_O_TRUNC) ? 2u : 0u);
    status = simplefs_find_entry(name, &index, &entry);
    if (status == VFS_ENOENT) {
        if ((flags & VFS_O_CREAT) == 0) {
            return VFS_ENOENT;
        }

        status = simplefs_find_entry(NULL, &index, NULL);
        if (status != VFS_SUCCESS) {
            return status;
        }

        memset(&entry, 0, sizeof(entry));
        entry.used = 1;
        entry.flags = simplefs_file_flags(who.uid, who.gid, 0644);
        simplefs_copy_name(entry.name, name);

        status = simplefs_write_entry(index, &entry);
        if (status != VFS_SUCCESS) {
            return status;
        }
    } else if (status != VFS_SUCCESS) {
        return status;
    } else if (!simplefs_allows(entry.flags, who, requested)) {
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
    struct simplefs_dir_entry old;
    struct simplefs_dir_entry entry;
    uint32_t index;
    uint32_t required;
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

    status = simplefs_find_entry(name, &index, &old);
    if (status != VFS_SUCCESS) {
        return status;
    }

    entry = old;
    if (offset + count > old.size_bytes) {
        entry.size_bytes = offset + count;
    }
    required = simplefs_sectors_for_bytes(entry.size_bytes);

    /* Never modify a published byte. Appends may extend the existing run. */
    if (offset >= old.size_bytes && required > old.allocated_sectors) {
        status = simplefs_extend_in_place(&entry, required);
    }
    if (offset < old.size_bytes || status == VFS_ENOSPC) {
        status = simplefs_allocate_sectors(required, &entry.start_sector);
        entry.allocated_sectors = required;
    }
    if (status != VFS_SUCCESS) {
        return status;
    }

    status = simplefs_write_data(&old, entry.start_sector, offset, buffer, count);
    if (status == VFS_SUCCESS) {
        status = simplefs_write_entry(index, &entry);
    }
    if (status == VFS_SUCCESS) {
        if (entry.start_sector != old.start_sector) {
            simplefs_mark_run_free(old.start_sector, old.allocated_sectors);
        }
        return (int)count;
    }

    /* Undo only our reservation. Uncertain commits already stopped the mount. */
    if (entry.start_sector != old.start_sector) {
        simplefs_mark_run_free(entry.start_sector, entry.allocated_sectors);
    } else {
        simplefs_mark_run_free(old.start_sector + old.allocated_sectors,
                               entry.allocated_sectors - old.allocated_sectors);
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
    return simplefs_copyfile_as(source, target, (struct file_identity){0});
}

/*
 * The old file keeps its sectors until all the new data is on disk. There is
 * no temporary filename to race with another process or to clean up on error.
 * As elsewhere, access is serialized and directory sectors must write atomically.
 */
int simplefs_copyfile_as(const char *source, const char *target,
                         struct file_identity who) {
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
    if (!simplefs_identity_valid(who) ||
        simplefs_normalize_path(source, source_name) != VFS_SUCCESS ||
        simplefs_normalize_path(target, target_name) != VFS_SUCCESS ||
        strcmp(source_name, target_name) == 0) {
        return VFS_EINVAL;
    }
    status = simplefs_find_entry(source_name, NULL, &src);
    if (status != VFS_SUCCESS) {
        return status;
    }
    if (!simplefs_allows(src.flags, who, 4)) {
        return VFS_EPERM;
    }
    status = simplefs_find_entry(target_name, &index, &dst);
    if (status == VFS_ENOENT) {
        status = simplefs_find_entry(NULL, &index, NULL);
        memset(&dst, 0, sizeof(dst));
        dst.used = 1;
        dst.flags = simplefs_file_flags(who.uid, who.gid, 0644);
        simplefs_copy_name(dst.name, target_name);
    } else if (status == VFS_SUCCESS &&
               !simplefs_allows(dst.flags, who, 2)) {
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
    status = simplefs_write_data(&src, start, 0, NULL, 0);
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
    if (index >= simplefs_sb.max_files) {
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
        for (uint32_t i = simplefs_sb.data_start; i < simplefs_sb.total_sectors;
             i++) {
            if (!simplefs_sector_is_used(i)) {
                free_count++;
            }
        }
    }
    *total_sectors = simplefs_mounted ? simplefs_sb.total_sectors : 0;
    *free_sectors = free_count;
}
