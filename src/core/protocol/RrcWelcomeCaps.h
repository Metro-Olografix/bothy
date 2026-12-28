#pragma once
// BOTHY (2026-12-28): capabilities of a hub's WELCOME that the Rust codec leaves out (it reads 0 to 3 only). The body is
// a CBOR map; key 2 holds the capabilities, a map of number to bool (rrcd constants.py B_WELCOME_CAPS). Standard C++
// only (tests/host/test_rrc_welcome_caps.cpp).
#include <cstddef>
#include <cstdint>

namespace handheld::rrc {

// Metro-Olografix/rrcd constants.py: the hub proves the room messages of a client that asks for it, and drops a second
// copy with the same id (since 0.6.1).
constexpr uint64_t CapProveMine = 65;

class WelcomeCaps {
public:
    // True only if the well-formed body says so: anything else reads as "not supported".
    static bool has(const uint8_t* body, size_t length, uint64_t capability) {
        WelcomeCaps r(body, length);
        uint64_t fields = 0;
        if (!body || !r.head(5, fields)) return false;
        for (uint64_t i = 0; i < fields; ++i) {
            uint64_t key = 0;
            if (!r.head(0, key)) return false;
            if (key != 2) {
                if (!r.skip(0)) return false;
                continue;
            }
            uint64_t caps = 0;
            if (!r.head(5, caps)) return false;
            for (uint64_t c = 0; c < caps; ++c) {
                uint64_t id = 0;
                if (!r.head(0, id)) return false;
                if (id == capability) return r._pos < r._length && r._data[r._pos] == 0xf5;
                if (!r.skip(0)) return false;
            }
            return false;
        }
        return false;
    }

private:
    WelcomeCaps(const uint8_t* data, size_t length) : _data(data), _length(length) {}

    bool any(uint8_t& major, uint64_t& value) {
        if (_pos >= _length) return false;
        const uint8_t first = _data[_pos++], low = first & 0x1f;
        major = first >> 5;
        if (low < 24) { value = low; return true; }
        if (low > 27) return false;  // indefinite lengths are not used by RRC
        const size_t bytes = size_t(1) << (low - 24);
        if (_length - _pos < bytes) return false;
        value = 0;
        for (size_t i = 0; i < bytes; ++i) value = value << 8 | _data[_pos++];
        return true;
    }
    bool head(uint8_t want, uint64_t& value) {
        uint8_t major = 0;
        return any(major, value) && major == want;
    }
    bool skip(unsigned depth) {
        uint8_t major = 0;
        uint64_t value = 0;
        if (depth > 4 || !any(major, value)) return false;
        if (major == 2 || major == 3) {
            if (value > _length - _pos) return false;
            _pos += size_t(value);
        } else if (major == 4 || major == 5) {
            if (value > _length - _pos) return false;  // every item takes a byte at least
            for (uint64_t i = 0, n = major == 5 ? value * 2 : value; i < n; ++i)
                if (!skip(depth + 1)) return false;
        } else if (major == 6) {
            return skip(depth + 1);
        }
        return true;
    }

    const uint8_t* _data;
    size_t _length, _pos = 0;
};

}  // namespace handheld::rrc
