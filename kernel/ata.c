#include "ata.h"
#include "io.h"
#include "timer.h"
#include "string.h"
#include <stddef.h>
#include <stdint.h>

/*
 * Polled LBA28 PIO driver for the two legacy IDE channels.
 *
 * Every wait is bounded: a disk that stops answering turns into BLKDEV_EIO
 * instead of hanging the kernel. Interrupts from the drives stay disabled
 * (nIEN). A split-phase read can overlap user code. The timer or caller
 * polls it, and a conflicting command drains it before selecting a drive.
 */

#define ATA_REG_DATA        0
#define ATA_REG_ERROR       1
#define ATA_REG_COUNT       2
#define ATA_REG_LBA0        3
#define ATA_REG_LBA1        4
#define ATA_REG_LBA2        5
#define ATA_REG_DRIVE       6
#define ATA_REG_STATUS      7
#define ATA_REG_COMMAND     7

#define ATA_STATUS_ERR      0x01
#define ATA_STATUS_DRQ      0x08
#define ATA_STATUS_DF       0x20
#define ATA_STATUS_BSY      0x80

#define ATA_CMD_READ        0x20
#define ATA_CMD_WRITE       0x30
#define ATA_CMD_FLUSH       0xE7
#define ATA_CMD_IDENTIFY    0xEC

#define ATA_CONTROL_NIEN    0x02
#define ATA_POLL_LIMIT      10000000u
#define ATA_LBA28_LIMIT     0x10000000u
#define ATA_WORDS           (SECTOR_SIZE / 2)

struct ata_drive {
    uint16_t io_base;
    uint16_t control;
    uint8_t slave;
    uint8_t present;
    uint8_t offline;
};

static struct ata_drive ata_drives[ATA_MAX_DRIVES];
static struct block_device ata_devices[ATA_MAX_DRIVES];

static void ata_settle(const struct ata_drive *drive) {
    /* Four alternate-status reads are the documented 400 ns settle delay. */
    for (int i = 0; i < 4; i++) {
        (void)io_in8(drive->control);
    }
}

static int ata_wait_idle(const struct ata_drive *drive) {
    for (uint32_t i = 0; i < ATA_POLL_LIMIT; i++) {
        if ((io_in8(drive->io_base + ATA_REG_STATUS) & ATA_STATUS_BSY) == 0) {
            return BLKDEV_SUCCESS;
        }
    }
    return BLKDEV_EIO;
}

static int ata_wait_data(const struct ata_drive *drive) {
    for (uint32_t i = 0; i < ATA_POLL_LIMIT; i++) {
        uint8_t status = io_in8(drive->io_base + ATA_REG_STATUS);
        if (status & ATA_STATUS_BSY) {
            continue;
        }
        if (status & (ATA_STATUS_ERR | ATA_STATUS_DF)) {
            return BLKDEV_EIO;
        }
        if (status & ATA_STATUS_DRQ) {
            return BLKDEV_SUCCESS;
        }
    }
    return BLKDEV_EIO;
}

static int ata_finish(const struct ata_drive *drive) {
    ata_settle(drive);
    if (ata_wait_idle(drive) != BLKDEV_SUCCESS) {
        return BLKDEV_EIO;
    }
    return (io_in8(drive->io_base + ATA_REG_STATUS) &
            (ATA_STATUS_ERR | ATA_STATUS_DF)) ? BLKDEV_EIO : BLKDEV_SUCCESS;
}

/* Serialized by the uniprocessor interrupt gates. A detached request still
 * owns the bus until its data is drained. Never keep a process pointer here. */
static struct {
    const struct ata_drive *drive;
    struct block_read *request;
    uint32_t started;
    int transferred;
} pending;

static void ata_receive(const struct ata_drive *drive, uint8_t *out) {
    for (uint32_t i = 0; i < ATA_WORDS; i++) {
        uint16_t word = io_in16(drive->io_base + ATA_REG_DATA);
        if (out) {
            out[i * 2] = (uint8_t)word;
            out[i * 2 + 1] = (uint8_t)(word >> 8);
        }
    }
}

static void ata_detach(struct block_read *request) {
    if (pending.request == request) {
        pending.request = NULL;
    }
}

static void ata_complete(int status) {
    if (pending.request) {
        pending.request->status = status;
        pending.request->detach = NULL;
    }
    pending.request = NULL;
    pending.drive = NULL;
}

static void ata_disable_channel(void) {
    /* A late sector could be mistaken for the next command. Leave both
     * devices on this channel offline until the next hardware reset. */
    for (int i = 0; i < ATA_MAX_DRIVES; i++) {
        if (ata_drives[i].io_base == pending.drive->io_base) {
            ata_drives[i].offline = 1;
        }
    }
    ata_complete(BLKDEV_EIO);
}

void ata_poll_read(void) {
    const struct ata_drive *drive = pending.drive;
    if (!drive) {
        return;
    }

    uint8_t status = io_in8(drive->io_base + ATA_REG_STATUS);
    if (!(status & ATA_STATUS_BSY)) {
        if (status & (ATA_STATUS_ERR | ATA_STATUS_DF)) {
            /* With DRQ still asserted, the channel is not safe to reuse. */
            if (status & ATA_STATUS_DRQ) {
                ata_disable_channel();
            } else {
                ata_complete(BLKDEV_EIO);
            }
            return;
        }
        if (!pending.transferred && (status & ATA_STATUS_DRQ)) {
            ata_receive(drive, pending.request ? pending.request->data : NULL);
            pending.transferred = 1;
            ata_settle(drive);
            status = io_in8(drive->io_base + ATA_REG_STATUS);
        }
        if (pending.transferred && !(status & (ATA_STATUS_BSY | ATA_STATUS_DRQ))) {
            ata_complete((status & (ATA_STATUS_ERR | ATA_STATUS_DF)) ?
                         BLKDEV_EIO : BLKDEV_SUCCESS);
            return;
        }
    }
    if (timer_get_ticks() - pending.started >= 500u) {
        ata_disable_channel();
    }
}

static int ata_select(const struct ata_drive *drive, uint8_t head_bits) {
    /* Timer ticks cannot advance inside a synchronous disk syscall. */
    for (uint32_t i = 0; pending.drive && i < ATA_POLL_LIMIT; i++) {
        ata_poll_read();
    }
    if (pending.drive) {
        ata_disable_channel();
    }
    if (drive->offline) {
        return BLKDEV_EIO;
    }
    if (ata_wait_idle(drive) != BLKDEV_SUCCESS) {
        return BLKDEV_EIO;
    }
    io_out8(drive->io_base + ATA_REG_DRIVE,
            (uint8_t)(0xE0 | (drive->slave << 4) | (head_bits & 0x0F)));
    ata_settle(drive);
    return ata_wait_idle(drive);
}

static int ata_issue(const struct ata_drive *drive, uint32_t lba,
                     uint8_t command) {
    if (ata_select(drive, (uint8_t)(lba >> 24)) != BLKDEV_SUCCESS) {
        return BLKDEV_EIO;
    }
    io_out8(drive->io_base + ATA_REG_COUNT, 1);
    io_out8(drive->io_base + ATA_REG_LBA0, (uint8_t)lba);
    io_out8(drive->io_base + ATA_REG_LBA1, (uint8_t)(lba >> 8));
    io_out8(drive->io_base + ATA_REG_LBA2, (uint8_t)(lba >> 16));
    io_out8(drive->io_base + ATA_REG_COMMAND, command);
    ata_settle(drive);
    return BLKDEV_SUCCESS;
}

static int ata_range_valid(const struct block_device *dev, uint32_t lba,
                           uint32_t count) {
    return count > 0 && lba < dev->sector_count &&
           count <= dev->sector_count - lba;
}

static int ata_start_read(struct block_device *dev, uint32_t lba,
                          struct block_read *request) {
    const struct ata_drive *drive = dev->private_data;

    if (!request || !ata_range_valid(dev, lba, 1)) {
        return BLKDEV_EINVAL;
    }
    if (ata_issue(drive, lba, ATA_CMD_READ) != BLKDEV_SUCCESS) {
        return BLKDEV_EIO;
    }
    request->status = BLKDEV_PENDING;
    request->detach = ata_detach;
    pending.request = request;
    pending.drive = drive;
    pending.transferred = 0;
    pending.started = timer_get_ticks();
    return BLKDEV_SUCCESS;
}

static int ata_read_sector(struct block_device *dev, uint32_t lba,
                           void *buffer) {
    const struct ata_drive *drive = dev->private_data;
    uint8_t *out = buffer;

    if (!buffer || !ata_range_valid(dev, lba, 1)) {
        return BLKDEV_EINVAL;
    }
    if (ata_issue(drive, lba, ATA_CMD_READ) != BLKDEV_SUCCESS ||
        ata_wait_data(drive) != BLKDEV_SUCCESS) {
        return BLKDEV_EIO;
    }
    ata_receive(drive, out);
    return ata_finish(drive);
}

static int ata_write_sector(struct block_device *dev, uint32_t lba,
                            const void *buffer) {
    const struct ata_drive *drive = dev->private_data;
    const uint8_t *in = buffer;

    if (!buffer || !ata_range_valid(dev, lba, 1)) {
        return BLKDEV_EINVAL;
    }
    if (ata_issue(drive, lba, ATA_CMD_WRITE) != BLKDEV_SUCCESS ||
        ata_wait_data(drive) != BLKDEV_SUCCESS) {
        return BLKDEV_EIO;
    }
    for (uint32_t i = 0; i < ATA_WORDS; i++) {
        io_out16(drive->io_base + ATA_REG_DATA,
                 (uint16_t)(in[i * 2] | (in[i * 2 + 1] << 8)));
    }
    return ata_finish(drive);
}

static int ata_read_sectors(struct block_device *dev, uint32_t lba,
                            uint32_t count, void *buffer) {
    if (!buffer || !ata_range_valid(dev, lba, count)) {
        return BLKDEV_EINVAL;
    }
    for (uint32_t i = 0; i < count; i++) {
        int status = ata_read_sector(dev, lba + i,
                                     (uint8_t *)buffer + i * SECTOR_SIZE);
        if (status != BLKDEV_SUCCESS) {
            return status;
        }
    }
    return BLKDEV_SUCCESS;
}

static int ata_write_sectors(struct block_device *dev, uint32_t lba,
                             uint32_t count, const void *buffer) {
    if (!buffer || !ata_range_valid(dev, lba, count)) {
        return BLKDEV_EINVAL;
    }
    for (uint32_t i = 0; i < count; i++) {
        int status = ata_write_sector(
            dev, lba + i, (const uint8_t *)buffer + i * SECTOR_SIZE);
        if (status != BLKDEV_SUCCESS) {
            return status;
        }
    }
    return BLKDEV_SUCCESS;
}

static int ata_identify(struct ata_drive *drive, uint32_t *sectors) {
    uint32_t low = 0;
    uint32_t high = 0;
    uint8_t status = io_in8(drive->io_base + ATA_REG_STATUS);

    /* 0xFF is a floating bus: nothing is attached to this channel. */
    if (status == 0xFF || ata_select(drive, 0) != BLKDEV_SUCCESS) {
        return 0;
    }
    io_out8(drive->io_base + ATA_REG_COUNT, 0);
    io_out8(drive->io_base + ATA_REG_LBA0, 0);
    io_out8(drive->io_base + ATA_REG_LBA1, 0);
    io_out8(drive->io_base + ATA_REG_LBA2, 0);
    io_out8(drive->io_base + ATA_REG_COMMAND, ATA_CMD_IDENTIFY);
    ata_settle(drive);

    if (io_in8(drive->io_base + ATA_REG_STATUS) == 0 ||
        ata_wait_idle(drive) != BLKDEV_SUCCESS) {
        return 0;
    }
    /* ATAPI and SATA bridges leave a signature here: not a plain ATA disk. */
    if (io_in8(drive->io_base + ATA_REG_LBA1) != 0 ||
        io_in8(drive->io_base + ATA_REG_LBA2) != 0 ||
        ata_wait_data(drive) != BLKDEV_SUCCESS) {
        return 0;
    }
    for (uint32_t i = 0; i < ATA_WORDS; i++) {
        uint16_t word = io_in16(drive->io_base + ATA_REG_DATA);
        if (i == 60) {
            low = word;
        } else if (i == 61) {
            high = word;
        }
    }
    *sectors = low | (high << 16);
    if (*sectors > ATA_LBA28_LIMIT) {
        *sectors = ATA_LBA28_LIMIT;
    }
    return *sectors != 0;
}

static int ata_flush(struct block_device *dev) {
    const struct ata_drive *drive = dev->private_data;

    if (ata_select(drive, 0) != BLKDEV_SUCCESS) {
        return BLKDEV_EIO;
    }
    io_out8(drive->io_base + ATA_REG_COMMAND, ATA_CMD_FLUSH);
    return ata_finish(drive);
}

int ata_init(void) {
    static const uint16_t bases[2] = {0x1F0, 0x170};
    static const uint16_t controls[2] = {0x3F6, 0x376};
    int found = 0;

    memset(ata_drives, 0, sizeof(ata_drives));
    memset(ata_devices, 0, sizeof(ata_devices));

    for (int i = 0; i < ATA_MAX_DRIVES; i++) {
        struct ata_drive *drive = &ata_drives[i];
        struct block_device *dev = &ata_devices[i];
        uint32_t sectors = 0;

        drive->io_base = bases[i / 2];
        drive->control = controls[i / 2];
        drive->slave = (uint8_t)(i % 2);
        io_out8(drive->control, ATA_CONTROL_NIEN);
        if (!ata_identify(drive, &sectors)) {
            continue;
        }

        drive->present = 1;
        memcpy(dev->name, "ata0", 5);
        dev->name[3] = (char)('0' + i);
        dev->type = BLKDEV_TYPE_ATA;
        dev->sector_count = sectors;
        dev->sector_size = SECTOR_SIZE;
        dev->read_sector = ata_read_sector;
        dev->write_sector = ata_write_sector;
        dev->read_sectors = ata_read_sectors;
        dev->write_sectors = ata_write_sectors;
        dev->start_read = ata_start_read;
        dev->flush = ata_flush;
        dev->private_data = drive;
        found++;
    }
    return found;
}

struct block_device *ata_get_device(int index) {
    if (index < 0 || index >= ATA_MAX_DRIVES || !ata_drives[index].present) {
        return NULL;
    }
    return &ata_devices[index];
}

int ata_flush_all(void) {
    int status = BLKDEV_SUCCESS;

    for (int i = 0; i < ATA_MAX_DRIVES; i++) {
        if (ata_drives[i].present && ata_flush(&ata_devices[i]) != BLKDEV_SUCCESS) {
            status = BLKDEV_EIO;
        }
    }
    return status;
}
