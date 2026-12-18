#include "hal/Xl9555.h"

#include <Arduino.h>
#include <Wire.h>

#include "hal/I2cBus.h"

#include "config/BoardConfig.h"

namespace bothy::hal {

namespace {
constexpr uint8_t kRegInput0 = 0x00;
constexpr uint8_t kRegOutput0 = 0x02;
constexpr uint8_t kRegConfig0 = 0x06;

// Outputs per docs/09 step 3 (BoardConfig.h XL9555_* pin numbers).
constexpr uint16_t pinBit(uint8_t pin) { return uint16_t(1u << pin); }
constexpr uint16_t kSafeOutputs = pinBit(XL9555_LORA_EN) | pinBit(XL9555_GPS_EN) | pinBit(XL9555_IMU_1V8_EN) |
                                  pinBit(XL9555_LORA_SEL) | pinBit(XL9555_TOUCH_RST) | pinBit(XL9555_KB_RST);
// P00..P07 and P10..P12 are outputs (0); P13..P17 are not connected and stay inputs (1).
constexpr uint16_t kUsedPins = 0x07FF;
constexpr uint16_t kSafeConfig = uint16_t(~kUsedPins);
}  // namespace

bool Xl9555::write16(uint8_t reg, uint16_t v) {
    const bothy::hal::I2cGuard i2c;
    Wire.beginTransmission(XL9555_ADDR);
    Wire.write(reg);
    Wire.write(uint8_t(v & 0xFF));  // port 0 (P00..P07)
    Wire.write(uint8_t(v >> 8));    // port 1: "the next data byte will be sent to the other register in the pair"
                                    // (datasheet references/_txt/XL9535_C561273.txt lines 1140-1145)
    return Wire.endTransmission() == 0;
}

bool Xl9555::read16(uint8_t reg, uint16_t& v) {
    const bothy::hal::I2cGuard i2c;
    Wire.beginTransmission(XL9555_ADDR);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom(uint8_t(XL9555_ADDR), uint8_t(2)) != 2) return false;
    const uint8_t lo = Wire.read();
    const uint8_t hi = Wire.read();
    v = uint16_t(lo | (hi << 8));
    return true;
}

bool Xl9555::present() {
    const bothy::hal::I2cGuard i2c;
    Wire.beginTransmission(XL9555_ADDR);
    return Wire.endTransmission() == 0;
}
bool Xl9555::readInputs(uint16_t& v) { return read16(kRegInput0, v); }
bool Xl9555::readOutputs(uint16_t& v) { return read16(kRegOutput0, v); }
bool Xl9555::readConfig(uint16_t& v) { return read16(kRegConfig0, v); }

bool Xl9555::apply(uint16_t outputs, uint16_t config) {
    std::lock_guard<std::mutex> g(mtx_);
    if (!write16(kRegOutput0, outputs)) return false;
    out_ = outputs;
    return write16(kRegConfig0, config);
}

bool Xl9555::set(uint8_t pin, bool high) {
    std::lock_guard<std::mutex> g(mtx_);
    const uint16_t v = high ? uint16_t(out_ | pinBit(pin)) : uint16_t(out_ & ~pinBit(pin));
    if (!write16(kRegOutput0, v)) return false;
    out_ = v;
    return true;
}

bool expanderSafeDefaults(Xl9555& io) {
    if (!io.present()) {
        Serial.println("[io] XL9555 not found at 0x20");
        return false;
    }
    uint16_t in = 0, cfg = 0;
    if (io.readInputs(in) && io.readConfig(cfg))
        Serial.printf("[io] before init: inputs P0=0x%02X P1=0x%02X, config P0=0x%02X P1=0x%02X (Q23 evidence)\n",
                      in & 0xFF, in >> 8, cfg & 0xFF, cfg >> 8);
    if (!io.apply(kSafeOutputs, kSafeConfig)) {
        Serial.println("[io] XL9555 write failed");
        return false;
    }
    uint16_t out = 0;
    io.readOutputs(out);
    io.readConfig(cfg);
    io.readInputs(in);
    Serial.printf("[io] safe defaults: outputs P0=0x%02X P1=0x%02X config P0=0x%02X P1=0x%02X inputs P0=0x%02X "
                  "P1=0x%02X (expect outputs 0x9E 0x02 / config 0x00 0xF8)\n",
                  out & 0xFF, (out >> 8) & 0x07, cfg & 0xFF, cfg >> 8, in & 0xFF, in >> 8);
    return (out & kUsedPins) == kSafeOutputs && cfg == kSafeConfig;
}

}  // namespace bothy::hal
