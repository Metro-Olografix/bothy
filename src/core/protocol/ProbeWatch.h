// ProbeWatch — follows one path request from the core's queue to the air and to its answer (BOTHY, D45: the console's
// `probe` and Tools > Range test). Standard C++ only, tested in tests/host/test_probe_watch.cpp. Device-service task only, except
// requestCancel().
//
// The request is recognised by its random 16-byte tag, so another path request or stamp never counts as ours. The answer
// is a path response for the same destination, on a link our request left by, after it left. A path response carries no
// tag (Reticulum): one meant for another node that asked for the same destination in those seconds cannot be told apart.
// The live route is never dropped: the core reports a path response it already knew as "ignored", after checking its
// signature, and that is an answer too.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace handheld {

class ProbeWatch {
public:
    struct Heard {
        bool heard = false;
        uint32_t ms = 0;     // from the moment the request left on that link
        uint8_t hops = 0;
        int16_t rssi = 0;    // LoRa: of the frame that carried the answer
        float snr = 0;
    };

    // `id`: what requestCancel() names it by, growing; 0 = it cannot be cancelled from another task.
    void begin(const uint8_t dest[16], const uint8_t tag[16], uint32_t id = 0) {
        cancel();
        _id = id;
        std::memcpy(_dest, dest, 16);
        std::memcpy(_tag, tag, 16);
        for (auto& l : _links) l = {};
        _mark = _nextMark;
        _nextMark = _nextMark >= Dead - 1 ? 1 : uint8_t(_nextMark + 1);
    }
    // From any task, at any moment: live() reads it right before a frame is handed to a driver. Never taken back: it holds
    // for this question and all before it, also one that has not begun yet.
    void requestCancel(uint32_t id) { _cancelled.store(id, std::memory_order_release); }
    bool cancelRequested() const { return _id && _id <= _cancelled.load(std::memory_order_acquire); }
    // The request is not sent any more, wherever it is: its stamp still being made, or in a queue.
    void cancel() {
        if (!_mark) return;
        std::memcpy(_dead[_deadAt], _tag, 16);
        _deadAt = (_deadAt + 1) % DeadTags;
        if (_deadCount < DeadTags) ++_deadCount;
        _mark = 0;
    }

    // An outbound frame: 0 = not a probe, else the mark its lease carries (TxLease::probe).
    uint8_t markOf(const uint8_t* data, size_t len) const {
        if ((!_mark && !_deadCount) || len < TagAt + 16 || (data[0] & 0x4F) != PlainDataH1) return 0;
        if (_mark && !std::memcmp(data + TagAt, _tag, 16)) return _mark;
        for (size_t i = 0; i < _deadCount; ++i)
            if (!std::memcmp(data + TagAt, _dead[i], 16)) return Dead;
        return 0;
    }
    // May a frame with this mark still go out?
    bool live(uint8_t mark) const { return !mark || (mark == _mark && !cancelRequested()); }

    void sent(uint8_t mark, bool lora, uint32_t now) {
        if (!mark || mark != _mark || _links[lora].sent) return;
        _links[lora].sent = true;
        _links[lora].at = now;
    }
    // An announce whose signature the core has checked.
    void announce(const uint8_t* data, size_t len, bool lora, uint32_t now, int16_t rssi, float snr) {
        auto& link = _links[lora];
        if (!_mark || !link.sent || link.answer.heard || len < 35) return;
        const size_t dest = data[0] & 0x40 ? 18 : 2;  // header 2 carries a transport id first
        if ((data[0] & 0x03) != 1 || data[dest + 16] != PathResponse || std::memcmp(data + dest, _dest, 16)) return;
        link.answer = {true, now - link.at, uint8_t(data[1] + 1), rssi, snr};
    }

    uint8_t mark() const { return _mark; }
    bool sentOn(bool lora) const { return _links[lora].sent; }
    const Heard& heardOn(bool lora) const { return _links[lora].answer; }

private:
    // rsReticulumLite transport.rs build_path_request: header 1 (flags, hops, 16 bytes of destination, context), then
    // destination, own transport id, tag, stamp.
    static constexpr size_t TagAt = 19 + 32;
    static constexpr uint8_t PlainDataH1 = 0x08;    // RNS flags: header 1, destination PLAIN (2 << 2), packet DATA (0)
    static constexpr uint8_t PathResponse = 0x0B;   // RustWire::CTX_PATH_RESPONSE
    static constexpr uint8_t Dead = 255;
    static constexpr size_t DeadTags = 4;           // a cancelled request can stay in the stamp queue for a while
    struct Link {
        bool sent = false;
        uint32_t at = 0;
        Heard answer;
    } _links[2];  // the others, LoRa
    uint8_t _dest[16] = {}, _tag[16] = {}, _dead[DeadTags][16] = {};
    size_t _deadAt = 0, _deadCount = 0;
    uint8_t _mark = 0, _nextMark = 1;
    uint32_t _id = 0;
    std::atomic<uint32_t> _cancelled{0};
};

}  // namespace handheld
