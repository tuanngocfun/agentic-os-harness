#ifndef PROCESS_H
#define PROCESS_H

#include <stdint.h>
#include "interrupt_frame.h"
#include "syscall.h"

#define MAX_PROCESSES 16
#define KERNEL_STACK_SIZE 4096
#define USER_STACK_SIZE 4096
#define USER_STACK_TOP 0xB0000000u
#define USER_STACK_BOTTOM (USER_STACK_TOP - USER_STACK_SIZE)
#define USER_STACK_GUARD_BOTTOM (USER_STACK_BOTTOM - USER_STACK_SIZE)
/* Stacks of exec'd programs grow on demand down to this limit. */
#define USER_STACK_GROWTH_LIMIT (USER_STACK_TOP - 0x10000u)
#define PROCESS_NAME_MAX 32
#define PROCESS_DEFAULT_PRIORITY 1
#define PROCESS_MAX_PRIORITY 16
#define PROCESS_HEAP_START 0x90000000u
#define PROCESS_HEAP_LIMIT 0xA0000000u
#define PROCESS_MAX_FDS 16
#define PROCESS_FD_CLOEXEC 0x0001u
#define PROCESS_TEST_MARKER_WORDS 2

enum block_reason {
    BLOCK_NONE = 0,
    BLOCK_WAIT_CHILD,
    BLOCK_PIPE_READ,
    BLOCK_PIPE_WRITE,
    BLOCK_CONSOLE_READ,
    BLOCK_SLEEP,
    BLOCK_POLL
};

enum process_fd_kind {
    PROCESS_FD_NONE = 0,
    PROCESS_FD_VFS,
    PROCESS_FD_PIPE_READ,
    PROCESS_FD_PIPE_WRITE,
    PROCESS_FD_CONSOLE
};

struct process_fd {
    enum process_fd_kind kind;
    int32_t handle;
    uint32_t flags;
};

enum process_state {
    PROCESS_DEAD = 0,
    PROCESS_READY,
    PROCESS_RUNNING,
    PROCESS_BLOCKED,
    PROCESS_ZOMBIE
};

struct signal_action {
    uint32_t handler;
    uint32_t trampoline;
};

struct signal_state {
    uint32_t mask;
    struct signal_action actions[6]; /* One for each maskable signal. */
    /* Handlers are serialized. Only the kernel can edit the return frame. */
    uint32_t active;
    uint32_t saved_mask;
    struct interrupt_frame saved_frame;
};

struct process {
    uint32_t pid;
    uint32_t esp;
    uint32_t ebp;
    uint32_t eip;
    uint32_t cr3;
    uint32_t interrupt_frame;
    uint32_t priority;
    uint32_t dynamic_priority;
    uint32_t run_count;
    uint64_t test_marker_permissions[PROCESS_TEST_MARKER_WORDS];
    enum process_state state;
    uint32_t *kernel_stack;
    uint32_t *user_stack;
    struct process *next;

    // Process lifecycle fields
    uint32_t parent_pid;        // Parent process ID (0 = no parent)
    uint32_t exit_code;         // Exit status code
    uint32_t exited;            // 1 if process has exited
    uint32_t waited;            // 1 if parent has waited on this process
    uint32_t waiting_for_child; // 1 while blocked in SYS_WAIT/SYS_WAITPID
    uint32_t wait_target_pid;   // PID to wait for (-1 = any)
    uint32_t wait_status_ptr;   // Parent user pointer supplied to SYS_WAIT
    uint32_t wait_result_status;
    uint32_t wait_completion_pending;
    uint32_t wait_is_waitpid;   // 1 if blocked via SYS_WAITPID (POSIX status)

    // Blocking reason for generic wake
    enum block_reason block_reason;
    int32_t blocked_fd;
    uint32_t blocked_buffer;
    uint32_t blocked_count;
    uint32_t wake_tick;         // Deadline for sleep or finite poll
    int poll_timed;
    struct pollfd poll_fds[POLL_MAX_FDS];

    // Identity and terminal control
    char name[PROCESS_NAME_MAX];
    uint32_t uid;               // Inherited across fork and preserved across exec
    uint32_t gid;               // Primary file group, 0 for none
    uint64_t supplementary_groups;
    uint32_t pgid;              // Process group, inherited across fork
    uint32_t is_protected;      // Kernel task or init: ring 3 cannot signal it
    uint32_t controls_terminal; // Survives Ctrl-C (the interactive shell)

    // Signal state
    struct signal_state signals;
    uint32_t alarm_ticks;       // Independent of sleep, never copied by fork
    uint32_t pending_signals;   // Bitmask of pending signals (bits 0-31)
    uint32_t killed_by_signal;  // Non-zero if killed by signal (signal number)

    // Memory management
    uint32_t heap_start;        // User heap start address
    uint32_t heap_end;          // Current heap end (brk)
    uint32_t stack_limit;       // Lowest growable stack address (0 = fixed)

    /* One private completion, dropped on successful exec or exit. */
    struct vfs_read_request *async_read;

    // Local descriptors reference refcounted VFS open-file descriptions.
    struct process_fd fds[PROCESS_MAX_FDS];
};

void process_init(void);
struct process *process_create(uint32_t entry_point, int is_user);
struct process *process_create_preemptive(uint32_t entry_point);
struct process *process_fork(struct process *parent,
                             const struct interrupt_frame *parent_frame);
void process_destroy(struct process *proc);
struct process *process_get_current(void);
struct process *process_get_by_pid(uint32_t pid);
struct process *process_find_exited_child(uint32_t parent_pid);
int process_has_child(uint32_t parent_pid);
void process_begin_wait(struct process *proc, uint32_t status_ptr);
void process_cancel_wait(struct process *proc);
void process_mark_exit(struct process *proc, uint32_t exit_code);
void process_complete_context_switch(void);
uint32_t process_get_count(void);
void process_set_address_space(struct process *proc, uint32_t cr3);
/* Kernel-owned, one-shot permissions for selftest marker emission. */
int process_allow_test_marker(struct process *proc, uint32_t marker);
int process_consume_test_marker(struct process *proc, uint32_t marker);
void process_clear_test_markers(struct process *proc);
void process_discard_read(struct process *proc);
void process_fd_table_init(struct process *proc);
/* Lowest unused descriptor, or VFS_EMFILE. */
int process_fd_find_free(const struct process *proc);
int process_fd_install(struct process *proc, int handle, uint32_t flags);
int process_fd_install_typed(struct process *proc, enum process_fd_kind kind,
                             int handle, uint32_t flags);
int process_fd_get(const struct process *proc, int fd,
                   enum process_fd_kind *kind, int *handle);
int process_fd_resolve(const struct process *proc, int fd);
int process_fd_close(struct process *proc, int fd);
void process_fd_close_on_exec(struct process *proc);
void process_fd_close_all(struct process *proc);
/* Make new_fd refer to the same open object as old_fd, closing new_fd first. */
int process_fd_duplicate(struct process *proc, int old_fd, int new_fd);
int process_fd_inherit(struct process *child, const struct process *parent);

/* Waitpid helpers */
struct process *process_find_exited_child_by_pid(uint32_t parent_pid,
                                                   uint32_t target_pid);
void process_begin_waitpid(struct process *proc, uint32_t status_ptr,
                           uint32_t target_pid);
int process_has_child_by_pid(uint32_t parent_pid, uint32_t target_pid);
int process_has_exited_child(uint32_t parent_pid);
void process_wake_pipe_waiter(int pipe_index, enum block_reason reason);
void process_begin_pipe_wait(struct process *proc, enum block_reason reason,
                             int fd, uint32_t buffer, uint32_t count);

/* Console and timer wakeups, called from interrupt context. */
void process_begin_console_wait(struct process *proc, uint32_t buffer,
                                uint32_t count);
int process_may_read_console(const struct process *proc);
int process_may_write_console(const struct process *proc);
void process_wake_console_reader(void);
void process_begin_sleep(struct process *proc, uint32_t wake_tick);
void process_wake_sleepers(uint32_t now);
uint32_t process_poll_scan(struct process *proc, uint32_t count);

/* Table slot `index`, or NULL past the end. Slots may be PROCESS_DEAD. */
struct process *process_at(uint32_t index);
void process_set_name(struct process *proc, const char *path);
/* Lowest address the stack may reach; the guard page sits right below it. */
uint32_t process_stack_floor(const struct process *proc);

/* Ctrl-C sends SIGINT to ordinary processes in the group. Returns how many. */
int process_interrupt_group(uint32_t pgid);
/* End the current process after a CPU exception raised in ring 3. */
void process_mark_fault_exit(struct process *proc, uint32_t signum,
                             uint32_t exit_code);

/* Signal helpers */
void process_signal_init(struct process *proc);
void process_signal_exec(struct process *proc);
uint32_t process_signal_install(struct process *proc, uint32_t signum,
                                uint32_t handler, uint32_t trampoline);
int process_send_signal(struct process *proc, uint32_t signum);
void process_mark_signal_exit(struct process *proc, uint32_t signum);
uint32_t process_deliver_signals(uint32_t frame_esp);

#endif
