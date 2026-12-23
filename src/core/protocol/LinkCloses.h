#pragma once

#include "transport/TxLease.h"
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace RustLinkSlots {

// BOTHY (2026-12-24): LINKCLOSE frames whose Link is already gone. The interface may refuse one or keep it queued, and
// the core drops a queued one as soon as the registry entry of its Link is reused. So the entry stays registered until
// the frame starts, its interface session ends, or WaitMs. `release(linkId)` unregisters it; `offer(entry)` hands the
// frame to the interface with entry.sequence as its receipt, and may call receipt() before it returns.
template <size_t N>
class LinkCloses {
public:
    static constexpr uint32_t WaitMs = 30000, RetryMs = 500;
    struct Entry {
        uint8_t linkId[16]{};
        uint8_t raw[128]{};
        uint64_t bornMs = 0, retryAt = 0;
        uint32_t interfaceGeneration = 0, sequence = 0;
        uint8_t length = 0, iface = UINT8_MAX;
        bool queued = false;
    };
    bool room() const { for (const auto& e : _entries) if (!e.length) return true; return false; }
    bool holds(const uint8_t linkId[16]) const {
        for (const auto& e : _entries) if (e.length && !std::memcmp(e.linkId, linkId, 16)) return true;
        return false;
    }
    bool add(const uint8_t linkId[16], const uint8_t* raw, size_t length, uint8_t iface, uint32_t generation, uint64_t now) {
        if (!length || length > sizeof(Entry::raw) || !generation || holds(linkId)) return false;
        for (auto& e : _entries) {
            if (e.length) continue;
            std::memcpy(e.linkId, linkId, 16); std::memcpy(e.raw, raw, length);
            e.length = uint8_t(length); e.iface = iface; e.interfaceGeneration = generation;
            e.bornMs = e.retryAt = now;
            return true;
        }
        return false;
    }
    template <class Generation, class Offer, class Release>
    void poll(uint64_t now, Generation&& generation, Offer&& offer, Release&& release) {
        for (auto& e : _entries) {
            if (!e.length) continue;
            if (now < e.bornMs || now - e.bornMs >= WaitMs || generation(e.iface) != e.interfaceGeneration) {
                finish(e, release); continue;
            }
            if (e.queued || now < e.retryAt) continue;
            const uint32_t sequence = _sequence = _sequence == UINT32_MAX ? 1 : _sequence + 1;
            e.sequence = sequence; e.queued = true; e.retryAt = now + RetryMs;
            const auto result = offer(e);
            if (e.sequence != sequence) continue; // started and released inside offer()
            if (result == handheld::TxOffer::Started) finish(e, release);
            else if (result != handheld::TxOffer::Queued) e.queued = false;
        }
    }
    template <class Release>
    bool receipt(uint32_t sequence, handheld::TxReceiptEvent event, Release&& release) {
        for (auto& e : _entries) {
            if (!e.length || !e.queued || e.sequence != sequence) continue;
            if (event == handheld::TxReceiptEvent::Started) finish(e, release);
            else if (event == handheld::TxReceiptEvent::Dropped) e.queued = false; // offered again until WaitMs
            return true;
        }
        return false;
    }
    template <class Release>
    void clear(Release&& release) { for (auto& e : _entries) if (e.length) finish(e, release); }
private:
    template <class Release>
    void finish(Entry& e, Release&& release) {
        uint8_t linkId[16]; std::memcpy(linkId, e.linkId, 16);
        e = {};
        release(linkId);
    }
    Entry _entries[N];
    uint32_t _sequence = 0;
};

}  // namespace RustLinkSlots
