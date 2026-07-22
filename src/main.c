#include "scheduler.h"
#include "tasks.h"
#include "uart.h"

int main(void)
{
    uart_init();
    uart_puts("microwee: preemptive scheduler booting on Cortex-M3 (mps2-an385)\n");
#if SCHED_USE_PRIORITY
    uart_puts("scheduler policy: static priority (A > B == C > idle)\n");
#else
    uart_puts("scheduler policy: round robin\n");
#endif

    scheduler_init();
    tasks_init();
    scheduler_start(); /* does not return: hands off to task A via SVC */

    while (1) {
        /* unreachable */
    }
}
