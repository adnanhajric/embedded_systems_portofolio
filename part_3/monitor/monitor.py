#!/usr/bin/env python3
"""
monitor.py - periodically reads back the simulated temperature sensor's
byte from /dev/simdeviceN and prints it, so there's a visible "consumer"
side to the demo without a dashboard.

Opens the device fresh for each poll rather than holding it open: simdevice
enforces exclusive-open (one process at a time - see
project_2/driver/simdevice.c), and bridge.py needs its own turn to write.
Retries briefly on EBUSY instead of treating a momentary overlap as fatal.
"""
import argparse
import errno
import os
import sys
import time

OPEN_RETRY_DELAY_S = 0.05
OPEN_RETRY_ATTEMPTS = 20


def read_reading(device_path, sensor_id):
    for _ in range(OPEN_RETRY_ATTEMPTS):
        try:
            fd = os.open(device_path, os.O_RDONLY)
        except OSError as e:
            if e.errno == errno.EBUSY:
                time.sleep(OPEN_RETRY_DELAY_S)
                continue
            raise
        try:
            os.lseek(fd, sensor_id, os.SEEK_SET)
            data = os.read(fd, 1)
        finally:
            os.close(fd)
        return data[0] if data else None

    print(f"[monitor] WARNING: gave up reading sensor_id={sensor_id} after "
          f"{OPEN_RETRY_ATTEMPTS} attempts, device stayed busy", flush=True)
    return None


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--device", default="/dev/simdevice0",
                    help="simdevice node to read from (default: /dev/simdevice0)")
    p.add_argument("--sensor-id", type=lambda s: int(s, 0), default=0x01,
                    help="byte offset / SMBus command address to read "
                         "(default: 0x01, the temperature sensor)")
    p.add_argument("--interval", type=float, default=1.0,
                    help="seconds between polls (default: 1.0)")
    p.add_argument("--count", type=int, default=0,
                    help="number of polls, 0 = run forever (default: 0)")
    args = p.parse_args()

    n = 0
    try:
        while args.count == 0 or n < args.count:
            value = read_reading(args.device, args.sensor_id)
            ts = time.strftime("%H:%M:%S")
            if value is not None:
                print(f"[monitor] {ts}  {args.device}[{args.sensor_id}] = {value}",
                      flush=True)
            n += 1
            if args.count == 0 or n < args.count:
                time.sleep(args.interval)
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
