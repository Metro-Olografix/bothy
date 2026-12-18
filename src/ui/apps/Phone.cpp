#include "../I18n.h"
// Phone: dial pad and call log. The in-call screen belongs to the shell (it must also appear over the lock
// screen). Calls are speakerphone only (docs/00).
#include "../Shell.h"
#include "../Text.h"
#include "../Theme.h"
#include "../Widgets.h"
#include "Apps.h"

namespace bothy::ui::apps {

namespace {

using namespace bothy::model;

enum PageKind { kPad, kRecent };

class Phone final : public PagedApp {
public:
    const char* id() const override { return "phone"; }
    const char* name() const override { return shell::model().features.cellular ? TR("Phone") : "112"; }
    const char* icon() const override { return LV_SYMBOL_CALL; }
    char shortcut() const override { return 'p'; }
    // D39: with cellular off and the 112 call off there is nothing to dial, so the app is not listed.
    bool available() const override { return shell::model().features.phone(); }
    uint32_t badge() const override { return shell::model().missedCalls(); }

    void onChange(const Change& c) override {
        if (!isOpen()) return;
        if (c.what == Change::CallLog && top().kind == kRecent) invalidate();
        if (c.what == Change::Status && top().kind == kPad && status_) {
            lv_label_set_text(status_, statusLine().c_str());
        }
    }

    bool onKey(uint32_t k) override {
        if (top().kind == kPad && k == LV_KEY_ENTER && number_) {
            call();
            return true;
        }
        return false;
    }
    bool onAction() override {
        if (top().kind == kPad && number_) call();
        return true;
    }

protected:
    void build(lv_obj_t* root, const Page& p) override {
        number_ = nullptr;
        status_ = nullptr;
        lv_obj_t* pg = w::page(root);
        if (p.kind == kPad) buildPad(pg);
        else buildRecent(pg);
    }
    void leaving(const Page& p) override {
        if (p.kind == kPad && number_) draft_ = lv_textarea_get_text(number_);
    }

private:
    static std::string statusLine() {
        const Status& st = shell::model().status;
        return std::string(TR(LV_SYMBOL_VOLUME_MAX " Speakerphone · ")) +
               (st.modem == ModemState::Idle ? modemText(st) : TR("modem ") + modemText(st));
    }

    void call() {
        if (!number_) return;
        const std::string n = lv_textarea_get_text(number_);
        if (n.empty()) return;
        shell::dial(n);
    }

    // D24: with cellular calls off the app is only the emergency call.
    void buildEmergency(lv_obj_t* pg) {
        w::header(pg, TR("Emergency call"));
        w::label(pg,
                 TR("Calls and messages go over Reticulum. The modem is a data link; it still calls 112, also without "
                 "a SIM where the network allows it."),
                 theme::kFontSmall);
        lv_obj_t* r = w::buttonRow(pg);
        lv_obj_t* b = w::button(r, TR(LV_SYMBOL_CALL " Call 112"), [] { shell::dial("112"); }, true);
        lv_obj_set_width(b, 170);
        status_ = w::label(pg, statusLine(), theme::kFontStatus, false);
        lv_obj_set_style_text_align(status_, LV_TEXT_ALIGN_CENTER, 0);
    }

    void buildPad(lv_obj_t* pg) {
        if (!shell::model().features.cellular) return buildEmergency(pg);
        const uint32_t missed = shell::model().missedCalls();
        w::header(pg, TR("Phone"), missed ? TR("Recent !") : TR("Recent"), [this] { push(kRecent); });
        number_ = w::textarea(pg, TR("Number"), true);
        lv_obj_set_style_text_font(number_, theme::kFontTitle, 0);
        lv_obj_set_style_text_align(number_, LV_TEXT_ALIGN_CENTER, 0);
        lv_textarea_set_accepted_chars(number_, "+0123456789*# ");
        w::keyboardDedicated(number_);
        lv_textarea_set_max_length(number_, 24);
        lv_textarea_set_text(number_, draft_.c_str());

        static const char* kPad[] = {"1", "2", "3", "\n", "4", "5", "6", "\n", "7", "8", "9", "\n",
                                     "*", "0", "#", "\n", "+", LV_SYMBOL_BACKSPACE, ""};
        lv_obj_t* pad = lv_btnmatrix_create(pg);
        lv_btnmatrix_set_map(pad, kPad);
        w::keypadStyle(pad);
        lv_obj_set_width(pad, LV_PCT(100));
        lv_obj_set_flex_grow(pad, 1);
        lv_obj_set_style_pad_all(pad, 3, 0);
        lv_obj_set_style_pad_gap(pad, 3, 0);
        lv_obj_set_style_text_font(pad, theme::kFontTitle, 0);
        lv_group_remove_obj(pad);
        w::on(pad, LV_EVENT_VALUE_CHANGED, [this, pad] {
            const char* t = lv_btnmatrix_get_btn_text(pad, lv_btnmatrix_get_selected_btn(pad));
            if (!t || !number_) return;
            if (std::string(t) == LV_SYMBOL_BACKSPACE) lv_textarea_del_char(number_);
            else lv_textarea_add_text(number_, t);
        });

        lv_obj_t* r = w::buttonRow(pg);
        lv_obj_t* b = w::button(r, TR(LV_SYMBOL_CALL " Call"), [this] { call(); }, true);
        lv_obj_set_width(b, 150);
        status_ = w::label(pg, statusLine(), theme::kFontStatus, false);
        lv_obj_set_style_text_align(status_, LV_TEXT_ALIGN_CENTER, 0);
        lv_group_focus_obj(number_);
    }

    void buildRecent(lv_obj_t* pg) {
        Model& m = shell::model();
        if (m.missedCalls()) shell::backend().markCallsSeen();
        w::header(pg, TR("Recent calls"));
        body_ = w::scrollBody(pg);
        const int64_t now = shell::now();
        for (const auto& e : m.call_log) {
            const char* dir = e.dir == CallDir::Missed ? TR("Missed") : e.dir == CallDir::Incoming ? TR("Incoming") : TR("Outgoing");
            std::string sub = dir;
            if (e.dir != CallDir::Missed) sub += " · " + text::duration(e.duration_s);
            const std::string number = e.number;
            w::row(body_, e.name.empty() ? e.number : e.name, sub, text::shortTime(e.time, now), [this, number] {
                draft_ = number;
                onBack();
            });
        }
        if (m.call_log.empty()) w::label(body_, TR("No calls yet."), theme::kFontSmall);
    }

    lv_obj_t* number_ = nullptr;
    lv_obj_t* status_ = nullptr;
    std::string draft_;
};

}  // namespace

App* makePhone() { return new Phone(); }

}  // namespace bothy::ui::apps
