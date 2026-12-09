// One action per press of a touch key (src/ui/TouchKeyFilter.h, owner report 2026-12-10: back counted twice).
#include <cstdint>
#include <initializer_list>

#include "check.h"
#include "ui/TouchKeyFilter.h"

using bothy::ui::TouchKeyFilter;

namespace {

// The firmware's pollTouch: drain what the controller has waiting, then tell the filter the poll is over.
struct Report {
    bool key;
    uint8_t id;
    bool down;
};
int poll(TouchKeyFilter& f, uint32_t now, std::initializer_list<Report> waiting) {
    int presses = 0;
    for (const Report& r : waiting) {
        if (r.key) presses += f.key(r.id, r.down, now) ? 1 : 0;
        else f.other(now);
    }
    if (waiting.size() == 0) f.idle(now);
    return presses;
}
constexpr Report kDown0{true, 0, true}, kUp0{true, 0, false}, kEmpty{false, 0, false};

}  // namespace

TEST(a_held_key_acts_once) {
    TouchKeyFilter f;
    int n = poll(f, 1000, {kDown0});
    for (uint32_t t = 1010; t < 1200; t += 10) n += poll(f, t, {kDown0});  // repeats while the finger is there
    n += poll(f, 1200, {kUp0});
    CHECK_EQ(n, 1);
    CHECK(!f.held(0));
}

// The bug: back redraws a page, the loop is away for 500 ms, and the same press is still being reported.
TEST(a_stalled_loop_does_not_repeat_the_press) {
    TouchKeyFilter f;
    int n = poll(f, 1000, {kDown0});
    n += poll(f, 1500, {kDown0});  // first poll after the redraw: a repeat of the same press
    n += poll(f, 1510, {kDown0});
    n += poll(f, 1520, {kUp0});
    CHECK_EQ(n, 1);
}

TEST(a_stalled_loop_with_a_stale_report_and_the_finger_gone) {
    TouchKeyFilter f;
    int n = poll(f, 1000, {kDown0});
    n += poll(f, 1600, {kDown0});  // the controller kept its last report until it was read
    n += poll(f, 1610, {});
    n += poll(f, 2000, {});        // silence: the release was missed
    CHECK_EQ(n, 1);
    CHECK(!f.held(0));
    n += poll(f, 2100, {kDown0});  // the next real press acts
    CHECK_EQ(n, 2);
}

TEST(a_report_without_keys_between_repeats_is_not_a_second_press) {
    TouchKeyFilter f;
    int n = poll(f, 1000, {kDown0});
    n += poll(f, 1010, {kEmpty});
    n += poll(f, 1020, {kDown0});
    n += poll(f, 1030, {kUp0});
    CHECK_EQ(n, 1);
}

TEST(two_real_presses_act_twice) {
    TouchKeyFilter f;
    int n = poll(f, 1000, {kDown0});
    n += poll(f, 1100, {kUp0});
    n += poll(f, 1400, {kDown0});
    n += poll(f, 1500, {kUp0});
    CHECK_EQ(n, 2);
}

TEST(keys_do_not_block_each_other) {
    TouchKeyFilter f;
    int n = poll(f, 1000, {kDown0});
    n += poll(f, 1050, {kUp0});
    n += poll(f, 1100, {Report{true, 2, true}});
    CHECK_EQ(n, 2);
    CHECK(!f.key(7, true, 1200));  // an id the panel does not have
}

TEST(the_clock_wrapping_does_not_block_a_press) {
    TouchKeyFilter f;
    int n = poll(f, 0xFFFFFF00u, {kDown0});
    n += poll(f, 0xFFFFFF80u, {kUp0});
    n += poll(f, 0x00000100u, {kDown0});  // 512 ms later, across the wrap
    CHECK_EQ(n, 2);
}

int main() { return bothy_test::runAll(); }
