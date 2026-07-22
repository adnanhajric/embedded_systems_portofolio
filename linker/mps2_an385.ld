/*
 * Linker script for QEMU 'mps2-an385' machine (Cortex-M3).
 *
 * Memory map (from ARM MPS2+ AN385 Application Note / QEMU hw/arm/mps2.c):
 *   FLASH (code, "ZBT SSRAM1"): 0x00000000, 4 MiB
 *   RAM   (data, "SRAM")      : 0x20000000, 4 MiB
 */

MEMORY
{
  FLASH (rx)  : ORIGIN = 0x00000000, LENGTH = 4M
  RAM   (rwx) : ORIGIN = 0x20000000, LENGTH = 4M
}

/* Size of the stack and (currently unused) heap, carved out of the top
 * and end of RAM respectively. Adjust if the scheduler needs more. */
STACK_SIZE = 4K;
HEAP_SIZE  = 4K;

ENTRY(Reset_Handler)

SECTIONS
{
    /* Cortex-M3 vector table must sit at the base of the code region so
     * that address 0x0 (== VTOR reset value) holds the initial MSP and
     * reset vector. */
    .isr_vector :
    {
        . = ALIGN(4);
        KEEP(*(.isr_vector))
        . = ALIGN(4);
    } > FLASH

    .text :
    {
        . = ALIGN(4);
        *(.text)
        *(.text*)
        *(.rodata)
        *(.rodata*)
        . = ALIGN(4);
    } > FLASH

    /* Used by startup code to know where to copy .data from. */
    _sidata = LOADADDR(.data);

    .data :
    {
        . = ALIGN(4);
        _sdata = .;
        *(.data)
        *(.data*)
        . = ALIGN(4);
        _edata = .;
    } > RAM AT> FLASH

    .bss :
    {
        . = ALIGN(4);
        _sbss = .;
        *(.bss)
        *(.bss*)
        *(COMMON)
        . = ALIGN(4);
        _ebss = .;
    } > RAM

    .heap (NOLOAD) :
    {
        . = ALIGN(8);
        _sheap = .;
        . = . + HEAP_SIZE;
        _eheap = .;
    } > RAM

    .stack (NOLOAD) :
    {
        . = ALIGN(8);
        _sstack = .;
        . = . + STACK_SIZE;
        . = ALIGN(8);
        _estack = .;
    } > RAM

    /DISCARD/ :
    {
        *(.comment)
        *(.ARM.attributes)
    }
}
