// Widgets — small building blocks for 1-bit e-paper screens (LVGL only).
//
// Design rules for every screen built with these:
//  - Black ink on white paper, no grey, no animation (cursor blink off, no scroll momentum).
//  - Touch first: rows are at least 34 px high. The keyboard works through LVGL groups (Tab / arrow keys in the
//    simulator) and letter shortcuts handled by the apps.
//  - Rebuilding a page is cheap for the panel: the refresh policy works on the pixels that changed, so a page
//    rebuilt with one new value costs the same partial refresh as editing that label in place.
#pragma once

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "lvgl.h"

namespace bothy::ui::w {

using Fn = std::function<void()>;

constexpr lv_coord_t kScreenW = 240;
constexpr lv_coord_t kScreenH = 320;
constexpr lv_coord_t kBarH = 18;  // status bar on lv_layer_top(), present on every screen after boot

void init();  // create shared styles; call once after theme::init()

// Run `fn` on `code`. The function lives as long as the object.
void on(lv_obj_t* obj, lv_event_code_t code, Fn fn);
inline void onClick(lv_obj_t* obj, Fn fn) { on(obj, LV_EVENT_CLICKED, std::move(fn)); }

// ---- layout
// Column container for an app page: fills its parent, flex column, not scrollable itself.
lv_obj_t* page(lv_obj_t* parent);
// Title row with a back arrow (shell::back) and an optional action on the right ("+", "Sync").
lv_obj_t* header(lv_obj_t* parent, const std::string& title, const char* action = nullptr, Fn on_action = {});
// Add the action button to a header made without one. False if it already has an action.
bool headerAction(lv_obj_t* header, const char* action, Fn on_action);
// Scrollable column that takes the remaining height of a page().
lv_obj_t* scrollBody(lv_obj_t* parent);
// Horizontal row of buttons, full width.
lv_obj_t* buttonRow(lv_obj_t* parent);

// ---- content
lv_obj_t* label(lv_obj_t* parent, const std::string& text, const lv_font_t* font = nullptr, bool wrap = true);
lv_obj_t* section(lv_obj_t* parent, const std::string& text);  // small heading inside a body
// Tappable list row: title (bold line), optional subtitle (second line, dotted), optional right text.
lv_obj_t* row(lv_obj_t* parent, const std::string& title, const std::string& sub, const std::string& right, Fn fn);
// Setting row: "Label            [Value]".
lv_obj_t* valueRow(lv_obj_t* parent, const std::string& label, const std::string& value, Fn fn);
// Bordered button; `primary` = inverted (black) button.
lv_obj_t* button(lv_obj_t* parent, const std::string& text, Fn fn, bool primary = false);
// Inverted tag such as "SMS" or "TG"; created inside `parent` (usually a row).
lv_obj_t* tag(lv_obj_t* parent, const char* text);
// Text area with the cursor blink turned off (a blinking cursor would refresh the panel twice a second).
lv_obj_t* textarea(lv_obj_t* parent, const char* placeholder, bool one_line);

// ---- modal dialogs on lv_layer_top()
void confirm(const std::string& title, const std::string& body, const char* ok, Fn on_ok,
             const char* cancel = "Cancel");
void choose(const std::string& title, const std::vector<std::pair<std::string, Fn>>& options);
bool modalOpen();
void closeModal();

// ---- keyboard focus
void setKeypad(lv_indev_t* kp);
// Start a fresh focus group for a page that is about to be built (deletes the previous page group).
lv_group_t* newPageGroup();
int focusedIndex();       // in the current page group, -1 if none
void focusIndex(int i);   // no-op if out of range
lv_obj_t* focused();

}  // namespace bothy::ui::w
