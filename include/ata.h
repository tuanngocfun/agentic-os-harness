#ifndef ATA_H
#define ATA_H

#include "blkdev.h"
#include <stdint.h>

#define ATA_MAX_DRIVES 4

/* Probe both legacy IDE channels. Returns the number of ATA disks found. */
int ata_init(void);
/* Drive index is probe order: primary master, primary slave, secondary... */
struct block_device *ata_get_device(int index);
/* Advance the outstanding PIO transfer without waiting for readiness. */
void ata_poll_read(void);
/* Commit the write cache of every probed disk. */
int ata_flush_all(void);

#endif
