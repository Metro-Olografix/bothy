// Cell broadcast pages (3GPP TS 23.041 §9.4.1.2, GSM format, 88 octets) and their reassembly.
// Vectors: [GEN] built for these tests with the same independent Python reference as test_pdu.cpp (TS 23.038 packing,
// TS 23.041 page layout; not shipped), checked field by field below. The message identifiers (999, 1111) are
// arbitrary test values and say nothing about which identifiers IT-alert uses.
#include <string>
#include <vector>

#include "ModemCbs.h"
#include "check.h"

using namespace bothy::modem;

namespace {

// [GEN] serial 52 35 = 01 (scope) 0100100011 (code 0x123) 0101 (update 5); id 03E7 = 999; DCS 0F (GSM 7-bit,
// language unspecified); page 11 (1 of 1); content "Prova di allerta: restare a casa." + CR padding to 93
// septets, then one zero octet (93 × 7 = 651 bits in 82 octets).
const char* kCb1 =
    "523503E70F1150F9DB1E0691D3A0309B5D96D3C33A90BC3CA787E5655018340ECFC3AE46A3D168341A8D46A3D168341A8D46A3D16834"
    "1A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D100";
// [GEN] serial 0021, DCS 10: GSM 7-bit with the language in the content: "it" + CR, then "Test IT".
const char* kCb2 =
    "002103E71011697A835A9ED341496AA3D168341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D16834"
    "1A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D100";
// [GEN] serial 0031, DCS 11: UCS2 with the language in the first 2 octets ("it" packed as GSM 7-bit: 69 3A),
// then "Città €" (0043 0069 0074 0074 00E0 0020 20AC) and U+000D padding.
const char* kCb3 =
    "003103E71111693A004300690074007400E0002020AC000D000D000D000D000D000D000D000D000D000D000D000D000D000D000D000D"
    "000D000D000D000D000D000D000D000D000D000D000D000D000D000D000D000D000D";
// [GEN] two pages of one message: serial 0010, id 0457 = 1111, DCS 01 (GSM 7-bit, English), page params 12 / 22.
const char* kCb4a =
    "001004570112C6B47C4E07C1C3E7320BD468341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D16834"
    "1A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D100";
const char* kCb4b =
    "001004570122F3F2F8ED2683E0E173D9D568341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D16834"
    "1A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D100";
// [GEN] page parameter 00 (taken as 1 of 1).
const char* kCb6 =
    "004103E70F00D0F0B90CD297E5EF46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D16834"
    "1A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D100";
// [GEN] DCS 48 = 0100 1000: general data coding, UCS2; "Ж" (0416) then zero padding.
const std::string kCb7 = "005103E748110416" + std::string(160, '0');
// [GEN] DCS 90 = 1001 0000: user data header, GSM 7-bit. UDH 03 | 70 01 01 (one unknown IE) = 4 octets = 32 bits,
// 3 fill bits, text from septet 5: "UDH ok".
const char* kCb8 =
    "006103E7901103700101A81291A0F7BAD168341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D16834"
    "1A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D168341A8D46A3D100";
// [GEN] DCS 44 = 0100 0100: general data coding, 8-bit data.
const std::string kCb9 = "007103E74411DEAD" + std::string(160, '0');

}  // namespace

// Every row of 3GPP TS 23.041 V18.2.0 §9.4.1.2.2 that classifyMessageId maps.
TEST(warning_classes_follow_ts23041_table) {
    using W = WarningClass;
    struct Row { uint16_t id; W cls; bool additional; };
    const Row rows[] = {
        {4352, W::EtwsEarthquakeTsunami, false}, {4354, W::EtwsEarthquakeTsunami, false},
        {4355, W::EtwsTest, false}, {4356, W::EtwsEarthquakeTsunami, false},
        {4370, W::Level1, false}, {4383, W::Level1, true},
        {4371, W::Level2, false}, {4372, W::Level2, false}, {4384, W::Level2, true}, {4385, W::Level2, true},
        {4373, W::Level3, false}, {4378, W::Level3, false}, {4386, W::Level3, true}, {4391, W::Level3, true},
        {4379, W::Amber, false}, {4392, W::Amber, true},
        {4380, W::MonthlyTest, false}, {4393, W::MonthlyTest, true},
        {4381, W::Exercise, false}, {4394, W::Exercise, true},
        {4382, W::Operator, false}, {4395, W::Operator, true},
        {4396, W::Level4, false}, {4397, W::Level4, true},
        {4398, W::StateLocalTest, false}, {4399, W::StateLocalTest, true},
        {4400, W::GeoFenceTrigger, false}, {6400, W::Info, false},
        {4357, W::OtherPws, false}, {6399, W::OtherPws, false},
        {4351, W::None, false}, {6401, W::None, false}, {0, W::None, false}, {40960, W::None, false},
    };
    for (const auto& r : rows) {
        const WarningInfo w = classifyMessageId(r.id);
        CHECK(w.cls == r.cls);
        CHECK_EQ(w.additional_language, r.additional);
    }
    CHECK(!isDisplayedWarning(W::GeoFenceTrigger));
    CHECK(!isDisplayedWarning(W::EtwsTest));
    CHECK(!isDisplayedWarning(W::None));
    CHECK(isDisplayedWarning(W::Level1));
}

TEST(gsm7_page_fields) {
    CbPage p;
    CHECK(decodeCbPage(kCb1, 88, p) == CbError::None);
    CHECK_EQ(p.serial, 0x5235);
    CHECK_EQ(p.scope, 1);
    CHECK_EQ(p.message_code, 0x123);
    CHECK_EQ(p.update, 5);
    CHECK_EQ(p.message_id, 999);
    CHECK_EQ(p.dcs, 0x0F);
    CHECK_EQ(p.page, 1);
    CHECK_EQ(p.pages, 1);
    CHECK_EQ(p.text, std::string("Prova di allerta: restare a casa."));  // CR padding removed
    CHECK(p.language.empty());
    CHECK(!p.binary);
}

TEST(language_in_content) {
    CbPage p;
    CHECK(decodeCbPage(kCb2, 88, p) == CbError::None);
    CHECK_EQ(p.language, std::string("it"));
    CHECK_EQ(p.text, std::string("Test IT"));
    CHECK(decodeCbPage(kCb3, 88, p) == CbError::None);
    CHECK_EQ(p.language, std::string("it"));
    CHECK_EQ(p.text, std::string("Citt\xC3\xA0 \xE2\x82\xAC"));
}

TEST(page_zero_and_other_codings) {
    CbPage p;
    CHECK(decodeCbPage(kCb6, -1, p) == CbError::None);
    CHECK(p.page == 1 && p.pages == 1);
    CHECK_EQ(p.text, std::string("Page zero"));
    CHECK(decodeCbPage(kCb7, 88, p) == CbError::None);
    CHECK_EQ(p.text, std::string("\xD0\x96"));  // zero padding stripped, no U+FFFD for it
    CHECK_EQ(p.replaced, 0u);
    CHECK(decodeCbPage(kCb8, 88, p) == CbError::None);
    CHECK_EQ(p.text, std::string("UDH ok"));
    CHECK(decodeCbPage(kCb9, 88, p) == CbError::None);
    CHECK(p.binary);
    CHECK(p.text.empty());
    CHECK_EQ(p.data.size(), 82u);
}

TEST(malformed_pages) {
    CbPage p;
    const std::string good = kCb1;
    CHECK(decodeCbPage(good.substr(0, 174), -1, p) == CbError::BadLength);  // 87 octets
    CHECK(decodeCbPage(good + "00", -1, p) == CbError::BadLength);           // 89 octets
    CHECK(decodeCbPage(good, 87, p) == CbError::BadLength);                  // header length disagrees
    CHECK(decodeCbPage(good.substr(0, 175), -1, p) == CbError::BadHex);
    std::string bad = good;
    bad[20] = 'G';
    CHECK(decodeCbPage(bad, -1, p) == CbError::BadHex);
    auto withPage = [&](const char* pp) { std::string s = good; s.replace(10, 2, pp); return s; };
    CHECK(decodeCbPage(withPage("31"), -1, p) == CbError::BadPage);  // page 3 of 1
    CHECK(decodeCbPage(withPage("10"), -1, p) == CbError::BadPage);  // page 1 of 0
    CHECK(decodeCbPage(withPage("01"), -1, p) == CbError::BadPage);  // page 0 of 1
    // UDH group with UDHL 0x60 (96) > 81, and with an IE running past the header.
    std::string udh = kCb8;
    udh.replace(12, 2, "60");
    CHECK(decodeCbPage(udh, -1, p) == CbError::BadUdh);
    udh = kCb8;
    udh.replace(14, 6, "7009FF");  // IE 70 length 9 in a 3-octet header
    CHECK(decodeCbPage(udh, -1, p) == CbError::BadUdh);
    // A UCS2 page made only of surrogate halves: replaced, never trusted.
    std::string sur = "005103E74811";
    for (int i = 0; i < 41; ++i) sur += (i % 2) ? "DC00" : "D83D";  // ends on a lone high surrogate
    CHECK(decodeCbPage(sur, -1, p) == CbError::None);
    CHECK(p.replaced >= 1);
}

TEST(two_pages_in_any_order) {
    CbAssembler a;
    std::vector<CbMessage> out;
    CbPage p1, p2;
    CHECK(decodeCbPage(kCb4a, 88, p1) == CbError::None);
    CHECK(decodeCbPage(kCb4b, 88, p2) == CbError::None);
    CHECK(a.add(p2, 0, out));
    CHECK(out.empty());
    CHECK(a.add(p1, 100, out));
    CHECK_EQ(out.size(), 1u);
    if (!out.empty()) {
        CHECK_EQ(out[0].text, std::string("First page, second page."));
        CHECK_EQ(out[0].message_id, 1111);
        CHECK_EQ(out[0].pages_total, 2);
        CHECK(!out[0].incomplete);
    }
}

TEST(repeats_are_suppressed_until_the_window_ends) {
    CbConfig cfg;
    cfg.dedup_ms = 10000;
    CbAssembler a(cfg);
    std::vector<CbMessage> out;
    CbPage p;
    CHECK(decodeCbPage(kCb1, 88, p) == CbError::None);
    CHECK(a.add(p, 0, out));
    CHECK(!a.add(p, 5000, out));  // the network repeats the broadcast
    CHECK_EQ(out.size(), 1u);
    p.serial = static_cast<uint16_t>(p.serial + 1);  // new update number: a new message
    CHECK(a.add(p, 6000, out));
    CHECK_EQ(out.size(), 2u);
    p.serial = static_cast<uint16_t>(p.serial - 1);
    CHECK(a.add(p, 10001, out));  // window over: reported again
    CHECK_EQ(out.size(), 3u);
}

TEST(missing_page_delivered_after_timeout) {
    CbConfig cfg;
    cfg.timeout_ms = 1000;
    CbAssembler a(cfg);
    std::vector<CbMessage> out;
    CbPage p1;
    CHECK(decodeCbPage(kCb4a, 88, p1) == CbError::None);
    a.add(p1, 0, out);
    uint32_t dl = 0;
    CHECK(a.nextDeadline(dl) && dl == 1000);
    a.expire(999, out);
    CHECK(out.empty());
    a.expire(1000, out);
    CHECK_EQ(out.size(), 1u);
    if (!out.empty()) {
        CHECK(out[0].incomplete);
        CHECK_EQ(out[0].text, std::string("First page, [...]"));
    }
    // Page 2 turning up later is a repeat of a reported message: not reported again.
    CbPage p2;
    CHECK(decodeCbPage(kCb4b, 88, p2) == CbError::None);
    CHECK(!a.add(p2, 1500, out));
}

TEST(slots_are_bounded) {
    CbConfig cfg;
    cfg.slots = 2;
    CbAssembler a(cfg);
    std::vector<CbMessage> out;
    CbPage p;
    CHECK(decodeCbPage(kCb4a, 88, p) == CbError::None);
    for (uint16_t id = 0; id < 3; ++id) {
        p.message_id = id;
        a.add(p, id * 10u, out);
    }
    CHECK_EQ(a.pending(), 2u);
    CHECK_EQ(out.size(), 1u);  // the least recent was delivered incomplete
    if (!out.empty()) CHECK_EQ(out[0].message_id, 0);
}

TEST(dedup_table_is_bounded) {
    CbConfig cfg;
    cfg.dedup_entries = 4;
    CbAssembler a(cfg);
    std::vector<CbMessage> out;
    CbPage p;
    CHECK(decodeCbPage(kCb1, 88, p) == CbError::None);
    for (uint16_t id = 0; id < 10; ++id) {
        p.message_id = id;
        a.add(p, 0, out);
    }
    p.message_id = 0;  // pushed out of the 4-entry table: reported again
    CHECK(a.add(p, 0, out));
    p.message_id = 9;  // still remembered
    CHECK(!a.add(p, 0, out));
}

int main() { return bothy_test::runAll(); }
