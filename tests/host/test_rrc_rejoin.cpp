// Rooms to go back into with an RRC hub (src/net/RrcRejoin.h, D49).
#include "check.h"
#include "net/RrcRejoin.h"

using bothy::net::RrcRejoin;

TEST(kept_across_a_restart) {
    RrcRejoin a;
    CHECK(a.add("40c3"));
    CHECK(a.add("general"));
    CHECK(!a.add("40c3"));
    RrcRejoin b;
    b.load(a.store());
    CHECK_EQ(b.rooms().size(), size_t(2));
    CHECK(b.has("40c3") && b.has("general"));
}
TEST(left_room_is_forgotten) {
    RrcRejoin a;
    a.load("40c3\ngeneral");
    CHECK(a.remove("40c3"));
    CHECK(!a.remove("40c3"));
    CHECK_EQ(a.store(), std::string("general"));
    CHECK(a.remove("general"));
    CHECK(a.store().empty());
}
TEST(bad_stored_data) {
    RrcRejoin a;
    a.load("\n\n40c3\n" + std::string(200, 'x') + "\n40c3\n");
    CHECK_EQ(a.rooms().size(), size_t(1));
    a.load("a\nb\nc\nd\ne\nf\ng\nh\ni\nj");
    CHECK_EQ(a.rooms().size(), RrcRejoin::kMaxRooms);
    CHECK(!a.add("two\nlines"));
    a.load("");
    CHECK(a.rooms().empty());
}

int main() { return bothy_test::runAll(); }
