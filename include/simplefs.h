#ifndef SIMPLEFS_H
#define SIMPLEFS_H

#include "blkdev.h"
#include "file_mode.h"
#include <stdint.h>

#define SIMPLEFS_MAGIC 0x31534653u
#define SIMPLEFS_NAME_MAX 32
#define SIMPLEFS_DIR_START 1
/* Version 1 remains the format for disks up to 2 MiB, including RAM disks. */
#define SIMPLEFS_V1_MAX_SECTORS 4096u
#define SIMPLEFS_V1_DIR_SECTORS 4
#define SIMPLEFS_V1_DATA_START (SIMPLEFS_DIR_START + SIMPLEFS_V1_DIR_SECTORS)
#define SIMPLEFS_V1_MAX_FILES 32
#define SIMPLEFS_MAX_SECTORS 16384u
#define SIMPLEFS_DIR_SECTORS 16
#define SIMPLEFS_MAX_FILES 128

struct simplefs_file_info {
    uint32_t start_sector;
    uint32_t size;
    uint32_t allocated_sectors;
    uint32_t flags;
};

int simplefs_format(struct block_device *dev);
int simplefs_mount(struct block_device *dev);
int simplefs_open(const char *path, uint32_t flags, struct simplefs_file_info *out);
int simplefs_open_as(const char *path, uint32_t flags, uint32_t uid,
                     uint32_t gid, struct simplefs_file_info *out);
int simplefs_check_exec(const char *path, uint32_t uid, uint32_t gid);
int simplefs_chmod(const char *path, uint32_t mode, uint32_t uid);
int simplefs_read(const char *path, uint32_t offset, void *buffer, uint32_t count);
int simplefs_write(const char *path, uint32_t offset, const void *buffer, uint32_t count);
int simplefs_unlink(const char *path);
int simplefs_unlink_as(const char *path, uint32_t uid);
/* Copy into a fresh extent and publish it with one directory write. */
int simplefs_copyfile(const char *source, const char *target);
int simplefs_copyfile_as(const char *source, const char *target,
                         uint32_t uid, uint32_t gid);
/* Directory slot `index`; an unused slot succeeds with an empty name. */
int simplefs_entry_at(uint32_t index, char *name_out,
                      struct simplefs_file_info *out);
void simplefs_usage(uint32_t *total_sectors, uint32_t *free_sectors);
int simplefs_stat(const char *path, struct simplefs_file_info *out);

#endif
