// EpdPanel — the e-paper side of the LVGL flush on the T-Deck Pro.
//
// The refresh policy (src/epd) decides; GxEPD2 1.5.5 (GxEPD2_310_GDEQ031T10, as in LilyGO's examples) draws. Full
// refresh = display(false), partial = displayWindow() on the policy's area; each refresh logs its measured time with
// the [epd] tag.
//
// Refreshes run in their own task ("epd", D33, 2026-12-09). Until then the UI loop called GxEPD2 itself and stood
// still for the whole BUSY wait (0.7 s partial, 1.2 s full): keys piled up in the TCA8418's 10-event FIFO (5 key
// presses) and were lost past that, LVGL did not draw, and the voice-note heartbeat had to be fed from GxEPD2's busy
// callback. Now the loop hands the task one refresh at a time and keeps running: it polls the keyboard, LVGL draws
// what was typed meanwhile, and the policy sends it as the next refresh once the panel is free.
//
// Ownership: the UI loop writes GxEPD2's frame buffer (in start()) only while no refresh is running; the task owns
// the SPI side of the panel (begin() runs before the task exists). `busy_` is the hand-over.
#pragma once

#include <atomic>
#include <cstdint>
#include <vector>

#include "EpdRefreshPolicy.h"

namespace bothy::fw {

class EpdPanel {
public:
    EpdPanel(int16_t width, int16_t height);
    // SPI + GxEPD2 init (LilyGO: init(115200, true, 2, false), rotation 0), then the refresh task. False = no panel;
    // the UI still runs.
    bool begin();

    // The whole frame as an ink mask, one byte per pixel, 1 = black (same as sim/EpdPanelSim); only `redrawn` can
    // differ from the previous frame (LVGL direct mode, src/ui/EpdFlush.h). The changed area is the bounding box of
    // the pixels inside it that differ; the first frame counts as all changed.
    void setFrame(const uint8_t* ink, const epd::Rect& redrawn, uint32_t now_ms);
    void arcade(bool on){policy_.arcade(on);}
    void requestFull(uint32_t now_ms) { policy_.requestFull(now_ms); }
    void typing(uint32_t now_ms) { policy_.typing(now_ms); }
    void interaction(uint32_t now_ms) { policy_.interaction(now_ms); }
    // Starts the next refresh if the policy wants one and the panel is free. Never waits for the panel.
    void tick(uint32_t now_ms);
    // Nothing left to draw and no refresh running (the screen shows the last frame).
    bool idle(uint32_t now_ms) const { return !policy_.pending() && !busy(now_ms); }

    const epd::EpdRefreshPolicy& policy() const { return policy_; }

private:
    void start(const epd::RefreshRequest& r, uint32_t now_ms);
    static void taskMain(void* self);
    void runJob();
    // Only the no-panel path times a refresh. A plain deadline of 0 for "not busy" read as busy for good once
    // millis() passed 2^31 (24.9 days of uptime): the screen froze (review 2026-12-09).
    bool busy(uint32_t now_ms) const {
        return busy_.load(std::memory_order_acquire) || (busy_timed_ && int32_t(busy_until_ - now_ms) > 0);
    }

    struct Job {
        bool full = false;
        int16_t x0 = 0, y0 = 0, x1 = 0, y1 = 0;
        uint32_t partial_count=0, full_count=0;
    };

    int16_t w_, h_;
    std::vector<uint8_t> frame_;
    std::vector<uint8_t> dispatched_;  // last submitted physical-frame pixels (UI task only)
    epd::EpdRefreshPolicy policy_;
    uint32_t busy_until_ = 0;
    bool busy_timed_ = false;
    bool have_frame_ = false;
    bool ready_ = false;
    void* task_ = nullptr;          // TaskHandle_t
    Job job_;                       // written by the loop before it wakes the task, read by the task
    std::atomic<bool> busy_{false};  // a refresh is queued or running in the task
};

}  // namespace bothy::fw
