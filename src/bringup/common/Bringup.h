// Shared helpers for the bring-up test envs (roadmap A5, docs/09-bringup-and-test-plan.md "Bring-up order").
//
// Each test_* env is one small program. Values come from config/BoardConfig.h (which cites TDeckMaxBoard.h and the
// schematic); nothing here is typed from memory. Expected serial output per env: docs/09, "Bring-up envs".
#pragma once

#include <Arduino.h>
#include <Wire.h>

#include "config/BoardConfig.h"

namespace bothy::bringup {

// Serial over USB CDC + a banner. Waits a moment so the host can open the port.
void banner(const char* name);

// Deselect every device on the shared SPI bus before any SPI traffic (mirrors LilyGO examples/keypad
// prepareSharedSpiBus(): LoRa CS/RST, SD CS, e-paper CS all HIGH).
void prepareSharedSpiBus();

// I2C on SDA 13 / SCL 14.
void beginI2c();

// Scan 0x08..0x77 and print every device found, with the name expected at that address.
// Returns the number of devices found.
int i2cScan(const char* label);

// Name of the T-Deck Max device expected at an I2C address, or nullptr.
const char* i2cName(uint8_t addr);

// XL9555 driver on raw registers (datasheet references/_txt/XL9535_C561273.txt §9.2: 0x00/0x01 input,
// 0x02/0x03 output, 0x04/0x05 polarity, 0x06/0x07 configuration, 1 = input). Pin numbers 0..15 = P00..P07, P10..P17.
class Xl9555 {
public:
    bool present();
    bool readInputs(uint16_t& v);
    bool readOutputs(uint16_t& v);
    bool readConfig(uint16_t& v);
    // Writes the output registers FIRST and the configuration second, so a pin never drives the reset-default
    // output level (1) before its intended level is in place.
    bool apply(uint16_t outputs, uint16_t config);
    bool set(uint8_t pin, bool high);  // changes one output, keeps the others

private:
    bool write16(uint8_t reg, uint16_t v);
    bool read16(uint8_t reg, uint16_t& v);
    uint16_t out_ = 0xFFFF;  // datasheet reset value of the output registers
};

// Safe defaults of docs/09 step 3 (Meck's documented default): TOUCH_RST=1, AMP=0, MOTOR_EN=0, LORA_SEL=1
// (internal antenna), 1V8=1, GPS=1, LORA=1, modem rail 6609_EN=0; KEY_RST=1 (released), PWRKEY_EN=0, AUDIO_SEL=0.
// P13..P17 stay inputs. Prints the input levels read BEFORE any write (evidence for docs/09 Q23).
bool expanderSafeDefaults(Xl9555& io);

// PWM helper for the front light (GPIO41) and the keyboard backlight (GPIO42), Arduino-ESP32 3.x LEDC API.
void pwmBegin(uint8_t pin);
void pwmSet(uint8_t pin, uint8_t duty);

}  // namespace bothy::bringup
