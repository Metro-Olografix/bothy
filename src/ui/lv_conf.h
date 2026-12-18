/**
 * lv_conf.h — LVGL 8.3.11 configuration shared by the Bothy firmware and the desktop simulator (sim/).
 *
 * Only overrides are listed; everything else takes LVGL's defaults from lv_conf_internal.h.
 *
 * Display: GDEQ031T10 (UC8253) e-paper, 240x320 portrait, 1 bit per pixel.
 * LV_COLOR_DEPTH 1 mirrors LilyGO's own LVGL config for this panel
 * (references/T-Deck-MAX/config/lv_conf.h and examples/Elink_paper/test_lvgl), see docs/04-display-input-audio.md.
 * At depth 1 LVGL thresholds anti-aliasing at 50 %, so what the simulator shows is what the panel gets.
 */
#ifndef LV_CONF_H
#define LV_CONF_H

#include <stdint.h>

/*-------- Colour --------*/
#define LV_COLOR_DEPTH 1
#define LV_COLOR_CHROMA_KEY lv_color_hex(0x00ff00)

/*-------- Memory --------*/
#if defined(ARDUINO)
/* T-Deck Pro: LVGL heap in PSRAM (8 MB QSPI), keeping internal RAM for task stacks and the protocol core.
 * ratspeak's LvMemory.cpp adds a budget on top; TODO(M2): add one once real screen loads are measured. */
#define LV_MEM_CUSTOM 1
#define LV_MEM_CUSTOM_INCLUDE <esp_heap_caps.h>
#define LV_MEM_CUSTOM_ALLOC(size) heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#define LV_MEM_CUSTOM_FREE heap_caps_free
#define LV_MEM_CUSTOM_REALLOC(p, size) heap_caps_realloc(p, size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
#else
/* Simulator: LVGL's built-in pool. */
#define LV_MEM_CUSTOM 0
#define LV_MEM_SIZE (128U * 1024U)
#endif

/*-------- HAL --------*/
/* LVGL renders at most every LV_DISP_DEF_REFR_PERIOD ms. The e-paper refresh policy (src/epd/) batches the
 * resulting frames into panel refreshes, so a short period here only costs CPU, not panel refreshes. Direct mode
 * redraws only what changed (src/ui/EpdFlush.h), so 16 ms is cheap; it was 100 ms, which was up to 0.1 s more
 * between a key and the frame the panel shows (D33, 2026-12-09). */
#define LV_DISP_DEF_REFR_PERIOD 16
#define LV_INDEV_DEF_READ_PERIOD 8
/* 3.1" diagonal, 240x320 → ~129 px/inch (LilyGO uses 130). */
#define LV_DPI_DEF 130

#if defined(ARDUINO)
#define LV_TICK_CUSTOM 1
#define LV_TICK_CUSTOM_INCLUDE "Arduino.h"
#define LV_TICK_CUSTOM_SYS_TIME_EXPR (millis())
#else
#define LV_TICK_CUSTOM 0 /* the simulator calls lv_tick_inc() from its main loop */
#endif

/*-------- Logging --------*/
#define LV_USE_LOG 1
#define LV_LOG_LEVEL LV_LOG_LEVEL_WARN
#define LV_LOG_PRINTF 1

/*-------- Fonts --------*/
#define LV_FONT_MONTSERRAT_12 1
#define LV_FONT_MONTSERRAT_14 1
#define LV_FONT_MONTSERRAT_16 1
#define LV_FONT_MONTSERRAT_20 1
#define LV_FONT_MONTSERRAT_48 0
#define LV_FONT_UNSCII_8 1
#define LV_FONT_UNSCII_16 1
#define LV_FONT_CUSTOM_DECLARE LV_FONT_DECLARE(bothy_ink_body)
#define LV_FONT_DEFAULT &bothy_ink_body

/*-------- Themes --------*/
/* Default theme colours do not survive 1-bit thresholding; Bothy uses the mono theme plus its own styles. */
#define LV_USE_THEME_DEFAULT 0
#define LV_USE_THEME_BASIC 0
#define LV_USE_THEME_MONO 1

/* Neither firmware nor simulator constructs these widget classes. Mono theme
 * otherwise keeps them linked through class references. Bothy's calendar,
 * games, custom keypad, sliders and files remain implemented with retained widgets.
 * Keep dropdown/switch support for the diagnostics snapshot. */
#define LV_USE_ARC 0
#define LV_USE_CANVAS 0
#define LV_USE_ROLLER 0
#define LV_USE_SLIDER 0
#define LV_USE_TABLE 0
#define LV_USE_ANIMIMG 0
#define LV_USE_CALENDAR 0
#define LV_USE_CHART 0
#define LV_USE_COLORWHEEL 0
#define LV_USE_IMGBTN 0
#define LV_USE_KEYBOARD 0
#define LV_USE_LED 0
#define LV_USE_LIST 0
#define LV_USE_MENU 0
#define LV_USE_METER 0
#define LV_USE_MSGBOX 0
#define LV_USE_SPAN 0
#define LV_USE_SPINBOX 0
#define LV_USE_SPINNER 0
#define LV_USE_TABVIEW 0
#define LV_USE_TILEVIEW 0
#define LV_USE_WIN 0

/*-------- Features not needed on e-paper --------*/
#define LV_USE_PERF_MONITOR 0
#define LV_USE_MEM_MONITOR 0
#define LV_USE_GPU_SDL 0

#endif /* LV_CONF_H */
