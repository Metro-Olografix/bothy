// NetEvents — what happened on the network, for Tools > Events and /bothy/tools/events.csv (D45). Standard C++ only:
// the firmware, the simulator and the host tests (tests/host/test_net_events.cpp) share it.
//
// An event is a kind and two small numbers. There is no text field on purpose: no message, contact, phone number, network
// name, address or access code can end up in the list or in the file.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "LinkPolicy.h"

namespace bothy::net {

enum class NetEventKind : uint8_t {
    Started,
    LoraOn, LoraFailed,
    WifiOn, WifiLost, WifiOff,
    MobileOn, MobileLost, MobileOff, NoSim,
    LteOn, LteClosed, LteLost, LteFailed, LteRedial,  // LteRedial: up but dead, dialled again (D43)
    HubOn,      // a = Uplink
    HubLost, HubClosed,  // Closed: its link went away or changed, or the settings did
    Announces,  // a = heard, b = sent, since the last such event
    SyncDone, SyncFailed,
    SendFailed,  // a = messages
    RangeStart, RangeEnd,  // End: a = answered, b = asked
    Count
};

struct NetEvent {
    NetEventKind kind = NetEventKind::Started;
    uint16_t a = 0, b = 0;
    uint16_t times = 1;  // in a row; the time is the last one's
    int64_t utc = 0;     // 0 = the clock was not set
    uint32_t up_s = 0;
};

// The name in the file: stable, do not reuse.
inline const char* eventName(NetEventKind k) {
    static const char* const names[] = {
        "started", "lora_on", "lora_failed", "wifi_on", "wifi_lost", "wifi_off", "mobile_on", "mobile_lost", "mobile_off",
        "no_sim", "lte_on", "lte_closed", "lte_lost", "lte_failed", "lte_redial", "hub_on", "hub_lost", "hub_closed",
        "announces", "sync_done", "sync_failed", "send_failed", "range_start", "range_end"};
    static_assert(sizeof names / sizeof names[0] == size_t(NetEventKind::Count), "one name per kind");
    return k < NetEventKind::Count ? names[size_t(k)] : "?";
}

inline std::string eventText(const NetEvent& e) {
    const std::string a = std::to_string(e.a), b = std::to_string(e.b);
    std::string t;
    switch (e.kind) {
        case NetEventKind::Started: t = "Bothy started"; break;
        case NetEventKind::LoraOn: t = "LoRa on"; break;
        case NetEventKind::LoraFailed: t = "LoRa stopped working"; break;
        case NetEventKind::WifiOn: t = "Wi-Fi connected"; break;
        case NetEventKind::WifiLost: t = "Wi-Fi lost"; break;
        case NetEventKind::WifiOff: t = "Wi-Fi off"; break;
        case NetEventKind::MobileOn: t = "Mobile network found"; break;
        case NetEventKind::MobileLost: t = "Mobile network lost"; break;
        case NetEventKind::MobileOff: t = "Modem off"; break;
        case NetEventKind::NoSim: t = "No SIM"; break;
        case NetEventKind::LteOn: t = "LTE connected"; break;
        case NetEventKind::LteClosed: t = "LTE closed, not needed"; break;
        case NetEventKind::LteLost: t = "LTE lost"; break;
        case NetEventKind::LteFailed: t = "LTE could not connect"; break;
        case NetEventKind::LteRedial: t = "LTE was stuck, reconnecting"; break;
        case NetEventKind::HubOn:
            t = Uplink(e.a) == Uplink::Wifi ? "Hub connected by Wi-Fi" : Uplink(e.a) == Uplink::Lte ? "Hub connected by LTE" : "Hub connected";
            break;
        case NetEventKind::HubLost: t = "Hub lost"; break;
        case NetEventKind::HubClosed: t = "Hub closed"; break;
        case NetEventKind::Announces: t = "Announces: " + a + " heard, " + b + " sent"; break;
        case NetEventKind::SyncDone: t = "Sync done"; break;
        case NetEventKind::SyncFailed: t = "Sync failed"; break;
        case NetEventKind::SendFailed: t = e.a == 1 ? "1 message not delivered" : a + " messages not delivered"; break;
        case NetEventKind::RangeStart: t = "Range test started"; break;
        case NetEventKind::RangeEnd: t = "Range test: " + a + " of " + b + " answered"; break;
        case NetEventKind::Count: break;
    }
    if (e.times > 1) t += " (" + std::to_string(e.times) + " times)";
    return t;
}

constexpr const char* kEventsHeader = "utc,up_s,event,a,b";
inline std::string eventRow(const NetEvent& e) {
    char row[80];
    std::snprintf(row, sizeof row, "%lld,%lu,%s,%u,%u", (long long)e.utc, (unsigned long)e.up_s, eventName(e.kind), unsigned(e.a),
                  unsigned(e.b));
    return row;
}

// The newest kCapacity events, newest first when read. The same event again in a row counts up instead of pushing the
// others out.
class NetEventLog {
public:
    static constexpr size_t kCapacity = 100;
    void add(const NetEvent& e) {
        ++revision_;
        if (!ring_.empty()) {
            NetEvent& last = ring_[(next_ + ring_.size() - 1) % ring_.size()];
            if (last.kind == e.kind && last.a == e.a && last.b == e.b && e.kind != NetEventKind::Announces && last.times < 9999) {
                last.utc = e.utc;
                last.up_s = e.up_s;
                ++last.times;
                return;
            }
        }
        if (ring_.size() < kCapacity) {
            ring_.push_back(e);
            next_ = 0;  // not wrapped: the oldest is at 0
        } else {
            ring_[next_] = e;
            next_ = (next_ + 1) % kCapacity;
        }
    }
    size_t size() const { return ring_.size(); }
    const NetEvent& newest(size_t i) const { return ring_[(next_ + ring_.size() - 1 - i) % ring_.size()]; }
    uint32_t revision() const { return revision_; }

private:
    std::vector<NetEvent> ring_;
    size_t next_ = 0;
    uint32_t revision_ = 0;
};

struct NetSnapshot {
    bool lora = false;
    bool wifi = false, wifi_off = true;      // connected; switched off or not allowed
    enum class Modem : uint8_t { Off, Starting, Searching, Registered, NoSim, Error } modem = Modem::Off;
    enum class Lte : uint8_t { Down, Starting, Up } lte = Lte::Down;
    bool lte_wanted = false;                 // DataPolicy::wantUp(): what tells "lost" from "closed"
    uint32_t lte_redials = 0;                // LinkWatch::redials()
    bool hub = false;
    Uplink uplink = Uplink::None;
    uint32_t link_changes = 0;               // +1 when the uplink or the hub settings change: the hub reconnects
    uint32_t heard = 0, sent = 0;            // announces since boot
    uint32_t failed = 0;                     // messages that failed since boot
    enum class Sync : uint8_t { Idle, Done, Failed } sync = Sync::Idle;
};

// Compares two looks at the state and reports what changed.
class NetWatch {
public:
    static constexpr uint32_t kAnnouncesMs = 15 * 60000;  // one line for the announces of this long
    static constexpr uint32_t kClosingMs = 5000;          // a hub that goes this soon after a link change did not fail

    template <class Emit>  // void(NetEventKind, uint32_t a, uint32_t b)
    void step(const NetSnapshot& s, uint32_t now, Emit emit) {
        using K = NetEventKind;
        using S = NetSnapshot;
        if (!started_) {
            started_ = true;
            announces_at_ = now;
            emit(K::Started, 0, 0);
        }
        if (s.link_changes != was_.link_changes) {
            changed_ = true;
            change_at_ = now;
        } else if (now - change_at_ >= kClosingMs) changed_ = false;

        if (s.lora != was_.lora) emit(s.lora ? K::LoraOn : K::LoraFailed, 0, 0);
        if (s.wifi != was_.wifi) emit(s.wifi ? K::WifiOn : s.wifi_off ? K::WifiOff : K::WifiLost, 0, 0);
        if (s.modem != was_.modem) {
            if (s.modem == S::Modem::Registered) emit(K::MobileOn, 0, 0);
            else if (s.modem == S::Modem::NoSim) emit(K::NoSim, 0, 0);
            else if (s.modem == S::Modem::Off) emit(K::MobileOff, 0, 0);
            else if (was_.modem == S::Modem::Registered) emit(K::MobileLost, 0, 0);
        }
        if (s.lte_redials != was_.lte_redials) {
            emit(K::LteRedial, 0, 0);
            redialling_ = true;  // the session that goes down now is the stuck one
        }
        if (s.lte != was_.lte) {
            if (s.lte == S::Lte::Up) {
                emit(K::LteOn, 0, 0);
                redialling_ = false;
            } else if (was_.lte == S::Lte::Up) {
                if (!redialling_) emit(s.lte_wanted ? K::LteLost : K::LteClosed, 0, 0);
                redialling_ = false;
            } else if (was_.lte == S::Lte::Starting && s.lte_wanted) emit(K::LteFailed, 0, 0);
        }
        if (s.hub != was_.hub) {
            if (s.hub) {
                emit(K::HubOn, uint32_t(s.uplink), 0);
                hub_at_ = now;
            } else {
                const bool closed = changed_ || s.uplink == Uplink::None;
                emit(closed ? K::HubClosed : K::HubLost, 0, 0);
                if (!closed) ++hub_drops_;
            }
        }
        if (s.sync != was_.sync && s.sync != S::Sync::Idle) emit(s.sync == S::Sync::Done ? K::SyncDone : K::SyncFailed, 0, 0);
        if (s.failed != was_.failed) emit(K::SendFailed, s.failed - was_.failed, 0);
        if (now - announces_at_ >= kAnnouncesMs) {
            announces_at_ = now;
            if (s.heard != heard_ || s.sent != sent_) emit(K::Announces, s.heard - heard_, s.sent - sent_);
            heard_ = s.heard;
            sent_ = s.sent;
        }
        was_ = s;
    }
    uint32_t hubDrops() const { return hub_drops_; }
    uint32_t hubSince() const { return hub_at_; }  // `now` when it connected; only while it is

private:
    NetSnapshot was_;
    bool started_ = false, changed_ = false, redialling_ = false;
    uint32_t change_at_ = 0, announces_at_ = 0, heard_ = 0, sent_ = 0, hub_at_ = 0, hub_drops_ = 0;
};

}  // namespace bothy::net
