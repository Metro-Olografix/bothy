#include "app/PowerLog.h"

#include <Arduino.h>
#include <SD.h>

#include <cstdlib>
#include <string>

#include "config/BoardConfig.h"
#include "hal/SharedSPIBus.h"

namespace bothy::fw::powerlog {
namespace {

constexpr uint32_t kRowMs = 60000;          // one row per minute
constexpr uint32_t kMinRowMs = 5000;        // and no more than one every 5 s on state changes
constexpr uint32_t kFlushMs = 5 * 60000;    // append to the card every 5 minutes
constexpr size_t kFlushBytes = 3 * 1024;    // or sooner if this much is waiting
constexpr size_t kKeepBytes = 8 * 1024;     // without a card: the newest rows only
constexpr size_t kRotateBytes = 4u << 20;   // log.csv -> log.1.csv
constexpr const char* kFile = SD_PATH_POWER "/log.csv";
constexpr const char* kOld = SD_PATH_POWER "/log.1.csv";

power::CurrentStats stats;
hal::GaugeReading last{};
bool haveReading = false;
uint32_t gaugeFails = 0;

power::PowerState lastState{};
bool booted = false;
uint32_t rowAt = 0, flushAt = 0;
uint32_t epdAtRow = 0;
std::string pending;
uint32_t rowsWritten = 0, rowsDropped = 0, writeFails = 0;
bool lastWriteOk = true;

void addRow(uint32_t now_ms, int64_t utc, char why, const power::PowerState& s, uint32_t epd_total) {
    power::PowerSample b;
    stats.fill(b);
    stats.reset();
    if (haveReading) {
        b.mv = last.voltage_mv;
        b.avg_ma = last.avg_current_ma;
        b.rem_mah = last.remaining_mah;
        b.soc = last.soc_pct;
        b.temp_dc = last.temp_dc;
    }
    b.epd = uint16_t(epd_total - epdAtRow);
    epdAtRow = epd_total;
    char row[200];
    const size_t n = power::formatPowerRow(row, sizeof row, now_ms / 1000, utc, why, b, s);
    if (!n) return;
    pending.append(row, n);
    pending.push_back('\n');
    if (pending.size() > kKeepBytes) {  // no card for a while: drop the oldest whole rows
        const size_t cut = pending.find('\n', pending.size() - kKeepBytes);
        if (cut != std::string::npos) {
            for (size_t i = 0; i <= cut; ++i) rowsDropped += pending[i] == '\n';
            pending.erase(0, cut + 1);
        }
    }
}

bool write() {
    if (pending.empty()) return true;
    // Never hold the UI loop long: if the panel or the radio has the bus, try again on the next tick.
    SharedSPILock lock(pdMS_TO_TICKS(50));
    if (!lock.locked() || SD.cardType() == CARD_NONE) return false;
    if (!SD.exists(SD_PATH_POWER) && !SD.mkdir(SD_PATH_POWER)) return false;
    bool fresh = !SD.exists(kFile);
    if (!fresh) {
        File f = SD.open(kFile, FILE_READ);
        const size_t size = f ? f.size() : 0;
        if (f) f.close();
        if (size >= kRotateBytes) {
            if (SD.exists(kOld)) SD.remove(kOld);
            SD.rename(kFile, kOld);
            fresh = true;
        }
    }
    File f = SD.open(kFile, FILE_APPEND);
    if (!f) return false;
    bool ok = true;
    if (fresh) ok = f.print(power::kPowerHeader) > 0 && f.print('\n') == 1;
    ok = ok && f.write(reinterpret_cast<const uint8_t*>(pending.data()), pending.size()) == pending.size();
    f.flush();
    f.close();
    if (!ok) return false;
    for (char c : pending) rowsWritten += c == '\n';
    pending.clear();
    return true;
}

}  // namespace

void sample(const hal::GaugeReading* r) {
    if (!r) {
        ++gaugeFails;
        return;
    }
    last = *r;
    haveReading = true;
    stats.add(r->current_ma);
}

void tick(uint32_t now_ms, int64_t utc, const power::PowerState& s, uint32_t epd_total) {
    if (!booted) {
        booted = true;
        pending.reserve(kKeepBytes + 256);
        epdAtRow = epd_total;
        rowAt = flushAt = now_ms;
        lastState = s;
        addRow(now_ms, utc, 'b', s, epd_total);
        return;
    }
    // A state change closes the period at once, but at most one row per kMinRowMs: the modem's DTR moves with every
    // AT exchange, and a burst of changes must not fill the card. A shorter state goes into the next period.
    if (s != lastState && now_ms - rowAt >= kMinRowMs) {
        addRow(now_ms, utc, 's', lastState, epd_total);  // the period that just ended, with the state it had
        lastState = s;
        rowAt = now_ms;
    } else if (now_ms - rowAt >= kRowMs) {
        addRow(now_ms, utc, 't', s, epd_total);
        rowAt = now_ms;
    }
    if (!pending.empty() && (now_ms - flushAt >= kFlushMs || pending.size() >= kFlushBytes)) {
        flushAt = now_ms;  // a failed write waits for the next period too: no retry storm without a card
        const bool ok = write();
        if (!ok) ++writeFails;
        if (ok != lastWriteOk) Serial.printf("[pwr] power log %s\n", ok ? "written to " SD_PATH_POWER : "not written (no card?)");
        lastWriteOk = ok;
    }
}

void flush() {
    if (booted && !write()) ++writeFails;
}

void print() {
    const auto& s = lastState;
    if (haveReading)
        Serial.printf("[pwr] battery %u%%, %u mV, now %d mA, average %d mA, remaining %u mAh, %d.%d C\n",
                      unsigned(last.soc_pct), unsigned(last.voltage_mv), int(last.current_ma),
                      int(last.avg_current_ma), unsigned(last.remaining_mah), last.temp_dc / 10,
                      std::abs(last.temp_dc % 10));
    else
        Serial.printf("[pwr] battery: no reading yet (%lu failed)\n", (unsigned long)gaugeFails);
    Serial.printf("[pwr] state: usb %d, lora %d, modem %u (may sleep %d), data %u, hub %d, wifi %u, gnss %d, "
                  "front %u, kbd light %d, silence %d, sd %d, rrc %d, cpu %u MHz, rails %04x\n",
                  s.usb, s.lora, unsigned(s.modem), s.modem_sleep, unsigned(s.data), s.hub, unsigned(s.wifi), s.gnss,
                  unsigned(s.front), s.kbd_light, s.silence, s.sd, s.rrc, unsigned(s.cpu_mhz), unsigned(s.rails));
    Serial.printf("[pwr] log %s: %lu rows written, %u bytes waiting, %lu dropped, %lu failed writes\n", kFile,
                  (unsigned long)rowsWritten, unsigned(pending.size()), (unsigned long)rowsDropped,
                  (unsigned long)writeFails);
}

}  // namespace bothy::fw::powerlog
