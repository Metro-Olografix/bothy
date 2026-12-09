// InputQueue — keyboard keys and touch keys in the order they were pressed. Standard C++ only (no LVGL, no Arduino),
// so the firmware, the simulator and tests/host/test_input_queue.cpp share it.
//
// Every key goes to the shell first (back, shortcuts, PIN, Enter = send), and keys the shell does not consume go on to
// LVGL's keypad driver, which takes one per indev read. Before 2026-12-09 the shell saw each key as soon as it was
// polled, while the characters before it were still waiting for LVGL: after the UI loop had been blocked (an e-paper
// refresh, a thread loading its history) the keyboard delivered a burst, and an Enter at its end sent the message
// with only the characters LVGL had already typed into the box (owner report; reproduced in the simulator).
// Now the shell sees a key only after LVGL has taken every earlier key, and touch keys (the right one sends) wait in
// the same line.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>

namespace bothy::ui {

class InputQueue {
public:
    static constexpr size_t kMaxPending = 64;  // a burst longer than this after a stall is dropped at the end

    void key(uint32_t k) {
        if (k != 0 && !(k & kTouchBit) && pending_.size() < kMaxPending) pending_.push_back(k);
    }
    // Touch key 0 = left, 1 = centre, 2 = right.
    void touch(uint8_t id) {
        if (pending_.size() < kMaxPending) pending_.push_back(kTouchBit | id);
    }

    // Hands queued input to the shell while LVGL has nothing left to read. shellKey(k) returns true when the shell
    // consumed the key; otherwise the key is kept for LVGL and the pump stops, so the next key reaches the shell only
    // after LVGL has read this one. shellTouch(id) runs touch keys. Call it from the UI loop, outside LVGL's timer
    // handler (the shell may rebuild pages).
    template <class ShellKey, class ShellTouch>
    void pump(ShellKey&& shellKey, ShellTouch&& shellTouch) {
        while (!pending_.empty() && !for_lvgl_) {
            const uint32_t k = pending_.front();
            pending_.pop_front();
            if (k & kTouchBit) shellTouch(uint8_t(k & 0xFF));
            else if (!shellKey(k)) for_lvgl_ = k;
        }
    }

    // LVGL keypad driver: the key to press next, if any.
    bool nextForLvgl(uint32_t& k) {
        if (!for_lvgl_) return false;
        k = for_lvgl_;
        for_lvgl_ = 0;
        return true;
    }

    bool idle() const { return pending_.empty() && !for_lvgl_; }

private:
    static constexpr uint32_t kTouchBit = 0x80000000u;  // LVGL key codes are 21-bit Unicode or small control codes
    std::deque<uint32_t> pending_;
    uint32_t for_lvgl_ = 0;
};

}  // namespace bothy::ui
