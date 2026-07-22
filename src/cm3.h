#ifndef CM3_H
#define CM3_H

#include <stdint.h>

/* Cortex-M3 System Control Block / SysTick registers used by the
 * scheduler. Addresses are architectural (System Control Space), not
 * board-specific - identical on every Cortex-M3 part. */

#define SCB_ICSR (*(volatile uint32_t *)0xE000ED04u)
#define ICSR_PENDSVSET (1u << 28) /* write 1 to pend a PendSV exception */

/* SHPR3 holds the priority of SysTick (byte 3, bits[31:24]) and PendSV
 * (byte 2, bits[23:16]). Accessed as bytes to avoid read-modify-write of
 * unrelated fields. */
#define SCB_SHPR3_BYTES ((volatile uint8_t *)0xE000ED20u)

#define SYST_CSR (*(volatile uint32_t *)0xE000E010u)
#define SYST_RVR (*(volatile uint32_t *)0xE000E014u)
#define SYST_CVR (*(volatile uint32_t *)0xE000E018u)

#define SYST_CSR_ENABLE (1u << 0)
#define SYST_CSR_TICKINT (1u << 1)
#define SYST_CSR_CLKSOURCE (1u << 2) /* 1 = core clock */

/* Minimal critical section: mask all maskable interrupts via PRIMASK.
 * Not a mutex/semaphore - just raw IRQ gating, the most primitive tool
 * available, used only to keep a single UART line from being torn apart
 * by a mid-print context switch. See docs/design.md #6. */
static inline void irq_disable(void)
{
    __asm__ volatile("cpsid i" ::: "memory");
}

static inline void irq_enable(void)
{
    __asm__ volatile("cpsie i" ::: "memory");
}

#endif /* CM3_H */
