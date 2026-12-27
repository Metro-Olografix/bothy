// A better copy of the same announce (src/core/protocol/RecentAnnounces.h).
#include "check.h"
#include "protocol/RecentAnnounces.h"
#include <vector>

using handheld::RecentAnnounces;

namespace {
std::vector<uint8_t> announce(uint8_t dest, uint8_t hops, bool relayed, uint8_t body = 7) {
    std::vector<uint8_t> r{uint8_t(relayed ? 0x51 : 0x01), hops};
    if (relayed) r.insert(r.end(), 16, uint8_t(0xA0 + hops));
    r.insert(r.end(), 16, dest); r.push_back(relayed ? 0x0b : 0);
    r.insert(r.end(), 150, body);
    return r;
}
RecentAnnounces::Frame frame(const std::vector<uint8_t>& raw) { RecentAnnounces::Frame f; CHECK(RecentAnnounces::parse(raw.data(), raw.size(), f)); return f; }
}

TEST(a_nearer_copy_wins) {
    RecentAnnounces r;
    const auto far = announce(1, 3, true), near = announce(1, 2, true), direct = announce(1, 0, false);
    r.accepted(frame(far), 1000);
    CHECK(r.better(frame(near), 4, 1500));
    CHECK(r.better(frame(direct), 4, 1500));   // other header, same announce
    CHECK(!r.better(frame(far), 4, 1500));     // as far as the path in use
    CHECK(!r.better(frame(near), 3, 1500));
}

TEST(only_the_same_recent_announce_counts) {
    RecentAnnounces r;
    r.accepted(frame(announce(1, 3, true)), 0xFFFFFF00u);
    CHECK(r.better(frame(announce(1, 1, true)), 4, 0x100));  // the clock wrapped
    CHECK(!r.better(frame(announce(1, 1, true, 8)), 4, 0x100));
    CHECK(!r.better(frame(announce(2, 1, true)), 4, 0x100));
    CHECK(!r.better(frame(announce(1, 1, true)), 4, 0xFFFFFF00u + RecentAnnounces::WindowMs));
}

TEST(the_oldest_entry_makes_room) {
    RecentAnnounces r;
    for (uint8_t d = 1; d <= 9; ++d) r.accepted(frame(announce(d, 3, true)), 100u * d);
    CHECK(!r.better(frame(announce(1, 1, true)), 4, 1000));
    for (uint8_t d = 2; d <= 9; ++d) CHECK(r.better(frame(announce(d, 1, true)), 4, 1000));
}

TEST(other_frames_are_not_announces) {
    RecentAnnounces::Frame f;
    auto raw = announce(1, 1, true);
    raw[0] = 0x52; CHECK(!RecentAnnounces::parse(raw.data(), raw.size(), f));
    raw[0] = 0x51; CHECK(!RecentAnnounces::parse(raw.data(), 30, f));
    CHECK(!RecentAnnounces::parse(nullptr, 0, f));
}

int main() { return bothy_test::runAll(); }
