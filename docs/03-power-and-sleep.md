# 03 — Power budget and sleep strategy

## Measured-by-datasheet figures

| Block | State | Current | Source |
|---|---|---|---|
| SX1262 (S62F module) | RX boosted | **5.6 mA** | S62F datasheet (IDDR) |
| SX1262 | Sleep | 0.57 µA typ | S62F datasheet |
| SX1262 | Standby RC / XOSC(TCXO on) | 0.56 mA / 1.96 mA | S62F datasheet |
| SX1262 | TX +20 dBm | 103–107 mA | S62F datasheet |
| A7682E | LTE sleep / idle | **2 mA** / 12 mA typ | A7682E HW design V1.05, Table 35 |
| A7682E | GSM sleep / idle | 3 mA / 16 mA typ | same |
| A7682E | peak (2G burst) | up to 2 A | same |
| A7682E | LTE data @ 23 dBm | 417–837 mA typ (band/bandwidth dependent) | same, Table 35 |
| E-paper | static image | ~0 | e-paper property |
| ESP32-S3 | light sleep | a few hundred µA (Espressif datasheet; **not verified in this research**) | — |

Unknown (must be measured on the board): SGM6609 boost quiescent, SY6970 charger, BQ27220, level shifter, LDOs,
front light and keyboard backlight leakage, MIA-M10Q off-state, BHI260AP.

## Idle budget estimate (author's estimate — measure it)

LoRa RX continuous (5.6) + modem LTE sleep (2) + ESP32-S3 light sleep (~0.3) + board overhead (unknown)
≈ **8–10 mA** → with 1400 mAh ≈ **5–6 days idle on paper**; with real use, plan for **2–3 days**.

Treat 8–10 mA as a **lower bound**, not an estimate of the battery current: the figures above are rail currents at
different voltages added as if they were battery current. The modem's 2 mA is at its 3.8–4.2 V rail behind the
SGM6609 boost converter, whose light-load efficiency and quiescent current are unknown; the SX1262 and ESP32
figures are at 3.3 V behind their own regulator. Only the measurement in Q6 gives the real number.

Why LoRa must stay in continuous RX: Reticulum/RNode peers send short preambles (ratspeak default 18 symbols);
SX1262 RX duty-cycling (`SetRxDutyCycle`) only works if senders use preambles long enough to cover the sleep window,
which other nodes will not do.

## Wake sources (all direct GPIOs; GPIO0–21 are RTC-capable on ESP32-S3 → usable for light *and* deep sleep ext wake)

| Source | GPIO | Notes |
|---|---|---|
| SX1262 DIO1 (packet RX/TX done) | 5 | packet stays in SX1262 buffer until read |
| Modem RI | 7 | SMS 120 ms pulse; call 5.9 s low repeating; other URCs 60 ms only with `AT+CFGRI=1` (Bothy sets it, see `02`) |
| Keyboard TCA8418 INT | 15 | |
| Touch INT | 12 | |
| IMU INT (BHI260AP) | 21 | optional (raise-to-wake) |
| BOOT button | 0 | |
| Timer | — | Reticulum housekeeping (announces, path expiry, LXMF retries) |

XL9555 INT is **not** connected → the expander cannot wake the MCU (it is outputs only anyway). XL9555 outputs keep
their state during ESP32 light sleep (it's an external I2C chip).

## Strategy

1. ESP32-S3 in **automatic light sleep** (ESP-IDF power management / tickless idle) with GPIO wake on 5, 7, 12, 15.
   Use FreeRTOS tasks blocked on queues/notifications, not polling loops.
2. SX1262 always in RX; read the packet on DIO1, then go back to sleep.
3. Modem: `AT+CSCLK=1` and DTR (GPIO8) HIGH when idle → modem sleeps (~2 mA) but still receives calls/SMS; pull DTR LOW
   before sending AT commands; wait for the UART to wake. Do **not** use PSM/eDRX features that make the phone unreachable.
   Set `AT+CFGRI=1` so that RI announces every URC: a URC that arrives without an RI pulse while the ESP32 is in light
   sleep can be lost or truncated, because the UART is not a wake source here (*inferred*, test in M4).
4. E-paper: refresh only on content change; batch keystrokes; full refresh occasionally to clear ghosting; power off
   the panel controller (hibernate) between updates.
5. Front light (GPIO41) and keyboard backlight (GPIO42) PWM: off by default, timed on with input.
6. GPS (XL9555 P02), IMU 1.8 V rail (P03), haptics (P05), amp (P06) off unless needed.
7. LTE data (`14`, back by D24): off by default, up only while syncing; a held-open TCP connection keeps the modem
   out of sleep. Messages that must arrive while idle come over LoRa (SMS is frozen by D24); how long the Reticulum
   TCP hub stays connected is a power trade-off to measure (`09` Q19, Q20).
8. Optional "airplane" profiles: modem rail off (P00 LOW after `AT+CPOF`) for mesh-only days.
9. Battery telemetry from BQ27220 (read only in the firmware, 2026-12-08); charger control/status via SY6970 (0x6A,
   the owner's unit) or BQ25896 (0x6B) — detect at boot.
10. Use the shared-SPI mutex so e-paper updates never block LoRa reads (see `04`).

## Wi-Fi (D29, 2026-12-08)

Off by default. While on it stays associated with modem sleep (`WiFi.setSleep(true)`, wake per DTIM); the current
while associated and idle is not measured yet (add to Q19's power run). With the default priority (Wi-Fi, then LTE)
LTE data stays off while Wi-Fi is connected, so at home the expensive link is not used.

## Power off and restart (2026-12-08)

App list > Power: **Restart** or **Power off**. Both first run the core's maintenance barrier (`Operation::Restart` /
`PowerOff`: radio quiesced, storage writes finished; 8 s fallback). Power off draws an "off" picture (e-paper keeps it),
turns the modem off (`AT+CPOF`), holds the touch controller in reset (as LilyGO's `ui_shutdown_on()`), then sets
BATFET_DIS (charger REG09 bit 5, SY6970 and BQ25896, XPowersLib) to cut the battery path. With USB connected (REG0B
VBUS status not 0) that cannot switch the device off, so Bothy refuses before stopping anything. Turning it back on:
the power button on the +Z long side (owner, 2026-12-08) or USB (XPowersLib: "powered on by pressing the PWR button
or by connecting the power supply"). *Not yet tried on this board:* that the button turns it on after BATFET_DIS.
