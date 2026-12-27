// The LoRa network: profiles and manual parameters (D46, src/net/LoraProfile.h).
#include "check.h"
#include "net/LoraProfile.h"
#include "radio/RadioBandwidth.h"
#include "radio/RadioFrequency.h"
#include "radio/RnodePreamble.h"

using namespace bothy::net;

TEST(the_default_is_d9) {
    CHECK(loraProfileOf(LoraParams{}) == 0);
    CHECK((LoraParams{} == LoraParams{868000000, 125000, 8, 5}));
}

TEST(the_40c3_network) {
    const LoraParams p{869475000, 125000, 7, 5};
    CHECK(loraProfileOf(p) == 1);
    CHECK_EQ(loraSummary(p), std::string("869.475 MHz, BW 125 kHz, SF 7, CR 4/5"));
    // The whole channel is inside 869.4-869.65 MHz.
    CHECK(p.hz - p.bw_hz / 2 >= 869400000);
    CHECK(p.hz + p.bw_hz / 2 <= 869650000);
}

TEST(other_parameters_are_manual) {
    CHECK(loraProfileOf({869475000, 125000, 7, 6}) == kLoraManual);
    CHECK_EQ(std::string(loraProfileName({868000000, 125000, 7, 5})), std::string("Manual"));
    CHECK_EQ(loraSummary({867437500, 62500, 12, 8}), std::string("867.4375 MHz, BW 62.5 kHz, SF 12, CR 4/8"));
}

TEST(typed_frequencies) {
    CHECK_EQ(parseMHz("869.475"), 869475000u);
    CHECK_EQ(parseMHz(" 869,475 "), 869475000u);
    CHECK_EQ(parseMHz("868"), 868000000u);
    CHECK_EQ(parseMHz("867.437512"), 867437512u);
    for (const char* bad : {"", ".", ".5", "869.4.75", "869.4754321", "86947500", "9999", "869.475 MHz", "-868"})
        CHECK_EQ(parseMHz(bad), 0u);
    for (uint32_t hz : {868000000u, 869475000u, 867437512u, 863062500u}) CHECK_EQ(parseMHz(mhzText(hz)), hz);
}

TEST(limits) {
    CHECK(loraProblem({863062500, 125000, 5, 5}) == nullptr);
    CHECK(loraProblem({869937500, 125000, 12, 8}) == nullptr);
    CHECK(loraProblem({863062499, 125000, 8, 5}) != nullptr);
    CHECK(loraProblem({869937501, 125000, 8, 5}) != nullptr);
    CHECK(loraProblem({0, 125000, 8, 5}) != nullptr);
    CHECK(loraProblem({868000000, 100000, 8, 5}) != nullptr);
    CHECK(loraProblem({868000000, 125000, 4, 5}) != nullptr);
    CHECK(loraProblem({868000000, 125000, 8, 9}) != nullptr);
}

// UserConfig replaces a frequency outside the core's bands and rounds a bandwidth it does not know.
TEST(the_core_keeps_what_is_offered) {
    for (const auto& p : kLoraProfiles) CHECK(loraProblem(p.radio) == nullptr);
    CHECK(loRaFrequencyBand(kLoraMinHz) != nullptr);
    CHECK(loRaFrequencyBand(kLoraMinHz) == loRaFrequencyBand(kLoraMaxHz));
    for (uint32_t bw : kLoraBandwidths) CHECK_EQ(RadioBandwidth::normalize(bw), bw);
}

// Values of RNode_Firmware updateBitrate(); 24 at SF 7 was also read from a real RNode's CMD_STAT_PHYPRM.
TEST(preamble_as_an_rnode) {
    CHECK_EQ(RnodePreamble::symbols(8, 125000, 5), 18L);
    CHECK_EQ(RnodePreamble::symbols(7, 125000, 5), 24L);
    CHECK_EQ(RnodePreamble::symbols(7, 250000, 5), 47L);
    CHECK_EQ(RnodePreamble::symbols(12, 125000, 8), 18L);
    CHECK_EQ(RnodePreamble::symbols(5, 500000, 5), 94L);
}

int main() { return bothy_test::runAll(); }
