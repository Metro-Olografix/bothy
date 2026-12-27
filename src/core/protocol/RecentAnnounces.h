#pragma once
// BOTHY (2026-12-27): the announces accepted in the last seconds, to recognise a better copy of one of them. Several
// nodes near by answer the same path request with the same announce, each with its own hop count, and the core keeps the
// first that arrives: at 40C3 a neighbour that repeated our own transport node was faster, so links took the long way
// round. Only the same announce counts (destination and content), so an old one cannot replace a path.
// Standard C++ only (tests/host/test_recent_announces.cpp).
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace handheld {

class RecentAnnounces {
public:
    static constexpr uint32_t WindowMs = 15000;
    struct Frame { const uint8_t* destination = nullptr; uint64_t content = 0; uint8_t hops = 0; };  // hops as in the path table

    // `raw`: a Reticulum packet. False = not an announce.
    static bool parse(const uint8_t* raw, size_t length, Frame& out) {
        if (!raw || length < 19 || (raw[0] & 3) != 1) return false;
        const size_t at = raw[0] & 0x40 ? 18 : 2;  // HEADER_2 has the transport id first
        if (length < at + 17 + 1 || raw[1] == 0xff) return false;
        out.destination = raw + at;
        out.hops = uint8_t(raw[1] + 1);
        uint64_t hash = 1469598103934665603ull;
        for (size_t i = at + 17; i < length; ++i) { hash ^= raw[i]; hash *= 1099511628211ull; }
        out.content = hash;
        return true;
    }
    void accepted(const Frame& f, uint32_t now) {
        Entry* slot = &_entries[0];
        for (auto& e : _entries) {
            if (e.used && !std::memcmp(e.destination, f.destination, 16)) { slot = &e; break; }
            if (!e.used || (slot->used && now - e.at > now - slot->at)) slot = &e;
        }
        std::memcpy(slot->destination, f.destination, 16);
        slot->content = f.content; slot->at = now; slot->used = true;
    }
    // A copy of a recent announce that is nearer than the path in use.
    bool better(const Frame& f, uint8_t pathHops, uint32_t now) const {
        if (f.hops >= pathHops) return false;
        for (const auto& e : _entries)
            if (e.used && e.content == f.content && now - e.at < WindowMs && !std::memcmp(e.destination, f.destination, 16)) return true;
        return false;
    }

private:
    struct Entry { uint8_t destination[16]{}; uint64_t content = 0; uint32_t at = 0; bool used = false; };
    Entry _entries[8];
};

}  // namespace handheld
