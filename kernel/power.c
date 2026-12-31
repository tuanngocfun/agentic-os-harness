#include "power.h"
#include "ata.h"
#include "io.h"
#include "serial.h"
#include <stdint.h>

#define KEYBOARD_COMMAND    0x64
#define KEYBOARD_BUSY       0x02
#define KEYBOARD_RESET_CPU  0xFE
#define RESET_POLL_LIMIT    100000u

/* ACPI PM1a control: SLP_EN with sleep type 0, which is S5 on QEMU's PIIX4. */
#define ACPI_PM1A_CONTROL   0x604
#define ACPI_POWER_OFF      0x2000

static __attribute__((noreturn)) void halt_forever(void) {
    while (1) {
        asm volatile("cli; hlt");
    }
}

static __attribute__((noreturn)) void reset_cpu(void) {
    const struct {
        uint16_t limit;
        uint32_t base;
    } __attribute__((packed)) empty_idt = {0, 0};

    serial_puts("SYSTEM_RESTART\n");
    for (uint32_t i = 0; i < RESET_POLL_LIMIT; i++) {
        if ((io_in8(KEYBOARD_COMMAND) & KEYBOARD_BUSY) == 0) {
            break;
        }
    }
    io_out8(KEYBOARD_COMMAND, KEYBOARD_RESET_CPU);
    for (uint32_t i = 0; i < RESET_POLL_LIMIT; i++) {
        (void)io_in8(KEYBOARD_COMMAND);
    }

    /* The controller did not answer: force a triple fault instead. */
    asm volatile("cli; lidt %0; int $0x03" : : "m"(empty_idt));
    halt_forever();
}

void power_shutdown(enum power_action action) {
    if (ata_flush_all() != BLKDEV_SUCCESS) {
        return;
    }
    if (action == POWER_RESTART) {
        reset_cpu();
    }
    serial_puts("SYSTEM_POWEROFF\n");
    io_out16(ACPI_PM1A_CONTROL, ACPI_POWER_OFF);
    /* Only reached on hardware without that port: safe to switch off now. */
    halt_forever();
}
