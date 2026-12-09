// EpdPanel — the e-paper side of the LVGL flush on the T-Deck Max.
//
// The refresh policy (src/epd) decides; GxEPD2 1.5.5 (GxEPD2_310_GDEQ031T10, as in LilyGO's examples) draws. Full
// refresh = display(false), partial = displayWindow() on the policy's area. GxEPD2 blocks until BUSY drops (budgets
// 1100 ms full / 700 ms partial, docs/04); each refresh logs its measured time with the [epd] tag.
// TODO(M1/M2): share one SPIClass with LoRa and SD under SharedSPILock and yield in GxEPD2's busy callback
// (CLAUDE.md, shared SPI); for now the e-paper is the only SPI user in the firmware.
#pragma once

#include <cstdint>
#include <vector>

#include "EpdRefreshPolicy.h"

namespace bothy::fw {

class EpdPanel {
public:
    EpdPanel(int16_t width, int16_t height);
    // SPI + GxEPD2 init (LilyGO: init(115200, true, 2, false), rotation 0). False = no panel; the UI still runs.
    bool begin();

    // The whole frame as an ink mask, one byte per pixel, 1 = black (same as sim/EpdPanelSim). The changed area is
    // the bounding box of the pixels that differ from the previous frame; the first frame counts as all changed.
    void setFrame(const uint8_t* ink, uint32_t now_ms);
    void requestFull(uint32_t now_ms) { policy_.requestFull(now_ms); }
    void typing(bool word_end, uint32_t now_ms) { policy_.typing(now_ms, word_end); }
    void tick(uint32_t now_ms);
    // Nothing left to draw and no refresh running (the screen shows the last frame).
    bool idle(uint32_t now_ms) const { return !policy_.pending() && !busy(now_ms); }

    const epd::EpdRefreshPolicy& policy() const { return policy_; }
    // Called every few ms while a refresh waits on BUSY (0.7-1.5 s with the UI loop blocked). main.cpp uses it to
    // keep the voice-note heartbeat alive during the refresh.
    static void setWhileBusy(void (*fn)());

private:
    void start(const epd::RefreshRequest& r, uint32_t now_ms);
    // Only the no-panel path times a refresh. A plain deadline of 0 for "not busy" read as busy for good once
    // millis() passed 2^31 (24.9 days of uptime): the screen froze (review 2026-12-09).
    bool busy(uint32_t now_ms) const { return busy_timed_ && int32_t(busy_until_ - now_ms) > 0; }

    int16_t w_, h_;
    std::vector<uint8_t> frame_;
    epd::EpdRefreshPolicy policy_;
    uint32_t busy_until_ = 0;
    bool busy_timed_ = false;
    bool have_frame_ = false;
    bool ready_ = false;
};

}  // namespace bothy::fw
