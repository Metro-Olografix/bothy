#include "../I18n.h"
#include <memory>
// Settings — configuration only; the live state of the node is in the Mesh app.
//
// Navigation: Connectivity (physical links), Reticulum (protocol and TCP hub), Device,
// Privacy, Notifications and About. Keep controls in one place; status belongs in Mesh.
#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <sstream>

#include "../Shell.h"
#include "../ClockSettings.h"
#include "../PasscodePolicy.h"
#include "../Text.h"
#include "../Theme.h"
#include "../assets/assets.h"
#include "../Widgets.h"
#include "Apps.h"

namespace bothy::ui::apps {

namespace {

using namespace bothy::model;

enum PageKind {
    kRoot, kDevice, kProtection, kAlerts, kBluetooth,
    kLanguage,
    kTime,
    kNtp,
    kNtpHost,
    kWifiIp,
    kWifiStatic,
    kEmergency,
    kEmergencyNumber,
    kEmergencyLxmf,
    kKeyHelp,
    kSetTime,
    kTimezone,
    kNotifications,kNotificationEvents,kNotificationDevice,kNotificationRooms,kNotificationProfile,kComposeTone,kComposeBuzz,
    kUplink,
    kInterfaces,
    kLora,
    kLte,kSim,kSimPin,kSimUssd,kTraffic,
    kHub,
    kWifi,
    kWifiScan,
    kWifiAdd,  // arg: index in model.wifi_scan, or kManual to type the name
    kReticulum,
    kName,kUsb,
    kAdvanced,
    kIfac,  // arg: 0 = LoRa, 1 = TCP transport
    kKeys,
    kPrivacy,
    kSecurity,
    kPasscode,
    kDisplay,
    kFonts,
    kFontSizes,
    kFind,
    kWallpapers,
    kAbout,
    kPropagation,
    kHelp,  // the notes of the page below it (help_), when they did not fit on that page
};

const char* onOff(bool b) { return b ? TR("On") : TR("Off"); }

const char* alertName(unsigned i){
    switch(static_cast<notify::Event>(i)){
      case notify::Event::Sms:return TR("SMS");
      case notify::Event::Lxmf:return TR("LXMF Direct");
      case notify::Event::Rrc:return TR("RRC channels");
      case notify::Event::Bluetooth:return TR("BT Chat");
      case notify::Event::IncomingCall:return TR("Incoming call");
      case notify::Event::MissedCall:return TR("Missed call");
      case notify::Event::LowBattery:return TR("Battery low");
      case notify::Event::PublicWarning:return TR("Public warning");
      case notify::Event::Fall:return TR("Fall detected");
      case notify::Event::DeliveryFailed:return TR("Delivery failed");
      case notify::Event::Charging:return TR("Charging");
      default:return "";
    }
}
const char* alertMode(unsigned m){switch(m){case 1:return TR("Sound only");case 2:return TR("Vibration only");case 3:return TR("Sound & vibration");default:return TR("Silent");}}
const char* previewText(LockPreview p) {
    switch (p) {
        case LockPreview::Hidden: return TR("No icons");
        case LockPreview::Count: return TR("Counts");
        case LockPreview::Full: return TR("Text");
    }
    return "";
}

std::string autoLockText(uint16_t s) {
    if (s == 0) return TR("Never");
    if (s < 60) return std::to_string(s) + " s";
    return std::to_string(s / 60) + " min";
}

std::string minutesText(uint16_t m) {
    if (m == 0) return TR("Off");
    if (m % 60 == 0) return std::to_string(m / 60) + " h";
    return std::to_string(m) + " min";
}

const char* keyActionText(KeyAction a) {
    switch (a) {
        case KeyAction::Back: return TR("Back");
        case KeyAction::Home: return TR("Home / apps");
        case KeyAction::Action: return TR("Main action");
        case KeyAction::ScrollDown: return TR("Page down");
        case KeyAction::ScrollUp: return TR("Page up");
        case KeyAction::Messages: return "LXMF";
        case KeyAction::Mesh: return TR("LXMF node");
        case KeyAction::Sync: return TR("Sync now");
        case KeyAction::Lock: return TR("Lock");
        case KeyAction::VoiceNote: return TR("Voice note");
        case KeyAction::None: return TR("Nothing");
    }
    return "";
}

const char* dataModeText(LteData d) {
    switch (d) {
        case LteData::Off: return TR("Off");
        case LteData::OnDemand: return TR("On demand");
        case LteData::Always: return TR("Always on");
    }
    return "";
}

constexpr uint32_t kManual = 0xFFFFFFFFu;

const char* priorityText(UplinkPriority p) {
    switch (p) {
        case UplinkPriority::WifiFirst: return TR("Wi-Fi, then LTE");
        case UplinkPriority::LteFirst: return TR("LTE, then Wi-Fi");
        case UplinkPriority::WifiOnly: return TR("Wi-Fi only");
        case UplinkPriority::LteOnly: return TR("LTE only");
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
    if(!m.settings.lora_power)return TR("Off");
    if (!m.status.lora_ok) return TR("down");
    if (!m.loraTransmits()) return TR("RX only");
    return "RX/TX";
}

// What the LTE interface is doing.
std::string lteState() {
    const Model& m = shell::model();
    const Settings& s = m.settings;
    if (!s.modem_power || m.status.modem == ModemState::Off) return TR("modem off");
    if (s.radio_silence) return TR("silenced");
    if (s.lte_data == LteData::Off) return TR("data off");
    switch (m.status.data) {
        case DataLink::Starting: return TR("connecting");
        case DataLink::Failed: return TR("data failed");
        case DataLink::Up: return s.hub_host.empty() ? TR("data up") : m.status.hub_up ? TR("hub up") : TR("data up");
        case DataLink::Down: break;
    }
    return s.lte_data == LteData::OnDemand ? TR("on demand") : TR("data down");
}

// What the Wi-Fi interface is doing.
std::string wifiState() {
    const Model& m = shell::model();
    const Settings& s = m.settings;
    if (s.uplink_priority == UplinkPriority::LteOnly) return TR("not used");
    if (!s.wifi_on) return TR("off");
    if (s.radio_silence) return TR("silenced");
    switch (m.status.wifi) {
        case WifiState::Connected: return m.status.wifi_ssid;
        case WifiState::Connecting: return TR("joining");
        case WifiState::NoNetwork: return s.wifi_networks.empty() ? TR("no networks") : TR("out of range");
        case WifiState::Off: break;
    }
    return TR("off");
}

std::string uplinkText() {
    switch (shell::model().status.uplink) {
        case Uplink::Wifi: return TR("via Wi-Fi");
        case Uplink::Lte: return TR("via LTE");
        case Uplink::None: break;
    }
    return TR("no IP link");
}

std::string hubText() {
    const Settings& s = cfg();
    if (s.hub_host.empty()) return TR("not set");
    return s.hub_host + ":" + std::to_string(s.hub_port);
}

class SettingsApp final : public PagedApp {
public:
    const char* id() const override { return "settings"; }
    const char* name() const override { return TR("Settings"); }
    const char* icon() const override { return LV_SYMBOL_SETTINGS; }
    char shortcut() const override { return 's'; }

    usbconfig::Phase usb_phase_=usbconfig::Phase::Idle;
    void onPause()override{shell::backend().usbConfigStop();usb_phase_=usbconfig::Phase::Idle;}
    void onStop()override{shell::backend().usbConfigStop();usb_phase_=usbconfig::Phase::Idle;PagedApp::onStop();}
    bool onBack()override{if(isOpen()&&top().kind==kUsb){shell::backend().usbConfigStop();usb_phase_=usbconfig::Phase::Idle;}return PagedApp::onBack();}
    void tick(uint32_t now)override{
        if(isOpen()&&top().kind==kUsb){auto p=shell::backend().usbConfigTick();if(p!=usb_phase_){usb_phase_=p;invalidate();}}
        PagedApp::tick(now);
    }
    void onChange(const Change& c) override {
        if (!isOpen()) return;
        const int k = top().kind;
        if (fields_[0] || k == kWifiAdd || k == kFind) return;  // never rebuild under a text field being edited
        // Only the pages that show live state follow Status/Mesh: a rebuild is an e-paper refresh.
        const bool live = k == kTime || k == kNtp || k == kInterfaces || k == kLora || k == kLte || k == kSim || k == kHub || k == kAbout ||
                          k == kReticulum || k == kWifi || k == kWifiScan || k == kPropagation;
        if (c.what == Change::Settings || (live && (c.what == Change::Status || c.what == Change::Mesh)))
            invalidate();
    }

protected:
    void build(lv_obj_t* root, const Page& p) override {
        for(auto& f:fields_)f=nullptr;
        on_save_ = {};composer_key_={};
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
        help_title_ = title ? lv_label_get_text(title) : TR("Help");
    }

    void buildPage(lv_obj_t* pg, const Page& p) {
        switch (p.kind) {
            case kRoot: buildRoot(pg); break;
            case kDevice: buildDevice(pg); break;
            case kProtection: buildProtection(pg); break;
            case kAlerts: buildAlerts(pg); break;
            case kBluetooth: buildBluetooth(pg); break;
            case kLanguage: buildLanguage(pg); break;
            case kTime: buildTime(pg); break;
            case kNtp: buildNtp(pg); break;
            case kNtpHost: buildNtpHost(pg); break;
            case kWifiIp: buildWifiIp(pg,p.arg); break;
            case kWifiStatic: buildWifiStatic(pg,p.arg); break;
            case kEmergency: buildEmergency(pg); break;
            case kEmergencyNumber: buildEmergencyNumber(pg); break;
            case kEmergencyLxmf: buildEmergencyLxmf(pg); break;
            case kKeyHelp: buildKeyHelp(pg); break;
            case kSetTime: buildSetTime(pg); break;
            case kTimezone: buildTimezone(pg); break;
            case kNotifications: buildNotifications(pg); break;
            case kNotificationEvents: buildNotificationList(pg,false);break;
            case kNotificationDevice: buildNotificationList(pg,true);break;
            case kNotificationRooms: buildNotificationRooms(pg);break;
            case kNotificationProfile: buildNotificationProfile(pg);break;
            case kComposeTone: buildComposer(pg,false);break;
            case kComposeBuzz: buildComposer(pg,true);break;
            case kUplink: buildUplink(pg); break;
            case kInterfaces: buildInterfaces(pg); break;
            case kLora: buildLora(pg); break;
            case kLte: buildLte(pg); break;
            case kTraffic: buildTraffic(pg); break;
            case kSim: buildSim(pg); break;
            case kSimPin: buildSimEntry(pg,p.arg==2,false); break;
            case kSimUssd: buildSimEntry(pg,false,true); break;
            case kHub: buildHub(pg); break;
            case kWifi: buildWifi(pg); break;
            case kWifiScan: buildWifiScan(pg); break;
            case kWifiAdd: buildWifiAdd(pg, p.arg); break;
            case kReticulum: buildReticulum(pg); break;
            case kName: buildName(pg,p.arg); break;
            case kUsb: buildUsb(pg);break;
            case kAdvanced: buildAdvanced(pg); break;
            case kIfac: buildIfac(pg, p.arg); break;
            case kKeys: buildKeys(pg); break;
            case kPrivacy: buildPrivacy(pg); break;
            case kSecurity: buildSecurity(pg); break;
            case kPasscode: buildPasscode(pg); break;
            case kDisplay: buildDisplay(pg); break;
            case kFonts: buildFonts(pg); break;
            case kFontSizes: buildFontSizes(pg); break;
            case kFind: buildFind(pg); break;
            case kWallpapers: buildWallpapers(pg); break;
            case kAbout: buildAbout(pg); break;
            case kPropagation: buildPropagation(pg); break;
        }
    }

    bool onKey(uint32_t k) override {
        if(composer_key_&&composer_key_(k))return true;
        if (!fields_[0] || k != LV_KEY_ENTER) return false;
        for(size_t i=0;i+1<5;++i)if(fields_[i+1] && w::focused()==fields_[i]){
            lv_group_focus_obj(fields_[i+1]);lv_obj_scroll_to_view(fields_[i+1],LV_ANIM_OFF);return true;
        }
        save_();
        return true;
    }

private:
    void option(lv_obj_t* body, const std::string& label, const std::string& value, w::Fn fn) {
        w::valueRow(body, label, value, std::move(fn));
    }
    void info(lv_obj_t* body, const std::string& label, const std::string& value) {
        w::valueRow(body, label, value, {});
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
        lv_textarea_set_text(f, value.c_str());
        return f;
    }
    std::vector<lv_obj_t*> notes_;  // this page's explanations, in order (fitWithoutScrolling)
    std::string help_, help_title_;
    std::string fieldText(int i) const { return fields_[i] ? lv_textarea_get_text(fields_[i]) : ""; }
    void save_() {
        if (!on_save_) return;
        if (on_save_()) {
            for(auto& f:fields_)f=nullptr;
            changed();
            onBack();
        }
    }

    // ------------------------------------------------------------ root
    void buildRoot(lv_obj_t* pg) {
        w::header(pg,TR("Settings"),TR("Find"),[this]{push(kFind);});
        body_=w::scrollBody(pg);
        lv_obj_set_style_pad_top(body_,1,0);
        // Group by task, not by implementation. Lock and Power remain pinned below.
        auto nav=[this](const char* title,int page) {
            auto* row=w::row(body_,title,"",LV_SYMBOL_RIGHT,[this,page]{push(page);});
            lv_obj_set_style_min_height(row,24,0);
            lv_obj_set_style_pad_ver(row,2,0);
            lv_obj_set_style_pad_hor(row,6,0);
            lv_obj_set_height(row,24);
            auto* top=lv_obj_get_child(row,0);
            auto* label=lv_obj_get_child(top,0);
            const auto* f=theme::kFontEmphasis;
            // Keep each navigation line intact, including the 2x bitmap role.
            if(lv_font_get_line_height(f)>21 || lv_txt_get_width(title,std::strlen(title),f,0,LV_TEXT_FLAG_NONE)>178)
                f=theme::fontFor(theme::selectedFontPack(),theme::FontRole::Emphasis,0);
            if(lv_txt_get_width(title,std::strlen(title),f,0,LV_TEXT_FLAG_NONE)>178)f=theme::fontFor(theme::selectedFontPack(),theme::FontRole::Small,0);
            if(lv_txt_get_width(title,std::strlen(title),f,0,LV_TEXT_FLAG_NONE)>178)f=theme::kFontStatus;
            lv_obj_set_style_text_font(label,f,0);
            lv_label_set_long_mode(label,LV_LABEL_LONG_DOT);
            lv_obj_set_height(label,lv_font_get_line_height(f));
        };
        nav(TR("Language"),kLanguage);
        nav(TR("Display & fonts"),kDisplay);
        nav(TR("Device & controls"),kDevice);
        nav(TR("Connections"),kInterfaces);
        nav("Reticulum",kReticulum);
        nav(TR("Security & privacy"),kProtection);
        nav(TR("Alerts & SOS"),kAlerts);
        nav(TR("About"),kAbout);
        auto* actions=w::buttonRow(pg);
        lv_obj_set_style_pad_all(actions,3,0);
        const auto* f=theme::fontFor(theme::selectedFontPack(),theme::FontRole::Body,0);
        auto action=[&](const char* name,w::Fn fn){auto* b=w::button(actions,name,std::move(fn));lv_obj_set_size(b,73,32);auto* label=lv_obj_get_child(b,0);auto* fit=f;if(lv_txt_get_width(name,std::strlen(name),fit,0,LV_TEXT_FLAG_NONE)>65)fit=theme::kFontStatus;lv_obj_set_style_text_font(label,fit,0);lv_obj_set_style_pad_all(b,0,0);lv_obj_center(label);};
        action(TR("Lock"),[]{shell::lock();});
        action(TR("Power"),[]{shell::powerMenu();});
        action(cfg().mute_audio?TR("Unmute"):TR("Mute"),[]{cfg().mute_audio=!cfg().mute_audio;changed();});
    }

    void buildDevice(lv_obj_t* pg){w::header(pg,TR("Device & controls"));body_=w::scrollBody(pg);
        link(body_,TR("Device name"),cfg().display_name,kName);
        link(body_,TR("Date & time"),"",kTime);link(body_,TR("Keys"),"",kKeys);
        link(body_,TR("USB Configuration"),"",kUsb);
        option(body_,TR("Show shortcuts"),onOff(cfg().show_shortcuts),[]{cfg().show_shortcuts=!cfg().show_shortcuts;changed();});
    }
    void buildProtection(lv_obj_t* pg){w::header(pg,TR("Security & privacy"));body_=w::scrollBody(pg);
        link(body_,TR("Screen lock"),"",kSecurity);link(body_,TR("Privacy"),"",kPrivacy);
    }
    void buildAlerts(lv_obj_t* pg){w::header(pg,TR("Alerts & SOS"));body_=w::scrollBody(pg);
        link(body_,TR("Notifications"),"",kNotifications);link(body_,TR("Emergency"),"",kEmergency);
    }
    void buildBluetooth(lv_obj_t* pg){w::header(pg,TR("Bluetooth"));body_=w::scrollBody(pg);
        option(body_,TR("Bluetooth"),onOff(cfg().bluetooth_on),[]{cfg().bluetooth_on=!cfg().bluetooth_on;changed();});
        w::button(w::buttonRow(body_),TR("BT Chat"),[]{shell::openApp("btchat");});
        note(body_,TR("BLE only. This chip cannot connect to Bluetooth headphones or microphones."));
    }

    // Search aliases describe the action people want, not internal
    // implementation names. Results route to the actual settings pages.
    struct Route { const char* title; const char* terms; int page; };
    static std::vector<Route> routes() {
        const std::vector<Route> all={
            {TR("Language"),TR("language locale translation english italian spanish"),kLanguage},
            {TR("Font family"),TR("font typography text typeface open sans atkinson dejavu proggy progcleanco carattere font"),kFonts},
            {TR("Text size"),TR("font size large small compact standard bigger smaller text readability dimensione grande piccolo caratteri"),kFontSizes},
            {TR("Wallpaper"),TR("picture image lock screen sd art cyberdeck antenna sfondo immagine"),kWallpapers},
            {TR("Display & fonts"),TR("brightness frontlight front light keyboard backlight ghosting refresh luce luminosita schermo"),kDisplay},
            {TR("Set date & time"),TR("clock time date hour manual calendar data ora orario"),kSetTime},
            {TR("Time zone"),TR("timezone zone utc daylight saving clock"),kTimezone},
            {TR("Show shortcuts"),TR("keyboard shortcut icons"),kDevice},
            {TR("Bluetooth"),TR("bluetooth ble pairing devices"),kBluetooth},
            {TR("Keys"),TR("keyboard buttons controls shortcut key touch remap side haptic vibration"),kKeys},
            {TR("Network time"),TR("ntp sntp automatic clock pool server time network"),kNtp},
            {TR("Emergency"),TR("sos contact emergency 112 power off"),kEmergency},
            {"LoRa",TR("radio antenna power transmit rx tx transmission frequency potenza antenna frequenza"),kLora},
            {"Wi-Fi",TR("wifi wireless internet ssid password network"),kWifi},
            {TR("Mobile network"),TR("lte 4g calls sms sim modem mobile data apn"),kLte},
            {"SIM", "PIN PUK USSD",kSim},
            {TR("Reticulum over IP"),TR("tcp hub ip transport uplink wifi lte priority reticulum"),kUplink},
            {TR("Device name"),TR("reticulum identity alias name"),kName},
            {TR("USB Configuration"),"USB",kUsb},
            {TR("Propagation node"),TR("reticulum messages sync propagation relay"),kPropagation},
            {TR("Reticulum advanced"),TR("ifac encryption ratchet stamps advanced reticulum"),kAdvanced},
            {TR("Screen lock"),TR("pin lock security timeout inactivity auto-lock flash encryption blocco sicurezza"),kSecurity},
            {TR("Change passcode"),TR("pin passcode password unlock change security"),kPasscode},
            {TR("Privacy"),TR("radio silence airplane microphone mic privacy off"),kPrivacy},
            {TR("Notifications"),TR("alert vibration sound message preview notification home"),kNotifications},
            {TR("About"),TR("version firmware storage battery device about"),kAbout},
        };
        return all;
    }
    void buildLanguage(lv_obj_t* pg) {
        w::header(pg,TR("Language"));body_=w::scrollBody(pg);
        for(uint8_t n=0;n<3;++n) {
            const auto l=i18n::valid(n);
            w::row(body_,i18n::name(l),"",cfg().language==l?LV_SYMBOL_OK:"",[l]{
                cfg().language=l;changed();
            });
        }
        note(body_,TR("The interface updates immediately. Your choice is saved."));
    }
    void buildFind(lv_obj_t* pg) {
        w::header(pg,TR("Find a setting"));
        body_=w::scrollBody(pg);
        auto* query=w::textarea(body_,TR("Search settings"),true);
        lv_textarea_set_max_length(query,64);
        auto* result=lv_obj_create(body_);lv_obj_remove_style_all(result);
        lv_obj_set_size(result,LV_PCT(100),LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(result,LV_FLEX_FLOW_COLUMN);
        lv_obj_clear_flag(result,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
        auto update=[this,query,result]{
            lv_obj_clean(result);
            std::string q=lv_textarea_get_text(query);
            q=i18n::searchFold(q);
            std::vector<std::string> tokens;std::istringstream input(q);std::string word;
            while(input>>word)tokens.push_back(word);
            if(tokens.empty()){w::label(result,TR("Try font, clock, LoRa or PIN."),theme::kFontSmall);return;}
            unsigned matches=0;
            for(const auto& route:routes()) {
                std::string hay=std::string(route.title)+" "+route.terms;
                hay=i18n::searchFold(hay);
                bool found=true;for(const auto& t:tokens) if(hay.find(t)==std::string::npos){found=false;break;}
                if(found){++matches;int page=route.page;w::row(result,route.title,"",LV_SYMBOL_RIGHT,[this,page]{push(page);});}
            }
            if(!matches)w::label(result,TR("No matching settings."),theme::kFontSmall);
        };
        w::on(query,LV_EVENT_VALUE_CHANGED,update);
        update();
        lv_group_focus_obj(query);
    }

    void buildTime(lv_obj_t* pg) {
        w::header(pg, TR("Date & time"));
        body_ = w::scrollBody(pg);
        auto date = bothy::clock::formatLocal(shell::now());
        w::row(body_, date.empty() ? TR("Clock unset") : date, TR("Current local time"), "", {});
        const auto* z = bothy::clock::zone(cfg().timezone_idx);
        link(body_, TR("Time zone"), z ? TR(z->name) : TR("Saved time zone"), kTimezone);
        link(body_, TR("Set date & time"), TR("Enter the local date and time"), kSetTime);
        link(body_, TR("Network time (NTP)"),cfg().ntp_enabled?(shell::model().status.ntp_synced?TR("Synchronized"):TR("Automatic")):TR("Off"),kNtp);
        option(body_,TR("GNSS"),onOff(cfg().gnss_on),[]{cfg().gnss_on=!cfg().gnss_on;changed();});
        note(body_, TR("GNSS and network time may correct the clock. After total power loss, set it again if no time source is available."));
    }

    void buildNtp(lv_obj_t* pg) {
        w::header(pg,TR("Network time"));
        body_=w::scrollBody(pg);
        option(body_,TR("Automatic NTP"),onOff(cfg().ntp_enabled),[]{cfg().ntp_enabled=!cfg().ntp_enabled;changed();});
        link(body_,TR("NTP server"),cfg().ntp_server,kNtpHost);
        const auto& st=shell::model().status;
        info(body_,TR("Status"),!cfg().ntp_enabled?TR("Off"):st.ntp_synced?TR("Synchronized"):st.ntp_running?TR("Waiting for server"):TR("Waiting for network"));
        note(body_,TR("Syncs on the active IP link. Wi-Fi is preferred by default. Never opens LTE data just for time. NTP is not authenticated; GNSS and manual time remain available."));
    }
    void buildNtpHost(lv_obj_t* pg) {
        w::header(pg,TR("NTP server"),TR("Save"),[this]{save_();});body_=w::scrollBody(pg);
        fields_[0]=field("pool.ntp.org",cfg().ntp_server,253);
        lv_textarea_set_accepted_chars(fields_[0],"abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.-");
        w::button(w::buttonRow(body_),TR("Use default"),[this]{lv_textarea_set_text(fields_[0],"pool.ntp.org");});
        note(body_,TR("Hostname or IPv4 address. A changed server starts a new synchronization."));
        on_save_=[this]{auto v=fieldText(0);if(!net::validNtpServer(v)){shell::toast(TR("Invalid server"),TR("Enter a hostname or IPv4 address."));return false;}cfg().ntp_server=v;return true;};
    }
    void buildTimezone(lv_obj_t* pg) {
        w::header(pg, TR("Time zone"));
        body_ = w::scrollBody(pg);
        for (const auto& z : bothy::clock::zones) {
            const uint8_t idx = z.index;
            w::row(body_, TR(z.name), "", cfg().timezone_idx == idx ? LV_SYMBOL_OK : "", [this, idx] {
                cfg().timezone_idx = idx;
                changed();
                onBack();
            });
        }
    }

    void buildSetTime(lv_obj_t* pg) {
        w::header(pg, TR("Set clock"), TR("Save"), [this] { save_(); });
        body_ = w::scrollBody(pg);
        lv_obj_set_style_pad_all(body_, 6, 0);
        auto date = bothy::clock::formatLocal(shell::now());
        fields_[0] = field(TR("YYYY-MM-DD HH:MM"), date, 16);
        lv_textarea_set_accepted_chars(fields_[0], "0123456789- :");
        w::keyboardDedicated(fields_[0]);
        note(body_, TR("YYYY-MM-DD HH:MM · 24-hour local time"));
        const lv_font_t* dateFont=theme::kFontTitle;
        const char* shape="0000-00-00 00:00";
        if(lv_txt_get_width(shape,16,dateFont,0,LV_TEXT_FLAG_NONE)>210)dateFont=theme::kFontBody;
        if(lv_txt_get_width(shape,16,dateFont,0,LV_TEXT_FLAG_NONE)>210)dateFont=theme::fontFor(cfg().font_pack,theme::FontRole::Body,1);
        lv_obj_set_style_text_font(fields_[0],dateFont,0);
        static const char* kDatePad[] = {"1","2","3","\n","4","5","6","\n","7","8","9","\n","-","0",":","\n",TR("Space"),TR("Del"),TR("Clear"),""};
        kDatePad[16]=TR("Space");kDatePad[17]=TR("Del");kDatePad[18]=TR("Clear");
        auto* pad = lv_btnmatrix_create(body_);
        lv_btnmatrix_set_map(pad, kDatePad);
        w::keypadStyle(pad);
        lv_obj_set_size(pad, LV_PCT(100), 170);
        lv_obj_set_style_text_font(pad, theme::kFontEmphasis, LV_PART_ITEMS);
        lv_group_remove_obj(pad);
        w::on(pad, LV_EVENT_VALUE_CHANGED, [this, pad] {
            const char* t = lv_btnmatrix_get_btn_text(pad, lv_btnmatrix_get_selected_btn(pad));
            if (!t || !fields_[0]) return;
            if (std::string(t) == TR("Del")) lv_textarea_del_char(fields_[0]);
            else if (std::string(t) == TR("Clear")) lv_textarea_set_text(fields_[0], "");
            else lv_textarea_add_text(fields_[0], std::string(t) == TR("Space") ? " " : t);
        });
        lv_group_focus_obj(fields_[0]);
        on_save_ = [this] {
            int64_t epoch = 0;
            if (!bothy::clock::parseLocal(fieldText(0), epoch)) {
                shell::toast(TR("Invalid date or time"), TR("Check format, calendar date and daylight-saving transition."));
                return false;
            }
            if (!shell::backend().setClock(epoch)) {
                shell::toast(TR("Clock not set"), TR("The clock service refused this value."));
                return false;
            }
            return true;
        };
    }

    void buildInterfaces(lv_obj_t* pg) {
        w::header(pg, TR("Connections"));
        body_ = w::scrollBody(pg);
        link(body_, "LoRa", loraState(), kLora);
        link(body_, "Wi-Fi", wifiState(), kWifi);
        link(body_, TR("Bluetooth"), onOff(cfg().bluetooth_on), kBluetooth);
        link(body_, TR("Mobile network"), lteState(), kLte);
        link(body_, "SIM", "", kSim);
        if (cfg().radio_silence) note(body_, TR("Radio silence is active. Change it in Privacy."));
    }

    void buildUplink(lv_obj_t* pg) {
        w::header(pg, TR("Reticulum over IP"));
        body_ = w::scrollBody(pg);
        link(body_, TR("TCP transport node"), hubText(), kHub);
        info(body_, TR("Connection"), shell::model().status.hub_up ? TR("Connected ") + uplinkText() : uplinkText());
        option(body_, TR("Uplink priority"), priorityText(cfg().uplink_priority), [] {
            w::choose(TR("Connect over"), {{TR("Wi-Fi, then LTE"), [] { cfg().uplink_priority = UplinkPriority::WifiFirst; changed(); }},
                                       {TR("LTE, then Wi-Fi"), [] { cfg().uplink_priority = UplinkPriority::LteFirst; changed(); }},
                                       {TR("Wi-Fi only"), [] { cfg().uplink_priority = UplinkPriority::WifiOnly; changed(); }},
                                       {TR("LTE only"), [] { cfg().uplink_priority = UplinkPriority::LteOnly; changed(); }}});
        });
        note(body_, TR("TCP transport is separate from RRC chat hubs. Only one IP uplink is used at a time."));
    }

    void buildLora(lv_obj_t* pg) {
        w::header(pg, "LoRa");
        body_ = w::scrollBody(pg);
        info(body_, TR("State"), loraState());
        option(body_,TR("Radio"),onOff(cfg().lora_power),[]{cfg().lora_power=!cfg().lora_power;changed();});
        if (shell::model().features.lora_rx_only)
            option(body_, TR("Transmit"), cfg().lora_tx ? TR("On") : TR("RX only"), [] {
                cfg().lora_tx = !cfg().lora_tx;
                changed();
            });
        option(body_, TR("Transmit power"), std::to_string(cfg().lora_tx_power_dbm) + " dBm", [] {
            w::choose(TR("Transmit power"), {{TR("22 dBm (default)"), [] { cfg().lora_tx_power_dbm = 22; changed(); }},
                                         {"20 dBm", [] { cfg().lora_tx_power_dbm = 20; changed(); }},
                                         {"17 dBm", [] { cfg().lora_tx_power_dbm = 17; changed(); }},
                                         {"14 dBm", [] { cfg().lora_tx_power_dbm = 14; changed(); }},
                                         {"10 dBm", [] { cfg().lora_tx_power_dbm = 10; changed(); }}});
        });
        option(body_, TR("Antenna"), cfg().lora_external_antenna ? TR("External (SMA)") : TR("Internal"), [] {
            w::choose(TR("Antenna"), {{TR("Internal (default)"), [] { cfg().lora_external_antenna = false; changed(); }},
                                  {TR("External (SMA)"), [] { cfg().lora_external_antenna = true; changed(); }}});
        });
        note(body_,
             TR("External uses the SMA connector: screw an 868 MHz antenna on before choosing it, transmitting without "
             "one can damage the radio."));
        note(body_,
             TR("EU rules: 868.0-868.6 MHz allows 25 mW ERP (about 14 dBm) at 1% duty cycle, and the network's 868 MHz "
             "channel also extends below that band. 22 dBm is above the limit; lower it if you need to comply."));
        w::section(body_, TR("Radio profile"));
        info(body_, TR("Region"), "EU868");
        note(body_, shell::model().mesh.lora_summary);
        note(body_,
             TR("Frequency, bandwidth, spreading factor and coding rate come from the network and must match every node "
             "on the mesh. They are not changed from here. Access code: Reticulum > Advanced."));
    }

    void buildSim(lv_obj_t* pg){
        w::header(pg,"SIM");body_=w::scrollBody(pg);const auto& st=shell::model().status;
        info(body_,TR("State"),modemText(st));
        if(!st.ussd_text.empty())w::label(body_,st.ussd_text,theme::kFontSmall);
        link(body_,TR("USSD services"),"",kSimUssd);
        if(st.ussd_busy||st.ussd_mode==1)w::row(body_,TR("Cancel USSD"),"",LV_SYMBOL_CLOSE,[]{shell::backend().simService(modem::SimAction::Cancel);});
        if(st.ussd_busy)w::label(body_,TR("Waiting for network"),theme::kFontSmall);
        if(st.ussd_mode>=2)note(body_,TR("USSD ended or unavailable"));
        if(!st.sim_provider.empty())info(body_,TR("SIM provider"),st.sim_provider);
        if(st.sim_pin_left>=0)info(body_,TR("PIN attempts left"),std::to_string(st.sim_pin_left));
        if(st.sim_puk_left>=0)info(body_,TR("PUK attempts left"),std::to_string(st.sim_puk_left));
        if(st.sim_lock==1)link(body_,TR("Enter SIM PIN"),"",kSimPin,1);
        if(st.sim_lock==2)link(body_,TR("Unblock SIM (PUK)"),"",kSimPin,2);
        if(st.sim_busy)w::label(body_,TR("Waiting for modem"),theme::kFontSmall);
        else w::row(body_,TR("Refresh SIM information"),"",LV_SYMBOL_REFRESH,[]{if(!shell::backend().simService(modem::SimAction::Info))shell::toast(TR("Unavailable"),TR("Check the mobile network."));});
        if(st.sim_result==2)w::label(body_,TR("SIM request failed. Check remaining attempts."),theme::kFontSmall);
        if(st.sim_result==1)note(body_,TR("SIM request completed"));
        note(body_,TR("USSD availability depends on your carrier and modem. SIM Toolkit applets are not supported."));
    }
    void buildSimEntry(lv_obj_t* pg,bool puk,bool ussd){
        w::header(pg,ussd?TR("USSD services"):puk?TR("Unblock SIM (PUK)"):TR("Enter SIM PIN"),TR("Send"),[this]{save_();});body_=w::scrollBody(pg);
        fields_[0]=field(ussd?TR("USSD code"):puk?"PUK":"PIN","",ussd?80:8,!ussd);
        lv_textarea_set_accepted_chars(fields_[0],ussd?"0123456789*#":"0123456789");
        if(puk){fields_[1]=field(TR("New SIM PIN"),"",8,true);fields_[2]=field(TR("Repeat new SIM PIN"),"",8,true);
          for(int i=1;i<3;++i)lv_textarea_set_accepted_chars(fields_[i],"0123456789");}
        if(!ussd)note(body_,TR("Check the code carefully. Incorrect attempts can block the SIM permanently."));
        on_save_=[this,puk,ussd]{
          auto code=fieldText(0),next=puk?fieldText(1):std::string{};
          const bool valid=ussd?modem::validUssd(code):puk?modem::simDigits(code,8,8)&&modem::simDigits(next,4,8)&&next==fieldText(2):modem::simDigits(code,4,8);
          if(!valid){shell::toast(TR("Invalid code"),TR("Check the format."));return false;}
          if(!shell::backend().simService(ussd?modem::SimAction::Ussd:puk?modem::SimAction::Puk:modem::SimAction::Pin,code,next)){shell::toast(TR("Unavailable"),TR("Check the mobile network."));return false;}
          for(int i=0;i<3;++i)if(fields_[i])lv_textarea_set_text(fields_[i],"");return true;
        };
    }
    void buildTraffic(lv_obj_t* pg){
        w::header(pg,TR("Data usage"),TR("Refresh"),[this]{invalidate();});body_=w::scrollBody(pg);
        auto u=shell::backend().mobileTraffic();
        auto show=[&](const std::string& title,const utility::Bytes& b){
            w::row(body_,title,std::string("RX ")+utility::byteCount(b.rx)+"  /  TX "+utility::byteCount(b.tx),utility::byteCount(b.total()),{});
        };
        show(TR("Lifetime"),u.lifetime);
        show(TR("Current month"),u.monthKey?u.month:u.unassigned);
        if(u.monthKey)w::label(body_,std::to_string(u.monthKey/100)+"-"+(u.monthKey%100<10?"0":"")+std::to_string(u.monthKey%100),theme::kFontSmall);
        else w::label(body_,TR("Waiting for valid date"),theme::kFontSmall);
        if(u.monthKey&&u.unassigned.total())w::label(body_,std::string(TR("Date pending"))+": "+utility::byteCount(u.unassigned.total()),theme::kFontSmall);
        show(TR("Since reset"),u.trip);
        w::button(w::buttonRow(body_),TR("Reset counter"),[this]{w::confirm(TR("Reset counter"),TR("Reset only the counter since last reset?"),TR("Reset"),[this]{if(!shell::backend().resetMobileTrafficTrip())w::notice(TR("Unavailable"),TR("Could not save data usage."));invalidate();});});
        note(body_,TR("PPP bytes, not operator billing. Counts from this firmware version."));
    }
    void buildLte(lv_obj_t* pg) {
        w::header(pg, TR("Mobile network"));
        body_ = w::scrollBody(pg);
        const Model& m = shell::model();
        const Settings& s = cfg();
        option(body_, TR("Modem"), s.modem_power ? TR("On") : TR("Off"), [] { toggleModem(); });
        info(body_, TR("Network"), modemText(m.status));
        if (m.features.cellular) note(body_, TR("Calls and SMS use the modem. Mobile data is independent; calls use speakerphone."));

        w::section(body_, TR("Data"));
        option(body_, TR("Mobile data"), dataModeText(s.lte_data), [] {
            w::choose(TR("Mobile data"), {{TR("On demand"), [] { cfg().lte_data = LteData::OnDemand; changed(); }},
                                      {TR("Always on"), [] { cfg().lte_data = LteData::Always; changed(); }},
                                      {TR("Off"), [] { cfg().lte_data = LteData::Off; changed(); }}});
        });
        link(body_,TR("Data usage"),"",kTraffic);
        if (s.lte_data == LteData::OnDemand) {
            option(body_, TR("Timed sync"), minutesText(s.lte_sync_min), [] {
                w::choose(TR("Timed sync every"), {{TR("Off (default)"), [] { cfg().lte_sync_min = 0; changed(); }},
                                               {"15 min", [] { cfg().lte_sync_min = 15; changed(); }},
                                               {"30 min", [] { cfg().lte_sync_min = 30; changed(); }},
                                               {"1 h", [] { cfg().lte_sync_min = 60; changed(); }},
                                               {"2 h", [] { cfg().lte_sync_min = 120; changed(); }}});
            });
        }
        const char* kLink[] = {TR("down"), TR("connecting"), TR("up"), TR("failed")};
        info(body_, TR("Data link"), s.lteData() == LteData::Off ? TR("off") : kLink[uint8_t(m.status.data) & 3]);
        switch (s.lte_data) {
            case LteData::OnDemand:
                note(body_,
                     TR("LTE comes up when a message has not left over LoRa within 15 s, for Sync now, and on the timed "
                     "sync; it goes down a minute after the last use (at most 5 min per session). Messages sent to "
                     "you while you are out of LoRa range wait on the propagation node until the next sync."));
                break;
            case LteData::Always:
                note(body_,
                     TR("The data link stays up while the modem is registered, so the modem never reaches its 2 mA "
                     "sleep. The cost while connected and idle is not measured yet; expect hours, not days."));
                break;
            case LteData::Off:
                note(body_, shell::model().features.emergency_call
                                ? TR("IP data is off; calls, SMS and 112 remain available if the modem is registered.")
                                : TR("Reticulum over LTE is off. Calls and SMS can still work while the modem is registered."));
                break;
        }

        note(body_,
             TR("LTE carries the Reticulum hub (Reticulum > Reticulum over IP) when the priority lets it. APN: set on the modem "
             "(console, owner only)."));
    }

    static void toggleModem() {
        if (cfg().modem_power) {
            w::confirm(TR("Turn the modem off?"),
                       shell::model().features.emergency_call
                           ? TR("Ordinary calls, SMS and data stop. Confirmed 112 can temporarily start the modem.")
                           : TR("Calls, SMS and data are unavailable until you turn it on again."),
                       TR("Turn off"), [] {
                           cfg().modem_power = false;
                           changed();
                       });
        } else {
            cfg().modem_power = true;
            changed();
        }
    }

    void buildHub(lv_obj_t* pg) {
        w::header(pg, TR("Reticulum hub"), TR("Save"), [this] { save_(); });
        body_ = w::scrollBody(pg);
        lv_obj_set_style_pad_all(body_, 4, 0);
        w::label(body_, TR("Host"), theme::kFontSmall);
        fields_[0] = field("rns.example.org", cfg().hub_host, 253);
        w::label(body_, TR("Port"), theme::kFontSmall);
        fields_[1] = field("4242", cfg().hub_host.empty() ? "4242" : std::to_string(cfg().hub_port), 5);
        lv_textarea_set_accepted_chars(fields_[1], "0123456789");
        note(body_, TR("The TCP server interface of your Reticulum transport node. Leave the host empty to remove it."));
        lv_group_focus_obj(fields_[0]);
        on_save_ = [this] {
            std::string host;
            for (char c : fieldText(0))
                if (c != ' ') host += c;
            const long port = std::strtol(fieldText(1).c_str(), nullptr, 10);
            if (!host.empty() && (port < 1 || port > 65535)) {
                shell::toast(TR("Hub not saved"), TR("The port must be 1-65535"));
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
        info(body_, TR("State"), wifiState());
        if (m.status.wifi == WifiState::Connected) {
            info(body_,TR("Signal"),rssiText(m.status.wifi_rssi));
            info(body_,"IPv4",m.status.wifi_ip);
        }
        w::section(body_, TR("Saved networks"));
        for (size_t i = 0; i < s.wifi_networks.size(); ++i) {
            const std::string ssid = s.wifi_networks[i].ssid;
            const bool here = m.status.wifi == WifiState::Connected && m.status.wifi_ssid == ssid;
            w::row(body_, ssid, std::string(s.wifi_networks[i].ip.manual?TR("Static IP"):"DHCP")+(s.wifi_networks[i].password.empty()?TR(" / open"):""), here ? TR("connected") : "",
                   [this,i, ssid] {
                       std::vector<std::pair<std::string, w::Fn>> opts;
                       opts.push_back({TR("IP settings"),[this,i]{push(kWifiIp,uint32_t(i));}});
                       if (i > 0)
                           opts.push_back({TR("Try it first"), [i] {
                                               auto& n = cfg().wifi_networks;
                                               if (i < n.size()) std::rotate(n.begin(), n.begin() + long(i), n.begin() + long(i) + 1);
                                               changed();
                                           }});
                       opts.push_back({TR("Forget"), [i] {
                                           auto& n = cfg().wifi_networks;
                                           if (i < n.size()) n.erase(n.begin() + long(i));
                                           changed();
                                       }});
                       w::choose(ssid, opts);
                   });
        }
        if (s.wifi_networks.empty()) note(body_, TR("No saved networks yet."));
        w::button(w::buttonRow(body_), TR(LV_SYMBOL_PLUS " Add network"), [this] {
            if (cfg().radio_silence) { shell::toast(TR("Radio silence"), TR("Disable it before scanning.")); return; }
            shell::backend().wifiScan();
            push(kWifiScan);
        }, true);
        note(body_,
             TR("Saved networks are tried in this order. Passwords are stored unencrypted on the device until storage "
             "encryption comes (after testing). Wi-Fi stays connected while it is on: a few mA, far below LTE data."));
    }

    void buildWifiIp(lv_obj_t* pg,uint32_t i) {
        w::header(pg,TR("Wi-Fi IP"));body_=w::scrollBody(pg);
        if(i>=cfg().wifi_networks.size())return;
        const auto& n=cfg().wifi_networks[i];
        w::label(body_,n.ssid,theme::kFontSmall);
        w::row(body_,"DHCP",TR("Automatic IPv4 and DNS"),n.ip.manual?"":LV_SYMBOL_OK,[i]{if(i<cfg().wifi_networks.size()){cfg().wifi_networks[i].ip.manual=false;changed();}});
        w::row(body_,TR("Static IPv4"),TR("Set address, mask, gateway, DNS"),n.ip.manual?LV_SYMBOL_OK:"",[this,i]{push(kWifiStatic,i);});
        if(n.ip.manual)info(body_,TR("Address"),n.ip.address);
        note(body_,TR("Changes apply to this saved network only. The device reconnects."));
    }
    void buildWifiStatic(lv_obj_t* pg,uint32_t i) {
        w::header(pg,TR("Static IPv4"),TR("Save"),[this]{save_();});body_=w::scrollBody(pg);
        if(i>=cfg().wifi_networks.size())return;
        const auto ip=cfg().wifi_networks[i].ip;
        const char* names[]={TR("IP address"),TR("Subnet mask"),TR("Gateway"),"DNS 1",TR("DNS 2 (optional)")};
        const std::string values[]={ip.address,ip.mask,ip.gateway,ip.dns,ip.dns2};
        for(size_t n=0;n<5;++n){
            w::label(body_,names[n],theme::kFontSmall);
            fields_[n]=field(names[n],values[n],15);
            lv_textarea_set_accepted_chars(fields_[n],"0123456789.");
        }
        note(body_,TR("Use an unused address in the router's subnet, with its gateway and DNS. Invalid settings are not applied."));
        on_save_=[this,i]{
            if(i>=cfg().wifi_networks.size())return false;
            net::IPv4Config v{true,fieldText(0),fieldText(1),fieldText(2),fieldText(3),fieldText(4)};
            if(!v.valid()){shell::toast(TR("Invalid IPv4"),TR("Check address, mask, gateway and DNS."));return false;}
            cfg().wifi_networks[i].ip=v;return true;
        };
    }
    void buildWifiScan(lv_obj_t* pg) {
        const Model& m = shell::model();
        w::header(pg, TR("Add network"), TR("Scan"), [] { shell::backend().wifiScan(); });
        body_ = w::scrollBody(pg);
        if (m.wifi_scanning) note(body_, TR("Scanning..."));
        for (size_t i = 0; i < m.wifi_scan.size(); ++i) {
            const auto& r = m.wifi_scan[i];
            w::row(body_, (r.secure ? LV_SYMBOL_EYE_CLOSE " " : "") + r.ssid, rssiText(r.rssi), LV_SYMBOL_RIGHT,
                   [this, i] { push(kWifiAdd, uint32_t(i)); });
        }
        if (!m.wifi_scanning && m.wifi_scan.empty()) note(body_, TR("No networks found. Scan again, or type the name."));
        link(body_, TR("Other network"), TR("type the name (hidden networks)"), kWifiAdd, kManual);
    }

    void buildWifiAdd(lv_obj_t* pg, uint32_t idx) {
        const Model& m = shell::model();
        const bool manual = idx == kManual || idx >= m.wifi_scan.size();
        const std::string ssid = manual ? std::string() : m.wifi_scan[idx].ssid;
        const bool secure = manual || m.wifi_scan[idx].secure;
        w::header(pg, manual ? TR("Other network") : ssid, TR("Save"), [this] { save_(); });
        body_ = w::scrollBody(pg);
        lv_obj_set_style_pad_all(body_, 4, 0);
        int f = 0;
        if (manual) {
            w::label(body_, TR("Network name (SSID)"), theme::kFontSmall);
            fields_[f++] = field(TR("network name"), "", 32);
        }
        if (secure) {
            w::label(body_, TR("Password"), theme::kFontSmall);
            fields_[f++] = field(TR("password"), "", 63, true);
        }
        if (!secure) note(body_, TR("Open network: anyone nearby can see the traffic. Reticulum's own encryption still protects messages."));
        if (fields_[0]) lv_group_focus_obj(fields_[0]);
        on_save_ = [this, manual, ssid, secure] {
            WifiNetwork n;
            n.ssid = manual ? fieldText(0) : ssid;
            if (secure) n.password = fieldText(manual ? 1 : 0);
            if (n.ssid.empty() || n.ssid.size() > 32) {
                shell::toast(TR("Not saved"), TR("The network name has 1-32 characters"));
                return false;
            }
            if (secure && ((!manual && n.password.empty()) || (!n.password.empty() && n.password.size() < 8))) {
                shell::toast(TR("Not saved"), TR("A WPA password has at least 8 characters"));
                return false;
            }
            auto& list = cfg().wifi_networks;
            for (auto it = list.begin(); it != list.end(); ++it)
                if (it->ssid == n.ssid) {
                    n.ip=it->ip;
                    list.erase(it);
                    break;
                }
            list.insert(list.begin(), n);  // the network just added is tried first
            if (list.size() > 8) list.resize(8);
            cfg().wifi_on = true;
            onBack();  // leave the scan page too: save_() pops this page
            return true;
        };
    }

    // ------------------------------------------------------------ reticulum
    void buildReticulum(lv_obj_t* pg) {
        w::header(pg, "Reticulum");
        body_ = w::scrollBody(pg);
        const Model& m = shell::model();
        const Settings& s = cfg();
        link(body_, TR("Reticulum over IP"), hubText(), kUplink);
        option(body_, TR("LXMF name"), s.nameFor(s.lxmf_name), [this] { push(kName,1); });
        w::row(body_, TR("LXMF address"), m.mesh.identity_hash.empty() ? std::string(TR("(starting)")) : m.mesh.identity_hash,
               "", {});
        option(body_, TR("Announce every"), minutesText(s.announce_min), [] {
            w::choose(TR("Announce every"), {{TR("30 min (default)"), [] { cfg().announce_min = 30; changed(); }},
                                         {"1 h", [] { cfg().announce_min = 60; changed(); }},
                                         {"2 h", [] { cfg().announce_min = 120; changed(); }},
                                         {"6 h", [] { cfg().announce_min = 360; changed(); }},
                                         {TR("Off"), [] { cfg().announce_min = 0; changed(); }}});
        });
        note(body_, TR("Announces let other nodes find you. Off: only when you announce from the Mesh app."));

        link(body_, TR("Propagation node"),
             !s.propagation ? TR("off") : m.mesh.propagation_node.empty() ? TR("auto, none heard yet") : m.mesh.propagation_node,
             kPropagation);
        link(body_, TR("Advanced"), TR("access codes, stamps, ratchets"), kAdvanced);
    }

    void buildPropagation(lv_obj_t* pg) {
        w::header(pg, TR("Propagation node"));
        body_ = w::scrollBody(pg);
        const Model& m = shell::model();
        const Settings& s = cfg();
        option(body_, TR("Use a propagation node"), s.propagation ? "Auto" : TR("Off"), [] {
            cfg().propagation = !cfg().propagation;
            changed();
        });
        if (s.propagation) {
            info(body_, TR("Node"), m.mesh.propagation_node.empty() ? TR("none heard yet") : m.mesh.propagation_node);
            if (!m.mesh.sync_state.empty()) info(body_, TR("Last sync"), TR(m.mesh.sync_state.c_str()));
            option(body_, TR("Sync now"), "", [] { shell::sync(); });
        }
        note(body_, TR("It keeps messages for you while you are unreachable; Sync now and the timed sync fetch them."));
    }

    void buildName(lv_obj_t* pg,uint32_t kind) {
        w::header(pg, kind?TR("LXMF name"):TR("Device name"), TR("Save"), [this] { save_(); });
        body_ = w::scrollBody(pg);
        lv_obj_set_style_pad_all(body_, 4, 0);
        fields_[0] = field(kind?TR("Name override"):TR("Device name"), kind?cfg().lxmf_name:cfg().display_name, 16);
        note(body_, kind?TR("Leave blank to use the device name."):TR("Default name for communication apps."));
        lv_group_focus_obj(fields_[0]);
        on_save_ = [this,kind] {
            const std::string v = fieldText(0);
            if(!usbconfig::name(v)){shell::toast(TR("Invalid name"),TR("Use up to 16 characters."));return false;}
            if(kind)cfg().lxmf_name=v;else cfg().display_name = v.empty() ? "Bothy" : v;
            return true;
        };
    }

    void buildUsb(lv_obj_t* pg){
        using P=usbconfig::Phase;w::header(pg,TR("USB Configuration"));body_=w::scrollBody(pg);
        auto p=usb_phase_;
        if(p==P::Idle||p==P::Invalid||p==P::Expired||p==P::Applied){
            if(p==P::Invalid)w::label(body_,TR("Invalid configuration. No changes made."));
            if(p==P::Expired)w::label(body_,TR("Session expired. No changes made."));
            if(p==P::Applied)w::label(body_,TR("Configuration apply requested."));
            w::label(body_,TR("Connect USB to a trusted computer. Review before applying."));
            w::button(w::buttonRow(body_),TR("Start"),[this]{w::confirm(TR("USB Configuration"),TR("Allow configuration for two minutes?"),TR("Yes"),[this]{if(!isOpen()||top().kind!=kUsb)return;if(shell::backend().usbConfigStart()){usb_phase_=P::Listening;invalidate();}else shell::toast(TR("USB unavailable"),TR("Try again"));},TR("No"));});return;
        }
        if(p==P::Listening)w::label(body_,TR("Waiting for configuration over USB…"));
        else if(p==P::Review){
            w::section(body_,TR("Review received configuration"));
            if(auto* data=shell::backend().usbConfigData())for(const auto& f:data->fields)w::row(body_,f.first=="device_name"?TR("Device name"):f.first=="lxmf_name"?TR("LXMF name"):f.first=="rrc_name"?TR("Nickname"):f.first=="hub_host"?TR("Host"):f.first=="hub_port"?TR("Port"):f.first=="rrc_hub"?TR("RRC hub address"):f.first=="wifi_ssid"?"SSID":f.first=="wifi_password"?TR("Wi-Fi password"):f.first=="ntp_server"?TR("NTP server"):f.first,usbconfig::Session::secret(f.first)?(f.second.empty()?TR("Clear value"):TR("Configured")):f.second.empty()?TR("Clear value"):f.second,"",{});
            w::button(w::buttonRow(body_),TR("Apply"),[this]{if(shell::backend().usbConfigApply())usb_phase_=P::Applied;else usb_phase_=shell::backend().usbConfigTick();invalidate();},true);
        }
        w::button(w::buttonRow(body_),TR("Cancel"),[this]{shell::backend().usbConfigStop();usb_phase_=P::Idle;invalidate();});
    }
    void buildAdvanced(lv_obj_t* pg) {
        w::header(pg, TR("Advanced"));
        body_ = w::scrollBody(pg);
        const Settings& s = cfg();
        note(body_,
             TR("These must match your Reticulum network (D8). A wrong value silently cuts Bothy off from it: change them "
             "only with the network's settings at hand."));
        w::section(body_, TR("Access codes (IFAC)"));
        option(body_, "LoRa", s.lora_ifac.on() ? TR("On") : TR("Off"), [this] { push(kIfac, 0); });
        option(body_, TR("TCP transport"), s.hub_ifac.on() ? TR("On") : TR("Off"), [this] { push(kIfac, 1); });
        w::section(body_, TR("Stamps and ratchets"));
        option(body_, TR("Require stamps"), onOff(s.stamps_enforced), [] {
            cfg().stamps_enforced = !cfg().stamps_enforced;
            changed();
        });
        note(body_, TR("On: announces and path requests without a valid RNS 1.6 stamp are dropped. Bothy's own are "
                    "always stamped."));
        option(body_, TR("Require ratchets"), onOff(s.ratchets_enforced), [] {
            cfg().ratchets_enforced = !cfg().ratchets_enforced;
            changed();
        });
        note(body_, TR("On: messages to you that were not encrypted to a ratchet key are refused (forward secrecy). "
                    "Messages over a link are not affected."));
    }

    void buildIfac(lv_obj_t* pg, uint32_t which) {
        Ifac& ifac = which == 0 ? cfg().lora_ifac : cfg().hub_ifac;
        w::header(pg, which == 0 ? TR("LoRa access code") : TR("Hub access code"), TR("Save"), [this] { save_(); });
        body_ = w::scrollBody(pg);
        lv_obj_set_style_pad_all(body_, 4, 0);
        w::label(body_, TR("Network name"), theme::kFontSmall);
        fields_[0] = field("network_name", ifac.network, 64);
        w::label(body_, TR("Passphrase"), theme::kFontSmall);
        fields_[1] = field(TR("passphrase"), ifac.passphrase, 64, true);
        note(body_,
             TR("As network_name and passphrase in the interface's Reticulum config. Both empty: no access code. Every "
             "node on this interface must use the same values."));
        if (ifac.on())
            w::button(w::buttonRow(body_), TR("Remove access code"), [this, which] {
                (which == 0 ? cfg().lora_ifac : cfg().hub_ifac) = Ifac{};
                fields_[0] = fields_[1] = fields_[2] = nullptr;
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
        w::header(pg, TR("Keys"),"?",[this]{push(kKeyHelp);});
        body_ = w::scrollBody(pg);
        const char* modes[]={TR("Lock / PIN"),TR("Home / apps"),TR("None")};
        option(body_,TR("Side button"),modes[cfg().side_action<=2?cfg().side_action:0],[]{
            w::choose(TR("Side button"),{{TR("Lock / PIN"),[]{cfg().side_action=0;changed();}},
              {TR("Home / apps"),[]{cfg().side_action=1;changed();}},
              {TR("None"),[]{cfg().side_action=2;changed();}}});
        });
        option(body_,TR("Key feedback"),onOff(cfg().touch_feedback),[]{cfg().touch_feedback=!cfg().touch_feedback;changed();});
        option(body_,TR("Key sound"),onOff(cfg().key_sound),[]{cfg().key_sound=!cfg().key_sound;changed();});
        const char* kNames[3] = {TR("Left (heart)"), TR("Centre (circle)"), TR("Right (send)")};
        for (int i = 0; i < 3; ++i) {
            option(body_, kNames[i], keyActionText(cfg().touch_keys[i]), [i,title=std::string(kNames[i])] {
                std::vector<std::pair<std::string, w::Fn>> opts;
                for (uint8_t a = 0; a < kKeyActionCount; ++a)
                    opts.push_back({keyActionText(KeyAction(a)), [i, a] {
                                        cfg().touch_keys[i] = KeyAction(a);
                                        changed();
                                    }});
                w::choose(title, opts);
            });
        }
        option(body_, TR("Restore defaults"), "", [] {
            cfg().side_action=0;cfg().touch_feedback=true;
            cfg().touch_keys[0] = KeyAction::Back;
            cfg().touch_keys[1] = KeyAction::Home;
            cfg().touch_keys[2] = KeyAction::Action;
            changed();
        });
    }

    void buildKeyHelp(lv_obj_t* pg) {
        w::header(pg,TR("Key help"));body_=w::scrollBody(pg);
        w::section(body_,TR("Programmable BOOT"));
        w::label(body_,TR("One press: configured action when unlocked; lock face / PIN toggle when locked. Five quick presses: emergency controls, regardless of lock or mapping."),theme::kFontBody);
        w::section(body_,TR("Hardware power (QON)"));
        w::label(body_,TR("Charger power-on control. Not connected to a readable ESP32 input."),theme::kFontBody);
        w::section(body_,TR("Hardware RESET (RST)"));
        w::label(body_,TR("Resets the processor. Not programmable; holding BOOT while resetting enters download mode."),theme::kFontBody);
        w::section(body_,TR("Touch and keyboard"));
        w::label(body_,TR("Three touch shortcuts are configurable. Key feedback applies to keyboard, touch and side presses, not notification alerts."),theme::kFontBody);
    }
    void buildEmergency(lv_obj_t* pg) {
        w::header(pg,TR("Emergency"));body_=w::scrollBody(pg);
        link(body_,TR("Emergency contact"),cfg().emergency_contact.empty()?TR("Not set"):cfg().emergency_contact,kEmergencyNumber);
        w::button(w::buttonRow(body_),TR("Choose contact"),[]{
            std::vector<std::pair<std::string,w::Fn>> choices;
            for(const auto& c:shell::model().contacts) {
                std::string n;
                for(char ch:c.phone)if(ch!=' '&&ch!='-'&&ch!='('&&ch!=')'&&ch!='.')n+=ch;
                if(net::validEmergencyContact(n))choices.push_back({c.name,[n]{cfg().emergency_contact=n;changed();}});
            }
            if(choices.empty())shell::toast(TR("No phone contacts"),TR("Enter an emergency number instead."));
            else w::choose(TR("Emergency contact"),choices);
        });
        w::section(body_,TR("Fall alerts"));
        if(!shell::model().motion.result.empty())note(body_,TR(shell::model().motion.result.c_str()));
        option(body_,TR("Fall detection"),onOff(cfg().fall_detection),[]{
            if(cfg().fall_detection){cfg().fall_detection=false;changed();return;}
            if((!cfg().fall_sms||!net::validEmergencyContact(cfg().emergency_contact))&&(!cfg().fall_lxmf||!motion::validLxmf(cfg().emergency_lxmf))){shell::toast(TR("Set recipient"),TR("Configure SMS or LXMF first."));return;}
            w::confirm(TR("Enable fall alerts?"),TR("Possible false alarms. GPS sampled locally; after 10 seconds, alert goes to configured contacts. SMS may start LTE. Radio silence is respected. Not a medical alarm."),TR("Enable"),[]{cfg().fall_detection=true;changed();});
        });
        option(body_,TR("Send SMS"),onOff(cfg().fall_sms),[]{cfg().fall_sms=!cfg().fall_sms;changed();});
        option(body_,TR("Send LXMF"),onOff(cfg().fall_lxmf),[]{cfg().fall_lxmf=!cfg().fall_lxmf;changed();});
        link(body_,TR("LXMF recipient"),cfg().emergency_lxmf.empty()?TR("Not set"):TR("Configured"),kEmergencyLxmf);
        w::button(w::buttonRow(body_),TR("Choose LXMF contact"),[]{
            std::vector<std::pair<std::string,w::Fn>> choices;
            for(const auto& c:shell::model().contacts)if(motion::validLxmf(c.lxmf))choices.push_back({c.name,[a=c.lxmf]{cfg().emergency_lxmf=a;changed();}});
            if(choices.empty())shell::toast(TR("No LXMF contacts"),TR("Enter destination hash instead."));else w::choose(TR("LXMF recipient"),choices);
        });
        note(body_,TR("Five quick presses of BOOT open three sliders. An explicit full swipe is required. The contact number is not shown on the locked screen. A confirmed call can temporarily enable the modem even in radio silence. The contact needs a registered cellular network; 112 may work with limited service. Never test a real emergency call."));
    }
    void buildEmergencyLxmf(lv_obj_t* pg) {
        w::header(pg,TR("LXMF recipient"),TR("Save"),[this]{save_();});body_=w::scrollBody(pg);
        fields_[0]=field(TR("32 hex destination"),cfg().emergency_lxmf,32);
        lv_textarea_set_accepted_chars(fields_[0],"0123456789abcdefABCDEF");
        on_save_=[this]{auto h=fieldText(0);if(!h.empty()&&!motion::validLxmf(h)){shell::toast(TR("Invalid hash"),TR("Enter 32 hexadecimal characters."));return false;}for(auto& c:h)c=char(std::tolower((unsigned char)c));cfg().emergency_lxmf=h;return true;};
    }
    void buildEmergencyNumber(lv_obj_t* pg) {
        w::header(pg,TR("Emergency contact"),TR("Save"),[this]{save_();});body_=w::scrollBody(pg);
        fields_[0]=field(TR("Phone number"),cfg().emergency_contact,16);
        lv_textarea_set_accepted_chars(fields_[0],"+0123456789");
        w::button(w::buttonRow(body_),TR("Clear number"),[this]{lv_textarea_set_text(fields_[0],"");});
        on_save_=[this]{auto n=fieldText(0);if(!n.empty()&&!net::validEmergencyContact(n)){shell::toast(TR("Invalid number"),TR("Use 6-15 digits, optional leading +."));return false;}cfg().emergency_contact=n;return true;};
    }

    // ------------------------------------------------------------ privacy
    void buildPrivacy(lv_obj_t* pg) {
        w::header(pg, TR("Privacy"));
        body_ = w::scrollBody(pg);
        w::section(body_, TR("Radios"));
        option(body_, TR("Radio silence"), onOff(cfg().radio_silence), [] {
            cfg().radio_silence = !cfg().radio_silence;
            changed();
        });
        note(body_, TR("Stops new LoRa transmissions, turns Wi-Fi off and requests modem power-off. An active LoRa burst can finish. A confirmed emergency call temporarily overrides modem silence."));
        option(body_, TR("Voice-note microphone"), onOff(cfg().mic), [] {
            cfg().mic = !cfg().mic;
            if (!cfg().mic) shell::backend().stopMemo(false);
            changed();
        });
        note(body_, TR("Blocks new voice-note recordings; this is not a hardware microphone disconnect. The call microphone belongs to the modem."));
    }

    unsigned event_=0;
    std::string alert_hub_,alert_room_;
    const notify::Profile& currentProfile(){return shell::backend().notificationProfiles().get(static_cast<notify::Event>(event_),alert_hub_,alert_room_);}
    bool commitProfile(const notify::Profile& profile){
        if(!profile.valid())return false;
        auto& all=shell::backend().notificationProfiles();
        if(alert_room_.empty()){
            auto old=all.events[event_];all.events[event_]=profile;
            if(shell::backend().saveNotifications(all)){invalidate();return true;}all.events[event_]=old;
        }else{
            // A single room override changes one NVS entry. Keep the previous slot
            // on a storage failure, including when a new slot has been allocated.
            int slot=-1;
            for(unsigned i=0;i<all.rooms.size();++i){auto& r=all.rooms[i];if(alert_hub_==r.hub&&alert_room_==r.name){slot=int(i);break;}if(!r.hub[0]&&slot<0)slot=int(i);}
            if(slot>=0){auto old=all.rooms[slot];if(all.setRoom(alert_hub_,alert_room_,profile)){
                if(shell::backend().saveNotifications(all)){invalidate();return true;}all.rooms[slot]=old;
            }}
        }
        shell::toast(TR("Cannot save notification"),TR("Storage full or unavailable."));return false;
    }
    void openProfile(unsigned e,const std::string& hub={},const std::string& room={}){
        event_=e;alert_hub_=hub;alert_room_=room;push(kNotificationProfile);
    }
    void buildNotifications(lv_obj_t* pg) {
        w::header(pg, TR("Notifications"));
        body_ = w::scrollBody(pg);
        link(body_,TR("Calls & messages"),"",kNotificationEvents);
        link(body_,TR("RRC channels"),"",kNotificationRooms);
        link(body_,TR("Device alerts"),"",kNotificationDevice);
        option(body_,TR("Audio"),cfg().mute_audio?TR("Mute"):TR("On"),[]{cfg().mute_audio=!cfg().mute_audio;changed();});
        option(body_, TR("Message banners"), onOff(cfg().banners), [] {cfg().banners = !cfg().banners; changed();});
        option(body_, TR("Home preview"), previewText(cfg().lock_preview), [] {
            w::choose(TR("Home screen shows"), {{TR("No message icons"), [] { cfg().lock_preview = LockPreview::Hidden; changed(); }},
              {TR("Counts"), [] { cfg().lock_preview = LockPreview::Count; changed(); }},
              {TR("Counts and newest text"), [] { cfg().lock_preview = LockPreview::Full; changed(); }}});
        });
    }
    void buildNotificationList(lv_obj_t* pg,bool device){
        w::header(pg,device?TR("Device alerts"):TR("Calls & messages"));body_=w::scrollBody(pg);
        for(unsigned i=device?6:0;i<(device?notify::count:6);++i){
            auto& profile=shell::backend().notificationProfiles().events[i];
            w::row(body_,alertName(i),alertMode(profile.mode),LV_SYMBOL_RIGHT,[this,i]{openProfile(i);});
        }
    }
    void buildNotificationRooms(lv_obj_t* pg){
        w::header(pg,TR("RRC channels"));body_=w::scrollBody(pg);
        w::row(body_,TR("Default"),"",LV_SYMBOL_RIGHT,[this]{openProfile(unsigned(notify::Event::Rrc));});
        const auto& r=shell::model().rrc;
        for(auto& room:r.rooms)if(notify::validRoomKey(r.hub.c_str(),room.name.c_str()))
            w::row(body_,room.name,alertMode(shell::backend().notificationProfiles().get(notify::Event::Rrc,r.hub,room.name).mode),LV_SYMBOL_RIGHT,[this,h=r.hub,n=room.name]{openProfile(unsigned(notify::Event::Rrc),h,n);});
        for(auto& room:shell::backend().notificationProfiles().rooms)if(room.hub[0]&&(r.hub!=room.hub||!r.room(room.name)))
            w::row(body_,room.name,std::string(room.hub).substr(0,8),LV_SYMBOL_RIGHT,[this,h=std::string(room.hub),n=std::string(room.name)]{openProfile(unsigned(notify::Event::Rrc),h,n);});
        note(body_,TR("Join a channel to personalize it. Existing overrides stay saved."));
    }
    void choosePreset(bool vib){
        std::vector<std::pair<std::string,w::Fn>> choices;
        for(unsigned i=0;i<notify::count;++i)choices.emplace_back(alertName(i),[this,vib,i]{auto p=currentProfile();if(vib){p.vibe=i;p.pattern[0]=0;}else{p.source=notify::Source::Builtin;p.preset=i;}commitProfile(p);});
        w::choose(vib?TR("Vibration pattern"):TR("Ringtone"),choices);
    }
    void buildNotificationProfile(lv_obj_t* pg){
        w::header(pg,alert_room_.empty()?alertName(event_):alert_room_.c_str(),TR("Test"),[this]{shell::backend().previewAlert(currentProfile(),static_cast<notify::Event>(event_));});
        body_=w::scrollBody(pg);auto p=currentProfile();
        option(body_,TR("Alert mode"),alertMode(p.mode),[this]{
            std::vector<std::pair<std::string,w::Fn>> choices;
            for(unsigned i=0;i<4;i++)choices.emplace_back(alertMode(i),[this,i]{auto p=currentProfile();p.mode=i;commitProfile(p);});
            w::choose(TR("Alert mode"),choices);
        });
        link(body_,TR("Melody composer"),p.source==notify::Source::Composer?TR("Custom melody"):p.source==notify::Source::Wav?p.file:alertName(p.preset),kComposeTone);
        w::row(body_,TR("Select ringtone"),"",LV_SYMBOL_RIGHT,[this]{choosePreset(false);});
        w::row(body_,TR("Select WAV from SD"),"",LV_SYMBOL_RIGHT,[this]{
            auto files=shell::backend().ringtoneFiles();if(files.empty()){shell::toast(TR("No WAV files"),TR("Put PCM WAV files in /bothy/ringtones."));return;}
            std::vector<std::pair<std::string,w::Fn>> choices;
            for(auto& f:files)choices.emplace_back(f,[this,f]{auto p=currentProfile();std::strcpy(p.file,f.c_str());p.source=notify::Source::Wav;commitProfile(p);});
            w::choose(TR("Select WAV from SD"),choices);
        });
        link(body_,TR("Vibration composer"),p.pattern[0]?TR("Custom pattern"):alertName(p.vibe),kComposeBuzz);
        w::row(body_,TR("Select vibration"),"",LV_SYMBOL_RIGHT,[this]{choosePreset(true);});
        if(!alert_room_.empty())w::row(body_,TR("Use channel default"),"",LV_SYMBOL_RIGHT,[this]{
            auto& all=shell::backend().notificationProfiles();
            for(auto& r:all.rooms)if(alert_hub_==r.hub&&alert_room_==r.name){auto old=r;r={};if(!shell::backend().saveNotifications(all)){r=old;shell::toast(TR("Cannot save notification"),TR("Storage full or unavailable."));}invalidate();break;}
        });
    }
    void buildComposer(lv_obj_t* pg,bool vib){
        w::header(pg,vib?TR("Vibration composer"):TR("Melody composer"),TR("Save"),[this]{save_();});body_=w::scrollBody(pg);
        auto p=currentProfile();
        fields_[0]=field(vib?TR("Pulse,pause,pulse"):TR("Note/duration"),vib?(p.pattern[0]?p.pattern:notify::buzz(p.vibe)):(p.tune[0]?p.tune:notify::builtin(p.preset)),vib?96:144);
        if(vib)lv_textarea_set_accepted_chars(fields_[0],"0123456789,");
        else lv_textarea_set_accepted_chars(fields_[0],"ABCDEFG R#0123456789/");
        auto add=[this,vib](const char* a){std::string v=fieldText(0);if(!v.empty())v+=vib?",":" ";v+=a;notify::Vibration buzz;notify::Melody tune;
          if(v.size()>(vib?96u:144u)||!(vib?notify::vibration(v.c_str(),buzz):notify::melody(v.c_str(),tune))){shell::toast(TR("Invalid pattern"),TR("Maximum 24 entries and 8 seconds."));return false;}
          lv_textarea_set_text(fields_[0],v.c_str());return true;};
        if(vib){
          auto ms=std::make_shared<unsigned>(250);
          auto* controls=w::buttonRow(body_);
          auto* len=w::button(controls,"250 ms",{});
          auto duration=[ms,len](int direction){const unsigned values[]={100,150,250,400,600,1000,1500};size_t i=0;while(i<6&&values[i]!=*ms)++i;i=direction>0?std::min<size_t>(6,i+1):i?i-1:0;*ms=values[i];lv_label_set_text(lv_obj_get_child(len,0),(std::to_string(*ms)+" ms").c_str());};
          w::onClick(len,[duration]{duration(1);});
          auto append=[this,ms,add](bool pulse){
              std::string v=fieldText(0);unsigned n=v.empty()?0:1+std::count(v.begin(),v.end(),',');
              if(pulse!=(n%2==0)){shell::toast(TR("Alternate pulse and pause"),TR("Start with a pulse."));return;}
              if(!add(std::to_string(*ms).c_str()))return;
              if(pulse){auto p=currentProfile();p.mode=2;std::snprintf(p.pattern,sizeof p.pattern,"%u",*ms);shell::backend().previewAlert(p,static_cast<notify::Event>(event_));}
          };
          w::button(controls,"-",[duration]{duration(-1);});w::button(controls,"+",[duration]{duration(1);});
          auto* keys=w::buttonRow(body_);w::button(keys,TR("Pulse"),[append]{append(true);});w::button(keys,TR("Pause"),[append]{append(false);});
          composer_key_=[append,duration](uint32_t k){if(k=='1'){append(true);return true;}if(k=='0'){append(false);return true;}if(k=='8'||k=='9'){duration(k=='9'?1:-1);return true;}return false;};
        }else{
          struct ComposeState{unsigned octave=4,bpm=120,divisor=8;bool sharp=false,dotted=false;};
          auto controls=std::make_shared<ComposeState>();
          auto* options=w::buttonRow(body_);auto* octave=w::button(options,"4",{});auto* duration=w::button(options,"1/8",{});auto* sharp=w::button(options,"#",{});auto* tempo=w::button(options,"120",{});auto* dot=w::button(options,".",{});
          auto labels=[=]{lv_label_set_text(lv_obj_get_child(octave,0),std::to_string(controls->octave).c_str());lv_label_set_text(lv_obj_get_child(duration,0),("1/"+std::to_string(controls->divisor)).c_str());lv_label_set_text(lv_obj_get_child(sharp,0),controls->sharp?"#+":"#");lv_label_set_text(lv_obj_get_child(tempo,0),std::to_string(controls->bpm).c_str());lv_label_set_text(lv_obj_get_child(dot,0),controls->dotted?".+":".");};
          auto oct=[=]{controls->octave=controls->octave==6?3:controls->octave+1;labels();};
          auto dur=[=](bool shorter){controls->divisor=shorter?std::min(32u,controls->divisor*2):std::max(2u,controls->divisor/2);labels();};
          auto sh=[=]{controls->sharp=!controls->sharp;labels();};
          auto dt=[=]{controls->dotted=!controls->dotted;labels();};
          w::onClick(octave,oct);w::onClick(duration,[dur,controls,labels]{if(controls->divisor==32){controls->divisor=2;labels();}else dur(true);});w::onClick(sharp,sh);w::onClick(dot,dt);
          w::onClick(tempo,[=]{unsigned old=controls->bpm,next=old>=180?80:old+20;auto v=fieldText(0);std::string edited;notify::Melody parsed;
            if(!v.empty()&&notify::melody(v.c_str(),parsed)){size_t at=0;while(at<v.size()){while(at<v.size()&&v[at]==' ')++at;if(at==v.size())break;auto end=v.find(' ',at);if(end==std::string::npos)end=v.size();auto slash=v.find('/',at);
              if(!edited.empty())edited+=' ';edited+=v.substr(at,slash-at+1);unsigned ms=unsigned(std::atoi(v.c_str()+slash+1));edited+=std::to_string(std::clamp(ms*old/next,40u,1500u));at=end;}
              if(edited.size()>144||!notify::melody(edited.c_str(),parsed)){shell::toast(TR("Invalid pattern"),TR("Maximum 24 entries and 8 seconds."));return;}lv_textarea_set_text(fields_[0],edited.c_str());}
            controls->bpm=next;labels();});
          auto playNote=[this,controls,add](char t){std::string note(1,t);if(t!='R'){if(controls->sharp&&t!='E'&&t!='B')note+="#";note+=std::to_string(controls->octave);}
            unsigned ms=240000/(controls->bpm*controls->divisor);if(controls->dotted)ms=ms*3/2;ms=std::clamp(ms,60u,1500u);note+="/"+std::to_string(ms);if(!add(note.c_str()))return;
            if(t!='R'){auto p=currentProfile();p.mode=1;p.source=notify::Source::Composer;std::snprintf(p.tune,sizeof p.tune,"%s",note.c_str());shell::backend().previewAlert(p,static_cast<notify::Event>(event_));}};
          auto* keys=w::buttonRow(body_);for(char t:std::string("CDEF"))w::button(keys,std::string(1,t),[playNote,t]{playNote(t);});
          auto* second=w::buttonRow(body_);for(char t:std::string("GABR"))w::button(second,std::string(1,t),[playNote,t]{playNote(t);});
          composer_key_=[playNote,oct,dur,sh,dt](uint32_t k){if(k>='1'&&k<='7'){playNote("CDEFGAB"[k-'1']);return true;}if(k=='0'){playNote('R');return true;}if(k=='8'||k=='9'){dur(k=='8');return true;}if(k=='*'){oct();return true;}if(k=='#'){sh();return true;}if(k=='.'){dt();return true;}return false;};

        }
        auto make=[this,vib](notify::Profile& x){auto v=fieldText(0);x=currentProfile();if(vib){notify::Vibration s;if(!notify::vibration(v.c_str(),s))return false;std::strcpy(x.pattern,v.c_str());}
          else{notify::Melody m;if(!notify::melody(v.c_str(),m))return false;std::strcpy(x.tune,v.c_str());x.source=notify::Source::Composer;}return true;};
        auto* actions=w::buttonRow(body_);w::button(actions,TR("Clear"),[this]{lv_textarea_set_text(fields_[0],"");});
        w::button(actions,TR("Undo"),[this,vib]{auto v=fieldText(0);auto pos=v.find_last_of(vib?',':' ');v=pos==std::string::npos?"":v.substr(0,pos);lv_textarea_set_text(fields_[0],v.c_str());});
        w::button(actions,TR("Test"),[this,make,vib]{notify::Profile x;if(make(x)){x.mode=vib?2:1;shell::backend().previewAlert(x,static_cast<notify::Event>(event_));}else shell::toast(TR("Invalid pattern"),TR("Check the format."));});
        on_save_=[this,make]{notify::Profile p;if(!make(p)){shell::toast(TR("Invalid pattern"),TR("Check the format."));return false;}return commitProfile(p);};
        if(!vib)note(body_,TR("1–7 notes · 0 rest · 8/9 length · * octave · # sharp · . dotted · BPM"));
        note(body_,vib?TR("Alternating pulse and pause in milliseconds, 60–1500 each. Maximum 8 seconds."):TR("Notes A–G, optional #, octave 3–6, slash then milliseconds. R is a rest. Maximum 8 seconds."));
    }

    // ------------------------------------------------------------ security
    void buildSecurity(lv_obj_t* pg) {
        w::header(pg, TR("Screen lock"));
        body_ = w::scrollBody(pg);
        option(body_, TR("Auto-lock"), autoLockText(cfg().auto_lock_s), [] {
            w::choose(TR("Auto-lock after"), {{"30 s", [] { cfg().auto_lock_s = 30; changed(); }},
                                          {"1 min", [] { cfg().auto_lock_s = 60; changed(); }},
                                          {"5 min", [] { cfg().auto_lock_s = 300; changed(); }}});
        });
        link(body_, TR("Change passcode"), TR("Current code required"), kPasscode);
        info(body_, TR("Phone journal encryption"), "AES-GCM");
        info(body_, TR("Flash encryption"), TR("Not active"));
        note(body_, TR("The passcode protects local UI access. New phone records on SD are encrypted; flash and other files are not. USB/JTAG and physical extraction are not blocked."));
        w::button(w::buttonRow(body_), TR(LV_SYMBOL_EYE_CLOSE " Lock now"), [] { shell::lock(); }, true);
    }
    void buildPasscode(lv_obj_t* pg) {
        w::header(pg, TR("Change passcode"), TR("Save"), [this] { save_(); });
        body_ = w::scrollBody(pg);
        fields_[0] = field(TR("Current code"), "", security::kMaxLength, true);
        fields_[1] = field(TR("New code (6+)"), "", security::kMaxLength, true);
        fields_[2] = field(TR("Repeat new code"), "", security::kMaxLength, true);
        for (auto* f : {fields_[0],fields_[1],fields_[2]}) lv_obj_add_flag(f,LV_OBJ_FLAG_USER_2);
        on_save_ = [this] {
            std::string current = fieldText(0), proposed = fieldText(1), repeat = fieldText(2);
            for (auto* f : fields_) if (f) lv_textarea_set_text(f, "");
            bool matches = proposed == repeat && security::validPasscode(proposed);
            bool ok = matches && shell::requestPasscodeChange(current, proposed);
            for (auto* value : {&current, &proposed, &repeat}) {
                volatile char* bytes = value->empty() ? nullptr : &(*value)[0];
                for (size_t i = 0; i < value->size(); ++i) bytes[i] = 0;
            }
            if (!ok) {
                uint32_t wait = shell::backend().passcodeWaitMs();
                shell::toast(TR("Passcode unchanged"), wait ? TR("Retry in ") + std::to_string((wait + 999)/1000) + " s." : TR("Check current code and repeat the new one."));
            }
            return ok;
        };
        lv_group_focus_obj(fields_[0]);
    }

    // ------------------------------------------------------------ display
    static const char* wallpaperName(uint8_t n) {
        const char* names[]={TR("Bothy original"),TR("Radio dish"),TR("Cyberdeck")};
        return names[n<3?n:0];
    }
    void buildDisplay(lv_obj_t* pg) {
        w::header(pg,TR("Display & fonts"));
        body_=w::scrollBody(pg);
        link(body_,TR("Font family"),theme::fontPackName(cfg().font_pack),kFonts);
        link(body_,TR("Text size"),theme::fontSizeName(cfg().font_size),kFontSizes);
        link(body_,TR("Wallpaper"),cfg().custom_wallpaper?
               (shell::backend().lockWallpaper()?TR("SD image"):TR("Unavailable")):wallpaperName(cfg().builtin_wallpaper),kWallpapers);
        const char* levels[]={TR("Off"),TR("Low"),TR("Medium"),TR("High")};
        option(body_,TR("Front light"),levels[cfg().frontlight&3],[]{
            cfg().frontlight=uint8_t((cfg().frontlight+1)&3);changed();
            shell::backend().setFrontlight(cfg().frontlight);
        });
        option(body_,TR("Keyboard light"),onOff(cfg().kbd_backlight),[]{
            cfg().kbd_backlight=!cfg().kbd_backlight;changed();
        });
        option(body_,TR("Clean the screen"),"",[]{shell::requestFullRefresh();});
        // Seven common actions fit standard text; large text remains scrollable.
        for(uint32_t i=0;i<lv_obj_get_child_cnt(body_);++i) {
            auto* row=lv_obj_get_child(body_,i);
            lv_obj_set_style_min_height(row,34,0);
            lv_obj_set_style_pad_ver(row,3,0);
        }
        note(body_,TR("Clean the screen clears ghosting with a full refresh."));
    }
    void buildFonts(lv_obj_t* pg) {
        w::header(pg,TR("Font family"));
        body_=w::scrollBody(pg);
        for(uint8_t i=0;i<theme::kFontPackCount;++i) {
            auto* row=w::button(body_,"",[i]{
                shell::defer([i]{cfg().font_pack=i;changed();});
            });
            lv_obj_clean(row);lv_obj_set_size(row,LV_PCT(100),59);
            lv_obj_set_style_pad_all(row,0,0);
            lv_obj_set_style_radius(row,0,0);
            lv_obj_set_style_border_side(row,LV_BORDER_SIDE_BOTTOM,0);
            auto* name=lv_label_create(row);lv_obj_remove_style_all(name);
            lv_obj_set_style_text_font(name,theme::kFontEmphasis,0);
            lv_label_set_text(name,theme::fontPackName(i));lv_obj_set_pos(name,7,3);
            auto* sample=lv_label_create(row);lv_obj_remove_style_all(sample);
            lv_obj_set_style_text_font(sample,theme::fontFor(i,theme::FontRole::Body,cfg().font_size),0);
            lv_label_set_text(sample,"Aa 01IlO  LoRa");lv_obj_set_pos(sample,7,30);
            if(cfg().font_pack==i) {
                auto* tick=lv_label_create(row);lv_obj_remove_style_all(tick);
                lv_obj_set_style_text_font(tick,theme::kFontStatus,0);
                lv_label_set_text(tick,LV_SYMBOL_OK);lv_obj_align(tick,LV_ALIGN_TOP_RIGHT,-7,4);
            }
        }
    }

    void buildFontSizes(lv_obj_t* pg) {
        w::header(pg,TR("Text size"));
        body_=w::scrollBody(pg);
        for(uint8_t i=0;i<theme::kFontSizeCount;++i) {
            auto* row=w::button(body_,"",[i]{
                shell::defer([i]{cfg().font_size=i;changed();});
            });
            lv_obj_clean(row);lv_obj_set_size(row,LV_PCT(100),69);
            lv_obj_set_style_pad_all(row,0,0);lv_obj_set_style_radius(row,0,0);
            lv_obj_set_style_border_side(row,LV_BORDER_SIDE_BOTTOM,0);
            auto* name=lv_label_create(row);lv_obj_remove_style_all(name);
            lv_obj_set_style_text_font(name,theme::kFontEmphasis,0);
            lv_label_set_text(name,theme::fontSizeName(i));lv_obj_set_pos(name,7,4);
            auto* sample=lv_label_create(row);lv_obj_remove_style_all(sample);
            lv_obj_set_style_text_font(sample,theme::fontFor(cfg().font_pack,theme::FontRole::Body,i),0);
            lv_label_set_text(sample,"Aa  01IlO  LoRa");lv_obj_set_pos(sample,7,34);
            if(cfg().font_size==i) {
                auto* tick=lv_label_create(row);lv_obj_remove_style_all(tick);
                lv_obj_set_style_text_font(tick,theme::kFontStatus,0);
                lv_label_set_text(tick,LV_SYMBOL_OK);lv_obj_align(tick,LV_ALIGN_TOP_RIGHT,-7,5);
            }
        }
        note(body_,cfg().font_pack==3?TR("ProgCleanCo: Compact and Standard share the exact 7x13 body; Large doubles pixels. No synthetic bold."):TR("The status bar stays at standard size. Keyboard keys use the largest text that fits."));
    }
    void buildWallpapers(lv_obj_t* pg) {
        w::header(pg,TR("Wallpaper"));
        body_=w::scrollBody(pg);
        const lv_img_dsc_t* thumbs[]={&img_bothy_house_thumb,
            &img_bothy_radio_dish_thumb,&img_bothy_cyberdeck_thumb};
        const char* labels[]={TR("Bothy original"),TR("Radio dish"),TR("Cyberdeck")};
        for(uint8_t i=0;i<3;++i) {
            auto* row=w::button(body_,"",[i]{
                shell::backend().clearLockWallpaper();cfg().custom_wallpaper=false;
                cfg().builtin_wallpaper=i;changed();
            });
            lv_obj_clean(row);lv_obj_set_size(row,LV_PCT(100),67);
            lv_obj_set_style_pad_all(row,0,0);
            lv_obj_set_style_radius(row,0,0);
            lv_obj_set_style_border_side(row,LV_BORDER_SIDE_BOTTOM,0);
            auto* image=lv_img_create(row);
            lv_img_set_src(image,thumbs[i]);lv_obj_set_pos(image,4,4);
            lv_obj_clear_flag(image,LV_OBJ_FLAG_CLICKABLE);
            auto* label=lv_label_create(row);lv_obj_remove_style_all(label);
            lv_obj_set_width(label,107);lv_label_set_long_mode(label,LV_LABEL_LONG_WRAP);
            lv_obj_set_style_text_font(label,theme::kFontBody,0);
            lv_obj_set_style_text_align(label,LV_TEXT_ALIGN_LEFT,0);
            lv_label_set_text(label,labels[i]);lv_obj_set_pos(label,100,6);
            if(!cfg().custom_wallpaper && cfg().builtin_wallpaper==i) {
                auto* tick=lv_label_create(row);lv_obj_remove_style_all(tick);
                lv_obj_set_style_text_font(tick,theme::kFontSmall,0);
                lv_label_set_text(tick,LV_SYMBOL_OK);
                lv_obj_align(tick,LV_ALIGN_TOP_RIGHT,-4,4);
            }
        }
        auto* import=w::button(body_,TR("Import from SD"),[]{
            w::confirm(TR("Use SD wallpaper"),TR("The image at /bothy/lockscreen.bmp will be visible without your PIN. Use only a picture that may be public."),TR("Import"),[]{
                if(shell::backend().importLockWallpaper()) {
                    cfg().custom_wallpaper=true;changed();
                    shell::toast(TR("Wallpaper set"),TR("Lock the device to see it."));
                } else shell::toast(TR("Image not loaded"),TR("Use a 240 × 320, 1-bit BMP at /bothy/lockscreen.bmp."));
            });
        },cfg().custom_wallpaper);
        lv_obj_set_size(import,LV_PCT(100),39);
    }

    // ------------------------------------------------------------ about
    void buildAbout(lv_obj_t* pg) {
        w::header(pg, TR("About"));
        body_ = w::scrollBody(pg);
        const Model& m = shell::model();
        info(body_, TR("Firmware"), shell::version());
        info(body_, TR("Battery"), m.status.battery_pct < 0 ? "--" : std::to_string(m.status.battery_pct) + "%" +
                                                                     (m.status.charging ? TR(" charging") : ""));
        info(body_, TR("Storage"), m.status.storage_ok ? TR("SD card") : TR("no SD card"));
        note(body_,
             TR("Bothy: firmware for the LilyGO T-Deck Max. Reticulum and LXMF code is used under the Reticulum License."));
    }

    lv_obj_t* fields_[5] = {};
    std::function<bool()> on_save_;
    std::function<bool(uint32_t)> composer_key_;
};

}  // namespace

App* makeSettings() { return new SettingsApp(); }

}  // namespace bothy::ui::apps
