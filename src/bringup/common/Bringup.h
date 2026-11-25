// Shared helpers for the bring-up test envs (roadmap A5, docs/09-bringup-and-test-plan.md "Bring-up order").
//
// Each test_* env is one small program. Values come from config/BoardConfig.h (which cites TDeckMaxBoard.h and the
// schematic); nothing here is typed from memory. Expected serial output per env: docs/09, "Bring-up envs".
#pragma once

#include <Arduino.h>
#include <Wire.h>

#include "config/BoardConfig.h"
#include "hal/Xl9555.h"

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

// The XL9555 driver is the firmware's own (src/boards/tdeckmax/hal/Xl9555.*), so bring-up tests exercise the same code.
using bothy::hal::Xl9555;
using bothy::hal::expanderSafeDefaults;

// PWM helper for the front light (GPIO41) and the keyboard backlight (GPIO42), Arduino-ESP32 3.x LEDC API.
void pwmBegin(uint8_t pin);
void pwmSet(uint8_t pin, uint8_t duty);

}  // namespace bothy::bringup
