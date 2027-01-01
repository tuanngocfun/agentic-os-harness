#include "ulib.h"

/* An 8-color brush over a sunset. Each input line traces a path. */
static const uint8_t colors[] = {0xFF, 0xE0, 0xF0, 0xFC, 0x1C, 0x1F, 0x83, 0x00};

/* Five-bit rows for the on-screen controls. The VGA BIOS text font is
 * unavailable to user code in pixel mode. */
static int controls(void) {
    static const uint8_t glyphs[][7] = {
        ['-'] = {0,0,0,31,0,0,0},      ['1'] = {4,12,4,4,4,4,14},
        ['8'] = {14,17,17,14,17,17,14}, ['A'] = {14,17,17,31,17,17,17},
        ['B'] = {30,17,17,30,17,17,30}, ['C'] = {15,16,16,16,16,16,15},
        ['D'] = {30,17,17,17,17,17,30}, ['E'] = {31,16,16,30,16,16,31},
        ['I'] = {14,4,4,4,4,4,14},     ['K'] = {17,18,20,24,20,18,17},
        ['L'] = {16,16,16,16,16,16,31}, ['M'] = {17,27,21,21,17,17,17},
        ['N'] = {17,25,21,21,19,17,17}, ['O'] = {14,17,17,17,17,17,14},
        ['R'] = {30,17,17,30,20,18,17}, ['S'] = {15,16,16,14,1,1,30},
        ['T'] = {31,4,4,4,4,4,4},      ['V'] = {17,17,17,17,17,10,4},
        ['W'] = {17,17,17,21,21,21,10}, ['X'] = {17,17,10,4,10,17,17}
    };
    static const char help[] = "WASD MOVE  1-8 INK  C CLEAR  ENTER DRAW  BLANK EXIT";
    _Static_assert((sizeof(help) - 1) * 6 <= GFX_WIDTH, "control line must fit");
    uint8_t row[GFX_WIDTH];
    for (unsigned y = 0; y < 15; y++) {
        memset(row, 0x22, sizeof(row));
        if (y >= 4 && y < 11) {
            unsigned x = (GFX_WIDTH - (sizeof(help) - 1) * 6) / 2;
            for (unsigned i = 0; help[i]; i++, x += 6) {
                uint8_t bits = glyphs[(unsigned)help[i]][y - 4];
                for (unsigned j = 0; j < 5; j++) {
                    if (bits & (16u >> j)) {
                        row[x + j] = 0xFF;
                    }
                }
            }
        }
        if (gfx_blit(0, y, sizeof(row), 1, row) < 0) {
            return -1;
        }
    }
    return 0;
}

static int landscape(void) {
    uint8_t row[GFX_WIDTH];
    for (int y = 15; y < 184; y++) {
        for (int x = 0; x < (int)GFX_WIDTH; x++) {
            int dx = x - 208, dy = y - 76;
            int ridge = x < 80 ? 111 - x / 2 : 71 + (x - 80) / 2;
            int hill = x < 273 ? 82 + (273 - x) / 3 : 82 + (x - 273) / 2;
            uint8_t sky = y < 30 ? 0x47 : y < 60 ? 0x8B : y < 90 ? 0xCB : 0xF1;
            if (dx * dx + dy * dy <= 27 * 27) {
                sky = 0xFE;
            }
            if (y >= ridge || y >= hill) {
                sky = 0x22;
            }
            if (y >= 115) {
                int shimmer = (y * 137 % 23) - 11;
                int reflection = dx + shimmer;
                sky = (reflection * reflection < 500 && y % 4 == 0) ? 0xF1 :
                      (y < 139 ? 0x6B : y < 160 ? 0x2F : 0x27);
            }
            row[x] = sky;
        }
        if (gfx_blit(0, y, sizeof(row), 1, row) < 0) {
            return -1;
        }
    }
    return 0;
}

static int palette(unsigned brush) {
    uint8_t swatch[40 * 16];
    for (unsigned i = 0; i < sizeof(colors); i++) {
        memset(swatch, colors[i], sizeof(swatch));
        if (i == brush) {
            memset(swatch, 0, 80);
            memset(swatch + 80, 0xFF, 80);
        }
        if (gfx_blit(i * 40, 184, 40, 16, swatch) < 0) {
            return -1;
        }
    }
    return 0;
}

int main(void) {
    char line[256];
    uint8_t stamp[5 * 5];
    int x = 157, y = 90;
    unsigned brush = 0;

    printf("paint: WASD moves and draws, 1-8 picks a color, c clears.\n"
           "Press Enter after each path. An empty line quits.\n");
    int result = gfx_open();
    if (result < 0) {
        report("paint", "VGA", result);
        return 1;
    }
    memset(stamp, colors[brush], sizeof(stamp));
    if (controls() || landscape() || palette(brush) || gfx_blit(x, y, 5, 5, stamp)) {
        return 1;
    }
    for (;;) {
        printf("brush %u at %d,%d\n", brush + 1, x, y);
        int n = read(STDIN, line, sizeof(line));
        if (n <= 0 || line[0] == '\n') {
            return gfx_close() < 0;
        }
        for (int i = 0; i < n; i++) {
            char key = line[i];
            if (key >= 'A' && key <= 'Z') {
                key += 'a' - 'A';
            }
            if (key >= '1' && key <= '8') {
                brush = key - '1';
                if (palette(brush)) {
                    return 1;
                }
            } else if (key == 'c') {
                uint8_t row[GFX_WIDTH] = {0};
                for (int j = 15; j < 184; j++) {
                    if (gfx_blit(0, j, GFX_WIDTH, 1, row) < 0) {
                        return 1;
                    }
                }
            } else if (key == 'w' && y >= 19) {
                y -= 4;
            } else if (key == 's' && y + 9 <= 184) {
                y += 4;
            } else if (key == 'a' && x >= 4) {
                x -= 4;
            } else if (key == 'd' && x + 9 <= (int)GFX_WIDTH) {
                x += 4;
            } else {
                continue;
            }
            memset(stamp, colors[brush], sizeof(stamp));
            if (gfx_blit(x, y, 5, 5, stamp) < 0) {
                return 1;
            }
        }
    }
}
