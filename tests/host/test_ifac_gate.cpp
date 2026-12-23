// Interface access codes that the core refuses (src/net/IfacGate.h, 2026-12-24).
#include "check.h"
#include "net/IfacGate.h"

using namespace bothy::net;

constexpr auto B = IfacGate::Blocked;
constexpr auto C = IfacGate::Clear;
constexpr auto K = IfacGate::Coded;

TEST(accepted_settings_are_used) {
    CHECK(ifacGate(true, false, 0, B) == C);
    CHECK(ifacGate(true, false, 0, K) == C);
    CHECK(ifacGate(true, true, 16, B) == K);
    CHECK(ifacGate(true, true, 0, C) == B);  // accepted, but the core reports no code
}
TEST(a_refused_edit_changes_nothing) {
    CHECK(ifacGate(false, true, 8, K) == K);
    CHECK(ifacGate(false, true, 0, C) == C);
}
TEST(a_saved_code_refused_at_boot_keeps_the_interface_closed) {
    CHECK(ifacGate(false, true, 0, B) == B);
    CHECK(ifacGate(false, true, 0, K) == B);  // the code is gone: never clear
}
TEST(an_interface_starts_closed) { CHECK(IfacGate{} == IfacGate::Blocked); }

int main() { return bothy_test::runAll(); }
