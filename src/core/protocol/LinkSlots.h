#pragma once

#include <cstddef>
#include <cstdint>

namespace RustLinkSlots {

// BOTHY (2026-12-24): which Link makes room when every slot is taken and a new one is needed. Peers and Bothy keep idle
// Links alive with keepalives, so without this a full table refused every new Link for minutes.
struct Slot {
    bool established = false;  // handshake complete
    bool halfOpen = false;     // responder waiting for the peer's LRRTT
    bool busy = false;         // transfer, request, message or proof on it, or it belongs to RRC or voice
    uint32_t idleMs = 0;       // since the last use; keepalives do not count
    uint32_t ageMs = 0;        // half-open: since the request
    uint32_t handshakeMs = 0;  // half-open: how long a handshake may take
};
// A peer that just opened or used a Link is about to send on it.
constexpr uint32_t IdleMinMs = 10000;

// In order: the oldest handshake that is overdue (lost), the established Link unused for longest, the oldest handshake
// still running. -1: every Link is in use.
// `inbound`: the new Link comes from a request nobody has confirmed yet. Requests cost the sender nothing, so while one
// handshake is open another cannot close an established Link, and none displaces a handshake that is still running.
inline int victim(const Slot* slots, size_t count, bool inbound) {
    int overdue = -1, idle = -1, pending = -1;
    bool unconfirmed = false;
    for (size_t i = 0; i < count; ++i) {
        const auto& s = slots[i];
        unconfirmed |= s.halfOpen;
        if (s.busy) continue;
        if (s.halfOpen) {
            if (pending < 0 || s.ageMs > slots[pending].ageMs) pending = int(i);
            if (s.ageMs >= s.handshakeMs && (overdue < 0 || s.ageMs > slots[overdue].ageMs)) overdue = int(i);
        } else if (s.established && s.idleMs >= IdleMinMs && (idle < 0 || s.idleMs > slots[idle].idleMs)) {
            idle = int(i);
        }
    }
    if (overdue >= 0) return overdue;
    if (inbound) return unconfirmed ? -1 : idle;
    return idle >= 0 ? idle : pending;
}

}  // namespace RustLinkSlots
