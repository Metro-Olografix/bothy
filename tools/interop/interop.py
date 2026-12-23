#!/usr/bin/env python3
"""Bothy roadmap step A9 ("interop, host"): Python RNS/LXMF <-> Bothy Rust core, both directions.

Licensed under the Reticulum License (see ../../LICENSE). This is a test harness, not a dataset.

Runs offline: RNS gets a temporary config directory with no interfaces and no shared instance;
nothing is sent or received on a network. The only "interfaces" are in-process capture objects
used to drive Python's real IFAC code. Usage (normally through run.sh):

    python -I interop.py --rust-bin rust/target/release/bothy-interop [--verbose]

Flow: Python stage 1 (identities, announces, IFAC frames, path requests) -> Rust stage 1 (verify
those, emit Bothy announces/messages/frames/voice memo) -> Python verifies Rust output and encrypts
LXMF to Bothy, builds voice memos -> Rust stage 2 (verify those messages). Prints one table and exits
1 on any FAIL or XPASS.

Voice memos (AUD rows, owner decision D21): Codec2 700C frames in LXMF FIELD_AUDIO. Bothy's side is
src/audio/Codec2Voice.cpp on upstream Codec2 (LGPL-2.1); the reference is upstream's own c2enc / c2dec
built from the same sources by tests/audio (--c2enc / --c2dec). No LXST code on either side.
"""

import argparse
import hashlib
import json
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path

import RNS
import RNS.vendor.umsgpack as msgpack
import LXMF
from LXMF.LXMessage import LXMessage

HERE = Path(__file__).resolve().parent
REPO = HERE.parent.parent
WORK = HERE / "work"
STAMP_CACHE = WORK / "stamp-cache"

EXPECT_RNS = "1.6.1"
EXPECT_LXMF = "1.3.1"

# Fixed test keys (64 bytes = X25519 private || Ed25519 seed, the RNS private key layout).
BOTHY_PRV = hashlib.sha512(b"bothy-a9-interop/bothy").digest()
PY_PRV = hashlib.sha512(b"bothy-a9-interop/python").digest()
PY2_PRV = hashlib.sha512(b"bothy-a9-interop/python-no-ratchet").digest()
PATTERN_PRV = bytes(range(64))

PY_TS = 1795564801.5            # LXMF timestamp of every Python-built message
BOTHY_NAME = "Bothy A9"
PY_NAME = "Python A9"

# IFAC cases: (label, network_name, passphrase, ifac_size in bytes). 8 = RNodeInterface default.
IFAC_CASES = [
    ("name+passphrase", "bothy-a9-net", "Kq3vT9mZ2xW7pL4sN8rB5cY1", 8),
    ("passphrase only", None, "Kq3vT9mZ2xW7pL4sN8rB5cY1", 16),
    ("name only", "bothy-a9-net", None, 8),
]

results = []
TOOLS = {}   # "c2enc" / "c2dec": upstream Codec2 command-line tools (set in main)


def row(rid, direction, layer, check, status, detail=""):
    results.append({"id": rid, "dir": direction, "layer": layer, "check": check, "status": status, "detail": detail})


def expect(rid, direction, layer, check, ok, detail=""):
    row(rid, direction, layer, check, "PASS" if ok else "FAIL", detail)


def gap(rid, direction, layer, check, gap_present, detail=""):
    row(rid, direction, layer, check, "XFAIL" if gap_present else "XPASS", detail)


def H(b):
    return b.hex() if b is not None else None


# ---- RNS setup ---------------------------------------------------------------------------------

def start_rns(loglevel):
    configdir = tempfile.mkdtemp(prefix="bothy-a9-rns-")
    with open(os.path.join(configdir, "config"), "w") as f:
        f.write("[reticulum]\n  enable_transport = No\n  share_instance = No\n  panic_on_interface_error = No\n\n"
                "[logging]\n  loglevel = %d\n\n[interfaces]\n" % loglevel)
    # Destination stamps (2^25 work) depend only on public values of the fixed test keys: reuse them.
    stamps = Path(configdir) / "storage" / "stamps"
    stamps.mkdir(parents=True)
    if STAMP_CACHE.is_dir():
        for p in STAMP_CACHE.iterdir():
            shutil.copy(p, stamps / p.name)
    RNS.Reticulum(configdir=configdir, loglevel=loglevel)
    return configdir


def save_stamp_cache(configdir):
    STAMP_CACHE.mkdir(parents=True, exist_ok=True)
    for p in (Path(configdir) / "storage" / "stamps").iterdir():
        shutil.copy(p, STAMP_CACHE / p.name)


class CaptureInterface(RNS.Interfaces.Interface.Interface):
    """In-process interface: no I/O, records what Transport.transmit hands it."""
    DEFAULT_IFAC_SIZE = 8

    def __init__(self, name):
        super().__init__()
        self.name = name
        self.HW_MTU = 508
        self.bitrate = 3125
        self.online = True
        self.IN = True
        self.OUT = True
        self.captured = []
        self.violations = []

    def process_outgoing(self, data):
        self.captured.append(bytes(data))

    def ifac_violation(self, description=None):
        self.violations.append(description)

    def __str__(self):
        return f"CaptureInterface[{self.name}]"


def ifac_interface(label, netname, passphrase, size):
    iface = CaptureInterface(f"a9-{label}")
    # The real configuration path: key = HKDF(full_hash(name)+full_hash(pass)), Reticulum.py:1458-1470.
    RNS.Reticulum.get_instance()._add_interface(iface, ifac_size=size, ifac_netname=netname, ifac_netkey=passphrase)
    return iface


def lxmf_app_data(name, stamp_cost=None):
    """LXMRouter.get_announce_app_data (LXMF 1.3.1, LXMRouter.py:1165-1184), without a router."""
    from math import ceil
    from RNS.Stamps import quantize_cost  # same helper LXMRouter imports (LXMRouter.py:30)
    cost = None
    if stamp_cost is not None and 0 < stamp_cost < RNS.Transport.STAMP_COST_CAP:
        cost = quantize_cost(stamp_cost)
    return msgpack.packb([name.encode("utf-8") if name else None, ceil(cost) if cost else None,
                          [LXMF.SF_COMPRESSION], cost])


def announce_raw(dest, app_data):
    pkt = dest.announce(app_data=app_data, send=False)
    pkt.pack()
    return pkt


def unpack(raw):
    p = RNS.Packet(None, raw)
    assert p.unpack(), "packet does not unpack"
    return p


def validate(raw, enforced=False):
    RNS.Identity._reset_validation_caches()
    saved = RNS.Transport.STAMPS_ENFORCED
    RNS.Transport.STAMPS_ENFORCED = enforced
    try:
        return RNS.Identity.validate_announce(unpack(raw), signal_stamp=True)
    finally:
        RNS.Transport.STAMPS_ENFORCED = saved
        RNS.Identity._reset_validation_caches()


# ---- Codec2 (upstream tools) ---------------------------------------------------------------------

def c2(tool, data, suffix_in, suffix_out):
    """Run upstream c2enc / c2dec 700C on bytes; ".bit"/".raw" files (a ".c2" name would get a header, c2enc.c:103)."""
    with tempfile.TemporaryDirectory(prefix="bothy-a9-c2-") as d:
        src, dst = Path(d) / ("in" + suffix_in), Path(d) / ("out" + suffix_out)
        src.write_bytes(data)
        subprocess.run([TOOLS[tool], "700C", str(src), str(dst)], check=True, stdout=subprocess.DEVNULL,
                       stderr=subprocess.DEVNULL)
        return dst.read_bytes()


def pcm_rms(pcm):
    n = len(pcm) // 2
    if n == 0:
        return 0.0
    samples = struct.unpack("<%dh" % n, pcm[:2 * n])
    return (sum(v * v for v in samples) / n) ** 0.5


def python_speech(seconds):
    """Python's own speech-like test PCM (independent of Bothy's generator): harmonic voiced syllables with a pitch
    glide and vibrato, 8 kHz, signed 16-bit little endian."""
    rate, out = 8000, []
    t, phase = 0, 0.0
    total = int(seconds * rate)
    while len(out) < total:
        syllable = int(0.32 * rate)
        f0 = 110.0 + 60.0 * ((len(out) // syllable) % 3)
        for i in range(syllable):
            env = min(1.0, i / 160.0, (syllable - i) / 320.0)
            f = f0 * (1.0 + 0.15 * i / syllable) * (1.0 + 0.01 * math.sin(2 * math.pi * 5 * t / rate))
            phase += 2 * math.pi * f / rate
            # Harmonics with a falling spectrum and two formant-like bumps.
            v = sum((1.0 / h) * (1.6 if 4 <= h <= 6 or 14 <= h <= 16 else 1.0) * math.sin(h * phase) for h in range(1, 20))
            out.append(int(max(-32768, min(32767, 5000.0 * env * v))))
            t += 1
        out.extend([0] * int(0.08 * rate))
        t += int(0.08 * rate)
    return struct.pack("<%dh" % total, *out[:total])


# ---- Python stage 1 ------------------------------------------------------------------------------

def python_stage1(storage):
    out = {"bothy_private_key": BOTHY_PRV.hex()}

    ids = []
    for label, prv in [("bothy", BOTHY_PRV), ("python", PY_PRV), ("python-2", PY2_PRV), ("bytes 00..3f", PATTERN_PRV)]:
        ident = RNS.Identity.from_bytes(prv)
        ids.append({"label": label, "private_key": prv.hex(), "public_key": ident.get_public_key().hex(),
                    "identity_hash": ident.hash.hex(),
                    "lxmf_delivery_hash": RNS.Destination.hash(ident, "lxmf", "delivery").hex()})
    out["identities"] = ids

    py_ident = RNS.Identity.from_bytes(PY_PRV)
    py_dest = RNS.Destination(py_ident, RNS.Destination.IN, RNS.Destination.SINGLE, "lxmf", "delivery")
    py_dest.enable_ratchets(os.path.join(storage, "py_delivery.ratchets"))
    out["python_public_key"] = py_ident.get_public_key().hex()
    out["python_lxmf_dest"] = py_dest.hash.hex()

    app = lxmf_app_data(PY_NAME)
    announces = []

    # ANN-1: what LXMF on RNS 1.6.1 sends by default: network stamp extension + ratchet.
    pkt = announce_raw(py_dest, app)
    ratchet = pkt.data[64 + 10 + 10:64 + 10 + 10 + 32]
    stamped = pkt.data[-RNS.Identity.EXTPAYLOADLENGTH] == RNS.Identity.EXTPAYLOADMARKER
    row("ANN-0", "Py", "python", "RNS 1.6.1 defaults: STAMPS_ENABLED / STAMPS_ENFORCED / STAMP_DESTINATIONS / STAMP_PRS",
        "INFO", f"{RNS.Transport.STAMPS_ENABLED} / {RNS.Transport.STAMPS_ENFORCED} / "
                f"{RNS.Transport.STAMP_DESTINATIONS} / {RNS.Transport.STAMP_PRS}; Python announce carries a stamp "
                f"extension: {stamped} (value {py_dest.stamp_value})")
    announces.append({"id": "ANN-1", "label": "Python 1.6.1 default announce (stamp + ratchet + LXMF name)",
                      "raw": pkt.raw.hex(), "expect_valid": True, "identity_hash": py_ident.hash.hex(),
                      "public_key": py_ident.get_public_key().hex(), "ratchet": ratchet.hex(),
                      "app_data_unstamped": app.hex(), "stamped": stamped})
    # ANN-3: same announce, one signature byte flipped (data offset 19 + 106 = signature start).
    bad = bytearray(pkt.raw)
    bad[19 + 106 + 5] ^= 0x01
    announces.append({"id": "ANN-3", "label": "Python announce with a corrupted signature", "raw": bytes(bad).hex(),
                      "expect_valid": False})

    # ANN-2: unstamped, unratcheted announce (what a pre-1.6 node sends).
    py2_ident = RNS.Identity.from_bytes(PY2_PRV)
    py2_dest = RNS.Destination(py2_ident, RNS.Destination.IN, RNS.Destination.SINGLE, "lxmf", "delivery")
    RNS.Transport.STAMP_DESTINATIONS = False
    try:
        app2 = lxmf_app_data("Python legacy")
        pkt2 = announce_raw(py2_dest, app2)
    finally:
        RNS.Transport.STAMP_DESTINATIONS = True
    announces.append({"id": "ANN-2", "label": "Python announce without stamp or ratchet", "raw": pkt2.raw.hex(),
                      "expect_valid": True, "identity_hash": py2_ident.hash.hex(),
                      "public_key": py2_ident.get_public_key().hex(), "ratchet": None,
                      "app_data_unstamped": app2.hex(), "stamped": False})
    out["announces"] = announces

    costs = []
    for label, cost in [("no stamp cost", None), ("stamp cost 8", 8), ("stamp cost 12.5", 12.5)]:
        data = lxmf_app_data(PY_NAME, cost)
        py_cost = LXMF.stamp_cost_from_app_data(data)
        costs.append({"label": label, "app_data": data.hex(), "known": 1,
                      "cost_fp": 0 if py_cost is None else round(py_cost * 256)})
    out["delivery_costs"] = costs

    ifac = []
    for label, name, passphrase, size in IFAC_CASES:
        iface = ifac_interface(label, name, passphrase, size)
        RNS.Transport.transmit(iface, pkt.raw)
        ifac.append({"label": label, "network_name": name, "passphrase": passphrase, "size": size,
                     "key": iface.ifac_key.hex(), "plain": pkt.raw.hex(), "masked": iface.captured[-1].hex()})
    out["ifac"] = ifac

    # Path requests for Bothy's lxmf.delivery destination, captured at Transport.outbound.
    bothy_dest = bytes.fromhex(ids[0]["lxmf_delivery_hash"])
    captured = []
    real_outbound = RNS.Transport.outbound
    RNS.Transport.outbound = staticmethod(lambda packet: captured.append(packet.raw) or True)
    try:
        tag1 = bytes([0x51]) * 16
        RNS.Transport.STAMP_PRS = False
        RNS.Transport.request_path(bothy_dest, tag=tag1)
        RNS.Transport.STAMP_PRS = True
        tag2 = bytes([0x52]) * 16
        tag2, ext = RNS.Transport.stamp_path_request(bothy_dest, tag=tag2, return_payload=True)
        RNS.Transport.request_path(bothy_dest, tag=tag2, ext_payload=ext)
    finally:
        RNS.Transport.outbound = real_outbound
        RNS.Transport.STAMP_PRS = True
    out["path_requests"] = [
        {"label": "Python unstamped path request (1.6 format: dest|transport id|tag)", "raw": captured[0].hex(), "tag": tag1.hex(),
         "stamped": False},
        {"label": "Python stamped path request (1.6.1 default)", "raw": captured[1].hex(), "tag": tag2.hex(),
         "stamped": True},
    ]
    return out, py_dest


def announce_parts(raw):
    """HEADER_1 announce -> (part that is signed after the destination hash, app_data), Identity.py:817-837."""
    data, ratchet = raw[19:], 32 if raw[0] & 0x20 else 0
    head = 64 + 10 + 10 + ratchet
    return data[:head], data[head + 64:]


def signed_announce(raw, prv, head, app):
    """The announce `raw` with other contents, correctly signed by `prv` for its own lxmf.delivery destination."""
    ident = RNS.Identity.from_bytes(prv)
    dest = RNS.Destination.hash(ident, "lxmf", "delivery")
    head = ident.get_public_key() + head[64:]
    return raw[:2] + dest + raw[18:19] + head + ident.sign(dest + head + app) + app


def verify_stamp_enforcement(anns, bothy_dest):
    """D44: what a node with STAMPS_ENFORCED = True does with Bothy's announces, and with altered ones."""
    renamed = bytes.fromhex(anns["ANN-13"]["raw"])
    res = validate(renamed, enforced=True)
    name = LXMF.display_name_from_app_data(RNS.Identity.recall_app_data(bothy_dest))
    expect("ANN-13", "Rust->Py", "C ABI", f"{anns['ANN-13']['label']}: accepted with STAMPS_ENFORCED = True",
           res is True and name == anns["ANN-13"]["name"] and renamed[18] == RNS.Packet.PATH_RESPONSE,
           f"validate_announce -> {res!r}; display name {name!r}")

    good = bytes.fromhex(anns["ANN-5"]["raw"])
    head, app = announce_parts(good)
    expect("ANN-11", "Py", "python", "control: Bothy's stamped announce signed again by Python, unchanged: accepted when enforced",
           validate(signed_announce(good, BOTHY_PRV, head, app), enforced=True) is True)
    broken = bytearray(good)
    broken[-10] ^= 0x01                 # inside the 14 stamp bytes; the stamp is checked before the signature
    res = validate(bytes(broken), enforced=True)
    expect("ANN-11", "Rust->Py", "C ABI", "Bothy's announce with one stamp bit flipped: rejected", res == "invalid_stamp",
           f"validate_announce -> {res!r}")
    broken = bytearray(good)
    broken[-20] ^= 0x01                 # app_data before the extension: the stamp stays valid, the signature does not
    res = validate(bytes(broken), enforced=True)
    expect("ANN-11", "Rust->Py", "C ABI", "Bothy's announce with one app_data bit flipped, stamp intact: rejected (signature)",
           res is False, f"validate_announce -> {res!r}")
    bad_app = bytearray(app)
    bad_app[-10] ^= 0x01
    resigned = signed_announce(good, BOTHY_PRV, head, bytes(bad_app))
    res = validate(resigned, enforced=True)
    expect("ANN-11", "Rust->Py", "C ABI", "altered stamp, signed again with Bothy's key: rejected (stamp value)", res == "invalid_stamp",
           f"validate_announce -> {res!r}")
    res = validate(signed_announce(good, PY2_PRV, head, app), enforced=True)
    expect("ANN-11", "Rust->Py", "C ABI", "Bothy's stamp in another identity's announce: rejected (stamp material)",
           res == "invalid_stamp", f"validate_announce -> {res!r}")

    # The whole inbound path of a node that enforces stamps, in the order it hears a new Bothy: unstamped, then stamped.
    iface = CaptureInterface("a9-enforcing")
    RNS.Reticulum.get_instance()._add_interface(iface)
    RNS.Identity._reset_validation_caches()
    RNS.Transport.path_table.pop(bothy_dest, None)
    RNS.Transport.STAMPS_ENFORCED = True
    try:
        for label, raw, learned in [("before the stamp exists: ignored", bytes.fromhex(anns["ANN-9"]["raw"]), False),
                                    ("altered stamp: ignored", resigned, False),
                                    ("stamped: path learned", good, True)]:
            filtered = iface.afrxc
            RNS.Transport.inbound(raw, iface)
            deadline = time.time() + (5 if learned else 1)
            while not RNS.Transport.has_path(bothy_dest) and time.time() < deadline:
                time.sleep(0.05)
            path = RNS.Transport.has_path(bothy_dest)
            expect("ANN-12", "Rust->Py", "C ABI", f"Bothy announce through Transport.inbound with STAMPS_ENFORCED = True, {label}",
                   path == learned and iface.afrxc - filtered == (0 if learned else 1),
                   f"has_path={path}, filtered by the interface: {iface.afrxc - filtered}")
    finally:
        RNS.Transport.STAMPS_ENFORCED = False
        RNS.Identity._reset_validation_caches()


# ---- Python verifies Rust output, then encrypts LXMF to Bothy -------------------------------------

def python_verify_rust(emit, py_dest, ifaces_by_label):
    bothy_dest = bytes.fromhex(emit["bothy_lxmf_dest"])
    bothy_app = bytes.fromhex(emit["bothy_app_data"])

    expect("ID-2", "Rust->Py", "C ABI", "Bothy's identity/destination hashes as Python computes them",
           RNS.Destination.hash(RNS.Identity.from_bytes(BOTHY_PRV), "lxmf", "delivery").hex() == emit["bothy_lxmf_dest"]
           and RNS.Identity.from_bytes(BOTHY_PRV).hash.hex() == emit["bothy_identity_hash"],
           f"dest {emit['bothy_lxmf_dest']}")

    anns = {a["id"]: a for a in emit["announces"]}
    for aid in ["ANN-9", "ANN-4", "ANN-5"]:
        a = anns[aid]
        raw = bytes.fromhex(a["raw"])
        res = validate(raw)
        app = RNS.Identity.recall_app_data(bothy_dest)
        name = LXMF.display_name_from_app_data(app)
        ok = res is True and app == bothy_app and name == BOTHY_NAME
        detail = f"validate_announce -> {res!r}; app_data == Bothy's: {app == bothy_app}; display name {name!r}"
        if a["ratchet"]:
            known = RNS.Identity.get_ratchet(bothy_dest)
            ok = ok and known is not None and known.hex() == a["ratchet"]
            detail += f"; ratchet remembered: {known.hex() == a['ratchet'] if known else False}"
        if a["stamped"]:
            value = RNS.Identity.recall_stamp_value(bothy_dest)
            ok = ok and value is not None and value >= RNS.Transport.DESTINATION_COST
            detail += f"; stamp value {value} (required {RNS.Transport.DESTINATION_COST})"
        expect(aid, "Rust->Py", a["layer"], f"{a['label']}: accepted by RNS 1.6.1 (defaults)", ok, detail)

        enforced = validate(raw, enforced=True)
        check = f"{a['label']}: accepted with STAMPS_ENFORCED = True (the announced RNS 1.6.2 default)"
        if a["stamped"]:
            expect("ANN-6", "Rust->Py", a["layer"], check, enforced is True, f"validate_announce -> {enforced!r}")
        else:
            # Documented fallback: without a held destination stamp the announce goes out unstamped.
            expect(aid, "Rust->Py", a["layer"], f"{a['label']}: dropped with STAMPS_ENFORCED = True (expected fallback)",
                   enforced == "no_stamp", f"validate_announce -> {enforced!r}")

    # LXMF Bothy -> Python.
    msgs = {m["id"]: m for m in emit["messages"]}
    current_ratchet_id = RNS.Identity._get_ratchet_id(RNS.Identity._ratchet_public_bytes(py_dest.ratchets[0]))
    for mid, m in msgs.items():
        p = unpack(bytes.fromhex(m["raw"]))
        plaintext = py_dest.decrypt(p.data)
        ratchet_id = py_dest.latest_ratchet_id
        if plaintext is None:
            expect(mid, "Rust->Py", m["layer"], f"{m['label']}: Python decrypts", False, "decrypt -> None")
            continue
        lxm = LXMessage.unpack_from_bytes(py_dest.hash + plaintext)
        fields_ok = True
        if m["fields"]:
            f = lxm.fields
            fields_ok = (f.get(LXMF.FIELD_RENDERER) == LXMF.RENDERER_MARKDOWN
                         and f.get(LXMF.FIELD_REPLY_TO, b"").hex() == m["fields"]["48"])
        else:
            fields_ok = lxm.fields == {}
        ok = (p.destination_hash == py_dest.hash and lxm.signature_validated
              and lxm.hash.hex() == m["message_id"] and lxm.source_hash.hex() == m["source_hash"]
              and lxm.title_as_string() == m["title"] and lxm.content_as_string() == m["content"]
              and lxm.timestamp == m["timestamp"] and fields_ok)
        expect(mid, "Rust->Py", m["layer"], f"{m['label']}: decrypt, signature, message id, title, content, timestamp, fields",
               ok, f"signature_validated={lxm.signature_validated} id_ok={lxm.hash.hex() == m['message_id']} "
                   f"ts={lxm.timestamp} fields={sorted(lxm.fields)}")
        used = ratchet_id is not None
        expect(mid, "Rust->Py", m["layer"],
               f"{m['label']}: {'encrypted to the ratchet Python announced' if m['expect_ratchet'] else 'encrypted to the base identity key'}",
               used == m["expect_ratchet"] and (not used or ratchet_id == current_ratchet_id),
               f"latest_ratchet_id={H(ratchet_id)} current={current_ratchet_id.hex()}")

    # A Python destination that enforces ratchets (LXMRouter enforce_ratchets=True).
    py_dest.enforce_ratchets()
    try:
        base = py_dest.decrypt(unpack(bytes.fromhex(msgs["LXMF-4"]["raw"])).data)
        rat = py_dest.decrypt(unpack(bytes.fromhex(msgs["LXMF-5"]["raw"])).data)
    finally:
        py_dest._Destination__enforce_ratchets = False
    expect("LXMF-7", "Rust->Py", "C ABI", "Python dest with enforce_ratchets: accepts Bothy's ratcheted message, drops the base-key one",
           rat is not None and base is None, f"ratcheted -> {'ok' if rat else 'None'}; base key -> {'ok' if base else 'None'}")

    # IFAC at the firmware boundary: the C ABI functions, and whether the pump calls them yet.
    header = (REPO / "protocol" / "include" / "ratspeak_protocol.h").read_text()
    abi_ifac = sorted(set(re.findall(r"\b(rs_handheld_\w*ifac\w*)\s*\(", header, re.IGNORECASE)))
    expect("IFAC-0", "Rust", "C ABI", "C ABI declares IFAC configure / size / mask / unmask",
           {"rs_handheld_rns_ifac_configure", "rs_handheld_rns_ifac_size", "rs_handheld_rns_ifac_mask",
            "rs_handheld_rns_ifac_unmask"} <= set(abi_ifac), f"{abi_ifac}")
    pump_src = "".join(p.read_text(errors="ignore") for p in (REPO / "src" / "core" / "protocol").glob("*.cpp"))
    row("IFAC-8", "Rust", "firmware", "firmware pump calls the IFAC ABI (wired outside protocol/)", "INFO",
        "wired" if "rs_handheld_rns_ifac_" in pump_src else "not yet: src/core/protocol never calls rs_handheld_rns_ifac_*")

    # IFAC: Rust-masked frames through Python's real IFAC code.
    for f in emit["ifac"]:
        iface = ifaces_by_label[f["label"]]
        expect("IFAC-1", "both", "lite", f"IFAC key '{f['label']}' (Rust vs Python Reticulum._add_interface)",
               iface.ifac_key.hex() == f["key"])
        masked = bytes.fromhex(f["masked"])
        ok, plain = RNS.Transport.handle_ifac(masked, iface)
        expect("IFAC-3", "Rust->Py", "C ABI", f"'{f['label']}' size {f['size']}: Rust-masked frame passes Transport.handle_ifac",
               ok and plain is not None and plain.hex() == f["plain"])
        RNS.Transport.transmit(iface, bytes.fromhex(f["plain"]))
        expect("IFAC-5", "both", "C ABI", f"'{f['label']}': Rust and Python produce identical masked bytes",
               iface.captured[-1].hex() == f["masked"])
    other = ifaces_by_label["name only"]
    ok, _ = RNS.Transport.handle_ifac(bytes.fromhex(emit["ifac"][0]["masked"]), other)
    expect("IFAC-4", "Rust->Py", "C ABI", "Rust frame for 'name+passphrase' rejected by a 'name only' interface", not ok,
           f"violations={other.violations[-1:] if other.violations else []}")

    # Path requests from Bothy, judged with Python's own parser and stamp check (Transport.py:2172-2230).
    for p in emit["path_requests"]:
        pkt = unpack(bytes.fromhex(p["raw"]))
        pr = RNS.Transport.parse_path_request(pkt.data)
        length_ok = len(pkt.data) in (RNS.Transport.PR_STAMPED_LENGTH, RNS.Transport.PR_LENGTH, RNS.Transport.PR_LEGACY_LENGTH)
        fmt_ok = (pkt.destination_hash == RNS.Transport.pr_destination_hash and pkt.packet_type == RNS.Packet.DATA
                  and pr is not None and pr[0] == py_dest.hash and pr[1].hex() == p["transport_id"] and pr[2].hex() == p["tag"]
                  and length_ok)
        stamp_ok = False
        if pr and pr[3] is not None and pr[3][0] == RNS.Identity.EXTPAYLOADMARKER:
            stamp_ok = RNS.Transport.validate_pr_stamp(pr[3][RNS.Transport.PR_EXT_HEADERLENGTH:], pr[0], pr[2])
        expect(p["id"], "Rust->Py", p["layer"], f"{p['label']}: format accepted by RNS 1.6.1 (length {len(pkt.data)})", fmt_ok,
               f"dest/tid/tag parsed: {pr is not None}; stamp valid: {stamp_ok}")
        if p["stamped"]:
            expect("PR-4", "Rust->Py", p["layer"], f"{p['label']}: valid PR stamp, survives STAMPS_ENFORCED = True",
                   stamp_ok, "Transport.validate_pr_stamp at PR_COST 15.8")
        else:
            expect(p["id"], "Rust->Py", p["layer"], f"{p['label']}: no stamp, dropped with STAMPS_ENFORCED = True (expected)",
                   not stamp_ok, "Transport.py:2229-2230 drops unstamped path requests when enforced")

    # IFAC end to end: Bothy's announce, masked by Rust, through Python's full inbound path.
    iface = ifaces_by_label["name+passphrase"]
    RNS.Transport.inbound(bytes.fromhex(emit["ifac"][0]["masked"]), iface)
    deadline = time.time() + 5          # announce processing finishes on Transport's own thread
    while not RNS.Transport.has_path(bothy_dest) and time.time() < deadline:
        time.sleep(0.05)
    expect("IFAC-6", "Rust->Py", "C ABI", "Rust-masked Bothy announce through Transport.inbound on an IFAC interface: path learned",
           RNS.Transport.has_path(bothy_dest), f"hops={RNS.Transport.hops_to(bothy_dest)}")

    verify_stamp_enforcement(anns, bothy_dest)

    # Voice memo Bothy -> Python: LXMF 1.3.1's own unpacker, then upstream Codec2 on the frames.
    for a in emit["audio"]:
        raw, audio = bytes.fromhex(a["raw"]), bytes.fromhex(a["audio"])
        lxm = LXMessage.unpack_from_bytes(raw)
        field = lxm.fields.get(LXMF.FIELD_AUDIO)
        field_ok = (isinstance(field, (list, tuple)) and len(field) == 2 and field[0] == LXMF.AM_CODEC2_700C
                    and bytes(field[1]) == audio)
        ok = (lxm.signature_validated and lxm.hash.hex() == a["message_id"] and lxm.source_hash.hex() == a["source_hash"]
              and lxm.destination_hash == py_dest.hash and lxm.title_as_string() == a["title"]
              and lxm.content_as_string() == a["content"] and lxm.timestamp == a["timestamp"] and field_ok
              and a["mode"] == LXMF.AM_CODEC2_700C)
        expect(a["id"], "Rust->Py", a["layer"],
               f"{a['label']}: LXMF 1.3.1 unpacks; signature, id, title, content; FIELD_AUDIO = [AM_CODEC2_700C, exact frames]",
               ok, f"signature_validated={lxm.signature_validated} fields={sorted(lxm.fields)} "
                   f"mode={field[0] if field_ok else field!r} audio bytes={len(field[1]) if field_ok else None}")
        pcm_in = Path(a["pcm_in"]).read_bytes()
        ref = c2("c2enc", pcm_in, ".raw", ".bit")
        expect("AUD-3", "Rust->Py", "codec", "Bothy's Codec2 700C frames == upstream c2enc on the same PCM (bit-exact)",
               ref == audio, f"{len(audio)} bytes; first difference at "
                             f"{next((i for i, (x, y) in enumerate(zip(ref, audio)) if x != y), None)}")
        pcm = c2("c2dec", audio, ".bit", ".raw")
        own = Path(a["pcm_dec"]).read_bytes()
        expect("AUD-4", "Rust->Py", "codec",
               "upstream c2dec decodes Bothy's frames: 15 s, not silent, == Bothy's own decoder output (bit-exact)",
               len(pcm) == len(audio) // 4 * 320 * 2 and pcm_rms(pcm) > 300 and pcm == own,
               f"{len(pcm) // 2} samples, RMS {pcm_rms(pcm):.0f} (input RMS {pcm_rms(pcm_in):.0f}); equal to Bothy's: {pcm == own}")


class LxmfBuilder:
    """Python LXMF sender to Bothy, through LXMessage.pack() and the router's own packet framing."""

    def __init__(self, emit, py_dest):
        self.emit, self.py_dest = emit, py_dest
        self.bothy_dest_hash = bytes.fromhex(emit["bothy_lxmf_dest"])
        self.messages = []

    def build(self, mid, label, title, content, fields=None, expect_ratchet=False, after_ratchet=False):
        bothy_ident = RNS.Identity.recall(self.bothy_dest_hash)
        dest = RNS.Destination(bothy_ident, RNS.Destination.OUT, RNS.Destination.SINGLE, "lxmf", "delivery")
        lxm = LXMessage(dest, self.py_dest, content, title, fields or {}, desired_method=LXMessage.OPPORTUNISTIC)
        lxm.timestamp = PY_TS
        lxm.pack()
        pkt = lxm._LXMessage__as_packet()   # LXMessage.py:656-664, what LXMRouter sends
        pkt.pack()                          # Destination.encrypt picks Bothy's ratchet when known
        self.messages.append({"id": mid, "label": label, "raw": pkt.raw.hex(), "message_id": lxm.hash.hex(),
                              "source_hash": self.py_dest.hash.hex(), "title": title, "content": content,
                              "timestamp": PY_TS, "is_reaction": 1 if fields and LXMF.FIELD_REACTION in fields else 0,
                              "expect_ratchet": expect_ratchet, "after_ratchet_announce": after_ratchet})
        return pkt.raw


def python_stage2a(emit, py_dest):
    """Before Python has seen any ratcheted Bothy announce: learn Bothy from its plain announce and
    send with the base identity key (Bothy's ring already holds a ratchet at that point)."""
    b = LxmfBuilder(emit, py_dest)
    anns = {a["id"]: a for a in emit["announces"]}
    assert validate(bytes.fromhex(anns["ANN-4"]["raw"])) is True
    known = RNS.Identity.get_ratchet(b.bothy_dest_hash)
    expect("LXMF-0", "Py", "python", "Python holds no Bothy ratchet before building the base-key message", known is None,
           f"known ratchet: {H(known)}")
    b.build("LXMF-1", "Python -> Bothy, base key", "A9 py base", "Hello Bothy from Python (base key)", after_ratchet=True)
    return b


def python_stage2b(b):
    """After python_verify_rust validated Bothy's ratcheted announce: RNS encrypts to the ratchet."""
    known = RNS.Identity.get_ratchet(b.bothy_dest_hash)
    expect("LXMF-0", "Py", "python", "Python holds Bothy's announced ratchet after the ratcheted announce",
           known is not None and known.hex() == b.emit["bothy_ratchet"], f"known ratchet: {H(known)}")
    raw = b.build("LXMF-2", "Python -> Bothy, to Bothy's ratchet", "A9 py ratchet", "Hello Bothy from Python (ratchet)",
                  expect_ratchet=True)
    b.build("LXMF-3", "Python -> Bothy with FIELD_RENDERER", "A9 py fields", "*markdown*",
            fields={LXMF.FIELD_RENDERER: LXMF.RENDERER_MARKDOWN}, expect_ratchet=True)
    b.build("LXMF-3", "Python -> Bothy reaction (FIELD_REACTION)", "", "",
            fields={LXMF.FIELD_REACTION: {LXMF.REACTION_TO: bytes(32), LXMF.REACTION_CONTENT: "+1".encode()}},
            expect_ratchet=True)
    bad = bytearray(raw)
    bad[-20] ^= 0x01
    b.messages.append({"id": "LXMF-8", "label": "Python -> Bothy with one ciphertext bit flipped", "raw": bytes(bad).hex(),
                       "tamper": True})
    return b.messages


def python_audio_messages(emit, py_dest):
    """Python LXMF 1.3.1 voice memos to Bothy (Link/Resource packing, lxm.packed), frames from upstream c2enc."""
    bothy_dest_hash = bytes.fromhex(emit["bothy_lxmf_dest"])
    dest = RNS.Destination(RNS.Identity.recall(bothy_dest_hash), RNS.Destination.OUT, RNS.Destination.SINGLE,
                           "lxmf", "delivery")
    pcm = python_speech(6.0)
    frames = c2("c2enc", pcm, ".raw", ".bit")
    ref = WORK / "aud-py-dec.raw"
    ref.write_bytes(c2("c2dec", frames, ".bit", ".raw"))
    row("AUD-0", "Py", "codec", "Python test PCM through upstream c2enc / c2dec", "INFO",
        f"{len(pcm) // 2} samples RMS {pcm_rms(pcm):.0f} -> {len(frames)} bytes -> RMS {pcm_rms(ref.read_bytes()):.0f}")

    def build(mid, label, title, content, mode, audio):
        lxm = LXMessage(dest, py_dest, content, title, {LXMF.FIELD_AUDIO: [mode, audio]},
                        desired_method=LXMessage.DIRECT)
        lxm.timestamp = PY_TS
        lxm.pack()
        return {"id": mid, "label": label, "raw": lxm.packed.hex(), "message_id": lxm.hash.hex(), "title": title,
                "content": content, "timestamp": PY_TS, "mode": mode, "audio": audio.hex(), "pcm_ref": str(ref)}

    memo = build("AUD-5", "Python voice memo (LXMessage FIELD_AUDIO, AM_CODEC2_700C, 6 s)", "A9 py voice",
                 "Voice memo from Python", LXMF.AM_CODEC2_700C, frames)
    raw = bytearray(bytes.fromhex(memo["raw"]))
    at = raw.find(frames)
    raw[at + 10] ^= 0x01
    tampered = {"id": "AUD-6", "label": "Python voice memo with one audio bit flipped", "raw": bytes(raw).hex(),
                "tamper": True}
    opus = build("AUD-7", "Python audio message in AM_OPUS_OGG (not a memo codec)", "A9 py opus", "Opus clip",
                 LXMF.AM_OPUS_OGG, b"OggS" + bytes(60))
    return [memo, tampered, opus]


# ---- Orchestration --------------------------------------------------------------------------------

def run_rust(rust_bin, stage, payload):
    WORK.mkdir(parents=True, exist_ok=True)
    inp, outp = WORK / f"{stage}-in.json", WORK / f"{stage}-out.json"
    inp.write_text(json.dumps(payload, indent=1))
    subprocess.run([str(rust_bin), stage, str(inp), str(outp)], check=True)
    out = json.loads(outp.read_text())
    results.extend(out["results"])
    return out


def print_table(verbose):
    order = {"ID": 0, "POL": 0, "ANN": 1, "STAMP": 2, "LXMF": 3, "RAT": 4, "IFAC": 5, "PR": 6, "AUD": 7}
    rows = sorted(enumerate(results), key=lambda e: (order.get(e[1]["id"].split("-")[0], 9), e[1]["id"], e[0]))
    print()
    print(f"{'ID':8} {'Direction':9} {'Layer':7} {'Status':6} Check")
    print("-" * 110)
    for _, r in rows:
        print(f"{r['id']:8} {r['dir']:9} {r['layer']:7} {r['status']:6} {r['check']}")
        if verbose or r["status"] in ("FAIL", "XPASS", "INFO", "XFAIL"):
            if r["detail"]:
                print(f"{'':33}-> {r['detail']}")
    counts = {}
    for r in results:
        counts[r["status"]] = counts.get(r["status"], 0) + 1
    print("-" * 110)
    print("  ".join(f"{k}: {counts[k]}" for k in ("PASS", "FAIL", "XFAIL", "XPASS", "INFO") if k in counts))
    (WORK / "results.json").write_text(json.dumps([r for _, r in rows], indent=1))
    return counts.get("FAIL", 0) == 0 and counts.get("XPASS", 0) == 0


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--rust-bin", required=True)
    ap.add_argument("--verbose", action="store_true")
    ap.add_argument("--c2enc", required=True, help="upstream Codec2 c2enc (built by tests/audio)")
    ap.add_argument("--c2dec", required=True, help="upstream Codec2 c2dec (built by tests/audio)")
    args = ap.parse_args()
    TOOLS.update(c2enc=args.c2enc, c2dec=args.c2dec)

    if RNS.__version__ != EXPECT_RNS or LXMF.__version__ != EXPECT_LXMF:
        print(f"ERROR: pinned RNS {EXPECT_RNS} / LXMF {EXPECT_LXMF}, found {RNS.__version__} / {LXMF.__version__}", file=sys.stderr)
        return 2
    print(f"Python RNS {RNS.__version__}, LXMF {LXMF.__version__}; Rust core: {args.rust_bin}")

    configdir = start_rns(RNS.LOG_DEBUG if args.verbose else RNS.LOG_CRITICAL)
    try:
        storage = os.path.join(configdir, "storage")
        py1, py_dest = python_stage1(storage)
        WORK.mkdir(parents=True, exist_ok=True)
        py1["work_dir"] = str(WORK)
        save_stamp_cache(configdir)
        ifaces = {i.name[3:]: i for i in RNS.Transport.interfaces if isinstance(i, CaptureInterface)}

        r1 = run_rust(args.rust_bin, "stage1", py1)
        emit = r1["emit"]
        (WORK / "rust-emit.json").write_text(json.dumps(emit, indent=1))
        builder = python_stage2a(emit, py_dest)
        python_verify_rust(emit, py_dest, ifaces)
        msgs = python_stage2b(builder)
        audio = python_audio_messages(emit, py_dest)
        run_rust(args.rust_bin, "stage2", {"bothy_private_key": BOTHY_PRV.hex(), "python_public_key": py1["python_public_key"],
                                           "bothy_ratchet": emit["bothy_ratchet"], "messages": msgs,
                                           "audio_messages": audio})
    except Exception as e:  # report what ran, then fail
        import traceback
        traceback.print_exc()
        row("HARNESS", "-", "-", f"harness aborted: {e!r}", "FAIL")
    ok = print_table(args.verbose)
    shutil.rmtree(configdir, ignore_errors=True)
    return 0 if ok else 1


if __name__ == "__main__":
    status = main()
    sys.stdout.flush()
    sys.stderr.flush()
    # Skip Reticulum's exit handlers (they would persist into the deleted temp config dir).
    os._exit(status)
