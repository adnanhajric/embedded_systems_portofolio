# simdevice — an I2C EEPROM char driver, developed against i2c-stub

`simdevice` is an out-of-tree `i2c_driver` that binds to an `i2c_client` and
exposes it as a byte-addressable simulated EEPROM through `/dev/simdeviceN`,
translating `lseek`-addressed `read()`/`write()` calls into
`i2c_smbus_read/write_byte_data()`. What's genuinely non-trivial here is
correctness under failure and concurrency, not the happy path: real
errno propagation with short-read/short-write semantics when an smbus call
fails mid-transfer, `-EOPNOTSUPP` gating when the adapter lacks the needed
functionality, exclusive-open enforcement, and full unwind
(`ida_free`/`cdev_del`/`kfree`) on every `probe()` error path. What's
simplified for scope: it targets the kernel's built-in `i2c-stub` test
adapter rather than a physical EEPROM, transfers one byte per smbus call
with no page-write batching, and relies on a test-rig `chmod 666` instead of
a production udev rule (see `docs/design.md`'s "Design decisions &
tradeoffs" and "What I'd do with more time" for the reasoning and the
follow-ups).

Verified end-to-end against a real running kernel (6.8.0-124-generic): built
with the exact matching `gcc-12`, loaded, bound to a live `i2c-stub` device,
round-tripped real reads/writes through `test_device`, and exercised all
three error paths (`badaddr`, `nofunc`, exclusive-open) with real dmesg
output to confirm each one — see `docs/design.md`'s "Confirmed by running
against a real kernel" section for the specifics, including one assumption
( `-ENXIO` vs `-ENODEV` ) that testing corrected.

```
driver/            simdevice.ko kernel module, its Makefile, setup_stub.sh
userspace-test/    test_device.c - open/write/read/close pass-fail test
docs/design.md     design tradeoffs, why i2c-stub is valid, its limits, real-kernel results
```

## 1. Check/install prerequisites

You need kernel headers matching your **running** kernel, plus a compiler
your distro's kbuild considers acceptable for that kernel, plus the
`i2c-stub` and `i2c-dev` modules available.

```sh
uname -r                                   # note this exact string

# Debian/Ubuntu
sudo apt update
sudo apt install "linux-headers-$(uname -r)" build-essential

# Fedora/RHEL/CentOS
sudo dnf install "kernel-devel-$(uname -r)" "kernel-headers-$(uname -r)" gcc make

# Arch
sudo pacman -S linux-headers base-devel
```

Verify the headers are actually present and match:

```sh
ls "/lib/modules/$(uname -r)/build"        # must exist, not be empty
```

**Ubuntu-specific gotcha:** Ubuntu kernel header packages hardcode `CC` to
the *exact* gcc minor version that built the kernel (visible in
`/lib/modules/$(uname -r)/build/Makefile` as `CC = gcc-NN`). If that exact
package isn't installed, `make` fails with `gcc-NN: not found`, and building
with a different installed gcc can also fail if that older gcc doesn't
support a compiler flag the running kernel's build requires. Check which
version is demanded and install it if it differs from `gcc --version`:

```sh
grep -m1 '^CC\s*=' "/lib/modules/$(uname -r)/build/Makefile"
sudo apt install gcc-NN     # NN = whatever the line above says
```

Confirm `i2c-stub` is present (it ships in-tree on virtually every distro
kernel, so this should just work once headers/build tools are sorted):

```sh
modinfo i2c-stub      # should print module info, not "not found"
```

`i2c-dev` is usually built directly into the kernel (`modinfo i2c-dev` will
say `filename: (builtin)`); if it's a separate `.ko` on your distro, load it
with `sudo modprobe i2c-dev`. This driver only needs `i2c-stub`, though —
`i2c-dev` is for `/dev/i2c-N` userspace access, which this project doesn't use.

## 2. Build

```sh
cd driver
make
```

This produces `driver/simdevice.ko`. `make clean` removes build artifacts.

```sh
cd ../userspace-test
make
```

This produces `userspace-test/test_device`.

## 3. Bring up the fake hardware and load the driver

```sh
cd ../driver
sudo ./setup_stub.sh
```

This numbered script (read it top to bottom for exactly what it does):

1. loads `i2c-stub` with `chip_addr=0x50` (a typical EEPROM-style address),
2. finds which `/sys/class/i2c-adapter/i2c-N` the stub landed on (it isn't
   fixed — it depends on what other adapters already exist on your system),
3. loads `simdevice.ko`,
4. instantiates the device with
   `echo simdevice 0x50 > /sys/bus/i2c/devices/i2c-N/new_device`,
5. waits for udev,
6. `chmod 666`s the resulting `/dev/simdeviceN` node (it's root:root 0600 by
   default; a real deployment would use a udev rule instead — this is a
   convenience for this disposable test rig),
7. prints the relevant kernel log lines,
8. confirms `/dev/simdevice0` exists.

Tear everything down with:

```sh
sudo ./setup_stub.sh clean
```

## 4. Run the test

```sh
cd ../userspace-test
sudo ./test_device /dev/simdevice0
```

It runs a single-byte write/read-back, a 4-byte write/read-back, and an
exclusive-open check (second concurrent open must fail `EBUSY`), then prints
a pass/fail summary and exits non-zero if anything failed.

## 5. Exercise the error paths (not just the happy path)

```sh
sudo ./setup_stub.sh clean        # tear down the happy-path setup first

sudo ./setup_stub.sh badaddr      # instantiate at the WRONG address:
                                   # driver binds, but every smbus call now
                                   # fails at runtime with -ENODEV instead of
                                   # silently "succeeding" (confirmed live -
                                   # i2c-stub returns -ENODEV for an address
                                   # it isn't listening on; a real adapter
                                   # NAKing the address phase typically
                                   # returns -ENXIO instead)
./test_device /dev/simdevice0     # every test FAILs with a real errno, not a hang/crash

sudo ./setup_stub.sh clean
sudo ./setup_stub.sh nofunc       # mask off SMBUS_BYTE_DATA functionality:
                                   # probe() rejects the adapter outright,
                                   # /dev/simdevice0 is never created
dmesg | tail                      # shows the clean -EOPNOTSUPP rejection

sudo ./setup_stub.sh clean
```

See `docs/design.md` for what these scenarios do (and don't) prove, and what
would need to change to test against a real EEPROM on a real bus.
