#include "app/WifiLink.h"

#include <Arduino.h>
#include <WiFi.h>

#include <algorithm>
#include <esp_netif.h>
#include <esp_wifi.h>

#include "Text.h"

namespace bothy::fw::wifi {
namespace {

constexpr uint32_t kJoinTimeoutMs = 15000;  // per network
constexpr uint32_t kRetryMs = 30000;        // after every saved network failed

std::vector<Network> nets;
bool allowed = false;
bool radioOn = false;
State st = State::Off;
size_t tryIdx = 0;          // network being joined
size_t triedInRound = 0;    // networks tried since the last success
uint32_t attemptAt = 0;
uint32_t roundEndAt = 0;
bool waitingRound = false;
std::string joined;
uint32_t dnsAddr[2] = {0, 0};
bool scanning = false;
bool scanTurnedRadioOn = false;

void radio(bool on) {
    if (on == radioOn) return;
    radioOn = on;
    if (on) {
        WiFi.persistent(false);  // Bothy's NVS "bothy_wifi" holds the networks, not the driver
        WiFi.mode(WIFI_STA);
        WiFi.setAutoReconnect(false);
        WiFi.setSleep(true);  // modem sleep between DTIM beacons
        Serial.println("[wifi] station on");
    } else {
        WiFi.disconnect(true);
        WiFi.mode(WIFI_OFF);
        Serial.println("[wifi] off");
    }
}

void begin(size_t i, uint32_t now) {
    tryIdx = i;
    attemptAt = now;
    st = State::Connecting;
    joined = nets[i].ssid;
    WiFi.disconnect();
    const auto& ip=nets[i].ip;
    auto parse=[](const std::string& v){ IPAddress a(uint32_t(0)); if(!v.empty())a.fromString(v.c_str());return a; };
    const IPAddress zero(uint32_t(0));
    // NetworkInterface::config: zero IP clears static settings and restarts DHCP.
    const bool ok=ip.manual ? ip.valid() && WiFi.STA.config(parse(ip.address),parse(ip.gateway),parse(ip.mask),parse(ip.dns),parse(ip.dns2))
                            : WiFi.STA.config(zero,zero,zero,zero,zero);
    if(!ok){ Serial.println("[wifi] IP configuration failed"); attemptAt=now-kJoinTimeoutMs;return; }
    WiFi.begin(nets[i].ssid.c_str(), nets[i].password.empty() ? nullptr : nets[i].password.c_str());
    Serial.printf("[wifi] joining saved network %u of %u\n", unsigned(i + 1), unsigned(nets.size()));  // no names
}

}  // namespace

void setNetworks(const std::vector<Network>& n) {
    bool same = n.size() == nets.size();
    for (size_t i = 0; same && i < n.size(); ++i) same = n[i].ssid == nets[i].ssid && n[i].password == nets[i].password && nets[i].ip == n[i].ip;
    if (same) return;
    // If the connected profile changes, restart with the new IP/credentials.
    bool keep=false;
    for(const auto& old:nets) if(old.ssid==joined)
        for(const auto& x:n) if(x.ssid==joined && x.password==old.password && x.ip==old.ip)keep=true;
    nets = n;
    // Start over: the first network is the one the user put on top.
    triedInRound = 0;
    waitingRound = false;
    if (st == State::Connecting || st == State::NoNetwork) {
        WiFi.disconnect();
        st = State::NoNetwork;
        attemptAt = 0;
    }
    if (st == State::Connected) {
        if (!keep) {
            WiFi.disconnect();
            st = State::NoNetwork;
        }
    }
}

void setAllowed(bool on) {
    if (on == allowed) return;
    allowed = on;
    if (!on) {
        if (!scanning) radio(false);
        st = State::Off;
        joined.clear();
    } else {
        radio(true);
        st = State::NoNetwork;
        triedInRound = 0;
        waitingRound = false;
        attemptAt = 0;
    }
}

void poll(uint32_t now) {
    if (!allowed) return;
    const bool linked = (st==State::Connecting || st==State::Connected) && WiFi.status() == WL_CONNECTED && WiFi.localIP() != IPAddress(uint32_t(0)) && WiFi.SSID().c_str()==joined;
    if (linked) {
        if (st != State::Connected) {
            st = State::Connected;
            triedInRound = 0;
            dnsAddr[0] = uint32_t(WiFi.dnsIP(0));
            dnsAddr[1] = uint32_t(WiFi.dnsIP(1));
            Serial.printf("[wifi] connected, RSSI %d dBm\n", int(WiFi.RSSI()));
        }
        return;
    }
    if (st == State::Connected) {
        Serial.println("[wifi] connection lost");
        st = State::NoNetwork;
        triedInRound = 0;
        attemptAt = 0;
    }
    if (nets.empty() || scanning) {
        if (st != State::NoNetwork) st = State::NoNetwork;
        return;
    }
    if (waitingRound) {
        if (now - roundEndAt < kRetryMs) return;
        waitingRound = false;
        triedInRound = 0;
    }
    if (st == State::Connecting && now - attemptAt < kJoinTimeoutMs) return;
    if (st == State::Connecting) ++triedInRound;
    if (triedInRound >= nets.size()) {
        WiFi.disconnect();
        st = State::NoNetwork;
        waitingRound = true;
        roundEndAt = now;
        Serial.println("[wifi] no saved network in reach; retrying in 30 s");
        return;
    }
    const size_t next = st == State::Connecting ? (tryIdx + 1) % nets.size() : triedInRound % nets.size();
    begin(next, now);
}

State state() { return st; }
std::string ssid() { return st == State::Connected || st == State::Connecting ? joined : std::string(); }
std::string address() { return st==State::Connected ? WiFi.localIP().toString().c_str() : ""; }
int8_t rssi() { return st == State::Connected ? int8_t(WiFi.RSSI()) : 0; }
esp_netif_obj* netif() { return radioOn || allowed ? reinterpret_cast<esp_netif_obj*>(WiFi.STA.netif()) : nullptr; }
bool dns(uint32_t out[2]) {
    out[0] = dnsAddr[0];
    out[1] = dnsAddr[1];
    return dnsAddr[0] != 0;
}

bool cancelScan() {
    if (!scanning) return false;
    esp_wifi_scan_stop();
    WiFi.scanDelete();
    scanning = false;
    scanTurnedRadioOn = false;
    if (!allowed) radio(false);
    return true;
}

bool startScan() {
    if (scanning) return true;
    if (!radioOn) {
        radio(true);
        scanTurnedRadioOn = true;
    }
    if (st == State::Connecting) WiFi.disconnect();  // a join in progress blocks the scan
    scanning = WiFi.scanNetworks(true /* async */, false /* hidden */) == WIFI_SCAN_RUNNING;
    if (!scanning) {
        if (!allowed) radio(false);
        scanTurnedRadioOn = false;
    }
    return scanning;
}

bool scanResult(std::vector<ScanResult>& out) {
    if (!scanning) return false;
    const int16_t n = WiFi.scanComplete();
    if (n == WIFI_SCAN_RUNNING) return false;
    scanning = false;
    out.clear();
    for (int16_t i = 0; i < n; ++i) {
        ScanResult r;
        r.ssid = text::sanitizeUntrusted(WiFi.SSID(i).c_str(), 32);  // a network name is untrusted input
        if (r.ssid.empty()) continue;
        r.rssi = int8_t(WiFi.RSSI(i));
        r.secure = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
        bool dup = false;
        for (auto& x : out)
            if (x.ssid == r.ssid) {
                dup = true;
                if (r.rssi > x.rssi) x.rssi = r.rssi;
            }
        if (!dup) out.push_back(r);
    }
    WiFi.scanDelete();
    std::sort(out.begin(), out.end(), [](const ScanResult& a, const ScanResult& b) { return a.rssi > b.rssi; });
    Serial.printf("[wifi] scan: %d networks\n", int(out.size()));
    // Also when Wi-Fi was on at the start of the scan and was turned off while it ran: setAllowed(false) leaves the
    // radio to the scan, so it is switched off here.
    if (!allowed) radio(false);
    scanTurnedRadioOn = false;
    if (allowed) attemptAt = 0;  // resume joining
    return true;
}

}  // namespace bothy::fw::wifi
