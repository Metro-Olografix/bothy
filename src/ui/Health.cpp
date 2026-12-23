#include "Health.h"

#include "Text.h"
#include "net/DataPolicy.h"

namespace bothy::health {

using namespace model;

const char* loraSignal(float snr) { return snr >= 5 ? "good" : snr >= -3 ? "fair" : "weak"; }
const char* wifiSignal(int rssi) { return rssi >= -65 ? "good" : rssi >= -75 ? "fair" : "weak"; }
const char* mobileSignal(int bars) { return bars < 0 ? "" : bars >= 3 ? "good" : bars == 2 ? "fair" : "weak"; }

std::string since(uint32_t s) { return s == kNever ? "never" : text::ago(1, 1 + int64_t(s)); }

namespace {

std::string signalWords(const std::string& s) { return s.empty() ? s : s + " signal"; }

std::string heard(uint32_t s) { return s < 60 ? "just now" : since(s) + " ago"; }

std::string loraLine(const Model& m) {
    const Diag& d = m.diag;
    if (!m.status.lora_ok) return "not working";
    if (d.lora_rx == kNever) return d.up < kListenS ? "listening" : "nothing heard";
    if (d.lora_rx >= kQuietS) return "quiet for " + since(d.lora_rx);
    return std::string(loraSignal(d.lora_snr)) + ", " + heard(d.lora_rx);
}

std::string wifiLine(const Model& m) {
    const Settings& s = m.settings;
    if (!s.wifiOn() || s.uplink_priority == UplinkPriority::LteOnly) return "off";
    switch (m.status.wifi) {
        case WifiState::Connected: return signalWords(wifiSignal(m.status.wifi_rssi));
        case WifiState::Connecting: return "joining";
        default: return s.wifi_networks.empty() ? "no network saved" : "out of range";
    }
}

std::string lteLine(const Model& m) {
    const Settings& s = m.settings;
    if (!s.modem_power || m.status.modem == ModemState::Off) return "off";
    switch (m.status.modem) {
        case ModemState::Booting: return "starting";
        case ModemState::Registering: return "searching";
        case ModemState::NoSim: return "no SIM";
        case ModemState::Error: return "not working";
        default: break;
    }
    if (s.lteData() == LteData::Off) return "data off";
    if (m.status.data == DataLink::Starting) return "connecting";
    const std::string sig = signalWords(mobileSignal(m.status.signal_bars));
    if (m.status.rat != "4G" && !m.status.rat.empty()) return m.status.rat + (sig.empty() ? "" : ", " + sig);
    return sig.empty() ? "ready" : sig;
}

const char* linkName(Uplink u) { return u == Uplink::Wifi ? "Wi-Fi" : "LTE"; }

}  // namespace

Report check(const Model& m, bool clock_set) {
    Report r;
    const Settings& s = m.settings;
    const Status& st = m.status;
    const Diag& d = m.diag;
    auto problem = [&](std::string what, std::string fix, Go go = Go::None) {
        r.problems.push_back({std::move(what), std::move(fix), go});
    };

    if (!st.lora_ok) problem("LoRa is not working", "Restart Bothy: app list, Power.");

    // The way to the hub.
    const bool hub_set = !s.hub_host.empty();
    const bool wifi_wanted = s.wifiOn() && s.uplink_priority != UplinkPriority::LteOnly;
    const bool lte_wanted = s.modem_power && s.lteData() != LteData::Off && s.uplink_priority != UplinkPriority::WifiOnly;
    bool ready = false, busy = false;  // LTE will dial when something needs it; a connection is on its way
    if (hub_set && !st.hub_up && (wifi_wanted || lte_wanted)) {
        net::LinkInputs li;
        li.priority = net::Priority(uint8_t(s.uplink_priority));
        li.wifi_enabled = s.wifiOn();
        li.wifi_connected = st.wifi == WifiState::Connected;
        li.lte_up = st.data == DataLink::Up;
        const std::string wifi = wifi_wanted ? "No known Wi-Fi here, and " : "";
        auto offline = [&](const char* why, Go go) {
            std::string t = wifi + why;
            if (wifi.empty()) t[0] = char(t[0] - 'a' + 'A');
            problem("No internet", t, go);
        };
        if (st.uplink != Uplink::None) {
            if (d.uplink >= kHubGraceS)
                problem("The hub does not answer", std::string(linkName(st.uplink)) + " is connected. Bothy keeps trying.", Go::Hub);
            else busy = true;
        } else if ((wifi_wanted && st.wifi == WifiState::Connecting) || st.data == DataLink::Starting) {
            busy = true;
        } else {
            switch (net::whyNoDial(s.radio_silence, net::DataMode(uint8_t(s.lte_data)), li, st.modem == ModemState::Idle, hub_set, false)) {
                case net::NoDial::None:
                    if (st.data == DataLink::Failed) problem("LTE could not connect", "It tries again by itself.", Go::Lte);
                    else if (s.lte_data == LteData::OnDemand) ready = true;
                    else busy = true;
                    break;
                case net::NoDial::ModeOff: offline("mobile data is off.", Go::Lte); break;
                case net::NoDial::WifiOnly: offline("LTE is not allowed.", Go::Interfaces); break;
                case net::NoDial::NotRegistered:
                    if (!s.modem_power || st.modem == ModemState::Off) offline("the modem is off.", Go::Lte);
                    else if (st.modem == ModemState::NoSim) offline("there is no SIM.", Go::None);
                    else if (st.modem == ModemState::Error) offline("the modem does not work. Switch it off and on.", Go::Lte);
                    else if (st.modem == ModemState::Registering) offline("no mobile network yet.", Go::None);
                    else busy = true;
                    break;
                case net::NoDial::RadioSilence:
                case net::NoDial::WifiConnected:
                case net::NoDial::NoHub: break;
            }
        }
    }
    if (!st.storage_ok) problem("No SD card", "Logs are not saved. Insert it and restart.");
    if (!clock_set) {
        std::string fix = "It sets itself outdoors, or on Wi-Fi or LTE.";
        if (st.gnss_sats >= 0) fix = "GPS sees " + std::to_string(st.gnss_sats) + (st.gnss_sats == 1 ? " satellite" : " satellites") + ". Wait under open sky.";
        problem("The clock is not set", fix);
    }
    if (d.stamp == StampState::Failed) problem("Announces lack their stamp", "Strict nodes may ignore this device.");

    // "Connected" is only the hub's word: its connection is checked. A frame heard over LoRa proves that somebody was in
    // range then, not that they hear us, so it comes with its age.
    const bool lora = st.lora_ok && d.lora_rx < kQuietS;
    const size_t n = r.problems.size();
    if (s.radio_silence) {
        r.headline = "Radio silence";
        r.through = m.features.lora_rx_only ? "Nothing is sent. LoRa only listens." : "Wi-Fi and LTE data are off. LoRa still sends.";
        r.problems.insert(r.problems.begin(), {"Radio silence is on", "Turn it off in Privacy.", Go::Privacy});
    } else if (st.hub_up || lora) {
        r.headline = n == 0 ? (st.hub_up ? "All working" : "No problems") : n == 1 ? "1 problem" : std::to_string(n) + " problems";
        if (st.hub_up) r.through = std::string("Connected by ") + linkName(st.uplink) + (lora ? ". " : ".");
        if (lora) r.through += "LoRa heard " + heard(d.lora_rx) + ".";
    } else if (busy) {
        r.headline = "Connecting";
        r.through = "Not connected yet";
    } else if (ready) {
        r.headline = n == 0 ? "Ready" : n == 1 ? "1 problem" : std::to_string(n) + " problems";
        r.through = "LTE connects when needed";
    } else if (st.lora_ok && d.lora_rx == kNever && d.up < kListenS) {
        r.headline = "Listening";
        r.through = "Nothing heard on LoRa yet";
    } else {
        r.headline = "Not connected";
        r.through = st.lora_ok ? "Nobody heard on LoRa. Try another place." : "No link works";
    }

    r.lines.push_back({"LoRa", loraLine(m)});
    r.lines.push_back({"Wi-Fi", wifiLine(m)});
    r.lines.push_back({"LTE", lteLine(m)});
    if (hub_set)
        r.lines.push_back({"Hub", st.hub_up ? std::string("by ") + linkName(st.uplink) : busy ? "connecting" : ready ? "when needed" : "not connected"});
    if (d.queued) r.lines.push_back({"To send", std::to_string(d.queued) + (d.queued == 1 ? " message" : " messages")});
    return r;
}

}  // namespace bothy::health
