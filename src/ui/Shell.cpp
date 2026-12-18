#include "I18n.h"
#include "Shell.h"
#include "DisplayPolarity.h"
#include "MasterVolume.h"
#include <cstring>
#include "PasscodePolicy.h"
#include "EmergencyGesture.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>
#include <memory>
#include <vector>

#include "App.h"
#include "Text.h"
#include "Theme.h"
#include "Widgets.h"
#include "assets/assets.h"

namespace bothy::ui::shell {

namespace {

using namespace bothy::model;

// Face = the home screen: logo, time, day, nothing else. Locked or not, the device rests on it.
// Pin  = PIN pad, shown over the face only when the user starts to unlock.
// Menu = the list of apps, one press of the circle key away from the face.
enum class Screen : uint8_t { None, Face, Pin, Menu, App, Call, Warning, Emergency, Sleep, Fall, Alarm };

struct State {
    bool running = false;
    bool off = false;  // the "off" picture is on screen; the backend is cutting the power
    lv_obj_t* off_scr = nullptr;
    Backend* be = nullptr;
    Model m;
    Hooks hooks;
    Options opt;
    lv_indev_t* kp = nullptr;

    std::vector<std::unique_ptr<App>> apps;
    App* app = nullptr;

    lv_obj_t* face_scr = nullptr;
    lv_img_dsc_t wallpaper_desc{};
    lv_obj_t* menu_scr = nullptr;
    lv_obj_t* app_scr = nullptr;
    lv_obj_t* pin_scr = nullptr;
    lv_obj_t* call_scr = nullptr;
    lv_obj_t* warn_scr = nullptr;
    lv_obj_t* sos_scr=nullptr;
    bool sos_open=false;
    lv_obj_t* power_track=nullptr;
    bool power_down=false,power_armed=false,power_reached=false;
    lv_obj_t* sleep_scr=nullptr;
    lv_obj_t* fall_scr=nullptr;
    lv_obj_t* alarm_scr=nullptr;
    int alarm_timezone=-1;
    lv_obj_t* fall_seconds=nullptr;
    bothy::motion::Countdown fall_countdown;
    bool sleeping=false;
    uint32_t sleep_since=0,last_motion_wake=0,last_fall_event=0;
    unsigned fall_remaining=0;
    EmergencyPresses side_sequence;
    Screen shown = Screen::None;
    bool face_dirty = false, menu_dirty = false, pin_dirty = false, call_dirty = false, warn_dirty = false;

    bool locked = false;
    bool lighting_valid = false, lighting_awake = false;
    bool pin_visible = false;
    bool menu_open = false;
    unsigned menu_group=0;
    uint32_t now_ms = 0;
    uint32_t last_activity = 0;
    int last_minute = -1;

    std::vector<std::function<void()>> deferred;
    std::vector<Change> changes;

    // status bar (menu, apps and calls only; never on the face)
    lv_obj_t* bar = nullptr;
    lv_obj_t* bar_time = nullptr;
    lv_obj_t* bar_right = nullptr;
    lv_obj_t* bar_sig = nullptr;
    lv_obj_t* bar_sig_bar[4] = {};
    lv_obj_t* bar_batt = nullptr;

    // toast
    lv_obj_t* toast = nullptr;
    uint32_t toast_until = 0;

    // PIN pad
    lv_obj_t* pin_ta = nullptr;
    std::string pin_msg;
    std::string first_passcode;
    bool auth_active=false, auth_discard=false;
    PasscodeAction auth_action=PasscodeAction::Unlock;

    // call screen
    bool dtmf_pad = false;
    std::string dtmf;
    CallState prev_call = CallState::Idle;

    int64_t last_missed_seen = 0;
    bool low_batt_warned = false;
} s;

constexpr uint32_t kToastMs = 5000;
constexpr uint32_t kPinIdleMs = 20000;  // PIN pad left alone this long → back to the face

lv_obj_t* content(lv_obj_t* scr, bool below_bar = true) {
    lv_obj_t* c = lv_obj_create(scr);
    lv_obj_remove_style_all(c);
    const lv_coord_t top = below_bar ? w::kBarH : 0;
    lv_obj_set_pos(c, 0, top);
    lv_obj_set_size(c, w::kScreenW, w::kScreenH - top);
    lv_obj_clear_flag(c, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_style_text_color(c, theme::ink(), 0);
    return c;
}

App* findApp(const char* id) {
    for (auto& a : s.apps)
        if (std::string(a->id()) == id) return a.get();
    return nullptr;
}

struct Tile {const char* id;const char* name;unsigned glyph;char key;unsigned group=0;};
static constexpr Tile tiles[]={
 {"phone",nullptr,2,'p'},{"contacts",nullptr,3,'c'},{nullptr,"Messaging",6,'m',1},{nullptr,"Utilities",7,'u',2},
 {nullptr,"Media",8,'e',3},{"games",nullptr,14,'g'},{nullptr,"Tools",9,'t',4},{"settings",nullptr,5,'s'},
 {"sms",nullptr,0,'x'},{"lora",nullptr,4,'r'},{"btchat",nullptr,1,'b'},{"espnow",nullptr,23,'e'},
 {"calc",nullptr,11,'c'},{"calendar",nullptr,12,'a'},{"tasks",nullptr,13,'t'},{"notes",nullptr,18,'n'},
 {"navigation",nullptr,20,'v'},{"rss",nullptr,22,'r'},{"alarm",nullptr,30,'w'},
 {"player",nullptr,16,'p'},{"stream",nullptr,17,'s'},{"library",nullptr,10,'l'},
 {"files",nullptr,19,'f'},{"steps",nullptr,15,'z'},{"ssh",nullptr,21,'h'}
};
static constexpr unsigned starts[]={0,8,12,19,22,25};
static const char* groupNames[]={"","Messaging","Utilities","Media","Tools"};
void selectGroup(unsigned group){
    s.menu_group=group;s.menu_open=true;s.menu_dirty=true;
}
void activateTile(const Tile& t){if(t.group){selectGroup(t.group);}else if(t.id)openApp(t.id);}
bool menuKey(uint32_t k,unsigned g){
    if(k>=128)return false;
    for(unsigned i=starts[g];i<starts[g+1];i++)if(tiles[i].key==std::tolower(int(k))){
        if(!tiles[i].id||(findApp(tiles[i].id)&&findApp(tiles[i].id)->available())){activateTile(tiles[i]);return true;}
    }
    return false;
}
unsigned groupFor(const std::string& id){
    if(id=="lxmf"||id=="rrc"||id=="mesh")return 1;
    for(unsigned g=1;g<=4;g++)for(unsigned i=starts[g];i<starts[g+1];i++)if(tiles[i].id&&id==tiles[i].id)return g;
    return 0;
}
std::string timeText(const char* fmt) {
    const int64_t t = s.be->now();
    if (t <= 0) return "";
    const std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm{};
    localtime_r(&tt, &tm);
    char buf[40];
    if(std::strcmp(fmt,"%A %d %b")==0)return i18n::date(tm,true);
    std::strftime(buf, sizeof buf, fmt, &tm);
    return buf;
}
std::string clockText() {
    const std::string t = timeText("%H:%M");
    return t.empty() ? "--:--" : t;
}

// ---------------------------------------------------------------- status bar

std::string statusGlyph(unsigned code){
    char b[]={char(0xe0|(code>>12)),char(0x80|((code>>6)&63)),char(0x80|(code&63)),0};
    return b;
}
std::string radioGlyphs(){
    const auto& m=s.m;const auto& st=m.status;
    const bool cell=st.modem==ModemState::Idle&&st.signal_bars>0;
    std::string r=statusGlyph(cell?(st.signal_bars>=4?0xe120:0xe130+st.signal_bars):0xe121);
    r+=statusGlyph(st.wifi==WifiState::Connected?0xe122:0xe123);
    r+=statusGlyph(m.settings.lora_power&&st.lora_ok?0xe124:0xe125);
    r+=statusGlyph(m.settings.gnss_on&&st.gnss_fix?0xe126:0xe127);
    const auto bp=s.be->btPhase();
    r+=statusGlyph(bp==bt::Phase::Discovering||bp==bt::Phase::Connected||bp==bt::Phase::Pairing||bp==bt::Phase::Connecting?0xe128:0xe129);
    r+=statusGlyph(st.storage_ok?0xe12a:0xe12b);
    r+=statusGlyph(m.settings.mute_audio?0xe12d:0xe12c);
    return r;
}
std::string batteryText(){
    const auto& st=s.m.status;int p=st.battery_pct;
    const char* sym=p<0?LV_SYMBOL_BATTERY_EMPTY:p>80?LV_SYMBOL_BATTERY_FULL:p>60?LV_SYMBOL_BATTERY_3:p>35?LV_SYMBOL_BATTERY_2:p>10?LV_SYMBOL_BATTERY_1:LV_SYMBOL_BATTERY_EMPTY;
    return std::string(st.charging?LV_SYMBOL_CHARGE:"")+sym+(p<0?std::string("--"):std::to_string(p)+"%");
}
void quickRadios(){
    if(!s.running||s.off||s.locked||s.m.call.state!=CallState::Idle||s.sos_open||s.fall_countdown.active)return;
    auto& m=s.m;auto& c=m.settings;auto& st=m.status;
    using Tile=w::QuickTile;
    std::vector<Tile> tiles;
    auto add=[&](unsigned icon,const char* name,w::Fn fn){tiles.push_back({statusGlyph(icon),name,std::move(fn)});};
    auto toggle=[](bool Settings::* field){return [field]{s.m.settings.*field=!(s.m.settings.*field);settingsChanged();quickRadios();};};
    const bool cellUnavailable=st.modem==ModemState::NoSim||!m.features.phone()||c.radio_silence;
    add(cellUnavailable?0xe140:c.modem_power?0xe120:0xe121,st.modem==ModemState::NoSim?TR("No SIM"):TR("LTE"),cellUnavailable?w::Fn{}:toggle(&Settings::modem_power));
    add(c.wifiOn()?0xe122:0xe123,"Wi-Fi",c.radio_silence?w::Fn{}:toggle(&Settings::wifi_on));
    add(c.lora_power?0xe124:0xe125,"LoRa",toggle(&Settings::lora_power));
    add(c.gnss_on?0xe126:0xe127,"GNSS",toggle(&Settings::gnss_on));
    add(c.bluetooth_on&&!c.radio_silence?0xe128:0xe129,"BT",c.radio_silence?w::Fn{}:w::Fn([]{
        s.m.settings.bluetooth_on=!s.m.settings.bluetooth_on;settingsChanged();
        s.be->btSession(s.m.settings.bluetooth_on);quickRadios();
    }));
    add(st.storage_ok?0xe12a:0xe12b,"SD",{});
    add(c.mute_audio?0xe12d:0xe12c,TR("Audio"),toggle(&Settings::mute_audio));
    add(0xe145,TR("Keyboard"),toggle(&Settings::kbd_backlight));
    tiles.back().selected=c.kbd_backlight;
    add(0xe146,TR("Invert"),toggle(&Settings::display_inverted));
    tiles.back().selected=c.display_inverted;
    auto changeVolume=[](bool up){return [up]{
        s.be->setMasterVolume(bothy::audio::volumeChange(s.m.settings.audio_volume,up));
        quickRadios();
    };};
    w::quickPanel(TR("Quick controls"),tiles,c.audio_volume,
        c.audio_volume ? changeVolume(false):w::Fn{},
        c.audio_volume < 100 ? changeVolume(true):w::Fn{},c.frontlight,
        c.frontlight? w::Fn([]{--s.m.settings.frontlight;settingsChanged();quickRadios();}):w::Fn{},
        c.frontlight<3? w::Fn([]{++s.m.settings.frontlight;settingsChanged();quickRadios();}):w::Fn{});
}
void buildBar() {
    s.bar=lv_obj_create(lv_layer_top());lv_obj_remove_style_all(s.bar);
    lv_obj_set_size(s.bar,w::kScreenW,w::kBarH);
    lv_obj_set_style_bg_color(s.bar,theme::paper(),0);lv_obj_set_style_bg_opa(s.bar,LV_OPA_COVER,0);
    lv_obj_set_style_border_width(s.bar,1,0);lv_obj_set_style_border_side(s.bar,LV_BORDER_SIDE_BOTTOM,0);
    lv_obj_set_style_border_color(s.bar,theme::ink(),0);
    lv_obj_clear_flag(s.bar,LV_OBJ_FLAG_SCROLLABLE);lv_obj_add_flag(s.bar,LV_OBJ_FLAG_CLICKABLE);
    w::onClick(s.bar,[]{defer(quickRadios);});
    auto lbl=[](lv_obj_t* p,const lv_font_t* f){auto* l=lv_label_create(p);lv_obj_remove_style_all(l);lv_obj_set_style_text_font(l,f,0);lv_obj_clear_flag(l,LV_OBJ_FLAG_CLICKABLE);return l;};
    s.bar_time=lbl(s.bar,theme::fontFor(0,theme::FontRole::Small,0));lv_obj_align(s.bar_time,LV_ALIGN_LEFT_MID,4,0);
    s.bar_right=lbl(s.bar,theme::kFontStatusIcons);lv_obj_align(s.bar_right,LV_ALIGN_CENTER,-3,0);
    s.bar_batt=lbl(s.bar,theme::fontFor(0,theme::FontRole::Small,0));lv_obj_align(s.bar_batt,LV_ALIGN_RIGHT_MID,-3,0);
}
void updateBar() {
    if(!s.bar)return;
    const bool visible=s.shown==Screen::Menu||s.shown==Screen::App||s.shown==Screen::Call;
    if(!visible){lv_obj_add_flag(s.bar,LV_OBJ_FLAG_HIDDEN);return;}
    lv_obj_clear_flag(s.bar,LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(s.bar_time,clockText().c_str());lv_obj_align(s.bar_time,LV_ALIGN_LEFT_MID,4,0);
    lv_label_set_text(s.bar_right,radioGlyphs().c_str());lv_obj_align(s.bar_right,LV_ALIGN_CENTER,-3,0);
    lv_label_set_text(s.bar_batt,batteryText().c_str());lv_obj_align(s.bar_batt,LV_ALIGN_RIGHT_MID,-1,0);
    // Measure the actual native font widths; center the radio cluster in the remaining gap.
    lv_obj_update_layout(s.bar);
    const int left=lv_obj_get_x(s.bar_time)+lv_obj_get_width(s.bar_time)+3;
    const int right=lv_obj_get_x(s.bar_batt)-3;
    const auto glyphs=radioGlyphs();
    const int nativeWidth=lv_txt_get_width(glyphs.c_str(),glyphs.size(),theme::kFontStatusIcons,0,LV_TEXT_FLAG_NONE);
    const int spacing=std::clamp((right-left-nativeWidth)/6,0,6);
    lv_obj_set_style_text_letter_space(s.bar_right,spacing,0);
    lv_obj_update_layout(s.bar);
    const int width=lv_obj_get_width(s.bar_right);
    lv_obj_set_align(s.bar_right,LV_ALIGN_TOP_LEFT);
    lv_obj_set_x(s.bar_right,left+std::max(0,(right-left-width)/2));
    lv_obj_set_y(s.bar_right,(w::kBarH-lv_obj_get_height(s.bar_right))/2);
}

// ---------------------------------------------------------------- toast

void hideToast() {
    if (s.toast) lv_obj_del(s.toast);
    s.toast = nullptr;
}

void showToast(const std::string& title, const std::string& body, uint32_t conv) {
    hideToast();
    s.toast = lv_btn_create(lv_layer_top());
    lv_obj_remove_style_all(s.toast);
    lv_obj_set_style_bg_color(s.toast, theme::paper(), 0);
    lv_obj_set_style_bg_opa(s.toast, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s.toast, theme::ink(), 0);
    lv_obj_set_style_border_width(s.toast, 2, 0);
    lv_obj_set_style_radius(s.toast, 4, 0);
    lv_obj_set_style_pad_all(s.toast, 4, 0);
    lv_obj_set_style_text_color(s.toast, theme::ink(), 0);
    lv_obj_set_size(s.toast, w::kScreenW - 8, LV_SIZE_CONTENT);
    lv_obj_set_pos(s.toast, 4, w::kBarH + 2);
    lv_obj_set_flex_flow(s.toast, LV_FLEX_FLOW_COLUMN);
    lv_group_remove_obj(s.toast);  // not part of keyboard navigation

    lv_obj_t* t = lv_label_create(s.toast);
    lv_obj_remove_style_all(t);
    lv_obj_set_width(t, LV_PCT(100));
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_height(t, lv_font_get_line_height(theme::kFontBody));
    lv_label_set_text(t, text::foldForFont(title).c_str());
    if (!body.empty()) {
        lv_obj_t* b = lv_label_create(s.toast);
        lv_obj_remove_style_all(b);
        lv_obj_set_style_text_font(b, theme::kFontSmall, 0);
        lv_obj_set_width(b, LV_PCT(100));
        lv_label_set_long_mode(b, LV_LABEL_LONG_DOT);
        lv_obj_set_height(b, lv_font_get_line_height(theme::kFontSmall));
        lv_label_set_text(b, text::foldForFont(body).c_str());
    }
    w::onClick(s.toast, [conv] {
        defer([conv] {
            hideToast();
            if (conv) openConversation(conv);
        });
    });
    s.toast_until = s.now_ms + kToastMs;
}

// ---------------------------------------------------------------- sync (menu, Messages)

// A sync asks the propagation node for waiting messages, over LoRa and (D25, on demand) the LTE hub.
void syncRequest() {
    const Settings& set = s.m.settings;
    const bool wifi = set.wifiOn() && set.uplink_priority != UplinkPriority::LteOnly &&
                      s.m.status.wifi == WifiState::Connected;
    const bool lte = !wifi && set.lteData() != LteData::Off && set.uplink_priority != UplinkPriority::WifiOnly &&
                     s.m.status.modem != ModemState::Off;
    const bool ip = !set.hub_host.empty() && (wifi || lte);
    if (!set.propagation) {
        showToast(TR(LV_SYMBOL_REFRESH " Cannot sync"), TR("No propagation node: Settings > Reticulum"), 0);
        return;
    }
    if (!s.m.status.lora_ok && !ip) {
        showToast(TR(LV_SYMBOL_REFRESH " Cannot sync"), TR("Neither LoRa nor the hub is available"), 0);
        return;
    }
    s.be->syncPropagation();
    showToast(TR(LV_SYMBOL_REFRESH " Syncing"),
              !ip ? TR("Propagation node over LoRa") : wifi ? TR("Propagation node, LoRa and Wi-Fi") : TR("Propagation node, LoRa and LTE"),
              0);
}

// ---------------------------------------------------------------- face (home screen)

void faceAction() {
    activity();
    if (s.locked) {
        s.pin_visible = true;
        s.pin_msg.clear();
    } else {
        s.menu_open = true;
    }
}

// Compact status rail, shared with the locked face.
// Top: what the device can reach and how long it lasts — phone network and mesh on the left, battery on the right.
// Data link, Wi-Fi, GNSS and a missing SD card appear only while they are on or wrong.
// Bottom: what is waiting for you — new messages and missed calls, as counts (never text unless chosen).
lv_obj_t* indicatorRow(lv_obj_t* parent) {
    lv_obj_t* row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_SIZE_CONTENT, 21);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 5, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return row;
}

lv_obj_t* indicator(lv_obj_t* row, const std::string& txt) {
    lv_obj_t* l = lv_label_create(row);
    lv_obj_remove_style_all(l);
    lv_obj_set_style_text_font(l, theme::kFontStatus, 0);
    lv_label_set_text(l, txt.c_str());
    return l;
}

void buildStatusRow(lv_obj_t* parent, bool inverse=false) {
    if(!s.locked){lv_obj_add_flag(parent,LV_OBJ_FLAG_CLICKABLE);w::onClick(parent,[]{defer(quickRadios);});}
    auto* radios=lv_label_create(parent);lv_obj_remove_style_all(radios);
    lv_obj_set_style_text_font(radios,theme::kFontStatusIcons,0);
    lv_label_set_text(radios,radioGlyphs().c_str());lv_obj_align(radios,LV_ALIGN_LEFT_MID,6,0);
    auto* batt=lv_label_create(parent);lv_obj_remove_style_all(batt);
    lv_obj_set_style_text_font(batt,theme::kFontStatus,0);
    lv_label_set_text(batt,batteryText().c_str());lv_obj_align(batt,LV_ALIGN_RIGHT_MID,-6,0);
}

void buildNotifyRow(lv_obj_t* parent) {
    if (s.locked) return;  // no message metadata on the lock screen
    const Model& m = s.m;
    if (m.settings.lock_preview == LockPreview::Hidden) return;
    const uint32_t unread = m.unreadTotal(), missed = m.missedCalls();

    // The newest message's text, only if the owner chose it (Settings > Privacy > Home screen).
    if (m.settings.lock_preview == LockPreview::Full) {
        const Conversation* newest = nullptr;
        for (const auto& cv : m.conversations)
            if (cv.unread && !cv.messages.empty() &&
                (!newest || cv.messages.back().time > newest->messages.back().time))
                newest = &cv;
        if (newest) {
            lv_obj_t* n = w::label(parent, newest->title + ": " + newest->messages.back().text, theme::kFontSmall, false);
            lv_obj_set_style_text_align(n, LV_TEXT_ALIGN_CENTER, 0);
            lv_obj_align(n, LV_ALIGN_BOTTOM_MID, 0, -24);
        }
    }
    if (!unread && !missed) return;
    lv_obj_t* row = indicatorRow(parent);
    lv_obj_set_style_pad_column(row, 16, 0);
    lv_obj_align(row, LV_ALIGN_BOTTOM_MID, 0, -5);
    if (unread) indicator(row, LV_SYMBOL_ENVELOPE " " + std::to_string(unread) + TR(" new"));
    if (missed) indicator(row, LV_SYMBOL_CALL " " + std::to_string(missed) + TR(" missed"));
}

void enterSleep();
void wakeSleep();
// Shared wallpaper in locked, unlocked face, sleep and final power-off.
bool wallpaperImage(lv_obj_t* c,int y){
    const auto* custom=s.m.settings.custom_wallpaper?s.be->lockWallpaper():nullptr;
    const lv_img_dsc_t* builtin=&img_bothy_house;
    if(s.m.settings.builtin_wallpaper==1)builtin=&img_bothy_radio_dish;
    if(s.m.settings.builtin_wallpaper==2)builtin=&img_bothy_cyberdeck;
    auto* art=lv_img_create(c);
    if(custom){
        lv_img_cache_invalidate_src(&s.wallpaper_desc);
        s.wallpaper_desc.header.cf=LV_IMG_CF_INDEXED_1BIT;
        s.wallpaper_desc.header.w=wallpaper::width;s.wallpaper_desc.header.h=wallpaper::height;
        s.wallpaper_desc.data_size=wallpaper::dataSize;s.wallpaper_desc.data=custom->data();
        lv_img_set_src(art,&s.wallpaper_desc);lv_obj_set_pos(art,0,0);
    }else{
        lv_img_set_src(art,builtin);lv_obj_align(art,LV_ALIGN_TOP_MID,0,y);
    }
    lv_obj_clear_flag(art,LV_OBJ_FLAG_CLICKABLE);
    return custom!=nullptr;
}
void quietArtwork(lv_obj_t* c,bool off){
    wallpaperImage(c,72);
    auto* band=lv_obj_create(c);lv_obj_remove_style_all(band);
    lv_obj_set_size(band,240,70);lv_obj_set_pos(band,0,0);
    lv_obj_set_style_bg_color(band,theme::paper(),0);lv_obj_set_style_bg_opa(band,LV_OPA_COVER,0);
    lv_obj_clear_flag(band,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
    auto name=s.m.settings.display_name.empty()?std::string("Bothy"):s.m.settings.display_name;
    const std::string full=name+(off?TR(" is off"):TR(" is asleep"));
    auto* tf=theme::kFontEmphasis;if(lv_txt_get_width(full.c_str(),full.size(),tf,0,LV_TEXT_FLAG_NONE)>200)tf=theme::fontFor(theme::selectedFontPack(),theme::FontRole::Emphasis,0);
    if(lv_txt_get_width(full.c_str(),full.size(),tf,0,LV_TEXT_FLAG_NONE)>200)tf=theme::kFontStatus;
    auto* title=w::label(band,full,tf,true);
    lv_obj_set_width(title,212);lv_label_set_long_mode(title,LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(title,LV_TEXT_ALIGN_CENTER,0);lv_obj_align(title,LV_ALIGN_TOP_LEFT,10,5);
    auto* note=w::label(band,off?TR("Hold the power button\nto turn it on."):s.m.settings.motion_wake&&s.m.motion.waking?TR("Touch or move to wake."):TR("Touch to wake."),theme::fontFor(theme::selectedFontPack(),theme::FontRole::Small,0),true);
    lv_obj_set_width(note,212);lv_obj_set_style_text_align(note,LV_TEXT_ALIGN_CENTER,0);lv_obj_align(note,LV_ALIGN_BOTTOM_LEFT,10,-4);
    if(off){auto* arrow=w::label(band,LV_SYMBOL_RIGHT,theme::kFontStatus,false);lv_obj_set_width(arrow,12);lv_obj_set_style_pad_all(arrow,0,0);lv_obj_set_style_text_align(arrow,LV_TEXT_ALIGN_CENTER,0);lv_obj_set_pos(arrow,226,45);}
}
void buildFace() {
    lv_obj_clean(s.face_scr);
    w::newPageGroup();
    lv_obj_t* c=content(s.face_scr,false);
    // Deliberate controls on the lock face; tapping artwork does not enter PIN.
    if(!s.locked){lv_obj_add_flag(c,LV_OBJ_FLAG_CLICKABLE);w::onClick(c,[]{defer(faceAction);});}
    const bool custom=wallpaperImage(c,26);
    auto panel=[c](int y,int h,bool inverse=false) {
        auto* p=lv_obj_create(c);lv_obj_remove_style_all(p);
        lv_obj_set_size(p,w::kScreenW,h);lv_obj_set_pos(p,0,y);
        lv_obj_set_style_bg_opa(p,LV_OPA_COVER,0);
        lv_obj_set_style_bg_color(p,inverse?theme::ink():theme::paper(),0);
        lv_obj_set_style_text_color(p,inverse?theme::paper():theme::ink(),0);
        lv_obj_clear_flag(p,LV_OBJ_FLAG_SCROLLABLE|LV_OBJ_FLAG_CLICKABLE);
        return p;
    };
    auto* status=panel(0,24);
    buildStatusRow(status,false);
    // The local SD image keeps its exact V3.5/V3.6 visible window. The
    // gallery uses the original house composition on clean white paper.
    auto* time=custom?panel(24,93):panel(193,72);
    auto* date=lv_label_create(time);lv_obj_remove_style_all(date);
    lv_obj_set_style_text_font(date,theme::kFontSmall,0);
    lv_label_set_text(date,timeText("%A %d %b").c_str());
    lv_obj_align(date,LV_ALIGN_TOP_MID,0,custom?4:49);
    auto* clock=lv_label_create(time);lv_obj_remove_style_all(clock);
    lv_obj_set_style_text_font(clock,theme::kFontHuge,0);
    lv_label_set_text(clock,clockText().c_str());
    lv_obj_align(clock,LV_ALIGN_TOP_MID,0,custom?30:0);
    auto* bottom=panel(custom?258:265,custom?62:55);
    if(s.locked){
        auto* unlock=w::button(bottom,TR("Unlock"),[]{defer(faceAction);},true);
        auto* sleep=w::button(bottom,TR("Sleep"),[]{defer(enterSleep);});
        for(auto* b:{unlock,sleep}){lv_obj_set_size(b,104,40);lv_obj_set_style_radius(b,20,0);lv_obj_set_style_text_font(b,theme::fontFor(theme::selectedFontPack(),theme::FontRole::Body,0),0);}
        lv_obj_align(unlock,LV_ALIGN_LEFT_MID,12,0);lv_obj_align(sleep,LV_ALIGN_RIGHT_MID,-12,0);
    }else{
        auto* open=w::button(bottom,TR("Open apps"),[]{defer(faceAction);},true);
        lv_obj_set_size(open,164,37);lv_obj_align(open,LV_ALIGN_CENTER,0,0);
    }
    if ((!s.locked||!custom) && s.m.settings.lock_preview!=LockPreview::Hidden &&
        (s.m.unreadTotal() || s.m.missedCalls())) {
        auto* notice=panel(137,50);
        buildNotifyRow(notice);
    }
    s.face_dirty=false;
}

// ---------------------------------------------------------------- PIN pad

void clearSecret(std::string& value) {
    // Best-effort clearing of the explicit buffer; LVGL and allocator copies may remain.
    volatile char* p = value.empty() ? nullptr : &value[0];
    for (size_t i = 0; i < value.size(); ++i) p[i] = 0;
    value.clear();
}

void clearEnrollment() { clearSecret(s.first_passcode); }

void tryUnlock() {
    if (!s.pin_ta || !s.be || s.auth_active) return;
    std::string pin = lv_textarea_get_text(s.pin_ta);
    lv_textarea_set_text(s.pin_ta, "");
    if (pin.empty()) return;
    const auto status = s.be->passcodeState();
    if (status == PasscodeState::Missing) {
        if (!security::validPasscode(pin)) {
            s.pin_msg = TR("Use 6–64 characters.");
            clearEnrollment();
        } else if (s.first_passcode.empty()) {
            s.first_passcode = pin;
            s.pin_msg = TR("Repeat your new code.");
        } else if (s.first_passcode != pin) {
            clearEnrollment();
            s.pin_msg = TR("Codes differ. Start again.");
        } else {
            s.auth_action=PasscodeAction::Enroll;
            s.auth_active=s.be->requestPasscode(s.auth_action,pin);
            clearEnrollment();
            s.pin_msg=s.auth_active?TR("Saving code… This first check may take a few seconds."):TR("Cannot save code. Try again.");
        }
    } else if (status == PasscodeState::Enrolled) {
        const uint32_t wait=s.be->passcodeWaitMs();
        if (wait) s.pin_msg=TR("Try again in ")+std::to_string((wait+999)/1000)+" s.";
        else {
            s.auth_action=PasscodeAction::Unlock;
            s.auth_active=s.be->requestPasscode(s.auth_action,pin);
            s.pin_msg=s.auth_active?(s.be->firstUnlockSlow()?TR("Checking code… The first unlock after restart may take a few seconds."):TR("Checking code...")):TR("Code not accepted.");
        }
    } else s.pin_msg = TR("Lock storage unavailable.");
    clearSecret(pin);
    s.auth_discard=false;
    s.pin_dirty=true;
}

void finishAuth() {
    if (!s.auth_active) return;
    const auto result=s.be->takePasscodeResult();
    if (result==PasscodeResult::Pending || result==PasscodeResult::Idle) return;
    const bool success=result==PasscodeResult::Accepted;
    s.auth_active=false;
    if (s.auth_action==PasscodeAction::Change) {
        if (!s.locked) {
            s.last_activity=s.now_ms;
            showToast(success?TR("Passcode changed"):TR("Passcode unchanged"),
                     success?TR("Use your new code."):TR("Check the current and new codes."),0);
        } else { s.pin_msg.clear(); s.pin_dirty=true; }
        return;
    }
    const bool discarded=s.auth_discard || s.m.call.state!=CallState::Idle;
    s.auth_discard=false;
    if (success && !discarded) {
        s.locked=false; s.pin_visible=false; clearEnrollment(); s.pin_msg.clear();
        // Start inactivity at completion, never at the start of PBKDF2.
        s.last_activity=s.now_ms; s.menu_open=true;
        std::printf("[ui] unlocked\n");
    } else {
        const uint32_t wait=s.be->passcodeWaitMs();
        s.pin_msg=success?TR("Unlock again."):wait?TR("Try again in ")+std::to_string((wait+999)/1000)+" s.":
            s.auth_action==PasscodeAction::Enroll?TR("Cannot save code. Try again."):TR("Code not accepted.");
        s.last_activity=s.now_ms; s.pin_dirty=true;
    }
}

void showOff();
void present();
void closeApp();

void dismissSos() {
    s.sos_open=false;s.pin_visible=false;s.side_sequence.reset();
    present();
}
void showSos() {
    if(s.off || s.m.call.state!=CallState::Idle)return;
    s.sleeping=false;
    w::keyboardClose();w::closeModal();hideToast();
    // Always return to a neutral locked face, including when opened from an
    // unlocked mapping. Abort incomplete authentication, never submit a PIN.
    if(s.auth_active && s.auth_action!=PasscodeAction::Change)s.auth_discard=true;
    clearEnrollment();if(s.pin_ta)lv_textarea_set_text(s.pin_ta,"");
    if(!s.locked){s.locked=true;s.be->locked();requestFullRefresh();}
    s.pin_visible=false;s.menu_open=false;s.sos_open=true;
    if(s.app)closeApp();
    present();
}

struct SosTrack {
    EmergencySlide gesture;
    lv_obj_t* knob=nullptr;
    unsigned action=0;int lastX=-1,lastY=-1;
};
void sosTrackEvent(lv_event_t* e) {
    auto* data=static_cast<SosTrack*>(lv_event_get_user_data(e));
    const auto code=lv_event_get_code(e);
    if(code==LV_EVENT_DELETE){delete data;return;}
    auto* track=lv_event_get_target(e);
    if(code==LV_EVENT_PRESS_LOST){data->gesture.cancel();lv_obj_set_x(data->knob,2);return;}
    if(code!=LV_EVENT_PRESSED && code!=LV_EVENT_PRESSING && code!=LV_EVENT_RELEASED)return;
    auto* indev=lv_indev_get_act();
    if(!indev || lv_indev_get_type(indev)!=LV_INDEV_TYPE_POINTER){data->gesture.cancel();return;}
    lv_point_t pt;lv_indev_get_point(indev,&pt);lv_area_t a;lv_obj_get_coords(track,&a);
    const int x=pt.x-a.x1,y=pt.y-a.y1,width=lv_obj_get_width(track),height=lv_obj_get_height(track);
    if(code==LV_EVENT_PRESSED){data->lastX=data->lastY=-1;data->gesture.start(x,y,width,height);}
    if(code==LV_EVENT_PRESSING && data->gesture.move(x,y,width,height)){
        if(data->action==2&&x>=width-height/2-5)data->gesture.middle=true; // continuous press sampled at far end
        data->lastX=x;data->lastY=y;
        lv_obj_set_x(data->knob,std::max(2,std::min(width-height+2,x-height/2+2)));
    }
    if(code==LV_EVENT_RELEASED){
        const bool lastValid=data->action==2&&data->lastX>=width-height/2-5&&data->lastY>=0;
        if(data->action==2 && data->gesture.armed && (lastValid||x>=width-height/2-5)) data->gesture.middle=true;
        const bool ok=data->gesture.release(lastValid?data->lastX:x,lastValid?data->lastY:y,width,height);
        lv_obj_set_x(data->knob,2);
        if(ok){const unsigned action=data->action;defer([action]{
            if(action==3){
                if(s.fall_countdown.active){s.fall_countdown.cancel();s.m.motion.result="SOS cancelled";s.fall_seconds=nullptr;present();}
                return;
            }
            if(!s.sos_open || s.off || s.m.call.state!=CallState::Idle)return;
            s.sos_open=false;s.pin_visible=false;s.side_sequence.reset();
            if(action==0)s.be->emergencyContactCall();
            else if(action==1)s.be->emergencyCall();
            else {if(s.be->alarmBook.ring()){present();return;}showOff();s.be->powerOff();return;}
            present();
        });}
    }
}
void buildSos() {
    s.power_track=nullptr;s.power_down=s.power_armed=s.power_reached=false;
    lv_obj_clean(s.sos_scr);w::newPageGroup();
    auto* c=content(s.sos_scr,false);
    lv_obj_set_flex_flow(c,LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(c,8,0);lv_obj_set_style_pad_row(c,6,0);
    const auto* font=theme::fontFor(theme::selectedFontPack(),theme::FontRole::Body,0);
    auto* title=w::label(c,TR("Emergency"),theme::kFontTitle,false);lv_obj_set_style_text_align(title,LV_TEXT_ALIGN_CENTER,0);
    auto* instruction=w::label(c,TR("Slide right to act.\nCalls may enable LTE."),font,true);
    lv_obj_set_style_text_align(instruction,LV_TEXT_ALIGN_CENTER,0);
    const char* labels[]={TR("Call emergency contact"),TR("Call 112"),TR("Power off")};
    const char* symbols[]={LV_SYMBOL_CALL,LV_SYMBOL_WARNING,LV_SYMBOL_POWER};
    const bool enabled[]={s.m.features.cellular&&net::validEmergencyContact(s.m.settings.emergency_contact),
                         s.m.features.emergency_call,true};
    for(unsigned i=0;i<3;++i){
        auto* track=lv_obj_create(c);lv_obj_remove_style_all(track);lv_obj_set_size(track,216,54);
        lv_obj_set_style_bg_color(track,theme::paper(),0);lv_obj_set_style_bg_opa(track,LV_OPA_COVER,0);
        lv_obj_set_style_border_width(track,1,0);lv_obj_set_style_border_color(track,theme::ink(),0);
        lv_obj_set_style_radius(track,27,0);lv_obj_clear_flag(track,LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_pad_all(track,0,0);
        auto* label=lv_label_create(track);lv_obj_remove_style_all(label);
        lv_obj_set_style_text_font(label,font,0);
        lv_obj_set_width(label,151);lv_obj_set_style_text_align(label,LV_TEXT_ALIGN_CENTER,0);
        lv_label_set_long_mode(label,LV_LABEL_LONG_WRAP);
        lv_label_set_text(label,enabled[i]?labels[i]:i==0?TR("No emergency contact"):TR("112 unavailable"));
        lv_obj_align(label,LV_ALIGN_RIGHT_MID,-7,0);
        auto* knob=lv_obj_create(track);lv_obj_remove_style_all(knob);lv_obj_set_size(knob,48,48);
        lv_obj_set_style_radius(knob,24,0);lv_obj_set_style_border_width(knob,2,0);
        lv_obj_set_style_bg_color(knob,theme::paper(),0);lv_obj_set_style_bg_opa(knob,LV_OPA_COVER,0);
        lv_obj_set_style_border_color(knob,theme::ink(),0);
        lv_obj_set_pos(knob,2,2);
        lv_obj_clear_flag(knob,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);
        auto* glyph=lv_label_create(knob);
        lv_obj_set_style_text_font(glyph,theme::kFontStatus,0);
        lv_label_set_text(glyph,enabled[i]?symbols[i]:LV_SYMBOL_CLOSE);lv_obj_center(glyph);
        if(enabled[i]) {
            if(i==2)s.power_track=track;
            auto* d=new SosTrack{};d->knob=knob;d->action=i;
            lv_obj_add_flag(track,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_PRESS_LOCK);
            lv_obj_add_event_cb(track,sosTrackEvent,LV_EVENT_ALL,d);
        } else lv_obj_clear_flag(track,LV_OBJ_FLAG_CLICKABLE);
    }
    auto* cancel=w::button(c,TR("Cancel"),[]{defer(dismissSos);});lv_obj_set_size(cancel,110,34);lv_obj_set_style_text_font(cancel,font,0);
}
void enterSleep(){
    if(!s.running||s.off||!s.locked||s.fall_countdown.active||s.m.call.state!=CallState::Idle)return;
    s.pin_visible=false;s.sleeping=true;s.sleep_since=s.now_ms;s.last_motion_wake=s.m.motion.wake_event;s.side_sequence.reset();
    requestFullRefresh();present();
}
void wakeSleep(){
    if(!s.sleeping)return;
    s.sleeping=false;s.pin_visible=false;s.face_dirty=true;activity();present();
}
void buildSleep(){
    lv_obj_clean(s.sleep_scr);w::newPageGroup();
    auto* c=content(s.sleep_scr,false);
    lv_obj_set_style_bg_color(c,theme::paper(),0);lv_obj_set_style_bg_opa(c,LV_OPA_COVER,0);
    quietArtwork(c,false);
    lv_obj_add_flag(c,LV_OBJ_FLAG_CLICKABLE);
    w::onClick(c,[]{defer(wakeSleep);});
}
void showFall(){
    if(s.off||s.fall_countdown.active||!s.m.settings.fall_detection)return;
    s.sleeping=false;s.sos_open=false;s.pin_visible=false;
    if(s.auth_active&&s.auth_action!=PasscodeAction::Change)s.auth_discard=true;
    clearEnrollment();w::keyboardClose();w::closeModal();hideToast();
    if(!s.locked){s.locked=true;s.be->locked();}
    s.fall_countdown.start(s.now_ms);s.fall_remaining=10;s.m.motion.result="Possible fall detected";
    if(s.app)closeApp();
    s.be->alert(Alert::Fall);requestFullRefresh();present();
}
void buildFall(){
    lv_obj_clean(s.fall_scr);w::newPageGroup();auto* c=content(s.fall_scr,false);
    lv_obj_set_flex_flow(c,LV_FLEX_FLOW_COLUMN);lv_obj_set_flex_align(c,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(c,12,0);lv_obj_set_style_pad_row(c,10,0);
    auto* font=theme::fontFor(theme::selectedFontPack(),theme::FontRole::Body,0);
    auto* heading=w::label(c,TR("Possible fall"),theme::kFontTitle,false);lv_obj_set_width(heading,216);lv_obj_set_style_text_align(heading,LV_TEXT_ALIGN_CENTER,0);
    s.fall_seconds=w::label(c,std::to_string(s.fall_countdown.remaining(s.now_ms)),theme::kFontHuge,false);
    lv_obj_set_width(s.fall_seconds,216);lv_obj_set_style_text_align(s.fall_seconds,LV_TEXT_ALIGN_CENTER,0);
    auto* msg=w::label(c,TR("SOS to saved contacts.\nSlide right to cancel."),font,true);lv_obj_set_width(msg,216);lv_obj_set_style_text_align(msg,LV_TEXT_ALIGN_CENTER,0);
    auto* track=lv_obj_create(c);lv_obj_remove_style_all(track);lv_obj_set_size(track,216,58);lv_obj_set_style_radius(track,29,0);
    lv_obj_set_style_border_width(track,1,0);lv_obj_set_style_border_color(track,theme::ink(),0);lv_obj_set_style_bg_color(track,theme::paper(),0);lv_obj_set_style_bg_opa(track,LV_OPA_COVER,0);
    lv_obj_clear_flag(track,LV_OBJ_FLAG_SCROLLABLE);lv_obj_add_flag(track,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_PRESS_LOCK);
    auto* label=lv_label_create(track);lv_obj_remove_style_all(label);lv_obj_set_style_text_font(label,font,0);
    lv_obj_set_width(label,151);lv_obj_set_style_text_align(label,LV_TEXT_ALIGN_CENTER,0);lv_label_set_text(label,TR("Cancel SOS"));
    lv_obj_align(label,LV_ALIGN_RIGHT_MID,-6,0);
    auto* knob=lv_obj_create(track);lv_obj_remove_style_all(knob);lv_obj_set_size(knob,52,52);lv_obj_set_style_radius(knob,26,0);
    lv_obj_set_style_border_width(knob,2,0);lv_obj_set_style_border_color(knob,theme::ink(),0);lv_obj_set_style_bg_color(knob,theme::paper(),0);lv_obj_set_style_bg_opa(knob,LV_OPA_COVER,0);
    lv_obj_set_pos(knob,2,2);lv_obj_clear_flag(knob,LV_OBJ_FLAG_CLICKABLE|LV_OBJ_FLAG_SCROLLABLE);
    auto* arrow=w::label(knob,LV_SYMBOL_RIGHT,theme::kFontStatus,false);lv_obj_center(arrow);
    auto* data=new SosTrack{};data->knob=knob;data->action=3;lv_obj_add_event_cb(track,sosTrackEvent,LV_EVENT_ALL,data);
}
void emergencyPrompt() {
    if (!s.m.features.emergency_call || s.m.call.state != CallState::Idle) return;
    w::confirm(TR("Emergency call"), TR("Call 112 only in a real emergency. This temporarily enables the cellular modem, even in radio silence. Use another working phone if this device fails."), TR("Call 112"), [] {
        if (s.m.call.state == CallState::Idle) {
            clearEnrollment();
            if (s.pin_ta) lv_textarea_set_text(s.pin_ta, "");
            s.be->emergencyCall();
        }
    }, TR("Cancel"));
}

void buildPin() {
    // Rebuilds must never copy the secret into another widget.
    if (s.pin_ta) lv_textarea_set_text(s.pin_ta, "");
    lv_obj_clean(s.pin_scr);
    w::newPageGroup();
    lv_obj_t* c = content(s.pin_scr, false);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(c, 6, 0);

    lv_obj_t* t = w::label(c, s.be->passcodeState() == PasscodeState::Missing ? TR("Set passcode") : TR("Unlock"), theme::kFontTitle, false);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);

    if (s.auth_active) {
        s.pin_ta=nullptr;
        auto* msg=w::label(c,s.pin_msg.empty()?TR("Checking code..."):s.pin_msg,theme::kFontBody,true);
        lv_obj_set_width(msg,216);
        lv_obj_set_style_text_align(msg,LV_TEXT_ALIGN_CENTER,0);
        auto* cancel=w::button(c,TR("Cancel"),[] { s.auth_discard=true; s.pin_visible=false; });
        lv_obj_set_width(cancel,176);
        if (s.m.features.emergency_call) {
            auto* emergency=w::button(c,TR("Emergency 112"),[]{defer(emergencyPrompt);});
            lv_obj_set_width(emergency,176);
        }
        s.pin_dirty=false;
        return;
    }
    s.pin_ta = w::textarea(c, s.first_passcode.empty() ? TR("Passcode") : TR("Repeat passcode"), true);
    lv_obj_set_width(s.pin_ta, 208);
    lv_textarea_set_password_mode(s.pin_ta, true);
    lv_obj_add_flag(s.pin_ta,LV_OBJ_FLAG_USER_2); // UI passcode policy: printable ASCII
    lv_textarea_set_password_show_time(s.pin_ta, 0);
    lv_textarea_set_max_length(s.pin_ta, security::kMaxLength);
    lv_obj_set_style_text_align(s.pin_ta, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_t* msg = w::label(c, s.pin_msg.empty() ? (s.be->passcodeState() == PasscodeState::Missing ? TR("6 digits or longer passphrase") : TR("Use the keyboard or keypad")) : s.pin_msg, theme::kFontSmall, false);
    lv_obj_set_style_text_align(msg, LV_TEXT_ALIGN_CENTER, 0);

    static const char* kPad[] = {"1", "2", "3", "\n", "4", "5", "6", "\n", "7", "8", "9", "\n",
                                 LV_SYMBOL_BACKSPACE, "0", LV_SYMBOL_OK, ""};
    lv_obj_t* pad = lv_btnmatrix_create(c);
    lv_btnmatrix_set_map(pad, kPad);
    w::keypadStyle(pad);
    lv_obj_set_size(pad, 204, 148);
    lv_obj_set_style_pad_all(pad, 2, 0);
    lv_obj_set_style_pad_gap(pad, 4, 0);
    lv_obj_set_style_text_font(pad, theme::kFontTitle, 0);
    w::keyboardAlternative(s.pin_ta,pad);
    lv_group_remove_obj(pad);  // typed digits always go to the PIN field (see key())
    w::on(pad, LV_EVENT_VALUE_CHANGED, [pad] {
        const char* txt = lv_btnmatrix_get_btn_text(pad, lv_btnmatrix_get_selected_btn(pad));
        if (!txt || !s.pin_ta) return;
        s.last_activity = s.now_ms;
        if (std::string(txt) == LV_SYMBOL_BACKSPACE) lv_textarea_del_char(s.pin_ta);
        else if (std::string(txt) == LV_SYMBOL_OK) defer(tryUnlock);
        else lv_textarea_add_text(s.pin_ta, txt);
    });
    if (s.m.features.emergency_call) {
        auto* emergency = w::button(c, TR("Emergency 112"), [] { defer(emergencyPrompt); });
        lv_obj_set_width(emergency, 176);
    }
    lv_group_focus_obj(s.pin_ta);
    s.pin_dirty = false;
}

// ---------------------------------------------------------------- menu

void buildMenu() {
    const int focus=w::focusedIndex();
    lv_obj_clean(s.menu_scr);
    w::newPageGroup();
    auto* pg=w::page(content(s.menu_scr));
    if(s.menu_group)w::header(pg,TR(groupNames[s.menu_group]));
    auto* body=w::scrollBody(pg);
    lv_obj_set_style_pad_all(body,0,0);
    lv_obj_set_style_pad_row(body,0,0);
    auto* grid=lv_obj_create(body);lv_obj_remove_style_all(grid);
    lv_obj_set_size(grid,240,LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(grid,6,0);
    lv_obj_set_style_pad_column(grid,4,0);lv_obj_set_style_pad_row(grid,0,0);
    lv_obj_set_flex_flow(grid,LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_clear_flag(grid,LV_OBJ_FLAG_SCROLLABLE);
    const unsigned begin=starts[s.menu_group],end=starts[s.menu_group+1];
    constexpr int tileWidth=112;
    auto fits=[&](const lv_font_t* f) {
        for(unsigned i=begin;i<end;++i) {
            const auto& t=tiles[i];App* a=t.id?findApp(t.id):nullptr;const char* n=t.group?TR(t.name):a?a->name():"";
            if(lv_txt_get_width(n,std::strlen(n),f,0,LV_TEXT_FLAG_NONE)>tileWidth)
                return false;
        }
        return true;
    };
    const lv_font_t* labelFont=theme::kFontEmphasis;
    if(!fits(labelFont)) labelFont=theme::kFontBody;
    if(!fits(labelFont)) labelFont=theme::fontFor(theme::selectedFontPack(),theme::FontRole::Body,0);
    // Folders have at most three rows. Keep large type below the native
    // icon, preserving the original four-row home screen and its targets.
    if(s.menu_group==2) labelFont=theme::fontFor(theme::selectedFontPack(),theme::FontRole::Small,0);
    const int tileHeight = s.menu_group==2?63:s.menu_group
        ? std::max(73, int(lv_font_get_line_height(theme::kFontIcons)) + int(lv_font_get_line_height(labelFont)) + 5)
        : 73;
    auto tile=[grid,labelFont,tileHeight](const Tile& t,App* app) {
        auto* button=w::button(grid,"",[t]{activateTile(t);});
        lv_obj_clean(button);lv_obj_set_size(button,tileWidth,tileHeight);
        lv_obj_set_style_border_width(button,0,0);
        lv_obj_set_style_border_width(button,0,LV_STATE_FOCUS_KEY);
        lv_obj_set_style_outline_width(button,0,LV_STATE_FOCUS_KEY);
        lv_obj_set_style_border_side(button,LV_BORDER_SIDE_BOTTOM,LV_STATE_FOCUS_KEY);
        lv_obj_set_style_radius(button,6,0);
        lv_obj_set_style_pad_all(button,0,0);
        auto* glyph=lv_label_create(button);lv_obj_remove_style_all(glyph);
        lv_obj_set_style_text_font(glyph,theme::kFontIcons,0);
        lv_label_set_text(glyph,statusGlyph(0xe100+t.glyph).c_str());lv_obj_align(glyph,LV_ALIGN_TOP_MID,0,0);
        auto* label=lv_label_create(button);lv_obj_remove_style_all(label);
        lv_obj_set_style_text_font(label,labelFont,0);
        lv_obj_set_width(label,tileWidth);lv_obj_set_style_text_align(label,LV_TEXT_ALIGN_CENTER,0);
        lv_label_set_long_mode(label,LV_LABEL_LONG_WRAP);
        lv_label_set_text(label,t.group?TR(t.name):app->name());lv_obj_align(label,LV_ALIGN_BOTTOM_MID,0,tileHeight==63?0:-5);
        if(s.m.settings.show_shortcuts&&t.key){
            auto* key=lv_label_create(button);lv_obj_remove_style_all(key);
            lv_obj_set_style_text_font(key,theme::kFontStatus,0);
            char ch[2]={char(std::toupper(static_cast<unsigned char>(t.key))),0};lv_label_set_text(key,ch);
            lv_obj_set_style_border_width(key,1,0);lv_obj_set_style_radius(key,3,0);
            lv_obj_set_style_pad_hor(key,3,0);lv_obj_align(key,LV_ALIGN_TOP_LEFT,2,4);
        }
        // Unread count is visually separate from the key.
        uint32_t count=app?app->badge():0;
        if(t.group)for(unsigned j=starts[t.group];j<starts[t.group+1];j++)if(auto* a=findApp(tiles[j].id))count+=a->badge();
        if(count) {
            auto* cap=lv_label_create(button);lv_obj_remove_style_all(cap);
            lv_obj_set_style_text_font(cap,theme::kFontStatus,0);
            lv_obj_set_style_border_color(cap,theme::ink(),0);
            lv_obj_set_style_border_width(cap,1,0);lv_obj_set_style_radius(cap,7,0);
            lv_obj_set_style_pad_hor(cap,4,0);lv_label_set_text(cap,count>99?"99+":std::to_string(count).c_str());
            lv_obj_align(cap,LV_ALIGN_TOP_RIGHT,-2,3);
        }
    };
    for(unsigned i=begin;i<end;i++){
        const auto& t=tiles[i];App* a=t.id?findApp(t.id):nullptr;
        if(t.group||(a&&a->available()))tile(t,a);
    }
    w::focusIndex(focus);s.menu_dirty=false;
}

// ---------------------------------------------------------------- call screen

void buildCall() {
    lv_obj_clean(s.call_scr);
    w::newPageGroup();
    lv_obj_t* c = content(s.call_scr);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(c, 6, 0);
    lv_obj_set_style_pad_row(c, 4, 0);

    const Call& call = s.m.call;
    auto center = [](lv_obj_t* parent, const std::string& txt, const lv_font_t* f) {
        lv_obj_t* l = w::label(parent, txt, f, true);
        lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
        return l;
    };

    std::string state;
    switch (call.state) {
        case CallState::Incoming: state = TR("Incoming call"); break;
        case CallState::Dialing: state = call.preparing ? TR("Starting modem...") : TR("Calling..."); break;
        case CallState::Alerting: state = TR("Ringing..."); break;
        case CallState::Active: {
            // Minutes only: a seconds counter would refresh the panel every second.
            const int64_t now = s.be->now();
            const int mins = (call.started > 0 && now > call.started) ? int((now - call.started) / 60) : 0;
            state = TR("On call · ") + std::to_string(mins) + " min";
            break;
        }
        case CallState::Idle: break;
    }
    center(c, state, theme::kFontBody);
    center(c, " ", theme::kFontSmall);
    const bool privateCaller = s.locked && call.state!=CallState::Incoming && call.number != "112";
    center(c, privateCaller ? TR("Private") : call.name.empty() ? (call.number.empty()?TR("Unknown caller"):call.number) : call.name, theme::kFontTitle);
    if (!privateCaller && !call.name.empty()) center(c, call.number, theme::kFontBody);
    if (call.number == "112") center(c, TR("Emergency • cellular"), theme::kFontSmall);
    else if(s.locked && !s.m.settings.emergency_contact.empty() && call.number==s.m.settings.emergency_contact)center(c,TR("Emergency contact"),theme::kFontSmall);
    if (call.preparing) {
        center(c, TR("Waiting for modem. No call connected yet."), theme::kFontBody);
        auto* cancel = w::button(c, TR("Cancel request"), [] { s.be->hangUp(); }, true);
        lv_obj_set_width(cancel, 176);
        s.call_dirty = false;
        return;
    }

    std::string audio = TR(LV_SYMBOL_VOLUME_MAX " Speakerphone · vol ") + std::to_string(call.volume);
    if (call.muted) audio += TR(" · muted");
    center(c, audio, theme::kFontSmall);

    if (call.state == CallState::Incoming) {
        center(c, " ", theme::kFontBody);
        lv_obj_t* r = w::buttonRow(c);
        lv_obj_t* no = w::button(r, TR(LV_SYMBOL_CLOSE " Decline"), [] { s.be->hangUp(); });
        lv_obj_t* yes = w::button(r, TR(LV_SYMBOL_CALL " Answer"), [] { s.be->answer(); }, true);
        lv_obj_set_width(no, 104);
        lv_obj_set_width(yes, 104);
        auto* voicemail=w::button(c,TR("Voicemail"),[]{
          w::confirm(TR("Voicemail"),TR("Declines this call. Voicemail requires carrier call forwarding on busy."),TR("Continue"),[]{s.be->hangUp();});
        });
        lv_obj_set_width(voicemail,214);
        lv_group_focus_obj(yes);
    } else {
        lv_obj_t* r = w::buttonRow(c);
        w::button(r, call.muted ? TR("Unmute") : TR("Mute"), [] { s.be->setMute(!s.m.call.muted); });
        w::button(r, "Vol -", [] {
            if (s.m.call.volume > 0) s.be->setVolume(uint8_t(s.m.call.volume - 1));
        });
        w::button(r, "Vol +", [] {
            if (s.m.call.volume < 5) s.be->setVolume(uint8_t(s.m.call.volume + 1));
        });
        if (call.state == CallState::Active) {
            w::button(r, s.dtmf_pad ? TR("Hide keys") : TR("Keys"), [] {
                s.dtmf_pad = !s.dtmf_pad;
                s.call_dirty = true;
            });
        }
        if (s.dtmf_pad && call.state == CallState::Active) {
            center(c, s.dtmf.empty() ? TR("Tones: -") : TR("Tones: ") + s.dtmf, theme::kFontSmall);
            static const char* kPad[] = {"1", "2", "3", "4", "5", "6", "\n", "7", "8", "9", "*", "0", "#", ""};
            lv_obj_t* pad = lv_btnmatrix_create(c);
            lv_btnmatrix_set_map(pad, kPad);
            w::keypadStyle(pad);
            lv_obj_set_size(pad, 224, 64);
            lv_obj_set_style_pad_all(pad, 2, 0);
            lv_obj_set_style_pad_gap(pad, 3, 0);
            w::on(pad, LV_EVENT_VALUE_CHANGED, [pad] {
                const char* t = lv_btnmatrix_get_btn_text(pad, lv_btnmatrix_get_selected_btn(pad));
                if (!t) return;
                s.be->dtmf(t[0]);
                s.dtmf += t[0];
                s.call_dirty = true;
            });
        } else {
            center(c, " ", theme::kFontBody);
        }
        lv_obj_t* end = w::button(c, TR(LV_SYMBOL_CLOSE " Hang up"), [] { s.be->hangUp(); }, true);
        lv_obj_set_width(end, 160);
    }
    s.call_dirty = false;
}

// ---------------------------------------------------------------- public warning (D19)

PublicWarning* pendingWarning() {
    for (auto& w : s.m.warnings)
        if (!w.acknowledged) return &w;
    return nullptr;
}

void acknowledgeWarning() {
    if (PublicWarning* pw = pendingWarning()) {
        pw->acknowledged = true;
        s.be->acknowledgeWarning(pw->id);
    }
}

// Shown over everything except a call, also over the lock screen: the text is a public broadcast, not private data.
void buildWarning() {
    lv_obj_clean(s.warn_scr);
    w::newPageGroup();
    const PublicWarning* pw = pendingWarning();
    if (!pw) return;
    lv_obj_t* c = content(s.warn_scr);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(c, 6, 0);
    lv_obj_set_style_pad_row(c, 4, 0);
    w::label(c, TR(LV_SYMBOL_WARNING " Public warning"), theme::kFontTitle, true);
    char meta[64];
    std::snprintf(meta, sizeof meta, TR("Cell broadcast, id %u"), unsigned(pw->message_id));
    std::string when = pw->time ? text::shortTime(pw->time, s.be->now()) + " - " + meta : std::string(meta);
    w::label(c, when, theme::kFontSmall, true);
    lv_obj_t* body = w::scrollBody(c);
    lv_obj_set_flex_grow(body, 1);
    w::label(body, pw->text, theme::kFontBody, true);
    lv_obj_t* ok = w::button(c, TR(LV_SYMBOL_OK " Read"), [] { defer(acknowledgeWarning); }, true);
    lv_obj_set_width(ok, 160);
    lv_group_focus_obj(ok);
    s.warn_dirty = false;
}

// ---------------------------------------------------------------- screen selection

lv_obj_t*& screenObj(Screen sc) {
    static lv_obj_t* none = nullptr;
    switch (sc) {
        case Screen::Face: return s.face_scr;
        case Screen::Pin: return s.pin_scr;
        case Screen::Menu: return s.menu_scr;
        case Screen::App: return s.app_scr;
        case Screen::Call: return s.call_scr;
        case Screen::Warning: return s.warn_scr;
        case Screen::Emergency: return s.sos_scr;
        case Screen::Sleep: return s.sleep_scr;
        case Screen::Fall: return s.fall_scr;
        case Screen::Alarm: return s.alarm_scr;
        default: return none;
    }
}

void buildAlarm(){
    lv_obj_clean(s.alarm_scr);w::newPageGroup();
    auto* c=content(s.alarm_scr,false);lv_obj_set_flex_flow(c,LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c,LV_FLEX_ALIGN_START,LV_FLEX_ALIGN_CENTER,LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_top(c,12,0);lv_obj_set_style_pad_row(c,10,0);
    auto* art=lv_label_create(c);lv_obj_remove_style_all(art);lv_obj_set_style_text_font(art,theme::kFontIcons,0);lv_label_set_text(art,statusGlyph(0xe11e).c_str());
    auto* title=w::label(c,TR("Alarm"),theme::kFontTitle,false);lv_obj_set_style_text_align(title,LV_TEXT_ALIGN_CENTER,0);
    auto* time=w::label(c,s.be->alarmBook.entries[s.be->alarmBook.active].clock(),theme::kFontHuge,false);lv_obj_set_style_text_align(time,LV_TEXT_ALIGN_CENTER,0);
    auto done=[](bool snooze){defer([snooze]{if(!s.be->dismissAlarm(snooze)){w::notice(TR("Unavailable"),TR("Could not save alarm. Try again."));return;}s.sleeping=false;s.pin_visible=false;s.face_dirty=true;activity();requestFullRefresh();present();if(s.be->alarmSavePending())w::notice(TR("Alarm changes not saved"),TR("Could not save alarm. Try again."));});};
    auto* snooze=w::button(c,TR("Snooze · 9 min"),[done]{done(true);});lv_obj_set_size(snooze,214,44);
    auto* stop=w::button(c,TR("Stop"),[done]{done(false);},true);lv_obj_set_size(stop,214,44);
}
void present() {
    if (!s.running || s.off) return;
    Screen want = s.fall_countdown.active             ? Screen::Fall
                : s.m.call.state != CallState::Idle ? Screen::Call
                : s.sos_open                        ? Screen::Emergency
                : s.be->alarmBook.ring()             ? Screen::Alarm
                : pendingWarning()                  ? Screen::Warning
                : s.sleeping                        ? Screen::Sleep
                : s.locked                          ? (s.pin_visible ? Screen::Pin : Screen::Face)
                : s.app                             ? Screen::App
                : s.menu_open                       ? Screen::Menu
                                                    : Screen::Face;
    // A neutral locked face uses no illumination. An explicit PIN prompt
    // restores the saved levels for entry, including failed attempts. A call
    // or public warning while locked does not silently turn the lights on.
    const bool light = !s.locked || want == Screen::Pin || want==Screen::Emergency || want==Screen::Fall || want==Screen::Alarm || (want==Screen::Call&&s.m.call.state==CallState::Incoming);
    if (!s.lighting_valid || s.lighting_awake != light) {
        s.lighting_valid=true; s.lighting_awake=light;
        s.be->setLightingAwake(light);
    }
    const Screen was = s.shown;
    if (want != was) {
        w::keyboardClose();
        // Face, PIN pad, menu and call screens are cheap: build them when needed, drop them when left.
        lv_obj_t*& scr = screenObj(want);
        if (!scr) scr = theme::createScreen();
        w::closeModal();
        if (want != Screen::App) hideToast();
        if (was == Screen::App && s.app) s.app->onPause();
        lv_scr_load(scr);
        s.shown = want;
        switch (want) {
            case Screen::Face: s.face_dirty = true; break;
            case Screen::Pin: s.pin_dirty = true; break;
            case Screen::Menu: s.menu_dirty = true; break;
            case Screen::Call: s.call_dirty = true; break;
            case Screen::Warning: s.warn_dirty = true; break;
            case Screen::Emergency: buildSos(); break;
            case Screen::Sleep: buildSleep(); break;
            case Screen::Fall: buildFall(); break;
            case Screen::Alarm: buildAlarm(); break;
            case Screen::App:
                w::newPageGroup();
                if (s.app) s.app->onResume();
                break;
            default: break;
        }
        for (Screen other : {Screen::Face, Screen::Pin, Screen::Menu, Screen::Call, Screen::Warning, Screen::Emergency, Screen::Sleep, Screen::Fall,Screen::Alarm}) {
            lv_obj_t*& o = screenObj(other);
            if (other != want && o) {
                if (other==Screen::Face||other==Screen::Sleep) lv_img_cache_invalidate_src(&s.wallpaper_desc);
                if(other==Screen::Fall)s.fall_seconds=nullptr;
                lv_obj_del(o);
                o = nullptr;
            }
        }
        if (want != Screen::Pin) { if (s.auth_active && s.auth_action!=PasscodeAction::Change) s.auth_discard=true; clearEnrollment(); s.pin_ta = nullptr; }
        if (want != Screen::Call) {
            s.dtmf_pad = false;
            s.dtmf.clear();
        }
        updateBar();
    }
    if (s.shown == Screen::Face && s.face_dirty) buildFace();
    if (s.shown == Screen::Pin && s.pin_dirty) buildPin();
    if (s.shown == Screen::Menu && s.menu_dirty) buildMenu();
    if (s.shown == Screen::Call && s.call_dirty) buildCall();
    if (s.shown == Screen::Warning && s.warn_dirty) buildWarning();
    if(want==Screen::Call)s.sos_open=false;
    w::keyboardSync();
}

void closeApp() {
    if (!s.app) return;
    s.app->onStop();
    s.app = nullptr;
    lv_obj_t* old = s.app_scr;
    s.app_scr = nullptr;
    if (s.shown == Screen::App) s.shown = Screen::None;  // force a switch away from the deleted screen
    present();
    if (old) lv_obj_del(old);
}

void toFace() {
    s.menu_group=0;s.menu_dirty=true;
    s.menu_open = false;
    s.pin_visible = false;
    if (s.app) closeApp();
    present();
}

// ---------------------------------------------------------------- backend changes

bool bannersAllowed() {
    return s.m.settings.banners && !s.locked && (s.shown == Screen::Menu || s.shown == Screen::App);
}

void notifyMessage(const Change& c) {
    Conversation* cv = s.m.conversation(c.conv);
    if (!cv) {s.be->alert(Alert::Lxmf);return;}
    const Message* msg = nullptr;
    for (const auto& mm : cv->messages)
        if (mm.id == c.msg) msg = &mm;
    s.be->alert(cv->kind==Kind::Sms?Alert::Sms:Alert::Lxmf);
    if (cv->unread&&bannersAllowed()) showToast(cv->title,msg?msg->text:TR("New messages"),cv->id);
}

void handle(const Change& c) {
    switch (c.what) {
        case Change::Motion:
            if(s.last_motion_wake!=s.m.motion.wake_event){s.last_motion_wake=s.m.motion.wake_event;if(s.sleeping&&s.m.settings.motion_wake&&s.now_ms-s.sleep_since>=350)wakeSleep();}
            if(s.last_fall_event!=s.m.motion.fall_event){s.last_fall_event=s.m.motion.fall_event;if(s.m.settings.fall_detection&&s.m.motion.fall_ready)showFall();}
            break;
        case Change::Status:
        case Change::Settings:
            updateBar();
            s.menu_dirty = true;
            s.face_dirty = true;
            if (s.m.status.battery_pct >= 0 && s.m.status.battery_pct <= 10 && !s.low_batt_warned &&
                !s.m.status.charging) {
                // Not a distraction: it is about the device staying usable. One banner, once.
                s.low_batt_warned = true;
                s.be->alert(Alert::LowBattery);
                if (!s.locked && s.shown != Screen::Face) showToast(TR(LV_SYMBOL_BATTERY_EMPTY " Battery low"), TR("Charge soon"), 0);
            }
            if (s.m.status.battery_pct > 15) s.low_batt_warned = false;
            if (s.shown == Screen::Call) s.call_dirty = true;
            break;
        case Change::Conversations:
        case Change::Message:
        case Change::Mesh:
            s.menu_dirty = true;
            s.face_dirty = true;  // indicators; the panel only refreshes if a pixel really changed
            break;
        case Change::Call:
            if (s.m.call.state != s.prev_call) {
                if(s.m.call.state==CallState::Incoming){s.sleeping=false;s.pin_visible=false;s.face_dirty=true;s.be->alert(Alert::IncomingCall);requestFullRefresh();}
                else if(s.prev_call==CallState::Incoming)s.be->silenceAlert();
                if (s.prev_call == CallState::Idle) s.last_activity = s.now_ms;
                s.prev_call = s.m.call.state;
            }
            s.call_dirty = true;
            break;
        case Change::Memo:
            break;  // the Messages app redraws its thread (D21)
        case Change::Rrc:
        case Change::RrcLines:
            // D32: while a session is open (it only ever is when the user opened it), new lines in an unmuted room
            // notify like messages: a buzz, plus the banner if banners are on. A line in the room on screen buzzes
            // only when the device is locked. The count stays off the face (it is the lock screen).
            s.menu_dirty = true;
            if (c.incoming) {
                const auto room=c.room.empty()?s.m.rrc.open_room:c.room;
                const auto* r=s.m.rrc.room(room);
                if(!r||!r->muted)s.be->alertRoom(s.m.rrc.hub,room);
                if (c.what == Change::Rrc && bannersAllowed()) showToast(TR(LV_SYMBOL_COPY " Rooms"), TR("New messages"), 0);
            }
            break;
        case Change::Warning:
            // Interrupts like a call: strong alert, full refresh so no ghost of the previous screen remains.
            s.be->alert(Alert::PublicWarning);
            s.warn_dirty = true;
            if (s.hooks.request_full_refresh) s.hooks.request_full_refresh();
            break;
        case Change::CallLog:
            s.menu_dirty = true;
            s.face_dirty = true;
            if (s.m.features.cellular && !s.m.call_log.empty() && s.m.call_log.front().dir == CallDir::Missed &&
                s.m.call_log.front().time != s.last_missed_seen) {
                const auto& e = s.m.call_log.front();
                s.last_missed_seen = e.time;
                s.be->alert(Alert::MissedCall);
                if (bannersAllowed()) showToast(TR(LV_SYMBOL_CALL " Missed call"), e.name.empty() ? e.number : e.name, 0);
            }
            break;
    }
    if (s.app) s.app->onChange(c);
    if (c.what == Change::Message && c.incoming) notifyMessage(c);
    else if(c.what==Change::Message){auto* cv=s.m.conversation(c.conv);if(cv)for(auto& msg:cv->messages)if(msg.id==c.msg&&msg.outgoing&&msg.state==Delivery::Failed){s.be->alert(Alert::DeliveryFailed);break;}}
}

}  // namespace

// ---------------------------------------------------------------- public

void start(Backend& be, lv_indev_t* keypad, const Hooks& hooks, const Options& opt) {
    if (s.running) stop();
    s.be = &be;
    s.hooks = hooks;
    s.opt = opt;
    s.kp = keypad;
    s.running = true;
    w::init();
    w::setKeypad(keypad);
    s.m = Model{};
    be.load(s.m);
    be.loadAlarms();s.alarm_timezone=s.m.settings.timezone_idx;
    displayInverted=s.m.settings.display_inverted;
    const bool localeChanged = i18n::current() != s.m.settings.language;
    i18n::select(s.m.settings.language);
    if (localeChanged) s.pin_dirty = s.call_dirty = s.warn_dirty = true;
    theme::selectFontPack(s.m.settings.font_pack,s.m.settings.font_size);
    for (App* a : apps::createAll()) s.apps.emplace_back(a);

    buildBar();
    s.locked = opt.start_locked;
    if (s.locked && be.passcodeState() != PasscodeState::Enrolled) s.pin_visible = true;
    if (s.locked) s.be->locked();
    s.prev_call = s.m.call.state;
    present();
}

void stop() {
    if (!s.running) return;
    w::keyboardClose();
    w::closeModal();
    s.be->setLightingAwake(false);
    if (s.app) s.app->onStop();
    lv_obj_t* act = lv_scr_act();
    // The active screen is left for the next lv_scr_load_anim(..., auto_del) to delete.
    for (lv_obj_t* scr : {s.face_scr, s.pin_scr, s.menu_scr, s.app_scr, s.call_scr, s.warn_scr,s.sos_scr,s.sleep_scr,s.fall_scr,s.alarm_scr,s.off_scr})
        if (scr && scr != act) lv_obj_del(scr);
    lv_obj_clean(lv_layer_top());
    lv_img_cache_invalidate_src(&s.wallpaper_desc);
    s = State{};
}

bool running() { return s.running; }
bool quietMode(){return s.running && !s.be->alarmBook.ring() && !s.fall_countdown.active && (s.sleeping||(s.m.motion.stationary&&(s.shown==Screen::Face||s.shown==Screen::Menu)));}

void tick(uint32_t now_ms) {
    if (!s.running) return;
    s.now_ms = now_ms;
    if (s.off) {  // only the backend runs: it finishes the shutdown
        s.changes.clear();
        s.be->poll(s.m, now_ms, s.changes);
        return;
    }

    auto pending = std::move(s.deferred);
    s.deferred.clear();
    for (auto& fn : pending) fn();

    s.changes.clear();
    s.be->poll(s.m, now_ms, s.changes);
    s.be->alarmTick(now_ms);
    for (const auto& c : s.changes) handle(c);
    finishAuth();
    if(s.fall_countdown.active){
        if(!s.m.settings.fall_detection){s.fall_countdown.cancel();}
        else if(s.fall_countdown.expired(now_ms)){
            s.fall_countdown.cancel();s.be->sendFallAlert();s.fall_seconds=nullptr;
            s.be->alert(Alert::Fall);present();
        }else{
            unsigned n=s.fall_countdown.remaining(now_ms);
            if(n!=s.fall_remaining){s.fall_remaining=n;if(s.fall_seconds)lv_label_set_text(s.fall_seconds,std::to_string(n).c_str());}
        }
    }

    // Clock: the face, the bar and the call duration change once per minute.
    const int64_t t = s.be->now();
    const int minute = t > 0 ? int((t / 60) % 1440) : -1;
    if (minute != s.last_minute) {
        s.last_minute = minute;
        if(!s.sleeping)updateBar();
        s.face_dirty = true;
        if (s.m.call.state == CallState::Active) s.call_dirty = true;
    }

    if (s.toast && now_ms >= s.toast_until) hideToast();

    if(s.sos_open && now_ms-s.last_activity>=30000){s.sos_open=false;s.pin_visible=false;}
    if (s.shown == Screen::Pin && !s.auth_active && s.be->passcodeState()!=PasscodeState::Missing && now_ms - s.last_activity >= kPinIdleMs) {
        s.pin_visible = false;  // forgotten PIN pad: back to the quiet face
        clearEnrollment();
        s.pin_msg.clear();
    }
    if (s.opt.auto_lock && !s.locked && s.m.settings.auto_lock_s > 0 && s.m.call.state == CallState::Idle &&
        now_ms - s.last_activity >= uint32_t(s.m.settings.auto_lock_s) * 1000u) {
        lock();
    }

    present();
    if (s.app && s.shown == Screen::App) s.app->tick(now_ms);
    w::keyboardSync();
}

bool key(uint32_t k) {
    if (!s.running) return false;
    if (s.off) return true;
    if(s.shown==Screen::Alarm)return true;
    const bool silenced=s.be->silenceAlert();
    userInput();
    if(silenced&&s.m.call.state==CallState::Incoming)return true;
    // Typing streams to the panel: it refreshes as soon as it is free, batching the keys typed meanwhile (D33).
    if (s.hooks.typing) {
        lv_obj_t* f = w::focused();
        const bool text = (k >= 0x20 && k < 0x7F) || k == LV_KEY_BACKSPACE || k == LV_KEY_ENTER;
        if (f && text && lv_obj_check_type(f, &lv_textarea_class)) s.hooks.typing();
    }
    if (w::modalOpen()) {
        if (k == LV_KEY_ESC) {
            w::closeModal();
            return true;
        }
        return false;
    }
    switch (s.shown) {
        case Screen::Alarm:return true;
        case Screen::Sleep: defer(wakeSleep);return true;
        case Screen::Fall:return true;
        case Screen::Emergency: if(k==LV_KEY_ESC)defer(dismissSos);return true;
        case Screen::Warning:
            if (k == LV_KEY_ENTER) defer(acknowledgeWarning);
            return true;
        case Screen::Call: {
            const CallState st = s.m.call.state;
            if (st == CallState::Incoming && k == LV_KEY_ENTER) s.be->answer();
            else if (st == CallState::Active && ((k >= '0' && k <= '9') || k == '*' || k == '#')) {
                s.be->dtmf(char(k));
                s.dtmf += char(k);
                s.dtmf_pad = true;
                s.call_dirty = true;
            }
            return true;
        }
        case Screen::Face:
            if (s.locked) {
                // Any key wakes the PIN pad; a digit is already the first digit of the PIN.
                s.pin_visible = true;
                s.pin_msg.clear();
                present();
                if (s.pin_ta && k >= 32 && k <= 126) lv_textarea_add_char(s.pin_ta, k);
                return true;
            }
            if (menuKey(k,0)) {}
            else if (k == 'l' || k == 'L') lock();
            else if (k == LV_KEY_ENTER || k == ' ') {
                s.menu_open = true;
                present();
            }
            return true;
        case Screen::Pin:
            if (!s.pin_ta) {
                if (k==LV_KEY_ESC && s.auth_active) { s.auth_discard=true; s.pin_visible=false; }
                else if (k==LV_KEY_DOWN && s.m.features.emergency_call) defer(emergencyPrompt);
                return true;
            }
            if (k == LV_KEY_DOWN && s.m.features.emergency_call) { defer(emergencyPrompt); }
            else if (k >= 32 && k <= 126) lv_textarea_add_char(s.pin_ta, k);
            else if (k == LV_KEY_BACKSPACE) lv_textarea_del_char(s.pin_ta);
            else if (k == LV_KEY_ENTER) tryUnlock();
            else if (k == LV_KEY_ESC) { if (s.auth_active) s.auth_discard=true; clearEnrollment(); s.pin_visible = false; }
            return true;
        case Screen::Menu:
            if (menuKey(k,s.menu_group)) return true;
            if (k == 'l' || k == 'L') {
                lock();
                return true;
            }
            if (k == 'y' || k == 'Y') {
                syncRequest();
                return true;
            }
            if (k == LV_KEY_ESC) {
                if(s.menu_group)selectGroup(0);else toFace();
                return true;
            }
            return false;  // Tab / Enter move through the list
        case Screen::App:
            if (s.app && s.app->onKey(k)) return true;
            if (k == LV_KEY_ESC) {
                back();
                return true;
            }
            return false;
        default:
            return false;
    }
}

void touchKey(TouchKey k) {
    if (!s.running || s.off || s.shown==Screen::Alarm) return;
    userInput();
    if(s.shown==Screen::App && s.app && s.app->onTouchKey(unsigned(k)))return;
    const KeyAction act = s.m.settings.touch_keys[uint8_t(k) % 3];
    if (w::modalOpen()) {
        w::closeModal();
        if (act != KeyAction::Home) return;
    }
    // The three roles keep their meaning on every screen; the other actions work where the user is free to move.
    const bool role = act == KeyAction::Back || act == KeyAction::Home || act == KeyAction::Action;
    if (!role) {
        const bool free = !s.locked && (s.shown == Screen::Face || s.shown == Screen::Menu || s.shown == Screen::App);
        if (!free) return;
        switch (act) {
            case KeyAction::ScrollDown: scrollPage(+1); break;
            case KeyAction::ScrollUp: scrollPage(-1); break;
            case KeyAction::Messages: openApp("lxmf"); break;
            case KeyAction::Mesh: openApp("mesh"); break;
            case KeyAction::Sync: syncRequest(); break;
            case KeyAction::Lock: lock(); break;
            case KeyAction::VoiceNote: key(kKeyMic); break;  // starts / sends a voice note in an LXMF thread
            default: break;
        }
        return;
    }
    switch (s.shown) {
        case Screen::Alarm:break;
        case Screen::Sleep:defer(wakeSleep);break;
        case Screen::Fall:break;
        case Screen::Emergency: if(act==KeyAction::Back || act==KeyAction::Home)defer(dismissSos);break;
        case Screen::Warning:
            if (act == KeyAction::Action) defer(acknowledgeWarning);
            break;
        case Screen::Call:
            if (act == KeyAction::Action && s.m.call.state == CallState::Incoming) s.be->answer();
            break;
        case Screen::Face:
            if (act != KeyAction::Back) defer(faceAction);
            break;
        case Screen::Pin:
            if (act == KeyAction::Action) tryUnlock();
            else { if (s.auth_active) s.auth_discard=true; clearEnrollment(); s.pin_visible = false; }
            break;
        case Screen::Menu:
            if (act != KeyAction::Action) defer([]{if(s.menu_group)selectGroup(0);else toFace();});
            break;
        case Screen::App:
            if (act == KeyAction::Back) back();
            else if (act == KeyAction::Home) {
                // Home in an app goes to the app list: switching apps is two presses, the face is three.
                defer([] {
                    s.menu_open = true;
                    closeApp();
                });
            } else if (s.app) {
                s.app->onAction();
            }
            break;
        default:
            break;
    }
}

bool requestPasscodeChange(const std::string& current,const std::string& next) {
    if (s.locked || s.auth_active || !s.be->requestPasscode(PasscodeAction::Change,current,next)) return false;
    s.auth_action=PasscodeAction::Change; s.auth_active=true; s.auth_discard=false;
    toast(TR("Changing passcode"),TR("Please wait..."));
    return true;
}
void activity() { s.last_activity = s.now_ms; }
void userInput() { s.side_sequence.reset();activity(); if(s.running && s.hooks.interaction) s.hooks.interaction(); }
void keyboardTyping() { userInput(); if (s.hooks.typing) s.hooks.typing(); }

model::Model& model() { return s.m; }
Backend& backend() { return *s.be; }
int64_t now() { return s.be ? s.be->now() : 0; }
uint32_t uptimeMs() { return s.now_ms; }

void defer(std::function<void()> fn) { s.deferred.push_back(std::move(fn)); }

void openApp(const char* id) {
    std::string sid = std::string(id)=="messages"?"lxmf":id;
    defer([sid] {
        App* target = findApp(sid.c_str());
        if (!target || !target->available() || s.locked) return;
        if (s.app == target) {
            present();
            return;
        }
        // Feedback from the previous editor must not cover the new app.
        hideToast();
        if (s.app) {
            s.app->onStop();
            s.app = nullptr;
        }
        lv_obj_t* old = s.app_scr;
        s.app_scr = theme::createScreen();
        lv_obj_t* root = content(s.app_scr);
        s.app = target;
        s.menu_group=groupFor(sid);s.menu_dirty=true;
        if (s.shown == Screen::App) s.shown = Screen::None;  // force the screen switch below
        present();
        if (old) lv_obj_del(old);
        w::newPageGroup();
        target->onStart(root);
        std::printf("[ui] app %s\n", target->id());
    });
}

void home() { defer(toFace); }

void back() {
    defer([] {
        if(s.shown==Screen::Menu){if(s.menu_group)selectGroup(0);else toFace();return;}
        if (s.shown != Screen::App || !s.app) return;
        if (!s.app->onBack()) {
            if(std::string(s.app->id())=="mesh"||std::string(s.app->id())=="lxmf"||std::string(s.app->id())=="rrc"){openApp("lora");return;}
            s.menu_open = true;  // leaving an app lands on the app list, one step from the face
            closeApp();
        }
    });
}

void sideButton() {sideButton(s.now_ms);}
void sideButton(uint32_t now) {
    if (!s.running || s.off) return;
    s.be->silenceAlert();
    activity();if(s.hooks.interaction)s.hooks.interaction();
    if(s.sos_open || s.fall_countdown.active || s.m.call.state!=CallState::Idle)return;
    if(s.side_sequence.press(now)){
        defer(showSos);return;
    }
    if(s.shown==Screen::Alarm)return;
    if(s.sleeping){defer(wakeSleep);return;}
    // Normal single-key behavior remains immediate; the fifth press wins.
    if(!s.locked){
        if(s.m.settings.side_action==0)lock();
        else if(s.m.settings.side_action==1)defer([]{s.menu_open=true;if(s.app)closeApp();present();});
        return;
    }
    defer([]{
        if(!s.running||s.off||!s.locked||s.sos_open)return;
        if(s.pin_visible){
            if(s.auth_active && s.auth_action!=PasscodeAction::Change)s.auth_discard=true;
            clearEnrollment();if(s.pin_ta)lv_textarea_set_text(s.pin_ta,"");
            s.pin_msg.clear();s.pin_visible=false;s.face_dirty=true;
            requestFullRefresh();
        }else faceAction();
        present();
    });
}

void lock() {
    defer([] {
        if (s.locked || !s.running) return;
        w::keyboardClose();
        w::closeModal();
        hideToast();
        s.locked = true;
        s.face_dirty = true;  // the padlock
        s.pin_visible = false;
        s.menu_open = false;
        s.pin_msg.clear();
        requestFullRefresh();  // no ghost of the previous screen under the face
        s.be->locked();
        if (s.app) closeApp();
        std::printf("[ui] locked\n");
        present();
    });
}

void openConversation(uint32_t conv) {
    auto* c=s.m.conversation(conv);if(!c)return;
    const char* id=c->kind==Kind::Sms?"sms":"lxmf";
    if (App* a = findApp(id)) {
        a->openItem(conv);
        openApp(id);
    }
}

namespace {
// The scrollable object under `o` with the most to scroll: the page body, a thread, the app list, a modal's list
// (a few pixels of slack in a container must not win over the real list).
lv_coord_t scrollRoom(lv_obj_t* o) { return lv_obj_get_scroll_top(o) + lv_obj_get_scroll_bottom(o); }
lv_obj_t* findScroller(lv_obj_t* o, lv_obj_t* best = nullptr) {
    if (!o || lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN)) return best;
    if (lv_obj_has_flag(o, LV_OBJ_FLAG_SCROLLABLE) && scrollRoom(o) > 0 && (!best || scrollRoom(o) > scrollRoom(best)))
        best = o;
    const uint32_t n = lv_obj_get_child_cnt(o);
    for (uint32_t i = 0; i < n; ++i) best = findScroller(lv_obj_get_child(o, i), best);
    return best;
}
}  // namespace

void scrollPage(int dir) {
    if (!s.running || s.off || dir == 0) return;
    activity();
    // A modal (e.g. a long list of choices) sits on the top layer: page through it instead of the screen below.
    lv_obj_t* sc = findScroller(w::modalOpen() ? lv_layer_top() : lv_scr_act());
    if (!sc) return;
    const lv_coord_t step = lv_obj_get_height(sc) * 4 / 5;  // keep a line of context between pages
    // lv_obj_scroll_by: a negative y moves the content up, i.e. shows what is further down.
    const lv_coord_t room = dir > 0 ? lv_obj_get_scroll_bottom(sc) : lv_obj_get_scroll_top(sc);
    const lv_coord_t d = std::min<lv_coord_t>(step, room);
    if (d > 0) lv_obj_scroll_by(sc, 0, dir > 0 ? -d : d, LV_ANIM_OFF);
}

void openContact(uint32_t contact) {
    if (App* a = findApp("contacts")) {
        a->openItem(contact);
        openApp("contacts");
    }
}

void compose(model::Kind kind, const std::string& address, const std::string& title) {
    const uint32_t id = s.be->openConversation(kind, address, title);
    openConversation(id);
}

void dial(const std::string& number) {
    if (number.empty()) return;
    std::string digits;
    for (char ch : number)
        if (ch != ' ' && ch != '-' && ch != '.' && ch != '(' && ch != ')') digits += ch;
    if (digits == "112") {
        if (s.m.features.emergency_call) emergencyPrompt();
        else showToast(TR("Emergency calling unavailable"), TR("Use a separate working phone."), 0);
        return;
    }
    if (s.locked || !s.m.features.cellular) return;
    if (!s.m.settings.modemOn()) { showToast(TR("Modem disabled"), TR("Enable the mobile modem in Settings > Connectivity."), 0); return; }
    if (s.m.status.modem != ModemState::Idle) {
        showToast(TR(LV_SYMBOL_CALL " Cannot call"), TR("The modem is not registered"), 0);
        return;
    }
    s.be->dial(number);
}

void toast(const std::string& title, const std::string& text) { showToast(title, text, 0); }

void sync() { syncRequest(); }

const char* version() { return s.opt.version ? s.opt.version : ""; }

bool menuAudioAllowed(){return s.running&&!s.locked&&!s.off&&s.shown!=Screen::Alarm&&s.shown!=Screen::Emergency&&s.m.call.state==CallState::Idle&&(!s.app||std::string(s.app->id())!="games");}
void pointerSample(int x,int y,bool down){
    if(s.shown!=Screen::Emergency||!s.sos_open||s.off||!s.power_track){s.power_down=s.power_armed=s.power_reached=false;return;}
    lv_area_t a;lv_obj_get_coords(s.power_track,&a);int w=a.x2-a.x1+1,h=a.y2-a.y1+1;
    x-=a.x1;y-=a.y1;
    if(down&&!s.power_down){s.power_armed=x>=0&&x<=h&&y>=0&&y<h;s.power_reached=false;}
    if(down&&s.power_armed){if(y< -10||y>h+10||x< -6||x>w+12)s.power_armed=false;else s.power_reached=x>=w-h/2-5;}
    if(!down&&s.power_down&&s.power_armed&&s.power_reached){
        defer([]{if(!s.sos_open||s.off||s.m.call.state!=CallState::Idle||s.be->alarmBook.ring())return;s.sos_open=false;s.pin_visible=false;s.side_sequence.reset();showOff();s.be->powerOff();});
    }
    s.power_down=down;if(!down)s.power_armed=s.power_reached=false;
}
void arcadeMode(bool on){if(s.hooks.arcade)s.hooks.arcade(on);}
void requestFullRefresh() {
    if (s.hooks.request_full_refresh) s.hooks.request_full_refresh();
}

namespace {
// What stays on the e-paper after the power is cut: e-paper keeps its image without power, so the device must not
// look as if it were on (or show messages, docs/13 §10).
void showOff() {
    w::keyboardClose();
    s.be->setLightingAwake(false);
    s.lighting_valid=false;
    w::closeModal();
    hideToast();
    if (s.bar) lv_obj_add_flag(s.bar, LV_OBJ_FLAG_HIDDEN);
    s.off_scr = theme::createScreen();
    auto* c=content(s.off_scr,false);
    quietArtwork(c,true);
    lv_scr_load(s.off_scr);
    s.off = true;
    requestFullRefresh();
}
}  // namespace

void powerMenu() {
    w::choose(TR("Power"), {{TR(LV_SYMBOL_REFRESH " Restart"), [] {
                             if(s.be->alarmBook.ring())return;
                             showToast(TR(LV_SYMBOL_REFRESH " Restarting"), TR("Saving and stopping the radio"), 0);
                             s.be->restart();
                         }},
                        {TR(LV_SYMBOL_POWER " Power off"), [] {
                             defer([] {
                                 if(s.be->alarmBook.ring())return;
                                 showOff();
                                 s.be->powerOff();
                             });
                         }}});
}

void powerOffFailed(const std::string& why) {
    if (!s.off) return;
    s.off = false;
    if (s.off_scr) {
        lv_obj_t* o = s.off_scr;
        s.off_scr = nullptr;
        s.shown = Screen::None;  // present() loads a real screen again
        present();
        lv_obj_del(o);
    }
    updateBar();
    showToast(TR(LV_SYMBOL_POWER " Still on"), why, 0);
}

void settingsChanged() {
    hideToast();
    if(displayInverted!=s.m.settings.display_inverted){displayInverted=s.m.settings.display_inverted;requestFullRefresh();lv_obj_invalidate(lv_scr_act());lv_obj_invalidate(lv_layer_top());}
    const bool localeChanged = i18n::current() != s.m.settings.language;
    i18n::select(s.m.settings.language);
    if (localeChanged) s.pin_dirty = s.call_dirty = s.warn_dirty = true;
    theme::selectFontPack(s.m.settings.font_pack,s.m.settings.font_size);
    s.be->saveSettings(s.m.settings);
    if(s.alarm_timezone!=s.m.settings.timezone_idx){s.alarm_timezone=s.m.settings.timezone_idx;s.be->alarmTimezoneChanged();}
    if (s.app) s.app->onChange({Change::Settings});
    updateBar();
    s.menu_dirty = true;
    s.face_dirty = true;
}

}  // namespace bothy::ui::shell
