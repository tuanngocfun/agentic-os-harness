#include "keyboard.h"
#include "console.h"
#include <stdint.h>

#define KEYBOARD_DATA_PORT 0x60
#define KEYBOARD_STATUS_PORT 0x64
#define KEYBOARD_BUFFER_SIZE 256

static inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    asm volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

static inline void outb(uint16_t port, uint8_t val) {
    asm volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

static char key_buffer[KEYBOARD_BUFFER_SIZE];
static volatile int buffer_head = 0;
static volatile int buffer_tail = 0;

static const char scancode_table[128] = {
    0,  27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b',
    '\t', 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n',
    0, 'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`',
    0, '\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', 0,
    '*', 0, ' ', 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
    0, 0, 0, 0, 0, 0, 0, 0
};

static const char shifted_table[128] = {
    0,  27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b',
    '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n',
    0, 'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~',
    0, '|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0,
    '*', 0, ' '
};

#define SCANCODE_EXTENDED   0xE0
#define SCANCODE_RELEASE    0x80
#define SCANCODE_CTRL       0x1D
#define SCANCODE_LSHIFT     0x2A
#define SCANCODE_RSHIFT     0x36
#define SCANCODE_CAPS       0x3A
#define SCANCODE_ENTER      0x1C
#define SCANCODE_SLASH      0x35

static int shift_down;
static int ctrl_down;
static int caps_on;
static int extended;

static void buffer_put(char c) {
    int next = (buffer_head + 1) % KEYBOARD_BUFFER_SIZE;
    if (next != buffer_tail) {
        key_buffer[buffer_head] = c;
        buffer_head = next;
    }
}

void keyboard_handler(void) {
    uint8_t scancode = inb(KEYBOARD_DATA_PORT);
    int was_extended = extended;
    uint8_t key = scancode & (uint8_t)~SCANCODE_RELEASE;
    int pressed = (scancode & SCANCODE_RELEASE) == 0;
    char c;

    extended = 0;
    if (scancode == SCANCODE_EXTENDED) {
        extended = 1;
        return;
    }
    if (key == SCANCODE_CTRL) {
        ctrl_down = pressed;
        return;
    }
    /* Navigation keys arrive wrapped in fake shifts; only honour real ones. */
    if ((key == SCANCODE_LSHIFT || key == SCANCODE_RSHIFT)) {
        if (!was_extended) {
            shift_down = pressed;
        }
        return;
    }
    if (!pressed ||
        (was_extended && key != SCANCODE_ENTER && key != SCANCODE_SLASH)) {
        return;
    }
    if (key == SCANCODE_CAPS) {
        caps_on = !caps_on;
        return;
    }

    c = shift_down && !was_extended ? shifted_table[key] : scancode_table[key];
    if (caps_on && c >= 'a' && c <= 'z') {
        c = (char)(c - 'a' + 'A');
    } else if (caps_on && c >= 'A' && c <= 'Z') {
        c = (char)(c - 'A' + 'a');
    }
    if (ctrl_down) {
        if (c >= 'a' && c <= 'z') {
            c = (char)(c - 'a' + 1);
        } else if (c >= 'A' && c <= 'Z') {
            c = (char)(c - 'A' + 1);
        } else {
            return;
        }
    }
    if (!c) {
        return;
    }
    if (console_active()) {
        console_input(c);
    } else {
        buffer_put(c);
    }
}

void keyboard_init(void) {
    buffer_head = 0;
    buffer_tail = 0;

    uint8_t status;
    inb(KEYBOARD_DATA_PORT);

    outb(0x64, 0xAE);

    outb(0x64, 0x20);
    status = inb(0x60);
    status |= 0x01;
    status &= ~0x10;
    outb(0x64, 0x60);
    outb(0x60, status);

    inb(KEYBOARD_DATA_PORT);
}

char keyboard_getchar(void) {
    while (buffer_head == buffer_tail) {
        asm volatile("hlt");
    }
    char c = key_buffer[buffer_tail];
    buffer_tail = (buffer_tail + 1) % KEYBOARD_BUFFER_SIZE;
    return c;
}

int keyboard_try_getchar(char *out) {
    if (!out || buffer_head == buffer_tail) {
        return 0;
    }
    *out = key_buffer[buffer_tail];
    buffer_tail = (buffer_tail + 1) % KEYBOARD_BUFFER_SIZE;
    return 1;
}
