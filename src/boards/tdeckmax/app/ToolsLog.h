// ToolsLog — what Tools (D45) keeps on the SD card: /bothy/tools/events.csv (src/net/NetEvents.h) and range.csv
// (src/net/RangeTest.h). Rows wait in RAM and are appended every 5 minutes, when a range test ends and before a restart
// or power off: like the power log (app/PowerLog), it never wakes the chip or the card for a single row. Past 1 MB a file
// becomes events.1.csv / range.1.csv, replacing the older one; if that fails nothing more is written to it.
//
// Called from the UI loop, which never touches the card: the storage worker writes (mesh::writeLog), one sector per hold
// of the SPI bus. Only flush() writes in place, at power off, when that worker has stopped.
#pragma once

#include <cstdint>
#include <string>

namespace bothy::fw::toolslog {

void event(const std::string& row);
void range(const std::string& row);
// Every pass of FirmwareBackend::poll.
void tick(uint32_t now_ms);
// At the next tick, not in 5 minutes.
void soon();
void flush();

}  // namespace bothy::fw::toolslog
