#!/usr/bin/env bash
#
# capture_uart.sh - records a fresh capture of project_1's live UART0
# socket to a file, in the same format bridge.py --replay reads.
#
# This is how replay/sample_capture.bin was produced. Re-run this any
# time you want a new/longer sample (e.g. after changing sensor_task.c) -
# it is NOT run automatically by orchestrate.sh, which ships with the
# existing sample_capture.bin.
#
# Usage: ./capture_uart.sh [output_file] [seconds] [port]

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PROJECT1_DIR="$(cd "${ROOT}/../.." && pwd)"

OUT="${1:-${ROOT}/sample_capture.bin}"
SECONDS_TO_CAPTURE="${2:-5}"
PORT="${3:-5555}"

echo "[capture] building project_1 firmware"
make -C "${PROJECT1_DIR}" >/dev/null

echo "[capture] starting QEMU (UART0 on tcp::${PORT})"
qemu-system-arm -M mps2-an385 -cpu cortex-m3 \
    -kernel "${PROJECT1_DIR}/build/firmware.elf" -nographic \
    -serial "tcp::${PORT},server,nowait" \
    > /tmp/capture_qemu.log 2>&1 &
QEMU_PID=$!
trap 'kill "${QEMU_PID}" 2>/dev/null || true' EXIT
sleep 1

echo "[capture] recording ${SECONDS_TO_CAPTURE}s to ${OUT}"
timeout "${SECONDS_TO_CAPTURE}" nc localhost "${PORT}" > "${OUT}" || true

echo "[capture] done: $(wc -c < "${OUT}") bytes written to ${OUT}"
