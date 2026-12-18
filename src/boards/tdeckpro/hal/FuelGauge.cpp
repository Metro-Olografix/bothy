#include "hal/FuelGauge.h"

#include <Wire.h>

#include "hal/I2cBus.h"

#include "config/BoardConfig.h"

namespace bothy::hal {

bool FuelGauge::word(uint8_t cmd, uint16_t& v) {
    Wire.beginTransmission(FUEL_GAUGE_ADDR);
    Wire.write(cmd);
    failed_cmd_ = cmd;
    const uint8_t sent = Wire.endTransmission(false);
    if (sent != 0) { failed_step_ = "write"; failed_code_ = sent; return false; }
    const uint8_t got = Wire.requestFrom(uint8_t(FUEL_GAUGE_ADDR), uint8_t(2));
    if (got != 2) { failed_step_ = "read"; failed_code_ = got; return false; }
    const uint8_t lo = Wire.read();
    const uint8_t hi = Wire.read();
    v = uint16_t(hi) << 8 | lo;
    return true;
}

bool FuelGauge::read(GaugeReading& out) {
    const bothy::hal::I2cGuard i2c;
    uint16_t soc, mv, cur, st, full, design, avg, rem, temp;
    if (!word(0x2C, soc) || !word(0x08, mv) || !word(0x0C, cur) || !word(0x0A, st) || !word(0x12, full) ||
        !word(0x3C, design) || !word(0x14, avg) || !word(0x10, rem) || !word(0x06, temp))
        return false;
    out.avg_current_ma = int16_t(avg);
    out.remaining_mah = rem;
    out.temp_dc = int16_t(int32_t(temp) - 2731);  // 0.1 K -> 0.1 °C
    out.soc_pct = soc > 100 ? 100 : uint8_t(soc);
    out.voltage_mv = mv;
    out.current_ma = int16_t(cur);
    out.full_mah = full;
    out.design_mah = design;
    out.discharging = st & (1u << 0);
    out.present = st & (1u << 3);
    out.full = st & (1u << 9);
    return true;
}

}  // namespace bothy::hal
