// Health — the plain-words verdict of Tools > Status (D45): is it working, through what, and what to do if not. Reads the
// Model only; standard C++, host-tested in tests/host/test_health.cpp.
#pragma once

#include <string>
#include <utility>
#include <vector>

#include "Model.h"

namespace bothy::health {

enum class Go : uint8_t { None, Interfaces, Wifi, Lte, Hub, Privacy };  // the Settings page where it is put right

struct Problem {
    std::string what, fix;
    Go go = Go::None;
};

struct Report {
    std::string headline;  // "All working", "No problems", "1 problem"...
    std::string through;   // "Connected by Wi-Fi. LoRa heard 5 min ago."
    std::vector<std::pair<std::string, std::string>> lines;  // LoRa, Wi-Fi, LTE, Hub: always in this order
    std::vector<Problem> problems;
};

constexpr uint32_t kQuietS = 3600;     // LoRa heard nothing for this long: nobody is in range
constexpr uint32_t kListenS = 600;     // after a start, silence means nothing yet
constexpr uint32_t kHubGraceS = 30;    // a hub gets this long to connect after its link came up

// `clock_set`: the wall clock is known.
Report check(const model::Model& m, bool clock_set);

// "good", "fair", "weak". LoRa goes by SNR: SF 8 decodes down to about -10 dB (SX1262 datasheet table 6-1), and RSSI
// says little near the noise. The steps between are Bothy's choice.
const char* loraSignal(float snr);
const char* wifiSignal(int rssi_dbm);
const char* mobileSignal(int bars);  // 0..4, "" = unknown

std::string since(uint32_t seconds);  // "now", "5 min", "3 h"; "never" for model::kNever

}  // namespace bothy::health
