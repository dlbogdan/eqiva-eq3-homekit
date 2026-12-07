#!/usr/bin/env python3
"""Capture the console of a native-USB ESP32-S3 (Unexpected Maker ProS3).

Why this exists rather than `idf.py monitor`: on the S3's built-in
USB-Serial-JTAG peripheral the modem lines are wired to boot strapping, DTR to
IO0 and RTS to EN. Opening a port therefore resets the chip, and whether it
boots the application or the download ROM depends on the line states at that
edge. pyserial asserts both lines when it opens, which parks the chip in the
ROM ("waiting for download") with no application log. This script releases the
lines straight after open, reopens whenever the device re-enumerates under a
reset, and writes one continuous transcript to stdout so the bench record is a
file we can diff and quote.

Usage:
    python3 scripts/eqiva_console.py [seconds] [--reset]

--reset additionally pulses EN with IO0 released high, which boots the app
without touching a button. It works when the application is alive; it is
best-effort, and the board's own RESET button is the reliable equivalent.
"""

import argparse
import glob
import sys
import time

import serial


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("seconds", nargs="?", type=float, default=30.0)
    ap.add_argument("--reset", action="store_true")
    args = ap.parse_args()

    end = time.time() + args.seconds
    opened = 0
    while time.time() < end:
        try:
            # Both console paths this board family uses: the S3's native
            # USB-Serial-JTAG (`usbmodem*`, where the modem lines are the boot
            # strapping) and an external UART bridge (`wchusbserial*` /
            # `usbserial*`), which is how the bench board reaches this Mac when
            # the USB-C port is being used for power. Missing the second pattern
            # is how a connected board looks like a silent one.
            ports = sorted(
                glob.glob("/dev/cu.usbmodem*")
                + glob.glob("/dev/cu.wchusbserial*")
                + glob.glob("/dev/cu.usbserial*")
            )
            if not ports:
                time.sleep(0.3)
                continue
            opened += 1
            with serial.Serial(ports[0], 115200, timeout=0.5) as s:
                # IO0 must be released before any reset edge, or the ROM wins.
                s.dtr = False
                s.rts = False
                if args.reset:
                    s.rts = True
                    time.sleep(0.2)
                    s.rts = False
                print(f"\n=== {ports[0]} (open #{opened}) ===", flush=True)
                # One handle for the whole run. Closing and reopening every
                # twenty seconds puts another reset edge on EN, which reboots
                # the chip in the middle of whatever the run is measuring.
                while time.time() < end:
                    chunk = s.read(4096)
                    if chunk:
                        sys.stdout.write(chunk.decode("utf-8", errors="replace"))
                        sys.stdout.flush()
        except (serial.SerialException, OSError) as exc:
            print(f"--- port lost: {exc}", flush=True)
            time.sleep(0.4)
    return 0


if __name__ == "__main__":
    sys.exit(main())
