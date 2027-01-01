#include "console.h"
#include "io.h"
#include "process.h"
#include "serial.h"
#include "syscall.h"
#include "vga.h"
#include <stddef.h>
#include <stdint.h>

#define COM2                0x2F8
#define COM2_LSR            (COM2 + 5)
#define LSR_DATA_READY      0x01
#define LSR_TX_EMPTY        0x20
#define COM2_TX_POLL_LIMIT  100000u
#define COM2_RX_BURST       64

#define CONSOLE_QUEUE_SIZE  1024u

#define KEY_INTERRUPT       0x03
#define KEY_EOF             0x04
#define KEY_DELETE          0x7F

/* Lines the reader has not consumed yet, already terminated by Enter. */
static char queue[CONSOLE_QUEUE_SIZE];
static uint32_t queue_head;
static uint32_t queue_count;

/* The line being edited. It becomes readable only when it is committed. */
static char line[CONSOLE_LINE_MAX];
static uint32_t line_length;

static uint32_t foreground_pgid;
static int eof_pending;
static int active;
static int serial_present;
static int ready_announced;

static void com2_init(void) {
    io_out8(COM2 + 1, 0x00);
    io_out8(COM2 + 3, 0x80);
    io_out8(COM2 + 0, 0x01);
    io_out8(COM2 + 1, 0x00);
    io_out8(COM2 + 3, 0x03);
    io_out8(COM2 + 2, 0xC7);
    io_out8(COM2 + 4, 0x0B);

    /* The scratch register only holds a value when a UART is really there. */
    io_out8(COM2 + 7, 0x5A);
    serial_present = io_in8(COM2 + 7) == 0x5A;
}

static void com2_putc(char c) {
    if (!serial_present) {
        return;
    }
    for (uint32_t i = 0; i < COM2_TX_POLL_LIMIT; i++) {
        if (io_in8(COM2_LSR) & LSR_TX_EMPTY) {
            io_out8(COM2, (uint8_t)c);
            return;
        }
    }
}

static void console_putc(char c) {
    vga_putc(c);
    if (c == '\n') {
        com2_putc('\r');
    }
    com2_putc(c);
}

static void console_puts(const char *str) {
    while (*str) {
        console_putc(*str++);
    }
}

static void erase_last(void) {
    if (line_length > 0) {
        line_length--;
        console_puts("\b \b");
    }
}

/* Move the edited line to the read queue. Drops it whole if there is no room. */
static void commit_line(void) {
    if (line_length <= CONSOLE_QUEUE_SIZE - queue_count) {
        for (uint32_t i = 0; i < line_length; i++) {
            queue[(queue_head + queue_count) % CONSOLE_QUEUE_SIZE] = line[i];
            queue_count++;
        }
    }
    line_length = 0;
    process_wake_console_reader();
}

void console_init(void) {
    queue_head = 0;
    queue_count = 0;
    line_length = 0;
    foreground_pgid = 0;
    eof_pending = 0;
    ready_announced = 0;
    com2_init();
    active = 1;
}

int console_active(void) {
    return active;
}

int console_readable(void) {
    return queue_count != 0 || eof_pending;
}

void console_input(char c) {
    if (!active || !foreground_pgid) {
        return;
    }
    if (c == '\r') {
        c = '\n';
    }

    if (c == KEY_INTERRUPT) {
        console_puts("^C\n");
        line_length = 0;
        /*
         * A shell waiting at its prompt survives. It may already hold the start
         * of the line, after Ctrl-D, so the key goes along with the new line.
         */
        if (!process_interrupt_group(foreground_pgid)) {
            line[line_length++] = KEY_INTERRUPT;
            line[line_length++] = '\n';
            commit_line();
        }
        return;
    }
    if (c == KEY_EOF) {
        if (line_length == 0) {
            eof_pending = 1;
            process_wake_console_reader();
        } else {
            commit_line();
        }
        return;
    }
    if (c == '\b' || c == KEY_DELETE) {
        erase_last();
        return;
    }
    if (c == '\n') {
        console_putc('\n');
        line[line_length++] = '\n';
        commit_line();
        return;
    }
    if (c == '\t') {
        c = ' ';
    }
    /* Keep one slot free so Enter always fits. */
    if (c >= 32 && c < 127 && line_length < CONSOLE_LINE_MAX - 1) {
        line[line_length++] = c;
        console_putc(c);
    }
}

void console_poll_serial(void) {
    if (!active || !serial_present) {
        return;
    }
    for (int i = 0; i < COM2_RX_BURST; i++) {
        if ((io_in8(COM2_LSR) & LSR_DATA_READY) == 0) {
            return;
        }
        console_input((char)io_in8(COM2));
    }
}

int console_read(void *buffer, uint32_t count) {
    uint8_t *out = buffer;
    uint32_t done = 0;

    if (count == 0) {
        return 0;
    }
    if (queue_count == 0) {
        if (eof_pending) {
            eof_pending = 0;
            return 0;
        }
        if (!ready_announced) {
            /* Observed by the kernel: a user process is waiting for input. */
            ready_announced = 1;
            serial_puts("SHELL_READY\n");
        }
        return CONSOLE_WOULD_BLOCK;
    }

    /* Canonical mode: never return more than one line per read. */
    while (done < count && queue_count > 0) {
        char c = queue[queue_head];
        queue_head = (queue_head + 1) % CONSOLE_QUEUE_SIZE;
        queue_count--;
        out[done++] = (uint8_t)c;
        if (c == '\n') {
            break;
        }
    }
    return (int)done;
}

void console_write(const void *buffer, uint32_t count) {
    const char *bytes = buffer;

    for (uint32_t i = 0; i < count; i++) {
        console_putc(bytes[i]);
    }
}

void console_clear(void) {
    vga_clear();
    for (const char *seq = "\033[2J\033[H"; *seq; seq++) {
        com2_putc(*seq);
    }
}

/* A process owns the display for at most one foreground interval. */
static const struct process *graphics_owner;

int console_graphics_open(const struct process *proc) {
    if (!foreground_pgid || proc->pgid != foreground_pgid) {
        return SYSCALL_EPERM;
    }
    if (graphics_owner) {
        return SYSCALL_EBUSY;
    }
    int status = vga_begin_pixels();
    if (status == SYSCALL_SUCCESS) {
        graphics_owner = proc;
    }
    return status;
}

int console_graphics_owned(const struct process *proc) {
    return proc && proc == graphics_owner;
}

int console_graphics_close(const struct process *proc) {
    if (!console_graphics_owned(proc)) {
        return SYSCALL_EPERM;
    }
    vga_end_pixels();
    graphics_owner = NULL;
    return SYSCALL_SUCCESS;
}

void console_set_foreground(uint32_t pgid) {
    if (graphics_owner && graphics_owner->pgid != pgid) {
        (void)console_graphics_close(graphics_owner);
    }
    if (!pgid) {
        /* No queued input, edit buffer or Ctrl-D crosses a shell restart. */
        queue_head = queue_count = line_length = 0;
        eof_pending = 0;
    }
    foreground_pgid = pgid;
}

uint32_t console_get_foreground(void) {
    return foreground_pgid;
}
