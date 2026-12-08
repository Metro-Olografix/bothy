# 10 — Roadmap

Updated 2026-11-25 after the owner decisions D1–D20 in `16-decision-log.md`, and on 2026-12-08 after the device
arrived and D24 (the modem becomes a data link for Reticulum). The roadmap has three phases: **Phase A** is everything that can be built and checked without the T-Deck Max, **Phase B**
are the hardware milestones M0–M5, **Phase C** is encryption at rest and the lock, deferred until everything else is
tested (D13). There are no dates; every step ends with a check the owner can run.

## Scope

**In:** Reticulum/LXMF over LoRa with the network's parameters (D9) and over LTE (TCP hub over PPP/CMUX, D24);
voice notes (D21) and later live calls over Reticulum (D22); 112 through the A7682E in automatic network mode (D15);
cellular calls/SMS frozen behind a flag (D24; originally in scope with VoLTE on TIM, D10); no SIM PIN (D14); the e-paper UI
already designed in the simulator; power management; the entropy fix for key generation (S1).

**Deferred until after M5 (D13):** data at rest encrypted with a passphrase-derived key, the boot passphrase and
lock policy (D5, D6), encrypted identity backup. Until then identity, messages and SMS are stored in plaintext and
the mesh starts at boot.

**Deferred (D1, D7):** apps beyond the built-in ones and the messenger gateway (`15`), Wi-Fi, eFuse lock-down
(Secure Boot, flash encryption). **Wi-Fi is under evaluation (2026-12-08):** proposal STA only, off by default,
preferred over LTE when connected, hub over Wi-Fi, ratspeak's `WiFiInterface`/`WiFiConnection` re-vendored, AutoInterface
later; waiting for the owner's decision (would be D29). (LTE data came back with D24, voice memos with D21.)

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
| **A8 Simulator per decisions** | Feature flags `BOTHY_FEATURE_LTE_DATA` and `BOTHY_FEATURE_GATEWAY` (off) hide the "proposed" items; no boot passphrase: phone and mesh both start at boot (D13); the lock screen stays as UI only; no SIM PIN screen (D14); radio settings with TX power and an EU-limit note; no voice memo UI. | A headless snap run shows no "proposed" items; `FakeBackend` follows D13 **Done 2026-11-25:** `src/ui/Features.h`; Settings, Mesh and Messages follow the flags; TX power setting with the EU note; simulator starts unlocked. | — |
| **A9 Interop (host)** | Rust core host build (`std` feature) against Python RNS 1.6.x / LXMF 1.3.x on a laptop: announces, LXMF pack/unpack, ratchets, IFAC, stamps. No radio needed. | Interop tests pass in both directions **Done 2026-11-25:** `tools/interop/run.sh` vs RNS 1.6.1 / LXMF 1.3.1: PASS 63, XFAIL 5. Gaps: no stamps from the C ABI (blocks 1.6.2), IFAC and ratchet enforcement not in the C ABI. It also found that LXMF receive depended on LXST-gated code (fixed). | Q8 (protocol part) |
| **A10 Owner tasks** | Ask the network about IFAC, ratchet enforcement and RNS 1.6.2 stamps (D8); centre frequency confirmed as 868.000 MHz (D16); disable the SIM PIN (D14); check that the TIM plan has VoLTE enabled; get a USB power meter (Q6), ideally a Nordic PPK2. | Answers recorded in `16` | D8 |

A2 and A3 come first: if the toolchain or the core rebuild fails, everything after them changes.

**Follow-ups found in A4:**
- ~~Compile Wi-Fi, TCP and AutoInterface out (`docs/13` §8).~~ Done 2026-11-25: `HAS_WIFI` guards in
  `src/core/protocol/RustInterfacePump.cpp`; the IP transports and the release check are out of `src/CMakeLists.txt`;
  no remaining core object references them. **2026-12-08 (D24):** the TCP client is back for the LTE hub
  (`HAS_TCP_CLIENT`, `src/core/transport/TCPClientInterface`); Wi-Fi and AutoInterface stay out.
- **M1 wiring of the D8 network policy (C ABI ready since 2026-11-25, `protocol/src/netpolicy.rs`):**
  1. Boot, after `load_identity`: `rs_handheld_rns_set_stamp_policy`, `rs_handheld_rns_set_enforce_ratchets`,
     `rs_handheld_rns_ifac_configure(ctx, LoRa id, ...)` from the settings; `rs_handheld_rns_dest_stamp_load` of the
     stamp stored under `bothy_*` / `/bothy`; if missing or rejected, resume the stored job or
     `rs_handheld_rns_dest_stamp_begin`.
  2. Service loop: `rs_handheld_rns_dest_stamp_step` (1024-4096 attempts per call, persist the job every ~30 s, on OK
     persist + load the stamp and re-announce); after any `request_path` that returned PENDING,
     `rs_handheld_rns_path_request_stamp_step` until IDLE. **Without this no path request ever leaves the device**
     (stamped path requests are the default).
  3. `RustInterfacePump`: `rs_handheld_rns_ifac_unmask` before ingest (drop on ERR_CRYPTO), `rs_handheld_rns_ifac_mask`
     after `outbound_select`, published capacity min(500, 508 - ifac_size).
  On-device cost (estimate from host measurements, measure in M1): destination stamp at value 25 about 7-14 min of
  one core on average, up to ~40 min at the 95th percentile, once per identity; path-request stamp about 1-4 s.
- **Voice notes (D21) — done 2026-12-08** except sending to a peer and playback by ear (`09` "Results"). Was: an ES8311 `AudioDevice` (I2S + codec init, XL9555 P12 LOW and
  P06 HIGH while playing, Q7 data direction) replacing the placeholder in `src/boards/tdeckmax/audio/`, then
  `BOTHY_AUDIO_DEVICE=1`; the firmware backend wired to ratspeak's memo controller once M1 runs `ProtocolRuntime`;
  measure Codec2 encode/decode time per 40 ms frame (estimate 5-15 / 2-8 ms) via the worker's `encodeUs`/`decodeUs`.
  Codec state and buffers live in PSRAM; the voice task stack is 32 KB.
- `src/core/compat/` (ratspeak's IDF 4.4.7 backports) is not built. In M4, check that light sleep on IDF 5.5 needs
  none of its RTC patches.

## Phase B — hardware milestones

| Milestone | Scope | Done when | Closes |
|---|---|---|---|
| **M0 Bring-up** | Flash the A5 envs in order (`09` steps 1–8). Update `01` with every confirmed fact, dated. | Every env shows its expected output | Q1, Q2, Q9, Q10, Q11 (label/gauge), Q12, Q13, Q14 **Status 2026-12-08:** `test_boot`, `test_i2c_scan`, `test_xl9555`, `test_epd` (serial), `test_lora`, `test_modem` (no SIM) pass on the owner's unit; `test_kbd`, `test_touch`, `test_sd` (no card) and the eye check of `test_epd` need someone at the device (`09` "Results"). |
| **M1 Mesh** | Firmware with the Rust core on the device; LoRa interface with D9 params; identity generated in the entropy window (S1; stored in plaintext until phase C, D13), under Bothy's own NVS/SD names; LXMF chat in the Bothy UI; IFAC/ratchets/stamps per D8 (S4). | Two-way LXMF with Sideband over the owner's network, with delivery confirmation; announces visible in `rnstatus`; works after reboot | Q8 **Status 2026-12-08:** the spike chose `src/core`'s runtime (all mesh classes were already vendored; only ratspeak's `LvglApplication` glue was missing): `src/boards/tdeckmax/app/Mesh.*` (~300 lines) + `FirmwareBackend` mapping. On the device: identity created in the entropy window, LoRa interface with D9 parameters, announces sent and received, `lxmf.delivery` nodes discovered (no IFAC on the owner's network), paths learned; UI conversations/thread/send/announce wired. Open: the two-way LXMF test with Sideband and delivery proof (needs the owner), SD storage (no card yet). Contacts (saved nodes) and settings (display name, TX power through the core's settings transaction; UI-only settings in NVS `bothy_ui`) mapped 2026-12-08; the UI's "LoRa RX only" has no core equivalent yet. |
| **M2 E-ink UX and lock** | `src/ui` on GxEPD2 with the refresh policy; keyboard, touch keys, front light. | A 100-character message costs only a few partial refreshes; no ghosting after 1 h | Q9 (touch keys) **Status 2026-12-08:** UI runs on the panel with the refresh policy; boot screen on the device; typing refreshes a word at a time; touch keys configurable; BOOT pages the screen; Settings reorganised by interface (D25). Open: the 100-character and 1 h ghosting checks, touch-key id order (Q9). |
| **M3 LTE data link** (D24, 2026-12-08; was "M3 Telephony") | Modem task owns CMUX: DLC for AT (registration, status, 112, D14 SMS sweep), DLC for PPP into lwIP; APN setting; data on demand with the UI showing the cost (`14` §5); Reticulum TCP client interface over PPP to the owner's transport node; cellular voice/SMS behind a flag that is off, 112 kept; SIM-change alarm (S3); clock from network time and GNSS (D17). | Spike `14` §8 steps 1-2 (PPP, then PPP + AT over CMUX) pass on the device; LXMF both ways over LTE with the LoRa interface still up; power measured for PPP idle, transfer and back to sleep (Q19); 112 dial path tested without completing a call (owner present) | Q3, Q15, Q17, Q18, Q19, Q20. **Telephony groundwork (2026-12-08):** modem task in the firmware (`app/Telephony`: UART1/RI/DTR owner on core 0, XL9555 rail/PWRKEY/call audio, SMS store on SD `/bothy/sms/inbox.jsonl` with dedup, SIM digest in NVS `bothy_sim`) and `FirmwareBackend` mapping of state/operator/signal/network time/SMS/calls/cell broadcast. Verified without a SIM only (boot → `no_sim`). Open: everything that needs a SIM (registration, SMS in/out, calls, VoLTE, Q4/Q5), loading stored SMS into the UI at boot. **Spike 2026-12-08:** CMUX + AT on the device pass; PPP (`app/DataLink`) runs with the owner's TIM SIM (network-given APN, no NV write; the modem is held awake while the data DLCI is used), the Reticulum TCP interface waits for the hub address (`14` "Status"); cellular calls/SMS behind `BOTHY_CELLULAR=0`, 112 dialable without registration. **D25 (2026-12-08):** data on demand (`src/net/DataPolicy.h`, host tests), hub set from Settings and applied live, IFAC/stamps/ratchets in Reticulum > Advanced; built and simulator-checked, not yet run on the device. **Evening 2026-12-08:** LXMF/Reticulum traffic over LTE end to end with APN `ibox.tim.it` (D28) and hub IFAC (D26); DNS fallback (D27). Open: on-demand cycle with a queued message, Q19 power, 112 dial test. |
| **M4 Power** | Light sleep with GPIO wake, `AT+CFGRI=1` so every URC pulses RI, modem CSCLK/DTR sleep + RI wake, rails off when unused, backlight timeouts, battery UI. | ≥ 48 h idle with LoRa RX on and the modem registered, measured | Q6, Q11 (capacity) **Status 2026-12-08:** battery UI from the BQ27220 (read only). Light sleep, modem CSCLK sleep with RI wake and the 48 h measurement not started: they need the SIM and a power meter. Power menu (restart; power off through the charger's BATFET_DIS, refused on USB) added 2026-12-08. |
| **M5 Daily carry** | Propagation node sync, GPS share, settings, signed updates from SD (signature checked by the running firmware; no Secure Boot, D7), release env (coredump off, USB diagnostic console off). Then a 1-week outdoor test. | The owner uses it as the outdoor phone for a week; findings logged | Q7 if audio is used for notifications **Voice notes (D24 step 3) 2026-12-08:** ES8311 driver and the memo pipeline run on the device (record/review/discard); sending to a peer and playback by ear are open. |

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
| S5 Device lock-down | M5 | **Reduced (D7):** release env, coredump off, console off, signed SD updates checked by the firmware. No eFuse burning. |
| S6 Cell monitor | Later | Downgrade/jamming URCs; partly covered by LTE-only |
| S7 Connectivity and apps | LTE data in M3 (D24); apps/gateway deferred with `15` | — |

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
| Q7 | Closed 2026-12-08 (voice notes) |
| Q22 | After M3, only with the owner's approval of the `AT+CNMP=38` write (D15) |
| Q17–Q20 | M3 (LTE data link, D24); Q17 half closed 2026-12-08 |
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
- **Plaintext during testing** (D13): a lost or seized test device gives away the identity key, messages and SMS.
  The owner accepted this for the test phase.
- **+22 dBm at 868.0 MHz** (D9) exceeds the EU sub-band limit; the owner accepted this. The channel straddles the
  868.0 MHz edge (D16). The 1 % duty cycle is a regulatory limit that announce and propagation traffic has to fit in;
  ratspeak's core caps announces at 2 % airtime.

## Later

Deferred scope (`15`, Wi-Fi), live LXST calls (D22, after the grant scope and echo cancellation), VoLTE IMS tuning, RNode mode for laptops,
custom case, sandboxed third-party apps (WASM), cell monitor (S6).
