#pragma once
#include <cstdint>

// BOTHY (2026-12-27): the preamble an RNode uses for these parameters: at least 18 symbols and at least 24 ms (6 ms
// above 30 kbit/s). RNode_Firmware Config.h LORA_PREAMBLE_*, Utilities.h updateBitrate(). At SF 8 / 125 kHz that is 18,
// at SF 7 / 125 kHz it is 24. An SX126x receiver must be set to a preamble at least as long as the sender's: with a fixed 18, most RNode packets at SF 7 went unheard on the device.
namespace RnodePreamble {
inline constexpr long kMinSymbols = 18;
inline long symbols(int sf, uint32_t bandwidthHz, int codingRate4) {
    if (sf < 5 || sf > 12 || !bandwidthHz || codingRate4 < 5) return kMinSymbols;
    const double symbolMs = 1000.0 * double(1u << sf) / bandwidthHz;
    const double bitrate = sf * (4.0 / codingRate4) * 1000.0 / symbolMs;
    const double wanted = (bitrate > 30000 ? 6.0 : 24.0) / symbolMs;
    const long whole = long(wanted);
    const long rounded = whole + (double(whole) < wanted ? 1 : 0);
    return rounded < kMinSymbols ? kMinSymbols : rounded;
}
}  // namespace RnodePreamble
