// LinkWatch — is an LTE session that says it is up still carrying anything? (D43, docs/14 "Silent drops"). Standard
// C++ only, host-tested (tests/host/test_link_watch.cpp).
//
// PPP ends at the modem, so its LCP echo cannot see a dead radio bearer. The hub's socket can (keepalive), but a hub
// that is merely switched off looks the same from there. The difference is any IPv4 packet at all (PppRx): with the
// hub not connected and nothing received for a while, a small DNS question goes to the operator's resolvers (Probe).
// Any answer proves the bearer, and the session stays: redialling would not bring the hub back. kProbes questions
// that really went out and got none, and the session is closed and dialled again (Redial).
//
// "A while" is short in a young session: a sync on demand has about a minute (DataPolicy), and a bearer that is dead
// from the start has to be found and redialled inside it: 10 + 3 * 5 = 25 s.
//
// Redials back off, 5 min between the first two up to 1 h, whatever the reason they did not help. The pauses start
// over once the bearer has shown life kSettledMs after a redial. DataPolicy keeps its say: a redial is the same session
// for it, so On demand still ends 5 min after the last request.
#pragma once

#include <cstdint>

namespace bothy::net {

struct LinkWatchInputs {
    bool watching = false;  // LTE is up, carries the hub, and the data policy wants it
    bool hub_up = false;
    uint32_t session = 0;   // changes with every PPP session
    uint32_t received = 0;  // IPv4 packets from the modem, any counter that only grows
    uint32_t asked = 0;     // questions that were sent on this session, likewise
};

class LinkWatch {
public:
    static constexpr uint32_t kQuietMs = 60000;
    static constexpr uint32_t kYoungMs = 120000;      // a session is young this long
    static constexpr uint32_t kYoungQuietMs = 10000;
    static constexpr uint32_t kProbeEveryMs = 5000;
    static constexpr uint8_t kProbes = 3;
    static constexpr uint32_t kFirstPauseMs = 5 * 60000;
    static constexpr uint32_t kMaxPauseMs = 60 * 60000;
    static constexpr uint32_t kSettledMs = 10 * 60000;

    enum class Action : uint8_t { None, Probe, Redial };

    Action step(const LinkWatchInputs& in, uint32_t now) {
        if (!in.watching) {
            watching_ = false;
            return Action::None;
        }
        if (!watching_ || in.session != session_) {
            watching_ = true;
            session_ = in.session;
            received_ = in.received;
            asked_ = in.asked;
            began_ = quiet_at_ = now;
            probes_ = 0;
            requested_ = false;
        }
        if (in.asked != asked_) {
            asked_ = in.asked;
            if (probes_ < kProbes) ++probes_;
            asked_at_ = now;
        }
        if (in.received != received_) {
            received_ = in.received;
            quiet_at_ = now;
            probes_ = 0;
            requested_ = false;
            if (tries_ && now - redial_at_ >= kSettledMs) tries_ = 0;
        }
        // A connected hub is the keepalive's business (transport/TCPClientInterface). The silence counts meanwhile, so
        // when the keepalive gives up the questions go out at once.
        const uint32_t quiet = now - began_ < kYoungMs ? kYoungQuietMs : kQuietMs;
        if (in.hub_up || now - quiet_at_ < quiet) return Action::None;
        if (probes_ < kProbes) return request(now, kProbeEveryMs);
        if (now - asked_at_ < kProbeEveryMs) return Action::None;
        if (!tries_ || now - redial_at_ >= pause()) return Action::Redial;
        // Dead, but redialled not long ago. Keep asking now and then: the bearer may come back by itself.
        return request(now, kQuietMs);
    }
    // The redial was handed to the modem task. Until then step() keeps asking for it.
    void redialled(uint32_t now) {
        if (tries_ < 16) ++tries_;
        redial_at_ = now;
        ++total_;
        watching_ = false;
    }
    uint32_t redials() const { return total_; }  // since boot
    uint32_t quietMs(uint32_t now) const { return watching_ ? now - quiet_at_ : 0; }

private:
    // Asked for, not counted: a question that could not be sent proves nothing (LinkWatchInputs::asked).
    Action request(uint32_t now, uint32_t every) {
        if (requested_ && now - request_at_ < every) return Action::None;
        requested_ = true;
        request_at_ = now;
        return Action::Probe;
    }
    uint32_t pause() const {
        const uint32_t ms = kFirstPauseMs << (tries_ > 5 ? 4 : tries_ - 1);
        return ms < kMaxPauseMs ? ms : kMaxPauseMs;
    }

    bool watching_ = false, requested_ = false;
    uint8_t probes_ = 0;  // unanswered
    uint8_t tries_ = 0;   // redials since the bearer last settled
    uint32_t session_ = 0, received_ = 0, asked_ = 0;  // at the last step
    uint32_t began_ = 0, quiet_at_ = 0, request_at_ = 0, asked_at_ = 0, redial_at_ = 0, total_ = 0;
};

}  // namespace bothy::net
