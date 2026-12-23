# 10 — Roadmap

Updated 2026-11-25 after the owner decisions D1–D20 in `16-decision-log.md`, on 2026-12-08 after the device
arrived and D24 (the modem becomes a data link for Reticulum), and on 2026-12-09 for D25–D29 (Settings by interface,
hub IFAC, DNS, APN, Wi-Fi): new milestones M3W (Wi-Fi and LAN) and M6 (live calls), open M1 items, risks and the
question map brought up to date. The roadmap has three phases: **Phase A** is everything that can be built and checked without the T-Deck Max, **Phase B**
are the hardware milestones M0–M5, **Phase C** is encryption at rest and the lock, deferred until everything else is
tested (D13). There are no dates; every step ends with a check the owner can run.

## Scope

**In:** Reticulum/LXMF over LoRa with the network's parameters (D9) and over LTE or Wi-Fi (TCP hub over PPP/CMUX,
D24, or over a Wi-Fi station, D29; uplink priority in Settings); voice notes (D21) and later live calls over
Reticulum (D22, milestone M6); 112 through the A7682E in automatic network mode (D15);
cellular calls/SMS frozen behind a flag (D24; originally in scope with VoLTE on TIM, D10); no SIM PIN (D14); the e-paper UI
already designed in the simulator; power management; the entropy fix for key generation (S1).

**Deferred until after M5 (D13):** data at rest encrypted with a passphrase-derived key, the boot passphrase and
lock policy (D5, D6), encrypted identity backup. Until then identity, messages and SMS are stored in plaintext and
the mesh starts at boot.

**Deferred (D1, D7):** apps beyond the built-in ones and the messenger gateway (`15`), eFuse lock-down
(Secure Boot, flash encryption). (Wi-Fi came back with D29 and is milestone M3W; LTE data came back with D24,
voice memos with D21.)

## Phase A — before the hardware arrives

| Step | Scope | Done when | Closes |
|---|---|---|---|
| **A1 Repo** | Create the Bothy git repo: fork ratspeak-handheld at 2e91b8ed (upstream remote kept), add this kit on top (`docs/`, `sim/`, `src/ui/`, `src/epd/`, `tools/`, `scripts/`). `.gitignore`: `references/`, `sim/build/`, `.venv/`. Keep ratspeak's `LICENSE`/`NOTICE`. | `git log` shows ratspeak history + a Bothy commit; the simulator builds and `ctest --test-dir sim/build` passes | — |
| **A2 S0 toolchain** | Env `tdeckmax` on pioarduino 55.03.x, `framework = arduino, espidf`, `qio_qspi`, 16 MB flash, own partition table (no coredump partition in release), `sdkconfig.defaults` per env (`tdeckmax`, `tdeckmax_release`). Blink + PSRAM/flash size print. | `pio run -e tdeckmax` builds; the bootloader is compiled from source. **Done 2026-11-25** (see Q16 in `09`) | Q16 (part 1) |
| **A3 Rust core without LXST** | Fetch rsReticulumLite cc28bcf, rsLXMFLite c1a352b (and the rsReticulum/rsLXMF siblings `build-xtensa.sh` links); make LXST an opt-in cargo feature (off) or drop the deps; install the pinned esp-rs Xtensa toolchain; rebuild SMALL profile; record our own hashes in `PROVENANCE.txt`; remove ratspeak `src/core/voice/` memo code from the build. | The library links into the A2 env; the archive holds no LXST or Codec2 code. **Done 2026-11-25:** `protocol/build-xtensa-bothy.sh` builds the SMALL profile reproducibly (same SHA-256 on a clean rebuild), `PROVENANCE.txt` next to it. The original check `grep -ci lxst` prints 1, not 0: the only hit is the destination name `lxst.telephony` in `voice_endpoint.rs`, a string, kept because transport code refers to it. The C header still declares the voice functions: A4 must leave `src/core/voice/` out of the build | Q16 (part 2), licensing (`13` §8) |
| **A4 Compile-only port** | ratspeak `src/core` on Arduino 3.3/IDF 5.5; `src/boards/tdeckmax/` skeleton: `BoardConfig.h` with pins cited from `01` and `TDeckMaxBoard.h`, TCXO 2.4 V, LoRa defaults per D9, `bothy_*` NVS and `/bothy` SD names; firmware `Backend` implementation with stubs behind `src/ui/Backend.h`. | Firmware links; size report fits the partition table. **Done 2026-11-25:** `tdeckmax` links with all of `src/core` compiled (except `voice/`, `compat/`, ratspeak's UI glue), the Bothy UI on LVGL with LVGL's heap in PSRAM, a stub `FirmwareBackend` and a placeholder panel that runs the real refresh policy and logs refreshes; 0.96 MB of the 4 MB app slot, 28 KB static internal RAM. Not yet: the core services are compiled but not wired, so the linker drops most of them (M1); Wi-Fi/TCP/AutoInterface are still compiled because `RustInterfacePump` calls them (follow-up below) | — |
| **A5 Bring-up envs** | Write ahead the test envs for `09` steps 1–8 and 10: `test_boot` (chip info, PSRAM, read-only `espefuse summary` notes), `test_i2c_scan`, `test_xl9555`, `test_kbd`, `test_epd`, `test_touch`, `test_sd`, `test_lora`, `test_modem`. For each, `09` lists the expected serial lines. | All envs build; `09` has the expected output per env **Done 2026-11-25:** nine envs build; expected output per env in `09` → "Bring-up envs". | — |
| **A6 Telephony core (host)** | `modem_*` module: AT line reader, URC dispatcher, command queue with timeouts, state machine (off → booting → registering → idle → incoming/outgoing/active), PDU-mode SMS parser (UCS2, multipart), SIM-change detection. Host unit tests from AT manual examples and Meck/LilyGO transcripts; libFuzzer on the PDU parser (S3). | `ctest` passes; the fuzzer runs 30 min without findings **Done 2026-11-25:** `src/modem` + `tests/host` (11 suites, ASan/UBSan), cell broadcast with TS 23.041 warning classes (D19), D18 NV policy; fuzzers 30 min each without findings (pdu 48.2 M, at 10.6 M, cbm 13.1 M, modem 1.7 M executions; modem +5 min on the final code). Compiled into `tdeckmax`, not started until M3. | S3 (code part) |
| **A7 Entropy (host)** | Entropy rule from `13` §7 as an API (`bootloader_random_enable` window, DRBG, health test) used by every key generation. The keys-and-storage work that was here moved to phase C (D13). | Host tests pass **Done 2026-11-25:** `src/entropy` (HMAC_DRBG + SP 800-90B health tests, fail closed), `RustEntropy::fill` uses it, seeded at boot; `tests/entropy` passes. Claimed min-entropy is an estimate until Q24. | S1 (code part) |
| **A8 Simulator per decisions** | Feature flags `BOTHY_FEATURE_LTE_DATA` and `BOTHY_FEATURE_GATEWAY` (off) hide the "proposed" items; no boot passphrase: phone and mesh both start at boot (D13); the lock screen stays as UI only; no SIM PIN screen (D14); radio settings with TX power and an EU-limit note; no voice memo UI. | A headless snap run shows no "proposed" items; `FakeBackend` follows D13 **Done 2026-11-25:** `src/ui/Features.h`; Settings, Mesh and Messages follow the flags; TX power setting with the EU note; simulator starts unlocked. **Superseded:** `src/ui/Features.h` was removed in `555382f` (the UI shows only implemented features); voice notes (D21) and LTE data (D24) are in the UI, the gateway is simply not built. | — |
| **A9 Interop (host)** | Rust core host build (`std` feature) against Python RNS 1.6.x / LXMF 1.3.x on a laptop: announces, LXMF pack/unpack, ratchets, IFAC, stamps. No radio needed. | Interop tests pass in both directions **Done 2026-11-25:** `tools/interop/run.sh` vs RNS 1.6.1 / LXMF 1.3.1: PASS 63, XFAIL 5. Gaps: no stamps from the C ABI (blocks 1.6.2), IFAC and ratchet enforcement not in the C ABI. It also found that LXMF receive depended on LXST-gated code (fixed). Later the same day stamps, IFAC and ratchet enforcement entered the C ABI: PASS 79 (`16`, status notes). 2026-12-24 (D44): Bothy's announces against an enforcing RNS, altered ones rejected: PASS 97. | Q8 (protocol part) |
| **A10 Owner tasks** | Ask the network about IFAC, ratchet enforcement and RNS 1.6.2 stamps (D8); centre frequency confirmed as 868.000 MHz (D16); disable the SIM PIN (D14); check that the TIM plan has VoLTE enabled; get a USB power meter (Q6), ideally a Nordic PPK2. | Answers recorded in `16` | D8 |

A2 and A3 come first: if the toolchain or the core rebuild fails, everything after them changes.

**Follow-ups found in A4:**
- ~~Compile Wi-Fi, TCP and AutoInterface out (`docs/13` §8).~~ Done 2026-11-25: `HAS_WIFI` guards in
  `src/core/protocol/RustInterfacePump.cpp`; the IP transports and the release check are out of `src/CMakeLists.txt`;
  no remaining core object references them. **2026-12-08 (D24):** the TCP client is back for the LTE hub
  (`HAS_TCP_CLIENT`, `src/core/transport/TCPClientInterface`). **2026-12-08 (D29):** Wi-Fi is back as a station
  (`app/WifiLink`, milestone M3W); AutoInterface is still out (M3W step 2).
- **M1 wiring of the D8 network policy (C ABI ready since 2026-11-25, `protocol/src/netpolicy.rs`):**
  1. Boot, after `load_identity`: `rs_handheld_rns_set_stamp_policy`, `rs_handheld_rns_set_enforce_ratchets`,
     `rs_handheld_rns_ifac_configure(ctx, LoRa id, ...)` from the settings; `rs_handheld_rns_dest_stamp_load` of the
     stamp stored under `bothy_*` / `/bothy`; if missing or rejected, resume the stored job or
     `rs_handheld_rns_dest_stamp_begin`.
  2. Service loop: `rs_handheld_rns_dest_stamp_step` (**done 2026-12-24, D44**, to be run on the device: `05` "Announce
     stamp"); after any `request_path` that returned PENDING,
     `rs_handheld_rns_path_request_stamp_step` until IDLE. **Without this no path request ever leaves the device**
     (stamped path requests are the default).
  3. `RustInterfacePump`: `rs_handheld_rns_ifac_unmask` before ingest (drop on ERR_CRYPTO), `rs_handheld_rns_ifac_mask`
     after `outbound_select`, published capacity min(500, 508 - ifac_size).
  On-device cost: path-request stamp 0.3-6 s (measured); destination stamp at value 25 about 20 min of work on average
  (estimate from those), once per identity, over an hour for the unlucky 5%: `05` "Announce stamp".
- **Voice notes (D21) — done 2026-12-08** except sending to a peer and playback by ear (`09` "Results"). Was: an ES8311 `AudioDevice` (I2S + codec init, XL9555 P12 LOW and
  P06 HIGH while playing, Q7 data direction) replacing the placeholder in `src/boards/tdeckmax/audio/`, then
  `BOTHY_AUDIO_DEVICE=1`; the firmware backend wired to ratspeak's memo controller once M1 runs `ProtocolRuntime`;
  measure Codec2 encode/decode time per 40 ms frame (estimate 5-15 / 2-8 ms) via the worker's `encodeUs`/`decodeUs`.
  Codec state and buffers live in PSRAM; the voice task stack is 32 KB.
- `src/core/compat/` (ratspeak's IDF 4.4.7 backports) is not built. Light sleep on IDF 5.5.6 runs without its RTC
  patches (2026-12-12, `03` "Bench results").

## Phase B — hardware milestones

| Milestone | Scope | Done when | Closes |
|---|---|---|---|
| **M0 Bring-up** | Flash the A5 envs in order (`09` steps 1–8). Update `01` with every confirmed fact, dated. | Every env shows its expected output | Q1, Q2, Q9, Q10, Q11 (label/gauge), Q12, Q13, Q14 **Status 2026-12-08:** `test_boot`, `test_i2c_scan`, `test_xl9555`, `test_epd` (serial), `test_lora`, `test_modem` (no SIM) pass on the owner's unit; `test_kbd`, `test_touch`, `test_sd` (no card) and the eye check of `test_epd` need someone at the device (`09` "Results"). **2026-12-09:** the keyboard is in daily use through the firmware (typing on the device) and touch keys are configurable in the firmware, so `test_kbd` is covered in practice; `test_touch` raw reports (Q9 key id order), `test_sd` with a card and the `test_epd` eye check remain. |
| **M1 Mesh** | Firmware with the Rust core on the device; LoRa interface with D9 params; identity generated in the entropy window (S1; stored in plaintext until phase C, D13), under Bothy's own NVS/SD names; LXMF chat in the Bothy UI; IFAC/ratchets/stamps per D8 (S4). | Two-way LXMF with Sideband over the owner's network, with delivery confirmation; announces visible in `rnstatus`; works after reboot | Q8 **Status 2026-12-08:** the spike chose `src/core`'s runtime (all mesh classes were already vendored; only ratspeak's `LvglApplication` glue was missing): `src/boards/tdeckmax/app/Mesh.*` (~300 lines) + `FirmwareBackend` mapping. On the device: identity created in the entropy window, LoRa interface with D9 parameters, announces sent and received, `lxmf.delivery` nodes discovered (no IFAC on the owner's network), paths learned; UI conversations/thread/send/announce wired. Open: the two-way LXMF test with Sideband and delivery proof (needs the owner), SD storage (no card yet). Contacts (saved nodes) and settings (display name, TX power through the core's settings transaction; UI-only settings in NVS `bothy_ui`) mapped 2026-12-08; the UI's "LoRa RX only" has no core equivalent yet. **Open items (2026-12-09), all part of "done":** (1) ~~destination stamp job~~ **written 2026-12-24 (D44)**, to be run on the device (`09`); (2) **LoRa RX-only in the core**, so radio silence also stops LoRa TX (D25: today it turns off LTE data and Wi-Fi only); (3) **identity export for the test phase** (proposal, owner to decide): LittleFS was reformatted on the first boot, and a reformat loses the identity; a plaintext export to SD or over the console until phase C brings the encrypted backup; (4) message store on SD once a card is in, with tray removal handled (`09` acceptance tests). |
| **M2 E-ink UX and lock** | `src/ui` on GxEPD2 with the refresh policy; keyboard, touch keys, front light. | Typing a 100-character message at full speed loses no key and shows each key within ~1.5 s (D33: the panel streams, about one partial refresh per 0.75 s while typing, full refresh only after typing stops); no ghosting after 1 h | Q9 (touch keys) **Status 2026-12-08:** UI runs on the panel with the refresh policy; boot screen on the device; typing refreshes a word at a time, streams since D33 (2026-12-09: refresh and keyboard in their own tasks); touch keys configurable; BOOT pages the screen; Settings reorganised by interface (D25). Open: the 100-character and 1 h ghosting checks, touch-key id order (Q9). |
| **M3 LTE data link** (D24, 2026-12-08; was "M3 Telephony") | Modem task owns CMUX: DLC for AT (registration, status, 112, D14 SMS sweep), DLC for PPP into lwIP; APN setting; data on demand with the UI showing the cost (`14` §5); Reticulum TCP client interface over PPP to the owner's transport node; cellular voice/SMS behind a flag that is off, 112 kept; SIM-change alarm (S3); clock from network time and GNSS (D17). | Spike `14` §8 steps 1-2 (PPP, then PPP + AT over CMUX) pass on the device; LXMF both ways over LTE with the LoRa interface still up; power measured for PPP idle, transfer and back to sleep (Q19); 112 dial path tested without completing a call (owner present) | Q3, Q15, Q17, Q18, Q19, Q20 (with M4). **Telephony groundwork (2026-12-08):** modem task in the firmware (`app/Telephony`: UART1/RI/DTR owner on core 0, XL9555 rail/PWRKEY/call audio, SMS store on SD `/bothy/sms/inbox.jsonl` with dedup, SIM digest in NVS `bothy_sim`) and `FirmwareBackend` mapping of state/operator/signal/network time/SMS/calls/cell broadcast. Verified without a SIM only (boot → `no_sim`). Open: everything that needs a SIM (registration, SMS in/out, calls, VoLTE, Q4/Q5), loading stored SMS into the UI at boot. **Spike 2026-12-08:** CMUX + AT on the device pass; PPP (`app/DataLink`) runs with the owner's TIM SIM (network-given APN, no NV write; the modem is held awake while the data DLCI is used), the Reticulum TCP interface waits for the hub address (`14` "Status"); cellular calls/SMS behind `BOTHY_CELLULAR=0`, 112 dialable without registration. **D25 (2026-12-08):** data on demand (`src/net/DataPolicy.h`, host tests), hub set from Settings and applied live, IFAC/stamps/ratchets in Reticulum > Advanced; built and simulator-checked, not yet run on the device. **Evening 2026-12-08:** LXMF/Reticulum traffic over LTE end to end with APN `ibox.tim.it` (D28) and hub IFAC (D26); DNS fallback (D27). Open: on-demand cycle with a queued message, Q19 power, 112 dial test. |
| **M3W Wi-Fi and LAN** (D29, 2026-12-08) | Step 1: Wi-Fi station (`app/WifiLink`): saved networks (NVS `bothy_wifi`, up to 8), scan, uplink priority in Settings (`src/net/LinkPolicy.h`), the hub follows the active uplink, radio silence turns Wi-Fi off. Step 2: Reticulum AutoInterface (LAN peers) over Wi-Fi, within the internal RAM budget (see Risks). ratspeak's AP mode is not planned. | Step 1: join a saved network, hub connected over Wi-Fi, LXMF both ways; switch uplink Wi-Fi → LTE and back by walking out of range (one new hub connection per change, no lost queued message); "Wi-Fi first" holds LTE on-demand back while Wi-Fi is up; voice note recorded with Wi-Fi up. Step 2: a Python RNS node on the same LAN is discovered without the hub; internal heap stays above the voice-note floor (`04`) | — **Status 2026-12-09:** step 1 built and on the device: scan works (14 networks), console `wifi add/on/off`; internal heap ~64 KB free with the driver up (~106 KB before); voice notes with Wi-Fi up fixed (reserved 32 KB voice stack, Wi-Fi IRAM opts off, allocations ≥ 4 KB to PSRAM). Open: the owner's join + hub test, uplink switching, step 2. |
| **M3R RRC** (D31, 2026-12-09) | Reticulum Relay Chat from the core (ratspeak's `RustRrcEngine`, on since D31) as its own app: hubs (heard and saved), room directory, join/leave, room chat with the typing refresh policy, nickname, unread counts. Step 1 console `rrc`, step 2 `Backend.h` + `sim/FakeBackend`, step 3 the e-paper app in `src/ui/apps/`. | Connected to the owner's hub over Wi-Fi, LTE and LoRa; messages both ways in a room with a desktop RRC client; the session comes back by itself after an uplink change; voice note still records with the session up (internal RAM) | — **Status 2026-12-09:** step 1 on the device: connect, directory, join/leave on the owner's hub over Wi-Fi (`09` "Results"). Step 2 built: `Backend.h` RRC calls and `model::Rrc`, `app/RrcBridge` (last hub remembered in NVS `bothy_rrc` and reconnected at boot; the room takes the core's one history window from LXMF threads and marks what it shows as read), scripted hub in `sim/FakeRrc.cpp` (events `rrc`, `rrc_drop`). Step 3 built: the **Rooms** app (`src/ui/apps/Rrc.cpp`, shortcut `o`): home (session, your rooms with unread), room chat (nick on incoming lines, send state, byte budget near the hub limit, join prompt), All rooms (the hub's /list), join by name, Hub page (nickname, hubs, disconnect); unread count in the app list only (not on the face, which is the lock screen), room traffic notifies while a session is open and the device never connects to a hub by itself (D32). On the device: console `rrc connect` goes through the backend, and after a reboot the session came back by itself. Open: a send in a room with someone reading on a desktop client, LTE and LoRa as uplink, the voice-note RAM check with a session up. |
| **M4 Power** | Light sleep with GPIO wake, `AT+CFGRI=1` so every URC pulses RI, modem CSCLK/DTR sleep + RI wake, rails off when unused, backlight timeouts, battery UI; Wi-Fi power save (modem sleep with DTIM) and Wi-Fi off when not the chosen uplink; whether incoming hub data can wake the host while the modem sleeps (Q20) decides how the on-demand policy and light sleep fit together. | ≥ 48 h idle with LoRa RX on and the modem registered, measured; current measured with Wi-Fi connected and idle, and with PPP up and idle (Q19) | Q6, Q11 (capacity), Q20 **Status 2026-12-08:** battery UI from the BQ27220 (read only). Light sleep, modem CSCLK sleep with RI wake and the 48 h measurement not started: they need the SIM and a power meter. Power menu (restart; power off through the charger's BATFET_DIS, refused on USB) added 2026-12-08. **D38 (2026-12-10):** discovery in `03` (light sleep configured but never entered, every task polls); GNSS on demand and the power log on SD (`/bothy/power/log.csv`) built; plan in `03` "Plan" (rails and DFS, event-driven tasks, then light sleep). The 48 h is a floor, not the target. **Status 2026-12-12 (D42):** clock scaling, tasks that wait for events, automatic light sleep with the five wake pins and named holds are in the firmware (`03` "Light sleep in the firmware"); on the bench, off the USB bus, 248 mW became 95 mW with the chip asleep 82% of the time (90 s run). The battery run of hours and the 48 h run come next. |
| **M5 Daily carry** | Propagation node sync, GPS share, settings, signed updates from SD (signature checked by the running firmware; no Secure Boot, D7), release env (coredump off, USB diagnostic console off: in particular `read`, `inbox`, `ifac`, `wifi add`, `apn`, `memo` and `send` go; whether a read-only status console stays is the owner's call). Then a 1-week outdoor test. | The owner uses it as the outdoor phone for a week; findings logged | Q7 if audio is used for notifications **Voice notes (D24 step 3) 2026-12-08:** ES8311 driver and the memo pipeline run on the device (record/review/discard); sending to a peer and playback by ear are open. 2026-12-09: takes with Wi-Fi up fixed (3.7 / 10.2 / 11.6 s back to back). |
| **M6 Live calls over Reticulum** (D22, D24 step 3) | LXST calls on the ES8311 path (speakerphone, no earpiece). Preconditions from D22/D24, in this order: (1) the scope of Mark Qvist's LXST grant on record in `16` (which code: LXST reference and/or rsLXST; private use; derivatives) before any LXST code is linked; (2) an echo test on the ES8311 speaker + mic (Q5 applies) and a choice of echo cancellation; (3) internal RAM budget with Wi-Fi up. Over LoRa the 1 % duty cycle limits calls to short exchanges (`07`); calls are mainly for the hub uplinks. | A call with a Sideband/LXST peer over the hub (LTE and Wi-Fi), intelligible both ways without audible echo; the core rebuilt with LXST only after (1) | Q5 (ES8311 path) |

## Phase C — encryption at rest and lock (after M5, D13)

The design is `13` §6 and §10 with D5–D7: KEK from the passphrase only, KDF wrapper (Argon2id vs PBKDF2, benchmark on
the S3, target ≈ 1 s unlock), wrapped identity and DB keys, sealed-box writes while locked, AEAD file format for the
SD card, crypto-shred, wrong-attempt counter, duress PIN, lock screen with real effect, encrypted identity backup,
SIM PIN revisited (D14). Before it starts, the owner decides again on two points the review raised: the USB-JTAG
port of a running device is probably open without eFuses (D7; *inferred*, see the status note in `13`), and LTE-only (D11) depends on Q4 and Q22. The plaintext
stores written during testing have to be migrated or wiped when phase C lands.

## Security track (re-mapped to D1–D17)

| Step | When | Scope now |
|---|---|---|
| S0 Toolchain | A2–A3 | As in `13` §12, plus the core rebuild without LXST |
| S1 Entropy | A7 → M1 | Entropy window for all key generation. "No plaintext keys" moves to phase C (D13) |
| S2 Storage encryption + lock | Phase C | KEK from passphrase only (no eFuse HMAC); D5 and D6 |
| S3 Hardened telephony | A6 → M3 | PDU parser with fuzz tests, SIM-change alarm, least functionality. No SIM PIN (D14); automatic mode (D15) |
| S4 Mesh hardening | M1/M5 | IFAC, ratchets, stamps as settings until D8 is answered |
| S5 Device lock-down | M5 | **Reduced (D7):** release env, coredump off, console off (the commands that print or set secrets and message text first, see M5), signed SD updates checked by the firmware. No eFuse burning. |
| S6 Cell monitor | Later | Downgrade/jamming URCs; partly covered by LTE-only |
| S7 Connectivity and apps | LTE data in M3 (D24), Wi-Fi in M3W (D29); apps/gateway deferred with `15` | Hub IFAC (D26); access codes and Wi-Fi passwords in plaintext NVS until phase C |

## Open questions → where they close

| Question (`09`) | Step |
|---|---|
| Q16 | A2, A3 |
| Q8 | A9 (protocol), M1 (radio) |
| Q1, Q2, Q10, Q12, Q13, Q14, Q23 | M0 |
| Q9 | M0 (PWM), M2 (touch keys) |
| Q11 | M0 (label, gauge), M4 (discharge) |
| Q3, Q4, Q5, Q15 | M3 |
| Q6 | M4 |
| Q24 | M1 (S1: raw RNG dump and SP 800-90B estimate before keys outside the test phase rely on it; latest before phase C) |
| Q25, Q26, Q27 | M3, with a SIM and a real IT-alert or test broadcast (D19); Q26 before M4, since every routed broadcast is an RI wake |
| Q28 | M3 (on-demand cycle, hub IFAC), M1 (LoRa IFAC against Python RNS) |
| Q7 | Closed 2026-12-08 (voice notes) |
| Q22 | After M3, only with the owner's approval of the `AT+CNMP=38` write (D15) |
| Q17–Q19 | M3 (LTE data link, D24); Q17 half closed 2026-12-08 |
| Q20 | M3 (measure), M4 (decides on-demand vs light sleep) |
| Q29–Q34 | M4 (GNSS on demand; keyboard INT, URCs in light sleep, the clock in light sleep, voice notes with light sleep, the other consumers) |
| Q21 | Parked with the gateway (D1) |

## Risks

- **S0 fails** (pioarduino hybrid build or Arduino 3.3 port of ratspeak). With D7 there is no Secure Boot to lose, so
  staying on `espressif32@6.7.0` for M0–M1 is an acceptable fallback; the cost is an end-of-life IDF without
  security fixes and without memory protection. *Unverified:* whether the prebuilt Arduino sdkconfig allows the
  automatic light sleep that M4 needs; check before relying on the fallback beyond M1. Owner decides if it happens.
- **The Rust core sources are not reachable** at the pinned commits, or do not build without LXST. Then the choice
  between asking Ratspeak for an LXST licence and microReticulum + own LXMF (D3) comes back to the owner.
- **VoLTE on TIM fails**: since D24 this matters only for 112, which also works over 2G in automatic mode (D15);
  LTE-only (D11) would then not be possible and the 2G policy goes back to the owner.
- **Plaintext during testing** (D13): a lost or seized test device gives away the identity key, messages and SMS,
  and since D26/D29 also the hub access code (IFAC) and the saved Wi-Fi passwords (NVS `bothy_net`, `bothy_wifi`).
  The owner accepted this for the test phase.
- **+22 dBm at 868.0 MHz** (D9) exceeds the EU sub-band limit; the owner accepted this. The channel straddles the
  868.0 MHz edge (D16). The 1 % duty cycle is a regulatory limit that announce and propagation traffic has to fit in;
  ratspeak's core caps announces at 2 % airtime.

- **Internal RAM with Wi-Fi up:** ~64 KB internal heap left once the Wi-Fi driver runs (~106 KB before). It
  already stopped voice notes (fixed 2026-12-09 with a reserved voice stack and PSRAM for allocations ≥ 4 KB,
  `04`). AutoInterface (M3W step 2) and LXST calls (M6) compete for the same RAM; measure the free internal heap
  in every step that adds a task or driver.
- **One hub:** off LoRa, all traffic goes through one TCP hub (D25). If it is unreachable, LTE and Wi-Fi carry
  nothing. A second hub or a fallback is not planned; the owner decides if it becomes a need.
- **Operator dependence:** LTE works with APN `ibox.tim.it` (D28, NV write); TIM's attach bearer carries no traffic.
  A change of operator or plan needs another APN write (owner's approval).
- **Identity loss during testing:** the identity lives in plaintext LittleFS with no backup until phase C; a
  reformat (it happened on the first boot, with the factory data) creates a new identity. See M1 open item 3.

## Later

Deferred scope (`15`: apps, messenger gateway), VoLTE IMS tuning (only if cellular calls come back), RNode mode for laptops,
custom case, sandboxed third-party apps (WASM), cell monitor (S6).
