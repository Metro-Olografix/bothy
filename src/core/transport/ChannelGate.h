// Bothy: may a frame go out now, or is the radio in the middle of receiving one? (LoRa is half-duplex: TX goes to
// standby and clears the FIFO's flags, so it destroys a frame that is arriving or that waits to be read.)
//
// Decides from the SX1262 IRQ status, which latches while the radio listens. After RNode_Firmware's sx126x::dcd(): a
// valid header means a packet is on the air until RX_DONE; a detected preamble counts for the time a preamble and a
// header take, then it was a false detection. Both together are the longest a real frame can take, so that is also the
// hard limit on the whole wait, however often the owner polls and whatever is detected meanwhile; a packet received
// starts it over. This is not a contention window (RNode's CSMA). Standard C++ only: tests/host/test_lora_interface.cpp.
#pragma once

#include <cstdint>

namespace handheld {

class ChannelGate {
public:
    // SX1262 datasheet table 13-29 (IrqStatus bits).
    static constexpr uint16_t RxDone = 0x0002, Preamble = 0x0004, SyncWord = 0x0008, Header = 0x0010,
                              HeaderError = 0x0020;
    enum class State : uint8_t { Free, PacketWaiting, Receiving };

    // `clear`: flags to clear in the radio (a stale detection), 0 for none. The owner calls reset() when no frame
    // waits for the channel (sent, dropped, or held back for another reason).
    State poll(uint16_t irq, uint32_t now, uint32_t headerWindowMs, uint32_t frameWindowMs, uint16_t& clear) {
        clear = 0;
        if (irq & RxDone) { reset(); return State::PacketWaiting; }
        if (!(irq & (Preamble | Header))) { _detected = false; return State::Free; }
        if (!_waiting) { _waiting = true; _first = now; }
        const bool header = (irq & Header) != 0;
        if (!_detected || header != _header) {
            _detected = true;
            _header = header;
            _since = now;
        }
        if (uint32_t(now - _first) >= headerWindowMs + frameWindowMs) _forced = true;
        else if (uint32_t(now - _since) < (header ? frameWindowMs : headerWindowMs)) return State::Receiving;
        clear = irq & (Preamble | SyncWord | Header | HeaderError);
        _detected = false;
        return State::Free;
    }
    // The hard limit passed: send even over a new detection.
    bool forced() const { return _forced; }
    void reset() { _waiting = _detected = _header = _forced = false; }

private:
    bool _waiting = false, _detected = false, _header = false, _forced = false;
    uint32_t _first = 0, _since = 0;
};

}  // namespace handheld
