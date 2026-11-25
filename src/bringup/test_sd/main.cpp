// test_sd (docs/09 bring-up step 7): microSD on the shared SPI bus (CS 48). Writes and reads a test file under
// /bothy/test, reports the speed, and leaves the rest of the card alone.
#include <Arduino.h>
#include <FS.h>
#include <SD.h>
#include <SPI.h>

#include "common/Bringup.h"

using namespace bothy::bringup;

void setup() {
    banner("test_sd");
    prepareSharedSpiBus();
    SPI.begin(SPI_SCK, SPI_MISO, SPI_MOSI);
    if (!SD.begin(SD_CS, SPI)) {
        Serial.println("[sd] mount failed: card missing, unformatted (FAT32 expected), or tray not inserted");
        return;
    }
    Serial.printf("[sd] mounted, type %d, card %llu MB, used %llu MB\n", (int)SD.cardType(),
                  SD.cardSize() / (1024ULL * 1024), SD.usedBytes() / (1024ULL * 1024));
    SD.mkdir("/bothy");
    SD.mkdir("/bothy/test");
    const char* path = "/bothy/test/rw.bin";
    static uint8_t buf[4096];
    for (size_t i = 0; i < sizeof buf; ++i) buf[i] = uint8_t(i * 31 + 7);
    const size_t total = 512 * 1024;

    uint32_t t0 = millis();
    File f = SD.open(path, FILE_WRITE);
    size_t written = 0;
    while (f && written < total) written += f.write(buf, sizeof buf);
    if (f) f.close();
    const uint32_t tw = millis() - t0;

    t0 = millis();
    f = SD.open(path, FILE_READ);
    size_t readn = 0;
    bool same = true;
    static uint8_t rb[4096];
    while (f && f.available()) {
        const size_t n = f.read(rb, sizeof rb);
        same = same && memcmp(rb, buf, n) == 0;
        readn += n;
    }
    if (f) f.close();
    const uint32_t tr = millis() - t0;
    Serial.printf("[sd] wrote %u KB in %lu ms, read %u KB in %lu ms, data %s\n", unsigned(written / 1024),
                  (unsigned long)tw, unsigned(readn / 1024), (unsigned long)tr, same ? "OK" : "MISMATCH");
    SD.remove(path);
    SD.end();
    Serial.println("[test] test_sd: done. Next: pull the tray while this runs again to see the failure mode (docs/09).");
}

void loop() { delay(1000); }
