#include "app/EpdPanel.h"

#include <Arduino.h>
#include <cstring>

namespace bothy::fw {
namespace {
// GxEPD2_310_GDEQ031T10 wait budgets (references/T-Deck-MAX/lib/GxEPD2/src/gdeq/GxEPD2_310_GDEQ031T10.h, docs/04).
constexpr uint32_t kPartialMs = 700;
constexpr uint32_t kFullMs = 1100;
}  // namespace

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
    busy_until_ = now_ms + (full ? kFullMs : kPartialMs);
    // TODO(M0/M2): push frame_ inside r.area to GxEPD2 (partial or full) under SharedSPILock.
    Serial.printf("[epd] %s refresh %dx%d at (%d,%d) [total %lu partial, %lu full] (no panel driver yet)\n",
                  full ? "full" : "partial", r.area.x2 - r.area.x1 + 1, r.area.y2 - r.area.y1 + 1, r.area.x1,
                  r.area.y1, (unsigned long)policy_.partialCount(), (unsigned long)policy_.fullCount());
}

}  // namespace bothy::fw
