// `clock set` on the USB console (src/net/ClockCommand.h, D50).
#include "check.h"
#include "net/ClockCommand.h"

using bothy::net::kClockMax;
using bothy::net::kClockMin;
using bothy::net::parseClock;

TEST(good_times) {
    CHECK_EQ(parseClock("1798480000"), int64_t(1798480000));
    CHECK_EQ(parseClock("1767225600"), kClockMin);
    CHECK_EQ(parseClock("4102444799"), kClockMax - 1);
}
TEST(refused) {
    for (const char* bad : {"", "0", "1767225599", "4102444800", "1798480000123", "99999999999999999999999999", "-1798480000",
                            "1798480000 ", " 1798480000", "1798480000.5", "now"})
        CHECK_EQ(parseClock(bad), int64_t(0));
    CHECK_EQ(parseClock(nullptr), int64_t(0));
}

int main() { return bothy_test::runAll(); }
