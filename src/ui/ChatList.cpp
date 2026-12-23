#include "ChatList.h"

#include <algorithm>
#include <utility>

#include "Shell.h"
#include "Theme.h"

namespace bothy::ui {

namespace {
constexpr lv_coord_t kTextW = 172;

lv_coord_t textWidth(const std::string& t, const lv_font_t* font) {
    if (t.empty()) return 0;
    lv_point_t sz;
    lv_txt_get_size(&sz, t.c_str(), font, 0, 0, kTextW, LV_TEXT_FLAG_NONE);
    return sz.x;
}
}  // namespace

lv_coord_t ChatList::widthOf(const ChatItem& i) {
    return std::max({textWidth(i.body, theme::kFontBody), textWidth(i.nick, theme::kFontSmall),
                     textWidth(i.meta, theme::kFontSmall)}) + 2;
}

void ChatList::attach(lv_obj_t* box, const std::string& key) {
    box_ = box;
    shown_.clear();
    if (key != key_) {
        key_ = key;
        anchors_.clear();
        follow_ = true;
        page_dir_ = 0;
    }
    lv_obj_set_style_pad_all(box, 4, 0);
    lv_obj_set_style_pad_row(box, 6, 0);
    w::on(box, LV_EVENT_SCROLL, [this, box] {
        if (box_ == box && !building_) follow_ = atBottom() && !state_.newer;
    });
    // The compose box grows while a long text is typed: a reader at the bottom stays there.
    w::on(box, LV_EVENT_SIZE_CHANGED, [this, box] {
        if (box_ == box && !building_ && follow_ && !shown_.empty() && !atBottom()) {
            toBottom();
            shell::screenChanged();
        }
    });
}

void ChatList::detach() {
    if (!box_) return;
    remember();
    box_ = nullptr;
    shown_.clear();
}

bool ChatList::atBottom() const { return !box_ || lv_obj_get_scroll_bottom(box_) <= 4; }

void ChatList::toBottom() { lv_obj_scroll_by(box_, 0, -lv_obj_get_scroll_bottom(box_), LV_ANIM_OFF); }

void ChatList::remember() {
    if (!box_ || shown_.empty()) return;  // nothing shown yet: what was remembered before still counts
    lv_obj_update_layout(box_);
    anchors_.clear();
    const lv_coord_t top = box_->coords.y1, bottom = box_->coords.y2;
    for (const auto& s : shown_)
        if (s.line->coords.y2 >= top && s.line->coords.y1 <= bottom)
            anchors_.push_back({s.item.id, lv_coord_t(s.line->coords.y1 - top)});
}

void ChatList::restore() {
    lv_obj_update_layout(box_);
    if (!shown_.empty()) {
        if (follow_ && page_dir_ == 0) {
            toBottom();
        } else {
            bool found = false;
            for (const auto& a : anchors_) {
                for (const auto& s : shown_)
                    if (s.item.id == a.id) {
                        const lv_coord_t now = s.line->coords.y1 - box_->coords.y1;
                        lv_obj_scroll_by_bounded(box_, 0, a.y - now, LV_ANIM_OFF);
                        found = true;
                        break;
                    }
                if (found) break;
            }
            // A window that shares nothing with the last one: start at the end the reader comes from.
            if (!found && page_dir_ <= 0) toBottom();
            follow_ = atBottom() && !state_.newer;
        }
    }
    page_dir_ = 0;
}

void ChatList::show(std::vector<ChatItem> items, const State& st) {
    if (!box_) return;
    const uint32_t before = w::layoutSignature(box_);
    fill(std::move(items), st);
    // Bubbles moved: until the panel shows it, a tap is aimed at the old picture (TouchGate).
    if (w::layoutSignature(box_) != before) shell::screenChanged();
}

void ChatList::fill(std::vector<ChatItem> items, const State& st) {
    bool same = items.size() == shown_.size() && !shown_.empty() && st.loading == state_.loading &&
                st.older == state_.older && st.newer == state_.newer;
    for (size_t i = 0; same && i < items.size(); ++i) {
        const ChatItem& a = items[i];
        const ChatItem& b = shown_[i].item;
        same = a.id == b.id && a.outgoing == b.outgoing && a.body == b.body && a.nick == b.nick &&
               bool(a.on_click) == bool(b.on_click);
    }
    if (same) {
        for (size_t i = 0; i < items.size(); ++i) {
            Shown& s = shown_[i];
            if (items[i].meta != s.item.meta) {
                const lv_coord_t width = widthOf(items[i]);
                for (lv_obj_t* l : s.labels) lv_obj_set_width(l, width);
                lv_label_set_text(s.labels.back(), items[i].meta.c_str());
            }
            s.item = std::move(items[i]);
        }
        if (follow_ && page_dir_ == 0) restore();
        return;
    }

    building_ = true;
    remember();
    lv_obj_clean(box_);
    shown_.clear();
    state_ = st;
    if (st.older) w::label(box_, "Hold BOOT: older messages", theme::kFontSmall);
    for (const auto& i : items) shown_.push_back(bubble(i));
    if (st.newer) w::label(box_, "Press BOOT: newer messages", theme::kFontSmall);
    if (items.empty()) w::label(box_, st.loading ? "Loading messages..." : st.empty, theme::kFontSmall);
    restore();
    building_ = false;
}

ChatList::Shown ChatList::bubble(const ChatItem& item) {
    lv_obj_t* line = lv_obj_create(box_);
    lv_obj_remove_style_all(line);
    lv_obj_set_size(line, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(line, item.outgoing ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                          LV_FLEX_ALIGN_START);
    lv_obj_clear_flag(line, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

    lv_obj_t* b = lv_obj_create(line);
    lv_obj_remove_style_all(b);
    lv_obj_set_style_border_color(b, theme::ink(), 0);
    lv_obj_set_style_border_width(b, item.outgoing ? 2 : 1, 0);
    lv_obj_set_style_radius(b, 6, 0);
    lv_obj_set_style_pad_all(b, 4, 0);
    lv_obj_set_style_pad_row(b, 1, 0);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);
    if (item.on_click) {
        lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
        w::onClick(b, item.on_click);
    }

    Shown s{item, line, {}};
    const lv_coord_t width = widthOf(item);
    auto add = [&](const std::string& t, const lv_font_t* font) {
        lv_obj_t* l = lv_label_create(b);
        lv_obj_remove_style_all(l);
        lv_obj_set_style_text_font(l, font, 0);
        lv_label_set_long_mode(l, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(l, width);
        lv_label_set_text(l, t.c_str());
        s.labels.push_back(l);
        return l;
    };
    if (!item.nick.empty()) {
        lv_obj_t* n = add(item.nick, theme::kFontSmall);
        lv_obj_set_style_text_decor(n, LV_TEXT_DECOR_UNDERLINE, 0);
        lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
    }
    add(item.body, theme::kFontBody);
    lv_obj_set_style_text_align(add(item.meta, theme::kFontSmall),
                                item.outgoing ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
    return s;
}

}  // namespace bothy::ui
