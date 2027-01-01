#ifndef VGA_H
#define VGA_H

#include <stdint.h>

void vga_init(void);
void vga_putc(char c);
void vga_puts(const char *str);
void vga_clear(void);

/* The console controls the lifetime of the pixel display. Text written while
 * it is active goes to a shadow page and becomes visible on restoration. */
int vga_begin_pixels(void);
void vga_blit(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
              const uint8_t *pixels);
void vga_end_pixels(void);

#endif
