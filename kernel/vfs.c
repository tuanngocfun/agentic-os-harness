#include "vfs.h"
#include "simplefs.h"
#include "string.h"
#include <stdint.h>

struct vfs_open_file {
    int used;
    uint32_t ref_count;
    char path[VFS_MAX_PATH];
    uint32_t flags;
    uint32_t offset;
};

static struct block_device *vfs_root_dev;
static int vfs_mounted;
static struct vfs_open_file vfs_open_files[VFS_MAX_OPEN_FILES];

static int vfs_flags_valid(uint32_t flags) {
    uint32_t access = flags & VFS_O_RDWR;
    uint32_t allowed = VFS_O_RDWR | VFS_O_CREAT | VFS_O_TRUNC;

    if ((flags & ~allowed) != 0) {
        return 0;
    }

    if (access == 0) {
        return 0;
    }

    if ((flags & VFS_O_TRUNC) && ((flags & VFS_O_WRONLY) == 0)) {
        return 0;
    }

    if ((flags & VFS_O_CREAT) && ((flags & VFS_O_WRONLY) == 0)) {
        return 0;
    }

    return 1;
}

static int vfs_copy_path(const char *path, char *out) {
    uint32_t i = 0;

    if (!path || !out) {
        return VFS_EINVAL;
    }

    while (path[i]) {
        if (i >= VFS_MAX_PATH - 1) {
            return VFS_EINVAL;
        }
        out[i] = path[i];
        i++;
    }

    out[i] = '\0';
    return VFS_SUCCESS;
}

static int vfs_alloc_fd(void) {
    for (int i = 0; i < VFS_MAX_OPEN_FILES; i++) {
        if (!vfs_open_files[i].used) {
            return i;
        }
    }
    return VFS_EMFILE;
}

static int vfs_fd_valid(int fd) {
    return fd >= 0 && fd < VFS_MAX_OPEN_FILES && vfs_open_files[fd].used;
}

static void vfs_clear_open_files(void) {
    memset(vfs_open_files, 0, sizeof(vfs_open_files));
}

int vfs_init(struct block_device *dev) {
    if (!dev || dev->sector_size != SECTOR_SIZE) {
        return VFS_EINVAL;
    }

    vfs_root_dev = dev;
    vfs_mounted = 0;
    vfs_clear_open_files();
    return VFS_SUCCESS;
}

int vfs_format(void) {
    if (!vfs_root_dev) {
        return VFS_EINVAL;
    }

    vfs_clear_open_files();
    vfs_mounted = 0;
    return simplefs_format(vfs_root_dev);
}

int vfs_mount(void) {
    int status;

    if (!vfs_root_dev) {
        return VFS_EINVAL;
    }

    status = simplefs_mount(vfs_root_dev);
    if (status != VFS_SUCCESS) {
        vfs_mounted = 0;
        return status;
    }

    vfs_mounted = 1;
    return VFS_SUCCESS;
}

int vfs_open(const char *path, uint32_t flags) {
    return vfs_open_as(path, flags, (struct file_identity){0});
}

int vfs_open_as(const char *path, uint32_t flags, struct file_identity who) {
    struct simplefs_file_info info;
    int fd;
    int status;
    char path_copy[VFS_MAX_PATH];

    if (!vfs_mounted) {
        return VFS_EIO;
    }

    if (!vfs_flags_valid(flags)) {
        return VFS_EINVAL;
    }

    status = vfs_copy_path(path, path_copy);
    if (status != VFS_SUCCESS) {
        return status;
    }

    fd = vfs_alloc_fd();
    if (fd < 0) {
        return fd;
    }

    status = simplefs_open_as(path_copy, flags, who, &info);
    if (status != VFS_SUCCESS) {
        return status;
    }

    vfs_open_files[fd].used = 1;
    vfs_open_files[fd].ref_count = 1;
    vfs_open_files[fd].flags = flags;
    vfs_open_files[fd].offset = 0;
    memcpy(vfs_open_files[fd].path, path_copy, VFS_MAX_PATH);
    return fd;
}

int vfs_start_read(int fd, uint32_t offset, uint32_t count,
                   struct vfs_read_request *request) {
    struct simplefs_file_info file;

    if (!vfs_fd_valid(fd) || !(vfs_open_files[fd].flags & VFS_O_RDONLY)) {
        return VFS_EBADF;
    }
    if (!request || !count || count > SECTOR_SIZE) {
        return VFS_EINVAL;
    }
    if (!vfs_mounted) {
        return VFS_EIO;
    }

    /* Resolve metadata synchronously while the mapping is stable. A later
     * disk command drains this read before it can reuse any sector. */
    int status = simplefs_stat(vfs_open_files[fd].path, &file);
    if (status < 0) {
        return status;
    }
    request->sector.detach = NULL;
    request->sector.status = BLKDEV_SUCCESS;
    request->first = offset % SECTOR_SIZE;
    if (offset >= file.size) {
        request->length = 0;
        return VFS_SUCCESS;
    }
    if (count > file.size - offset) {
        count = file.size - offset;
    }
    if (count > SECTOR_SIZE - request->first) {
        count = SECTOR_SIZE - request->first;
    }
    request->length = count;
    uint32_t lba = file.start_sector + offset / SECTOR_SIZE;
    if (vfs_root_dev->start_read) {
        status = vfs_root_dev->start_read(vfs_root_dev, lba, &request->sector);
    } else {
        /* A RAM disk has no pending transfer. */
        status = vfs_root_dev->read_sector(vfs_root_dev, lba, request->sector.data);
    }
    return status == BLKDEV_SUCCESS ? VFS_SUCCESS : VFS_EIO;
}

int vfs_read(int fd, void *buffer, uint32_t count) {
    int status;

    if (!vfs_fd_valid(fd)) {
        return VFS_EBADF;
    }

    if (!buffer && count > 0) {
        return VFS_EINVAL;
    }

    if ((vfs_open_files[fd].flags & VFS_O_RDONLY) == 0) {
        return VFS_EBADF;
    }

    status = simplefs_read(vfs_open_files[fd].path, vfs_open_files[fd].offset, buffer, count);
    if (status > 0) {
        vfs_open_files[fd].offset += (uint32_t)status;
    }

    return status;
}

int vfs_write(int fd, const void *buffer, uint32_t count) {
    int status;

    if (!vfs_fd_valid(fd)) {
        return VFS_EBADF;
    }

    if (!buffer && count > 0) {
        return VFS_EINVAL;
    }

    if ((vfs_open_files[fd].flags & VFS_O_WRONLY) == 0) {
        return VFS_EBADF;
    }

    status = simplefs_write(vfs_open_files[fd].path, vfs_open_files[fd].offset, buffer, count);
    if (status > 0) {
        vfs_open_files[fd].offset += (uint32_t)status;
    }

    return status;
}

int vfs_close(int fd) {
    if (!vfs_fd_valid(fd)) {
        return VFS_EBADF;
    }

    if (vfs_open_files[fd].ref_count > 1) {
        vfs_open_files[fd].ref_count--;
        return VFS_SUCCESS;
    }

    memset(&vfs_open_files[fd], 0, sizeof(vfs_open_files[fd]));
    return VFS_SUCCESS;
}

int vfs_retain(int fd) {
    if (!vfs_fd_valid(fd) || vfs_open_files[fd].ref_count == UINT32_MAX) {
        return VFS_EBADF;
    }

    vfs_open_files[fd].ref_count++;
    return VFS_SUCCESS;
}

void vfs_close_all(void) {
    vfs_clear_open_files();
}

int vfs_stat(const char *path, struct vfs_stat *out) {
    struct simplefs_file_info info;
    int status;

    if (!vfs_mounted) {
        return VFS_EIO;
    }

    if (!out) {
        return VFS_EINVAL;
    }

    status = simplefs_stat(path, &info);
    if (status != VFS_SUCCESS) {
        return status;
    }

    out->size = info.size;
    out->start_sector = info.start_sector;
    out->allocated_sectors = info.allocated_sectors;
    out->flags = info.flags;
    return VFS_SUCCESS;
}

int vfs_seek(int fd, int32_t offset, uint32_t whence) {
    struct simplefs_file_info info;
    uint32_t base;
    uint32_t distance;
    uint32_t target;
    int status;

    if (!vfs_fd_valid(fd)) {
        return VFS_EBADF;
    }
    status = simplefs_stat(vfs_open_files[fd].path, &info);
    if (status != VFS_SUCCESS) {
        return status;
    }

    switch (whence) {
        case VFS_SEEK_SET:
            base = 0;
            break;
        case VFS_SEEK_CUR:
            base = vfs_open_files[fd].offset;
            break;
        case VFS_SEEK_END:
            base = info.size;
            break;
        default:
            return VFS_EINVAL;
    }

    if (offset < 0) {
        distance = 0u - (uint32_t)offset;
        if (distance > base) {
            return VFS_EINVAL;
        }
        target = base - distance;
    } else {
        target = base + (uint32_t)offset;
        if (target < base) {
            return VFS_EINVAL;
        }
    }
    if (target > info.size) {
        return VFS_EINVAL;
    }
    vfs_open_files[fd].offset = target;
    return (int)target;
}

/* Removing or replacing a path would invalidate every open handle to it. */
static int vfs_check_target(const char *path, char *path_copy) {
    int status;

    if (!vfs_mounted) {
        return VFS_EIO;
    }
    status = vfs_copy_path(path, path_copy);
    if (status != VFS_SUCCESS) {
        return status;
    }
    for (int i = 0; i < VFS_MAX_OPEN_FILES; i++) {
        if (vfs_open_files[i].used &&
            strcmp(vfs_open_files[i].path, path_copy) == 0) {
            return VFS_EBUSY;
        }
    }
    return VFS_SUCCESS;
}

int vfs_check_exec(const char *path, struct file_identity who) {
    return vfs_mounted ? simplefs_check_exec(path, who) : VFS_EIO;
}

int vfs_chmod(const char *path, uint32_t mode, uint32_t uid) {
    return vfs_mounted ? simplefs_chmod(path, mode, uid) : VFS_EIO;
}

int vfs_unlink(const char *path) {
    return vfs_unlink_as(path, 0);
}

int vfs_unlink_as(const char *path, uint32_t uid) {
    char path_copy[VFS_MAX_PATH];
    int status = vfs_check_target(path, path_copy);

    return status == VFS_SUCCESS ? simplefs_unlink_as(path_copy, uid) : status;
}

int vfs_copyfile(const char *source, const char *target) {
    return vfs_copyfile_as(source, target, (struct file_identity){0});
}

int vfs_copyfile_as(const char *source, const char *target,
                    struct file_identity who) {
    char path_copy[VFS_MAX_PATH];
    int status = vfs_check_target(target, path_copy);

    return status == VFS_SUCCESS ?
        simplefs_copyfile_as(source, path_copy, who) : status;
}

int vfs_readdir(uint32_t index, char *name_out, struct vfs_stat *out) {
    struct simplefs_file_info info;
    int status;

    if (!vfs_mounted) {
        return VFS_EIO;
    }
    if (!name_out || !out) {
        return VFS_EINVAL;
    }
    status = simplefs_entry_at(index, name_out, &info);
    if (status != VFS_SUCCESS) {
        return status;
    }
    out->size = info.size;
    out->start_sector = info.start_sector;
    out->allocated_sectors = info.allocated_sectors;
    out->flags = info.flags;
    return VFS_SUCCESS;
}

void vfs_usage(uint32_t *total_sectors, uint32_t *free_sectors) {
    simplefs_usage(total_sectors, free_sectors);
}
