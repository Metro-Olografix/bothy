// Bothy on the T-Deck Max (roadmap step A4: compile-only port).
//
// Boots the real Bothy UI (src/ui) on LVGL with a stub backend and a placeholder e-paper panel. Touches no
// peripheral: the XL9555 and every rail stay as the hardware leaves them, nothing is sent on SPI or UART1.
// What arrives later: XL9555 + drivers (M0), Reticulum/LXMF over LoRa (M1), GxEPD2 flush and input (M2),
// modem task (M3), power manager (M4).

#include <Arduino.h>
#include <esp_app_desc.h>
#include <esp_chip_info.h>
#include <esp_flash.h>
#include <esp_heap_caps.h>
#include <esp_idf_version.h>
#include <esp_psram.h>
#include <lvgl.h>

#include "Shell.h"
#include "Theme.h"
#include "app/EpdPanel.h"
#include "app/FirmwareBackend.h"
#include "config/BoardConfig.h"
#include "entropy/EspEntropySource.h"
#include "ratspeak_protocol.h"  // Rust core, built without rsLXST (A3)

#ifndef BOTHY_VERSION
#define BOTHY_VERSION "0.1.0-dev"
#endif

namespace {

constexpr int16_t kW = TFT_WIDTH;   // 240, portrait (docs/04)
constexpr int16_t kH = TFT_HEIGHT;  // 320

bothy::fw::EpdPanel panel(kW, kH);
bothy::fw::FirmwareBackend backend;
uint8_t* ink = nullptr;  // whole-frame ink mask handed to the panel, in PSRAM
bothy::entropy::EspEntropySource entropySource;
bothy::entropy::Entropy entropy(entropySource);

// Seed the DRBG from the hardware RNG inside a bootloader_random_enable() window, before anything can ask for key
// material (docs/13-security.md section 7). Must run before any RF or ADC user starts; Bothy has none.
void seedEntropy() {
    const uint32_t t0 = millis();
    const auto st = entropy.seed();
    if (st == bothy::entropy::Entropy::Status::Ok) {
        bothy::entropy::setGlobal(&entropy);
        Serial.printf("[rng] seeded: %lu samples + 1024 start-up, RCT cutoff %lu, APT cutoff %lu, %lu ms\n",
                      (unsigned long)entropy.samplesPerSeed(), (unsigned long)entropy.health().rctCutoff(),
                      (unsigned long)entropy.health().aptCutoff(), (unsigned long)(millis() - t0));
    } else {
        // No global instance: any key generation aborts instead of using weak bytes.
        Serial.printf("[rng] FAILED (status %d): no key material can be generated\n", int(st));
    }
}

void printBuildInfo() {
    const esp_app_desc_t* app = esp_app_get_description();
    esp_chip_info_t chip;
    esp_chip_info(&chip);
    uint32_t flash_bytes = 0;
    esp_flash_get_size(nullptr, &flash_bytes);
    Serial.printf("[boot] bothyOS %s (%s), built %s %s\n", BOTHY_VERSION, app->version, app->date, app->time);
    Serial.printf("[boot] ESP-IDF %s, Arduino %d.%d.%d\n", esp_get_idf_version(), ESP_ARDUINO_VERSION_MAJOR,
                  ESP_ARDUINO_VERSION_MINOR, ESP_ARDUINO_VERSION_PATCH);
    Serial.printf("[boot] chip ESP32-S3 rev v%d.%d, %d cores\n", chip.revision / 100, chip.revision % 100,
                  chip.cores);
    Serial.printf("[boot] flash %lu MB (expected 16)\n", (unsigned long)(flash_bytes / (1024 * 1024)));
    Serial.printf("[boot] PSRAM %u KB (expected 8192, QSPI)\n", (unsigned)(esp_psram_get_size() / 1024));
}

// Proves the Rust core links and its allocator works on the C heap. No identity is created or loaded.
void checkProtocolCore() {
    Serial.printf("[rns] core %s\n", rs_handheld_rns_version());
    rs_handheld_rns_t* ctx = nullptr;
    const rs_handheld_status_t st = rs_handheld_rns_init(&ctx);
    if (st != RS_HANDHELD_OK || ctx == nullptr) {
        Serial.printf("[rns] init failed: status %d\n", (int)st);
        return;
    }
    // No identity and no transport node yet, so NOT_READY (4) is the expected answer.
    Serial.printf("[rns] context ok, status %d (expected 4 = not ready)\n", (int)rs_handheld_rns_status(ctx));
    rs_handheld_rns_shutdown(ctx);
}

// full_refresh = 1 (like the simulator and LilyGO's test_lvgl): `color_p` is always the whole screen.
void flushCb(lv_disp_drv_t* drv, const lv_area_t* area, lv_color_t* color_p) {
    const int w = lv_area_get_width(area);
    for (int y = area->y1; y <= area->y2; ++y)
        for (int x = area->x1; x <= area->x2; ++x) {
            const lv_color_t c = color_p[(y - area->y1) * w + (x - area->x1)];
            ink[size_t(y) * kW + x] = c.full ? 0 : 1;  // depth 1: full == 1 is white (paper), as in sim/main.cpp
        }
    if (lv_disp_flush_is_last(drv)) panel.setFrame(ink, millis());
    lv_disp_flush_ready(drv);
}

// TODO(M0/M2): TCA8418 keyboard and the three touch keys. Until then the keypad never reports a key.
void keypadRead(lv_indev_drv_t*, lv_indev_data_t* data) {
    data->state = LV_INDEV_STATE_RELEASED;
    data->key = 0;
}

void requestFullRefresh() { panel.requestFull(millis()); }

void startUi() {
    lv_init();

    static lv_disp_draw_buf_t draw_buf;
    const size_t px = size_t(kW) * kH;
    auto* buf = static_cast<lv_color_t*>(heap_caps_malloc(px * sizeof(lv_color_t), MALLOC_CAP_SPIRAM));
    ink = static_cast<uint8_t*>(heap_caps_malloc(px, MALLOC_CAP_SPIRAM));
    if (!buf || !ink) {
        Serial.println("[ui] cannot allocate the frame buffers in PSRAM; UI not started");
        return;
    }
    lv_disp_draw_buf_init(&draw_buf, buf, nullptr, px);

    static lv_disp_drv_t disp_drv;
    lv_disp_drv_init(&disp_drv);
    disp_drv.hor_res = kW;
    disp_drv.ver_res = kH;
    disp_drv.flush_cb = flushCb;
    disp_drv.draw_buf = &draw_buf;
    disp_drv.full_refresh = 1;
    lv_disp_t* disp = lv_disp_drv_register(&disp_drv);

    static lv_indev_drv_t key_drv;
    lv_indev_drv_init(&key_drv);
    key_drv.type = LV_INDEV_TYPE_KEYPAD;
    key_drv.read_cb = keypadRead;
    lv_indev_t* keypad = lv_indev_drv_register(&key_drv);

    bothy::ui::theme::init(disp);

    // A fresh panel holds unknown content: the first refresh is always full.
    panel.requestFull(millis());

    bothy::ui::shell::Hooks hooks;
    hooks.request_full_refresh = requestFullRefresh;
    bothy::ui::shell::Options so;
    // D13: no boot passphrase and no lock with real effect until phase C, so the device starts unlocked.
    so.start_locked = false;
    so.auto_lock = true;
    so.version = "bothyOS " BOTHY_VERSION;
    bothy::ui::shell::start(backend, keypad, hooks, so);
    Serial.println("[ui] shell started");
}

}  // namespace

void setup() {
    Serial.begin(115200);
    delay(1500);  // give the USB CDC host time to open the port
    printBuildInfo();
    seedEntropy();
    checkProtocolCore();
    startUi();
}

void loop() {
    const uint32_t now = millis();
    if (bothy::ui::shell::running()) bothy::ui::shell::tick(now);
    lv_timer_handler();
    panel.tick(now);
    delay(5);
}
