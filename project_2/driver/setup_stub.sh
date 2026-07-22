#!/usr/bin/env bash
#
# setup_stub.sh - bring up an i2c-stub adapter, instantiate a simulated
# EEPROM on it, and load simdevice.ko so it binds to that device.
#
# Usage:
#   sudo ./setup_stub.sh            steps 1-8: normal happy-path bring-up
#   sudo ./setup_stub.sh clean      tear down everything this script created
#   sudo ./setup_stub.sh badaddr    error-path demo: instantiate at the WRONG
#                                   address so the driver binds but every
#                                   smbus transaction fails at runtime
#   sudo ./setup_stub.sh nofunc     error-path demo: mask off SMBUS_BYTE_DATA
#                                   functionality so probe() rejects the
#                                   adapter cleanly (no crash, no device node)
#
# Must be run as root (module loading and /sys writes require it).

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
MODULE_PATH="${SCRIPT_DIR}/simdevice.ko"
STUB_ADDR="${STUB_ADDR:-0x50}"   # typical 24Cxx-style EEPROM address
MODE="${1:-up}"

log()  { echo "[setup_stub] $*"; }
die()  { echo "[setup_stub] ERROR: $*" >&2; exit 1; }

require_root() {
	[[ "${EUID}" -eq 0 ]] || die "must be run as root (try: sudo $0 ${MODE})"
}

# Find the i2c-dev bus number that belongs to the currently loaded i2c-stub
# instance, without guessing a fixed bus number (it depends on what other
# i2c adapters already exist on the system).
find_stub_bus() {
	local bus name
	for name in /sys/class/i2c-adapter/i2c-*/name; do
		[[ -e "${name}" ]] || continue
		if grep -q "^SMBus stub driver$" "${name}" 2>/dev/null; then
			bus="$(basename "$(dirname "${name}")")"
			echo "${bus#i2c-}"
			return 0
		fi
	done
	return 1
}

# Find the sysfs directory of an instantiated "simdevice" i2c_client, so
# clean-up can delete it without the caller needing to remember bus/address.
find_simdevice_client_dir() {
	local d
	for d in /sys/bus/i2c/devices/*/; do
		[[ -f "${d}name" ]] || continue
		if [[ "$(cat "${d}name")" == "simdevice" ]]; then
			echo "${d%/}"
			return 0
		fi
	done
	return 1
}

do_clean() {
	local client_dir bus_addr bus addr

	log "[1/4] deleting any instantiated simdevice i2c client"
	if client_dir="$(find_simdevice_client_dir)"; then
		bus_addr="$(basename "${client_dir}")"           # e.g. "4-0050"
		bus="${bus_addr%-*}"
		addr="0x${bus_addr#*-}"
		echo "${addr}" > "/sys/bus/i2c/devices/i2c-${bus}/delete_device" || true
		log "      deleted ${bus_addr}"
	else
		log "      none found, skipping"
	fi

	log "[2/4] removing simdevice.ko (if loaded)"
	rmmod simdevice 2>/dev/null && log "      removed" || log "      not loaded, skipping"

	log "[3/4] removing i2c-stub (if loaded)"
	rmmod i2c_stub 2>/dev/null && log "      removed" || log "      not loaded, skipping"

	log "[4/4] done"
}

do_up() {
	local func_arg="$1"
	local instantiate_addr="$2"
	local bus

	if lsmod | grep -q '^i2c_stub'; then
		die "i2c_stub is already loaded - run '$0 clean' first"
	fi
	[[ -f "${MODULE_PATH}" ]] || die "simdevice.ko not found at ${MODULE_PATH} - run 'make' in driver/ first"

	log "[1/8] loading i2c-stub (chip_addr=${STUB_ADDR}${func_arg:+, functionality=${func_arg}})"
	if [[ -n "${func_arg}" ]]; then
		modprobe i2c-stub "chip_addr=${STUB_ADDR}" "functionality=${func_arg}"
	else
		modprobe i2c-stub "chip_addr=${STUB_ADDR}"
	fi

	log "[2/8] locating the stub adapter's i2c bus number"
	bus="$(find_stub_bus)" || die "could not find an adapter named 'SMBus stub driver' under /sys/class/i2c-adapter"
	log "      found i2c-${bus}"

	log "[3/8] loading simdevice.ko (registers the i2c_driver)"
	insmod "${MODULE_PATH}"

	log "[4/8] instantiating 'simdevice' at ${instantiate_addr} on i2c-${bus}"
	echo "simdevice ${instantiate_addr}" > "/sys/bus/i2c/devices/i2c-${bus}/new_device"

	log "[5/8] waiting for udev to create the device node"
	udevadm settle 2>/dev/null || sleep 0.3

	log "[6/8] relaxing device node permissions for the unprivileged test program"
	# device_create() leaves the node root:root 0600. A real deployment
	# should ship a udev rule (GROUP="i2c", MODE="0660" or similar) instead
	# of doing this by hand; for this disposable test rig, chmod is enough
	# and keeps setup_stub.sh self-contained.
	for node in /dev/simdevice*; do
		[[ -e "${node}" ]] || continue
		chmod 666 "${node}"
		log "      chmod 666 ${node}"
	done

	log "[7/8] recent kernel log for this bind attempt"
	dmesg | tail -n 15 | sed 's/^/      | /'

	log "[8/8] result"
	if [[ -e /dev/simdevice0 ]]; then
		log "      /dev/simdevice0 present - probe succeeded"
	else
		log "      /dev/simdevice0 NOT present - probe failed, see kernel log above"
		log "      (this is EXPECTED for badaddr/nofunc demo modes)"
	fi
}

require_root

case "${MODE}" in
	up)
		do_up "" "${STUB_ADDR}"
		;;
	badaddr)
		# Instantiate at an address i2c-stub did NOT register (stub only
		# answers at STUB_ADDR). The driver still binds (i2c core matches
		# purely on the device/driver name), but every smbus call in
		# simdevice_read/write will now fail at runtime. Confirmed live:
		# i2c-stub returns -ENODEV (errno 19) for an address it isn't
		# listening on (dmesg: "smbus write failed at offset N: -19"),
		# not -ENXIO as you might expect from real hardware NAK
		# behavior - this exercises the "no silent success" error path.
		do_up "" "0x51"
		;;
	nofunc)
		# functionality is AND-masked against the stub's real capability
		# set (drivers/i2c/i2c-stub.c: stub_func() returns
		# STUB_FUNC_ALL & functionality). 0x1 clears the
		# I2C_FUNC_SMBUS_BYTE_DATA bits, so i2c_check_functionality()
		# in simdevice_probe() fails and probe() returns -EOPNOTSUPP
		# before any char device is created.
		do_up "0x1" "${STUB_ADDR}"
		;;
	clean)
		do_clean
		;;
	*)
		die "unknown mode '${MODE}' (expected: up | badaddr | nofunc | clean)"
		;;
esac
