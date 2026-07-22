#!/usr/bin/env python3
"""
bridge.py - reads the framed sensor stream emitted by project 1's firmware
(either live, over the TCP socket QEMU exposes UART0 on, or from a recorded
capture file) and writes each validated reading into project 2's
/dev/simdeviceN driver.

Frame format (see project_1/src/sensor_task.h, the source of truth):

    [0] START     0xAA
    [1] SENSOR_ID u8   (0x01 = simulated temperature sensor)
    [2] VALUE     u8
    [3] CHECKSUM  u8   (SENSOR_ID + VALUE) mod 256

The UART stream also carries plain ASCII lines from the other demo tasks
(A/B/C/idle) interleaved with these frames - 0xAA never appears in that
text, so scanning for it and resyncing on a bad checksum is enough to find
frames in the noise without a heavier framing scheme.

This is deliberately simple: no retransmission, no sequence numbers, no
authentication on the socket, a one-byte additive checksum instead of a
CRC. See project_4/docs/system-architecture.md for what's simplified here
vs. what's representative of a real integration.
"""
import argparse
import errno
import os
import socket
import sys
import time

START = 0xAA
FRAME_LEN = 4
OPEN_RETRY_DELAY_S = 0.05
OPEN_RETRY_ATTEMPTS = 20


def log(msg):
    print(f"[bridge] {msg}", flush=True)


def write_reading(device_path, sensor_id, value):
    """Open the device, seek to sensor_id (the driver's byte-address
    space), write one byte, close. Opening only for the duration of one
    write - rather than holding the fd open - matters here: simdevice's
    exclusive-open semantics (see project_2/driver/simdevice.c) mean only
    one process may hold /dev/simdeviceN open at a time, and the monitor
    script needs its own turn to read. Retry briefly on EBUSY instead of
    treating a momentary overlap as fatal."""
    for _ in range(OPEN_RETRY_ATTEMPTS):
        try:
            fd = os.open(device_path, os.O_WRONLY)
        except OSError as e:
            if e.errno == errno.EBUSY:
                time.sleep(OPEN_RETRY_DELAY_S)
                continue
            raise
        try:
            os.lseek(fd, sensor_id, os.SEEK_SET)
            os.write(fd, bytes([value]))
        finally:
            os.close(fd)
        return True

    log(f"WARNING: gave up writing sensor_id={sensor_id} after "
        f"{OPEN_RETRY_ATTEMPTS} attempts, device stayed busy")
    return False


def process_stream(byte_source, device_path):
    """byte_source: a callable returning the next available byte, or None
    at end of stream. Scans for START, validates a candidate 4-byte frame,
    and on success writes it to device_path. On a bad checksum, drops just
    the START byte and resumes scanning from the next byte - it may be
    genuine text, or it may be a real frame that got shifted by noise."""
    buf = bytearray()
    frames_ok = 0
    frames_rejected = 0

    while True:
        b = byte_source()
        if b is None:
            break
        buf.append(b)

        # Drop leading bytes until buf starts with START - this is how
        # ASCII text from the other tasks gets skipped.
        while buf and buf[0] != START:
            buf.pop(0)

        if len(buf) < FRAME_LEN:
            continue

        frame = buf[:FRAME_LEN]
        sensor_id, value, checksum = frame[1], frame[2], frame[3]
        expected = (sensor_id + value) & 0xFF

        if checksum == expected:
            ok = write_reading(device_path, sensor_id, value)
            if ok:
                frames_ok += 1
                log(f"frame ok: sensor_id={sensor_id} value={value} "
                    f"-> wrote {device_path}[{sensor_id}]={value}")
            del buf[:FRAME_LEN]
        else:
            frames_rejected += 1
            log(f"bad checksum (got {checksum:#04x}, want {expected:#04x}) "
                f"- resyncing")
            buf.pop(0)  # drop just the START byte and rescan

    log(f"stream ended: {frames_ok} frame(s) written, "
        f"{frames_rejected} rejected")


def run_live(host, port, device_path):
    log(f"connecting to {host}:{port} (QEMU UART0 socket)")
    sock = socket.create_connection((host, port))
    log("connected - waiting for frames (Ctrl-C to stop)")

    def next_byte():
        data = sock.recv(1)
        return data[0] if data else None

    try:
        process_stream(next_byte, device_path)
    finally:
        sock.close()


def run_replay(path, device_path, loop, delay_s):
    log(f"replaying capture file {path}" + (" (looping)" if loop else ""))
    with open(path, "rb") as f:
        data = f.read()
    if not data:
        log(f"ERROR: {path} is empty")
        sys.exit(1)

    idx = [0]

    def next_byte():
        if idx[0] >= len(data):
            if not loop:
                return None
            idx[0] = 0
        b = data[idx[0]]
        idx[0] += 1
        if delay_s:
            time.sleep(delay_s)
        return b

    process_stream(next_byte, device_path)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--device", default="/dev/simdevice0",
                    help="target simdevice node (default: /dev/simdevice0)")
    mode = p.add_mutually_exclusive_group(required=True)
    mode.add_argument("--live", metavar="HOST:PORT",
                       help="connect to QEMU's UART0 socket, e.g. localhost:5555")
    mode.add_argument("--replay", metavar="FILE",
                       help="read a recorded capture instead of a live socket")
    p.add_argument("--loop", action="store_true",
                    help="replay mode only: loop the capture file forever")
    p.add_argument("--replay-delay", type=float, default=0.05,
                    help="replay mode only: seconds to sleep per byte, "
                         "so output is readable in a live demo (default: 0.05)")
    args = p.parse_args()

    if args.live:
        host, _, port = args.live.partition(":")
        if not port:
            p.error("--live expects HOST:PORT")
        run_live(host, int(port), args.device)
    else:
        run_replay(args.replay, args.device, args.loop, args.replay_delay)


if __name__ == "__main__":
    main()
