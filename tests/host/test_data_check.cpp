// The data DLCI is proven to be in command mode before the next dial (src/modem/ModemDataCheck.h).
#include <string>

#include "ModemDataCheck.h"
#include "check.h"

using bothy::modem::DataModeCheck;
using A = DataModeCheck::Act;

namespace {
// What the modem does with each act: `cure` is the first act that brings it back to command mode.
std::string run(A cure, uint32_t* escape_guard = nullptr, bool in_call = false, uint32_t for_ms = 60000) {
    DataModeCheck c;
    std::string log;
    bool command = cure == A::None;
    uint32_t esc = 0;
    c.begin(1000);
    for (uint32_t t = 1000; t < 1000 + for_ms; t += 50) {
        const A a = c.tick(t, in_call);
        if (a == cure && a != A::None) command = true;
        switch (a) {
            case A::None: break;
            case A::At: log += 'a'; if (command) c.onFinal(true); break;
            case A::Escape: log += '+'; esc = t; c.onFinal(true); break;  // its OK is not the answer to an AT
            case A::Hangup:
                log += 'h';
                if (escape_guard) *escape_guard = t - esc;
                if (command) c.onFinal(false);  // ERROR ends the wait too
                break;
            case A::Reopen: log += 'r'; if (command) c.reopened(); break;
            case A::Confirmed: return log + 'C';
            case A::Failed: return log + 'F';
        }
    }
    return log;
}
}  // namespace

TEST(command_mode_is_confirmed_with_one_at) { CHECK_EQ(run(A::None), std::string("aC")); }

TEST(escape_then_hangup) {
    uint32_t guard = 0;
    CHECK_EQ(run(A::Escape, &guard), std::string("aa+haC"));
    CHECK(guard >= 1000);
}

TEST(reopened_channel) { CHECK_EQ(run(A::Reopen), std::string("aa+haaraC")); }

TEST(nothing_helps) { CHECK_EQ(run(A::Failed), std::string("aa+haaraaF")); }

TEST(a_call_is_not_hung_up) { CHECK_EQ(run(A::Escape, nullptr, true), std::string("aa")); }

TEST(ok_before_the_first_at_proves_nothing) {
    DataModeCheck c;
    c.begin(0);
    c.onFinal(true);  // late answer to something else
    CHECK(c.tick(100, false) == A::None);
    CHECK(c.tick(DataModeCheck::kSettleMs, false) == A::At);
    c.onFinal(false);
    CHECK(c.tick(DataModeCheck::kSettleMs + 10, false) == A::None);
}

int main() { return bothy_test::runAll(); }
