/*
 * Misbehave on purpose. Each mode attacks the kernel from ring 3 in one way;
 * the only acceptable outcome is that this process dies and nothing else does.
 */
#include "ulib.h"

static __attribute__((noinline)) uint32_t recurse(uint32_t depth) {
    volatile char frame[1024];

    frame[0] = (char)depth;
    if (depth == 0xFFFFFFFFu) {
        return 0;
    }
    return recurse(depth + 1) + (uint32_t)frame[0];
}

int main(int argc, char **argv) {
    const char *mode = argc > 1 ? argv[1] : "";

    if (strcmp(mode, "divide") == 0) {
        asm volatile("xor %%edx, %%edx; mov $1, %%eax; xor %%ecx, %%ecx; "
                     "div %%ecx" : : : "eax", "ecx", "edx");
    } else if (strcmp(mode, "opcode") == 0) {
        asm volatile("ud2");
    } else if (strcmp(mode, "privileged") == 0) {
        asm volatile("cli");
    } else if (strcmp(mode, "port") == 0) {
        asm volatile("outb %%al, $0x64" : : "a"(0xFE));
    } else if (strcmp(mode, "breakpoint") == 0) {
        asm volatile("int3");
    } else if (strcmp(mode, "step") == 0) {
        asm volatile("pushf; orl $0x100, (%%esp); popf; nop" : : : "memory");
    } else if (strcmp(mode, "fpu") == 0) {
        asm volatile("fninit");
    } else if (strcmp(mode, "kernel-read") == 0) {
        (void)*(volatile uint32_t *)0x1000;
    } else if (strcmp(mode, "kernel-write") == 0) {
        *(volatile uint32_t *)0x1000 = 0;
    } else if (strcmp(mode, "code-write") == 0) {
        *(volatile uint32_t *)0x40000000 = 0;
    } else if (strcmp(mode, "null") == 0) {
        *(volatile uint32_t *)0 = 0;
    } else if (strcmp(mode, "stack") == 0) {
        return (int)recurse(0);
    } else if (strcmp(mode, "segments") == 0) {
        /*
         * Null data segments with the direction flag set, then spin: every
         * timer and keyboard interrupt now enters the kernel in that state.
         */
        asm volatile("xor %%eax, %%eax; mov %%ax, %%ds; mov %%ax, %%es; std; "
                     "mov $0x18000000, %%ecx; 1: dec %%ecx; jnz 1b; ud2"
                     : : : "eax", "ecx", "memory");
    } else {
        fprintf(STDERR, "usage: crash divide|opcode|privileged|port|"
                        "breakpoint|step|fpu|kernel-read|kernel-write|"
                        "code-write|null|stack|segments\n");
        return 1;
    }
    printf("crash: survived %s\n", mode);
    return 1;
}
