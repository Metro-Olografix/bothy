#pragma once

#include <cstdint>

namespace handheld::outgoing {

// BOTHY (2026-12-24): the LXMF message ID covers destination, source, timestamp and content. Two identical
// messages with the same timestamp are one message for the receiver, so an identity never uses a timestamp twice:
// new messages and voice notes take the next millisecond after the highest one ever used (`mark`), also when the
// clock is stale after a reboot or is set back. Retries keep the timestamp stored in the message.
// Flash holds a mark `ReserveMs` ahead of the values in use, so most messages write nothing; after a reboot the values
// go on after the reserved mark. A value is given out only inside a range that is safely in flash.
class TimestampAllocator {
public:
    static constexpr uint64_t ReserveMs = 5 * 60000;
    void restore(uint64_t markMs) { _last = _reserved = markMs; }
    // `save(uint64_t mark)` stores the mark, true when it is in flash. False: no value, nothing was used.
    template <class Store>
    bool next(uint64_t nowMs, Store&& save, uint64_t& value) {
        const uint64_t candidate = nowMs > _last ? nowMs : _last + 1;
        if (candidate > _reserved) {
            if (!save(candidate + ReserveMs)) return false;
            _reserved = candidate + ReserveMs;
        }
        value = _last = candidate;
        return true;
    }
private:
    uint64_t _last = 0, _reserved = 0;
};
constexpr double timestampSeconds(uint64_t ms) { return double(ms) / 1000.0; }

} // namespace handheld::outgoing
