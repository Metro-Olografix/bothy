"""The text of a test message: "e2e:<nonce>:" and a filler that depends only on the nonce, cut at `length` bytes.

The same as testMessage() in src/boards/tdeckmax/app/DebugConsole.cpp, so that both ends and run.py know what every
message of a run must contain. A test message is deleted only when its nonce and SHA-256 are the expected ones.
"""
import hashlib

PREFIX = "e2e:"


def test_message(nonce, length):
    text = f"{PREFIX}{nonce}:"
    x = 2166136261
    for c in nonce.encode():
        x = (x ^ c) * 16777619 & 0xFFFFFFFF
    x = x or 1
    filler = []
    for _ in range(length - len(text)):
        x ^= x << 13 & 0xFFFFFFFF
        x ^= x >> 17
        x ^= x << 5 & 0xFFFFFFFF
        filler.append("0123456789abcdefghijklmnopqrstuv"[x >> 27])
    return text + "".join(filler)


def digest(nonce, length):
    return hashlib.sha256(test_message(nonce, length).encode()).hexdigest()
