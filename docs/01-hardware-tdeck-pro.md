# 01 — T-Deck Pro hardware review

> The target is the [LILYGO T-Deck Pro with A7682E](https://wiki.lilygo.cc/products/t-deck-series/t-deck-pro/).
> The original H807 reference below describes a distinct board. It is retained for comparison.
> Verify the schematic for the exact PCB before using any pin assignments or applying power to peripherals.

## Original engineering reference

Primary sources: LilyGO repo `Xinyuan-LilyGO/T-Deck-MAX` @ `64a94511` (2026-11-19): `docs/pinmap.md`,
`lib/TDeckMaxBoard/src/TDeckMaxBoard.h`, schematic `hardware/T-Deck Pro Max V0.1 25-09-11/*.pdf` (8 pages),
README, `docs/A7682E_vs_A7670G.md`; LilyGO wiki T-Deck Max page; Meck `variants/lilygo_tdeck_max`.
**Always prefer `TDeckMaxBoard.h` and the schematic over this summary when writing code.**

## Product facts

- Model code **H807** (Ameridroid lists "915 MHz [H807-01]"; Hubtronics lists an 868 MHz H807). Frequency variants
  433 / 868 / 915 MHz. Buy **868 MHz** for Italy/EU.
- Price on LilyGO store: **$109.87** (2026-11). Also sold on Tindie, Ameridroid (ships with external antenna).
- Announced ~2026-05-22 (Liliputing, eSIM Studios, Notebookcheck coverage). Positioned as a dev kit, not a consumer phone.
- Internally called **"T-Deck Pro MAX"**, hardware revision V3 / "v3.3-250911" in `TDeckMaxBoard.h`
  (`BOARD_T_DECK_PRO_VERSION`), factory UI "v3.4-261117". It is built on the T-Deck Pro and **shares the Pro case**
  (LilyGO statement in store review replies).
- Differences vs T-Deck Pro (README "Revision Update Notes" + LilyGO comparison sheet `hardware/Comparison .jpg`):
  - XL9555 IO expander added.
  - 4G (A7682E) **and** audio codec (ES8311) on the same board (Pro had 4G *or* PCM5102A audio variants).
  - LoRa antenna selection switch (internal/external) controlled by XL9555 (RF switch **SKY13453**).
  - Audio output selection switch (A7682E vs ES8311) controlled by XL9555.
  - DRV2605 haptic motor driver (the unit has a **DRV2605L**, device id 7, 2026-12-08).
  - E-paper **front light** (Pro had none).
  - Keyboard backlight (also on Pro).
  - "3 x touch button" (capacitive buttons below the screen; Meck describes them as part of the touch panel).
  - "QWIIC slot, power button, antenna mode switch" listed as added features in the comparison sheet. **The power
    button is on the +Z long side (`08`), confirmed by the owner 2026-12-08**; it is the charger's QON input and
    nothing else: the public SY6970 schematic `hardware/T-Deck Max A7670G V0.1.PDF`, p.1 (rechecked 2026-12-17), shows `KEY1` (TS35CA) between SY6970 pin 12 (QON) and ground, with no net to the
    ESP32 or the XL9555 (read 2026-12-10). The SY6970 has no register that reports QON, and its INT pin is not
    connected, so **the firmware cannot read this button** (owner asked for "power button locks the screen",
    2026-12-10: not possible through the documented connections). The older A7682E 2025-09-11 schematic uses BQ25896 with QON
    unconnected; the owner's observed SY6970 is consistent with the newer charger topology, but the exact PCB
    revision still needs physical confirmation.
    **QWIIC pins are not documented in pinmap.md** — check the schematic if needed.
- Dimensions: T-Deck Pro wiki gives **120 × 66 × 13.5 mm**; case STLs measure 120.15 × 65.85 mm, ~13 mm stack.
- Battery: README says **3.7 V 1400 mAh**; Max wiki says **1500 mAh**. The BQ27220 reports a design capacity of
  **1400 mAh** (2026-12-08); the label is still unread.
- A board revision using **A7670G** instead of A7682E exists in the repo (`hardware/T-Deck Max A7670G V0.1.PDF`,
  `docs/A7682E_vs_A7670G.md`): same MCU-side GPIOs, different modem footprint. Use neutral modem naming in code.

## SoC

- ESP32-S3, dual-core Xtensa LX7 @ 240 MHz, Wi-Fi 2.4 GHz b/g/n, BLE 5.0.
- **16 MB flash, 8 MB PSRAM — PSRAM is QSPI, not OPI.**
  - LilyGO `boards/T-Deck-Pro.json`: `"memory_type": "qio_qspi"`, flash `qio` @ 80 MHz.
  - Meck Max variant: `board_build.arduino.memory_type = qio_qspi`.
  - LilyGO wiki Arduino settings: "QSPI PSRAM", "QIO 80MHz", partition "16M Flash (3MB APP/9.9MB FATFS)",
    "USB CDC On Boot: Enabled", USB mode CDC+JTAG, upload 921600.
  - Consistency check: GPIO33–37 are used by EPD/SPI on this board; those pins are reserved when OPI PSRAM is used,
    so OPI is impossible here. **ratspeak-handheld's T-Deck Plus env uses `qio_opi` — must change for Max.**
- LilyGO build: `platform = espressif32@6.5.0`, Arduino framework, `-DBOARD_HAS_PSRAM`, `-DARDUINO_USB_CDC_ON_BOOT=1`,
  `-DTINY_GSM_MODEM_SIM7672` (TinyGSM model used for A7682E).
- Download mode: hold BOOT, press/release RST (on the back), release BOOT. Flash with LILYGO Spark,
  esptool, or Espressif Flash Download Tool.

## Shared buses

| Bus | Pins | Devices |
|---|---|---|
| I2C | SDA **GPIO13**, SCL **GPIO14** | ES8311 0x18, touch 0x1A, XL9555 0x20, BHI260AP 0x28, TCA8418 0x34, BQ27220 0x55, DRV2605 0x5A, SY6970 0x6A (BQ25896 0x6B on older boards) |
| SPI | SCK **GPIO36**, MOSI **GPIO33**, MISO **GPIO47** | E-paper (no MISO), microSD, SX1262 |

## Full pin map

### XL9555 IO expander (I2C 0x20) — all outputs. **INT pin is NOT connected to the ESP32** (`BOARD_XL9555_INT = -1`)

| XL9555 | Macro (`TDeckMaxBoard.h`) | Index | Net | Meaning |
|---|---|---|---|---|
| P00 | `BOARD_XL9555_00_6609_EN` | 0 | 6609_EN | HIGH = enable SGM6609 boost → A7682E power rail (VDD4V2) |
| P01 | `BOARD_XL9555_01_LORA_EN` | 1 | LORA_EN | HIGH = power SX1262 |
| P02 | `BOARD_XL9555_02_GPS_EN` | 2 | GPS_EN | HIGH = power MIA-M10Q |
| P03 | `BOARD_XL9555_03_1V8_EN` | 3 | 1V8_EN | HIGH = BHI260AP 1.8 V rail |
| P04 | `BOARD_XL9555_04_LORA_SEL` | 4 | LORA_SEL | **HIGH = internal antenna, LOW = external (SMA)** |
| P05 | `BOARD_XL9555_05_MOTOR_EN` | 5 | M_EN | DRV2605 enable |
| P06 | `BOARD_XL9555_06_AMPLIFIER` | 6 | SHUTDOWM (sic) | HIGH = enable speaker amp NS4150B |
| P07 | `BOARD_XL9555_07_TOUCH_RST` | 7 | T_RST | touch reset, active LOW |
| P10 | `BOARD_XL9555_10_PWRKEY_EN` | 8 | PWRKEY_EN | drives A7682E PWRKEY through an NPN (HIGH = key pressed) |
| P11 | `BOARD_XL9555_11_KEY_RST` | 9 | KEY_RST | keyboard reset, active LOW |
| P12 | `BOARD_XL9555_12_AUDIO_SEL` | 10 | AUDIO_SEL | **HIGH = A7682E audio to speaker, LOW = ES8311** |
| P13–P17 | `BOARD_XL9555_13..17` | 11–15 | NC | reserved |

**Reset state (datasheet + schematic, read 2026-11-25; not verified on hardware → Q23 in `09`):** the XL9555 datasheet
(`references/_txt/XL9535_C561273.txt` §9.2.5) says all ports are inputs with a pull-up to VCC at reset, so every
net above is pulled weakly HIGH from power-on until the firmware configures the expander. Schematic p.1 shows
`6609_EN` going to the SGM6609 EN pin through R67 10 kΩ with no pull-down visible, so the modem rail is *probably*
enabled during that window (*inferred*). Schematic p.6 shows the PWRKEY transistor Q5 with R55 1 kΩ in series and a
10 kΩ base resistor to ground, which should keep PWRKEY released against a weak pull-up (*inferred*; the pull-up
value is not in the datasheet text). The expander has no reset line to the ESP32: its outputs keep their state
across an ESP32 reset (**confirmed on the device 2026-12-08**: after the factory firmware, `test_xl9555` read config
`P0=0x00 P1=0xF8` before its first write). Schematic p.1 also carries the note "6609_EN-----IO41"; GPIO41 is the front light in
`TDeckMaxBoard.h` and the net goes to XL9555 P00 on p.7, so the note looks like a leftover from the T-Deck Pro
(*inferred*).

Meck's documented safe default for P07..P00: `TOUCH_RST=1, AMP=0, MOTOR_EN=0, LORA_SEL=1, 1V8=1, GPS=1, LORA=1, 6609=0`.
`TDeckMaxBoard.h` also defines `XL9555_GPIO(pin)` = `0x100 + pin` to express expander pins in a GPIO-like namespace.

### E-paper (GDEQ031T10, controller UC8253, 320×240 / 240×320 portrait)

| Function | GPIO |
|---|---|
| DC | 35 |
| CS | 34 |
| BUSY | 37 |
| RST | 9 |
| SCK / MOSI | 36 / 33 (shared) |
| Front light PWM (`BOARD_EPD_BL`) | **41** |

### Touch (CST328 per pinmap/Meck; CST3530 per wiki — the unit is **CST66xx/CST3530**, 2026-12-08), I2C 0x1A

| Function | GPIO |
|---|---|
| INT | 12 |
| RST | XL9555 P07 |

Note: LilyGO replaced the discontinued CST328 with **CST3530** on T-Deck Pro v1.1 (repo issue #37, different init:
CST328 uses `cst3xx_fuc`). The Max wiki says CST3530; pinmap/Meck say CST328. **Resolved 2026-12-08:** the owner's
unit answers the cst66xx info read (chip type 0xCACA220E, 3 keys, 240 x 320) and not the cst3xx one; Bothy's driver
is `src/boards/tdeckpro/hal/Touch` (cst66xx protocol only).
LilyGO ships a `HynTouch` library and examples `touch_hyn_core`, `Elink_paper/touch`.

### Keyboard (TCA8418 matrix controller), I2C 0x34

| Function | GPIO |
|---|---|
| INT | 15 (LilyGO's `keypad.ino` only polls the chip; Bothy waits on this line since 2026-12-12 and falls back to polling if it does not follow the chip, `09` Q30) |
| Backlight PWM (`BOARD_KEYBOARD_LED`) | 42 |
| RST | XL9555 P11 |

### IMU BHI260AP, I2C 0x28 — INT GPIO21, RST not wired, power via XL9555 P03.

### Haptics DRV2605 (DRV2605L on the unit), I2C 0x5A — enable via XL9555 P05.

### LoRa SX1262 (module **S62F**, embedded 32 MHz TCXO)

| Function | GPIO / mapping |
|---|---|
| CS (NSS) | 3 |
| RST | 4 |
| IRQ (DIO1) | **5** |
| BUSY | 6 |
| SCK/MOSI/MISO | 36/33/47 (shared) |
| Power | XL9555 P01 |
| Antenna select | XL9555 P04 (HIGH internal); user choice in Settings > LoRa (D37) |

Radio init values used by LilyGO examples and Meck for this board:
- `setTCXO(2.4)` → **DIO3 TCXO 2.4 V** (Meck: `SX126X_DIO3_TCXO_VOLTAGE=2.4f`). *T-Deck Plus in ratspeak uses 1.8 V — do not copy.*
- `setDio2AsRfSwitch()` → DIO2 drives the RF switch.
- Current limit 140 mA, RX boosted gain on, TX power up to +22 dBm (respect EU limits, see `09`).
- LilyGO factory LoRa demo uses sync word 0xAB, preamble 15, CRC off — **irrelevant for Reticulum/RNode framing**.

### GNSS MIA-M10Q (u-blox)

| Function | GPIO |
|---|---|
| PPS | 1 |
| Module TX → MCU RX (`BOARD_GPS_RXD`) | 2 |
| Module RX ← MCU TX (`BOARD_GPS_TXD`) | 16 |
| Power | XL9555 P02 |

Serial name in LilyGO code: `SerialGPS = Serial2`.

**On the device (2026-12-08):** the module answers at 38400 baud right after the safe defaults (P02 HIGH); indoors it
reports 0 satellites but sends NMEA with a plausible time. **First fix (2026-12-09, late afternoon, weak sky view):** 0-5 satellites in
use, oscillating; one valid RMC with 4 satellites set the clock (`[GPS] System time synced`, `[time] clock set (GNSS)`),
then the fix was lost again. A fix with a clear sky view is still to be seen. **UBX on the same UART works (2026-12-09):** the module answers a
UBX-NAV-TIMEUTC poll at 38400 baud alongside NMEA (flags 0x37: validTOW, validWKN, validUTC, UTC standard 3;
accuracy ~110 ns with 5-6 satellites); D35 uses it to set the clock before a fix. Before that, the owner reported no clock after a day outdoors. The status bar now shows the satellites in use ("➤N", with a
check mark on a fix; `FirmwareBackend::pollGnss`) so the next outdoor run can tell "no satellites" from "not long enough". Haptics: the part is a **DRV2605L** (STATUS device id 7).
Touch: **CST66xx** family (Hynitron), 3 touch keys, 240 x 320 (`09` Q1).

### Modem A7682E (via RS0104 level shifter; VCCA = modem VDD_EXT 1.8 V)

| Function | GPIO / mapping | Notes |
|---|---|---|
| RI | **7** | wakes host on call/SMS/URC |
| DTR | **8** | `BOARD_A7682E_ITR` alias `BOARD_A7682E_DTR`; drives modem sleep (`AT+CSCLK=1`) |
| Modem RXD (MCU TX) | 10 | net name from modem side |
| Modem TXD (MCU RX) | 11 | net name from modem side |
| Power rail | XL9555 P00 | SGM6609 boost, 220 µF bulk cap near module |
| PWRKEY | XL9555 P10 | |

LilyGO code: `SerialAT = Serial1`, `SerialAT.begin(115200, SERIAL_8N1, BOARD_A7682E_TXD /*rx=11*/, BOARD_A7682E_RXD /*tx=10*/)`.
Modem USB (VBUS/DP/DM) goes only to test points TP3–TP6 → USB not connected, good for modem sleep.

### microSD — CS GPIO48, shared SPI. Combined socket with the nano-SIM (see `08`).

### ES8311 audio codec, I2C 0x18 (I2S)

| Signal | GPIO |
|---|---|
| MCLK | 38 |
| SCLK/BCLK | 39 |
| LRCK | 18 |
| `BOARD_ES8311_ASDOUT` | 40 |
| `BOARD_ES8311_DSDIN` | 17 |

Pinmap warning: macro names follow the existing code convention; read from the codec side the directions can look
reversed (schematic box on page 8 lists I2S_ASDOUT→IO17, I2S_DSDIN→IO40). **Verified 2026-12-08:** the ESP32 receives the
microphone on GPIO17 and transmits on GPIO40 (LilyGO's mapping); the microphone is on the left I2S slot (`09` Q7).

### Other

- BOOT button GPIO0. RST button on the back. **Confirmed on the device 2026-12-08:** these are the two side buttons
  (no volume keys). RST is a hardware reset; BOOT is readable after boot (active LOW) and the V3.4 proposal uses it to lock or show the PIN screen
  (one action per debounced press, no auto-repeat).
- Battery: charger **SY6970 (0x6A)** on newer boards, **BQ25896 (0x6B)** on older ones ("now deprecated");
  fuel gauge **BQ27220 (0x55)**. Detect charger by I2C address at runtime. The owner's unit has the **SY6970**.
- LTR-553ALS light sensor existed on the Pro (marked obsolete); it is **not** in the Max I2C table.
- Board identification: run LilyGO **WireScan**; Max = DRV2605 (0x5A) **and** XL9555 (0x20) present.

## Schematic notes (T-Deck Pro Max V0.1 25-09-11, 8 pages)

- Page 5: A7682E (MOD_A7682E_85): UART1 TXD/RXD/DTR/RI used; UART3 and DBG_UART to test points; USB to test
  points; NETLIGHT/STATUS LEDs; MICP/MICN (pins 9/10), SPK1P/SPK1N (11/12); SIM1 (USIM_DET/DATA/CLK/RST/VDD) wired;
  SIM2 unused; GSM_ANT to IPEX connectors.
- Page 6: level shifter RS0104 (7682_RI/DTR/RXD/TXD ↔ IO7/IO8/IO10/IO11); **combo socket WL-SIM3IN2-238**
  carrying both SIM1 and microSD signals; PWRKEY NPN driver from PWRKEY_EN; **dedicated MEMS microphone wired to
  modem MICP/MICN**; SPK filter to A7682E_OUTP/OUTN.
- Page 8: ES8311 with its own analog mic **MIC-4103**; two RS2257 analog switches select A7682E_OUT vs ES8311_OUT
  (AUDIO_SEL) → OUTP/OUTN → headphone connector U23 and NS4150B class-D amp (SHUTDOWM = XL9555 P06) → speaker
  connector (PH-2-WO).

## Datasheets present in the LilyGO repo `hardware/`

GDEQ031T10.pdf, UC8253.pdf, XL9535 (XL9555 family), drv2605.pdf, MIA-M10Q datasheet + integration manual,
touch-CST328_V2.2.pdf, touch_CST66xx app note, A7682E_Hardware_Design_V1.05.pdf, A76XX AT Command Manual V1.04 and
V1.09, A76XX app notes (Audio, Sleep Mode, IMS XML update, GNSS, HTTP(S), SSL, MQTT, FOTA, LBS, VSIM, CNETCI,
CTBURST, Linux USB), A7682M7 firmware release note (A011B05, 2023-01-28), SKY13453 RF switch, tca8418.pdf,
ES8311 datasheet + user guide, S62F_Lora.pdf, PCM5102A (Pro audio variant), schematics (A7682E and A7670G variants).
Run `scripts/fetch-references.sh` to get them locally.
