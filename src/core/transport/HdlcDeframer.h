// Bothy: the receive side of Reticulum's TCP framing (RNS TCPInterface.py, HDLC class): 0x7E, escaped bytes, 0x7E.
// A flag closes one frame and opens the next (Python keeps it as the start of the following frame), so frames that
// share a delimiter are all delivered. A frame with a broken escape is dropped whole: 0x7D is followed by 0x5E or
// 0x5D, never by a flag or anything else. Standard C++ only: tests/host/test_hdlc.cpp.
#pragma once

#include <cstddef>
#include <cstdint>

namespace handheld {

template <size_t Capacity>
class HdlcDeframer {
public:
    static constexpr uint8_t Flag = 0x7E, Escape = 0x7D, Mask = 0x20;

    // Length of the frame this byte completes, else 0. data() holds it until the next push().
    size_t push(uint8_t b) {
        if (b == Flag) {
            const size_t done = _inFrame && !_escaped ? _size : 0;
            _inFrame = true;
            _escaped = false;
            _size = 0;
            return done;
        }
        if (!_inFrame) return 0;
        if (_escaped) {
            _escaped = false;
            b ^= Mask;
            if (b != Flag && b != Escape) return drop();
        } else if (b == Escape) {
            _escaped = true;
            return 0;
        }
        if (_size == Capacity) return drop();  // oversized
        _data[_size++] = b;
        return 0;
    }
    void reset() { drop(); }
    const uint8_t* data() const { return _data; }

private:
    size_t drop() {  // ignore everything up to the next flag
        _inFrame = _escaped = false;
        _size = 0;
        return 0;
    }
    uint8_t _data[Capacity] = {};
    size_t _size = 0;
    bool _inFrame = false, _escaped = false;
};

}  // namespace handheld
