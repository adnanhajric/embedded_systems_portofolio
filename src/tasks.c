#include <stdint.h>

#include "cm3.h"
#include "scheduler.h"
#include "sensor_task.h"
#include "tasks.h"
#include "uart.h"

#define TASK_STACK_WORDS 256u /* 1 KiB per task - plenty for a print + a few locals */

/* __attribute__((aligned(8))): AAPCS wants the stack 8-byte aligned at
 * exception boundaries; aligning the backing array guarantees the
 * fabricated initial frame (task_stack_init) starts out aligned too. */
static uint32_t stack_a[TASK_STACK_WORDS] __attribute__((aligned(8)));
static uint32_t stack_b[TASK_STACK_WORDS] __attribute__((aligned(8)));
static uint32_t stack_c[TASK_STACK_WORDS] __attribute__((aligned(8)));
static uint32_t stack_idle[TASK_STACK_WORDS] __attribute__((aligned(8)));
static uint32_t stack_sensor[TASK_STACK_WORDS] __attribute__((aligned(8)));

static void demo_task(const char *name)
{
    uint32_t run_count = 0;

    for (;;) {
        run_count++;

        /* The UART is shared state with no locking of its own; without
         * this, a tick landing mid-print interleaves this task's bytes
         * with whichever task runs next. See docs/design.md #6. */
        irq_disable();
        uart_puts("[");
        uart_puts(name);
        uart_puts("] run=");
        uart_put_uint(run_count);
        uart_puts(" tick=");
        uart_put_uint(g_tick_count);
        uart_puts("\n");
        irq_enable();

        /* Sleep until the next tick preempts us instead of burning the
         * rest of this timeslice - keeps output to one line per switch
         * so the round-robin/priority behavior is easy to read. A task
         * that actually has ongoing work would just do it here instead. */
        __asm__ volatile("wfi");
    }
}

static void task_a_main(void) { demo_task("A"); }
static void task_b_main(void) { demo_task("B"); }
static void task_c_main(void) { demo_task("C"); }

static void idle_main(void)
{
    for (;;) {
        irq_disable();
        uart_puts("[idle]\n");
        irq_enable();
        __asm__ volatile("wfi"); /* sleep until the next SysTick wakes us */
    }
}

void tasks_init(void)
{
#if SCHED_USE_PRIORITY
    /* A is strictly higher priority than B/C, and never blocks, so it
     * monopolizes the CPU - B, C and idle starve. That's intentional:
     * see docs/design.md #6 for why this is exactly the failure mode
     * blocking primitives exist to prevent. */
    task_create(task_a_main, stack_a, TASK_STACK_WORDS, 2, "A");
    task_create(task_b_main, stack_b, TASK_STACK_WORDS, 1, "B");
    task_create(task_c_main, stack_c, TASK_STACK_WORDS, 1, "C");
#else
    task_create(task_a_main, stack_a, TASK_STACK_WORDS, 1, "A");
    task_create(task_b_main, stack_b, TASK_STACK_WORDS, 1, "B");
    task_create(task_c_main, stack_c, TASK_STACK_WORDS, 1, "C");
#endif
    task_create(idle_main, stack_idle, TASK_STACK_WORDS, 0, "idle");

    /* Same priority tier as B/C in both scheduling modes: in priority
     * mode this means it starves alongside them while A monopolizes the
     * CPU, same as any other non-critical task would. */
    task_create(sensor_task_main, stack_sensor, TASK_STACK_WORDS, 1, "sensor");
}
