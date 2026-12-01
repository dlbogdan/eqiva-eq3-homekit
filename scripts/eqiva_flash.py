#!/usr/bin/env python3
"""Flash a native-USB ESP32-S3 without touching a button.

Why this exists: the Unexpected Maker ProS3 has no UART bridge, so the only
path to the chip is its built-in USB-Serial-JTAG device. On that device the
modem lines are boot strapping - DTR drives IO0 and RTS drives EN - and
`esptool --before default_reset` relies on the chip being reachable at the
moment it toggles them. A firmware that panic-reboots twice a second keeps
tearing that USB device down, so the handshake never lands and esptool reports
`No serial data received`. Flashing then looks broken; it is not, the chip is
just never idle when we ask.

This script puts the chip into the ROM download loader deliberately - hold IO0
low, pulse EN, release EN, leave IO0 as it is - and then runs esptool with
`--before no_reset`, which talks to the loader it knows is already there. No
button, and it works against a crash loop.

Usage:
    python3 scripts/eqiva_flash.py                      # write_flash @flash_args
    python3 scripts/eqiva_flash.py --chip esp32s3 chip_id
    python3 scripts/eqiva_flash.py --port /dev/cu.usbmodem203201 read_mac
"""

import argparse
import glob
import shutil
import subprocess
import sys
import time

import serial

DEFAULT_BAUD = "460800"


def find_port() -> str:
  ports = sorted(glob.glob("/dev/cu.usbmodem*"))
  if not ports:
    raise SystemExit("no /dev/cu.usbmodem* device present")
  return ports[0]


def enter_download_mode(port: str) -> None:
  """Hold IO0 low, pulse EN, release EN: the ROM loader runs and stays there."""
  with serial.Serial(port, 115200) as s:
    s.dtr = True   # IO0 low  -> download strapping
    s.rts = True   # EN low   -> hold in reset
    time.sleep(0.12)
    s.rts = False  # release EN while IO0 is still low
    time.sleep(0.30)
    # Closing releases both lines, but there is no further EN edge, so the
    # loader keeps running and waits for esptool.


def main() -> int:
  ap = argparse.ArgumentParser()
  ap.add_argument("--port", default=None)
  ap.add_argument("--baud", default=DEFAULT_BAUD)
  ap.add_argument("--chip", default="esp32s3")
  ap.add_argument("--build-dir", default="build")
  ap.add_argument("args", nargs="*", help="esptool arguments; default: write_flash @flash_args")
  opts = ap.parse_args()

  port = opts.port or find_port()
  enter_download_mode(port)

  tool = shutil.which("esptool.py") or shutil.which("esptool")
  if tool is None:
    python = sys.executable
    tool = [python, "-m", "esptool"]
  else:
    tool = [tool]

  args = opts.args or ["--after", "hard_reset", "write_flash", "@flash_args"]
  cmd = tool + ["--chip", opts.chip, "-p", port, "-b", opts.baud,
                "--before", "no_reset"] + args
  print(" ".join(cmd), flush=True)
  return subprocess.call(cmd, cwd=opts.build_dir if not opts.args else None)


if __name__ == "__main__":
  sys.exit(main())
