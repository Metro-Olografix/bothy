// ChatList — the bubbles of a conversation or a room, for a 1-bit e-paper list that somebody is reading.
//
// Every publication of the backend used to rebuild the list and jump to its last line, also when only a tick had
// changed or while the reader was looking at older messages. Here:
//  - a change of the small line only (time, delivery) is written in place;
//  - a reader at the bottom follows new messages; anywhere else the message at the top of the view stays where it is;
//  - the position survives a rebuild of the page (detach / attach with the same key).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "Widgets.h"
#include "lvgl.h"

namespace bothy::ui {

struct ChatItem {
    uint32_t id = 0;
    bool outgoing = false;
    std::string nick;  // rooms: who wrote it, empty = none
    std::string body;
    std::string meta;  // "14:05 - delivered"
    w::Fn on_click;    // empty = not tappable
};

class ChatList {
public:
    struct State {
        bool loading = false;
        bool older = false, newer = false;  // stored messages before / after these
        const char* empty = "No messages yet.";
    };

    // `box` = an empty scrollable column. The same key as before keeps the reading position.
    void attach(lv_obj_t* box, const std::string& key);
    void detach();           // before the widgets are deleted
    void forget() { key_.clear(); }  // the next attach starts at the newest message
    bool attached() const { return box_ != nullptr; }

    void show(std::vector<ChatItem> items, const State& st);
    void toNewest() { follow_ = true; page_dir_ = 0; }  // the next show() ends at the last message (one was just sent)
    void paging(int dir) { page_dir_ = dir; }  // the next show() is the window before (-1) or after (+1) this one
    // The reader is at the newest message (and new ones may move the list); not while another window is on its way.
    bool follows() const { return follow_ && page_dir_ == 0; }

private:
    struct Shown {
        ChatItem item;
        lv_obj_t* line;
        std::vector<lv_obj_t*> labels;  // nick, body, meta
    };
    struct Anchor {
        uint32_t id;
        lv_coord_t y;  // top of the bubble relative to the view
    };
    bool atBottom() const;
    void toBottom();
    void fill(std::vector<ChatItem> items, const State& st);
    void remember();
    void restore();
    Shown bubble(const ChatItem& item);
    static lv_coord_t widthOf(const ChatItem& item);

    lv_obj_t* box_ = nullptr;
    std::string key_;
    std::vector<Shown> shown_;
    std::vector<Anchor> anchors_;  // the bubbles in view, topmost first
    State state_;
    bool follow_ = true;
    bool building_ = false;  // scroll events of our own rebuild do not move the reader
    int page_dir_ = 0;
};

}  // namespace bothy::ui
