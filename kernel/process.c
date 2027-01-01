#include "process.h"
#include "elf.h"
#include "paging.h"
#include "scheduler.h"
#include "string.h"
#include "vfs.h"
#include "allocator.h"
#include "pipe.h"
#include "uaccess.h"
#include "console.h"
#include "net.h"
#include "serial.h"
#include "syscall.h"
#include <stdint.h>

#define STACK_SLOTS 16
/* Written at the low end of each kernel stack; a change means overflow. */
#define STACK_CANARY 0x5AFE57ACu
#define STACK_SLOT_SIZE (KERNEL_STACK_SIZE / sizeof(uint32_t))

static struct process process_table[MAX_PROCESSES];
static uint32_t next_pid = 1;
static uint32_t process_count = 0;
static uint32_t stack_pool[STACK_SLOTS * STACK_SLOT_SIZE];
static uint16_t stack_free_bitmap = 0xFFFF;  // All 16 slots free initially

static int process_fd_retain(enum process_fd_kind kind, int handle);
static int process_signal_group(uint32_t pgid, uint32_t signum);

int process_allow_test_marker(struct process *proc, uint32_t marker) {
    uint32_t word;
    uint64_t permission;

    if (!proc || marker == 0 ||
        marker > PROCESS_TEST_MARKER_WORDS * 64u) {
        return 0;
    }
    word = (marker - 1) / 64u;
    permission = 1ULL << ((marker - 1) % 64u);
    proc->test_marker_permissions[word] |= permission;
    return 1;
}

int process_consume_test_marker(struct process *proc, uint32_t marker) {
    uint32_t word;
    uint64_t permission;

    if (!proc || marker == 0 ||
        marker > PROCESS_TEST_MARKER_WORDS * 64u) {
        return 0;
    }
    word = (marker - 1) / 64u;
    permission = 1ULL << ((marker - 1) % 64u);
    if ((proc->test_marker_permissions[word] & permission) == 0) {
        return 0;
    }
    proc->test_marker_permissions[word] &= ~permission;
    return 1;
}

void process_clear_test_markers(struct process *proc) {
    if (proc) {
        memset(proc->test_marker_permissions, 0,
               sizeof(proc->test_marker_permissions));
    }
}

void process_fd_table_init(struct process *proc) {
    if (!proc) {
        return;
    }
    for (int i = 0; i < PROCESS_MAX_FDS; i++) {
        proc->fds[i].kind = PROCESS_FD_NONE;
        proc->fds[i].handle = -1;
        proc->fds[i].flags = 0;
    }
}

int process_fd_find_free(const struct process *proc) {
    for (int fd = 0; fd < PROCESS_MAX_FDS; fd++) {
        if (proc->fds[fd].kind == PROCESS_FD_NONE) {
            return fd;
        }
    }
    return VFS_EMFILE;
}

int process_fd_install_typed(struct process *proc, enum process_fd_kind kind,
                             int handle, uint32_t flags) {
    int fd;

    if (!proc || kind == PROCESS_FD_NONE || handle < 0 ||
        (flags & ~PROCESS_FD_CLOEXEC) != 0) {
        return VFS_EINVAL;
    }
    fd = process_fd_find_free(proc);
    if (fd >= 0) {
        proc->fds[fd].kind = kind;
        proc->fds[fd].handle = handle;
        proc->fds[fd].flags = flags;
    }
    return fd;
}

int process_fd_install(struct process *proc, int handle, uint32_t flags) {
    return process_fd_install_typed(proc, PROCESS_FD_VFS, handle, flags);
}

int process_fd_get(const struct process *proc, int fd,
                   enum process_fd_kind *kind, int *handle) {
    if (!proc || fd < 0 || fd >= PROCESS_MAX_FDS ||
        proc->fds[fd].kind == PROCESS_FD_NONE || proc->fds[fd].handle < 0) {
        return VFS_EBADF;
    }
    if (kind) {
        *kind = proc->fds[fd].kind;
    }
    if (handle) {
        *handle = proc->fds[fd].handle;
    }
    return VFS_SUCCESS;
}

int process_fd_resolve(const struct process *proc, int fd) {
    int handle;
    return process_fd_get(proc, fd, NULL, &handle) == VFS_SUCCESS ?
        handle : VFS_EBADF;
}

int process_fd_close(struct process *proc, int fd) {
    enum process_fd_kind kind;
    int handle;

    if (process_fd_get(proc, fd, &kind, &handle) != VFS_SUCCESS) {
        return VFS_EBADF;
    }
    proc->fds[fd].kind = PROCESS_FD_NONE;
    proc->fds[fd].handle = -1;
    proc->fds[fd].flags = 0;
    if (kind == PROCESS_FD_PIPE_READ || kind == PROCESS_FD_PIPE_WRITE) {
        return pipe_close(handle) == PIPE_SUCCESS ? VFS_SUCCESS : VFS_EIO;
    }
    if (kind == PROCESS_FD_CONSOLE) {
        return VFS_SUCCESS;
    }
    return vfs_close(handle);
}

void process_discard_read(struct process *proc) {
    struct vfs_read_request *request = proc->async_read;
    if (request) {
        if (request->sector.detach) {
            request->sector.detach(&request->sector);
        }
        proc->async_read = NULL;
        kfree(request);
    }
}

void process_fd_close_on_exec(struct process *proc) {
    if (!proc) {
        return;
    }
    net_close(proc->pid);
    (void)console_graphics_close(proc);
    process_discard_read(proc);
    for (int fd = 0; fd < PROCESS_MAX_FDS; fd++) {
        if (proc->fds[fd].kind != PROCESS_FD_NONE &&
            (proc->fds[fd].flags & PROCESS_FD_CLOEXEC) != 0) {
            (void)process_fd_close(proc, fd);
        }
    }
}

void process_fd_close_all(struct process *proc) {
    if (!proc) {
        return;
    }
    net_close(proc->pid);
    (void)console_graphics_close(proc);
    process_discard_read(proc);
    for (int fd = 0; fd < PROCESS_MAX_FDS; fd++) {
        if (proc->fds[fd].kind != PROCESS_FD_NONE) {
            (void)process_fd_close(proc, fd);
        }
    }
}

int process_fd_inherit(struct process *child, const struct process *parent) {
    if (!child || !parent) {
        return VFS_EINVAL;
    }
    for (int fd = 0; fd < PROCESS_MAX_FDS; fd++) {
        enum process_fd_kind kind = parent->fds[fd].kind;
        int handle = parent->fds[fd].handle;

        if (kind == PROCESS_FD_NONE) {
            continue;
        }
        if (process_fd_retain(kind, handle) != VFS_SUCCESS) {
            process_fd_close_all(child);
            return VFS_EBADF;
        }
        child->fds[fd] = parent->fds[fd];
    }
    return VFS_SUCCESS;
}

static int process_fd_retain(enum process_fd_kind kind, int handle) {
    switch (kind) {
        case PROCESS_FD_CONSOLE:
            return VFS_SUCCESS;
        case PROCESS_FD_PIPE_READ:
        case PROCESS_FD_PIPE_WRITE:
            return pipe_retain(handle) == PIPE_SUCCESS ? VFS_SUCCESS :
                                                         VFS_EBADF;
        case PROCESS_FD_VFS:
            return vfs_retain(handle);
        case PROCESS_FD_NONE:
        default:
            return VFS_EBADF;
    }
}

int process_fd_duplicate(struct process *proc, int old_fd, int new_fd) {
    enum process_fd_kind kind;
    int handle;

    if (new_fd < 0 || new_fd >= PROCESS_MAX_FDS ||
        process_fd_get(proc, old_fd, &kind, &handle) != VFS_SUCCESS) {
        return VFS_EBADF;
    }
    if (old_fd == new_fd) {
        return new_fd;
    }
    if (process_fd_retain(kind, handle) != VFS_SUCCESS) {
        return VFS_EBADF;
    }
    if (proc->fds[new_fd].kind != PROCESS_FD_NONE) {
        (void)process_fd_close(proc, new_fd);
    }
    proc->fds[new_fd].kind = kind;
    proc->fds[new_fd].handle = handle;
    proc->fds[new_fd].flags = 0;
    return new_fd;
}

static uint32_t *allocate_stack(uint32_t size) {
    if (size != KERNEL_STACK_SIZE) {
        return NULL;
    }

    // Find first free slot
    for (int i = 0; i < STACK_SLOTS; i++) {
        if (stack_free_bitmap & (1 << i)) {
            stack_free_bitmap &= ~(1 << i);  // Mark as used
            stack_pool[i * STACK_SLOT_SIZE] = STACK_CANARY;
            return &stack_pool[i * STACK_SLOT_SIZE];
        }
    }
    return NULL;  // No free slots
}

static void free_stack(uint32_t *stack) {
    if (!stack) return;

    // Calculate slot index from stack pointer
    ptrdiff_t offset = stack - stack_pool;
    if (offset < 0 || (size_t)offset >= (STACK_SLOTS * STACK_SLOT_SIZE)) {
        return;  // Invalid stack pointer
    }

    int slot = offset / STACK_SLOT_SIZE;
    if (slot >= 0 && slot < STACK_SLOTS) {
        stack_free_bitmap |= (1 << slot);  // Mark as free
    }
}

/* Slots are reused, so nothing about a previous owner may survive in them. */
static void process_reset_identity(struct process *proc) {
    memset(proc->name, 0, sizeof(proc->name));
    proc->wake_tick = 0;
    proc->uid = 0;
    proc->gid = 0;
    proc->supplementary_groups = 0;
    proc->pgid = 0;
    proc->is_protected = 0;
    proc->controls_terminal = 0;
    proc->stack_limit = 0;
}

void process_init(void) {
    memset(process_table, 0, sizeof(process_table));
    next_pid = 1;
    process_count = 0;
    stack_free_bitmap = 0xFFFF;  // All slots free
}

struct process *process_create(uint32_t entry_point, int is_user) {
    if (process_count >= MAX_PROCESSES) {
        return NULL;
    }

    struct process *proc = NULL;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (process_table[i].state == PROCESS_DEAD) {
            proc = &process_table[i];
            break;
        }
    }

    if (!proc) {
        return NULL;
    }

    proc->pid = next_pid++;
    proc->state = PROCESS_READY;
    proc->cr3 = paging_get_current_directory();
    proc->interrupt_frame = 0;
    proc->priority = PROCESS_DEFAULT_PRIORITY;
    proc->dynamic_priority = PROCESS_DEFAULT_PRIORITY;
    proc->run_count = 0;
    process_clear_test_markers(proc);

    // Initialize lifecycle fields
    proc->parent_pid = 0;       // No parent initially
    proc->exit_code = 0;
    proc->exited = 0;
    proc->waited = 0;
    proc->waiting_for_child = 0;
    proc->wait_target_pid = 0;
    proc->wait_status_ptr = 0;
    proc->wait_result_status = 0;
    proc->wait_completion_pending = 0;
    proc->wait_is_waitpid = 0;

    // Initialize blocking reason
    proc->block_reason = BLOCK_NONE;
    proc->blocked_fd = -1;
    proc->blocked_buffer = 0;
    proc->blocked_count = 0;

    // Initialize signal state
    process_signal_init(proc);
    process_reset_identity(proc);

    // Initialize heap in a high user range below USER_STACK_TOP.
    proc->heap_start = PROCESS_HEAP_START;
    proc->heap_end = PROCESS_HEAP_START;
    process_fd_table_init(proc);

    proc->kernel_stack = allocate_stack(KERNEL_STACK_SIZE);
    if (!proc->kernel_stack) {
        proc->state = PROCESS_DEAD;
        proc->pid = 0;
        return NULL;
    }

    uint32_t *stack_top = proc->kernel_stack + (KERNEL_STACK_SIZE / sizeof(uint32_t));

    if (is_user) {
        *(--stack_top) = 0x23;
        *(--stack_top) = USER_STACK_TOP;
        *(--stack_top) = 0x202;
        *(--stack_top) = 0x1B;
        *(--stack_top) = entry_point;
        *(--stack_top) = 0;
        *(--stack_top) = 0;
        *(--stack_top) = 0;
        *(--stack_top) = 0;
        *(--stack_top) = 0;
        *(--stack_top) = 0;
        *(--stack_top) = 0;
        *(--stack_top) = 0;
    } else {
        *(--stack_top) = entry_point;
        *(--stack_top) = 0;
        *(--stack_top) = 0;
        *(--stack_top) = 0;
        *(--stack_top) = 0;
    }

    proc->esp = (uint32_t)stack_top;
    proc->ebp = 0;
    proc->eip = entry_point;

    process_count++;
    return proc;
}

struct process *process_create_preemptive(uint32_t entry_point) {
    if (process_count >= MAX_PROCESSES) {
        return NULL;
    }

    struct process *proc = NULL;
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (process_table[i].state == PROCESS_DEAD) {
            proc = &process_table[i];
            break;
        }
    }

    if (!proc) {
        return NULL;
    }

    proc->pid = next_pid++;
    proc->state = PROCESS_READY;
    proc->cr3 = paging_get_current_directory();
    proc->interrupt_frame = 1;
    proc->priority = PROCESS_DEFAULT_PRIORITY;
    proc->dynamic_priority = PROCESS_DEFAULT_PRIORITY;
    proc->run_count = 0;
    process_clear_test_markers(proc);

    proc->parent_pid = 0;
    proc->exit_code = 0;
    proc->exited = 0;
    proc->waited = 0;
    proc->waiting_for_child = 0;
    proc->wait_status_ptr = 0;
    proc->wait_result_status = 0;
    proc->wait_completion_pending = 0;
    proc->wait_is_waitpid = 0;
    proc->wait_target_pid = 0;
    proc->block_reason = BLOCK_NONE;
    proc->blocked_fd = -1;
    proc->blocked_buffer = 0;
    proc->blocked_count = 0;
    process_signal_init(proc);
    process_reset_identity(proc);
    proc->heap_start = PROCESS_HEAP_START;
    proc->heap_end = PROCESS_HEAP_START;
    process_fd_table_init(proc);

    proc->kernel_stack = allocate_stack(KERNEL_STACK_SIZE);
    if (!proc->kernel_stack) {
        proc->state = PROCESS_DEAD;
        proc->pid = 0;
        return NULL;
    }

    uint32_t *stack_top = proc->kernel_stack + (KERNEL_STACK_SIZE / sizeof(uint32_t));

    *(--stack_top) = 0x202;
    *(--stack_top) = 0x08;
    *(--stack_top) = entry_point;
    *(--stack_top) = 0x10;
    *(--stack_top) = 0x10;
    *(--stack_top) = 0x10;
    *(--stack_top) = 0x10;
    *(--stack_top) = 0;
    *(--stack_top) = 0;
    *(--stack_top) = 0;
    *(--stack_top) = 0;
    *(--stack_top) = 0;
    *(--stack_top) = 0;
    *(--stack_top) = 0;
    *(--stack_top) = 0;

    proc->esp = (uint32_t)stack_top;
    proc->ebp = 0;
    proc->eip = entry_point;

    process_count++;
    return proc;
}

struct process *process_fork(struct process *parent,
                             const struct interrupt_frame *parent_frame) {
    struct process *child = NULL;
    struct interrupt_frame *child_frame;
    uint32_t child_cr3;

    if (!parent || !parent_frame ||
        (parent_frame->cs & 0x03) != 0x03 ||
        parent->cr3 == 0 ||
        process_count >= MAX_PROCESSES) {
        return NULL;
    }

    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (process_table[i].state == PROCESS_DEAD) {
            child = &process_table[i];
            break;
        }
    }
    if (!child) {
        return NULL;
    }

    memset(child, 0, sizeof(*child));
    process_fd_table_init(child);
    child->kernel_stack = allocate_stack(KERNEL_STACK_SIZE);
    if (!child->kernel_stack) {
        return NULL;
    }

    child_cr3 = paging_clone_directory(parent->cr3);
    if (!child_cr3) {
        free_stack(child->kernel_stack);
        memset(child, 0, sizeof(*child));
        return NULL;
    }

    child_frame = (struct interrupt_frame *)
        (child->kernel_stack + (KERNEL_STACK_SIZE / sizeof(uint32_t)) -
         (sizeof(struct interrupt_frame) / sizeof(uint32_t)));
    memcpy(child_frame, parent_frame, sizeof(*child_frame));
    child_frame->eax = 0;
    child_frame->eflags |= 0x200;

    child->pid = next_pid++;
    child->esp = (uint32_t)child_frame;
    child->ebp = child_frame->ebp;
    child->eip = child_frame->eip;
    child->cr3 = child_cr3;
    child->interrupt_frame = 1;
    child->priority = parent->priority;
    child->dynamic_priority = parent->priority;
    child->run_count = 0;
    memcpy(child->test_marker_permissions, parent->test_marker_permissions, sizeof(child->test_marker_permissions));
    child->state = PROCESS_READY;
    child->user_stack = (uint32_t *)child_frame->user_esp;
    child->parent_pid = parent->pid;
    child->block_reason = BLOCK_NONE;
    child->blocked_fd = -1;
    /* A fork inside a handler must be able to return in both processes.
     * The alarm, pending signals and cause of death stay cleared. */
    child->signals = parent->signals;
    child->heap_start = parent->heap_start;
    child->heap_end = parent->heap_end;
    child->stack_limit = parent->stack_limit;
    child->uid = parent->uid;
    child->gid = parent->gid;
    child->supplementary_groups = parent->supplementary_groups;
    child->pgid = parent->pgid;
    memcpy(child->name, parent->name, sizeof(child->name));
    child->next = NULL;

    if (process_fd_inherit(child, parent) != VFS_SUCCESS) {
        paging_destroy_address_space(child_cr3);
        free_stack(child->kernel_stack);
        memset(child, 0, sizeof(*child));
        return NULL;
    }

    parent->interrupt_frame = 1;
    process_count++;
    return child;
}

void process_destroy(struct process *proc) {
    if (!proc || proc->state == PROCESS_DEAD) {
        return;
    }

    process_fd_close_all(proc);
    paging_destroy_address_space(proc->cr3);

    // Free the kernel stack
    free_stack(proc->kernel_stack);

    // Clear process state
    proc->state = PROCESS_DEAD;
    proc->pid = 0;
    proc->kernel_stack = NULL;
    proc->esp = 0;
    proc->ebp = 0;
    proc->eip = 0;
    proc->cr3 = 0;
    proc->interrupt_frame = 0;
    proc->priority = 0;
    proc->dynamic_priority = 0;
    proc->run_count = 0;
    process_clear_test_markers(proc);
    proc->parent_pid = 0;
    proc->exit_code = 0;
    proc->exited = 0;
    proc->waited = 0;
    proc->waiting_for_child = 0;
    proc->wait_status_ptr = 0;
    proc->wait_result_status = 0;
    proc->wait_completion_pending = 0;
    proc->wait_target_pid = 0;
    proc->block_reason = BLOCK_NONE;
    proc->blocked_fd = -1;
    proc->blocked_buffer = 0;
    proc->blocked_count = 0;
    process_signal_init(proc);
    proc->heap_start = 0;
    proc->heap_end = 0;
    process_reset_identity(proc);
    proc->user_stack = NULL;
    proc->next = NULL;
    process_fd_table_init(proc);

    if (process_count > 0) {
        process_count--;
    }
}

struct process *process_get_current(void) {
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (process_table[i].state == PROCESS_RUNNING) {
            return &process_table[i];
        }
    }
    return NULL;
}

struct process *process_get_by_pid(uint32_t pid) {
    if (pid == 0) {
        return NULL;
    }
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (process_table[i].pid == pid && process_table[i].state != PROCESS_DEAD) {
            return &process_table[i];
        }
    }
    return NULL;
}

struct process *process_find_exited_child(uint32_t parent_pid) {
    return process_find_exited_child_by_pid(parent_pid, (uint32_t)-1);
}

struct process *process_find_exited_child_by_pid(uint32_t parent_pid,
                                                   uint32_t target_pid) {
    if (parent_pid == 0) {
        return NULL;
    }

    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (process_table[i].pid != 0 &&
            process_table[i].parent_pid == parent_pid &&
            process_table[i].state == PROCESS_ZOMBIE &&
            process_table[i].exited &&
            !process_table[i].waited) {
            if (target_pid != (uint32_t)-1 &&
                process_table[i].pid != target_pid) {
                continue;
            }
            return &process_table[i];
        }
    }

    return NULL;
}

int process_has_child_by_pid(uint32_t parent_pid, uint32_t target_pid) {
    if (parent_pid == 0) {
        return 0;
    }
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (process_table[i].state != PROCESS_DEAD &&
            process_table[i].parent_pid == parent_pid &&
            !process_table[i].waited &&
            (target_pid == (uint32_t)-1 ||
             process_table[i].pid == target_pid)) {
            return 1;
        }
    }
    return 0;
}

int process_has_child(uint32_t parent_pid) {
    return process_has_child_by_pid(parent_pid, (uint32_t)-1);
}

int process_has_exited_child(uint32_t parent_pid) {
    return process_find_exited_child(parent_pid) != NULL;
}

void process_begin_wait(struct process *proc, uint32_t status_ptr) {
    process_begin_waitpid(proc, status_ptr, (uint32_t)-1);
}

void process_begin_waitpid(struct process *proc, uint32_t status_ptr,
                           uint32_t target_pid) {
    if (!proc) {
        return;
    }
    proc->waiting_for_child = 1;
    proc->wait_target_pid = target_pid;
    proc->wait_status_ptr = status_ptr;
    proc->wait_result_status = 0;
    proc->wait_completion_pending = 0;
    proc->wait_is_waitpid = 0;
    proc->block_reason = BLOCK_WAIT_CHILD;
}


void process_cancel_wait(struct process *proc) {
    if (!proc) {
        return;
    }
    proc->waiting_for_child = 0;
    proc->wait_target_pid = 0;
    proc->wait_status_ptr = 0;
    proc->wait_result_status = 0;
    proc->wait_completion_pending = 0;
    proc->block_reason = BLOCK_NONE;
}

void process_begin_pipe_wait(struct process *proc, enum block_reason reason,
                             int fd, uint32_t buffer, uint32_t count) {
    if (!proc || (reason != BLOCK_PIPE_READ && reason != BLOCK_PIPE_WRITE)) {
        return;
    }
    proc->block_reason = reason;
    proc->blocked_fd = fd;
    proc->blocked_buffer = buffer;
    proc->blocked_count = count;
}

void process_wake_pipe_waiter(int pipe_index, enum block_reason reason) {
    for (int i = 0; i < MAX_PROCESSES; i++) {
        struct process *proc = &process_table[i];
        enum process_fd_kind kind;
        int handle;

        if (proc->state != PROCESS_BLOCKED || proc->block_reason != reason ||
            process_fd_get(proc, proc->blocked_fd, &kind, &handle) !=
                VFS_SUCCESS) {
            continue;
        }
        if ((kind == PROCESS_FD_PIPE_READ || kind == PROCESS_FD_PIPE_WRITE) &&
            pipe_handle_index(handle) == pipe_index) {
            /* Wake them all: end of file concerns every reader. */
            scheduler_wake(proc);
        }
    }
}

void process_mark_exit(struct process *proc, uint32_t exit_code) {
    struct process *parent;
    uint32_t encoded_status;

    if (!proc || proc->state == PROCESS_DEAD ||
        proc->state == PROCESS_ZOMBIE) {
        return;
    }
    scheduler_remove(proc);
    if (exit_code & 0x80000000u) {
        proc->exit_code = exit_code;
    } else {
        proc->exit_code = exit_code & 0xFFu;
    }
    proc->exited = 1;
    proc->alarm_ticks = 0;
    process_fd_close_all(proc);
    proc->state = PROCESS_ZOMBIE;
    proc->block_reason = BLOCK_NONE;
    if (proc->controls_terminal) {
        /* Free the terminal for the next shell and end the job it left. */
        proc->controls_terminal = 0;
        (void)process_signal_group(console_get_foreground(), SIGKILL);
        console_set_foreground(0);
    }

    encoded_status = proc->killed_by_signal ?
        W_EXITCODE(0, proc->killed_by_signal) : W_EXITCODE(proc->exit_code, 0);

    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (process_table[i].state != PROCESS_DEAD &&
            process_table[i].parent_pid == proc->pid) {
            process_table[i].parent_pid = 0;
            if (process_table[i].state == PROCESS_ZOMBIE) {
                process_table[i].waited = 1;
            }
        }
    }

    parent = process_get_by_pid(proc->parent_pid);
    if (!parent || parent->state == PROCESS_ZOMBIE) {
        proc->waited = 1;
        return;
    }
    if (parent->state == PROCESS_BLOCKED && parent->waiting_for_child &&
        (parent->wait_target_pid == (uint32_t)-1 ||
         parent->wait_target_pid == proc->pid)) {
        parent->wait_result_status = parent->wait_is_waitpid ?
            encoded_status : proc->exit_code;
        parent->wait_completion_pending = 1;
        parent->waiting_for_child = 0;
        parent->block_reason = BLOCK_NONE;
        if (parent->esp) {
            ((struct interrupt_frame *)parent->esp)->eax = proc->pid;
        }
        proc->waited = 1;
        scheduler_wake(parent);
    }
    /* A matching wait has already completed. Never replace its PID with EINTR. */
    (void)process_send_signal(parent, SIGCHLD);
}

void process_mark_signal_exit(struct process *proc, uint32_t signum) {
    if (!proc || signum >= NSIG || signum == SIGCHLD ||
        (signum != SIGKILL && !(SIG_MASKABLE & (1u << signum)))) {
        return;
    }
    proc->pending_signals &= ~(1u << signum);
    proc->killed_by_signal = signum;
    process_mark_exit(proc, 0);
}

static void process_complete_pipe_io(struct process *proc) {
    enum process_fd_kind kind;
    int handle;
    int result = PIPE_EBADF;

    if (!proc || (proc->block_reason != BLOCK_PIPE_READ &&
                  proc->block_reason != BLOCK_PIPE_WRITE)) {
        return;
    }
    if (process_fd_get(proc, proc->blocked_fd, &kind, &handle) ==
        VFS_SUCCESS) {
        if (proc->block_reason == BLOCK_PIPE_READ &&
            kind == PROCESS_FD_PIPE_READ) {
            result = pipe_read(handle, (void *)proc->blocked_buffer,
                               proc->blocked_count);
        } else if (proc->block_reason == BLOCK_PIPE_WRITE &&
                   kind == PROCESS_FD_PIPE_WRITE) {
            result = pipe_write(handle, (const void *)proc->blocked_buffer,
                                proc->blocked_count);
        }
    }
    if (proc->esp) {
        struct interrupt_frame *frame = (struct interrupt_frame *)proc->esp;
        if (result == PIPE_BROKEN) {
            frame->eax = SYSCALL_EPIPE;
        } else if (result == PIPE_WOULD_BLOCK) {
            frame->eax = SYSCALL_EAGAIN;
        } else if (result < 0) {
            frame->eax = SYSCALL_EBADF;
        } else {
            frame->eax = (uint32_t)result;
        }
    }
    proc->block_reason = BLOCK_NONE;
    proc->blocked_fd = -1;
    proc->blocked_buffer = 0;
    proc->blocked_count = 0;
}

void process_begin_console_wait(struct process *proc, uint32_t buffer,
                                uint32_t count) {
    if (!proc) {
        return;
    }
    proc->block_reason = BLOCK_CONSOLE_READ;
    proc->blocked_buffer = buffer;
    proc->blocked_count = count;
}

/* No group owns input between shells. The controller can still report
 * launch failures while a job is in the foreground, and init can report
 * errors while restarting the shell. */
int process_may_read_console(const struct process *proc) {
    return proc && proc->pgid && proc->pgid == console_get_foreground();
}

int process_may_write_console(const struct process *proc) {
    return proc && (proc->is_protected || proc->controls_terminal ||
                    process_may_read_console(proc));
}

void process_wake_console_reader(void) {
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (process_table[i].state == PROCESS_BLOCKED &&
            process_table[i].block_reason == BLOCK_CONSOLE_READ &&
            process_may_read_console(&process_table[i])) {
            scheduler_wake(&process_table[i]);
            return;
        }
    }
}

void process_begin_sleep(struct process *proc, uint32_t wake_tick) {
    if (!proc) {
        return;
    }
    proc->block_reason = BLOCK_SLEEP;
    proc->wake_tick = wake_tick;
}

static int poll_events(const struct process *proc, int fd, int events) {
    enum process_fd_kind kind;
    int handle;

    if (fd < 0) {
        return 0;
    }
    if (process_fd_get(proc, fd, &kind, &handle) != VFS_SUCCESS) {
        return POLLNVAL;
    }
    if (kind == PROCESS_FD_VFS) {
        /* Both data and EOF are immediate. Readiness does not grant access. */
        return events & (POLLIN | POLLOUT);
    }
    if (kind == PROCESS_FD_CONSOLE) {
        int result = 0;
        if (events & POLLOUT) {
            result |= process_may_write_console(proc) ? POLLOUT : POLLERR;
        }
        if (events & POLLIN) {
            if (!process_may_read_console(proc)) {
                result |= POLLERR;
            } else if (console_readable()) {
                result |= POLLIN;
            }
        }
        return result;
    }
    return pipe_poll(handle, events);
}

/* Only kernel memory is accessible when checking another task at a tick. */
uint32_t process_poll_scan(struct process *proc, uint32_t count) {
    uint32_t ready = 0;

    for (uint32_t i = 0; i < count; i++) {
        struct pollfd *p = &proc->poll_fds[i];
        p->revents = poll_events(proc, p->fd, p->events);
        ready += p->revents != 0;
    }
    return ready;
}

void process_wake_sleepers(uint32_t now) {
    for (int i = 0; i < MAX_PROCESSES; i++) {
        struct process *proc = &process_table[i];

        /* Count elapsed PIT ticks even when runnable. The alarm can span
         * a wrap of the global tick counter. Disarm before signal delivery. */
        if (proc->alarm_ticks && --proc->alarm_ticks == 0) {
            (void)process_send_signal(proc, SIGALRM);
        }
        if (proc->state != PROCESS_BLOCKED) {
            continue;
        }
        /* Signed distance keeps this right when the tick counter wraps. */
        int expired = (int32_t)(now - proc->wake_tick) >= 0;

        if (proc->block_reason == BLOCK_SLEEP && expired) {
            proc->block_reason = BLOCK_NONE;
            scheduler_wake(proc);
        } else if (proc->block_reason == BLOCK_CONSOLE_READ &&
                   !process_may_read_console(proc)) {
            /* Revoked readers must finish even when nobody types again. */
            scheduler_wake(proc);
        } else if (proc->block_reason == BLOCK_POLL) {
            /* Sample at 100 Hz. A blocked task stays asleep until ready. */
            uint32_t ready = process_poll_scan(proc, proc->blocked_count);

            if (ready || (proc->poll_timed && expired)) {
                ((struct interrupt_frame *)proc->esp)->eax = ready;
                scheduler_wake(proc);
            }
        }
    }
}

/* Deliver the same snapshot that woke the task, after restoring its CR3. */
static void process_complete_poll(struct process *proc) {
    if (proc->block_reason != BLOCK_POLL) {
        return;
    }
    if (proc->blocked_count &&
        copy_to_user(proc->blocked_buffer, proc->poll_fds,
                     proc->blocked_count * sizeof(struct pollfd)) !=
            UACCESS_SUCCESS) {
        ((struct interrupt_frame *)proc->esp)->eax = SYSCALL_EFAULT;
    }
    proc->block_reason = BLOCK_NONE;
    proc->blocked_buffer = 0;
    proc->blocked_count = 0;
}

/* The reader's address space is active here, so its buffer is reachable. */
static void process_complete_console_read(struct process *proc) {
    int result;

    if (proc->block_reason != BLOCK_CONSOLE_READ) {
        return;
    }
    /* A group change can happen between wakeup and this copy. */
    result = process_may_read_console(proc)
        ? console_read((void *)proc->blocked_buffer, proc->blocked_count)
        : (int)SYSCALL_EIO;
    if (proc->esp) {
        ((struct interrupt_frame *)proc->esp)->eax =
            result == CONSOLE_WOULD_BLOCK ? SYSCALL_EAGAIN : (uint32_t)result;
    }
    proc->block_reason = BLOCK_NONE;
    proc->blocked_buffer = 0;
    proc->blocked_count = 0;
}

/*
 * Kernel stacks sit next to each other, so an overflow would silently corrupt
 * another process. Stop the machine instead of running on damaged state.
 */
static void process_check_stacks(void) {
    for (int i = 0; i < MAX_PROCESSES; i++) {
        if (process_table[i].state != PROCESS_DEAD &&
            process_table[i].kernel_stack &&
            process_table[i].kernel_stack[0] != STACK_CANARY) {
            serial_puts("KERNEL_PANIC:STACK_OVERFLOW\n");
            while (1) {
                asm volatile("cli; hlt");
            }
        }
    }
}

static void process_complete_io(struct process *current) {
    if (current->wait_completion_pending) {
        if (current->wait_status_ptr &&
            copy_to_user(current->wait_status_ptr,
                         &current->wait_result_status,
                         sizeof(current->wait_result_status)) !=
                UACCESS_SUCCESS && current->esp) {
            ((struct interrupt_frame *)current->esp)->eax = SYSCALL_EFAULT;
        }
        current->wait_status_ptr = 0;
        current->wait_result_status = 0;
        current->wait_completion_pending = 0;
    }
    process_complete_pipe_io(current);
    process_complete_console_read(current);
    process_complete_poll(current);
}

void process_complete_context_switch(void) {
    struct process *current = process_get_current();

    process_check_stacks();
    if (current) {
        process_complete_io(current);
    }

    for (int i = 0; i < MAX_PROCESSES; i++) {
        struct process *proc = &process_table[i];
        struct process *parent;

        if (proc == current || proc->state != PROCESS_ZOMBIE) {
            continue;
        }
        parent = process_get_by_pid(proc->parent_pid);
        if (proc->waited || proc->parent_pid == 0 || !parent ||
            parent->state == PROCESS_ZOMBIE) {
            process_destroy(proc);
        }
    }
}

uint32_t process_get_count(void) {
    return process_count;
}

void process_set_address_space(struct process *proc, uint32_t cr3) {
    if (!proc) {
        return;
    }
    proc->cr3 = cr3;
}

void process_signal_init(struct process *proc) {
    if (!proc) {
        return;
    }
    memset(&proc->signals, 0, sizeof(proc->signals));
    proc->alarm_ticks = 0;
    proc->pending_signals = 0;
    proc->killed_by_signal = 0;
}

static struct signal_action *signal_action_for(struct process *proc,
                                                uint32_t signum) {
    switch (signum) {
        case SIGINT:  return &proc->signals.actions[0];
        case SIGTERM: return &proc->signals.actions[1];
        case SIGCHLD: return &proc->signals.actions[2];
        case SIGUSR1: return &proc->signals.actions[3];
        case SIGUSR2: return &proc->signals.actions[4];
        case SIGALRM: return &proc->signals.actions[5];
        default: return NULL;
    }
}

void process_signal_exec(struct process *proc) {
    /* Old code and context disappear. Keep the mask, pending bits and ignores. */
    for (unsigned i = 0; i < sizeof(proc->signals.actions) /
                             sizeof(proc->signals.actions[0]); i++) {
        struct signal_action *action = &proc->signals.actions[i];
        if (action->handler != SIGNAL_IGNORE) {
            action->handler = SIGNAL_DEFAULT;
            action->trampoline = 0;
        }
    }
    proc->signals.active = 0;
}

/* Only permanent, read-only pages of the loaded user image are eligible.
 * A writable page shared by fork can be temporarily read-only (PAGE_COW). */
static int signal_code_address(struct process *proc, uint32_t addr) {
    return addr >= ELF_USER_LOAD_MIN && addr < ELF_USER_LOAD_MAX &&
           paging_is_user_accessible(addr) &&
           !(paging_get_page_flags_in_directory(proc->cr3, addr) &
             (PAGE_WRITABLE | PAGE_COW));
}

uint32_t process_signal_install(struct process *proc, uint32_t signum,
                                uint32_t handler, uint32_t trampoline) {
    struct signal_action *action = signal_action_for(proc, signum);
    uint32_t old;

    if (!action) {
        return SYSCALL_EINVAL;
    }
    if (handler > SIGNAL_IGNORE &&
        (!signal_code_address(proc, handler) ||
         !signal_code_address(proc, trampoline))) {
        return SYSCALL_EFAULT;
    }
    old = action->handler;
    action->handler = handler;
    action->trampoline = handler > SIGNAL_IGNORE ? trampoline : 0;
    if (handler == SIGNAL_IGNORE || (handler == SIGNAL_DEFAULT && signum == SIGCHLD)) {
        proc->pending_signals &= ~(1u << signum);
    }
    return old;
}

int process_send_signal(struct process *proc, uint32_t signum) {
    if (!proc || proc->state == PROCESS_DEAD || proc->state == PROCESS_ZOMBIE) {
        return -1;
    }
    struct signal_action *action = signal_action_for(proc, signum);
    if (!action && signum != SIGKILL) {
        return -1;
    }
    uint32_t handler = action ? action->handler : SIGNAL_DEFAULT;
    if (handler == SIGNAL_IGNORE || (handler == SIGNAL_DEFAULT && signum == SIGCHLD)) {
        return 0;
    }
    uint32_t bit = 1u << signum;
    proc->pending_signals |= bit;
    if (proc->state != PROCESS_BLOCKED || (proc->signals.mask & bit)) {
        return 0;
    }
    if (handler == SIGNAL_DEFAULT) {
        /* It may never run again on its own, so end it right here. */
        process_mark_signal_exit(proc, signum);
    } else if (!proc->signals.active) {
        /* The blocked operation has no result yet. Leave pipe/console data
         * untouched, and keep any future child exit available for waitpid. */
        process_cancel_wait(proc);
        proc->blocked_fd = -1;
        proc->blocked_buffer = 0;
        proc->blocked_count = 0;
        ((struct interrupt_frame *)proc->esp)->eax = SYSCALL_EINTR;
        scheduler_wake(proc);
    }
    return 0;
}

struct process *process_at(uint32_t index) {
    return index < MAX_PROCESSES ? &process_table[index] : NULL;
}

void process_set_name(struct process *proc, const char *path) {
    const char *base = path;
    uint32_t i = 0;

    if (!proc || !path) {
        return;
    }
    for (const char *p = path; *p; p++) {
        if (*p == '/' && p[1]) {
            base = p + 1;
        }
    }
    memset(proc->name, 0, sizeof(proc->name));
    while (i < PROCESS_NAME_MAX - 1 && base[i]) {
        proc->name[i] = base[i];
        i++;
    }
}

uint32_t process_stack_floor(const struct process *proc) {
    return proc && proc->stack_limit ? proc->stack_limit : USER_STACK_BOTTOM;
}

static int process_signal_group(uint32_t pgid, uint32_t signum) {
    int count = 0;

    if (pgid == 0) {
        return 0;
    }
    for (int i = 0; i < MAX_PROCESSES; i++) {
        struct process *proc = &process_table[i];

        if (proc->state == PROCESS_DEAD || proc->pgid != pgid ||
            proc->is_protected || proc->controls_terminal) {
            continue;
        }
        if (process_send_signal(proc, signum) == 0) {
            count++;
        }
    }
    return count;
}

int process_interrupt_group(uint32_t pgid) {
    return process_signal_group(pgid, SIGINT);
}

void process_mark_fault_exit(struct process *proc, uint32_t signum,
                             uint32_t exit_code) {
    if (!proc) {
        return;
    }
    proc->killed_by_signal = signum;
    process_mark_exit(proc, exit_code);
}

static int start_signal_handler(struct process *proc, struct interrupt_frame *frame,
                                uint32_t signum, const struct signal_action *action) {
    /* Finish any I/O that already woke this task before saving its return
     * value. A still-blocked task instead wakes with EINTR above. */
    process_complete_io(proc);

    /* i386 cdecl stack at trampoline entry, with ESP+4 aligned to 16 bytes.
     * Only the call arguments live on the user stack. No user memory is
     * consulted to restore registers on SYS_SIGRETURN. */
    uint32_t args[3] = {0, signum, action->handler};
    uint32_t sp = ((frame->user_esp - 8u) & ~15u) - 4u;
    if (frame->user_esp > USER_STACK_TOP || sp < process_stack_floor(proc) ||
        sp > USER_STACK_TOP - sizeof(args) ||
        copy_to_user(sp, args, sizeof(args)) != UACCESS_SUCCESS) {
        return 0;
    }
    proc->signals.saved_frame = *frame;
    proc->signals.saved_mask = proc->signals.mask;
    proc->signals.active = 1;
    proc->signals.mask |= 1u << signum;

    frame->ds = frame->es = frame->fs = frame->gs = 0x23;
    frame->eflags = 0x202;
    frame->user_esp = sp;
    frame->eip = action->trampoline;
    return 1;
}

uint32_t process_deliver_signals(uint32_t frame_esp) {
    static const uint32_t priority[] = {
        SIGKILL, SIGTERM, SIGINT, SIGALRM, SIGUSR1, SIGUSR2, SIGCHLD
    };

    while (1) {
        struct process *current = process_get_current();
        struct interrupt_frame *frame = (struct interrupt_frame *)frame_esp;
        if (!current || !frame || (frame->cs & 3) != 3) {
            return frame_esp;
        }
        uint32_t ready = current->pending_signals & ~current->signals.mask;
        if (!ready) {
            return frame_esp;
        }
        for (unsigned i = 0; i < sizeof(priority) / sizeof(priority[0]); i++) {
            uint32_t signum = priority[i];
            if (!(ready & (1u << signum))) {
                continue;
            }
            struct signal_action *action = signal_action_for(current, signum);
            if (action && action->handler > SIGNAL_IGNORE) {
                if (current->signals.active) {
                    continue;
                }
                current->pending_signals &= ~(1u << signum);
                if (start_signal_handler(current, frame, signum, action)) {
                    return frame_esp;
                }
                process_mark_fault_exit(current, SIGSEGV, 0);
            } else {
                current->pending_signals &= ~(1u << signum);
                if (signum == SIGCHLD || (action && action->handler == SIGNAL_IGNORE)) {
                    continue;
                }
                process_mark_signal_exit(current, signum);
            }
            frame_esp = scheduler_exit_current(frame_esp);
            break;
        }
        if (current->state != PROCESS_ZOMBIE) {
            return frame_esp;
        }
    }
}
