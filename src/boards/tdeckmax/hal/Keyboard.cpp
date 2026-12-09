#include "hal/Keyboard.h"

#include <Adafruit_TCA8418.h>
#include <Arduino.h>
#include <Wire.h>

#include "hal/I2cBus.h"
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/queue.h>
#include <freertos/task.h>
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

// Events waiting in the chip's FIFO (KEY_LCK_EC bits 0-3), or -1 when the chip did not answer. Adafruit's
// available() cannot tell a failed read from a count (its buffer is uninitialised on failure).
int eventCount() {
    const bothy::hal::I2cGuard i2c;
    Wire.beginTransmission(KB_I2C_ADDR);
    Wire.write(uint8_t(0x03));  // TCA8418_REG_KEY_LCK_EC (Adafruit_TCA8418_registers.h)
    if (Wire.endTransmission(false) != 0) return -1;
    if (Wire.requestFrom(uint8_t(KB_I2C_ADDR), uint8_t(1)) != 1) return -1;
    return Wire.read() & 0x0F;
}

constexpr UBaseType_t kQueueLen = 64;  // like ui::InputQueue::kMaxPending
constexpr uint32_t kPollMs = 10;       // 5 presses fill the chip: 10 ms is far below any typing speed
constexpr uint32_t kTaskStack = 3072;
constexpr UBaseType_t kTaskPriority = 3;  // above the UI loop (1) and the e-paper task (2); runs for ~0.1 ms

}  // namespace

bool Keyboard::begin() {
    const bothy::hal::I2cGuard i2c;
    present_ = tca.begin(KB_I2C_ADDR, &Wire);
    if (!present_) return false;
    tca.matrix(kRows, kCols);
    tca.flush();
    // The queue is set before the task exists: it outranks the loop on this core and runs as soon as it is created.
    auto q = xQueueCreateWithCaps(kQueueLen, sizeof(uint32_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    queue_ = q;
    if (!q || xTaskCreatePinnedToCoreWithCaps(taskMain, "kbd", kTaskStack, this, kTaskPriority, nullptr, 1,
                                              MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        queue_ = nullptr;
        if (q) vQueueDeleteWithCaps(q);
        Serial.println("[kbd] no reader task: keys are read by the UI loop");
    }
    return true;
}

void Keyboard::taskMain(void* self) {
    auto* kb = static_cast<Keyboard*>(self);
    auto q = static_cast<QueueHandle_t>(kb->queue_);
    // I2C read failures come in bursts (seen 2026-12-09: ~2 s every ~100 s, 26 failed reads each). One line per burst
    // instead of one per read, and a slower poll while the chip is not answering.
    uint32_t failSince = 0, failReads = 0;
    for (;;) {
        kb->bus_ok_ = true;
        while (const uint32_t k = kb->readChip())
            if (xQueueSend(q, &k, 0) != pdTRUE) break;  // 64 keys behind: drop, like InputQueue does
        if (!kb->bus_ok_) {
            if (!failReads++) failSince = millis();
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }
        if (failReads) {
            Serial.printf("[kbd] TCA8418 (0x%02X) did not answer for %lu ms (%lu reads failed); answering again\n",
                          KB_I2C_ADDR, (unsigned long)(millis() - failSince), (unsigned long)failReads);
            failReads = 0;
        }
        vTaskDelay(pdMS_TO_TICKS(kPollMs));
    }
}

uint32_t Keyboard::poll() {
    if (!present_) return 0;
    if (!queue_) return readChip();
    uint32_t k = 0;
    return xQueueReceive(static_cast<QueueHandle_t>(queue_), &k, 0) == pdTRUE ? k : 0;
}

uint32_t Keyboard::readChip() {
    const bothy::hal::I2cGuard i2c;
    for (;;) {
        const int n = eventCount();
        if (n < 0) bus_ok_ = false;
        if (n <= 0) break;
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
