# 05 — Reticulum on the ESP32-S3: stacks compared and porting plan

No firmware runs Reticulum on the T-Deck Pro as of 2026-11-25. Below: every MCU-side option found, then the
recommended porting path.

## Candidates

### ratspeak-handheld — RECOMMENDED BASE
- Repo: `github.com/ratspeak/ratspeak-handheld` @ `2e91b8ed` (2026-11-21). Release **v2.3.5 beta**.
  Successor of Ratdeck/rsDeck (deprecated). Docs: docs.ratspeak.org (handheld guide, flashing guide).
- **License: "Reticulum License"** (Ratspeak LLC 2026) = MIT text plus two conditions: (1) not used in systems
  designed to purposefully harm humans; (2) not used directly or indirectly to create AI/ML training datasets.
  Keep the notice in all copies. (Bothy as a fork inherits these terms for the forked code.)
- Devices: T-Deck **Plus** (standalone + RNode), T-Pager SX1262 (standalone + RNode), Cardputer Adv (+Cap LoRa-1262),
  Elecrow ThinkNode M9 (standalone). **Not T-Deck Pro/Max.**
- Protocol core: **Rust** (`rsReticulumLite` + `rsLXMFLite`) in `protocol/`, prebuilt static libs
  `protocol/prebuilt/xtensa-esp32s3/{small,micro}/libratspeak_protocol.a` linked via `-lratspeak_protocol`;
  rebuilt with `protocol/build-xtensa.sh` (offline, pinned toolchain, target `xtensa-esp32s3-none-elf`, profile `xtensa`).
  Profiles: SMALL (node state in PSRAM) for tdeck/tpager; MICRO (≤32 KB, internal heap) for cardputer.
  Use **SMALL** for the reference board. Includes ratchets (`RustRatchetStore`, `ratchet_tests.rs`), LXMF (`lxmf.rs`), relay.
- Features: LXMF messaging over LoRa/WiFi, contacts, peer discovery, delivery status, **propagation node support**
  (AUTO/MANUAL node selection, delivery AUTO/ALWAYS, sync every ~30 min on LoRa), **voice messages ≤15 s**
  (T-Deck/T-Pager/Cardputer), SD message store, identity backup, RNode mode (`vendor/rnode_firmware`) over USB/BLE,
  launcher to choose Standalone vs RNode at boot. No live calls, no hub/channels yet.
- Security-relevant findings (code @ 2e91b8ed, checked 2026-11-25, details in `13-security.md` §6–§8): identity key
  stored in **plaintext** on LittleFS and mirrored to NVS; messages plaintext JSON; `esp_random()` used without
  `bootloader_random_enable()` (pseudo-random with RF off); **IFAC implemented in the Rust core but not wired** in
  the firmware; **ratchets always on but never enforced**; unauthenticated USB diagnostic console always compiled;
  no lock screen; no RNS 1.6 destination stamps in the announce builder.
- **License caveat (`NOTICE`): rsLXST (voice memos) is non-commercial, "no derivatives or use outside Ratspeak".**
  `protocol/Cargo.toml` depends on it unconditionally → rebuild the core without LXST for Bothy, or get a licence.
  **Verified 2026-11-25:** the prebuilt `small/libratspeak_protocol.a` contains LXST code (645 strings matching
  `lxst`/`codec2`, e.g. `lxst_embedded::codec2::Codec2PacketCodec`). Owner decision D3: rebuild without LXST.
- Build: PlatformIO, `platform = espressif32@6.7.0`, **framework = arduino**, gnu++17 with exceptions,
  `lovyan03/LovyanGFX@1.1.16`, `lvgl/lvgl@8.3.11`, ArduinoJson 7.4.3; `STORAGE_DEFERRED_IO=1`;
  `DEVICE_SERVICE_TASK=1` (dedicated service task; `*_cooperative` envs for debugging); pre/post scripts in `tools/`
  (`check_build_identity.py`, wifi/hwcdc patches, `merge_firmware.py`). Partitions `partitions/standalone-16mb.csv`.
- Layout: `src/core/` (protocol FFI, reticulum, transport {LoRaInterface, TCPClientInterface, WiFiInterface,
  RnsAutoInterface}, radio {SX1262 own driver, LR1110, presets/timing}, hal {SharedSPIBus, GPSManager, TouchInput,
  NMEAParser}, storage, history, voice, ui, runtime, diagnostics), `src/ui/lvgl` and `src/ui/canvas`,
  `src/boards/<board>/` {main.cpp, config/BoardConfig.h, hal/, input/, audio/, platform/}.
- `BoardConfig.h` contract (T-Deck Plus example): identity/branding macros, `HAS_*` feature flags, persisted NVS/SD
  names (**"NEVER rename — existing user data depends on them"** — give Bothy its own namespaces), radio pins and
  `LORA_HAS_TCXO`, `LORA_DIO2_AS_RF_SWITCH`, `LORA_TCXO_VOLTAGE` (code, e.g. `0x02` = 1.8 V), `LORA_USE_DCDC_REGULATOR`,
  `LORA_OCP_TUNED`, defaults (`LORA_DEFAULT_FREQ/BW/SF/CR/TX_POWER/PREAMBLE`), SPI pins, display, keyboard, I2C, touch.
- Radio defaults: preset **Medium Fast** = BW 250 kHz, SF 9, CR 4/5 (`5`), TX 17 dBm, preamble 18 symbols;
  region Europe EU868 → **868.000 MHz**. Must match the owner's network parameters — confirm with the network.

### microReticulum (C++) — ALTERNATIVE / REFERENCE

Upstream status (RNS README, checked 2026-11-25): one of only two implementations listed under
"Community Implementations" (the other is Reticulum-Go); ratspeak is not listed. See `13-security.md` §8.

- Repo `github.com/attermann/microReticulum` @ `5dd9af9c` (2026-11-10), v0.5.1+. **License Apache-2.0.**
- Library only (not an app). Deps: rweather/Crypto, ArduinoJson, MsgPack. PlatformIO + CMake.
- Implemented: Identity, Destination, Packet, announces, Ed25519/X25519, AES-128/256-CBC, HKDF, HMAC, Fernet tokens,
  Transport (path finding, links, resources), packet proofs, Link, Resource, persistence (microStore Bitcask-style
  path table), IFAC, provisioning, PSRAM allocators (`RNS_PSRAM_ALLOCATOR`, TLSF pools).
- **Not implemented: Ratchets** (parses ratchet announces only), **Channel and Buffer**. **No LXMF** (write your own).
- Interop: `test_interop/` — packet, link lifecycle, request/response, resource transfer: **all PASS vs Python RNS 1.2.9**.
- Divergences from Python reference in v0.5.1: link proof timeouts trigger neighbor probe; UNRESPONSIVE path replacement.
- Apps on top: `microReticulum_Firmware` (RNode firmware fork with a standalone transport node),
  `reticulum-mcu` (WIP LoRa repeater), Pyxis (below), `winter-wren` (small ESP32 project).

### Ratdeck / rsDeck — DEPRECATED
- `github.com/ratspeak/ratdeck` / `ratspeak/rsDeck`, T-Deck Plus only, **AGPL-3.0-or-later**, deprecated in favour of
  ratspeak-handheld. Useful only as history.

### Trail Mate (vicliu624/trail-mate)
- Self-contained Reticulum terminal with a "stable Reticulum/LXMF product subset", **not equivalent to Python RNS**.
- Supports announces, path requests, proofs, links, resources, LXMF delivery; multi-hop forwarding; not a propagation
  server (`service_enabled` false by default).
- Interfaces: one IntegratedLoRaInterface, one AutoInterface, up to three TCPClientInterface, config in
  `/trailmate/reticulum/config.json` on SD. IFAC only on manual TCP (LoRa/Auto IFAC pending). NomadNet browsing limited
  (small static Micron pages, ≤4096 B body, ≤32 links). Audio calls over Wi-Fi only (Sideband/MeshChat profile).
  Device list not confirmed for Pro/Max.

### Pyxis (torlando-tech/pyxis)
- LXMF + LXST client firmware for the original T-Deck on a heavily modified microReticulum fork. "Very much WIP".

### RNode firmware
- Upstream `markqvist/RNode_Firmware` 1.76 added T-Deck support (original T-Deck), also T-Beam Supreme, T3S3, RAK4631.
- Community Edition `liberatedsystems/RNode_Firmware_CE` (GPL-3.0). Neither lists T-Deck Pro/Max.
- RNode mode makes the device a radio for Sideband/MeshChat/rnsd over USB/BLE — not standalone.

### Others (non-MCU or other languages)
Reticulum-rs (BeechatNetworkSystems), reticulum-zig, LXMF-rs (FreeTAKTeam; crates lxmf, lxmf-sdk,
rns-embedded-core/runtime, reticulum-rs-*), "awesome-reticulum" list for more.

## Interop notes for joining the owner's LoRa network

- All nodes on a LoRa segment must share **frequency, bandwidth, spreading factor, coding rate** (TX power need not match).
  Get the network's RNode parameters and set Bothy's defaults accordingly.
- Reticulum on LoRa is **not** interoperable with Meshtastic or MeshCore.
- Python LXMF clients announce ratchets. With ratspeak's Rust core ratchets are supported. With microReticulum (no
  ratchets) you lose forward secrecy, and destinations that **enforce** ratchets would reject you — verify against the
  network's settings before choosing microReticulum.
- **RNS 1.6.2 will drop unstamped announces, path requests and link requests by default** (Bothy: announce and
  path-request stamps are in the C ABI since 2026-11-25; link-request stamps are not yet) (RNS Changelog, 1.6.x
  phased transition). The MCU stack must emit network stamps before the owner's network upgrades.
- (2026-12-08: the owner's network, as heard from the device, uses **no IFAC**; D8 stays the owner's call.)
- If the network uses IFAC (interface access codes) on LoRa, check the stack supports IFAC on the LoRa interface
  (microReticulum: yes; Trail Mate: pending; ratspeak: implemented in rns-lite-core and byte-identical to Python RNS
  1.6.1, but not exposed in the C ABI nor wired in the firmware: `tools/interop` rows IFAC-0..7, 2026-11-25).
- Test early against a real Python `rnsd` + Sideband/NomadNet on the same radio parameters.

## Porting plan: ratspeak-handheld → `src/boards/tdeckpro`

**Update 2026-11-25 (D23):** Bothy is no longer a fork. It keeps `protocol/` and `src/core/` from ratspeak-handheld
2e91b8ed and drops the rest; the steps below remain the plan for the parts Bothy uses.

1. New PlatformIO env `tdeckpro` extending `lvgl16_base`, **`board_build.arduino.memory_type = qio_qspi`**,
   flash QIO 80 MHz, `-DBOTHY_TDECKPRO=1`, `DISPLAY_WIDTH=240`, `DISPLAY_HEIGHT=320` (portrait) — decide orientation,
   `build_src_filter = +<core/> +<ui/lvgl/> +<boards/tdeckpro/>`, `${protocol_small.build_flags}`, `DEVICE_SERVICE_TASK=1`.
   Add `GxEPD2` (version shipped in LilyGO repo or upstream), XL9555 driver (LilyGO uses `ExtensionIOXL9555` from
   SensorLib), Adafruit TCA8418, Adafruit DRV2605, BQ27220 and XPowersLib/SY6970 driver, HynTouch.
2. `config/BoardConfig.h`: Bothy identity + **new NVS/SD namespaces** (e.g. `bothy_id`, `/bothy/...`);
   SX1262 pins CS 3, IRQ 5, RST 4, BUSY 6; `LORA_HAS_TCXO true`, **TCXO 2.4 V** (find the ratspeak code for 2.4 V —
   SX126x `SetDIO3AsTCXOCtrl` voltage codes: 0x00 1.6 V, 0x01 1.7 V, 0x02 1.8 V, 0x03 2.2 V, 0x04 2.4 V, 0x05 2.7 V,
   0x06 3.0 V, 0x07 3.3 V — verify against the SX1262 datasheet), `LORA_DIO2_AS_RF_SWITCH true`, OCP for 140 mA,
   EU868 defaults; SPI 36/47/33; I2C 13/14.
3. `hal/Power`: XL9555 bring-up **first** (LoRa rail P01 HIGH, LORA_SEL P04 HIGH, touch/keyboard reset release,
   GPS/IMU rails as needed), battery via BQ27220, charger detect 0x6A/0x6B.
4. `hal/Display`: LVGL flush → GxEPD2 1-bit buffer, refresh policy, `SharedSPILock` around transfers, busy callback.
5. `hal/Keyboard`: TCA8418 + keymap (start from Meck `TCA8418Keyboard.h`); no trackball → focus navigation by keys
   and touch; map the 3 touch keys (done: configurable, Settings > Touch keys, 2026-12-08).
6. `audio/`: ES8311 (I2S pins in `01`), AUDIO_SEL LOW + amp P06 for notifications and voice messages.
7. New **telephony module** (not in ratspeak): modem manager task owning UART1 + RI/DTR, state machine
   (off → booting → registering → idle/sleep → incoming/outgoing/active), SMS store on SD, UI screens (dialer, call,
   SMS threads), audio route switching. (Built as `app/Telephony`; since D24 it mainly owns the CMUX/PPP data link,
   with cellular calls/SMS frozen except 112.) Reference: Meck `ModemManager.cpp` (MIT), LilyGO `factory.ino` phone runtime.
8. Power manager tying it together (`03`).
