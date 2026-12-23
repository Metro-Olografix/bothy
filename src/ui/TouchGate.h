// TouchGate — taps count only for what is on the panel. Standard C++ only (firmware, simulator, tests/host).
//
// E-paper shows a new page 0.7-1.2 s after LVGL has built it. Until then the user still sees the old page, and a tap
// aimed at it used to press whatever the new page has at that point. The shell calls changed() when it switches
// page, dialog or layout; a press that starts before the panel has shown the result is swallowed until the finger
// lifts. Keyboard and touch keys are not gated: they do not depend on positions (D33: typing streams).
#pragma once

#include <cstdint>

namespace bothy::ui {

class TouchGate {
public:
    static constexpr uint32_t kMaxWaitMs = 4000;  // never block longer, whatever the panel reports

    void changed(uint32_t now_ms) {
        step_ = Step::Render;
        since_ = now_ms;
        if (down_) swallow_ = true;  // the finger was already down on the old page
    }

    // Every loop, after LVGL and the panel ran. rendered: LVGL has nothing left to draw. pending: the refresh policy
    // still holds changes. refreshing: the panel is busy.
    void update(bool rendered, bool pending, bool refreshing, uint32_t now_ms) {
        if (step_ == Step::Render && rendered) step_ = Step::Queued;
        if (step_ == Step::Queued && !pending) step_ = Step::Drawing;  // the refresh that contains it has started
        if (step_ == Step::Drawing && !refreshing) step_ = Step::Open;
        if (step_ != Step::Open && now_ms - since_ >= kMaxWaitMs) step_ = Step::Open;
    }

    // Raw finger state in, the state for LVGL out.
    bool filter(bool down) {
        if (down && !down_ && step_ != Step::Open) swallow_ = true;
        down_ = down;
        if (!down) swallow_ = false;
        return down && !swallow_;
    }

    bool open() const { return step_ == Step::Open; }

private:
    enum class Step : uint8_t { Open, Render, Queued, Drawing };
    Step step_ = Step::Open;
    uint32_t since_ = 0;
    bool down_ = false, swallow_ = false;
};

}  // namespace bothy::ui
