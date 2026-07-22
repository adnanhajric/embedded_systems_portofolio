# microwee

> Detailed docs for the scheduler project (repo root). See the
> [top-level README](../README.md) for how this fits alongside the other
> two projects in this repo. Commands below assume you're in the repo
> root, one level up from this file.

A minimal preemptive scheduler for Cortex-M3, written from scratch in C
against bare metal registers - no vendor HAL, no CMSIS, no FreeRTOS or any
other RTOS library. It runs entirely under QEMU, so no hardware is
required. The goal is to demonstrate, at the register/interrupt level,
what a scheduler actually does: vector table and reset handling, stack
setup, SysTick-driven ticking, and hand-written PendSV-based context
switches (the genuinely non-trivial part - see
[`design.md`](design.md) #1-3). It's deliberately scoped down
from there: a fixed set of always-ready tasks, no blocking primitives, no
dynamic allocation, single-core only - see
[`design.md`](design.md) #6 for the full list of what a
production RTOS adds on top of this.

## Target

- **Board**: QEMU `mps2-an385` (ARM MPS2+ AN385 FPGA image, Cortex-M3)
- **Why this machine**: it's a plain Cortex-M3 with no MMU/caches to
  reason about, a well-documented memory map, and a CMSDK UART that QEMU
  wires straight to stdio via `-nographic` - no semihosting or extra
  devices needed to get text out.
- **Toolchain**: `arm-none-eabi-gcc` / `arm-none-eabi-gdb` (this system
  uses `gdb-multiarch` in place of `arm-none-eabi-gdb`, since Ubuntu no
  longer ships a standalone `gdb-arm-none-eabi` package - it debugs ARM
  targets identically)
- **Build system**: a single handwritten Makefile (no CMake - the project
  is small enough that it isn't worth it)

## Memory map (mps2-an385)

Per the ARM MPS2+ AN385 Application Note and QEMU's `hw/arm/mps2.c`:

| Region | Base         | Size | Use                    |
|--------|--------------|------|-------------------------|
| FLASH  | `0x00000000` | 4 MiB | code (vector table, .text, .rodata) |
| RAM    | `0x20000000` | 4 MiB | .data, .bss, heap, stack |
| UART0  | `0x40004000` | -    | CMSDK APB UART, wired to QEMU's stdio chardev |

See `linker/mps2_an385.ld` for the exact section layout.

## Project layout

```
src/
  startup.c          vector table + Reset_Handler (no assembly needed - see docs/01-bringup.md)
  main.c             boot sequence: uart_init -> scheduler_init -> tasks_init -> scheduler_start
  uart.c/.h          CMSDK UART0 driver (init, putc, puts, decimal print)
  cm3.h              SCB/SysTick register defs + irq_disable()/irq_enable()
  scheduler.c/.h     TCB pool, task_create, round-robin/priority selection, SysTick_Handler
  context_switch.s   PendSV_Handler + SVC_Handler - the only hand-written asm in the project
  tasks.c/.h         demo tasks (A, B, C, idle)
  sensor_task.c/.h   framed sensor-reading task (start/id/value/checksum) for the project_4 integration demo
linker/     mps2_an385.ld - linker script for the memory map above
docs/       README.md (this file), 01-bringup.md (toolchain/memory-map bring-up), design.md (scheduler internals)
Makefile    build / run / debug targets
```

## Status

Stage 2 complete: a from-scratch preemptive scheduler - SysTick-driven
tick, PendSV context switching (hand-written R4-R11 save/restore, PSP/MSP
split), round-robin scheduling with an optional static-priority mode, and
an idle task. See [`design.md`](design.md) for the exception
model, stack frame layout, and a sequence diagram of one context switch.

Stage 1 (toolchain + memory map bring-up) is documented in
[`01-bringup.md`](01-bringup.md).

## Build

```sh
make                          # builds build/firmware.elf (round robin, the default)
make SCHED_USE_PRIORITY=1     # static-priority build instead (see docs/design.md #6)
make size                     # arm-none-eabi-size report
make clean
```

## Run

```sh
make run
```

which runs:

```sh
qemu-system-arm -M mps2-an385 -cpu cortex-m3 -kernel build/firmware.elf -nographic
```

Expected output (round robin - default): tasks A, B, and C each print a
line with their run count and the current tick, and the idle task prints
once whenever nothing else is ready, cycling fairly:

```
microwee: preemptive scheduler booting on Cortex-M3 (mps2-an385)
scheduler policy: round robin
[A] run=1 tick=0
[B] run=1 tick=1
[C] run=1 tick=2
[idle]
[A] run=2 tick=4
[B] run=2 tick=5
[C] run=2 tick=6
[idle]
```

With `make clean && make SCHED_USE_PRIORITY=1 run`, task A (the only
priority-2 task) monopolizes the CPU and B/C/idle never print at all -
that's deliberate starvation, demonstrating strict static-priority
scheduling with no blocking primitives to let anything else run. See
[`design.md`](design.md) #6 for why.

The tick rate defaults to a slow 10 Hz (100 ms/tick) specifically so the
console output is readable rather than flooding by - see
`TICK_HZ` in `src/scheduler.c` to change it.

`-nographic` connects the board's UART0 straight to your terminal's
stdio, so no semihosting is needed. Press `Ctrl-A` then `X` to exit QEMU.

## Debug

```sh
make debug      # starts QEMU halted, listening on tcp::1234
make attach      # in another terminal: gdb-multiarch -ex "target remote :1234" build/firmware.elf
```

## Integration demo

`make run-net` exposes UART0 on `tcp::5555` instead of only stdio
(`-serial tcp::5555,server,nowait`), so a host process can connect to it.
This firmware's `sensor` task emits a framed reading (start byte, sensor
ID, value, checksum - see `src/sensor_task.h`) alongside the demo tasks'
text, interleaved on the same UART. [`project_4/`](../project_4/) consumes
that stream and writes each reading into `project_2`'s kernel driver - see
[`project_4/docs/system-architecture.md`](../project_4/docs/system-architecture.md)
for the full end-to-end picture.
