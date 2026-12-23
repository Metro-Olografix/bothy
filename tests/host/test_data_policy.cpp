// LTE data on demand (D25, src/net/DataPolicy.h).
#include "check.h"
#include "net/DataPolicy.h"

using namespace bothy::net;
using A = DataPolicy::Action;
using R = DataPolicy::Reason;

namespace {
DataInputs base(DataMode m = DataMode::OnDemand) {
    DataInputs in;
    in.mode = m;
    in.registered = true;
    in.hub_set = true;
    return in;
}
}  // namespace

TEST(off_never_comes_up) {
    DataPolicy p;
    auto in = base(DataMode::Off);
    p.request(R::Sync, 0);
    p.request(R::Manual, 0);
    CHECK(p.step(in, 1) == A::None);
    in.link = LinkState::Up;  // came up some other way: taken down
    CHECK(p.step(in, 2) == A::Down);
}

TEST(always_up_while_registered) {
    DataPolicy p;
    auto in = base(DataMode::Always);
    in.registered = false;
    CHECK(p.step(in, 0) == A::None);
    in.registered = true;
    CHECK(p.step(in, 1) == A::Up);
    in.link = LinkState::Starting;
    CHECK(p.step(in, 2) == A::None);
    in.link = LinkState::Failed;
    CHECK(p.step(in, 3) == A::None);  // retry waits
    CHECK(p.step(in, 3 + DataPolicy::kRetryMs) == A::Up);
}

TEST(idle_on_demand_stays_down) {
    DataPolicy p;
    auto in = base();
    for (uint32_t t = 0; t < 3600000; t += 1000) CHECK(p.step(in, t) == A::None);
}

TEST(send_waits_for_lora_first) {
    DataPolicy p;
    auto in = base();
    in.queued = 1;
    CHECK(p.step(in, 1000) == A::None);
    CHECK(p.step(in, 2000) == A::None);
    in.queued = 0;  // LoRa sent it within the grace period
    CHECK(p.step(in, 1000 + DataPolicy::kSendGraceMs) == A::None);
    CHECK(!p.wantUp());
}

TEST(send_brings_lte_up_after_grace_then_lingers) {
    DataPolicy p;
    auto in = base();
    in.queued = 1;
    CHECK(p.step(in, 0) == A::None);
    CHECK(p.step(in, DataPolicy::kSendGraceMs - 1) == A::None);
    CHECK(p.step(in, DataPolicy::kSendGraceMs) == A::Up);
    in.link = LinkState::Up;
    const uint32_t t0 = DataPolicy::kSendGraceMs + 5000;
    CHECK(p.step(in, t0) == A::None);
    in.queued = 0;  // sent over the hub
    CHECK(p.step(in, t0 + 1000) == A::None);
    CHECK(p.step(in, t0 + DataPolicy::kLingerMs + 1000) == A::Down);
    in.link = LinkState::Down;
    CHECK(p.step(in, t0 + DataPolicy::kLingerMs + 2000) == A::None);
}

// U2: the core admits a message some passes after the UI sent it (and the console never told the policy at all).
TEST(message_admitted_late_still_brings_lte_up) {
    DataPolicy p;
    auto in = base();
    for (uint32_t t = 0; t < 5000; t += 250) CHECK(p.step(in, t) == A::None);
    in.queued = 1;
    CHECK(p.step(in, 5000) == A::None);
    CHECK(p.step(in, 5000 + DataPolicy::kSendGraceMs) == A::Up);
}

// The caller reports 0 while the hub is reachable over Wi-Fi; the messages are still there when Wi-Fi drops.
TEST(queue_uncovered_when_wifi_drops) {
    DataPolicy p;
    auto in = base(DataMode::Off);
    CHECK(p.step(in, 0) == A::None);
    in = base();
    in.queued = 2;
    CHECK(p.step(in, 60000) == A::None);
    CHECK(p.step(in, 60000 + DataPolicy::kSendGraceMs) == A::Up);
}

TEST(queue_waits_for_registration) {
    DataPolicy p;
    auto in = base();
    in.registered = false;
    in.queued = 1;
    for (uint32_t t = 0; t < 600000; t += 1000) CHECK(p.step(in, t) == A::None);
    in.registered = true;  // no attempt was used up meanwhile
    CHECK(p.step(in, 600000) == A::Up);
}

// Every dial fails: the attempts get rarer, and never stop as long as the message waits.
TEST(stuck_queue_backs_off) {
    DataPolicy p;
    auto in = base();
    in.queued = 1;
    uint32_t ups = 0, last = 0, gap = 0, dial = 0;
    for (uint32_t t = 0; t < 12u * 3600000u; t += 250) {
        in.link = ups && t - dial < 30000 ? LinkState::Starting : LinkState::Down;
        if (p.step(in, t) != A::Up) continue;
        if (ups > 1) CHECK(t - last >= gap);
        gap = t - last;
        last = dial = t;
        ++ups;
    }
    CHECK(ups >= 10 && ups <= 20);
    CHECK(gap <= DataPolicy::kMaxBackoffMs + DataPolicy::kLingerMs + 1000);
    in.link = LinkState::Down;
    ++in.submitted;  // a new message does not wait for the hour
    in.queued = 2;
    const uint32_t t0 = 12u * 3600000u;
    p.step(in, t0);
    bool up = false;
    for (uint32_t t = t0; t <= t0 + DataPolicy::kSendGraceMs; t += 250) up |= p.step(in, t) == A::Up;
    CHECK(up);
}

// U1: the network drops the link mid-session; it is dialled again, within the same session cap.
TEST(dropped_link_is_redialled_within_the_cap) {
    DataPolicy p;
    auto in = base();
    in.queued = 1;
    uint32_t ups = 0, last_up = 0, up_at = 0;
    p.step(in, 0);
    for (uint32_t t = 250; t < 600000; t += 250) {
        in.link = !ups || t - up_at > 10000 ? LinkState::Failed : LinkState::Up;  // lives 10 s each time
        const auto a = p.step(in, t);
        // Counted from the first link up, not from every redial.
        if (t == DataPolicy::kSendGraceMs + DataPolicy::kMaxSessionMs + 2000) CHECK(!p.wantUp());
        if (a != A::Up) continue;
        ++ups;
        up_at = last_up = t;
    }
    CHECK(ups >= 2);
    CHECK(last_up - DataPolicy::kSendGraceMs >= DataPolicy::kRetryMs);
}

// U7: switched off (or no longer wanted) while the modem is still dialling.
TEST(off_while_dialling_cancels) {
    DataPolicy p;
    auto in = base();
    p.request(R::Sync, 0);
    CHECK(p.step(in, 0) == A::Up);
    in.link = LinkState::Starting;
    CHECK(p.step(in, 250) == A::None);
    in.mode = DataMode::Off;
    CHECK(p.step(in, 500) == A::Down);
    in.link = LinkState::Down;
    in.mode = DataMode::Always;
    CHECK(p.step(in, 750) == A::Up);  // wanted again: at once
    in.link = LinkState::Starting;
    in.mode = DataMode::Off;
    CHECK(p.step(in, 1000) == A::Down);  // and off again: not held back by the repeat pause
}

// U6: an incoming resource keeps the link up past the linger, but not past the cap.
TEST(transfer_keeps_the_link_up_within_the_cap) {
    DataPolicy p;
    auto in = base();
    p.request(R::Sync, 0);
    CHECK(p.step(in, 0) == A::Up);
    in.link = LinkState::Up;
    in.transfers = 1;
    uint32_t t = 250;
    while (t < 2 * DataPolicy::kMaxSessionMs && p.step(in, t) != A::Down) t += 250;
    CHECK(t >= DataPolicy::kMaxSessionMs);
    CHECK(t <= DataPolicy::kMaxSessionMs + 500);  // the linger is not added on top
}

// The same message goes to "waiting for a proof" and back between attempts: not a new one.
TEST(flickering_queue_neither_resets_the_backoff_nor_the_cap) {
    DataPolicy p;
    auto in = base();
    uint32_t ups = 0, up_at = 0, up_ms = 0;
    const uint32_t end = 6u * 3600000u;
    bool up = false;
    for (uint32_t t = 0; t < end; t += 250) {
        in.queued = (t / 5000) % 2;
        in.link = up ? LinkState::Up : LinkState::Down;
        const auto a = p.step(in, t);
        if (a == A::Up) {
            up = true;
            up_at = t;
            ++ups;
        } else if (a == A::Down) {
            up = false;
            up_ms += t - up_at;
            CHECK(t - up_at <= DataPolicy::kMaxSessionMs + 1000);
        }
    }
    CHECK(ups >= 5 && ups <= 11);
    CHECK(up_ms < end / 4);
}

TEST(sends_one_after_the_other_do_not_postpone_the_dial) {
    DataPolicy p;
    auto in = base();
    uint32_t up_at = 0;
    for (uint32_t t = 0; t < 60000 && !up_at; t += 250) {
        if (t % 10000 == 0) {
            ++in.submitted;
            ++in.queued;
        }
        if (p.step(in, t) == A::Up) up_at = t;
    }
    CHECK_EQ(up_at, DataPolicy::kSendGraceMs);
}

// The core refuses a sync for a while: the session waits for it as long as the hub is there.
TEST(pending_sync_holds_the_session_until_accepted) {
    DataPolicy p;
    auto in = base();
    p.request(R::Sync, 0);
    CHECK(p.step(in, 0) == A::Up);
    in.link = LinkState::Up;
    in.hub_up = true;
    for (uint32_t t = 250; t <= 120000; t += 250) CHECK(p.step(in, t) == A::None);
    p.syncAccepted();
    CHECK(p.step(in, 120000 + DataPolicy::kLingerMs + 250) == A::Down);
    // Without the hub there is nothing to wait for.
    DataPolicy q;
    in = base();
    q.request(R::Sync, 0);
    CHECK(q.step(in, 0) == A::Up);
    in.link = LinkState::Up;
    CHECK(q.step(in, 20000) == A::None);  // the window counts from here (D43)
    CHECK(q.step(in, 20000 + DataPolicy::kLingerMs - 1) == A::None);
    CHECK(q.step(in, 20000 + DataPolicy::kLingerMs) == A::Down);
    CHECK(q.wantSync());  // kept for the next time the hub is connected
}

TEST(release_wins_over_a_queue) {
    DataPolicy p;
    auto in = base();
    in.queued = 1;
    p.request(R::Manual, 0);
    CHECK(p.step(in, 0) == A::Up);
    in.link = LinkState::Up;
    CHECK(p.step(in, 100000) == A::None);
    p.release();
    CHECK(p.step(in, 100250) == A::Down);
    in.link = LinkState::Down;
    CHECK(p.step(in, 100500) == A::None);
    CHECK(p.step(in, 100250 + DataPolicy::kRetryMs) == A::Up);
}

TEST(no_hub_no_on_demand) {
    DataPolicy p;
    auto in = base();
    in.hub_set = false;
    in.queued = 1;
    p.request(R::Sync, 0);
    CHECK(p.step(in, 0) == A::None);
    CHECK(p.step(in, DataPolicy::kSendGraceMs) == A::None);
}

TEST(sync_comes_up_at_once_and_resyncs_on_connect) {
    DataPolicy p;
    auto in = base();
    p.request(R::Sync, 100);
    CHECK(p.step(in, 200) == A::Up);
    CHECK(p.wantSync());
    p.syncAccepted();
    CHECK(!p.wantSync());
}

TEST(session_cap_stops_a_stuck_queue) {
    DataPolicy p;
    auto in = base();
    in.queued = 3;  // peer unreachable: stays queued forever
    CHECK(p.step(in, 0) == A::None);
    uint32_t t = DataPolicy::kSendGraceMs;
    CHECK(p.step(in, t) == A::Up);
    in.link = LinkState::Up;
    bool down = false;
    for (; t < DataPolicy::kMaxSessionMs + DataPolicy::kLingerMs + 60000; t += 1000)
        if (p.step(in, t) == A::Down) {
            down = true;
            break;
        }
    CHECK(down);
    CHECK(t >= DataPolicy::kMaxSessionMs);
    CHECK(t <= DataPolicy::kSendGraceMs + DataPolicy::kMaxSessionMs + 1000);
}

TEST(timer_session) {
    DataPolicy p;
    auto in = base();
    p.setInterval(15, 0);
    CHECK(p.step(in, 15 * 60000 - 1) == A::None);
    CHECK(p.step(in, 15 * 60000) == A::Up);
    CHECK(p.wantSync());
    in.link = LinkState::Up;
    CHECK(p.step(in, 15 * 60000 + 10000) == A::None);
    CHECK(p.step(in, 15 * 60000 + DataPolicy::kTimedMs + 1) == A::Down);
}

TEST(timed_sync_without_coverage_runs_when_registration_returns) {
    DataPolicy p;
    auto in = base();
    in.registered = false;
    p.setInterval(240, 0);
    uint32_t t = 240 * 60000;
    CHECK(p.step(in, t) == A::None);
    CHECK(p.step(in, t += DataPolicy::kTimedMs + 1000) == A::None);  // the window is over
    CHECK(!p.wantUp());
    // Coverage comes and goes, the sync never gets through: three sessions, then it waits for the timer.
    int sessions = 0;
    for (int i = 0; i < 6; ++i) {
        in.registered = true;
        if (p.step(in, t += 60000) == A::Up) ++sessions;
        in.registered = false;
        p.step(in, t += DataPolicy::kTimedMs + 1000);
        CHECK(!p.wantUp());
    }
    CHECK_EQ(sessions, int(DataPolicy::kSyncReturns));
    p.request(R::Sync, t);  // a new request starts over
    p.step(in, t += DataPolicy::kTimedMs);
    in.registered = true;
    CHECK(p.step(in, t += 1000) == A::Up);
    // Accepted: a later return brings nothing up.
    p.syncAccepted();
    in.registered = false;
    p.step(in, t += DataPolicy::kTimedMs + 1000);
    in.registered = true;
    CHECK(p.step(in, t += 1000) == A::None);
}

TEST(manual_hold_until_release) {
    DataPolicy p;
    auto in = base();
    in.hub_set = false;  // the console can bring the link up without a hub (bring-up)
    p.request(R::Manual, 0);
    CHECK(p.step(in, 0) == A::Up);
    in.link = LinkState::Up;
    CHECK(p.step(in, 3600000) == A::None);
    p.release();
    CHECK(p.step(in, 3600001) == A::Down);
    CHECK(p.step(in, 3600002) == A::None);  // not repeated at once
}

// The console's reason and the policy agree: a held link is dialled exactly when there is no reason not to.
TEST(why_no_dial_agrees_with_the_policy) {
    CHECK(whyNoDial(false, DataMode::OnDemand, {}, true, false, false) == NoDial::NoHub);
    for (int i = 0; i < 2 * 3 * 4 * 2 * 2 * 2; ++i) {
        int n = i;
        const auto take = [&n](int k) { const int v = n % k; n /= k; return v; };
        const bool silence = take(2);
        const auto mode = DataMode(take(3));
        LinkInputs l;
        l.priority = Priority(take(4));
        l.wifi_enabled = l.wifi_connected = take(2) && !silence;
        const bool registered = take(2), hub = take(2);
        DataPolicy p;
        p.request(R::Manual, 0);
        CHECK(p.held());
        DataInputs in;
        in.mode = silence || !decide(l).lte_allowed ? DataMode::Off : mode;
        in.registered = registered;
        in.hub_set = hub;
        CHECK_EQ(p.step(in, 0) == A::Up, whyNoDial(silence, mode, l, registered, hub, true) == NoDial::None);
    }
}

// D43: only the dial right after the redial skips the pause; one that fails waits as usual.
TEST(a_redial_skips_the_pause_once) {
    DataPolicy p;
    auto in = base(DataMode::Always);
    CHECK(p.step(in, 0) == A::Up);
    in.link = LinkState::Up;
    CHECK(p.step(in, 5000) == A::None);
    p.redialling(30000);
    CHECK(p.step(in, 30250) == A::None);  // not closed yet
    in.link = LinkState::Down;
    CHECK(p.step(in, 30500) == A::Up);
    in.link = LinkState::Failed;
    CHECK(p.step(in, 31000) == A::None);
    CHECK(p.step(in, 30500 + DataPolicy::kRetryMs) == A::Up);
}

// The window a redial opens ends with the session cap, also when the dial never succeeds.
TEST(a_redial_stays_within_the_cap) {
    DataPolicy p;
    auto in = base();
    p.request(R::Sync, 0);
    CHECK(p.step(in, 0) == A::Up);
    in.link = LinkState::Up;
    in.hub_up = true;
    uint32_t t = 0;
    while (t < 280000) CHECK(p.step(in, t += 250) == A::None);
    in.hub_up = false;
    p.redialling(t);
    in.link = LinkState::Down;
    CHECK(p.step(in, t += 250) == A::Up);
    in.link = LinkState::Starting;
    const uint32_t end = 250 + DataPolicy::kMaxSessionMs;  // from the first step that saw the link
    while (t < end - 250) CHECK(p.step(in, t += 250) == A::None);
    CHECK(p.step(in, end) == A::Down);
}

TEST(wraparound) {
    DataPolicy p;
    auto in = base();
    const uint32_t t0 = 0xFFFFFFFFu - 5000;
    p.request(R::Sync, t0);
    CHECK(p.step(in, t0) == A::Up);
    in.link = LinkState::Up;
    CHECK(p.step(in, t0 + 1000) == A::None);
    CHECK(p.step(in, t0 + 30000) == A::None);  // wrapped past zero, still inside the linger
    CHECK(p.step(in, t0 + 1000 + DataPolicy::kLingerMs) == A::Down);
}

int main() { return bothy_test::runAll(); }
