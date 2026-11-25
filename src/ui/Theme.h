// Theme — 1-bit e-paper look for Bothy (black ink on white paper, no grey, no animation).
#pragma once

#include "lvgl.h"

namespace bothy::ui::theme {

// Apply the mono theme to `disp` and create the shared styles. Call once after the display driver is registered.
void init(lv_disp_t* disp);

// Plain white screen with no padding/scrollbars; the base for every Bothy screen.
lv_obj_t* createScreen();

inline lv_color_t ink() { return lv_color_black(); }
inline lv_color_t paper() { return lv_color_white(); }

// Fonts. At LV_COLOR_DEPTH 1 glyph anti-aliasing is thresholded, so stick to sizes that stay legible.
extern const lv_font_t* const kFontSmall;   // footers, hints
extern const lv_font_t* const kFontBody;    // default text
extern const lv_font_t* const kFontTitle;   // headings
extern const lv_font_t* const kFontHuge;    // clock

}  // namespace bothy::ui::theme
