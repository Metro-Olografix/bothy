// Messages: one list for LXMF peers and SMS threads; LXMF threads also carry voice notes (D21).
#include <algorithm>
#include <cctype>
#include <cstdio>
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

enum PageKind { kList, kThread, kNew, kInfo, kAddContact };

constexpr size_t kShownMessages = 30;  // older ones stay in the store (RAM is for the radio stacks)

const char* deliveryText(Delivery d) {
    switch (d) {
        case Delivery::Queued: return "queued";
        case Delivery::Sending: return "sending";
        case Delivery::Sent: return "sent " LV_SYMBOL_OK;
        case Delivery::Delivered: return "delivered " LV_SYMBOL_OK LV_SYMBOL_OK;
        case Delivery::Failed: return LV_SYMBOL_WARNING " failed";
        case Delivery::Received: return "";
    }
    return "";
}

// The route that carried it, only when the backend knows it: "" = not known.
const char* viaText(Via v) {
    switch (v) {
        case Via::Unknown: return "";
        case Via::LoRa: return "LoRa";
        case Via::Cellular: return "SMS";
        case Via::Propagation: return "propagation";
        case Via::Lte: return "LTE";
    }
    return "";
}

int64_t lastTime(const Conversation& c) { return c.messages.empty() ? 0 : c.messages.back().time; }

// How this conversation reaches the other side right now, in a few words.
std::string linkLine(const Conversation& c, const Model& m) {
    switch (c.kind) {
        case Kind::Lxmf: {
            // The interfaces that can carry it now (D24): LoRa and/or the hub. LTE on demand counts only while the modem
            // is registered (with no SIM it cannot come up).
            const Settings& set = m.settings;
            std::string via;
            if (m.status.lora_ok) via = m.loraTransmits() ? "LoRa" : "LoRa RX only";
            if (!set.hub_host.empty()) {
                const char* hub = nullptr;
                if (m.status.uplink == Uplink::Wifi) hub = m.status.hub_up ? "hub (Wi-Fi)" : "Wi-Fi, no hub";
                else if (m.status.uplink == Uplink::Lte) hub = m.status.hub_up ? "hub (LTE)" : "LTE, no hub";
                else if (set.lteData() != LteData::Off && set.uplink_priority != UplinkPriority::WifiOnly &&
                         m.status.modem == ModemState::Idle)
                    hub = "LTE on demand";
                if (hub) via += std::string(via.empty() ? "" : " + ") + hub;
            }
            return text::shortHash(c.address) + " · " + (via.empty() ? "no link: sends wait" : via);
        }
        case Kind::Sms:
            return "SMS " + c.address + (m.status.modem == ModemState::Idle ? "" : " · modem " + modemText(m.status));
    }
    return "";
}

class Messages final : public PagedApp {
public:
    const char* id() const override { return "messages"; }
    const char* name() const override { return "Messages"; }
    const char* icon() const override { return LV_SYMBOL_ENVELOPE; }
    char shortcut() const override { return 'm'; }
    uint32_t badge() const override { return shell::model().unreadTotal(); }

    void openItem(uint32_t conv) override {
        reset(kList);
        openThread(conv);
    }
    void openThread(uint32_t conv) {
        chat_.forget();  // a visit starts at the newest message; coming back from Info does not
        push(kThread, conv);
    }

    void tick(uint32_t now_ms) override {
        PagedApp::tick(now_ms);
        if (!isOpen() || top().kind != kThread || !chat_.attached()) return;
        if (chat_dirty_ && !w::pointerDown()) fillThread();
        if (chat_.follows() != followed_) {
            followed_ = chat_.follows();
            shell::backend().historyAtNewest(followed_);
        }
        if (!chat_dirty_) markSeen();  // scrolled or paged down to what came meanwhile
    }
    void onScrollEdge(int dir) override {
        if (top().kind == kThread && shell::backend().historyPage(dir)) chat_.paging(dir);
    }

    void onChange(const Change& c) override {
        if (!isOpen()) return;
        const int page = top().kind;
        if (page == kList && (c.what == Change::Conversations || c.what == Change::Message)) invalidate();
        if (page == kNew && (c.what == Change::Mesh || c.what == Change::Settings)) invalidate();
        if (page == kThread && c.what == Change::Message && c.conv == top().arg) {
            // Read only if somebody can read it: behind the lock screen, or below what a reader of older messages
            // has on screen, it stays new, and it buzzes.
            if (c.incoming) markSeen();
            chat_dirty_ = true;
        }
        if (page == kThread && (c.what == Change::Status || c.what == Change::Settings)) updateLink();
        if (page == kInfo && (c.what == Change::Conversations || c.what == Change::Settings)) invalidate();
        if (page == kThread && c.what == Change::Memo) invalidate();  // swap compose bar <-> voice note panel
    }

    // ------------------------------------------------------------ voice notes (D21)
    bool memoActiveHere() const {
        const MemoState& mm = shell::model().memo;
        return (mm.phase == MemoState::Phase::Recording || mm.phase == MemoState::Phase::Recorded) &&
               mm.conv == top().arg;
    }
    void toggleMemo() {
        const MemoState& mm = shell::model().memo;
        if (memoActiveHere()) shell::backend().stopMemo(true);
        else if (!shell::model().settings.mic) shell::toast(LV_SYMBOL_AUDIO " Microphone is off", "Settings > Privacy > Microphone");
        else if (mm.phase == MemoState::Phase::Idle) shell::backend().startMemo(top().arg);
    }
    static std::string memoLength(uint16_t ms) {
        const unsigned s = (ms + 500) / 1000;
        char b[16];
        std::snprintf(b, sizeof b, "%u:%02u", s / 60, s % 60);
        return b;
    }
    void buildMemoPanel(lv_obj_t* pg) {
        const MemoState& mm = shell::model().memo;
        lv_obj_t* box = lv_obj_create(pg);
        lv_obj_remove_style_all(box);
        lv_obj_set_size(box, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_style_border_width(box, 2, 0);
        lv_obj_set_style_border_side(box, LV_BORDER_SIDE_TOP, 0);
        lv_obj_set_style_border_color(box, theme::ink(), 0);
        lv_obj_set_style_pad_all(box, 4, 0);
        lv_obj_set_style_pad_row(box, 3, 0);
        lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
        lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
        // No running counter: on e-paper it would refresh the panel every second.
        if (mm.phase == MemoState::Phase::Recording)
            w::label(box, LV_SYMBOL_AUDIO " Recording voice note (max " + memoLength(kMemoMaxMs) + ")", theme::kFontBody, true);
        else
            w::label(box, LV_SYMBOL_AUDIO " Voice note " + memoLength(mm.length_ms) + " ready", theme::kFontBody, true);
        lv_obj_t* r = w::buttonRow(box);
        w::button(r, LV_SYMBOL_CLOSE " Discard", [] { shell::backend().stopMemo(false); });
        lv_obj_t* s = w::button(r, LV_SYMBOL_RIGHT " Send", [] { shell::backend().stopMemo(true); }, true);
        lv_group_focus_obj(s);
    }

    bool onKey(uint32_t k) override {
        if (top().kind == kThread && k == shell::kKeyMic) {
            const Conversation* c = shell::model().conversation(top().arg);
            if (c && c->kind == Kind::Lxmf) toggleMemo();
            else shell::toast(LV_SYMBOL_AUDIO " Voice notes", "Only in mesh (LXMF) conversations");
            return true;
        }
        if (top().kind == kAddContact && contact_name_ && k == LV_KEY_ENTER) {
            saveContact();
            return true;
        }
        if (top().kind == kNew && k == LV_KEY_ENTER && address_ && w::focused() == address_) {
            writeToAddress();
            return true;
        }
        if (top().kind != kThread || !compose_) return false;
        if (k == LV_KEY_ENTER && w::focused() == compose_) {
            send();
            return true;
        }
        // Typing anywhere on the thread page goes to the compose box.
        if (k >= 0x20 && k < 0x7F && w::focused() != compose_) lv_group_focus_obj(compose_);
        return false;
    }

    bool onAction() override {
        if (top().kind == kThread) {
            if (memoActiveHere()) shell::backend().stopMemo(true);
            else send();
            return true;
        }
        if (top().kind == kList) {
            push(kNew);
            return true;
        }
        if (top().kind == kNew) writeToAddress();
        else if (top().kind == kAddContact) saveContact();
        else if (top().kind == kInfo) {
            const Conversation* c = shell::model().conversation(top().arg);
            if (!c || contactFor(*c)) return false;
            push(kAddContact, top().arg);
        }
        return true;
    }

protected:
    void build(lv_obj_t* root, const Page& p) override {
        compose_ = nullptr;
        link_ = nullptr;
        counter_ = nullptr;
        contact_name_ = nullptr;
        address_ = number_ = nullptr;
        lv_obj_t* pg = w::page(root);
        switch (p.kind) {
            case kList: buildList(pg); break;
            case kThread: buildThread(pg, p.arg); break;
            case kNew: buildNew(pg); break;
            case kInfo: buildInfo(pg, p.arg); break;
            case kAddContact: buildAddContact(pg, p.arg); break;
        }
    }

    void leaving(const Page& p) override {
        if (p.kind == kThread) {
            if (compose_) drafts_[p.arg] = lv_textarea_get_text(compose_);
            chat_.detach();
        }
        if (p.kind == kNew && address_) address_draft_ = lv_textarea_get_text(address_);
        if (p.kind == kNew && number_) number_draft_ = lv_textarea_get_text(number_);
        if (p.kind == kAddContact && contact_name_) name_draft_ = lv_textarea_get_text(contact_name_);
    }

private:
    // ------------------------------------------------------------ list
    void buildList(lv_obj_t* pg) {
        w::header(pg, "Messages", "+ New", [this] { push(kNew); });
        body_ = w::scrollBody(pg);
        Model& m = shell::model();
        std::vector<const Conversation*> convs;
        for (const auto& c : m.conversations)
            if (c.kind != Kind::Sms || m.features.cellular) convs.push_back(&c);  // D24: SMS hidden while off
        std::stable_sort(convs.begin(), convs.end(),
                         [](const Conversation* a, const Conversation* b) { return lastTime(*a) > lastTime(*b); });
        const int64_t now = shell::now();
        for (const Conversation* c : convs) {
            std::string preview;
            if (!c->messages.empty()) {
                const Message& last = c->messages.back();
                preview = (last.outgoing ? "You: " : "") + last.text;
                for (auto& ch : preview)
                    if (ch == '\n') ch = ' ';
            }
            const uint32_t id = c->id;
            lv_obj_t* r = w::row(body_, c->title, preview, text::shortTime(lastTime(*c), now),
                                 [this, id] { openThread(id); });
            lv_obj_t* top_line = lv_obj_get_child(r, 0);
            lv_obj_t* t = w::tag(top_line, kindTag(*c));
            lv_obj_move_to_index(t, 0);
            if (c->unread) {
                lv_obj_t* u = w::tag(top_line, (std::to_string(c->unread) + " new").c_str());
                lv_obj_move_to_index(u, lv_obj_get_child_cnt(top_line) - 2);
            }
        }
        if (convs.empty()) w::label(body_, "No conversations yet. Tap + New.", theme::kFontSmall);
    }

    // ------------------------------------------------------------ thread
    void buildThread(lv_obj_t* pg, uint32_t conv_id) {
        Model& m = shell::model();
        Conversation* c = m.conversation(conv_id);
        if (!c) {
            w::header(pg, "Messages");
            w::label(pg, "Conversation not found.");
            return;
        }
        // Tells the backend which thread is on screen (idempotent for an existing conversation): the firmware loads
        // that conversation's full history from the message store only while it is shown.
        shell::backend().openConversation(c->kind, c->address, c->title);
        w::header(pg, c->title, "Info", [this, conv_id] { push(kInfo, conv_id); });
        link_ = w::label(pg, linkLine(*c, m), theme::kFontSmall, false);
        lv_obj_set_style_border_width(link_, 1, 0);
        lv_obj_set_style_border_side(link_, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_color(link_, theme::ink(), 0);

        lv_obj_t* list = w::scrollBody(pg);
        thread_conv_ = conv_id;
        chat_.attach(list, std::to_string(conv_id));
        fillThread();
        markSeen();

        compose_ = nullptr;
        counter_ = nullptr;
        if (memoActiveHere()) {
            buildMemoPanel(pg);
            return;
        }

        // Compose: text area + send; SMS shows the segment counter; LXMF adds the voice note button (D21).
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

        compose_ = w::textarea(bar, c->kind == Kind::Sms ? "SMS" : "Message", false);
        lv_obj_set_flex_grow(compose_, 1);
        lv_obj_set_width(compose_, 10);  // flex grow decides
        lv_obj_set_height(compose_, LV_SIZE_CONTENT);
        lv_obj_set_style_max_height(compose_, 52, 0);
        lv_textarea_set_text(compose_, drafts_[conv_id].c_str());
        if (c->kind == Kind::Lxmf) w::button(bar, LV_SYMBOL_AUDIO, [this] { toggleMemo(); });
        w::button(bar, LV_SYMBOL_RIGHT, [this] { ordered([this] { send(); }); }, true);

        if (c->kind == Kind::Sms) {
            counter_ = w::label(pg, "", theme::kFontSmall, false);
            lv_obj_set_style_text_align(counter_, LV_TEXT_ALIGN_RIGHT, 0);
            updateCounter();
            w::on(compose_, LV_EVENT_VALUE_CHANGED, [this] { updateCounter(); });
        }
        lv_group_focus_obj(compose_);
    }

    void updateLink() {
        const Conversation* c = shell::model().conversation(top().arg);
        if (!link_ || !c) return;
        const std::string t = text::foldForFont(linkLine(*c, shell::model()));
        if (t != lv_label_get_text(link_)) lv_label_set_text(link_, t.c_str());
    }

    // The thread is on screen, at its newest message: nothing in it is new any more.
    void markSeen() {
        if (!shell::appVisible() || !chat_.attached() || !chat_.follows()) return;
        const Conversation* c = shell::model().conversation(thread_conv_);
        if (c && c->unread) shell::backend().markRead(c->id);
    }

    void fillThread() {
        chat_dirty_ = false;
        const Conversation* c = shell::model().conversation(thread_conv_);
        if (!c) return;
        const int64_t now = shell::now();
        std::vector<ChatItem> items;
        for (size_t i = c->messages.size() > kShownMessages ? c->messages.size() - kShownMessages : 0;
             i < c->messages.size(); ++i)
            items.push_back(item(c->messages[i], now));
        ChatList::State st;
        st.loading = c->loading;
        st.older = c->older;
        st.newer = c->newer;
        chat_.show(std::move(items), st);
    }

    ChatItem item(const Message& msg, int64_t now) {
        ChatItem i;
        i.id = msg.id;
        i.outgoing = msg.outgoing;
        i.body = text::foldForFont(msg.text);
        const uint32_t conv = thread_conv_, id = msg.id;
        if (msg.audio_ms) {
            const MemoState& mm = shell::model().memo;
            const bool playing = mm.phase == MemoState::Phase::Playing && mm.msg == msg.id;
            std::string head = std::string(playing ? LV_SYMBOL_STOP " Playing " : LV_SYMBOL_PLAY " Voice note ") +
                               memoLength(msg.audio_ms);
            if (!msg.outgoing && !msg.audio_played) head += " - new";
            i.body = i.body.empty() ? head : head + "\n" + i.body;
            i.on_click = [conv, id] { shell::backend().playMemo(conv, id); };
        } else if (msg.outgoing && msg.state == Delivery::Failed && msg.retryable) {
            i.on_click = [this, conv, id] { retryMenu(conv, id); };
        }
        i.meta = text::shortTime(msg.time, now);
        if (*viaText(msg.via)) i.meta += std::string(" - ") + viaText(msg.via);
        if (msg.outgoing) i.meta += std::string(" - ") + deliveryText(msg.state);
        if (msg.outgoing && msg.state == Delivery::Failed && msg.retryable) i.meta += ": tap to retry";
        return i;
    }

    // A failed message keeps its text: send it again, or take it back into the compose box.
    void retryMenu(uint32_t conv, uint32_t id) {
        const Message* m = message(conv, id);
        if (!m) return;
        std::vector<std::pair<std::string, w::Fn>> opts = {
            {"Send again", [this, conv, id] {
                 const Message* x = message(conv, id);
                 if (!x) return;
                 const std::string txt = x->text;
                 std::string why;
                 if (!shell::backend().sendMessage(conv, txt, why)) return refused(why);
                 shell::backend().dropMessage(conv, id);
                 chat_.toNewest();
                 chat_dirty_ = true;
             }},
            {"Edit the text", [this, conv, id] {
                 const Message* x = message(conv, id);
                 if (!x || top().kind != kThread || top().arg != conv || !compose_) return;
                 const std::string typed = lv_textarea_get_text(compose_);
                 lv_textarea_set_text(compose_, (typed.empty() ? x->text : x->text + "\n" + typed).c_str());
                 shell::backend().dropMessage(conv, id);
                 chat_dirty_ = true;
             }}};
        if (m->unsent) opts.push_back({"Delete", [this, conv, id] {
                                           shell::backend().dropMessage(conv, id);
                                           chat_dirty_ = true;
                                       }});
        w::choose("Message not sent", opts);
    }
    static const Message* message(uint32_t conv, uint32_t id) {
        const Conversation* c = shell::model().conversation(conv);
        if (c)
            for (const auto& m : c->messages)
                if (m.id == id) return &m;
        return nullptr;
    }
    static void refused(const std::string& why) {
        shell::toast(LV_SYMBOL_WARNING " Not sent, text kept", why);
    }

    void updateCounter() {
        if (!counter_ || !compose_) return;
        const auto len = text::smsLength(lv_textarea_get_text(compose_));
        if (len.segments <= 1) lv_label_set_text_fmt(counter_, "%d/%d%s", len.units, len.per_segment, len.gsm7 ? "" : " UCS-2");
        else lv_label_set_text_fmt(counter_, "%d SMS - %d left%s", len.segments, len.left, len.gsm7 ? "" : " - UCS-2");
    }

    void send() {
        if (top().kind != kThread || !compose_) return;
        std::string txt = lv_textarea_get_text(compose_);
        while (!txt.empty() && (txt.back() == '\n' || txt.back() == ' ')) txt.pop_back();
        if (txt.empty()) return;
        const uint32_t conv = top().arg;
        Conversation* c = shell::model().conversation(conv);
        if (!c) return;
        auto doSend = [this, conv, txt] {
            std::string why;
            if (!shell::backend().sendMessage(conv, txt, why)) return refused(why);  // the draft stays in the box
            drafts_.erase(conv);
            if (compose_ && top().kind == kThread && top().arg == conv) lv_textarea_set_text(compose_, "");
            updateCounter();
            chat_.toNewest();
            chat_dirty_ = true;
        };
        // Several SMS segments cost money: ask before sending three or more.
        const auto len = text::smsLength(txt);
        if (c->kind == Kind::Sms && len.segments >= 3) {
            w::confirm("Send " + std::to_string(len.segments) + " SMS?",
                       "This message is long and goes out as " + std::to_string(len.segments) + " SMS.", "Send",
                       doSend);
            return;
        }
        doSend();
    }

    // ------------------------------------------------------------ new conversation
    void buildNew(lv_obj_t* pg) {
        w::header(pg, "New message");
        body_ = w::scrollBody(pg);
        Model& m = shell::model();
        buildNewAddress();
        if (m.features.cellular) buildNewSms();
        buildNewContacts(m);
    }

    // An address somebody gave you, before any announce of theirs was heard (first boot).
    void buildNewAddress() {
        w::section(body_, "LXMF address (32 hex digits)");
        lv_obj_t* r = lv_obj_create(body_);
        lv_obj_remove_style_all(r);
        lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_hor(r, 4, 0);
        lv_obj_set_style_pad_column(r, 4, 0);
        lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
        address_ = w::textarea(r, "a1b2c3...", true);
        lv_textarea_set_accepted_chars(address_, "0123456789abcdefABCDEF");
        lv_textarea_set_max_length(address_, 32);
        lv_obj_set_flex_grow(address_, 1);
        lv_obj_set_width(address_, 10);
        if (!rebuilding_) address_draft_.clear();
        lv_textarea_set_text(address_, address_draft_.c_str());
        w::button(r, "Write", [this] { ordered([this] { writeToAddress(); }); }, true);
        lv_group_focus_obj(address_);
    }

    void writeToAddress() {
        if (!address_) return;
        std::string hex = lv_textarea_get_text(address_);
        for (auto& ch : hex) ch = char(std::tolower(uint8_t(ch)));
        if (hex.size() != 32) {
            shell::toast("Not a complete address", std::to_string(hex.size()) + " of 32 hex digits");
            return;
        }
        std::string title = text::shortHash(hex);
        for (const auto& a : shell::model().mesh.announces)
            if (a.hash == hex && !a.name.empty()) title = a.name;
        for (const auto& k : shell::model().contacts)
            if (k.lxmf == hex) title = k.name;
        shell::compose(Kind::Lxmf, hex, title);
    }

    void buildNewSms() {
        w::section(body_, "SMS to a number");
        lv_obj_t* r = lv_obj_create(body_);
        lv_obj_remove_style_all(r);
        lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_hor(r, 4, 0);
        lv_obj_set_style_pad_column(r, 4, 0);
        lv_obj_clear_flag(r, LV_OBJ_FLAG_SCROLLABLE);
        lv_obj_t* num = w::textarea(r, "+39 ...", true);
        lv_textarea_set_accepted_chars(num, "+0123456789 ");
        lv_obj_set_flex_grow(num, 1);
        lv_obj_set_width(num, 10);
        number_ = num;
        if (!rebuilding_) number_draft_.clear();
        lv_textarea_set_text(num, number_draft_.c_str());
        w::button(r, "SMS", [this] {
            ordered([this] {
                if (!number_) return;
                const std::string n = lv_textarea_get_text(number_);
                if (n.size() >= 3) shell::compose(Kind::Sms, n, n);
            });
        });
    }

    void buildNewContacts(Model& m) {
        const bool sms = m.features.cellular;
        w::section(body_, "Contacts");
        for (const auto& ct : m.contacts) {
            const Contact c = ct;
            if (c.lxmf.empty() && !sms) continue;
            std::string sub;
            if (!c.lxmf.empty()) sub += "LXMF";
            if (!c.phone.empty() && sms) sub += std::string(sub.empty() ? "" : " · ") + "SMS " + c.phone;
            w::row(body_, c.name, sub, "", [c, sms] {
                if (!c.lxmf.empty() && !c.phone.empty() && sms) {
                    w::choose(c.name, {{"LXMF over the mesh", [c] { shell::compose(Kind::Lxmf, c.lxmf, c.name); }},
                                       {"SMS " + c.phone, [c] { shell::compose(Kind::Sms, c.phone, c.name); }}});
                } else if (!c.lxmf.empty()) {
                    shell::compose(Kind::Lxmf, c.lxmf, c.name);
                } else {
                    shell::compose(Kind::Sms, c.phone, c.name);
                }
            });
        }
        w::section(body_, "Heard on the mesh");
        int n = 0;
        for (const auto& a : m.mesh.announces) {
            if (a.propagation_node) continue;
            const Announce an = a;
            w::row(body_, an.name.empty() ? text::shortHash(an.hash) : an.name,
                   text::shortHash(an.hash) + " · " + std::to_string(an.hops) + " hops", "",
                   [an] { shell::compose(Kind::Lxmf, an.hash, an.name.empty() ? text::shortHash(an.hash) : an.name); });
            ++n;
        }
        if (!n) w::label(body_, "No announces heard yet.", theme::kFontSmall);
    }

    // ------------------------------------------------------------ conversation info
    void buildInfo(lv_obj_t* pg, uint32_t conv_id) {
        Model& m = shell::model();
        Conversation* c = m.conversation(conv_id);
        w::header(pg, c ? c->title : "Info");
        body_ = w::scrollBody(pg);
        if (!c) return;
        // Contact: open it, or add this sender.
        if (const Contact* ct = contactFor(*c)) {
            const uint32_t id = ct->id;
            w::row(body_, ct->name, "In your contacts", LV_SYMBOL_RIGHT, [id] { shell::openContact(id); });
        } else {
            w::button(w::buttonRow(body_), LV_SYMBOL_PLUS " Add to contacts", [this, conv_id] { push(kAddContact, conv_id); },
                      true);
        }
        switch (c->kind) {
            case Kind::Lxmf:
                w::section(body_, "LXMF destination");
                w::label(body_, c->address, theme::kFontSmall);
                w::label(body_,
                         std::string("End-to-end encrypted by Reticulum. Goes over any interface with a path: LoRa, or the "
                                     "hub over Wi-Fi or LTE.") +
                             (m.settings.propagation
                                  ? " A propagation node can keep it while the other side is away: its bubble then says so."
                                  : " No propagation node is used (Settings > Reticulum)."),
                         theme::kFontSmall);
                break;
            case Kind::Sms:
                w::section(body_, "Phone number");
                w::label(body_, c->address);
                w::label(body_, "SMS is not encrypted: the operator can read it.", theme::kFontSmall);
                if (m.features.cellular)
                    w::button(w::buttonRow(body_), LV_SYMBOL_CALL " Call", [n = c->address] { shell::dial(n); });
                break;
        }
    }

    static const Contact* contactFor(const Conversation& c) {
        for (const auto& k : shell::model().contacts)
            if (c.kind == Kind::Lxmf ? k.lxmf == c.address : (!k.phone.empty() && k.phone == c.address)) return &k;
        return nullptr;
    }

    // Name the sender and save them as a contact; the conversation takes the name.
    void buildAddContact(lv_obj_t* pg, uint32_t conv_id) {
        const Conversation* c = shell::model().conversation(conv_id);
        w::header(pg, "Add to contacts", "Save", [this] { ordered([this] { saveContact(); }); });
        body_ = w::scrollBody(pg);
        if (!c) return;
        lv_obj_set_style_pad_hor(body_, 4, 0);
        w::section(body_, "Name");
        contact_name_ = w::textarea(body_, "Name", true);
        lv_textarea_set_max_length(contact_name_, 40);
        // The announced name is a good start; a bare short hash is not a name.
        if (c->title != text::shortHash(c->address) && c->title != c->address)
            lv_textarea_set_text(contact_name_, c->title.c_str());
        if (rebuilding_) lv_textarea_set_text(contact_name_, name_draft_.c_str());
        w::section(body_, c->kind == Kind::Lxmf ? "LXMF address" : "Phone");
        w::label(body_, c->address, theme::kFontSmall);
        lv_group_focus_obj(contact_name_);
    }

    void saveContact() {
        if (top().kind != kAddContact || !contact_name_) return;
        Model& m = shell::model();
        Conversation* c = m.conversation(top().arg);
        if (!c) return;
        Contact k;
        k.name = lv_textarea_get_text(contact_name_);
        if (k.name.empty()) {
            shell::toast("Contact not saved", "It needs a name");
            return;
        }
        if (contactFor(*c)) {
            onBack();
            return;
        }
        if (c->kind == Kind::Lxmf) k.lxmf = c->address;
        else k.phone = c->address;
        uint32_t max_id = 0;
        for (const auto& x : m.contacts) max_id = std::max(max_id, x.id);
        k.id = max_id + 1;
        m.contacts.push_back(k);
        c->title = k.name;
        shell::backend().saveContact(k);
        contact_name_ = nullptr;
        shell::toast("Contact added", k.name);
        onBack();
    }

    lv_obj_t* contact_name_ = nullptr;
    std::map<uint32_t, std::string> drafts_;
    lv_obj_t* compose_ = nullptr;
    lv_obj_t* link_ = nullptr;     // what can carry a message now, under the title
    lv_obj_t* counter_ = nullptr;
    lv_obj_t* address_ = nullptr;  // New message: an LXMF address / a phone number typed by hand
    lv_obj_t* number_ = nullptr;
    std::string address_draft_, number_draft_, name_draft_;
    ChatList chat_;
    bool chat_dirty_ = false;  // refilled at the next tick, not under a finger
    bool followed_ = true;     // what the backend was told last (historyAtNewest)
    uint32_t thread_conv_ = 0;
};

}  // namespace

App* makeMessages() { return new Messages(); }

}  // namespace bothy::ui::apps
