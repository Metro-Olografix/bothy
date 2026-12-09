// XL9555 IO expander on the T-Deck Max (I2C 0x20). It gates the modem rail, LoRa, GPS, IMU, haptics, the speaker
// amplifier, touch/keyboard resets and the audio route (docs/01). Initialise it before any of those (AGENTS.md).
//
// Raw registers per the datasheet (references/_txt/XL9535_C561273.txt §9.2): 0x00/0x01 input, 0x02/0x03 output,
// 0x04/0x05 polarity, 0x06/0x07 configuration (1 = input). Pin numbers 0..15 = P00..P07, P10..P17 (BoardConfig.h).
// Uses the Arduino Wire bus on SDA 13 / SCL 14, which the caller has started.
#pragma once

#include <cstdint>
#include <mutex>

namespace bothy::hal {

class Xl9555 {
public:
    bool present();
    bool readInputs(uint16_t& v);
    bool readOutputs(uint16_t& v);
    bool readConfig(uint16_t& v);
    // Writes the output registers FIRST and the configuration second, so a pin never drives the reset-default
    // output level (1) before its intended level is in place.
    bool apply(uint16_t outputs, uint16_t config);
    bool set(uint8_t pin, bool high);  // changes one output, keeps the others; safe from several tasks
    uint16_t outputs() const { return out_; }

private:
    bool write16(uint8_t reg, uint16_t v);
    bool read16(uint8_t reg, uint16_t& v);
    uint16_t out_ = 0xFFFF;  // datasheet reset value of the output registers
    std::mutex mtx_;         // read-modify-write of out_: the modem task and the voice worker both switch pins
};

// Safe defaults of docs/09 step 3 (Meck's documented default): TOUCH_RST=1, AMP=0, MOTOR_EN=0, LORA_SEL=1
// (internal antenna), 1V8=1, GPS=1, LORA=1, modem rail 6609_EN=0; KEY_RST=1 (released), PWRKEY_EN=0, AUDIO_SEL=0.
// P13..P17 stay inputs. Logs the input levels read BEFORE any write (evidence for docs/09 Q23) with the [io] tag.
bool expanderSafeDefaults(Xl9555& io);

}  // namespace bothy::hal
