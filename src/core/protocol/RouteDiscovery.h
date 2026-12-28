#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

namespace handheld::outgoing {

constexpr uint32_t DiscoveryRetryMs = 10000;
constexpr uint8_t DiscoveryAttempts = 7; // immediate + six 10s retries ~= 60s
// While the uplink of the lost route is down the message stays queued. The path requests only look for another way
// (LoRa), so after the first round they become rare: they cost air time.
constexpr uint32_t DiscoveryOfflineRetryMs = 30 * 60000;

struct DiscoveryStep {
    bool giveUp;
    bool waiting;     // the uplink is down: the message waits for it
    uint8_t count;    // requests sent in this round, this one included
    uint32_t delayMs; // until the next request
};
// `count` requests were sent without an answer, the last one while `waiting`. `offline` = the lost route's interface
// is down and nothing else can take the message. Its return starts a full new round, whatever the count was.
constexpr DiscoveryStep nextDiscovery(uint8_t count, bool waiting, bool offline) {
    if (!offline) {
        if (waiting) count = 0;
        if (count >= DiscoveryAttempts) return {true, false, count, 0};
        return {false, false, uint8_t(count + 1), DiscoveryRetryMs};
    }
    if (count < DiscoveryAttempts) ++count;
    return {false, true, count, count < DiscoveryAttempts ? DiscoveryRetryMs : DiscoveryOfflineRetryMs};
}

// Path requests for the manual propagation node while messages wait for an uplink: one schedule for all of them, with
// the pace of nextDiscovery(). A new wait, another node or an interface that came up starts a new round.
class NodeProbe {
public:
    void restart() { _count = 0; if (_last && _next > _last + DiscoveryRetryMs) _next = _last + DiscoveryRetryMs; }
    bool due(const uint8_t node[16], uint64_t now) {
        if (std::memcmp(_node, node, 16)) { std::memcpy(_node, node, 16); restart(); }
        if (now < _next) return false;
        const auto step = nextDiscovery(_count, true, true);
        _count = step.count; _last = now; _next = now + step.delayMs;
        return true;
    }
private:
    uint8_t _node[16]{};
    uint64_t _last = 0, _next = 0;
    uint8_t _count = 0;
};

// BOTHY (D51): messages whose recipient did not answer wait for its next announce. An announce can be missed, so the
// waiting recipients are also asked for, one at a time: each once when an interface comes up, then one every 10 min
// for all of them together.
constexpr uint32_t PeerAskMs = 10 * 60000;
constexpr uint8_t PeerWaitRows = 12;  // of the engine's 20 rows: the others stay free for new messages

class PeerAsk {
public:
    void restart() { _sweep = true; if (_next > _last + DiscoveryRetryMs) _next = _last + DiscoveryRetryMs; }
    // Bit i of `waiting` = row i waits, one row per recipient. The row to ask for now, or -1.
    int due(uint32_t waiting, uint64_t now) {
        if (!waiting) { _sweep = false; _at = 0; _last = now; _next = now + PeerAskMs; return -1; }
        if (now < _next) return -1;
        if (!(waiting >> _at)) { _at = 0; _sweep = false; }
        while (!(waiting >> _at & 1)) ++_at;
        const int row = _at;
        _at = uint8_t((_at + 1) % 32);
        const bool more = _at && waiting >> _at;
        if (!more) { _at = 0; _sweep = false; }
        _last = now; _next = now + (_sweep ? DiscoveryRetryMs : PeerAskMs);
        return row;
    }
private:
    uint64_t _last = 0, _next = 0;
    uint8_t _at = 0;
    bool _sweep = false;
};

// Routes dropped because their interface was down. Without this, the next message for the same peer would find no
// route at all and go out as an unroutable broadcast instead of waiting for the uplink.
template <class Route, size_t Capacity>
class LostRoutes {
public:
    void remember(const uint8_t peer[16], const Route& route) {
        Entry* slot = entry(peer);
        if (!slot) { slot = &_entries[_next]; _next = uint8_t((_next + 1) % Capacity); }
        std::memcpy(slot->peer, peer, 16); slot->route = route; slot->used = true;
    }
    const Route* find(const uint8_t peer[16]) const {
        for (const auto& value : _entries)
            if (value.used && !std::memcmp(value.peer, peer, 16)) return &value.route;
        return nullptr;
    }
    void forget(const uint8_t peer[16]) { if (Entry* slot = entry(peer)) *slot = {}; }
private:
    struct Entry { uint8_t peer[16]{}; Route route{}; bool used = false; };
    Entry* entry(const uint8_t peer[16]) {
        for (auto& value : _entries) if (value.used && !std::memcmp(value.peer, peer, 16)) return &value;
        return nullptr;
    }
    Entry _entries[Capacity]{};
    uint8_t _next = 0;
};

} // namespace handheld::outgoing
