# microwee_job_app

Three small, independently-runnable projects, each poking at a different
layer of embedded systems: what a scheduler actually does with real
interrupts and stack frames, what a Linux driver owes the kernel and
userspace when things go wrong (not just when they go right), and what it
takes to make two independently-built systems agree on a wire protocol and
actually talk to each other. Pick whichever layer you're curious about -
each one reads standalone.

## [`microwee`](docs/README.md) — bare-metal Cortex-M scheduler

A preemptive scheduler for Cortex-M3, written from scratch against bare
metal registers - no vendor HAL, no CMSIS, no FreeRTOS - running entirely
under QEMU. The centerpiece is hand-written PendSV/SysTick context
switching; both round-robin and static-priority scheduling are implemented
and verified, including the deliberate starvation static priority causes.
A small framed "sensor" task rides along on the same UART, reachable over
a TCP socket for [`project_4`](project_4/) to consume.

→ [`docs/README.md`](docs/README.md) for build/run instructions,
[`docs/design.md`](docs/design.md) for the internals (exception model,
stack frame layout, a sequence diagram of one context switch).

## [`project_2`](project_2/) — a Linux kernel I2C EEPROM driver

An out-of-tree character driver (`simdevice`) exposing a simulated I2C
EEPROM through `/dev/simdeviceN`, developed and verified end-to-end
against a real running kernel: built, loaded, bound to `i2c-stub`, and
exercised through every error path - wrong address, an adapter missing
the needed functionality, a second concurrent open - with real `dmesg`
output confirming each one. The interesting part isn't the happy-path
read/write, it's getting the failure and cleanup paths right.

→ [`project_2/README.md`](project_2/README.md).

## [`project_4`](project_4/) — tying them together

Not a third independent project - a thin integration layer that only
works if the other two already build and run on their own. It carries a
sensor reading from the bare-metal firmware above, across UART and a TCP
socket, through a host-side bridge daemon, into `project_2`'s real kernel
driver, and back out through a monitor script - verified live end to end,
with a replay-mode fallback for environments where QEMU-to-host
networking is inconvenient.

Short on time and want to see the whole system at once without reading
the other two first? Start with
[`project_4/docs/system-architecture.md`](project_4/docs/system-architecture.md).
