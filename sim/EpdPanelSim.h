// EpdPanelSim — models the GDEQ031T10 e-paper panel for the desktop simulator.
//
// LVGL renders into `frame`. The panel only shows a new frame when the shared EpdRefreshPolicy decides to refresh,
// and a refresh takes as long as on the real panel (measured on the device 2026-12-08:
// 705 ms partial, 1207 ms full; GxEPD2 budgets are 700 / 1100). Full refreshes
// flash (inverse → black → white → image); partial refreshes leave a faint ghost on pixels that went from ink to
// paper, which only a full refresh clears. This makes slow or chatty UI visible on the desktop.
#pragma once

#include <cstdint>
#include <functional>
#include <vector>

#include "EpdRefreshPolicy.h"

class EpdPanelSim {
public:
    struct Timing {
        uint32_t partial_ms = 705;   // measured, test_epd 2026-12-08 (GxEPD2 budget 700)
        uint32_t full_ms = 1207;     // measured, test_epd 2026-12-08 (GxEPD2 budget 1100)
    };
    using RefreshDone = std::function<void(bothy::epd::RefreshKind, const bothy::epd::Rect&, uint32_t now)>;

    EpdPanelSim(int w, int h, Timing timing, bothy::epd::EpdRefreshPolicy::Config policy_cfg);

    // New LVGL frame (1 byte per pixel, 1 = ink) in which only `redrawn` can have changed. Diffs that area against
    // the previous frame and feeds the policy.
    void setFrame(const std::vector<uint8_t>& ink, const bothy::epd::Rect& redrawn, uint32_t now);
    void arcade(bool on){policy_.arcade(on);}
    void requestFull(uint32_t now) { policy_.requestFull(now); }
    void typing(uint32_t now) { policy_.typing(now); }
    void interaction(uint32_t now) { policy_.interaction(now); }
    void tick(uint32_t now);

    bool busy() const { return active_.kind != bothy::epd::RefreshKind::None; }
    // Render what the panel currently looks like into 0xAARRGGBB pixels (w*h).
    void render(uint32_t* argb, uint32_t now) const;

    const bothy::epd::EpdRefreshPolicy& policy() const { return policy_; }
    void onRefreshDone(RefreshDone cb) { done_cb_ = std::move(cb); }

    // Last refresh (for the debug overlay).
    bothy::epd::RefreshKind lastKind() const { return last_kind_; }
    const bothy::epd::Rect& lastArea() const { return last_area_; }
    uint32_t lastEndMs() const { return last_end_ms_; }

    int width() const { return w_; }
    int height() const { return h_; }

private:
    struct Active {
        bothy::epd::RefreshKind kind = bothy::epd::RefreshKind::None;
        bothy::epd::Rect area;
        uint32_t start = 0;
        uint32_t duration = 0;
    };

    void finish(uint32_t now);
    bool inArea(int x, int y, const bothy::epd::Rect& r) const {
        return x >= r.x1 && x <= r.x2 && y >= r.y1 && y <= r.y2;
    }

    int w_, h_;
    Timing timing_;
    bothy::epd::EpdRefreshPolicy policy_;
    std::vector<uint8_t> frame_;   // latest rendered frame (1 = ink)
    std::vector<uint8_t> shown_;   // panel state after the last completed refresh
    std::vector<uint8_t> target_;  // frame captured when the active refresh started
    std::vector<uint8_t> ghost_;   // 0..255 residual darkness from partial refreshes
    bool have_frame_ = false;
    Active active_;
    RefreshDone done_cb_;
    bothy::epd::RefreshKind last_kind_ = bothy::epd::RefreshKind::None;
    bothy::epd::Rect last_area_;
    uint32_t last_end_ms_ = 0;
};
