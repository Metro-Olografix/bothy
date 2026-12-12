// PowerLog — the power diagnostics on the SD card (D38, docs/03 "Power log"): /bothy/power/log.csv.
//
// One row per minute with the fuel gauge's readings and what was switched on (src/power/PowerRow.h), one more as soon
// as that state changes. Rows are kept in RAM and appended every 5 minutes (each SD write wakes the card and takes
// the shared SPI bus), before a restart or power off, and by the console `power flush`. Without a card the newest
// rows stay in RAM (8 KB) until one is inserted. Past 4 MB (~4 weeks) the file becomes log.1.csv, replacing the older one.
//
// UI loop only (FirmwareBackend::poll and main.cpp's shutdown path).
#pragma once

#include <cstddef>
#include <cstdint>

#include "hal/FuelGauge.h"
#include "power/PowerRow.h"

namespace bothy::fw::powerlog {

// Every fuel gauge read: a reading, or nullptr if the gauge did not answer.
void sample(const hal::GaugeReading* r);
// The current state; writes a row when the minute is over or the state changed. `epd_total` = refreshes since boot,
// `utc` = 0 while the clock is not synchronized.
void tick(uint32_t now_ms, int64_t utc, const power::PowerState& s, uint32_t epd_total);
// Appends the rows kept in RAM now (restart, power off, console).
void flush();
// Console `power`: the last state and reading, and the log's own status.
void print();
// Console `power log [rows]`: the newest rows, from the card and from RAM, so a measurement can be read over USB
// without taking the card out.
void tail(size_t rows);

}  // namespace bothy::fw::powerlog
