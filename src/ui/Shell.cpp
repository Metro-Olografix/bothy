#include "Shell.h"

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
enum class Screen : uint8_t { None, Face, Pin, Menu, App, Call, Warning };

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
    lv_obj_t* menu_scr = nullptr;
    lv_obj_t* app_scr = nullptr;
    lv_obj_t* pin_scr = nullptr;
    lv_obj_t* call_scr = nullptr;
    lv_obj_t* warn_scr = nullptr;
    Screen shown = Screen::None;
    bool face_dirty = false, menu_dirty = false, pin_dirty = false, call_dirty = false, warn_dirty = false;

    bool locked = false;
    bool pin_visible = false;
    bool menu_open = false;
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
    int wrong_pins = 0;

    // call screen
    bool dtmf_pad = false;
    std::string dtmf;
    CallState prev_call = CallState::Idle;

    int64_t last_missed_seen = 0;
    bool low_batt_warned = false;

    // A restart or power off that did not finish, waiting to be shown (not over the lock screen).
    struct {
        bool pending = false, off = false, trying = false;
        std::string why;
    } shutdown;
} s;

uint32_t epoch = 0;  // +1 on every start, stop and lock: a button queued before must not run after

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

App* appForKey(uint32_t k) {
    if (k >= 128) return nullptr;
    const char c = char(std::tolower(int(k)));
    for (auto& a : s.apps)
        if (a->shortcut() == c && a->available()) return a.get();
    return nullptr;
}

std::string timeText(const char* fmt) {
    const int64_t t = s.be->now();
    if (t <= 0) return "";
    const std::time_t tt = static_cast<std::time_t>(t);
    std::tm tm{};
    localtime_r(&tt, &tm);
    char buf[40];
    std::strftime(buf, sizeof buf, fmt, &tm);
    return buf;
}
std::string clockText() {
    const std::string t = timeText("%H:%M");
    return t.empty() ? "--:--" : t;
}

// ---------------------------------------------------------------- status bar

void buildBar() {
    s.bar = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s.bar);
    lv_obj_set_size(s.bar, w::kScreenW, w::kBarH);
    lv_obj_set_style_bg_color(s.bar, theme::ink(), 0);
    lv_obj_set_style_bg_opa(s.bar, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(s.bar, theme::paper(), 0);
    lv_obj_set_style_text_font(s.bar, theme::kFontSmall, 0);
    lv_obj_set_style_pad_hor(s.bar, 4, 0);
    lv_obj_set_style_pad_column(s.bar, 4, 0);
    lv_obj_clear_flag(s.bar, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_flex_flow(s.bar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(s.bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    auto lbl = [](lv_obj_t* parent) {
        lv_obj_t* l = lv_label_create(parent);
        lv_obj_remove_style_all(l);
        lv_label_set_text(l, "");
        return l;
    };
    s.bar_time = lbl(s.bar);
    s.bar_right = lbl(s.bar);
    lv_obj_set_flex_grow(s.bar_right, 1);
    lv_obj_set_style_text_align(s.bar_right, LV_TEXT_ALIGN_RIGHT, 0);
    lv_label_set_long_mode(s.bar_right, LV_LABEL_LONG_CLIP);

    // Signal strength: four bars, 3 px wide, bottom aligned.
    s.bar_sig = lv_obj_create(s.bar);
    lv_obj_remove_style_all(s.bar_sig);
    lv_obj_set_size(s.bar_sig, 4 * 3 + 3 * 1, 10);
    lv_obj_clear_flag(s.bar_sig, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    for (int i = 0; i < 4; ++i) {
        lv_obj_t* b = lv_obj_create(s.bar_sig);
        lv_obj_remove_style_all(b);
        lv_obj_set_style_bg_color(b, theme::paper(), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        s.bar_sig_bar[i] = b;
    }
    s.bar_batt = lbl(s.bar);
}

// GNSS in words: "GPS 4 sat" while searching (satellites in use), "GPS 7 fix" with a position. Empty while the
// receiver is off or silent.
std::string gnssText(const Status& st) {
    if (st.gnss_sats < 0) return "";
    return "GPS " + std::to_string(st.gnss_sats) + (st.gnss_fix ? " fix" : " sat");
}

// Calm bar: time, battery and signal always; everything else only when it is unusual or costs battery
// (data link up, GNSS on, a radio missing). Unread messages are counted in the menu, not here.
void updateBar() {
    if (!s.bar) return;
    const bool visible = s.shown == Screen::Menu || s.shown == Screen::App || s.shown == Screen::Call;
    if (!visible) {
        lv_obj_add_flag(s.bar, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    lv_obj_clear_flag(s.bar, LV_OBJ_FLAG_HIDDEN);
    const Status& st = s.m.status;
    lv_label_set_text(s.bar_time, clockText().c_str());

    std::string r;
    if (st.wifi == WifiState::Connected) r += LV_SYMBOL_WIFI " ";  // D29
    if (st.gnss_sats >= 0) r += gnssText(st) + "  ";
    if (!st.lora_ok) r += "no LoRa  ";
    else if (!s.m.loraTransmits()) r += "LoRa RX  ";
    bool show_sig = false;
    switch (st.modem) {
        case ModemState::Off: r += "LTE off"; break;
        case ModemState::Booting: r += "LTE start"; break;
        case ModemState::Registering: r += "LTE search"; break;
        case ModemState::NoSim: r += "no SIM"; break;
        case ModemState::Error: r += "LTE error"; break;
        case ModemState::Idle:
            r += st.rat;
            // D24/D25: the data link costs battery, so it shows while it is up (docs/13 §14).
            if (st.data == DataLink::Up) r += st.hub_up ? " hub" : " data";
            show_sig = st.signal_bars >= 0;
            break;
    }
    lv_label_set_text(s.bar_right, r.c_str());

    if (show_sig) {
        lv_obj_clear_flag(s.bar_sig, LV_OBJ_FLAG_HIDDEN);
        for (int i = 0; i < 4; ++i) {
            const bool on = i < st.signal_bars;
            const lv_coord_t h = on ? 3 + 2 * i : 1;
            lv_obj_set_size(s.bar_sig_bar[i], 3, h);
            lv_obj_set_pos(s.bar_sig_bar[i], i * 4, 10 - h);
        }
    } else {
        lv_obj_add_flag(s.bar_sig, LV_OBJ_FLAG_HIDDEN);
    }

    const int p = st.battery_pct;
    const char* sym = p < 0 ? LV_SYMBOL_BATTERY_EMPTY
                    : p > 80 ? LV_SYMBOL_BATTERY_FULL
                    : p > 60 ? LV_SYMBOL_BATTERY_3
                    : p > 35 ? LV_SYMBOL_BATTERY_2
                    : p > 10 ? LV_SYMBOL_BATTERY_1
                             : LV_SYMBOL_BATTERY_EMPTY;
    if (p < 0) lv_label_set_text_fmt(s.bar_batt, "%s --", sym);
    else lv_label_set_text_fmt(s.bar_batt, "%s%s%d%%", st.charging ? LV_SYMBOL_CHARGE : "", sym, p);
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
        showToast(LV_SYMBOL_REFRESH " Cannot sync", "No propagation node: Settings > Reticulum", 0);
        return;
    }
    if (!s.m.status.lora_ok && !ip) {
        showToast(LV_SYMBOL_REFRESH " Cannot sync", "Neither LoRa nor the hub is available", 0);
        return;
    }
    s.be->syncPropagation();
    showToast(LV_SYMBOL_REFRESH " Syncing",
              !ip ? "Propagation node over LoRa" : wifi ? "Propagation node, LoRa and Wi-Fi" : "Propagation node, LoRa and LTE",
              0);
}

// ---------------------------------------------------------------- face (home screen)

void faceAction() {
    if (s.locked) {
        s.pin_visible = true;
        s.pin_msg.clear();
    } else {
        s.menu_open = true;
    }
}

// Face indicators, ink on paper (no inverted bar: the face stays quiet).
// Top: what the device can reach and how long it lasts — phone network and mesh on the left, battery on the right.
// Data link, Wi-Fi, GNSS and a missing SD card appear only while they are on or wrong.
// Bottom: what is waiting for you — new messages and missed calls, as counts (never text unless chosen).
lv_obj_t* indicatorRow(lv_obj_t* parent) {
    lv_obj_t* row = lv_obj_create(parent);
    lv_obj_remove_style_all(row);
    lv_obj_set_size(row, LV_SIZE_CONTENT, 18);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(row, 8, 0);
    lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    return row;
}

lv_obj_t* indicator(lv_obj_t* row, const std::string& txt) {
    lv_obj_t* l = lv_label_create(row);
    lv_obj_remove_style_all(l);
    lv_obj_set_style_text_font(l, theme::kFontBody, 0);
    lv_label_set_text(l, txt.c_str());
    return l;
}

void buildStatusRow(lv_obj_t* parent) {
    const Model& m = s.m;
    const Status& st = m.status;

    lv_obj_t* left = indicatorRow(parent);
    lv_obj_align(left, LV_ALIGN_TOP_LEFT, 6, 3);
    switch (st.modem) {
        case ModemState::Idle: {
            // Signal bars, bottom aligned, then the network type ("4G").
            lv_obj_t* cell = lv_obj_create(left);
            lv_obj_remove_style_all(cell);
            lv_obj_set_size(cell, LV_SIZE_CONTENT, 14);
            lv_obj_set_flex_flow(cell, LV_FLEX_FLOW_ROW);
            lv_obj_set_flex_align(cell, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
            lv_obj_set_style_pad_column(cell, 1, 0);
            lv_obj_clear_flag(cell, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
            for (int i = 0; i < 4; ++i) {
                lv_obj_t* b = lv_obj_create(cell);
                lv_obj_remove_style_all(b);
                lv_obj_set_size(b, 3, i < st.signal_bars ? 5 + 3 * i : 2);
                lv_obj_set_style_bg_color(b, theme::ink(), 0);
                lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
            }
            lv_obj_t* rat = lv_label_create(cell);
            lv_obj_remove_style_all(rat);
            lv_obj_set_style_text_font(rat, theme::kFontSmall, 0);
            lv_obj_set_style_pad_left(rat, 2, 0);
            lv_label_set_text(rat, st.rat.c_str());
            break;
        }
        case ModemState::Off: indicator(left, "LTE off"); break;
        case ModemState::NoSim: indicator(left, "no SIM"); break;
        case ModemState::Error: indicator(left, "LTE error"); break;
        case ModemState::Booting: indicator(left, "LTE start"); break;
        case ModemState::Registering: indicator(left, "LTE search"); break;
    }
    if (!st.lora_ok) indicator(left, LV_SYMBOL_SHUFFLE " off");
    else indicator(left, m.loraTransmits() ? LV_SYMBOL_SHUFFLE : LV_SYMBOL_SHUFFLE " RX");
    if (st.wifi == WifiState::Connected) indicator(left, LV_SYMBOL_WIFI);
    if (st.gnss_sats >= 0) indicator(left, gnssText(st));
    if (!st.storage_ok) indicator(left, LV_SYMBOL_SD_CARD "!");  // messages are not being saved

    const int p = st.battery_pct;
    const char* sym = p < 0 ? LV_SYMBOL_BATTERY_EMPTY
                    : p > 80 ? LV_SYMBOL_BATTERY_FULL
                    : p > 60 ? LV_SYMBOL_BATTERY_3
                    : p > 35 ? LV_SYMBOL_BATTERY_2
                    : p > 10 ? LV_SYMBOL_BATTERY_1
                             : LV_SYMBOL_BATTERY_EMPTY;
    std::string batt = (p < 0 ? std::string("--") : std::to_string(p) + "%") + " " + sym;
    if (st.charging) batt = LV_SYMBOL_CHARGE + batt;
    lv_obj_t* right = indicatorRow(parent);
    lv_obj_align(right, LV_ALIGN_TOP_RIGHT, -6, 3);
    indicator(right, batt);
}

void buildNotifyRow(lv_obj_t* parent) {
    const Model& m = s.m;
    if (m.settings.lock_preview == LockPreview::Hidden) return;
    const uint32_t unread = m.unreadTotal(), rooms = m.rrc.unreadTotal(), missed = m.missedCalls();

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
    if (!unread && !rooms && !missed) return;
    lv_obj_t* row = indicatorRow(parent);
    lv_obj_set_style_pad_column(row, 16, 0);
    lv_obj_align(row, LV_ALIGN_BOTTOM_MID, 0, -5);
    if (unread) indicator(row, LV_SYMBOL_ENVELOPE " " + std::to_string(unread) + " new");
    if (rooms) indicator(row, LV_SYMBOL_COPY " " + std::to_string(rooms) + " new");  // RRC, the Rooms icon (D48)
    if (missed) indicator(row, LV_SYMBOL_CALL " " + std::to_string(missed) + " missed");
}

void buildFace() {
    lv_obj_clean(s.face_scr);
    w::newPageGroup();
    lv_obj_t* c = content(s.face_scr, false);
    lv_obj_add_flag(c, LV_OBJ_FLAG_CLICKABLE);  // a tap anywhere unlocks or opens the menu
    w::onClick(c, [] { defer(faceAction); });

    buildStatusRow(c);

    lv_obj_t* house = lv_img_create(c);
    lv_img_set_src(house, &img_bothy_house);
    lv_obj_align(house, LV_ALIGN_TOP_MID, 0, 26);

    lv_obj_t* clock = lv_label_create(c);
    lv_obj_remove_style_all(clock);
    lv_obj_set_style_text_font(clock, theme::kFontHuge, 0);
    lv_label_set_text(clock, clockText().c_str());
    lv_obj_align(clock, LV_ALIGN_TOP_MID, 0, 188);

    lv_obj_t* day = lv_label_create(c);
    lv_obj_remove_style_all(day);
    lv_obj_set_style_text_font(day, theme::kFontTitle, 0);
    lv_label_set_text(day, timeText("%A %d %b").c_str());  // "Wednesday 25 Nov": the longest still fits
    lv_obj_align(day, LV_ALIGN_TOP_MID, 0, 244);

    // Locked: a small padlock under the date, so the face says which of its two roles it has (owner, 2026-12-10).
    // Drawn from two objects: LVGL's built-in symbols have no padlock.
    if (s.locked) {
        lv_obj_t* lock_icon = lv_obj_create(c);
        lv_obj_remove_style_all(lock_icon);
        lv_obj_set_size(lock_icon, 12, 13);
        lv_obj_clear_flag(lock_icon, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(lock_icon, LV_ALIGN_TOP_MID, 0, 269);
        lv_obj_t* shackle = lv_obj_create(lock_icon);
        lv_obj_remove_style_all(shackle);
        lv_obj_set_size(shackle, 8, 10);
        lv_obj_set_style_radius(shackle, 4, 0);
        lv_obj_set_style_border_width(shackle, 2, 0);
        lv_obj_set_style_border_color(shackle, theme::ink(), 0);
        lv_obj_clear_flag(shackle, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(shackle, LV_ALIGN_TOP_MID, 0, 0);
        lv_obj_t* body = lv_obj_create(lock_icon);
        lv_obj_remove_style_all(body);
        lv_obj_set_size(body, 12, 8);
        lv_obj_set_style_radius(body, 1, 0);
        lv_obj_set_style_bg_color(body, theme::ink(), 0);
        lv_obj_set_style_bg_opa(body, LV_OPA_COVER, 0);
        lv_obj_clear_flag(body, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_align(body, LV_ALIGN_BOTTOM_MID, 0, 0);
    }

    buildNotifyRow(c);
    s.face_dirty = false;
}

// ---------------------------------------------------------------- PIN pad

void tryUnlock() {
    if (!s.pin_ta) return;
    const std::string pin = lv_textarea_get_text(s.pin_ta);
    if (pin.empty()) return;
    if (s.be->unlock(pin)) {
        s.locked = false;
        s.pin_visible = false;
        s.wrong_pins = 0;
        s.pin_msg.clear();
        s.last_activity = s.now_ms;
        if (!s.app) s.menu_open = true;  // you unlock to do something: go straight to the apps
        std::printf("[ui] unlocked\n");
    } else {
        ++s.wrong_pins;
        s.pin_msg = "Wrong PIN (" + std::to_string(s.wrong_pins) + ")";
        lv_textarea_set_text(s.pin_ta, "");
        s.pin_dirty = true;
    }
}

void buildPin() {
    std::string typed = s.pin_ta ? lv_textarea_get_text(s.pin_ta) : "";
    lv_obj_clean(s.pin_scr);
    w::newPageGroup();
    lv_obj_t* c = content(s.pin_scr, false);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(c, 6, 0);

    lv_obj_t* t = w::label(c, clockText(), theme::kFontTitle, false);
    lv_obj_set_style_text_align(t, LV_TEXT_ALIGN_CENTER, 0);

    s.pin_ta = w::textarea(c, "PIN", true);
    lv_obj_set_width(s.pin_ta, 140);
    lv_textarea_set_password_mode(s.pin_ta, true);
    lv_textarea_set_accepted_chars(s.pin_ta, "0123456789");
    lv_textarea_set_max_length(s.pin_ta, 12);
    lv_obj_set_style_text_align(s.pin_ta, LV_TEXT_ALIGN_CENTER, 0);
    lv_textarea_set_text(s.pin_ta, typed.c_str());
    lv_obj_t* msg = w::label(c, s.pin_msg.empty() ? " " : s.pin_msg, theme::kFontSmall, false);
    lv_obj_set_style_text_align(msg, LV_TEXT_ALIGN_CENTER, 0);

    static const char* kPad[] = {"1", "2", "3", "\n", "4", "5", "6", "\n", "7", "8", "9", "\n",
                                 LV_SYMBOL_BACKSPACE, "0", LV_SYMBOL_OK, ""};
    lv_obj_t* pad = lv_btnmatrix_create(c);
    lv_btnmatrix_set_map(pad, kPad);
    lv_obj_set_size(pad, 200, 160);
    lv_obj_set_style_pad_all(pad, 2, 0);
    lv_obj_set_style_pad_gap(pad, 4, 0);
    lv_obj_set_style_text_font(pad, theme::kFontTitle, 0);
    lv_group_remove_obj(pad);  // typed digits always go to the PIN field (see key())
    w::on(pad, LV_EVENT_VALUE_CHANGED, [pad] {
        const char* txt = lv_btnmatrix_get_btn_text(pad, lv_btnmatrix_get_selected_btn(pad));
        if (!txt || !s.pin_ta) return;
        s.last_activity = s.now_ms;
        if (std::string(txt) == LV_SYMBOL_BACKSPACE) lv_textarea_del_char(s.pin_ta);
        else if (std::string(txt) == LV_SYMBOL_OK) defer(tryUnlock);
        else lv_textarea_add_text(s.pin_ta, txt);
    });
    lv_group_focus_obj(s.pin_ta);
    s.pin_dirty = false;
}

// ---------------------------------------------------------------- menu

// A row of the app list with the key that does the same (here and on the face).
void shortcutRow(lv_obj_t* body, const std::string& title, const std::string& right, char key, w::Fn fn) {
    lv_obj_t* r = w::row(body, title, "", right, std::move(fn));
    lv_obj_t* k = lv_label_create(lv_obj_get_child(r, 0));
    lv_obj_remove_style_all(k);
    lv_obj_set_style_text_font(k, theme::kFontSmall, 0);
    lv_obj_set_style_border_width(k, 1, 0);
    lv_obj_set_style_border_color(k, theme::ink(), 0);
    lv_obj_set_style_radius(k, 3, 0);
    lv_obj_set_style_text_align(k, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(k, 18);
    lv_label_set_text_fmt(k, "%c", std::toupper(uint8_t(key)));
}

void buildMenu() {
    lv_obj_clean(s.menu_scr);
    const int focus = w::focusedIndex();
    w::newPageGroup();
    lv_obj_t* pg = w::page(content(s.menu_scr));
    lv_obj_t* body = w::scrollBody(pg);
    const Model& m = s.m;
    for (auto& a : s.apps) {
        App* app = a.get();
        if (!app->available()) continue;
        std::string right;
        if (std::string(app->id()) == "messages" && m.unreadTotal()) right = std::to_string(m.unreadTotal()) + " new";
        if (std::string(app->id()) == "phone" && m.missedCalls()) right = std::to_string(m.missedCalls()) + " missed";
        if (std::string(app->id()) == "rrc" && m.rrc.unreadTotal()) right = std::to_string(m.rrc.unreadTotal()) + " new";
        shortcutRow(body, std::string(app->icon()) + "   " + app->name(), right, app->shortcut(),
                    [app] { openApp(app->id()); });
    }
    shortcutRow(body, LV_SYMBOL_EYE_CLOSE "   Lock", "", 'l', [] { lock(); });
    w::row(body, LV_SYMBOL_POWER "   Power", "restart, power off", "", [] { powerMenu(); });
    if (!m.status.storage_ok) w::label(body, "No SD card: messages are not saved.", theme::kFontSmall);
    w::focusIndex(focus);
    s.menu_dirty = false;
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
        case CallState::Incoming: state = "Incoming call"; break;
        case CallState::Dialing: state = "Calling..."; break;
        case CallState::Alerting: state = "Ringing..."; break;
        case CallState::Active: {
            // Minutes only: a seconds counter would refresh the panel every second.
            const int64_t now = s.be->now();
            const int mins = (call.started > 0 && now > call.started) ? int((now - call.started) / 60) : 0;
            state = "On call · " + std::to_string(mins) + " min";
            break;
        }
        case CallState::Idle: break;
    }
    center(c, state, theme::kFontBody);
    center(c, " ", theme::kFontSmall);
    center(c, call.name.empty() ? call.number : call.name, theme::kFontTitle);
    if (!call.name.empty()) center(c, call.number, theme::kFontBody);

    std::string audio = LV_SYMBOL_VOLUME_MAX " Speakerphone · vol " + std::to_string(call.volume);
    if (call.muted) audio += " · muted";
    center(c, audio, theme::kFontSmall);

    if (call.state == CallState::Incoming) {
        center(c, " ", theme::kFontBody);
        lv_obj_t* r = w::buttonRow(c);
        lv_obj_t* no = w::button(r, LV_SYMBOL_CLOSE " Decline", [] { s.be->hangUp(); });
        lv_obj_t* yes = w::button(r, LV_SYMBOL_CALL " Answer", [] { s.be->answer(); }, true);
        lv_obj_set_width(no, 104);
        lv_obj_set_width(yes, 104);
        lv_group_focus_obj(yes);
    } else {
        lv_obj_t* r = w::buttonRow(c);
        w::button(r, call.muted ? "Unmute" : "Mute", [] { s.be->setMute(!s.m.call.muted); });
        w::button(r, "Vol -", [] {
            if (s.m.call.volume > 0) s.be->setVolume(uint8_t(s.m.call.volume - 1));
        });
        w::button(r, "Vol +", [] {
            if (s.m.call.volume < 5) s.be->setVolume(uint8_t(s.m.call.volume + 1));
        });
        if (call.state == CallState::Active) {
            w::button(r, s.dtmf_pad ? "Hide keys" : "Keys", [] {
                s.dtmf_pad = !s.dtmf_pad;
                s.call_dirty = true;
            });
        }
        if (s.dtmf_pad && call.state == CallState::Active) {
            center(c, s.dtmf.empty() ? "Tones: -" : "Tones: " + s.dtmf, theme::kFontSmall);
            static const char* kPad[] = {"1", "2", "3", "4", "5", "6", "\n", "7", "8", "9", "*", "0", "#", ""};
            lv_obj_t* pad = lv_btnmatrix_create(c);
            lv_btnmatrix_set_map(pad, kPad);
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
        lv_obj_t* end = w::button(c, LV_SYMBOL_CLOSE " Hang up", [] { s.be->hangUp(); }, true);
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
    w::label(c, LV_SYMBOL_WARNING " Public warning", theme::kFontTitle, true);
    char meta[64];
    std::snprintf(meta, sizeof meta, "Cell broadcast, id %u", unsigned(pw->message_id));
    std::string when = pw->time ? text::shortTime(pw->time, s.be->now()) + " - " + meta : std::string(meta);
    w::label(c, when, theme::kFontSmall, true);
    lv_obj_t* body = w::scrollBody(c);
    lv_obj_set_flex_grow(body, 1);
    w::label(body, pw->text, theme::kFontBody, true);
    lv_obj_t* ok = w::button(c, LV_SYMBOL_OK " Read", [] { defer(acknowledgeWarning); }, true);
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
        default: return none;
    }
}

void present() {
    if (!s.running) return;
    Screen want = s.m.call.state != CallState::Idle ? Screen::Call
                : pendingWarning()                  ? Screen::Warning
                : s.locked                          ? (s.pin_visible ? Screen::Pin : Screen::Face)
                : s.app                             ? Screen::App
                : s.menu_open                       ? Screen::Menu
                                                    : Screen::Face;
    const Screen was = s.shown;
    if (want != was) {
        if (was == Screen::App && (want == Screen::Call || want == Screen::Warning)) interruptInput();
        screenChanged();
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
            case Screen::App:
                w::newPageGroup();
                if (s.app) s.app->onResume();
                break;
            default: break;
        }
        for (Screen other : {Screen::Face, Screen::Pin, Screen::Menu, Screen::Call, Screen::Warning}) {
            lv_obj_t*& o = screenObj(other);
            if (other != want && o) {
                lv_obj_del(o);
                o = nullptr;
            }
        }
        if (want != Screen::Pin) s.pin_ta = nullptr;
        if (want != Screen::Call) {
            s.dtmf_pad = false;
            s.dtmf.clear();
        }
        updateBar();
    }
    // A finger is down: rebuilding now would delete what it presses (see PagedApp::tick).
    if (want == was && w::pointerDown()) return;
    if (s.shown == Screen::Face && s.face_dirty) buildFace();
    if (s.shown == Screen::Pin && s.pin_dirty) buildPin();
    if (s.shown == Screen::Menu && s.menu_dirty) buildMenu();
    if (s.shown == Screen::Call && s.call_dirty) buildCall();
    if (s.shown == Screen::Warning && s.warn_dirty) buildWarning();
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
    if (!cv || cv->unread == 0) return;  // the open thread showed it, and marked it read
    const Message* msg = nullptr;
    for (const auto& mm : cv->messages)
        if (mm.id == c.msg) msg = &mm;
    s.be->alert(Alert::Message);  // a buzz is the whole notification unless banners are on
    if (msg && bannersAllowed()) showToast(cv->title, msg->text, cv->id);
}

void handle(const Change& c) {
    switch (c.what) {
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
                if (!s.locked && s.shown != Screen::Face) showToast(LV_SYMBOL_BATTERY_EMPTY " Battery low", "Charge soon", 0);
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
                if (s.prev_call == CallState::Idle) s.last_activity = s.now_ms;
                s.prev_call = s.m.call.state;
            }
            s.call_dirty = true;
            break;
        case Change::Memo:  // the Messages app redraws its thread (D21)
        case Change::Events:
        case Change::Range:  // the Tools app (D45)
            break;
        case Change::Rrc:
        case Change::RrcLines:
            // D32: while a session is open (it only ever is when the user opened it), new lines in an unmuted room
            // notify like messages: a buzz, plus the banner if banners are on. A line in the room on screen buzzes
            // only when the device is locked, or as Change::Rrc when the reader is at older lines. Unread lines are
            // counted on the face like messages (D48).
            s.menu_dirty = true;
            s.face_dirty = true;
            if (c.incoming && (c.what == Change::Rrc || s.locked)) {
                s.be->alert(Alert::Message);
                if (c.what == Change::Rrc && bannersAllowed()) showToast(LV_SYMBOL_COPY " Rooms", "New messages", 0);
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
                if (bannersAllowed()) showToast(LV_SYMBOL_CALL " Missed call", e.name.empty() ? e.number : e.name, 0);
            }
            break;
    }
    if (s.app) s.app->onChange(c);
    if (c.what == Change::Message && c.incoming) notifyMessage(c);
}

}  // namespace

namespace {
void showShutdownFailure();
}

// ---------------------------------------------------------------- public

void start(Backend& be, lv_indev_t* keypad, const Hooks& hooks, const Options& opt) {
    if (s.running) stop();
    ++epoch;
    s.be = &be;
    s.hooks = hooks;
    s.opt = opt;
    s.kp = keypad;
    s.running = true;
    w::init();
    w::setKeypad(keypad);
    s.m = Model{};
    be.load(s.m);
    for (App* a : apps::createAll()) s.apps.emplace_back(a);

    buildBar();
    s.locked = opt.start_locked;
    if (s.locked) s.be->locked();
    s.prev_call = s.m.call.state;
    present();
}

void stop() {
    if (!s.running) return;
    ++epoch;
    w::closeModal();
    if (s.app) s.app->onStop();
    lv_obj_t* act = lv_scr_act();
    // The active screen is left for the next lv_scr_load_anim(..., auto_del) to delete.
    for (lv_obj_t* scr : {s.face_scr, s.pin_scr, s.menu_scr, s.app_scr, s.call_scr})
        if (scr && scr != act) lv_obj_del(scr);
    lv_obj_clean(lv_layer_top());
    s = State{};
}

bool running() { return s.running; }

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
    for (const auto& c : s.changes) handle(c);

    // Clock: the face, the bar and the call duration change once per minute.
    const int64_t t = s.be->now();
    const int minute = t > 0 ? int((t / 60) % 1440) : -1;
    if (minute != s.last_minute) {
        s.last_minute = minute;
        updateBar();
        s.face_dirty = true;
        if (s.m.call.state == CallState::Active) s.call_dirty = true;
    }

    if (s.toast && now_ms >= s.toast_until) hideToast();

    if (s.shown == Screen::Pin && now_ms - s.last_activity >= kPinIdleMs) {
        s.pin_visible = false;  // forgotten PIN pad: back to the quiet face
        s.pin_msg.clear();
    }
    if (s.opt.auto_lock && !s.locked && s.m.settings.auto_lock_s > 0 && s.m.call.state == CallState::Idle &&
        now_ms - s.last_activity >= uint32_t(s.m.settings.auto_lock_s) * 1000u) {
        lock();
    }

    present();
    if (s.shutdown.pending && !s.locked && s.shown != Screen::Call && s.shown != Screen::Warning) showShutdownFailure();
    if (s.app && s.shown == Screen::App) s.app->tick(now_ms);
}

bool key(uint32_t k) {
    if (!s.running) return false;
    if (s.off) return true;
    activity();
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
                if (s.pin_ta && k >= '0' && k <= '9') lv_textarea_add_char(s.pin_ta, k);
                return true;
            }
            if (App* a = appForKey(k)) openApp(a->id());  // letters jump straight into an app
            else if (k == 'l' || k == 'L') lock();
            else if (k == LV_KEY_ENTER || k == ' ') {
                s.menu_open = true;
                present();
            }
            return true;
        case Screen::Pin:
            if (!s.pin_ta) return true;
            if (k >= '0' && k <= '9') lv_textarea_add_char(s.pin_ta, k);
            else if (k == LV_KEY_BACKSPACE) lv_textarea_del_char(s.pin_ta);
            else if (k == LV_KEY_ENTER) tryUnlock();
            else if (k == LV_KEY_ESC) s.pin_visible = false;
            return true;
        case Screen::Menu:
            if (App* a = appForKey(k)) {
                openApp(a->id());
                return true;
            }
            if (k == 'l' || k == 'L') {
                lock();
                return true;
            }
            if (k == 'y' || k == 'Y') {
                syncRequest();
                return true;
            }
            if (k == LV_KEY_ESC) {
                toFace();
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
    if (!s.running || s.off) return;
    activity();
    const KeyAction act = s.m.settings.touch_keys[uint8_t(k) % 3];
    // A dialog is the visible page: the action key presses its primary button, a page key pages through a long list,
    // anything else closes it.
    if (w::modalOpen()) {
        if (act == KeyAction::Action) return w::acceptModal();
        if (act == KeyAction::ScrollDown || act == KeyAction::ScrollUp) return scrollPage(act == KeyAction::ScrollDown ? 1 : -1);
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
            case KeyAction::Messages: openApp("messages"); break;
            case KeyAction::Mesh: openApp("mesh"); break;
            case KeyAction::Sync: syncRequest(); break;
            case KeyAction::Lock: lock(); break;
            case KeyAction::VoiceNote: key(kKeyMic); break;  // starts / sends a voice note in an LXMF thread
            default: break;
        }
        return;
    }
    switch (s.shown) {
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
            else s.pin_visible = false;
            break;
        case Screen::Menu:
            if (act != KeyAction::Action) defer(toFace);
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

void activity() { s.last_activity = s.now_ms; }

model::Model& model() { return s.m; }
Backend& backend() { return *s.be; }
int64_t now() { return s.be ? s.be->now() : 0; }
uint32_t uptimeMs() { return s.now_ms; }

void defer(std::function<void()> fn) { s.deferred.push_back(std::move(fn)); }

bool appVisible() { return s.running && !s.locked && s.shown == Screen::App; }

void afterInput(std::function<void()> fn) {
    if (!s.hooks.after_input) return fn();
    s.hooks.after_input([e = epoch, fn = std::move(fn)] {
        if (e == epoch && s.running && !s.off && !s.locked) fn();
    });
}

void interruptInput() {
    if (s.running && s.hooks.interrupt_input) s.hooks.interrupt_input(w::typeKey);
}

void screenChanged() {
    if (s.hooks.screen_changed) s.hooks.screen_changed();
}

void openApp(const char* id) {
    std::string sid = id;
    defer([sid] {
        App* target = findApp(sid.c_str());
        if (!target || !target->available() || s.locked) return;
        if (s.app == target) {
            present();
            return;
        }
        if (s.app) {
            s.app->onStop();
            s.app = nullptr;
        }
        lv_obj_t* old = s.app_scr;
        s.app_scr = theme::createScreen();
        lv_obj_t* root = content(s.app_scr);
        s.app = target;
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
        if (s.shown != Screen::App || !s.app) return;
        if (!s.app->onBack()) {
            s.menu_open = true;  // leaving an app lands on the app list, one step from the face
            closeApp();
        }
    });
}

void lock() {
    if (!s.locked) interruptInput();  // what was typed stays in the draft
    defer([] {
        if (s.locked || !s.running) return;
        ++epoch;
        w::closeModal();
        hideToast();
        s.locked = true;
        s.face_dirty = true;  // the padlock
        s.pin_visible = false;
        s.menu_open = false;
        s.pin_msg.clear();
        requestFullRefresh();  // no ghost of the previous screen under the face
        s.be->locked();
        std::printf("[ui] locked\n");
        present();
    });
}

void openConversation(uint32_t conv) {
    if (App* a = findApp("messages")) {
        a->openItem(conv);
        openApp("messages");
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
    const bool app = !w::modalOpen() && s.app && s.shown == Screen::App;
    if (!sc) {
        if (app) s.app->onScrollEdge(dir);
        return;
    }
    const lv_coord_t step = lv_obj_get_height(sc) * 4 / 5;  // keep a line of context between pages
    // lv_obj_scroll_by: a negative y moves the content up, i.e. shows what is further down.
    const lv_coord_t room = dir > 0 ? lv_obj_get_scroll_bottom(sc) : lv_obj_get_scroll_top(sc);
    const lv_coord_t d = std::min<lv_coord_t>(step, room);
    if (d > 0) {
        lv_obj_scroll_by(sc, 0, dir > 0 ? -d : d, LV_ANIM_OFF);
        screenChanged();  // other rows are under the finger now
    } else if (app) s.app->onScrollEdge(dir);
}

void openContact(uint32_t contact) {
    if (App* a = findApp("contacts")) {
        a->openItem(contact);
        openApp("contacts");
    }
}

void openSettings(SettingsPage page) {
    if (App* a = findApp("settings")) {
        a->openItem(uint32_t(page));
        openApp("settings");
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
        if (ch != ' ') digits += ch;
    // D24: 112 is the only cellular call while cellular is off, and D39 switches it off too for now.
    const bool emergency = digits == "112" && s.m.features.emergency_call;
    if (!s.m.features.cellular && !emergency) {
        showToast(LV_SYMBOL_CALL " Calls go over Reticulum",
                  s.m.features.emergency_call ? "Cellular calls are off. 112 still works."
                                              : "Cellular calls are off, 112 included.",
                  0);
        return;
    }
    if (emergency) {
        const ModemState st = s.m.status.modem;
        // In Error the core decides: with a locked or failed SIM the modem still places the call; if it cannot, the
        // backend reports the refusal.
        if (st == ModemState::Off || st == ModemState::Booting) {
            showToast(LV_SYMBOL_CALL " Cannot call 112", "The modem is not running", 0);
            return;
        }
        s.be->dial(digits);
        return;
    }
    if (s.m.status.modem != ModemState::Idle) {
        showToast(LV_SYMBOL_CALL " Cannot call", "The modem is not registered", 0);
        return;
    }
    s.be->dial(number);
}

// Not over the lock screen: it shows nothing that was not chosen for it (Settings > Privacy > Home screen).
void toast(const std::string& title, const std::string& text) {
    if (s.running && !s.off && !s.locked) showToast(title, text, 0);
}

void sync() { syncRequest(); }

const char* version() { return s.opt.version ? s.opt.version : ""; }

void requestFullRefresh() {
    if (s.hooks.request_full_refresh) s.hooks.request_full_refresh();
}

namespace {
// What stays on the e-paper after the power is cut: e-paper keeps its image without power, so the device must not
// look as if it were on (or show messages, docs/13 §10).
void showOff() {
    w::closeModal();
    hideToast();
    if (s.bar) lv_obj_add_flag(s.bar, LV_OBJ_FLAG_HIDDEN);
    s.off_scr = theme::createScreen();
    lv_obj_t* c = lv_obj_create(s.off_scr);
    lv_obj_remove_style_all(c);
    lv_obj_set_size(c, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(c, 10, 0);
    lv_obj_t* img = lv_img_create(c);
    lv_img_set_src(img, &img_bothy_house);
    w::label(c, "Bothy is off", theme::kFontTitle, false);
    w::label(c, "Press the power button to turn it on.", theme::kFontSmall, false);
    lv_scr_load(s.off_scr);
    s.off = true;
    requestFullRefresh();
}
}  // namespace

void powerMenu() {
    w::choose("Power", {{LV_SYMBOL_REFRESH " Restart", [] {
                             showToast(LV_SYMBOL_REFRESH " Restarting", "Saving and stopping the radio", 0);
                             s.be->restart(false);
                         }},
                        {LV_SYMBOL_POWER " Power off", [] {
                             defer([] {
                                 showOff();
                                 s.be->powerOff(false);
                             });
                         }}});
}

namespace {
void leaveOffPicture() {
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
}

// Losing unsaved data must be a choice: the dialog's main button is the safe one.
void showShutdownFailure() {
    s.shutdown.pending = false;
    const bool off = s.shutdown.off;
    std::string body = s.shutdown.why;
    body += s.shutdown.trying ? " Bothy goes on by itself when that is done."
                              : " Reticulum may stay stopped until a restart.";
    body += std::string(" Forcing it now can lose messages or settings that are not saved yet.");
    w::confirmRisky(off ? "Not switched off" : "Not restarted", body, s.shutdown.trying ? "Wait" : "Stay on",
                    off ? "Force off" : "Force restart", [off] {
                        defer([off] {
                            if (off) showOff();
                            else showToast(LV_SYMBOL_REFRESH " Restarting", "Without waiting for the writes", 0);
                            if (off) s.be->powerOff(true);
                            else s.be->restart(true);
                        });
                    });
}
}  // namespace

void powerOffFailed(const std::string& why) {
    if (!s.off) return;
    leaveOffPicture();
    showToast(LV_SYMBOL_POWER " Still on", why, 0);
}

void shutdownFailed(bool power_off, const std::string& why, bool still_trying) {
    if (!s.running) return;
    leaveOffPicture();
    hideToast();
    s.last_activity = s.now_ms;
    s.shutdown = {true, power_off, still_trying, why};  // tick() shows it
}

void shutdownReady(bool power_off) {
    if (!s.running) return;
    s.shutdown.pending = false;
    w::closeModal();
    if (power_off && !s.off) showOff();
}

void settingsChanged() {
    s.be->saveSettings(s.m.settings);
    if (s.app) s.app->onChange(Change{Change::Settings});  // the page shows the new value (at its next tick)
    updateBar();
    s.menu_dirty = true;
    s.face_dirty = true;
}

}  // namespace bothy::ui::shell
