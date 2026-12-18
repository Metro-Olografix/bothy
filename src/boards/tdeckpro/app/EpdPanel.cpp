#include "app/EpdPanel.h"

#include "app/PowerManager.h"

#include <Arduino.h>
#include <algorithm>
#include <GxEPD2_BW.h>
#include <SPI.h>
#include <cstring>
#include <freertos/FreeRTOS.h>
#include <freertos/idf_additions.h>
#include <freertos/task.h>
#include <optional>

#include "FrameDiff.h"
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

// The refresh task. Its stack is in PSRAM (internal RAM is the limit with Wi-Fi up, AGENTS.md): it only runs
// GxEPD2's SPI writes, which copy from the frame buffer, and sleeps through the BUSY wait. Priority 2 on the UI's
// core: its few ms of SPI work go ahead of the loop, then it sleeps until the panel is done.
constexpr uint32_t kTaskStack = 4096;
constexpr UBaseType_t kTaskPriority = 2;
constexpr BaseType_t kTaskCore = 1;

// The panel shares SPI with the SX1262 and the SD card (AGENTS.md). A refresh holds the shared lock for its SPI
// transfers but not for the 0.7-1.2 s BUSY wait: GxEPD2 calls this callback outside any transaction while it
// polls BUSY, and the lock is handed back so the radio task can service DIO1 meanwhile. Only the refresh task (and
// begin(), before that task exists) touches it.
std::optional<SharedSPILock> busLock;
void busyYield(const void*) {
    busLock.reset();
    vTaskDelay(pdMS_TO_TICKS(2));
    busLock.emplace();
}
}  // namespace

bool EpdPanel::begin() {
    // Deselect the other devices on the shared bus first (LilyGO prepareSharedSpiBus).
    pinMode(LORA_CS, OUTPUT);
    digitalWrite(LORA_CS, HIGH);
    pinMode(SD_CS, OUTPUT);
    digitalWrite(SD_CS, HIGH);
    SPI.begin(SPI_SCK, SPI_MISO, SPI_MOSI);  // no-op if the mesh already started the bus
    // GxEPD2 1.5.5 init() writes DC and RST before pinMode() (Arduino 3.3 logs an error, seen 2026-12-08).
    pinMode(EPD_CS, OUTPUT);
    digitalWrite(EPD_CS, HIGH);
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
    if (ready_) {
        TaskHandle_t t = nullptr;
        if (xTaskCreatePinnedToCoreWithCaps(taskMain, "epd", kTaskStack, this, kTaskPriority, &t, kTaskCore,
                                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
            Serial.println("[epd] cannot start the refresh task: panel not used");
            ready_ = false;
        }
        task_ = t;
    }
    Serial.printf("[epd] GDEQ031T10 %dx%d %s\n", epd.width(), epd.height(), ready_ ? "ready" : "size mismatch");
    return ready_;
}

void EpdPanel::taskMain(void* self) {
    auto* p = static_cast<EpdPanel*>(self);
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        // Awake for the refresh (0.7 to 1.2 s): the task blocks on BUSY with the panel mid-waveform.
        pm::hold(pm::Hold::Panel, true);
        p->runJob();
        pm::hold(pm::Hold::Panel, false);
        p->busy_.store(false, std::memory_order_release);
    }
}

void EpdPanel::runJob() {
    const Job j = job_;
    const uint32_t t0 = millis();
    busLock.emplace();
    if (j.full) epd.display(false);
    else epd.displayWindow(j.x0, j.y0, uint16_t(j.x1 - j.x0 + 1), uint16_t(j.y1 - j.y0 + 1));
    epd.powerOff();  // panel off between refreshes (docs/03); the image stays
    busLock.reset();
    Serial.printf("[epd] %s refresh %dx%d at (%d,%d) in %lu ms (budget %lu) [total %lu partial, %lu full]\n",
                  j.full ? "full" : "partial", j.x1 - j.x0 + 1, j.y1 - j.y0 + 1, j.x0, j.y0,
                  (unsigned long)(millis() - t0), (unsigned long)(j.full ? kFullMs : kPartialMs),
                  (unsigned long)j.partial_count, (unsigned long)j.full_count);
}

EpdPanel::EpdPanel(int16_t width, int16_t height)
    : w_(width), h_(height), frame_(size_t(width) * height, 0), dispatched_(size_t(width) * height,0),
      policy_([&] {
          epd::EpdRefreshPolicy::Config c;
          c.width = width;
          c.height = height;
          return c;
      }()) {}

void EpdPanel::setFrame(const uint8_t* ink, const epd::Rect& redrawn, uint32_t now_ms) {
    epd::Rect diff;
    if (!have_frame_) {
        diff = epd::Rect{0, 0, int16_t(w_ - 1), int16_t(h_ - 1)};
        have_frame_ = true;
        std::memcpy(frame_.data(), ink, frame_.size());
    } else if (!redrawn.empty()) {
        diff = epd::diffWithin(ink, frame_.data(), w_, redrawn);
        for (int y = diff.y1; y <= diff.y2 && !diff.empty(); ++y)
            std::memcpy(&frame_[size_t(y) * w_ + diff.x1], &ink[size_t(y) * w_ + diff.x1], size_t(diff.x2 - diff.x1 + 1));
    }
    policy_.markDirty(diff, now_ms);
}

void EpdPanel::tick(uint32_t now_ms) {
    if (busy(now_ms)) return;
    if (have_frame_ && policy_.pending() && !policy_.explicitFullPending())
        policy_.reconcile(epd::diffWithin(frame_.data(),dispatched_.data(),w_,policy_.pendingArea()));
    const epd::RefreshRequest r = policy_.poll(now_ms, false);
    if (r.kind != epd::RefreshKind::None) start(r, now_ms);
}

void EpdPanel::start(const epd::RefreshRequest& r, uint32_t now_ms) {
    const bool full = r.kind == epd::RefreshKind::Full;
    const int16_t x0 = full ? 0 : int16_t(r.area.x1 & ~7), y0 = full ? 0 : r.area.y1;
    const int16_t x1 = full ? w_-1 : int16_t(std::min<int>(w_-1,r.area.x2|7)), y1 = full ? h_-1 : r.area.y2;
    for(int y=y0;y<=y1;++y)
        std::memcpy(&dispatched_[size_t(y)*w_+x0],&frame_[size_t(y)*w_+x0],size_t(x1-x0+1));
    if (!ready_) {  // no panel: keep the policy honest with the budgets
        busy_until_ = now_ms + (full ? kFullMs : kPartialMs);
        busy_timed_ = true;
        return;
    }
    // The task is idle (tick() only starts a refresh when the panel is free), so the frame buffer is the loop's.
    for (int16_t y = y0; y <= y1; ++y)
        for (int16_t x = x0; x <= x1; ++x)
            epd.drawPixel(x, y, frame_[size_t(y) * w_ + x] ? GxEPD_BLACK : GxEPD_WHITE);
    job_ = Job{full, x0, y0, x1, y1, policy_.partialCount(), policy_.fullCount()};
    busy_.store(true, std::memory_order_release);
    xTaskNotifyGive(static_cast<TaskHandle_t>(task_));
}

}  // namespace bothy::fw
