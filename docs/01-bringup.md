# Stage 1: toolchain and memory-map bring-up

Goal: prove the toolchain, linker script, and QEMU invocation agree on the
same memory map *before* writing any scheduler logic, so that later bugs
can be attributed to the scheduler rather than to a bad linker script or
wrong vector table.

## Decisions

- **Machine**: `mps2-an385`. A plain Cortex-M3 (no FPU, no MMU, no
  caches) keeps the register-level story simple, and QEMU's CMSDK UART
  model connects directly to stdio via `-nographic`.
- **Output path**: UART0 (CMSDK APB UART @ `0x40004000`), not
  semihosting. Semihosting is easier for a one-off print but works via
  a `bkpt` trap into the debug host, which doesn't reflect anything a
  real interrupt-driven kernel does. Driving the UART registers directly
  is the same style of code the scheduler will later use for SysTick and
  NVIC, and it means removing `-semihosting` from the QEMU invocation
  doesn't break output.
- **Reset handling**: no assembly required. On Cortex-M, hardware loads
  `MSP` from vector table entry 0 and `PC` from entry 1 automatically on
  reset - `Reset_Handler` can be a plain C function (see `src/startup.c`).
- **Vector table size**: 48 entries (16 core exceptions + 32 external
  IRQs). AN385 doesn't use anywhere near 32 IRQ lines, but reserving the
  full range up front avoids resizing the table later when SysTick/PendSV
  wiring is added - those are core exceptions (slots 14/15) anyway, only
  UART RX/TX interrupts would land in the external range.

## Memory map source

Cross-checked against two independent sources to avoid trusting either
blindly:

1. ARM's MPS2+ AN385 Application Note (the FPGA image QEMU emulates).
2. QEMU's own model, `hw/arm/mps2.c` (Debian qemu-system-arm 6.2.0
   package, `mps2-an385` machine).

Both agree: code region at `0x00000000` (4 MiB), SRAM at `0x20000000`
(4 MiB), CMSDK UART0 at `0x40004000`.

## Verification

```sh
make run
```

prints the hello-world banner over UART0 and QEMU exits cleanly on
Ctrl-A X, confirming: vector table is read correctly at reset, `.data`/
`.bss` init in `Reset_Handler` doesn't corrupt anything, and UART0's
address/register layout match QEMU's model.
