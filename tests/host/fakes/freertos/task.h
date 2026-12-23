// The hub's connect task: created here, run by the test with fake::runTask(). It "suspends" by throwing.
#pragma once
#include "freertos/FreeRTOS.h"

struct FakeTask { void (*fn)(void*); void* arg; bool suspended; };
using TaskHandle_t = FakeTask*;
enum eTaskState { eRunning, eSuspended };
struct FakeSuspend {};

namespace fake {
inline FakeTask task{};
inline void runTask() {
    if (!task.fn || task.suspended) return;
    try { task.fn(task.arg); } catch (const FakeSuspend&) { task.suspended = true; }
}
}  // namespace fake

inline TaskHandle_t xTaskGetCurrentTaskHandle() { return nullptr; }
inline BaseType_t xPortGetCoreID() { return 0; }
inline BaseType_t xTaskGetAffinity(TaskHandle_t) { return 0; }
inline eTaskState eTaskGetState(TaskHandle_t t) { return t->suspended ? eSuspended : eRunning; }
inline BaseType_t xTaskCreatePinnedToCore(void (*fn)(void*), const char*, uint32_t, void* arg, int, TaskHandle_t* out,
                                          BaseType_t) {
    fake::task = {fn, arg, false};
    *out = &fake::task;
    return pdPASS;
}
inline void vTaskDelete(TaskHandle_t t) { *t = {}; }
inline void vTaskDelay(int) {}
[[noreturn]] inline void vTaskSuspend(TaskHandle_t) { throw FakeSuspend{}; }
