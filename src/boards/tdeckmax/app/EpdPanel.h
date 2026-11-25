// EpdPanel — the e-paper side of the LVGL flush on the T-Deck Max.
//
// Roadmap step A4: the refresh policy (src/epd) is real, the panel is not. No SPI traffic, no GPIO: refreshes are
// logged and timed with the GxEPD2 GDEQ031T10 wait budgets (docs/04: 700 ms partial, 1100 ms full) so the policy
// sees a realistic busy panel. M0/M2 replace start() with GxEPD2 under SharedSPILock (CLAUDE.md, shared SPI).
#pragma once

#include <cstdint>
#include <vector>

#include "EpdRefreshPolicy.h"

namespace bothy::fw {

class EpdPanel {
public:
    EpdPanel(int16_t width, int16_t height);

    // The whole frame as an ink mask, one byte per pixel, 1 = black (same as sim/EpdPanelSim). The changed area is
    // the bounding box of the pixels that differ from the previous frame; the first frame counts as all changed.
    void setFrame(const uint8_t* ink, uint32_t now_ms);
    void requestFull(uint32_t now_ms) { policy_.requestFull(now_ms); }
    void tick(uint32_t now_ms);

    const epd::EpdRefreshPolicy& policy() const { return policy_; }

private:
    void start(const epd::RefreshRequest& r, uint32_t now_ms);

    int16_t w_, h_;
    std::vector<uint8_t> frame_;
    epd::EpdRefreshPolicy policy_;
    uint32_t busy_until_ = 0;
    bool have_frame_ = false;
};

}  // namespace bothy::fw
