// BQ27220 fuel gauge (I2C 0x55, BoardConfig.h FUEL_GAUGE_ADDR) — READ ONLY. Bothy never writes the gauge's data
// memory (design capacity, chemistry): a wrong write there skews every later reading.
//
// Standard commands from LilyGO's driver references/T-Deck-MAX/lib/BQ27220/bq27220_def.h:15-39 (Temperature 0x06,
// Voltage 0x08, BatteryStatus 0x0A, Current 0x0C, RemainingCapacity 0x10, FullChargeCapacity 0x12, AverageCurrent
// 0x14, StateOfCharge 0x2C, DesignCapacity 0x3C); each is a little-endian 16-bit word (bq27220.h:159-163
// readRegU16). BatteryStatus bits: bq27220.h:29-52. Temperature is in 0.1 K (LilyGO factory ui_deckpro.cpp:2456).
#pragma once

#include <cstdint>

namespace bothy::hal {

struct GaugeReading {
    uint8_t soc_pct = 0;          // StateOfCharge, 0..100
    uint16_t voltage_mv = 0;
    int16_t current_ma = 0;       // > 0 charging, < 0 discharging (TI sign convention)
    int16_t avg_current_ma = 0;   // AverageCurrent, the gauge's own filtered value (same sign)
    uint16_t remaining_mah = 0;   // RemainingCapacity (coulomb counter): its fall over hours = average drain
    int16_t temp_dc = 0;          // Temperature in 0.1 °C
    uint16_t full_mah = 0;        // FullChargeCapacity (learned)
    uint16_t design_mah = 0;      // DesignCapacity (as programmed: docs/09 Q11)
    bool discharging = false;     // BatteryStatus DSG (bit 0)
    bool full = false;            // BatteryStatus FC (bit 9)
    bool present = false;         // BatteryStatus BATTPRES (bit 3)
};

class FuelGauge {
public:
    bool read(GaugeReading& out);
    // Why the last read() failed (diagnostics): the command and the Wire step and code.
    uint8_t failedCmd() const { return failed_cmd_; }
    const char* failedStep() const { return failed_step_; }
    int failedCode() const { return failed_code_; }

private:
    uint8_t failed_cmd_ = 0;
    const char* failed_step_ = "";
    int failed_code_ = 0;
    bool word(uint8_t cmd, uint16_t& v);
};

}  // namespace bothy::hal
