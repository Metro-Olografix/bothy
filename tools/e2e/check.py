#!/usr/bin/env python3
"""Verify the development ELF and run isolated regression checks over USB."""
import argparse
import hashlib
import os
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from run import Device, DeviceError, Failed, HERE  # noqa: E402

CHECKS = ("announce", "retune", "join", "welcome", "settings")


def verify(device, expected):
    before = device.ready()
    try:
        result = device.one("check", timeout=10, tries=1)
    except DeviceError as exc:
        if not exc.reply or "elf" not in exc.reply:
            raise
        result = exc.reply
    if result["elf"] != expected:
        raise Failed("the running ELF differs from the local development build")
    print(f"Running ELF verified ({expected[:12]})")
    for key in CHECKS:
        print(f"{key} {'PASS' if result.get(key) is True else 'FAIL'}")
    after = device.state()
    if not after["running"] or not after["ready"] or after["uptime_ms"] < before["uptime_ms"]:
        raise Failed("device restarted or mesh stopped during checks")
    if any(after[k] != before[k] for k in ("lxmf", "lora", "radio_silence", "net_unsaved")):
        raise Failed("live identity or radio state changed during checks")
    print(f"Mesh ready, LoRa online={after['lora']['online']}, queued={after['queued']}, "
          f"uptime={after['uptime_ms']} ms")
    if not result["ok"] or not all(result.get(k) is True for k in CHECKS):
        raise Failed("device regression checks failed")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--device-port", default="/dev/ttyACM0")
    parser.add_argument("--elf", type=Path, default=HERE.parents[1] / ".pio/build/tdeckmax/firmware.elf")
    args = parser.parse_args()
    with args.elf.open("rb") as f:
        expected = hashlib.file_digest(f, "sha256").hexdigest()
    device = Device(args.device_port, os.devnull)
    try:
        verify(device, expected)
    finally:
        device.close()


if __name__ == "__main__":
    try:
        main()
    except (Failed, OSError) as exc:
        sys.exit(f"FAIL {exc}")
