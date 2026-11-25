# 09 — Bring-up checklist, open questions, test plan

## Open questions (cannot be settled from documents — verify on the real unit)

Each question is mapped to the roadmap step that closes it in `10` → "Open questions → where they close".
Q16 can be closed without hardware (steps A2–A3). Q17–Q21 are parked: LTE data and the gateway were deferred by the
owner on 2026-11-25 (`16`, D1). Q4 and Q22 decide whether LTE-only (D11) is possible; during testing the modem stays
in automatic mode and Bothy does not write `AT+CNMP` (D15).

| # | Question | How to verify |
|---|---|---|
| Q1 | Is the board a Max (and which charger/touch chip)? | Flash LilyGO WireScan: expect 0x5A (DRV2605) + 0x20 (XL9555); charger 0x6A (SY6970) or 0x6B (BQ25896); touch 0x1A (CST328 vs CST3530 → read chip ID) |
| Q2 | SIM size/location/tray, orientation of sides | Inspect; expected nano-SIM on a tray shared with microSD, slot next to USB-C |
| Q3 | Modem firmware and IMS | `ATI`, `AT+SIMCOMATI`, `AT+CGMR`; `at*imsrcfg="switch"`; `AT*IMSREAD` |
| Q4 | VoLTE with the owner's SIM/operator | In automatic mode (`AT+CNMP?` answers 2; **do not write `AT+CNMP`**, D15): check `at*imsrcfg="switch"`, place and receive a call, and read `AT+COPS?` / `AT+CPSI?` during the call: access technology stays on LTE (7) = VoLTE, drops to GSM (0) = CSFB |
| Q5 | Echo in speakerphone calls | Real calls with `AT+CSDVC=3`, tune `AT+CLVL`, `AT+CMICGAIN`, `AT+COUTGAIN` |
| Q6 | Real idle current | USB power meter/Nordic PPK on battery: baseline, LoRa RX, modem sleep, light sleep |
| Q7 | ES8311 I2S direction (ASDOUT/DSDIN naming) | Loopback test record → play |
| Q8 | Interop of the chosen stack with the owner's network | Python `rnsd` + RNode on the same params; Sideband/NomadNet LXMF both directions, ratchets, propagation node, IFAC if used |
| Q9 | Front light / keyboard backlight PWM ranges, touch-key mapping. Legends are heart / circle / send (LilyGO product photo, `images/LILYGO-T-DECK-MA_7.webp`, 2026-11-25); still unknown which events the touch controller reports for them. The UI uses heart = back, circle = face ↔ app list, send = main action (`src/ui/Shell.h`) | Examples `Elink_paper/*`, `keypad` |
| Q10 | QWIIC connector pins | Schematic |
| Q11 | Battery capacity (1400 vs 1500 mAh) | Label / BQ27220 design capacity / full discharge |
| Q12 | ESP32-S3 chip revision/date code; any eFuse pre-burned by LilyGO | `esptool.py chip_id`, `espefuse.py summary` (read-only — **burn nothing**) |
| Q13 | Is header P6 (UART0: 3V3/TX/RX/GND, schematic p.2) reachable from outside the case? Is it the "QWIIC slot"? | Open the case and inspect |
| Q14 | Call MEMS mic powered only by the modem MICP line (schematic p.6)? | Modem rail off (P00 LOW) → probe U22 VDD |
| Q15 | Hidden/undocumented AT commands on the A7682E (e.g. `AT+CSHELL`, root shell on SIM7600G, CVE-2025-26412) | `AT+CSHELL=?` once, note the answer; `AT+AUTOREGCFG?` should be disabled |
| Q16 | Toolchain: pioarduino 55.03.x `framework = arduino, espidf` builds an SB/FE-capable bootloader and links the ratspeak Rust core | Build-only test env, no eFuse burning (see `13` §5, step S0). **Part 1 done 2026-11-25 (A2):** envs `tdeckmax` and `tdeckmax_release` build on pioarduino 55.03.313 (Arduino 3.3.13, ESP-IDF 5.5.6) with the bootloader compiled from source; PSRAM quad, memory protection, stack protector, power management with tickless idle all accepted. The SB/FE half is moot with D7. **Part 2 done 2026-11-25 (A3):** the Rust core, rebuilt without rsLXST with the pinned esp toolchain 1.95.0.0, links into `tdeckmax` and `tdeckmax_release`; `rs_handheld_rns_*` symbols present in the ELF |
| Q17 | CMUX + PPP together on the A7682E with `esp_modem` (A7670 has a known CMUX-exit bug and 2-byte CMUX payload issue per the esp_modem docs) | `test_modem_data` steps 1–2 in `14` §8 |
| Q18 | Does a CSFB voice call suspend or drop the PDP context? Does data resume after hang-up? | `14` §8 step 3, with and without VoLTE |
| Q19 | Modem current with PPP up but idle (RRC connected), and time to return to CSCLK sleep after PPP closes | Power meter, `14` §8 step 4 |
| Q20 | Can incoming TCP data wake the host (RI with `AT+CFGRI=1`, or via CMUX) while the modem sleeps? | Open a socket to a test server, let the modem sleep, send data, watch GPIO7 |
| Q22 | Do SMS arrive and leave while the modem is registered on LTE only (SMS over IMS or over SGs on TIM)? | Needs LTE-only mode, which is an NV write: run it only when the owner approves the `AT+CNMP=38` write (D11, D15), then send and receive an SMS and switch back |
| Q23 | State of the XL9555 pins between power-on and the first I2C write. The datasheet says all ports reset to inputs with a pull-up; the schematic shows no pull-down on `6609_EN` (10 kΩ in series to the SGM6609 EN pin, p.1), and a 10 kΩ base pull-down on the PWRKEY transistor (p.6), see `01` | Hold the ESP32 in download mode after a cold power-on and measure VDD4V2 and the modem PWRKEY pin |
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

## Acceptance tests (phase-1 "daily carry")

- Receive an SMS while the device has been idle (light sleep) ≥ 1 h: notification within seconds, stored on SD.
- Incoming call wakes the device, rings (speaker or haptic), shows caller ID, can be answered and hung up.
- Outgoing call with dial pad; DTMF works.
- LXMF message to/from a Sideband user over the owner's LoRa network, with delivery confirmation; works after reboot.
- Typing a 100-char message does not trigger more than a few partial refreshes.
- Idle ≥ 48 h with LoRa RX on and modem registered (target; measure).
- Removing the tray while running does not corrupt the message store (or the UI forces unmount first).
