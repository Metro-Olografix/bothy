#include "App.h"

#include "Widgets.h"

#include <cstdio>
#include <cstdlib>

namespace bothy::ui {

void PagedApp::onStart(lv_obj_t* root) {
    root_ = root;
    if (stack_.empty()) stack_.push_back(Page{});
    navigated_ = true;  // nothing on screen to save yet
    dirty_ = false;
    rebuild();
}

void PagedApp::onStop() {
    root_ = nullptr;
    body_ = nullptr;
    stack_.clear();
    dirty_ = false;
}

void PagedApp::save() {
    if (!root_ || stack_.empty()) return;
    Page& p = stack_.back();
    p.scroll = body_ ? lv_obj_get_scroll_y(body_) : 0;
    p.focus = w::focusedIndex();
}

void PagedApp::navigateFrom() {
    if (!navigated_) {
        save();
        if (root_ && !stack_.empty()) leaving(stack_.back());
    }
    navigated_ = true;
    dirty_ = true;
}

void PagedApp::push(int kind, uint32_t arg) {
    navigateFrom();
    stack_.push_back(Page{kind, arg});
}

void PagedApp::replace(int kind, uint32_t arg) {
    navigateFrom();
    if (!stack_.empty()) stack_.pop_back();
    stack_.push_back(Page{kind, arg});
}

void PagedApp::reset(int kind, uint32_t arg) {
    navigateFrom();
    stack_.clear();
    stack_.push_back(Page{kind, arg});
}

bool PagedApp::onBack() {
    if (stack_.size() <= 1) return false;
    navigateFrom();
    stack_.pop_back();
    return true;
}

void PagedApp::tick(uint32_t) {
    if (!dirty_ || !root_) return;
    dirty_ = false;
    rebuild();
}

void PagedApp::rebuild() {
    if (!navigated_) {
        save();
        leaving(stack_.back());
    }
    navigated_ = false;
    lv_obj_clean(root_);
    body_ = nullptr;
    w::newPageGroup();
    const Page p = stack_.back();
    build(root_, p);
    if (body_ && p.scroll > 0) {
        lv_obj_update_layout(body_);
        lv_obj_scroll_to_y(body_, p.scroll, LV_ANIM_OFF);
    }
    w::focusIndex(p.focus);
    // Layout audit (simulator: BOTHY_UI_AUDIT=1): how far each page's body overflows the screen. The owner wants
    // pages that fit without scrolling (240 x 320, slow e-paper scroll); sim/audit-pages.py walks the pages.
    if (body_ && std::getenv("BOTHY_UI_AUDIT")) {
        lv_obj_update_layout(body_);
        std::printf("[audit] page %d arg %lu: body %d px, overflow %d px\n", p.kind,
                    (unsigned long)p.arg, int(lv_obj_get_height(body_)),
                    int(lv_obj_get_scroll_bottom(body_) + lv_obj_get_scroll_y(body_)));
        std::fflush(stdout);
    }
}

}  // namespace bothy::ui
