# AGENTS.md — Bothy firmware

You are working on **Bothy**, a custom firmware for the **LilyGO T-Deck Max (H807)**: ESP32-S3 handheld with 3.1"
e-paper touch display, QWERTY keyboard, SX1262 LoRa, SIMCom A7682E LTE Cat-1 modem, GNSS, ES8311 audio, haptics.
It was born in Metro Olografix's **Abruzzo Off-Grid** project (Reticulum and LoRa experiments, `docs/00`); keep that
credit visible in the README and the brand assets.

Bothy has two jobs:
1. **Reticulum/LXMF node** that joins the owner's Reticulum mesh network (Metro Olografix's, Abruzzo Off-Grid) over LoRa, and over LTE through the modem.
2. **Phone substitute** when out, **over Reticulum** (D24, 2026-12-08): messages are LXMF, voice is voice notes (D21)
   and later live calls (LXST, D22). The A7682E is a **data link only** (PPP over CMUX, `docs/14-lte-data.md` option
   B); cellular calls/SMS are frozen behind a feature flag that is off. The 112 call that D24 kept is **off for now**
   behind its own flag (D39, 2026-12-10).

Never route user data through the modem's own TLS/HTTP stacks. Wi-Fi is back (D29: station, off by default, uplink priority in Settings). **Still deferred** (D1): apps / messenger gateway
(`docs/15-apps-and-messengers.md`); keep their UI behind feature flags that are off.

Owner decisions are in `docs/16-decision-log.md` (D1–D51); the plan is `docs/10-roadmap.md` (Phase A without hardware,
then M0–M5, then phase C). Add a row to `16` for every new owner decision.

Everything researched before this repo existed lives in `docs/`. Read `docs/00-project-brief.md` first, then the doc
for the area you are touching. Upstream code and datasheets are fetched with `scripts/fetch-references.sh` into
`references/` (git-ignored).

## Ground rules

- **Never type a pin, I2C address, TCXO voltage or AT command from memory.** Take it from `docs/01-hardware-tdeck-max.md`
  / `docs/02-modem-a7682e.md`, and when in doubt from `references/T-Deck-MAX/lib/TDeckMaxBoard/src/TDeckMaxBoard.h`,
  the schematic PDF, or the SIMCom AT manual text in `references/_txt/`. Cite the source in a code comment.
- Facts marked *inferred*, *estimate* or listed in `docs/09-bringup-and-test-plan.md` → "Open questions" are **not**
  verified. Do not build hard assumptions on them; add a TODO and a runtime check instead.
- Keep `docs/` current: when hardware testing confirms or refutes something, update the relevant doc in the same change.
- Do not commit SIMCom/LilyGO PDFs or other third-party binaries into this repo (licensing). Reference them.
- Respect upstream licenses (see `docs/12-sources.md`, `THIRD_PARTY_NOTICES.md`). The **Reticulum License** applies to
  `protocol/`, `src/core/` and the Rust core (MIT + no-harm + no-AI-training-dataset clauses) — keep `LICENSE` and
  `NOTICE`. GxEPD2 is GPL-3.0, incompatible with those clauses for distribution: the repository is public as source only and
  no firmware binary is published until the e-paper driver is replaced (D36, revisits D4).
- Never add `Co-Authored-By` or any AI attribution to commits or PRs (owner instruction).
- Commits are signed (1Password SSH key; the owner approves each signature). The unsigned commits of 2026-12-08 were
  re-signed the same evening (rebase, content unchanged).
- Ask the owner before: changing the LoRa frequency plan/TX power defaults, writing modem NV settings
  (`AT*PROD`, IMS XML updates, `AT+IPREX`, `AT+CNMP` saved modes), or any destructive flash/erase operation.

## Hardware facts that bite (summary — details in docs)

- **PSRAM is QSPI**: `board_build.arduino.memory_type = qio_qspi`. ratspeak's T-Deck Plus env uses `qio_opi` → wrong here.
  GPIO33–37 are used by peripherals, which is only possible with QSPI PSRAM.
- **XL9555 (I2C 0x20) gates power and routing**: LoRa power P01, LoRa antenna P04 (HIGH = internal), modem rail P00,
  modem PWRKEY P10, audio route P12 (HIGH = modem, LOW = ES8311), amp P06, touch reset P07, keyboard reset P11,
  GPS P02, IMU 1.8 V P03, haptics P05. Initialise the expander **before** touching LoRa, touch, keyboard or modem.
  Its INT pin is not connected.
- **Shared I2C across tasks** (SDA 13, SCL 14; UI loop, `kbd`, modem and service tasks): Arduino 3.3's `Wire` lock does
  not cover `Wire.read()` nor the byte count, so every Wire user holds `hal::I2cGuard` (`hal/I2cBus.h`) for the whole
  transaction (2026-12-09: without it the fuel gauge got 0-1 bytes at boot once the keyboard had its own task).
- **Shared SPI** (SCK 36, MOSI 33, MISO 47): e-paper (CS 34), microSD (CS 48), SX1262 (CS 3). Every SPI access goes
  through one mutex (ratspeak `SharedSPILock`). GxEPD2 waits on BUSY outside the transaction — use its busy callback to yield.
- **SX1262**: CS 3, RST 4, DIO1/IRQ 5, BUSY 6; **TCXO on DIO3 at 2.4 V**; DIO2 as RF switch; current limit 140 mA.
  (ratspeak T-Deck Plus uses 1.8 V TCXO — do not copy.) Region EU868. Reticulum nodes need continuous RX.
- **Modem UART**: `Serial1`, `begin(115200, SERIAL_8N1, rx=11, tx=10)`; RI = GPIO7, DTR = GPIO8 (through a 1.8 V level
  shifter). Power-up: P10 LOW, P00 HIGH, wait 1.5 s, try `AT`; if silent pulse PWRKEY (P10 HIGH 1.1 s). Off: `AT+CPOF`.
- **Modem sleep**: `AT+CSCLK=1` + DTR HIGH → ~2 mA LTE sleep, still receives calls/SMS; RI pulses LOW (SMS 120 ms; call 5.9 s
  repeating). Pull DTR LOW before talking to it — on **every** CMUX DLCI: asleep it ignores input but still sends
  URCs; hold DTR LOW for the whole PPP session (`Modem::holdAwake`). CSCLK/CFGRI/CURCD are not saved — set them after every modem boot
  (`AT+CFGRI=1`, so every URC pulses RI).
- **RI (GPIO7) floats when the modem rail is off** (level shifter unpowered): use `INPUT_PULLUP` and disable RI wake
  while the modem is off (measured 2026-12-08, `docs/02`).
- **Calls are speakerphone only** (no earpiece): `AT+CSDVC=3`; set P12 HIGH + P06 HIGH during calls, restore afterwards.
  With D24 this path is used for 112 only (cellular calls/SMS frozen, `BOTHY_CELLULAR=0`), and D39 switches 112
  off too for now (`BOTHY_EMERGENCY_CALL=0`).
  Calls have their own MEMS mic wired to the modem; the ESP32 does not process call audio.
- **Modem policy during testing** (D14, D15, D17): no SIM PIN; never write `AT+CNMP` (automatic mode stays); store each
  SMS on SD, then delete it from the SIM; clock from network time, replaced by GNSS time when there is a fix.
- **E-paper** GDEQ031T10 (UC8253) via GxEPD2: measured 705 ms partial / 1207 ms full (2026-12-08). Batch updates; while
  typing the panel streams: it refreshes as soon as it is free, with the keys typed meanwhile (D33,
  `EpdRefreshPolicy::typing`). Refreshes run in the `epd` task and the keyboard is read by the `kbd` task: the UI
  loop never waits for the panel. LVGL runs in direct mode (`src/ui/EpdFlush.h`). Front light PWM GPIO41, keyboard backlight PWM GPIO42.
- Touch is the **CST66xx** family (CST3530; I2C 0x1A, INT 12; identified 2026-12-08, `hal/Touch`); charger may be
  **SY6970 (0x6A) or BQ25896 (0x6B)** (this unit: SY6970). Haptics: DRV2605L (0x5A, P05).
- The two side buttons are RST (hardware reset) and BOOT (GPIO0): BOOT scrolls pages (short = down, hold = up).
  The power button is on the +Z long side: `KEY1` shorts the SY6970's QON pin to ground and goes nowhere else
  (schematic p.1, read 2026-12-10), and the charger has no register for QON, so the firmware cannot read it.
  There are no volume keys. Power off / restart: app list > Power (BATFET_DIS on the charger; not on USB).
  The three touch keys are configurable (Settings > Touch keys, NVS `bothy_ui` tk0-tk2).
- Voice notes: ratspeak's memo worker stops a take when the UI heartbeat is older than 1 s; the UI loop feeds it while
  a memo is in the foreground (an e-paper refresh no longer blocks the loop since D33).
  Internal RAM is the limit with Wi-Fi up: the voice task's 32 KB stack is reserved at boot, Wi-Fi IRAM opts are off
  and allocations of 4 KB+ go to PSRAM (`config/sdkconfig.defaults`, `docs/04`, 2026-12-09).
- GNSS (u-blox MIA-M10Q, UART2 38400, P02): **powered on demand** (D38, `src/power/GnssPolicy.h`: clock sync at boot, daily refresh, `gps on`; location opt-in keeps it on). NMEA verified; first fix 2026-12-09 with a weak sky view (4 satellites, clock set).
  The clock does not wait for a fix (D35): until it is synchronized, `GPSManager` polls UBX-NAV-TIMEUTC every 5 s
  (`src/core/hal/UbxTime.h`) and trusts it with validTOW, validWKN, validUTC and accuracy < 1 s. The status bar shows
  the satellites in use (`GPS 4 sat`, `GPS 7 fix` with a position) from `mesh::gnss()`, polled every 10 s by `FirmwareBackend`.
- Wake GPIOs (all RTC-capable): LoRa DIO1 5, modem RI 7, keyboard INT 15, touch INT 12, IMU INT 21, BOOT 0. All but
  the IMU are level interrupts that wake the chip from light sleep (`pm::wakeAttach`): the handler masks its pin,
  the task arms it again once the level is gone (`docs/03` "Wake pins"). Never attach a plain edge interrupt to one.
- SIM (nano, inferred) shares a tray with the microSD → handle SD removal gracefully.

## Architecture direction (agreed)

- Base (D23): a **standalone repo** that vendors what it uses from ratspeak-handheld 2e91b8ed: `protocol/` (C ABI
  crate around the Rust `rsReticulumLite`/`rsLXMFLite` core, SMALL profile) and `src/core/` (C++ runtime), both under
  the Reticulum License with ratspeak's `NOTICE`. ratspeak's UI, other boards, launcher and vendor tree are gone;
  ratspeak-handheld is readable in `references/`. The Rust core is **rebuilt from source without rsLXST** (D3). Voice
  notes are back with upstream Codec2 (LGPL, D21) and run on the device; LXST calls are on hold (D22). The M1 spike
  (2026-12-08) chose `src/core`'s runtime: `src/boards/tdeckmax/app/Mesh.*` is the glue ratspeak kept in
  `LvglApplication.cpp`.
- Toolchain (D2): **pioarduino 55.03.x, `framework = arduino, espidf`** (Arduino 3.3 / ESP-IDF 5.5), not ratspeak's
  espressif32@6.7.0. Proven by roadmap step A2 before other firmware code.
- **Never burn eFuses** (D7): no Secure Boot, flash encryption or eFuse key blocks; `espefuse` only read-only. **Strong
  encryption is deferred until everything else is tested (D13):** no boot passphrase, no encrypted stores and no lock
  with real effect yet; phone and mesh both start at boot. Keep the entropy fix (`bootloader_random_enable` window for
  key generation). `docs/13-security.md` is the design for that later phase C.
- LoRa defaults (D9): 868.000 MHz, BW 125 kHz, SF 8, CR 4/5, +22 dBm (owner's choice, above the EU sub-band limit).
  Other networks are profiles in `src/net/LoraProfile.h` (D46; 40C3 = 869.475 MHz, 125 kHz, SF 7, CR 4/5), chosen in
  Settings > Interfaces > LoRa > Network, where they can also be typed by hand.
- Bothy uses **its own** NVS namespaces and SD paths (`bothy_*`, `/bothy/...`); never reuse `ratdeck_*`.
- **Telephony module** (`app/Telephony`) = one FreeRTOS task owning UART1, RI and DTR; state machine
  off → booting → registering → idle(sleep) → incoming/outgoing/active (+ no_sim, error); SMS store on SD; events to
  the UI via a queue; owns the CMUX and the data DLCI (D24).
  Reference implementations: Meck `examples/companion_radio/ui-new/ModemManager.cpp` (MIT) and LilyGO
  `examples/factory/factory.ino`. Name things `modem_*`, not `a7682e_*` (an A7670G board variant exists).
- Power manager (`app/PowerManager`, `docs/03-power-and-sleep.md`): CPU clock 80 to 240 MHz and automatic light
  sleep since 2026-12-12 (D42; 95 mW at rest on the bench against 248 mW before, `03` "Bench results"; the long battery run is still to do). The chip sleeps whenever every task is blocked, so **a task must wait for an event,
  never poll** (the service task waits up to 100 ms, the UI loop 250 ms, `kbd` and `modem` for their interrupt), and
  whatever needs the chip awake takes a named hold with `pm::hold` (USB, modem awake, GNSS on, panel refresh, a
  light on, a voice note, Wi-Fi): bytes on a UART are lost in light sleep and PWM stops. A pin that must keep its
  level in sleep is listed in `PowerManager::begin` (`gpio_sleep_sel_dis`); the others are isolated.
  D38: no feature lost to save power; LoRa + LTE first; power diagnostics in `/bothy/power/log.csv` (`app/PowerLog`,
  what is on and off at each moment, how much the chip slept and what kept it awake, never message content).
- LTE data (D24): the modem task owns CMUX; one DLC carries AT (status, registration, 112, the D14 SMS sweep), one
  carries PPP into lwIP. Data is on demand by default (`docs/14` §5: a held-open socket keeps the modem awake). A
  Reticulum TCP client interface runs over it to the owner's transport node.

## Build and flash

- PlatformIO. Envs `tdeckmax` (dev, default) and `tdeckmax_release` in `[tdeckmax_base]` of `platformio.ini`, plus the
  bring-up envs. Nothing else is built.
- The Bothy envs are `framework = arduino, espidf`, so **`build_src_filter` is ignored**: `src/CMakeLists.txt` picks the
  sources from `BOTHY_TARGET` (passed in `board_build.cmake_extra_args`). sdkconfig changes go in
  `config/sdkconfig.defaults` (+ `.dev` / `.release`); `sdkconfig.<env>` is generated and git-ignored. Arduino's managed
  components are trimmed with `custom_component_remove`; `dependencies.lock` is committed.
- Env name `tdeckmax`. Typical: `pio run -e tdeckmax`, `pio run -e tdeckmax -t upload`, `pio device monitor -b 115200`.
- If upload fails: download mode = hold BOOT, tap RST (back of the device), release BOOT.
- Capture a bring-up run: `~/.platformio/penv/bin/python scripts/capture-serial.py [--seconds N] [--send TEXT@SEC]`
  (resets, follows the USB port across resets, opens with DTR high: without DTR the S3 ignores host input).
- Do **not** use ratspeak's prebuilt `libratspeak_protocol.a`: it contains rsLXST code (verified 2026-11-25; removed from
  the tree). Bothy's core: `scripts/fetch-core-sources.sh` (sources into `third_party/`, pinned, no rsLXST), then
  `protocol/build-xtensa-bothy.sh` (esp toolchain 1.95.0.0 from espup, SMALL profile, reproducible) →
  `protocol/prebuilt/bothy-xtensa-esp32s3/`, hashes in its `PROVENANCE.txt`. `src/CMakeLists.txt` links it.
  Host tests of the core: `cd protocol && cargo +system test` (rustup is installed with Fedora's Rust linked as
  `system`; the crate's `rust-toolchain.toml` asks for 1.87.0, which is not installed).
- Bring-up test envs (A5): `test_boot`, `test_i2c_scan`, `test_xl9555`, `test_kbd`, `test_epd`, `test_touch`, `test_sd`,
  `test_lora`, `test_modem`, sources in `src/bringup/<env>/`; expected output per env in `docs/09` "Bring-up envs".
  The XL9555 driver is shared with the firmware (`src/boards/tdeckmax/hal/Xl9555.*`).
- Host checks without hardware: `scripts/check-all.sh` (`--quick` skips interop and the bring-up builds). It runs the
  protocol tests (`cargo +system test`), `tests/entropy`, `tests/host` (telephony core, ASan/UBSan with clang), the
  simulator, the firmware envs, `tools/interop/run.sh` (Python RNS/LXMF) and the bring-up envs. Fuzzers:
  `cmake -S tests/host -B tests/host/build-fuzz -DCMAKE_CXX_COMPILER=clang++ -DBOTHY_FUZZ=ON` then
  `tests/host/build-fuzz/fuzz_<pdu|at|cbm|modem> -max_total_time=1800 <corpus copy>` (never fuzz the committed corpus
  directory in place).
- Firmware app modules (`src/boards/tdeckmax/app/`): `Mesh` (src/core runtime: LoRa, identity, LXMF, service task;
  TCP hub over the active uplink), `Telephony` (modem task: UART1/RI/DTR, CMUX, data DLCI dial), `DataLink` (PPP into
  lwIP), `WifiLink` (Wi-Fi station, D29: saved networks, scan; uplink chosen by `src/net/LinkPolicy.h`),
  `RrcBridge` (D31: the core's RRC session onto `model::Rrc`, shown by the Rooms app `src/ui/apps/Rrc.cpp`; owns the history window while a room is open; never connects at boot (D32), room lines notify while a session is open; hubs heard from announces are kept in flash across reboots, D40; 100 stored lines a room and "Clear history" in the room's menu, D41: each line is a file in flash, `src/core/storage/RrcTransactions.inc`; a session goes back into the rooms the user was in, D49),
  `FirmwareBackend` (Backend.h for the UI; drives the LTE data link with `src/net/DataPolicy.h`, on demand by
  default, D25; redials a session that is up but dead with `src/net/LinkWatch.h`, D43), `EpdPanel`. Flags: `BOTHY_CELLULAR` (0, D24: SMS/calls off),
  `BOTHY_EMERGENCY_CALL` (0, D39: no 112 entry in the UI, `dial("112")` refused),
  `BOTHY_LTE_DATA` (1: CMUX at modem boot). USB console: `mesh`, `clock` / `clock set <unix seconds>` (D50: sent by `scripts/set-clock.py` from the PC's clock), `nodes`, `announce`, `stamp` (D44: the stamp of the own announces: held, or how far the search is), `send <hex> <text>`, `hub`,
  `hub <host> <port>` (saved like the Settings page, applied live), `ifac <lora|hub> <network_name> <passphrase>` /
  `ifac <lora|hub> off` (never echoed), `gps`, `gps on` (hold the receiver on for 15 min, D38), `gps off` (end the window now), `gps ubx` (poll the UBX time once; `gps` shows the answer), `power` / `power flush` (battery, what is on, light sleep, the SD power log, D38), `power log [rows]` (the newest rows over USB), `power sleep on|off` (light sleep, saved), `power bench <seconds> [sleep]` (consumption measured over USB: the charger's input is switched off for the run, `docs/03` "Measuring on the bench"), `power floor 40|80`, `touch lp on|off` and `rail imu on|off` (bench comparisons, not saved), `wifi`, `wifi scan`, `wifi on|off`, `wifi add "<name>" <password>` (D29; state and counts only, never echoes names or passwords), `modem` (state only, no number or IMEI) / `modem on|off` (the Settings > Interfaces switch: saved, applied live; off = AT+CPOF and rail off), `lte` (link, data mode, uplink priority, held or not, and why it will not dial), `lte up` / `lte down` (hold /
  release the link through the on-demand policy; `lte up` prints the same reasons), `lte mode off|demand|always` (the Settings > Interfaces > LTE switch: saved, applied live), `apn`, `apn <name>` (NV write: owner only), `audio`, `haptic`, `memo <hash>`, `memo send`, `memo discard`, `rrc` (D31, Reticulum Relay Chat: `rrc hubs`, `rrc connect <hex>`, `rrc list`, `rrc join|leave <room>`, `rrc say <room> <text>`, `rrc off`; `app/RrcConsole.h`, never prints message text),
  `prop` (propagation sync state and the candidate nodes; they are kept in flash across reboots, D34),
  `probe <hex>` (round trip for antenna tests, D37: the route in use stays, path request on every link that is up, logs time,
  hops, the link of the reply and its RSSI/SNR), `antenna internal|external` (test only, the saved setting is untouched),
  `inbox`, `read` (the last two print message text: only on the owner's explicit request).
- End-to-end tests on the real device: `tools/e2e/run.sh` (scenarios, needs and firewall in `tools/e2e/README.md`;
  `--self-test` runs without hardware). They use the `dbg` console (`app/DebugConsole`), compiled only into the dev
  env `tdeckmax` (`BOTHY_DEBUG_CONSOLE` in `platformio.ini`; never in `tdeckmax_release`). One-line answers `[dbg]
  {json}`: `dbg state`, `dbg path <hex>`, `dbg reqpath <hex> [fresh]`, `dbg announce`, `dbg send <hex> <bytes>
  <nonce>`, `dbg status <nonce>`, `dbg recv <hex> <nonce>`, `dbg purge <hex> <nonce> <sha256>` (single records, never
  a conversation), `dbg hub <host> <port>` / `dbg hub off` (RAM only, no IFAC: the saved hub and its access code are
  never written while it is on), `dbg reboot` (only once every write is done). They only ever show or delete test
  messages (text starting with `e2e:`): keep it so.
- Settings (D25) are grouped by Reticulum interface: Interfaces (LoRa; LTE with data mode and the hub), Reticulum
  (name, announces, propagation node, Advanced = IFAC/stamps/ratchets, D8), Privacy (radio silence), Security,
  Display, About. Hub, IFAC and policy live in `app/Mesh` `NetSettings` (NVS `bothy_lte`, `bothy_net`); IFAC runs
  in the LoRa/TCP drivers through `src/core/transport/Ifac.h`.
- Tools app (D45, `src/ui/apps/Tools.cpp`, `docs/05` "Tools"): Status (`src/ui/Health.*`), Range test
  (`src/net/RangeTest.h`, through `mesh::probe`), Events (`src/net/NetEvents.h`); SD logs in `/bothy/tools/`
  (`app/ToolsLog`, written by the storage worker). It must stay small and repeat nothing that another page shows. No text field in an event, ever;
  positions only when switched on for that test.
- Module map: `src/modem/` telephony core (portable C++, A6; `ModemCmux` 27.010 decoder for D24), `src/entropy/` key material (A7), `src/net/` LTE data policy (D25), Wi-Fi/LTE uplink policy (D29), network events and range test (D45), header-only, host-tested, `src/ui/` + `src/epd/`
  UI and refresh policy, `src/boards/tdeckmax/` board config, HAL, firmware backend and `compat/NoVoice.cpp` (inert
  live-call stubs, D22), `src/audio/` Codec2 700C adapter for voice notes (library built from `third_party/codec2`
  via `src/audio/codec2.cmake`, D21), `src/core/` ratspeak's runtime (Wi-Fi/TCP and its UI glue removed, D23;
  `voice/` builds the voice-note pipeline, with the Max's own `boards/tdeckmax/audio/AudioDevice.cpp`: the ES8311
  driver, `BOTHY_AUDIO_DEVICE=1`).
- **UI without hardware**: desktop simulator in `sim/` (SDL2 + LVGL 8.3.11, emulated 1-bit e-paper with refresh
  timing). `cmake -S sim -B sim/build && cmake --build sim/build -j && ./sim/build/bothy_sim`. UI code in `src/ui/` and the
  refresh policy in `src/epd/` must stay LVGL/standard-C++ only (no Arduino) so the simulator and firmware share them.
  To check a screen without a window: `--headless --run-ms N --snap-dir DIR` (one BMP per panel refresh). See `sim/README.md`.
  The whole UI (shell + built-in apps in `src/ui/apps/`) talks to services only through `src/ui/Backend.h`; the firmware
  implements it, the simulator uses the scripted `sim/FakeBackend`. Script screens with `--event MS:NAME` (taps, keys, SMS,
  calls…) and `--no-lock`; the default PIN is 1234.

## How to work in this repo

- Before coding a peripheral, open the matching LilyGO example in `references/T-Deck-MAX/examples/` and the Meck
  variant files; mirror their init order.
- Prefer small, verifiable steps that the owner can flash and test; after each step, state exactly what to observe
  on the device (serial log lines, screen content, current draw).
- Log with tags (`[modem]`, `[lora]`, `[epd]`, `[pwr]`) and keep verbose AT tracing behind a flag (AT traffic can contain
  phone numbers and SMS text — never log it by default).
- When something on hardware contradicts the docs, trust the hardware, fix the docs, and note the date.
- Follow `docs/10-roadmap.md` milestones unless the owner says otherwise; acceptance tests are in `docs/09`.
