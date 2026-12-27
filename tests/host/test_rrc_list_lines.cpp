// The room list of an RRC hub in separate notices (src/core/protocol/RrcListLines.h).
#include "check.h"
#include "protocol/RrcListLines.h"
#include <string>

using handheld::rrc::ListLines;

namespace {
bool take(ListLines& l, const std::string& s, uint64_t now) { return l.take(reinterpret_cast<const uint8_t*>(s.data()), s.size(), now); }
}

TEST(lines_become_one_list) {
    ListLines l;
    CHECK(!take(l, "  early - no header yet", 0));
    CHECK(take(l, "Registered public rooms:", 1000));
    CHECK(take(l, "  40c3 - congress", 1300));
    CHECK(!take(l, "Welcome to the hub", 1400));  // another notice in between
    CHECK(take(l, "  general", 4000));
    CHECK(!l.complete(7999));
    CHECK(l.complete(8000));
    CHECK_EQ(std::string(l.finish()), std::string("Registered public rooms:\n  40c3 - congress\n  general\n"));
    CHECK(!l.active());
    CHECK(!take(l, "  late", 9000));
}

TEST(a_list_in_one_message_is_not_taken) {
    ListLines l;
    CHECK(!take(l, "Registered public rooms:\n  40c3\n  general", 0));
    CHECK(!l.active());
}

TEST(a_new_header_starts_again) {
    ListLines l;
    take(l, "Registered public rooms:", 0); take(l, "  old", 1);
    take(l, "Registered public rooms:", 2); take(l, "  new", 3);
    CHECK_EQ(std::string(l.finish()), std::string("Registered public rooms:\n  new\n"));
}

TEST(a_long_list_says_how_much_is_missing) {
    ListLines l;
    take(l, "Registered public rooms:", 0);
    for (int i = 0; i < 100; ++i) CHECK(take(l, "  room" + std::to_string(i) + " - " + std::string(80, 'x'), 1));
    const std::string all(l.finish());
    CHECK(all.size() <= ListLines::Capacity);
    size_t kept = 0;
    for (size_t at = 0; (at = all.find("\n  room", at)) != all.npos; ++at) ++kept;
    CHECK(kept > 10);
    CHECK_EQ(all.substr(all.rfind('\n') + 1), "(+" + std::to_string(100 - kept) + " more)");
}

int main() { return bothy_test::runAll(); }
