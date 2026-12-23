#include "BootScreen.h"

#include <initializer_list>

#include "Theme.h"
#include "assets/assets.h"
#include "lvgl.h"

namespace bothy::ui::boot {

namespace {

constexpr lv_coord_t kScreenW = 240;

// Vertical layout (px from top). The art and wordmark sit high so the status block below never overlaps them.
constexpr lv_coord_t kHouseY = 6;       // 192x161 → ends at 167
constexpr lv_coord_t kWordmarkY = 174;  // 168x40 → ends at 214
constexpr lv_coord_t kStagesY = 226;
constexpr lv_coord_t kStatusY = 241;    // Montserrat 14, ~17 px line
constexpr lv_coord_t kWarnY = 260;      // Montserrat 12, ~15 px line
constexpr lv_coord_t kOriginY = 283;    // Montserrat 12: where Bothy comes from (docs/00)
constexpr lv_coord_t kVersionBottomPad = 5;

constexpr lv_coord_t kBox = 10;  // stage square size
constexpr lv_coord_t kGap = 8;

enum class StageState : uint8_t { Pending, Running, Ok, Failed };

struct State {
    lv_obj_t* screen = nullptr;
    lv_obj_t* boxes[kMaxStages] = {};
    lv_obj_t* status = nullptr;
    lv_obj_t* warn = nullptr;
    const char* const* labels = nullptr;
    uint8_t count = 0;
    uint8_t failed = 0;
} s;

// Two diagonals for the "failed" cross. Child coordinates start inside the 1 px border (LVGL 8 content area).
const lv_point_t kCrossA[] = {{0, 0}, {kBox - 3, kBox - 3}};
const lv_point_t kCrossB[] = {{kBox - 3, 0}, {0, kBox - 3}};

// Whoever loads the next screen may delete this one (lv_scr_load_anim auto_del); forget it when that happens.
void onScreenDeleted(lv_event_t*) { s = State{}; }

void styleBox(lv_obj_t* box, StageState st) {
    lv_obj_clean(box);  // drop a previous cross
    lv_obj_set_style_border_color(box, theme::ink(), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    switch (st) {
        case StageState::Pending:
            lv_obj_set_style_border_width(box, 1, 0);
            lv_obj_set_style_bg_color(box, theme::paper(), 0);
            break;
        case StageState::Running:
            lv_obj_set_style_border_width(box, 3, 0);
            lv_obj_set_style_bg_color(box, theme::paper(), 0);
            break;
        case StageState::Ok:
            lv_obj_set_style_border_width(box, 1, 0);
            lv_obj_set_style_bg_color(box, theme::ink(), 0);
            break;
        case StageState::Failed: {
            lv_obj_set_style_border_width(box, 1, 0);
            lv_obj_set_style_bg_color(box, theme::paper(), 0);
            for (const lv_point_t* pts : {kCrossA, kCrossB}) {
                lv_obj_t* line = lv_line_create(box);
                lv_obj_remove_style_all(line);
                lv_line_set_points(line, pts, 2);
                lv_obj_set_style_line_color(line, theme::ink(), 0);
                lv_obj_set_style_line_width(line, 2, 0);
                lv_obj_set_pos(line, 0, 0);
            }
            break;
        }
    }
}

lv_obj_t* makeLabel(lv_obj_t* parent, const lv_font_t* font, lv_coord_t y) {
    lv_obj_t* l = lv_label_create(parent);
    lv_obj_remove_style_all(l);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, theme::ink(), 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_width(l, kScreenW - 16);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_align(l, LV_ALIGN_TOP_MID, 0, y);
    lv_label_set_text(l, "");
    return l;
}

bool valid(uint8_t index) { return s.screen != nullptr && index < s.count; }

}  // namespace

void show(const char* const* labels, uint8_t count, const char* version) {
    if (count > kMaxStages) count = kMaxStages;
    lv_obj_t* old = s.screen;
    if (old) lv_obj_remove_event_cb(old, onScreenDeleted);
    s = State{};
    s.labels = labels;
    s.count = count;

    s.screen = theme::createScreen();
    lv_obj_add_event_cb(s.screen, onScreenDeleted, LV_EVENT_DELETE, nullptr);

    lv_obj_t* house = lv_img_create(s.screen);
    lv_img_set_src(house, &img_bothy_house);
    lv_obj_align(house, LV_ALIGN_TOP_MID, 0, kHouseY);

    lv_obj_t* word = lv_img_create(s.screen);
    lv_img_set_src(word, &img_bothy_wordmark);
    lv_obj_align(word, LV_ALIGN_TOP_MID, 0, kWordmarkY);

    const lv_coord_t rowW = count * kBox + (count > 0 ? (count - 1) * kGap : 0);
    lv_coord_t x = (kScreenW - rowW) / 2;
    for (uint8_t i = 0; i < count; ++i) {
        lv_obj_t* box = lv_obj_create(s.screen);
        lv_obj_remove_style_all(box);
        lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_size(box, kBox, kBox);
        lv_obj_set_pos(box, x, kStagesY);
        styleBox(box, StageState::Pending);
        s.boxes[i] = box;
        x += kBox + kGap;
    }

    s.status = makeLabel(s.screen, theme::kFontBody, kStatusY);
    lv_label_set_text(s.status, "Starting...");
    s.warn = makeLabel(s.screen, theme::kFontSmall, kWarnY);

    lv_label_set_text(makeLabel(s.screen, theme::kFontSmall, kOriginY), "Abruzzo Off-Grid - olografix.org");

    lv_obj_t* ver = lv_label_create(s.screen);
    lv_obj_set_style_text_font(ver, theme::kFontSmall, 0);
    lv_label_set_text(ver, version);
    lv_obj_align(ver, LV_ALIGN_BOTTOM_MID, 0, -kVersionBottomPad);

    lv_scr_load_anim(s.screen, LV_SCR_LOAD_ANIM_NONE, 0, 0, true /* delete whatever was shown before */);
}

void stageBegin(uint8_t index) {
    if (!valid(index)) return;
    styleBox(s.boxes[index], StageState::Running);
    lv_label_set_text_fmt(s.status, "%s...", s.labels[index]);
}

void stageEnd(uint8_t index, StageResult result, const char* detail) {
    if (!valid(index)) return;
    if (result == StageResult::Ok) {
        styleBox(s.boxes[index], StageState::Ok);
        return;
    }
    styleBox(s.boxes[index], StageState::Failed);
    ++s.failed;
    if (detail && *detail) {
        lv_label_set_text_fmt(s.warn, LV_SYMBOL_WARNING " %s: %s", s.labels[index], detail);
    } else {
        lv_label_set_text_fmt(s.warn, LV_SYMBOL_WARNING " %s failed", s.labels[index]);
    }
}

void finish() {
    if (!s.screen) return;
    if (s.failed == 0) {
        lv_label_set_text(s.status, "Ready");
    } else {
        lv_label_set_text_fmt(s.status, "Ready, %u warning%s", unsigned(s.failed), s.failed == 1 ? "" : "s");
    }
}

uint8_t failedCount() { return s.failed; }

}  // namespace bothy::ui::boot
