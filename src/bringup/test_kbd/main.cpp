// test_kbd (docs/09 bring-up step 4): TCA8418 keyboard events and the keyboard backlight (GPIO42).
// Matrix 4 x 10 and the key decoding mirror LilyGO examples/keypad/keypad.ino (lines 9-10, 372-380).
#include <Adafruit_TCA8418.h>
#include <Arduino.h>

#include "common/Bringup.h"

using namespace bothy::bringup;

namespace {
constexpr int kRows = 4;   // LilyGO keypad.ino KEYPAD_ROWS
constexpr int kCols = 10;  // LilyGO keypad.ino KEYPAD_COLS
// Lower-case layer of LilyGO keypad.ino keymap_lower; 0 = special key (alt, sym, del, enter, mic, shift...).
const char kLower[kRows][kCols] = {
    {'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p'},
    {'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', 0},
    {0, 'z', 'x', 'c', 'v', 'b', 'n', 'm', '$', 0},
    {0, 0, 0, 0, 0, 0, 0, ' ', 0, 0},
};
Adafruit_TCA8418 keypad;
Xl9555 io;
volatile uint32_t int_edges = 0;
void IRAM_ATTR onInt() { ++int_edges; }
}  // namespace

void setup() {
    banner("test_kbd");
    beginI2c();
    expanderSafeDefaults(io);  // KEY_RST released (P11 HIGH)
    if (!keypad.begin(KB_I2C_ADDR, &Wire)) {
        Serial.println("[kbd] TCA8418 not found at 0x34");
        return;
    }
    keypad.matrix(kRows, kCols);
    keypad.flush();
    keypad.enableInterrupts();
    pinMode(KB_INT, INPUT_PULLUP);
    attachInterrupt(KB_INT, onInt, FALLING);
    pwmBegin(KB_BACKLIGHT_PWM);
    Serial.println("[kbd] ready: press keys; backlight ramps 0 -> 255 -> 0 once");
    for (int d = 0; d <= 255; d += 5) { pwmSet(KB_BACKLIGHT_PWM, uint8_t(d)); delay(10); }
    for (int d = 255; d >= 0; d -= 5) { pwmSet(KB_BACKLIGHT_PWM, uint8_t(d)); delay(10); }
}

void loop() {
    while (keypad.available() > 0) {
        int k = keypad.getEvent();
        const bool pressed = (k & 0x80) != 0;
        k = (k & 0x7F) - 1;
        if (k < 0) continue;
        const int row = k / kCols;
        const int col = (kCols - 1) - (k % kCols);  // LilyGO keypad.ino:379
        const char c = (row < kRows) ? kLower[row][col] : 0;
        Serial.printf("[kbd] %s row %d col %d key '%c' (INT edges so far %lu)\n", pressed ? "down" : "up  ", row, col,
                      c ? c : '?', (unsigned long)int_edges);
    }
    delay(5);
}
