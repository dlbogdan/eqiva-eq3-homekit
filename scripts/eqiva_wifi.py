"""Provision the ProS3 over USB using HomeSpan's interactive W command."""

import argparse
from getpass import getpass
import time

import serial


def wait_for(port, prompt, seconds):
    received = bytearray()
    deadline = time.monotonic() + seconds
    while time.monotonic() < deadline:
        received.extend(port.read(512))
        if prompt in received:
            return
        if len(received) > 8192:
            del received[:-4096]
    raise SystemExit(f"Board did not reach {prompt.decode()!r}.")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("port")
    args = parser.parse_args()
    ssid = input("2.4 GHz Wi-Fi network name: ").encode()
    password = getpass("Wi-Fi password: ").encode()
    if not 1 <= len(ssid) <= 32 or not 1 <= len(password) <= 64:
        raise SystemExit("Expected a 1–32 byte SSID and a 1–64 byte password.")

    with serial.Serial(port=None, baudrate=115200, timeout=0.1) as port:
        port.dtr = port.rts = False
        port.port = args.port
        port.open()
        wait_for(port, b"for USB Wi-Fi setup.", 15)
        port.write(b"W\n")
        wait_for(port, b">>> WiFi SSID:", 35)
        port.write(ssid + b"\n")
        wait_for(port, b">>> WiFi PASS:", 10)
        port.write(password + b"\n")
        wait_for(port, b"WiFi Credentials SAVED!", 10)
        print("Credentials saved. The board is restarting.")


if __name__ == "__main__":
    main()
