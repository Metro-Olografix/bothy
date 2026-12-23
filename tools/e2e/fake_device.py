#!/usr/bin/env python3
"""A stand-in for the device, for `run.sh --self-test`: the `dbg` console (src/boards/tdeckmax/app/DebugConsole.h) on a
pseudo-terminal, with Python RNS/LXMF behind it and TCP as the only link. It tests run.py and peer.py, not Bothy.
Prints the terminal's path on its first line. Options: wifi-off, silence,
wifi-stuck (the saved Wi-Fi switch does not change back to off).
"""
import json
import os
import pty
import sys
import threading
import time
import tty
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))  # python -I leaves it out
import LXMF  # noqa: E402
import RNS  # noqa: E402
from RNS.Interfaces.TCPInterface import TCPClientInterface  # noqa: E402

import peer as pc  # noqa: E402


class Fake:
    def __init__(self, directory, options):
        self.rns = pc.start_rns(directory, "")
        self.router = LXMF.LXMRouter(storagepath=os.path.join(directory, "lxmf"), autopeer=False)
        self.me = self.router.register_delivery_identity(pc.load_identity(directory), display_name="fake")
        self.router.register_delivery_callback(self.received)
        self.hub, self.override, self.connected = None, "off", False
        self.sent, self.inbox, self.waiting = {}, [], []
        self.boot = time.monotonic()
        self.reset = "power-on"
        self.wifi = self.wifi_saved = "wifi-off" not in options
        self.wifi_stuck = "wifi-stuck" in options
        self.silence = "silence" in options
        self.master, slave = pty.openpty()
        tty.setraw(slave)
        print(os.ttyname(slave), flush=True)
        threading.Thread(target=self.watch, daemon=True).start()

    def reply(self, **fields):
        os.write(self.master, ("[dbg] " + json.dumps(fields) + "\r\n").encode())

    def received(self, m):
        self.inbox.append((m.source_hash.hex(), m.content))

    def watch(self):  # announce at every connection, send what waits: as the firmware does
        while True:
            time.sleep(0.3)
            up = bool(self.hub and self.hub.online)
            if up and not self.connected:
                self.router.announce(self.me.hash)
            self.connected = up
            for item in list(self.waiting):
                dest, nonce, text = item
                identity = RNS.Identity.recall(dest)
                if up and identity and RNS.Transport.has_path(dest):
                    self.waiting.remove(item)
                    target = RNS.Destination(identity, RNS.Destination.OUT, RNS.Destination.SINGLE, "lxmf", "delivery")
                    m = LXMF.LXMessage(target, self.me, text, title="", desired_method=LXMF.LXMessage.DIRECT)
                    self.sent[nonce] = m
                    self.router.handle_outbound(m)
                elif up:
                    RNS.Transport.request_path(dest)

    def set_hub(self, where):
        if self.hub:
            self.hub.detach()
            RNS.Transport.remove_interface(self.hub) if hasattr(RNS.Transport, "remove_interface") else None
            self.hub = None
        self.connected = False
        if where:
            self.hub = TCPClientInterface(RNS.Transport, {"name": "hub", "target_host": where[0], "target_port": where[1]})
            self.rns._add_interface(self.hub)
        self.override = "on" if where else "off"

    def state(self):
        self.reply(cmd="state", ok=True, lxmf=self.me.hash.hex(), running=True, ready=True,
                   lora={"enabled": True, "online": False, "ifac": False}, radio_silence=self.silence,
                   net_unsaved=False,
                   wifi={"saved": self.wifi_saved, "switch": self.wifi, "effective": self.wifi,
                         "state": "connected" if self.wifi else "off"},
                   lte="down", uplink="wifi" if self.wifi else "none", hub={"set": True, "connected": self.connected, "ifac_saved": True,
                                                   "override": self.override},
                   propagation=False, announces_stamped=True, stamps_enforced=False, ratchets_enforced=False, clock=True, paths=0, links=0,
                   queued=len(self.waiting), submitted=0, heap={"free": 1, "min": 1, "largest": 1},
                   uptime_ms=int((time.monotonic() - self.boot) * 1000), reset=self.reset)

    def command(self, line):
        words = line.split()
        if words[:1] == ["wifi"]:
            self.wifi = words[1] == "on"
            if self.wifi or not self.wifi_stuck:
                self.wifi_saved = self.wifi
        if words[:1] != ["dbg"]:
            return
        verb, args = words[1], words[2:]
        if verb == "state":
            self.state()
        elif verb == "path":
            dest = bytes.fromhex(args[0])
            known = RNS.Transport.has_path(dest)
            self.reply(cmd="path", ok=True, dest=args[0], known=known, hops=RNS.Transport.hops_to(dest), interface="hub")
        elif verb == "reqpath":
            dest = bytes.fromhex(args[0])
            RNS.Transport.path_table.pop(dest, None)
            RNS.Transport.request_path(dest)
            self.reply(cmd="reqpath", ok=True)
        elif verb == "announce":
            self.router.announce(self.me.hash)
            self.reply(cmd="announce", ok=True)
        elif verb == "send":
            text = pc.test_message(args[2], int(args[1]))
            self.sent[args[2]] = None
            self.waiting.append((bytes.fromhex(args[0]), args[2], text))
            self.reply(cmd="send", ok=True, repeated=False, **pc.describe(text.encode()))
        elif verb == "status":
            m = self.sent[args[0]]
            done = m is not None and m.state == LXMF.LXMessage.DELIVERED
            self.reply(cmd="status", ok=True, nonce=args[0], status="DELIVERED" if done else "QUEUED", delivered=done,
                       pending=not done, failed=False)
        elif verb == "recv":
            body = next((c for p, c in self.inbox if p == args[0] and c.startswith(f"e2e:{args[1]}:".encode())), None)
            self.reply(cmd="recv", ok=True, found=body is not None, **(pc.describe(body) if body else {"nonce": args[1]}))
        elif verb == "purge":
            keep = [(p, c) for p, c in self.inbox if (p, pc.describe(c)["nonce"], pc.describe(c)["sha256"]) != tuple(args)]
            gone, self.inbox = len(self.inbox) - len(keep), keep
            self.reply(cmd="purge", ok=True, nonce=args[1], purged=gone)
        elif verb == "hub":
            self.reply(cmd="hub", ok=True)
            self.set_hub(None if args[0] == "off" else (args[0], int(args[1])))
        elif verb == "reboot":
            self.reply(cmd="reboot", ok=True)
            self.set_hub(None)
            RNS.Transport.path_table.clear()
            time.sleep(1)
            self.boot, self.reset = time.monotonic(), "software"

    def run(self):
        buffer = b""
        while True:
            try:
                buffer += os.read(self.master, 1024)
            except OSError:  # nobody has the other end open yet
                time.sleep(0.1)
                continue
            while b"\n" in buffer:
                line, buffer = buffer.split(b"\n", 1)
                self.command(line.decode())


if __name__ == "__main__":
    Fake(sys.argv[1], sys.argv[2:]).run()
