// Uplink choice between Wi-Fi and LTE (D29, src/net/LinkPolicy.h).
#include "check.h"
#include "net/LinkPolicy.h"

using namespace bothy::net;

namespace {
LinkDecision run(Priority p, bool enabled, bool wifi, bool lte) {
    LinkInputs in;
    in.priority = p;
    in.wifi_enabled = enabled;
    in.wifi_connected = wifi;
    in.lte_up = lte;
    return decide(in);
}
}  // namespace

TEST(wifi_first_prefers_wifi_and_holds_lte_back) {
    auto d = run(Priority::WifiFirst, true, true, true);
    CHECK(d.active == Uplink::Wifi);
    CHECK(!d.lte_allowed);  // an on-demand session ends when Wi-Fi is there
    d = run(Priority::WifiFirst, true, false, true);
    CHECK(d.active == Uplink::Lte);
    CHECK(d.lte_allowed);
    d = run(Priority::WifiFirst, true, false, false);
    CHECK(d.active == Uplink::None);
    CHECK(d.wifi_allowed && d.lte_allowed);
}

TEST(lte_first_uses_wifi_between_sessions) {
    auto d = run(Priority::LteFirst, true, true, false);
    CHECK(d.active == Uplink::Wifi);
    CHECK(d.lte_allowed && d.wifi_allowed);
    d = run(Priority::LteFirst, true, true, true);
    CHECK(d.active == Uplink::Lte);
}

TEST(wifi_only_never_lte) {
    auto d = run(Priority::WifiOnly, true, false, true);
    CHECK(!d.lte_allowed);
    CHECK(d.active == Uplink::None);
    d = run(Priority::WifiOnly, true, true, false);
    CHECK(d.active == Uplink::Wifi);
}

TEST(lte_only_never_wifi) {
    auto d = run(Priority::LteOnly, true, true, false);
    CHECK(!d.wifi_allowed);
    CHECK(d.active == Uplink::None);
    d = run(Priority::LteOnly, true, true, true);
    CHECK(d.active == Uplink::Lte);
}

TEST(wifi_off_is_off_everywhere) {
    for (Priority p : {Priority::WifiFirst, Priority::LteFirst, Priority::WifiOnly, Priority::LteOnly}) {
        const auto d = run(p, false, true, false);
        CHECK(!d.wifi_allowed);
        CHECK(d.active != Uplink::Wifi);
    }
}

int main() { return bothy_test::runAll(); }
