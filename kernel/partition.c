#include "partition.h"
#include "string.h"
#include <stddef.h>
#include <stdint.h>

#define MBR_TABLE_OFFSET    446
#define MBR_ENTRY_SIZE      16
#define MBR_ENTRY_COUNT     4
#define MBR_ENTRY_TYPE      4
#define MBR_ENTRY_LBA       8
#define MBR_ENTRY_SECTORS   12

struct partition {
    struct block_device *disk;
    uint32_t start;
};

static struct partition root_partition;
static struct block_device root_device;

static uint32_t read_le32(const uint8_t *bytes) {
    return (uint32_t)bytes[0] | ((uint32_t)bytes[1] << 8) |
           ((uint32_t)bytes[2] << 16) | ((uint32_t)bytes[3] << 24);
}

static int partition_range_valid(const struct block_device *dev, uint32_t lba,
                                 uint32_t count) {
    return count > 0 && lba < dev->sector_count &&
           count <= dev->sector_count - lba;
}

static int partition_read_sector(struct block_device *dev, uint32_t lba,
                                 void *buffer) {
    const struct partition *part = dev->private_data;

    if (!partition_range_valid(dev, lba, 1)) {
        return BLKDEV_EINVAL;
    }
    return part->disk->read_sector(part->disk, part->start + lba, buffer);
}

static int partition_start_read(struct block_device *dev, uint32_t lba,
                                struct block_read *request) {
    const struct partition *part = dev->private_data;

    if (!partition_range_valid(dev, lba, 1)) {
        return BLKDEV_EINVAL;
    }
    return part->disk->start_read(part->disk, part->start + lba, request);
}

static int partition_write_sector(struct block_device *dev, uint32_t lba,
                                  const void *buffer) {
    const struct partition *part = dev->private_data;

    if (!partition_range_valid(dev, lba, 1)) {
        return BLKDEV_EINVAL;
    }
    return part->disk->write_sector(part->disk, part->start + lba, buffer);
}

static int partition_read_sectors(struct block_device *dev, uint32_t lba,
                                  uint32_t count, void *buffer) {
    const struct partition *part = dev->private_data;

    if (!partition_range_valid(dev, lba, count)) {
        return BLKDEV_EINVAL;
    }
    return part->disk->read_sectors(part->disk, part->start + lba, count,
                                    buffer);
}

static int partition_write_sectors(struct block_device *dev, uint32_t lba,
                                   uint32_t count, const void *buffer) {
    const struct partition *part = dev->private_data;

    if (!partition_range_valid(dev, lba, count)) {
        return BLKDEV_EINVAL;
    }
    return part->disk->write_sectors(part->disk, part->start + lba, count,
                                     buffer);
}

static int partition_flush(struct block_device *dev) {
    const struct partition *part = dev->private_data;

    return part->disk->flush(part->disk);
}

struct block_device *partition_open_simplefs(struct block_device *disk) {
    uint8_t mbr[SECTOR_SIZE];

    if (!disk || disk->read_sector(disk, 0, mbr) != BLKDEV_SUCCESS ||
        mbr[510] != 0x55 || mbr[511] != 0xAA) {
        return NULL;
    }

    for (int i = 0; i < MBR_ENTRY_COUNT; i++) {
        const uint8_t *entry = mbr + MBR_TABLE_OFFSET + i * MBR_ENTRY_SIZE;
        uint32_t start = read_le32(entry + MBR_ENTRY_LBA);
        uint32_t sectors = read_le32(entry + MBR_ENTRY_SECTORS);

        if (entry[MBR_ENTRY_TYPE] != PARTITION_TYPE_SIMPLEFS) {
            continue;
        }
        /* Sector 0 holds the MBR itself, so a partition can never start there. */
        if (start == 0 || sectors == 0 || start >= disk->sector_count ||
            sectors > disk->sector_count - start) {
            continue;
        }

        root_partition.disk = disk;
        root_partition.start = start;
        root_device = *disk;
        root_device.sector_count = sectors;
        root_device.read_sector = partition_read_sector;
        root_device.write_sector = partition_write_sector;
        root_device.read_sectors = partition_read_sectors;
        root_device.write_sectors = partition_write_sectors;
        root_device.start_read = disk->start_read ? partition_start_read : NULL;
        root_device.flush = disk->flush ? partition_flush : NULL;
        root_device.private_data = &root_partition;
        return &root_device;
    }
    return NULL;
}
