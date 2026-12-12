#include "ServiceRunner.h"
#include "ServiceWake.h"
#include "PassProfile.h"
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <esp_timer.h>
#if !defined(RSCARDPUTER)
namespace handheld {
bool ServiceRunner::start() {
    _started = true;
#if DEVICE_SERVICE_TASK
    _threaded = xTaskCreatePinnedToCore(task, "device-service", 24 * 1024,
                                      this, 1, nullptr, 0) == pdPASS;
    if (_threaded) {
        Serial.println("[SERVICE] Dedicated network/storage task started");
        return true;
    }
    Serial.println("[SERVICE] Task allocation failed; cooperative recovery mode");
    _service.notice("Service task unavailable; cooperative recovery mode");
#endif
    _service.bindOwner();
    return true;
}
// Bothy (docs/03 plan step 3, D38): ratspeak ran a pass every millisecond. Now the task waits between passes:
//   - 1 ms, as before, while a command from the UI is queued or running, and for the first minute after boot;
//   - otherwise the wait the board asked for with serviceQuietMs(): 10 ms (the pace the protocol and radio pass
//     always had) while anything is in progress, up to 100 ms when the node only listens. Timers (announces,
//     retries, table expiry) lose nothing at that granularity.
// The radio's DIO1 interrupt and a command from the UI end the wait at once (ServiceWake.h). A pass costs 1 to
// 3 ms of CPU even when nothing happens (measured 2026-12-12), so a spell at the 1 ms pace after every received
// frame kept the CPU busy for a quarter of a second each time: a wake now runs one pass and returns to the pace
// the state asks for.
// The pass durations are only counted (console `power`): an idle pass often takes 3 ms or more (radio SPI, the
// shared bus), so the duration cannot tell work from waiting.
namespace {
// A semaphore of its own, not a task notification: drivers the task blocks in may use the notification slot.
SemaphoreHandle_t serviceWakeSem = nullptr;
constexpr uint32_t kBootFastMs = 60000, kLongPassMs = 3;
uint32_t quietMs = 10;                           // written by the service task only
volatile uint16_t quietWhy = 0;
volatile uint32_t paceCount = 0, paceLong = 0, paceMax = 0, paceBusyUs = 0, paceNetUs = 0, paceProtoUs = 0,
                  paceProtoCount = 0;
}

void servicePaceNet(uint32_t net_us, uint32_t proto_us, bool proto_ran) {
    paceNetUs = paceNetUs + net_us;
    paceProtoUs = paceProtoUs + proto_us;
    if (proto_ran) paceProtoCount = paceProtoCount + 1;
}

void serviceWake() {
    if (serviceWakeSem) xSemaphoreGive(serviceWakeSem);
}

void IRAM_ATTR serviceWakeFromIsr() {
    if (!serviceWakeSem) return;
    BaseType_t higher = pdFALSE;
    xSemaphoreGiveFromISR(serviceWakeSem, &higher);
    if (higher == pdTRUE) portYIELD_FROM_ISR();
}

void serviceQuietMs(uint32_t ms, uint16_t why) {
    quietMs = ms < 1 ? 1 : ms;
    quietWhy = quietWhy | why;
}

ServicePace servicePace() {
    ServicePace p;
    p.passes = paceCount;
    p.long_passes = paceLong;
    p.max_ms = paceMax;
    p.quiet_ms = quietMs;
    p.quiet_why = quietWhy;
    quietWhy = 0;
    p.busy_us = paceBusyUs;
    p.net_us = paceNetUs;
    p.proto_us = paceProtoUs;
    p.proto_passes = paceProtoCount;
    paceCount = paceLong = paceMax = paceBusyUs = paceNetUs = paceProtoUs = paceProtoCount = 0;
    return p;
}

void ServiceRunner::task(void* context) {
    auto& self = *static_cast<ServiceRunner*>(context);
    self._service.bindOwner();
    serviceWakeSem = xSemaphoreCreateBinary();
    uint32_t fastUntil = millis() + kBootFastMs;
    for (;;) {
        const uint32_t t0 = millis();
        const int64_t us0 = esp_timer_get_time();
        self._service.tick();
        paceBusyUs = paceBusyUs + uint32_t(esp_timer_get_time() - us0);
        const uint32_t now = millis(), took = now - t0;
        paceCount = paceCount + 1;
        if (took > paceMax) paceMax = took;
        if (took >= kLongPassMs) paceLong = paceLong + 1;
        const auto& mailbox = self._service.mailbox();
        const bool busy = mailbox.normalWorkPending() || mailbox.lifecyclePending() || int32_t(fastUntil - now) > 0;
        const TickType_t wait = pdMS_TO_TICKS(busy ? 1 : quietMs);
        if (!serviceWakeSem) vTaskDelay(wait);
        else xSemaphoreTake(serviceWakeSem, wait);
    }
}
} // namespace handheld
#endif

#if BOTHY_PASS_PROFILE
namespace handheld::profile {
volatile uint32_t us[Count] = {};
volatile uint32_t calls[Count] = {};
int64_t nowUs() { return esp_timer_get_time(); }
void print() {
    static const char* const kNames[Count] = {
        "store lifecycle", "store poll", "sends", "network other", "storage writes", "rrc commands", "settings",
        "history", "poll rest", "pump (radio, rns tick)", "path responses", "propagation", "lxmf", "links", "rrc",
        "voice", "memos", "resources", "ratchets", "keymap", "node flush", "hub flush", "status refresh",
        "pump: lora loop", "pump: interface facts", "pump: rns tick", "pump: stamps", "pump: drain outbound",
        "status: backend", "status: messages", "status: storage", "status: identity", "status: nodes",
        "status: publish"};
    for (int i = 0; i < Count; ++i) {
        if (calls[i]) Serial.printf("[pwr]   %-24s %8lu us in %6lu calls (%lu us each)\n", kNames[i],
                                    (unsigned long)us[i], (unsigned long)calls[i], (unsigned long)(us[i] / calls[i]));
        us[i] = 0;
        calls[i] = 0;
    }
}
}  // namespace handheld::profile
#endif
