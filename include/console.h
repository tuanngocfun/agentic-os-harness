#ifndef CONSOLE_H
#define CONSOLE_H

#include <stdint.h>

#define CONSOLE_LINE_MAX   256u
#define CONSOLE_WOULD_BLOCK (-2)

/*
 * The user console: keyboard and COM2 in, VGA and COM2 out.
 *
 * COM1 is deliberately not reachable from here. It carries the kernel's
 * trusted evidence markers, which ring-3 output must never be able to forge.
 */
void console_init(void);
int console_active(void);
int console_readable(void);

/* One input byte, from interrupt context (interrupts disabled). */
void console_input(char c);
/* Drain the COM2 receiver. Called from the timer interrupt. */
void console_poll_serial(void);

/* Returns bytes read, 0 at end of file, or CONSOLE_WOULD_BLOCK. */
int console_read(void *buffer, uint32_t count);
void console_write(const void *buffer, uint32_t count);
void console_clear(void);

struct process;
int console_graphics_open(const struct process *proc);
int console_graphics_owned(const struct process *proc);
int console_graphics_close(const struct process *proc);

/* Foreground process group; Ctrl-C and terminal reads are limited to it. */
void console_set_foreground(uint32_t pgid);
uint32_t console_get_foreground(void);

#endif
