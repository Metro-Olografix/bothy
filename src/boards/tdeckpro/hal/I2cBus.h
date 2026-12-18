// One owner per I2C transaction across tasks (2026-12-09).
//
// Arduino 3.3's Wire locks the bus only inside endTransmission()/requestFrom(): requestFrom() releases the lock
// before it returns its byte count, and Wire.read() reads a buffer that the next transaction of any task
// overwrites (libraries/Wire/src/Wire.cpp, requestFrom: "xSemaphoreGive(lock); return rxLength;"). With the
// keyboard read in its own task (D33) the fuel gauge got 0 or 1 byte instead of 2 at boot. Every Wire user holds
// this guard for its whole transaction, reads included. Recursive: a guarded helper may call another.
#pragma once

#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace bothy::hal {

inline SemaphoreHandle_t i2cMutex() {
    static SemaphoreHandle_t mutex = xSemaphoreCreateRecursiveMutex();
    return mutex;
}

class I2cGuard {
public:
    I2cGuard() { xSemaphoreTakeRecursive(i2cMutex(), portMAX_DELAY); }
    ~I2cGuard() { xSemaphoreGiveRecursive(i2cMutex()); }
    I2cGuard(const I2cGuard&) = delete;
    I2cGuard& operator=(const I2cGuard&) = delete;
};

}  // namespace bothy::hal
