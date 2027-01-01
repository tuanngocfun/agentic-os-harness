#ifndef VFS_H
#define VFS_H

#include "blkdev.h"
#include "file_mode.h"
#include <stdint.h>

#define VFS_MAX_OPEN_FILES 16
#define VFS_MAX_PATH 64
#define VFS_MAX_NAME 32

#define VFS_O_RDONLY 0x0001
#define VFS_O_WRONLY 0x0002
#define VFS_O_RDWR   (VFS_O_RDONLY | VFS_O_WRONLY)
#define VFS_O_CREAT  0x0100
#define VFS_O_TRUNC  0x0200

#define VFS_SUCCESS 0
#define VFS_EINVAL  -1
#define VFS_ENOENT  -2
#define VFS_ENOSPC  -3
#define VFS_EIO     -4
#define VFS_EMFILE  -5
#define VFS_EBADF   -6
#define VFS_EEXIST  -7
#define VFS_EBUSY   -8
#define VFS_EPERM   -9

#define VFS_SEEK_SET 0
#define VFS_SEEK_CUR 1
#define VFS_SEEK_END 2

struct vfs_stat {
    uint32_t size;
    uint32_t start_sector;
    uint32_t allocated_sectors;
    uint32_t flags;
};

int vfs_init(struct block_device *dev);
int vfs_format(void);
int vfs_mount(void);
/* The unqualified calls run as root. Pass user credentials for user paths. */
int vfs_open(const char *path, uint32_t flags);
int vfs_open_as(const char *path, uint32_t flags, uint32_t uid, uint32_t gid);
int vfs_check_exec(const char *path, uint32_t uid, uint32_t gid);
int vfs_chmod(const char *path, uint32_t mode, uint32_t uid);
/* Positional read. No descriptor or user address is retained. */
struct vfs_read_request {
    struct block_read sector;
    uint32_t first;
    uint32_t length;
};
int vfs_start_read(int fd, uint32_t offset, uint32_t count,
                   struct vfs_read_request *request);
int vfs_read(int fd, void *buffer, uint32_t count);
int vfs_write(int fd, const void *buffer, uint32_t count);
int vfs_retain(int fd);
int vfs_close(int fd);
void vfs_close_all(void);
int vfs_stat(const char *path, struct vfs_stat *out);
/* New offset, or a negative error. Seeking past the end is rejected. */
int vfs_seek(int fd, int32_t offset, uint32_t whence);
/* Refuses with VFS_EBUSY while any descriptor still refers to the file. */
int vfs_unlink(const char *path);
int vfs_unlink_as(const char *path, uint32_t uid);
/* Replacing a file in use would redirect descriptors tracked by path. */
int vfs_copyfile(const char *source, const char *target);
int vfs_copyfile_as(const char *source, const char *target,
                    uint32_t uid, uint32_t gid);
/* Directory slot `index`; ENOENT marks the end, an empty name an unused slot. */
int vfs_readdir(uint32_t index, char *name_out, struct vfs_stat *out);
void vfs_usage(uint32_t *total_sectors, uint32_t *free_sectors);

#endif
