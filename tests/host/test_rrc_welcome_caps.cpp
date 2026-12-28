// Capabilities in an RRC hub's WELCOME (src/core/protocol/RrcWelcomeCaps.h).
#include "check.h"
#include "protocol/RrcWelcomeCaps.h"

#include <cstdint>
#include <vector>

using handheld::rrc::CapProveMine;
using handheld::rrc::WelcomeCaps;

namespace {
using Bytes = std::vector<uint8_t>;
bool proves(const Bytes& b) { return WelcomeCaps::has(b.data(), b.size(), CapProveMine); }
// {0: "hub", 1: "0.6", 2: {1: true, 2: true, 65: <v>, 66: true}, 3: {0: 32, 2: 350}}
Bytes metro(uint8_t v) {
    return {0xa4, 0x00, 0x63, 'h', 'u', 'b', 0x01, 0x63, '0', '.', '6', 0x02, 0xa4, 0x01, 0xf5, 0x02, 0xf5,
            0x18, 0x41, v, 0x18, 0x42, 0xf5, 0x03, 0xa2, 0x00, 0x18, 0x20, 0x02, 0x19, 0x01, 0x5e};
}
}  // namespace

TEST(hub_with_proofs) { CHECK(proves(metro(0xf5))); }
TEST(capability_switched_off) { CHECK(!proves(metro(0xf4))); }
TEST(original_rrcd_has_none) {
    CHECK(!proves({0xa2, 0x00, 0x63, 'h', 'u', 'b', 0x02, 0xa2, 0x01, 0xf5, 0x02, 0xf5}));
    CHECK(!proves({0xa1, 0x00, 0x63, 'h', 'u', 'b'}));  // no capabilities at all
}
TEST(limits_are_not_capabilities) { CHECK(!proves({0xa1, 0x03, 0xa1, 0x18, 0x41, 0xf5})); }
TEST(every_cut_body_is_refused) {
    const Bytes full = metro(0xf5);
    CHECK(!WelcomeCaps::has(nullptr, 0, CapProveMine));
    for (size_t n = 0; n < 20; ++n) CHECK(!proves(Bytes(full.begin(), full.begin() + long(n))));
}
TEST(hostile_lengths) {
    CHECK(!proves({0xa1, 0x00, 0x7b, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff}));
    CHECK(!proves({0xa1, 0x00, 0xbb, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0x00}));
    CHECK(!proves({0xa1, 0x00, 0x81, 0x81, 0x81, 0x81, 0x81, 0x81, 0x81, 0x00}));  // too deep
}

int main() { return bothy_test::runAll(); }
