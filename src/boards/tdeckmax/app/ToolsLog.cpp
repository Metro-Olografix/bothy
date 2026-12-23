#include "app/ToolsLog.h"

#include <Arduino.h>
#include <SD.h>

#include <algorithm>
#include <atomic>
#include <mutex>

#include "app/Mesh.h"
#include "config/BoardConfig.h"
#include "hal/SharedSPIBus.h"
#include "net/NetEvents.h"
#include "net/RangeTest.h"
#include "net/RowLog.h"
#include "storage/SPIFile.h"

namespace bothy::fw::toolslog {
namespace {

constexpr uint32_t kFlushMs = 5 * 60000;
constexpr size_t kKeepBytes = 4 * 1024;   // without a card: the newest rows only
constexpr size_t kRotateBytes = 1u << 20;
constexpr size_t kChunk = 512;            // one sector at a time: the panel and the radio get the bus in between

std::mutex rowsLock;  // the waiting rows; held for a copy, never during a write
std::mutex fileLock;  // one writer: the storage worker, or flush() at the very end

void trim(std::string& rows) {
    if (rows.size() <= kKeepBytes) return;
    const size_t cut = rows.find('\n', rows.size() - kKeepBytes);
    if (cut != std::string::npos) rows.erase(0, cut + 1);
}

// Every call takes the SPI bus for itself only (SPIFile does the same for the open file).
bool cardIn() { SharedSPILock l; return l.locked() && SD.cardType() != CARD_NONE; }
bool exists(const char* p) { SharedSPILock l; return l.locked() && SD.exists(p); }
bool makeDir(const char* p) { SharedSPILock l; return l.locked() && SD.mkdir(p); }
bool removeFile(const char* p) { SharedSPILock l; return l.locked() && SD.remove(p); }
bool renameFile(const char* from, const char* to) { SharedSPILock l; return l.locked() && SD.rename(from, to); }
File open(const char* p, const char* mode) {
    File f;
    {
        SharedSPILock l;
        if (l.locked()) f = SD.open(p, mode);
    }
    return sharedSPIFile(std::move(f));
}

struct Log {
    Log(const char* f, const char* o, const char* h) : file(f), old(o), header(h) {}

    void add(const std::string& row) {
        std::lock_guard<std::mutex> g(rowsLock);
        pending += row;
        pending += '\n';
        trim(pending);
    }
    bool write() {
        std::string rows;
        {
            std::lock_guard<std::mutex> g(rowsLock);
            rows.swap(pending);
        }
        if (rows.empty()) return true;
        rows.erase(0, put(rows));
        if (rows.empty()) return true;
        std::lock_guard<std::mutex> g(rowsLock);  // they wait for the next round
        pending.insert(0, rows);
        trim(pending);
        return false;
    }

private:
    const char *file, *old, *header;
    std::string pending;
    uint32_t dropped = 0;  // rows whose write could not be checked

    // False when the file ends in the middle of a row, also one left by an earlier boot or another card. Unreadable
    // counts as such: an empty line does no harm.
    bool endsWithRow() const {
        if (!exists(file)) return true;
        File f = open(file, FILE_READ);
        const size_t size = f ? f.size() : 0;
        uint8_t last = 0;
        const bool ok = size && f.seek(size - 1) && f.read(&last, 1) == 1;
        if (f) f.close();
        return ok && last == '\n';
    }
    // Returns how many bytes of `rows` are done with: in the file, or dropped.
    size_t put(const std::string& rows) {
        if (!cardIn() || (!exists(SD_PATH_TOOLS) && !makeDir(SD_PATH_TOOLS))) return 0;
        const bool whole = endsWithRow();  // before the file is open for writing
        File f = open(file, FILE_APPEND);
        if (!f) return 0;
        size_t size = f.size();
        if (size >= kRotateBytes) {
            f.close();
            // A file that cannot be put aside does not grow any more.
            if ((exists(old) && !removeFile(old)) || !renameFile(file, old)) {
                Serial.printf("[tools] %s is full and cannot be put aside: not written\n", file);
                return 0;
            }
            f = open(file, FILE_APPEND);
            if (!f) return 0;
            size = f.size();
        }
        const std::string head = !size ? std::string(header) + '\n' : whole ? "" : "\n";
        const std::string text = head + rows;
        for (size_t at = 0; at < text.size(); at += kChunk) {
            const size_t n = std::min(kChunk, text.size() - at);
            if (f.write(reinterpret_cast<const uint8_t*>(text.data()) + at, n) != n) break;
        }
        f.flush();
        f.close();
        // flush() and close() do not report a failure, so the file itself is asked what it got.
        f = open(file, FILE_READ);
        const size_t now = f ? f.size() : 0;
        const bool known = f && now >= size;
        f.close();
        if (!known) {
            dropped += uint32_t(std::count(rows.begin(), rows.end(), '\n'));
            Serial.printf("[tools] %s: write not confirmed, %lu rows dropped so far\n", file, (unsigned long)dropped);
            return rows.size();
        }
        const size_t landed = now - size;
        if (landed >= text.size()) return rows.size();
        Serial.printf("[tools] %s: %u of %u bytes written\n", file, unsigned(landed), unsigned(text.size()));
        if (landed < head.size()) {
            if (!size) removeFile(file);  // half a header: begin again
            return 0;
        }
        return net::rowsDone(rows, landed - head.size());
    }
};

Log events{SD_PATH_TOOLS "/events.csv", SD_PATH_TOOLS "/events.1.csv", net::kEventsHeader};
Log ranges{SD_PATH_TOOLS "/range.csv", SD_PATH_TOOLS "/range.1.csv", net::kRangeHeader};
bool scheduled = false;            // UI task, like dueAt
uint32_t dueAt = 0;
std::atomic<bool> failed{false};   // set by the worker: try again in the next round

void writeAll() {
    std::lock_guard<std::mutex> g(fileLock);
    const bool a = events.write(), b = ranges.write();
    if (!a || !b) failed = true;
}

void schedule() {
    if (scheduled) return;
    scheduled = true;
    dueAt = millis() + kFlushMs;
}

}  // namespace

void event(const std::string& row) {
    events.add(row);
    schedule();
}
void range(const std::string& row) {
    ranges.add(row);
    schedule();
}
void tick(uint32_t now_ms) {
    if (failed.exchange(false)) schedule();
    if (!scheduled || int32_t(now_ms - dueAt) < 0) return;
    scheduled = false;
    mesh::writeLog(writeAll);
}
void soon() {
    if (scheduled) dueAt = millis();
}
void flush() {
    // The worker has finished by now, unless the user chose not to wait for it.
    std::unique_lock<std::mutex> g(fileLock, std::try_to_lock);
    if (!g.owns_lock()) return;
    events.write();
    ranges.write();
}

}  // namespace bothy::fw::toolslog
