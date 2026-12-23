# 04 — Display, input, audio, haptics, GNSS

## E-paper: GDEQ031T10 (UC8253 controller), 3.1", 320×240 (used as 240×320 portrait)

- LilyGO instantiates: `GxEPD2_BW<GxEPD2_310_GDEQ031T10, GxEPD2_310_GDEQ031T10::HEIGHT> display(GxEPD2_310_GDEQ031T10(BOARD_EPD_CS, BOARD_EPD_DC, BOARD_EPD_RST, BOARD_EPD_BUSY));`
  (comment in factory code: "GDEQ031T10 240x320, UC8253, (no inking, backside mark KEGMO 3100)").
- GxEPD2 driver constants (`lib/GxEPD2/src/gdeq/GxEPD2_310_GDEQ031T10.h`): `hasPartialUpdate = true`,
  `hasFastPartialUpdate = true`, `power_on_time = 50 ms`, `power_off_time = 50 ms`,
  **`full_refresh_time = 1100 ms`, `partial_refresh_time = 700 ms`** (these are wait budgets; actual times may be shorter).
  **Measured on the device 2026-12-08** (`test_epd`, whole 240x320 window for full, small window for partial): partial
  **705 ms** every time (GxEPD2 `_Update_Part` 647 ms + `_PowerOn` 43 ms + SPI), full **1207 ms** (`_Update_Full`
  1010 ms + `_PowerOn` 43 ms). The first full refresh after `init()` takes **2350 ms** (GxEPD2 runs two full updates
  the first time). So the real times are slightly *above* the budgets, not below. The BUSY wait dominates; SPI is ~15 ms.
- LVGL: LilyGO repo ships **lvgl 8.3.11** and an `Elink_paper/test_lvgl` example (1-bit images via `LV_COLOR_DEPTH 1/8`);
  ratspeak-handheld also uses **lvgl 8.3.11** → same major/minor. Use a 1-bit (or 8-bit grey → threshold) flush to the
  GxEPD2 framebuffer and a refresh policy (partial for small areas, periodic full refresh for ghosting).
- Front light: PWM on **GPIO41** (`BOARD_EPD_BL`).
- **Typing** (D33, 2026-12-09; it replaced the word-at-a-time hold of 2026-12-08): while keys go into a text field
  the settle time drops to 30 ms, so the panel refreshes as soon as it is free and shows every key typed meanwhile
  (a few letters every ~0.75 s). The wear full refresh, and the full refresh a big changed area would get (often
  just the status bar plus the text field), wait until no key has come for 2.5 s (`EpdRefreshPolicy::typing`, host
  tests in `sim/tests`).
- **LVGL direct mode** (2026-12-09): LVGL redraws only the invalidated areas into one screen-sized buffer, and the
  flush copies and diffs only those (`src/ui/EpdFlush.h`, `src/epd/FrameDiff.h`). With `full_refresh` it redrew and
  diffed all 76,800 pixels for every typed letter. `LV_DISP_DEF_REFR_PERIOD` is 30 ms (was 100).
- **Taps wait for the picture** (`src/ui/TouchGate.h`, 2026-12-24): after a change of page, dialog or layout, a press
  that begins before the panel has shown the result is ignored until the finger lifts (at most 4 s); it was aimed at
  the old page. New data does not rebuild a page under a finger. Keys and touch keys are not gated. On-screen Send,
  Save and Back go through the keyboard's queue (`InputQueue::action`), so they act after the letters typed before.
  A lock, a call or a dialog in between puts the waiting letters into the draft and drops the button. A BOOT scroll
  and a chat list that moved count as a change of layout.
- **Conversations** (`src/ui/ChatList`, 2026-12-24) keep the reader's place: only a reader at the bottom follows new
  messages, a delivery mark changes in place, and BOOT pages through the stored history (8 messages at a time).
  A message that comes while the reader is at older ones buzzes and stays unread, in threads and rooms, until they
  scroll or page down to the newest.
- **Boot screen** (2026-12-08): the panel and LVGL start right after the XL9555, before the other peripherals, and
  `src/ui/BootScreen` shows each stage (keyboard & touch, mesh, modem); a stage is drawn before it blocks.
- Refreshes run in their own task (`epd`, stack in PSRAM, D33, 2026-12-09). Before that a refresh **blocked the UI
  loop** for its BUSY wait (0.7-1.5 s): keys beyond the TCA8418's 10-event FIFO (5 presses) were lost, and the
  voice-note heartbeat had to be fed from GxEPD2's busy callback. The loop now hands over one refresh at a time and
  keeps running; the keyboard is drained by its own task (`kbd`, 64-key queue, `hal/Keyboard`): every 10 ms until
  2026-12-12, since then when the TCA8418's INT (GPIO15) goes low, with a look every 250 ms and the 10 ms poll as
  the fallback if the line turns out not to work (`03` "What changed on 2026-12-12", `09` Q30).
- Other e-paper libs mentioned around T-Deck Pro: `bb_epaper` (listed in LilyGO T-Deck-Pro README as "frustration-free
  e-paper library"). LovyanGFX (used by ratspeak for ST7789) does not target UC8253 as far as known — plan on GxEPD2.

### Shared SPI bus (verified)

E-paper, microSD and SX1262 share SCK 36 / MOSI 33 (MISO 47 for SD and LoRa).
GxEPD2 wraps each write in `beginTransaction()/endTransaction()` and waits on BUSY **outside** the transaction
(`_waitWhileBusy` polls the BUSY pin with `delay(1)`/`yield()`, and supports a `_busy_callback` hook). So the bus is
free during the long refresh; LoRa uses its own DIO1 IRQ line.
Implementation rule: one mutex for the bus (ratspeak already has `src/core/hal/SharedSPIBus.{h,cpp}` with
`SharedSPILock` RAII + wait/hold stats). Arduino-ESP32 `SPIClass` also locks internally unless HAL locks are disabled.
Use the GxEPD2 busy callback to yield to other tasks.

## Touch: CST66xx / CST3530 on the unit (I2C 0x1A, INT GPIO12, RST XL9555 P07)

Identified 2026-12-08 (`09` Q1): CST66xx family, 3 touch keys, 240 x 320; driver `src/boards/tdeckmax/hal/Touch`
(protocol of LilyGO's `hyn_cst66xx.c`). Earlier research: see `01`, the chip could be either; LilyGO `HynTouch` library and `touch_hyn_core` example. Meck describes the Max as
"CST328 capacitive touch + 3 capacitive buttons" (the three touch keys under the screen: heart / circle / send icons in
LilyGO renders).

**Touch keys** (2026-12-08): configurable in Settings > Touch keys (back, home, main action, page down/up, Messages,
Mesh, sync, lock, voice note, nothing); defaults heart = back, circle = home / app list, send = main action. Back /
Home / Main action keep their meaning on every screen (answer, unlock, acknowledge use the key set to Main action).
The physical order of the controller's key ids 0..2 is Q9.

## Side buttons: RST and BOOT (confirmed 2026-12-08)

The two side buttons are **RST** (chip reset, not readable) and **BOOT** (GPIO0). There are no volume keys. After
boot GPIO0 is an ordinary input (active LOW, internal pull-up): Bothy pages the screen with it, short press = down,
hold 600 ms = up, also inside a modal list (`shell::scrollPage`).

## Keyboard: TCA8418 (I2C 0x34, INT GPIO15, RST XL9555 P11, backlight PWM GPIO42)

BlackBerry-style QWERTY with alt/sym/shift layers (key legends visible in LilyGO renders: numbers on QWERTY row via alt,
symbols via sym). Libraries: Adafruit TCA8418 (in LilyGO lib), Meck has `variants/lilygo_tdeck_max/TCA8418Keyboard.h`
with a keymap — reuse it. *Different from T-Deck Plus* (ESP32-C3 keyboard over I2C 0x55 + trackball) → ratspeak's
`boards/tdeck/hal/Keyboard.*` and `Trackball.*` cannot be reused as-is. The Max has **no trackball**: navigation =
touch + keys.

## Audio

Two independent audio paths share one loudspeaker:

| Path | Mic | Output | Selection |
|---|---|---|---|
| Modem (calls) | Dedicated MEMS mic → A7682E MICP/MICN | A7682E SPK1P/N → RS2257 → NS4150B amp → speaker | XL9555 P12 **HIGH**, P06 HIGH |
| ESP32 (ES8311 codec: notifications, voice messages) | MIC-4103 analog mic → ES8311 MIC1P/N | ES8311 OUTP/N → RS2257 → amp → speaker | XL9555 P12 **LOW**, P06 HIGH |

Notes:
- A headphone connector (U23, "耳机") is on the OUTP/OUTN net after the switch (schematic p.8).
- LilyGO README: "The sound is too weak → set XL9555 IO06 HIGH to enable the power amplifier."
- LilyGO libs: `esp_codec_dev` and `ESP8266Audio` (WAV playback from SD example `ES8311/playFormSD`).
- ratspeak-handheld voice messages (≤15 s, compact codec; Opus clips not playable on handhelds) use an ES7210 path on
  T-Deck Plus. **Ported 2026-12-08:** Bothy's ES8311 `AudioDevice` (section "ES8311 on the device" below) runs the
  Codec2 voice-note pipeline (D21).
- I2S pin naming caveat (ASDOUT/DSDIN) in `01`.

## Haptics: DRV2605 — DRV2605L on the unit (I2C 0x5A, enable XL9555 P05). Bothy: `hal/Haptics` (2026-12-08). Adafruit_DRV2605 lib in LilyGO repo; Meck has `DRV2605Haptic.h`.

## GNSS: u-blox MIA-M10Q (UART: MCU RX GPIO2, MCU TX GPIO16, PPS GPIO1, power XL9555 P02)

TinyGPSPlus used by LilyGO. ratspeak has `GPSManager`/`NMEAParser`. Meck uses GPS time as clock (no RTC on Pro/Max).

## IMU: BHI260AP (I2C 0x28, INT GPIO21, 1.8 V rail XL9555 P03). SensorLib (lewisxhe) in LilyGO repo.


## ES8311 on the device (2026-12-08)

Voice-note UI fixes (2026-12-08 evening): takes ended at once with "Recording stopped" because the memo worker
(`src/core/voice/VoiceWorker.cpp`) stops when the UI heartbeat is older than 1 s and the e-paper refresh that starts a
take blocks the UI longer; the heartbeat is now kept alive during refreshes. The controller's `Saving` phase keeps
the panel as it is, the thread no longer redraws every second while recording, and memo errors show as toasts.

Voice notes with Wi-Fi up (2026-12-09; the owner saw takes stop after 2-3 s). Four causes, all in
`src/core/voice/VoiceWorker.cpp` and the firmware glue, each found in the console log:
- **Not enough memory**: the worker needs 32 KB of task stack plus a 32 KB floor of internal RAM. With Wi-Fi connected
  only 34 KB were free. `config/sdkconfig.defaults` now turns off Wi-Fi's IRAM speed-ups and sends allocations of 4 KB
  and up to PSRAM (internal free with Wi-Fi up: ~90 KB). The stack is reserved once at boot (static, 32 KB): the heap
  had the bytes but no 33 KB block (largest 31.7 KB). Internal free afterwards: ~56 KB, worst seen ~35 KB.
  Since 2026-12-12 light sleep takes another 13.9 KB of internal RAM at boot (`03` "Light sleep in the firmware"):
  a voice note with Wi-Fi and the hub up has to be tried again (`09` Q33).
- **Heartbeat wrap**: the age was `uint32(now) - heartbeat` across two cores; a newer heartbeat made it ~4e9 ms. Now
  signed and clamped at 0.
- **Heartbeat during start-up**: the keep-alive during refreshes only ran in the recording phases, but the worker
  already waits for it while the UI still shows Idle and redraws the thread. It now follows the open memo view, and
  is also refreshed after each LVGL render.
- **"Audio processing too slow"**: ratspeak's 80 ms per-frame encode budget (one frame 81.8 ms). The Max buffers
  240 ms of capture and reports real overruns, so the budget is 200 ms here.
Result: takes of 3.7, 10.2 and 11.6 s recorded and discarded back to back with Wi-Fi and the hub up.

- I2S on `I2S_NUM_0`, 16 kHz, MCLK = 256 x fs, one direction at a time; ESP32 TX on GPIO40, RX on GPIO17 (LilyGO's
  mapping, confirmed by recording: `09` Q7). The microphone sits on the **left** slot; the right slot reads 0.
- With the IDF 5.5 channel driver in mono RX the S3 still filled the buffer with both slots (twice the data rate:
  100 reads of 20 ms took 999 ms), so capture is configured stereo and keeps the left slot.
- Register contract: ratspeak's T-Pager ES8311 sequence (same codec). Speaker = XL9555 P12 LOW + P06 HIGH, only while
  playing.
