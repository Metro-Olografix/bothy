// PowerRow — one line of the power log on the SD card (D38, docs/03 "Power log"). Standard C++ only, host-tested
// (tests/host/test_power_row.cpp); the firmware fills it (app/PowerLog) and appends it to /bothy/power/log.csv.
//
// The log is how Bothy measures itself without a bench meter (docs/09 Q6): the BQ27220 fuel gauge counts the charge
// that leaves the battery, and each row says what was switched on at that moment, so a change in current can be
// pinned on a part. One row per minute ('t'), plus one at once when the state columns change ('s'), so a period
// never mixes two states; 'b' is the first row of a boot.
//
// No message text, names, numbers, positions or network names ever go in this file: only levels, counts and states.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstring>

namespace bothy::power {

// What was on and what was off. Every field is a small number; a change in any of them closes the period ('s').
struct PowerState {
    bool usb = false;          // VBUS present (charger REG0B): the battery is charging or idle, not discharging
    bool lora = false;         // SX1262 up, continuous RX
    uint8_t modem = 0;         // model::ModemState: 0 off, 1 booting, 2 registering, 3 idle, 4 no SIM, 5 error
    uint8_t data = 0;          // model::DataLink: 0 down, 1 starting, 2 up, 3 failed
    bool hub = false;          // Reticulum TCP hub connected
    uint8_t wifi = 0;          // model::WifiState: 0 off, 1 connecting, 2 connected, 3 no network
    bool gnss = false;         // receiver powered (src/power/GnssPolicy.h)
    uint8_t front = 0;         // front light level 0..3
    bool kbd_light = false;    // keyboard backlight
    bool silence = false;      // radio silence (Privacy)
    uint16_t cpu_mhz = 0;      // lowest CPU clock allowed when idle (240 = no scaling; the maximum is 240)
    bool modem_sleep = false;  // DTR HIGH: the modem may sleep (AT+CSCLK=1); LOW = held awake (PPP, AT traffic)
    bool sd = false;           // microSD mounted
    bool rrc = false;          // an RRC session is open (D32: only when the owner picks a hub)
    // XL9555 output word (docs/01 "XL9555 pins"): every rail and route at once, as 4 hex digits. Bit n = P0n for
    // n < 8, bit 8 + n = P1n: P00 modem rail, P01 LoRa, P02 GNSS, P03 IMU 1.8 V, P04 LoRa antenna (1 = internal),
    // P05 haptics, P06 speaker amplifier, P07 touch reset (1 = released), P10 modem PWRKEY, P11 keyboard reset,
    // P12 audio route (1 = modem).
    uint16_t rails = 0;

    bool operator==(const PowerState& o) const {
        return usb == o.usb && lora == o.lora && modem == o.modem && data == o.data && hub == o.hub &&
               wifi == o.wifi && gnss == o.gnss && front == o.front && kbd_light == o.kbd_light &&
               silence == o.silence && cpu_mhz == o.cpu_mhz && modem_sleep == o.modem_sleep && sd == o.sd &&
               rrc == o.rrc && rails == o.rails;
    }
    bool operator!=(const PowerState& o) const { return !(*this == o); }
};

// Battery over the period since the previous row.
struct PowerSample {
    uint16_t mv = 0;           // Voltage, last reading
    int16_t ma_mean = 0;       // mean of the Current readings in the period (TI sign: < 0 = discharging)
    int16_t ma_min = 0;
    int16_t ma_max = 0;
    uint16_t readings = 0;     // Current readings behind the mean (0 = the gauge did not answer)
    int16_t avg_ma = 0;        // the gauge's own AverageCurrent, last reading
    uint16_t rem_mah = 0;      // RemainingCapacity: its fall over hours is the real average current
    uint8_t soc = 0;           // StateOfCharge %
    int16_t temp_dc = 0;       // Temperature in 0.1 °C
    uint16_t epd = 0;          // e-paper refreshes in the period
    uint16_t awake = 0;        // every reason that kept the chip out of light sleep in the period, one bit each
                               // (app/PowerManager.h Hold: 1 boot, 2 usb, 4 modem, 8 gnss, 10 panel, 20 light,
                               // 40 audio, 80 wifi; hex)
    uint8_t sleep_pct = 0;     // share of the period spent in light sleep, 0..100
};

constexpr const char* kPowerHeader =
    "up_s,utc,why,mv,ma_mean,ma_min,ma_max,n,avg_ma,rem_mah,soc,temp_dc,epd,usb,lora,modem,data,hub,wifi,gnss,front,"
    "kbd_light,silence,cpu_mhz,modem_sleep,sd,rrc,rails,awake,sleep_pct";

// Formats one row (no newline). Returns the length, or 0 if `cap` is too small.
inline size_t formatPowerRow(char* out, size_t cap, uint32_t up_s, int64_t utc, char why, const PowerSample& b,
                             const PowerState& s) {
    const int n = std::snprintf(out, cap, "%lu,%lld,%c,%u,%d,%d,%d,%u,%d,%u,%u,%d,%u,%d,%d,%u,%u,%d,%u,%d,%u,%d,%d,%u,%d,%d,%d,%04x,%02x,%u",
                                (unsigned long)up_s, (long long)utc, why, unsigned(b.mv), int(b.ma_mean),
                                int(b.ma_min), int(b.ma_max), unsigned(b.readings), int(b.avg_ma), unsigned(b.rem_mah),
                                unsigned(b.soc), int(b.temp_dc), unsigned(b.epd), int(s.usb), int(s.lora),
                                unsigned(s.modem), unsigned(s.data), int(s.hub), unsigned(s.wifi), int(s.gnss),
                                unsigned(s.front), int(s.kbd_light), int(s.silence), unsigned(s.cpu_mhz),
                                int(s.modem_sleep), int(s.sd), int(s.rrc), unsigned(s.rails), unsigned(b.awake),
                                unsigned(b.sleep_pct));
    return n > 0 && size_t(n) < cap ? size_t(n) : 0;
}

// Running statistics of the Current readings between two rows.
class CurrentStats {
public:
    void add(int16_t ma) {
        if (!n_ || ma < min_) min_ = ma;
        if (!n_ || ma > max_) max_ = ma;
        sum_ += ma;
        ++n_;
    }
    void fill(PowerSample& s) const {
        s.readings = n_ > 0xFFFF ? 0xFFFF : uint16_t(n_);
        s.ma_mean = n_ ? int16_t(sum_ >= 0 ? (sum_ + int32_t(n_) / 2) / int32_t(n_) : (sum_ - int32_t(n_) / 2) / int32_t(n_)) : 0;
        s.ma_min = n_ ? min_ : 0;
        s.ma_max = n_ ? max_ : 0;
    }
    void reset() { *this = CurrentStats{}; }

private:
    int32_t sum_ = 0;
    uint32_t n_ = 0;
    int16_t min_ = 0, max_ = 0;
};

}  // namespace bothy::power
