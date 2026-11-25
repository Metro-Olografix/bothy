#include "Bringup.h"

namespace bothy::bringup {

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

void banner(const char* name) {
    Serial.begin(115200);
    delay(1500);  // USB CDC host
    Serial.printf("\n[test] %s: start (bothyOS bring-up, expected output in docs/09)\n", name);
}

void prepareSharedSpiBus() {
    pinMode(LORA_CS, OUTPUT);
    digitalWrite(LORA_CS, HIGH);
    pinMode(LORA_RST, OUTPUT);
    digitalWrite(LORA_RST, HIGH);
    pinMode(SD_CS, OUTPUT);
    digitalWrite(SD_CS, HIGH);
    pinMode(EPD_CS, OUTPUT);
    digitalWrite(EPD_CS, HIGH);
}

void beginI2c() { Wire.begin(I2C_SDA, I2C_SCL, I2C_FREQUENCY); }

const char* i2cName(uint8_t a) {
    switch (a) {
        case ES8311_I2C_ADDR: return "ES8311 audio codec";
        case TOUCH_I2C_ADDR_1: return "touch CST328/CST3530";
        case XL9555_ADDR: return "XL9555 IO expander";
        case IMU_I2C_ADDR: return "BHI260AP IMU (needs XL9555 P03 1.8 V)";
        case KB_I2C_ADDR: return "TCA8418 keyboard";
        case FUEL_GAUGE_ADDR: return "BQ27220 fuel gauge";
        case HAPTIC_I2C_ADDR: return "DRV2605 haptics (needs XL9555 P05)";
        case CHARGER_ADDR_SY6970: return "SY6970 charger";
        case CHARGER_ADDR_BQ25896: return "BQ25896 charger (older boards)";
        default: return nullptr;
    }
}

int i2cScan(const char* label) {
    int found = 0;
    Serial.printf("[i2c] scan (%s)\n", label);
    for (uint8_t a = 0x08; a < 0x78; ++a) {
        Wire.beginTransmission(a);
        if (Wire.endTransmission() == 0) {
            const char* n = i2cName(a);
            Serial.printf("[i2c]   0x%02X %s\n", a, n ? n : "(unexpected)");
            ++found;
        }
    }
    Serial.printf("[i2c] %d device(s)\n", found);
    return found;
}

bool Xl9555::write16(uint8_t reg, uint16_t v) {
    Wire.beginTransmission(XL9555_ADDR);
    Wire.write(reg);
    Wire.write(uint8_t(v & 0xFF));  // port 0 (P00..P07)
    Wire.write(uint8_t(v >> 8));    // port 1: "the next data byte will be sent to the other register in the pair"
                                    // (datasheet references/_txt/XL9535_C561273.txt lines 1140-1145)
    return Wire.endTransmission() == 0;
}

bool Xl9555::read16(uint8_t reg, uint16_t& v) {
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
    Wire.beginTransmission(XL9555_ADDR);
    return Wire.endTransmission() == 0;
}
bool Xl9555::readInputs(uint16_t& v) { return read16(kRegInput0, v); }
bool Xl9555::readOutputs(uint16_t& v) { return read16(kRegOutput0, v); }
bool Xl9555::readConfig(uint16_t& v) { return read16(kRegConfig0, v); }

bool Xl9555::apply(uint16_t outputs, uint16_t config) {
    if (!write16(kRegOutput0, outputs)) return false;
    out_ = outputs;
    return write16(kRegConfig0, config);
}

bool Xl9555::set(uint8_t pin, bool high) {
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

void pwmBegin(uint8_t pin) {
    ledcAttach(pin, 5000, 8);
    ledcWrite(pin, 0);
}
void pwmSet(uint8_t pin, uint8_t duty) { ledcWrite(pin, duty); }

}  // namespace bothy::bringup
