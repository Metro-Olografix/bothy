// Bothy: reassembly of RNode split packets (a Reticulum packet of more than 254 bytes goes out as two LoRa frames
// with the same sequence nibble, back to back). RNode_Firmware.ino receive_callback(), plus one check: the sender
// fills the first frame, so a shorter one without a partner is an orphaned second half and must not open a packet.
// Standard C++ only: tests/host/test_lora_interface.cpp.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace handheld {

class SplitReassembly {
public:
    static constexpr size_t FragmentMax = 254;             // 255-byte LoRa frame less the RNode header byte
    static constexpr size_t PacketMax = 2 * FragmentMax;
    enum class Result : uint8_t {
        First,     // first half stored
        Complete,  // data()/size() hold the packet until the next push()
        Orphan,    // second half whose first half was not received: dropped
    };

    Result push(uint8_t seq, const uint8_t* payload, size_t len, uint32_t now) {
        if (len > FragmentMax) { reset(); return Result::Orphan; }
        if (_pending && seq == _seq) {
            std::memcpy(_data.data() + _size, payload, len);
            _size += len;
            _pending = false;
            return Result::Complete;
        }
        // Another sequence: the halves are sent back to back, so the second half of the stored one is lost.
        reset();
        if (len != FragmentMax) return Result::Orphan;
        std::memcpy(_data.data(), payload, len);
        _size = len;
        _seq = seq;
        _since = now;
        _pending = true;
        return Result::First;
    }
    // Drops a first half whose partner is overdue. True if there was one.
    bool expire(uint32_t now, uint32_t timeoutMs) {
        if (!_pending || age(now) <= timeoutMs) return false;
        reset();
        return true;
    }
    void reset() { _pending = false; _size = 0; }

    bool pending() const { return _pending; }
    uint8_t seq() const { return _seq; }
    uint32_t age(uint32_t now) const { return now - _since; }
    const uint8_t* data() const { return _data.data(); }
    size_t size() const { return _size; }

private:
    std::array<uint8_t, PacketMax> _data{};
    size_t _size = 0;
    uint32_t _since = 0;
    uint8_t _seq = 0;
    bool _pending = false;
};

}  // namespace handheld
