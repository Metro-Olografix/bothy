// Keyboard — TCA8418 QWERTY matrix on the T-Deck Max (I2C 0x34, INT GPIO15, reset XL9555 P11; docs/04).
//
// Matrix 4 x 10, event decoding and the three layers mirror LilyGO examples/keypad/keypad.ino (lines 9-10, 43-62,
// 97-109, 372-380). Layer use (first mapping, to be tuned on the device in M2): the up-arrow key held = symbols,
// a tap on "sym" toggles capitals. Keys come out as the codes the shell and LVGL take: ASCII, LV_KEY_ENTER,
// LV_KEY_BACKSPACE, and shell::kKeyMic for the microphone key.
#pragma once

#include <cstdint>

namespace bothy::hal {

class Keyboard {
public:
    bool begin();  // Wire must be running and the XL9555 must have released KEY_RST
    // Next key press as a shell/LVGL key code, or 0 when nothing is pending. Call often (from the UI loop).
    uint32_t poll();
    bool present() const { return present_; }

private:
    bool present_ = false;
    bool up_held_ = false;
    bool caps_ = false;
};

}  // namespace bothy::hal
