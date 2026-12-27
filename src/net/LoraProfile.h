#pragma once
// The LoRa network Bothy is on (D46): a known profile, or parameters typed by the user. Every node of a LoRa segment must
// share frequency, bandwidth and SF. The coding rate travels in the explicit header, so a different one is still heard.
// TX power and preamble are not part of them. The core stores the parameters, not which profile they
// are. Standard C++ only.
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>

namespace bothy::net {

struct LoraParams {
    uint32_t hz = 868000000;  // D9
    uint32_t bw_hz = 125000;
    uint8_t sf = 8;
    uint8_t cr = 5;  // denominator: 5 = 4/5
    constexpr bool operator==(const LoraParams& o) const {
        return hz == o.hz && bw_hz == o.bw_hz && sf == o.sf && cr == o.cr;
    }
    constexpr bool operator!=(const LoraParams& o) const { return !(*this == o); }
};

struct LoraProfile {
    const char* name;
    LoraParams radio;
    const char* rule;  // EU limit of its channel (docs/07), shown next to the transmit power
};

inline constexpr LoraProfile kLoraProfiles[] = {
    // The default, D9/D16. The same values as LORA_DEFAULT_* (checked in FirmwareBackend.cpp).
    {"Abruzzo Off-Grid", {868000000, 125000, 8, 5},
     "EU rules: 868.0-868.6 MHz allows 25 mW ERP (about 14 dBm) at 1% duty cycle, and this network's channel also "
     "extends below that band. 22 dBm is above the limit; lower it if you need to comply."},
    // The Berlin/Hamburg consensus for 40C3 (owner, 2026-12-27). It did not name a coding rate: 4/5 is assumed.
    {"40C3 (Berlin/Hamburg)", {869475000, 125000, 7, 5},
     "EU rules: 869.4-869.65 MHz allows 500 mW ERP (about 27 dBm) at 10% duty cycle."},
};
inline constexpr uint8_t kLoraProfileCount = sizeof kLoraProfiles / sizeof kLoraProfiles[0];
inline constexpr uint8_t kLoraManual = 0xFF;  // parameters that are no profile

// What can be typed by hand. The band is the hardware's (868 MHz radio and antenna) and the core's EU868 one.
inline constexpr uint32_t kLoraMinHz = 863000000, kLoraMaxHz = 870000000;
inline constexpr uint32_t kLoraBandwidths[] = {62500, 125000, 250000, 500000};
inline constexpr uint8_t kLoraMinSf = 5, kLoraMaxSf = 12, kLoraMinCr = 5, kLoraMaxCr = 8;

inline uint8_t loraProfileOf(const LoraParams& p) {
    for (uint8_t i = 0; i < kLoraProfileCount; ++i)
        if (kLoraProfiles[i].radio == p) return i;
    return kLoraManual;
}

inline const char* loraProfileName(const LoraParams& p) {
    const uint8_t i = loraProfileOf(p);
    return i < kLoraProfileCount ? kLoraProfiles[i].name : "Manual";
}

// "869.475" or "869,475" (MHz, up to six decimals) to Hz; 0 = not a number.
inline uint32_t parseMHz(const std::string& text) {
    uint32_t whole = 0, frac = 0;
    int digits = 0, decimals = -1;
    for (char c : text) {
        if (c == ' ') continue;
        if ((c == '.' || c == ',') && decimals < 0) {
            decimals = 0;
        } else if (c < '0' || c > '9') {
            return 0;
        } else if (decimals < 0) {
            if (++digits > 4) return 0;
            whole = whole * 10 + uint32_t(c - '0');
        } else {
            if (++decimals > 6) return 0;
            frac = frac * 10 + uint32_t(c - '0');
        }
    }
    if (!digits || whole > 4000) return 0;
    for (int i = decimals < 0 ? 0 : decimals; i < 6; ++i) frac *= 10;
    return whole * 1000000 + frac;
}

// The shortest form with at least three decimals: "869.475", "869.4375".
inline std::string mhzText(uint32_t hz) {
    char s[32];
    std::snprintf(s, sizeof s, "%lu.%06lu", (unsigned long)(hz / 1000000), (unsigned long)(hz % 1000000));
    std::string t = s;
    for (int i = 0; i < 3 && t.back() == '0'; ++i) t.pop_back();
    return t;
}

inline std::string khzText(uint32_t hz) {
    char s[32];
    std::snprintf(s, sizeof s, "%g kHz", hz / 1e3);
    return s;
}

// nullptr = fine, else what is wrong. The whole channel must be inside the band.
inline const char* loraProblem(const LoraParams& p) {
    if (p.hz < kLoraMinHz + p.bw_hz / 2 || p.hz > kLoraMaxHz - p.bw_hz / 2)
        return "The whole channel must be inside 863-870 MHz";
    bool known = false;
    for (uint32_t bw : kLoraBandwidths) known |= bw == p.bw_hz;
    if (!known) return "Unknown bandwidth";
    if (p.sf < kLoraMinSf || p.sf > kLoraMaxSf) return "The spreading factor must be 5-12";
    if (p.cr < kLoraMinCr || p.cr > kLoraMaxCr) return "The coding rate must be 4/5-4/8";
    return nullptr;
}

inline std::string loraSummary(const LoraParams& p) {
    return mhzText(p.hz) + " MHz, BW " + khzText(p.bw_hz) + ", SF " + std::to_string(p.sf) + ", CR 4/" +
           std::to_string(p.cr);
}

}  // namespace bothy::net
