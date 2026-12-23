// One restart or power off at a time (src/boards/tdeckmax/app/ShutdownRequest.h, review 2026-12-24).
#include "app/ShutdownRequest.h"
#include "check.h"

using bothy::fw::ShutdownRequest;

TEST(the_latest_choice_wins) {
    ShutdownRequest r;
    const uint32_t id = r.begin(true, 0);  // power off
    CHECK(id && !r.ready());
    CHECK(r.late(20000, 20000) && !r.late(30000, 20000));
    CHECK(r.begin(false, 31000) == 0);     // dismissed, then Restart
    CHECK(r.done(id, true));
    CHECK(r.ready() && !r.off());
}

TEST(a_late_answer_does_not_change_a_forced_choice) {
    ShutdownRequest r;
    const uint32_t id = r.begin(true, 0);
    r.now(false);
    CHECK(!r.done(id, true) && r.ready() && !r.off());
    CHECK(!r.done(id, false) && r.ready());
    CHECK(r.begin(true, 5) == 0 && !r.off());
}

TEST(after_a_failure_only_the_new_request_counts) {
    ShutdownRequest r;
    const uint32_t a = r.begin(true, 0);
    CHECK(r.done(a, false) && !r.active());
    const uint32_t b = r.begin(false, 10);
    CHECK(b && b != a);
    CHECK(!r.done(a, true) && !r.ready());
    CHECK(r.done(b, true) && r.ready() && !r.off());
    r.taken();
    CHECK(!r.active());
}

int main() { return bothy_test::runAll(); }
