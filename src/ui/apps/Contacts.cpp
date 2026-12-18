#include "../I18n.h"
// Contacts: one person can have a phone number (SMS, calls) and an LXMF address (mesh).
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
    const char* name() const override { return TR("Contacts"); }
    const char* icon() const override { return LV_SYMBOL_LIST; }
    char shortcut() const override { return 'c'; }

    void openItem(uint32_t id) override {
        reset(kList);
        push(kDetail, id);
    }
    bool onAction() override {
        if (top().kind == kList) push(kEdit, 0);
        else if (top().kind == kEdit) save();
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

private:
    void buildList(lv_obj_t* pg) {
        w::header(pg, TR("Contacts"), TR("+ Add"), [this] { push(kEdit, 0); });
        body_ = w::scrollBody(pg);
        std::vector<const Contact*> list;
        for (const auto& c : shell::model().contacts) list.push_back(&c);
        std::sort(list.begin(), list.end(), [](const Contact* a, const Contact* b) { return a->name < b->name; });
        for (const Contact* c : list) {
            std::string sub = c->phone;
            if (!c->lxmf.empty()) sub += std::string(sub.empty() ? "" : " · ") + "LXMF " + text::shortHash(c->lxmf);
            const uint32_t id = c->id;
            w::row(body_, c->name, sub, "", [this, id] { push(kDetail, id); });
        }
        if (list.empty()) w::label(body_, TR("No contacts yet."), theme::kFontSmall);
    }

    void buildDetail(lv_obj_t* pg, uint32_t id) {
        const Contact* c = shell::model().contact(id);
        if (!c) {
            w::header(pg, TR("Contact"));
            return;
        }
        w::header(pg, c->name, TR("Edit"), [this, id] { push(kEdit, id); });
        body_ = w::scrollBody(pg);
        const Contact ct = *c;
        if (!ct.phone.empty() && shell::model().features.cellular) {
            w::section(body_, TR("Phone"));
            w::label(body_, ct.phone, theme::kFontTitle);
            lv_obj_t* r = w::buttonRow(body_);
            w::button(r, TR(LV_SYMBOL_CALL " Call"), [ct] { shell::dial(ct.phone); }, true);
            w::button(r, "SMS", [ct] { shell::compose(Kind::Sms, ct.phone, ct.name); });
        }
        if (!ct.lxmf.empty()) {
            w::section(body_, TR("LXMF (mesh)"));
            w::label(body_, ct.lxmf, theme::kFontSmall);
            w::button(w::buttonRow(body_), TR(LV_SYMBOL_ENVELOPE " Message"), [ct] {
                shell::compose(Kind::Lxmf, ct.lxmf, ct.name);
            });
        }
    }

    void buildEdit(lv_obj_t* pg, uint32_t id) {
        editing_ = id;
        const Contact* c = id ? shell::model().contact(id) : nullptr;
        w::header(pg, c ? TR("Edit contact") : TR("New contact"), TR("Save"), [this] { save(); });
        body_ = w::scrollBody(pg);
        lv_obj_set_style_pad_hor(body_, 4, 0);
        w::section(body_, TR("Name"));
        name_ = w::textarea(body_, TR("Name"), true);
        lv_textarea_set_max_length(name_, 40);
        w::section(body_, TR("Phone"));
        phone_ = w::textarea(body_, "+39 ...", true);
        lv_textarea_set_accepted_chars(phone_, "+0123456789 ");
        lv_textarea_set_max_length(phone_, 24);
        w::section(body_, TR("LXMF address (32 hex digits)"));
        lxmf_ = w::textarea(body_, TR("optional"), true);
        lv_textarea_set_accepted_chars(lxmf_, "0123456789abcdefABCDEF");
        lv_textarea_set_max_length(lxmf_, 32);
        if (c) {
            lv_textarea_set_text(name_, c->name.c_str());
            lv_textarea_set_text(phone_, c->phone.c_str());
            lv_textarea_set_text(lxmf_, c->lxmf.c_str());
        }
        lv_group_focus_obj(name_);
    }

    void save() {
        if (top().kind != kEdit || !name_) return;
        Contact c;
        c.id = editing_;
        c.name = lv_textarea_get_text(name_);
        c.phone = lv_textarea_get_text(phone_);
        c.lxmf = lv_textarea_get_text(lxmf_);
        for (auto& ch : c.lxmf) ch = char(std::tolower(static_cast<unsigned char>(ch)));
        if (c.name.empty() || (c.phone.empty() && c.lxmf.empty())) {
            shell::toast(TR("Contact not saved"), TR("It needs a name and a phone number or LXMF address"));
            return;
        }
        if (!c.lxmf.empty() && (c.lxmf.size() != 32 || c.lxmf.find_first_not_of("0123456789abcdef") != std::string::npos)) {
            shell::toast(TR("Contact not saved"), TR("An LXMF address has 32 hex digits"));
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
};

}  // namespace

App* makeContacts() { return new Contacts(); }

}  // namespace bothy::ui::apps
