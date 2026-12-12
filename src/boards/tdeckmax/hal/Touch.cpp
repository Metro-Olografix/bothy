#include "hal/Touch.h"

#include <Arduino.h>
#include <Wire.h>

#include "hal/I2cBus.h"

#include "config/BoardConfig.h"
#include "hal/Xl9555.h"

namespace bothy::hal {
namespace {

// hyn_i2c.c hyn_wr_reg: big-endian register address, STOP, then an optional separate read.
bool wr(uint32_t reg, uint8_t* out = nullptr, size_t n = 0) {
    const bothy::hal::I2cGuard i2c;
    Wire.beginTransmission(TOUCH_I2C_ADDR_1);
    for (int i = 3; i >= 0; --i) Wire.write(uint8_t(reg >> (8 * i)));
    if (Wire.endTransmission(true) != 0) return false;
    if (!n) return true;
    if (Wire.requestFrom(uint8_t(TOUCH_I2C_ADDR_1), uint8_t(n)) != n) return false;
    for (size_t i = 0; i < n; ++i) out[i] = Wire.read();
    return true;
}

uint16_t sum16(const uint8_t* b, size_t n) {  // hyn_ts_ext.c hyn_sum16(0x55, ...)
    uint16_t s = 0x55;
    while (n--) s = uint16_t(s + *b++);
    return s;
}

bool normalMode() {  // hyn_cst66xx.c cst66xx_set_workmode(NOMAL_MODE)
    bool ok = wr(0xD0000400);
    delay(1);
    ok = wr(0xD0000400) && ok;
    ok = wr(0xD0000000) && ok;
    ok = wr(0xD0000C00) && ok;
    ok = wr(0xD0000100) && ok;
    return ok;
}

}  // namespace

bool Touch::begin(Xl9555& io) {
    // Reset pulse as LilyGO examples/touch_hyn_core and test_touch: P07 LOW 20 ms, HIGH, wait 60 ms.
    io.set(XL9555_TOUCH_RST, false);
    delay(20);
    io.set(XL9555_TOUCH_RST, true);
    delay(60);
    uint8_t b[50] = {};
    for (int retry = 0; retry < 4 && !ready_; ++retry) {
        normalMode();
        ready_ = wr(0xD0030000, b, sizeof b) && b[2] == 0xCA && b[3] == 0xCA;  // cst66xx_updata_tpinfo
        if (!ready_) delay(10);
    }
    if (ready_) ready_ = normalMode();
    pinMode(TOUCH_INT, INPUT_PULLUP);
    Serial.printf("[touch] CST66xx %s (keys %u, %ux%u)\n", ready_ ? "ready" : "NOT ready", b[27],
                  unsigned(b[29] << 8 | b[28]), unsigned(b[31] << 8 | b[30]));
    return ready_;
}

bool Touch::lowPowerScan(bool on) {
    if (!ready_) return false;
    return wr(on ? 0xD00004AB : 0xD0000400);
}

bool Touch::poll(TouchReport& out) {
    if (!ready_ || digitalRead(TOUCH_INT) != LOW) return false;
    const bothy::hal::I2cGuard i2c;
    uint8_t b[9 + 5 * 4] = {};
    if (!wr(0xD0070000, b, 9)) return false;
    const uint8_t fingers = b[3] & 0x0F, keys = b[3] >> 4;
    bool ok = fingers + keys <= 5;
    if (ok && fingers + keys > 1) {
        const size_t more = size_t(fingers + keys - 1) * 5;
        ok = Wire.requestFrom(uint8_t(TOUCH_I2C_ADDR_1), uint8_t(more)) == more;
        for (size_t i = 0; ok && i < more; ++i) b[9 + i] = Wire.read();
    }
    if (ok) ok = sum16(&b[4], size_t(fingers + keys) * 5) == uint16_t(b[0] | b[1] << 8);
    wr(0xD00002AB);  // acknowledge, also after a bad report (hyn_cst66xx.c)
    if (!ok || b[2] != 0xFF) return false;
    out = TouchReport{};
    if (fingers + keys == 0) return true;  // nothing pressed: a release
    if (keys) {
        out.key = true;
        out.key_id = b[8] & 0x0F;
        out.key_down = (b[8] >> 4) != 0;
        return true;
    }
    out.down = (b[8] >> 4) != 0;  // event of the first finger
    out.x = uint16_t(b[4] | (b[7] & 0x0F) << 8);
    out.y = uint16_t(b[5] | (b[7] & 0xF0) << 4);
    return true;
}

}  // namespace bothy::hal
