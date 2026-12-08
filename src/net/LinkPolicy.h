// LinkPolicy — which IP link carries Reticulum (the hub over TCP) when Wi-Fi and LTE both exist (D29). Standard C++
// only: the firmware, the simulator and the host tests (tests/host/test_link_policy.cpp) share it.
//
// The owner picks the priority in Settings > Interfaces:
//   WifiFirst  Wi-Fi when it is connected; LTE (on demand, D25) only while Wi-Fi is not connected. Default.
//   LteFirst   LTE whenever its data link is up; Wi-Fi carries the hub while LTE is down (e.g. between on-demand
//              sessions). Both may be up at once.
//   WifiOnly   never LTE data (the modem stays registered for 112).
//   LteOnly    never Wi-Fi.
// lwIP routes by the default netif, and a TCP connection is bound to the link it was opened on, so the uplink only
// changes through this policy: the caller switches the default netif and its DNS, then reconnects the hub.
#pragma once

#include <cstdint>

namespace bothy::net {

enum class Priority : uint8_t { WifiFirst, LteFirst, WifiOnly, LteOnly };
enum class Uplink : uint8_t { None, Wifi, Lte };

struct LinkInputs {
    Priority priority = Priority::WifiFirst;
    bool wifi_enabled = false;    // the user turned Wi-Fi on (and radio silence is off)
    bool wifi_connected = false;  // associated and has an IPv4 address
    bool lte_up = false;          // PPP has an IPv4 address
};

struct LinkDecision {
    bool wifi_allowed = false;  // Wi-Fi may connect
    bool lte_allowed = false;   // the LTE data policy may bring PPP up (otherwise it is treated as Off)
    Uplink active = Uplink::None;
};

inline LinkDecision decide(const LinkInputs& in) {
    LinkDecision d;
    d.wifi_allowed = in.wifi_enabled && in.priority != Priority::LteOnly;
    const bool wifi = d.wifi_allowed && in.wifi_connected;
    switch (in.priority) {
        case Priority::WifiFirst: d.lte_allowed = !wifi; break;
        case Priority::LteFirst:
        case Priority::LteOnly: d.lte_allowed = true; break;
        case Priority::WifiOnly: d.lte_allowed = false; break;
    }
    const bool lte = d.lte_allowed && in.lte_up;
    switch (in.priority) {
        case Priority::WifiFirst:
        case Priority::WifiOnly: d.active = wifi ? Uplink::Wifi : lte ? Uplink::Lte : Uplink::None; break;
        case Priority::LteFirst:
        case Priority::LteOnly: d.active = lte ? Uplink::Lte : wifi ? Uplink::Wifi : Uplink::None; break;
    }
    return d;
}

}  // namespace bothy::net
