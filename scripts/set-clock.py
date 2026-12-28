#!/usr/bin/env python3
"""Set the T-Deck's clock from this PC over USB (console command `clock set`, D50).

    ~/.platformio/penv/bin/python scripts/set-clock.py [--port /dev/ttyACM0]

Does not reset the device. The PC's own clock must be right (NTP). Uses pyserial.
"""
import argparse
import sys
import time

import serial
from serial.tools import list_ports

ESPRESSIF_VID = 0x303A


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port")
    a = ap.parse_args()
    port = a.port
    if not port:
        found = [p.device for p in list_ports.comports() if p.vid == ESPRESSIF_VID]
        if len(found) != 1:
            sys.exit(f"{len(found)} Espressif USB devices found {found}: connect one, or give --port")
        port = found[0]
    s = serial.Serial()
    s.port, s.baudrate, s.timeout, s.write_timeout = port, 115200, 0.2, 2
    s.dtr, s.rts = True, False  # as scripts/capture-serial.py: DTR high = host present, RTS low = no reset
    s.open()
    buf = b""

    def answers(seconds):
        """The [clock] lines that arrive, each as soon as it is complete."""
        nonlocal buf
        end = time.time() + seconds
        while time.time() < end:
            buf += s.read(s.in_waiting or 1)
            *lines, buf = buf.split(b"\n")
            for line in lines:
                text = line.decode(errors="replace").strip()
                if text.startswith("[clock]"):
                    yield text

    # A command sent while the device starts waits in its buffer and would set an old time: first an answer, then the
    # time. The console answers about 35 s after a reset.
    s.write(b"\n")  # ends a half-typed line
    end = time.time() + 60
    while time.time() < end:
        s.write(b"clock\n")
        if next(answers(3), None):
            break
        print("waiting for the device...", flush=True)
    else:
        sys.exit("no answer: is this a firmware with `clock set`?")
    for _ in answers(1):  # the answers to the earlier questions
        pass
    target = int(time.time()) + 1  # sent as the second begins
    time.sleep(max(0, target - time.time()))
    sent = time.time()
    s.write(f"clock set {target}\n".encode())
    text = next(answers(5), None)
    took = time.time() - sent
    print(text or "no answer to `clock set`")
    if not text or not text.startswith("[clock] set"):
        return 1
    if took > 1:
        print(f"the device answered after {took:.1f} s: the clock may be that late, run this again")
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
