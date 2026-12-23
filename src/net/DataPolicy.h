// DataPolicy — when the LTE data link should be up (D24, D25; docs/14 §5). Standard C++ only, no Arduino, so the host
// tests (tests/host/test_data_policy.cpp) and the simulator run the same rules as the firmware.
//
// The modem's data session is the expensive part of the power budget (docs/14 §5: 417-837 mA while transferring,
// and a held-open socket keeps the modem out of sleep). D25: the default mode is On demand — the link comes up for
// a reason and goes down again after a short linger:
//   Queue  the core holds accepted messages that need a link to go on (DataInputs::queued), whoever wrote them: the
//          UI, the console, a voice note. A grace period first gives LoRa the chance to deliver them; only if something is
//          still queued after kSendGraceMs does LTE come up. If they are still queued when that session ends, it is
//          tried again after a pause that doubles from kRetryMs to kMaxBackoffMs; a new message starts over.
//          "New" is what the core accepted (DataInputs::submitted), not a queue that grew: the same message leaves
//          and enters it again between attempts.
//   Sync   "Sync now" (propagation node): up at once, and the sync is run again once the hub is connected.
//   Timer  every N minutes (Settings > Interfaces > LTE): up, announce + propagation sync, then down.
//   Manual console `lte up` holds the link until `lte down`.
// The link stays up while messages are still queued, a sync or a resource transfer is running or the linger has not
// expired, but never longer than kMaxSessionMs per session without a new request (a message, a sync, the timer): an
// unreachable peer must not keep the modem awake. A link that drops and is dialled again counts as one session.
// Always keeps the link up while the modem is registered (the UI shows the battery cost). Off never brings it up.
#pragma once

#include <cstdint>

#include "LinkPolicy.h"

namespace bothy::net {

enum class DataMode : uint8_t { Off, OnDemand, Always };

enum class LinkState : uint8_t { Down, Starting, Up, Failed };

struct DataInputs {
    DataMode mode = DataMode::OnDemand;
    bool registered = false;  // modem registered: needed for ATD*99#
    LinkState link = LinkState::Down;  // Starting from the moment the modem is asked to dial, or it cannot be cancelled
    bool hub_set = false;     // a Reticulum hub is configured: without it On demand has nothing to reach
    uint32_t queued = 0;      // outbound LXMF messages waiting for a link (not those waiting for a proof)
    uint32_t submitted = 0;   // counts the messages accepted since boot
    bool hub_up = false;      // the hub is connected
    bool sync_busy = false;   // a propagation sync is running
    uint32_t transfers = 0;   // resource transfers in progress, either direction
};

class DataPolicy {
public:
    static constexpr uint32_t kSendGraceMs = 15000;   // LoRa gets this long to send a message first
    static constexpr uint32_t kLingerMs = 60000;      // after the last reason: proofs and replies come back
    static constexpr uint32_t kTimedMs = 90000;       // a timer session: announce + sync
    static constexpr uint32_t kMaxSessionMs = 300000; // On demand cap without a new request
    static constexpr uint32_t kRetryMs = 60000;       // after an attempt that did not bring the link up
    static constexpr uint32_t kMaxBackoffMs = 3600000; // longest pause between sessions for the same queue
    static constexpr uint32_t kRedialMs = 90000;      // D43: to close a dead session and dial again
    static constexpr uint32_t kDownRepeatMs = 10000;
    static constexpr uint8_t kSyncReturns = 3;        // sessions a pending sync gets from registration coming back

    enum class Action : uint8_t { None, Up, Down };
    enum class Reason : uint8_t { Sync, Manual };

    // Minutes between timer sessions; 0 = no timer.
    void setInterval(uint16_t minutes, uint32_t now) {
        interval_ms_ = uint32_t(minutes) * 60000u;
        last_timed_ = now;
    }
    uint16_t intervalMinutes() const { return uint16_t(interval_ms_ / 60000u); }

    void request(Reason r, uint32_t now) {
        switch (r) {
            case Reason::Sync:
                sync_wanted_ = true;
                sync_returns_ = 0;
                renew(now);
                extend(now, kLingerMs);
                break;
            case Reason::Manual: hold_ = true; break;
        }
    }
    // Console `lte down`: drop every reason, the link goes down at the next step. Messages still queued bring it up
    // again after the usual pause, not at once.
    void release() {
        hold_ = false;
        spent_ = true;
        sync_wanted_ = false;
        until_valid_ = false;
    }

    // D43: LinkWatch closed a session that was up but dead. The next dial skips the pause kRetryMs, once, and waiting
    // work keeps its window open while the link is away, within the session cap.
    void redialling(uint32_t now) {
        if (!want_) return;
        up_sent_ = false;
        if (session_ && !spent_ && until_valid_ && (sync_wanted_ || working_)) extendWithinCap(now, kRedialMs);
    }

    Action step(const DataInputs& in, uint32_t now) {
        // Timer.
        if (in.mode == DataMode::OnDemand && interval_ms_ && in.hub_set && now - last_timed_ >= interval_ms_) {
            last_timed_ = now;
            sync_wanted_ = true;
            sync_returns_ = 0;
            renew(now);
            extend(now, kTimedMs);
        }
        // A sync asked for without coverage: its window may be over when the modem registers again.
        const bool back = in.registered && !registered_;
        registered_ = in.registered;
        if (back && sync_wanted_ && in.mode == DataMode::OnDemand && in.hub_set && sync_returns_ < kSyncReturns) {
            ++sync_returns_;
            renew(now);
            extend(now, kTimedMs);
        }
        const bool up_or_starting = in.link == LinkState::Up || in.link == LinkState::Starting;
        // want_ is still the last step's answer here: a link lost while it is wanted does not end the session.
        if (up_or_starting && !session_) {
            session_ = true;
            spent_ = false;
            session_at_ = now;
        } else if (!up_or_starting && !want_) {
            session_ = false;
        }
        // The queue, as the core reports it.
        const bool fresh = in.submitted != submitted_;
        // Back after a short absence is the same wait going on; after a longer one LoRa gets its chance again.
        const bool appeared = in.queued && !queued_ && (!waited_ || now - empty_at_ >= kSendGraceMs);
        if (!in.queued && queued_) empty_at_ = now;
        if (fresh || (appeared && now - empty_at_ >= kMaxBackoffMs)) tries_ = 0;
        if (fresh) renew(now);
        const uint32_t grace = now + kSendGraceMs;
        const bool later = int32_t(send_at_ - grace) > 0;
        if (fresh ? !queued_ || later : appeared && !(tries_ && later)) send_at_ = grace;
        waited_ |= in.queued != 0;
        submitted_ = in.submitted;
        queued_ = in.queued;
        if (queued_ && !want_ && !up_or_starting && in.mode == DataMode::OnDemand && in.registered && in.hub_set &&
            int32_t(now - send_at_) >= 0) {
            if (tries_ < 16) ++tries_;
            extend(now, kLingerMs);
        }
        working_ = queued_ || in.sync_busy || in.transfers;
        // The window of a sync counts from the link coming up, not from the request: the dial took part of it, and a
        // session that carries nothing has to be found and redialled inside it (D43, LinkWatch). Within the cap.
        const bool came_up = in.link == LinkState::Up && !up_;
        up_ = in.link == LinkState::Up;
        if (came_up && want_ && session_ && !spent_ && sync_wanted_ && in.mode == DataMode::OnDemand)
            extendWithinCap(now, kLingerMs);
        // While up, work in progress keeps it up, to the end of the session at most.
        if (session_ && !spent_ && in.link == LinkState::Up &&
            (working_ || (sync_wanted_ && in.hub_up)))
            extendWithinCap(now, kLingerMs);

        const bool wanted = want_;
        want_ = wants(in, now);
        if (wanted && !want_ && in.mode == DataMode::OnDemand) send_at_ = now + backoff();
        if (want_) {
            down_sent_ = false;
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
    bool held() const { return hold_; }  // `lte up`
    // A Sync request or the timer asked for a propagation sync. It stays pending until the core accepted one while the
    // hub was connected: the core refuses while one is running and for 30 s after the last one started.
    bool wantSync() const { return sync_wanted_; }
    void syncAccepted() { sync_wanted_ = false; }

private:
    bool wants(const DataInputs& in, uint32_t now) {
        if (until_valid_ && int32_t(until_ - now) <= 0) until_valid_ = false;
        switch (in.mode) {
            case DataMode::Off: return false;
            case DataMode::Always: return true;
            case DataMode::OnDemand: break;
        }
        if (hold_) return true;
        if (!in.hub_set) return false;
        return until_valid_;
    }
    // A new request: the session cap counts from here.
    void renew(uint32_t now) {
        session_at_ = now;
        spent_ = false;
    }
    void extendWithinCap(uint32_t now, uint32_t ms) {
        const uint32_t used = now - session_at_;
        if (used < kMaxSessionMs) extend(now, kMaxSessionMs - used < ms ? kMaxSessionMs - used : ms);
    }
    uint32_t backoff() const {
        const uint32_t ms = kRetryMs << (tries_ > 7 ? 6 : tries_ ? tries_ - 1 : 0);
        return ms < kMaxBackoffMs ? ms : kMaxBackoffMs;
    }
    void extend(uint32_t now, uint32_t ms) {
        const uint32_t t = now + ms;
        if (!until_valid_ || int32_t(t - until_) > 0) until_ = t;
        until_valid_ = true;
    }

    uint32_t interval_ms_ = 0, last_timed_ = 0;
    uint32_t send_at_ = 0, until_ = 0, session_at_ = 0, up_at_ = 0, down_at_ = 0;
    uint32_t queued_ = 0, submitted_ = 0;  // at the last step
    uint32_t empty_at_ = 0;  // when the queue last became empty
    bool waited_ = false;    // the queue has not always been empty
    bool registered_ = true;     // at the last step
    bool up_ = false;            // likewise
    bool working_ = false;       // likewise: messages, a sync or transfers under way
    uint8_t sync_returns_ = 0;   // used by the pending sync
    uint8_t tries_ = 0;    // sessions opened for this queue
    bool spent_ = false;   // released: work in progress no longer keeps this session up
    bool sync_wanted_ = false, hold_ = false, until_valid_ = false;
    bool session_ = false, up_sent_ = false, down_sent_ = false, want_ = false;
};

// Why LTE would not be dialled now even if something asked for it (console `lte`). The first one that applies.
enum class NoDial : uint8_t { None, RadioSilence, ModeOff, WifiOnly, WifiConnected, NotRegistered, NoHub };

// `mode` is the saved one, before radio silence. A held link and Always do not need a hub.
inline NoDial whyNoDial(bool silence, DataMode mode, const LinkInputs& link, bool registered, bool hub_set, bool held) {
    if (silence) return NoDial::RadioSilence;
    if (mode == DataMode::Off) return NoDial::ModeOff;
    if (!decide(link).lte_allowed) return link.priority == Priority::WifiOnly ? NoDial::WifiOnly : NoDial::WifiConnected;
    if (!registered) return NoDial::NotRegistered;
    if (!hub_set && !held && mode == DataMode::OnDemand) return NoDial::NoHub;
    return NoDial::None;
}

}  // namespace bothy::net
