#!/usr/bin/env python3
"""The PC side of the end-to-end tests: one private RNS instance with one interface and one LXMF peer.

Started by run.py, one process per link, because RNS allows a single instance per process and because stopping the
process is how a test takes the hub down. It uses only the config directory it is given (never ~/.reticulum), shares
no instance and does not relay for others. Commands are JSON lines on stdin; answers and events are lines
"@e2e {json}" on stdout. Messages that are not test messages ("e2e:...") and announces of other nodes are ignored.
"""
import argparse
import hashlib
import json
import os
import secrets
import sys
import threading
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))  # python -I leaves it out
import LXMF  # noqa: E402
import RNS  # noqa: E402

from payload import PREFIX, test_message  # noqa: E402

STATES = {LXMF.LXMessage.GENERATING: "generating", LXMF.LXMessage.OUTBOUND: "outbound",
          LXMF.LXMessage.SENDING: "sending", LXMF.LXMessage.SENT: "sent", LXMF.LXMessage.DELIVERED: "delivered",
          LXMF.LXMessage.REJECTED: "rejected", LXMF.LXMessage.CANCELLED: "cancelled",
          LXMF.LXMessage.FAILED: "failed"}
METHODS = {LXMF.LXMessage.OPPORTUNISTIC: "single packet", LXMF.LXMessage.DIRECT: "link"}

_out = sys.stdout
_lock = threading.Lock()


def emit(**fields):
    with _lock:
        _out.write("@e2e " + json.dumps(fields) + "\n")
        _out.flush()


def describe(content):
    return {"nonce": content[len(PREFIX):].split(b":", 1)[0].decode("ascii", "replace")[:16], "len": len(content),
            "sha256": hashlib.sha256(content).hexdigest()}


def start_rns(directory, interfaces, stamps=False):
    """A private instance in `directory`. `interfaces` is the text of the [interfaces] section."""
    os.makedirs(directory, mode=0o700, exist_ok=True)
    # Two free-looking ports of its own, although nothing listens on them with share_instance off.
    port = 20000 + secrets.randbelow(20000)
    with open(os.path.join(directory, "config"), "w") as f:
        f.write("[reticulum]\n  enable_transport = No\n  share_instance = No\n"
                f"  shared_instance_port = {port}\n  instance_control_port = {port + 1}\n"
                "  respond_to_probes = No\n  panic_on_interface_error = No\n\n"
                "[logging]\n  loglevel = 5\n\n[interfaces]\n" + interfaces)
    rns = RNS.Reticulum(configdir=directory, loglevel=5, logdest=RNS.LOG_FILE)
    # The stamp of a new destination takes 2^25 hashes. Bothy accepts announces without one unless it enforces stamps.
    RNS.Transport.STAMP_DESTINATIONS = stamps
    return rns


def load_identity(directory):
    path = os.path.join(directory, "identity")
    if os.path.isfile(path):
        return RNS.Identity.from_file(path)
    identity = RNS.Identity()
    identity.to_file(path)
    return identity


class Peer:
    def __init__(self, directory, name):
        self.router = LXMF.LXMRouter(storagepath=os.path.join(directory, "lxmf"), autopeer=False)
        self.destination = self.router.register_delivery_identity(load_identity(directory), display_name=name)
        self.router.register_delivery_callback(self.received)
        self.watched = None
        self.aspect_filter = "lxmf.delivery"       # RNS announce handler interface
        self.receive_path_responses = False
        RNS.Transport.register_announce_handler(self)

    def received_announce(self, destination_hash, announced_identity, app_data):
        if destination_hash == self.watched:
            emit(event="announce", **self.path(destination_hash))

    def received(self, message):
        content = message.content or b""
        if content.startswith(PREFIX.encode()):
            emit(event="received", source=message.source_hash.hex(), signed=bool(message.signature_validated),
                 method=METHODS.get(message.method, "other"), **describe(content))

    def path(self, dest):
        if not RNS.Transport.has_path(dest):
            return {"known": False}
        return {"known": True, "hops": RNS.Transport.hops_to(dest),
                "interface": str(RNS.Transport.next_hop_interface(dest))}

    def request_path(self, dest):
        if RNS.Transport.has_path(dest):
            RNS.Transport.expire_path(dest)
            with RNS.Transport.path_table_lock:
                RNS.Transport.path_table.pop(dest, None)
        RNS.Transport.request_path(dest)

    def send(self, dest, nonce, length):
        identity = RNS.Identity.recall(dest)
        if identity is None:
            raise ValueError("the device's identity is not known yet")
        target = RNS.Destination(identity, RNS.Destination.OUT, RNS.Destination.SINGLE, "lxmf", "delivery")
        content = test_message(nonce, length)
        small = length <= 200
        message = LXMF.LXMessage(target, self.destination, content, title="",
                                 desired_method=LXMF.LXMessage.OPPORTUNISTIC if small else LXMF.LXMessage.DIRECT)

        def done(m):
            emit(event="outcome", nonce=nonce, state=STATES.get(m.state, "other"))
        message.register_delivery_callback(done)
        message.register_failed_callback(done)
        self.router.handle_outbound(message)
        return describe(content.encode())


def lora_section(a):
    return ("  [[e2e LoRa]]\n    type = RNodeInterface\n    enabled = yes\n"
            f"    port = {a.rnode_port}\n    frequency = {a.frequency}\n    bandwidth = {a.bandwidth}\n"
            f"    txpower = {a.txpower}\n    spreadingfactor = {a.sf}\n    codingrate = {a.cr}\n")


def hub_section(a):
    return ("  [[e2e hub]]\n    type = TCPServerInterface\n    enabled = yes\n"
            f"    listen_ip = {a.listen}\n    listen_port = {a.port}\n")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--dir", required=True)
    ap.add_argument("--link", choices=["lora", "hub"], required=True)
    ap.add_argument("--stamps", action="store_true")
    ap.add_argument("--rnode-port")
    ap.add_argument("--frequency", type=int)
    ap.add_argument("--bandwidth", type=int)
    ap.add_argument("--sf", type=int)
    ap.add_argument("--cr", type=int)
    ap.add_argument("--txpower", type=int)
    ap.add_argument("--listen")
    ap.add_argument("--port", type=int)
    a = ap.parse_args()
    sys.stdout = sys.stderr  # nothing but emit() writes to the pipe

    start_rns(a.dir, lora_section(a) if a.link == "lora" else hub_section(a), a.stamps)
    interface = next((i for i in RNS.Transport.interfaces if getattr(i, "name", "").startswith("e2e ")), None)
    deadline = time.time() + 15
    while interface is not None and not interface.online and time.time() < deadline:
        time.sleep(0.2)
    if interface is None or not interface.online:
        emit(event="ready", ok=False, error=f"the {a.link} interface did not come up (see logfile in {a.dir})")
        return 1
    peer = Peer(a.dir, f"Bothy e2e {a.link}")
    emit(event="ready", ok=True, lxmf=peer.destination.hash.hex())

    for line in sys.stdin:
        answer = {"ok": True}
        try:
            request = json.loads(line)
            answer["id"] = request["id"]
            op = request["op"]
            dest = bytes.fromhex(request["dest"]) if "dest" in request else None
            if op == "watch":
                peer.watched = dest
            elif op == "announce":
                peer.router.announce(peer.destination.hash)
            elif op == "path":
                answer.update(peer.path(dest))
            elif op == "request_path":
                peer.request_path(dest)
            elif op == "send":
                answer.update(peer.send(dest, request["nonce"], request["len"]))
            elif op == "clients":
                answer["clients"] = sum(1 for i in getattr(interface, "spawned_interfaces", []) if i.online)
            elif op == "quit":
                emit(**answer)
                break
            else:
                raise ValueError("unknown op")
        except Exception as e:
            answer.update(ok=False, error=f"{type(e).__name__}: {e}")
        emit(**answer)
    RNS.exit(0)


if __name__ == "__main__":
    sys.exit(main())
