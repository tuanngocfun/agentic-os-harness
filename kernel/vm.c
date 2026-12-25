#include "vm.h"
#include "frame.h"
#include "paging.h"
#include "process.h"
#include "string.h"
#include "syscall.h"
#include <stdint.h>

static uint32_t page_align_down(uint32_t value) {
    return value & ~(VM_PAGE_SIZE - 1);
}

static int is_stack_guard_fault(const struct process *proc,
                                uint32_t fault_addr) {
    uint32_t floor = process_stack_floor(proc);

    return fault_addr >= floor - VM_PAGE_SIZE && fault_addr < floor;
}

/* Heap below brk, or the growable part of the stack: zero-filled on demand. */
static int is_demand_page(const struct process *proc, uint32_t addr) {
    return (addr >= proc->heap_start && addr < proc->heap_end) ||
           (addr >= process_stack_floor(proc) && addr < USER_STACK_BOTTOM);
}

static enum vm_fault_result demand_map_page(struct process *proc,
                                                  uint32_t page) {
    uint32_t phys = frame_alloc();

    if (!phys) {
        return VM_FAULT_OOM;
    }
    if (!paging_map_page_in_directory(proc->cr3, page, phys,
                                      PAGE_PRESENT | PAGE_WRITABLE | PAGE_USER)) {
        frame_release(phys);
        return VM_FAULT_OOM;
    }

    memset((void *)page, 0, VM_PAGE_SIZE);
    return VM_FAULT_HANDLED;
}

enum vm_fault_result vm_prepare_user_write_page(struct process *proc,
                                                uint32_t page) {
    uint32_t flags;

    if (!proc || !proc->cr3 || (page & (VM_PAGE_SIZE - 1)) != 0 ||
        page < USER_SPACE_START || page >= USER_SPACE_END ||
        is_stack_guard_fault(proc, page)) {
        return VM_FAULT_FATAL;
    }

    flags = paging_get_page_flags_in_directory(proc->cr3, page);
    if ((flags & (PAGE_PRESENT | PAGE_USER | PAGE_WRITABLE)) ==
        (PAGE_PRESENT | PAGE_USER | PAGE_WRITABLE)) {
        return VM_FAULT_HANDLED;
    }
    if ((flags & (PAGE_PRESENT | PAGE_USER | PAGE_COW)) ==
        (PAGE_PRESENT | PAGE_USER | PAGE_COW)) {
        return paging_resolve_cow_fault(proc->cr3, page) ?
            VM_FAULT_HANDLED : VM_FAULT_OOM;
    }
    if ((flags & PAGE_PRESENT) == 0 && is_demand_page(proc, page)) {
        return demand_map_page(proc, page);
    }
    return VM_FAULT_FATAL;
}

enum vm_fault_result vm_prepare_user_read_page(struct process *proc,
                                               uint32_t page) {
    uint32_t flags;

    if (!proc || !proc->cr3 || (page & (VM_PAGE_SIZE - 1)) != 0 ||
        page < USER_SPACE_START || page >= USER_SPACE_END) {
        return VM_FAULT_FATAL;
    }
    flags = paging_get_page_flags_in_directory(proc->cr3, page);
    if ((flags & (PAGE_PRESENT | PAGE_USER)) == (PAGE_PRESENT | PAGE_USER)) {
        return VM_FAULT_HANDLED;
    }
    if ((flags & PAGE_PRESENT) == 0 && is_demand_page(proc, page)) {
        return demand_map_page(proc, page);
    }
    return VM_FAULT_FATAL;
}

enum vm_fault_result vm_handle_page_fault(struct process *proc,
                                          uint32_t fault_addr,
                                          uint32_t error_code) {
    uint32_t page;

    if (!proc || !proc->cr3 || (error_code & VM_FAULT_USER) == 0) {
        return VM_FAULT_FATAL;
    }

    page = page_align_down(fault_addr);
    if ((error_code & (VM_FAULT_PRESENT | VM_FAULT_WRITE)) ==
        (VM_FAULT_PRESENT | VM_FAULT_WRITE)) {
        if (paging_resolve_cow_fault(proc->cr3, page)) {
            return VM_FAULT_HANDLED;
        }
        if (paging_get_page_flags_in_directory(proc->cr3, page) & PAGE_COW) {
            return VM_FAULT_OOM;
        }
        return VM_FAULT_FATAL;
    }

    if ((error_code & VM_FAULT_PRESENT) == 0) {
        if (is_stack_guard_fault(proc, fault_addr)) {
            return VM_FAULT_GUARD;
        }
        if (is_demand_page(proc, fault_addr)) {
            return demand_map_page(proc, page);
        }
    }

    return VM_FAULT_FATAL;
}
