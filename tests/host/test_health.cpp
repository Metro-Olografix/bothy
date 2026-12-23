// The verdict of Tools > Status (D45, src/ui/Health.cpp).
#include "Health.h"
#include "check.h"

using namespace bothy;
using namespace bothy::model;

namespace {
Model good() {
    Model m;
    m.features.lora_rx_only = false;  // as the firmware
    m.status.lora_ok = m.status.storage_ok = true;
    m.status.modem = ModemState::Idle;
    m.status.signal_bars = 3;
    m.status.rat = "4G";
    m.settings.hub_host = "hub.example.org";
    m.diag.up = 7200;
    m.diag.lora_rx = 30;
    m.diag.lora_snr = 7;
    return m;
}
std::string line(const health::Report& r, const char* what) {
    for (const auto& l : r.lines)
        if (l.first == what) return l.second;
    return "(none)";
}
}  // namespace

TEST(all_working) {
    Model m = good();
    auto r = health::check(m, true);
    CHECK_EQ(r.headline, std::string("No problems"));  // a frame heard is not a connection
    CHECK_EQ(r.through, std::string("LoRa heard just now."));
    CHECK_EQ(line(r, "LoRa"), std::string("good, just now"));
    m.diag.lora_rx = 40 * 60;
    r = health::check(m, true);
    CHECK_EQ(r.through, std::string("LoRa heard 40 min ago."));
    CHECK_EQ(line(r, "LoRa"), std::string("good, 40 min ago"));
    CHECK(r.problems.empty());
    CHECK_EQ(line(r, "Hub"), std::string("when needed"));  // LTE on demand
    m.status.uplink = Uplink::Lte;
    m.status.data = DataLink::Up;
    m.status.hub_up = true;
    r = health::check(m, true);
    CHECK_EQ(r.headline, std::string("All working"));
    CHECK_EQ(r.through, std::string("Connected by LTE. LoRa heard 40 min ago."));
    CHECK_EQ(line(r, "Hub"), std::string("by LTE"));
    m.diag.lora_rx = kNever;
    CHECK_EQ(health::check(m, true).through, std::string("Connected by LTE."));
}
TEST(nothing_heard) {
    Model m = good();
    m.settings.lte_data = LteData::Off;
    m.diag.lora_rx = kNever;
    m.diag.up = 60;
    CHECK_EQ(health::check(m, true).headline, std::string("Listening"));  // too early to tell
    m.diag.up = 7200;
    CHECK_EQ(health::check(m, true).headline, std::string("Not connected"));
    m.diag.lora_rx = health::kQuietS;
    const auto r = health::check(m, true);
    CHECK_EQ(r.headline, std::string("Not connected"));
    CHECK_EQ(line(r, "LoRa"), std::string("quiet for 1 h"));
}
TEST(why_there_is_no_internet) {
    Model m = good();
    m.status.modem = ModemState::NoSim;
    auto r = health::check(m, true);
    CHECK_EQ(r.problems.size(), size_t(1));
    CHECK_EQ(r.problems[0].fix, std::string("There is no SIM."));
    m.settings.modem_power = true;
    m.settings.wifi_on = true;
    m.status.wifi = WifiState::NoNetwork;
    CHECK_EQ(health::check(m, true).problems[0].fix, std::string("No known Wi-Fi here, and there is no SIM."));
    // Not a problem: nobody asked for the internet.
    m.settings.wifi_on = false;
    m.settings.lte_data = LteData::Off;
    CHECK(health::check(m, true).problems.empty());
    m = good();
    m.settings.hub_host.clear();
    m.status.modem = ModemState::NoSim;
    r = health::check(m, true);
    CHECK(r.problems.empty());
    CHECK_EQ(line(r, "Hub"), std::string("(none)"));
}
TEST(hub_that_does_not_answer) {
    Model m = good();
    m.status.uplink = Uplink::Lte;
    m.status.data = DataLink::Up;
    m.diag.uplink = 5;
    auto r = health::check(m, true);
    CHECK(r.problems.empty());  // give it time
    CHECK_EQ(line(r, "Hub"), std::string("connecting"));
    m.diag.uplink = 60;
    r = health::check(m, true);
    CHECK_EQ(r.problems[0].what, std::string("The hub does not answer"));
    CHECK(r.problems[0].go == health::Go::Hub);
}
TEST(radio_silence_says_what_it_does) {
    Model m = good();
    m.settings.radio_silence = true;
    const auto r = health::check(m, true);
    CHECK_EQ(r.headline, std::string("Radio silence"));
    CHECK_EQ(r.through, std::string("Wi-Fi and LTE data are off. LoRa still sends."));
    CHECK_EQ(r.problems.size(), size_t(1));
}
TEST(device_problems) {
    Model m = good();
    m.status.lora_ok = m.status.storage_ok = false;
    m.status.gnss_sats = 1;
    m.diag.stamp = StampState::Failed;
    const auto r = health::check(m, false);
    CHECK_EQ(r.problems.size(), size_t(4));
    CHECK_EQ(r.headline, std::string("4 problems"));
    CHECK_EQ(r.problems[2].fix, std::string("GPS sees 1 satellite. Wait under open sky."));
}
TEST(words) {
    CHECK_EQ(std::string(health::loraSignal(-9)), std::string("weak"));
    CHECK_EQ(std::string(health::mobileSignal(-1)), std::string(""));
    CHECK_EQ(health::since(kNever), std::string("never"));
    CHECK_EQ(health::since(300), std::string("5 min"));
}

int main() { return bothy_test::runAll(); }
