// EpdFlush — LVGL's direct-mode flush into the e-paper ink mask. Shared by the firmware (main.cpp) and the simulator.
//
// Until 2026-12-09 LVGL ran with full_refresh = 1 and redrew all 240x320 pixels for every change, a typed letter
// included; the flush then converted and diffed the whole frame. In direct mode LVGL draws only the invalidated
// areas, at their screen coordinates, into one screen-sized buffer that keeps the rest of the frame. LVGL 8.3 hands
// flush_cb the whole screen as its area in this mode, so the areas that were redrawn are read from the display being
// refreshed (its invalidated-area list is still valid while flushing).
#pragma once

#include <lvgl.h>

#include <cstdint>

#include "../epd/EpdRefreshPolicy.h"
#include "DisplayPolarity.h"

namespace bothy::ui {

// Copies the redrawn areas from LVGL's buffer into `ink` (one byte per pixel, 1 = ink) and returns their bounding
// box. Call it from flush_cb when lv_disp_flush_is_last() is true.
inline epd::Rect copyRedrawnAreas(const lv_color_t* buf, uint8_t* ink, int w, int h) {
    epd::Rect all;
    lv_disp_t* d = _lv_refr_get_disp_refreshing();
    if (!d) return all;
    for (uint16_t i = 0; i < d->inv_p; ++i) {
        if (d->inv_area_joined[i]) continue;
        const lv_area_t& a = d->inv_areas[i];
        const int x1 = a.x1 < 0 ? 0 : a.x1, y1 = a.y1 < 0 ? 0 : a.y1;
        const int x2 = a.x2 >= w ? w - 1 : a.x2, y2 = a.y2 >= h ? h - 1 : a.y2;
        if (x2 < x1 || y2 < y1) continue;
        for (int y = y1; y <= y2; ++y) {
            const lv_color_t* src = buf + size_t(y) * w;
            uint8_t* dst = ink + size_t(y) * w;
            for (int x = x1; x <= x2; ++x) dst[x] = physicalInk(src[x].full,displayInverted);  // depth 1: full == 1 is white (paper)
        }
        all.join(epd::Rect{int16_t(x1), int16_t(y1), int16_t(x2), int16_t(y2)});
    }
    return all;
}

}  // namespace bothy::ui
