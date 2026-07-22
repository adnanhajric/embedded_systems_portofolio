# Design notes

**Quick nav:** [Design decisions & tradeoffs](#design-decisions--tradeoffs) ·
[Why i2c-stub is legitimate](#why-i2c-stub-is-a-legitimate-way-to-developtest-an-i2c-driver) ·
[What this validates](#what-this-validates) ·
**[Confirmed by running against a real kernel](#confirmed-by-running-against-a-real-kernel)**
— actual test results from a live kernel, not just design rationale ·
[What this does not validate](#what-this-does-not-validate) ·
[What I'd test differently against a real EEPROM](#what-id-test-differently-against-a-real-eeprom-on-a-real-bus) ·
[What I'd do with more time](#what-id-do-with-more-time)

## Design decisions & tradeoffs

- **Byte address via `lseek`, not a custom ioctl.** The char device's file
  position doubles as the SMBus "command" byte (see `simdevice.c`'s header
  comment). This mirrors how real byte-oriented I2C EEPROMs (24Cxx-style
  parts) are addressed and lets the driver support plain `open`/`lseek`/
  `read`/`write` instead of inventing an addressing API — at the cost of
  only supporting a single flat, byte-addressed space (no separate "page"
  or "register bank" concept).
- **One `i2c_smbus_*_byte_data()` call per byte, not a block transfer.**
  `i2c_smbus_read_i2c_block_data()`/write equivalents exist, but not every
  adapter advertises that functionality, and a real EEPROM's page-write
  boundary still requires per-page handling regardless. A per-byte loop is
  the simplest thing that's correct on any SMBus-byte-data-capable adapter;
  the tradeoff is throughput — see "What I'd do with more time" for what a
  page-aware batched path would need.
- **Exclusive open enforced in-driver, not left to userspace convention.**
  `simdevice_open()`'s `atomic_cmpxchg` on `open_count` (see
  `simdevice.c:62`) means correctness doesn't depend on cooperating callers
  using `flock()`. The tradeoff is that this driver never allows concurrent
  readers, even for a read-only use case that would otherwise be safe.
- **Fixed-size on-stack buffer, not a dynamic allocation per read/write.**
  `kbuf[SIMDEVICE_SIZE]` in `simdevice_read`/`simdevice_write` is 256 bytes
  on the stack — allocation-free and simple at this size. This wouldn't
  scale if `SIMDEVICE_SIZE` grew much larger; a bigger simulated part would
  need `kmalloc`/`kfree` per call instead.
- **`ida`-based dynamic minor allocation capped at `SIMDEVICE_MAX_DEV`,
  not a single static minor.** This lets several simulated EEPROMs be
  instantiated at once (useful when exercising `setup_stub.sh` in
  different modes) while still bounding kernel resource usage to a fixed
  cap rather than growing without limit.
- **No ioctl for erase/size query.** Only `open`/`read`/`write`/`lseek` are
  exposed, matching plain file semantics instead of a bespoke control API —
  reasonable for a device this small, but a real product driver might want
  an ioctl or sysfs attribute to report `SIMDEVICE_SIZE` without the caller
  needing to know it out-of-band.

## Why i2c-stub is a legitimate way to develop/test an I2C driver

`i2c-stub` is an in-tree Linux kernel module (`drivers/i2c/i2c-stub.c`) whose
entire purpose is to register a fake `i2c_adapter` that implements the SMBus
algorithm in software, backed by an in-memory byte array per simulated chip
address. It is not a hack or a mock framework bolted on from outside the
kernel: it speaks the real `i2c_smbus_xfer()` path that every other I2C
adapter driver implements, so anything built on top of it — `i2c_driver`
registration, `i2c_client` matching/probing, `i2c_smbus_*_data()` calls, error
propagation from the core — runs through the exact same kernel code a real
adapter would exercise.

This is the same reasoning that justifies `null_blk` for block driver work,
`netdevsim` for network driver work, or `vkms` for DRM work: a stub at the
lowest real interface boundary lets you validate everything above that
boundary without hardware, while being honest that the boundary itself is
simulated. For a portfolio piece, it also means the driver in this repo can
be built, loaded, and exercised by anyone with a stock Linux kernel — no
EEPROM, no I2C bus, no wiring required.

## What this validates

- **i2c_driver registration and matching.** `simdevice_driver` registers an
  `id_table`; the kernel's i2c core matches it against an `i2c_client`
  instantiated via `new_device`, and calls `simdevice_probe()` — the same
  matching path used for real hardware.
- **`i2c_check_functionality()` gating.** Because i2c-stub's advertised
  functionality is a real (if software-only) bitfield, masking off
  `I2C_FUNC_SMBUS_BYTE_DATA` via the `functionality` module parameter causes
  `simdevice_probe()` to reject the adapter through the *same* code path a
  real adapter lacking that capability would trigger. See `setup_stub.sh
  nofunc`.
- **`i2c_smbus_read_byte_data()` / `i2c_smbus_write_byte_data()` plumbing and
  their error returns.** Instantiating the device at an address i2c-stub
  isn't listening on (`setup_stub.sh badaddr`) makes every SMBus transaction
  fail with a real negative errno returned from the real SMBus core transfer
  function, not a fabricated one — so the driver's error handling
  (short-read/short-write logic, propagating the errno to userspace, not
  touching the mutex-protected state on failure) is exercised against
  genuine kernel error paths.
- **cdev/class/device lifecycle correctness.** `alloc_chrdev_region`,
  `cdev_add`, `device_create`, and their teardown counterparts in
  `simdevice_remove()`/module exit run exactly as they would for a real
  device; `rmmod` while a client is bound, and re-running `setup_stub.sh`
  after `clean`, exercise the same bind/unbind cycle a hot-pluggable real
  adapter would produce.
- **Concurrency handling within the driver** (the single-open enforcement in
  `simdevice_open()`/`simdevice_release()`, and the per-device mutex guarding
  the multi-byte read/write loops) — this logic lives entirely inside
  `simdevice.c` and behaves identically regardless of what's on the other
  side of the `i2c_client`.

## Confirmed by running against a real kernel

Everything above was originally written from reading kernel headers and the
upstream `i2c-stub.c` source. It was then actually run — `make` against
`/lib/modules/6.8.0-124-generic/build`, load, bind, read/write, and teardown —
on that kernel. A few things came out slightly different from the
static-analysis assumptions:

- **`badaddr` yields `-ENODEV`, not `-ENXIO`.** Real dmesg output:
  `simdevice_class simdevice0: smbus write failed at offset 16: -19`. Errno
  19 is `ENODEV` ("No such device"), not `ENXIO` ("No such device or
  address") as originally assumed by analogy with real-hardware NAK
  behavior. Reading `i2c-stub.c`'s `stub_xfer()` more closely: it returns
  `-ENODEV` specifically when no simulated chip matches the transaction's
  address. A real adapter driver NAKing the address phase typically does
  return `-ENXIO` — so this is a case where the stub's failure mode is
  real and useful (a genuine negative errno reaching the driver's error
  path) but not bit-for-bit identical to what real hardware would return
  for the "device not present" case. `simdevice.c`'s error handling doesn't
  branch on the specific errno value, so this didn't require a code change
  — just a documentation correction.
- **`nofunc` behaved exactly as predicted:** `-EOPNOTSUPP` (errno 95).
  Real dmesg: `simdevice 7-0050: adapter SMBus stub driver does not support
  I2C_FUNC_SMBUS_BYTE_DATA` followed by `simdevice: probe of 7-0050 failed
  with error -95`, and no `/dev/simdevice0` node was created.
- **`device_create()` leaves the node `root:root 0600` by default.** This
  isn't specific to this driver, but it means the userspace test can't open
  `/dev/simdeviceN` unless something (a udev rule in production, or
  `setup_stub.sh`'s `chmod 666` here) relaxes the permissions. Confirmed by
  first getting `EACCES` from `test_device` before that step was added.
- **Loading an unsigned out-of-tree module taints the kernel**, logged as
  `simdevice: module verification failed: signature and/or required key
  missing - tainting kernel`. This is expected/benign for an out-of-tree
  dev module and not a driver bug — worth knowing so it isn't mistaken for
  an error when reading dmesg.
- **The `ida_alloc_max()`/`ida_free()` minor-reuse path was exercised
  directly**, not just reasoned about: with `simdevice.ko` loaded once,
  the i2c client was deleted (`delete_device`, triggering `simdevice_remove()`)
  and re-instantiated at the same address in the same module lifetime
  (no `rmmod`/`insmod` in between). `/dev/simdevice0` disappeared and then
  reappeared as minor 0 again, and dmesg showed a fresh `simdevice0 bound
  to i2c client at 0x50` line the second time — confirming the probe/remove
  unwind actually reclaims the minor rather than leaking it.
- Full teardown (`setup_stub.sh clean`) was confirmed to leave no stale
  `i2c_client` under `/sys/bus/i2c/devices/` whose `name` is `simdevice`,
  no `i2c-stub`/`simdevice` in `lsmod`, and the stub's adapter bus number
  gone entirely from `/sys/class/i2c-adapter/` (the adapter is destroyed
  along with the module, since i2c-stub owns it).

## What this does not validate

- **Electrical layer.** i2c-stub has no concept of SDA/SCL, pull-up
  resistors, bus capacitance, or signal integrity. Bus contention, missing
  pull-ups, or marginal signal levels — extremely common real-world I2C
  failure modes — cannot occur here because there are no physical signals.
- **Timing.** Real I2C has clock stretching, setup/hold times, and
  clock-speed-dependent behavior (100kHz/400kHz/1MHz modes). i2c-stub
  answers every transaction instantly in software; a real EEPROM's
  page-write cycle time (typically several milliseconds, during which the
  device NAKs further requests until the internal write completes) does not
  exist here at all.
- **Bus arbitration and multi-master behavior.** Nothing here exercises
  arbitration loss, clock synchronization between masters, or bus recovery
  from a device holding SDA low.
- **Real ACK/NAK semantics at the electrical level.** i2c-stub's "NAK" (an
  address with no registered chip) is a software lookup miss, not an actual
  absent pull-up or a device that failed to drive an ACK bit in time.
- **Device-specific quirks.** Real EEPROMs have page-size-bounded writes
  (writes that cross a page boundary silently wrap within the page instead
  of continuing linearly), write-protect pins, and an internal write cycle
  after which the device is briefly unresponsive. i2c-stub's backing store
  is just a flat byte array with no page semantics, so this driver's simple
  "loop one smbus transaction per byte" strategy is adequate here but would
  need page-aware batching against a real EEPROM for acceptable write
  performance and correctness across page boundaries.
- **Adapter driver bugs.** This setup can't tell you anything about a
  specific real adapter's DMA behavior, interrupt handling, or
  clock-stretching support, since i2c-stub replaces the adapter entirely.

## What I'd test differently against a real EEPROM on a real bus

1. **Scope/logic analyzer capture** of a few transactions to confirm actual
   SDA/SCL timing, ACK bits, and clock speed match what the driver assumes.
2. **Write-cycle timing.** Add a poll-for-ack (or fixed delay) after each
   page write matching the part's datasheet `t_WR`, and verify the driver
   doesn't issue the next transaction too early and get a real NAK.
3. **Page-boundary writes.** Test writes that straddle a page boundary and
   confirm the driver (or a rewritten page-aware write path) doesn't silently
   corrupt data the way a naive byte-at-a-time loop would on some parts.
4. **Power-cycle / brown-out behavior.** Verify the driver's behavior (and
   any retry logic) when the device is mid-transaction during a power glitch
   — something a stub with no power rail can't simulate.
5. **Bus-level fault injection.** Physically induce a stuck bus (SDA held
   low), a missing pull-up, or a second device at the same address, and
   confirm the adapter driver's bus-recovery path and this driver's error
   handling behave sanely together.
6. **Multi-master / shared-bus contention** if the real bus has other
   devices, to confirm this driver's transactions don't assume exclusive
   bus ownership.
7. **Temperature/voltage margin testing** if the target is an embedded
   product, since EEPROM read/write reliability is voltage- and
   temperature-dependent in ways no software stub can represent.

## What I'd do with more time

Beyond the real-hardware testing plan above, the next round of work on the
driver itself:

1. **A real udev rule instead of `setup_stub.sh`'s `chmod 666`.** E.g. a
   `SUBSYSTEM=="simdevice", GROUP="i2c", MODE="0660"` rule, so device-node
   permissions come from the same mechanism a production deployment would
   use, rather than the disposable test rig's manual chmod.
2. **A real I2C EEPROM behind the driver instead of i2c-stub** — an actual
   24Cxx-style part on real hardware (Raspberry Pi, or any board exposing an
   I2C bus), to close the gaps listed above under "What this does not
   validate": electrical/timing behavior, page-write cycle time, and
   page-boundary semantics that i2c-stub cannot represent.
3. **Page-aware batched writes**, replacing the current one-`smbus`-call-
   per-byte loop with a path that respects a real part's page size and
   `t_WR` write-cycle timing — needed for acceptable throughput and
   correctness against real EEPROM hardware, not just i2c-stub's flat
   byte array.
4. **A sysfs attribute or ioctl exposing `SIMDEVICE_SIZE`**, so userspace
   doesn't need to know the device's capacity out-of-band.
5. **A KUnit or kselftest harness** alongside (or instead of) the standalone
   `test_device` binary, so the driver's test suite runs the same way the
   kernel's own test infrastructure does.
