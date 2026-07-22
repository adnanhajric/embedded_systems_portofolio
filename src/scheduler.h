#ifndef SCHEDULER_H
#define SCHEDULER_H

#include <stddef.h>
#include <stdint.h>

/* 0 = plain round robin (priority field ignored).
 * 1 = static-priority scheduling: the highest-priority READY task always
 *     runs; tasks at the same priority round-robin against each other.
 * Set via `make SCHED_USE_PRIORITY=1`. See docs/design.md for what this
 * does to the demo tasks (priority mode lets task A starve B/C - on
 * purpose, see docs/design.md #6). */
#ifndef SCHED_USE_PRIORITY
#define SCHED_USE_PRIORITY 0
#endif

#define MAX_TASKS 8

typedef enum {
    TASK_READY = 0,
    /* No TASK_BLOCKED/TASK_SLEEPING yet - there are no blocking
     * primitives in this scheduler. See docs/design.md #6. */
} task_state_t;

/* NOTE: `sp` must stay the first member - src/context_switch.s reads and
 * writes tcb_t.sp via a plain offset-0 load/store on a tcb_t*. */
typedef struct tcb {
    uint32_t *sp;
    const char *name;
    uint8_t priority; /* higher value = higher priority */
    task_state_t state;
    uint32_t *stack_base;
} tcb_t;

/* current_task is read/written directly by context_switch.s (PendSV_Handler,
 * SVC_Handler), so it must have external linkage and a stable name. */
extern tcb_t *volatile current_task;
extern volatile uint32_t g_tick_count;

void scheduler_init(void);

tcb_t *task_create(void (*entry)(void), uint32_t *stack_base,
                    size_t stack_words, uint8_t priority, const char *name);

/* Starts the timer/interrupt priorities and launches task_pool[0] via a
 * one-shot SVC. Does not return. */
void scheduler_start(void);

/* Called from PendSV_Handler after it has saved the outgoing task's
 * context; selects the next task to run and updates current_task. */
void scheduler_switch_task(void);

#endif /* SCHEDULER_H */
