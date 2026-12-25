#ifndef SCHEDULER_H
#define SCHEDULER_H

#include "process.h"

/* Implemented by the low-level context switch in kernel/usermode.asm. */
void context_switch(uint32_t *save_esp, uint32_t *load_esp);

void scheduler_init(void);
void scheduler_add(struct process *proc);
void scheduler_schedule(void);
void scheduler_tick(void);
uint32_t scheduler_preempt(uint32_t interrupted_esp);
uint32_t scheduler_block_current(uint32_t interrupted_esp);
uint32_t scheduler_exit_current(uint32_t interrupted_esp);
void scheduler_set_preemption_enabled(int enabled);
/* Task that runs only when nothing else can. It is never queued. */
void scheduler_set_idle(struct process *proc);
void scheduler_set_priority(struct process *proc, uint32_t priority);
uint32_t scheduler_get_count(void);
struct process *scheduler_get_current(void);
void scheduler_set_current(struct process *proc);
void scheduler_wake(struct process *proc);
void scheduler_remove(struct process *proc);
void yield(void);

#endif
