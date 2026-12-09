#include "Widgets.h"

#include "Shell.h"
#include "Text.h"
#include "Theme.h"

namespace bothy::ui::w {

namespace {

lv_style_t st_plain, st_row, st_pressed, st_focus, st_btn, st_btn_primary, st_tag, st_header;
bool styles_ready = false;

lv_indev_t* s_keypad = nullptr;
lv_group_t* s_page_group = nullptr;

struct Modal {
    lv_obj_t* shade = nullptr;
    lv_group_t* group = nullptr;
} s_modal;

void trampoline(lv_event_t* e) {
    // Copy first: the handler may delete the object, and with it the stored function.
    Fn fn = *static_cast<Fn*>(lv_event_get_user_data(e));
    if (fn) fn();
}
void freeFn(lv_event_t* e) { delete static_cast<Fn*>(lv_event_get_user_data(e)); }

// Run `fn` after the current LVGL event has finished (safe place to delete the object that sent it).
void later(Fn fn) {
    lv_async_call(
        [](void* p) {
            auto* f = static_cast<Fn*>(p);
            (*f)();
            delete f;
        },
        new Fn(std::move(fn)));
}

void plain(lv_obj_t* o) {
    lv_obj_remove_style_all(o);
    lv_obj_add_style(o, &st_plain, 0);
}

lv_obj_t* rawLabel(lv_obj_t* parent, const std::string& text, const lv_font_t* font) {
    lv_obj_t* l = lv_label_create(parent);
    lv_obj_remove_style_all(l);
    if (font) lv_obj_set_style_text_font(l, font, 0);
    lv_label_set_text(l, text::foldForFont(text).c_str());
    return l;
}

void styleClickable(lv_obj_t* o, lv_style_t* base) {
    lv_obj_remove_style_all(o);
    lv_obj_add_style(o, base, 0);
    lv_obj_add_style(o, &st_pressed, LV_STATE_PRESSED);
    lv_obj_add_style(o, &st_focus, LV_STATE_FOCUS_KEY);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLL_ELASTIC | LV_OBJ_FLAG_SCROLL_MOMENTUM);
}

}  // namespace

void init() {
    if (styles_ready) return;
    styles_ready = true;

    lv_style_init(&st_plain);
    lv_style_set_bg_opa(&st_plain, LV_OPA_TRANSP);
    lv_style_set_border_width(&st_plain, 0);
    lv_style_set_pad_all(&st_plain, 0);
    lv_style_set_radius(&st_plain, 0);

    lv_style_init(&st_row);
    lv_style_set_bg_color(&st_row, theme::paper());
    lv_style_set_bg_opa(&st_row, LV_OPA_COVER);
    lv_style_set_text_color(&st_row, theme::ink());
    lv_style_set_border_color(&st_row, theme::ink());
    lv_style_set_border_width(&st_row, 1);
    lv_style_set_border_side(&st_row, LV_BORDER_SIDE_BOTTOM);
    lv_style_set_pad_hor(&st_row, 6);
    lv_style_set_pad_ver(&st_row, 5);
    lv_style_set_pad_row(&st_row, 1);
    lv_style_set_width(&st_row, LV_PCT(100));
    lv_style_set_min_height(&st_row, 34);

    lv_style_init(&st_pressed);
    lv_style_set_bg_color(&st_pressed, theme::ink());
    lv_style_set_bg_opa(&st_pressed, LV_OPA_COVER);
    lv_style_set_text_color(&st_pressed, theme::paper());

    lv_style_init(&st_focus);
    lv_style_set_border_width(&st_focus, 3);
    lv_style_set_border_side(&st_focus, LV_BORDER_SIDE_LEFT);
    lv_style_set_border_color(&st_focus, theme::ink());

    lv_style_init(&st_btn);
    lv_style_set_bg_color(&st_btn, theme::paper());
    lv_style_set_bg_opa(&st_btn, LV_OPA_COVER);
    lv_style_set_text_color(&st_btn, theme::ink());
    lv_style_set_border_color(&st_btn, theme::ink());
    lv_style_set_border_width(&st_btn, 1);
    lv_style_set_radius(&st_btn, 4);
    lv_style_set_pad_hor(&st_btn, 8);
    lv_style_set_pad_ver(&st_btn, 7);
    lv_style_set_text_align(&st_btn, LV_TEXT_ALIGN_CENTER);

    lv_style_init(&st_btn_primary);
    lv_style_set_bg_color(&st_btn_primary, theme::ink());
    lv_style_set_text_color(&st_btn_primary, theme::paper());

    lv_style_init(&st_tag);
    lv_style_set_bg_color(&st_tag, theme::ink());
    lv_style_set_bg_opa(&st_tag, LV_OPA_COVER);
    lv_style_set_text_color(&st_tag, theme::paper());
    lv_style_set_text_font(&st_tag, theme::kFontSmall);
    lv_style_set_pad_hor(&st_tag, 3);
    lv_style_set_pad_ver(&st_tag, 0);
    lv_style_set_radius(&st_tag, 2);

    lv_style_init(&st_header);
    lv_style_set_bg_color(&st_header, theme::paper());
    lv_style_set_bg_opa(&st_header, LV_OPA_COVER);
    lv_style_set_border_color(&st_header, theme::ink());
    lv_style_set_border_width(&st_header, 2);
    lv_style_set_border_side(&st_header, LV_BORDER_SIDE_BOTTOM);
    lv_style_set_pad_right(&st_header, 4);
    lv_style_set_pad_column(&st_header, 4);
}

void on(lv_obj_t* obj, lv_event_code_t code, Fn fn) {
    auto* f = new Fn(std::move(fn));
    lv_obj_add_event_cb(obj, trampoline, code, f);
    lv_obj_add_event_cb(obj, freeFn, LV_EVENT_DELETE, f);
}

// ---------------------------------------------------------------- layout

lv_obj_t* page(lv_obj_t* parent) {
    lv_obj_t* p = lv_obj_create(parent);
    plain(p);
    lv_obj_set_size(p, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_flow(p, LV_FLEX_FLOW_COLUMN);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    return p;
}

lv_obj_t* header(lv_obj_t* parent, const std::string& title, const char* action, Fn on_action) {
    lv_obj_t* h = lv_obj_create(parent);
    lv_obj_remove_style_all(h);
    lv_obj_add_style(h, &st_header, 0);
    lv_obj_set_size(h, LV_PCT(100), 30);
    lv_obj_clear_flag(h, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(h, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(h, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t* back = lv_btn_create(h);
    styleClickable(back, &st_plain);
    lv_obj_set_size(back, 30, LV_PCT(100));
    lv_obj_t* arrow = rawLabel(back, LV_SYMBOL_LEFT, nullptr);
    lv_obj_center(arrow);
    onClick(back, [] { shell::back(); });

    lv_obj_t* t = rawLabel(h, title, theme::kFontTitle);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(t, 1);

    if (action) headerAction(h, action, std::move(on_action));
    return h;
}

bool headerAction(lv_obj_t* h, const char* action, Fn on_action) {
    if (!h || lv_obj_get_child_cnt(h) > 2) return false;  // back, title, then the one action
    lv_obj_t* a = lv_btn_create(h);
    styleClickable(a, &st_btn);
    lv_obj_set_style_pad_ver(a, 3, 0);
    rawLabel(a, action, nullptr);
    onClick(a, std::move(on_action));
    return true;
}

lv_obj_t* scrollBody(lv_obj_t* parent) {
    lv_obj_t* b = lv_obj_create(parent);
    plain(b);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(b, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(b, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLL_ELASTIC | LV_OBJ_FLAG_SCROLL_MOMENTUM);
    return b;
}

lv_obj_t* buttonRow(lv_obj_t* parent) {
    lv_obj_t* r = lv_obj_create(parent);
    plain(r);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW_WRAP);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_EVENLY, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(r, 4, 0);
    lv_obj_set_style_pad_row(r, 4, 0);
    lv_obj_set_style_pad_column(r, 4, 0);
    lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
    return r;
}

// ---------------------------------------------------------------- content

lv_obj_t* label(lv_obj_t* parent, const std::string& text, const lv_font_t* font, bool wrap) {
    lv_obj_t* l = rawLabel(parent, text, font);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_pad_hor(l, 6, 0);
    lv_obj_set_style_pad_ver(l, 2, 0);
    lv_label_set_long_mode(l, wrap ? LV_LABEL_LONG_WRAP : LV_LABEL_LONG_DOT);
    if (!wrap) {
        // LONG_DOT only cuts when the height is fixed; with content height the text would wrap anyway.
        const lv_font_t* f = font ? font : lv_obj_get_style_text_font(l, LV_PART_MAIN);
        lv_obj_set_height(l, lv_font_get_line_height(f) + 4);
    }
    return l;
}

lv_obj_t* section(lv_obj_t* parent, const std::string& text) {
    lv_obj_t* l = rawLabel(parent, text, theme::kFontSmall);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_set_style_pad_left(l, 6, 0);
    lv_obj_set_style_pad_top(l, 8, 0);
    lv_obj_set_style_pad_bottom(l, 2, 0);
    lv_obj_set_style_text_decor(l, LV_TEXT_DECOR_UNDERLINE, 0);
    return l;
}

lv_obj_t* row(lv_obj_t* parent, const std::string& title, const std::string& sub, const std::string& right, Fn fn) {
    lv_obj_t* r = lv_btn_create(parent);
    styleClickable(r, &st_row);
    lv_obj_set_height(r, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    lv_obj_t* top = lv_obj_create(r);
    plain(top);
    lv_obj_clear_flag(top, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(top, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(top, 4, 0);

    lv_obj_t* t = rawLabel(top, title, nullptr);
    lv_label_set_long_mode(t, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(t, 1);
    if (!right.empty()) rawLabel(top, right, theme::kFontSmall);

    if (!sub.empty()) {
        lv_obj_t* s = rawLabel(r, sub, theme::kFontSmall);
        lv_obj_set_width(s, LV_PCT(100));
        lv_label_set_long_mode(s, LV_LABEL_LONG_DOT);
    }
    if (fn) {
        onClick(r, std::move(fn));
    } else {  // information only: not pressable, not in the keyboard focus order
        lv_obj_clear_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_group_remove_obj(r);
    }
    return r;
}

lv_obj_t* valueRow(lv_obj_t* parent, const std::string& label_text, const std::string& value, Fn fn) {
    lv_obj_t* r = lv_btn_create(parent);
    styleClickable(r, &st_row);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t* l = rawLabel(r, label_text, nullptr);
    lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
    lv_obj_set_flex_grow(l, 1);
    if (!value.empty()) rawLabel(r, "[" + value + "]", nullptr);
    if (fn) {
        onClick(r, std::move(fn));
    } else {
        lv_obj_clear_flag(r, LV_OBJ_FLAG_CLICKABLE);
        lv_group_remove_obj(r);
    }
    return r;
}

lv_obj_t* button(lv_obj_t* parent, const std::string& text, Fn fn, bool primary) {
    lv_obj_t* b = lv_btn_create(parent);
    styleClickable(b, &st_btn);
    if (primary) lv_obj_add_style(b, &st_btn_primary, 0);
    lv_obj_add_style(b, &st_pressed, LV_STATE_PRESSED);
    if (primary) {
        // Pressed primary button turns white so the press is still visible.
        lv_obj_set_style_bg_color(b, theme::paper(), LV_STATE_PRESSED);
        lv_obj_set_style_text_color(b, theme::ink(), LV_STATE_PRESSED);
    }
    lv_obj_t* l = rawLabel(b, text, nullptr);
    lv_obj_center(l);
    onClick(b, std::move(fn));
    return b;
}

lv_obj_t* tag(lv_obj_t* parent, const char* text) {
    lv_obj_t* l = lv_label_create(parent);
    lv_obj_remove_style_all(l);
    lv_obj_add_style(l, &st_tag, 0);
    lv_label_set_text(l, text);
    return l;
}

lv_obj_t* textarea(lv_obj_t* parent, const char* placeholder, bool one_line) {
    lv_obj_t* ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, one_line);
    if (placeholder) lv_textarea_set_placeholder_text(ta, placeholder);
    lv_obj_set_width(ta, LV_PCT(100));
    // No blinking cursor on e-paper: every blink would be a partial refresh. The mono theme sets 500 ms on
    // LV_PART_CURSOR | LV_STATE_FOCUSED, which outranks a plain LV_PART_CURSOR local style, so match its selector.
    lv_obj_set_style_anim_time(ta, 0, LV_PART_CURSOR);
    lv_obj_set_style_anim_time(ta, 0, LV_PART_CURSOR | LV_STATE_FOCUSED);
    lv_anim_del(ta, nullptr);  // the blink was started at creation with the theme's 500 ms; later restarts read 0
    lv_obj_set_style_border_width(ta, 1, 0);
    lv_obj_set_style_radius(ta, 2, 0);
    lv_obj_set_style_pad_all(ta, 4, 0);
    lv_obj_clear_flag(ta, LV_OBJ_FLAG_SCROLL_ELASTIC | LV_OBJ_FLAG_SCROLL_MOMENTUM);
    return ta;
}

// ---------------------------------------------------------------- modal

bool modalOpen() { return s_modal.shade != nullptr; }

void closeModal() {
    if (!s_modal.shade) return;
    lv_obj_del(s_modal.shade);
    if (s_modal.group) lv_group_del(s_modal.group);
    s_modal = Modal{};
    if (s_keypad) lv_indev_set_group(s_keypad, s_page_group);
    lv_group_set_default(s_page_group);
}

namespace {

lv_obj_t* modalBox(const std::string& title, const std::string& body) {
    closeModal();
    s_modal.group = lv_group_create();
    lv_group_set_default(s_modal.group);
    if (s_keypad) lv_indev_set_group(s_keypad, s_modal.group);

    // Full-screen catcher: blocks touches to the page underneath. No dimming (it would threshold to black).
    s_modal.shade = lv_obj_create(lv_layer_top());
    plain(s_modal.shade);
    lv_obj_set_size(s_modal.shade, kScreenW, kScreenH);
    lv_obj_add_flag(s_modal.shade, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(s_modal.shade, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* box = lv_obj_create(s_modal.shade);
    lv_obj_remove_style_all(box);
    lv_obj_set_style_bg_color(box, theme::paper(), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(box, theme::ink(), 0);
    lv_obj_set_style_border_width(box, 3, 0);
    lv_obj_set_style_radius(box, 4, 0);
    lv_obj_set_style_pad_all(box, 6, 0);
    lv_obj_set_style_pad_row(box, 4, 0);
    lv_obj_set_style_text_color(box, theme::ink(), 0);
    lv_obj_set_width(box, kScreenW - 16);
    lv_obj_set_height(box, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(box, kScreenH - kBarH - 16, 0);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_align(box, LV_ALIGN_CENTER, 0, kBarH / 2);

    lv_obj_t* t = rawLabel(box, title, theme::kFontTitle);
    lv_obj_set_width(t, LV_PCT(100));
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    if (!body.empty()) {
        lv_obj_t* b = rawLabel(box, body, nullptr);
        lv_obj_set_width(b, LV_PCT(100));
        lv_label_set_long_mode(b, LV_LABEL_LONG_WRAP);
    }
    return box;
}

void finishModal() {
    lv_group_set_default(s_page_group);  // pages built later go to their own group
}

}  // namespace

void confirm(const std::string& title, const std::string& body, const char* ok, Fn on_ok, const char* cancel) {
    lv_obj_t* box = modalBox(title, body);
    lv_obj_t* btns = buttonRow(box);
    button(btns, cancel, [] { later(closeModal); });
    button(
        btns, ok,
        [on_ok] {
            later([on_ok] {
                closeModal();
                if (on_ok) on_ok();
            });
        },
        true);
    finishModal();
}

void choose(const std::string& title, const std::vector<std::pair<std::string, Fn>>& options) {
    lv_obj_t* box = modalBox(title, "");
    lv_obj_t* list = lv_obj_create(box);
    plain(list);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_height(list, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(list, 200, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    for (const auto& [text, fn] : options) {
        Fn f = fn;
        row(list, text, "", "", [f] {
            later([f] {
                closeModal();
                if (f) f();
            });
        });
    }
    lv_obj_t* btns = buttonRow(box);
    button(btns, "Cancel", [] { later(closeModal); });
    finishModal();
}

// ---------------------------------------------------------------- focus

void setKeypad(lv_indev_t* kp) { s_keypad = kp; }

lv_group_t* newPageGroup() {
    if (s_page_group) lv_group_del(s_page_group);
    s_page_group = lv_group_create();
    lv_group_set_default(s_page_group);
    if (s_keypad && !s_modal.group) lv_indev_set_group(s_keypad, s_page_group);
    return s_page_group;
}

int focusedIndex() {
    if (!s_page_group) return -1;
    lv_obj_t* f = lv_group_get_focused(s_page_group);
    int i = 0;
    for (auto* p = static_cast<lv_obj_t**>(_lv_ll_get_head(&s_page_group->obj_ll)); p;
         p = static_cast<lv_obj_t**>(_lv_ll_get_next(&s_page_group->obj_ll, p))) {
        if (*p == f) return i;
        ++i;
    }
    return -1;
}

void focusIndex(int idx) {
    if (!s_page_group || idx < 0) return;
    int i = 0;
    for (auto* p = static_cast<lv_obj_t**>(_lv_ll_get_head(&s_page_group->obj_ll)); p;
         p = static_cast<lv_obj_t**>(_lv_ll_get_next(&s_page_group->obj_ll, p))) {
        if (i++ == idx) {
            lv_group_focus_obj(*p);
            return;
        }
    }
}

lv_obj_t* focused() { return s_page_group ? lv_group_get_focused(s_page_group) : nullptr; }

}  // namespace bothy::ui::w
