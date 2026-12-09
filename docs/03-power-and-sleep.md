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
| MIA-M10Q | tracking, default constellations, 3 V | ~10.5 mA VCC + 2.4 mA V_IO typ | MIA-M10Q datasheet, Table 16 |
| MIA-M10Q | software standby | 120 nA VCC + 46 µA V_IO (3.3 V) | same, Table 18 |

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
6. GPS (XL9555 P02, on demand since D38, below), IMU 1.8 V rail (P03), haptics (P05), amp (P06) off unless needed.
7. LTE data (`14`, back by D24): off by default, up only while syncing; a held-open TCP connection keeps the modem
   out of sleep. Messages that must arrive while idle come over LoRa (SMS is frozen by D24); how long the Reticulum
   TCP hub stays connected is a power trade-off to measure (`09` Q19, Q20).
8. Optional "airplane" profiles: modem rail off (P00 LOW after `AT+CPOF`) for mesh-only days.
9. Battery telemetry from BQ27220 (read only in the firmware, 2026-12-08); charger control/status via SY6970 (0x6A,
   the owner's unit) or BQ25896 (0x6B) — detect at boot.
10. Use the shared-SPI mutex so e-paper updates never block LoRa reads (see `04`).

## State of the firmware (discovery 2026-12-10)

Owner's frame (D38): battery life is a goal, 48 h idle is the floor and longer is better; no feature may be lost;
LoRa + LTE first, Wi-Fi later.

Already in place: modem DTR sleep (`ModemCore` sends `AT+CSCLK=1` and `AT+CFGRI=1` after every boot, DTR HIGH when
idle, `holdAwake` for PPP), RI with pull-up and interrupt, Wi-Fi modem sleep, panel power-off between refreshes,
battery from the BQ27220, power off through BATFET_DIS.

Not in place: **light sleep is configured but never entered.** `CONFIG_PM_ENABLE` and tickless idle are set
(`config/sdkconfig.defaults`), but nothing calls `esp_pm_configure`, so the CPU runs at its full clock all the time.
Tickless idle would not help yet anyway, because every task polls:

| Task | Wakes every | Where |
|---|---|---|
| `device-service` (src/core) | 1 ms (`vTaskDelay(1)` after each `tick()`) | `src/core/runtime/ServiceRunner.cpp` |
| UI loop | 5 ms (`delay(5)`) | `main.cpp` `loop()` |
| `kbd` | 10 ms (TCA8418 over I2C), although its INT (GPIO15) is wired | `hal/Keyboard.cpp` |
| `modem` | ≤ 20 ms (UART1 polled) | `app/Telephony.cpp` |

Things light sleep will have to handle (to check one by one, nothing measured yet):
- **Wake sources:** DIO1 and RI use `attachInterrupt` on an edge; light sleep wakes on a *level*
  (`gpio_wakeup_enable`). DIO1 stays high until the IRQ is read, keyboard INT stays low, RI stays low ≥ 60 ms, so
  levels work, but a level wake must be disabled until the task has served it, or the chip wakes in a loop.
- **USB console:** `ARDUINO_USB_CDC_ON_BOOT=1` uses the USB Serial/JTAG, which stops in light sleep. Plan: a PM lock
  while VBUS is present (the charger already tells), so nothing changes on the bench and light sleep happens on
  battery only; the power log on SD is the diagnostics there.
- **Modem UART:** bytes that arrive while the CPU sleeps are lost: a PM lock while PPP or AT traffic is running.
  Outside PPP, Q20 decides (does incoming TCP data pulse RI?).
- **Front light (LEDC PWM):** LEDC stops in light sleep unless it runs from the RC_FAST clock; *to verify on IDF
  5.5*, else a PM lock while the light is on.
- **The ESP32's clock in light sleep** runs from a less precise clock: the GNSS daily refresh (below) corrects it.

Always-on parts found: the GNSS rail (fixed by D38, below); the IMU 1.8 V rail (P03) and the haptics rail (P05,
`Haptics::begin` turns it on and nothing turns it off): currents unknown, the power log measures them; front light
and keyboard backlight follow Settings with no timeout.

## GNSS on demand (D38, 2026-12-10)

The MIA-M10Q draws ~10-12 mA at 3 V while tracking with the default constellations (GPS+GAL+BDS B1I: VCC 10.5 mA +
V_IO 2.4 mA) and up to ~13-15 mA while acquiring (datasheet Table 16): more than the SX1262 in continuous RX. Until
D38 it was on for the whole boot. Bothy uses it for the clock only, so `src/power/GnssPolicy.h` (host tests
`tests/host/test_gnss_policy.cpp`) powers it in windows; `app/Mesh` applies it in the service task and switches
XL9555 P02 through `bothyGnssPower` (`main.cpp`, which also leaves GPS_TX as an input while the rail is off):

| Window | Opens | Ends |
|---|---|---|
| Clock sync | at boot, while the clock is not synchronized | the clock is synchronized (GNSS, or SNTP over an uplink), or 15 min; without a clock the next window waits 30 min, then twice as long each time up to 4 h |
| Daily refresh | 24 h after the last window, clock synchronized | the next GNSS time sync, or 15 min |
| Console hold | `gps on` (15 min), `gps ubx` while off (5 min) | the hold expires |
| Location | Settings: GNSS location on (default off) | the setting goes off (same as before D38) |

Nothing is lost: the clock is set as before (GNSS, SNTP, network time as the UI's fallback); indoors without a clock
the retries get slower (worst case 4 h until the next try outdoors, `gps on` forces one). The status bar shows the
satellites only while the receiver is powered. `GPSManager` now seeds the clock from NVS once per boot (it ran on
every `begin()`, which would have set an unsynchronized clock back at each window). Open: Q29 (start time after the
rail was off; whether V_BCKP keeps the receiver's RTC).

## Power log (D38, 2026-12-10)

`app/PowerLog` appends to `/bothy/power/log.csv` on the SD card (rows formatted by `src/power/PowerRow.h`, host tests
`tests/host/test_power_row.cpp`). The fuel gauge is read every 10 s (`FirmwareBackend::pollBattery`). A row is
written every minute (`why` = `t`), at once when anything in the state columns changes (`s`, with the state of the
period that just ended; at most one every 5 s, so a state shorter than that is folded into the next period), and at boot (`b`). Rows wait in RAM and are appended every 5 minutes (or past 3 KB), before
a restart or power off, and with the console `power flush`; without a card the newest 8 KB are kept. Past 4 MB
(~4 weeks) the file becomes `log.1.csv`. Console `power` prints the last reading, the state and the log's status.

| Columns | Meaning |
|---|---|
| `up_s`, `utc` | seconds since boot; UTC (0 while the clock is not synchronized) |
| `mv`, `ma_mean`, `ma_min`, `ma_max`, `n` | battery voltage; the gauge's Current readings in the period (TI sign: < 0 = discharging) and how many |
| `avg_ma`, `rem_mah`, `soc`, `temp_dc` | the gauge's AverageCurrent, RemainingCapacity (its fall over hours is the true average drain), %, 0.1 °C |
| `epd` | e-paper refreshes in the period |
| `usb`, `lora`, `modem`, `data`, `hub`, `wifi`, `gnss` | VBUS; SX1262 up; `model::ModemState` (0 off … 3 idle); `model::DataLink` (0 down, 2 up); hub connected; `model::WifiState`; GNSS powered |
| `front`, `kbd_light`, `silence`, `cpu_mhz` | front light 0-3; keyboard backlight; radio silence; CPU clock |
| `modem_sleep`, `sd`, `rrc` | DTR HIGH (the modem may sleep); SD mounted; RRC session open |
| `rails` | XL9555 output word in hex: bit n = P0n, bit 8+n = P1n (P00 modem rail, P01 LoRa, P02 GNSS, P03 IMU 1.8 V, P04 antenna, P05 haptics, P06 amplifier, P07 touch reset, P10 PWRKEY, P11 keyboard reset, P12 audio route) |

Only levels, counts and states: no message text, names, numbers, positions or network names. With USB connected the
current is the charge current: analyse the rows with `usb` = 0.

## Plan (D38)

1. **Done 2026-12-10:** power log on SD; GNSS on demand. On the device: a baseline on battery (a few hours idle with
   LoRa RX and the modem registered) from the log.
2. Rails and CPU clock: IMU and haptics rails off unless used (haptics on for the buzz only); dynamic frequency
   scaling (`esp_pm_configure` with light sleep still off, minimum 80 MHz). Measure each from the log.
3. Tasks wait for events instead of polling: `kbd` on its INT, the UI loop until the next LVGL timer or input, the
   modem task on UART events, the core's service task until its next deadline (`src/core`, the delicate part).
4. Light sleep on battery: level wake on DIO1/RI/keyboard/touch/BOOT, PM locks for USB, PPP, voice notes and panel
   refreshes; then the ≥ 48 h run (`09` acceptance).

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
