#include <stdint.h>

/* Symbols provided by linker/mps2_an385.ld */
extern uint32_t _estack;
extern uint32_t _sidata;
extern uint32_t _sdata;
extern uint32_t _edata;
extern uint32_t _sbss;
extern uint32_t _ebss;

int main(void);

void Reset_Handler(void);
void Default_Handler(void);

void NMI_Handler(void)        __attribute__((weak, alias("Default_Handler")));
void HardFault_Handler(void)  __attribute__((weak, alias("Default_Handler")));
void MemManage_Handler(void)  __attribute__((weak, alias("Default_Handler")));
void BusFault_Handler(void)   __attribute__((weak, alias("Default_Handler")));
void UsageFault_Handler(void) __attribute__((weak, alias("Default_Handler")));
void SVC_Handler(void)        __attribute__((weak, alias("Default_Handler")));
void DebugMon_Handler(void)   __attribute__((weak, alias("Default_Handler")));
void PendSV_Handler(void)     __attribute__((weak, alias("Default_Handler")));
void SysTick_Handler(void)    __attribute__((weak, alias("Default_Handler")));
void IRQ_Handler(void)        __attribute__((weak, alias("Default_Handler")));

typedef void (*isr_ptr)(void);

/*
 * Cortex-M vector table. On reset the CPU loads SP from entry 0 and PC
 * from entry 1 automatically (in hardware) - no assembly required.
 * Entries 16..47 cover the MPS2 AN385's external interrupt lines
 * (SysTick, UART RX/TX, etc.); they all point at Default_Handler until
 * the scheduler wires up SysTick/PendSV.
 */
__attribute__((section(".isr_vector"), used))
const isr_ptr vector_table[48] = {
    (isr_ptr)&_estack,   /* 0:  initial Main Stack Pointer   */
    Reset_Handler,       /* 1:  Reset                        */
    NMI_Handler,         /* 2:  NMI                          */
    HardFault_Handler,   /* 3:  Hard fault                   */
    MemManage_Handler,   /* 4:  Memory management fault      */
    BusFault_Handler,    /* 5:  Bus fault                    */
    UsageFault_Handler,  /* 6:  Usage fault                  */
    0, 0, 0, 0,          /* 7-10: reserved                   */
    SVC_Handler,         /* 11: SVCall                       */
    DebugMon_Handler,    /* 12: Debug monitor                */
    0,                   /* 13: reserved                     */
    PendSV_Handler,      /* 14: PendSV                       */
    SysTick_Handler,     /* 15: SysTick                      */
    [16 ... 47] = IRQ_Handler, /* External interrupts 0..31  */
};

void Reset_Handler(void)
{
    uint32_t *src = &_sidata;
    uint32_t *dst = &_sdata;

    while (dst < &_edata) {
        *dst++ = *src++;
    }

    dst = &_sbss;
    while (dst < &_ebss) {
        *dst++ = 0;
    }

    main();

    while (1) {
        /* main() should never return; hang if it does */
    }
}

void Default_Handler(void)
{
    while (1) {
        /* unhandled exception/interrupt - spin so it's visible under gdb */
    }
}
