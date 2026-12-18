// Theme — 1-bit e-paper look for Bothy (black ink on white paper, no grey, no animation).
#pragma once

#include "lvgl.h"
#include <cstdint>

namespace bothy::ui::theme {

// Apply the mono theme to `disp` and create the shared styles. Call once after the display driver is registered.
void init(lv_disp_t* disp);

// Plain white screen with no padding/scrollbars; the base for every Bothy screen.
lv_obj_t* createScreen();

inline lv_color_t ink() { return lv_color_black(); }
inline lv_color_t paper() { return lv_color_white(); }

// Four pre-baked native 1-bit font packs. Stable role pointer addresses allow
// existing LVGL styles to follow a pack switch without runtime rasterization.
enum class FontRole : uint8_t { Small, Body, Emphasis, Title, Clock };
constexpr uint8_t kFontPackCount=4, kFontSizeCount=3;
const char* fontPackName(uint8_t pack);
const char* fontSizeName(uint8_t size);
const lv_font_t* fontFor(uint8_t pack, FontRole role, uint8_t size=1);
uint8_t selectedFontPack();
uint8_t selectedFontSize();
void selectFontPack(uint8_t pack, uint8_t size=1);

extern const lv_font_t* const kFontStatus; // constrained rail
extern const lv_font_t* const kFontKey; // constrained keyboard
extern const lv_font_t* const kFontSmall;   // footers, hints
extern const lv_font_t* const kFontBody;    // default text
extern const lv_font_t* const kFontEmphasis; // bold native-pixel strike
extern const lv_font_t* const kFontIcons; // original 32px pictograms
extern const lv_font_t* const kFontStatusIcons;
extern const lv_font_t* const kFontRadioIcons;
extern const lv_font_t* const kFontTitle;   // headings
extern const lv_font_t* const kFontHuge;    // clock

}  // namespace bothy::ui::theme
