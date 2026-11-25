// BootScreen — the splash shown while Bothy brings up its hardware.
//
// Layout (240x320 portrait): bothy house illustration, "bothyOS" wordmark, one square per boot stage, the current
// stage name, the latest warning, and the firmware version.
//
// E-paper notes: every call below changes only a small area, which the refresh policy turns into a partial refresh
// of ~700 ms. Stages that finish faster than that are merged into one refresh, so boot code may report every
// stage without slowing boot down. Call these only from the task that runs lv_timer_handler().
#pragma once

#include <cstdint>

namespace bothy::ui::boot {

enum class StageResult : uint8_t { Ok, Failed };

constexpr uint8_t kMaxStages = 10;

// Build and load the boot screen. `labels` (and the strings they point to) must stay valid until finish().
void show(const char* const* labels, uint8_t count, const char* version);

// Stage `index` started: its square becomes a ring and its label is shown.
void stageBegin(uint8_t index);

// Stage `index` finished. On Failed the square gets a cross and `detail` (e.g. "no SD card") is shown as a warning.
void stageEnd(uint8_t index, StageResult result, const char* detail = nullptr);

// All stages done: shows "Ready" (or the number of warnings). The caller then loads the next screen.
void finish();

// Number of stages that reported Failed since show().
uint8_t failedCount();

}  // namespace bothy::ui::boot
