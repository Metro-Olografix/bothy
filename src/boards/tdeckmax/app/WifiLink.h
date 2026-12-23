// WifiLink — the Wi-Fi station on the T-Deck Max (D29). Firmware only (Arduino WiFi on ESP-IDF esp_netif).
//
// Bothy's saved networks (Settings > Interfaces > Wi-Fi, NVS "bothy_wifi") are tried in order; the driver's own
// credential store is not used (WiFi.persistent(false)). The UI task drives everything: setAllowed() from the uplink
// policy (net::LinkPolicy), poll() every loop. Nothing here logs network names or passwords.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct esp_netif_obj;

namespace bothy::fw::wifi {

enum class State : uint8_t { Off, Connecting, Connected, NoNetwork };  // same order as model::WifiState

struct Network {
    std::string ssid;
    std::string password;
};
struct ScanResult {
    std::string ssid;
    int8_t rssi = 0;
    bool secure = true;
};

void setNetworks(const std::vector<Network>& nets);  // replaces the list; reconnects if the current one is gone
void setAllowed(bool on);                             // radio on and joining, or off
void poll(uint32_t now_ms);

State state();
std::string ssid();  // connected / being joined
int8_t rssi();
esp_netif_obj* netif();                 // the station netif, nullptr before the first start

void setSilent(bool on);                     // radio silence: no scan starts, and a running one is stopped
bool startScan();                            // async; turns the radio on for the scan if it is off
bool scanResult(std::vector<ScanResult>& out);  // true once, when a scan finished

}  // namespace bothy::fw::wifi
