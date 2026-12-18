#include "hal/Haptics.h"

#include <Arduino.h>
#include <Wire.h>

#include "hal/I2cBus.h"

#include "config/BoardConfig.h"
#include "hal/Xl9555.h"

namespace bothy::hal {
namespace {

// Adafruit_DRV2605.h register addresses.
constexpr uint8_t kStatus = 0x00, kMode = 0x01, kRtpIn = 0x02, kLibrary = 0x03, kWaveSeq1 = 0x04, kWaveSeq2 = 0x05,
                  kGo = 0x0C, kOverdrive = 0x0D, kSustainPos = 0x0E, kSustainNeg = 0x0F, kBreak = 0x10,
                  kAudioMax = 0x13, kFeedback = 0x1A, kControl3 = 0x1D;
constexpr uint8_t kStandby = 0x40;  // MODE bit 6 (drv2605.txt register 0x01)

bool w(uint8_t reg, uint8_t v) {
    const bothy::hal::I2cGuard i2c;
    Wire.beginTransmission(HAPTIC_I2C_ADDR);
    Wire.write(reg);
    Wire.write(v);
    return Wire.endTransmission() == 0;
}

bool r(uint8_t reg, uint8_t& v) {
    const bothy::hal::I2cGuard i2c;
    Wire.beginTransmission(HAPTIC_I2C_ADDR);
    Wire.write(reg);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom(uint8_t(HAPTIC_I2C_ADDR), uint8_t(1)) != 1) return false;
    v = Wire.read();
    return true;
}

}  // namespace

bool Haptics::begin(Xl9555& io) {
    io.set(XL9555_MOTOR_EN, true);  // factory.ino:1241
    delay(2);
    uint8_t st = 0, fb = 0, c3 = 0;
    bool ok = r(kStatus, st);
    id_ = st >> 5;
    ok = ok && w(kMode, 0x00) && w(kRtpIn, 0x00) && w(kWaveSeq1, StrongClick) && w(kWaveSeq2, 0) &&
         w(kOverdrive, 0) && w(kSustainPos, 0) && w(kSustainNeg, 0) && w(kBreak, 0) && w(kAudioMax, 0x64);
    ok = ok && r(kFeedback, fb) && w(kFeedback, fb & 0x7F);    // N_ERM_LRA = 0: ERM
    ok = ok && r(kControl3, c3) && w(kControl3, c3 | 0x20);    // ERM_OPEN_LOOP
    ok = ok && w(kLibrary, 1) && w(kMode, kStandby);           // library 1 (ERM, factory.ino:1251)
    ready_ = ok;
    Serial.printf("[haptic] DRV2605 %s (device id %u)\n", ok ? "ready" : "NOT ready", unsigned(id_));
    return ok;
}

bool Haptics::play(uint8_t effect) {
    if (!ready_) return false;
    return w(kMode, 0x00) && w(kWaveSeq1, effect) && w(kWaveSeq2, 0) && w(kGo, 1);
}

// TI DRV2605L SLOS854D sec. 8.5.8.2.1: mode 5, RTP_INPUT 0x02.
// Moderate positive amplitude; zero and standby on every stop.
bool Haptics::pulse(bool on){
    if(!ready_)return false;
    if(!on){stop();return true;}
    return w(kGo,0)&&w(kRtpIn,0)&&w(kMode,5)&&w(kRtpIn,48);
}
void Haptics::stop(){if(ready_){w(kRtpIn,0);w(kGo,0);w(kMode,kStandby);}}
bool Haptics::busy() {
    uint8_t go = 0;
    if (!ready_ || !r(kGo, go)) return false;
    if (!(go & 1)) w(kMode, kStandby);  // effect over: back to standby
    return go & 1;
}

}  // namespace bothy::hal
