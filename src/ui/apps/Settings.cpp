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
    kLte,
    kHub,
    kReticulum,
    kName,
    kAdvanced,
    kIfac,  // arg: 0 = LoRa, 1 = LTE hub
    kKeys,
    kPrivacy,
    kSecurity,
    kDisplay,
    kAbout,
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

    void onChange(const Change& c) override {
        if (!isOpen()) return;
        const int k = top().kind;
        if (fields_[0]) return;  // never rebuild under a text field being edited
        // Only the pages that show live state follow Status/Mesh: a rebuild is an e-paper refresh.
        const bool live = k == kRoot || k == kInterfaces || k == kLora || k == kLte || k == kHub || k == kAbout ||
                          k == kReticulum;
        if (c.what == Change::Settings || (live && (c.what == Change::Status || c.what == Change::Mesh)))
            invalidate();
    }

protected:
    void build(lv_obj_t* root, const Page& p) override {
        fields_[0] = fields_[1] = nullptr;
        lv_obj_t* pg = w::page(root);
        switch (p.kind) {
            case kRoot: buildRoot(pg); break;
            case kInterfaces: buildInterfaces(pg); break;
            case kLora: buildLora(pg); break;
            case kLte: buildLte(pg); break;
            case kHub: buildHub(pg); break;
            case kReticulum: buildReticulum(pg); break;
            case kName: buildName(pg); break;
            case kAdvanced: buildAdvanced(pg); break;
            case kIfac: buildIfac(pg, p.arg); break;
            case kKeys: buildKeys(pg); break;
            case kPrivacy: buildPrivacy(pg); break;
            case kSecurity: buildSecurity(pg); break;
            case kDisplay: buildDisplay(pg); break;
            case kAbout: buildAbout(pg); break;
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
        w::valueRow(body, label, "", {});
        lv_obj_t* r = lv_obj_get_child(body, lv_obj_get_child_cnt(body) - 1);
        lv_obj_t* v = lv_label_create(r);
        lv_obj_remove_style_all(v);
        lv_label_set_text(v, text::foldForFont(value).c_str());
    }
    void note(lv_obj_t* body, const std::string& t) { w::label(body, t, theme::kFontSmall); }
    void link(lv_obj_t* body, const std::string& title, const std::string& sub, int page, uint32_t arg = 0) {
        w::row(body, title, sub, LV_SYMBOL_RIGHT, [this, page, arg] { push(page, arg); });
    }
    lv_obj_t* field(const char* hint, const std::string& value, uint32_t max_len, bool password = false) {
        lv_obj_t* f = w::textarea(body_, hint, true);
        lv_textarea_set_max_length(f, max_len);
        if (password) {
            lv_textarea_set_password_mode(f, true);
            lv_textarea_set_password_show_time(f, 0);  // no delayed masking: it would be one more refresh
        }
        lv_textarea_set_text(f, value.c_str());
        return f;
    }
    std::string fieldText(int i) const { return fields_[i] ? lv_textarea_get_text(fields_[i]) : ""; }
    void save_() {
        if (!on_save_) return;
        if (on_save_()) {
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
        link(body_, "Interfaces", "LoRa " + loraState() + " · LTE " + lteState(), kInterfaces);
        link(body_, "Reticulum", s.display_name + " · announce " + minutesText(s.announce_min), kReticulum);
        link(body_, "Privacy", s.radio_silence ? "radio silence ON" : "radio silence, mic, home screen", kPrivacy);
        link(body_, "Security", "auto-lock " + autoLockText(s.auto_lock_s), kSecurity);
        link(body_, "Display", "light, message banners", kDisplay);
        link(body_, "Touch keys",
             std::string(keyActionText(s.touch_keys[0])) + " · " + keyActionText(s.touch_keys[1]) + " · " +
                 keyActionText(s.touch_keys[2]),
             kKeys);
        link(body_, "About", shell::version(), kAbout);
    }

    // ------------------------------------------------------------ interfaces
    void buildInterfaces(lv_obj_t* pg) {
        w::header(pg, "Interfaces");
        body_ = w::scrollBody(pg);
        const Model& m = shell::model();
        w::row(body_, "LoRa", "868 MHz mesh radio", loraState(), [this] { push(kLora); });
        w::row(body_, "LTE", "Reticulum hub " + hubText(), lteState(), [this] { push(kLte); });
        if (m.settings.radio_silence) note(body_, "Radio silence is on (Privacy): LoRa only listens, LTE data is off.");
        note(body_,
             "Reticulum sends each message over the interface it learned the path from; both interfaces run at the "
             "same time. LoRa costs little and is always listening. LTE reaches the network from anywhere through "
             "your hub, at a much higher battery cost.");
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
        option(body_, "Transmit power", std::to_string(cfg().lora_tx_power_dbm) + " dBm", [] {
            w::choose("Transmit power", {{"22 dBm (default)", [] { cfg().lora_tx_power_dbm = 22; changed(); }},
                                         {"20 dBm", [] { cfg().lora_tx_power_dbm = 20; changed(); }},
                                         {"17 dBm", [] { cfg().lora_tx_power_dbm = 17; changed(); }},
                                         {"14 dBm", [] { cfg().lora_tx_power_dbm = 14; changed(); }},
                                         {"10 dBm", [] { cfg().lora_tx_power_dbm = 10; changed(); }}});
        });
        note(body_,
             "EU rules: 868.0-868.6 MHz allows 25 mW ERP (about 14 dBm) at 1% duty cycle, and the network's 868 MHz "
             "channel also extends below that band. 22 dBm is above the limit; lower it if you need to comply.");
        w::section(body_, "Radio profile");
        info(body_, "Region", "EU868");
        note(body_, shell::model().mesh.lora_summary);
        note(body_,
             "Frequency, bandwidth, spreading factor and coding rate come from the network and must match every node "
             "on the mesh. They are not changed from here. Access code: Reticulum > Advanced.");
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
                note(body_, "No Reticulum over LTE. The modem stays registered for 112.");
                break;
        }

        w::section(body_, "Reticulum hub");
        option(body_, "Hub", hubText(), [this] { push(kHub); });
        if (!s.hub_host.empty())
            info(body_, "Connection", m.status.hub_up                     ? "connected"
                                      : m.status.data == DataLink::Up     ? "connecting"
                                                                          : "waits for data");
        note(body_,
             "Your transport node, reached over TCP. Without a hub, LTE data has nothing to carry. APN: the "
             "network's default bearer; changing it writes modem settings (console, owner only).");
    }

    static void toggleModem() {
        if (cfg().modem_power) {
            w::confirm("Turn the modem off?",
                       "No emergency calls (112) and no Reticulum over LTE until you turn it on again.", "Turn off", [] {
                           cfg().modem_power = false;
                           changed();
                       });
        } else {
            cfg().modem_power = true;
            changed();
        }
    }

    void buildHub(lv_obj_t* pg) {
        w::header(pg, "Reticulum hub", "Save", [this] { save_(); });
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

    // ------------------------------------------------------------ reticulum
    void buildReticulum(lv_obj_t* pg) {
        w::header(pg, "Reticulum");
        body_ = w::scrollBody(pg);
        const Model& m = shell::model();
        const Settings& s = cfg();
        w::section(body_, "Identity");
        option(body_, "Display name", s.display_name, [this] { push(kName); });
        note(body_, "LXMF address " + (m.mesh.identity_hash.empty() ? std::string("(starting)") : m.mesh.identity_hash));

        w::section(body_, "Announces");
        option(body_, "Announce every", minutesText(s.announce_min), [] {
            w::choose("Announce every", {{"30 min (default)", [] { cfg().announce_min = 30; changed(); }},
                                         {"1 h", [] { cfg().announce_min = 60; changed(); }},
                                         {"2 h", [] { cfg().announce_min = 120; changed(); }},
                                         {"6 h", [] { cfg().announce_min = 360; changed(); }},
                                         {"Off", [] { cfg().announce_min = 0; changed(); }}});
        });
        note(body_, "Announces let other nodes find you. Off: only when you announce from the Mesh app.");

        w::section(body_, "Propagation node");
        option(body_, "Use a propagation node", s.propagation ? "Auto" : "Off", [] {
            cfg().propagation = !cfg().propagation;
            changed();
        });
        if (s.propagation) {
            info(body_, "Node", m.mesh.propagation_node.empty() ? "none heard yet" : m.mesh.propagation_node);
            if (!m.mesh.sync_state.empty()) info(body_, "Last sync", m.mesh.sync_state);
        }
        note(body_, "It keeps messages for you while you are unreachable; Sync now and the timed sync fetch them.");

        link(body_, "Advanced", "access codes, stamps, ratchets", kAdvanced);
    }

    void buildName(lv_obj_t* pg) {
        w::header(pg, "Display name", "Save", [this] { save_(); });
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
        option(body_, "LoRa", s.lora_ifac.on() ? "On" : "Off", [this] { push(kIfac, 0); });
        option(body_, "LTE hub", s.hub_ifac.on() ? "On" : "Off", [this] { push(kIfac, 1); });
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
        w::header(pg, which == 0 ? "LoRa access code" : "Hub access code", "Save", [this] { save_(); });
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
        if (shell::model().features.lora_rx_only)
            note(body_,
                 "Bothy stops transmitting: LoRa only listens and LTE data stays off. The modem stays registered so "
                 "112 works. Your interface settings are kept for when you turn it off.");
        else
            note(body_,
                 "LTE data stays off; the modem stays registered so 112 works. LoRa RX-only is not in this firmware "
                 "yet: LoRa still transmits (announces, replies).");
        option(body_, "Microphone", onOff(cfg().mic), [] {
            cfg().mic = !cfg().mic;
            changed();
        });
        note(body_, "Off means the power rail is off. The 112 call microphone belongs to the modem.");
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
    std::function<bool()> on_save_;
};

}  // namespace

App* makeSettings() { return new SettingsApp(); }

}  // namespace bothy::ui::apps
