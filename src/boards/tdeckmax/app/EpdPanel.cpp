#include "app/EpdPanel.h"

#include <Arduino.h>
#include <GxEPD2_BW.h>
#include <SPI.h>
#include <cstring>
#include <optional>

#include "config/BoardConfig.h"
#include "hal/SharedSPIBus.h"

namespace bothy::fw {
namespace {
// Measured on the device 2026-12-08 (test_epd, docs/04); GxEPD2 budgets are 700 / 1100.
constexpr uint32_t kPartialMs = 705;
constexpr uint32_t kFullMs = 1207;
// Full-frame buffer (page height = HEIGHT), constructed like LilyGO examples/Elink_paper/test_lvgl.
GxEPD2_BW<GxEPD2_310_GDEQ031T10, GxEPD2_310_GDEQ031T10::HEIGHT> epd(
    GxEPD2_310_GDEQ031T10(EPD_CS, EPD_DC, EPD_RST, EPD_BUSY));

// The panel shares SPI with the SX1262 and the SD card (CLAUDE.md). A refresh holds the shared lock for its SPI
// transfers but not for the 0.7-1.2 s BUSY wait: GxEPD2 calls this callback outside any transaction while it
// polls BUSY, and the lock is handed back so the radio task can service DIO1 meanwhile.
std::optional<SharedSPILock> busLock;
void (*whileBusy)() = nullptr;
void busyYield(const void*) {
    if (whileBusy) whileBusy();
    busLock.reset();
    vTaskDelay(pdMS_TO_TICKS(2));
    busLock.emplace();
}
}  // namespace

void EpdPanel::setWhileBusy(void (*fn)()) { whileBusy = fn; }

bool EpdPanel::begin() {
    // Deselect the other devices on the shared bus first (LilyGO prepareSharedSpiBus).
    pinMode(LORA_CS, OUTPUT);
    digitalWrite(LORA_CS, HIGH);
    pinMode(SD_CS, OUTPUT);
    digitalWrite(SD_CS, HIGH);
    SPI.begin(SPI_SCK, SPI_MISO, SPI_MOSI);  // no-op if the mesh already started the bus
    // GxEPD2 1.5.5 init() writes DC and RST before pinMode() (Arduino 3.3 logs an error, seen 2026-12-08).
    pinMode(EPD_DC, OUTPUT);
    digitalWrite(EPD_DC, HIGH);
    pinMode(EPD_RST, OUTPUT);
    digitalWrite(EPD_RST, HIGH);
    busLock.emplace();
    epd.init(115200, false, 2, false);
    epd.epd2.setBusyCallback(busyYield);
    epd.setRotation(0);
    busLock.reset();
    ready_ = epd.width() == w_ && epd.height() == h_;
    Serial.printf("[epd] GDEQ031T10 %dx%d %s\n", epd.width(), epd.height(), ready_ ? "ready" : "size mismatch");
    return ready_;
}

EpdPanel::EpdPanel(int16_t width, int16_t height)
    : w_(width), h_(height), frame_(size_t(width) * height, 0),
      policy_([&] {
          epd::EpdRefreshPolicy::Config c;
          c.width = width;
          c.height = height;
          return c;
      }()) {}

void EpdPanel::setFrame(const uint8_t* ink, uint32_t now_ms) {
    epd::Rect diff;
    if (!have_frame_) {
        diff = epd::Rect{0, 0, int16_t(w_ - 1), int16_t(h_ - 1)};
        have_frame_ = true;
    } else {
        for (int y = 0; y < h_; ++y) {
            const uint8_t* a = &ink[size_t(y) * w_];
            const uint8_t* b = &frame_[size_t(y) * w_];
            for (int x = 0; x < w_; ++x)
                if (a[x] != b[x]) diff.join(epd::Rect{int16_t(x), int16_t(y), int16_t(x), int16_t(y)});
        }
    }
    std::memcpy(frame_.data(), ink, frame_.size());
    policy_.markDirty(diff, now_ms);
}

void EpdPanel::tick(uint32_t now_ms) {
    const bool busy = int32_t(busy_until_ - now_ms) > 0;
    const epd::RefreshRequest r = policy_.poll(now_ms, busy);
    if (r.kind != epd::RefreshKind::None) start(r, now_ms);
}

void EpdPanel::start(const epd::RefreshRequest& r, uint32_t now_ms) {
    const bool full = r.kind == epd::RefreshKind::Full;
    const int16_t x0 = full ? 0 : r.area.x1, y0 = full ? 0 : r.area.y1;
    const int16_t x1 = full ? w_ - 1 : r.area.x2, y1 = full ? h_ - 1 : r.area.y2;
    if (!ready_) {  // no panel: keep the policy honest with the budgets
        busy_until_ = now_ms + (full ? kFullMs : kPartialMs);
        return;
    }
    for (int16_t y = y0; y <= y1; ++y)
        for (int16_t x = x0; x <= x1; ++x)
            epd.drawPixel(x, y, frame_[size_t(y) * w_ + x] ? GxEPD_BLACK : GxEPD_WHITE);
    const uint32_t t0 = millis();
    busLock.emplace();
    if (full) epd.display(false);
    else epd.displayWindow(x0, y0, uint16_t(x1 - x0 + 1), uint16_t(y1 - y0 + 1));
    epd.powerOff();  // panel off between refreshes (docs/03); the image stays
    busLock.reset();
    busy_until_ = 0;  // GxEPD2 returned after BUSY dropped
    Serial.printf("[epd] %s refresh %dx%d at (%d,%d) in %lu ms (budget %lu) [total %lu partial, %lu full]\n",
                  full ? "full" : "partial", x1 - x0 + 1, y1 - y0 + 1, x0, y0, (unsigned long)(millis() - t0),
                  (unsigned long)(full ? kFullMs : kPartialMs), (unsigned long)policy_.partialCount(),
                  (unsigned long)policy_.fullCount());
}

}  // namespace bothy::fw
