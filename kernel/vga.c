#include "vga.h"
#include "io.h"
#include "allocator.h"
#include "syscall.h"
#include <stddef.h>

#define VGA_WIDTH 80
#define VGA_HEIGHT 25
#define TEXT_MEMORY ((volatile uint16_t *)0xB8000)
static volatile uint16_t *text = TEXT_MEMORY;

enum vga_color {
    VGA_BLACK = 0,
    VGA_LIGHT_GREY = 7,
    VGA_WHITE = 15,
};

static uint16_t vga_entry(char c, uint8_t color) {
    return (uint16_t)((uint8_t)c | ((uint16_t)color << 8));
}

static uint8_t vga_color(enum vga_color fg, enum vga_color bg) {
    return fg | (bg << 4);
}

static size_t vga_row;
static size_t vga_col;
static uint8_t vga_attr;

static void vga_update_cursor(void) {
    if (text != TEXT_MEMORY) {
        return;
    }
    uint16_t position = (uint16_t)(vga_row * VGA_WIDTH + vga_col);

    io_out8(0x3D4, 0x0F);
    io_out8(0x3D5, (uint8_t)position);
    io_out8(0x3D4, 0x0E);
    io_out8(0x3D5, (uint8_t)(position >> 8));
}

void vga_init(void) {
    vga_row = 0;
    vga_col = 0;
    vga_attr = vga_color(VGA_LIGHT_GREY, VGA_BLACK);
    vga_clear();
}

void vga_clear(void) {
    for (size_t i = 0; i < VGA_WIDTH * VGA_HEIGHT; i++) {
        text[i] = vga_entry(' ', vga_attr);
    }
    vga_row = 0;
    vga_col = 0;
    vga_update_cursor();
}

static void vga_scroll(void) {
    for (size_t i = 0; i < VGA_WIDTH * (VGA_HEIGHT - 1); i++) {
        text[i] = text[i + VGA_WIDTH];
    }
    for (size_t i = VGA_WIDTH * (VGA_HEIGHT - 1); i < VGA_WIDTH * VGA_HEIGHT; i++) {
        text[i] = vga_entry(' ', vga_attr);
    }
    vga_row = VGA_HEIGHT - 1;
    vga_col = 0;
}

static void vga_put_cell(char c) {
    if (c == '\n') {
        vga_col = 0;
        vga_row++;
        if (vga_row >= VGA_HEIGHT) {
            vga_scroll();
        }
        return;
    }

    if (c == '\r') {
        vga_col = 0;
        return;
    }

    if (c == '\t') {
        do {
            vga_put_cell(' ');
        } while (vga_col % 8 != 0);
        return;
    }

    if (c == '\b') {
        if (vga_col > 0) {
            vga_col--;
        } else if (vga_row > 0) {
            vga_row--;
            vga_col = VGA_WIDTH - 1;
        }
        return;
    }

    text[vga_row * VGA_WIDTH + vga_col] = vga_entry(c, vga_attr);
    vga_col++;
    if (vga_col >= VGA_WIDTH) {
        vga_col = 0;
        vga_row++;
        if (vga_row >= VGA_HEIGHT) {
            vga_scroll();
        }
    }
}

void vga_putc(char c) {
    vga_put_cell(c);
    vga_update_cursor();
}

void vga_puts(const char *str) {
    while (*str) {
        vga_put_cell(*str++);
    }
    vga_update_cursor();
}

/*
 * Unchained 256-color VGA. A byte in each of four planes represents a
 * group of four pixels. Start at offset 16 KiB in each plane so the BIOS
 * font in plane 2 is never overwritten. CRTC addresses are in bytes.
 */
#define SEQ  0x3C4
#define CRTC 0x3D4
#define GC   0x3CE
#define ATTR 0x3C0
#define VGA_OFFSET 0x4000u
#define VGA_STRIDE (GFX_WIDTH / 4u)
#define PIXELS ((volatile uint8_t *)(0xA0000u + VGA_OFFSET))

struct vga_registers {
    uint8_t misc;
    uint8_t seq[5];
    uint8_t crtc[25];
    uint8_t gc[9];
    uint8_t attr[21];
};

struct text_screen {
    struct vga_registers regs;
    uint8_t palette[256 * 3];
    uint16_t cells[VGA_WIDTH * VGA_HEIGHT];
};

static struct text_screen *saved;

static const struct vga_registers mode_320x200 = {
    .misc = 0x63,
    .seq = {3, 1, 0x0F, 0, 6},
    .crtc = {
        0x5F, 0x4F, 0x50, 0x82, 0x54, 0x80, 0xBF, 0x1F,
        0, 0x41, 0, 0, VGA_OFFSET >> 8, VGA_OFFSET & 255, 0, 0,
        0x9C, 0x0E, 0x8F, 0x28, 0, 0x96, 0xB9, 0xE3, 0xFF
    },
    .gc = {0, 0, 0, 0, 0, 0x40, 5, 0x0F, 0xFF},
    .attr = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
             0x41, 0, 0x0F, 0, 0}
};

static void read_registers(uint16_t port, uint8_t *regs, unsigned count) {
    for (unsigned i = 0; i < count; i++) {
        io_out8(port, i);
        regs[i] = io_in8(port + 1);
    }
}

static void write_registers(uint16_t port, const uint8_t *regs, unsigned count) {
    for (unsigned i = 0; i < count; i++) {
        io_out8(port, i);
        io_out8(port + 1, regs[i]);
    }
}

static void select_attribute(uint8_t index) {
    (void)io_in8(0x3DA); /* Reset the index/data flip-flop. */
    io_out8(ATTR, index);
}

static void set_mode(const struct vga_registers *regs) {
    io_out8(0x3C2, regs->misc);
    write_registers(SEQ, regs->seq, sizeof(regs->seq));
    io_out8(CRTC, 0x11);  /* Unlock the timing registers before writing. */
    io_out8(CRTC + 1, 0);
    write_registers(CRTC, regs->crtc, sizeof(regs->crtc));
    write_registers(GC, regs->gc, sizeof(regs->gc));
    for (unsigned i = 0; i < sizeof(regs->attr); i++) {
        select_attribute(i);
        io_out8(ATTR, regs->attr[i]);
    }
}

int vga_begin_pixels(void) {
    uint8_t misc = io_in8(0x3CC);
    if (misc == 0xFF || !(misc & 1)) {
        return SYSCALL_EIO;
    }
    saved = kmalloc(sizeof(*saved));
    if (!saved) {
        return SYSCALL_ENOMEM;
    }
    for (unsigned i = 0; i < VGA_WIDTH * VGA_HEIGHT; i++) {
        saved->cells[i] = text[i];
    }
    text = saved->cells;
    struct vga_registers *regs = &saved->regs;
    regs->misc = misc;
    read_registers(SEQ, regs->seq, sizeof(regs->seq));
    read_registers(CRTC, regs->crtc, sizeof(regs->crtc));
    read_registers(GC, regs->gc, sizeof(regs->gc));
    for (unsigned i = 0; i < sizeof(regs->attr); i++) {
        select_attribute(i);
        regs->attr[i] = io_in8(ATTR + 1);
    }
    io_out8(0x3C7, 0);
    for (unsigned i = 0; i < sizeof(saved->palette); i++) {
        saved->palette[i] = io_in8(0x3C9);
    }

    set_mode(&mode_320x200);
    /* Start with all four planes selected. No previous owner's pixels. */
    for (unsigned i = 0; i < VGA_STRIDE * GFX_HEIGHT; i++) {
        PIXELS[i] = 0;
    }
    io_out8(0x3C8, 0);
    for (unsigned i = 0; i < 256; i++) {
        io_out8(0x3C9, (i >> 5) * 9);
        io_out8(0x3C9, ((i >> 2) & 7) * 9);
        io_out8(0x3C9, (i & 3) * 21);
    }
    select_attribute(0x20); /* Enable display output. */
    return SYSCALL_SUCCESS;
}

void vga_blit(uint32_t x, uint32_t y, uint32_t width, uint32_t height,
              const uint8_t *pixels) {
    /* Write all pixels in one plane before selecting the next. This costs
     * at most five port writes even for a full screen. */
    io_out8(SEQ, 2);
    for (uint32_t first = 0; first < 4 && first < width; first++) {
        io_out8(SEQ + 1, 1u << ((x + first) & 3));
        for (uint32_t row = 0; row < height; row++) {
            volatile uint8_t *out = PIXELS + (y + row) * VGA_STRIDE + (x + first) / 4;
            for (uint32_t col = first; col < width; col += 4) {
                *out++ = pixels[row * width + col];
            }
        }
    }
}

void vga_end_pixels(void) {
    select_attribute(0);
    set_mode(&saved->regs);
    io_out8(0x3C8, 0);
    for (unsigned i = 0; i < sizeof(saved->palette); i++) {
        io_out8(0x3C9, saved->palette[i]);
    }
    text = TEXT_MEMORY;
    for (unsigned i = 0; i < VGA_WIDTH * VGA_HEIGHT; i++) {
        text[i] = saved->cells[i];
    }
    vga_update_cursor();
    select_attribute(0x20);
    kfree(saved);
    saved = NULL;
}
