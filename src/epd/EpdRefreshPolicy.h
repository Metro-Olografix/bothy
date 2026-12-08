// EpdRefreshPolicy — decides when and how the e-paper panel refreshes.
//
// Hardware-independent (no LVGL, no Arduino) so that the same logic drives the GxEPD2 flush on the device and the
// panel model in the desktop simulator, and can be unit-tested on the host.
//
// Rules (docs/04-display-input-audio.md, CLAUDE.md "E-paper"):
//  - Never refresh per change: wait until the frame has been stable for `settle_ms`, then push the union of all
//    changed areas in one refresh.
//  - The panel is busy for ~700 ms (partial) / ~1100 ms (full) — GxEPD2 GDEQ031T10 wait budgets. Changes that arrive
//    while it is busy are accumulated and pushed when it is free.
//  - Typing: a key inside a word holds the refresh until the word ends (space, punctuation, Enter) or typing pauses
//    for `typing_pause_ms`, so the text shows a word at a time instead of a letter or two at a time.
//  - Use a full refresh (clears ghosting) when most of the screen changed, when explicitly requested, or after
//    `full_every_n_partials` partial refreshes.
#pragma once

#include <cstdint>

namespace bothy::epd {

struct Rect {
    // Inclusive pixel coordinates, like lv_area_t.
    int16_t x1 = 0, y1 = 0, x2 = -1, y2 = -1;

    bool empty() const { return x2 < x1 || y2 < y1; }
    int32_t area() const { return empty() ? 0 : int32_t(x2 - x1 + 1) * int32_t(y2 - y1 + 1); }
    void join(const Rect& o);
};

enum class RefreshKind : uint8_t { None, Partial, Full };

struct RefreshRequest {
    RefreshKind kind = RefreshKind::None;
    Rect area;  // whole panel for Full
};

class EpdRefreshPolicy {
public:
    struct Config {
        int16_t width = 240;
        int16_t height = 320;
        uint32_t settle_ms = 150;         // quiet time after the last change before refreshing
        uint32_t max_defer_ms = 1500;     // refresh anyway if changes keep coming for this long
        uint8_t full_area_percent = 60;   // changed area above this → full refresh
        uint16_t full_every_n_partials = 30;
        uint32_t typing_pause_ms = 1200;  // a pause inside a word shows what was typed so far
        uint32_t typing_max_ms = 8000;    // a very long word still shows at least this often
    };

    explicit EpdRefreshPolicy(const Config& cfg) : cfg_(cfg) {}
    EpdRefreshPolicy() : EpdRefreshPolicy(Config{}) {}

    // The rendered frame changed inside `r` at time `now_ms`.
    void markDirty(const Rect& r, uint32_t now_ms);
    // Force the next refresh to be a full one (e.g. after wake from sleep, screen switch, ghosting cleanup).
    void requestFull(uint32_t now_ms);
    // A key was typed into a text field. `word_end` = space, punctuation or Enter: refresh as usual; any other key
    // (letters, digits, Backspace) holds the refresh until the word ends or typing pauses.
    void typing(uint32_t now_ms, bool word_end);

    // Call regularly. Returns the refresh to start now, or kind == None.
    // `panel_busy` = a refresh is still in progress (BUSY pin high / simulated timer running).
    RefreshRequest poll(uint32_t now_ms, bool panel_busy);

    bool pending() const { return pending_; }  // changes waiting for a refresh
    uint32_t partialCount() const { return partial_total_; }
    uint32_t fullCount() const { return full_total_; }
    const Config& config() const { return cfg_; }

private:
    Config cfg_;
    Rect dirty_;
    bool pending_ = false;
    bool full_requested_ = false;
    uint32_t first_change_ms_ = 0;
    uint32_t last_change_ms_ = 0;
    uint16_t partials_since_full_ = 0;
    uint32_t partial_total_ = 0;
    uint32_t full_total_ = 0;
    bool typing_hold_ = false;
    uint32_t typing_start_ms_ = 0;
    uint32_t typing_last_ms_ = 0;
};

}  // namespace bothy::epd
