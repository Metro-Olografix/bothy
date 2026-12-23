// Contacts: one person can have an LXMF address (mesh) and a phone number. Numbers are shown and asked for only while
// cellular calls and SMS are on (off since D24): with them off nothing can use a number. A saved one is kept.
#include <algorithm>
#include <cctype>

#include "../Shell.h"
#include "../Text.h"
#include "../Theme.h"
#include "../Widgets.h"
#include "Apps.h"

namespace bothy::ui::apps {

namespace {

using namespace bothy::model;

enum PageKind { kList, kDetail, kEdit };

class Contacts final : public PagedApp {
public:
    const char* id() const override { return "contacts"; }
    const char* name() const override { return "Contacts"; }
    const char* icon() const override { return LV_SYMBOL_LIST; }
    char shortcut() const override { return 'c'; }

    void openItem(uint32_t id) override {
        reset(kList);
        push(kDetail, id);
    }
    bool onAction() override {
        if (top().kind == kList) push(kEdit, 0);
        else if (top().kind == kEdit) save();
        else if (const Contact* c = shell::model().contact(top().arg)) {  // the inverted button of the page
            if (!c->phone.empty() && shell::model().features.cellular) shell::dial(c->phone);
            else if (!c->lxmf.empty()) shell::compose(Kind::Lxmf, c->lxmf, c->name);
        }
        return true;
    }

protected:
    void build(lv_obj_t* root, const Page& p) override {
        name_ = phone_ = lxmf_ = nullptr;
        lv_obj_t* pg = w::page(root);
        switch (p.kind) {
            case kList: buildList(pg); break;
            case kDetail: buildDetail(pg, p.arg); break;
            case kEdit: buildEdit(pg, p.arg); break;
        }
    }

    // What is typed survives the lock screen and a call.
    void leaving(const Page& p) override {
        if (p.kind != kEdit || !name_) return;
        typed_[0] = lv_textarea_get_text(name_);
        typed_[1] = phone_ ? lv_textarea_get_text(phone_) : "";
        typed_[2] = lv_textarea_get_text(lxmf_);
    }

private:
    void buildList(lv_obj_t* pg) {
        w::header(pg, "Contacts", "+ Add", [this] { push(kEdit, 0); });
        body_ = w::scrollBody(pg);
        std::vector<const Contact*> list;
        for (const auto& c : shell::model().contacts) list.push_back(&c);
        std::sort(list.begin(), list.end(), [](const Contact* a, const Contact* b) { return a->name < b->name; });
        for (const Contact* c : list) {
            const bool phone = shell::model().features.cellular;
            std::string sub = phone ? c->phone : "";
            if (!c->lxmf.empty()) sub += std::string(sub.empty() ? "" : " · ") + "LXMF " + text::shortHash(c->lxmf);
            if (sub.empty()) sub = "no LXMF address";
            const uint32_t id = c->id;
            w::row(body_, c->name, sub, "", [this, id] { push(kDetail, id); });
        }
        if (list.empty()) w::label(body_, "No contacts yet.", theme::kFontSmall);
    }

    void buildDetail(lv_obj_t* pg, uint32_t id) {
        const Contact* c = shell::model().contact(id);
        if (!c) {
            w::header(pg, "Contact");
            return;
        }
        w::header(pg, c->name, "Edit", [this, id] { push(kEdit, id); });
        body_ = w::scrollBody(pg);
        const Contact ct = *c;
        if (!ct.phone.empty() && shell::model().features.cellular) {
            w::section(body_, "Phone");
            w::label(body_, ct.phone, theme::kFontTitle);
            lv_obj_t* r = w::buttonRow(body_);
            w::button(r, LV_SYMBOL_CALL " Call", [ct] { shell::dial(ct.phone); }, true);
            w::button(r, "SMS", [ct] { shell::compose(Kind::Sms, ct.phone, ct.name); });
        }
        if (!ct.lxmf.empty()) {
            w::section(body_, "LXMF (mesh)");
            w::label(body_, ct.lxmf, theme::kFontSmall);
            w::button(w::buttonRow(body_), LV_SYMBOL_ENVELOPE " Message", [ct] {
                shell::compose(Kind::Lxmf, ct.lxmf, ct.name);
            }, ct.phone.empty() || !shell::model().features.cellular);
        } else if (!shell::model().features.cellular) {
            w::label(body_, "No LXMF address yet: tap Edit to add it.", theme::kFontSmall);
        }
    }

    void buildEdit(lv_obj_t* pg, uint32_t id) {
        editing_ = id;
        const Contact* c = id ? shell::model().contact(id) : nullptr;
        w::header(pg, c ? "Edit contact" : "New contact", "Save", [this] { ordered([this] { save(); }); });
        body_ = w::scrollBody(pg);
        lv_obj_set_style_pad_hor(body_, 4, 0);
        w::section(body_, "Name");
        name_ = w::textarea(body_, "Name", true);
        lv_textarea_set_max_length(name_, 40);
        const bool phone = shell::model().features.cellular;
        if (phone) {
            w::section(body_, "Phone");
            phone_ = w::textarea(body_, "+39 ...", true);
            lv_textarea_set_accepted_chars(phone_, "+0123456789 ");
            lv_textarea_set_max_length(phone_, 24);
        }
        w::section(body_, "LXMF address (32 hex digits)");
        lxmf_ = w::textarea(body_, phone ? "optional" : "a1b2c3...", true);
        lv_textarea_set_accepted_chars(lxmf_, "0123456789abcdefABCDEF");
        lv_textarea_set_max_length(lxmf_, 32);
        if (c) {
            lv_textarea_set_text(name_, c->name.c_str());
            if (phone_) lv_textarea_set_text(phone_, c->phone.c_str());
            lv_textarea_set_text(lxmf_, c->lxmf.c_str());
        }
        if (rebuilding_) {
            lv_textarea_set_text(name_, typed_[0].c_str());
            if (phone_) lv_textarea_set_text(phone_, typed_[1].c_str());
            lv_textarea_set_text(lxmf_, typed_[2].c_str());
        }
        lv_group_focus_obj(name_);
    }

    void save() {
        if (top().kind != kEdit || !name_) return;
        Contact c;
        c.id = editing_;
        c.name = lv_textarea_get_text(name_);
        const Contact* old = shell::model().contact(editing_);
        if (phone_) c.phone = lv_textarea_get_text(phone_);
        else if (old) c.phone = old->phone;
        c.lxmf = lv_textarea_get_text(lxmf_);
        for (auto& ch : c.lxmf) ch = char(std::tolower(ch));
        if (c.name.empty() || (c.phone.empty() && c.lxmf.empty())) {
            shell::toast("Contact not saved", phone_ ? "It needs a name and a phone number or LXMF address"
                                                      : "It needs a name and an LXMF address");
            return;
        }
        if (!c.lxmf.empty() && c.lxmf.size() != 32) {
            shell::toast("Contact not saved", "An LXMF address has 32 hex digits");
            return;
        }
        Model& m = shell::model();
        if (Contact* existing = m.contact(c.id)) {
            *existing = c;
        } else {
            uint32_t max_id = 0;
            for (const auto& x : m.contacts) max_id = std::max(max_id, x.id);
            c.id = max_id + 1;
            m.contacts.push_back(c);
        }
        shell::backend().saveContact(c);
        replace(kDetail, c.id);
    }

    lv_obj_t* name_ = nullptr;
    lv_obj_t* phone_ = nullptr;
    lv_obj_t* lxmf_ = nullptr;
    uint32_t editing_ = 0;
    std::string typed_[3];
};

}  // namespace

App* makeContacts() { return new Contacts(); }

}  // namespace bothy::ui::apps
