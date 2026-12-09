// TouchKeyFilter — one action per press of a touch key. Standard C++ only (no LVGL, no Arduino), so the firmware
// and tests/host/test_touch_keys.cpp share it.
//
// The CST66xx repeats a key's "down" report while the finger stays on it, so the firmware acts on the press edge.
// The first edge detector (2026-12-09) still went back two pages on one tap (owner, 2026-12-10). It forgot the held
// key whenever 300 ms had passed since the last report it had read, and it checked that *before* reading what the
// controller had waiting. The action of a key is what stalls the UI loop: going back redraws a page, and a thread
// redraw takes about 0.5 s. So the loop came back more than 300 ms later, forgot the key, then read the next "down"
// repeat of the same press and acted again.
//
// Rules now:
//   - a key is released by its own "up" report, by a report without keys, or by silence: no report for kSilenceMs,
//     checked only when a poll found nothing waiting (idle()), never before reading;
//   - a press acts only if kRepressMs have passed since the last press of that key that acted. This also covers a
//     controller that would slip a report without keys between two repeats (not observed, not excluded).
#pragma once

#include <cstdint>

namespace bothy::ui {

class TouchKeyFilter {
public:
    static constexpr uint8_t kKeys = 3;
    static constexpr uint32_t kSilenceMs = 300;  // a missed release: no report at all for this long
    static constexpr uint32_t kRepressMs = 250;  // two presses of one key closer than this are one press

    // A key report (id 0..2, down or up) read at now_ms. True = a new press: act on it.
    bool key(uint8_t id, bool down, uint32_t now_ms) {
        last_report_ = now_ms;
        seen_ = true;
        if (id >= kKeys) return false;
        if (down == held_[id]) return false;  // a repeat of the state we already have
        held_[id] = down;
        if (!down) return false;
        if (acted_[id] && now_ms - acted_at_[id] < kRepressMs) return false;
        acted_[id] = true;
        acted_at_[id] = now_ms;
        return true;
    }

    // A report without keys (nothing pressed, or a finger on the screen): no key is held.
    void other(uint32_t now_ms) {
        last_report_ = now_ms;
        seen_ = true;
        release();
    }

    // A poll found no report waiting. True = the silence timeout ran out (the caller drops its pointer state too).
    bool idle(uint32_t now_ms) {
        if (!seen_ || now_ms - last_report_ <= kSilenceMs) return false;
        seen_ = false;
        release();
        return true;
    }

    bool held(uint8_t id) const { return id < kKeys && held_[id]; }

private:
    void release() {
        for (bool& h : held_) h = false;
    }

    bool held_[kKeys] = {};
    bool acted_[kKeys] = {};
    uint32_t acted_at_[kKeys] = {};
    uint32_t last_report_ = 0;
    bool seen_ = false;
};

}  // namespace bothy::ui
