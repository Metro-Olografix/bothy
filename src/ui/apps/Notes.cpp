// Notes: plain text notes, stored per app under /bothy/apps/notes/ (docs/13 §14), encrypted like every SD file.
#include <algorithm>

#include "../Shell.h"
#include "../Text.h"
#include "../Theme.h"
#include "../Widgets.h"
#include "Apps.h"

namespace bothy::ui::apps {

namespace {

using namespace bothy::model;

enum PageKind { kList, kEdit };

class Notes final : public PagedApp {
public:
    const char* id() const override { return "notes"; }
    const char* name() const override { return "Notes"; }
    const char* icon() const override { return LV_SYMBOL_EDIT; }
    char shortcut() const override { return 'n'; }

    bool onAction() override {
        if (top().kind == kList) newNote();
        return true;
    }

protected:
    void build(lv_obj_t* root, const Page& p) override {
        title_ = text_ = nullptr;
        lv_obj_t* pg = w::page(root);
        if (p.kind == kList) buildList(pg);
        else buildEdit(pg, p.arg);
    }

    void leaving(const Page& p) override {
        if (p.kind != kEdit || !title_) return;
        Model& m = shell::model();
        Note* n = m.note(p.arg);
        if (!n) return;
        const std::string t = lv_textarea_get_text(title_), b = lv_textarea_get_text(text_);
        if (t.empty() && b.empty()) {  // an empty note is not worth keeping
            shell::backend().deleteNote(n->id);
            m.notes.erase(std::remove_if(m.notes.begin(), m.notes.end(), [&](const Note& x) { return x.id == p.arg; }),
                          m.notes.end());
            return;
        }
        if (t != n->title || b != n->body) {
            n->title = t;
            n->body = b;
            n->modified = shell::now();
            shell::backend().saveNote(*n);
        }
    }

private:
    void newNote() {
        Model& m = shell::model();
        uint32_t max_id = 0;
        for (const auto& n : m.notes) max_id = std::max(max_id, n.id);
        Note n;
        n.id = max_id + 1;
        n.modified = shell::now();
        m.notes.push_back(n);
        push(kEdit, n.id);
    }

    void buildList(lv_obj_t* pg) {
        w::header(pg, "Notes", "+ New", [this] { newNote(); });
        body_ = w::scrollBody(pg);
        Model& m = shell::model();
        std::vector<const Note*> list;
        for (const auto& n : m.notes) list.push_back(&n);
        std::sort(list.begin(), list.end(), [](const Note* a, const Note* b) { return a->modified > b->modified; });
        const int64_t now = shell::now();
        for (const Note* n : list) {
            std::string first = n->body.substr(0, n->body.find('\n'));
            const uint32_t id = n->id;
            w::row(body_, n->title.empty() ? (first.empty() ? "(empty)" : first) : n->title,
                   n->title.empty() ? "" : first, text::shortTime(n->modified, now), [this, id] { push(kEdit, id); });
        }
        if (list.empty()) w::label(body_, "No notes. Tap + New.", theme::kFontSmall);
    }

    void buildEdit(lv_obj_t* pg, uint32_t id) {
        Note* n = shell::model().note(id);
        w::header(pg, "Note", "Delete", [this, id] {
            w::confirm("Delete this note?", "", "Delete", [this, id] {
                Model& m = shell::model();
                shell::backend().deleteNote(id);
                m.notes.erase(std::remove_if(m.notes.begin(), m.notes.end(), [&](const Note& x) { return x.id == id; }),
                              m.notes.end());
                title_ = text_ = nullptr;  // nothing left to save
                onBack();
            });
        });
        lv_obj_t* box = lv_obj_create(pg);
        lv_obj_remove_style_all(box);
        lv_obj_set_width(box, LV_PCT(100));
        lv_obj_set_flex_grow(box, 1);
        lv_obj_set_flex_flow(box, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_all(box, 4, 0);
        lv_obj_set_style_pad_row(box, 4, 0);
        lv_obj_clear_flag(box, LV_OBJ_FLAG_SCROLLABLE);
        title_ = w::textarea(box, "Title", true);
        lv_textarea_set_max_length(title_, 60);
        text_ = w::textarea(box, "Write here. Enter starts a new line.", false);
        lv_obj_set_flex_grow(text_, 1);
        if (n) {
            lv_textarea_set_text(title_, n->title.c_str());
            lv_textarea_set_text(text_, n->body.c_str());
        }
        lv_group_focus_obj(n && !n->title.empty() ? text_ : title_);
    }

    lv_obj_t* title_ = nullptr;
    lv_obj_t* text_ = nullptr;
};

}  // namespace

App* makeNotes() { return new Notes(); }

}  // namespace bothy::ui::apps
