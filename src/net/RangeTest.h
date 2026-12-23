// RangeTest — when Tools > Range test asks, and what came back (D45). Standard C++ only: firmware, simulator and host
// tests (tests/host/test_range_test.cpp).
//
// One question is a Reticulum path request, one answer a path response (console `probe`, D37). The Reticulum core sends a
// path request on every link that is up (rsReticulumLite transport.rs retained_outbound_select: PathRequest => 0x7f), so it
// cannot be kept to LoRa; the answer says which link it came by, and the two are counted apart.
//
// Airtime with the network's parameters (SF 8, 125 kHz, CR 4/5, 18 symbols of preamble; SX1262Timing.h airtimeMs):
//   question  19 header + 48 request + 16 stamp + 1 RNode byte = 84 bytes: 287 ms (92 with an access code: 308 ms)
//   answer    an announce, about 230 bytes: about 0.67 s, on the air of the node that answers
// One question a minute = 0.48% of our airtime, about 1.1% of theirs; 868.0-868.6 MHz allows 1% over an hour. Hence the
// 30 minute limit: at most 30 questions = 8.6 s of ours and 20 s of theirs, 0.24% and 0.56% of the hour. The minute
// between two questions and the 30 in any hour hold across tests, counted from when a
// question is asked, not from when it leaves (its stamp and a busy channel come after): Stop and Start do not reset them (a restart does).
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace bothy::net {

struct RangeAnswer {
    bool answered = false;
    bool lora = false;      // it came over LoRa (else over the hub)
    uint32_t ms = 0;        // round trip
    uint8_t hops = 0;       // 1 = direct
    int16_t rssi = 0;       // dBm and dB of the answer; only with lora
    float snr = 0;
    int64_t utc = 0;        // when it was asked, 0 = the clock was not set
};

enum class RangeEnd : uint8_t { None, Stopped, TimeUp, Silence, LoraDown, HourFull };

struct RangeState {
    bool running = false;
    bool waiting = false;   // a question is out
    RangeEnd end = RangeEnd::None;
    uint16_t asked = 0;     // settled questions: answered or given up
    uint16_t by_lora = 0, by_hub = 0;
    std::vector<RangeAnswer> last;  // newest first, at most RangeTest::kKeep
};

class RangeTest {
public:
    static constexpr uint32_t kEveryMs = 60000;
    static constexpr uint32_t kLimitMs = 30 * 60000;
    static constexpr size_t kKeep = 5;
    static constexpr uint32_t kHourMs = 60 * 60000;
    static constexpr size_t kPerHour = 30;

    void start(uint32_t now) {
        st_ = RangeState{};
        st_.running = true;
        started_ = now;
        due_ = asks_ && now - last(0) < kEveryMs ? last(0) + kEveryMs : now;
        if (hourFull(now)) stop(RangeEnd::HourFull);
    }
    void stop(RangeEnd why) {
        if (!st_.running) return;
        st_.running = st_.waiting = false;
        st_.end = why;
    }
    // True = ask now. `silent`: radio silence.
    bool step(uint32_t now, bool silent, bool lora_ok) {
        if (!st_.running) return false;
        if (silent) stop(RangeEnd::Silence);
        else if (!lora_ok) stop(RangeEnd::LoraDown);
        else if (now - started_ >= kLimitMs) stop(RangeEnd::TimeUp);
        if (!st_.running || st_.waiting || int32_t(now - due_) < 0) return false;
        if (hourFull(now)) {
            stop(RangeEnd::HourFull);
            return false;
        }
        at_[asks_++ % kPerHour] = now;  // also when it is taken back later: it may have been on the air
        due_ = now + kEveryMs;  // from now: a late one must not be followed by an early one
        return true;
    }
    void sent() { st_.waiting = st_.running; }
    // The question never left (the stamp queue was full, or the stamp took too long): not a result.
    void unsent() { st_.waiting = false; }
    // False = nobody waits for it any more.
    bool result(const RangeAnswer& a) {
        if (!st_.waiting) return false;
        st_.waiting = false;
        ++st_.asked;
        if (a.answered) ++(a.lora ? st_.by_lora : st_.by_hub);
        st_.last.insert(st_.last.begin(), a);
        if (st_.last.size() > kKeep) st_.last.resize(kKeep);
        return true;
    }
    const RangeState& state() const { return st_; }

private:
    // The time of the last question, or of one `n` before it.
    uint32_t last(size_t n) const { return at_[(asks_ - 1 - n) % kPerHour]; }
    bool hourFull(uint32_t now) const { return asks_ >= kPerHour && now - last(kPerHour - 1) < kHourMs; }

    RangeState st_;
    uint32_t at_[kPerHour] = {};
    size_t asks_ = 0;  // since the start of the device
    uint32_t started_ = 0, due_ = 0;
};

// One line of /bothy/tools/range.csv. `to`: the first 8 digits of the destination's address, never a name. The position
// is there only when the user switched it on for this test and there was a fix; empty otherwise.
constexpr const char* kRangeHeader = "utc,up_s,to,answered,by,ms,hops,rssi,snr,lat,lon";
inline std::string rangeRow(const RangeAnswer& a, uint32_t up_s, const std::string& to, bool position, double lat, double lon) {
    char row[160], signal[32] = ",", where[40] = ",";
    if (a.answered && a.lora) std::snprintf(signal, sizeof signal, "%d,%.1f", int(a.rssi), double(a.snr));
    if (position) std::snprintf(where, sizeof where, "%.5f,%.5f", lat, lon);
    if (a.answered)
        std::snprintf(row, sizeof row, "%lld,%lu,%s,1,%s,%lu,%u,%s,%s", (long long)a.utc, (unsigned long)up_s, to.substr(0, 8).c_str(),
                      a.lora ? "lora" : "hub", (unsigned long)a.ms, unsigned(a.hops), signal, where);
    else
        std::snprintf(row, sizeof row, "%lld,%lu,%s,0,,,,%s,%s", (long long)a.utc, (unsigned long)up_s, to.substr(0, 8).c_str(), signal, where);
    return row;
}

}  // namespace bothy::net
