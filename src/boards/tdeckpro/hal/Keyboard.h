// Keyboard — TCA8418 QWERTY matrix on the T-Deck Pro (I2C 0x34, INT GPIO15, reset XL9555 P11; docs/04).
//
// Matrix 4 x 10, event decoding and the three layers mirror LilyGO examples/keypad/keypad.ino (lines 9-10, 43-62,
// 97-109, 372-380). Layer use (first mapping, to be tuned on the device in M2): the up-arrow key held = symbols,
// a tap on "sym" toggles capitals. Keys come out as the codes the shell and LVGL take: ASCII, LV_KEY_ENTER,
// LV_KEY_BACKSPACE, and shell::kKeyMic for the microphone key.
//
// The TCA8418 holds only 10 events (5 key presses with their releases) and drops the rest. Since D33 (2026-12-09)
// a small task ("kbd") drains it every 10 ms into a 64-key queue, so a UI loop that is busy for a while (a thread
// loading its history, a page rebuild) no longer loses what was typed meanwhile. Wire's bus lock is per task and
// covers the repeated start, so the task can share the bus with touch, charger and expander.
// TODO(M4): wake the task from KB_INT (GPIO15) instead of polling, once the power manager uses light sleep.
#pragma once

#include <cstdint>
#include <atomic>
#include "hal/KeyboardMap.h"

namespace bothy::hal {

class Keyboard {
public:
    bool begin();  // Wire must be running and the XL9555 must have released KEY_RST; starts the "kbd" task
    // Next key press as a shell/LVGL key code, or 0 when nothing is pending. Call often (from the UI loop).
    uint32_t poll();
    bool held(char c) const {return c>='a'&&c<='z'&&(held_.load(std::memory_order_relaxed)&(1u<<(c-'a')));}
    uint32_t pressSequence()const{return presses_.load();}
    bool present() const { return present_; }
    // Called from the reader task after it queued keys (the UI loop sleeps between passes, docs/03 plan step 3).
    void onKeys(void (*wake)()) { wake_ = wake; }

private:
    uint32_t readChip();  // decodes the chip's FIFO: the task's side (or the loop's, if the task did not start)
    static void taskMain(void* self);
    bool present_ = false;
    bool bus_ok_ = true;     // the last readChip() could talk to the chip
    void (*wake_)() = nullptr;
    void* queue_ = nullptr;  // QueueHandle_t; null = no task, poll() reads the chip itself
    keymap::Decoder decoder_;
    std::atomic<uint32_t> held_{0},presses_{0};
};

}  // namespace bothy::hal
