// App — the internal App API for built-in apps (docs/15 §2 "App API sketch").
//
// v1 apps are compiled into the firmware and signed with it. The lifecycle below follows the sketch in docs/15 so a
// sandboxed runtime (WASM, later) could implement the same interface. Apps reach the services only through the
// shell (shell::model(), shell::backend()); they never touch hardware.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "Backend.h"
#include "lvgl.h"

namespace bothy::ui {

class App {
public:
    virtual ~App() = default;

    virtual const char* id() const = 0;    // storage dir /bothy/apps/<id>/ (docs/13 §14)
    virtual const char* name() const = 0;
    virtual const char* icon() const = 0;  // LV_SYMBOL_*
    virtual char shortcut() const = 0;     // letter that opens the app from the face or the app list
    virtual uint32_t badge() const { return 0; }
    // false = not in the app list and not reachable by its shortcut or openApp (a feature that is switched off).
    virtual bool available() const { return true; }

    // Lifecycle. `root` is the content area below the status bar; the app owns its children until onStop().
    virtual void onStart(lv_obj_t* root) = 0;
    virtual void onResume() {}  // shown again after the lock screen or a call
    virtual void onPause() {}   // hidden by the lock screen or a call
    virtual void onStop() {}    // closed; `root` is about to be deleted
    virtual void onChange(const Change&) {}

    virtual bool onBack() { return false; }      // true = handled inside the app
    virtual bool onKey(uint32_t) { return false; }  // keyboard key before LVGL sees it; true = consumed
    virtual bool onAction() { return false; }    // right touch key (primary action)
    virtual void tick(uint32_t /*now_ms*/) {}
    // BOOT paged past the end of what is on screen (dir as in shell::scrollPage): load more if there is more.
    virtual void onScrollEdge(int /*dir*/) {}

    // Intent from another app or a notification: show item `id` (a conversation, a contact, a note) next time the
    // app is shown. Called before onStart() if the app is closed.
    virtual void openItem(uint32_t /*id*/) {}
};

// Helper base for apps made of a stack of pages. Pages are rebuilt from the Model (see Widgets.h: rebuilding is
// cheap on e-paper because only changed pixels refresh). Navigation and rebuilds are deferred to tick() so that a
// click handler never deletes the object it is running on.
class PagedApp : public App {
public:
    void onStart(lv_obj_t* root) override;
    void onResume() override { invalidate(); }
    void onStop() override;
    bool onBack() override;
    void tick(uint32_t now_ms) override;

protected:
    struct Page {
        int kind = 0;
        uint32_t arg = 0;
        lv_coord_t scroll = 0;  // restored after a rebuild or when coming back
        int focus = -1;
    };

    void push(int kind, uint32_t arg = 0);
    void replace(int kind, uint32_t arg = 0);
    void reset(int kind, uint32_t arg = 0);  // clear the stack, show this page
    void invalidate() { dirty_ = true; }
    bool isOpen() const { return root_ != nullptr; }
    const Page& top() const { return stack_.back(); }
    // For an on-screen button that uses typed text (Send, Save): runs `fn` after the keys typed before the tap have
    // reached their field (InputQueue), and only if this page is still the one on screen.
    void ordered(std::function<void()> fn);

    // Build page `p` into `root` (already cleaned, with a fresh focus group). Set body_ to the scrollable body so
    // its scroll position can be kept.
    virtual void build(lv_obj_t* root, const Page& p) = 0;
    virtual void leaving(const Page&) {}  // before the page is torn down: save drafts here

    lv_obj_t* body_ = nullptr;
    bool rebuilding_ = false;  // during build(): the same page again (new data, back from the lock screen), not a visit

private:
    void save();
    void navigateFrom();
    void rebuild();

    lv_obj_t* root_ = nullptr;
    std::vector<Page> stack_;
    bool dirty_ = false;
    bool navigated_ = false;  // the page on screen is no longer the top of the stack
    uint32_t page_serial_ = 0;  // +1 on every navigation: which page a queued button belongs to
};

namespace apps {
// All built-in apps, in app-list order.
std::vector<App*> createAll();
}

}  // namespace bothy::ui
