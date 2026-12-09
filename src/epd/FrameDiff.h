// FrameDiff — bounding box of the pixels that differ between two ink masks, inside one area.
//
// Standard C++ only (no LVGL, no Arduino): the firmware's EpdPanel and the simulator's EpdPanelSim share it. LVGL
// runs in direct mode and only redraws what changed (src/ui/EpdFlush.h), so the diff only looks at that area; rows
// are compared with memcmp first, which skips the unchanged ones without a per-pixel loop.
#pragma once

#include <cstdint>
#include <cstring>

#include "EpdRefreshPolicy.h"

namespace bothy::epd {

// `a` and `b` are w-wide masks, one byte per pixel. `within` must lie inside the frame.
inline Rect diffWithin(const uint8_t* a, const uint8_t* b, int w, const Rect& within) {
    Rect d;
    if (within.empty()) return d;
    const int x1 = within.x1, x2 = within.x2, n = x2 - x1 + 1;
    for (int y = within.y1; y <= within.y2; ++y) {
        const uint8_t* ra = a + size_t(y) * w;
        const uint8_t* rb = b + size_t(y) * w;
        if (std::memcmp(ra + x1, rb + x1, size_t(n)) == 0) continue;
        int l = x1, r = x2;
        while (ra[l] == rb[l]) ++l;
        while (ra[r] == rb[r]) --r;
        d.join(Rect{int16_t(l), int16_t(y), int16_t(r), int16_t(y)});
    }
    return d;
}

}  // namespace bothy::epd
