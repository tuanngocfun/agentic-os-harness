/* Exercise the actual PIO state machine with a deterministic port model.
 * This translation unit replaces port instructions, never the driver logic. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#define IO_H
static uint8_t io_in8(uint16_t port);
static void io_out8(uint16_t port, uint8_t value);
static uint16_t io_in16(uint16_t port);
static void io_out16(uint16_t port, uint16_t value);
#include "../kernel/ata.c"

#define BASE 0x1f0u
static uint32_t now, words, busy, commands, status_reads;
static uint8_t bus, after_data;
static int command_active;

uint32_t timer_get_ticks(void) {
    return now;
}

static uint8_t io_in8(uint16_t port) {
    if (port != BASE + ATA_REG_STATUS) {
        assert(port == 0x3f6);
        return bus;
    }
    status_reads++;
    if (busy) {
        busy--;
        return ATA_STATUS_BSY;
    }
    if (!(bus & (ATA_STATUS_BSY | ATA_STATUS_DRQ))) {
        command_active = 0;
    }
    return bus;
}

static void io_out8(uint16_t port, uint8_t value) {
    assert(!command_active);
    if (port == BASE + ATA_REG_COMMAND) {
        assert(value == ATA_CMD_READ || value == ATA_CMD_FLUSH);
        commands++;
        words = 0;
        command_active = 1;
        bus = value == ATA_CMD_READ ? ATA_STATUS_DRQ : 0;
    }
}

static uint16_t io_in16(uint16_t port) {
    assert(port == BASE && bus == ATA_STATUS_DRQ && words < ATA_WORDS);
    if (++words == ATA_WORDS) {
        bus = after_data;
    }
    return (uint16_t)(0xab00 | (words - 1));
}

static void io_out16(uint16_t port, uint16_t value) {
    (void)port;
    (void)value;
    abort();
}

int main(void) {
    struct ata_drive *drive = &ata_drives[0];
    struct block_read first = {0}, second = {0};
    struct block_device dev = {.private_data = drive, .sector_count = 8};
    drive->io_base = BASE;
    drive->control = 0x3f6;
    ata_drives[1].io_base = BASE;
    ata_drives[2].io_base = 0x170;

    assert(ata_start_read(&dev, 8, &first) == BLKDEV_EINVAL && commands == 0);
    assert(ata_start_read(&dev, 7, &first) == BLKDEV_SUCCESS);
    assert(commands == 1 && words == 0 && first.status == BLKDEV_PENDING);
    busy = 3;
    status_reads = 0;
    for (unsigned int i = 1; i <= 3; i++) {
        ata_poll_read();
        assert(status_reads == i && !words && first.status == BLKDEV_PENDING);
    }
    after_data = ATA_STATUS_BSY;
    ata_poll_read();
    assert(first.status == BLKDEV_PENDING && words == ATA_WORDS);
    after_data = bus = 0;
    ata_poll_read();
    assert(first.status == BLKDEV_SUCCESS && !first.detach && !pending.drive);
    for (unsigned int i = 0; i < ATA_WORDS; i++) {
        assert(first.data[2 * i] == i && first.data[2 * i + 1] == 0xab);
    }

    /* Conflicting commands must drain the old transfer before drive select. */
    assert(ata_start_read(&dev, 1, &first) == BLKDEV_SUCCESS);
    busy = 4;
    assert(ata_start_read(&dev, 2, &second) == BLKDEV_SUCCESS);
    assert(first.status == BLKDEV_SUCCESS && second.status == BLKDEV_PENDING);
    assert(ata_flush(&dev) == BLKDEV_SUCCESS && second.status == BLKDEV_SUCCESS);

    struct block_read *detached = malloc(sizeof(*detached));
    assert(detached && ata_start_read(&dev, 3, detached) == BLKDEV_SUCCESS);
    detached->detach(detached);
    free(detached);
    ata_poll_read();
    assert(words == ATA_WORDS && !pending.drive);
    assert(ata_start_read(&dev, 4, &first) == BLKDEV_SUCCESS);
    bus = ATA_STATUS_ERR;
    ata_poll_read();
    assert(!words && first.status == BLKDEV_EIO);
    after_data = ATA_STATUS_DF;
    assert(ata_start_read(&dev, 4, &first) == BLKDEV_SUCCESS);
    ata_poll_read();
    assert(words == ATA_WORDS && first.status == BLKDEV_EIO);

    /* An error that still requests a transfer must not be followed by
     * another command on either drive sharing this channel. */
    assert(ata_start_read(&dev, 4, &first) == BLKDEV_SUCCESS);
    bus = ATA_STATUS_ERR | ATA_STATUS_DRQ;
    ata_poll_read();
    assert(first.status == BLKDEV_EIO && !words && !pending.drive);
    assert(drive->offline && ata_drives[1].offline && !ata_drives[2].offline);
    assert(ata_flush(&dev) == BLKDEV_EIO);

    /* Reset the port model for a separate timeout with a wrapping clock. */
    drive->offline = ata_drives[1].offline = bus = command_active = 0;
    now = UINT32_MAX - 200;
    assert(ata_start_read(&dev, 5, &second) == BLKDEV_SUCCESS);
    bus = ATA_STATUS_BSY;
    now += 499;
    ata_poll_read();
    assert(second.status == BLKDEV_PENDING);
    now++;
    ata_poll_read();
    assert(second.status == BLKDEV_EIO && !second.detach);
    assert(drive->offline && ata_drives[1].offline && !ata_drives[2].offline);
    assert(ata_start_read(&dev, 5, &first) == BLKDEV_EIO);
    puts("ATA_READ_TEST_OK");
    return 0;
}
