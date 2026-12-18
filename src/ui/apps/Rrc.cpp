#include "../I18n.h"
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

#include "../Shell.h"
#include "../Text.h"
#include "../Theme.h"
#include "../Widgets.h"
#include "Apps.h"

namespace bothy::ui::apps {

namespace {

using namespace bothy::model;

enum PageKind { kHome, kRoom, kDirectory, kJoin, kHub, kAddress };

constexpr lv_coord_t kBubbleTextW = 172;
constexpr size_t kShownLines = 30;  // older lines stay in the store (RAM is for the radio stacks)

const char* phaseText(RrcPhase p) {
    switch (p) {
        case RrcPhase::Off: return TR("not connected");
        case RrcPhase::Finding: return TR("finding hub");
        case RrcPhase::Connecting: return TR("connecting");
        case RrcPhase::Identifying: return TR("identifying");
        case RrcPhase::Greeting: return TR("waiting for hub");
        case RrcPhase::Online: return TR("connected");
        case RrcPhase::Recovering: return TR("reconnecting");
    }
    return "";
}

const char* roomStateText(RrcRoomState s) {
    switch (s) {
        case RrcRoomState::Saved: return TR("not joined");
        case RrcRoomState::Joining: return TR("joining");
        case RrcRoomState::Joined: return "";
        case RrcRoomState::Leaving: return TR("leaving");
        case RrcRoomState::Recovering: return TR("rejoining");
        case RrcRoomState::NeedsKey: return TR("needs a key");
        case RrcRoomState::Error: return TR("join failed");
        case RrcRoomState::Available: return TR("not joined");
    }
    return "";
}

const char* lineStateText(Delivery d) {
    switch (d) {
        case Delivery::Sending: return TR("sending");
        case Delivery::Sent: return LV_SYMBOL_OK;
        case Delivery::Delivered: return LV_SYMBOL_OK LV_SYMBOL_OK;  // the hub confirmed it
        case Delivery::Failed: return TR(LV_SYMBOL_WARNING " not sent");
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
    return r.hub.empty() ? std::string(TR("No hub")) : "Hub " + text::shortHash(r.hub);
}

class Rooms final : public PagedApp {
public:
    const char* id() const override { return "rrc"; }
    const char* name() const override { return TR("RRC Chat"); }
    const char* icon() const override { return LV_SYMBOL_COPY; }  // LIST is Contacts
    char shortcut() const override { return 'o'; }  // rOoms ('r' is Mesh)
    uint32_t badge() const override { return shell::model().rrc.unreadTotal(); }

    void onStop() override {
        shell::backend().rrcOpenRoom("");
        PagedApp::onStop();
    }

    void onChange(const Change& c) override {
        if (!isOpen()) return;
        const int page = top().kind;
        if (page == kRoom) {
            if (c.what == Change::RrcLines) fillLines();
            if (c.what == Change::Rrc) updateRoomStatus();
            return;
        }
        if (c.what == Change::Rrc) invalidate();
    }

    bool onKey(uint32_t k) override {
        if (top().kind == kAddress && address_ && k == LV_KEY_ENTER) { connectTyped(); return true; }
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
        lines_ = nullptr;
        status_ = nullptr;
        join_name_ = nullptr;
        nick_ = nullptr;
        address_ = nullptr;
        // Only the room page keeps the core's history window; any other page gives it back (LXMF threads use it).
        if (p.kind != kRoom) shell::backend().rrcOpenRoom("");
        // A field's draft lives while its page is on top; another page starts the next edit afresh.
        if (p.kind != kHub) nick_editing_ = false;
        if (p.kind != kJoin) join_draft_.clear();
        lv_obj_t* pg = w::page(root);
        switch (p.kind) {
            case kHome: buildHome(pg); break;
            case kRoom: buildRoom(pg); break;
            case kDirectory: buildDirectory(pg); break;
            case kJoin: buildJoin(pg); break;
            case kHub: buildHub(pg); break;
            case kAddress: buildAddress(pg); break;
        }
    }

    // Text being typed survives a page rebuild (the page is rebuilt whenever model.rrc changes).
    void leaving(const Page& p) override {
        if (p.kind == kRoom && compose_) drafts_[room_] = lv_textarea_get_text(compose_);
        if (p.kind == kHub && nick_) nick_draft_ = lv_textarea_get_text(nick_);
        if (p.kind == kJoin && join_name_) join_draft_ = lv_textarea_get_text(join_name_);
    }

private:
    void openRoom(const std::string& name) {
        room_ = name;
        push(kRoom);
    }

    // ------------------------------------------------------------ home
    void buildHome(lv_obj_t* pg) {
        const Rrc& r = shell::model().rrc;
        if (r.online()) w::header(pg, TR("RRC Chat"), TR("All rooms"), [this] { push(kDirectory); });
        else w::header(pg, TR("RRC Chat"));
        body_ = w::scrollBody(pg);

        if (r.phase == RrcPhase::Off) {
            w::label(body_, TR("Choose a hub or enter its address."), theme::kFontSmall);
            buildHubRows(true);
            return;
        }
        std::string sub = std::string(phaseText(r.phase)) + TR(" · as ") + (r.nickname.empty() ? "?" : r.nickname);
        w::row(body_, hubTitle(r), sub, LV_SYMBOL_SETTINGS, [this] { push(kHub); });
        if (!r.notice.empty() && !r.online()) w::label(body_, TR(r.notice.c_str()), theme::kFontSmall);

        w::section(body_, TR("Your rooms"));
        int n = 0;
        for (const auto& rm : r.rooms) {
            const std::string name = rm.name;
            std::string sub2 = rm.problem.empty() ? std::string(roomStateText(rm.state)) : TR(rm.problem.c_str());
            if (sub2.empty()) sub2 = rm.topic;
            lv_obj_t* row = w::row(body_, "#" + name, sub2, "", [this, name] { openRoom(name); });
            if (rm.unread && !rm.muted) {
                lv_obj_t* top_line = lv_obj_get_child(row, 0);
                w::tag(top_line, (std::to_string(rm.unread) + TR(" new")).c_str());
            }
            ++n;
        }
        if (!n)
            w::label(body_, r.online() ? TR("No rooms yet: open All rooms, or join one by name.")
                                       : TR("Rooms come back when the hub answers."),
                     theme::kFontSmall);
        if (r.online()) w::row(body_, TR("Join a room by name"), "", LV_SYMBOL_PLUS, [this] { push(kJoin); });
    }

    // Heard and saved hubs; tap = connect (or bookmark). `connect_first`: the tap connects without asking.
    void buildHubRows(bool connect_first) {
        const Rrc& r = shell::model().rrc;
        w::row(body_, TR("Connect by address"), TR("32 hex characters"), LV_SYMBOL_RIGHT, [this] { push(kAddress); });
        w::section(body_, TR("Available hubs"));
        for (const auto& h : r.hubs) {
            const RrcHub hub = h;
            std::string sub = hub.route.empty() ? std::string(TR("no path yet")) : hub.route + " · " +
                                                                                  std::to_string(hub.hops) + TR(" hops");
            if (hub.saved) sub += TR(" · saved");
            const std::string name = hub.name.empty() ? "Hub " + text::shortHash(hub.address) : hub.name;
            w::row(body_, name, sub, hub.active ? LV_SYMBOL_OK : "", [hub, name, connect_first] {
                if (connect_first && !hub.active) {
                    shell::backend().rrcConnect(hub.address);
                    return;
                }
                std::vector<std::pair<std::string, w::Fn>> opts;
                if (!hub.active) opts.push_back({TR("Connect"), [hub] { shell::backend().rrcConnect(hub.address); }});
                opts.push_back({hub.saved ? TR("Forget hub") : TR("Save hub"),
                                [hub] { shell::backend().rrcSaveHub(hub.address, !hub.saved); }});
                w::choose(name, opts);
            });
        }
        if (r.hubs.empty())
            w::label(body_, TR("No hub heard yet. Hubs announce themselves on the mesh; wait a few minutes."),
                     theme::kFontSmall);
    }

    // ------------------------------------------------------------ room
    void buildRoom(lv_obj_t* pg) {
        shell::backend().rrcOpenRoom(room_);
        w::header(pg, "#" + room_, TR("More"), [this] {
            const std::string name = room_;
            w::choose("#" + name,
                      {{TR("Clear history"),
                        [name] {
                            // D41: the lines are files in flash; a room that got slow is emptied here.
                            w::confirm(TR("Clear #") + name + "?",
                                       TR("Its messages are removed from this device. The hub and the others keep theirs."),
                                       TR("Clear"), [name] { shell::backend().rrcClearHistory(name); });
                        }},
                       {TR("Leave room"), [this, name] {
                            w::confirm(TR("Leave #") + name + "?", TR("You stop receiving its messages. Its history stays here."),
                                       TR("Leave"), [this, name] {
                                           shell::backend().rrcJoin(name, false);
                                           onBack();
                                       });
                        }}});
        });
        status_ = w::label(pg, "", theme::kFontSmall, false);
        lv_obj_set_style_border_width(status_, 1, 0);
        lv_obj_set_style_border_side(status_, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_color(status_, theme::ink(), 0);

        lines_ = w::scrollBody(pg);
        lv_obj_set_style_pad_all(lines_, 4, 0);
        lv_obj_set_style_pad_row(lines_, 6, 0);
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
        compose_ = w::textarea(bar, TR("Message"), false);
        lv_obj_set_flex_grow(compose_, 1);
        lv_obj_set_width(compose_, 10);
        lv_obj_set_height(compose_, LV_SIZE_CONTENT);
        lv_obj_set_style_max_height(compose_, 52, 0);
        lv_textarea_set_text(compose_, drafts_[room_].c_str());
        w::on(compose_, LV_EVENT_VALUE_CHANGED, [this] { updateRoomStatus(); });
        w::button(bar, LV_SYMBOL_RIGHT, [this] { send(); }, true);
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
        if (!r.online()) s = std::string("Hub ") + phaseText(r.phase) + TR(": sending waits");
        else if (!rm || rm->state != RrcRoomState::Joined)
            s = rm && !rm->problem.empty() ? TR(rm->problem.c_str())
                : rm ? std::string(TR("Room ")) + roomStateText(rm->state) : std::string(TR("Not joined"));
        else if (r.sending) s = TR("Sending...");
        else if (used * 5 >= size_t(r.body_limit) * 4)
            s = std::to_string(used) + "/" + std::to_string(r.body_limit) + TR(" bytes");
        else s = rm->topic.empty() ? hubTitle(r) : rm->topic;
        lv_label_set_text(status_, s.c_str());
    }

    void fillLines() {
        if (!lines_) return;
        lv_obj_clean(lines_);
        const Rrc& r = shell::model().rrc;
        const int64_t now = shell::now();
        lv_obj_t* last = nullptr;
        if (r.open_room == room_) {
            const size_t first = r.lines.size() > kShownLines ? r.lines.size() - kShownLines : 0;
            for (size_t i = first; i < r.lines.size(); ++i) last = bubble(lines_, r.lines[i], now);
        }
        if (!last) w::label(lines_, TR("No messages here yet."), theme::kFontSmall);
        if (last) {
            lv_obj_update_layout(lines_);
            lv_obj_scroll_to_view(last, LV_ANIM_OFF);
        }
        updateRoomStatus();
    }

    lv_obj_t* bubble(lv_obj_t* parent, const RrcLine& l, int64_t now) {
        lv_obj_t* line = lv_obj_create(parent);
        lv_obj_remove_style_all(line);
        lv_obj_set_size(line, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(line, l.outgoing ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                              LV_FLEX_ALIGN_START);
        lv_obj_clear_flag(line, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t* b = lv_obj_create(line);
        lv_obj_remove_style_all(b);
        lv_obj_set_style_border_color(b, theme::ink(), 0);
        lv_obj_set_style_border_width(b, l.outgoing ? 2 : 1, 0);
        lv_obj_set_style_radius(b, 6, 0);
        lv_obj_set_style_pad_all(b, 4, 0);
        lv_obj_set_style_pad_row(b, 1, 0);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

        // Incoming lines say who wrote them; outgoing ones are yours.
        const std::string nick = l.outgoing ? std::string() : text::foldForFont(shortNick(l.nick));
        const std::string body = text::foldForFont(l.text);
        std::string meta = text::shortTime(l.time, now);
        if (l.outgoing) meta += std::string(" ") + lineStateText(l.state);

        lv_point_t sz, nsz{0, 0}, msz;
        lv_txt_get_size(&sz, body.c_str(), theme::kFontBody, 0, 0, kBubbleTextW, LV_TEXT_FLAG_NONE);
        if (!nick.empty()) lv_txt_get_size(&nsz, nick.c_str(), theme::kFontSmall, 0, 0, kBubbleTextW, LV_TEXT_FLAG_NONE);
        lv_txt_get_size(&msz, meta.c_str(), theme::kFontSmall, 0, 0, kBubbleTextW, LV_TEXT_FLAG_NONE);
        const lv_coord_t width = std::max({sz.x, nsz.x, msz.x}) + 2;

        if (!nick.empty()) {
            lv_obj_t* n = lv_label_create(b);
            lv_obj_remove_style_all(n);
            lv_obj_set_style_text_font(n, theme::kFontSmall, 0);
            lv_obj_set_style_text_decor(n, LV_TEXT_DECOR_UNDERLINE, 0);
            lv_obj_set_width(n, width);
            lv_label_set_long_mode(n, LV_LABEL_LONG_DOT);
            lv_label_set_text(n, nick.c_str());
        }
        lv_obj_t* t = lv_label_create(b);
        lv_obj_remove_style_all(t);
        lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(t, width);
        lv_label_set_text(t, body.c_str());

        lv_obj_t* mt = lv_label_create(b);
        lv_obj_remove_style_all(mt);
        lv_obj_set_style_text_font(mt, theme::kFontSmall, 0);
        lv_obj_set_width(mt, width);
        lv_obj_set_style_text_align(mt, l.outgoing ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
        lv_label_set_text(mt, meta.c_str());
        return line;
    }

    void send() {
        if (top().kind != kRoom || !compose_) return;
        std::string txt = lv_textarea_get_text(compose_);
        while (!txt.empty() && (txt.back() == '\n' || txt.back() == ' ')) txt.pop_back();
        if (txt.empty()) return;
        const Rrc& r = shell::model().rrc;
        const RrcRoom* rm = r.room(room_);
        if (!r.online()) {
            shell::toast(TR("Not sent"), std::string("Hub ") + phaseText(r.phase));
            return;
        }
        if (!rm || rm->state != RrcRoomState::Joined) {
            const std::string name = room_;
            w::confirm(TR("Join #") + name + "?", TR("You need to be in the room to write in it."), TR("Join"),
                       [name] { shell::backend().rrcJoin(name, true); });
            return;
        }
        if (r.sending) {
            shell::toast(TR("Wait a moment"), TR("The previous message is still on its way"));
            return;
        }
        if (txt.size() > r.body_limit) {
            shell::toast(TR("Too long"), TR("This hub takes ") + std::to_string(r.body_limit) + TR(" bytes per message"));
            return;
        }
        if (txt[0] == '/') {
            shell::toast(TR("Not sent"), TR("Hub commands (/...) are not supported here"));
            return;
        }
        shell::backend().rrcSend(txt);
        drafts_.erase(room_);
        lv_textarea_set_text(compose_, "");
        updateRoomStatus();
    }

    // ------------------------------------------------------------ directory
    void buildDirectory(lv_obj_t* pg) {
        const Rrc& r = shell::model().rrc;
        w::header(pg, TR("All rooms"), TR("Refresh"), [] { shell::backend().rrcDirectory(); });
        body_ = w::scrollBody(pg);
        if (!r.online()) {
            w::label(body_, std::string("Hub ") + phaseText(r.phase) + ".", theme::kFontSmall);
            return;
        }
        if (r.directory_pending) w::label(body_, TR("Asking the hub..."), theme::kFontSmall);
        for (const auto& t : r.directory) {
            const std::string name = t.name;
            const RrcRoom* mine = r.room(name);
            const bool joined = mine && mine->state == RrcRoomState::Joined;
            w::row(body_, "#" + name, t.topic, joined ? LV_SYMBOL_OK : LV_SYMBOL_PLUS, [this, name, joined] {
                if (!joined) shell::backend().rrcJoin(name, true);
                openRoom(name);
            });
        }
        if (r.directory.empty() && !r.directory_pending)
            w::label(body_, TR("The hub has not listed its rooms. Tap Refresh, or join one by name."), theme::kFontSmall);
    }

    // ------------------------------------------------------------ join by name
    void buildJoin(lv_obj_t* pg) {
        w::header(pg, TR("Join a room"), TR("Join"), [this] { joinTyped(); });
        body_ = w::scrollBody(pg);
        lv_obj_set_style_pad_hor(body_, 4, 0);
        w::section(body_, TR("Room name"));
        join_name_ = w::textarea(body_, TR("e.g. hut"), true);
        lv_textarea_set_max_length(join_name_, 64);
        lv_textarea_set_text(join_name_, join_draft_.c_str());
        w::label(body_, TR("Rooms are created by the hub. A room the hub does not know may be created when you join."),
                 theme::kFontSmall);
        lv_group_focus_obj(join_name_);
    }

    void joinTyped() {
        if (top().kind != kJoin || !join_name_) return;
        std::string name = lv_textarea_get_text(join_name_);
        while (!name.empty() && name.back() == ' ') name.pop_back();
        size_t start = 0;
        while (start < name.size() && (name[start] == ' ' || name[start] == '#')) ++start;
        name = name.substr(start);
        if (name.empty()) return;
        shell::backend().rrcJoin(name, true);
        room_ = name;
        replace(kRoom);
    }

    // ------------------------------------------------------------ hub and nickname
    void buildHub(lv_obj_t* pg) {
        const Rrc& r = shell::model().rrc;
        w::header(pg, "Hub", r.phase != RrcPhase::Off ? TR("Disconnect") : nullptr, [] {
            w::confirm(TR("Disconnect?"), TR("Leaves every room until you connect again. Bothy never connects to a hub by itself."),
                       TR("Disconnect"), [] { shell::backend().rrcConnect(""); });
        });
        body_ = w::scrollBody(pg);
        if (r.phase != RrcPhase::Off) {
            std::string state = std::string(phaseText(r.phase));
            if (!r.notice.empty()) state += std::string(" · ") + TR(r.notice.c_str());
            w::row(body_, hubTitle(r), state, "", {});
        }
        lv_obj_set_style_pad_hor(body_, 2, 0);
        w::section(body_, TR("Nickname"));
        lv_obj_t* row = lv_obj_create(body_);
        lv_obj_remove_style_all(row);
        lv_obj_set_size(row, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_hor(row, 2, 0);
        lv_obj_set_style_pad_column(row, 4, 0);
        lv_obj_clear_flag(row, LV_OBJ_FLAG_SCROLLABLE);
        nick_ = w::textarea(row, TR("Nickname"), true);
        lv_textarea_set_max_length(nick_, 16);
        // While editing, keep the typed text; the current nickname only fills a fresh field.
        if (!nick_editing_) nick_draft_ = shell::model().settings.rrc_name;
        nick_editing_ = true;
        lv_textarea_set_text(nick_, nick_draft_.c_str());
        lv_obj_set_flex_grow(nick_, 1);
        lv_obj_set_width(nick_, 10);
        w::button(row, TR("Set"), [this] { saveNick(); });
        buildHubRows(false);
        lv_group_focus_obj(nick_);
    }

    void buildAddress(lv_obj_t* pg) {
        w::header(pg, TR("RRC hub address"), TR("Connect"), [this] { connectTyped(); });
        body_ = w::scrollBody(pg);
        lv_obj_set_style_pad_all(body_, 6, 0);
        address_ = w::textarea(body_, TR("32 hex digits"), true);
        lv_textarea_set_max_length(address_, 32);
        lv_textarea_set_accepted_chars(address_, "0123456789abcdefABCDEF");
        w::label(body_, TR("Use the RRC service destination from Cairn or the hub operator, not the TCP transport address."), theme::kFontSmall);
        lv_group_focus_obj(address_);
    }

    void connectTyped() {
        if (!address_) return;
        std::string hex = lv_textarea_get_text(address_);
        if (hex.size() != 32 || hex.find_first_not_of("0123456789abcdefABCDEF") != std::string::npos) {
            shell::toast(TR("Invalid address"), TR("Enter exactly 32 hexadecimal characters."));
            return;
        }
        for (char& c : hex) if (c >= 'A' && c <= 'F') c = char(c - 'A' + 'a');
        shell::backend().rrcConnect(hex);
        reset(kHome);
    }

    void saveNick() {
        if (!nick_) return;
        const std::string n = lv_textarea_get_text(nick_);
        if (!usbconfig::name(n)) {
            shell::toast(TR("Nickname"), TR("Use up to 16 characters."));
            return;
        }
        shell::backend().rrcNickname(n);
        shell::toast(TR("Nickname"), shell::model().settings.nameFor(n));
    }

    std::string room_;
    std::map<std::string, std::string> drafts_;
    std::string nick_draft_, join_draft_;
    bool nick_editing_ = false;  // the Hub page's field holds the user's text, not model.rrc.nickname
    lv_obj_t* compose_ = nullptr;
    lv_obj_t* lines_ = nullptr;
    lv_obj_t* status_ = nullptr;
    lv_obj_t* join_name_ = nullptr;
    lv_obj_t* nick_ = nullptr;
    lv_obj_t* address_ = nullptr;
};

}  // namespace

App* makeRooms() { return new Rooms(); }

}  // namespace bothy::ui::apps
