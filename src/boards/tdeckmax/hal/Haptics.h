// DRV2605 haptic driver (I2C 0x5A), power through XL9555 P05 (MOTOR_EN).
//
// Init after Adafruit_DRV2605::init() (BSD, references/T-Deck-MAX/lib/Adafruit_DRV2605/Adafruit_DRV2605.cpp; register
// map in its .h:33-80): out of standby, no RTP, no overdrive/sustain/brake offsets, AUDIOMAX 0x64, ERM open loop. Then
// as LilyGO's factory firmware (examples/factory/factory.ino:1241-1255): library 1 (ERM), internal trigger, one effect,
// GO. Effect numbers from the DRV2605 datasheet's effect table (references/_txt/drv2605.txt:3193-3220). The device
// returns to standby (MODE bit 6) after each effect.
#pragma once

#include <cstdint>

namespace bothy::hal {

class Xl9555;

class Haptics {
public:
    enum Effect : uint8_t {
        StrongClick = 1,  // "Strong Click - 100%"
        DoubleClick = 10, // "Double Click - 100%"
        TripleClick = 12, // "Triple Click - 100%"
        StrongBuzz = 14,  // "Strong Buzz - 100%"
    };
    bool begin(Xl9555& io);
    bool play(uint8_t effect);  // starts the effect and returns at once
    bool pulse(bool on);
    void stop();
    bool busy();                // GO still set: the effect is running
    uint8_t deviceId() const { return id_; }  // STATUS[7:5]: 3 = DRV2605, 7 = DRV2605L
    bool ready() const { return ready_; }

private:
    bool ready_ = false;
    uint8_t id_ = 0;
};

}  // namespace bothy::hal
