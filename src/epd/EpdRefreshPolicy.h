// EpdRefreshPolicy — decides when and how the e-paper panel refreshes.
//
// Hardware-independent (no LVGL, no Arduino) so that the same logic drives the GxEPD2 flush on the device and the
// panel model in the desktop simulator, and can be unit-tested on the host.
//
// Direct interactive dispatch: input-related changes launch as soon as the
// panel is free. Background updates retain a short coalescing interval.
// Explicit hygiene refreshes (lock, boot, warnings, manual cleanup) win.
// Large interactive changes use the vendor partial waveform, not full flashes.
// A bounded hard wear limit prevents indefinitely suppressing full refreshes.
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
        uint32_t settle_ms = 25;         // quiet time after the last change before refreshing
        uint32_t max_defer_ms = 200;     // refresh anyway if changes keep coming for this long
        uint8_t full_area_percent = 60;   // changed area above this → full refresh
        uint16_t full_every_n_partials = 30;
        uint16_t hard_full_after_partials = 60; // even continuous input cannot postpone forever
        uint32_t interaction_ms = 900;        // recent touch/navigation, not just text input
        uint32_t typing_settle_ms = 0;   // settle time while typing (the next frame is at most one LVGL period away)
        uint32_t typing_idle_ms = 2500;   // no key for this long = no longer typing (the wear full refresh may run)
    };

    explicit EpdRefreshPolicy(const Config& cfg) : cfg_(cfg) {}
    EpdRefreshPolicy() : EpdRefreshPolicy(Config{}) {}

    // The rendered frame changed inside `r` at time `now_ms`.
    void markDirty(const Rect& r, uint32_t now_ms);
    // Force the next refresh to be a full one (e.g. after wake from sleep, screen switch, ghosting cleanup).
    void requestFull(uint32_t now_ms);
    // A key was typed into a text field: refresh as soon as the panel is free, and hold the wear full refresh.
    void typing(uint32_t now_ms);
    void interaction(uint32_t now_ms);
    void arcade(bool on){arcade_=on;}
    // When the panel is free, compare desired against last dispatched pixels.
    // A canceled press/release or superseded redraw need not refresh at all.
    Rect pendingArea() const { return dirty_; }
    void reconcile(const Rect& actual);
    bool explicitFullPending() const { return full_requested_; }
    bool typingActive(uint32_t now_ms) const { return typing_ && now_ms - typing_last_ms_ < cfg_.typing_idle_ms; }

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
    bool arcade_=false;
    bool typing_ = false;
    bool interacting_ = false;
    bool urgent_pending_ = false;
    uint32_t interaction_last_ms_=0;
    uint32_t typing_last_ms_ = 0;
};

}  // namespace bothy::epd
