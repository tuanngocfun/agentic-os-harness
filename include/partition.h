#ifndef PARTITION_H
#define PARTITION_H

#include "blkdev.h"

/* MBR type used by the SimpleFS root partition (0x7F: experimental use). */
#define PARTITION_TYPE_SIMPLEFS 0x7F

/*
 * Find the first SimpleFS partition on `disk` and expose it as a block device
 * whose LBA 0 is the first sector of the partition. Returns NULL when the
 * partition table is missing, malformed, or has no SimpleFS entry.
 */
struct block_device *partition_open_simplefs(struct block_device *disk);

#endif
