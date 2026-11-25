// Settings: mobile network (calls, SMS), mesh radio, privacy, security, display. LTE data, Wi-Fi and the messenger
// gateway were deferred (D1) and are not part of the UI.
#include "../Shell.h"
#include "../Text.h"
#include "../Theme.h"
#include "../Widgets.h"
#include "Apps.h"

namespace bothy::ui::apps {

namespace {

using namespace bothy::model;

enum PageKind { kRoot, kNetwork, kRadio, kName, kPrivacy, kSecurity, kDisplay, kAbout };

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

Settings& cfg() { return shell::model().settings; }

void changed() { shell::settingsChanged(); }

class SettingsApp final : public PagedApp {
public:
    const char* id() const override { return "settings"; }
    const char* name() const override { return "Settings"; }
    const char* icon() const override { return LV_SYMBOL_SETTINGS; }
    char shortcut() const override { return 's'; }

    void onChange(const Change& c) override {
        if (!isOpen()) return;
        const int k = top().kind;
        if (k == kName) return;  // do not rebuild under the text field being edited
        if (c.what == Change::Settings || c.what == Change::Status || c.what == Change::Conversations) invalidate();
    }

protected:
    void build(lv_obj_t* root, const Page& p) override {
        field_ = nullptr;
        lv_obj_t* pg = w::page(root);
        switch (p.kind) {
            case kRoot: buildRoot(pg); break;
            case kNetwork: buildNetwork(pg); break;
            case kRadio: buildRadio(pg); break;
            case kName: buildText(pg, "Display name", cfg().display_name, "Shown in your announces",
                                  [](const std::string& v) { cfg().display_name = v.empty() ? "Bothy" : v; });
                break;
            case kPrivacy: buildPrivacy(pg); break;
            case kSecurity: buildSecurity(pg); break;
            case kDisplay: buildDisplay(pg); break;
            case kAbout: buildAbout(pg); break;
        }
    }

    bool onKey(uint32_t k) override {
        if (field_ && k == LV_KEY_ENTER) {
            saveField();
            return true;
        }
        return false;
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

    // ------------------------------------------------------------ root
    void buildRoot(lv_obj_t* pg) {
        w::header(pg, "Settings");
        body_ = w::scrollBody(pg);
        const Model& m = shell::model();
        struct Item {
            const char* title;
            std::string sub;
            int page;
        };
        const Item items[] = {
            {"Mobile network", modemText(m.status), kNetwork},
            {"Mesh radio", std::string("LoRa ") + (cfg().lora_tx ? "RX/TX" : "RX only") + " · " + cfg().display_name, kRadio},
            {"Privacy", "radios, mic, home screen", kPrivacy},
            {"Security", "auto-lock " + autoLockText(cfg().auto_lock_s), kSecurity},
            {"Display", "light, message banners", kDisplay},
            {"About", shell::version(), kAbout},
        };
        for (const auto& it : items) {
            const int pgk = it.page;
            w::row(body_, it.title, it.sub, LV_SYMBOL_RIGHT, [this, pgk] { push(pgk); });
        }
    }

    // ------------------------------------------------------------ mobile network
    void buildNetwork(lv_obj_t* pg) {
        w::header(pg, "Mobile network");
        body_ = w::scrollBody(pg);
        const Status& st = shell::model().status;
        info(body_, "Operator", modemText(st));
        option(body_, "Modem", cfg().modem_power ? "On" : "Off", [] { toggleModem(); });
        note(body_, "Calls and SMS. Bothy has no mobile data (D1).");
    }

    static void toggleModem() {
        if (cfg().modem_power) {
            w::confirm("Turn the modem off?", "No calls, SMS or mobile data until you turn it on again.", "Turn off",
                       [] {
                           cfg().modem_power = false;
                           changed();
                       });
        } else {
            cfg().modem_power = true;
            changed();
        }
    }

    // ------------------------------------------------------------ text field page (display name)
    using Setter = void (*)(const std::string&);
    void buildText(lv_obj_t* pg, const char* title, const std::string& value, const char* hint, Setter set) {
        setter_ = set;
        w::header(pg, title, "Save", [this] { saveField(); });
        body_ = w::scrollBody(pg);
        lv_obj_set_style_pad_all(body_, 4, 0);
        field_ = w::textarea(body_, hint, true);
        lv_textarea_set_max_length(field_, 63);
        lv_textarea_set_text(field_, value.c_str());
        note(body_, hint);
        lv_group_focus_obj(field_);
    }
    void saveField() {
        if (!field_ || !setter_) return;
        setter_(lv_textarea_get_text(field_));
        field_ = nullptr;
        changed();
        onBack();
    }

    // ------------------------------------------------------------ mesh radio
    void buildRadio(lv_obj_t* pg) {
        w::header(pg, "Mesh radio");
        body_ = w::scrollBody(pg);
        option(body_, "Display name", cfg().display_name, [this] { push(kName); });
        option(body_, "LoRa transmit", cfg().lora_tx ? "On" : "RX only", [] {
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
        info(body_, "Region", "EU868");
        w::section(body_, "Radio profile");
        note(body_, shell::model().mesh.lora_summary);
        note(body_,
             "Frequency, bandwidth, spreading factor and coding rate come from the network and must match every node "
             "on the mesh. They are not changed from here.");
    }

    // ------------------------------------------------------------ privacy
    void buildPrivacy(lv_obj_t* pg) {
        w::header(pg, "Privacy");
        body_ = w::scrollBody(pg);
        w::section(body_, "Radios");
        option(body_, "Modem (calls, SMS)", cfg().modem_power ? "On" : "Off", [] { toggleModem(); });
        option(body_, "LoRa transmit", cfg().lora_tx ? "On" : "RX only", [] {
            cfg().lora_tx = !cfg().lora_tx;
            changed();
        });
        option(body_, "Microphone", onOff(cfg().mic), [] {
            cfg().mic = !cfg().mic;
            changed();
        });
        note(body_, "Off means the power rail is off. The call microphone belongs to the modem.");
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
             "For now the lock only hides the screen. Messages, SMS and the mesh identity are stored unencrypted on "
             "the device and the SD card. Encryption, a boot passphrase and a duress PIN come after testing.");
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
        w::section(body_, "LXMF address");
        note(body_, m.mesh.identity_hash);
        note(body_,
             "Bothy: firmware for the LilyGO T-Deck Max. Reticulum and LXMF code is used under the Reticulum License.");
    }

    lv_obj_t* field_ = nullptr;
    Setter setter_ = nullptr;
};

}  // namespace

App* makeSettings() { return new SettingsApp(); }

}  // namespace bothy::ui::apps
