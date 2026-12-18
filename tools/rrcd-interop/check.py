#!/usr/bin/env python3
"""Wire-level bidirectional check against the supplied rrcd checkout.

Usage: python check.py /path/to/rrcd /path/to/libbothy_rrc_wire_test.so
Normally uses rrcd's cbor2. --offline-fixtures permits the small independent
fixture codec and an empty transport module; it never simulates a live link.
"""
import argparse
import ctypes as C
import importlib.util
import logging
import sys
import types
from pathlib import Path

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("rrcd", type=Path)
parser.add_argument("library", type=Path)
parser.add_argument("--offline-fixtures", action="store_true")
args = parser.parse_args()
sys.path.insert(0, str(args.rrcd.resolve()))

# Independent test-only encoder/decoder for definite-length CBOR used by this test.
# Never loaded by firmware. Does not implement arbitrary CBOR or a Reticulum link.
def head(major, value):
    if value < 24:
        return bytes([(major << 5) | value])
    for n, a in [(1, 24), (2, 25), (4, 26), (8, 27)]:
        if value < 256**n:
            return bytes([(major << 5) | a]) + value.to_bytes(n, "big")
    raise ValueError("integer too large")


def dumps(x):
    if x is None:
        return b"\xf6"
    if isinstance(x, bool):
        return b"\xf5" if x else b"\xf4"
    if isinstance(x, int):
        return head(0, x)
    if isinstance(x, str):
        b = x.encode()
        return head(3, len(b)) + b
    if isinstance(x, bytes):
        return head(2, len(x)) + x
    if isinstance(x, (tuple, list)):
        return head(4, len(x)) + b"".join(dumps(v) for v in x)
    if isinstance(x, dict):
        return head(5, len(x)) + b"".join(dumps(k) + dumps(v) for k, v in x.items())
    raise ValueError(type(x))


def loads(raw):
    pos = 0

    def take(n):
        nonlocal pos
        b = raw[pos:pos+n]
        if len(b) != n:
            raise ValueError("truncated")
        pos += n
        return b

    def one():
        byte = take(1)[0]
        if byte in (0xf4, 0xf5, 0xf6):
            return {0xf4: False, 0xf5: True, 0xf6: None}[byte]
        major, n = divmod(byte, 32)
        if n >= 24:
            n = int.from_bytes(take({24:1,25:2,26:4,27:8}[n]), "big")
        if major == 0:
            return n
        if major in (2, 3):
            b = take(n)
            return b if major == 2 else b.decode()
        if major == 4:
            return [one() for _ in range(n)]
        if major == 5:
            return {one(): one() for _ in range(n)}
        raise ValueError(major)

    result = one()
    assert pos == len(raw)
    return result


if args.offline_fixtures:
    # Explicit, auditable adapters used only when the server dependencies are absent.
    if importlib.util.find_spec("cbor2") is None:
        sys.modules["cbor2"] = types.SimpleNamespace(dumps=dumps, loads=loads)
        print("Using test-only definite CBOR codec (cbor2 unavailable).")
    if importlib.util.find_spec("RNS") is None:
        sys.modules["RNS"] = types.ModuleType("RNS")
        print("No Reticulum transport: wire checks only.")

from rrcd import __version__
from rrcd.codec import encode, decode
from rrcd.constants import *
from rrcd.envelope import make_envelope, validate_envelope
from rrcd.messages import MessageHelper


class Meta(C.Structure):
    _fields_ = [("kind", C.c_uint64), ("ts", C.c_uint64), ("id", C.c_ubyte*8),
                ("source", C.c_ubyte*16), ("destination", C.c_ubyte*16),
                ("has_destination", C.c_ubyte)]
class Span(C.Structure):
    _fields_ = [("offset", C.c_uint16), ("length", C.c_uint16)]
class View(C.Structure):
    _fields_ = [("meta", Meta), ("room", Span), ("nick", Span), ("body", Span),
                ("text", Span), ("body_kind", C.c_ubyte)]
class Welcome(C.Structure):
    _fields_ = [("name", Span), ("version", Span), ("limits", C.c_uint32*5),
                ("present", C.c_ubyte), ("caps", C.c_ubyte)]

lib = C.CDLL(str(args.library.resolve()))
lib.rs_handheld_rrc_encode.argtypes = [C.POINTER(Meta), C.c_char_p, C.c_size_t, C.c_char_p,
    C.c_size_t, C.c_char_p, C.c_size_t, C.c_ubyte, C.c_void_p, C.c_size_t, C.POINTER(C.c_size_t)]
lib.rs_handheld_rrc_decode.argtypes = [C.c_char_p,C.c_size_t,C.POINTER(View)]
lib.rs_handheld_rrc_welcome.argtypes = [C.c_char_p,C.c_size_t,C.POINTER(Welcome)]
lib.rs_handheld_rrc_member.argtypes = [C.c_char_p,C.c_size_t,C.c_size_t,C.c_void_p,C.POINTER(C.c_size_t)]
SRC, HUB = bytes(range(16)), bytes(range(16, 32))
MID, TS = b"12345678", 1797465600000
count = 0

def check(ok, label):
    global count
    assert ok, label
    count += 1
    print("PASS", label)

def wire(kind, room=b"", body=b"", body_kind=0, nick=b"", dst=None):
    m = Meta(kind=kind, ts=TS, id=(C.c_ubyte*8).from_buffer_copy(MID),
        source=(C.c_ubyte*16).from_buffer_copy(SRC))
    if dst:
        m.destination = (C.c_ubyte*16).from_buffer_copy(dst)
        m.has_destination = 1
    b = C.create_string_buffer(431)
    size = C.c_size_t()
    assert lib.rs_handheld_rrc_encode(C.byref(m), room, len(room), nick, len(nick), body, len(body),
           body_kind, b, len(b), C.byref(size)) == 0
    return bytes(b.raw[:size.value])

def server_read(data, kind):
    env = decode(data)
    validate_envelope(env)  # real server validator
    check(env[K_T] == kind and env[K_SRC] == SRC and env[K_ID] == MID, f"server accepts {kind}")
    return env

def client_read(data, kind):
    v = View()
    check(lib.rs_handheld_rrc_decode(data, len(data), C.byref(v)) == 0 and v.meta.kind == kind,
          f"firmware accepts server {kind}")
    return v

hello = server_read(wire(T_HELLO, body=b"1.0", body_kind=3, nick=b"Bothy"), T_HELLO)
check(hello[K_NICK] == "Bothy" and hello[K_BODY][B_HELLO_CAPS] ==
      {CAP_RESOURCE_ENVELOPE:False,CAP_ACTION:True,CAP_DIRECT_NOTICE:True}, "HELLO capability negotiation")
server_read(wire(T_JOIN, b"#olografix"), T_JOIN)
server_read(wire(T_PART, b"#olografix"), T_PART)
check(server_read(wire(T_MSG, b"#olografix", "Ciao, città".encode(), 1), T_MSG)[K_BODY] == "Ciao, città", "UTF-8 message")
server_read(wire(T_ACTION, b"#olografix", b"waves", 1), T_ACTION)
server_read(wire(T_NOTICE, body=b"hello", body_kind=1, dst=HUB), T_NOTICE)
nonce = encode({0:b"1234"})
check(server_read(wire(T_PONG, body=nonce, body_kind=2), T_PONG)[K_BODY] == {0:b"1234"}, "PONG echoes CBOR")

cfg = types.SimpleNamespace(hub_name="Metro Olografix", max_nick_bytes=32,
    max_room_name_bytes=64, max_msg_body_bytes=350, max_rooms_per_session=8,
    rate_limit_msgs_per_minute=30, enable_resource_transfer=True)
hub = types.SimpleNamespace(identity=types.SimpleNamespace(hash=HUB), config=cfg,
    stats_manager=types.SimpleNamespace(inc=lambda *_:None), log=logging.getLogger("fixture"), _fmt_hash=lambda b:b.hex(), _fmt_link_id=lambda _:"fixture")
out = []
helper = MessageHelper(hub)
helper.queue_welcome(out, types.SimpleNamespace(mdu=431), peer_hash=SRC, motd=None)
packet = out[0][1]
client_read(packet, T_WELCOME)
w = Welcome()
check(lib.rs_handheld_rrc_welcome(packet,len(packet),C.byref(w)) == 0, "real rrcd WELCOME parser")
check(w.caps & 7 == 7 and list(w.limits) == [32,64,350,8,30], "limits and known capabilities; unknown proof keys ignored")
check(packet[w.name.offset:w.name.offset+w.name.length] == b"Metro Olografix", "hub name")

for kind, kw in [(T_JOINED, {"room":"#olografix","body":[SRC,HUB]}),
                 (T_PARTED, {"room":"#olografix","body":[SRC]}),
                 (T_MSG, {"room":"#olografix","body":"hello","nick":"peer"}),
                 (T_NOTICE, {"body":"hello","dst":SRC}),
                 (T_ACTION, {"room":"#olografix","body":"waves"}),
                 (T_PING, {"body":{0:b"1234"}}),
                 (T_ERROR, {"body":"denied"})]:
    p = encode(make_envelope(kind, src=HUB, **kw))
    client_read(p, kind)
    if kind in (T_JOINED,T_PARTED):
        roster = (C.c_ubyte*16)()
        n = C.c_size_t()
        check(lib.rs_handheld_rrc_member(p,len(p),0,roster,C.byref(n)) == 0 and bytes(roster) == SRC,
              "roster decoding")
    for cut in range(1,len(p)):
        assert lib.rs_handheld_rrc_decode(p[:cut],cut,C.byref(View())) != 0
    check(lib.rs_handheld_rrc_decode(p+b"\x00",len(p)+1,C.byref(View())) != 0, "reject trailing bytes")

print(f"PASS {count} wire checks (rrcd {__version__}); no real radio or RNS link opened.")
