// The probe of the console and of Tools > Range test (D45, src/core/protocol/ProbeWatch.h).
#include "check.h"
#include "protocol/ProbeWatch.h"

#include <vector>

using handheld::ProbeWatch;
using Bytes = std::vector<uint8_t>;

namespace {
Bytes fill(uint8_t v) { return Bytes(16, v); }
Bytes request(const Bytes& dest, const Bytes& tag, bool stamped = true) {
    Bytes f{0x08, 0};
    auto add = [&](const Bytes& b) { f.insert(f.end(), b.begin(), b.end()); };
    add(fill(0x6B)), f.push_back(0), add(dest), add(fill(0xEE)), add(tag);
    if (stamped) add(fill(0x55));
    return f;
}
Bytes announce(const Bytes& dest, uint8_t context, uint8_t hops, bool relayed) {
    Bytes f{uint8_t(relayed ? 0x51 : 0x01), hops};
    if (relayed) f.insert(f.end(), 16, 0xAB);
    f.insert(f.end(), dest.begin(), dest.end());
    f.push_back(context);
    f.insert(f.end(), 170, 0x33);
    return f;
}
const Bytes A = fill(1), B = fill(2), T1 = fill(0x11), T2 = fill(0x22);
}  // namespace

TEST(only_our_own_request_counts) {
    ProbeWatch w;
    CHECK_EQ(w.markOf(request(A, T1).data(), 83), 0);
    w.begin(A.data(), T1.data());
    const auto ours = request(A, T1), bare = request(A, T1, false), other = request(A, T2);
    CHECK(w.markOf(ours.data(), ours.size()) == w.mark() && w.mark());
    CHECK(w.markOf(bare.data(), bare.size()) == w.mark());
    CHECK_EQ(w.markOf(other.data(), other.size()), 0);  // same destination, somebody else's question
    CHECK_EQ(w.markOf(ours.data(), 60), 0);
    w.sent(0, true, 100);
    CHECK(!w.sentOn(true));
    w.sent(w.mark(), true, 100);
    CHECK(w.sentOn(true) && !w.sentOn(false));
}
TEST(cancelled_requests_never_go_out) {
    ProbeWatch w;
    w.begin(A.data(), T1.data());
    const uint8_t queued = w.mark();
    CHECK(w.live(queued) && w.live(0));
    w.cancel();
    CHECK(!w.live(queued) && w.live(0));  // it waited for the radio
    const auto late = request(A, T1);     // its stamp was still being made
    CHECK(!w.live(w.markOf(late.data(), late.size())));
    w.begin(A.data(), T2.data());
    CHECK(!w.live(queued));
    CHECK(!w.live(w.markOf(late.data(), late.size())));
    w.sent(queued, true, 5);
    CHECK(!w.sentOn(true));
    const auto next = request(A, T2);
    CHECK(w.live(w.markOf(next.data(), next.size())));
}
TEST(cancelled_from_another_task) {
    ProbeWatch w;
    w.begin(A.data(), T1.data(), 7);
    const uint8_t mark = w.mark();
    w.requestCancel(6);  // an earlier question
    CHECK(w.live(mark) && !w.cancelRequested());
    w.requestCancel(7);
    CHECK(!w.live(mark) && w.cancelRequested());  // at once, before the owner has looked
    CHECK(w.live(0));
    w.begin(A.data(), T2.data(), 7);  // cancelled before it began
    CHECK(!w.live(w.mark()));
    w.begin(A.data(), T2.data(), 8);
    CHECK(w.live(w.mark()));
    w.begin(A.data(), T2.data());     // the console's
    CHECK(w.live(w.mark()));
}
TEST(a_settled_probe_retires_its_other_copy) {
    ProbeWatch w;
    w.begin(A.data(), T1.data(), 1);
    const auto held = request(A, T1);  // the hub's copy, under backpressure
    w.sent(w.mark(), true, 100);
    w.cancel();
    CHECK(!w.live(w.markOf(held.data(), held.size())));
}
TEST(marks_are_never_the_dead_one) {
    ProbeWatch w;
    for (int i = 0; i < 1000; ++i) {
        w.begin(A.data(), T1.data());
        CHECK(w.mark() != 0 && w.mark() != 255);
    }
}
TEST(the_answer_and_its_own_signal) {
    ProbeWatch w;
    w.begin(A.data(), T1.data());
    const auto yes = announce(A, 0x0B, 1, true);
    w.announce(yes.data(), yes.size(), true, 50, -80, 9);
    CHECK(!w.heardOn(true).heard);  // before our request left: not an answer to it
    w.sent(w.mark(), true, 100);
    const auto plain = announce(A, 0, 0, false), stranger = announce(B, 0x0B, 0, false);
    w.announce(plain.data(), plain.size(), true, 200, -50, 10);
    w.announce(stranger.data(), stranger.size(), true, 300, -51, 10);
    w.announce(yes.data(), yes.size(), false, 400, 0, 0);  // over a link it did not leave by
    CHECK(!w.heardOn(true).heard && !w.heardOn(false).heard);
    w.announce(yes.data(), yes.size(), true, 2100, -101, -2.5f);
    w.announce(yes.data(), yes.size(), true, 3100, -60, 12);  // a second copy changes nothing
    const auto& h = w.heardOn(true);
    CHECK(h.heard);
    CHECK_EQ(h.ms, 2000u);
    CHECK_EQ(h.hops, 2);
    CHECK_EQ(h.rssi, -101);
}
TEST(links_are_kept_apart) {
    ProbeWatch w;
    w.begin(A.data(), T1.data());
    w.sent(w.mark(), false, 100);
    w.sent(w.mark(), true, 1000);
    const auto direct = announce(A, 0x0B, 0, false);
    w.announce(direct.data(), direct.size(), false, 300, 0, 0);
    CHECK(w.heardOn(false).heard && !w.heardOn(true).heard);
    w.announce(direct.data(), direct.size(), true, 4000, -90, 3);
    CHECK_EQ(w.heardOn(false).ms, 200u);
    CHECK_EQ(w.heardOn(true).ms, 3000u);
}

int main() { return bothy_test::runAll(); }
