#include "app/PowerManager.h"

#include <Arduino.h>
#include <Preferences.h>
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <driver/gpio.h>
#include <esp_pm.h>
#include <esp_heap_caps.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <hal/gpio_ll.h>

#include "config/BoardConfig.h"
#include "runtime/PassProfile.h"

namespace bothy::fw::pm {
namespace {

constexpr int kCount = int(Hold::Count);
const char* const kNames[kCount] = {"boot", "usb", "modem", "gnss", "panel", "light", "audio", "wifi", "game", "ble", "alert", "utility", "ssh"};

// The floor is 80 MHz. With both cores idle the chip draws 22.0 mA there against 32.9 mA at 240 MHz and 13.2 mA
// at 40 MHz, the XTAL (ESP32-S3 datasheet v2.2, table 5-9), but with a 40 MHz floor the chip never slept on this
// board: the idle task did not try once, core 1 took about 7000 interrupts a second and the CPU sat at 240 MHz
// for 78% of the time (2026-12-12, docs/03 "Bench results"). At 40 MHz APB follows the CPU and ESP-IDF retimes
// flash and PSRAM at every switch (clk_utils.c:33); at 80 MHz neither happens. UART, I2C and LEDC are clocked
// from the XTAL either way. `power floor 40` brings the other floor back for a comparison on the bench.
constexpr int kMaxMhz = 240;
int wantedFloorMhz = 80;

esp_pm_lock_handle_t locks[kCount] = {};
std::atomic<uint16_t> held{0}, seen{0};
bool sleepWanted = true;  // NVS bothy_pwr "sleep"
bool sleepOn = false;     // what esp_pm_configure accepted
uint16_t floorMhz = 240;

// Written by the callbacks only (idle task); each is one 32-bit word, so readers need no lock.
volatile uint32_t sleptTotalMs = 0, sleepCount = 0, sleepTries = 0;
uint32_t sleptRemUs = 0;

// Called by ESP-IDF in the idle task around every automatic light sleep (CONFIG_PM_LIGHT_SLEEP_CALLBACKS,
// pm_impl.c vApplicationSleep). The enter callback runs each time the idle task is allowed to try; the exit
// callback also when the sleep was too short to start or was rejected (slept_us is 0 then).
esp_err_t IRAM_ATTR onSleepEnter(int64_t, void*) {
    sleepTries = sleepTries + 1;
    return ESP_OK;
}
esp_err_t IRAM_ATTR onSleepExit(int64_t slept_us, void*) {
    if (slept_us <= 0) return ESP_OK;
    const uint32_t us = sleptRemUs + uint32_t(slept_us);  // one sleep is far below the 71 minutes of 32 bits
    sleptTotalMs = sleptTotalMs + us / 1000;
    sleptRemUs = us % 1000;
    sleepCount = sleepCount + 1;
    return ESP_OK;
}

bool configure(bool light_sleep) {
    esp_pm_config_t cfg = {};
    cfg.max_freq_mhz = kMaxMhz;
    cfg.min_freq_mhz = wantedFloorMhz;
    cfg.light_sleep_enable = light_sleep;
    const esp_err_t err = esp_pm_configure(&cfg);
    if (err != ESP_OK) {
        Serial.printf("[pwr] esp_pm_configure failed (%d): no clock scaling, no light sleep\n", int(err));
        return false;
    }
    floorMhz = uint16_t(wantedFloorMhz);
    sleepOn = light_sleep;
    return true;
}

}  // namespace

void init() {
    for (int i = 0; i < kCount; ++i)
        if (esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, kNames[i], &locks[i]) != ESP_OK) locks[i] = nullptr;
    Preferences p;
    if (p.begin("bothy_pwr", false)) {  // read-write: no NOT_FOUND error on a fresh device
        sleepWanted = p.getBool("sleep", true);
        p.end();
    }
    hold(Hold::Boot, true);
    hold(Hold::Usb, true);  // until the first look at the charger and the USB host (main.cpp)
    // Why the chip started (esp_reset_reason: 1 power on, 3 software, 4 panic, 5/6/7 watchdogs, 9 brownout): a
    // restart nobody asked for is the first thing to know when light sleep is suspected.
    Serial.printf("[pwr] reset reason %d\n", int(esp_reset_reason()));
}

void begin() {
    // CONFIG_PM_SLP_DISABLE_GPIO isolates every pin during light sleep (docs/03). These keep their level and
    // pull-ups instead: the outputs a peripheral must not see floating, the I2C bus and the wake pins.
    static const uint8_t kKept[] = {
        LORA_CS, LORA_RST, EPD_CS, EPD_DC, EPD_RST, SD_CS, SPI_SCK, SPI_MOSI, MODEM_DTR, EPD_FRONTLIGHT_PWM,
        KB_BACKLIGHT_PWM, I2C_SDA, I2C_SCL, LORA_IRQ, KB_INT, TOUCH_INT, BOOT_BUTTON, MODEM_RI, IMU_INT,
    };
    for (const uint8_t pin : kKept) gpio_sleep_sel_dis(gpio_num_t(pin));
    esp_sleep_enable_gpio_wakeup();

    esp_pm_sleep_cbs_register_config_t cbs = {};
    cbs.enter_cb = onSleepEnter;
    cbs.exit_cb = onSleepExit;
    if (esp_pm_light_sleep_register_cbs(&cbs) != ESP_OK) Serial.println("[pwr] sleep callbacks not registered");

    // Light sleep allocates the buffers that save the CPU and the cache tags (CONFIG_PM_POWER_DOWN_CPU_IN_LIGHT_SLEEP,
    // CONFIG_PM_RESTORE_CACHE_TAGMEM_AFTER_LIGHT_SLEEP) from internal RAM, the scarce one (docs/04).
    const size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    configure(sleepWanted);
    Serial.printf("[pwr] CPU clock %u to %d MHz, light sleep %s (%u bytes of internal RAM)\n", unsigned(floorMhz),
                  kMaxMhz, sleepOn ? "on" : sleepWanted ? "FAILED" : "off (console: power sleep on)",
                  unsigned(before - heap_caps_get_free_size(MALLOC_CAP_INTERNAL)));
}

void hold(Hold why, bool on) {
    const int i = int(why);
    if (i < 0 || i >= kCount) return;
    const uint16_t bit = uint16_t(1u << i);
    if (on) {
        seen.fetch_or(bit);
        if (!(held.fetch_or(bit) & bit) && locks[i]) esp_pm_lock_acquire(locks[i]);
    } else if ((held.fetch_and(uint16_t(~bit)) & bit) && locks[i]) {
        esp_pm_lock_release(locks[i]);
    }
}

uint16_t holds() { return held.load(); }

uint16_t holdsSeen() { return uint16_t(seen.exchange(held.load()) | held.load()); }

const char* names(uint16_t mask, char* buf, size_t size) {
    size_t n = 0;
    if (size) buf[0] = 0;
    for (int i = 0; i < kCount && n + 1 < size; ++i)
        if (mask & (1u << i)) n += size_t(snprintf(buf + n, size - n, "%s%s", n ? "+" : "", kNames[i]));
    if (!n && size > 1) snprintf(buf, size, "-");
    return buf;
}

void setLightSleep(bool on, bool save) {
    sleepWanted = on;
    if (save) {
        Preferences p;
        if (p.begin("bothy_pwr", false)) {
            p.putBool("sleep", on);
            p.end();
        }
    }
    configure(on);
}

bool lightSleep() { return sleepOn; }
uint16_t cpuFloorMhz() { return floorMhz; }
void setCpuFloor(uint16_t mhz) {
    wantedFloorMhz = mhz == 80 ? 80 : 40;
    configure(sleepWanted);
}
uint32_t sleptMs() { return sleptTotalMs; }
uint32_t sleeps() { return sleepCount; }

void printWhyAwake() {
    handheld::profile::print();  // development builds with BOTHY_PASS_PROFILE: the service pass by phase
    Serial.printf("[pwr] wake pins (active level): DIO1 %d (1), keyboard INT %d (0), touch INT %d (0), BOOT %d (0), "
                  "RI %d (0)\n",
                  digitalRead(LORA_IRQ), digitalRead(KB_INT), digitalRead(TOUCH_INT), digitalRead(BOOT_BUTTON),
                  digitalRead(MODEM_RI));
    const int64_t next = esp_timer_get_next_alarm_for_wake_up() - esp_timer_get_time();
    Serial.printf("[pwr] next esp_timer alarm in %lld us; the idle task tried to sleep %lu times, slept %lu times\n",
                  (long long)next, (unsigned long)sleepTries, (unsigned long)sleepCount);
    char* text = nullptr;
    size_t size = 0;
    FILE* f = open_memstream(&text, &size);
    if (!f) return;
    esp_pm_dump_locks(f);
    fclose(f);
    for (char* line = text; line && *line;) {
        char* end = strchr(line, '\n');
        if (end) *end = 0;
        if (*line) Serial.printf("[pwr] %s\n", line);
        line = end ? end + 1 : nullptr;
    }
    free(text);
}

void printTasks(uint32_t window_ms) {
#if CONFIG_FREERTOS_USE_TRACE_FACILITY && CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS
    constexpr UBaseType_t kMax = 48;
    auto* before = static_cast<TaskStatus_t*>(heap_caps_malloc(2 * kMax * sizeof(TaskStatus_t), MALLOC_CAP_SPIRAM));
    if (!before) return;
    auto* after = before + kMax;
    uint32_t t0 = 0, t1 = 0;
    const UBaseType_t n0 = uxTaskGetSystemState(before, kMax, &t0);
    delay(window_ms);
    const UBaseType_t n1 = uxTaskGetSystemState(after, kMax, &t1);
    Serial.printf("[pwr] CPU time per task over %lu ms (priority, core, us):\n", (unsigned long)window_ms);
    for (UBaseType_t i = 0; i < n1; ++i) {
        uint32_t was = 0;
        for (UBaseType_t k = 0; k < n0; ++k)
            if (before[k].xTaskNumber == after[i].xTaskNumber) was = before[k].ulRunTimeCounter;
        const uint32_t ran = after[i].ulRunTimeCounter - was;
        if (ran) Serial.printf("[pwr]   %-16s %2u %2d %8lu\n", after[i].pcTaskName, unsigned(after[i].uxCurrentPriority),
                               int(xTaskGetCoreID(after[i].xHandle)), (unsigned long)ran);
    }
    heap_caps_free(before);
#else
    (void)window_ms;
    Serial.println("[pwr] not in this build (CONFIG_FREERTOS_USE_TRACE_FACILITY)");
#endif
}

void trySleep(uint32_t ms) {
    Serial.printf("[pwr] forcing one light sleep of %lu ms\n", (unsigned long)ms);
    Serial.flush();
    esp_sleep_enable_timer_wakeup(uint64_t(ms) * 1000);
    const int64_t t0 = esp_timer_get_time();
    const esp_err_t err = esp_light_sleep_start();
    const int64_t took = esp_timer_get_time() - t0;
    const int cause = int(esp_sleep_get_wakeup_cause());
    delay(300);  // the USB console needs a moment after a sleep
    Serial.printf("[pwr] light sleep returned 0x%x after %lld us, wake cause %d (4 timer, 7 GPIO)\n", unsigned(err),
                  (long long)took, cause);
    printWhyAwake();
}

void wakeAttach(uint8_t pin, bool active_high, void (*handler)()) {
    // Arduino's wake-enabled level modes (esp32-hal-gpio.c:240-244): gpio_set_intr_type with the level,
    // gpio_wakeup_enable with the same level, then the handler.
    attachInterrupt(pin, handler, active_high ? ONHIGH_WE : ONLOW_WE);
}

// gpio_ll_intr_disable is an inline register write (hal/gpio_ll.h): nothing outside IRAM is called.
void IRAM_ATTR maskFromIsr(uint8_t pin) { gpio_ll_intr_disable(&GPIO, pin); }

void rearm(uint8_t pin) { gpio_intr_enable(gpio_num_t(pin)); }

void keepInSleep(uint8_t pin, bool keep) {
    if (keep) gpio_sleep_sel_dis(gpio_num_t(pin));
    else gpio_sleep_sel_en(gpio_num_t(pin));
}

void wakeDetach(uint8_t pin) {
    detachInterrupt(pin);
    gpio_wakeup_disable(gpio_num_t(pin));
}

}  // namespace bothy::fw::pm
