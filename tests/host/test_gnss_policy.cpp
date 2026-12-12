// GNSS on demand (D38, src/power/GnssPolicy.h).
#include "check.h"
#include "power/GnssPolicy.h"

using namespace bothy::power;
using P = GnssPolicy;

namespace {
constexpr uint32_t kMin = 60000;
}

TEST(on_at_boot_until_the_clock_is_set) {
    GnssPolicy p;
    GnssInputs in;
    CHECK(p.step(in, 0));
    CHECK(p.why() == P::Why::Sync);
    CHECK(p.step(in, 5 * kMin));
    in.clock_synced = true;
    in.gnss_syncs = 1;
    CHECK(!p.step(in, 6 * kMin));
    CHECK_EQ(p.msUntilNextWindow(6 * kMin), P::kRefreshMs);
}

TEST(sntp_ends_a_sync_window_too) {
    GnssPolicy p;
    GnssInputs in;
    CHECK(p.step(in, 0));
    in.clock_synced = true;  // SNTP over LTE: GNSS never counted a sync
    CHECK(!p.step(in, kMin));
}

TEST(no_clock_backs_off_up_to_the_cap) {
    GnssPolicy p;
    GnssInputs in;
    uint32_t t = 0;
    CHECK(p.step(in, t));
    t += P::kWindowMs;
    CHECK(!p.step(in, t));  // the window timed out
    uint32_t wait = P::kFirstRetryMs;
    for (int i = 0; i < 6; ++i) {
        CHECK(!p.step(in, t + wait - 1));
        t += wait;
        CHECK(p.step(in, t));
        CHECK(p.why() == P::Why::Sync);
        t += P::kWindowMs;
        CHECK(!p.step(in, t));
        wait = wait * 2 > P::kMaxRetryMs ? P::kMaxRetryMs : wait * 2;
    }
    CHECK_EQ(p.msUntilNextWindow(t), P::kMaxRetryMs);
}

TEST(daily_refresh_ends_at_a_new_gnss_sync) {
    GnssPolicy p;
    GnssInputs in;
    in.clock_synced = true;  // set before the first step (SNTP was faster)
    CHECK(p.step(in, 0));    // the boot window is a refresh then
    CHECK(p.why() == P::Why::Refresh);
    in.gnss_syncs = 3;
    CHECK(!p.step(in, kMin));
    CHECK(!p.step(in, kMin + P::kRefreshMs - 1));
    CHECK(p.step(in, kMin + P::kRefreshMs));
    CHECK(p.why() == P::Why::Refresh);
    CHECK(p.step(in, 2 * kMin + P::kRefreshMs));  // no new sync yet
    CHECK(!p.step(in, kMin + P::kRefreshMs + P::kWindowMs));  // timed out: next refresh in a day
    CHECK_EQ(p.msUntilNextWindow(kMin + P::kRefreshMs + P::kWindowMs), P::kRefreshMs);
}

TEST(location_keeps_it_on) {
    GnssPolicy p;
    GnssInputs in;
    in.location_enabled = true;
    in.clock_synced = true;
    in.gnss_syncs = 1;
    CHECK(p.step(in, 0));
    CHECK(p.step(in, 10 * P::kRefreshMs));
    CHECK(p.why() == P::Why::Location);
    in.location_enabled = false;
    in.gnss_syncs = 2;
    CHECK(!p.step(in, 10 * P::kRefreshMs + 1));
}

TEST(time_off_and_location_off_never_on) {
    GnssPolicy p;
    GnssInputs in;
    in.time_enabled = false;
    for (uint32_t t = 0; t < 3 * P::kRefreshMs; t += P::kWindowMs) CHECK(!p.step(in, t));
}

TEST(console_hold) {
    GnssPolicy p;
    GnssInputs in;
    in.clock_synced = true;
    in.gnss_syncs = 1;
    p.step(in, 0);
    in.gnss_syncs = 2;
    CHECK(!p.step(in, kMin));
    p.hold(kMin, 10 * kMin);
    CHECK(p.step(in, 2 * kMin));
    CHECK(p.why() == P::Why::Hold);
    p.hold(3 * kMin, kMin);  // shorter: the longer hold stays
    CHECK(p.step(in, 10 * kMin));
    CHECK(!p.step(in, 11 * kMin));
}

TEST(millis_wrap) {
    GnssPolicy p;
    GnssInputs in;
    const uint32_t t0 = 0xFFFFFFFFu - 2 * kMin;
    CHECK(p.step(in, t0));
    CHECK(p.step(in, t0 + 5 * kMin));  // wrapped past 0
    CHECK(!p.step(in, t0 + P::kWindowMs));
    CHECK(!p.step(in, t0 + P::kWindowMs + P::kFirstRetryMs - 1));
    CHECK(p.step(in, t0 + P::kWindowMs + P::kFirstRetryMs));
}

TEST(console_release) {
    GnssPolicy p;
    GnssInputs in;  // clock not synchronized
    CHECK(p.step(in, 0));  // the window at boot
    p.release(in, 2 * kMin);
    CHECK(!p.step(in, 2 * kMin));
    CHECK(!p.step(in, 2 * kMin + P::kFirstRetryMs - 1));  // the usual back-off, counted from the release
    CHECK(p.step(in, 2 * kMin + P::kFirstRetryMs));
    p.hold(40 * kMin, 10 * kMin);
    p.release(in, 41 * kMin);  // ends a console hold too (and the retry window that was open)
    CHECK(!p.step(in, 41 * kMin));
}

int main() { return bothy_test::runAll(); }
