// Host stand-in for the few Arduino calls of src/core/transport (test_lora_interface.cpp, test_tcp_interface.cpp)
// and of the SX1262 driver (test_sx1262.cpp, which defines the pins).
// Time only moves when a test moves it, or in delay(); log lines are dropped.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace fake {
inline uint32_t now = 1000;
}
inline unsigned long millis() { return fake::now; }
inline long random(long max) { return max > 1 ? 0x57 % max : 0; }

#define IRAM_ATTR
#define HIGH 1
#define LOW 0
#define INPUT 1
#define OUTPUT 3
#define ONHIGH_WE 0x0D
#define digitalPinToInterrupt(p) (p)
void pinMode(uint8_t pin, uint8_t mode);
void digitalWrite(uint8_t pin, uint8_t level);
int digitalRead(uint8_t pin);
void attachInterrupt(uint8_t pin, void (*handler)(), int mode);
void detachInterrupt(uint8_t pin);
inline void delay(uint32_t ms) { fake::now += ms; }
inline void delayMicroseconds(uint32_t) {}
inline void yield() {}

struct FakeSerial {
    __attribute__((format(printf, 2, 3))) void printf(const char*, ...) {}
    void println(const char* = "") {}
    void print(const char*) {}
};
inline FakeSerial Serial;
