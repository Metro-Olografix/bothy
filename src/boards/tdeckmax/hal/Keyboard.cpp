#include "hal/Keyboard.h"

#include <Adafruit_TCA8418.h>
#include <Arduino.h>
#include <lvgl.h>

#include "Shell.h"
#include "config/BoardConfig.h"

namespace bothy::hal {
namespace {

constexpr int kRows = 4;   // LilyGO keypad.ino KEYPAD_ROWS
constexpr int kCols = 10;  // LilyGO keypad.ino KEYPAD_COLS

// Special keys (LilyGO keypad.ino uses its own KEY_* codes; these are Bothy's internal markers).
constexpr char kNone = 0, kDel = 1, kEnt = 2, kAlt = 3, kSym = 4, kUp = 5, kMic = 6, kSpk = 7;

// keypad.ino keymap_lower / keymap_upper / keymap_sym, same positions.
const char kLower[kRows][kCols] = {
    {'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p'},
    {'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', kDel},
    {kAlt, 'z', 'x', 'c', 'v', 'b', 'n', 'm', '$', kEnt},
    {kNone, kNone, kNone, kNone, kNone, kUp, kMic, ' ', kSym, kUp},
};
const char kUpper[kRows][kCols] = {
    {'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P'},
    {'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', kDel},
    {kAlt, 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '$', kEnt},
    {kNone, kNone, kNone, kNone, kNone, kUp, kMic, ' ', kSym, kUp},
};
const char kSymbols[kRows][kCols] = {
    {'#', '1', '2', '3', '(', ')', '_', '-', '+', '@'},
    {'*', '4', '5', '6', '/', ':', ';', '\'', '"', kDel},
    {kAlt, '7', '8', '9', '?', '!', ',', '.', kSpk, kEnt},
    {kNone, kNone, kNone, kNone, kNone, kUp, kMic, ' ', kSym, kUp},
};

Adafruit_TCA8418 tca;

}  // namespace

bool Keyboard::begin() {
    present_ = tca.begin(KB_I2C_ADDR, &Wire);
    if (!present_) return false;
    tca.matrix(kRows, kCols);
    tca.flush();
    return true;
}

uint32_t Keyboard::poll() {
    if (!present_) return 0;
    while (tca.available() > 0) {
        int k = tca.getEvent();
        const bool pressed = (k & 0x80) != 0;
        k = (k & 0x7F) - 1;
        if (k < 0) continue;
        const int row = k / kCols;
        const int col = (kCols - 1) - (k % kCols);  // keypad.ino:379
        if (row >= kRows || kLower[row][col] == kNone) continue;
        const char base = kLower[row][col];
        if (base == kUp) {  // held = symbol layer
            up_held_ = pressed;
            continue;
        }
        if (!pressed) continue;
        const char c = up_held_ ? kSymbols[row][col] : caps_ ? kUpper[row][col] : kLower[row][col];
        switch (c) {
            case kMic: return bothy::ui::shell::kKeyMic;  // voice note start / send (D21)
            case kNone: case kAlt: case kSpk: continue;  // TODO(M2): alt layer and speaker key
            case kSym: caps_ = !caps_; continue;
            case kDel: return LV_KEY_BACKSPACE;
            case kEnt: return LV_KEY_ENTER;
            default: return uint32_t(uint8_t(c));
        }
    }
    return 0;
}

}  // namespace bothy::hal
