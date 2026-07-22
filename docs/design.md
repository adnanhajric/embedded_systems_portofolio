# Scheduler design

This covers the preemptive scheduler added on top of the Stage 1 bring-up
(see [`01-bringup.md`](01-bringup.md)): fixed-size statically-allocated
tasks, a SysTick tick source, PendSV-driven context switching, and
round-robin/static-priority selection. Source: `src/scheduler.{c,h}`,
`src/context_switch.s`, `src/tasks.c`, `src/cm3.h`.

## 1. Exception model: why PendSV, not SysTick

`SysTick_Handler` (`src/scheduler.c`) does almost nothing:

```c
void SysTick_Handler(void)
{
    g_tick_count++;
    SCB_ICSR = ICSR_PENDSVSET; /* just request a switch */
}
```

The actual register save/restore happens in `PendSV_Handler`
(`src/context_switch.s`), a separate exception. Two reasons this split
matters, not just style:

**PendSV is set to the lowest priority in the system** (`SHPR3` byte 2 =
`0xFF`), one notch below SysTick (byte 3 = `0xF0`, see
`priorities_init()`). That guarantees a context switch never happens in
the middle of other interrupt work. If SysTick did the switch directly at
its own (higher) priority, and some other higher-priority interrupt were
active or arrived mid-tick, the switch would either preempt work that
should have finished first, or the fault/interrupt logic would need to
special-case "an exception is currently swapping stacks." Deferring the
actual switch to the lowest-priority exception means it only ever runs
once *everything else* pending has been serviced - by construction, there
is nothing left to preempt.

**Tail-chaining.** If SysTick fires and PendSV is already pending (or
becomes pending immediately after), the Cortex-M3 skips the wasted
unstack-then-immediately-restack pair at the exception boundary and
jumps straight into the next handler, reusing the already-stacked frame.
Splitting "notice a tick happened" (SysTick, cheap, must run on time)
from "do the expensive save/restore" (PendSV, runs once, always last) is
exactly the case tail-chaining is designed for. Doing both in one
handler would forfeit that.

This is also why the `SysTick_Handler` -> `SCB_ICSR = ICSR_PENDSVSET`
write is a plain assignment, not `|=`: `ICSR` mixes read-only status bits
with write-1-to-set/clear bits, and a read-modify-write risks reasserting
a stale status bit. Writing just the one bit you mean is the documented,
correct idiom.

## 2. Stack frame layout

Every task has its own statically-allocated stack (`src/tasks.c`), and
runs in Thread mode using **PSP** (Process Stack Pointer). The kernel
itself (`Reset_Handler`, `main`, and every exception handler - SysTick,
PendSV, SVC) runs on **MSP** (Main Stack Pointer), sized by
`linker/mps2_an385.ld`'s `.stack` section. These stacks never overlap or
interact, matching how a real kernel separates its own execution context
from task contexts.

On any exception entry while a task is running, the CPU automatically
pushes 8 words onto **PSP** - this is hardware behavior, not something
`PendSV_Handler` does:

```
        low address                                    high address
PSP ->  [ R0 ][ R1 ][ R2 ][ R3 ][ R12 ][ LR ][ PC ][ xPSR ]
        \____________________ hardware frame ____________________/
```

`PendSV_Handler` only has to account for the 8 registers the hardware
*doesn't* save - R4-R11 - which it pushes by hand, immediately below
that frame:

```
        low address                                                        high address
sp ->   [ R4 ][ R5 ][ R6 ][ R7 ][ R8 ][ R9 ][ R10 ][ R11 ][ R0 ][ R1 ][ R2 ][ R3 ][ R12 ][ LR ][ PC ][ xPSR ]
        \_______________ software frame (ours) ________________/ \____________ hardware frame ____________/
```

16 words (64 bytes) total per saved context. `tcb_t.sp` (the first field
of the TCB, by contract with `context_switch.s`) always points at the
low end of this block - i.e. at R4 - whenever a task isn't currently
running.

A task that has never run yet needs this same layout fabricated before
its first switch-in, so the *general* restore path (pop R4-R11, then let
hardware exception-return pop the rest) works identically whether a task
is running for the first time or resuming after being preempted.
`task_stack_init()` in `scheduler.c` builds exactly this frame: real
values for PC (the task's entry point) and xPSR (Thumb bit set, per
architecture requirement), poison patterns for the rest, since nothing
depends on a fresh task's initial register contents.

## 3. One context switch, tick to resumed task

```mermaid
sequenceDiagram
    participant A as Task A (PSP)
    participant SysTick as SysTick_Handler (MSP)
    participant PendSV as PendSV_Handler (MSP)
    participant B as Task B (PSP)

    Note over A: running, using PSP
    A->>SysTick: SysTick fires (timer expires)
    Note over A: HW auto-pushes {R0-R3,R12,LR,PC,xPSR} onto A's PSP stack
    SysTick->>SysTick: g_tick_count++
    SysTick->>SysTick: ICSR = PENDSVSET
    SysTick-->>PendSV: return (tail-chained, no full unstack/restack)
    PendSV->>PendSV: MRS r0, psp
    PendSV->>PendSV: STMDB r0!, {r4-r11}  (save A's R4-R11)
    PendSV->>PendSV: current_task->sp = r0
    PendSV->>PendSV: BL scheduler_switch_task() -> current_task = B
    PendSV->>PendSV: LDMIA r0!, {r4-r11}  (restore B's R4-R11)
    PendSV->>PendSV: MSR psp, r0
    PendSV->>B: BX lr (EXC_RETURN pops {R0-R3,R12,LR,PC,xPSR} from B's PSP stack)
    Note over B: running, using PSP, resumes exactly where it was preempted
```

The very first task launch (`scheduler_start()` in `scheduler.c`) can't
go through this same path - there's no "outgoing" task to save, and it's
called from Thread+MSP (inside `main()`), not from an active exception,
so a bare `BX` with an `EXC_RETURN` value wouldn't be recognized as an
exception return at all. It instead executes `svc 0`, and `SVC_Handler`
(`context_switch.s`) runs only the *restore* half shown above for
`task_pool[0]`, then forces `LR = 0xFFFFFFFD` (EXC_RETURN: Thread mode,
use PSP) before `BX LR`. That single SVC is the only time this handler
ever runs.

## 4. Scheduling policy

`scheduler_select_next()` (`scheduler.c`) always searches starting just
after the current task and wrapping around:

- **Round robin** (`SCHED_USE_PRIORITY=0`, the default): the priority
  field is ignored; the search returns the very next task, unconditionally.
  Verified empirically - see below.
- **Static priority** (`SCHED_USE_PRIORITY=1`): the search first finds the
  highest priority among READY tasks, then round-robins only among tasks
  tied at that priority.

`SysTick` requests a switch on *every* tick (100 ms by default -
deliberately slow, see the README, so the demo is readable rather than
flooding the console). This makes the timeslice fixed at exactly one
tick; there's no multi-tick timeslice accounting to add later if finer
control is wanted.

Demo tasks (`src/tasks.c`): A (priority 2 in priority mode, 1 in round
robin), B and C (priority 1), idle (priority 0, always present). Each
task prints exactly once per scheduled turn, then `WFI`s until the next
tick preempts it - this keeps the demo to one line per switch instead of
flooding the console with as many prints as fit in a 100 ms slice (a real
task would do its actual work in that spot instead). Verified with QEMU
+ a parser matching each printed `tick=N` against the expected next task
in program order:

```
$ make run                                  # round robin
[A] run=1 tick=0
[B] run=1 tick=1
[C] run=1 tick=2
[idle]
[A] run=2 tick=4
[B] run=2 tick=5
[C] run=2 tick=6
[idle]
...
-> 48/48 transitions match the expected A,B,C,idle,A,B,C,idle,... cycle

$ make clean && make SCHED_USE_PRIORITY=1 run   # static priority
[A] run=1 tick=0
[A] run=2 tick=1
[A] run=3 tick=2
...
[A] run=50 tick=49                          # only A ever appears - see #6
```

### A UART critical section, not a scheduler bug

Early testing (before switching demo tasks to print-once-then-`WFI`, when
they instead busy-looped and printed as many times as fit in a timeslice)
showed genuinely garbled console output - two tasks' print lines
interleaved character-by-character. That wasn't a scheduler defect; it's
what preemptive multitasking does to any shared resource with no locking
around it, and the UART has none by default. Each task's print sequence
(`src/tasks.c`, `demo_task()`) is wrapped in `irq_disable()` /
`irq_enable()` (`src/cm3.h`) - a bare `CPSID i` / `CPSIE i` pair. This is
deliberately the most primitive tool available (masking all maskable
interrupts for a few dozen cycles), not a mutex: it's enough to keep one
`uart_puts()` call atomic without taking anything off PendSV's or
SysTick's plate. See #6 for what a real lock would look like.

## 5. What's supported vs. what isn't (by design)

Implemented: fixed set of statically-allocated tasks, real PSP/MSP
separation, preemptive round-robin, static priority with round-robin
among ties, one idle task, one minimal IRQ-masking critical section.

Not implemented, on purpose - see #6.

## 6. What a real RTOS adds beyond this

This scheduler answers "what does a context switch actually do at the
register level" - it deliberately stops there. A production RTOS
(FreeRTOS, Zephyr, ThreadX, ...) adds a substantial amount on top,
notably:

- **Blocking primitives** - semaphores, mutexes, queues, event flags.
  `task_state_t` here has exactly one value, `TASK_READY`; every task is
  always runnable. Nothing here can wait for another task or an event
  without busy-spinning. This is the direct cause of the priority-mode
  starvation demonstrated above: task A never blocks, so B/C/idle never
  get a turn. A real scheduler needs a `TASK_BLOCKED` state, a wake
  mechanism, and blocking APIs before priorities are actually useful
  rather than a starvation risk.
- **Priority inheritance / priority ceiling protocols** - once you add
  mutexes, you get priority inversion (a low-priority task holding a
  lock blocks a high-priority task, while a mid-priority task freely
  preempts the low-priority one and extends the delay indefinitely).
  Static priorities alone, as implemented here, don't protect against
  this; it needs cooperation from the locking primitive itself.
- **A real lock around shared kernel/driver state** - `irq_disable()` /
  `irq_enable()` here is a whole-system hammer used for exactly one
  short, fixed-length critical section. A general-purpose mutex needs
  to work for arbitrary-length critical sections without disabling
  interrupts system-wide for that whole duration.
- **Dynamic task creation/deletion and heap management** - `task_pool`
  is a fixed-size static array (`MAX_TASKS`); there's no allocator, no
  task exit path beyond trapping in `task_return_trap()`, and no stack
  overflow detection (a task that overruns its statically-sized stack
  silently corrupts its neighbor's memory).
- **Tickless idle / power management** - `SysTick` runs unconditionally
  at a fixed rate. A real RTOS reprograms or stops the tick timer when
  nothing is scheduled to run soon, so the core can stay in a deeper
  sleep state instead of waking every tick just to reschedule the same
  idle task.
- **Configurable timeslicing** - one tick per task, always. Real
  schedulers let priority levels opt out of preemption entirely
  (run-to-block) or set per-task timeslice lengths.
- **SMP / multi-core** - this whole design assumes one core and one
  `current_task` global; none of it is safe to run on more than one
  core without additional locking on the scheduler's own state.
- **Stream multiplexing** - the sensor task (below) and the ASCII demo
  tasks share one UART with nothing more than a sentinel start byte to
  tell binary frames from text apart. A real system would give binary
  telemetry its own channel (a second UART, a separate USB endpoint) or
  a proper framing protocol (COBS or byte-stuffing) instead of relying on
  a byte value that's merely *unlikely* to appear in the other producers'
  output.

## 7. Sensor task & the socket-exposed UART

`src/sensor_task.c/.h` add a fifth task, `sensor`, created in
`tasks_init()` (`src/tasks.c`) at the same priority tier as B/C. Nothing
scheduler-specific was added for it - it's just another `TASK_READY` entry
in `task_pool`, picked up by the same `scheduler_select_next()` described
in #4. In priority-mode builds it starves alongside B/C/idle while task A
monopolizes the CPU, for the same reason given in #6.

Instead of an ASCII line, it emits a small binary frame - start byte,
sensor ID, value, checksum, see `sensor_task.h` for the exact layout - on
the same UART0 the demo tasks print to. It's wrapped in the same
`irq_disable()`/`irq_enable()` critical section from #4's "UART critical
section" note: the frame is a fixed 4 bytes, well inside one timeslice, so
a tick can never land mid-frame and interleave it with another task's
output.

`make run-net` (see the Makefile) points QEMU's `-serial` chardev at
`tcp::5555` instead of stdio, so a process on the host can read this same
byte stream over a socket instead of only through the terminal. This is a
QEMU-side change only - the firmware always writes the same bytes to the
same UART0 register regardless of what `-serial` is wired to. The host
side that consumes this stream (parses frames, forwards them elsewhere)
lives outside this repo; see the README's "Integration demo" section for
where.
