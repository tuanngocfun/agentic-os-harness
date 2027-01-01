#include "syscall.h"
#include "vga.h"
#include "keyboard.h"
#include "timer.h"
#include "serial.h"
#include "paging.h"
#include "vfs.h"
#include "process.h"
#include "scheduler.h"
#include "elf.h"
#include "frame.h"
#include "allocator.h"
#include "interrupt_frame.h"
#include "string.h"
#include "pipe.h"
#include "uaccess.h"
#include "console.h"
#include "net.h"
#include "power.h"
#include "userland.h"
#include "ata.h"
#include "blkdev.h"
#include <stdint.h>


void syscall_init(void) {
    extern void isr_stub_128(void);
    extern void idt_set_gate(uint8_t num, uint32_t base, uint16_t sel, uint8_t flags);
    idt_set_gate(0x80, (uint32_t)isr_stub_128, 0x08, 0xEE);
}

static int is_ring3(uint32_t caller_cs);

struct syscall_dispatch_control {
    struct interrupt_frame *frame;
    uint32_t resume_esp;
    int switch_requested;
};

#ifdef ENABLE_VM_SELFTEST
static uint32_t vm_test_free_after_demand;
#endif


static int is_user_pointer_valid(uint32_t ptr, uint32_t size) {
    return uaccess_readable(ptr, size);
}

static int is_user_pointer_writable(uint32_t ptr, uint32_t size) {
    return uaccess_prepare_write(ptr, size) == UACCESS_SUCCESS;
}


static uint32_t syscall_from_vfs_status(int status) {
    switch (status) {
        case VFS_SUCCESS:
            return SYSCALL_SUCCESS;
        case VFS_EINVAL:
            return SYSCALL_EINVAL;
        case VFS_ENOENT:
            return SYSCALL_ENOENT;
        case VFS_ENOSPC:
            return SYSCALL_ENOSPC;
        case VFS_EIO:
            return SYSCALL_EIO;
        case VFS_EMFILE:
            return SYSCALL_EMFILE;
        case VFS_EBADF:
            return SYSCALL_EBADF;
        case VFS_EEXIST:
            return SYSCALL_EEXIST;
        case VFS_EBUSY:
            return SYSCALL_EBUSY;
        case VFS_EPERM:
            return SYSCALL_EPERM;
        default:
            return SYSCALL_EIO;
    }
}

static int syscall_copy_user_string(char *dest, uint32_t user_ptr, uint32_t max_len) {
    return copy_string_from_user(dest, user_ptr, max_len) == UACCESS_SUCCESS ?
        VFS_SUCCESS : VFS_EINVAL;
}

struct exec_vectors {
    uint32_t argc;
    uint32_t envc;
    uint32_t bytes_used;
    uint16_t argv_offsets[EXEC_MAX_ARGS];
    uint16_t env_offsets[EXEC_MAX_ENVS];
    char data[EXEC_MAX_VECTOR_BYTES];
};

static uint32_t exec_copy_vector(struct exec_vectors *vectors,
                                 uint32_t user_vector,
                                 int environment) {
    uint16_t *offsets = environment ? vectors->env_offsets : vectors->argv_offsets;
    uint32_t limit = environment ? EXEC_MAX_ENVS : EXEC_MAX_ARGS;
    uint32_t *count = environment ? &vectors->envc : &vectors->argc;

    *count = 0;
    if (user_vector == 0) {
        return SYSCALL_SUCCESS;
    }

    for (uint32_t index = 0; index <= limit; index++) {
        uint32_t slot = user_vector + index * sizeof(uint32_t);
        uint32_t string_ptr;
        int terminated = 0;

        if (copy_from_user(&string_ptr, slot, sizeof(string_ptr)) !=
            UACCESS_SUCCESS) {
            return SYSCALL_EFAULT;
        }
        if (string_ptr == 0) {
            *count = index;
            return SYSCALL_SUCCESS;
        }
        if (index == limit) {
            return SYSCALL_E2BIG;
        }

        offsets[index] = (uint16_t)vectors->bytes_used;
        for (uint32_t length = 0; length < EXEC_MAX_STRING_BYTES; length++) {
            char value;

            if (vectors->bytes_used >= EXEC_MAX_VECTOR_BYTES) {
                return SYSCALL_E2BIG;
            }

            if (copy_from_user(&value, string_ptr + length, 1) !=
                UACCESS_SUCCESS) {
                return SYSCALL_EFAULT;
            }
            vectors->data[vectors->bytes_used++] = value;
            if (value == '\0') {
                terminated = 1;
                break;
            }
        }
        if (!terminated) {
            return SYSCALL_E2BIG;
        }
    }

    return SYSCALL_E2BIG;
}

static int exec_build_user_stack(uint32_t new_cr3,
                                 const struct exec_vectors *vectors,
                                 uint32_t stack_page,
                                 uint32_t *stack_pointer) {
    uint32_t old_cr3 = paging_get_current_directory();
    uint32_t argv_user[EXEC_MAX_ARGS];
    uint32_t env_user[EXEC_MAX_ENVS];
    uint32_t sp = USER_STACK_TOP;
    uint32_t table_words;
    uint32_t table_bytes;
    uint32_t table_sp;
    uint32_t *table;

    paging_switch_directory(new_cr3);
    if (!paging_is_user_writable(stack_page)) {
        paging_switch_directory(old_cr3);
        return 0;
    }
    memset((void *)stack_page, 0, USER_STACK_SIZE);

    for (uint32_t i = vectors->envc; i > 0; i--) {
        uint32_t index = i - 1;
        const char *value = &vectors->data[vectors->env_offsets[index]];
        uint32_t length = (uint32_t)strlen(value) + 1;

        if (length > sp - stack_page) {
            paging_switch_directory(old_cr3);
            return 0;
        }
        sp -= length;
        memcpy((void *)sp, value, length);
        env_user[index] = sp;
    }

    for (uint32_t i = vectors->argc; i > 0; i--) {
        uint32_t index = i - 1;
        const char *value = &vectors->data[vectors->argv_offsets[index]];
        uint32_t length = (uint32_t)strlen(value) + 1;

        if (length > sp - stack_page) {
            paging_switch_directory(old_cr3);
            return 0;
        }
        sp -= length;
        memcpy((void *)sp, value, length);
        argv_user[index] = sp;
    }

    table_words = 1 + vectors->argc + 1 + vectors->envc + 1;
    table_bytes = table_words * sizeof(uint32_t);
    if (table_bytes > sp - stack_page) {
        paging_switch_directory(old_cr3);
        return 0;
    }
    table_sp = (sp - table_bytes) & ~0x0Fu;
    if (table_sp < stack_page) {
        paging_switch_directory(old_cr3);
        return 0;
    }

    table = (uint32_t *)table_sp;
    *table++ = vectors->argc;
    for (uint32_t i = 0; i < vectors->argc; i++) {
        *table++ = argv_user[i];
    }
    *table++ = 0;
    for (uint32_t i = 0; i < vectors->envc; i++) {
        *table++ = env_user[i];
    }
    *table = 0;

    *stack_pointer = table_sp;
    paging_switch_directory(old_cr3);
    return 1;
}

struct exec_image {
    uint32_t cr3;
    uint32_t entry;
    uint32_t stack_pointer;
};

/*
 * Build a complete, separate address space for `path`. The caller's process is
 * untouched, so any failure here leaves the old program running.
 */
static uint32_t exec_load_image(const char *path,
                                const struct exec_vectors *vectors,
                                struct exec_image *image) {
    struct elf_load_info info;
    uint32_t stack_page = USER_STACK_TOP - USER_STACK_SIZE;
    uint32_t stack_phys;
    int elf_status;

    image->cr3 = paging_create_address_space();
    if (!image->cr3) {
        return SYSCALL_ENOMEM;
    }

    elf_status = elf_load_from_vfs_into(image->cr3, path, &info);
    if (elf_status != ELF_SUCCESS) {
        paging_destroy_address_space(image->cr3);
        if (elf_status == ELF_ENOENT) return SYSCALL_ENOENT;
        if (elf_status == ELF_EINVAL) return SYSCALL_EINVAL;
        if (elf_status == ELF_ENOSPC) return SYSCALL_ENOSPC;
        return SYSCALL_EIO;
    }

    stack_phys = frame_alloc();
    if (!stack_phys) {
        paging_destroy_address_space(image->cr3);
        return SYSCALL_ENOMEM;
    }
    if (paging_get_physical_address_in_directory(image->cr3, stack_page) != 0 ||
        !paging_map_page_in_directory(image->cr3, stack_page, stack_phys,
                                      PAGE_PRESENT | PAGE_WRITABLE |
                                      PAGE_USER)) {
        frame_release(stack_phys);
        paging_destroy_address_space(image->cr3);
        return SYSCALL_EIO;
    }

    if (!exec_build_user_stack(image->cr3, vectors, stack_page,
                               &image->stack_pointer)) {
        paging_destroy_address_space(image->cr3);
        return SYSCALL_E2BIG;
    }

    image->entry = info.entry;
    return SYSCALL_SUCCESS;
}

static void exec_reset_frame(struct interrupt_frame *frame,
                             const struct exec_image *image) {
    memset(frame, 0, sizeof(*frame));
    frame->gs = 0x23;
    frame->fs = 0x23;
    frame->es = 0x23;
    frame->ds = 0x23;
    frame->eip = image->entry;
    frame->cs = 0x1B;
    frame->eflags = 0x202;
    frame->user_esp = image->stack_pointer;
    frame->user_ss = 0x23;
}

static void exec_adopt_image(struct process *proc,
                             const struct exec_image *image,
                             const char *path) {
    proc->cr3 = image->cr3;
    proc->heap_start = PROCESS_HEAP_START;
    proc->heap_end = PROCESS_HEAP_START;
    proc->stack_limit = USER_STACK_GROWTH_LIMIT;
    proc->eip = image->entry;
    proc->user_stack = (uint32_t *)image->stack_pointer;
    proc->interrupt_frame = 1;
    process_set_name(proc, path);
}

struct process *process_spawn_kernel(const char *path) {
    struct exec_vectors *vectors;
    struct exec_image image;
    struct process *proc;
    struct interrupt_frame *frame;
    uint32_t length = (uint32_t)strlen(path) + 1;
    uint32_t status;

    if (length > EXEC_MAX_STRING_BYTES) {
        return NULL;
    }
    vectors = (struct exec_vectors *)kmalloc(sizeof(*vectors));
    if (!vectors) {
        return NULL;
    }
    memset(vectors, 0, sizeof(*vectors));
    memcpy(vectors->data, path, length);
    vectors->argc = 1;
    vectors->bytes_used = length;
    status = exec_load_image(path, vectors, &image);
    kfree(vectors);
    if (status != SYSCALL_SUCCESS) {
        return NULL;
    }

    proc = process_create(image.entry, 1);
    if (!proc) {
        paging_destroy_address_space(image.cr3);
        return NULL;
    }
    frame = (struct interrupt_frame *)(proc->kernel_stack +
        (KERNEL_STACK_SIZE / sizeof(uint32_t)) -
        (sizeof(struct interrupt_frame) / sizeof(uint32_t)));
    exec_reset_frame(frame, &image);
    proc->esp = (uint32_t)frame;
    exec_adopt_image(proc, &image, path);
    proc->pgid = proc->pid;
    return proc;
}

static struct file_identity file_identity_of(const struct process *proc) {
    return (struct file_identity){proc->uid, proc->gid, proc->supplementary_groups};
}

static uint32_t syscall_exec(uint32_t path_ptr,
                             uint32_t argv_ptr,
                             uint32_t envp_ptr,
                             uint32_t caller_cs,
                             uint32_t frame_ptr,
                             struct syscall_dispatch_control *control) {
    char kernel_path[VFS_MAX_PATH];
    struct exec_vectors *vectors;
    struct process *current;
    struct exec_image image;
    uint32_t old_process_cr3;
    uint32_t status;

    if (!is_ring3(caller_cs)) {
        return SYSCALL_EPERM;
    }
    if (!frame_ptr) {
        return SYSCALL_EINVAL;
    }

    current = process_get_current();
    if (!current) {
        return SYSCALL_EINVAL;
    }
    if (!is_user_pointer_valid(path_ptr, 1) ||
        syscall_copy_user_string(kernel_path, path_ptr, sizeof(kernel_path)) != VFS_SUCCESS) {
        return SYSCALL_EFAULT;
    }

    vectors = (struct exec_vectors *)kmalloc(sizeof(*vectors));
    if (!vectors) {
        return SYSCALL_ENOMEM;
    }
    memset(vectors, 0, sizeof(*vectors));

    status = exec_copy_vector(vectors, argv_ptr, 0);
    if (status == SYSCALL_SUCCESS) {
        status = exec_copy_vector(vectors, envp_ptr, 1);
    }
    if (status == SYSCALL_SUCCESS) {
        status = syscall_from_vfs_status(
            vfs_check_exec(kernel_path, file_identity_of(current)));
    }
    if (status == SYSCALL_SUCCESS) {
        status = exec_load_image(kernel_path, vectors, &image);
    }
    kfree(vectors);
    if (status != SYSCALL_SUCCESS) {
        return status;
    }

    serial_puts("PROCESS_EXEC_LOAD_OK\n");
    serial_puts("EXEC loaded entry=");
    serial_put_uint32(image.entry);
    serial_puts("\n");

    old_process_cr3 = current->cr3;
    process_fd_close_on_exec(current);
    process_signal_exec(current);
    exec_adopt_image(current, &image, kernel_path);

    paging_switch_directory(image.cr3);
    paging_destroy_address_space(old_process_cr3);

    if (control && control->frame) {
        exec_reset_frame(control->frame, &image);
    } else {
        *((uint32_t *)frame_ptr) = image.entry;
        ((uint32_t *)frame_ptr)[3] = image.stack_pointer;
    }

    return SYSCALL_SUCCESS;
}

static uint32_t syscall_open(uint32_t path_ptr, uint32_t flags, uint32_t caller_cs) {
    char path[VFS_MAX_PATH];
    uint32_t vfs_flags = 0;
    int status;
    int fd;
    struct process *current;

    if (!is_ring3(caller_cs)) {
        return SYSCALL_EPERM;
    }

    if (flags & SYS_O_RDONLY) vfs_flags |= VFS_O_RDONLY;
    if (flags & SYS_O_WRONLY) vfs_flags |= VFS_O_WRONLY;
    if (flags & SYS_O_CREAT) vfs_flags |= VFS_O_CREAT;
    if (flags & SYS_O_TRUNC) vfs_flags |= VFS_O_TRUNC;

    if ((flags & ~(SYS_O_RDWR | SYS_O_CREAT | SYS_O_TRUNC | SYS_O_CLOEXEC)) != 0) {
        return SYSCALL_EINVAL;
    }

    current = process_get_current();
    if (!current) {
        return SYSCALL_EINVAL;
    }

    status = syscall_copy_user_string(path, path_ptr, sizeof(path));
    if (status != VFS_SUCCESS) {
        return SYSCALL_EFAULT;
    }

    /* Opening may create or empty the file, so reserve capacity first. */
    status = process_fd_find_free(current);
    if (status < 0) {
        return syscall_from_vfs_status(status);
    }
    status = vfs_open_as(path, vfs_flags, file_identity_of(current));
    if (status < 0) {
        return syscall_from_vfs_status(status);
    }

    fd = process_fd_install(current, status,
                            (flags & SYS_O_CLOEXEC) ? PROCESS_FD_CLOEXEC : 0);
    if (fd < 0) {
        (void)vfs_close(status);
        return syscall_from_vfs_status(fd);
    }

    return (uint32_t)fd;
}

/*
 * Park the current process and hand the CPU to another one. The caller has
 * already recorded what the process waits for in block_reason.
 */
static uint32_t syscall_block(struct process *current,
                              struct syscall_dispatch_control *control) {
    uint32_t resume_esp;

    if (!control || !control->frame) {
        current->block_reason = BLOCK_NONE;
        return SYSCALL_EAGAIN;
    }
    resume_esp = scheduler_block_current((uint32_t)control->frame);
    if (resume_esp == (uint32_t)control->frame) {
        current->block_reason = BLOCK_NONE;
        return SYSCALL_EAGAIN;
    }
    control->switch_requested = 1;
    control->resume_esp = resume_esp;
    return SYSCALL_SUCCESS;
}

static uint32_t syscall_console_read(struct process *current,
                                     uint32_t buffer_ptr, uint32_t count,
                                     struct syscall_dispatch_control *control) {
    int result;

    if (!process_may_read_console(current)) {
        return SYSCALL_EIO;
    }
    result = console_read((void *)buffer_ptr, count);
    if (result != CONSOLE_WOULD_BLOCK) {
        return (uint32_t)result;
    }
    if (!control) {
        return SYSCALL_EAGAIN;
    }
    process_begin_console_wait(current, buffer_ptr, count);
    return syscall_block(current, control);
}

static uint32_t syscall_read(uint32_t fd, uint32_t buffer_ptr,
                             uint32_t count, uint32_t caller_cs,
                             struct syscall_dispatch_control *control) {
    enum process_fd_kind kind;
    struct process *current;
    int handle;
    int status;

    if (!is_ring3(caller_cs)) {
        return SYSCALL_EPERM;
    }
    if (count > 0 && uaccess_prepare_write(buffer_ptr, count) !=
            UACCESS_SUCCESS) {
        return SYSCALL_EFAULT;
    }
    current = process_get_current();
    if (process_fd_get(current, (int)fd, &kind, &handle) != VFS_SUCCESS) {
        return SYSCALL_EBADF;
    }
    if (kind == PROCESS_FD_VFS) {
        status = vfs_read(handle, (void *)buffer_ptr, count);
        return status < 0 ? syscall_from_vfs_status(status) :
                            (uint32_t)status;
    }
    if (kind == PROCESS_FD_CONSOLE) {
        return syscall_console_read(current, buffer_ptr, count, control);
    }
    if (kind != PROCESS_FD_PIPE_READ) {
        return SYSCALL_EBADF;
    }
    status = pipe_read(handle, (void *)buffer_ptr, count);
    if (status != PIPE_WOULD_BLOCK) {
        return status < 0 ? SYSCALL_EBADF : (uint32_t)status;
    }
    if (!control || !control->frame) {
        return SYSCALL_EAGAIN;
    }
    process_begin_pipe_wait(current, BLOCK_PIPE_READ, (int)fd,
                            buffer_ptr, count);
    return syscall_block(current, control);
}

static uint32_t syscall_write(uint32_t fd, uint32_t buffer_ptr,
                              uint32_t count, uint32_t caller_cs,
                              struct syscall_dispatch_control *control) {
    enum process_fd_kind kind;
    struct process *current;
    int handle;
    int status;

    if (!is_ring3(caller_cs)) {
        return SYSCALL_EPERM;
    }
    if (count > 0 && !uaccess_readable(buffer_ptr, count)) {
        return SYSCALL_EFAULT;
    }
    current = process_get_current();
    if (process_fd_get(current, (int)fd, &kind, &handle) != VFS_SUCCESS) {
        return SYSCALL_EBADF;
    }
    if (kind == PROCESS_FD_VFS) {
        status = vfs_write(handle, (const void *)buffer_ptr, count);
        return status < 0 ? syscall_from_vfs_status(status) :
                            (uint32_t)status;
    }
    if (kind == PROCESS_FD_CONSOLE) {
        if (!process_may_write_console(current)) {
            return SYSCALL_EIO;
        }
        /* Interrupts are off here, so cap how long one write can take. */
        if (count > CONSOLE_WRITE_MAX) {
            count = CONSOLE_WRITE_MAX;
        }
        console_write((const void *)buffer_ptr, count);
        return count;
    }
    if (kind != PROCESS_FD_PIPE_WRITE) {
        return SYSCALL_EBADF;
    }
    status = pipe_write(handle, (const void *)buffer_ptr, count);
    if (status == PIPE_BROKEN) {
        return SYSCALL_EPIPE;
    }
    if (status != PIPE_WOULD_BLOCK) {
        return status < 0 ? SYSCALL_EBADF : (uint32_t)status;
    }
    if (!control || !control->frame) {
        return SYSCALL_EAGAIN;
    }
    process_begin_pipe_wait(current, BLOCK_PIPE_WRITE, (int)fd,
                            buffer_ptr, count);
    return syscall_block(current, control);
}

static uint32_t syscall_close(uint32_t fd, uint32_t caller_cs) {
    struct process *current;

    if (!is_ring3(caller_cs)) {
        return SYSCALL_EPERM;
    }

    current = process_get_current();
    return syscall_from_vfs_status(process_fd_close(current, (int)fd));
}

static uint32_t syscall_stat(uint32_t path_ptr, uint32_t stat_ptr, uint32_t caller_cs) {
    char path[VFS_MAX_PATH];
    struct vfs_stat stat;
    struct syscall_file_stat *user_stat = (struct syscall_file_stat *)stat_ptr;
    int status;

    if (!is_ring3(caller_cs)) {
        return SYSCALL_EPERM;
    }

    if (!is_user_pointer_writable(stat_ptr, sizeof(*user_stat))) {
        return SYSCALL_EFAULT;
    }

    status = syscall_copy_user_string(path, path_ptr, sizeof(path));
    if (status != VFS_SUCCESS) {
        return SYSCALL_EFAULT;
    }

    status = vfs_stat(path, &stat);
    if (status != VFS_SUCCESS) {
        return syscall_from_vfs_status(status);
    }

    struct syscall_file_stat result = {
        stat.size,
        stat.start_sector,
        stat.allocated_sectors,
        stat.flags
    };
    if (copy_to_user(stat_ptr, &result, sizeof(result)) != UACCESS_SUCCESS) {
        return SYSCALL_EFAULT;
    }
    return SYSCALL_SUCCESS;
}

static uint32_t syscall_readdir(uint32_t index, uint32_t entry_ptr) {
    struct sys_dirent entry;
    struct vfs_stat stat;
    int status;

    memset(&entry, 0, sizeof(entry));
    status = vfs_readdir(index, entry.name, &stat);
    if (status != VFS_SUCCESS) {
        return syscall_from_vfs_status(status);
    }
    entry.size = stat.size;
    return copy_to_user(entry_ptr, &entry, sizeof(entry)) == UACCESS_SUCCESS ?
        SYSCALL_SUCCESS : SYSCALL_EFAULT;
}

static uint32_t syscall_copyfile(uint32_t source_ptr, uint32_t target_ptr,
                                 struct file_identity who) {
    char source[VFS_MAX_PATH];
    char target[VFS_MAX_PATH];

    if (syscall_copy_user_string(source, source_ptr, sizeof(source)) != VFS_SUCCESS ||
        syscall_copy_user_string(target, target_ptr, sizeof(target)) != VFS_SUCCESS) {
        return SYSCALL_EFAULT;
    }
    return syscall_from_vfs_status(vfs_copyfile_as(source, target, who));
}

static uint32_t syscall_unlink(uint32_t path_ptr, uint32_t uid) {
    char path[VFS_MAX_PATH];

    if (syscall_copy_user_string(path, path_ptr, sizeof(path)) != VFS_SUCCESS) {
        return SYSCALL_EFAULT;
    }
    return syscall_from_vfs_status(vfs_unlink_as(path, uid));
}

static uint32_t syscall_chmod(uint32_t path_ptr, uint32_t mode, uint32_t uid) {
    char path[VFS_MAX_PATH];

    if (syscall_copy_user_string(path, path_ptr, sizeof(path)) != VFS_SUCCESS) {
        return SYSCALL_EFAULT;
    }
    return syscall_from_vfs_status(vfs_chmod(path, mode, uid));
}

static uint32_t syscall_lseek(const struct process *current, uint32_t fd,
                              uint32_t offset, uint32_t whence) {
    enum process_fd_kind kind;
    int handle;
    int status;

    if (process_fd_get(current, (int)fd, &kind, &handle) != VFS_SUCCESS) {
        return SYSCALL_EBADF;
    }
    if (kind != PROCESS_FD_VFS) {
        return SYSCALL_EINVAL;
    }
    status = vfs_seek(handle, (int32_t)offset, whence);
    return status < 0 ? syscall_from_vfs_status(status) : (uint32_t)status;
}

static uint32_t syscall_procinfo(uint32_t index, uint32_t info_ptr) {
    const struct process *proc = process_at(index);
    struct sys_procinfo info;

    if (!proc) {
        return SYSCALL_ENOENT;
    }
    memset(&info, 0, sizeof(info));
    if (proc->state != PROCESS_DEAD) {
        info.pid = proc->pid;
        info.parent_pid = proc->parent_pid;
        info.pgid = proc->pgid;
        info.state = proc->state;
        info.heap_bytes = proc->heap_end - proc->heap_start;
        info.run_count = proc->run_count;
        memcpy(info.name, proc->name, sizeof(info.name));
    }
    return copy_to_user(info_ptr, &info, sizeof(info)) == UACCESS_SUCCESS ?
        SYSCALL_SUCCESS : SYSCALL_EFAULT;
}

static uint32_t syscall_sysinfo(uint32_t info_ptr) {
    struct sys_sysinfo info;

    memset(&info, 0, sizeof(info));
    info.total_frames = frame_get_total_count();
    info.free_frames = frame_get_free_count();
    info.uptime_ticks = timer_get_ticks();
    info.process_count = process_get_count();
    vfs_usage(&info.disk_sectors, &info.disk_free_sectors);
    info.persistent = (uint32_t)root_is_persistent();
    return copy_to_user(info_ptr, &info, sizeof(info)) == UACCESS_SUCCESS ?
        SYSCALL_SUCCESS : SYSCALL_EFAULT;
}

/* Only a parent can assemble its children into a pipeline. A leader
 * remains identifiable until reap, even if stage one finishes early. */
static int child_group(const struct process *parent, uint32_t group) {
    struct process *leader = process_get_by_pid(group);
    return leader && leader->parent_pid == parent->pid && leader->pgid == group;
}

static uint32_t syscall_setpgid(const struct process *current, uint32_t pid,
                                uint32_t pgid) {
    struct process *target = process_get_by_pid(pid ? pid : current->pid);

    if (!target || target->state == PROCESS_ZOMBIE ||
        (target != current && target->parent_pid != current->pid)) {
        return SYSCALL_ESRCH;
    }
    uint32_t next = pgid ? pgid : target->pid;
    if (target->is_protected || target->controls_terminal ||
        (next != target->pgid && next != target->pid &&
         (target == current || !child_group(current, next)))) {
        return SYSCALL_EPERM;
    }
    if (next != target->pgid) {
        (void)console_graphics_close(target);
        target->pgid = next;
    }
    return SYSCALL_SUCCESS;
}

static uint32_t syscall_tcsetpgrp(struct process *current, uint32_t pgid) {
    if (!current->controls_terminal) {
        /* Only the shell started directly by init can take ownership.
         * Orphaned jobs stay unprivileged during a restart. */
        struct process *parent = process_get_by_pid(current->parent_pid);
        if (!parent || !parent->is_protected || console_get_foreground() ||
            current->pgid != current->pid || pgid) {
            return SYSCALL_EPERM;
        }
        current->controls_terminal = 1;
    }
    if (pgid && pgid != current->pgid && !child_group(current, pgid)) {
        return SYSCALL_EPERM;
    }
    console_set_foreground(pgid ? pgid : current->pgid);
    return SYSCALL_SUCCESS;
}

static uint32_t syscall_aio_start(struct process *current, int fd,
                                  uint32_t offset, uint32_t count) {
    enum process_fd_kind kind;
    int handle;
    if (current->async_read) {
        return SYSCALL_EBUSY;
    }
    if (!count || count > AIO_READ_MAX) {
        return SYSCALL_EINVAL;
    }
    if (process_fd_get(current, fd, &kind, &handle) != VFS_SUCCESS ||
        kind != PROCESS_FD_VFS) {
        return SYSCALL_EBADF;
    }
    struct vfs_read_request *request = kmalloc(sizeof(*request));
    if (!request) {
        return SYSCALL_ENOMEM;
    }
    int status = vfs_start_read(handle, offset, count, request);
    if (status != VFS_SUCCESS) {
        kfree(request);
        return syscall_from_vfs_status(status);
    }
    current->async_read = request;
    return SYSCALL_SUCCESS;
}

static uint32_t syscall_aio_result(struct process *current, uint32_t buffer,
                                   uint32_t capacity) {
    struct vfs_read_request *request = current->async_read;
    if (!request) {
        return SYSCALL_EINVAL;
    }
    if (request->sector.status == BLKDEV_PENDING) {
        ata_poll_read();
        if (request->sector.status == BLKDEV_PENDING) {
            return SYSCALL_EAGAIN;
        }
    }
    if (request->sector.status != BLKDEV_SUCCESS) {
        process_discard_read(current);
        return SYSCALL_EIO;
    }
    uint32_t size = request->length;
    if (capacity < size) {
        return SYSCALL_E2BIG;
    }
    if (size) {
        int status = copy_to_user(buffer, request->sector.data + request->first, size);
        if (status != UACCESS_SUCCESS) {
            return status == UACCESS_ENOMEM ? SYSCALL_ENOMEM : SYSCALL_EFAULT;
        }
    }
    process_discard_read(current);
    return size;
}

static uint32_t syscall_poll(struct process *current, uint32_t user_fds,
                             uint32_t count, int32_t timeout_ms,
                             struct syscall_dispatch_control *control) {
    uint32_t size;
    uint32_t ready;

    if (count > POLL_MAX_FDS) {
        return SYSCALL_EINVAL;
    }
    size = count * sizeof(struct pollfd);
    if (size && (copy_from_user(current->poll_fds, user_fds, size) !=
                     UACCESS_SUCCESS ||
                 !is_user_pointer_writable(user_fds, size))) {
        return SYSCALL_EFAULT;
    }
    ready = process_poll_scan(current, count);
    if (ready || timeout_ms == 0) {
        if (size && copy_to_user(user_fds, current->poll_fds, size) !=
                        UACCESS_SUCCESS) {
            return SYSCALL_EFAULT;
        }
        return ready;
    }

    current->block_reason = BLOCK_POLL;
    current->blocked_buffer = user_fds;
    current->blocked_count = count;
    current->poll_timed = timeout_ms > 0;
    if (current->poll_timed) {
        /* The current tick may be almost over. Wait the requested number
         * of whole ticks after it. Even INT32_MAX ms fits a signed delta. */
        current->wake_tick = timer_get_ticks() + 1 + ((uint32_t)timeout_ms + 9) / 10;
    }
    return syscall_block(current, control);
}

static uint32_t syscall_sleep(struct process *current, uint32_t milliseconds,
                              struct syscall_dispatch_control *control) {
    uint32_t ticks = milliseconds / 10 + (milliseconds % 10 != 0);

    if (ticks == 0) {
        return SYSCALL_SUCCESS;
    }
    /* Beyond this the signed tick comparison could not order the deadline. */
    if (ticks > 0x7FFFFFFFu / 2) {
        return SYSCALL_EINVAL;
    }
    process_begin_sleep(current, timer_get_ticks() + ticks);
    return syscall_block(current, control);
}

// Check if caller is from ring 3 (user mode)
static int is_ring3(uint32_t caller_cs) {
    return (caller_cs & 0x03) == 0x03;
}

static uint32_t syscall_sigprocmask(struct process *proc, uint32_t how,
                                    uint32_t set, uint32_t oldset) {
    uint32_t before = proc->signals.mask;
    uint32_t after = before;
    uint32_t bits;

    /* Copy input before writing the result so both pointers can alias.
     * A failed copy in either direction must leave the mask unchanged. */
    if (set) {
        if (copy_from_user(&bits, set, sizeof(bits)) != UACCESS_SUCCESS) {
            return SYSCALL_EFAULT;
        }
        switch (how) {
            case SIG_BLOCK:   after |= bits; break;
            case SIG_UNBLOCK: after &= ~bits; break;
            case SIG_SETMASK: after = bits; break;
            default: return SYSCALL_EINVAL;
        }
    }
    if (oldset && copy_to_user(oldset, &before, sizeof(before)) != UACCESS_SUCCESS) {
        return SYSCALL_EFAULT;
    }
    proc->signals.mask = after & SIG_MASKABLE;
    return SYSCALL_SUCCESS;
}

static uint32_t syscall_getgroups(const struct process *proc, uint32_t capacity,
                                  uint32_t address) {
    uint32_t groups[FILE_GID_MAX];
    uint32_t count = 0;

    /* A zero capacity is a count query. Never copy beyond the actual list. */
    for (uint32_t gid = 1; gid <= FILE_GID_MAX; gid++) {
        if (proc->supplementary_groups & (1ULL << gid)) {
            groups[count++] = gid;
        }
    }
    if (!capacity || !count) {
        return count;
    }
    if (capacity < count) {
        return SYSCALL_EINVAL;
    }
    int status = copy_to_user(address, groups, count * sizeof(groups[0]));
    if (status != UACCESS_SUCCESS) {
        return status == UACCESS_ENOMEM ? SYSCALL_ENOMEM : SYSCALL_EFAULT;
    }
    return count;
}

static uint32_t syscall_setgroups(struct process *proc, uint32_t count,
                                  uint32_t address) {
    uint32_t groups[FILE_GID_MAX];
    uint64_t mask = 0;

    if (proc->uid != 0) {
        return SYSCALL_EPERM;
    }
    if (count > FILE_GID_MAX) {
        return SYSCALL_EINVAL;
    }
    if (count && copy_from_user(groups, address, count * sizeof(groups[0])) !=
                 UACCESS_SUCCESS) {
        return SYSCALL_EFAULT;
    }
    /* Validate the complete replacement before changing any memberships. */
    for (uint32_t i = 0; i < count; i++) {
        uint32_t gid = groups[i];
        if (!gid || gid > FILE_GID_MAX || (mask & (1ULL << gid))) {
            return SYSCALL_EINVAL;
        }
        mask |= 1ULL << gid;
    }
    proc->supplementary_groups = mask;
    return SYSCALL_SUCCESS;
}

/* Keep the packet off the stack of unrelated calls, especially file I/O. */
static uint32_t syscall_udp_send(uint32_t pid, uint32_t address) {
    struct udp_datagram packet;
    if (copy_from_user(&packet, address, sizeof(packet)) != UACCESS_SUCCESS) {
        return SYSCALL_EFAULT;
    }
    return net_send(pid, &packet);
}

/* System calls the shell and its programs rely on. Ring 3 is checked already. */
static uint32_t syscall_userland(uint32_t syscall_num, uint32_t arg1,
                                 uint32_t arg2, uint32_t arg3,
                                 struct process *current,
                                 struct syscall_dispatch_control *control) {
    switch (syscall_num) {
        case SYS_UDP_NODE:
            return net_node();
        case SYS_UDP_BIND:
            return net_bind(current->pid, arg1);
        case SYS_UDP_SEND:
            return syscall_udp_send(current->pid, arg1);
        case SYS_UDP_RECV: {
            const struct udp_datagram *packet = net_peek(current->pid);
            if (!packet) {
                return net_bound(current->pid) ? SYSCALL_EAGAIN : SYSCALL_EBADF;
            }
            uint32_t size = packet->size;
            if (copy_to_user(arg1, packet, offsetof(struct udp_datagram, data) + size)
                    != UACCESS_SUCCESS) {
                return SYSCALL_EFAULT;
            }
            net_pop(current->pid);
            return size;
        }
        case SYS_UDP_CLOSE:
            net_close(current->pid);
            return 0;
        case SYS_SIGPROCMASK:
            return syscall_sigprocmask(current, arg1, arg2, arg3);
        case SYS_SIGNAL:
            return process_signal_install(current, arg1, arg2, arg3);
        case SYS_SIGRETURN:
            if (!control || !control->frame || !current->signals.active) {
                return SYSCALL_EINVAL;
            }
            *control->frame = current->signals.saved_frame;
            current->signals.mask = current->signals.saved_mask;
            current->signals.active = 0;
            /* syscall_dispatch writes this value into the resumed EAX. */
            return control->frame->eax;
        case SYS_GFX_OPEN:
            return console_graphics_open(current);
        case SYS_GFX_CLOSE:
            return console_graphics_close(current);
        case SYS_GFX_BLIT: {
            uint32_t x = arg1 & 0xFFFF, y = arg1 >> 16;
            uint32_t width = arg2 & 0xFFFF, height = arg2 >> 16;
            if (!console_graphics_owned(current)) {
                return SYSCALL_EPERM;
            }
            if (!width || !height || x + width > GFX_WIDTH ||
                y + height > GFX_HEIGHT) {
                return SYSCALL_EINVAL;
            }
            if (!uaccess_readable(arg3, width * height)) {
                return SYSCALL_EFAULT;
            }
            vga_blit(x, y, width, height, (const uint8_t *)arg3);
            return SYSCALL_SUCCESS;
        }
        case SYS_DUP2: {
            int fd = process_fd_duplicate(current, (int)arg1, (int)arg2);
            return fd < 0 ? syscall_from_vfs_status(fd) : (uint32_t)fd;
        }
        case SYS_LSEEK:
            return syscall_lseek(current, arg1, arg2, arg3);
        case SYS_READDIR:
            return syscall_readdir(arg1, arg2);
        case SYS_UNLINK:
            return syscall_unlink(arg1, current->uid);
        case SYS_COPYFILE:
            return syscall_copyfile(arg1, arg2, file_identity_of(current));
        case SYS_AIO_READ_START:
            return syscall_aio_start(current, (int)arg1, arg2, arg3);
        case SYS_AIO_READ_RESULT:
            return syscall_aio_result(current, arg1, arg2);
        case SYS_AIO_READ_CANCEL:
            if (!current->async_read) {
                return SYSCALL_EINVAL;
            }
            process_discard_read(current);
            return SYSCALL_SUCCESS;
        case SYS_POLL:
            return syscall_poll(current, arg1, arg2, (int32_t)arg3, control);
        case SYS_CHMOD:
            return syscall_chmod(arg1, arg2, current->uid);
        case SYS_GETGROUPS:
            return syscall_getgroups(current, arg1, arg2);
        case SYS_SETGROUPS:
            return syscall_setgroups(current, arg1, arg2);
        case SYS_GETGID:
            return current->gid;
        case SYS_SETGID:
            if (arg1 > FILE_GID_MAX) {
                return SYSCALL_EINVAL;
            }
            if (current->uid != 0) {
                return SYSCALL_EPERM;
            }
            current->gid = arg1;
            return SYSCALL_SUCCESS;
        case SYS_GETUID:
            return current->uid;
        case SYS_SETUID:
            if (arg1 > FILE_UID_MAX) {
                return SYSCALL_EINVAL;
            }
            if (current->uid != 0 && current->uid != arg1) {
                return SYSCALL_EPERM;
            }
            current->uid = arg1;
            return SYSCALL_SUCCESS;
        case SYS_ALARM: {
            if (arg1 > UINT32_MAX / TIMER_HZ) {
                return SYSCALL_EINVAL;
            }
            uint32_t previous = current->alarm_ticks;
            current->alarm_ticks = arg1 * TIMER_HZ;
            /* Return a partial last second as one. */
            return previous ? 1 + (previous - 1) / TIMER_HZ : 0;
        }
        case SYS_SLEEP:
            return syscall_sleep(current, arg1, control);
        case SYS_YIELD:
            if (control && control->frame) {
                control->resume_esp =
                    scheduler_preempt((uint32_t)control->frame);
                control->switch_requested = 1;
            }
            return SYSCALL_SUCCESS;
        case SYS_PROCINFO:
            return syscall_procinfo(arg1, arg2);
        case SYS_SYSINFO:
            return syscall_sysinfo(arg1);
        case SYS_REBOOT:
            if (arg1 != SYS_REBOOT_RESTART && arg1 != SYS_REBOOT_POWEROFF) {
                return SYSCALL_EINVAL;
            }
            if (current->uid != 0) {
                return SYSCALL_EPERM;
            }
            power_shutdown(arg1 == SYS_REBOOT_RESTART ? POWER_RESTART : POWER_OFF);
            return SYSCALL_EIO;
        case SYS_SETPGID:
            return syscall_setpgid(current, arg1, arg2);
        case SYS_TCSETPGRP:
            return syscall_tcsetpgrp(current, arg1);
        case SYS_SYNC:
            return ata_flush_all() == BLKDEV_SUCCESS ? SYSCALL_SUCCESS :
                                                       SYSCALL_EIO;
        default:
            return SYSCALL_ENOSYS;
    }
}

static uint32_t syscall_handle(uint32_t syscall_num,
                               uint32_t arg1,
                               uint32_t arg2,
                               uint32_t arg3,
                               uint32_t caller_cs,
                               uint32_t frame_ptr,
                               struct syscall_dispatch_control *control) {
    // Validate syscall number
    if (syscall_num == 0 || syscall_num > SYS_MAX) {
        return SYSCALL_ENOSYS;
    }

    switch (syscall_num) {
        case SYS_PUTS: {
            const char *str = (const char *)arg1;
            if (!is_ring3(caller_cs)) {
                return SYSCALL_EPERM;
            }
            // Validate pointer is in user space
            if (!is_user_pointer_valid((uint32_t)str, 1)) {
                return SYSCALL_EFAULT;
            }
            // Basic string length check (prevent runaway)
            uint32_t len = 0;
            while (len < 4096) {
                if (!is_user_pointer_valid((uint32_t)(str + len), 1)) {
                    return SYSCALL_EFAULT;
                }
                if (str[len] == '\0') break;
                len++;
            }
            if (len >= 4096) {
                return SYSCALL_EFAULT;  // String too long or not null-terminated
            }
            if (console_active()) {
                if (!process_may_write_console(process_get_current())) {
                    return SYSCALL_EIO;
                }
                console_write(str, len);
            } else {
                vga_puts(str);
            }
            return SYSCALL_SUCCESS;
        }
        case SYS_GETCHAR:
            if (!is_ring3(caller_cs)) {
                return SYSCALL_EPERM;
            }
            if (console_active() && !process_may_read_console(process_get_current())) {
                return SYSCALL_EIO;
            }
            /*
             * Never wait here: system calls run with interrupts off, so the
             * key that would end the wait could not arrive.
             */
            {
                char key;
                int got = console_active() ? console_read(&key, 1) == 1 :
                                             keyboard_try_getchar(&key);
                return got ? (uint32_t)(uint8_t)key : SYSCALL_EAGAIN;
            }

        case SYS_CLEAR:
            if (!is_ring3(caller_cs)) {
                return SYSCALL_EPERM;
            }
            if (console_active()) {
                if (!process_may_read_console(process_get_current())) {
                    return SYSCALL_EIO;
                }
                console_clear();
            } else {
                vga_clear();
            }
            return SYSCALL_SUCCESS;

        case SYS_UPTIME:
            if (!is_ring3(caller_cs)) {
                return SYSCALL_EPERM;
            }
            return timer_get_ticks();

        case SYS_ECHO:
            if (!is_ring3(caller_cs)) {
                return SYSCALL_EPERM;
            }
            return arg1;

#if defined(ENABLE_SYSCALL_ABI_SELFTEST) || defined(ENABLE_REDTEAM_SELFTEST)
        case SYS_TEST_ABI:
            if (is_ring3(caller_cs)) {
                return SYSCALL_EPERM;
            }
            serial_puts("SYSCALL_ABI_OK:");
            if (arg1 == 0x11111111 && arg2 == 0x22222222 && arg3 == 0x33333333) {
                serial_puts("ARGS_OK");
            } else {
                serial_puts("ARGS_FAIL");
            }
            serial_puts("\n");
            return 0xDEADBEEF;

#endif

#ifdef ENABLE_USERMODE_SELFTEST
        case SYS_USERMODE_TEST:
            if (is_ring3(caller_cs) && arg1 == 0xCAFEBABE) {
                serial_puts("USERMODE_RING3_OK\n");
                return 0xC001C0DE;
            }
            serial_puts("USERMODE_RING3_FAIL\n");
            return SYSCALL_EPERM;

#endif

#if defined(ENABLE_SYSCALL_NEGATIVE_SELFTEST) || defined(ENABLE_SYSCALL_FILE_SELFTEST) || defined(ENABLE_PROCESS_SYSCALL_SELFTEST) || defined(ENABLE_PROCESS_LIFECYCLE_SELFTEST) || defined(ENABLE_REDTEAM_SELFTEST) || defined(ENABLE_EXEC_ARGS_SELFTEST) || defined(ENABLE_VM_SELFTEST) || defined(ENABLE_IPC_SELFTEST)
        case SYS_TEST_MARKER: {
            struct process *current = process_get_current();
            if (!is_ring3(caller_cs) ||
                !process_consume_test_marker(current, arg1)) {
                return SYSCALL_EPERM;
            }
            switch (arg1) {
                case SYSCALL_MARK_INVALID_NUM:
                    serial_puts("SYSCALL_INVALID_NUM_OK\n");
                    break;
                case SYSCALL_MARK_ZERO_NUM:
                    serial_puts("SYSCALL_ZERO_NUM_OK\n");
                    break;
                case SYSCALL_MARK_BAD_POINTER:
                    serial_puts("SYSCALL_BAD_POINTER_OK\n");
                    break;
                case SYSCALL_MARK_UNMAPPED_POINTER:
                    serial_puts("SYSCALL_UNMAPPED_POINTER_OK\n");
                    break;
                case SYSCALL_MARK_RING3_OK:
                    serial_puts("SYSCALL_RING3_OK\n");
                    break;
                case SYSCALL_MARK_DONE:
                    serial_puts("SYSCALL_NEGATIVE_OK\n");
                    break;
                case SYSCALL_MARK_FILE_OPEN:
                    serial_puts("SYSCALL_FILE_OPEN_OK\n");
                    break;
                case SYSCALL_MARK_FILE_WRITE:
                    serial_puts("SYSCALL_FILE_WRITE_OK\n");
                    break;
                case SYSCALL_MARK_FILE_READ:
                    serial_puts("SYSCALL_FILE_READ_OK\n");
                    break;
                case SYSCALL_MARK_FILE_STAT:
                    serial_puts("SYSCALL_FILE_STAT_OK\n");
                    break;
                case SYSCALL_MARK_FILE_NEGATIVE:
                    serial_puts("SYSCALL_FILE_NEGATIVE_OK\n");
                    break;
                case SYSCALL_MARK_FILE_DONE:
                    serial_puts("SYSCALL_FILE_OK\n");
                    break;
                case SYSCALL_MARK_FILE_OPEN_FAIL:
                    serial_puts("SYSCALL_FILE_OPEN_FAIL\n");
                    break;
                case SYSCALL_MARK_FILE_WRITE_FAIL:
                    serial_puts("SYSCALL_FILE_WRITE_FAIL\n");
                    break;
                case SYSCALL_MARK_FILE_READ_FAIL:
                    serial_puts("SYSCALL_FILE_READ_FAIL\n");
                    break;
                case SYSCALL_MARK_FILE_STAT_FAIL:
                    serial_puts("SYSCALL_FILE_STAT_FAIL\n");
                    break;
                case SYSCALL_MARK_FILE_NEG_FAIL:
                    serial_puts("SYSCALL_FILE_NEGATIVE_FAIL\n");
                    break;
                case SYSCALL_MARK_PROCESS_GETPID:
                    serial_puts("PROCESS_GETPID_OK\n");
                    break;
                case SYSCALL_MARK_PROCESS_BRK_QUERY:
                    serial_puts("PROCESS_BRK_QUERY_OK\n");
                    break;
                case SYSCALL_MARK_PROCESS_BRK_GROW:
                    serial_puts("PROCESS_BRK_GROW_OK\n");
                    break;
                case SYSCALL_MARK_PROCESS_BRK_RW:
                    serial_puts("PROCESS_BRK_RW_OK\n");
                    break;
                case SYSCALL_MARK_PROCESS_BRK_SHRINK:
                    serial_puts("PROCESS_BRK_SHRINK_OK\n");
                    break;
                case SYSCALL_MARK_PROCESS_WAIT_NEG:
                    serial_puts("PROCESS_WAIT_NEGATIVE_OK\n");
                    break;
                case SYSCALL_MARK_PROCESS_EXEC_ENTERED:
                    serial_puts("PROCESS_EXEC_ENTERED_OK\n");
                    break;
                case SYSCALL_MARK_PROCESS_DONE:
                    serial_puts("PROCESS_OK\n");
                    break;
                case SYSCALL_MARK_PROCESS_FAIL:
                    serial_puts("PROCESS_FAIL\n");
                    break;
#ifdef ENABLE_PROCESS_LIFECYCLE_SELFTEST
                case SYSCALL_MARK_LIFECYCLE_FORK_PARENT:
                    serial_puts("LIFECYCLE_FORK_PARENT_OK\n");
                    break;
                case SYSCALL_MARK_LIFECYCLE_FORK_CHILD:
                    serial_puts("LIFECYCLE_FORK_CHILD_OK\n");
                    break;
                case SYSCALL_MARK_LIFECYCLE_WAIT_REAP:
                    if (process_get_count() != 1) {
                        return SYSCALL_EINVAL;
                    }
                    serial_puts("LIFECYCLE_WAIT_REAP_OK\n");
                    break;
                case SYSCALL_MARK_LIFECYCLE_ISOLATION:
                    serial_puts("LIFECYCLE_FORK_ISOLATION_OK\n");
                    break;
                case SYSCALL_MARK_LIFECYCLE_EXEC_REPLACED:
                    serial_puts("LIFECYCLE_EXEC_REPLACEMENT_OK\n");
                    break;
                case SYSCALL_MARK_LIFECYCLE_DONE:
                    serial_puts("LIFECYCLE_OK\n");
                    break;
                case SYSCALL_MARK_LIFECYCLE_FAIL:
                    serial_puts("LIFECYCLE_FAIL\n");
                    break;
#endif
#ifdef ENABLE_VM_SELFTEST
                case SYSCALL_MARK_VM_DEMAND_ZERO: {
                    uint32_t phys = paging_get_physical_address(PROCESS_HEAP_START) &
                                    0xFFFFF000;
                    uint32_t flags =
                        paging_get_page_flags_in_directory(current->cr3,
                                                           PROCESS_HEAP_START);
                    if (!phys || !(flags & PAGE_WRITABLE) ||
                        !(flags & PAGE_USER) ||
                        frame_get_refcount(phys) != 1 ||
                        *(volatile uint32_t *)PROCESS_HEAP_START != 0) {
                        return SYSCALL_EINVAL;
                    }
                    vm_test_free_after_demand = frame_get_free_count();
                    serial_puts("VM_DEMAND_ZERO_OK\n");
                    break;
                }
                case SYSCALL_MARK_VM_COW_SHARED: {
                    uint32_t phys = paging_get_physical_address(PROCESS_HEAP_START) &
                                    0xFFFFF000;
                    uint32_t flags =
                        paging_get_page_flags_in_directory(current->cr3,
                                                           PROCESS_HEAP_START);
                    if (!phys || !(flags & PAGE_COW) ||
                        (flags & PAGE_WRITABLE) ||
                        frame_get_refcount(phys) != 2 ||
                        *(volatile uint32_t *)PROCESS_HEAP_START !=
                            0x13579BDFu) {
                        return SYSCALL_EINVAL;
                    }
                    serial_puts("VM_COW_SHARED_OK\n");
                    break;
                }
                case SYSCALL_MARK_VM_COW_SPLIT: {
                    uint32_t phys = paging_get_physical_address(PROCESS_HEAP_START) &
                                    0xFFFFF000;
                    uint32_t flags =
                        paging_get_page_flags_in_directory(current->cr3,
                                                           PROCESS_HEAP_START);
                    if (!phys || !(flags & PAGE_WRITABLE) ||
                        (flags & PAGE_COW) ||
                        frame_get_refcount(phys) != 1 ||
                        *(volatile uint32_t *)PROCESS_HEAP_START !=
                            0x2468ACE0u) {
                        return SYSCALL_EINVAL;
                    }
                    serial_puts("VM_COW_SPLIT_OK\n");
                    break;
                }
                case SYSCALL_MARK_VM_COW_ISOLATION: {
                    uint32_t phys = paging_get_physical_address(PROCESS_HEAP_START) &
                                    0xFFFFF000;
                    if (!phys || frame_get_refcount(phys) != 1 ||
                        *(volatile uint32_t *)PROCESS_HEAP_START !=
                            0x13579BDFu) {
                        return SYSCALL_EINVAL;
                    }
                    serial_puts("VM_COW_ISOLATION_OK\n");
                    break;
                }
                case SYSCALL_MARK_VM_FRAME_ACCOUNTING:
                    if (process_get_count() != 1 ||
                        frame_get_free_count() != vm_test_free_after_demand) {
                        return SYSCALL_EINVAL;
                    }
                    serial_puts("VM_FRAME_ACCOUNTING_OK\n");
                    break;
                case SYSCALL_MARK_VM_GUARD_TERMINATION:
                    if (process_get_count() != 1 ||
                        frame_get_free_count() != vm_test_free_after_demand) {
                        return SYSCALL_EINVAL;
                    }
                    serial_puts("VM_GUARD_TERMINATION_OK\n");
                    break;
                case SYSCALL_MARK_VM_DONE:
                    serial_puts("VM_OK\n");
                    break;
                case SYSCALL_MARK_VM_FAIL:
                    serial_puts("VM_FAIL\n");
                    break;
#endif
#ifdef ENABLE_EXEC_ARGS_SELFTEST
                case SYSCALL_MARK_EXEC_ARGS_NEGATIVE:
                    serial_puts("EXEC_ARGS_NEGATIVE_OK\n");
                    break;
                case SYSCALL_MARK_EXEC_ARGS_LAYOUT:
                    serial_puts("EXEC_ARGS_LAYOUT_OK\n");
                    break;
                case SYSCALL_MARK_EXEC_ARGS_CONTENT:
                    serial_puts("EXEC_ARGS_CONTENT_OK\n");
                    break;
                case SYSCALL_MARK_EXEC_ARGS_DONE:
                    serial_puts("EXEC_ARGS_OK\n");
                    break;
                case SYSCALL_MARK_EXEC_ARGS_FAIL:
                    serial_puts("EXEC_ARGS_FAIL\n");
                    break;
#endif
#ifdef ENABLE_REDTEAM_SELFTEST
                case SYSCALL_MARK_RED_MARKER_BLOCKED:
                    serial_puts("RED_MARKER_FORGERY_BLOCKED\n");
                    break;
                case SYSCALL_MARK_RED_MARKER_REPLAY_BLOCKED:
                    serial_puts("RED_MARKER_REPLAY_BLOCKED\n");
                    break;
                case SYSCALL_MARK_RED_EXEC_BLOCKED:
                    serial_puts("RED_EXEC_RESIDUAL_MAPPING_BLOCKED\n");
                    break;
                case SYSCALL_MARK_RED_EXEC_FD_BLOCKED:
                    serial_puts("RED_EXEC_FD_LEAK_BLOCKED\n");
                    break;
                case SYSCALL_MARK_RED_ELF_OVERLAP_BLOCKED:
                    serial_puts("RED_ELF_OVERLAP_BLOCKED\n");
                    break;
                case SYSCALL_MARK_RED_EXEC_FAILURE_CLEANUP_BLOCKED:
                    serial_puts("RED_EXEC_FAILURE_CLEANUP_BLOCKED\n");
                    break;
                case SYSCALL_MARK_RED_PROCESS_DESTROY_CLEANUP_BLOCKED:
                    serial_puts("RED_PROCESS_DESTROY_CLEANUP_BLOCKED\n");
                    break;
                case SYSCALL_MARK_RED_SYSCALL_PRIV_BLOCKED:
                    serial_puts("RED_SYSCALL_PRIVILEGE_BLOCKED\n");
                    break;
                case SYSCALL_MARK_RED_DEFENSES_DONE:
                    serial_puts("RED_DEFENSES_OK\n");
                    break;
                case SYSCALL_MARK_RED_FAIL:
                    serial_puts("RED_TEAM_FAIL\n");
                    break;
#endif
#ifdef ENABLE_IPC_SELFTEST
                case SYSCALL_MARK_WAITPID_WNOHANG:
                    serial_puts("WAITPID_WNOHANG_OK\n");
                    break;
                case SYSCALL_MARK_WAITPID_SPECIFIC:
                    serial_puts("WAITPID_SPECIFIC_OK\n");
                    break;
                case SYSCALL_MARK_WAITPID_STATUS:
                    serial_puts("WAITPID_STATUS_OK\n");
                    break;
                case SYSCALL_MARK_WAITPID_NEGATIVE:
                    serial_puts("WAITPID_NEGATIVE_OK\n");
                    break;
                case SYSCALL_MARK_SIGNAL_KILL:
                    serial_puts("SIGNAL_KILL_OK\n");
                    break;
                case SYSCALL_MARK_SIGNAL_IGN:
                    serial_puts("SIGNAL_IGN_OK\n");
                    break;
                case SYSCALL_MARK_PIPE_CREATE:
                    serial_puts("PIPE_CREATE_OK\n");
                    break;
                case SYSCALL_MARK_PIPE_IO:
                    serial_puts("PIPE_IO_OK\n");
                    break;
                case SYSCALL_MARK_PIPE_EOF:
                    serial_puts("PIPE_EOF_OK\n");
                    break;
                case SYSCALL_MARK_IPC_DONE:
                    serial_puts("IPC_OK\n");
                    break;
                case SYSCALL_MARK_IPC_FAIL:
                    serial_puts("IPC_FAIL\n");
                    break;
#endif
                default:
                    return SYSCALL_EINVAL;
            }
            return SYSCALL_SUCCESS;
        }
#endif

        case SYS_OPEN:
            return syscall_open(arg1, arg2, caller_cs);

        case SYS_READ:
            return syscall_read(arg1, arg2, arg3, caller_cs, control);

        case SYS_WRITE:
            return syscall_write(arg1, arg2, arg3, caller_cs, control);

        /* Without a dispatch frame these operations can never park a task.
         * Return EAGAIN if another reader/writer won the race after poll. */
        case SYS_TRY_READ:
            return syscall_read(arg1, arg2, arg3, caller_cs, NULL);

        case SYS_TRY_WRITE:
            return syscall_write(arg1, arg2, arg3, caller_cs, NULL);

        case SYS_CLOSE:
            return syscall_close(arg1, caller_cs);

        case SYS_STAT:
            return syscall_stat(arg1, arg2, caller_cs);

        case SYS_GETPID: {
            if (!is_ring3(caller_cs)) {
                return SYSCALL_EPERM;
            }

            struct process *current = process_get_current();
            return current ? current->pid : 0;
        }

        case SYS_EXIT: {
            if (!is_ring3(caller_cs)) {
                return SYSCALL_EPERM;
            }

            struct process *current = process_get_current();
            if (!current) {
                return SYSCALL_EINVAL;
            }

            if (!control || !control->frame) {
                return SYSCALL_EINVAL;
            }

            /* Bit 31 is reserved for kernel-reported faults. */
            process_mark_exit(current, arg1 & 0xFFu);
            control->switch_requested = 1;
            control->resume_esp =
                scheduler_exit_current((uint32_t)control->frame);
            return SYSCALL_SUCCESS;
        }

        case SYS_WAIT: {
            if (!is_ring3(caller_cs)) {
                return SYSCALL_EPERM;
            }

            struct process *current = process_get_current();
            if (!current) {
                return SYSCALL_EINVAL;
            }

            if (arg1 && !is_user_pointer_writable(arg1, sizeof(uint32_t))) {
                return SYSCALL_EFAULT;
            }

            struct process *child = process_find_exited_child(current->pid);
            if (child) {
                if (arg1) {
                    *((uint32_t *)arg1) = child->exit_code;
                }

                child->waited = 1;
                uint32_t child_pid = child->pid;
                process_destroy(child);
                return child_pid;
            }

            if (!process_has_child(current->pid)) {
                return SYSCALL_ECHILD;
            }

            if (!control || !control->frame) {
                return SYSCALL_EAGAIN;
            }

            process_begin_wait(current, arg1);
            uint32_t resume_esp =
                scheduler_block_current((uint32_t)control->frame);
            if (resume_esp == (uint32_t)control->frame) {
                process_cancel_wait(current);
                return SYSCALL_EAGAIN;
            }

            control->switch_requested = 1;
            control->resume_esp = resume_esp;
            return SYSCALL_SUCCESS;
        }

        case SYS_FORK_JOB:
        case SYS_FORK: {
            if (!is_ring3(caller_cs)) {
                return SYSCALL_EPERM;
            }

            if (!control || !control->frame) {
                return SYSCALL_EINVAL;
            }

            struct process *current = process_get_current();
            if (!current) {
                return SYSCALL_EINVAL;
            }

            int job = syscall_num == SYS_FORK_JOB;
            if (job) {
                if (arg2 > 1 || (arg1 && arg2)) {
                    return SYSCALL_EINVAL;
                }
                if ((arg2 && !current->controls_terminal) ||
                    (arg1 && !child_group(current, arg1))) {
                    return SYSCALL_EPERM;
                }
            }
            struct process *child = process_fork(current, control->frame);
            if (!child) {
                return SYSCALL_ENOMEM;
            }
            /* Assign the group and foreground before scheduling the child.
             * This removes the need for a synchronization pipe. */
            if (job) {
                child->pgid = arg1 ? arg1 : child->pid;
                if (arg2) {
                    console_set_foreground(child->pgid);
                }
            }
            scheduler_add(child);
            return child->pid;
        }

        case SYS_EXEC:
            return syscall_exec(arg1, arg2, arg3, caller_cs, frame_ptr, control);

        case SYS_BRK: {
            if (!is_ring3(caller_cs)) {
                return SYSCALL_EPERM;
            }

            struct process *current = process_get_current();
            if (!current) {
                return SYSCALL_EINVAL;
            }

            uint32_t requested_brk = arg1;

            // Query current brk
            if (requested_brk == 0) {
                return current->heap_end;
            }

            // Validate request
            if (requested_brk < current->heap_start || requested_brk > PROCESS_HEAP_LIMIT) {
                return current->heap_end;  // Return current unchanged
            }

            uint32_t old_end_page = (current->heap_end + 0xFFF) & 0xFFFFF000;
            uint32_t new_end_page = (requested_brk + 0xFFF) & 0xFFFFF000;

            /* Growth is lazy. Shrink releases only pages already faulted in. */
            if (new_end_page < old_end_page) {
                for (uint32_t addr = new_end_page; addr < old_end_page;
                     addr += 0x1000) {
                    uint32_t phys = paging_unmap_page_in_directory(current->cr3, addr);
                    if (phys) {
                        frame_release(phys);
                    }
                }
            }

            // Update heap end
            current->heap_end = requested_brk;
            return requested_brk;
        }

        case SYS_WAITPID: {
            /* SYS_WAITPID(pid, status_ptr, options)
             * arg1 = target PID (-1 = any child, >0 = specific child)
             * arg2 = user pointer to uint32_t status (or 0 to skip)
             * arg3 = options (WNOHANG)
             */
            if (!is_ring3(caller_cs)) {
                return SYSCALL_EPERM;
            }

            struct process *current = process_get_current();
            if (!current) {
                return SYSCALL_EINVAL;
            }

            uint32_t target_pid = arg1;
            uint32_t options = arg3;

            /* Validate options: only WNOHANG is supported */
            if (options & ~WNOHANG) {
                return SYSCALL_EINVAL;
            }

            if (arg2 && !is_user_pointer_writable(arg2, sizeof(uint32_t))) {
                return SYSCALL_EFAULT;
            }

            /* Try to find an already-exited child matching the target */
            struct process *child = process_find_exited_child_by_pid(
                current->pid, target_pid);
            if (child) {
                uint32_t encoded_status;
                if (child->killed_by_signal) {
                    encoded_status = W_EXITCODE(0, child->killed_by_signal);
                } else {
                    encoded_status = W_EXITCODE(child->exit_code, 0);
                }
                if (arg2) {
                    if (copy_to_user(arg2, &encoded_status,
                                     sizeof(encoded_status)) !=
                            UACCESS_SUCCESS) {
                        return SYSCALL_EFAULT;
                    }
                }
                child->waited = 1;
                uint32_t child_pid = child->pid;
                process_destroy(child);
                return child_pid;
            }

            /* Check if the target child exists at all */
            if (target_pid != (uint32_t)-1) {
                struct process *target = process_get_by_pid(target_pid);
                if (!target || target->parent_pid != current->pid) {
                    return SYSCALL_ECHILD;
                }
            } else if (!process_has_child(current->pid)) {
                return SYSCALL_ECHILD;
            }

            /* WNOHANG: return 0 immediately if no child has exited */
            if (options & WNOHANG) {
                return 0;
            }

            /* Block until a matching child exits */
            if (!control || !control->frame) {
                return SYSCALL_EAGAIN;
            }

            process_begin_waitpid(current, arg2, target_pid);
            current->wait_is_waitpid = 1;
            uint32_t resume_esp =
                scheduler_block_current((uint32_t)control->frame);
            if (resume_esp == (uint32_t)control->frame) {
                process_cancel_wait(current);
                return SYSCALL_EAGAIN;
            }

            control->switch_requested = 1;
            control->resume_esp = resume_esp;
            return SYSCALL_SUCCESS;
        }

        case SYS_PIPE: {
            /* SYS_PIPE(read_fd_out, write_fd_out)
             * arg1 = user pointer to uint32_t (read end)
             * arg2 = user pointer to uint32_t (write end)
             */
            if (!is_ring3(caller_cs)) {
                return SYSCALL_EPERM;
            }

            struct process *current = process_get_current();
            if (!current) {
                return SYSCALL_EINVAL;
            }

            if (!arg1 || !is_user_pointer_writable(arg1, sizeof(uint32_t)) ||
                !arg2 || !is_user_pointer_writable(arg2, sizeof(uint32_t))) {
                return SYSCALL_EFAULT;
            }

            int read_handle, write_handle;
            if (pipe_create(&read_handle, &write_handle) != 0) {
                return SYSCALL_EMFILE;
            }

            int read_fd = process_fd_install_typed(current,
                PROCESS_FD_PIPE_READ, read_handle, 0);
            if (read_fd < 0) {
                pipe_close(read_handle);
                pipe_close(write_handle);
                return SYSCALL_EMFILE;
            }

            int write_fd = process_fd_install_typed(current,
                PROCESS_FD_PIPE_WRITE, write_handle, 0);
            if (write_fd < 0) {
                process_fd_close(current, read_fd);
                pipe_close(write_handle);
                return SYSCALL_EMFILE;
            }

            uint32_t r_fd = (uint32_t)read_fd;
            uint32_t w_fd = (uint32_t)write_fd;
            if (copy_to_user(arg1, &r_fd, sizeof(uint32_t)) != UACCESS_SUCCESS ||
                copy_to_user(arg2, &w_fd, sizeof(uint32_t)) != UACCESS_SUCCESS) {
                process_fd_close(current, read_fd);
                process_fd_close(current, write_fd);
                return SYSCALL_EFAULT;
            }
            return SYSCALL_SUCCESS;
        }

        case SYS_KILL: {
            /* SYS_KILL(pid, signum)
             * arg1 = target process PID
             * arg2 = signal number
             */
            if (!is_ring3(caller_cs)) {
                return SYSCALL_EPERM;
            }

            struct process *target = process_get_by_pid(arg1);
            if (!target) {
                return SYSCALL_ESRCH;
            }

            if (arg2 >= NSIG ||
                (arg2 != SIGKILL && !(SIG_MASKABLE & (1u << arg2)))) {
                return SYSCALL_EINVAL;
            }

            struct process *current = process_get_current();
            if (!current || target->is_protected ||
                (current->uid != 0 && current->uid != target->uid)) {
                return SYSCALL_EPERM;
            }

            if (process_send_signal(target, arg2) != 0) {
                return SYSCALL_ESRCH;
            }
            return SYSCALL_SUCCESS;
        }

        case SYS_SIGPENDING: {
            /* SYS_SIGPENDING()
             * Returns bitmask of pending signals for the current process.
             */
            if (!is_ring3(caller_cs)) {
                return SYSCALL_EPERM;
            }

            struct process *current = process_get_current();
            if (!current) {
                return SYSCALL_EINVAL;
            }

            return current->pending_signals;
        }

        case SYS_UDP_NODE:
        case SYS_UDP_BIND:
        case SYS_UDP_SEND:
        case SYS_UDP_RECV:
        case SYS_UDP_CLOSE:
        case SYS_SIGPROCMASK:
        case SYS_SIGNAL:
        case SYS_SIGRETURN:
        case SYS_GFX_OPEN:
        case SYS_GFX_BLIT:
        case SYS_GFX_CLOSE:
        case SYS_DUP2:
        case SYS_LSEEK:
        case SYS_READDIR:
        case SYS_UNLINK:
        case SYS_COPYFILE:
        case SYS_AIO_READ_START:
        case SYS_AIO_READ_RESULT:
        case SYS_AIO_READ_CANCEL:
        case SYS_POLL:
        case SYS_CHMOD:
        case SYS_GETUID:
        case SYS_SETUID:
        case SYS_GETGID:
        case SYS_SETGID:
        case SYS_GETGROUPS:
        case SYS_SETGROUPS:
        case SYS_ALARM:
        case SYS_SLEEP:
        case SYS_YIELD:
        case SYS_PROCINFO:
        case SYS_SYSINFO:
        case SYS_REBOOT:
        case SYS_SETPGID:
        case SYS_TCSETPGRP:
        case SYS_SYNC: {
            struct process *current = process_get_current();

            if (!is_ring3(caller_cs)) {
                return SYSCALL_EPERM;
            }
            if (!current) {
                return SYSCALL_EINVAL;
            }
            return syscall_userland(syscall_num, arg1, arg2, arg3, current,
                                    control);
        }

        default:
            return SYSCALL_ENOSYS;
    }
}

uint32_t syscall_handler(uint32_t syscall_num,
                         uint32_t arg1,
                         uint32_t arg2,
                         uint32_t arg3,
                         uint32_t caller_cs,
                         uint32_t frame_ptr) {
    return syscall_handle(syscall_num, arg1, arg2, arg3,
                          caller_cs, frame_ptr, NULL);
}

uint32_t syscall_dispatch(uint32_t frame_esp) {
    struct interrupt_frame *frame = (struct interrupt_frame *)frame_esp;
    struct syscall_dispatch_control control;
    struct process *current;
    uint32_t result;

    if (!frame) {
        return 0;
    }

    control.frame = frame;
    control.resume_esp = frame_esp;
    control.switch_requested = 0;

    current = process_get_current();
    if (current) {
        current->interrupt_frame = 1;
    }

    result = syscall_handle(frame->eax,
                            frame->ebx,
                            frame->ecx,
                            frame->edx,
                            frame->cs,
                            (uint32_t)&frame->eip,
                            &control);
    frame->eax = result;

    if (control.switch_requested) {
        return process_deliver_signals(control.resume_esp);
    }
    return process_deliver_signals(frame_esp);
}
