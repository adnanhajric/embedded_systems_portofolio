#!/usr/bin/env bash
#
# orchestrate.sh - brings up the full heterogeneous demo end to end:
#
#   1. bring up the i2c-stub + simdevice.ko stack from project_2
#      (prerequisite: driver/setup_stub.sh - see project_2/README.md)
#   2. build and start the project_1 firmware under QEMU, with UART0
#      exposed on a TCP socket (live mode) - or skip QEMU entirely and
#      replay a recorded capture instead (replay mode)
#   3. start bridge.py, which parses the framed sensor stream and writes
#      each reading into /dev/simdeviceN
#   4. run monitor.py for a fixed number of polls and check the value it
#      reads back actually changes over time - i.e. confirm data really
#      made it from firmware (or the capture file) through the bridge
#      and into the kernel driver, not just that the processes started
#
# Usage:
#   sudo -v                    # cache sudo credentials first (see below)
#   ./orchestrate.sh live      # default: real QEMU, real socket
#   ./orchestrate.sh replay    # fallback: no QEMU, replays replay/sample_capture.bin
#   ./orchestrate.sh live --keep-stub   # leave the stub device up on exit
#
# Needs sudo for the setup_stub.sh step only (kernel module load). Every
# other component (qemu, bridge.py, monitor.py) runs unprivileged, since
# setup_stub.sh chmods the device node 666 for exactly this reason.
#
# Teardown (see cleanup() below, runs on any exit - normal, error, or
# Ctrl-C): kills the bridge and QEMU, then by default also runs
# `setup_stub.sh clean` to unload simdevice.ko/i2c-stub and remove
# /dev/simdeviceN. This script's own next run recovers from a leftover
# stub either way (step [2/5] cleans before it sets up), but a stub left
# loaded after you're done is orphaned kernel module state that outlives
# this script and is easy to forget about (this happened during
# development - a stray i2c-stub/simdevice.ko sat loaded between
# sessions). Pass --keep-stub only if you intend to keep poking at
# /dev/simdeviceN by hand afterward, and clean it up yourself when done:
#   sudo project_2/driver/setup_stub.sh clean

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT1_DIR="$(cd "${ROOT}/.." && pwd)"
PROJECT2_DRIVER_DIR="${ROOT}/../project_2/driver"

MODE="${1:-live}"
KEEP_STUB=0
for arg in "$@"; do
    [[ "${arg}" == "--keep-stub" ]] && KEEP_STUB=1
done

UART_PORT="${UART_PORT:-5555}"
DEVICE="${DEVICE:-/dev/simdevice0}"
MONITOR_POLLS="${MONITOR_POLLS:-8}"
MONITOR_INTERVAL="${MONITOR_INTERVAL:-0.5}"

QEMU_PID=""
BRIDGE_PID=""

log()  { echo "[orchestrate] $*"; }
die()  { echo "[orchestrate] ERROR: $*" >&2; exit 1; }

cleanup() {
    log "tearing down..."
    [[ -n "${BRIDGE_PID}" ]] && kill "${BRIDGE_PID}" 2>/dev/null || true
    [[ -n "${QEMU_PID}" ]] && kill "${QEMU_PID}" 2>/dev/null || true
    if [[ "${KEEP_STUB}" -eq 0 ]]; then
        log "removing i2c-stub / simdevice.ko (pass --keep-stub to leave them up)"
        sudo "${PROJECT2_DRIVER_DIR}/setup_stub.sh" clean || true
    fi
}
trap cleanup EXIT

case "${MODE}" in
    live|replay) ;;
    *) die "unknown mode '${MODE}' (expected: live | replay)" ;;
esac

log "[1/5] building project_2 driver"
make -C "${PROJECT2_DRIVER_DIR}" >/dev/null

log "[2/5] bringing up i2c-stub + simdevice.ko (needs sudo)"
sudo "${PROJECT2_DRIVER_DIR}/setup_stub.sh" clean >/dev/null 2>&1 || true
sudo "${PROJECT2_DRIVER_DIR}/setup_stub.sh"
[[ -e "${DEVICE}" ]] || die "${DEVICE} not present after setup_stub.sh - see its output above"

if [[ "${MODE}" == "live" ]]; then
    log "[3/5] building project_1 firmware"
    make -C "${PROJECT1_DIR}" >/dev/null

    log "      starting QEMU with UART0 on tcp::${UART_PORT}"
    "${QEMU:-qemu-system-arm}" -M mps2-an385 -cpu cortex-m3 \
        -kernel "${PROJECT1_DIR}/build/firmware.elf" -nographic \
        -serial "tcp::${UART_PORT},server,nowait" \
        > "${ROOT}/qemu.log" 2>&1 &
    QEMU_PID=$!
    sleep 1
    kill -0 "${QEMU_PID}" 2>/dev/null || die "QEMU exited immediately - see ${ROOT}/qemu.log"

    log "[4/5] starting bridge.py in live mode (localhost:${UART_PORT})"
    python3 "${ROOT}/bridge/bridge.py" --live "localhost:${UART_PORT}" --device "${DEVICE}" \
        > "${ROOT}/bridge.log" 2>&1 &
    BRIDGE_PID=$!
else
    log "[3/5] replay mode: skipping QEMU, no firmware build needed"
    log "[4/5] starting bridge.py against replay/sample_capture.bin"
    python3 "${ROOT}/bridge/bridge.py" --replay "${ROOT}/replay/sample_capture.bin" \
        --device "${DEVICE}" --loop --replay-delay 0.01 \
        > "${ROOT}/bridge.log" 2>&1 &
    BRIDGE_PID=$!
fi

sleep 1
kill -0 "${BRIDGE_PID}" 2>/dev/null || die "bridge.py exited immediately - see ${ROOT}/bridge.log"

log "[5/5] polling ${DEVICE} with monitor.py to confirm data is actually flowing"
READINGS="$(python3 "${ROOT}/monitor/monitor.py" --device "${DEVICE}" \
    --count "${MONITOR_POLLS}" --interval "${MONITOR_INTERVAL}")"
echo "${READINGS}"

VALUES="$(echo "${READINGS}" | grep -oE '= [0-9]+$' | grep -oE '[0-9]+' | sort -u)"
NUM_DISTINCT="$(echo "${VALUES}" | wc -l)"

if [[ "${NUM_DISTINCT}" -ge 2 ]]; then
    log "PASS: saw ${NUM_DISTINCT} distinct values over ${MONITOR_POLLS} polls - "
    log "      data flowed firmware/capture -> bridge -> /dev/simdeviceN -> monitor"
else
    die "FAIL: value never changed across ${MONITOR_POLLS} polls - check bridge.log/qemu.log"
fi
