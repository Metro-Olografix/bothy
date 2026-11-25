// test_boot (docs/09 bring-up step 1, Q12): chip, flash, PSRAM, reset reason, and a READ-ONLY look at the security
// eFuses. Owner decision D7: never burn eFuses; this program only reads them.
#include <Arduino.h>
#include <esp_chip_info.h>
#include <esp_efuse.h>
#include <esp_efuse_table.h>
#include <esp_flash.h>
#include <esp_flash_encrypt.h>
#include <esp_idf_version.h>
#include <esp_mac.h>
#include <esp_psram.h>
#include <esp_secure_boot.h>
#include <esp_system.h>

#include "common/Bringup.h"

namespace {
void fuse(const char* name, const esp_efuse_desc_t* field[]) {
    Serial.printf("[efuse]   %-34s %d\n", name, esp_efuse_read_field_bit(field) ? 1 : 0);
}
}  // namespace

void setup() {
    bothy::bringup::banner("test_boot");
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    uint32_t flash = 0;
    esp_flash_get_size(nullptr, &flash);
    uint8_t mac[6] = {};
    esp_read_mac(mac, ESP_MAC_EFUSE_FACTORY);
    Serial.printf("[boot] ESP-IDF %s, Arduino %d.%d.%d\n", esp_get_idf_version(), ESP_ARDUINO_VERSION_MAJOR,
                  ESP_ARDUINO_VERSION_MINOR, ESP_ARDUINO_VERSION_PATCH);
    Serial.printf("[boot] chip ESP32-S3 rev v%d.%d, %d cores, features 0x%08lx\n", chip.revision / 100,
                  chip.revision % 100, chip.cores, (unsigned long)chip.features);
    Serial.printf("[boot] factory MAC %02x:%02x:%02x:%02x:%02x:%02x\n", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    Serial.printf("[boot] flash %lu MB (expect 16), PSRAM %u KB (expect 8192, QSPI)\n", (unsigned long)(flash >> 20),
                  (unsigned)(esp_psram_get_size() / 1024));
    Serial.printf("[boot] free heap internal %u KB, PSRAM %u KB\n",
                  (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                  (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    Serial.printf("[boot] reset reason %d\n", (int)esp_reset_reason());

    // Q12: is anything pre-burned by LilyGO? Expected on a stock unit: all 0.
    Serial.printf("[efuse] secure boot enabled: %d, flash encryption enabled: %d\n", esp_secure_boot_enabled() ? 1 : 0,
                  esp_flash_encryption_enabled() ? 1 : 0);
    fuse("DIS_USB_JTAG", ESP_EFUSE_DIS_USB_JTAG);
    fuse("DIS_PAD_JTAG", ESP_EFUSE_DIS_PAD_JTAG);
    fuse("DIS_USB_SERIAL_JTAG", ESP_EFUSE_DIS_USB_SERIAL_JTAG);
    fuse("DIS_DOWNLOAD_MODE", ESP_EFUSE_DIS_DOWNLOAD_MODE);
    fuse("ENABLE_SECURITY_DOWNLOAD", ESP_EFUSE_ENABLE_SECURITY_DOWNLOAD);
    fuse("DIS_USB_SERIAL_JTAG_DOWNLOAD_MODE", ESP_EFUSE_DIS_USB_SERIAL_JTAG_DOWNLOAD_MODE);
    fuse("SECURE_BOOT_EN", ESP_EFUSE_SECURE_BOOT_EN);
    Serial.println("[efuse] read-only; nothing was written (D7). Full dump: espefuse.py summary");
    Serial.println("[test] test_boot: done");
}

void loop() { delay(1000); }
