// UTC from UBX-NAV-TIMEUTC before a position fix (src/core/hal/UbxTime.h, 2026-12-09).
#include "check.h"
#include "hal/UbxTime.h"

#include <cstring>
#include <vector>

using namespace handheld::gnss;

namespace {
// A NAV-TIMEUTC frame: 2026-12-09 15:50:37 UTC with the given validity flags and accuracy.
std::vector<uint8_t> frame(uint8_t flags, uint32_t accuracyNs) {
    std::vector<uint8_t> p(20, 0);
    for (int i = 0; i < 4; ++i) p[4 + i] = uint8_t(accuracyNs >> (8 * i));
    p[12] = uint8_t(2026 & 0xFF); p[13] = uint8_t(2026 >> 8);
    p[14] = 12; p[15] = 9; p[16] = 15; p[17] = 50; p[18] = 37; p[19] = flags;
    std::vector<uint8_t> f = {0xB5, 0x62, 0x01, 0x21, 20, 0};
    f.insert(f.end(), p.begin(), p.end());
    uint8_t a = 0, b = 0;
    for (size_t i = 2; i < f.size(); ++i) { a = uint8_t(a + f[i]); b = uint8_t(b + a); }
    f.push_back(a); f.push_back(b);
    return f;
}
bool feedAll(UbxReader& r, const std::vector<uint8_t>& bytes) {
    bool done = false;
    for (uint8_t c : bytes) done = r.feed(c) || done;
    return done;
}
}  // namespace

TEST(poll_request_has_the_fletcher_checksum) {
    uint8_t poll[8];
    CHECK_EQ(ubxPollTimeUtc(poll), size_t(8));
    // a = 0x01+0x21 = 0x22; b = 0x01 + 0x22 + 0x22 + 0x22 = 0x67
    CHECK_EQ(int(poll[6]), 0x22);
    CHECK_EQ(int(poll[7]), 0x67);
}

TEST(valid_frame_between_nmea_sentences_is_decoded_and_trusted) {
    UbxReader r;
    std::vector<uint8_t> stream;
    const char* nmea = "$GNRMC,155037.00,V,,,,,,,091226,,,N,V*2A\r\n";
    stream.insert(stream.end(), nmea, nmea + std::strlen(nmea));
    const auto f = frame(0x07, 20000);
    stream.insert(stream.end(), f.begin(), f.end());
    stream.insert(stream.end(), nmea, nmea + std::strlen(nmea));
    CHECK(feedAll(r, stream));
    CHECK_EQ(r.utc().year, 2026);
    CHECK_EQ(int(r.utc().month), 12);
    CHECK_EQ(int(r.utc().second), 37);
    CHECK(r.utc().trusted());
}

TEST(utc_without_leap_seconds_or_with_a_second_ambiguity_is_not_trusted) {
    UbxReader r;
    CHECK(feedAll(r, frame(0x03, 20000)));       // validTOW + validWKN, no validUTC
    CHECK(!r.utc().trusted());
    CHECK(feedAll(r, frame(0x07, 4000000000u)));  // accuracy ~4 s
    CHECK(!r.utc().trusted());
}

TEST(bad_checksum_and_other_messages_are_ignored) {
    UbxReader r;
    auto f = frame(0x07, 1000);
    f.back() ^= 1;
    CHECK(!feedAll(r, f));
    auto other = frame(0x07, 1000);
    other[3] = 0x07;  // NAV-PVT id with a 20-byte payload: not ours
    uint8_t a = 0, b = 0;
    for (size_t i = 2; i + 2 < other.size(); ++i) { a = uint8_t(a + other[i]); b = uint8_t(b + a); }
    other[other.size() - 2] = a; other[other.size() - 1] = b;
    CHECK(!feedAll(r, other));
    CHECK(feedAll(r, frame(0x07, 1000)));  // the reader recovers
}

int main() { return bothy_test::runAll(); }
