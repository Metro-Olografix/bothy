#!/usr/bin/env python3
"""End-to-end tests: the Bothy device (dev firmware, `dbg` console) against Python RNS/LXMF on this PC.

LoRa goes through an RNode on a serial port, the hub scenarios through a TCP server on this PC that the device reaches
over Wi-Fi. Whatever the run changes on the device is put back at the end, also after a failure or Ctrl-C.
Exit status: 0 all passed, 1 something failed or was skipped or could not be put back, 2 no run. See README.md.
"""
import argparse
import json
import os
import queue
import secrets
import shutil
import signal
import socket
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

import serial

sys.path.insert(0, str(Path(__file__).resolve().parent))  # python -I leaves it out
from payload import digest  # noqa: E402

HERE = Path(__file__).resolve().parent
WORK = Path("/tmp/opencode")

SMALL, LARGE = 64, 1500  # one packet; over a link packet's 431 bytes, so a Resource


class Failed(Exception):
    pass


class Skipped(Exception):
    pass


def say(text):
    print(text, flush=True)


def new_nonce():
    return "".join(secrets.choice("0123456789abcdefghijklmnopqrstuvwxyz") for _ in range(10))


def wait_for(what, seconds, check, every=0.5):
    """check() until it returns something true, which is returned; Failed after `seconds`."""
    deadline = time.monotonic() + seconds
    while True:
        value = check()
        if value:
            return value
        if time.monotonic() >= deadline:
            raise Failed(f"no {what} within {seconds:.0f} s")
        time.sleep(every)


# ---- the device

class DeviceError(Failed):
    """The device answered with an error, or not at all (reply is None)."""

    def __init__(self, text, reply=None):
        super().__init__(text)
        self.reply = reply


class Device:
    def __init__(self, path, log):
        self.path, self.log = path, open(log, "w")
        self.replies = queue.Queue()
        self.port, self.closing = None, False
        self.lock = threading.Lock()
        self.connect(10)
        threading.Thread(target=self.reader, daemon=True).start()

    def connect(self, seconds):
        deadline = time.monotonic() + seconds
        while True:
            try:
                s = serial.Serial()
                s.port, s.baudrate, s.timeout, s.write_timeout = self.path, 115200, 0.2, 2
                s.exclusive = True
                # As scripts/capture-serial.py: DTR high = host present (without it the S3 ignores host data), RTS
                # low = not in reset.
                s.dtr, s.rts = True, False
                s.open()
                self.port = s
                return
            except (serial.SerialException, OSError) as e:
                if self.closing or time.monotonic() >= deadline:
                    raise DeviceError(f"cannot open {self.path}: {e}")
                time.sleep(0.3)

    def reader(self):
        buffer = b""
        while not self.closing:
            try:
                chunk = self.port.read(4096)
            except (serial.SerialException, OSError, TypeError):
                buffer = b""  # the port goes away for a moment when the device restarts
                try:
                    self.port.close()
                    self.connect(60)
                except (DeviceError, OSError):
                    pass
                continue
            buffer += chunk
            while b"\n" in buffer:
                line, buffer = buffer.split(b"\n", 1)
                text = line.decode(errors="replace").rstrip("\r")
                self.log.write(f"{time.strftime('%H:%M:%S')} {text}\n")
                self.log.flush()
                at = text.find("[dbg] {")
                if at >= 0:
                    try:
                        self.replies.put(json.loads(text[at + 6:]))
                    except ValueError:
                        pass  # damaged line: the command is asked again
                elif text.startswith("[con] commands:"):
                    self.replies.put({"cmd": "unknown"})

    def ask(self, command, timeout=5.0, tries=3, last=lambda r: True):
        """Send `dbg <command>` and return its replies up to the one `last` accepts. Repeats it when no answer comes."""
        verb = command.split()[0]
        with self.lock:
            for _ in range(tries):
                while not self.replies.empty():
                    self.replies.get_nowait()
                try:
                    self.port.write(f"dbg {command}\n".encode())
                except (serial.SerialException, OSError):
                    time.sleep(1)
                    continue
                got, deadline = [], time.monotonic() + timeout
                while time.monotonic() < deadline:
                    try:
                        reply = self.replies.get(timeout=max(0.01, deadline - time.monotonic()))
                    except queue.Empty:
                        break
                    if reply.get("cmd") == "unknown":
                        raise DeviceError("this firmware has no dbg console: flash the dev env (pio run -e tdeckmax -t upload)")
                    if reply.get("cmd") not in (verb, "dbg"):
                        continue
                    if not reply.get("ok"):
                        raise DeviceError(f"dbg {verb}: {reply.get('error')}", reply)
                    got.append(reply)
                    if last(reply):
                        return got
        raise DeviceError(f"no answer to dbg {verb}")

    def one(self, command, **kw):
        return self.ask(command, **kw)[-1]

    def patient(self, command, seconds=20, **kw):
        """As one(), but an error answer ("busy", "not saved" just after boot) is asked again for a while."""
        deadline = time.monotonic() + seconds
        while True:
            try:
                return self.one(command, **kw)
            except DeviceError as e:
                if e.reply is None or "usage" in str(e) or "refused" in str(e) or time.monotonic() >= deadline:
                    raise
                time.sleep(1)

    def console(self, line):
        """A plain console command, without an answer to wait for."""
        with self.lock:
            self.port.write(line.encode() + b"\n")

    def state(self, **kw):
        return self.one("state", **kw)

    def ready(self, seconds=90, before=None):
        """The state once the mesh runs. before = uptime_ms of the boot that must be over."""
        def check():
            try:
                s = self.state(timeout=2, tries=1)
            except DeviceError as e:
                if "no dbg console" in str(e):
                    raise
                return None
            return s if s["ready"] and s["running"] and (before is None or s["uptime_ms"] < before) else None
        return wait_for("answer from a running device", seconds, check, 1)

    def close(self):
        self.closing = True
        time.sleep(0.3)
        if self.port:
            self.port.close()
        self.log.close()


# ---- the PC's peer (peer.py)

class Peer:
    def __init__(self, link, directory, options):
        self.link, self.directory, self.options = link, directory, options
        self.process, self.lxmf, self.device = None, None, None

    def start(self):
        self.events, self.answers, self.seen = queue.Queue(), queue.Queue(), []
        self.next_id = 0
        env = {"PATH": os.environ.get("PATH", ""), "HOME": str(self.directory)}  # nothing of ~/.reticulum in reach
        os.makedirs(self.directory, mode=0o700, exist_ok=True)
        with open(self.directory / "stderr.log", "a") as err:
            self.process = subprocess.Popen(
                [sys.executable, "-I", "-B", str(HERE / "peer.py"), "--link", self.link, "--dir",
                 str(self.directory / "rns"), *self.options],
                stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=err, text=True, env=env, start_new_session=True)
        threading.Thread(target=self.reader, args=(self.process, self.events, self.answers), daemon=True).start()
        try:
            ready = self.event("ready", 60)
            if not ready["ok"]:
                raise Failed(ready["error"])
        except BaseException:
            self.stop()
            raise
        self.lxmf = ready["lxmf"]
        if self.device:
            self.ask("watch", dest=self.device)

    @staticmethod
    def reader(process, events, answers):
        for line in process.stdout:
            if line.startswith("@e2e "):
                message = json.loads(line[5:])
                message["at"] = time.monotonic()
                (events if "event" in message else answers).put(message)
        events.put({"event": "exit", "at": time.monotonic()})

    def ask(self, op, **fields):
        self.next_id += 1
        try:
            self.process.stdin.write(json.dumps({"id": self.next_id, "op": op, **fields}) + "\n")
            self.process.stdin.flush()
            while True:
                answer = self.answers.get(timeout=30)
                if answer.get("id") == self.next_id:
                    break
        except (queue.Empty, OSError):
            raise Failed(f"the PC's {self.link} peer does not answer ({op})")
        if not answer["ok"]:
            raise Failed(f"PC {op}: {answer['error']}")
        return answer

    def event(self, kind, seconds, after=0.0, **match):
        """The next event of that kind with those fields, not older than `after`; the others are kept."""
        def fits(e):
            return e["event"] == kind and e["at"] >= after and all(e.get(k) == v for k, v in match.items())
        deadline = time.monotonic() + seconds
        while True:
            for e in self.seen:
                if fits(e):
                    self.seen.remove(e)
                    return e
            try:
                e = self.events.get(timeout=max(0.01, deadline - time.monotonic()))
            except queue.Empty:
                raise Failed(f"the PC got no '{kind}' within {seconds:.0f} s")
            if e["event"] == "exit":
                raise Failed(f"the PC's {self.link} peer stopped (see {self.directory}/stderr.log)")
            self.seen.append(e)

    def stop(self):
        p, self.process = self.process, None
        if not p:
            return
        try:
            p.stdin.write('{"id": 0, "op": "quit"}\n')
            p.stdin.close()
            p.wait(10)
        except (OSError, ValueError, subprocess.TimeoutExpired):
            p.kill()
            p.wait()


# ---- the scenarios

class Run:
    def __init__(self, a, directory):
        self.a, self.directory = a, directory
        self.device = Device(a.device_port, directory / "device.log")
        self.peers = {}
        self.broken = {}  # link -> why it could not be set up: the next scenarios need not wait for it again
        self.first = None
        self.hub_changed = self.wifi_changed = False
        self.messages = []  # (peer, nonce, sha256) of every message of this run, noted before it is sent

    def begin(self):
        self.first = s = self.device.ready()
        say(f"device {s['lxmf']}, up {s['uptime_ms'] / 1000:.0f} s, last reset: {s['reset']}, "
            f"heap {s['heap']['free']} free / {s['heap']['min']} minimum")
        if s["hub"]["override"] != "off":  # an earlier run was killed
            self.hub_changed = True

    def peer(self, link):
        if link in self.broken:
            raise self.broken[link]
        if link in self.peers:
            return self.peers[link]
        try:
            return self.set_up(link)
        except (Failed, Skipped) as e:
            self.broken[link] = e
            raise

    def set_up(self, link):
        if self.device.state()["radio_silence"]:
            raise Skipped("radio silence is on: the device must not transmit. This script never switches it off")
        a, options = self.a, []
        if link == "lora":
            lora = self.device.state()["lora"]
            if not lora["enabled"] or not lora["online"]:
                raise Skipped("LoRa is off or not working on the device")
            if lora["ifac"]:
                raise Skipped("LoRa on the device has an access code (IFAC): the PC's radio cannot talk to it")
            options = ["--rnode-port", a.rnode_port, "--frequency", a.frequency, "--bandwidth", a.bandwidth, "--sf",
                       a.sf, "--cr", a.cr, "--txpower", a.txpower]
        else:
            self.wifi()
            options = ["--listen", a.host, "--port", a.hub_port]
        if self.first["stamps_enforced"]:
            options.append("--stamps")
        peer = Peer(link, self.directory / link, [str(o) for o in options])
        peer.device = self.first["lxmf"]
        for attempt in (1, 2, 3):
            try:
                peer.start()
                break
            except Failed:  # opening the port may reset the RNode, which then misses the first question
                if link != "lora" or attempt == 3:
                    raise
        self.peers[link] = peer
        if link == "hub":
            self.hub_on(peer)
        return peer

    def wifi(self):
        s = self.device.state()
        if s["wifi"]["saved"] != s["wifi"]["switch"]:
            raise Skipped("the Wi-Fi switch and its saved value differ or cannot be read: it could not be put back")
        if not s["wifi"]["saved"]:
            if not self.a.wifi_on:
                raise Skipped("Wi-Fi is switched off on the device (--wifi-on: switch it on for the run, then off again)")
            self.wifi_changed = True
            self.device.console("wifi on")
        try:
            wait_for("Wi-Fi uplink", 90, lambda: self.device.state()["uplink"] == "wifi", 2)
        except Failed:
            raise Skipped("the device has no Wi-Fi uplink (saved network out of range, or LTE has priority)")

    def hub_on(self, peer):
        self.hub_changed = True
        self.device.patient(f"hub {self.a.host} {self.a.hub_port}")
        try:
            wait_for("hub connection", 90, lambda: self.hub_up(peer), 1)
        except Failed:
            raise Failed(f"the device did not connect to {self.a.host}:{self.a.hub_port}: same network? firewall open? "
                         "(README.md, Firewall)")

    def hub_up(self, peer):
        hub = self.device.state()["hub"]
        return hub["override"] == "on" and hub["connected"] and peer.ask("clients")["clients"] > 0

    def device_path(self, peer):
        p = self.device.patient(f"path {peer.lxmf}")
        return p if p["known"] and p["interface"] == peer.link else None

    def contact(self, peer):
        """Both ends know a path to each other over this link."""
        for _ in range(3):
            if self.device_path(peer):
                break
            peer.ask("announce")
            try:
                wait_for("path", 20, lambda: self.device_path(peer))
            except Failed:
                pass
        else:
            raise Failed(f"the device does not hear the PC's announce over {peer.link}")
        for _ in range(3):
            if peer.ask("path", dest=peer.device)["known"]:
                return
            peer.ask("request_path", dest=peer.device)
            try:
                wait_for("path", 20, lambda: peer.ask("path", dest=peer.device)["known"])
            except Failed:
                pass
        raise Failed(f"the PC gets no path to the device over {peer.link}")

    # A message of `size` bytes from the device: received by the PC unchanged, and proven to the device.
    def out(self, peer, size, seconds, while_queued=None):
        nonce, t0 = new_nonce(), time.monotonic()
        self.messages.append((peer, nonce, digest(nonce, size)))
        sent = self.device.patient(f"send {peer.lxmf} {size} {nonce}", timeout=10)
        if sent["sha256"] != digest(nonce, size):
            raise Failed("the device sent another text than expected (payload.py and DebugConsole.cpp differ)")
        if while_queued:
            t0 = while_queued(nonce)
        got = None
        deadline = time.monotonic() + seconds
        while got is None:
            try:
                got = peer.event("received", 3, nonce=nonce)
            except Failed as e:
                status = self.status(nonce)
                if "stopped" in str(e) or time.monotonic() >= deadline:
                    raise Failed(f"not received within {seconds} s; status on the device: {status['status']}")
        if got["source"] != peer.device or not got["signed"]:
            raise Failed("received, but not signed by the device")
        if (got["len"], got["sha256"]) != (sent["len"], sent["sha256"]):
            raise Failed(f"received damaged: {got['len']} bytes instead of {sent['len']}")
        wait_for("proof on the device", 60, lambda: self.status(nonce)["delivered"], 1)
        return (f"{size} bytes received after {got['at'] - t0:.1f} s ({got['method']}), "
                f"proof after {time.monotonic() - t0:.1f} s")

    def status(self, nonce):
        s = self.device.patient(f"status {nonce}")
        if s["status"].startswith("PROP"):
            raise Failed(f"left for a propagation node instead ({s['status']}): see README.md, Propagation")
        if s["failed"]:
            raise Failed(f"the device gave up: {s['status']}")
        return s

    def into(self, peer, size, seconds):
        nonce, t0 = new_nonce(), time.monotonic()
        self.messages.append((peer, nonce, digest(nonce, size)))
        sent = peer.ask("send", dest=peer.device, nonce=nonce, len=size)
        outcome = peer.event("outcome", seconds, nonce=nonce)
        if outcome["state"] != "delivered":
            raise Failed(f"the PC's message ended as {outcome['state']}")

        def stored():
            r = self.device.patient(f"recv {peer.lxmf} {nonce}", timeout=35)
            return r if r["found"] else None
        got = wait_for("stored message on the device", 20, stored, 1)
        if (got["len"], got["sha256"]) != (sent["len"], sent["sha256"]):
            raise Failed(f"stored damaged: {got['len']} bytes instead of {sent['len']}")
        return f"{size} bytes, proof after {outcome['at'] - t0:.1f} s"

    # -- announce and path, both ways, then a path request both ways
    def paths(self, link, seconds):
        peer = self.peer(link)
        times = []

        def heard():
            peer.ask("announce")
            return wait_for("path from the PC's announce", seconds, lambda: self.device_path(peer))
        t0 = time.monotonic()
        try:
            p = heard()
        except Failed:
            t0, p = time.monotonic(), heard()  # one collision on a shared channel is not a failure
        times.append(f"PC announce {time.monotonic() - t0:.1f} s")
        radio = f", {p['rssi']} dBm / {p['snr']} dB" if "rssi" in p else ""

        for left in (1, 0):
            t0 = time.monotonic()  # an announce from before (the one at every hub connection) does not count
            self.device.patient("announce")
            try:
                a = peer.event("announce", seconds, after=t0)
                break
            except Failed:
                if not left:
                    raise
        times.append(f"device announce {a['at'] - t0:.1f} s")

        t0 = time.monotonic()
        for left in (1, 0):
            self.device.patient(f"reqpath {peer.lxmf} fresh")
            try:
                wait_for("answer to the device's path request", seconds, lambda: self.device_path(peer))
                break
            except Failed:
                if not left:
                    raise
        times.append(f"device path request {time.monotonic() - t0:.1f} s")

        t0 = time.monotonic()
        for left in (1, 0):
            peer.ask("request_path", dest=peer.device)
            try:
                wait_for("answer to the PC's path request", seconds,
                         lambda: peer.ask("path", dest=peer.device)["known"], 0.2)
                break
            except Failed:
                if not left:
                    raise
        times.append(f"PC path request {time.monotonic() - t0:.1f} s")
        return f"{', '.join(times)}; hops {p['hops']}/{a.get('hops')}{radio}"

    def lora_path(self):
        return self.paths("lora", 30)

    def lora_out(self):
        peer = self.peer("lora")
        self.contact(peer)
        return self.out(peer, SMALL, 90)

    def lora_in(self):
        peer = self.peer("lora")
        self.contact(peer)
        return self.into(peer, SMALL, 120)

    def lora_large(self):
        peer = self.peer("lora")
        self.contact(peer)
        return f"device to PC: {self.out(peer, LARGE, 240)}; PC to device: {self.into(peer, LARGE, 300)}"

    def hub_path(self):
        return self.paths("hub", 20)

    def hub_messages(self):
        peer = self.peer("hub")
        self.contact(peer)
        return f"device to PC: {self.out(peer, SMALL, 60)}; PC to device: {self.into(peer, SMALL, 60)}"

    def hub_large(self):
        peer = self.peer("hub")
        self.contact(peer)
        return f"device to PC: {self.out(peer, LARGE, 90)}; PC to device: {self.into(peer, LARGE, 90)}"

    def hub_queue(self):
        peer = self.peer("hub")
        self.contact(peer)
        peer.stop()
        try:
            wait_for("disconnection", 60, lambda: not self.device.state()["hub"]["connected"], 1)
        except Failed:
            peer.start()
            raise

        def down(nonce):
            try:
                end = time.monotonic() + self.a.down
                while time.monotonic() < end:
                    if self.status(nonce)["delivered"]:
                        raise Failed("delivered while the hub was down")
                    time.sleep(3)
                if self.device.state()["queued"] < 1:
                    raise Failed("the message is not in the queue while the hub is down")
            finally:
                peer.start()
            return time.monotonic()
        # The device tries the hub again after at most a minute, then looks for the path.
        return f"hub down {self.a.down} s; from its return: {self.out(peer, SMALL, 180, down)}"

    def reboot(self):
        peer = self.peer(self.a.reboot_via)
        self.contact(peer)
        before = self.device.state()
        t0 = time.monotonic()
        # Answered once every write is done, or with an error and no restart; the core gives up after 120 s.
        self.device.ask("reboot", tries=1, timeout=150)
        time.sleep(3)
        s = self.device.ready(120, before["uptime_ms"])
        boot = time.monotonic() - t0
        if s["lxmf"] != before["lxmf"]:
            raise Failed("the device came back with another LXMF address")
        if s["reset"] != "software":
            raise Failed(f"the device came back from another reset: {s['reset']}")
        if s["hub"]["override"] != "off":
            raise Failed("the hub override survived the reboot")
        if peer.link == "hub":
            self.wifi()
            self.hub_on(peer)
        else:
            wait_for("LoRa after the reboot", 30, lambda: self.device.state()["lora"]["online"], 1)
        # No announce first: the device has to find the PC again by itself.
        return (f"ready after {boot:.0f} s, same address; device to PC: {self.out(peer, SMALL, 150)}; "
                f"PC to device: {self.into(peer, SMALL, 120)}")

    # -- the end of every run
    def restore(self):
        """Puts back what the run changed. Returns what could not be put back, as things to do by hand."""
        left = []

        def attempt(what, by_hand, action):
            try:
                action()
                say(f"  {what}: done")
            except Exception as e:
                left.append(f"{what} ({e}). By hand: {by_hand}")

        if self.first is None:
            return left
        try:
            self.device.ready(120)  # it may be restarting
        except Failed as e:
            say(f"  device: {e}")
        for peer in self.peers.values():
            peer.stop()
        # First, so that a message still waiting cannot leave over the real hub.
        if self.messages:
            def purge():
                gone = 0
                while self.messages:
                    peer, nonce, sha = self.messages[0]
                    gone += self.device.patient(f"purge {peer.lxmf} {nonce} {sha}", 60, timeout=35)["purged"]
                    self.messages.pop(0)
                say(f"  {gone} test messages found and deleted")
            attempt("test messages deleted", "delete them in Messages, or dbg purge <peer> <nonce> <sha256>", purge)
            for peer, nonce, sha in self.messages:
                say(f"  left: dbg purge {peer.lxmf} {nonce} {sha}")
        if self.hub_changed:
            def hub_off():
                self.device.patient("hub off")

                def over():
                    s = self.device.state()
                    return s["hub"]["override"] == "off" and not s["net_unsaved"]
                wait_for("end of the hub override", 60, over, 1)
            attempt("saved hub back in use", "dbg hub off, or restart the device", hub_off)
        if self.wifi_changed:  # only ever from saved off to on
            def wifi_off():
                self.device.console("wifi off")

                def off():  # "saved" is read back from flash; null = unreadable, not good enough
                    w = self.device.state()["wifi"]
                    return w["saved"] is False and w["switch"] is False
                wait_for("Wi-Fi switch saved as off", 20, off, 1)
            attempt("Wi-Fi switched off again", "wifi off", wifi_off)
        return left


SCENARIOS = {
    "lora-path": (Run.lora_path, "LoRa: announce heard and path request answered, both ways"),
    "lora-out": (Run.lora_out, "LoRa: message device -> PC with delivery proof"),
    "lora-in": (Run.lora_in, "LoRa: message PC -> device with delivery proof"),
    "lora-large": (Run.lora_large, f"LoRa: {LARGE}-byte message (Resource) each way"),
    "hub-path": (Run.hub_path, "Hub over Wi-Fi: announce and path request, both ways"),
    "hub-messages": (Run.hub_messages, "Hub over Wi-Fi: message each way with delivery proof"),
    "hub-large": (Run.hub_large, f"Hub over Wi-Fi: {LARGE}-byte message (Resource) each way"),
    "hub-queue": (Run.hub_queue, "Hub goes down, a message waits on the device, the hub returns"),
    "reboot": (Run.reboot, "Restart of the device: same address, messages both ways again"),
}


def lan_address():
    """This PC's address on the default route. Connecting a UDP socket sends nothing."""
    with socket.socket(socket.AF_INET, socket.SOCK_DGRAM) as s:
        try:
            s.connect(("192.0.2.1", 9))
            return s.getsockname()[0]
        except OSError:
            return None


def main():
    ap = argparse.ArgumentParser(description="End-to-end tests of the Bothy firmware (tools/e2e/README.md)")
    ap.add_argument("scenarios", nargs="*", metavar="scenario", help="names, or the groups lora / hub (default: all)")
    ap.add_argument("--list", action="store_true", help="list the scenarios")
    ap.add_argument("--self-test", action="store_true", help="no hardware: hub scenarios against a simulated device")
    ap.add_argument("--fake", default="", help="--self-test only: e.g. 'wifi-off wifi-stuck' (fake_device.py)")
    ap.add_argument("--device-port", default="/dev/ttyACM0")
    ap.add_argument("--rnode-port", default="/dev/ttyUSB0")
    # Decision D9 (docs/16): 868.000 MHz, 125 kHz, SF 8, CR 4/5. Low power: both radios are on the same desk.
    ap.add_argument("--frequency", type=int, default=868000000)
    ap.add_argument("--bandwidth", type=int, default=125000)
    ap.add_argument("--sf", type=int, default=8)
    ap.add_argument("--cr", type=int, default=5)
    ap.add_argument("--txpower", type=int, default=2, help="dBm, PC side only (default 2)")
    ap.add_argument("--host", help="this PC's address as the device sees it (default: found)")
    ap.add_argument("--hub-port", type=int, default=42420)
    ap.add_argument("--wifi-on", action="store_true",
                    help="if Wi-Fi is off on the device, switch it on for the hub scenarios and off again at the end")
    ap.add_argument("--down", type=int, default=20, help="hub-queue: seconds without the hub (default 20)")
    ap.add_argument("--reboot-via", choices=["lora", "hub"], default="lora")
    ap.add_argument("--keep", action="store_true", help="keep the logs also when everything passed")
    a = ap.parse_args()
    if a.list:
        for name, (_, text) in SCENARIOS.items():
            say(f"{name:14} {text}")
        return 0

    names = []
    for item in a.scenarios or (["hub", "reboot"] if a.self_test else list(SCENARIOS)):
        group = [n for n in SCENARIOS if n.startswith(item + "-")] if item in ("lora", "hub") else [item]
        if any(n not in SCENARIOS for n in group):
            ap.error(f"unknown scenario {item!r}; see --list")
        names += [n for n in group if n not in names]

    WORK.mkdir(parents=True, exist_ok=True)
    directory = Path(tempfile.mkdtemp(prefix="bothy-e2e-", dir=WORK))
    fake = None
    if a.self_test:
        a.host, a.reboot_via = "127.0.0.1", "hub"
        with socket.socket() as s:
            s.bind((a.host, 0))
            a.hub_port = s.getsockname()[1]
        fake = subprocess.Popen([sys.executable, "-I", "-B", str(HERE / "fake_device.py"), str(directory / "fake"),
                                 *a.fake.split()],
                                stdout=subprocess.PIPE, text=True, start_new_session=True,
                                env={"PATH": os.environ.get("PATH", ""), "HOME": str(directory)})
        a.device_port = fake.stdout.readline().strip()
    a.host = a.host or lan_address()

    def stop(signum, frame):
        raise KeyboardInterrupt
    for s in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):  # SIGINT too: a background job starts with it ignored
        signal.signal(s, stop)

    results, left, run, interrupted = [], [], None, False
    try:
        run = Run(a, directory)
        run.begin()
        for name in names:
            say(f"---- {name}: {SCENARIOS[name][1]}")
            t0 = time.monotonic()
            try:
                if name.startswith("hub") and not a.host:
                    raise Skipped("this PC has no network address (--host)")
                verdict, detail = "PASS", SCENARIOS[name][0](run)
            except Skipped as e:
                verdict, detail = "SKIP", str(e)
            except Failed as e:
                verdict, detail = "FAIL", str(e)
            except Exception as e:
                verdict, detail = "FAIL", f"{type(e).__name__}: {e}"
            results.append((name, verdict, time.monotonic() - t0, detail))
            say(f"{verdict} {name} {results[-1][2]:.1f} s: {detail}")
    except KeyboardInterrupt:
        interrupted = True
        say("interrupted")
    except Failed as e:
        results.append(("setup", "FAIL", 0.0, str(e)))
        say(f"FAIL setup: {e}")
    finally:
        for s in (signal.SIGINT, signal.SIGTERM, signal.SIGHUP):
            signal.signal(s, signal.SIG_IGN)
        if run:
            say("---- putting the device back (wait for it)")
            left = run.restore()
            for peer in run.peers.values():
                peer.stop()
            run.device.close()
        if fake:
            fake.kill()

    say("\n==== summary")
    for name, verdict, seconds, detail in results:
        say(f"{verdict}  {name:14} {seconds:7.1f} s  {detail}")
    for item in left:
        say(f"NOT PUT BACK: {item}")
    good = results and all(r[1] == "PASS" for r in results) and not left and not interrupted
    for secret in directory.glob("*/rns/identity"):
        secret.unlink()  # throwaway, but nobody needs it any more
    if good and not a.keep:
        shutil.rmtree(directory)
    else:
        say(f"logs: {directory}")
    return 0 if good else 1


if __name__ == "__main__":
    sys.exit(main())
