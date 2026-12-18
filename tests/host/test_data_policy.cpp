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
    p.request(R::Send, 1000);
    CHECK(p.step(in, 2000) == A::None);
    in.queued = 0;  // LoRa sent it within the grace period
    CHECK(p.step(in, 1000 + DataPolicy::kSendGraceMs) == A::None);
    CHECK(!p.wantUp());
}

TEST(send_brings_lte_up_after_grace_then_lingers) {
    DataPolicy p;
    auto in = base();
    in.queued = 1;
    p.request(R::Send, 0);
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

TEST(no_hub_no_on_demand) {
    DataPolicy p;
    auto in = base();
    in.hub_set = false;
    in.queued = 1;
    p.request(R::Send, 0);
    p.request(R::Sync, 0);
    CHECK(p.step(in, DataPolicy::kSendGraceMs) == A::None);
}

TEST(sync_comes_up_at_once_and_resyncs_on_connect) {
    DataPolicy p;
    auto in = base();
    p.request(R::Sync, 100);
    CHECK(p.step(in, 200) == A::Up);
    CHECK(p.takeSyncOnConnect());
    CHECK(!p.takeSyncOnConnect());
}

TEST(session_cap_stops_a_stuck_queue) {
    DataPolicy p;
    auto in = base();
    in.queued = 3;  // peer unreachable: stays queued forever
    p.request(R::Send, 0);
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
}

TEST(timer_session) {
    DataPolicy p;
    auto in = base();
    p.setInterval(15, 0);
    CHECK(p.step(in, 15 * 60000 - 1) == A::None);
    CHECK(p.step(in, 15 * 60000) == A::Up);
    CHECK(p.takeSyncOnConnect());
    in.link = LinkState::Up;
    CHECK(p.step(in, 15 * 60000 + DataPolicy::kTimedMs + 1) == A::Down);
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

TEST(wraparound) {
    DataPolicy p;
    auto in = base();
    const uint32_t t0 = 0xFFFFFFFFu - 5000;
    p.request(R::Sync, t0);
    CHECK(p.step(in, t0) == A::Up);
    in.link = LinkState::Up;
    CHECK(p.step(in, t0 + 30000) == A::None);  // wrapped past zero, still inside the linger
    CHECK(p.step(in, t0 + DataPolicy::kLingerMs + 1) == A::Down);
}

TEST(foreground_stream_demand_without_hub_and_release) {
    DataPolicy p;auto in=base();in.hub_set=false;in.utility_active=true;
    CHECK(p.step(in,0)==A::Up);
    in.link=LinkState::Up;CHECK(p.step(in,3600000)==A::None);
    in.utility_active=false;CHECK(p.step(in,3600001)==A::Down);
}
TEST(foreground_stream_demand_never_overrides_off_or_registration) {
    DataPolicy p;auto in=base();in.hub_set=false;in.utility_active=true;
    in.mode=DataMode::Off;CHECK(p.step(in,0)==A::None);
    in.link=LinkState::Up;CHECK(p.step(in,1)==A::Down);
    in.link=LinkState::Down;in.mode=DataMode::OnDemand;in.registered=false;
    CHECK(p.step(in,2)==A::None);
    in.registered=true;CHECK(p.step(in,3)==A::Up);
}
int main() { return bothy_test::runAll(); }
