// Bothy on the T-Deck Max: toolchain proof (docs/10-roadmap.md steps A2 and A3).
// Prints what the build produced and what the chip reports, then a heartbeat once per second.
// Touches no peripheral: the XL9555 and every rail stay as the hardware leaves them.

#include <Arduino.h>
#include <esp_chip_info.h>
#include <esp_flash.h>
#include <esp_idf_version.h>
#include <esp_psram.h>
#include <esp_app_desc.h>
#include <sdkconfig.h>

#include "ratspeak_protocol.h"  // Rust core, built without rsLXST (A3)

static void print_build_info() {
    const esp_app_desc_t* app = esp_app_get_description();
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    uint32_t flash_bytes = 0;
    esp_flash_get_size(nullptr, &flash_bytes);

    Serial.printf("[boot] Bothy %s, built %s %s\n", app->version, app->date, app->time);
    Serial.printf("[boot] ESP-IDF %s, Arduino %d.%d.%d\n", esp_get_idf_version(),
                  ESP_ARDUINO_VERSION_MAJOR, ESP_ARDUINO_VERSION_MINOR, ESP_ARDUINO_VERSION_PATCH);
    Serial.printf("[boot] chip ESP32-S3 rev v%d.%d, %d cores\n", chip.revision / 100, chip.revision % 100,
                  chip.cores);
    Serial.printf("[boot] flash %lu MB (expected 16)\n", (unsigned long)(flash_bytes / (1024 * 1024)));
    Serial.printf("[boot] PSRAM %u KB (expected 8192, QSPI)\n", (unsigned)(esp_psram_get_size() / 1024));
#if CONFIG_PM_ENABLE
    Serial.println("[boot] power management compiled in");
#endif
}

// Proves the Rust core links and its allocator works on the C heap. No identity is created or loaded.
static void check_protocol_core() {
    Serial.printf("[rns] core %s\n", rs_handheld_rns_version());
    rs_handheld_rns_t* ctx = nullptr;
    rs_handheld_status_t st = rs_handheld_rns_init(&ctx);
    if (st != RS_HANDHELD_OK || ctx == nullptr) {
        Serial.printf("[rns] init failed: status %d\n", (int)st);
        return;
    }
    // No identity and no transport node yet, so NOT_READY (4) is the expected answer.
    Serial.printf("[rns] context ok, status %d (expected 4 = not ready)\n", (int)rs_handheld_rns_status(ctx));
    rs_handheld_rns_shutdown(ctx);
}

void setup() {
    Serial.begin(115200);
    delay(1500);  // give the USB CDC host time to open the port
    print_build_info();
    check_protocol_core();
}

void loop() {
    static uint32_t beats = 0;
    Serial.printf("[boot] alive %lu\n", (unsigned long)beats++);
    delay(1000);
}
