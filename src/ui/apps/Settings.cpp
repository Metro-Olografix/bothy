// Settings — configuration only; the live state of the node is in the Mesh app.
//
// Layout (D25, after D24 made the modem a data link for Reticulum): the node reaches the network through
// interfaces (LoRa, LTE + the Reticulum hub), so they are grouped together instead of "mobile network" and "mesh
// radio". Every control exists in one place only; Privacy has the one compound switch (radio silence). At most two
// levels below the root: every page push costs a partial refresh (~0.7 s) on e-paper.
//
//   Settings ── Interfaces ── LoRa
//            │             └─ LTE ── Reticulum hub (host, port)
//            ├─ Reticulum ── Display name
//            │            └─ Advanced (D8) ── access code (IFAC) per interface
//            ├─ Privacy, Security, Display, About
#include <algorithm>
#include <cstdlib>

#include "../Shell.h"
#include "../Text.h"
#include "../Theme.h"
#include "../Widgets.h"
#include "Apps.h"

namespace bothy::ui::apps {

namespace {

using namespace bothy::model;

enum PageKind {
    kRoot,
    kInterfaces,
    kLora,
    kLoraManual,
    kLte,
    kHub,
    kWifi,
    kWifiScan,
    kWifiAdd,  // arg: index in model.wifi_scan, or kManual to type the name
    kReticulum,
    kName,
    kAdvanced,
    kIfac,  // arg: 0 = LoRa, 1 = LTE hub
    kKeys,
    kPrivacy,
    kSecurity,
    kDisplay,
    kAbout,
    kPropagation,
    kHelp,  // the notes of the page below it (help_), when they did not fit on that page
};

const char* onOff(bool b) { return b ? "On" : "Off"; }

const char* previewText(LockPreview p) {
    switch (p) {
        case LockPreview::Hidden: return "No icons";
        case LockPreview::Count: return "Counts";
        case LockPreview::Full: return "Text";
    }
    return "";
}

std::string autoLockText(uint16_t s) {
    if (s == 0) return "Never";
    if (s < 60) return std::to_string(s) + " s";
    return std::to_string(s / 60) + " min";
}

std::string minutesText(uint16_t m) {
    if (m == 0) return "Off";
    if (m % 60 == 0) return std::to_string(m / 60) + " h";
    return std::to_string(m) + " min";
}

const char* keyActionText(KeyAction a) {
    switch (a) {
        case KeyAction::Back: return "Back";
        case KeyAction::Home: return "Home / apps";
        case KeyAction::Action: return "Main action";
        case KeyAction::ScrollDown: return "Page down";
        case KeyAction::ScrollUp: return "Page up";
        case KeyAction::Messages: return "Messages";
        case KeyAction::Mesh: return "Mesh";
        case KeyAction::Sync: return "Sync now";
        case KeyAction::Lock: return "Lock";
        case KeyAction::VoiceNote: return "Voice note";
        case KeyAction::None: return "Nothing";
    }
    return "";
}

const char* dataModeText(LteData d) {
    switch (d) {
        case LteData::Off: return "Off";
        case LteData::OnDemand: return "On demand";
        case LteData::Always: return "Always on";
    }
    return "";
}

constexpr uint32_t kManual = 0xFFFFFFFFu;

const char* priorityText(UplinkPriority p) {
    switch (p) {
        case UplinkPriority::WifiFirst: return "Wi-Fi, then LTE";
        case UplinkPriority::LteFirst: return "LTE, then Wi-Fi";
        case UplinkPriority::WifiOnly: return "Wi-Fi only";
        case UplinkPriority::LteOnly: return "LTE only";
    }
    return "";
}

std::string rssiText(int8_t rssi) {
    const int bars = rssi >= -55 ? 4 : rssi >= -65 ? 3 : rssi >= -75 ? 2 : rssi >= -85 ? 1 : 0;
    return std::string(size_t(bars), '|') + std::string(size_t(4 - bars), '.') + " " + std::to_string(rssi) + " dBm";
}

Settings& cfg() { return shell::model().settings; }

void changed() { shell::settingsChanged(); }

// What the LoRa interface is doing, in two words.
std::string loraState() {
    const Model& m = shell::model();
    if (!m.status.lora_ok) return "down";
    if (!m.loraTransmits()) return "RX only";
    return "RX/TX";
}

// What the LTE interface is doing.
std::string lteState() {
    const Model& m = shell::model();
    const Settings& s = m.settings;
    if (!s.modem_power || m.status.modem == ModemState::Off) return "modem off";
    if (s.radio_silence) return "silenced";
    if (s.lte_data == LteData::Off) return "data off";
    switch (m.status.data) {
        case DataLink::Starting: return "connecting";
        case DataLink::Failed: return "data failed";
        case DataLink::Up: return s.hub_host.empty() ? "data up" : m.status.hub_up ? "hub up" : "data up";
        case DataLink::Down: break;
    }
    return s.lte_data == LteData::OnDemand ? "on demand" : "data down";
}

// What the Wi-Fi interface is doing.
std::string wifiState() {
    const Model& m = shell::model();
    const Settings& s = m.settings;
    if (s.uplink_priority == UplinkPriority::LteOnly) return "not used";
    if (!s.wifi_on) return "off";
    if (s.radio_silence) return "silenced";
    switch (m.status.wifi) {
        case WifiState::Connected: return m.status.wifi_ssid;
        case WifiState::Connecting: return "joining";
        case WifiState::NoNetwork: return s.wifi_networks.empty() ? "no networks" : "out of range";
        case WifiState::Off: break;
    }
    return "off";
}

// The three interfaces in one line of the root page: what is up, not the state of each (that is one tap away and did not
// fit: the line ended in dots).
std::string interfacesText() {
    const Model& m = shell::model();
    std::string t = "LoRa " + loraState();
    const Uplink up = m.status.uplink;
    if (m.settings.radio_silence) return t + " · silenced";
    if (up == Uplink::None) return t + (m.settings.hub_host.empty() ? " · no hub" : " · hub not connected");
    return t + (m.status.hub_up ? " · hub via " : " · ") + (up == Uplink::Wifi ? "Wi-Fi" : "LTE");
}

const char* ifacText(const Ifac& code, IfacState st) {
    if (st == IfacState::Pending) return "applying...";
    if (st == IfacState::Refused) return code.on() ? "refused, old one kept" : "refused, still off";
    return code.on() ? "On" : "Off";
}

std::string uplinkText() {
    switch (shell::model().status.uplink) {
        case Uplink::Wifi: return "via Wi-Fi";
        case Uplink::Lte: return "via LTE";
        case Uplink::None: break;
    }
    return "no IP link";
}

std::string hubText() {
    const Settings& s = cfg();
    if (s.hub_host.empty()) return "not set";
    return s.hub_host + ":" + std::to_string(s.hub_port);
}

class SettingsApp final : public PagedApp {
public:
    const char* id() const override { return "settings"; }
    const char* name() const override { return "Settings"; }
    const char* icon() const override { return LV_SYMBOL_SETTINGS; }
    char shortcut() const override { return 's'; }

    void openItem(uint32_t page) override {  // shell::openSettings
        reset(kRoot);
        switch (shell::SettingsPage(page)) {
            case shell::SettingsPage::Interfaces: push(kInterfaces); break;
            case shell::SettingsPage::Wifi: push(kInterfaces), push(kWifi); break;
            case shell::SettingsPage::Lte: push(kInterfaces), push(kLte); break;
            case shell::SettingsPage::Hub: push(kInterfaces), push(kHub); break;
            case shell::SettingsPage::Privacy: push(kPrivacy); break;
        }
    }

    void onChange(const Change& c) override {
        if (!isOpen()) return;
        const int k = top().kind;
        if (fields_[0]) return;  // never rebuild under a text field being edited
        // Only the pages that show live state follow Status/Mesh: a rebuild is an e-paper refresh.
        const bool live = k == kRoot || k == kInterfaces || k == kLora || k == kLte || k == kHub || k == kAbout ||
                          k == kReticulum || k == kWifi || k == kWifiScan || k == kPropagation || k == kAdvanced;
        if (c.what == Change::Settings || (live && (c.what == Change::Status || c.what == Change::Mesh)))
            invalidate();
    }

    // The page's own main control: Save where there is one, else its inverted button or header action.
    bool onAction() override {
        if (on_save_) save_();
        else if (top().kind == kWifi) addNetwork();
        else if (top().kind == kWifiScan) shell::backend().wifiScan();
        else if (top().kind == kSecurity) shell::lock();
        else return false;
        return true;
    }

protected:
    // Text fields survive the lock screen and a call.
    void leaving(const Page&) override {
        for (int i = 0; i < 2; ++i) kept_[i] = fields_[i] ? lv_textarea_get_text(fields_[i]) : "";
    }

    void build(lv_obj_t* root, const Page& p) override {
        fields_[0] = fields_[1] = nullptr;
        fields_built_ = 0;
        if (!rebuilding_) kept_[0] = kept_[1] = "";
        on_save_ = nullptr;
        lv_obj_t* pg = w::page(root);
        notes_.clear();
        if (p.kind == kHelp) {
            w::header(pg, help_title_);
            body_ = w::scrollBody(pg);
            w::label(body_, help_, theme::kFontSmall);
            return;
        }
        buildPage(pg, p);
        fitWithoutScrolling(pg);
    }

    // The screen is 240 x 320 and scrolling e-paper is slow (owner, 2026-12-09): a page must fit. Explanations are
    // shown in place while there is room for them; on a page that would scroll they move behind a "?" in the header.
    void fitWithoutScrolling(lv_obj_t* pg) {
        if (!body_ || notes_.empty()) return;
        lv_obj_update_layout(body_);
        if (lv_obj_get_scroll_bottom(body_) <= 0) return;
        lv_obj_t* header = lv_obj_get_child(pg, 0);
        lv_obj_t* title = header ? lv_obj_get_child(header, 1) : nullptr;
        std::string text;
        for (lv_obj_t* n : notes_) {
            if (!text.empty()) text += "\n\n";
            text += lv_label_get_text(n);
        }
        if (!w::headerAction(header, "?", [this] { push(kHelp); })) return;  // the header is taken (Save, Scan)
        for (lv_obj_t* n : notes_) lv_obj_add_flag(n, LV_OBJ_FLAG_HIDDEN);
        help_ = text;
        help_title_ = title ? lv_label_get_text(title) : "Help";
    }

    void buildPage(lv_obj_t* pg, const Page& p) {
        switch (p.kind) {
            case kRoot: buildRoot(pg); break;
            case kInterfaces: buildInterfaces(pg); break;
            case kLora: buildLora(pg); break;
            case kLoraManual: buildLoraManual(pg); break;
            case kLte: buildLte(pg); break;
            case kHub: buildHub(pg); break;
            case kWifi: buildWifi(pg); break;
            case kWifiScan: buildWifiScan(pg); break;
            case kWifiAdd: buildWifiAdd(pg, p.arg); break;
            case kReticulum: buildReticulum(pg); break;
            case kName: buildName(pg); break;
            case kAdvanced: buildAdvanced(pg); break;
            case kIfac: buildIfac(pg, p.arg); break;
            case kKeys: buildKeys(pg); break;
            case kPrivacy: buildPrivacy(pg); break;
            case kSecurity: buildSecurity(pg); break;
            case kDisplay: buildDisplay(pg); break;
            case kAbout: buildAbout(pg); break;
            case kPropagation: buildPropagation(pg); break;
        }
    }

    bool onKey(uint32_t k) override {
        if (!fields_[0] || k != LV_KEY_ENTER) return false;
        // Enter in the first of two fields moves on; in the last one it saves.
        if (fields_[1] && w::focused() == fields_[0]) {
            lv_group_focus_obj(fields_[1]);
            return true;
        }
        save_();
        return true;
    }

private:
    void option(lv_obj_t* body, const std::string& label, const std::string& value, w::Fn fn) {
        w::valueRow(body, label, value, std::move(fn));
    }
    void info(lv_obj_t* body, const std::string& label, const std::string& value) {
        w::infoRow(body, label, value);
    }
    void note(lv_obj_t* body, const std::string& t) { notes_.push_back(w::label(body, t, theme::kFontSmall)); }
    void link(lv_obj_t* body, const std::string& title, const std::string& sub, int page, uint32_t arg = 0) {
        lv_obj_t* r = w::row(body, title, sub, LV_SYMBOL_RIGHT, [this, page, arg] { push(page, arg); });
        // One line under the title, cut with dots: a summary that wraps pushes the menu off the screen.
        if (!sub.empty())
            lv_obj_set_height(lv_obj_get_child(r, lv_obj_get_child_cnt(r) - 1), lv_font_get_line_height(theme::kFontSmall));
    }
    lv_obj_t* field(const char* hint, const std::string& value, uint32_t max_len, bool password = false) {
        lv_obj_t* f = w::textarea(body_, hint, true);
        lv_textarea_set_max_length(f, max_len);
        if (password) {
            lv_textarea_set_password_mode(f, true);
            lv_textarea_set_password_show_time(f, 0);  // no delayed masking: it would be one more refresh
        }
        const int i = fields_built_++ & 1;
        lv_textarea_set_text(f, rebuilding_ ? kept_[i].c_str() : value.c_str());
        return f;
    }
    std::vector<lv_obj_t*> notes_;  // this page's explanations, in order (fitWithoutScrolling)
    std::string help_, help_title_;
    net::LoraParams lora_draft_;  // kLoraManual
    std::string fieldText(int i) const { return fields_[i] ? lv_textarea_get_text(fields_[i]) : ""; }
    void save_() {
        if (!on_save_) return;
        if (on_save_()) {
            on_save_ = nullptr;
            fields_[0] = fields_[1] = nullptr;
            changed();
            onBack();
        }
    }

    // ------------------------------------------------------------ root
    void buildRoot(lv_obj_t* pg) {
        w::header(pg, "Settings");
        body_ = w::scrollBody(pg);
        const Settings& s = cfg();
        link(body_, "Interfaces", interfacesText(), kInterfaces);
        link(body_, "Reticulum", s.display_name + " · announce " + minutesText(s.announce_min), kReticulum);
        link(body_, "Privacy", s.radio_silence ? "radio silence ON" : "radio silence, mic, home screen", kPrivacy);
        link(body_, "Security", "auto-lock " + autoLockText(s.auto_lock_s), kSecurity);
        link(body_, "Display & keys", "light, banners, touch keys", kDisplay);
        link(body_, "About", shell::version(), kAbout);
    }

    // ------------------------------------------------------------ interfaces
    void buildInterfaces(lv_obj_t* pg) {
        w::header(pg, "Interfaces");
        body_ = w::scrollBody(pg);
        const Model& m = shell::model();
        w::row(body_, "LoRa", net::loraProfileName(cfg().lora), loraState(), [this] { push(kLora); });
        w::row(body_, "Wi-Fi", "home and known networks", wifiState(), [this] { push(kWifi); });
        w::row(body_, "LTE", "mobile data", lteState(), [this] { push(kLte); });
        w::section(body_, "Reticulum hub");
        option(body_, "Hub", hubText(), [this] { push(kHub); });
        if (!m.settings.hub_host.empty())
            info(body_, "Connection", m.status.hub_up ? "connected " + uplinkText() : uplinkText());
        option(body_, "Priority", priorityText(m.settings.uplink_priority), [] {
            w::choose("Hub over", {{"Wi-Fi, then LTE (default)", [] { cfg().uplink_priority = UplinkPriority::WifiFirst; changed(); }},
                                   {"LTE, then Wi-Fi", [] { cfg().uplink_priority = UplinkPriority::LteFirst; changed(); }},
                                   {"Wi-Fi only", [] { cfg().uplink_priority = UplinkPriority::WifiOnly; changed(); }},
                                   {"LTE only", [] { cfg().uplink_priority = UplinkPriority::LteOnly; changed(); }}});
        });
        if (m.settings.radio_silence) note(body_, "Radio silence is on (Privacy): Wi-Fi and LTE data are off.");
        note(body_,
             "LoRa always runs. The hub is reached over one IP link at a time, chosen by the priority: Wi-Fi costs "
             "far less battery than LTE. With Wi-Fi first, LTE comes up only when no known Wi-Fi is in reach.");
    }

    void buildLora(lv_obj_t* pg) {
        w::header(pg, "LoRa");
        body_ = w::scrollBody(pg);
        info(body_, "State", loraState());
        if (shell::model().features.lora_rx_only)
            option(body_, "Transmit", cfg().lora_tx ? "On" : "RX only", [] {
                cfg().lora_tx = !cfg().lora_tx;
                changed();
            });
        option(body_, "Network", net::loraProfileName(cfg().lora), [this] {
            std::vector<std::pair<std::string, w::Fn>> opts;
            for (uint8_t i = 0; i < net::kLoraProfileCount; ++i)
                opts.push_back({std::string(net::kLoraProfiles[i].name) + (i ? "" : " (default)"),
                                [i] { cfg().lora = net::kLoraProfiles[i].radio; changed(); }});
            opts.push_back({"Manual...", [this] { push(kLoraManual); }});
            w::choose("LoRa network", opts);
        });
        w::row(body_, "Radio", shell::model().mesh.lora_summary, "", {});
        note(body_, "Every node of a network uses the same radio parameters: on one, the others are not heard.");
        if (net::loraProfileOf(cfg().lora) != 0 && cfg().lora_ifac.on())
            w::row(body_, LV_SYMBOL_WARNING " Access code set",
                   "Only nodes with the same code are heard (Reticulum > Advanced)", "", {});
        option(body_, "Transmit power", std::to_string(cfg().lora_tx_power_dbm) + " dBm", [] {
            w::choose("Transmit power", {{"22 dBm (default)", [] { cfg().lora_tx_power_dbm = 22; changed(); }},
                                         {"20 dBm", [] { cfg().lora_tx_power_dbm = 20; changed(); }},
                                         {"17 dBm", [] { cfg().lora_tx_power_dbm = 17; changed(); }},
                                         {"14 dBm", [] { cfg().lora_tx_power_dbm = 14; changed(); }},
                                         {"10 dBm", [] { cfg().lora_tx_power_dbm = 10; changed(); }}});
        });
        option(body_, "Antenna", cfg().lora_external_antenna ? "External (SMA)" : "Internal", [] {
            w::choose("Antenna", {{"Internal (default)", [] { cfg().lora_external_antenna = false; changed(); }},
                                  {"External (SMA)", [] { cfg().lora_external_antenna = true; changed(); }}});
        });
        note(body_,
             "External uses the SMA connector: screw an 868 MHz antenna on before choosing it, transmitting without "
             "one can damage the radio.");
        const uint8_t profile = net::loraProfileOf(cfg().lora);
        note(body_, profile < net::kLoraProfileCount
                        ? net::kLoraProfiles[profile].rule
                        : "EU rules: power and duty cycle limits depend on the frequency. 868.0-868.6 MHz allows 25 mW ERP "
                          "at 1%, 869.4-869.65 MHz 500 mW ERP at 10%. Check the ones of your channel.");
    }

    // The network's parameters by hand (D46). A draft until Save: half a change would leave every network.
    void buildLoraManual(lv_obj_t* pg) {
        w::header(pg, "LoRa network", "Save", [this] { ordered([this] { save_(); }); });
        body_ = w::scrollBody(pg);
        if (!rebuilding_) lora_draft_ = cfg().lora;
        w::label(body_, "Frequency (MHz)", theme::kFontSmall);
        fields_[0] = field("869.475", net::mhzText(lora_draft_.hz), 10);
        lv_textarea_set_accepted_chars(fields_[0], "0123456789.,");
        option(body_, "Bandwidth", net::khzText(lora_draft_.bw_hz), [this] {
            std::vector<std::pair<std::string, w::Fn>> opts;
            for (uint32_t bw : net::kLoraBandwidths)
                opts.push_back({net::khzText(bw), [this, bw] { lora_draft_.bw_hz = bw; invalidate(); }});
            w::choose("Bandwidth", opts);
        });
        option(body_, "Spreading factor", "SF " + std::to_string(lora_draft_.sf), [this] {
            std::vector<std::pair<std::string, w::Fn>> opts;
            for (uint8_t sf = net::kLoraMinSf; sf <= net::kLoraMaxSf; ++sf)
                opts.push_back({"SF " + std::to_string(sf), [this, sf] { lora_draft_.sf = sf; invalidate(); }});
            w::choose("Spreading factor", opts);
        });
        option(body_, "Coding rate", "4/" + std::to_string(lora_draft_.cr), [this] {
            std::vector<std::pair<std::string, w::Fn>> opts;
            for (uint8_t cr = net::kLoraMinCr; cr <= net::kLoraMaxCr; ++cr)
                opts.push_back({"4/" + std::to_string(cr), [this, cr] { lora_draft_.cr = cr; invalidate(); }});
            w::choose("Coding rate", opts);
        });
        note(body_, "Use exactly the values of the other nodes.");
        lv_group_focus_obj(fields_[0]);
        on_save_ = [this] {
            lora_draft_.hz = net::parseMHz(fieldText(0));
            if (const char* problem = net::loraProblem(lora_draft_)) {
                shell::toast("Not saved", problem);
                return false;
            }
            cfg().lora = lora_draft_;
            return true;
        };
    }

    void buildLte(lv_obj_t* pg) {
        w::header(pg, "LTE");
        body_ = w::scrollBody(pg);
        const Model& m = shell::model();
        const Settings& s = cfg();
        option(body_, "Modem", s.modem_power ? "On" : "Off", [] { toggleModem(); });
        info(body_, "Network", modemText(m.status));

        w::section(body_, "Data");
        option(body_, "Mobile data", dataModeText(s.lte_data), [] {
            w::choose("Mobile data", {{"On demand (default)", [] { cfg().lte_data = LteData::OnDemand; changed(); }},
                                      {"Always on", [] { cfg().lte_data = LteData::Always; changed(); }},
                                      {"Off", [] { cfg().lte_data = LteData::Off; changed(); }}});
        });
        if (s.lte_data == LteData::OnDemand) {
            option(body_, "Timed sync", minutesText(s.lte_sync_min), [] {
                w::choose("Timed sync every", {{"Off (default)", [] { cfg().lte_sync_min = 0; changed(); }},
                                               {"15 min", [] { cfg().lte_sync_min = 15; changed(); }},
                                               {"30 min", [] { cfg().lte_sync_min = 30; changed(); }},
                                               {"1 h", [] { cfg().lte_sync_min = 60; changed(); }},
                                               {"2 h", [] { cfg().lte_sync_min = 120; changed(); }}});
            });
        }
        static const char* kLink[] = {"down", "connecting", "up", "failed"};
        info(body_, "Data link", s.lteData() == LteData::Off ? "off" : kLink[uint8_t(m.status.data) & 3]);
        switch (s.lte_data) {
            case LteData::OnDemand:
                note(body_,
                     "LTE comes up when a message has not left over LoRa within 15 s, for Sync now, and on the timed "
                     "sync; it goes down a minute after the last use (at most 5 min per session). Messages sent to "
                     "you while you are out of LoRa range wait on the propagation node until the next sync.");
                break;
            case LteData::Always:
                note(body_,
                     "The data link stays up while the modem is registered, so the modem never reaches its 2 mA "
                     "sleep. The cost while connected and idle is not measured yet; expect hours, not days.");
                break;
            case LteData::Off:
                note(body_, shell::model().features.emergency_call
                                ? "No Reticulum over LTE. The modem stays registered for 112."
                                : "No Reticulum over LTE. The modem stays registered.");
                break;
        }

        note(body_,
             "LTE carries the Reticulum hub (Interfaces > Hub) when the priority lets it. APN: set on the modem "
             "(console, owner only).");
    }

    static void toggleModem() {
        if (cfg().modem_power) {
            w::confirm("Turn the modem off?",
                       shell::model().features.emergency_call
                           ? "No emergency calls (112) and no Reticulum over LTE until you turn it on again."
                           : "No Reticulum over LTE until you turn it on again.",
                       "Turn off", [] {
                           cfg().modem_power = false;
                           changed();
                       });
        } else {
            cfg().modem_power = true;
            changed();
        }
    }

    void buildHub(lv_obj_t* pg) {
        w::header(pg, "Reticulum hub", "Save", [this] { ordered([this] { save_(); }); });
        body_ = w::scrollBody(pg);
        lv_obj_set_style_pad_all(body_, 4, 0);
        w::label(body_, "Host", theme::kFontSmall);
        fields_[0] = field("rns.example.org", cfg().hub_host, 253);
        w::label(body_, "Port", theme::kFontSmall);
        fields_[1] = field("4242", cfg().hub_host.empty() ? "4242" : std::to_string(cfg().hub_port), 5);
        lv_textarea_set_accepted_chars(fields_[1], "0123456789");
        note(body_, "The TCP server interface of your Reticulum transport node. Leave the host empty to remove it.");
        lv_group_focus_obj(fields_[0]);
        on_save_ = [this] {
            std::string host;
            for (char c : fieldText(0))
                if (c != ' ') host += c;
            const long port = std::strtol(fieldText(1).c_str(), nullptr, 10);
            if (!host.empty() && (port < 1 || port > 65535)) {
                shell::toast("Hub not saved", "The port must be 1-65535");
                return false;
            }
            cfg().hub_host = host;
            if (!host.empty()) cfg().hub_port = uint16_t(port);
            return true;
        };
    }

    // ------------------------------------------------------------ Wi-Fi (D29)
    void buildWifi(lv_obj_t* pg) {
        w::header(pg, "Wi-Fi");
        body_ = w::scrollBody(pg);
        const Model& m = shell::model();
        const Settings& s = cfg();
        option(body_, "Wi-Fi", onOff(s.wifi_on), [] {
            cfg().wifi_on = !cfg().wifi_on;
            changed();
        });
        info(body_, "State", wifiState());
        if (m.status.wifi == WifiState::Connected) info(body_, "Signal", rssiText(m.status.wifi_rssi));
        w::section(body_, "Saved networks");
        for (size_t i = 0; i < s.wifi_networks.size(); ++i) {
            const std::string ssid = s.wifi_networks[i].ssid;
            const bool here = m.status.wifi == WifiState::Connected && m.status.wifi_ssid == ssid;
            w::row(body_, ssid, s.wifi_networks[i].password.empty() ? "open" : "password saved", here ? "connected" : "",
                   [i, ssid] {
                       std::vector<std::pair<std::string, w::Fn>> opts;
                       if (i > 0)
                           opts.push_back({"Try it first", [i] {
                                               auto& n = cfg().wifi_networks;
                                               if (i < n.size()) std::rotate(n.begin(), n.begin() + long(i), n.begin() + long(i) + 1);
                                               changed();
                                           }});
                       opts.push_back({"Forget", [ssid] {
                                           w::confirm("Forget " + ssid + "?",
                                                      "Its password is removed from this device. To use it again you "
                                                      "type it again.",
                                                      "Forget", [ssid] {
                                                          auto& n = cfg().wifi_networks;
                                                          n.erase(std::remove_if(n.begin(), n.end(),
                                                                                 [&](const WifiNetwork& x) { return x.ssid == ssid; }),
                                                                  n.end());
                                                          changed();
                                                      });
                                       }});
                       w::choose(ssid, opts);
                   });
        }
        if (s.wifi_networks.empty()) note(body_, "No saved networks yet.");
        w::button(w::buttonRow(body_), LV_SYMBOL_PLUS " Add network", [this] { addNetwork(); }, true);
        note(body_,
             "Saved networks are tried in this order. Passwords are stored unencrypted on the device until storage "
             "encryption comes (after testing). Wi-Fi stays connected while it is on: a few mA, far below LTE data.");
    }

    void addNetwork() {
        shell::backend().wifiScan();
        push(kWifiScan);
    }

    void buildWifiScan(lv_obj_t* pg) {
        const Model& m = shell::model();
        w::header(pg, "Add network", "Scan", [] { shell::backend().wifiScan(); });
        body_ = w::scrollBody(pg);
        if (m.wifi_scanning) note(body_, "Scanning...");
        else if (!m.wifi_scan_problem.empty()) note(body_, LV_SYMBOL_WARNING " " + m.wifi_scan_problem);
        for (size_t i = 0; i < m.wifi_scan.size(); ++i) {
            const auto& r = m.wifi_scan[i];
            w::row(body_, (r.secure ? LV_SYMBOL_EYE_CLOSE " " : "") + r.ssid, rssiText(r.rssi), LV_SYMBOL_RIGHT,
                   [this, i] { push(kWifiAdd, uint32_t(i)); });
        }
        if (!m.wifi_scanning && m.wifi_scan.empty() && m.wifi_scan_problem.empty()) note(body_, "No networks found. Scan again, or type the name.");
        link(body_, "Other network", "type the name (hidden networks)", kWifiAdd, kManual);
    }

    void buildWifiAdd(lv_obj_t* pg, uint32_t idx) {
        const Model& m = shell::model();
        const bool manual = idx == kManual || idx >= m.wifi_scan.size();
        const std::string ssid = manual ? std::string() : m.wifi_scan[idx].ssid;
        const bool secure = manual || m.wifi_scan[idx].secure;
        w::header(pg, manual ? "Other network" : ssid, "Save", [this] { ordered([this] { save_(); }); });
        body_ = w::scrollBody(pg);
        lv_obj_set_style_pad_all(body_, 4, 0);
        int f = 0;
        if (manual) {
            w::label(body_, "Network name (SSID)", theme::kFontSmall);
            fields_[f++] = field("network name", "", 32);
        }
        if (secure) {
            w::label(body_, "Password", theme::kFontSmall);
            fields_[f++] = field("password", "", 63, true);
        }
        if (!secure) note(body_, "Open network: anyone nearby can see the traffic. Reticulum's own encryption still protects messages.");
        if (fields_[0]) lv_group_focus_obj(fields_[0]);
        on_save_ = [this, manual, ssid, secure] {
            WifiNetwork n;
            n.ssid = manual ? fieldText(0) : ssid;
            if (secure) n.password = fieldText(manual ? 1 : 0);
            if (n.ssid.empty() || n.ssid.size() > 32) {
                shell::toast("Not saved", "The network name has 1-32 characters");
                return false;
            }
            if (!n.password.empty() && n.password.size() < 8) {
                shell::toast("Not saved", "A WPA password has at least 8 characters");
                return false;
            }
            const auto& list = cfg().wifi_networks;
            const bool known = std::any_of(list.begin(), list.end(), [&](const WifiNetwork& x) { return x.ssid == n.ssid; });
            if (!known && list.size() >= kMaxNetworks) {
                const std::string last = list.back().ssid;
                w::confirm("Replace " + last + "?",
                           "Bothy keeps " + std::to_string(kMaxNetworks) + " networks. Saving this one forgets the last of the "
                           "list and its password.",
                           "Replace", [this, n] {
                               storeNetwork(n);
                               on_save_ = nullptr;
                               fields_[0] = fields_[1] = nullptr;
                               changed();
                               onBack();
                               onBack();
                           });
                return false;
            }
            storeNetwork(n);
            onBack();  // leave the scan page too: save_() pops this page
            return true;
        };
    }

    static constexpr size_t kMaxNetworks = 8;  // what the firmware stores (NVS "bothy_wifi")
    static void storeNetwork(const WifiNetwork& n) {
        auto& list = cfg().wifi_networks;
        list.erase(std::remove_if(list.begin(), list.end(), [&](const WifiNetwork& x) { return x.ssid == n.ssid; }),
                   list.end());
        list.insert(list.begin(), n);  // the network just added is tried first
        if (list.size() > kMaxNetworks) list.resize(kMaxNetworks);
        cfg().wifi_on = true;
    }

    // ------------------------------------------------------------ reticulum
    void buildReticulum(lv_obj_t* pg) {
        w::header(pg, "Reticulum");
        body_ = w::scrollBody(pg);
        const Model& m = shell::model();
        const Settings& s = cfg();
        option(body_, "Display name", s.display_name, [this] { push(kName); });
        w::row(body_, "LXMF address", m.mesh.identity_hash.empty() ? std::string("(starting)") : m.mesh.identity_hash,
               "", {});
        option(body_, "Announce every", minutesText(s.announce_min), [] {
            w::choose("Announce every", {{"30 min (default)", [] { cfg().announce_min = 30; changed(); }},
                                         {"1 h", [] { cfg().announce_min = 60; changed(); }},
                                         {"2 h", [] { cfg().announce_min = 120; changed(); }},
                                         {"6 h", [] { cfg().announce_min = 360; changed(); }},
                                         {"Off", [] { cfg().announce_min = 0; changed(); }}});
        });
        note(body_, "Announces let other nodes find you. Off: only when you announce from the Mesh app.");

        link(body_, "Propagation node",
             !s.propagation ? "off" : m.mesh.propagation_node.empty() ? "auto, none heard yet" : m.mesh.propagation_node,
             kPropagation);
        link(body_, "Advanced", "access codes, stamps, ratchets", kAdvanced);
    }

    void buildPropagation(lv_obj_t* pg) {
        w::header(pg, "Propagation node");
        body_ = w::scrollBody(pg);
        const Model& m = shell::model();
        const Settings& s = cfg();
        option(body_, "Use a propagation node", s.propagation ? "Auto" : "Off", [] {
            cfg().propagation = !cfg().propagation;
            changed();
        });
        if (s.propagation) {
            info(body_, "Node", m.mesh.propagation_node.empty() ? "none heard yet" : m.mesh.propagation_node);
            if (!m.mesh.sync_state.empty()) info(body_, "Last sync", m.mesh.sync_state);
            option(body_, "Sync now", "", [] { shell::sync(); });
        }
        note(body_, "It keeps messages for you while you are unreachable; Sync now and the timed sync fetch them.");
    }

    void buildName(lv_obj_t* pg) {
        w::header(pg, "Display name", "Save", [this] { ordered([this] { save_(); }); });
        body_ = w::scrollBody(pg);
        lv_obj_set_style_pad_all(body_, 4, 0);
        fields_[0] = field("Shown in your announces", cfg().display_name, 63);
        note(body_, "Shown in your announces");
        lv_group_focus_obj(fields_[0]);
        on_save_ = [this] {
            const std::string v = fieldText(0);
            cfg().display_name = v.empty() ? "Bothy" : v;
            return true;
        };
    }

    void buildAdvanced(lv_obj_t* pg) {
        w::header(pg, "Advanced");
        body_ = w::scrollBody(pg);
        const Settings& s = cfg();
        note(body_,
             "These must match your Reticulum network (D8). A wrong value silently cuts Bothy off from it: change them "
             "only with the network's settings at hand.");
        w::section(body_, "Access codes (IFAC)");
        option(body_, "LoRa", ifacText(s.lora_ifac, shell::model().lora_ifac), [this] { push(kIfac, 0); });
        option(body_, "Hub", ifacText(s.hub_ifac, shell::model().hub_ifac), [this] { push(kIfac, 1); });
        w::section(body_, "Stamps and ratchets");
        option(body_, "Require stamps", onOff(s.stamps_enforced), [] {
            cfg().stamps_enforced = !cfg().stamps_enforced;
            changed();
        });
        note(body_, "On: announces and path requests without a valid RNS 1.6 stamp are dropped. Bothy's own are "
                    "always stamped.");
        option(body_, "Require ratchets", onOff(s.ratchets_enforced), [] {
            cfg().ratchets_enforced = !cfg().ratchets_enforced;
            changed();
        });
        note(body_, "On: messages to you that were not encrypted to a ratchet key are refused (forward secrecy). "
                    "Messages over a link are not affected.");
    }

    void buildIfac(lv_obj_t* pg, uint32_t which) {
        Ifac& ifac = which == 0 ? cfg().lora_ifac : cfg().hub_ifac;
        w::header(pg, which == 0 ? "LoRa access code" : "Hub access code", "Save", [this] { ordered([this] { save_(); }); });
        body_ = w::scrollBody(pg);
        lv_obj_set_style_pad_all(body_, 4, 0);
        w::label(body_, "Network name", theme::kFontSmall);
        fields_[0] = field("network_name", ifac.network, 64);
        w::label(body_, "Passphrase", theme::kFontSmall);
        fields_[1] = field("passphrase", ifac.passphrase, 64, true);
        note(body_,
             "As network_name and passphrase in the interface's Reticulum config. Both empty: no access code. Every "
             "node on this interface must use the same values.");
        if (ifac.on())
            w::button(w::buttonRow(body_), "Remove access code", [this, which] {
                (which == 0 ? cfg().lora_ifac : cfg().hub_ifac) = Ifac{};
                fields_[0] = fields_[1] = nullptr;
                changed();
                onBack();
            });
        lv_group_focus_obj(fields_[0]);
        on_save_ = [this, which] {
            Ifac& f = which == 0 ? cfg().lora_ifac : cfg().hub_ifac;
            f.network = fieldText(0);
            f.passphrase = fieldText(1);
            return true;
        };
    }

    // ------------------------------------------------------------ touch keys
    void buildKeys(lv_obj_t* pg) {
        w::header(pg, "Touch keys");
        body_ = w::scrollBody(pg);
        static const char* kNames[3] = {"Left (heart)", "Centre (circle)", "Right (send)"};
        for (int i = 0; i < 3; ++i) {
            option(body_, kNames[i], keyActionText(cfg().touch_keys[i]), [i] {
                std::vector<std::pair<std::string, w::Fn>> opts;
                for (uint8_t a = 0; a < kKeyActionCount; ++a)
                    opts.push_back({keyActionText(KeyAction(a)), [i, a] {
                                        cfg().touch_keys[i] = KeyAction(a);
                                        changed();
                                    }});
                w::choose(kNames[i], opts);
            });
        }
        option(body_, "Restore defaults", "", [] {
            cfg().touch_keys[0] = KeyAction::Back;
            cfg().touch_keys[1] = KeyAction::Home;
            cfg().touch_keys[2] = KeyAction::Action;
            changed();
        });
        note(body_,
             "Back, Home / apps and Main action keep their meaning everywhere: answering, unlocking and "
             "acknowledging a warning use the key set to Main action. The other actions work on the home screen, "
             "the app list and inside apps. Voice note starts and sends one in a mesh conversation. The BOOT side "
             "button always pages: short press down, hold up.");
    }

    // ------------------------------------------------------------ privacy
    void buildPrivacy(lv_obj_t* pg) {
        w::header(pg, "Privacy");
        body_ = w::scrollBody(pg);
        w::section(body_, "Radios");
        option(body_, "Radio silence", onOff(cfg().radio_silence), [] {
            cfg().radio_silence = !cfg().radio_silence;
            changed();
        });
        // D39: the 112 call is off for now, so the notes promise it only when the feature is there.
        const std::string modem_stays = shell::model().features.emergency_call
                                            ? "the modem stays registered so 112 works"
                                            : "the modem stays registered";
        if (shell::model().features.lora_rx_only)
            note(body_, "Bothy stops transmitting: LoRa only listens, Wi-Fi and LTE data stay off; " + modem_stays +
                            ". Your interface settings are kept for when you turn it off.");
        else
            note(body_, "Wi-Fi and LTE data stay off; " + modem_stays +
                            ". LoRa RX-only is not in this firmware yet: LoRa still transmits (announces, replies).");
        option(body_, "Microphone", onOff(cfg().mic), [] {
            cfg().mic = !cfg().mic;
            changed();
        });
        note(body_, std::string("Off: Bothy records nothing, and a voice note being recorded is stopped and discarded. It "
                                "is a switch in the software: the microphone has no power switch of its own.") +
                        (shell::model().features.phone() ? " Calls use another microphone, wired to the modem." : ""));
        w::section(body_, "Home screen");
        option(body_, "Messages", previewText(cfg().lock_preview), [] {
            w::choose("Home screen shows", {{"No message icons", [] {
                                                 cfg().lock_preview = LockPreview::Hidden;
                                                 changed();
                                             }},
                                            {"Counts (default)", [] {
                                                 cfg().lock_preview = LockPreview::Count;
                                                 changed();
                                             }},
                                            {"Counts and newest text", [] {
                                                 cfg().lock_preview = LockPreview::Full;
                                                 changed();
                                             }}});
        });
        note(body_,
             "The home screen is also the lock screen, and e-paper keeps its image without power: whatever it shows "
             "stays readable by anyone holding the device.");
    }

    // ------------------------------------------------------------ security
    void buildSecurity(lv_obj_t* pg) {
        w::header(pg, "Security");
        body_ = w::scrollBody(pg);
        option(body_, "Auto-lock", autoLockText(cfg().auto_lock_s), [] {
            w::choose("Auto-lock after", {{"30 s", [] { cfg().auto_lock_s = 30; changed(); }},
                                          {"1 min", [] { cfg().auto_lock_s = 60; changed(); }},
                                          {"5 min", [] { cfg().auto_lock_s = 300; changed(); }},
                                          {"Never", [] { cfg().auto_lock_s = 0; changed(); }}});
        });
        info(body_, "PIN", "set");
        info(body_, "Storage encryption", "not yet");
        note(body_,
             "For now the lock only hides the screen. Messages, the mesh identity and the access codes are stored "
             "unencrypted on the device and the SD card. Encryption, a boot passphrase and a duress PIN come after "
             "testing.");
        w::button(w::buttonRow(body_), LV_SYMBOL_EYE_CLOSE " Lock now", [] { shell::lock(); }, true);
    }

    // ------------------------------------------------------------ display
    void buildDisplay(lv_obj_t* pg) {
        w::header(pg, "Display");
        body_ = w::scrollBody(pg);
        static const char* kLevels[] = {"Off", "Low", "Medium", "High"};
        option(body_, "Front light", kLevels[cfg().frontlight & 3], [] {
            cfg().frontlight = uint8_t((cfg().frontlight + 1) & 3);
            changed();
            shell::backend().setFrontlight(cfg().frontlight);
        });
        option(body_, "Keyboard light", onOff(cfg().kbd_backlight), [] {
            cfg().kbd_backlight = !cfg().kbd_backlight;
            changed();
        });
        option(body_, "Message banners", onOff(cfg().banners), [] {
            cfg().banners = !cfg().banners;
            changed();
        });
        note(body_, "Off: a new message only buzzes, and waits in Messages. On: a banner pops up over the app you are using.");
        option(body_, "Clean the screen", "", [] { shell::requestFullRefresh(); });
        note(body_, "Clean the screen runs a full refresh, which removes the faint ghosts partial refreshes leave.");
        const Settings& s = cfg();
        link(body_, "Touch keys",
             std::string(keyActionText(s.touch_keys[0])) + " · " + keyActionText(s.touch_keys[1]) + " · " +
                 keyActionText(s.touch_keys[2]),
             kKeys);
    }

    // ------------------------------------------------------------ about
    void buildAbout(lv_obj_t* pg) {
        w::header(pg, "About");
        body_ = w::scrollBody(pg);
        const Model& m = shell::model();
        info(body_, "Firmware", shell::version());
        info(body_, "Battery", m.status.battery_pct < 0 ? "--" : std::to_string(m.status.battery_pct) + "%" +
                                                                     (m.status.charging ? " charging" : ""));
        info(body_, "Storage", m.status.storage_ok ? "SD card" : "no SD card");
        note(body_,
             "Bothy: firmware for the LilyGO T-Deck Max. Reticulum and LXMF code is used under the Reticulum License.");
    }

    lv_obj_t* fields_[2] = {nullptr, nullptr};
    int fields_built_ = 0;
    std::string kept_[2];
    std::function<bool()> on_save_;
};

}  // namespace

App* makeSettings() { return new SettingsApp(); }

}  // namespace bothy::ui::apps
