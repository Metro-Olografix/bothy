// The range test of Tools (D45, src/net/RangeTest.h).
#include "check.h"
#include "net/RangeTest.h"

using namespace bothy::net;

namespace {
RangeAnswer lora(uint32_t ms = 3000) {
    RangeAnswer a;
    a.answered = a.lora = true;
    a.ms = ms;
    a.hops = 1;
    a.rssi = -101;
    a.snr = -2.5f;
    return a;
}
}  // namespace

TEST(one_question_a_minute_for_30_minutes) {
    RangeTest t;
    CHECK(!t.step(0, false, true));
    t.start(1000);
    uint32_t asked = 0, last = 0, gap = UINT32_MAX;
    for (uint32_t now = 1000; now < 3 * RangeTest::kLimitMs; now += 250) {
        if (t.step(now, false, true)) {
            if (asked) gap = now - last < gap ? now - last : gap;
            last = now;
            ++asked;
            t.sent();
            t.result(lora());
        }
    }
    CHECK_EQ(asked, 30u);  // the airtime in RangeTest.h counts on it
    CHECK(gap >= RangeTest::kEveryMs);
    CHECK(!t.state().running);
    CHECK(t.state().end == RangeEnd::TimeUp);
    CHECK_EQ(t.state().by_lora, 30);
    CHECK_EQ(t.state().last.size(), RangeTest::kKeep);
}
TEST(waits_for_the_answer) {
    RangeTest t;
    t.start(0);
    CHECK(t.step(0, false, true));
    t.sent();
    CHECK(!t.step(2 * RangeTest::kEveryMs, false, true));
    CHECK(t.result(RangeAnswer{}));
    CHECK_EQ(t.state().asked, 1);
    CHECK_EQ(t.state().by_lora, 0);
    // Late: the next one is a full minute after this one, not at once.
    CHECK(t.step(2 * RangeTest::kEveryMs, false, true));
    CHECK(!t.step(2 * RangeTest::kEveryMs + 30000, false, true));
}
TEST(a_question_that_never_left_is_not_a_miss) {
    RangeTest t;
    t.start(0);
    CHECK(t.step(0, false, true));
    t.sent();
    t.unsent();
    CHECK_EQ(t.state().asked, 0);
    CHECK(!t.step(1000, false, true));
    CHECK(t.step(RangeTest::kEveryMs, false, true));
}
TEST(silence_radio_failure_and_stop_end_it) {
    RangeTest t;
    t.start(0);
    CHECK(!t.step(0, true, true));
    CHECK(t.state().end == RangeEnd::Silence);
    t.start(0);
    CHECK(!t.step(0, false, false));
    CHECK(t.state().end == RangeEnd::LoraDown);
    CHECK(!t.step(0, false, true));  // it does not come back by itself
    t.start(0);
    CHECK(t.step(0, false, true));
    t.sent();
    t.stop(RangeEnd::Stopped);
    CHECK(!t.result(lora()));  // too late
    CHECK_EQ(t.state().asked, 0);
}
TEST(stop_and_start_do_not_ask_sooner) {
    RangeTest t;
    uint32_t asked = 0, last = 0;
    for (uint32_t now = 5000; now < 10 * 60000; now += 1000) {
        t.start(now);  // the button, once a second
        if (!t.step(now, false, true)) continue;
        if (asked) CHECK(now - last >= RangeTest::kEveryMs);
        last = now;
        ++asked;
        t.sent();
        t.stop(RangeEnd::Stopped);
    }
    CHECK_EQ(asked, 10u);
}
TEST(thirty_questions_in_any_hour) {
    RangeTest t;
    std::vector<uint32_t> at;
    for (uint32_t now = 0; now < 5 * RangeTest::kHourMs; now += 1000) {
        if (!t.state().running) t.start(now);
        if (!t.step(now, false, true)) continue;
        at.push_back(now);
        t.sent();
        t.result(lora());
    }
    CHECK_EQ(at.size(), size_t(150));
    for (size_t i = RangeTest::kPerHour; i < at.size(); ++i) CHECK(at[i] - at[i - RangeTest::kPerHour] >= RangeTest::kHourMs);
    t = RangeTest{};
    for (uint32_t now = 0; now < RangeTest::kLimitMs + 1000; now += 1000) {
        if (!now) t.start(now);
        if (t.step(now, false, true)) t.unsent();
    }
    t.start(RangeTest::kLimitMs + 2000);
    CHECK(!t.state().running);
    CHECK(t.state().end == RangeEnd::HourFull);
}
TEST(hub_answers_are_counted_apart) {
    RangeTest t;
    t.start(0);
    t.step(0, false, true);
    t.sent();
    RangeAnswer a = lora();
    a.lora = false;
    t.result(a);
    CHECK_EQ(t.state().by_lora, 0);
    CHECK_EQ(t.state().by_hub, 1);
}
TEST(rows) {
    const std::string to = "a1b2c3d4e5f60718293a4b5c6d7e8f90";
    RangeAnswer a = lora();
    a.utc = 1800000000;
    CHECK_EQ(rangeRow(a, 60, to, false, 42.123456, 14.2), std::string("1800000000,60,a1b2c3d4,1,lora,3000,1,-101,-2.5,,"));
    CHECK_EQ(rangeRow(a, 60, to, true, 42.123456, 14.2), std::string("1800000000,60,a1b2c3d4,1,lora,3000,1,-101,-2.5,42.12346,14.20000"));
    a.lora = false;
    CHECK_EQ(rangeRow(a, 60, to, false, 0, 0), std::string("1800000000,60,a1b2c3d4,1,hub,3000,1,,,,"));
    CHECK_EQ(rangeRow(RangeAnswer{}, 60, to, false, 0, 0), std::string("0,60,a1b2c3d4,0,,,,,,,"));
}

int main() { return bothy_test::runAll(); }
