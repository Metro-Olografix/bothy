// DataPolicy — when the LTE data link should be up (D24, D25; docs/14 §5). Standard C++ only, no Arduino, so the host
// tests (tests/host/test_data_policy.cpp) and the simulator run the same rules as the firmware.
//
// The modem's data session is the expensive part of the power budget (docs/14 §5: 417-837 mA while transferring,
// and a held-open socket keeps the modem out of sleep). D25: the default mode is On demand — the link comes up for
// a reason and goes down again after a short linger:
//   Send   a message is waiting. A grace period first gives LoRa the chance to deliver it; only if something is
//          still queued after kSendGraceMs does LTE come up.
//   Sync   "Sync now" (propagation node): up at once, and the sync is run again once the hub is connected.
//   Timer  every N minutes (Settings > Interfaces > LTE): up, announce + propagation sync, then down.
//   Manual console `lte up` holds the link until `lte down`.
// The link stays up while messages are still queued, a sync is busy or the linger has not expired, but never longer
// than kMaxSessionMs per session without a new request: an unreachable peer must not keep the modem awake.
// Always keeps the link up while the modem is registered (the UI shows the battery cost). Off never brings it up.
#pragma once

#include <cstdint>

namespace bothy::net {

enum class DataMode : uint8_t { Off, OnDemand, Always };

enum class LinkState : uint8_t { Down, Starting, Up, Failed };

struct DataInputs {
    DataMode mode = DataMode::OnDemand;
    bool registered = false;  // modem registered: needed for ATD*99#
    LinkState link = LinkState::Down;
    bool hub_set = false;     // a Reticulum hub is configured: without it On demand has nothing to reach
    uint32_t queued = 0;      // outbound LXMF messages not yet sent
    bool sync_busy = false;   // a propagation sync is running
    bool utility_active = false; // explicit foreground IP operation
};

class DataPolicy {
public:
    static constexpr uint32_t kSendGraceMs = 15000;   // LoRa gets this long to send a message first
    static constexpr uint32_t kLingerMs = 60000;      // after the last reason: proofs and replies come back
    static constexpr uint32_t kTimedMs = 90000;       // a timer session: announce + sync
    static constexpr uint32_t kMaxSessionMs = 300000; // On demand cap without a new request
    static constexpr uint32_t kRetryMs = 60000;       // after an attempt that did not bring the link up
    static constexpr uint32_t kDownRepeatMs = 10000;

    enum class Action : uint8_t { None, Up, Down };
    enum class Reason : uint8_t { Send, Sync, Manual };

    // Minutes between timer sessions; 0 = no timer.
    void setInterval(uint16_t minutes, uint32_t now) {
        interval_ms_ = uint32_t(minutes) * 60000u;
        last_timed_ = now;
    }
    uint16_t intervalMinutes() const { return uint16_t(interval_ms_ / 60000u); }

    void request(Reason r, uint32_t now) {
        switch (r) {
            case Reason::Send:
                if (!send_pending_) send_at_ = now;
                send_pending_ = true;
                break;
            case Reason::Sync:
                sync_wanted_ = true;
                extend(now, kLingerMs);
                break;
            case Reason::Manual: hold_ = true; break;
        }
    }
    // Console `lte down`: drop every reason, the link goes down at the next step.
    void release() {
        hold_ = false;
        send_pending_ = false;
        sync_wanted_ = false;
        until_valid_ = false;
    }

    Action step(const DataInputs& in, uint32_t now) {
        // Timer.
        if (in.mode == DataMode::OnDemand && interval_ms_ && in.hub_set && now - last_timed_ >= interval_ms_) {
            last_timed_ = now;
            sync_wanted_ = true;
            extend(now, kTimedMs);
        }
        // A message LoRa did not send within the grace period.
        if (send_pending_) {
            if (in.queued == 0) send_pending_ = false;
            else if (now - send_at_ >= kSendGraceMs) {
                send_pending_ = false;
                extend(now, kLingerMs);
            }
        }
        const bool up_or_starting = in.link == LinkState::Up || in.link == LinkState::Starting;
        if (up_or_starting && !session_) {
            session_ = true;
            session_at_ = now;
        } else if (!up_or_starting && session_) {
            session_ = false;
        }
        // While up, work in progress keeps it up (within the session cap).
        if (session_ && (in.queued > 0 || in.sync_busy) && now - session_at_ < kMaxSessionMs) extend(now, kLingerMs);

        want_ = wants(in, now);
        if (want_) {
            if (!in.registered || up_or_starting) return Action::None;
            if (up_sent_ && now - up_at_ < kRetryMs) return Action::None;
            up_sent_ = true;
            up_at_ = now;
            return Action::Up;
        }
        up_sent_ = false;
        if (!up_or_starting) return Action::None;
        if (down_sent_ && now - down_at_ < kDownRepeatMs) return Action::None;
        down_sent_ = true;
        down_at_ = now;
        return Action::Down;
    }

    bool wantUp() const { return want_; }
    // The hub just connected: run the propagation sync that a Sync request or the timer asked for.
    bool takeSyncOnConnect() {
        const bool s = sync_wanted_;
        sync_wanted_ = false;
        return s;
    }

private:
    bool wants(const DataInputs& in, uint32_t now) {
        switch (in.mode) {
            case DataMode::Off: return false;
            case DataMode::Always: return true;
            case DataMode::OnDemand: break;
        }
        if (hold_ || in.utility_active) return true;
        if (!in.hub_set) return false;
        if (until_valid_ && int32_t(until_ - now) > 0) {
            down_sent_ = false;
            return true;
        }
        until_valid_ = false;
        return false;
    }
    void extend(uint32_t now, uint32_t ms) {
        const uint32_t t = now + ms;
        if (!until_valid_ || int32_t(t - until_) > 0) until_ = t;
        until_valid_ = true;
    }

    uint32_t interval_ms_ = 0, last_timed_ = 0;
    uint32_t send_at_ = 0, until_ = 0, session_at_ = 0, up_at_ = 0, down_at_ = 0;
    bool send_pending_ = false, sync_wanted_ = false, hold_ = false, until_valid_ = false;
    bool session_ = false, up_sent_ = false, down_sent_ = false, want_ = false;
};

}  // namespace bothy::net
