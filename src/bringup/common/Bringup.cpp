#include "Bringup.h"

namespace bothy::bringup {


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

void pwmBegin(uint8_t pin) {
    ledcAttach(pin, 5000, 8);
    ledcWrite(pin, 0);
}
void pwmSet(uint8_t pin, uint8_t duty) { ledcWrite(pin, duty); }

}  // namespace bothy::bringup
