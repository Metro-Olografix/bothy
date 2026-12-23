// LTE sessions that die silently (D43): src/net/LinkWatch.h (is it dead, redial or not) and src/net/PppRx.h (what the
// modem sends).
#include <vector>

#include "check.h"
#include "net/DataPolicy.h"
#include "net/LinkWatch.h"
#include "net/PppRx.h"

using namespace bothy::net;
using W = LinkWatch;
using A = LinkWatch::Action;

namespace {
// The LTE link as the firmware drives it, one step a second. The bearer answers a probe unless it is dead.
struct Rig {
    LinkWatch w;
    LinkWatchInputs in;
    bool bearer = true, up = true, sends = true;
    uint32_t now, back_at = 0;
    uint32_t probes = 0;
    std::vector<uint32_t> redials;
    explicit Rig(uint32_t start = 1000) : now(start) {}
    void run(uint32_t seconds) {
        for (uint32_t i = 0; i < seconds; ++i) {
            now += 1000;
            if (!up && now - back_at < 0x80000000u) up = true;
            in.watching = up;
            switch (w.step(in, now)) {
                case A::Probe:
                    ++probes;
                    if (sends) ++in.asked;
                    if (sends && bearer) ++in.received;
                    break;
                case A::Redial:
                    redials.push_back(now);
                    w.redialled(now);
                    up = false;
                    ++in.session;
                    back_at = now + 10000;  // closed and dialled again
                    break;
                case A::None: break;
            }
        }
    }
};
}  // namespace

TEST(a_working_session_is_left_alone) {
    Rig r;
    r.in.hub_up = true;
    for (int i = 0; i < 3600; ++i) {
        if (i % 5 == 0) ++r.in.received;
        r.run(1);
    }
    CHECK_EQ(r.probes, 0u);
    CHECK(r.redials.empty());
}

TEST(a_connected_hub_is_the_keepalives_business) {
    Rig r;
    r.in.hub_up = true;
    r.run(3600);
    CHECK_EQ(r.probes, 0u);
    CHECK(r.redials.empty());
}

TEST(a_dead_bearer_is_redialled_after_three_probes) {
    Rig r;
    r.bearer = false;
    const uint32_t t0 = r.now + 1000;  // the first step
    r.run(30);
    CHECK_EQ(r.probes, 3u);
    CHECK_EQ(r.redials.size(), size_t(1));
    CHECK_EQ(r.redials[0] - t0, W::kYoungQuietMs + 3 * W::kProbeEveryMs + 1000);  // a question counts one step later
}

TEST(an_old_session_is_given_more_time) {
    Rig r;
    for (int i = 0; i < 300; ++i) {
        ++r.in.received;
        r.run(1);
    }
    r.bearer = false;
    r.run(58);
    CHECK_EQ(r.probes, 0u);
    r.run(20);
    CHECK_EQ(r.redials.size(), size_t(1));
}

TEST(questions_that_were_not_sent_do_not_count) {
    Rig r;
    r.bearer = r.sends = false;
    r.run(600);
    CHECK(r.probes > 3);
    CHECK(r.redials.empty());
    r.sends = true;
    r.run(30);
    CHECK_EQ(r.redials.size(), size_t(1));
}

TEST(a_new_session_starts_from_nothing) {
    Rig r;
    r.bearer = false;
    r.run(22);
    CHECK_EQ(r.probes, 3u);
    ++r.in.session;  // dropped and dialled again between two steps
    r.run(20);
    CHECK(r.redials.empty());
}

TEST(silence_before_the_keepalive_gave_up_counts) {
    Rig r;
    r.bearer = false;
    r.in.hub_up = true;
    r.run(120);
    CHECK_EQ(r.probes, 0u);
    r.in.hub_up = false;
    r.run(17);
    CHECK_EQ(r.probes, 3u);
    CHECK_EQ(r.redials.size(), size_t(1));
}

TEST(a_hub_that_is_down_never_causes_a_redial) {
    Rig r;
    r.run(24 * 3600);
    CHECK(r.redials.empty());
    CHECK(r.probes > 0);
    CHECK(r.probes <= 24 * 60 + 12);  // one a minute, one every 10 s while the session is young
}

TEST(redials_back_off_to_one_an_hour) {
    Rig r;
    r.bearer = false;
    r.run(12 * 3600);
    CHECK(r.redials.size() >= 6);
    uint32_t pause = W::kFirstPauseMs;
    for (size_t i = 1; i < r.redials.size(); ++i) {
        const uint32_t gap = r.redials[i] - r.redials[i - 1];
        CHECK(gap >= pause);
        CHECK(gap <= pause + 70000);
        pause = pause * 2 < W::kMaxPauseMs ? pause * 2 : W::kMaxPauseMs;
    }
    CHECK_EQ(r.w.redials(), uint32_t(r.redials.size()));
}

// Each new session works for a moment and dies: not a reason to dial every two minutes.
TEST(a_short_sign_of_life_does_not_reset_the_backoff) {
    Rig r;
    r.bearer = false;
    size_t seen = 0;
    for (int i = 0; i < 6 * 3600; ++i) {
        r.run(1);
        if (r.up && r.redials.size() != seen) {
            seen = r.redials.size();
            ++r.in.received;
        }
    }
    CHECK(r.redials.size() <= 10);
}

TEST(a_settled_bearer_resets_the_backoff) {
    Rig r;
    r.bearer = false;
    r.run(3600);
    const size_t before = r.redials.size();
    CHECK(before >= 3);
    r.bearer = true;
    r.run(3600);
    CHECK_EQ(r.redials.size(), before);
    r.bearer = false;
    r.run(170);  // up to a minute since the last answer, then as the first time
    CHECK_EQ(r.redials.size(), before + 1);
}

TEST(a_refused_redial_is_asked_for_again) {
    LinkWatch w;
    LinkWatchInputs in;
    in.watching = true;
    uint32_t t = 0;
    A a = A::None;
    while (a != A::Redial && t < 200000) {
        a = w.step(in, t += 1000);
        if (a == A::Probe) ++in.asked;
    }
    CHECK(a == A::Redial);
    CHECK(w.step(in, t + 1000) == A::Redial);
    CHECK_EQ(w.redials(), 0u);
}

TEST(not_watching_forgets_the_silence) {
    Rig r;
    r.bearer = false;
    r.run(22);
    r.up = false;  // Wi-Fi took over, or the policy let the link go
    r.back_at = r.now + 5000;
    r.run(14);
    CHECK_EQ(r.probes, 3u);
    CHECK(r.redials.empty());
}

TEST(wraparound) {
    Rig r(0u - 45000u);
    r.bearer = false;
    r.run(100);
    CHECK_EQ(r.redials.size(), size_t(1));
}

// On demand (D25) over a bearer that is dead from the start, the policy and the watch together. A dial takes `dial` ms;
// the session after the first redial works or not.
namespace {
struct OnDemand {
    DataPolicy p;
    LinkWatch w;
    DataInputs in;
    uint32_t first_up = 0, down_at = 0, redials = 0, redial_at = 0, dialled_again = 0;
    bool synced = false;
    // `again` is how long the second dial takes.
    void run(uint32_t dial, uint32_t again, bool redial_helps) {
        LinkWatchInputs wi;
        uint32_t up_at = 0;
        for (uint32_t t = 1000; t < 900000 && !down_at; t += 250) {
            if (in.link == LinkState::Starting && t - up_at >= (redials ? again : dial)) {
                in.link = LinkState::Up;
                ++wi.session;
                if (!first_up) first_up = t;
            }
            const bool alive = in.link == LinkState::Up && redials && redial_helps;
            if (alive && !in.hub_up) ++wi.received;
            in.hub_up = alive;
            if (in.hub_up && p.wantSync()) {
                p.syncAccepted();
                synced = true;
            }
            switch (p.step(in, t)) {
                case DataPolicy::Action::Up:
                    in.link = LinkState::Starting;
                    up_at = t;
                    if (redials == 1 && !dialled_again) dialled_again = t;
                    break;
                case DataPolicy::Action::Down: down_at = t; break;
                case DataPolicy::Action::None: break;
            }
            if (!p.wantUp() && t > 1000 && !down_at && first_up) down_at = t;  // given up while the link was away
            wi.watching = in.link == LinkState::Up && p.wantUp();
            wi.hub_up = in.hub_up;
            const A a = w.step(wi, t);
            if (a == A::Probe) ++wi.asked;
            if (a == A::Redial) {
                w.redialled(t);
                p.redialling(t);
                ++redials;
                redial_at = t;
                in.link = LinkState::Down;
            }
        }
    }
    OnDemand() { in.registered = in.hub_set = true; }
};
}  // namespace

TEST(a_manual_sync_survives_a_dead_bearer) {
    for (const uint32_t dial : {5000u, 15000u, 30000u}) {
        for (const uint32_t again : {5000u, 30000u, 60000u, 85000u}) {
            OnDemand d;
            d.p.request(DataPolicy::Reason::Sync, 1000);
            d.run(dial, again, true);
            CHECK_EQ(d.redials, 1u);
            CHECK_EQ(d.dialled_again - d.redial_at, 250u);  // at the next step, not after kRetryMs
            CHECK(d.synced);
            CHECK(d.down_at != 0 && d.down_at - 1000 <= DataPolicy::kMaxSessionMs + 1000);
        }
    }
}

TEST(a_timed_sync_survives_a_dead_bearer) {
    OnDemand d;
    d.p.setInterval(1, 0);
    d.run(15000, 60000, true);
    CHECK_EQ(d.redials, 1u);
    CHECK(d.synced);
}

TEST(a_redial_does_not_stretch_the_on_demand_session) {
    OnDemand sync;
    sync.p.request(DataPolicy::Reason::Sync, 1000);
    sync.run(15000, 60000, false);
    CHECK_EQ(sync.redials, 1u);
    CHECK(sync.down_at != 0 && sync.down_at - 1000 <= DataPolicy::kMaxSessionMs + 1000);
    OnDemand message;
    message.in.queued = message.in.submitted = 1;
    message.run(5000, 60000, false);
    CHECK_EQ(message.redials, 1u);
    CHECK(message.down_at != 0 && message.down_at - message.first_up <= DataPolicy::kMaxSessionMs + 1000);
}

namespace {
using Bytes = std::vector<uint8_t>;
PppRx fed(const Bytes& b, size_t chunk) {
    PppRx r;
    for (size_t i = 0; i < b.size(); i += chunk) r.feed(b.data() + i, i + chunk > b.size() ? b.size() - i : chunk);
    return r;
}
}  // namespace

TEST(ppp_frames_are_told_apart) {
    const Bytes in = {
        '\r', '\n',                                                  // left over from CONNECT
        0x7E, 0xFF, 0x7D, 0x23, 0x7D, 0x20, 0x21, 0x45, 0x00, 0x7E,  // IPv4, control characters escaped
        0x7E, 0xFF, 0x03, 0x00, 0x21, 0x45, 0x21, 0x21, 0x7E,        // IPv4, none escaped; one flag may be shared
        0x21, 0x45, 0x7E,                                            // address, control and protocol compressed
        0x2D, 0x01, 0x7E, 0x00, 0x2F, 0x45, 0x7E,                    // Van Jacobson
        0xFF, 0x7D, 0x23, 0xC0, 0x21, 0x7D, 0x2A, 0x01, 0x7E,        // LCP Echo-Reply
        0xFF, 0x03, 0xC0, 0x21, 0x09, 0x01, 0x7E,                    // LCP Echo-Request
        0xFF, 0x03, 0x80, 0x21, 0x02, 0x7E,                          // IPCP
        0x57, 0x60, 0x7E,                                            // IPv6
        0xFF, 0x7E, 0x7E, 0x7D, 0x7E,                                // cut short
    };
    for (size_t chunk = 1; chunk <= in.size(); ++chunk) {
        const PppRx r = fed(in, chunk);
        CHECK_EQ(r.ipPackets(), 5u);
        CHECK_EQ(r.echoReplies(), 1u);
    }
}

// The limit on LCP echo is set when the count moves: lwIP must have the whole answer by then.
TEST(a_frame_counts_at_its_closing_flag) {
    const Bytes echo = {0x7E, 0xFF, 0x7D, 0x23, 0xC0, 0x21, 0x7D, 0x2A, 0x01, 0x00, 0x08, 1, 2, 3, 4, 0x55, 0x66};
    PppRx r;
    for (const uint8_t b : echo) {
        r.feed(&b, 1);
        CHECK_EQ(r.echoReplies(), 0u);
    }
    const uint8_t flag = 0x7E, escape = 0x7D;
    r.feed(&flag, 1);
    CHECK_EQ(r.echoReplies(), 1u);
    r.feed(&flag, 1);
    CHECK_EQ(r.echoReplies(), 1u);
    r.feed(echo.data() + 1, echo.size() - 1);  // aborted by the sender
    r.feed(&escape, 1);
    r.feed(&flag, 1);
    CHECK_EQ(r.echoReplies(), 1u);
}

int main() { return bothy_test::runAll(); }
