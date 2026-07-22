# System architecture: microwee + simdevice integration demo

This document is self-contained: it explains the whole system without
requiring you to have read either of the two repos it connects. Those
repos are:

- **project_1** (repo root, `microwee`): a from-scratch preemptive
  scheduler for Cortex-M3, running under QEMU (`mps2-an385`). Independent
  demo tasks print to a UART.
- **project_2** (`project_2/`, `simdevice`): a Linux kernel char driver
  exposing `/dev/simdeviceN`, backed by the kernel's `i2c-stub` test
  adapter instead of real I2C hardware.

Both are independently buildable and independently demo-able - this is
the glue layer written to connect them, so a system built from
independent bare-metal firmware and a Linux driver can be shown working
together, the way a real embedded product's firmware and host/BSP-side
software would be.

## What this demo actually shows

A background task on the emulated Cortex-M3 (`sensor_task_main`, added to
project_1 for this integration - see `project_1/src/sensor_task.c`)
periodically emits a small framed "sensor reading" over UART0, alongside
the pre-existing scheduler demo tasks' ASCII output. A host-side Python
daemon reads that stream, validates and parses each frame, and writes the
reading into `/dev/simdevice0` using project_2's driver - the same
`open()`/`lseek()`/`write()` path a real userspace program would use to
push a value into that byte-addressable simulated EEPROM. A second script
reads the value back out and prints it, closing the loop.

Nothing here is simulated at the level of "pretend this happened" - the
firmware really runs under QEMU, the bytes really cross a real TCP socket,
and the kernel driver really round-trips the value through `i2c-stub`'s
SMBus emulation (SMBus is a stricter subset of I2C; `i2c-stub` emulates an
SMBus-capable device entirely in the kernel, so the driver exercises the
same `i2c_smbus_*` calls it would against real hardware, with no physical
bus required). What's simplified is discussed in [§6](#6-design-decisions--tradeoffs).

## 1. Data path (live mode)

```mermaid
flowchart LR
    subgraph FW["project_1: Cortex-M3 firmware (QEMU mps2-an385)"]
        A["Tasks A/B/C/idle\n(ASCII text)"]
        S["sensor_task\n(binary frames)"]
    end
    A --> U["UART0\n(CMSDK APB UART)"]
    S --> U
    U -->|"-serial tcp::5555,server,nowait"| SOCK(["TCP socket\n:5555"])
    SOCK --> BR["bridge.py\n(project_4/bridge)"]
    BR -->|"open/lseek/write"| DRV["/dev/simdevice0\n(project_2 char driver)"]
    DRV -->|"i2c_smbus_write_byte_data"| STUB["i2c-stub\n(simulated EEPROM)"]
    STUB -.->|"i2c_smbus_read_byte_data"| DRV
    DRV -->|"open/lseek/read"| MON["monitor.py\n(project_4/monitor)"]
    MON --> OUT["stdout\n(printed reading)"]
```

## 2. Data path (replay mode - the fallback)

If live QEMU-to-host socket networking is flaky (or QEMU isn't available
at all in a given environment), the same bridge/driver/monitor chain runs
unchanged against a recorded capture file instead of a live socket:

```mermaid
flowchart LR
    CAP["replay/sample_capture.bin\n(recorded UART0 bytes)"] --> BR["bridge.py --replay"]
    BR -->|"open/lseek/write"| DRV["/dev/simdevice0"]
    DRV --> MON["monitor.py"] --> OUT["stdout"]
```

Everything downstream of "bytes arrive at the bridge" is identical in
both modes - the bridge's frame parser doesn't know or care whether its
input came from a live socket or a file. See `project_4/replay/`.

## 3. The prerequisite chain

Running this demo depends on both source repos being independently
buildable, in this order:

1. **project_2's stub device must be brought up first.**
   `project_2/driver/setup_stub.sh` loads `i2c-stub`, loads
   `simdevice.ko`, instantiates the simulated EEPROM, and `chmod 666`s the
   resulting `/dev/simdeviceN` node. This needs `sudo` (kernel module
   load) - see `project_2/README.md` §1-3 for kernel header prerequisites.
   `project_4/orchestrate.sh` calls this for you, but it is a real
   dependency on project_2 being buildable on the current kernel, not
   something project_4 can paper over.
2. **project_1's firmware must be built** (live mode only - replay mode
   skips this entirely). `make` at the repo root produces
   `build/firmware.elf`.
3. **QEMU is started** with UART0 wired to a TCP socket instead of (or in
   addition to) stdio - see §4.
4. **bridge.py connects** to that socket (or reads the replay file) and
   starts writing to `/dev/simdeviceN`.
5. **monitor.py polls** `/dev/simdeviceN` and prints what it sees.

## 4. How UART0 reaches the host: `-serial tcp::PORT,server,nowait`

project_1's `Makefile` originally only ran QEMU with
`-nographic`, which multiplexes UART0 straight to the host terminal's
stdio - convenient for interactive use, but not something another
process can connect to. This did not already exist and was added for
this integration:

```sh
qemu-system-arm -M mps2-an385 -cpu cortex-m3 -kernel build/firmware.elf \
    -nographic -serial tcp::5555,server,nowait
```

`-serial tcp::5555,server,nowait` replaces the default serial chardev
with a TCP server socket bound to port 5555: `server` makes QEMU listen
instead of connect, `nowait` means QEMU boots immediately rather than
blocking until a client connects (any bytes sent before a client connects
are simply dropped, since the chardev isn't buffered - this is a real
QEMU behavior, not a project_4 workaround). `-nographic` is kept for the
monitor/graphics side; it no longer owns the serial port once `-serial`
is given explicitly.

This was verified directly during development: `nc localhost 5555` while
QEMU was running captured the exact interleaved ASCII-lines-plus-binary-frames
stream described below, byte for byte.

## 5. The frame format

```
byte:   0        1          2       3
      [START] [SENSOR_ID] [VALUE] [CHECKSUM]
       0xAA                        (SENSOR_ID + VALUE) mod 256
```

Defined in `project_1/src/sensor_task.h`, the single source of truth for
both the firmware (which emits it) and `bridge.py` (which parses it).
`0xAA` never occurs in the ASCII text the other demo tasks print, so
`bridge.py` scans the raw byte stream for it and treats the following 3
bytes as a candidate frame; a checksum mismatch means it wasn't really a
frame start (or a byte was corrupted/dropped), and the parser drops just
that one byte and keeps scanning rather than resetting entirely.

`SENSOR_ID` doubles as the byte offset written in `/dev/simdeviceN`,
because project_2's driver already uses the file position as the
simulated EEPROM's byte address (see `project_2/driver/simdevice.c`'s
addressing-model comment) - reusing that same address space avoids
inventing a second addressing scheme.

## 6. Design decisions & tradeoffs

### Replay mode: an honest fallback, not a hedge

Live mode (§1) is what was actually verified: QEMU's TCP serial socket
was tested directly with `nc` and produces the exact interleaved
text+binary stream described in §5, and the full chain was confirmed
working end to end (real socket capture, real value round-trip through
`/dev/simdevice0`). Replay mode (§2) exists alongside it as a deliberate
design decision, not as cover for a live mode that doesn't work: QEMU's
host networking can be flaky in sandboxed/CI environments (no outbound
socket access, network namespace restrictions), and replay mode lets the
downstream half of the system - bridge parsing, driver writes, monitor
reads - be demoed and debugged without depending on that networking or on
a firmware build. It reuses `replay/sample_capture.bin`, a real capture
recorded from a live run, so it is exercising the same bytes a live run
produces, just replayed instead of streamed live. The tradeoff is
explicit: replay mode does not re-verify the QEMU-to-socket step each
time it runs, it depends on the capture file staying representative of
what the firmware actually emits.

### What's simplified vs. what's representative

**Simplified for this demo (would need to change for anything real):**

- **No transport security or authentication on the bridge.** Anyone who
  can reach the TCP socket can inject frames; there's no encryption,
  auth, or even a source check. Fine for a localhost demo, not fine for
  anything crossing a real network boundary.
- **The checksum is a 1-byte additive check, not a CRC.** It catches
  torn/interleaved frames in this specific low-noise demo but is not a
  serious data-integrity mechanism - collisions are trivial to construct.
- **No retransmission or sequencing.** A dropped or corrupted frame is
  just discarded (logged, not recovered); there's no request-for-resend,
  no sequence numbers to detect a gap.
- **Single sensor, single byte value.** Real sensor frames would carry
  multi-byte values (e.g. a 16-bit ADC reading), units, timestamps, and
  usually more than one sensor ID multiplexed over the same link.
- **The device's exclusive-open semantics are worked around by opening
  briefly per transaction** (see §7) rather than by a queuing/broker
  layer a production system would likely use instead.

**Representative of real embedded system integration:**

- **The layering itself**: independent firmware and an independent kernel
  driver, joined by a host-side bridge process that knows about both
  sides' framing/addressing conventions but doesn't require either side
  to know about the other. This is exactly the shape of a lot of real
  firmware-to-Linux-host integration work.
- **Treating UART as an unreliable byte stream that also carries
  unrelated diagnostic text**, and resyncing on a start byte instead of
  assuming clean framing - a realistic simplification of how real UART
  sensor links coexist with logging output on the same wire.
- **The prerequisite/bring-up ordering** (stub device before driver
  before firmware before bridge before monitor) and treating each stage's
  failure as diagnosable on its own (see `orchestrate.sh`'s per-stage
  logging) rather than one opaque "it didn't work."
- **Designing explicitly around the driver's real constraints** (exclusive
  open) instead of ignoring them - see §7.

## 7. The exclusive-open constraint, and how it's handled

project_2's driver enforces **single-opener** semantics on
`/dev/simdeviceN` (`simdevice_open()` returns `-EBUSY` if the device is
already open) - deliberate, documented behavior from project_2, not a bug.
That means `bridge.py` (the writer) and `monitor.py` (the reader) cannot
both hold the device open at the same time.

Both scripts handle this the same way: open the device, do one
`lseek()` + `read()`/`write()`, close it immediately - never holding the
fd open between operations - and retry with a short backoff if `open()`
returns `EBUSY` (i.e. the other side happened to have it open at that
exact moment). This is a real constraint from the underlying driver that
the integration layer has to design around, not something project_4
introduced or could remove without changing project_2.

## 8. What I'd do with more time

In rough priority order:

- **A real integrity check on the frame.** The 1-byte additive checksum
  (§6) is fine for a clean local demo but would miss plenty of realistic
  corruption; swapping in a CRC-8 would be a small, contained change to
  both `sensor_task.h`/`.c` and `bridge.py`'s parser.
- **Sequence numbers**, so the monitor (or a log) could detect a dropped
  frame instead of silently seeing the value skip.
- **A second simulated sensor ID**, to actually exercise the
  multi-sensor addressing the frame format already allows for
  (`SENSOR_ID` as byte offset), instead of only ever driving sensor
  `0x01`.
- **An automated regression test for replay mode** (assert the exact
  sequence of values `bridge.py` writes from `sample_capture.bin`,
  instead of only the "did it change" check `orchestrate.sh` runs today)
  so a stale capture file would fail loudly instead of just looking
  slightly off.
- **A queuing/broker layer in front of `/dev/simdeviceN`**, so
  `bridge.py` and `monitor.py` didn't each need their own open-retry
  logic around the driver's exclusive-open constraint (§7) - fine for two
  processes, wouldn't scale cleanly to more.

## 9. Where to look next

- `project_4/README.md` - run instructions.
- `project_4/orchestrate.sh` - the orchestration script, read top to
  bottom for the exact sequence of commands it runs.
- `project_1/src/sensor_task.c` / `.h` - the firmware side of the frame.
- `project_4/bridge/bridge.py` - the frame parser and driver-write logic.
- `project_2/docs/design.md` - what the underlying driver does and does
  not prove, independent of this integration.
