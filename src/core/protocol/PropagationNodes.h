#pragma once

#include "config/PropagationSettings.h"
#include "util/DisplayName.h"
#include "ratspeak_protocol.h"

namespace handheld::propagation {

// Owner-only bounded candidate cache. Route facts are supplied by the actual
// Reticulum path table, never inferred from the interface carrying an announce.
class Nodes {
public:
    static constexpr size_t PerFamily = 5;
    static constexpr size_t Capacity = PerFamily * 2;
    static_assert(Capacity == NodeViewCapacity, "UI snapshot must cover both bounded node families");
    static constexpr uint16_t MaxStampCostFp = 20 * 256; // 8.8 fixed point
    static constexpr uint64_t MetadataAge = 24ULL * 60 * 60 * 1000;
    struct Node {
        uint64_t seen = 0, retryAt = 0, transferBytes = 0;
        int64_t timebase = 0;
        uint16_t costFp = 0;
        uint8_t address[16]{}, publicKey[64]{};
        char name[32]{};
        uint32_t interfaceGeneration = 0;
        uint8_t interface = UINT8_MAX, hops = 0, failures = 0;
        bool used = false, enabled = false, routed = false;
    };

    void reset() { const auto sequence = _sequence; *this = Nodes{}; _sequence = sequence; }
    // One upload or inbox transaction, including its storage gaps. Tokens never
    // wrap or revive after identity reset; a stale owner cannot release another.
    uint32_t claim() {
        if (_owner || _sequence == UINT32_MAX) return 0;
        return _owner = ++_sequence;
    }
    bool owns(uint32_t token) const { return token && token == _owner; }
    bool release(uint32_t token) {
        if (!owns(token)) return false;
        _owner = 0; return true;
    }
    bool busy() const { return _owner != 0; }
    void configure(const Settings& settings) {
        if (settings.hasManual && (!_settings.hasManual ||
                std::memcmp(settings.manual, _settings.manual, 16))) {
            const Node* known = find(settings.manual);
            _manual = known ? *known : Node{};
        } else if (!settings.hasManual) _manual = {};
        _settings = settings;
    }
    const Settings& settings() const { return _settings; }
    const Node* at(size_t index) const {
        return index < Capacity && _nodes[index].used ? &_nodes[index] : nullptr;
    }
    const Node* find(const uint8_t address[16]) const {
        for (const auto& node : _nodes)
            if (node.used && !std::memcmp(node.address, address, 16)) return &node;
        return _manual.used && !std::memcmp(_manual.address, address, 16) ? &_manual : nullptr;
    }
    const Node* active() const { return _hasActive ? find(_active) : nullptr; }
    static bool usable(const Node& node, uint64_t now) {
        return node.used && node.enabled && node.routed && node.interfaceGeneration &&
            node.costFp <= MaxStampCostFp && node.transferBytes >= 256 &&
            now >= node.seen && now - node.seen <= MetadataAge && now >= node.retryAt;
    }

    // Metadata has already been signature/binding checked and decoded by Rust.
    // A new announcement cannot erase failure backoff or replace a bound key.
    bool learn(const uint8_t address[16], const uint8_t key[64],
               const rs_handheld_propagation_node_t& metadata,
               const rs_handheld_route_t& route, uint32_t generation, uint64_t now) {
        const Node* previous = find(address);
        if (previous && (std::memcmp(previous->publicKey, key, 64) ||
                         metadata.timebase < previous->timebase)) return false;
        Node next = previous ? *previous : Node{};
        next.used = true; next.seen = now; next.timebase = metadata.timebase;
        next.enabled = metadata.enabled != 0; next.costFp = metadata.stamp_cost_fp;
        if (metadata.transfer_limit_kb > UINT64_MAX / 1000) return false;
        next.transferBytes = metadata.transfer_limit_kb * 1000;
        std::memcpy(next.address, address, 16); std::memcpy(next.publicKey, key, 64);
        std::memset(next.name, 0, sizeof next.name);
        const size_t length = strnlen(reinterpret_cast<const char*>(metadata.name), sizeof metadata.name);
        const size_t prefix = displayNamePrefix(reinterpret_cast<const char*>(metadata.name), length, sizeof next.name - 1);
        std::memcpy(next.name, metadata.name, prefix);
        routeFacts(next, route, generation);
        if (_settings.hasManual && !std::memcmp(_settings.manual, address, 16)) _manual = next;
        return retain(next, now);
    }

    // BOTHY (2026-12-09): candidates survive a reboot (flash, ProtocolRuntime).
    // A stored node comes back with no route, no backoff and no timebase: it is
    // never usable until a fresh announce or path response passes learn(), so
    // the stored metadata only decides whom to ask for a path. Keeping the
    // timebase out keeps today's after-reboot acceptance unchanged.
    bool restore(const Node& stored) {
        if (!stored.used || stored.interface > 6 || find(stored.address)) return false;
        Node next{};
        std::memcpy(next.address, stored.address, 16); std::memcpy(next.publicKey, stored.publicKey, 64);
        std::memcpy(next.name, stored.name, sizeof next.name); next.name[sizeof next.name - 1] = 0;
        next.used = true; next.enabled = stored.enabled; next.costFp = stored.costFp;
        next.transferBytes = stored.transferBytes; next.interface = stored.interface; next.hops = stored.hops;
        if (_settings.hasManual && !std::memcmp(_settings.manual, next.address, 16)) _manual = next;
        return retain(next, 0);
    }
    // Changes whenever the stored projection (fields written by encode) changes.
    uint32_t revision() const { return _revision; }

    // Auto selection asks for a path to a known candidate that lost its route
    // (uplink off, or restored after a reboot), one per call, round robin.
    const Node* nextUnrouted(uint64_t now, uint8_t& cursor) const {
        for (size_t step = 0; step < Capacity; ++step) {
            const auto& node = _nodes[(cursor + step) % Capacity];
            if (!probeable(node, now)) continue;
            cursor = uint8_t((cursor + step + 1) % Capacity);
            return &node;
        }
        return nullptr;
    }

    // How long a search may take: every candidate is asked once, one per ProbeIntervalMs, and the last one gets
    // ProbeAnswerMs to answer (2026-12-24: 60 s covered 6 of up to 10).
    static constexpr uint32_t ProbeIntervalMs = 10000, ProbeAnswerMs = 20000, ProbeWindowMinMs = 60000;
    uint32_t probeWindowMs(uint64_t now) const {
        uint32_t count = 0;
        for (const auto& node : _nodes) count += probeable(node, now);
        const uint32_t sweep = count ? (count - 1) * ProbeIntervalMs + ProbeAnswerMs : 0;
        return sweep > ProbeWindowMinMs ? sweep : ProbeWindowMinMs;
    }

    // Stored form: "BPN1", count, then per node address, key, name, transfer
    // bytes (LE), stamp cost (LE), enabled, interface, hops; FNV-1a 32 at the end.
    static constexpr size_t RecordSize = 16 + 64 + 32 + 8 + 2 + 3;
    static constexpr size_t BlobMax = 4 + 1 + Capacity * RecordSize + 4;
    size_t encode(uint8_t* out, size_t capacity) const {
        if (!out || capacity < BlobMax) return 0;
        std::memcpy(out, "BPN1", 4);
        size_t at = 5; uint8_t count = 0;
        for (const auto& node : _nodes) {
            if (!node.used) continue;
            std::memcpy(out + at, node.address, 16); at += 16;
            std::memcpy(out + at, node.publicKey, 64); at += 64;
            std::memcpy(out + at, node.name, 32); at += 32;
            for (int i = 0; i < 8; ++i) out[at++] = uint8_t(node.transferBytes >> (8 * i));
            out[at++] = uint8_t(node.costFp); out[at++] = uint8_t(node.costFp >> 8);
            out[at++] = node.enabled; out[at++] = node.interface; out[at++] = node.hops;
            ++count;
        }
        out[4] = count;
        const uint32_t sum = fnv(out, at);
        for (int i = 0; i < 4; ++i) out[at++] = uint8_t(sum >> (8 * i));
        return at;
    }
    // Restores every valid record; false for a damaged or foreign blob.
    bool decode(const uint8_t* in, size_t length) {
        if (!in || length < 9 || std::memcmp(in, "BPN1", 4)) return false;
        const size_t count = in[4];
        if (count > Capacity || length != 5 + count * RecordSize + 4) return false;
        uint32_t sum = 0;
        for (int i = 0; i < 4; ++i) sum |= uint32_t(in[length - 4 + i]) << (8 * i);
        if (sum != fnv(in, length - 4)) return false;
        size_t at = 5;
        for (size_t n = 0; n < count; ++n) {
            Node node{};
            std::memcpy(node.address, in + at, 16); at += 16;
            std::memcpy(node.publicKey, in + at, 64); at += 64;
            std::memcpy(node.name, in + at, 32); at += 32;
            for (int i = 0; i < 8; ++i) node.transferBytes |= uint64_t(in[at++]) << (8 * i);
            node.costFp = uint16_t(in[at] | (in[at + 1] << 8)); at += 2;
            node.enabled = in[at++] != 0; node.interface = in[at++]; node.hops = in[at++];
            node.used = true;
            restore(node);
        }
        return true;
    }

    // Refresh once per scheduler interval; a route can move families only when
    // Reticulum actually replaced it. A vanished route leaves a visible candidate.
    void routeChanged(const uint8_t address[16], const rs_handheld_route_t& route,
                      uint32_t generation, uint64_t now) {
        const Node* current = find(address);
        if (!current) return;
        Node next = *current;
        routeFacts(next, route, generation);
        if (_manual.used && !std::memcmp(_manual.address, address, 16)) _manual = next;
        retain(next, now);
    }

    // Selection is stable within a family. A healthy WiFi/TCP route may replace
    // LoRa only at an idle boundary. MANUAL never substitutes another address.
    const Node* select(uint64_t now, bool idle = true, uint32_t owner = 0) {
        if (!idle || (_owner && !owns(owner))) return active();
        if (!_settings.enabled) { _hasActive = false; return nullptr; }
        if (_settings.selection == Selection::Manual) {
            _hasActive = _settings.hasManual;
            if (_hasActive) std::memcpy(_active, _settings.manual, 16);
            const Node* node = _hasActive ? find(_active) : nullptr;
            return node && usable(*node, now) ? node : nullptr;
        }
        const Node* current = active();
        const Node* best = nullptr;
        for (const auto& node : _nodes) {
            if (!usable(node, now)) continue;
            if (!best || (node.interface != 0 && best->interface == 0) ||
                ((node.interface == 0) == (best->interface == 0) && better(node, *best, now))) best = &node;
        }
        if (current && usable(*current, now) &&
            (!best || current->interface != 0 || best->interface == 0)) best = current;
        _hasActive = best != nullptr;
        if (best) std::memcpy(_active, best->address, 16);
        return best;
    }

    // Whether select() has a node to give with the current settings: with a manual choice, only that one counts.
    bool selectable(uint64_t now) const {
        if (!_settings.enabled) return false;
        if (_settings.selection == Selection::Manual) {
            const Node* node = _settings.hasManual ? find(_settings.manual) : nullptr;
            return node && usable(*node, now);
        }
        for (const auto& node : _nodes) if (usable(node, now)) return true;
        return false;
    }
    // The address of the manual node when a path request may make it usable: never heard, no live route, or old
    // metadata. Not while it is backing off after a failure, nor when it is switched off or too expensive.
    const uint8_t* manualToProbe(uint64_t now) const {
        if (!_settings.enabled || _settings.selection != Selection::Manual || !_settings.hasManual) return nullptr;
        const Node* node = find(_settings.manual);
        if (node && (usable(*node, now) || now < node->retryAt ||
                     (node->routed && node->interfaceGeneration && now >= node->seen && now - node->seen <= MetadataAge)))
            return nullptr;
        return _settings.manual;
    }

    void outcome(const uint8_t address[16], bool success, uint64_t now) {
        auto update = [&](Node& node) {
            if (!node.used || std::memcmp(node.address, address, 16)) return;
            if (success) { node.failures = 0; node.retryAt = 0; return; }
            if (node.failures < 6) ++node.failures;
            uint64_t backoff = 60000ULL << (node.failures - 1);
            if (backoff > 1800000) backoff = 1800000;
            node.retryAt = now > UINT64_MAX - backoff ? UINT64_MAX : now + backoff;
        };
        for (auto& node : _nodes) update(node);
        update(_manual);
    }

private:
    static bool probeable(const Node& node, uint64_t now) {
        return node.used && !node.routed && node.enabled && node.costFp <= MaxStampCostFp &&
            node.transferBytes >= 256 && now >= node.retryAt;
    }
    static void routeFacts(Node& node, const rs_handheld_route_t& route, uint32_t generation) {
        node.routed = route.kind == RS_HANDHELD_ROUTE_DIRECT && route.interface_id <= 6 && generation;
        if (node.routed) { node.interface = route.interface_id; node.hops = route.hops; }
        node.interfaceGeneration = node.routed ? generation : 0;
    }
    static bool better(const Node& a, const Node& b, uint64_t now) {
        if (usable(a, now) != usable(b, now)) return usable(a, now);
        if (a.failures != b.failures) return a.failures < b.failures;
        if (a.costFp != b.costFp) return a.costFp < b.costFp;
        if (a.hops != b.hops) return a.hops < b.hops;
        if (a.seen != b.seen) return a.seen > b.seen;
        return std::memcmp(a.address, b.address, 16) < 0;
    }
    static uint32_t fnv(const uint8_t* bytes, size_t length) {
        uint32_t hash = 2166136261u;
        for (size_t i = 0; i < length; ++i) { hash ^= bytes[i]; hash *= 16777619u; }
        return hash;
    }
    static bool sameStored(const Node& a, const Node& b) {
        return a.used == b.used && !std::memcmp(a.address, b.address, 16) &&
            !std::memcmp(a.publicKey, b.publicKey, 64) && !std::memcmp(a.name, b.name, sizeof a.name) &&
            a.transferBytes == b.transferBytes && a.costFp == b.costFp && a.enabled == b.enabled &&
            a.interface == b.interface && a.hops == b.hops;
    }
    void store(Node& slot, const Node& candidate) {
        if (!sameStored(slot, candidate)) ++_revision;
        slot = candidate;
    }
    bool retain(const Node& candidate, uint64_t now) {
        // A first observation without any selected route belongs only in the
        // separate manual pin; it cannot consume a fictitious interface bucket.
        if (candidate.interface > 6) return false;
        const size_t base = candidate.interface == 0 ? 0 : PerFamily;
        for (size_t i = 0; i < Capacity; ++i) {
            if (!_nodes[i].used || std::memcmp(_nodes[i].address, candidate.address, 16)) continue;
            if (i >= base && i < base + PerFamily) { store(_nodes[i], candidate); return true; }
            store(_nodes[i], Node{});
        }
        Node* worst = nullptr;
        for (size_t i = base; i < base + PerFamily; ++i) {
            auto& node = _nodes[i];
            if (!node.used) { store(node, candidate); return true; }
            if (_hasActive && !std::memcmp(node.address, _active, 16)) continue;
            if (!worst || better(*worst, node, now)) worst = &node;
        }
        const bool movingActive = _hasActive && !std::memcmp(candidate.address, _active, 16);
        if (worst && (movingActive || better(candidate, *worst, now))) { store(*worst, candidate); return true; }
        return false;
    }
    Node _nodes[Capacity]{}, _manual;
    Settings _settings;
    uint8_t _active[16]{};
    uint32_t _owner = 0, _sequence = 0, _revision = 0;
    bool _hasActive = false;
};
static_assert(sizeof(Nodes) <= 2048, "Review propagation candidate retention budget");

} // namespace handheld::propagation
