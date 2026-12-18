#include "hal/Keyboard.h"
#include "hal/KeyboardMap.h"

#include <Adafruit_TCA8418.h>
#include <Arduino.h>
#include <Wire.h>

#include "hal/I2cBus.h"
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/queue.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <lvgl.h>

#include "Shell.h"
#include "app/PowerManager.h"
#include "config/BoardConfig.h"

namespace bothy::hal {
namespace {

using namespace keymap;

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

int readKeyEvent(){
    const bothy::hal::I2cGuard i2c;
    Wire.beginTransmission(KB_I2C_ADDR);
    Wire.write(uint8_t(TCA8418_REG_KEY_EVENT_A));
    if(Wire.endTransmission(false)!=0||Wire.requestFrom(uint8_t(KB_I2C_ADDR),uint8_t(1))!=1)return -1;
    return Wire.read();
}

constexpr UBaseType_t kQueueLen = 64;  // like ui::InputQueue::kMaxPending
constexpr uint32_t kPollMs = 10;       // 5 presses fill the chip: 10 ms is far below any typing speed
// docs/03 plan steps 3-4: the task sleeps until the chip's INT (GPIO15, TDeckMaxBoard.h:62 BOARD_KEYBOARD_INT) is
// low instead of reading the FIFO every 10 ms; the same level wakes the ESP32 from light sleep. LilyGO's
// keypad.ino only polls, so the line is not proven on this board: the task still looks every kSafetyMs (every
// kProvenMs once a key has arrived through INT), and the first time it finds events with INT high it goes back to
// polling for good (one log line).
constexpr uint32_t kSafetyMs = 250, kProvenMs = 2000;
constexpr int kStuckPasses = 20;  // INT still low after this many drained passes: treat the line as unusable

SemaphoreHandle_t kbdWake = nullptr;
void IRAM_ATTR onKbdInt() {
    bothy::fw::pm::maskFromIsr(KB_INT);  // level interrupt: armed again by the task once INT is high
    BaseType_t higher = pdFALSE;
    if (kbdWake) xSemaphoreGiveFromISR(kbdWake, &higher);
    if (higher == pdTRUE) portYIELD_FROM_ISR();
}
constexpr uint32_t kTaskStack = 3072;
constexpr UBaseType_t kTaskPriority = 3;  // above the UI loop (1) and the e-paper task (2); runs for ~0.1 ms

}  // namespace

bool Keyboard::begin() {
    const bothy::hal::I2cGuard i2c;
    present_ = tca.begin(KB_I2C_ADDR, &Wire);
    if (!present_) return false;
    tca.matrix(kRows, kCols);
    // Adafruit flush() loops until getEvent()==0 and its failed I2C read
    // returns an uninitialized byte. On warm reset a wedged bus must not
    // keep the boot in that loop. The hardware FIFO has ten entries.
    for(unsigned i=0;i<16;++i){const int n=eventCount();if(n<=0)break;if(readKeyEvent()<0)break;}
    tca.writeRegister(TCA8418_REG_INT_STAT,0x1F);
    // Key events drive INT (CFG bit KE_IEN, Adafruit_TCA8418_registers.h). INT_CFG stays 0: INT stays low while
    // events are pending, so the task checks the level after each pass instead of counting edges.
    tca.writeRegister(TCA8418_REG_CFG, tca.readRegister(TCA8418_REG_CFG) | TCA8418_REG_CFG_KE_IEN);
    pinMode(KB_INT, INPUT_PULLUP);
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
    bool useInt = false, proven = false, byInt = false;
    int lowPasses = 0;
    kbdWake = xSemaphoreCreateBinary();
    if (kbdWake) {
        bothy::fw::pm::wakeAttach(KB_INT, false, onKbdInt);
        useInt = true;
    }
    for (;;) {
        kb->bus_ok_ = true;
        bool any = false;
        while (const uint32_t k = kb->readChip()) {
            any = true;
            if (xQueueSend(q, &k, 0) != pdTRUE) break;  // 64 keys behind: drop, like InputQueue does
        }
        if (any && kb->wake_) kb->wake_();
        if (any && byInt && !proven) {
            proven = true;
            Serial.println("[kbd] keys arrive through INT");
        }
        byInt = false;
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
        if (!useInt) {
            vTaskDelay(pdMS_TO_TICKS(kPollMs));
            continue;
        }
        {
            // The FIFO is empty: release INT (INT_STAT, every status bit; Adafruit's flush() writes the same register).
            const bothy::hal::I2cGuard i2c;
            tca.writeRegister(TCA8418_REG_INT_STAT, 0x1F);
        }
        if (digitalRead(KB_INT) == LOW) {  // a key arrived meanwhile, or the line does not follow the chip
            if (++lowPasses >= kStuckPasses) {
                useInt = false;
                bothy::fw::pm::wakeDetach(KB_INT);
                Serial.println("[kbd] INT stays low with an empty FIFO: polling every 10 ms instead");
            }
            vTaskDelay(pdMS_TO_TICKS(kPollMs));
            continue;
        }
        lowPasses = 0;
        bothy::fw::pm::rearm(KB_INT);  // if a key arrived since the read above, the handler runs at once
        if (xSemaphoreTake(kbdWake, pdMS_TO_TICKS(proven ? kProvenMs : kSafetyMs)) == pdTRUE) {
            byInt = true;
            continue;
        }
        if (digitalRead(KB_INT) == HIGH && eventCount() > 0) {
            useInt = false;
            bothy::fw::pm::wakeDetach(KB_INT);
            Serial.println("[kbd] key events without INT: polling every 10 ms instead");
        }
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
    for (unsigned attempt=0;attempt<16;++attempt) {
        const int n = eventCount();
        if (n < 0) bus_ok_ = false;
        if (n <= 0) break;
        const int event=readKeyEvent();if(event<0){bus_ok_=false;break;}const auto raw=uint8_t(event);
        if(raw&0x80){++presses_;if(wake_)wake_();}
        const char c=decoder_.feed(raw);
        held_.store(decoder_.heldMask(),std::memory_order_relaxed);
        switch(c) {
            case kMic: return bothy::ui::shell::kKeyMic;
            case kNone: continue;
            case kDel: return LV_KEY_BACKSPACE;
            case kEnt: return LV_KEY_ENTER;
            default: return uint32_t(uint8_t(c));
        }
    }
    return 0;
}

}  // namespace bothy::hal
