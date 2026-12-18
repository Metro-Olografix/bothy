#include "../I18n.h"
// Messages: one list for LXMF peers and SMS threads; LXMF threads also carry voice notes (D21).
#include <algorithm>
#include <cstdio>
#include <map>

#include "../Shell.h"
#include "../Text.h"
#include "../Theme.h"
#include "../Widgets.h"
#include "Apps.h"

namespace bothy::ui::apps {

namespace {

using namespace bothy::model;

enum PageKind { kList, kThread, kNew, kInfo, kAddContact };

constexpr lv_coord_t kBubbleTextW = 172;

const char* deliveryText(Delivery d) {
    switch (d) {
        case Delivery::Queued: return TR("queued");
        case Delivery::Sending: return TR("sending");
        case Delivery::Sent: return LV_SYMBOL_OK;
        case Delivery::Delivered: return LV_SYMBOL_OK LV_SYMBOL_OK;
        case Delivery::Failed: return TR(LV_SYMBOL_WARNING " failed");
        case Delivery::Received: return "";
    }
    return "";
}

const char* viaText(Via v) {
    switch (v) {
        case Via::LoRa: return "LoRa";
        case Via::Cellular: return "SMS";
        case Via::Propagation: return "PN";
        case Via::Lte: return "LTE";
    }
    return "";
}

int64_t lastTime(const Conversation& c) { return c.messages.empty() ? 0 : c.messages.back().time; }

// How this conversation reaches the other side right now, in a few words.
std::string linkLine(const Conversation& c, const Model& m) {
    switch (c.kind) {
        case Kind::Lxmf: {
            // The interfaces that can carry it now (D24): LoRa and/or the LTE hub (on demand counts as available).
            const Settings& set = m.settings;
            std::string via;
            if (m.status.lora_ok) via = m.loraTransmits() ? "LoRa" : TR("LoRa RX only");
            if (!set.hub_host.empty()) {
                const char* ipLink = m.status.uplink == Uplink::Wifi ? "Wi-Fi"
                                     : m.status.uplink == Uplink::Lte ? "LTE"
                                     : (set.lteData() != LteData::Off && set.uplink_priority != UplinkPriority::WifiOnly &&
                                        m.status.modem != ModemState::Off)
                                         ? "LTE"
                                         : nullptr;
                if (ipLink) via += std::string(via.empty() ? "" : " + ") + ipLink;
            }
            return "LXMF " + text::shortHash(c.address) + " · " + (via.empty() ? TR("no link: sends wait") : via);
        }
        case Kind::Sms:
            return "SMS " + c.address + (m.status.modem == ModemState::Idle ? "" : TR(" · modem ") + modemText(m.status));
    }
    return "";
}

class Messages final : public PagedApp {
public:
    explicit Messages(Kind k):kind_(k){}
    const char* id() const override { return kind_==Kind::Sms?"sms":"lxmf"; }
    const char* name() const override { return kind_==Kind::Sms?"SMS":"LXMF"; }
    const char* icon() const override { return LV_SYMBOL_ENVELOPE; }
    char shortcut() const override { return kind_==Kind::Sms?'x':'m'; }
    bool available() const override {return kind_==Kind::Lxmf || shell::model().features.cellular;}
    uint32_t badge() const override {uint32_t count=0;for(const auto& c:shell::model().conversations)if(c.kind==kind_)count+=c.unread;return count;}

    void openItem(uint32_t conv) override {
        reset(kList);
        push(kThread, conv);
    }

    void onChange(const Change& c) override {
        if (!isOpen()) return;
        const int page = top().kind;
        if (page == kList && (c.what == Change::Conversations || c.what == Change::Message)) invalidate();
        if (page == kThread && c.what == Change::Message && c.conv == top().arg) {
            if (c.incoming) shell::backend().markRead(c.conv);
            refreshThread();
        }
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
            w::label(box, TR(LV_SYMBOL_AUDIO " Recording voice note (max ") + memoLength(kMemoMaxMs) + ")", theme::kFontBody, true);
        else
            w::label(box, TR(LV_SYMBOL_AUDIO " Voice note ") + memoLength(mm.length_ms) + TR(" ready"), theme::kFontBody, true);
        lv_obj_t* r = w::buttonRow(box);
        w::button(r, TR(LV_SYMBOL_CLOSE " Discard"), [] { shell::backend().stopMemo(false); });
        lv_obj_t* s = w::button(r, TR(LV_SYMBOL_RIGHT " Send"), [] { shell::backend().stopMemo(true); }, true);
        lv_group_focus_obj(s);
    }

    bool onKey(uint32_t k) override {
        if (top().kind == kThread && k == shell::kKeyMic) {
            const Conversation* c = shell::model().conversation(top().arg);
            if (c && c->kind == Kind::Lxmf) toggleMemo();
            else shell::toast(TR(LV_SYMBOL_AUDIO " Voice notes"), TR("Only in mesh (LXMF) conversations"));
            return true;
        }
        if (top().kind == kAddContact && contact_name_ && k == LV_KEY_ENTER) {
            saveContact();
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
        return false;
    }

protected:
    void build(lv_obj_t* root, const Page& p) override {
        compose_ = nullptr;
        thread_ = nullptr;
        counter_ = nullptr;
        contact_name_ = nullptr;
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
        if (p.kind == kThread && compose_) drafts_[p.arg] = lv_textarea_get_text(compose_);
    }

private:
    Kind kind_;
    // ------------------------------------------------------------ list
    void buildList(lv_obj_t* pg) {
        w::header(pg, name(), TR("+ New"), [this] { push(kNew); });
        body_ = w::scrollBody(pg);
        Model& m = shell::model();
        if(kind_==Kind::Lxmf){
            auto* row=w::buttonRow(body_);
            w::button(row,TR("Announce"),[]{shell::backend().announce();shell::toast(TR("Announce requested"),TR("Uses enabled Reticulum interfaces."));});
            w::button(row,TR("Node"),[]{shell::openApp("mesh");});
        }
        std::vector<const Conversation*> convs;
        for (const auto& c : m.conversations)
            if (c.kind == kind_) convs.push_back(&c);  // D24: SMS hidden while off
        std::stable_sort(convs.begin(), convs.end(),
                         [](const Conversation* a, const Conversation* b) { return lastTime(*a) > lastTime(*b); });
        const int64_t now = shell::now();
        for (const Conversation* c : convs) {
            std::string preview;
            if (!c->messages.empty()) {
                const Message& last = c->messages.back();
                preview = (last.outgoing ? TR("You: ") : "") + last.text;
                for (auto& ch : preview)
                    if (ch == '\n') ch = ' ';
            }
            const uint32_t id = c->id;
            lv_obj_t* r = w::row(body_, c->title, preview, text::shortTime(lastTime(*c), now),
                                 [this, id] { push(kThread, id); });
            lv_obj_t* top_line = lv_obj_get_child(r, 0);
            lv_obj_t* t = w::tag(top_line, kindTag(*c));
            lv_obj_move_to_index(t, 0);
            if (c->unread) {
                lv_obj_t* u = w::tag(top_line, (std::to_string(c->unread) + TR(" new")).c_str());
                lv_obj_move_to_index(u, lv_obj_get_child_cnt(top_line) - 2);
            }
        }
        if (convs.empty()) w::label(body_, TR("No conversations yet. Tap + New."), theme::kFontSmall);
    }

    // ------------------------------------------------------------ thread
    void buildThread(lv_obj_t* pg, uint32_t conv_id) {
        Model& m = shell::model();
        Conversation* c = m.conversation(conv_id);
        if (!c) {
            w::header(pg, name());
            w::label(pg, TR("Conversation not found."));
            return;
        }
        // Tells the backend which thread is on screen (idempotent for an existing conversation): the firmware loads
        // that conversation's full history from the message store only while it is shown.
        shell::backend().openConversation(c->kind, c->address, c->title);
        if (c->unread) shell::backend().markRead(c->id);
        w::header(pg, c->title, "Info", [this, conv_id] { push(kInfo, conv_id); });
        lv_obj_t* link = w::label(pg, linkLine(*c, m), theme::kFontSmall, false);
        lv_obj_set_style_border_width(link, 1, 0);
        lv_obj_set_style_border_side(link, LV_BORDER_SIDE_BOTTOM, 0);
        lv_obj_set_style_border_color(link, theme::ink(), 0);

        thread_ = w::scrollBody(pg);
        lv_obj_set_style_pad_all(thread_, 4, 0);
        lv_obj_set_style_pad_row(thread_, 6, 0);
        thread_conv_ = conv_id;
        fillThread();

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

        compose_ = w::textarea(bar, c->kind == Kind::Sms ? "SMS" : TR("Message"), false);
        lv_obj_set_flex_grow(compose_, 1);
        lv_obj_set_width(compose_, 10);  // flex grow decides
        lv_obj_set_height(compose_, LV_SIZE_CONTENT);
        lv_obj_set_style_max_height(compose_, 52, 0);
        lv_textarea_set_text(compose_, drafts_[conv_id].c_str());
        if (c->kind == Kind::Lxmf) w::button(bar, LV_SYMBOL_AUDIO, [this] { toggleMemo(); });
        w::button(bar, LV_SYMBOL_RIGHT, [this] { send(); }, true);

        if (c->kind == Kind::Sms) {
            counter_ = w::label(pg, "", theme::kFontSmall, false);
            lv_obj_set_style_text_align(counter_, LV_TEXT_ALIGN_RIGHT, 0);
            updateCounter();
            w::on(compose_, LV_EVENT_VALUE_CHANGED, [this] { updateCounter(); });
        }
        lv_group_focus_obj(compose_);
    }

    void fillThread() {
        if (!thread_) return;
        lv_obj_clean(thread_);
        Conversation* c = shell::model().conversation(thread_conv_);
        if (!c) return;
        const int64_t now = shell::now();
        // Show the last 30 messages: older ones stay in the store (the device keeps RAM for the radio stacks).
        const size_t first = c->messages.size() > 30 ? c->messages.size() - 30 : 0;
        lv_obj_t* last = nullptr;
        for (size_t i = first; i < c->messages.size(); ++i) last = bubble(thread_, c->messages[i], now);
        if (c->messages.empty()) w::label(thread_, TR("No messages yet."), theme::kFontSmall);
        if (last) {
            lv_obj_update_layout(thread_);
            lv_obj_scroll_to_view(last, LV_ANIM_OFF);
        }
    }

    void refreshThread() {
        fillThread();
    }

    lv_obj_t* bubble(lv_obj_t* parent, const Message& msg, int64_t now) {
        lv_obj_t* line = lv_obj_create(parent);
        lv_obj_remove_style_all(line);
        lv_obj_set_size(line, LV_PCT(100), LV_SIZE_CONTENT);
        lv_obj_set_flex_flow(line, LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(line, msg.outgoing ? LV_FLEX_ALIGN_END : LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START,
                              LV_FLEX_ALIGN_START);
        lv_obj_clear_flag(line, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

        lv_obj_t* b = lv_obj_create(line);
        lv_obj_remove_style_all(b);
        lv_obj_set_style_border_color(b, theme::ink(), 0);
        lv_obj_set_style_border_width(b, msg.outgoing ? 2 : 1, 0);
        lv_obj_set_style_radius(b, 6, 0);
        lv_obj_set_style_pad_all(b, 4, 0);
        lv_obj_set_style_pad_row(b, 1, 0);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
        lv_obj_clear_flag(b, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_CLICKABLE);

        std::string body = text::foldForFont(msg.text);
        if (msg.audio_ms) {
            const MemoState& mm = shell::model().memo;
            const bool playing = mm.phase == MemoState::Phase::Playing && mm.msg == msg.id;
            std::string head = std::string(playing ? TR(LV_SYMBOL_STOP " Playing ") : TR(LV_SYMBOL_PLAY " Voice note ")) +
                               memoLength(msg.audio_ms);
            if (!msg.outgoing && !msg.audio_played) head += TR(" - new");
            body = body.empty() ? head : head + "\n" + body;
            lv_obj_add_flag(b, LV_OBJ_FLAG_CLICKABLE);
            const uint32_t conv = thread_conv_, id = msg.id;
            w::onClick(b, [conv, id] { shell::backend().playMemo(conv, id); });
        }
        std::string meta = text::shortTime(msg.time, now) + " - " + viaText(msg.via);
        if (msg.outgoing) meta += std::string(" ") + deliveryText(msg.state);

        lv_point_t sz;
        lv_txt_get_size(&sz, body.c_str(), theme::kFontBody, 0, 0, kBubbleTextW, LV_TEXT_FLAG_NONE);
        lv_point_t msz;
        lv_txt_get_size(&msz, meta.c_str(), theme::kFontSmall, 0, 0, kBubbleTextW, LV_TEXT_FLAG_NONE);
        const lv_coord_t width = std::max(sz.x, msz.x) + 2;

        lv_obj_t* t = lv_label_create(b);
        lv_obj_remove_style_all(t);
        lv_label_set_long_mode(t, LV_LABEL_LONG_WRAP);
        lv_obj_set_width(t, width);
        lv_label_set_text(t, body.c_str());

        lv_obj_t* mt = lv_label_create(b);
        lv_obj_remove_style_all(mt);
        lv_obj_set_style_text_font(mt, theme::kFontSmall, 0);
        lv_obj_set_width(mt, width);
        lv_obj_set_style_text_align(mt, msg.outgoing ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT, 0);
        lv_label_set_text(mt, meta.c_str());
        return line;
    }

    void updateCounter() {
        if (!counter_ || !compose_) return;
        const auto len = text::smsLength(lv_textarea_get_text(compose_));
        if (len.segments <= 1) lv_label_set_text_fmt(counter_, "%d/%d%s", len.units, len.per_segment, len.gsm7 ? "" : " UCS-2");
        else lv_label_set_text_fmt(counter_, TR("%d SMS - %d left%s"), len.segments, len.left, len.gsm7 ? "" : " - UCS-2");
    }

    void send() {
        if (top().kind != kThread || !compose_) return;
        std::string txt = lv_textarea_get_text(compose_);
        while (!txt.empty() && (txt.back() == '\n' || txt.back() == ' ')) txt.pop_back();
        if (txt.empty()) return;
        const uint32_t conv = top().arg;
        Conversation* c = shell::model().conversation(conv);
        if (!c) return;
        if (c->kind == Kind::Sms && (!shell::model().settings.modemOn() ||
                                    shell::model().status.modem != ModemState::Idle)) {
            shell::toast(TR("SMS not sent"), TR("Enable the mobile modem and wait for registration."));
            return; // keep the draft
        }
        auto doSend = [this, conv, txt] {
            shell::backend().sendMessage(conv, txt);
            drafts_.erase(conv);
            if (compose_) lv_textarea_set_text(compose_, "");
            updateCounter();
            refreshThread();
        };
        // The modem core limits a single send to eight segments.
        if (c->kind == Kind::Sms && text::smsLength(txt).segments > 8) { shell::toast(TR("SMS too long"), TR("Maximum eight segments per send.")); return; }
        // Several SMS segments cost money: ask before sending three or more.
        const auto len = text::smsLength(txt);
        if (c->kind == Kind::Sms && len.segments >= 3) {
            w::confirm(TR("Send ") + std::to_string(len.segments) + " SMS?",
                       TR("This message is long and goes out as ") + std::to_string(len.segments) + " SMS.", TR("Send"),
                       doSend);
            return;
        }
        doSend();
    }

    // ------------------------------------------------------------ new conversation
    void buildNew(lv_obj_t* pg) {
        w::header(pg, TR("New message"));
        body_ = w::scrollBody(pg);
        Model& m = shell::model();
        if (kind_==Kind::Sms && m.features.cellular) buildNewSms();
        buildNewContacts(m);
    }

    void buildNewSms() {
        w::section(body_, TR("SMS to a number"));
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
        w::button(r, "SMS", [num] {
            std::string n = lv_textarea_get_text(num);
            if (n.size() < 3) return;
            shell::compose(Kind::Sms, n, n);
        });
        lv_group_focus_obj(num);
    }

    void buildNewContacts(Model& m) {
        const bool sms=kind_==Kind::Sms;
        w::section(body_,TR("Contacts"));
        for(const auto& c:m.contacts){
            if(sms?c.phone.empty():c.lxmf.empty())continue;
            w::row(body_,c.name,sms?c.phone:text::shortHash(c.lxmf),"",[c,sms]{
                shell::compose(sms?Kind::Sms:Kind::Lxmf,sms?c.phone:c.lxmf,c.name);
            });
        }
        if(sms)return;
        w::section(body_, TR("Heard on the mesh"));
        int n = 0;
        for (const auto& a : m.mesh.announces) {
            if (a.propagation_node) continue;
            const Announce an = a;
            w::row(body_, an.name.empty() ? text::shortHash(an.hash) : an.name,
                   text::shortHash(an.hash) + " · " + std::to_string(an.hops) + TR(" hops"), "",
                   [an] { shell::compose(Kind::Lxmf, an.hash, an.name.empty() ? text::shortHash(an.hash) : an.name); });
            ++n;
        }
        if (!n) w::label(body_, TR("No announces heard yet."), theme::kFontSmall);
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
            w::row(body_, ct->name, TR("In your contacts"), LV_SYMBOL_RIGHT, [id] { shell::openContact(id); });
        } else {
            w::button(w::buttonRow(body_), TR(LV_SYMBOL_PLUS " Add to contacts"), [this, conv_id] { push(kAddContact, conv_id); },
                      true);
        }
        switch (c->kind) {
            case Kind::Lxmf:
                w::section(body_, TR("LXMF destination"));
                w::label(body_, c->address, theme::kFontSmall);
                w::label(body_,
                         TR("End-to-end encrypted by Reticulum. Sent over LoRa; a propagation node keeps messages "
                         "while the other side is away."),
                         theme::kFontSmall);
                break;
            case Kind::Sms:
                w::section(body_, TR("Phone number"));
                w::label(body_, c->address);
                w::label(body_, TR("SMS is not encrypted: the operator can read it."), theme::kFontSmall);
                if (m.features.cellular)
                    w::button(w::buttonRow(body_), TR(LV_SYMBOL_CALL " Call"), [n = c->address] { shell::dial(n); });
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
        w::header(pg, TR("Add to contacts"), TR("Save"), [this] { saveContact(); });
        body_ = w::scrollBody(pg);
        if (!c) return;
        lv_obj_set_style_pad_hor(body_, 4, 0);
        w::section(body_, TR("Name"));
        contact_name_ = w::textarea(body_, TR("Name"), true);
        lv_textarea_set_max_length(contact_name_, 40);
        // The announced name is a good start; a bare short hash is not a name.
        if (c->title != text::shortHash(c->address) && c->title != c->address)
            lv_textarea_set_text(contact_name_, c->title.c_str());
        w::section(body_, c->kind == Kind::Lxmf ? TR("LXMF address") : TR("Phone"));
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
            shell::toast(TR("Contact not saved"), TR("It needs a name"));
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
        shell::toast(TR("Contact added"), k.name);
        onBack();
    }

    lv_obj_t* contact_name_ = nullptr;
    std::map<uint32_t, std::string> drafts_;
    lv_obj_t* compose_ = nullptr;
    lv_obj_t* thread_ = nullptr;
    lv_obj_t* counter_ = nullptr;
    uint32_t thread_conv_ = 0;
};

}  // namespace

App* makeMessages(model::Kind k) { return new Messages(k); }

}  // namespace bothy::ui::apps
