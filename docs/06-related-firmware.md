# 06 — Related firmware for T-Deck Pro / Max (read for reference)

| Firmware | Stack | Max support | License | Why it matters for Bothy |
|---|---|---|---|---|
| **LilyGO factory** (`Xinyuan-LilyGO/T-Deck-MAX/examples/factory`) | Arduino, LVGL, GxEPD2, TinyGSM, RadioLib, Duktape JS (`glue.cpp`, `data/app.js`) | Yes (official) | repo LICENSE.txt is an MIT text (copyright line reads "Adafruit Industries" — ambiguous; ask before copying large parts) | Reference bring-up for every peripheral, modem power sequence, phone runtime (`phone_runtime.h`: dial/answer/hang-up/snapshot), audio route save/restore, e-paper init |
| **LilyGO examples** (same repo) | Arduino/PlatformIO | Yes | same | WireScan, keypad, XL9555 read/write, Elink_paper (touch/display/black_white_cycle/touch_display_selftest/test_lvgl/GDEQ031T10_Arduino), LoRa send/recv, A7682E/test_AT (+README with AT list), A7670G, ES8311 (playFormSD), motor, battery, BHI260AP, GPS, tf_card, wifi, touch_hyn_core, eng_test |
| **TDeckMax-Reader / CrossPoint** (`ShallowGreen123/TDeckMax-Reader`) | — | Yes | — | E-reader firmware listed in LILYGO Spark (`crosspoint_lilygo_t_deck_max_xxxx.bin`) |
| **Meck** (`pelgraine/Meck`) @ `9606b420` (2026-10-18) | MeshCore v1.11 fork, Arduino | **Yes** (`variants/lilygo_tdeck_max`) | **MIT** (Scott Powell / rippleradios.com) | **Best reference for telephony on this hardware**: `examples/companion_radio/ui-new/ModemManager.cpp` (1545 lines: init, SMS, calls, ringtones, CLCC polling, APN); `variants/lilygo_tdeck_max/{TDeckProMaxBoard.cpp/.h, TCA8418Keyboard.h, DRV2605Haptic.h, CPUPowerManager.h, GPSStreamCounter.h, variant.h, platformio.ini}`. Features: BLE/WiFi companion, SMS & phone app (4G), voice notes over LoRa (Pro audio & Max), alarm clock, lock screen, EPUB reader, web browser & IRC, audiobook player, touch tile home screen (introduced on Max). Self-described "100% vibecoded with Claude AI". Guides: `SMS & Phone App Guide.md`, `Web App Guide.md`, etc. SanDisk microSD recommended; SD card essential. Flash via `flasher.meshcore.io` → Custom Firmware. |
| **MatterMesh OS** (`Rockbase-iot/mattermesh-os` on Gitee, mattermeshos.com) | MeshCore companion-v1.18 | Yes (`tdeck-max/`) | — | Browser installer (Chrome/Edge); bilingual chat UI on e-paper |
| **Ultra** (MeshCore, ripplebiz) | MeshCore | T-Deck, T-Deck Pro, T-Pager, T-Watch, T-Display Pro | — | UX conventions on T-Deck Pro (screen wake = top button on the right edge; shutdown from the home menu) |
| **Meshtastic** | Meshtastic | T-Deck Pro supported (`firmware-t-deck-pro-*.bin`; tested Pro V1.0 2.7.10, V1.1 2.7.13) — Max not listed | GPL-3.0 | Pin/driver hints only; protocol not compatible with Reticulum |
| **MeshCom** (icssw.org) | MeshCom 4.35d | T-Deck Pro | — | Ham-radio mesh; not relevant except as hardware reference |
| **Trail Mate** (`vicliu624/trail-mate`) | own Reticulum/LXMF subset | Unknown | — | See `05` |

Upstream LilyGO repos: `Xinyuan-LilyGO/T-Deck-Pro` (branches `HD-V1-250326` for Pro V1.0, `HD-V2-250915` for Pro V1.1,
`MAX` → now `Xinyuan-LilyGO/T-Deck-MAX`), `Xinyuan-LilyGO/LilyGo-Modem-Series` (A76XX datasheets/docs),
`Xinyuan-LilyGO/T-Deck` (original/Plus).
