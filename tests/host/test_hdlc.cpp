// Reticulum's TCP framing, receive side (src/core/transport/HdlcDeframer.h).
#include "check.h"
#include "transport/HdlcDeframer.h"

using Frames = std::vector<std::vector<uint8_t>>;

static Frames feed(handheld::HdlcDeframer<8>& d, const std::vector<uint8_t>& in) {
    Frames out;
    for (uint8_t b : in)
        if (const size_t n = d.push(b)) out.emplace_back(d.data(), d.data() + n);
    return out;
}
static Frames feed(const std::vector<uint8_t>& in) {
    handheld::HdlcDeframer<8> d;
    return feed(d, in);
}

TEST(separate_and_shared_delimiters) {
    const Frames want{{1, 2}, {3, 4}, {5}};
    CHECK(feed({0x7E, 1, 2, 0x7E, 0x7E, 3, 4, 0x7E, 0x7E, 5, 0x7E}) == want);
    CHECK(feed({0x7E, 1, 2, 0x7E, 3, 4, 0x7E, 5, 0x7E}) == want);
}
TEST(bytes_before_the_first_flag_are_ignored) { CHECK(feed({9, 9, 0x7E, 1, 0x7E}) == (Frames{{1}})); }
TEST(escapes) {
    CHECK(feed({0x7E, 0x7D, 0x5E, 0x7D, 0x5D, 7, 0x7E}) == (Frames{{0x7E, 0x7D, 7}}));
}
TEST(broken_escapes_drop_the_frame_only) {
    CHECK(feed({0x7E, 1, 0x7D, 0x7E, 2, 0x7E}) == (Frames{{2}}));     // cut in the middle of an escape
    CHECK(feed({0x7E, 1, 0x7D, 0x41, 3, 0x7E, 2, 0x7E}) == (Frames{{2}}));
    CHECK(feed({0x7E, 1, 0x7D, 0x7D, 3, 0x7E, 2, 0x7E}) == (Frames{{2}}));
}
TEST(oversized_frame_is_dropped) {
    CHECK(feed({0x7E, 1, 2, 3, 4, 5, 6, 7, 8, 0x7E}) == (Frames{{1, 2, 3, 4, 5, 6, 7, 8}}));
    CHECK(feed({0x7E, 1, 2, 3, 4, 5, 6, 7, 8, 9, 0x7E, 2, 0x7E}) == (Frames{{2}}));
}
TEST(partial_frames_survive_between_reads_and_not_a_reset) {
    handheld::HdlcDeframer<8> d;
    CHECK(feed(d, {0x7E, 1, 0x7D}).empty());
    CHECK(feed(d, {0x5E, 0x7E}) == (Frames{{1, 0x7E}}));
    CHECK(feed(d, {4, 5}).empty());
    d.reset();
    CHECK(feed(d, {6, 0x7E, 7, 0x7E}) == (Frames{{7}}));
}

int main() { return bothy_test::runAll(); }
