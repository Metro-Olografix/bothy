#include "hal/FuelGauge.h"

#include <Wire.h>

#include "config/BoardConfig.h"

namespace bothy::hal {

bool FuelGauge::word(uint8_t cmd, uint16_t& v) {
    Wire.beginTransmission(FUEL_GAUGE_ADDR);
    Wire.write(cmd);
    if (Wire.endTransmission(false) != 0) return false;
    if (Wire.requestFrom(uint8_t(FUEL_GAUGE_ADDR), uint8_t(2)) != 2) return false;
    const uint8_t lo = Wire.read();
    const uint8_t hi = Wire.read();
    v = uint16_t(hi) << 8 | lo;
    return true;
}

bool FuelGauge::read(GaugeReading& out) {
    uint16_t soc, mv, cur, st, full, design;
    if (!word(0x2C, soc) || !word(0x08, mv) || !word(0x0C, cur) || !word(0x0A, st) || !word(0x12, full) ||
        !word(0x3C, design))
        return false;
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
