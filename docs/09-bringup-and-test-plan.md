# 09 — Bring-up checklist, open questions, test plan

## Open questions (cannot be settled from documents — verify on the real unit)

Each question is mapped to the roadmap step that closes it in `10` → "Open questions → where they close".
Q16 can be closed without hardware (steps A2–A3). Q17–Q21 are parked: LTE data and the gateway were deferred by the
owner on 2026-11-25 (`16`, D1). Q4 and Q22 decide whether LTE-only (D11) is possible; during testing the modem stays
in automatic mode and Bothy does not write `AT+CNMP` (D15).

| # | Question | How to verify |
|---|---|---|
| Q1 | Is the board a Max (and which charger/touch chip)? | Flash LilyGO WireScan: expect 0x5A (DRV2605) + 0x20 (XL9555); charger 0x6A (SY6970) or 0x6B (BQ25896); touch 0x1A (CST328 vs CST3530 → read chip ID). **Closed 2026-12-08:** XL9555 0x20 and DRV2605 0x5A present → Max; charger SY6970 (0x6A); touch answers at 0x1A (chip family still open, `test_touch`) **Touch chip 2026-12-08:** CST66xx family (cst66xx info block valid: chip type 0xCACA220E, fw 0x01010001, 10 x 8 sensor, 3 keys, 240 x 320); the cst3xx block is not valid |
| Q2 | SIM size/location/tray, orientation of sides | Inspect; expected nano-SIM on a tray shared with microSD, slot next to USB-C |
| Q3 | Modem firmware and IMS | `ATI`, `AT+SIMCOMATI`, `AT+CGMR`; `at*imsrcfg="switch"`; `AT*IMSREAD`. **Partly closed 2026-12-08:** `A7682M7_V1.11.1` / `A011B15A7682M7` / build `B15V01_241119`; IMS switch on. `AT*IMSREAD` not run yet |
| Q4 | VoLTE with the owner's SIM/operator | In automatic mode (`AT+CNMP?` answers 2; **do not write `AT+CNMP`**, D15): check `at*imsrcfg="switch"`, place and receive a call, and read `AT+COPS?` / `AT+CPSI?` during the call: access technology stays on LTE (7) = VoLTE, drops to GSM (0) = CSFB. **D24 (2026-12-08):** cellular calls are frozen; VoLTE matters only for 112 now |
| Q5 | Echo in speakerphone calls | Real calls with `AT+CSDVC=3`, tune `AT+CLVL`, `AT+CMICGAIN`, `AT+COUTGAIN`. **D24:** cellular calls frozen; the same echo problem applies to future Reticulum calls on the ES8311 path |
| Q6 | Real idle current | USB power meter/Nordic PPK on battery: baseline, LoRa RX, modem sleep, light sleep. **From the fuel gauge (no power meter yet, `03`):** 235 mW with the modem off and 248 mW with it asleep before the power work (battery runs of hours, 2026-12-12); 95 mW with light sleep on the bench (90 s, `power bench`). Open: the run of hours on battery with light sleep, and a power meter to check the gauge |
| Q7 | ES8311 I2S direction (ASDOUT/DSDIN naming) | Loopback test record → play **Closed 2026-12-08:** the ESP32 receives on GPIO17 (LilyGO "DSDIN") and transmits on GPIO40 ("ASDOUT"), as in LilyGO's examples; the microphone is on the left I2S slot (right reads 0); in I2S mono RX the S3 still delivered both slots (2x data rate), so capture runs stereo and keeps the left slot (`boards/tdeckmax/audio/AudioDevice.cpp`). Playback heard: not yet (nobody at the device) |
| Q8 | Interop of the chosen stack with the owner's network | Python `rnsd` + RNode on the same params; Sideband/NomadNet LXMF both directions, ratchets, propagation node, IFAC if used |
| Q9 | Front light / keyboard backlight PWM ranges, touch-key mapping. Legends are heart / circle / send (LilyGO product photo, `images/LILYGO-T-DECK-MA_7.webp`, 2026-11-25); still unknown which events the touch controller reports for them. The UI uses heart = back, circle = face ↔ app list, send = main action (`src/ui/Shell.h`) | Examples `Elink_paper/*`, `keypad` **2026-12-08:** the controller reports 3 keys (ids 0..2); the firmware maps 0/1/2 to heart/circle/send and logs `[touch] key id N` on every press, to be confirmed by the owner |
| Q10 | QWIIC connector pins | Schematic |
| Q11 | Battery capacity (1400 vs 1500 mAh) | Label / BQ27220 design capacity / full discharge **Partly closed 2026-12-08:** the BQ27220 reports DesignCapacity = FullChargeCapacity = 1400 mAh (read only); the label and a full discharge are still open |
| Q12 | ESP32-S3 chip revision/date code; any eFuse pre-burned by LilyGO | `esptool.py chip_id`, `espefuse.py summary` (read-only — **burn nothing**). **Closed 2026-12-08:** rev v0.2; `espefuse summary`: no security eFuse burned, no key purpose, no protection |
| Q13 | Is header P6 (UART0: 3V3/TX/RX/GND, schematic p.2) reachable from outside the case? Is it the "QWIIC slot"? | Open the case and inspect |
| Q14 | Call MEMS mic powered only by the modem MICP line (schematic p.6)? | Modem rail off (P00 LOW) → probe U22 VDD |
| Q15 | Hidden/undocumented AT commands on the A7682E (e.g. `AT+CSHELL`, root shell on SIM7600G, CVE-2025-26412) | `AT+CSHELL=?` once, note the answer; `AT+AUTOREGCFG?` should be disabled. **Partly closed 2026-12-08:** `AT+CSHELL=?` → `ERROR`; `AT+AUTOREGCFG?` → `ERROR` (not implemented on this firmware) |
| Q16 | Toolchain: pioarduino 55.03.x `framework = arduino, espidf` builds an SB/FE-capable bootloader and links the ratspeak Rust core | Build-only test env, no eFuse burning (see `13` §5, step S0). **Part 1 done 2026-11-25 (A2):** envs `tdeckmax` and `tdeckmax_release` build on pioarduino 55.03.313 (Arduino 3.3.13, ESP-IDF 5.5.6) with the bootloader compiled from source; PSRAM quad, memory protection, stack protector, power management with tickless idle all accepted. The SB/FE half is moot with D7. **Part 2 done 2026-11-25 (A3):** the Rust core, rebuilt without rsLXST with the pinned esp toolchain 1.95.0.0, links into `tdeckmax` and `tdeckmax_release`; `rs_handheld_rns_*` symbols present in the ELF |
| Q17 | CMUX + PPP together on the A7682E with `esp_modem` (A7670 has a known CMUX-exit bug and 2-byte CMUX payload issue per the esp_modem docs) | `test_modem_data` steps 1–2 in `14` §8 **Half closed 2026-12-08:** CMUX basic mode + AT over DLCI 1 works on the A7682E (no SIM, `14` "Status"); PPP on DLCI 2 needs a SIM |
| Q18 | Does a CSFB voice call suspend or drop the PDP context? Does data resume after hang-up? | `14` §8 step 3, with and without VoLTE |
| Q19 | Modem current with PPP up but idle (RRC connected), and time to return to CSCLK sleep after PPP closes | Power meter, `14` §8 step 4 |
| Q20 | Can incoming TCP data wake the host (RI with `AT+CFGRI=1`, or via CMUX) while the modem sleeps? | Open a socket to a test server, let the modem sleep, send data, watch GPIO7 |
| Q22 | Do SMS arrive and leave while the modem is registered on LTE only (SMS over IMS or over SGs on TIM)? | Needs LTE-only mode, which is an NV write: run it only when the owner approves the `AT+CNMP=38` write (D11, D15), then send and receive an SMS and switch back. **D24:** SMS frozen; only relevant if cellular SMS come back |
| Q23 | State of the XL9555 pins between power-on and the first I2C write. The datasheet says all ports reset to inputs with a pull-up; the schematic shows no pull-down on `6609_EN` (10 kΩ in series to the SGM6609 EN pin, p.1), and a 10 kΩ base pull-down on the PWRKEY transistor (p.6), see `01` | Hold the ESP32 in download mode after a cold power-on and measure VDD4V2 and the modem PWRKEY pin. **2026-12-08:** the expander keeps its state across an ESP32 reset (confirmed); the cold power-on measurement is still open |
| Q24 | Min-entropy of the ESP32-S3 RNG inside the `bootloader_random_enable()` window. Bothy claims 1 bit per byte (an *estimate*, `src/entropy/HealthTests.h`) | Dump 1 M raw bytes from `EspEntropySource` over serial and run NIST SP 800-90B `ea_non_iid` on a PC; raise the claim only with that evidence |
| Q25 | Which cell-broadcast message identifiers does IT-alert actually send? 3GPP TS 23.041 V18.2.0 §9.4.1.2.2 and ETSI TS 102 900 V1.3.1 §5.2.1 define the EU-Alert identifiers (level 1 = 4370, level 2 = 4371-4372, ...); neither says which ones Italy uses | Watch `[cbs]` events during an announced IT-alert test in the owner's region (it-alert.it lists tests); read the identifier and DCS |
| Q26 | What does the modem's default `AT+CSCB` setting route to the host (`+CSCB: 1,"",""` in the manual example)? If every channel reaches the ESP32, frequent broadcasts drain the battery through RI wakes | `test_modem` raw mode: `AT+CSCB?`; watch RI pulses with CNMI bm=2 for an hour. If needed, narrow with the NO_SAVE `AT+CSCB=0,"4352-4400,6400"` (D19) |
| Q27 | On LTE, public warnings are broadcast in SIB12: does the A7682E report them as 88-octet `+CBM` pages (TS 23.041 §9.4.1.2) or in another format? | Same IT-alert test, LTE-registered; anything else shows up as `CbmUndecodable` |
| Q28 | D25 on the device: does the on-demand cycle (message queued → 15 s → `ATD*99#` → hub connected → announce → send → link down 60 s later) run as in the simulator, and does IFAC on LoRa / the hub interoperate with Python RNS (`network_name`/`passphrase`, 8- and 16-byte tags)? | Serial log `[lte]`/`[rns]`; an RNS node with the same IFAC values; then one with different values (frames must be dropped) **Partly answered 2026-12-08:** hub IFAC interoperates (frames from the hub unmasked, none dropped; hub transport id learned); the full on-demand cycle with a queued message and LoRa IFAC are still open. |
| Q29 | GNSS on demand (D38): after the rail (XL9555 P02) has been off, how long until the receiver gives UTC again (UBX-NAV-TIMEUTC valid) and a fix? Does V_BCKP stay powered with the rail off (hot start) or is every window a cold start? Does the ESP32's GPS_TX, left as an input, keep the receiver from being back-powered? | Outdoors: `gps on` after hours off, time the `[GPS] System time synced` line; current from the power log with `gnss` 0 and 1 |
| Q30 | Keyboard INT (GPIO15) on this board: LilyGO's example only polls the TCA8418. Does the line follow the chip, so that the `kbd` task can wait on it and a key wakes the ESP32 from light sleep (`03` "Wake pins")? | Type a key with the console open: `[kbd] keys arrive through INT` = yes; `[kbd] ... polling every 10 ms instead` = no (the firmware already fell back). Then a key after minutes on battery: the UI answers at once |
| Q31 | A URC from the modem while it sleeps (DTR HIGH) and the ESP32 is in light sleep: RI wakes the chip and the modem holds the URC back 100 ms (`AT+CURCD=100,1`, accepted by the A7682E). Do the bytes arrive whole? | Send an SMS (or wait for a `+CREG`) with the device at rest on battery, then on USB: `[modem] RI: first byte after N ms (modem may sleep)` with N near 100, and `CMUX frames ... bad 0` in the minute line. Without this a cell broadcast (D19) can be lost |
| Q32 | Clock in light sleep: time is kept by the internal RC oscillator, calibrated before every sleep (`03` "Light sleep in the firmware"). How far does it drift in a day? | A day on battery at rest, then compare with GNSS or SNTP before the clock is set again |
| Q33 | Voice notes with light sleep on: the `audio` hold and the I2S lock keep the chip awake; light sleep takes 13.9 KB of internal RAM, the scarce one with Wi-Fi up (`04`) | Record, send and play a voice note on battery; then with Wi-Fi and the hub up |
| Q34 | The other consumers that only a measurement can size (`03` "Other consumers"): the touch controller's low-power scan (does a touch still arrive, and how much does it save), the BHI260AP's rail without its firmware, the microSD at rest | `power bench 60` before and after `touch lp on`, `rail imu off`; a run without the card |
| Q21 | Which Matrix↔LXMF bridge works for the gateway (`matrix-lxmf`, LXMF-Tools `lxmf_bridge_matrix`, own); their licences | Laptop test, `15` §8 step 1 |

## Bring-up order (each step = a tiny PlatformIO test env)

1. Serial over USB CDC, PSRAM detected (QSPI), flash 16 MB.
2. I2C scan (13/14) → expected address table.
3. XL9555 outputs: set safe defaults (Meck default: TOUCH_RST=1, AMP=0, MOTOR_EN=0, LORA_SEL=1, 1V8=1, GPS=1, LORA=1,
   6609=0; KEY_RST released, PWRKEY_EN=0, AUDIO_SEL=0).
4. Keyboard (TCA8418 INT 15) + backlight 42.
5. E-paper full + partial refresh, front light 41; LVGL test screen; measure refresh times.
6. Touch + 3 touch keys.
7. microSD on shared SPI concurrently with e-paper refresh.
8. SX1262: TCXO 2.4 V, DIO2 RF switch, EU868, RX continuous with DIO1 IRQ while the e-paper refreshes; TX at low power.
9. Reticulum standalone (ratspeak core) talking to a Python RNode/rnsd.
10. Modem: power sequence, `AT`, SIM, registration, SMS send/receive (`+CMTI`), call out/in (RING/+CLIP/+CLCC/NO CARRIER),
    audio routing P12/P06.
11. Modem sleep: `AT+CSCLK=1`, DTR HIGH, RI wake on SMS and call while ESP32 is in light sleep.
12. ES8311 playback/record; haptics; GPS fix + PPS; battery gauge.
13. Whole-system power profile.

Where the steps run (`10`): 1–8 in M0, 9 in M1, 10 in M3, 11 and 13 in M4, 12 in M5 (battery gauge already in M0).

## Bring-up envs (roadmap A5, written 2026-11-25 before the hardware arrived)

One small program per env in `src/bringup/<env>/`, shared helpers in `src/bringup/common/`. Flash with
`pio run -e <env> -t upload && pio device monitor -b 115200`. All print tagged lines; `[test] <env>: done` closes each
run. Nothing here burns eFuses (D7), writes modem NV settings (D15) or transmits unless you ask (test_lora).

| Env | Step | What it does | Expected serial output | Closes |
|---|---|---|---|---|
| `test_boot` | 1 | Chip, flash, PSRAM, heap, reset reason; security eFuses read only | `flash 16 MB`, `PSRAM 8192 KB`; `secure boot enabled: 0, flash encryption enabled: 0`; every `[efuse]` bit `0` on a stock unit | Q12 (partly; also run `espefuse.py summary`) |
| `test_i2c_scan` | 2 | I2C scan with no writes (power-up state) | `0x20 XL9555`, `0x34 TCA8418`, `0x55 BQ27220`, `0x6A SY6970` or `0x6B BQ25896`, `0x18 ES8311`, `0x1A touch`; `0x28`/`0x5A` may be missing (rails) | Q1 |
| `test_xl9555` | 3 | Reads inputs/config before any write, applies the safe defaults (outputs first, then direction), rescans | `before init: ... config P0=0xFF P1=0xFF` (all inputs); `safe defaults: outputs P0=0x9E P1=0x02 config P0=0x00 P1=0xF8`; rescan adds `0x28` (IMU). Measure VDD4V2 ~0 V | Q23 (expander side), Q1 |
| `test_kbd` | 4 | TCA8418 4 x 10 matrix (LilyGO keypad.ino), INT 15, backlight ramp on GPIO42 | `[kbd] down row R col C key 'x'` and `up` for every key; INT edges increase; backlight visibly ramps | — |
| `test_epd` | 5 | GxEPD2 1.5.5 GDEQ031T10: one full, five partial, one full refresh with timings; front light ramp GPIO41 | `full refresh N ms (budget 1100)`, five `partial refresh N ms (budget 700)` lines with N at or below the budgets; image stays after `hibernated` | refresh budgets in `04` |
| `test_touch` | 6 | XL9555 P07 reset pulse, raw CST3xx info and per-touch raw report dumps for both chip families | `chip answers at 0x1A`; on every touch and touch key: `cst3xx report` / `cst66xx report` hex dumps + INT count. The owner pastes the dumps: they decide the driver (CST328 vs CST3530) and the touch-key events | Q1 (touch chip), Q9 (keys) |
| `test_sd` | 7 | Mount on shared SPI, write/read 512 KB under `/bothy/test`, delete it | `mounted, type T, card N MB`; `wrote 512 KB in N ms, read 512 KB in N ms, data OK` | — |
| `test_lora` | 8 | SX1262 with TCXO 2.4 V, DIO2 RF switch, OCP 140 mA, D9 parameters, sync word 0x1424, continuous RX; `t` sends one 2 dBm test packet | `begin 868.000 MHz BW 125.0 kHz SF 8 CR 4/5: 0`; `DIO2 RF switch: 0, current limit 140 mA: 0, ...`; `[lora] rx N bytes, ... RSSI ... SNR ...` when a mesh node transmits | Q8 (radio, first part) |
| `test_modem` | 10 | Safe defaults, then the docs/02 power sequence; read-only queries; `raw` = AT passthrough, `off` = AT+CPOF + rail off | `AT answered after N ms`; `ATI`/`AT+CGMR` firmware; `+CPIN: READY` (no SIM PIN, D14); `+CNMP: 2` (automatic, D15); `*IMSRCFG: "switch",...`; `AT+AUTOREGCFG?` disabled; `AT+CSHELL=?` -> `ERROR` expected. IMEI/IMSI/ICCID are masked | Q3, Q15 |

### Results on the owner's unit (2026-12-08, first session)

Logs of the runs are not committed (they hold the IMEI tail); the numbers below are copied from them.
Before the first flash the factory image was saved with `esptool read-flash 0 0x1000000` (outside the repo, sha256
`52830437c56e222798e1cb6dcfa25a9a1c3851d933b0ccae0b5e505a93ea340a`).

| Env | Result |
|---|---|
| `test_boot` | **pass.** ESP32-S3 (QFN56) rev v0.2, Winbond flash `ef/4018` 16 MB QIO 80 MHz, PSRAM 8192 KB external (eFuse `PSRAM_CAP` = none, i.e. not in-package), memory test OK, internal heap 328 KB free. All security eFuses 0; `espefuse summary` shows no key purpose set, no write/read protection, `VDD_SPI_FORCE` = 1 (flash 3.3 V) |
| `test_i2c_scan` | **pass.** 0x18, 0x1A, 0x20, 0x28, 0x34, 0x55, 0x5A, 0x6A (SY6970). 0x28 and 0x5A answered too because the expander still held the factory firmware's state (next row) |
| `test_xl9555` | **pass.** Before init: config `P0=0x00 P1=0xF8` (left by the factory firmware: the XL9555 keeps its state across an ESP32 reset, confirmed). Safe defaults read back as expected. 0x5A (DRV2605) still answers with P05 LOW |
| `test_epd` | **pass on serial; panel content not yet confirmed by eye.** Partial 705 ms (x5, constant), full 1207 ms, first full after `init()` 2350 ms. Both above the GxEPD2 budgets (`04`). GxEPD2 1.5.5 writes DC/RST before `pinMode()`; the test now configures them first |
| `test_sd` | **not run:** no card in the tray (`Card Failed! cmd: 0x00`) |
| `test_lora` | **radio pass.** `begin ... : 0`, DIO2 RF switch, 140 mA, CRC, boosted RX gain all 0 (OK) with TCXO 2.4 V. No mesh packet heard yet (see the listen run below) |
| `test_modem` | **pass without SIM.** A7682E, `ATI` revision `A7682M7_V1.11.1`, `AT+CGMR` `A011B15A7682M7`, `AT+SIMCOMATI` build `A7682M7_B15V01_241119`. Cold modem: answers 11.1 s after the rail goes on (PWRKEY pulse needed); warm: 1.5 s. `+CNMP: 2`, `*IMSRCFG: "switch","on"` (answers `ERROR` while the modem is still booting), `+CSCLK: 0`, `+CFGRI: 0,60,120`, `AT+AUTOREGCFG?` `ERROR` (command absent on this firmware), `AT+CSHELL=?` `ERROR`. No SIM: `+CPIN` SIM not inserted, `+CEREG: 0,11`, `+CSQ: 23,99`. `AT+CPOF` + rail off works |
| `test_kbd` | not run yet (needs someone at the keyboard) |
| `test_touch` | **chip identified** without touching: CST66xx (see Q1). `test_touch` now reads the cst66xx info block first and uses STOP + separate read like `hyn_i2c.c`. Touch reports and keys need a finger |
| `test_lora` listen | 10 min of RX on D9 parameters: 10 packets, RSSI -112..-115 dBm (SNR down to -11.5 dB) and a strong neighbour at -57 dBm; one CRC error. Q8 first part closed |
| firmware `tdeckmax` (M3, M0 gauge) | Modem task (`app/Telephony`): cold boot → `no_sim` with the tray empty (after the core fix below), polling for a SIM. BQ27220: 100 %, 4257 mV, +472 mA on USB, full/design 1400 mAh |
| firmware `tdeckmax` (voice notes, D21/D24) | ES8311 driver: mic 2 s at 16 kHz in 2005 ms, left slot RMS ~1270 in a room, right 0. Memo pipeline (MemoUi → memo controller → voice worker → Codec2 700C): a 6.1 s memo recorded, reviewed and discarded from the console (`memo <hash>`, `memo discard`). Two fixes on the way: the UI task must run `AudioCoordinator::poll()` (ratspeak does it in AudioNotify) or the worker never gets the audio hardware; capture DMA buffering raised to 240 ms |
| firmware `tdeckmax` (GNSS, haptics, touch) | GNSS: UART2 at 38400 baud detected, NMEA parsed (482 sentences in 4 min), approximate time from the module correct, **0 satellites indoors** (no fix yet). DRV2605**L** (device id 7) ready; "Strong Buzz" ran (GO set, self-cleared after 203 ms); not felt yet. Touch driver `hal/Touch` (CST66xx) ready, no spurious reports at rest |
| firmware `tdeckmax` (2026-12-09, propagation and GNSS) | Propagation candidates are restored from flash at boot (`[prop] N propagation node(s) restored from flash`, D34); with none heard yet, `prop` shows 0 candidates and the sync ends PROP UNAVAILABLE (expected). GNSS: status bar shows `➤0` indoors; by a window 0-6 satellites, a fix with 4, clock set from it. `gps ubx`: UBX-NAV-TIMEUTC answered, flags 0x37, ~110 ns (D35). |
| firmware `tdeckmax` (2026-12-24, delivery fixes, **to be run**) | 1) Boot: boot announces go out. 2) Learn a peer through the hub, take the hub down with LoRa up, send: `[RUST-LXMF] route on an interface that is down; asking again`, then delivery over LoRa. 3) Two identical messages in a row: two at the receiver. 4) After a reboot, a message for an offline peer reaches the propagation node without waiting for its announce. 5) `[prop] saving propagation nodes failed` no longer appears right after a node is heard. 6) `prop` sync against the node that gave REPLY UNSUPPORTED: note the `[prop]` / `declined ADV` line. 7) Hub-only peer, hub down for over 10 min: two messages stay queued, and both go out within seconds of the hub coming back. 8) Send, reboot without a clock source, send the same text: two messages at the receiver. 9) `mesh`: `queued` is 0 with an empty outbox and once a message is on the air. 10) Hub IFAC edit: still in force after a reboot. |
| firmware `tdeckmax` (2026-12-24, LoRa and hub interfaces, **to be run**) | 1) Log every 30 s: `[LORA_IF] RX: RSSI=... status=0x..` with chip mode 5 (0x5x or 0xDx), and no `Radio was not receiving`. 2) An hour of RX on battery with light sleep: packets keep arriving (RX is no longer restarted after each one), also a split one (`RX SPLIT frame 2`). 3) `announce` and `probe`: TX goes out, RX comes back, `power why` shows DIO1 low at rest (TX_DONE now raises it). 4) Two long messages from an RNode back to back: both arrive. 5) Wi-Fi off with the hub connected: `mesh`/`hub` shows it down at once; on again: it reconnects. 6) If a TX timeout or BUSY timeout is ever logged: LoRa comes back by itself (`Radio recovered`), and between attempts `power` still shows light sleep |
| firmware `tdeckmax` (2026-12-24, silent LTE drops D43, **to be run**) | Wi-Fi off, `lte up`. 1) Right after `PPP up`: `[lte] the modem answers LCP echo`; if it never comes, the A7682E does not answer and that check stays off (`14` §6). 2) `lte`: the IPv4 packet count grows with the hub connected. 3) Hub process stopped on its machine, 15 min: no `closing it to dial again`. 4) Hub's port dropped by a firewall (no RST), 15 min: `asking the resolver` lines, the packet count grows, still no redial. 5) Dead bearer (antenna shielded, or the SIM's data disabled by the operator) with the hub connected: `Connection to ... ended` within 2 min, three `asking the resolver`, `session up but dead`, then a new dial; the next redial 5 min later at the earliest. No `was not sent` lines. Also `Sync now` with the bearer dead from the start: redial about 25 s after `PPP up`. If the modem reports the loss itself, PPP ends earlier: also fine. 6) On demand with a queued message in case 5: the link goes down 5 min after the first `PPP up` |
| firmware `tdeckmax` (2026-12-24, announce stamp D44, **to be run**) | 1) First boot: `[stamp] announces are not stamped yet: search for value 25.00 starts in 60 s`, the boot announce goes out at once with `unstamped`. 2) `stamp` every few minutes: the count grows; tries / seconds of work = hashes per second (estimate 25 000). Meanwhile keys, LoRa RX (`probe`), the hub and a message work as usual, and `power` still shows light sleep on battery. 3) Restart from the Power menu in the middle: the boot line shows the tries and the work done so far, not 0. 4) End: `[stamp] announce stamp found: value ..., N tries, N s of work (N tries/s)`, `[stamp] announcing again, now stamped (interfaces 0x..)` (bit 0 LoRa, bit 1 hub), `[RUST] announce TX ... stamped`, 18 bytes longer than before. Write the figures here and in `05`. 5) Reboot: `[stamp] announces are stamped (value ..., from flash)`, no search, `dbg state` says `"announces_stamped":true`. 6) Change the name: the next announce is still `stamped`. 7) A PC with RNS 1.6.1 and `RNS.Transport.STAMPS_ENFORCED = True` learns the path (`rnpath` or a message to Bothy); before step 4 it did not. |
| firmware `tdeckmax` (2026-12-24, Tools D45, **to be run**) | 1) App list > Tools (`t`): headline and links match `mesh`, `lte`, `wifi`. 2) Pull the SIM tray, switch Wi-Fi off: the problems appear with a reason, and those with an arrow open the right Settings page. 3) Wi-Fi off and LTE data off; Range test on a node that `nodes` lists: an answer within seconds, one question a minute, `[probe]` lines only from the console. The dBm agree with `probe <hex>`. 4) Lock the device: the test goes on (look again after 5 min). Leave the page: it ends. Stop and Start at once: the next question waits for its minute; Stop just after a question: at most one `[LORA_IF] queued TX dropped`, no transmission later. 5) Save my position on: the receiver comes on (`gps`), "My position: saved" once it has a fix; `gps` off again after the test, and the next Start says No. 6) Events: one line for each thing done above. 7) On a PC: `/bothy/tools/events.csv` and `range.csv`; no names, network names or text; `lat`, `lon` only in the rows of step 5. 8) `power sleep` figures with Tools closed as before. 9) Boot log without `nvs_get_blob len fail: played` |
| firmware `tdeckmax` (2026-12-09, I2C) | Regression from the `kbd` task: `[pwr] BQ27220 not answering` at every boot (`requestFrom` returned 0-1 of 2 bytes: another task's transaction overwrote Wire's shared count and buffer), battery `--` for 30 s. With `hal::I2cGuard` on every Wire user: first gauge read good on two boots in a row; keyboard and touch ready. |
| firmware `tdeckmax` soak | 30 min with mesh, modem (CMUX, no SIM) and UI: no reset, heap steady at ~133 KB internal, 362 CMUX frames / 0 bad, 5 paths. The service reported 1 unread LXMF message (content not logged) |
| firmware `tdeckmax` (M1) | Boots in ~10 s to the UI; LittleFS formatted on first boot (the factory image's data did not mount, `-84`); identity created (`[IDMGR] Created identity 0`), LoRa interface up, boot announce sent (209 bytes, ratcheted), announces received (Reticulum flags `0x71`/`0x51`: header type 2 via a transport node, **no IFAC bit**), one `lxmf.delivery` node discovered at 2 hops, 3 paths after ~2 min. E-paper refreshes under the shared SPI lock: partial 701 ms, full 1208 ms, LoRa RX keeps running |

Findings that change the plan:
- **Outgoing LXMF failed whenever the path was not already known** (owner's reply, 2026-12-08 evening). Bothy's
  core defaults to RNS 1.6.1's stamped path requests (`stamp_prs`, `protocol/src/netpolicy.rs`), so
  `request_path` only queues a stamp job; ratspeak's runtime never stepped it, so no path request left the device
  and the message ended `failed` after 7 discovery rounds. `RustInterfacePump::stepPathRequestStamps` now drives
  the job (1024 candidates per pump pass). Measured: stamp in 0.8 s and 5.9 s of work, path to NeURo_Macmini at 3
  hops, link active, message sent. Own announces were still unstamped
  then; the stamp job came on 2026-12-24 (D44, to be run on the device: row above).
- **RI (GPIO7) floats while the modem rail is off.** With `INPUT` the ESP32 counted ~880 false falling edges within
  seconds of `AT+CPOF`; with `INPUT_PULLUP` none. The firmware must use the internal pull-up on GPIO7 (or disable the
  RI interrupt and RI wake whenever the modem is off), otherwise light sleep wakes constantly. `test_modem` now uses
  `INPUT_PULLUP`.
- **Host → device data over USB-Serial/JTAG needs DTR asserted** by the host. With DTR low, writes from the PC time
  out (the chip still prints). Changing DTR resets the chip. `scripts/capture-serial.py` opens the port with DTR high
  and RTS low; `pio device monitor` does this by default.
- The ESP32-S3 USB port failed to enumerate (`error -71`) on the first plug-ins, through the VIA hub and directly;
  it enumerated after download mode (BOOT + RST) and has been stable since, also through the hub.
- **`+CME ERROR: 13` (SIM failure) right after a cold modem boot**, with an empty tray; minutes later the same query
  answers 10 (not inserted). The core treated 13 as fatal; it now retries it while booting
  (`ModemConfig::sim_failure_boot_retries`, host test `sim_failure_after_cold_boot_settles_to_no_sim`).
- **No IFAC on the owner's network** as heard over LoRa from this location (every received packet has bit 7 of the
  flags byte clear). LoRa IFAC stays off; the hub interface uses one (D26, evening).
- PlatformIO's SCons build drops a two-token `-include FILE` from CMake compile options: Codec2's allocator redirect
  never reached the firmware build until the mesh runtime referenced `codec2_create` (link error). Fixed with
  `--include=FILE` in `src/audio/codec2.cmake`.
- Any other host program that grabs Espressif `303a` ACM ports (the owner's companion daemon does) breaks flashing
  and resets the board; stop it during bring-up.

### Results, second session (2026-12-08 evening)

| Area | Result |
|---|---|
| LTE data (D24-D28) | With APN `ibox.tim.it`: PPP up with TIM's DNS from IPCP, `hubrns...:4242` resolved, TCP connected, one announce per hub connection. The attach APN `lte.tim.it...` carried no DNS, gateway or traffic (`02` "Data bearer and DNS on TIM") |
| Hub IFAC (D26) | 13 frames from the hub in 3 min, all unmasked, none dropped; hub transport id learned from the unmasked header; 5 paths, 1 link. Q28 partly answered |
| Side buttons | RST (reset) and BOOT (GPIO0); no volume keys. The TCA8418 reports nothing for them (logged unmapped events: none) |
| Boot watchdog | `task_wdt` on IDLE1 at boot: `MessageStore::loadStartupMetadata` and WriteQueue's scan read LittleFS for > 5 s without blocking (decoded backtraces). Fixed in `MessageTransactions::nextRecord` (one tick every 100 ms); 60 s boot capture clean. **2026-12-09: it came back on 4 boots of 6** with Wi-Fi on: the pending scan (69 records, ~10 s) ran at priority 23 instead of 1. The worker holds `StorageLease` (a recursive mutex) for the whole job; the Wi-Fi task waited once for the flash lock under it, and FreeRTOS keeps an inherited priority until the task holds no mutex at all, so the UI loop and IDLE1 starved for the rest of the scan. `StorageLease` is now a binary semaphore with its own owner/recursion count (only the worker ever blocks on it): 3 boots of 3 clean, scan at priority 1 (13.6 s, shared with the UI) |
| SD card, first insertion | 2026-12-09, 128 GB SDHC: mounted, but `[sd] card setup failed` and every write under `/sd/bothy` failed. FatFs was built without long file names (`CONFIG_FATFS_LFN_NONE`), so `/bothy/transport`, the message records and `*.json.tmp` could not be created. `CONFIG_FATFS_LFN_HEAP=y` in `config/sdkconfig.defaults`: `[SD] Directory structure ready`, `[PERF] WRITE backend=sd ... ok=yes` |
| Message store speed | 2026-12-09, 69 records on LittleFS: one path lookup costs 15-45 ms and loading one message made about ten (deletion markers, tombstones, `.bak`, SD copies), nearly all for names that do not exist. Measured: one message 260 ms, history page 2.4 s (so ~6.6 s to open a 16-message conversation), boot pending scan 14 s. A 4 KB LittleFS cache changed nothing. Read-only operations now answer "does this name exist" from one directory listing (`MessageTransactions::NameCache`, valid for one `FlashStore::generation()`) and enumerate records from it: one message ~55 ms, history page 0.17 s, pending scan 2.3 s; `[mesh] up in 9802 ms` |
| Boot announce without ratchet | `[RUST] announce-order persist/verify FAILED; announcing base-key` on every boot: the announce state is written before signing, and the write was refused while the storage worker held the lease for the pending scan. `RustRatchetStore::prepareAnnounce` now defers while storage is busy (the runtime retries after 1 s): `announce TX 214 bytes ... ratcheted`, and the hub re-broadcast it (230 bytes back over TCP and LoRa, context flag set) |
| Boot screen | Drawn on the device: one full refresh, then one partial per stage, then the shell |
| Voice notes | "Recording stopped" at once: e-paper refresh starved the memo heartbeat (`04`). Console record 6 s → ready → discard with clean phases after the fix; sending to a peer: owner's test |
| Voice notes with Wi-Fi (2026-12-09) | Owner: takes stopped after 2-3 s. Not enough internal RAM, heartbeat wrap across cores, heartbeat gap at start, 80 ms encode budget (`04`). After the fixes: 3.7 / 10.2 / 11.6 s takes back to back, Wi-Fi and hub up. Power off on battery and power-button restart: work (owner) |
| RRC (D31, 2026-12-09) | Console `rrc connect 7039005a...` with Wi-Fi up: path to the owner's hub over TCP (2 hops; once over LoRa), link up and identified, then stuck in "Identifying" with "Command transmission timed out": the HELLO expired in the same `loop()` pass that created it (unsigned wrap of `time - born`, upstream). After the fix: "Connected" to hub "RRC", directory (chatsubo, olografix), `rrc join chatsubo` → joined with 1 unread, `rrc leave` → saved. Internal heap 101 KB free with Wi-Fi, hub and the RRC session up (runtime in PSRAM). Not yet tested: sending to a room (`rrc say`), private notices, reconnect after an uplink change. Step 3 (same day): `rrc connect` through the backend, reboot → `[rrc] reconnecting to 7039005a...` (one Busy retry while the core reads its preferences) → Connected; 100 KB internal free. Owner: nickname changed from the Rooms app's Hub page (after a fix: the page was rebuilt every 5 s by a no-op hub list refresh and lost the typed text). Seen once after reconnect: notice "Busy: some hub messages were not saved" (storage busy with the boot scan?), to watch |
| Half-sent messages (2026-12-09) | Owner: typing while a thread was still loading sent an unfinished message. The shell handled Enter (and the send touch key) as soon as the key was polled, while the characters before it still waited for LVGL; after a stalled UI loop the burst sent only what had reached the box. Reproduced in the simulator (4 of 14 bytes sent). Fixed with one ordered queue for keys and touch keys (`src/ui/InputQueue.h`, `tests/host/test_input_queue`); simulator sends 14 of 14. Flashed, boot clean; the owner's typing test on the device is open |
| Touch key acts twice (2026-12-09) | Owner: one tap on back went back two pages. The CST66xx repeats the key's "down" report while the finger stays on it and `pollTouch` acted on every report. Now it acts on the press edge only (per-key state, cleared by the key's up report, an empty report or 300 ms without reports), like LilyGO's `HynTouch.cpp` `handle_key_report`. `[touch] key id N down/up` is now logged once per press. To check on the device: one tap = one action, and one down/up pair in the log |
| Touch key still acts twice (2026-12-10) | Owner: the fix above did not work, back still counts twice. Cause found by reading the code, not yet confirmed on the device: `pollTouch` forgot the held key when 300 ms had passed since the last report it had read, and checked that before reading. Going back redraws a page (about 0.5 s for a thread), so the loop came back late, forgot the key and took the next "down" repeat of the same press as a new one. Now `src/ui/TouchKeyFilter.h` (host test `tests/host/test_touch_keys.cpp`): the silence timeout is checked only when nothing is waiting, and a key acts at most once every 250 ms. To check on the device: one tap on back from a thread goes back one page, and the console shows one `[touch] key id N down` per tap (a suppressed repeat prints `(ignored: same press)`). |
| RRC room slow to show (D41, 2026-12-10) | Owner: sending works and notifications arrive, but the room says "No messages yet" for a long time. Capture with timing logs: history binding in 63 ms, then 74 s until 8 lines were shown; `task_wdt` on `WriteQ` 45 times between 121 s and 428 s, every backtrace in `rrcTransaction` > `rrcWalk` > `lfs_dir_find`; 14 RRC records written in that time. Cause and fix in `16` D41. **To verify on the device:** open the room and read `[rrc] room shown N ms after it was opened: M lines` (expected: a few seconds the first time, while the room is trimmed from 300 to 100 records once, then about a second); no `task_wdt` lines while messages arrive; More > Clear history empties the room. **After the fix (2026-12-10, same room):** the first build reset the device with `A stack overflow in task WriteQ` right after the connect (the worker had 8 KiB and `rrcTransaction` alone takes 3.4); with the walk's buffers static and a 12 KiB stack the least free stack seen was 4600 bytes (`[store] worker stack: ...`). First opening of the room, which also trims it from 300 to 100 records once: `room shown 20830 ms after it was opened: 8 lines`; no `task_wdt`, no reset, record writes 79-950 ms; the owner: "works much better than before". Still to measure: a second opening (expected about a second) and Clear history. |
| LoRa antenna (D37, 2026-12-09) | Settings > Interfaces > LoRa > Antenna: internal / external SMA on XL9555 P04, logged as `[lora] antenna ...` on a change. First measurement 2026-12-09, indoors, console `probe 233599b1...` (path request; on every link that is up, corrected 2026-12-24, `05` "Tools"; the reply comes from a transport node 1 hop away, the destination is 3 hops): internal -66 to -69 dBm, SNR 12.5-13.8 dB (4 replies); external (SMA) -69 to -76 dBm, SNR 12.2-13.0 dB (6 replies) plus one at -90 dBm / 8.5 dB. Internal was about 5 dB stronger here; the node is close, so repeat at range before drawing conclusions. Round-trip time (2.8-8.7 s) is the path-request stamp and the transport node, not the antenna |
| Power (D38, D42; 2026-12-12) | Clock scaling, tasks that wait and automatic light sleep run on the device: boot, LoRa RX and TX, modem registration, touch keys and the console work with them; a forced light sleep and the automatic ones return (1279 sleeps in a bench run, none rejected). Bench at rest: 95 mW, 82% asleep (`03` "Bench results"). `AT+CURCD=100,1` accepted. Not yet seen: a key through INT (Q30), a URC in light sleep (Q31), a voice note (Q33), hours on battery |
| Power menu | Built; power off is refused on USB (charger REG0B VBUS status). Power off on battery and turning it back on with the power button (+Z side): work (owner, 2026-12-09) |

Not yet covered by an env: ES8311, haptics, GNSS, fuel gauge (step 12) and the power profile (step 13); they come
with M4/M5. Driver notes found while writing them:
- LilyGO's `HynTouch` uses the legacy ESP-IDF I2C driver; on Arduino 3.3 (new I2C master driver) Bothy talks to the
  touch chip through `Wire` with HynTouch's register protocol instead. TODO(M0): pick the driver from the dumps.
- `AT+SIMCOMATI` (named in `02`) is not in the V1.09 manual; `test_modem` sends it and accepts `ERROR`.

## End-to-end tests (`tools/e2e`, 2026-12-24: all 9 scenarios passed on the device)

`tools/e2e/run.sh` drives the device over USB against Python RNS/LXMF on the PC: LoRa through an RNode, the hub over
Wi-Fi. Scenarios, needs, firewall and what is put back at the end: `tools/e2e/README.md`. The runner itself was
checked with `--self-test` (a simulated device over TCP); the 9 scenarios then passed on the real device with a Heltec RNode (2026-12-24).

The firmware side is the `dbg` console of the dev env (`src/boards/tdeckmax/app/DebugConsole.h`). Every answer is one
line, `[dbg] {"cmd":...,"ok":true|false,...}`:

| Command | Answer |
|---|---|
| `dbg check` | running ELF SHA-256 and five isolated checks on the service task (announce admission, LoRa route and link retirement, dropped JOIN, delayed WELCOME, refused settings). Run `tools/e2e/check.py` with PlatformIO's Python to compare the build and check live state before and after |
| `dbg state` | own LXMF address, radio silence, `announces_stamped` (D44), LoRa / Wi-Fi (`saved` = read back from flash, `switch` = in RAM, `effective`) / LTE / uplink / hub (connected, override), paths, links, queued, submitted, internal heap (free, minimum, largest block), uptime, reset reason |
| `dbg path <hex>` | known, hops, interface (`lora`, `hub`), RSSI and SNR of the last LoRa frame |
| `dbg reqpath <hex> [fresh]` | path request sent; `fresh` drops the known path first |
| `dbg announce` | announce sent or queued |
| `dbg send <hex> <bytes> <nonce>` | message `e2e:<nonce>:<filler>` stored for sending: length, SHA-256. The same nonce is never sent twice |
| `dbg status <nonce>` | LXMF status, delivered / pending / failed (messages sent since boot) |
| `dbg recv <hex> <nonce>` | whether the test message with that nonce came from that peer: length, SHA-256 |
| `dbg purge <hex> <nonce> <sha256>` | number of records deleted: only those with that nonce and that text, one by one; never a conversation |
| `dbg hub <host> <port>`, `dbg hub off` | hub in RAM only, without an access code; `dbg state` says when it is on. Edits of the network settings made meanwhile are applied and saved when it ends |
| `dbg reboot` | restart once every write is done (up to 120 s) and no network setting waits to be saved (`net_unsaved`); otherwise an error and no reset, unlike the Power menu |

First run on the device: `dbg state` by hand, then `tools/e2e/run.sh hub-path`; before and after, the console's `hub` must say
"hub set" and "access code (IFAC) hub stored" if they were.

## Acceptance tests (phase-1 "daily carry")

Rewritten 2026-12-09 for D24 (messages and voice over Reticulum, the modem as a data link, cellular calls/SMS
frozen; 112 off for now, D39) and D29 (Wi-Fi). The SMS and call tests of the earlier list are kept at the end and apply only
if `BOTHY_CELLULAR` is turned back on.

Messages and mesh:
- LXMF message to/from a Sideband user over the owner's LoRa network, with delivery confirmation; works after reboot.
- LXMF message to/from a Sideband user over the hub with LoRa out of reach, once over LTE and once over Wi-Fi, with
  delivery confirmation.
- On demand (D25, Q28): a message LoRa cannot deliver within 15 s brings the LTE link up, connects the hub, sends,
  and the link goes down 60 s later; the UI shows the link state throughout.
- An LXMF message that arrives while the device has been idle (light sleep) ≥ 1 h wakes it: notification within
  seconds over LoRa; over the hub within the sync interval the owner chose (Q20 decides whether faster is possible).
- Uplink switch (D29): with "Wi-Fi, then LTE", leaving Wi-Fi range moves the hub to LTE and coming back moves it to
  Wi-Fi, without losing a queued message.
- Own announces are stamped and accepted by a node that enforces stamps (D8, D44; host side proven by `tools/interop` ANN-12).
- Radio silence stops every transmission, LoRa included, until it is turned off.

Voice:
- A voice note recorded with Wi-Fi up reaches a Sideband user and plays back intelligibly on both ends.

Emergency:
- 112 (off for now, D39; before turning `BOTHY_EMERGENCY_CALL` on): dial path tested with the owner present, without
  completing a call, with and without a registered SIM.
- An IT-alert (or operator test broadcast) is shown as an interrupting alert (D19).

UI and power:
- Typing a 100-char message at full speed loses no key and shows each key within ~1.5 s; no full refresh while typing
  (D33, 2026-12-09: replaces "no more than a few partial refreshes"); no ghosting after 1 h.
- Idle ≥ 48 h with LoRa RX on and the modem registered, data on demand (target; measure). Current also measured with
  Wi-Fi connected and idle.

Storage:
- Removing the tray while running does not corrupt the message store (or the UI forces unmount first).
- Identity and messages survive a reboot and a firmware update.

Only if cellular calls/SMS come back (`BOTHY_CELLULAR=1`, owner decision superseding D24):
- Receive an SMS while the device has been idle (light sleep) ≥ 1 h: notification within seconds, stored on SD.
- Incoming call wakes the device, rings (speaker or haptic), shows caller ID, can be answered and hung up.
- Outgoing call with dial pad; DTMF works.
