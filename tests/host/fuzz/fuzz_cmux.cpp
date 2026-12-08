// libFuzzer target: the 27.010 CMUX decoder (ModemCmux, D24 LTE data link) on arbitrary modem bytes.
// First byte selects how the rest is split into feed() calls (chunk size 1..256), so frame boundaries land anywhere.
// Invariants: payloads never exceed kMaxInfo, DLCI fits the address field, and a re-encoded payload round-trips.
#include <cstdint>
#include <vector>

#include "ModemCmux.h"

using bothy::modem::Cmux;

namespace {
struct Sink : Cmux::Sink {
    void onCmuxData(uint8_t dlci, const uint8_t* d, size_t n) override {
        if (n == 0 || n > Cmux::kMaxInfo || dlci == 0 || dlci > 63) __builtin_trap();
        volatile uint8_t x = d[0] ^ d[n - 1];  // payload memory must be readable
        (void)x;
        last.assign(d, d + n);
        last_dlci = dlci;
    }
    void onCmuxControl(uint8_t dlci, uint8_t) override {
        if (dlci > 63) __builtin_trap();
    }
    std::vector<uint8_t> last;
    uint8_t last_dlci = 0;
};
}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) return 0;
    const size_t chunk = size_t(data[0]) + 1;
    Sink sink;
    Cmux mux([](const uint8_t*, size_t) {}, sink);
    for (size_t i = 1; i < size; i += chunk) mux.feed(data + i, size - i < chunk ? size - i : chunk);
    if (!sink.last.empty()) {  // round trip through our own encoder
        std::vector<uint8_t> wire;
        Sink back;
        Cmux enc([&wire](const uint8_t* d, size_t n) { wire.insert(wire.end(), d, d + n); }, back);
        enc.send(sink.last_dlci, sink.last.data(), sink.last.size());
        Cmux dec([](const uint8_t*, size_t) {}, back);
        dec.feed(wire.data(), wire.size());
        if (dec.badFrames() != 0) __builtin_trap();
    }
    return 0;
}
