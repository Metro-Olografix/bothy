// Host tests for ModemCmux (3GPP TS 27.010 basic mode, D24 LTE data link).
#include <string>
#include <vector>

#include "ModemCmux.h"
#include "check.h"

using bothy::modem::Cmux;

namespace {

struct Rig : Cmux::Sink {
    std::vector<uint8_t> wire;
    std::vector<std::pair<uint8_t, std::string>> data;
    std::vector<std::pair<uint8_t, uint8_t>> ctrl;
    Cmux mux{[this](const uint8_t* d, size_t n) { wire.insert(wire.end(), d, d + n); }, *this};
    void onCmuxData(uint8_t dlci, const uint8_t* d, size_t n) override {
        data.emplace_back(dlci, std::string(reinterpret_cast<const char*>(d), n));
    }
    void onCmuxControl(uint8_t dlci, uint8_t type) override { ctrl.emplace_back(dlci, type); }
    void feed(const std::vector<uint8_t>& b) { mux.feed(b.data(), b.size()); }
};

// A frame as the modem would send it (UIH or control), FCS over all header bytes.
std::vector<uint8_t> frame(uint8_t dlci, uint8_t control, const std::string& info, bool two_byte_len = false) {
    std::vector<uint8_t> h = {uint8_t(dlci << 2 | 0x01), control};
    const size_t n = info.size();
    if (two_byte_len || n > 127) {
        h.push_back(uint8_t((n & 0x7F) << 1));
        h.push_back(uint8_t(n >> 7));
    } else {
        h.push_back(uint8_t(n << 1 | 1));
    }
    std::vector<uint8_t> f = {0xF9};
    f.insert(f.end(), h.begin(), h.end());
    f.insert(f.end(), info.begin(), info.end());
    f.push_back(Cmux::fcs(h.data(), h.size()));
    f.push_back(0xF9);
    return f;
}

}  // namespace

TEST(fcs_matches_esp_modem_close_down_frame) {
    // esp_modem_cmux.cpp:106: F9 03 EF 05 C3 01 F2 F9 (UIH on DLCI 0, CLD), FCS 0xF2 over 03 EF 05.
    const uint8_t h[3] = {0x03, 0xEF, 0x05};
    CHECK_EQ(int(Cmux::fcs(h, 3)), 0xF2);
}

TEST(sabm_and_disc_frames) {
    Rig r;
    r.mux.sabm(0);
    r.mux.sabm(1);
    r.mux.disc(2);
    // esp_modem send_sabm/send_disconnect layout: F9, dlci<<2|3, type|PF, 01, FCS, F9.
    const uint8_t s0[3] = {0x03, 0x3F, 0x01}, s1[3] = {0x07, 0x3F, 0x01}, d2[3] = {0x0B, 0x53, 0x01};
    const std::vector<uint8_t> want = {0xF9, 0x03, 0x3F, 0x01, Cmux::fcs(s0, 3), 0xF9,
                                       0xF9, 0x07, 0x3F, 0x01, Cmux::fcs(s1, 3), 0xF9,
                                       0xF9, 0x0B, 0x53, 0x01, Cmux::fcs(d2, 3), 0xF9};
    CHECK(r.wire == want);
}

TEST(send_sets_cr_as_initiator) {
    // TS 27.010 5.2.1.2: the initiator's frames carry C/R = 1.
    Rig r;
    r.mux.send(2, reinterpret_cast<const uint8_t*>("AT\r"), 3);
    const uint8_t h[3] = {0x0B, 0xEF, 0x07};
    const std::vector<uint8_t> want = {0xF9, 0x0B, 0xEF, 0x07, 'A', 'T', '\r', Cmux::fcs(h, 3), 0xF9};
    CHECK(r.wire == want);
}

TEST(send_splits_into_127_byte_uih_frames_and_round_trips) {
    Rig tx, rx;
    std::string payload(300, 'x');
    for (size_t i = 0; i < payload.size(); ++i) payload[i] = char('A' + i % 26);
    tx.mux.send(2, reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
    // 127 + 127 + 46: three frames of 4 header + n + 2 trailer bytes.
    CHECK_EQ(tx.wire.size(), size_t(300 + 3 * 6));
    rx.feed(tx.wire);
    CHECK_EQ(rx.data.size(), size_t(3));
    std::string joined;
    for (auto& d : rx.data) {
        CHECK_EQ(int(d.first), 2);
        joined += d.second;
    }
    CHECK(joined == payload);
    CHECK_EQ(rx.mux.badFrames(), 0u);
}

TEST(two_byte_length_frames_from_the_modem) {  // N1 up to 1500 (AT+CMUX §10.2.8)
    Rig r;
    const std::string big(1400, 'p');
    r.feed(frame(2, 0xEF, big));
    CHECK_EQ(r.data.size(), size_t(1));
    CHECK(r.data[0].second == big);
}

TEST(short_fcs_variant_is_accepted_and_counted) {
    Rig r;
    std::vector<uint8_t> f = frame(1, 0xEF, std::string(200, 'q'));
    const uint8_t h3[3] = {f[1], f[2], f[3]};
    f[f.size() - 2] = Cmux::fcs(h3, 3);  // FCS over three header bytes only
    r.feed(f);
    CHECK_EQ(r.data.size(), size_t(1));
    CHECK_EQ(r.mux.shortFcsFrames(), 1u);
}

TEST(control_frames_and_shared_flags) {
    Rig r;
    // UA for DLCI 0 and 1 back to back sharing one flag, then a DM.
    std::vector<uint8_t> a = frame(0, 0x73, ""), b = frame(1, 0x73, ""), c = frame(2, 0x1F, "");
    std::vector<uint8_t> all(a.begin(), a.end());
    all.insert(all.end(), b.begin() + 1, b.end());  // shared flag
    all.insert(all.end(), c.begin(), c.end());       // repeated flags
    r.feed(all);
    CHECK_EQ(r.ctrl.size(), size_t(3));
    CHECK_EQ(int(r.ctrl[0].second), int(Cmux::kUa));
    CHECK_EQ(int(r.ctrl[1].first), 1);
    CHECK_EQ(int(r.ctrl[2].second), int(Cmux::kDm));
}

TEST(bad_fcs_and_garbage_are_dropped_and_the_decoder_resyncs) {
    Rig r;
    std::vector<uint8_t> good = frame(1, 0xEF, "\r\nOK\r\n");
    std::vector<uint8_t> bad = good;
    bad[bad.size() - 2] ^= 0x55;
    std::vector<uint8_t> in = {'A', 'T', 0x00, 0x13};  // noise before the first flag
    in.insert(in.end(), bad.begin(), bad.end());
    in.insert(in.end(), good.begin(), good.end());
    r.feed(in);
    CHECK_EQ(r.data.size(), size_t(1));
    CHECK(r.data[0].second == "\r\nOK\r\n");
    CHECK(r.mux.badFrames() >= 1u);
}

TEST(byte_by_byte_feeding) {
    Rig r;
    std::vector<uint8_t> f = frame(1, 0xFF, "+CSQ: 20,99\r\n");  // UIH with P/F set
    for (uint8_t b : f) r.mux.feed(&b, 1);
    CHECK_EQ(r.data.size(), size_t(1));
    CHECK(r.data[0].second == "+CSQ: 20,99\r\n");
}

TEST(oversized_length_is_rejected) {
    Rig r;
    std::vector<uint8_t> f = {0xF9, 0x05, 0xEF, 0x00, 0xFF};  // 2-byte length = 32640 > 1500
    r.feed(f);
    r.feed(frame(1, 0xEF, "ok"));
    CHECK_EQ(r.data.size(), size_t(1));
    CHECK(r.mux.badFrames() >= 1u);
}

int main() { return bothy_test::runAll(); }
