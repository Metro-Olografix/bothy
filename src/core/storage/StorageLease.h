#pragma once

#include "runtime/TaskOwner.h"
#include "storage/CaptureQuiet.h"
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>
#include <atomic>
#include <utility>

namespace handheld::storage {

// Only MessageStore's storage executor registers this task. No protocol, UI or
// configuration ownership changes when the storage adapters use this assertion.
inline std::atomic<TaskHandle_t> workerTask{nullptr};
inline bool isWorker() {
    const auto worker = workerTask.load(std::memory_order_acquire);
    return worker && worker == xTaskGetCurrentTaskHandle();
}
inline void assertOwner() { if (!isWorker()) handheld::assertDeviceOwner(); }
inline bool bindWorker() {
    const auto current = xTaskGetCurrentTaskHandle();
    TaskHandle_t expected = nullptr;
    const bool bound = workerTask.compare_exchange_strong(expected, current) || expected == current;
    configASSERT(bound);
    return bound;
}
inline void clearWorker() { workerTask.store(nullptr, std::memory_order_release); }

// Filesystem transaction ordering is separate from the SPI bus. The registered
// worker may wait for an explicit owner history lease; owner calls only try and
// defer. File/SPI primitives keep their much shorter bus critical sections.
class StorageLease {
public:
    explicit StorageLease(bool acquire = true) { if (acquire) tryAcquire(); }
    ~StorageLease() { release(); }
    StorageLease(const StorageLease&) = delete;
    StorageLease& operator=(const StorageLease&) = delete;
    StorageLease(StorageLease&& other) noexcept : _held(other._held) { other._held = false; }
    StorageLease& operator=(StorageLease&& other) noexcept {
        if (this != &other) { release(); _held = other._held; other._held = false; }
        return *this;
    }
    // Initialize on the setup owner, before constructing any storage worker.
    static bool initialize() {
        handheld::assertDeviceOwner();
        // BOTHY: a binary semaphore with its own owner/recursion tracking, not a FreeRTOS mutex. The worker holds
        // this lease for a whole job (a pending scan is ~10 s), and FreeRTOS only drops an inherited priority once a
        // task holds no mutex at all: when the Wi-Fi task (priority 23) waited a moment for the flash lock under it,
        // the worker kept priority 23 until the job ended, the UI loop and the idle task on its core starved and the
        // task watchdog fired on most boots (measured 2026-12-09). Nobody ever blocks on the lease except the worker
        // itself (owners only try), so priority inheritance on it protected nothing.
        if (!_mutex) {
            _mutex = xSemaphoreCreateBinary();
            if (_mutex) xSemaphoreGive(_mutex);
        }
        return _mutex != nullptr;
    }
    bool tryAcquire() {
        assertOwner();
        if (_held) return true;
        const bool worker=isWorker();
        do {
            if (!take(worker ? portMAX_DELAY : 0)) return false;
            if (_depth || CaptureQuiet::enter()) {
                ++_depth;_held=true;return true;
            }
            give();
            // Accepted executor jobs retain their queue credits while capture
            // runs. Owner calls defer normally; nested in-flight work can finish.
            if (worker) vTaskDelay(1);
        } while (worker);
        return false;
    }
    bool held() const { return _held; }
    void release() {
        if (_held) {
            if (!--_depth) CaptureQuiet::leave();
            give(); _held = false;
        }
    }
private:
    // Recursive take/give on the binary semaphore: only the holder can see itself as owner.
    static bool take(TickType_t timeout) {
        const TaskHandle_t me = xTaskGetCurrentTaskHandle();
        if (_owner.load(std::memory_order_acquire) == me) { ++_recursion; return true; }
        if (!_mutex || xSemaphoreTake(_mutex, timeout) != pdTRUE) return false;
        _owner.store(me, std::memory_order_release); _recursion = 1;
        return true;
    }
    static void give() {
        if (--_recursion) return;
        _owner.store(nullptr, std::memory_order_release);
        xSemaphoreGive(_mutex);
    }
    inline static SemaphoreHandle_t _mutex = nullptr;
    inline static std::atomic<TaskHandle_t> _owner{nullptr};
    inline static unsigned _recursion = 0; // Protected by the lease.
    inline static unsigned _depth = 0; // Protected by the lease.
    bool _held = false;
};

} // namespace handheld::storage
