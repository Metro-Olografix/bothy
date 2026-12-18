#include "I18n.h"
#include "Widgets.h"

#include "Shell.h"
#include "Text.h"
#include "Theme.h"
#include <cstring>
#include <algorithm>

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

// A rounded rectangle with fourth-power superellipse corners. Draw only
// integral horizontal spans, never antialias: x^4 + y^4 <= r^4.
int cornerInset(int row,int r){
    if(row>=r||r<1)return 0;
    const int y=2*(r-row)-1,R=2*r;
    const auto pow4=[](int v){return int64_t(v)*v*v*v;};
    int inset=0;while(inset<r&&pow4(2*(r-inset)-1)+pow4(y)>pow4(R))++inset;
    return inset;
}
void squircle(lv_draw_ctx_t* ctx,lv_area_t a,lv_color_t color,int r){
    const int h=lv_area_get_height(&a),width=lv_area_get_width(&a);
    if(h<=0||width<=0)return;r=std::min({r,h/2,width/2});
    lv_draw_rect_dsc_t d;lv_draw_rect_dsc_init(&d);d.bg_color=color;d.bg_opa=LV_OPA_COVER;
    for(int y=0;y<h;){
        int n=cornerInset(std::min(y,h-1-y),r),end=y+1;
        while(end<h&&cornerInset(std::min(end,h-1-end),r)==n)++end;
        lv_area_t span={lv_coord_t(a.x1+n),lv_coord_t(a.y1+y),lv_coord_t(a.x2-n),lv_coord_t(a.y1+end-1)};
        lv_draw_rect(ctx,&d,&span);y=end;
    }
}
void squashRect(lv_obj_draw_part_dsc_t* part){
    if(!part||!part->rect_dsc||!part->draw_area||!part->draw_ctx)return;
    auto* d=part->rect_dsc;if(d->bg_opa==LV_OPA_TRANSP&&d->border_opa==LV_OPA_TRANSP)return;
    lv_area_t a=*part->draw_area;const int r=std::min(10,int(lv_area_get_height(&a))/2);
    int border=d->border_width;
    if(border>0&&d->border_opa!=LV_OPA_TRANSP){squircle(part->draw_ctx,a,d->border_color,r);a.x1+=border;a.x2-=border;a.y1+=border;a.y2-=border;}
    if(d->bg_opa!=LV_OPA_TRANSP)squircle(part->draw_ctx,a,d->bg_color,std::max(0,r-border));
    d->bg_opa=LV_OPA_TRANSP;d->border_opa=LV_OPA_TRANSP;d->shadow_opa=LV_OPA_TRANSP;d->outline_opa=LV_OPA_TRANSP;
}
void buttonShape(lv_obj_t* o){
    lv_obj_add_event_cb(o,[](lv_event_t* e){auto* d=lv_event_get_draw_part_dsc(e);if(d&&d->part==LV_PART_MAIN)squashRect(d);},LV_EVENT_DRAW_PART_BEGIN,nullptr);
}
void styleClickable(lv_obj_t* o, lv_style_t* base) {
    lv_obj_remove_style_all(o);
    lv_obj_add_style(o, base, 0);
    lv_obj_add_style(o, &st_pressed, LV_STATE_PRESSED);
    // No persistent underline on touch/keyboard activation. A pressed
    // state, not focus, supplies feedback.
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
    lv_style_set_pad_hor(&st_row, 8);
    lv_style_set_pad_ver(&st_row, 4);
    lv_style_set_pad_row(&st_row, 1);
    lv_style_set_width(&st_row, LV_PCT(100));
    lv_style_set_min_height(&st_row, 34);

    lv_style_init(&st_pressed);
    lv_style_set_bg_color(&st_pressed, theme::ink());
    lv_style_set_bg_opa(&st_pressed, LV_OPA_COVER);
    lv_style_set_text_color(&st_pressed, theme::paper());

    lv_style_init(&st_focus);
    lv_style_set_border_width(&st_focus, 2);
    lv_style_set_border_side(&st_focus, LV_BORDER_SIDE_BOTTOM);
    lv_style_set_border_color(&st_focus, theme::ink());

    lv_style_init(&st_btn);
    lv_style_set_bg_color(&st_btn, theme::paper());
    lv_style_set_bg_opa(&st_btn, LV_OPA_COVER);
    lv_style_set_text_color(&st_btn, theme::ink());
    lv_style_set_border_color(&st_btn, theme::ink());
    lv_style_set_border_width(&st_btn, 1);
    lv_style_set_radius(&st_btn, 10);
    lv_style_set_pad_hor(&st_btn, 8);
    lv_style_set_pad_ver(&st_btn, 5);
    lv_style_set_min_height(&st_btn, 32);
    lv_style_set_text_align(&st_btn, LV_TEXT_ALIGN_CENTER);
    lv_style_set_text_font(&st_btn, theme::kFontEmphasis);

    lv_style_init(&st_btn_primary);
    lv_style_set_bg_color(&st_btn_primary, theme::paper());
    lv_style_set_text_color(&st_btn_primary, theme::ink());
    lv_style_set_border_width(&st_btn_primary, 2);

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
    lv_style_set_border_width(&st_header, 1);
    lv_style_set_border_side(&st_header, LV_BORDER_SIDE_BOTTOM);
    lv_style_set_pad_right(&st_header, 6);
    lv_style_set_pad_left(&st_header, 5);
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

static void fitHeaderTitle(lv_obj_t* h) {
    auto* label=lv_obj_get_child(h,1);
    if(!label) return;
    const std::string full=lv_label_get_text(label);
    lv_coord_t available=kScreenW-5-6-30-4;
    if(lv_obj_get_child_cnt(h)>2) {
        auto* action=lv_obj_get_child(lv_obj_get_child(h,2),0);
        const char* text=lv_label_get_text(action);
        available-=std::max(42,int(lv_txt_get_width(text,std::strlen(text),theme::fontFor(theme::selectedFontPack(),theme::FontRole::Small,0),0,LV_TEXT_FLAG_NONE))+16)+8;
    }
    const lv_font_t* choices[]={theme::kFontTitle,theme::kFontEmphasis,theme::kFontBody,
        theme::fontFor(theme::selectedFontPack(),theme::FontRole::Body,1),
        theme::fontFor(theme::selectedFontPack(),theme::FontRole::Small,1),
        theme::fontFor(theme::selectedFontPack(),theme::FontRole::Body,0)};
    const lv_font_t* choice=choices[5];
    for(auto* f:choices) {
        if(lv_txt_get_width(full.c_str(),full.size(),f,0,LV_TEXT_FLAG_NONE)<=available) {choice=f;break;}
    }
    lv_obj_set_style_text_font(label,choice,0);
    // CLIP does not mutate the source text before a later header action is added.
    lv_label_set_long_mode(label,LV_LABEL_LONG_CLIP);
    lv_label_set_text(label,full.c_str());
}

lv_obj_t* header(lv_obj_t* parent, const std::string& title, const char* action, Fn on_action) {
    lv_obj_t* h = lv_obj_create(parent);
    lv_obj_remove_style_all(h);
    lv_obj_add_style(h, &st_header, 0);
    lv_obj_set_size(h, LV_PCT(100), 38);
    lv_obj_clear_flag(h, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_set_flex_flow(h, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(h, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t* back = lv_btn_create(h);
    styleClickable(back, &st_btn);
    lv_obj_set_style_border_width(back,1,0);
    buttonShape(back);
    lv_obj_set_style_pad_all(back,0,0);
    lv_obj_set_size(back,30,32);
    lv_obj_t* arrow = rawLabel(back, LV_SYMBOL_LEFT, theme::kFontTitle);
    lv_obj_center(arrow);
    onClick(back, [] { shell::back(); });

    lv_obj_t* t = rawLabel(h, title, theme::kFontTitle);
    lv_label_set_long_mode(t, LV_LABEL_LONG_CLIP);
    lv_obj_set_flex_grow(t, 1);

    if (action) headerAction(h, action, std::move(on_action));
    fitHeaderTitle(h);
    return h;
}

bool headerAction(lv_obj_t* h, const char* action, Fn on_action) {
    if (!h || lv_obj_get_child_cnt(h) > 2) return false;  // back, title, then the one action
    lv_obj_t* a = lv_btn_create(h);
    styleClickable(a, &st_btn);
    lv_obj_set_style_pad_all(a,0,0);
    const auto* f=theme::fontFor(theme::selectedFontPack(),theme::FontRole::Small,0);
    int width=std::max(42,int(lv_txt_get_width(action,std::strlen(action),f,0,LV_TEXT_FLAG_NONE))+16);
    lv_obj_set_size(a,width,30);
    auto* l=rawLabel(a,action,f);lv_obj_center(l);buttonShape(a);
    onClick(a, std::move(on_action));
    fitHeaderTitle(h);
    return true;
}

lv_obj_t* scrollBody(lv_obj_t* parent) {
    lv_obj_t* b = lv_obj_create(parent);
    plain(b);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_style_pad_hor(b, 8, 0);
    lv_obj_set_style_pad_top(b, 2, 0);
    lv_obj_set_style_pad_bottom(b, 4, 0);
    lv_obj_set_style_pad_row(b, 0, 0);
    lv_obj_set_flex_grow(b, 1);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(b, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(b, LV_SCROLLBAR_MODE_AUTO);
    lv_obj_add_event_cb(b,[](lv_event_t* e){
        auto* body=lv_event_get_target(e);auto* ctx=lv_event_get_draw_ctx(e);
        const bool down=lv_obj_get_scroll_bottom(body)>1,up=lv_obj_get_scroll_top(body)>1;
        if(!ctx||(!down&&!up))return;
        lv_area_t a;lv_obj_get_coords(body,&a);lv_draw_rect_dsc_t bg;lv_draw_rect_dsc_init(&bg);bg.bg_color=theme::paper();bg.bg_opa=LV_OPA_COVER;
        auto mark=[&](bool bottom){
            const int x=a.x2-14,y=bottom?a.y2-12:a.y1+1;
            lv_area_t box={lv_coord_t(x),lv_coord_t(y),lv_coord_t(x+13),lv_coord_t(y+11)};
            lv_draw_rect(ctx,&bg,&box);
            lv_draw_line_dsc_t d;lv_draw_line_dsc_init(&d);d.color=theme::ink();d.width=2;
            lv_point_t p{lv_coord_t(x+2),lv_coord_t(y+(bottom?3:8))},q{lv_coord_t(x+6),lv_coord_t(y+(bottom?8:3))},r{lv_coord_t(x+11),p.y};
            lv_draw_line(ctx,&d,&p,&q);lv_draw_line(ctx,&d,&q,&r);
        };
        if(up)mark(false);if(down)mark(true);
    },LV_EVENT_DRAW_POST_END,nullptr);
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
    lv_obj_set_style_pad_left(l, 9, 0);
    lv_obj_set_style_pad_top(l, 12, 0);
    lv_obj_set_style_pad_bottom(l, 2, 0);
    lv_obj_set_style_text_font(l, theme::kFontEmphasis, 0);
    return l;
}

lv_obj_t* row(lv_obj_t* parent, const std::string& title, const std::string& sub, const std::string& right, Fn fn) {
    return iconRow(parent, 0, title, sub, right, std::move(fn));
}

lv_obj_t* iconRow(lv_obj_t* parent, unsigned glyph, const std::string& title, const std::string& sub,
                  const std::string& right, Fn fn) {
    lv_obj_t* r = lv_btn_create(parent);
    styleClickable(r, &st_row);
    lv_obj_set_height(r, LV_SIZE_CONTENT);

    lv_obj_t* lines = r;
    // Bothy uses a single contiguous launcher cmap. Check its actual range
    // before requesting a nested glyph, even with the original 24-icon font.
    const auto* font = static_cast<const lv_font_fmt_txt_dsc_t*>(theme::kFontIcons->dsc);
    if (glyph && font && font->cmap_num == 1 && font->cmaps[0].range_start == 0xE100 &&
        glyph - 0xE100u < font->cmaps[0].range_length) {
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        // The scroll body has 8 px margins. Keep 170 px for large translated text.
        lv_obj_set_style_pad_hor(r, 1, 0);
        lv_obj_set_style_pad_ver(r, 3, 0);
        lv_obj_set_style_pad_column(r, 4, 0);

        // These private-use glyphs must bypass the text font's character folding.
        const char utf8[] = {char(0xE0 | (glyph >> 12)), char(0x80 | ((glyph >> 6) & 63)),
                             char(0x80 | (glyph & 63)), 0};
        auto* icon = lv_label_create(r);
        lv_obj_remove_style_all(icon);
        lv_obj_clear_flag(icon, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_style_text_font(icon, theme::kFontIcons, 0);
        lv_label_set_text(icon, utf8);

        lines = lv_obj_create(r);
        plain(lines);
        lv_obj_clear_flag(lines, LV_OBJ_FLAG_CLICKABLE | LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_set_flex_grow(lines, 1);
        lv_obj_set_height(lines, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_row(lines, 1, 0);
    }
    lv_obj_set_flex_flow(lines, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(lines, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);

    lv_obj_t* top = lv_obj_create(lines);
    plain(top);
    lv_obj_clear_flag(top, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_size(top, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(top, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(top, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(top, 4, 0);

    lv_obj_t* t = rawLabel(top, title, fn?theme::kFontEmphasis:theme::kFontBody);
    lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
    lv_obj_set_flex_grow(t, 1);
    if (!right.empty()) {
        auto* value = rawLabel(top, right, theme::kFontSmall);
        lv_obj_set_style_max_width(value, 106, 0);
        lv_obj_set_height(value, lv_font_get_line_height(theme::kFontSmall));
        lv_label_set_long_mode(value, LV_LABEL_LONG_DOT);
    }

    if (!sub.empty()) {
        lv_obj_t* s = rawLabel(lines, sub, theme::kFontSmall);
        lv_obj_set_width(s, LV_PCT(100));
        lv_label_set_long_mode(s, lines == r ? LV_LABEL_LONG_DOT : LV_LABEL_LONG_WRAP);
        lv_obj_set_height(s, lines == r ? lv_font_get_line_height(theme::kFontSmall) : LV_SIZE_CONTENT);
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
    // All values remain readable; a long value is a second line rather than squeezing the title out.
    if (value.empty()) return row(parent, label_text, "", fn ? LV_SYMBOL_RIGHT : "", std::move(fn));
    lv_point_t labelSize{}, valueSize{};
    lv_txt_get_size(&labelSize, label_text.c_str(), theme::kFontEmphasis, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    lv_txt_get_size(&valueSize, value.c_str(), theme::kFontSmall, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    if (valueSize.x > 106 || labelSize.x + valueSize.x + 42 > kScreenW) {
        auto* r = row(parent, label_text, value, fn ? LV_SYMBOL_RIGHT : "", std::move(fn));
        auto* detail = lv_obj_get_child(r, 1);
        lv_label_set_long_mode(detail, LV_LABEL_LONG_WRAP);
        lv_obj_set_height(detail, LV_SIZE_CONTENT);
        return r;
    }
    return row(parent, label_text, "", value, std::move(fn));
}

lv_obj_t* button(lv_obj_t* parent, const std::string& text, Fn fn, bool primary) {
    lv_obj_t* b = lv_btn_create(parent);
    styleClickable(b, &st_btn);
    if (primary) lv_obj_add_style(b, &st_btn_primary, 0);
    lv_obj_add_style(b, &st_pressed, LV_STATE_PRESSED);
    buttonShape(b);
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
    lv_obj_set_style_radius(ta, 4, 0);
    lv_obj_set_style_pad_all(ta, 5, 0);
    lv_obj_clear_flag(ta, LV_OBJ_FLAG_SCROLL_ELASTIC | LV_OBJ_FLAG_SCROLL_MOMENTUM);
    return ta;
}

void keypadStyle(lv_obj_t* pad) {
    lv_obj_remove_style_all(pad);
    lv_obj_set_style_bg_opa(pad, LV_OPA_TRANSP, LV_PART_MAIN);
    lv_obj_set_style_border_width(pad, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(pad, 2, LV_PART_MAIN);
    lv_obj_set_style_pad_gap(pad, 4, LV_PART_MAIN);
    lv_obj_set_style_text_font(pad, theme::kFontTitle, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(pad, theme::paper(), LV_PART_ITEMS);
    lv_obj_set_style_bg_opa(pad, LV_OPA_COVER, LV_PART_ITEMS);
    lv_obj_set_style_text_color(pad, theme::ink(), LV_PART_ITEMS);
    lv_obj_set_style_radius(pad, 9, LV_PART_ITEMS);
    lv_obj_set_style_border_width(pad, 1, LV_PART_ITEMS);
    lv_obj_set_style_border_color(pad, theme::ink(), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(pad, theme::ink(), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_text_color(pad, theme::paper(), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_border_width(pad, 1, LV_PART_ITEMS | LV_STATE_FOCUS_KEY);
    lv_obj_add_event_cb(pad, [](lv_event_t* e) {
        auto* d=lv_event_get_draw_part_dsc(e);
        if (!d || d->part!=LV_PART_ITEMS || !d->rect_dsc || !d->label_dsc) return;
        auto* m=lv_event_get_target(e);
        const char* t=lv_btnmatrix_get_btn_text(m,d->id);
        if (t && std::strcmp(t,LV_SYMBOL_OK)==0 &&
            !lv_btnmatrix_has_btn_ctrl(m,d->id,LV_BTNMATRIX_CTRL_DISABLED)) {
            const bool active=lv_btnmatrix_get_selected_btn(m)==d->id &&
                              lv_obj_has_state(m,LV_STATE_PRESSED);
            d->rect_dsc->bg_color=active?theme::ink():theme::paper();
            d->label_dsc->color=active?theme::paper():theme::ink();
            d->rect_dsc->border_width=2;
        }
        squashRect(d);
    },LV_EVENT_DRAW_PART_BEGIN,nullptr);
}


// ---------------------------------------------------------------- docked keyboard
namespace {
enum class InkKeys { Lower, Upper, Number, Symbols, More, Accents, AccentsUpper };
constexpr lv_coord_t kMiniKeys = 24, kFullKeys = 156;
static_assert(kFullKeys <= kScreenH / 2);
struct KeyDock {
    lv_obj_t* root = nullptr;
    lv_obj_t* target = nullptr;
    lv_obj_t* panel = nullptr;
    lv_obj_t* bar = nullptr;
    lv_obj_t* matrix = nullptr;
    lv_coord_t original_height = 0;
    bool full = false;
    InkKeys page = InkKeys::Lower;
    const char* display[64]{};
    const char* semantic[64]{};
} keys;
lv_obj_t* alternate_field = nullptr;
lv_obj_t* alternate_pad = nullptr;
constexpr const char* kShift = "Shift";
constexpr const char* kDel = LV_SYMBOL_BACKSPACE;
constexpr const char* kLeft = LV_SYMBOL_LEFT;
constexpr const char* kRight = LV_SYMBOL_RIGHT;
constexpr const char* kAccent = "àé";
constexpr const char* kAccentUpper = "ÀÉ";
constexpr const char* kSpace = "Space";
constexpr const char* kEnter = "Enter";
// All 95 printable ASCII characters across ABC, Shift, 123 and #+=.
// Four rows, no long-press required; pages are static and allocation-free.
static const char* lower[] = {
    "q","w","e","r","t","y","u","i","o","p","\n",
    "a","s","d","f","g","h","j","k","l","\n",
    kShift,"z","x","c","v","b","n","m",kDel,"\n",
    "123",kAccent,kLeft,kSpace,kRight,kEnter,""
};
static const char* upper[] = {
    "Q","W","E","R","T","Y","U","I","O","P","\n",
    "A","S","D","F","G","H","J","K","L","\n",
    kShift,"Z","X","C","V","B","N","M",kDel,"\n",
    "123",kAccentUpper,kLeft,kSpace,kRight,kEnter,""
};
static const char* lowerAscii[] = {
    "q","w","e","r","t","y","u","i","o","p","\n",
    "a","s","d","f","g","h","j","k","l","\n",
    kShift,"z","x","c","v","b","n","m",kDel,"\n",
    "123","#+=",kLeft,kSpace,kRight,kEnter,""
};
static const char* upperAscii[] = {
    "Q","W","E","R","T","Y","U","I","O","P","\n",
    "A","S","D","F","G","H","J","K","L","\n",
    kShift,"Z","X","C","V","B","N","M",kDel,"\n",
    "123","#+=",kLeft,kSpace,kRight,kEnter,""
};
static const char* numbers[] = {
    "1","2","3","4","5","6","7","8","9","0","\n",
    "@","#","$","%","&","-","+","(",")","/","\n",
    "*","\"","'",":",";","!","?",".",",",kDel,"\n",
    "ABC","#+=",kLeft,kSpace,kRight,kEnter,""
};
static const char* symbols[] = {
    "~","`","_","=","[","]","{","}","<",">","\n",
    "\\","|","^","€","£","¥","¢","°","§","±","\n",
    "©","®","×","÷","µ","¿","¡","«","»",kDel,"\n",
    "ABC","More",kLeft,kSpace,kRight,kEnter,""
};
static const char* symbolsAscii[] = {
    "~","`","_","=","[","]","{","}","<",">","\n",
    "\\","|","^","@","#","$","%","&","-","+","\n",
    "*","/","(",")","!","?",":",";","'",kDel,"\n",
    "ABC","123",kLeft,kSpace,kRight,kEnter,""
};
static const char* more[] = {
    "…","–","—","‘","’","“","”","•","·","¬","\n",
    "¹","²","³","¼","½","¾","ª","º","¤","¦","\n",
    "Ð","ð","Þ","þ","ß","¨","¯","´","¸",kDel,"\n",
    "ABC","#+=",kLeft,kSpace,kRight,kEnter,""
};
static const char* accents[] = {
    "à","á","â","ã","ä","å","æ","ç","è","é","\n",
    "ê","ë","ì","í","î","ï","ñ","ò","ó","ô","\n",
    "õ","ö","ø","ù","ú","û","ü","ý","ÿ",kDel,"\n",
    "ABC",kAccentUpper,kLeft,kSpace,kRight,kEnter,""
};
static const char* accentsUpper[] = {
    "À","Á","Â","Ã","Ä","Å","Æ","Ç","È","É","\n",
    "Ê","Ë","Ì","Í","Î","Ï","Ñ","Ò","Ó","Ô","\n",
    "Õ","Ö","Ø","Ù","Ú","Û","Ü","Ý","ß",kDel,"\n",
    "ABC",kAccent,kLeft,kSpace,kRight,kEnter,""
};

bool live(lv_obj_t* o) { return o && lv_obj_is_valid(o); }
bool isPassword() { return live(keys.target) && lv_obj_has_flag(keys.target,LV_OBJ_FLAG_USER_2); }
bool eligible(lv_obj_t* o) {
    return live(o) && lv_obj_check_type(o, &lv_textarea_class) &&
           !lv_obj_has_flag(o, LV_OBJ_FLAG_USER_1) && !lv_obj_has_flag(o, LV_OBJ_FLAG_HIDDEN);
}
lv_obj_t* rootFor(lv_obj_t* o) {
    if (!live(o)) return nullptr;
    lv_obj_t* screen = lv_scr_act();
    while (o && lv_obj_get_parent(o) != screen) o = lv_obj_get_parent(o);
    return o;
}
void restoreFocus() {
    if (live(keys.target) && lv_obj_get_group(keys.target)) lv_group_focus_obj(keys.target);
}
void keyPage(InkKeys page) {
    if (!live(keys.matrix)) return;
    if (isPassword() && (page == InkKeys::Accents || page == InkKeys::AccentsUpper || page == InkKeys::More))
        page = InkKeys::Lower;
    keys.page = page;
    const char** map = isPassword() ? lowerAscii : lower;
    switch(page) {
        case InkKeys::Upper: map=isPassword()?upperAscii:upper; break;
        case InkKeys::Number: map=numbers; break;
        case InkKeys::Symbols: map=isPassword()?symbolsAscii:symbols; break;
        case InkKeys::More: map=more; break;
        case InkKeys::Accents: map=accents; break;
        case InkKeys::AccentsUpper: map=accentsUpper; break;
        default: break;
    }
    size_t index=0,button=0;
    for(const char** p=map; **p && index+1<64; ++p) {
        keys.display[index++]=TR(*p);
        if(std::strcmp(*p,"\n")!=0&&button<64)keys.semantic[button++]=*p;
    }
    keys.display[index]="";
    lv_btnmatrix_set_map(keys.matrix, keys.display);
    // Keep the spacebar broad and the navigation keys reachable.
    uint16_t i=0;
    for (const char** p=map; **p; ++p) {
        if (std::strcmp(*p,"\n")==0) continue;
        if (std::strcmp(*p,kSpace)==0) lv_btnmatrix_set_btn_width(keys.matrix,i,3);
        else if (std::strcmp(*p,kEnter)==0 || std::strcmp(*p,kShift)==0 ||
                 std::strcmp(*p,kDel)==0 || std::strcmp(*p,"ABC")==0 ||
                 std::strcmp(*p,"123")==0 || std::strcmp(*p,"#+=")==0 ||
                 std::strcmp(*p,"More")==0 || std::strcmp(*p,kAccent)==0 ||
                 std::strcmp(*p,kAccentUpper)==0) lv_btnmatrix_set_btn_width(keys.matrix,i,2);
        // Password fields deliberately admit ASCII only (existing passcode policy).
        if (isPassword() && (std::strcmp(*p,kAccent)==0 || std::strcmp(*p,kAccentUpper)==0 ||
            ((page==InkKeys::Symbols || page==InkKeys::More) && static_cast<unsigned char>((*p)[0])>=0x80 &&
             std::strcmp(*p,kLeft)!=0 && std::strcmp(*p,kRight)!=0 && std::strcmp(*p,kDel)!=0)))
            lv_btnmatrix_set_btn_ctrl(keys.matrix,i,LV_BTNMATRIX_CTRL_DISABLED | LV_BTNMATRIX_CTRL_HIDDEN);
        const char* accepted=lv_textarea_get_accepted_chars(keys.target);
        if (accepted && ((std::strlen(*p)==1 && !std::strchr(accepted,(*p)[0])) ||
            (std::strcmp(*p,kSpace)==0 && !std::strchr(accepted,' ')) ||
            (static_cast<unsigned char>((*p)[0])>=0x80 && std::strcmp(*p,kLeft)!=0 &&
             std::strcmp(*p,kRight)!=0 && std::strcmp(*p,kDel)!=0 &&
             std::strcmp(*p,kAccent)!=0 && std::strcmp(*p,kAccentUpper)!=0)))
            lv_btnmatrix_set_btn_ctrl(keys.matrix,i,LV_BTNMATRIX_CTRL_DISABLED);
        ++i;
    }
    lv_btnmatrix_set_btn_ctrl_all(keys.matrix, LV_BTNMATRIX_CTRL_CLICK_TRIG);
    lv_btnmatrix_set_btn_ctrl_all(keys.matrix, LV_BTNMATRIX_CTRL_NO_REPEAT);
}
void dockSize(bool full) {
    if (!live(keys.panel) || !live(keys.root)) return;
    keys.full=full;
    const auto h=full?kFullKeys:kMiniKeys;
    if (alternate_field==keys.target && live(alternate_pad)) {
        if (full) lv_obj_add_flag(alternate_pad, LV_OBJ_FLAG_HIDDEN);
        else lv_obj_clear_flag(alternate_pad, LV_OBJ_FLAG_HIDDEN);
    }
    lv_obj_set_height(keys.root, keys.original_height-h);
    lv_obj_set_height(keys.panel,h);
    lv_obj_align(keys.panel,LV_ALIGN_BOTTOM_MID,0,0);
    if (full) lv_obj_clear_flag(keys.matrix,LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(keys.matrix,LV_OBJ_FLAG_HIDDEN);
    lv_label_set_text(lv_obj_get_child(keys.bar,0), full ? TR(LV_SYMBOL_KEYBOARD "  Hide keyboard " LV_SYMBOL_DOWN) : TR(LV_SYMBOL_KEYBOARD "  Keyboard " LV_SYMBOL_UP));
    restoreFocus();
    lv_obj_update_layout(keys.root);
    if (live(keys.target)) lv_obj_scroll_to_view_recursive(keys.target,LV_ANIM_OFF);
}
void handleKey() {
    if (!live(keys.target) || !live(keys.matrix) || rootFor(keys.target)!=keys.root) return;
    const auto selected=lv_btnmatrix_get_selected_btn(keys.matrix);
    const char* raw=selected<64?keys.semantic[selected]:nullptr;
    if (!raw) return;
    std::string t(raw); // map may be replaced by page change
    shell::keyboardTyping();
    restoreFocus();
    if (t=="ABC") keyPage(InkKeys::Lower);
    else if (t=="123") keyPage(InkKeys::Number);
    else if (t=="#+=") keyPage(InkKeys::Symbols);
    else if (t=="More") keyPage(InkKeys::More);
    else if (t==kAccent) keyPage(InkKeys::Accents);
    else if (t==kAccentUpper) keyPage(InkKeys::AccentsUpper);
    else if (t==kShift) keyPage(keys.page==InkKeys::Upper?InkKeys::Lower:InkKeys::Upper);
    else if (t==kDel) lv_textarea_del_char(keys.target);
    else if (t==kLeft) lv_textarea_cursor_left(keys.target);
    else if (t==kRight) lv_textarea_cursor_right(keys.target);
    else if (t==kSpace) lv_textarea_add_text(keys.target," ");
    else if (t==kEnter) {
        if (lv_textarea_get_one_line(keys.target)) dockSize(false); // explicit Save/Send remains with owner
        else lv_textarea_add_text(keys.target,"\n");
    } else {
        if (isPassword() && static_cast<unsigned char>(t[0])>=0x80) return;
        lv_textarea_add_text(keys.target,t.c_str());
        if (keys.page==InkKeys::Upper) keyPage(InkKeys::Lower);
    }
}
void watchDelete(lv_event_t* e) {
    auto* o=lv_event_get_target(e);
    if (o==keys.root) keys.root=nullptr;
    if (o==keys.target) keys.target=nullptr;
    if (o==keys.panel) { keys.panel=nullptr; keys.bar=nullptr; keys.matrix=nullptr; }
    if (o==alternate_field) alternate_field=nullptr;
    if (o==alternate_pad) alternate_pad=nullptr;
}
void watch(lv_obj_t* o) { lv_obj_add_event_cb(o,watchDelete,LV_EVENT_DELETE,nullptr); }
void keyDraw(lv_event_t* e) {
    auto* d=lv_event_get_draw_part_dsc(e);
    if (!d || d->type!=LV_BTNMATRIX_DRAW_PART_BTN || !d->label_dsc) return;
    auto* matrix=lv_event_get_target(e);
    const char* text=lv_btnmatrix_get_btn_text(matrix,static_cast<uint16_t>(d->id));
    if (!text) return;
    // A single UTF-8 glyph has just one non-continuation byte.
    int n=0;
    for (const unsigned char* p=reinterpret_cast<const unsigned char*>(text);*p;++p)
        if ((*p&0xc0)!=0x80) ++n;
    if (!d->draw_area) return;
    const auto* preferred=n==1?theme::kFontEmphasis:theme::kFontSmall;
    const lv_coord_t width=lv_area_get_width(d->draw_area)-4;
    const lv_coord_t height=lv_area_get_height(d->draw_area)-2;
    if(preferred->line_height<=height && lv_txt_get_width(text,std::strlen(text),preferred,0,LV_TEXT_FLAG_NONE)<=width)
        d->label_dsc->font=preferred;
    else d->label_dsc->font=theme::kFontKey;
}
void makeDock(lv_obj_t* target,lv_obj_t* root) {
    keys.target=target; keys.root=root;
    lv_obj_update_layout(root);
    keys.original_height=lv_obj_get_height(root);
    if (keys.original_height<=kFullKeys) { keys=KeyDock{}; return; }
    watch(root); if (target!=alternate_field) watch(target);
    keys.panel=lv_obj_create(lv_scr_act());
    watch(keys.panel);
    plain(keys.panel);
    lv_obj_set_width(keys.panel,kScreenW);
    lv_obj_set_style_bg_opa(keys.panel,LV_OPA_COVER,0);
    lv_obj_set_style_bg_color(keys.panel,theme::paper(),0);
    lv_obj_clear_flag(keys.panel,LV_OBJ_FLAG_SCROLLABLE);
    keys.bar=button(keys.panel,TR(LV_SYMBOL_KEYBOARD "  Keyboard " LV_SYMBOL_UP),[] {
        shell::activity(); dockSize(!keys.full);
    });
    lv_obj_set_size(keys.bar,kScreenW,kMiniKeys);
    lv_obj_set_style_pad_all(keys.bar,0,0);
    lv_obj_set_style_radius(keys.bar,0,0);
    lv_obj_set_style_text_font(keys.bar,theme::kFontKey,0);
    lv_group_remove_obj(keys.bar);
    keys.matrix=lv_btnmatrix_create(keys.panel);
    keypadStyle(keys.matrix);
    lv_obj_set_pos(keys.matrix,0,kMiniKeys);
    lv_obj_set_size(keys.matrix,kScreenW,kFullKeys-kMiniKeys);
    lv_obj_set_style_pad_gap(keys.matrix,2,LV_PART_MAIN);
    lv_obj_set_style_text_font(keys.matrix,theme::kFontKey,LV_PART_ITEMS);
    lv_group_remove_obj(keys.matrix);
    lv_obj_add_event_cb(keys.matrix,keyDraw,LV_EVENT_DRAW_PART_BEGIN,nullptr);
    on(keys.matrix,LV_EVENT_VALUE_CHANGED,handleKey);
    const char* accepted=lv_textarea_get_accepted_chars(target);
    keyPage(accepted && !std::strchr(accepted,'a') && !std::strchr(accepted,'A') ? InkKeys::Number : InkKeys::Lower);
    dockSize(false);
}
} // namespace

void keyboardDedicated(lv_obj_t* field) { lv_obj_add_flag(field,LV_OBJ_FLAG_USER_1); }
void keyboardAlternative(lv_obj_t* field,lv_obj_t* pad) {
    alternate_field=field; alternate_pad=pad;
    watch(field); watch(pad);
}
void keyboardClose() {
    if (alternate_field==keys.target && live(alternate_pad)) lv_obj_clear_flag(alternate_pad,LV_OBJ_FLAG_HIDDEN);
    if (live(keys.root)) { lv_obj_set_height(keys.root,keys.original_height); lv_obj_remove_event_cb(keys.root,watchDelete); }
    if (live(keys.target) && keys.target!=alternate_field) lv_obj_remove_event_cb(keys.target,watchDelete);
    if (live(keys.panel)) lv_obj_del(keys.panel);
    keys=KeyDock{};
}
void keyboardSync() {
    if (modalOpen()) { keyboardClose(); return; }
    lv_obj_t* f=focused();
    // A dock must never outlive a page/field or cross a lock-screen transition.
    if (keys.panel && (!live(keys.target) || rootFor(keys.target)!=keys.root ||
        lv_obj_get_screen(keys.panel)!=lv_scr_act())) keyboardClose();
    if (!eligible(f)) {
        // Keep the existing dock when a non-text action gets focus; a subsequent
        // text field changes ownership. Restricted numeric fields have their own pad.
        if (live(f) && lv_obj_check_type(f,&lv_textarea_class)) keyboardClose();
        return;
    }
    lv_obj_t* root=rootFor(f);
    if (!root || root==keys.panel) return;
    if (keys.panel && keys.target==f) return;
    bool full=keys.full;
    keyboardClose();
    makeDock(f,root);
    if (full && keys.panel) dockSize(true);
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
    keyboardClose();
    s_modal.group = lv_group_create();
    lv_group_set_default(s_modal.group);
    if (s_keypad) lv_indev_set_group(s_keypad, s_modal.group);

    // Opaque paper sheet: no distracting underlying text or PIN widgets.
    s_modal.shade = lv_obj_create(lv_layer_top());
    plain(s_modal.shade);
    lv_obj_set_style_bg_color(s_modal.shade, theme::paper(), 0);
    lv_obj_set_style_bg_opa(s_modal.shade, LV_OPA_COVER, 0);
    lv_obj_set_size(s_modal.shade, kScreenW, kScreenH);
    lv_obj_add_flag(s_modal.shade, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(s_modal.shade, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t* box = lv_obj_create(s_modal.shade);
    lv_obj_remove_style_all(box);
    lv_obj_set_style_bg_color(box, theme::paper(), 0);
    lv_obj_set_style_bg_opa(box, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(box, theme::ink(), 0);
    lv_obj_set_style_border_width(box, 2, 0);
    lv_obj_set_style_radius(box, 6, 0);
    lv_obj_set_style_pad_all(box, 10, 0);
    lv_obj_set_style_pad_row(box, 7, 0);
    lv_obj_set_style_text_color(box, theme::ink(), 0);
    lv_obj_set_width(box, kScreenW - 16);
    lv_obj_set_height(box, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(box, kScreenH - kBarH - 16, 0);
    lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
    lv_obj_align(box, LV_ALIGN_CENTER, 0, kBarH / 2);

    constexpr lv_coord_t textWidth=kScreenW-16-24;
    auto* titleFont=theme::kFontTitle;
    const auto titleText=text::foldForFont(title);
    if(lv_txt_get_width(titleText.c_str(),titleText.size(),titleFont,0,LV_TEXT_FLAG_NONE)>textWidth)
        titleFont=theme::kFontEmphasis;
    if(lv_txt_get_width(titleText.c_str(),titleText.size(),titleFont,0,LV_TEXT_FLAG_NONE)>textWidth)
        titleFont=theme::fontFor(theme::selectedFontPack(),theme::FontRole::Emphasis,1);
    lv_obj_t* t=rawLabel(box,title,titleFont);
    lv_obj_set_width(t,LV_PCT(100));lv_label_set_long_mode(t,LV_LABEL_LONG_WRAP);
    if (!body.empty()) {
        // Keep confirmation and cancellation in the viewport at every
        // text size. Prefer the selected text strike, then smaller native
        // sizes; genuinely long instructions scroll separately.
        lv_point_t ts{};
        lv_txt_get_size(&ts,titleText.c_str(),titleFont,0,0,textWidth,LV_TEXT_FLAG_NONE);
        const lv_coord_t limit=kScreenH-kBarH-16-24-ts.y-14-49;
        const std::string bodyText=text::foldForFont(body);
        const lv_font_t* alternatives[]={theme::kFontBody,
            theme::fontFor(theme::selectedFontPack(),theme::FontRole::Body,1),
            theme::fontFor(theme::selectedFontPack(),theme::FontRole::Small,1),
            theme::fontFor(theme::selectedFontPack(),theme::FontRole::Body,0)};
        const lv_font_t* font=alternatives[3];
        lv_point_t bs{};
        for(auto* candidate:alternatives) {
            lv_txt_get_size(&bs,bodyText.c_str(),candidate,0,0,textWidth,LV_TEXT_FLAG_NONE);
            font=candidate;if(bs.y<=limit)break;
        }
        auto* scroll=lv_obj_create(box);plain(scroll);
        lv_obj_set_flex_flow(scroll,LV_FLEX_FLOW_COLUMN);
        lv_obj_set_size(scroll,LV_PCT(100),LV_SIZE_CONTENT);
        lv_obj_set_style_max_height(scroll,limit,0);
        lv_obj_set_scroll_dir(scroll,LV_DIR_VER);
        lv_obj_set_scrollbar_mode(scroll,LV_SCROLLBAR_MODE_AUTO);
        auto* b=rawLabel(scroll,body,font);lv_obj_set_width(b,LV_PCT(100));
        lv_label_set_long_mode(b,LV_LABEL_LONG_WRAP);
    }
    return box;
}

void finishModal() {
    lv_group_set_default(s_page_group);  // pages built later go to their own group
}

}  // namespace

void confirm(const std::string& title, const std::string& body, const char* ok, Fn on_ok, const char* cancel) {
    lv_obj_t* box = modalBox(title, body);
    auto* btns=buttonRow(box);
    lv_obj_set_style_pad_all(btns,0,0);
    lv_obj_set_style_pad_column(btns,6,0);
    lv_obj_set_flex_flow(btns,LV_FLEX_FLOW_ROW);
    lv_obj_set_height(btns,38);
    auto make=[btns](const char* label,Fn action,bool primary) {
        auto* b=button(btns,label,std::move(action),primary);
        lv_obj_set_size(b,96,36);
        lv_obj_set_style_pad_all(b,0,0);
        const lv_font_t* font=theme::kFontEmphasis;
        if(lv_txt_get_width(label,std::strlen(label),font,0,LV_TEXT_FLAG_NONE)>90)
            font=theme::fontFor(theme::selectedFontPack(),theme::FontRole::Emphasis,1);
        if(lv_txt_get_width(label,std::strlen(label),font,0,LV_TEXT_FLAG_NONE)>90)
            font=theme::fontFor(theme::selectedFontPack(),theme::FontRole::Body,0);
        lv_obj_set_style_text_font(b,font,0);
    };
    make(cancel,[]{later(closeModal);},false);
    make(ok,[on_ok]{later([on_ok]{closeModal();if(on_ok)on_ok();});},true);
    finishModal();
}

void notice(const std::string& title,const std::string& body){
    auto* box=modalBox(title,body);
    auto* btns=buttonRow(box);
    auto* b=button(btns,TR("OK"),[]{later(closeModal);},true);
    lv_obj_set_height(b,36);
    finishModal();
}
void quickPanel(const std::string& title,const std::vector<QuickTile>& tiles,uint8_t volume,Fn down,Fn up,uint8_t light,Fn dim,Fn brighten){
    auto* box=modalBox(title,"");
    lv_obj_clean(box);lv_obj_set_layout(box,0);
    lv_obj_set_style_max_height(box,kScreenH,0);lv_obj_set_size(box,kScreenW,kScreenH);
    lv_obj_set_style_pad_all(box,0,0);lv_obj_set_style_border_width(box,0,0);
    lv_obj_set_style_radius(box,0,0);lv_obj_align(box,LV_ALIGN_CENTER,0,0);
    lv_obj_clear_flag(box,LV_OBJ_FLAG_SCROLLABLE);
    auto* heading=rawLabel(box,title,theme::fontFor(theme::selectedFontPack(),theme::FontRole::Emphasis,1));
    lv_obj_align(heading,LV_ALIGN_TOP_LEFT,8,10);
    auto* close=button(box,TR("Close"),[]{later(closeModal);});lv_obj_set_size(close,68,31);lv_obj_set_pos(close,166,4);
    auto action=[](Fn f){return [f]{if(f)later([f]{closeModal();f();});};};
    auto icon=[](lv_obj_t* parent,const std::string& glyph){
        auto* ic=lv_label_create(parent);lv_obj_remove_style_all(ic);lv_obj_set_style_text_font(ic,theme::kFontRadioIcons,0);
        lv_label_set_text(ic,glyph.c_str());return ic;
    };
    for(unsigned i=0;i<tiles.size()&&i<9;++i){
        const auto& t=tiles[i];auto* b=button(box,"",action(t.toggle),t.selected);
        lv_obj_clean(b);lv_obj_set_size(b,73,55);lv_obj_set_pos(b,6+77*(i%3),40+59*(i/3));lv_obj_set_style_pad_all(b,0,0);
        auto* ic=icon(b,t.icon);lv_obj_align(ic,LV_ALIGN_TOP_MID,0,3);
        auto* label=rawLabel(b,t.label,theme::kFontStatus);lv_obj_set_size(label,69,15);
        lv_obj_set_style_text_align(label,LV_TEXT_ALIGN_CENTER,0);lv_label_set_long_mode(label,LV_LABEL_LONG_CLIP);
        lv_obj_align(label,LV_ALIGN_BOTTOM_MID,0,-1);
        if(t.selected){lv_obj_set_style_bg_color(b,theme::ink(),0);lv_obj_set_style_text_color(ic,theme::paper(),0);lv_obj_set_style_text_color(label,theme::paper(),0);}
        if(!t.toggle){lv_obj_add_state(b,LV_STATE_DISABLED);lv_group_remove_obj(b);}
    }
    auto control=[&](int y,const char* name,const std::string& value,const char* minus,const char* plus,Fn dec,Fn inc){
        auto* band=lv_obj_create(box);plain(band);lv_obj_set_size(band,228,48);lv_obj_set_pos(band,6,y);
        lv_obj_set_style_border_width(band,1,0);lv_obj_set_style_border_color(band,theme::ink(),0);
        lv_obj_set_style_radius(band,5,0);lv_obj_clear_flag(band,LV_OBJ_FLAG_SCROLLABLE);
        auto* nameLabel=rawLabel(band,name,theme::kFontStatus);lv_obj_align(nameLabel,LV_ALIGN_TOP_MID,0,3);
        auto* val=rawLabel(band,value,theme::kFontEmphasis);lv_obj_align(val,LV_ALIGN_BOTTOM_MID,0,-3);
        auto key=[&](int x,const char* glyph,Fn fn){auto* b=button(band,"",action(fn));lv_obj_clean(b);lv_obj_set_size(b,52,42);lv_obj_set_pos(b,x,2);lv_obj_set_style_pad_all(b,0,0);lv_obj_center(icon(b,glyph));if(!fn){lv_obj_add_state(b,LV_STATE_DISABLED);lv_group_remove_obj(b);}};
        key(2,minus,dec);key(172,plus,inc);
    };
    control(218,TR("Volume"),std::to_string(volume)+"%","\xee\x85\x82","\xee\x85\x81",down,up);
    control(270,TR("Screen light"),std::to_string(light)+"/3","\xee\x85\x84","\xee\x85\x83",dim,brighten);
    finishModal();
}

void choose(const std::string& title, const std::vector<std::pair<std::string, Fn>>& options) {
    lv_obj_t* box = modalBox(title, "");
    lv_obj_t* list = lv_obj_create(box);
    plain(list);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_height(list, LV_SIZE_CONTENT);
    lv_obj_set_style_max_height(list, 176, 0);
    lv_obj_set_scroll_dir(list,LV_DIR_VER);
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
    button(btns, TR("Cancel"), [] { later(closeModal); });
    finishModal();
}

// ---------------------------------------------------------------- focus

void setKeypad(lv_indev_t* kp) { s_keypad = kp; }

lv_group_t* newPageGroup() {
    keyboardClose();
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
