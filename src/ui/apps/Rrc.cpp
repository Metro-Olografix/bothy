// Rooms: Reticulum Relay Chat (RRC, D31), its own app as the owner chose. One hub at a time (the core's session),
// its rooms, the hub's room list, and room chat. Messages stay the place for one-to-one LXMF.
//
// Pages: Home (session, joined rooms) → Room (lines + compose), Directory (the hub's /list), Join (by name),
// Hub (connect / bookmark hubs, nickname, disconnect). Everything goes through Backend's rrc* calls; the backend
// fills model.rrc.
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>

#include "../ChatList.h"
#include "../Shell.h"
#include "../Text.h"
#include "../Theme.h"
#include "../Widgets.h"
#include "Apps.h"

namespace bothy::ui::apps {

namespace {

using namespace bothy::model;

enum PageKind { kHome, kRoom, kDirectory, kJoin, kHub };

constexpr size_t kShownLines = 30;  // older lines stay in the store (RAM is for the radio stacks)

const char* phaseText(RrcPhase p) {
    switch (p) {
        case RrcPhase::Off: return "not connected";
        case RrcPhase::Finding: return "finding hub";
        case RrcPhase::Connecting: return "connecting";
        case RrcPhase::Identifying: return "identifying";
        case RrcPhase::Greeting: return "waiting for hub";
        case RrcPhase::Online: return "connected";
        case RrcPhase::Recovering: return "reconnecting";
    }
    return "";
}

const char* roomStateText(RrcRoomState s) {
    switch (s) {
        case RrcRoomState::Saved: return "not joined";
        case RrcRoomState::Joining: return "joining";
        case RrcRoomState::Joined: return "";
        case RrcRoomState::Leaving: return "leaving";
        case RrcRoomState::Recovering: return "rejoining";
        case RrcRoomState::NeedsKey: return "needs a key";
        case RrcRoomState::Error: return "join failed";
        case RrcRoomState::Available: return "not joined";
    }
    return "";
}

const char* lineStateText(Delivery d) {
    switch (d) {
        case Delivery::Sending: return "sending";
        case Delivery::Sent: return "sent " LV_SYMBOL_OK;
        case Delivery::Delivered: return "in the room " LV_SYMBOL_OK LV_SYMBOL_OK;  // the hub confirmed it
        case Delivery::Failed: return LV_SYMBOL_WARNING " not sent";
        default: return "";
    }
}

// "nick / 1a2b3c4d5e6f" → "nick": the id suffix is only needed when two people share a nickname, and the
// details are one tap away in a later step. Keeps lines short on a 240 px screen.
std::string shortNick(const std::string& nick) {
    const size_t cut = nick.find(" / ");
    return cut == std::string::npos ? nick : nick.substr(0, cut);
}

std::string hubTitle(const Rrc& r) {
    if (!r.hub_name.empty()) return r.hub_name;
    return r.hub.empty() ? std::string("No hub") : "Hub " + text::shortHash(r.hub);
}

class Rooms final : public PagedApp {
public:
    const char* id() const override { return "rrc"; }
    const char* name() const override { return "Rooms"; }
    const char* icon() const override { return LV_SYMBOL_COPY; }  // LIST is Contacts
    char shortcut() const override { return 'r'; }
    uint32_t badge() const override { return shell::model().rrc.unreadTotal(); }

    void onStop() override {
        shell::backend().rrcOpenRoom("");
        PagedApp::onStop();
    }

    void onChange(const Change& c) override {
        if (!isOpen()) return;
        const int page = top().kind;
        if (page == kRoom) {
            if (c.what == Change::RrcLines) lines_dirty_ = true;
            if (c.what == Change::Rrc) {
                takeBackRefused();
                updateRoomStatus();
            }
            return;
        }
        if (c.what == Change::Rrc) invalidate();
    }

    void tick(uint32_t now_ms) override {
        PagedApp::tick(now_ms);
        if (!isOpen() || top().kind != kRoom || !chat_.attached()) return;
        if (lines_dirty_ && !w::pointerDown()) fillLines();
        if (chat_.follows() != followed_) {
            followed_ = chat_.follows();
            shell::backend().historyAtNewest(followed_);
        }
    }
    void onScrollEdge(int dir) override {
        if (top().kind == kRoom && shell::backend().historyPage(dir)) chat_.paging(dir);
    }

    bool onKey(uint32_t k) override {
        if (top().kind == kJoin && join_name_ && k == LV_KEY_ENTER) {
            joinTyped();
            return true;
        }
        if (top().kind == kHub && nick_) {
            if (k == LV_KEY_ENTER && w::focused() == nick_) {
                saveNick();
                return true;
            }
            // Typing anywhere on the Hub page goes to the nickname field (not to app shortcuts).
            if (((k >= 0x20 && k < 0x7F) || k == LV_KEY_BACKSPACE) && w::focused() != nick_) lv_group_focus_obj(nick_);
            return false;
        }
        if (top().kind == kJoin && join_name_ && ((k >= 0x20 && k < 0x7F) || k == LV_KEY_BACKSPACE) &&
            w::focused() != join_name_)
            lv_group_focus_obj(join_name_);
        if (top().kind != kRoom || !compose_) return false;
        if (k == LV_KEY_ENTER && w::focused() == compose_) {
            send();
            return true;
        }
        // Typing anywhere on the room page goes to the compose box.
        if (k >= 0x20 && k < 0x7F && w::focused() != compose_) lv_group_focus_obj(compose_);
        return false;
    }

    bool onAction() override {
        switch (top().kind) {
            case kRoom: send(); return true;
            case kHome: push(shell::model().rrc.online() ? kDirectory : kHub); return true;
            case kDirectory: shell::backend().rrcDirectory(); return true;
            case kJoin: joinTyped(); return true;
            default: return false;
        }
    }

protected:
    void build(lv_obj_t* root, const Page& p) override {
        compose_ = nullptr;
        status_ = nullptr;
        join_name_ = nullptr;
        nick_ = nullptr;
        // Only the room page keeps the core's history window; any other page gives it back (LXMF threads use it).
        if (p.kind != kRoom) shell::backend().rrcOpenRoom("");
        // A field's draft lives while its page is on top; another page starts the next edit afresh.
        if (p.kind != kHub) nick_editing_ = false;
        if (p.kind != kJoin) join_draft_.clear();
        takeBackRefused();
        lv_obj_t* pg = w::page(root);
        switch (p.kind) {
            case kHome: buildHome(pg); break;
            case kRoom: buildRoom(pg); break;
            case kDirectory: buildDirectory(pg); break;
            case kJoin: buildJoin(pg); break;
            case kHub: buildHub(pg); break;
        }
    }

    // Text being typed survives a page rebuild (the page is rebuilt whenever model.rrc changes).
    void leaving(const Page& p) override {
        if (p.kind == kRoom) {
            if (compose_) drafts_[room_key_] = lv_textarea_get_text(compose_);
            chat_.detach();
        }
        if (p.kind == kHub && nick_) nick_draft_ = lv_textarea_get_text(nick_);
        if (p.kind == kJoin && join_name_) join_draft_ = lv_textarea_get_text(join_name_);
    }

private:
    void openRoom(const std::string& name) {
        enterRoom(name);
        push(kRoom);
    }
    // The same name on another hub is another room: drafts and the reading position belong to hub + room.
    void enterRoom(const std::string& name) {
        room_ = name;
        room_key_ = shell::model().rrc.hub + "/" + name;
        chat_.forget();
    }

    // ------------------------------------------------------------ home
    void buildHome(lv_obj_t* pg) {
        const Rrc& r = shell::model().rrc;
        if (r.online()) w::header(pg, "Rooms", "All rooms", [this] { push(kDirectory); });
        else w::header(pg, "Rooms");
        body_ = w::scrollBody(pg);

        if (r.phase == RrcPhase::Off) {
            w::label(body_, "Not connected: Bothy connects only when you pick a hub (saves power).", theme::kFontSmall);
            buildHubRows(true);
            return;
        }
        std::string sub = std::string(phaseText(r.phase)) + " · as " + (r.nickname.empty() ? "?" : r.nickname);
        w::row(body_, hubTitle(r), sub, LV_SYMBOL_SETTINGS, [this] { push(kHub); });
        if (!r.notice.empty() && !r.online()) w::label(body_, r.notice, theme::kFontSmall);

        w::section(body_, "Your rooms");
        int n = 0;
        for (const auto& rm : r.rooms) {
            const std::string name = rm.name;
            std::string sub2 = rm.problem.empty() ? std::string(roomStateText(rm.state)) : rm.problem;
            if (sub2.empty()) sub2 = rm.topic;
            const bool rejoin = r.online() && rm.state == RrcRoomState::Saved;  // of an earlier session
            lv_obj_t* row = w::row(body_, "#" + name, sub2, "", [this, name, rejoin] {
                if (rejoin) shell::backend().rrcJoin(name, true);
                openRoom(name);
            });
            if (rm.unread && !rm.muted) {
                lv_obj_t* top_line = lv_obj_get_child(row, 0);
                w::tag(top_line, (std::to_string(rm.unread) + " new").c_str());
            }
            ++n;
        }
        if (!n)
            w::label(body_, r.online() ? "No rooms yet: open All rooms, or join one by name."
                                       : "Rooms come back when the hub answers.",
                     theme::kFontSmall);
        if (r.online()) w::row(body_, "Join a room by name", "", LV_SYMBOL_PLUS, [this] { push(kJoin); });
    }

    // Heard and saved hubs; tap = connect (or bookmark). `connect_first`: the tap connects without asking.
    void buildHubRows(bool connect_first) {
        const Rrc& r = shell::model().rrc;
        w::section(body_, "Hubs");
        for (const auto& h : r.hubs) {
            const RrcHub hub = h;
            std::string sub = hub.route.empty() ? std::string("no path yet") : hub.route + " · " +
                                                                                  std::to_string(hub.hops) + " hops";
            if (hub.saved) sub += " · saved";
            const std::string name = hub.name.empty() ? "Hub " + text::shortHash(hub.address) : hub.name;
            w::row(body_, name, sub, hub.active ? LV_SYMBOL_OK : "", [hub, name, connect_first] {
                if (connect_first && !hub.active) {
                    shell::backend().rrcConnect(hub.address);
                    return;
                }
                std::vector<std::pair<std::string, w::Fn>> opts;
                if (!hub.active) opts.push_back({"Connect", [hub] { shell::backend().rrcConnect(hub.address); }});
                opts.push_back({hub.saved ? "Forget hub" : "Save hub",
                                [hub] { shell::backend().rrcSaveHub(hub.address, !hub.saved); }});
                w::choose(name, opts);
            });
        }
        if (r.hubs.empty())
            w::label(body_, "No hub heard yet. Hubs announce themselves on the mesh; wait a few minutes.",
                     theme::kFontSmall);
    }

    // ------------------------------------------------------------ room
    void buildRoom(lv_obj_t* pg) {
        shell::backend().rrcOpenRoom(room_);
        w::header(pg, "#" + room_, "More", [this] {
            const std::string name = room_;
            w::choose("#" + name,
                      {{"Clear history",
                        [name] {
                            // D41: the lines are files in flash; a room that got slow is emptied here.
                            w::confirm("Clear #" + name + "?",
                                       "Its messages are removed from this device. The hub and the others keep theirs.",
                                       "Clear", [name] { shell::backend().rrcClearHistory(name); });
                        }},
                       {"Leave room", [this, name] {
                            w::confirm("Leave #" + name + "?", "You stop receiving its messages. Its history stays here.",
                                       "Leave", [this, name] {
                                           shell::backend().rrcJoin(name, false);
                                           onBack();
                                       });
                        }}});
        });
        status_ = w::label(pg, "", theme::kFontSmall, false);
        lv_obj_set_style_border_width(status_, 1, 0);
        lv_obj_set_style_border_side(status_, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_color(status_, theme::ink(), 0);

        chat_.attach(w::scrollBody(pg), room_key_);
        fillLines();

        lv_obj_t* bar = lv_obj_create(pg);
        lv_obj_remove_style_all(bar);
        lv_obj_set_size(bar, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_border_width(bar, 2, 0);
        lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_TOP, 0);
        lv_obj_set_style_border_color(bar, theme::ink(), 0);
        lv_obj_set_style_pad_all(bar, 3, 0);
        lv_obj_set_style_pad_column(bar, 3, 0);
        lv_obj_set_flex_flow(bar, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
        lv_obj_clear_flag(bar, LV_OBJ_FLAG_SCROLLABLE);
        compose_ = w::textarea(bar, "Message", false);
        lv_obj_set_flex_grow(compose_, 1);
        lv_obj_set_width(compose_, 10);
        lv_obj_set_height(compose_, LV_SIZE_CONTENT);
        lv_obj_set_style_max_height(compose_, 52, 0);
        lv_textarea_set_text(compose_, drafts_[room_key_].c_str());
        w::on(compose_, LV_EVENT_VALUE_CHANGED, [this] { updateRoomStatus(); });
        w::button(bar, LV_SYMBOL_RIGHT, [this] { ordered([this] { send(); }); }, true);
        updateRoomStatus();
        lv_group_focus_obj(compose_);
    }

    // One line under the header: why sending would not work right now, else the byte budget once it matters.
    void updateRoomStatus() {
        if (!status_) return;
        const Rrc& r = shell::model().rrc;
        const RrcRoom* rm = r.room(room_);
        const size_t used = compose_ ? std::strlen(lv_textarea_get_text(compose_)) : 0;
        std::string s;
        if (!r.online()) s = std::string("Hub ") + phaseText(r.phase) + ": cannot send now";
        else if (!rm || rm->state != RrcRoomState::Joined)
            s = rm && !rm->problem.empty() ? rm->problem
                : rm ? std::string("Room ") + roomStateText(rm->state) : std::string("Not joined");
        else if (r.sending) s = "Sending...";
        else if (used * 5 >= size_t(r.body_limit) * 4)
            s = std::to_string(used) + "/" + std::to_string(r.body_limit) + " bytes";
        else s = rm->topic.empty() ? hubTitle(r) : rm->topic;
        lv_label_set_text(status_, s.c_str());
    }

    void fillLines() {
        lines_dirty_ = false;
        const Rrc& r = shell::model().rrc;
        const int64_t now = shell::now();
        std::vector<ChatItem> items;
        ChatList::State st;
        st.empty = "No messages here yet.";
        st.loading = true;
        if (r.open_room == room_) {
            st.loading = r.lines_loading;
            st.older = r.older;
            st.newer = r.newer;
            for (size_t i = r.lines.size() > kShownLines ? r.lines.size() - kShownLines : 0; i < r.lines.size(); ++i) {
                const RrcLine& l = r.lines[i];
                ChatItem it;
                it.id = l.id;
                it.outgoing = l.outgoing;
                if (!l.outgoing) it.nick = text::foldForFont(shortNick(l.nick));  // outgoing ones are yours
                it.body = text::foldForFont(l.text);
                it.meta = text::shortTime(l.time, now);
                if (l.outgoing) it.meta += std::string(" - ") + lineStateText(l.state);
                items.push_back(std::move(it));
            }
        }
        chat_.show(std::move(items), st);
        updateRoomStatus();
    }

    // The bridge took a message and could not send it after all: the text goes back where it was typed.
    void takeBackRefused() {
        const Rrc& r = shell::model().rrc;
        if (r.send_refused == refused_seen_) {
            if (!r.sending) sent_text_.clear();
            return;
        }
        refused_seen_ = r.send_refused;
        if (sent_text_.empty()) return;
        const bool here = compose_ && isOpen() && top().kind == kRoom && room_key_ == sent_key_;
        std::string typed = here ? lv_textarea_get_text(compose_) : drafts_[sent_key_];
        const std::string all = typed.empty() ? sent_text_ : sent_text_ + "\n" + typed;
        drafts_[sent_key_] = all;
        if (here) lv_textarea_set_text(compose_, all.c_str());
        sent_text_.clear();
        shell::toast(LV_SYMBOL_WARNING " Not sent, text kept", r.send_error);
    }

    void send() {
        if (top().kind != kRoom || !compose_) return;
        std::string txt = lv_textarea_get_text(compose_);
        while (!txt.empty() && (txt.back() == '\n' || txt.back() == ' ')) txt.pop_back();
        if (txt.empty()) return;
        const Rrc& r = shell::model().rrc;
        const RrcRoom* rm = r.room(room_);
        if (!r.online()) {
            shell::toast("Not sent", std::string("Hub ") + phaseText(r.phase));
            return;
        }
        if (!rm || rm->state != RrcRoomState::Joined) {
            const std::string name = room_;
            w::confirm("Join #" + name + "?", "You need to be in the room to write in it.", "Join",
                       [name] { shell::backend().rrcJoin(name, true); });
            return;
        }
        if (r.sending) {
            shell::toast("Wait a moment", "The previous message is still on its way");
            return;
        }
        if (txt.size() > r.body_limit) {
            shell::toast("Too long", "This hub takes " + std::to_string(r.body_limit) + " bytes per message");
            return;
        }
        if (txt[0] == '/') {
            shell::toast("Not sent", "Hub commands (/...) are not supported here");
            return;
        }
        std::string why;
        if (!shell::backend().rrcSend(txt, why)) {
            shell::toast(LV_SYMBOL_WARNING " Not sent, text kept", why);
            return;
        }
        sent_text_ = txt;  // until it settles (takeBackRefused)
        sent_key_ = room_key_;
        drafts_.erase(room_key_);
        lv_textarea_set_text(compose_, "");
        chat_.toNewest();
        lines_dirty_ = true;
        updateRoomStatus();
    }

    // ------------------------------------------------------------ directory
    void buildDirectory(lv_obj_t* pg) {
        const Rrc& r = shell::model().rrc;
        w::header(pg, "All rooms", "Refresh", [] { shell::backend().rrcDirectory(); });
        body_ = w::scrollBody(pg);
        if (!r.online()) {
            w::label(body_, std::string("Hub ") + phaseText(r.phase) + ".", theme::kFontSmall);
            return;
        }
        if (r.directory_pending) w::label(body_, "Asking the hub...", theme::kFontSmall);
        else if (!r.directory_problem.empty())
            w::label(body_, LV_SYMBOL_WARNING " " + r.directory_problem, theme::kFontSmall);
        for (const auto& t : r.directory) {
            const std::string name = t.name;
            const RrcRoom* mine = r.room(name);
            const bool joined = mine && mine->state == RrcRoomState::Joined;
            w::row(body_, "#" + name, t.topic, joined ? LV_SYMBOL_OK : LV_SYMBOL_PLUS, [this, name, joined] {
                if (!joined) shell::backend().rrcJoin(name, true);
                openRoom(name);
            });
        }
        if (r.directory.empty() && !r.directory_pending && r.directory_problem.empty())
            w::label(body_, "The hub has not listed its rooms. Tap Refresh, or join one by name.", theme::kFontSmall);
    }

    // ------------------------------------------------------------ join by name
    void buildJoin(lv_obj_t* pg) {
        w::header(pg, "Join a room", "Join", [this] { ordered([this] { joinTyped(); }); });
        body_ = w::scrollBody(pg);
        lv_obj_set_style_pad_hor(body_, 4, 0);
        w::section(body_, "Room name");
        join_name_ = w::textarea(body_, "e.g. hut", true);
        lv_textarea_set_max_length(join_name_, 64);
        lv_textarea_set_text(join_name_, join_draft_.c_str());
        w::label(body_, "Rooms are created by the hub. A room the hub does not know may be created when you join.",
                 theme::kFontSmall);
        lv_group_focus_obj(join_name_);
    }

    void joinTyped() {
        if (top().kind != kJoin || !join_name_) return;
        // The core trims and lowercases room names ("HUT" is "hut"): the page must open under the same name.
        const std::string name = text::roomName(lv_textarea_get_text(join_name_));
        if (name.empty()) {
            shell::toast("Join a room", "Type its name first (at most 64 bytes)");
            return;
        }
        shell::backend().rrcJoin(name, true);
        enterRoom(name);
        replace(kRoom);
    }

    // ------------------------------------------------------------ hub and nickname
    void buildHub(lv_obj_t* pg) {
        const Rrc& r = shell::model().rrc;
        w::header(pg, "Hub", r.phase != RrcPhase::Off ? "Disconnect" : nullptr, [] {
            w::confirm("Disconnect?", "Leaves every room until you connect again. Bothy never connects to a hub by itself.",
                       "Disconnect", [] { shell::backend().rrcConnect(""); });
        });
        body_ = w::scrollBody(pg);
        if (r.phase != RrcPhase::Off) {
            std::string state = std::string(phaseText(r.phase));
            if (!r.notice.empty()) state += " · " + r.notice;
            w::row(body_, hubTitle(r), state, "", {});
        }
        lv_obj_set_style_pad_hor(body_, 2, 0);
        w::section(body_, "Nickname");
        lv_obj_t* row = lv_obj_create(body_);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_hor(row, 2, 0);
        lv_obj_set_style_pad_column(row, 4, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        nick_ = w::textarea(row, "Nickname", true);
        lv_textarea_set_max_length(nick_, 32);
        // While editing, keep the typed text; the current nickname only fills a fresh field.
        if (!nick_editing_) nick_draft_ = r.nickname;
        nick_editing_ = true;
        lv_textarea_set_text(nick_, nick_draft_.c_str());
        lv_obj_set_flex_grow(nick_, 1);
        lv_obj_set_width(nick_, 10);
        w::button(row, "Set", [this] { ordered([this] { saveNick(); }); });
        buildHubRows(false);
        lv_group_focus_obj(nick_);
    }

    void saveNick() {
        if (!nick_) return;
        const std::string n = lv_textarea_get_text(nick_);
        if (n.empty()) {
            shell::toast("Nickname", "It cannot be empty");
            return;
        }
        shell::backend().rrcNickname(n);
        shell::toast("Nickname", n);
    }

    std::string room_, room_key_;  // name, and hub + name
    std::string sent_text_, sent_key_;  // the message in flight and its room
    uint32_t refused_seen_ = 0;
    ChatList chat_;
    bool lines_dirty_ = false;
    bool followed_ = true;
    std::map<std::string, std::string> drafts_;  // by room_key_
    std::string nick_draft_, join_draft_;
    bool nick_editing_ = false;  // the Hub page's field holds the user's text, not model.rrc.nickname
    lv_obj_t* compose_ = nullptr;
    lv_obj_t* status_ = nullptr;
    lv_obj_t* join_name_ = nullptr;
    lv_obj_t* nick_ = nullptr;
};

}  // namespace

App* makeRooms() { return new Rooms(); }

}  // namespace bothy::ui::apps
