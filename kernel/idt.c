#include "idt.h"
#include "interrupt_frame.h"
#include "paging.h"
#include "process.h"
#include "scheduler.h"
#include "syscall.h"
#include "vm.h"
#include <stdint.h>
#include <stddef.h>

#define IDT_ENTRIES 256

struct idt_entry {
    uint16_t base_lo;
    uint16_t sel;
    uint8_t  always0;
    uint8_t  flags;
    uint16_t base_hi;
} __attribute__((packed));

struct idt_ptr {
    uint16_t limit;
    uint32_t base;
} __attribute__((packed));

static struct idt_entry idt[IDT_ENTRIES];
static struct idt_ptr idtp;

static inline void outb(uint16_t port, uint8_t val) {
    asm volatile("outb %0, %1" : : "a"(val), "Nd"(port));
}

static inline uint8_t inb(uint16_t port) {
    uint8_t ret;
    asm volatile("inb %1, %0" : "=a"(ret) : "Nd"(port));
    return ret;
}

void idt_set_gate(uint8_t num, uint32_t base, uint16_t sel, uint8_t flags) {
    idt[num].base_lo = base & 0xFFFF;
    idt[num].base_hi = (base >> 16) & 0xFFFF;
    idt[num].sel = sel;
    idt[num].always0 = 0;
    idt[num].flags = flags;
}

static void pic_remap(void) {
    outb(0x20, 0x11);
    outb(0xA0, 0x11);
    outb(0x21, 0x20);
    outb(0xA1, 0x28);
    outb(0x21, 0x04);
    outb(0xA1, 0x02);
    outb(0x21, 0x01);
    outb(0xA1, 0x01);
    outb(0x21, 0xFC);  // IRQ0 timer and IRQ1 keyboard enabled
    outb(0xA1, 0xFF);
}

void isr_handler(uint32_t interrupt) {
    if (interrupt >= 40) {
        outb(0xA0, 0x20);
    }
    outb(0x20, 0x20);
}

static void panic_putc(char c) {
    while (!(inb(0x3F8 + 5) & 0x20));
    outb(0x3F8, c);
}

static void panic_puts(const char *str) {
    while (*str) {
        panic_putc(*str++);
    }
}

static void panic_puthex(uint32_t val) {
    const char hex[] = "0123456789ABCDEF";
    for (int i = 28; i >= 0; i -= 4) {
        panic_putc(hex[(val >> i) & 0xF]);
    }
}

#ifdef ENABLE_PAGING_SELFTEST
volatile int page_fault_expected = 0;
volatile int page_fault_caught = 0;
volatile uint32_t page_fault_addr = 0;
volatile uint32_t page_fault_repair_virtual = 0;
volatile uint32_t page_fault_repair_physical = 0;
volatile uint32_t page_fault_repair_flags = 0;
#endif

uint32_t page_fault_dispatch(uint32_t frame_esp, uint32_t error_code) {
    struct interrupt_frame *frame = (struct interrupt_frame *)frame_esp;
    uint32_t fault_addr;

    asm volatile("mov %%cr2, %0" : "=r"(fault_addr));

#ifdef ENABLE_PAGING_SELFTEST
    if (page_fault_expected && page_fault_caught == 0) {
        page_fault_addr = fault_addr;
        if (fault_addr == page_fault_repair_virtual) {
            paging_map_page(page_fault_repair_virtual,
                            page_fault_repair_physical,
                            page_fault_repair_flags);
            page_fault_expected = 0;
        }
        page_fault_caught = 1;
        if (fault_addr == page_fault_repair_virtual) {
            return frame_esp;
        }
    }
#endif

#ifdef ENABLE_USERMODE_SELFTEST
    if (fault_addr == 0x00700000 && (error_code & 0x05) == 0x05) {
        panic_puts("PAGING_USER_SUPERVISOR_FAULT_OK\n");
    }
#endif

    if (frame && (frame->cs & 0x03) == 0x03 &&
        (error_code & VM_FAULT_USER)) {
        struct process *current = scheduler_get_current();
        enum vm_fault_result result =
            vm_handle_page_fault(current, fault_addr, error_code);

        if (result == VM_FAULT_HANDLED) {
            return frame_esp;
        }
        if (current) {
            uint32_t exit_code = VM_EXIT_PAGE_FAULT;
            if (result == VM_FAULT_GUARD) {
                exit_code = VM_EXIT_GUARD_PAGE;
            } else if (result == VM_FAULT_OOM) {
                exit_code = VM_EXIT_OOM;
            }
            process_mark_fault_exit(current, SIGSEGV, exit_code);
            return process_deliver_signals(scheduler_exit_current(frame_esp));
        }
    }

    exception_handler(14, error_code);
    return 0;
}

static uint32_t signal_for_vector(uint32_t vector) {
    switch (vector) {
        case 0:   /* divide error */
        case 7:   /* FPU use: this kernel does not save FPU state */
        case 16:  /* x87 error */
        case 19:  /* SIMD error */
            return SIGFPE;
        case 1:   /* debug */
        case 3:   /* breakpoint */
            return SIGTRAP;
        case 6:   /* invalid opcode */
            return SIGILL;
        default:
            return SIGSEGV;
    }
}

/*
 * Exceptions other than page faults. A fault in ring 3 is that program's
 * problem and ends only that program; a fault in ring 0 is a kernel bug and
 * still panics.
 */
uint32_t exception_dispatch(uint32_t frame_esp, uint32_t vector,
                            uint32_t error_code) {
    const struct interrupt_frame *frame =
        (const struct interrupt_frame *)frame_esp;
    struct process *current = scheduler_get_current();

    if (frame && (frame->cs & 0x03) == 0x03 && current) {
        process_mark_fault_exit(current, signal_for_vector(vector),
                                0x80000000u | vector);
        return process_deliver_signals(scheduler_exit_current(frame_esp));
    }

    exception_handler(vector, error_code);
    return 0;
}

/*
 * No FPU context is saved on a task switch, so FPU registers would leak data
 * between processes. With EM set every FPU instruction traps instead.
 */
static void fpu_disable(void) {
    uint32_t cr0;

    asm volatile("mov %%cr0, %0" : "=r"(cr0));
    cr0 |= 0x04u;
    cr0 &= ~0x02u;
    asm volatile("mov %0, %%cr0" : : "r"(cr0));
}

void exception_handler(uint32_t vector, uint32_t error_code) {
#ifdef ENABLE_PAGING_SELFTEST
    if (vector == 14 && page_fault_expected && page_fault_caught == 0) {
        asm volatile("mov %%cr2, %0" : "=r"(page_fault_addr));
        if (page_fault_addr == page_fault_repair_virtual) {
            paging_map_page(page_fault_repair_virtual,
                            page_fault_repair_physical,
                            page_fault_repair_flags);
            page_fault_expected = 0;
        }
        page_fault_caught = 1;
        if (page_fault_addr == page_fault_repair_virtual) {
            return;
        }
    }
#endif


    panic_puts("KERNEL_PANIC:0x");
    panic_puthex(vector);
    panic_puts(":0x");
    panic_puthex(error_code);

    if (vector == 14) {
        uint32_t fault_addr;
        asm volatile("mov %%cr2, %0" : "=r"(fault_addr));
        panic_puts(":0x");
        panic_puthex(fault_addr);
    }

    panic_puts("\n");

    while (1) {
        asm volatile("cli; hlt");
    }
}

void idt_init(void) {
    idtp.limit = sizeof(idt) - 1;
    idtp.base = (uint32_t)&idt;

    for (int i = 0; i < IDT_ENTRIES; i++) {
        idt_set_gate(i, 0, 0, 0);
    }

    pic_remap();

    extern const uint32_t exception_stub_table[32];
    extern void isr_stub_14(void);
    extern void isr_stub_32(void);
    extern void isr_stub_33(void);

    for (int vector = 0; vector < 32; vector++) {
        if (exception_stub_table[vector]) {
            /* Ring 3 may raise int3 itself; every other vector is CPU-only. */
            idt_set_gate((uint8_t)vector, exception_stub_table[vector], 0x08,
                         vector == 3 ? 0xEE : 0x8E);
        }
    }
    idt_set_gate(14, (uint32_t)isr_stub_14, 0x08, 0x8E);
    idt_set_gate(32, (uint32_t)isr_stub_32, 0x08, 0x8E);
    idt_set_gate(33, (uint32_t)isr_stub_33, 0x08, 0x8E);

    fpu_disable();
    asm volatile("lidt %0" : : "m"(idtp));
    asm volatile("sti");
}
