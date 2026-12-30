// The time given on the USB console: `clock set <unix seconds>` (D50). Standard C++ only
// (tests/host/test_clock_command.cpp).
#pragma once

#include <cstdint>

namespace bothy::net {

constexpr int64_t kClockMin = 1767225600;  // 2026-01-01: earlier than this firmware is a mistake
constexpr int64_t kClockMax = 4102444800;  // 2100-01-01: also catches milliseconds

// UTC seconds, or 0 if `text` is not a plausible time. Digits only.
inline int64_t parseClock(const char* text) {
    if (!text || !*text) return 0;
    int64_t value = 0;
    for (const char* p = text; *p; ++p) {
        if (*p < '0' || *p > '9' || value > kClockMax) return 0;
        value = value * 10 + (*p - '0');
    }
    return value >= kClockMin && value < kClockMax ? value : 0;
}

}  // namespace bothy::net
