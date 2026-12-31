#ifndef BLKDEV_H
#define BLKDEV_H

#include <stdint.h>

#define SECTOR_SIZE 512
#define BLKDEV_MAX_NAME 32

typedef enum {
    BLKDEV_TYPE_RAMDISK,
    BLKDEV_TYPE_ATA,
    BLKDEV_TYPE_VIRTIO
} blkdev_type_t;

/* One sector, owned by the submitter until completion or detachment.
 * A driver may keep this address only while status is BLKDEV_PENDING. */
struct block_read {
    int status;
    void (*detach)(struct block_read *request);
    uint8_t data[SECTOR_SIZE];
};

struct block_device {
    char name[BLKDEV_MAX_NAME];
    blkdev_type_t type;
    uint32_t sector_count;
    uint32_t sector_size;

    // Operations
    int (*read_sector)(struct block_device *dev, uint32_t lba, void *buffer);
    int (*write_sector)(struct block_device *dev, uint32_t lba, const void *buffer);
    int (*read_sectors)(struct block_device *dev, uint32_t lba, uint32_t count, void *buffer);
    int (*write_sectors)(struct block_device *dev, uint32_t lba, uint32_t count, const void *buffer);

    /* Optional split-phase read. Completion never needs a user address. */
    int (*start_read)(struct block_device *dev, uint32_t lba, struct block_read *request);

    // Order writes on persistent media. A RAM disk may omit this.
    int (*flush)(struct block_device *dev);

    // Private data
    void *private_data;
};

// Block device errors
#define BLKDEV_PENDING 1
#define BLKDEV_SUCCESS 0
#define BLKDEV_ERROR -1
#define BLKDEV_EINVAL -2  // Invalid parameter
#define BLKDEV_EIO -3     // I/O error

#endif
