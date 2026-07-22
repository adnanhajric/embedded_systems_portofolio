#include "scheduler.h"
#include "cm3.h"

/* Nominal CPU clock for the MPS2 AN385 Cortex-M3 image (matches ARM's
 * AN385 documentation and the CMSIS device files shipped for this
 * board); SysTick's CLKSOURCE=1 ties it to this clock. */
#define SYSTEM_CORE_CLOCK_HZ 25000000UL
#define TICK_HZ 10UL /* 100 ms/tick - slow on purpose, see README */

tcb_t *volatile current_task;
volatile uint32_t g_tick_count;

static tcb_t task_pool[MAX_TASKS];
static uint8_t task_count;

static void task_return_trap(void)
{
    /* A task function is never supposed to return (there's no
     * "task exit" facility). Trap here instead of running off into
     * whatever garbage follows in memory. */
    while (1) {
    }
}

/*
 * Fabricate an initial stack frame for a task that has never run, so
 * that the very first time it's switched in, the restore code in
 * context_switch.s can treat it exactly like a task that was previously
 * preempted.
 *
 * Layout built (see docs/design.md for the full picture), from low to
 * high address, matching what PendSV_Handler's ldmia/exception-return
 * expects to find:
 *
 *   R4 R5 R6 R7 R8 R9 R10 R11  R0 R1 R2 R3 R12 LR PC xPSR
 *   \----- software-saved -----/ \------ hardware frame ------/
 *
 * stack_top must point one word past the end of the task's stack array
 * (i.e. its highest address); returns the initial saved SP.
 */
static uint32_t *task_stack_init(uint32_t *stack_top, void (*entry)(void))
{
    uint32_t *sp = stack_top;

    /* Hardware-stacked frame (what exception entry/return pushes/pops). */
    *(--sp) = 0x01000000u;                /* xPSR: Thumb (T) bit must be set */
    *(--sp) = (uint32_t)entry;            /* PC: task entry point            */
    *(--sp) = (uint32_t)task_return_trap; /* LR: in case the task returns    */
    *(--sp) = 0x12121212u;                /* R12                             */
    *(--sp) = 0x03030303u;                /* R3                              */
    *(--sp) = 0x02020202u;                /* R2                              */
    *(--sp) = 0x01010101u;                /* R1                              */
    *(--sp) = 0x00000000u;                /* R0 (would be argc/task-arg)     */

    /* Software-saved registers (what PendSV_Handler pushes/pops by hand).
     * Values are poison patterns, not garbage - they're never actually
     * consumed by task code since a task's compiler-generated prologue
     * doesn't assume any particular R4-R11 contents on first entry. */
    *(--sp) = 0x11111111u; /* R11 */
    *(--sp) = 0x10101010u; /* R10 */
    *(--sp) = 0x09090909u; /* R9  */
    *(--sp) = 0x08080808u; /* R8  */
    *(--sp) = 0x07070707u; /* R7  */
    *(--sp) = 0x06060606u; /* R6  */
    *(--sp) = 0x05050505u; /* R5  */
    *(--sp) = 0x04040404u; /* R4  */

    return sp;
}

void scheduler_init(void)
{
    task_count = 0;
    current_task = NULL;
    g_tick_count = 0;
}

tcb_t *task_create(void (*entry)(void), uint32_t *stack_base,
                    size_t stack_words, uint8_t priority, const char *name)
{
    if (task_count >= MAX_TASKS) {
        return NULL;
    }

    tcb_t *tcb = &task_pool[task_count++];
    tcb->sp = task_stack_init(stack_base + stack_words, entry);
    tcb->stack_base = stack_base;
    tcb->priority = priority;
    tcb->state = TASK_READY;
    tcb->name = name;
    return tcb;
}

/* Picks the next task to run, starting the search just after `current`
 * and wrapping around (round robin). In priority mode, only tasks tied
 * for the highest READY priority are eligible. */
static tcb_t *scheduler_select_next(tcb_t *current)
{
    uint8_t start = (uint8_t)(current - task_pool);
    uint8_t i;

#if SCHED_USE_PRIORITY
    uint8_t best_prio = 0;
    for (i = 0; i < task_count; i++) {
        if (task_pool[i].state == TASK_READY && task_pool[i].priority > best_prio) {
            best_prio = task_pool[i].priority;
        }
    }
#endif

    for (i = 1; i <= task_count; i++) {
        uint8_t idx = (uint8_t)((start + i) % task_count);
        tcb_t *cand = &task_pool[idx];

        if (cand->state != TASK_READY) {
            continue;
        }
#if SCHED_USE_PRIORITY
        if (cand->priority != best_prio) {
            continue;
        }
#endif
        return cand;
    }

    return current; /* nothing else eligible - keep running current */
}

void scheduler_switch_task(void)
{
    current_task = scheduler_select_next(current_task);
}

static void systick_init(void)
{
    SYST_RVR = (SYSTEM_CORE_CLOCK_HZ / TICK_HZ) - 1u;
    SYST_CVR = 0;
    SYST_CSR = SYST_CSR_CLKSOURCE | SYST_CSR_TICKINT | SYST_CSR_ENABLE;
}

/* PendSV must run at the lowest priority in the system so a switch never
 * happens in the middle of other interrupt work; SysTick sits one level
 * above it so it can always fire on time and pend PendSV. See
 * docs/design.md "Exception model" for the full rationale. */
static void priorities_init(void)
{
    SCB_SHPR3_BYTES[3] = 0xF0; /* SysTick priority */
    SCB_SHPR3_BYTES[2] = 0xFF; /* PendSV priority (lowest possible) */
}

void SysTick_Handler(void)
{
    g_tick_count++;
    SCB_ICSR = ICSR_PENDSVSET; /* request a context switch; PendSV runs once nothing higher-priority is active */
}

void scheduler_start(void)
{
    priorities_init();
    systick_init();

    current_task = &task_pool[0];

    /* Bootstraps the very first task. There's no prior task to save, so
     * this can't reuse PendSV_Handler's save phase - SVC_Handler in
     * context_switch.s runs just the restore phase once. */
    __asm__ volatile("svc 0" ::: "memory");

    while (1) {
        /* unreachable: SVC_Handler hands control to task_pool[0] and never returns here */
    }
}
