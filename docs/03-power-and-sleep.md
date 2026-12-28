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

**Measured 2026-12-12:** 22.4 mA at 4.22 V (95 mW) on the bench with light sleep, the chip asleep 82% of the time
("Bench results"); before the power work the same state drew 248 mW, 59 mA at that voltage. The gap to this
estimate is the time the chip is still awake and the board's other consumers ("Other consumers").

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

Status 2026-12-12: 1 to 4, 7, 9 and 10 are in the firmware ("State of the firmware"); the panel is powered off
between refreshes, not put in deep sleep (40 µA against 1 µA, "Other consumers"). Not done: the timeout of the two
lights (5: they follow Settings and keep the chip awake while on) and the IMU rail (6: still on, its draw is
unknown). 8 is the modem switch in Settings > Interfaces.

## State of the firmware (2026-12-12)

Owner's frame (D38, D42): battery life is a goal, 48 h idle is the floor and longer is better; no feature may be
lost; LoRa + LTE first, Wi-Fi later; where a figure was never measured, the datasheet's is used.

In the firmware:

- **Automatic light sleep and CPU clock scaling** (`app/PowerManager`, "Light sleep in the firmware" below): the
  chip sleeps whenever every task is blocked, and whoever needs it awake holds it awake by name.
- **Tasks that wait for events** instead of polling ("The service task: from polling to waiting").
- Modem DTR sleep (`ModemCore`: `AT+CSCLK=1`, `AT+CFGRI=1` and `AT+CURCD=100,1` after every boot, DTR HIGH when
  idle, `holdAwake` for PPP), GNSS on demand, panel power-off between refreshes, the audio codec in power-down
  between voice notes, the haptics driver in standby between effects, Wi-Fi modem sleep, power off through
  BATFET_DIS.
- The power log on the SD card, with how much of each minute the chip slept and what kept it awake.

Until 2026-12-12 light sleep was configured but never entered: nothing called `esp_pm_configure`, and every task
polled (`device-service` every 1 ms, the UI loop every 5 ms, `kbd` every 10 ms over I2C, `modem` every 20 ms), so
tickless idle had no gap to sleep in. The measurements of that firmware are in "First battery log".

Still open: the front light and the keyboard backlight follow Settings with no timeout and keep the chip awake while
on; the other consumers are in "Other consumers".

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
| Range test | Tools > Range test with "Save my position" on (D45, default off) | the test ends |

If the expander does not confirm that the rail is off, the write is repeated every second and the receiver counts as on.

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
(~4 weeks) the file becomes `log.1.csv`; so does a file written with other columns by an older firmware (one header
per file: the rows up to 2026-12-12 have no `awake` and `sleep_pct`). Console `power` prints the last reading, the
state, the light sleep figures and the log's status; `power log [rows]` prints the newest rows over USB, so a
measurement can be read without taking the card out.

| Columns | Meaning |
|---|---|
| `up_s`, `utc` | seconds since boot; UTC (0 while the clock is not synchronized) |
| `mv`, `ma_mean`, `ma_min`, `ma_max`, `n` | battery voltage; the gauge's Current readings in the period (TI sign: < 0 = discharging) and how many |
| `avg_ma`, `rem_mah`, `soc`, `temp_dc` | the gauge's AverageCurrent, RemainingCapacity (its fall over hours is the true average drain), %, 0.1 °C |
| `epd` | e-paper refreshes in the period |
| `usb`, `lora`, `modem`, `data`, `hub`, `wifi`, `gnss` | VBUS; SX1262 up; `model::ModemState` (0 off … 3 idle); `model::DataLink` (0 down, 2 up); hub connected; `model::WifiState`; GNSS powered |
| `front`, `kbd_light`, `silence`, `cpu_mhz` | front light 0-3; keyboard backlight; radio silence; lowest CPU clock allowed when idle (240 = no scaling, the rows before 2026-12-12) |
| `modem_sleep`, `sd`, `rrc` | DTR HIGH (the modem may sleep); SD mounted; RRC session open |
| `awake`, `sleep_pct` | every reason that kept the chip out of light sleep in the period, one bit each, in hex (1 boot, 2 usb, 4 modem, 8 gnss, 10 panel, 20 light, 40 audio, 80 wifi: `app/PowerManager.h` `Hold`); share of the period spent in light sleep, 0-100 |
| `rails` | XL9555 output word in hex: bit n = P0n, bit 8+n = P1n (P00 modem rail, P01 LoRa, P02 GNSS, P03 IMU 1.8 V, P04 antenna, P05 haptics, P06 amplifier, P07 touch reset, P10 PWRKEY, P11 keyboard reset, P12 audio route) |

Only levels, counts and states: no message text, names, numbers, positions or network names. With USB connected the
current is the charge current: analyse the rows with `usb` = 0.

The events and range tests of Tools (D45, `app/ToolsLog`) go to `/bothy/tools/` with the same 5-minute rule: `05` "Tools".

## First battery log (2026-12-10 evening, before any power work)

Read from `/bothy/power/log.csv` on 2026-12-11: 726 one-minute rows, 631 of them on battery. The currents are the
BQ27220's (not a power meter); the gauge's own capacity counter agrees with the mean of the rows (861 mAh in 6.13 h =
140 mA against a row mean of 140 mA). This was a day of use, **not an idle baseline**: an RRC session was open almost
all the time, so the LTE data link stayed up and the modem never slept.

| State (LoRa RX on, CPU 240 MHz, no light sleep, GNSS off) | Minutes | Mean |
|---|---|---|
| Modem registered and asleep (DTR HIGH), data link down | 7 | ~88 mA |
| Data link up, hub not connected, RRC session open | 119 | 103 mA |
| Data link up, hub connected, RRC session open | 320 | 149 mA (median 140) |
| Same two states with front light and keyboard light on | 30 / 85 | 139 / 224 mA |

- The longest run went from 78% to 16% in 6 h 08 min (18:09 to 00:18), 140 mA on average: about 10 h on the 1400 mAh
  the gauge reports as full. The 48 h target needs about 29 mA.
- The floor with the modem asleep is already ~88 mA (only 7 minutes of data, to be measured again): the ESP32 that
  never sleeps and the radio in RX are the largest share, as the discovery expected. Plan steps 2 to 4 attack this.
- The data link up costs ~15 mA over that floor, the hub connected another ~45 mA on average (traffic, the modem in
  RRC connected). The two lights together cost ~35 mA.
- The panel refreshed in all but one of the minutes (1 or 2 refreshes a minute, the status bar clock).
- In that run the hub was not connected from 23:00 to the end (00:18) while the data link stayed up. Not explained yet.
- Still missing: an idle run with no RRC session (data on demand, modem asleep), which is the M4 baseline.

**Modem off, at rest (2026-12-12, 01:32 to 11:32 on battery, device not touched).** Modem switched off in Settings
(rail P00 low), LoRa in RX, lights off, no RRC session, CPU 240 MHz, GNSS off:

- **60 mA on average over 8 h 28 min** (509 mAh on the gauge's counter, row mean 60 mA, minutes between 55 and 64 mA):
  100% to 64%. This is the floor of the ESP32 that never sleeps plus LoRa RX: about 23 h on 1400 mAh.
- The power is constant at about 235 mW: the current rises from 57 to 63 mA as the battery falls from 4.12 to 3.71 V.
- The GNSS daily refresh window (10:01 to 10:15, 14 minutes, no sync indoors) drew 82 mA: **about 20 mA for the
  receiver while it searches**, above the 12.9 mA tracking figure of the datasheet.
- The panel refreshed 1.07 times a minute (the clock), with nobody using the device.
- The ~88 mA "modem asleep" figure above (7 minutes) was the GNSS window at boot, not the modem (see below).

**Modem on and asleep, at rest (2026-12-12, 12:37 to 17:37 on battery).** Same conditions, modem registered, data on
demand, timed sync off; the data link never came up. Compared in mW because the battery was lower than at night:

| State (LoRa RX, CPU 240 MHz, lights off, no RRC) | Minutes | Mean | Power |
|---|---|---|---|
| Modem off (night run) | 508 | 60 mA at 3.9 V | 235 mW |
| Modem registered and asleep | 132 | 68 mA at 3.64 V | 248 mW |
| Same, GNSS window open | 20 | 88 mA at 3.68 V | 323 mW |
| Same, Wi-Fi connected and hub connected over it (owner's test, from 14:52) | 133 | 90 mA at 3.58 V | 323 mW |

- **The sleeping modem costs about 13 mW (3.5 mA)**, close to the 2 mA of the datasheet. The log shows DTR low in
  one sample every 5 minutes (a periodic exchange with the modem), which is part of that figure.
- **The GNSS receiver searching costs about 75 mW (20 mA)**, confirmed on two windows (boot and the 30-minute retry).
- **Wi-Fi connected with the hub over it costs about 75 mW (21 mA)** at rest, with peaks to 148 mA.
- The floor is the ESP32 and LoRa RX: 235 of the 248 mW.

## Plan (D38, D42)

1. **Done 2026-12-10:** power log on SD; GNSS on demand. Baseline on battery: 235 mW with the modem off, 248 mW
   with it asleep ("First battery log").
2. **In the firmware since 2026-12-12:** CPU clock scaling, 80 to 240 MHz (`app/PowerManager`). A 40 MHz floor was
   tried and is not usable here ("Bench results"). The rails are not worth it: the DRV2605 is in standby between
   effects (1.9 µA typical, `drv2605.txt` line 324; P05 is its EN pin), and the BHI260AP's draw without its
   firmware is not in its datasheet (bench test: console `rail imu off`).
3. **In the firmware since 2026-12-12:** tasks wait for events ("What changed on 2026-12-12").
4. **In the firmware since 2026-12-12:** automatic light sleep ("Light sleep in the firmware"). On the bench, off
   the USB bus: 95 mW, 82% asleep ("Bench results"). Next: a battery run of hours read from the power log
   (`sleep_pct`, `awake`), then the ≥ 48 h run (`09` acceptance).

## The service task: from polling to waiting (analysis 2026-12-10, plan step 3)

What `device-service` does today (`ServiceRunner::task`: `DeviceService::tick()`, then `vTaskDelay(1)`):

| Every | What | Where |
|---|---|---|
| 1 ms | `DeviceService::poll`: lifecycle requests, message store poll, pending sends, storage-write results, RRC commands, settings, history; then up to 2 mailbox commands from the UI | `src/core/runtime/DeviceService.cpp`, `ServicePump.h` |
| 1 ms | `networkPoll` (Bothy's glue): probe, net settings, hub TCP `loop()` (non-blocking socket read), GNSS UART and policy, scheduled announces | `app/Mesh.cpp` |
| 10 ms | `ProtocolRuntime::loop`: LoRa driver pass, `rs_handheld_rns_tick` (table expiry, due rebroadcasts), path-request stamp work, outbound drain, then the LXMF, link, RRC, voice, memo and resource engines, ratchet and key-map flushes | `src/core/protocol/ProtocolRuntime.cpp`, `RustInterfacePump.cpp` |
| 250 ms | status snapshot for the UI | `DeviceService::tick` |

Nothing in it blocks on an event: a LoRa packet is a flag set by the DIO1 ISR (`SX1262::onDio0Rise` sets
`packetAvailable`) that the next pass reads; a UI command sits in the `ServiceMailbox` until the next pass; the hub
socket, the GNSS UART and every timer (LXMF retries, link keep-alives, announces, split-RX and TX deadlines) are
checked by passing through. The Rust core has no "next deadline" call (`protocol/include`), so the task cannot
simply sleep until the next timer.

Plan, smallest change first (each keeps every feature and is measurable in the power log):

1. **Wait instead of delay, with early wake.** The task ends each pass with `ulTaskNotifyTake(timeout)` instead of
   `vTaskDelay(1)`. It is notified by the DIO1 ISR (packet received, TX done) and by `ServiceClient` when the UI
   posts a command, so those two are served as fast as today.
2. **The timeout depends on what is in progress.** 1 ms, as today, while anything is active: LoRa TX pending or
   queued, a split packet half received, a mailbox command or a send pending, storage work deferred, a path-request
   stamp job, a propagation sync or resource transfer, an open link, a voice note, a probe, the hub socket
   connected, an RRC session. Otherwise a long wait (start with 50 ms, then measure 100-250 ms): timers such as
   announces and table expiry lose nothing at that granularity. The GNSS UART at 38400 baud fills the default
   256-byte RX buffer in ~65 ms: while the receiver is on, either the wait stays ≤ 50 ms or the buffer grows.
3. **The other tasks:** `kbd` waits on the TCA8418's INT (GPIO15) instead of reading it every 10 ms; the modem task
   waits on UART events and RI instead of polling every 20 ms; the UI loop sleeps until the next LVGL timer
   (`lv_timer_handler` returns it), an input event or a backend change. Touch already reads I2C only while its INT
   is low; `WriteQ` and `epd` already block on a queue.
4. Only then light sleep (plan step 4): with tasks that wait, tickless idle has gaps to sleep in.

Risk to watch in step 2: a "busy" condition that is missed makes something slow, not broken (it is served at the
next timeout); the host tests cannot see it, so each condition gets a log line while the long wait is new.

### What changed on 2026-12-12

| Task | Before | Now |
|---|---|---|
| `device-service` | a pass every 1 ms | 1 ms only while a command from the UI is queued or running (and for the first minute after boot); 10 ms while anything moves forward pass by pass (a frame on its way out or half received, an IP link, GNSS on, a stamp (the announce stamp too, D44: 16 ms of work per pass, once per identity), a message being stored, a storage operation in flight, a voice note, a pending announce or probe); 100 ms when the node only listens. The DIO1 interrupt and a UI command end the wait at once (`runtime/ServiceWake.h`) |
| `kbd` | I2C read every 10 ms | sleeps until the TCA8418's INT (GPIO15) is low; looks every 250 ms anyway (every 2 s once a key has arrived through INT); goes back to the 10 ms poll, with one log line, if it finds key events with INT high or INT stuck low (LilyGO's example only polls: the line was never proven) |
| `modem` | at most 20 ms between UART reads | woken by received bytes (`Serial1.onReceive`), by RI and by requests; at most 250 ms otherwise |
| UI loop | `delay(5)` | 5 ms for 2 s after any input and while a voice note, a touch or the panel needs it; otherwise every 250 ms; woken at once by a key, the touch INT and the BOOT button |

**What a pass costs** (profiled on the device, 2026-12-12, console `power why` in a build with
`-DBOTHY_PASS_PROFILE=1`, `runtime/PassProfile.h`). ratspeak's runtime checks everything on every pass, and a pass
that finds nothing still costs CPU: at the old pace of a pass every millisecond the task never left core 0.

| Part | Cost | What was done |
|---|---|---|
| `rs_handheld_rns_tick` (table expiry, due rebroadcasts) | 1.1 to 1.4 ms per call, 100 calls a second | every 100 ms and on the pass after a received frame (`RustInterfacePump`); Python RNS runs the same jobs every 250 ms (`Transport.job_interval`) |
| `LittleFS.usedBytes()` in the status refresh | ~520 ms every 5 s, with the radio not served and the other core stalled for the flash reads | sampled when the message store changed (at most every 30 s) and every 10 minutes (`DeviceService::refreshStatus`) |
| 250 ms at the 1 ms pace after every received frame | ~0.3 s of CPU per frame on a busy mesh | a wake runs one pass and returns to the pace the state asks for |
| The rest of a protocol pass (LXMF 0.2 to 0.3 ms, interface facts, outbound drain, RRC, memos, ...) | ~1 ms per pass | unchanged: 10 passes a second when the node only listens |

After these the task uses 4% of core 0 at rest (205 ms in 5 s, `power tasks`), against 100% before. *To watch:* a
condition missing from the "moves forward pass by pass" list makes that thing ten times slower, not broken; `power`
prints which conditions held the short wait.

## Light sleep on ESP-IDF 5.5.6: what the sources say (2026-12-10, plan step 4)

Read from the installed sources (`~/.platformio/packages/framework-espidf` 5.5.6, Arduino core 3.3.13) and from the
generated `sdkconfig.tdeckmax`, before the implementation; read again and corrected on 2026-12-12. What the firmware
does with each point is in "Light sleep in the firmware"; what the device showed is in "Bench results". Items marked
*to test* cannot be settled from the sources.

**Pins are isolated in light sleep unless told otherwise.** `CONFIG_PM_SLP_DISABLE_GPIO=y` is already set, selected by
`CONFIG_ESP_SLEEP_GPIO_RESET_WORKAROUND=y` together with tickless idle (`esp_hw_support/Kconfig:146`). At boot every
GPIO gets "disabled, no pull" as its sleep configuration (`sleep_gpio.c` `esp_sleep_config_gpio_isolate`). A pin
keeps its level in sleep only after `gpio_sleep_sel_dis(pin)`. As the firmware was before 2026-12-12 (every row
is handled now, "Pins in sleep" below):

| Pin | In light sleep | Needed |
|---|---|---|
| Modem DTR (8) | floats: the modem's sleep/wake line is undefined | `gpio_sleep_sel_dis` |
| SPI CS: panel 34, SD 48, SX1262 3 | float | `gpio_sleep_sel_dis` |
| Front light 41, keyboard backlight 42 | float, PWM stops | LEDC keep-alive (below) |
| I2C SDA 13 / SCL 14 | internal pull-ups off; they rely on the board's pull-ups | check the schematic, else `gpio_sleep_sel_dis` |
| Modem RI (7, `INPUT_PULLUP`) | pull-up off, unless it is a wake pin (`gpio_wakeup_enable` keeps the active configuration) | make it a wake pin only while the modem rail is on (it floats with the rail off, `02`) |
| UART pins (modem 10/11, GNSS 2/16) | kept: Arduino's UART pin setup already calls `gpio_sleep_sel_dis` | — |

**Wake pins.** GPIO wake is level-only and works on any GPIO (`gpio.c:674`). `gpio_wakeup_enable` overwrites the
pin's interrupt type, so the edge ISRs on DIO1 (RISING) and RI (FALLING) become level interrupts that fire again for
as long as the level holds: the handler must disable the interrupt until the task has served the event. Arduino has
the modes for it: `attachInterrupt(pin, fn, ONLOW_WE / ONHIGH_WE)` (`esp32-hal-gpio.c:240-244`). Read again on
2026-12-12:

- `gpio_wakeup_enable` alone wakes nothing: one call to `esp_sleep_enable_gpio_wakeup()` sets the trigger
  (`sleep_modes.c:2233`), and neither esp_pm nor `attachInterrupt` makes it.
- While a wake pin sits at its active level, also with its interrupt masked, every sleep attempt is rejected
  (`RTC_SLEEP_REJECT_MASK`, `sleep_modes.c:1115`): the chip stays awake until the line is released, so an event is
  never slept through, and a line stuck at its active level costs the sleep.
- `detachInterrupt` always calls `gpio_wakeup_disable`, which puts the pin back into sleep isolation
  (`esp32-hal-gpio.c:261`, `gpio.c:695`), also after `gpio_sleep_sel_dis`.
- An input that is taken out of isolation must not float: the chip can reset on wake after a small electrostatic
  pulse on such a pin (`CONFIG_ESP_SLEEP_GPIO_RESET_WORKAROUND`, `esp_hw_support/Kconfig:143`).

**Idle time and overhead.** `CONFIG_FREERTOS_IDLE_TIME_BEFORE_SLEEP=8`: the chip sleeps only when every task on
both cores is blocked for at least 8 ms and no lock is held (`tasks.c:4367`, `pm_impl.c:830`). Each sleep loses
0.1 ms (early wake), about 0.44 ms of fixed overhead, and the time the entry and the exit code take. The exit part
starts at 8.6 ms as configured (382 µs with `CONFIG_PM_SLP_IRAM_OPT=y`, ~2.1 KB of IRAM) and is replaced by the
measured value after the first sleep that succeeds (`sleep_modes.c:180`, `:1690`), which needs a window above
~9.2 ms. So waits of 10 ms sleep little or not at all, and waits of 100 ms sleep almost all of it.

**USB console.** The USB Serial/JTAG pads and clock are switched off in every light sleep (`sleep_console.c`), so the
port drops. `CONFIG_USJ_NO_AUTO_LS_ON_CONNECTION=y` (available here, off today) holds a no-light-sleep lock while
the host sends SOF packets; it works with Arduino's HWCDC, and a power bank does not count as a host.
`usb_serial_jtag_is_connected()` tells the firmware. *To test:* whether a cable plugged in while the device is
already sleeping is noticed (the check runs only in the awake windows). The firmware does not use that option: its
own `usb` hold also covers USB power without a host (the charger's VBUS status, read every 10 s), which is what
notices a cable plugged into a sleeping device, and a bench run can drop it.
2026-12-28: the T-Deck failed to enumerate (`error -71`) on three ports of the PC while it was charging. **It was the
cable**: with another one it was seen at once. The search showed a separate, *inferred* case: a host tries for about
2 s and gives up, while the firmware notices VBUS up to 10 s later.
So 5 s after VBUS comes back, if no host is talking, the firmware leaves the USB bus for 200 ms and returns
(`FirmwareBackend::pollUsbReattach`), which makes the host try again. *To test:* plug into a sleeping device and
check that the port appears within about 20 s.

**UART.** The driver holds a PM lock only while transmitting. Bytes received while the chip sleeps are lost. UART
wake exists for UART1 but always loses the first characters, and UART2 (GNSS) has none on the S3. So: a
no-light-sleep lock while the modem is awake (DTR LOW: AT traffic, PPP) and while the GNSS receiver is on; with the
modem asleep, RI as a level wake is the lossless route (and Q20 says what RI announces). Both UARTs run from the
XTAL, so frequency scaling does not disturb the baud rate.

**Front light and keyboard backlight.** Arduino's `ledcAttach` uses the XTAL clock and cannot ask for output in
sleep. The IDF driver can: `ledc_channel_config_t.sleep_mode = LEDC_SLEEP_MODE_KEEP_ALIVE` keeps the clock powered
and the pin driven; the IDF calls it "the high-power-consumption mode" (it keeps the oscillator and the digital
supply up in sleep, `rtc_sleep.c:121`). **Not done:** the lights still use Arduino's `ledcAttach`, and the `light`
hold keeps the chip awake while either is on. Moving them to the IDF driver is the next step for the hours with the
front light on; what a light costs in sleep is *to measure*.

**Buses.** I2C (Arduino Wire on the IDF `i2c_master` driver) holds a no-light-sleep lock for each transaction
(`i2c_master.c:690`, `i2c_common.c:296`): safe. Arduino's SPI takes no lock but busy-waits, so a transfer cannot be
interrupted; the gap is a task that blocks with a chip select held low, which is why the CS pins need
`gpio_sleep_sel_dis`. I2S holds a lock from channel enable to disable (`ESP_PM_APB_FREQ_MAX` with the default PLL
clock: 80 MHz or more and no light sleep, `i2s_common.c:713`): `AudioDevice` deletes the channel when a voice note
ends.

**Frequency scaling.** `esp_pm_configure{max, min, light_sleep_enable}`: 80/160/240 MHz from the PLL, 40 MHz is the
XTAL. The CPU goes to the maximum at the first interrupt on an idle core, which includes each core's 1 ms tick, and
back down when the idle task runs again and no lock is held (`pm_impl.c:1039-1091`). Scaling down to 40 MHz leaves
the PLL running (`rtc_clk.c:410`), halves APB and retimes flash and PSRAM at each switch (`clk_utils.c:33`); with an
80 MHz floor neither happens. Light sleep switches the PLL off whatever the floor (`rtc_clk.c:392`). On the device
the 40 MHz floor did not work (2026-12-12, "Bench results"): the floor is 80 MHz.

**Time.** After each sleep esp_timer (so `millis()`) and the tick count are advanced by the time slept
(`sleep_modes.c:1622`, `pm_impl.c:876`), as measured by the RTC slow clock.

**RAM.** `CONFIG_PM_POWER_DOWN_CPU_IN_LIGHT_SLEEP=y` (−650 µA in sleep, 8.6 KB of internal RAM) and
`CONFIG_PM_RESTORE_CACHE_TAGMEM_AFTER_LIGHT_SLEEP=y` (up to 9 KB) are on: up to ~17.6 KB of internal RAM, the scarce
resource for voice notes with Wi-Fi up (`04`). *To test:* free internal RAM after `esp_pm_configure`, and a voice
note with Wi-Fi and the hub up.

**Clock.** In light sleep time is kept by the RTC slow clock, here the internal 136 kHz RC oscillator
(`CONFIG_RTC_CLK_SRC_INT_RC=y`), recalibrated against the XTAL before every sleep. The sources give no accuracy
figure: *to measure* against GNSS/SNTP; the GNSS daily refresh is the correction.

During bring-up `CONFIG_PM_PROFILING=y` gives `esp_pm_dump_locks` (who is keeping the chip awake); the firmware's
own holds are named in `power` and in the power log.

## Light sleep in the firmware (2026-12-12, plan step 4)

`app/PowerManager` calls `esp_pm_configure` at the end of `setup()`: CPU clock 80 to 240 MHz, automatic light sleep
on. Nothing decides when to sleep: ESP-IDF sleeps whenever every task is blocked for 20 ms or more
(`CONFIG_FREERTOS_IDLE_TIME_BEFORE_SLEEP=20`), and wakes for the next timer or a wake pin. The firmware only says when the chip must stay awake, and why.

**Holds.** A hold is one ESP-IDF no-light-sleep lock named after its reason (`pm::hold(reason, on)`); `power` and the
log's `awake` column show them. The CPU still drops to 80 MHz when idle while a hold is taken.

| Hold | Taken while | Why |
|---|---|---|
| `boot` | the first minute after boot | every task settles; the console is reachable |
| `usb` | the charger sees power on VBUS (read every 10 s), or a USB host is talking (`usb_serial_jtag_is_connected`) | the USB console drops in light sleep; on external power there is nothing to save |
| `modem` | the modem rail is on and DTR is LOW (boot, registration, AT traffic, PPP), for 3 s after RI, for 1 s after the last byte | bytes on UART1 are lost in light sleep |
| `gnss` | the receiver is on | same for UART2, which has no wake of its own |
| `panel` | an e-paper refresh runs (0.7 to 1.2 s) | the task blocks on BUSY with the panel mid-waveform |
| `light` | front light or keyboard backlight on | their PWM stops in light sleep |
| `audio` | a voice note is recording or playing | on top of the I2S driver's own lock |
| `wifi` | the Wi-Fi radio is on (`app/WifiLink`), also for a scan with Wi-Fi off in Settings | its sleep modes are not measured yet (Wi-Fi comes after LoRa + LTE, D38) |

**Wake pins.** All five are level interrupts with wake (`pm::wakeAttach`). The handler masks its own pin
(`pm::maskFromIsr`) and wakes its task; the task arms the pin again once the level is gone (`pm::rearm`).

| Pin | Level | Wakes | Armed again |
|---|---|---|---|
| LoRa DIO1 (5) | HIGH until the driver clears RX_DONE, or TX_DONE (since 2026-12-24: RX is restored at once after a frame, not on the next 10 ms pass) | the service task (`runtime/ServiceWake.h`) | `SX1262::irqService` on every interface pass and right after a packet is read, when DIO1 is low; after 50 ms still high the packet flag is raised again. Detached (interrupt and wake) while the radio has failed or LoRa is stopped |
| Keyboard INT (15) | LOW while the TCA8418 holds events | the `kbd` task | after the FIFO is empty and INT_STAT cleared |
| Touch INT (12) | LOW while a report waits | the UI loop | after the reports are read |
| BOOT (0) | LOW while pressed | the UI loop | when released |
| Modem RI (7) | LOW for 60 ms (URC), 120 ms (SMS), 5.9 s (call) | the modem task | when RI is high again; attached only while the modem rail is on (it floats with the rail off, `02`) |

**Pins in sleep.** `PowerManager::begin` calls `gpio_sleep_sel_dis` for the pins that must keep their level: the
SPI chip selects, clock and MOSI (3, 34, 48, 36, 33), LoRa reset (4), panel DC and reset (35, 9), modem DTR (8), the
two light pins (41, 42), I2C (13, 14) and the wake pins. Arduino does it for the UART pins; with the modem rail off
or the GNSS receiver off nothing drives them, and they are put back into isolation (`pm::keepInSleep`). Every other
pin is isolated by ESP-IDF, MISO included (with all chip selects high nothing drives it).

**Modem.** With the modem asleep (DTR HIGH) a URC arrives with DTR still HIGH: RI wakes the chip and the modem task
holds it awake for 3 s. `AT+CURCD=100,1` (AT manual 10.2.11, NO_SAVE, sent after every modem boot) asks the modem
to hold each URC back for 100 ms; the A7682E accepted it (2026-12-12). The task logs `[modem] RI: first byte after
N ms` for the first 20 RI pulses of a boot: with the modem awake and before the delay was set, bytes were seen
4 to 13 ms after RI. *To verify on the device (`09` Q31):* that line with "(modem may sleep)" after a URC received
in light sleep, and `CMUX frames ... bad` staying at 0 (a URC cut at its start fails the frame check). The SMS sweep every
10 minutes stays as the safety net for a lost `+CMTI`; a cell broadcast (D19) has none.

**Switching it off.** `power sleep off` (saved in NVS `bothy_pwr`) keeps clock scaling and disables light sleep;
`power sleep on` restores it. For a diagnosis in the field: if something misbehaves only on battery, this tells
whether light sleep is involved.

**Internal RAM.** `esp_pm_configure` with light sleep takes 13 028 to 13 896 bytes of internal RAM (measured 2026-12-12: the
CPU and cache-tag save areas). *To verify:* a voice note with Wi-Fi and the hub up (`04`, `09` Q33).

**Clock.** In light sleep time is kept by the internal 136 kHz RC oscillator, calibrated before every sleep over 10
of its cycles (`sleep_modes.c:167`). *To measure (`09` Q32):* the drift over a day against GNSS (the daily refresh
corrects it).

## Measuring on the bench (2026-12-12)

The fuel gauge shows the consumption only on battery, and a battery run takes hours. `power bench <seconds>` gives
a figure in a minute with the cable in: it sets the charger's EN_HIZ (REG00 bit 7, XPowersLib
`PowersSY6970.tpp:677`), which disconnects the USB input so that the system runs from the battery (BQ25896 datasheet
9.2.3.1), waits 10 s, reads the gauge once a second and clears the bit. The charger reports "no input" meanwhile and
the bit held for the whole of every run (no watchdog reset seen in runs up to 120 s). It is cleared at boot and
before a shutdown: the battery does not charge while it is set.

- `power bench N`: the device as it is, awake (a USB host keeps the `usb` hold). The USB port itself adds to the
  figure: compare runs, do not read it as the battery figure.
- `power bench N sleep`: drops the `usb` hold and takes the device off the USB bus (pull-ups off under software
  control, `usbBusAttach` in `main.cpp`) for the run, so the chip sleeps as on battery; the console is silent until
  the end, then the device comes back on the bus by itself and `power` shows the result. The first such run left
  the device invisible to the host until a hardware reset: handing the pull-ups back without writing the D+
  pull-up bit again leaves it at 0. The firmware had not restarted (the power log went on). The USB block keeps
  its registers across a software reset, so `setup()` puts the device back on the bus too.
- `power why`: the wake pins' levels, every ESP-IDF power lock with its time, the share of time in each power mode
  and how often the idle task tried to sleep. `power tasks`: CPU time per task over 5 s. `power trysleep`: one forced
  light sleep with ESP-IDF's answer. `power floor 40|80`, `touch lp on|off`, `rail imu on|off`: comparisons.

### Bench results (2026-12-12, modem registered and asleep, LoRa in RX on a busy mesh, GNSS off, lights off)

| Firmware state | Power | Note |
|---|---|---|
| Before the power work, on battery | 248 mW | "First battery log" |
| Clock scaling to 40 MHz, tasks waiting (first stage), awake on USB | 203 mW | 59 readings |
| Same, light sleep allowed | 181 mW | **no sleep at all** (0 in 120 s) |
| 80 MHz floor, light sleep allowed, before the pass fixes | 203 to 229 mW | 14% asleep; then 2% asleep in 712 sleeps of under 1 ms, which cost more than staying awake |
| 80 MHz floor, pass fixes, sleep gaps of 20 ms or more, on the USB bus | 180 to 182 mW | 18 to 22% asleep |
| **Same, off the USB bus (as on battery)** | **95 mW** (22.4 mA at 4.22 V) | **82% asleep**, 1148 sleeps in 89 s, 81 readings; the log row of that minute: 20 mA, 85% asleep |

- **The 40 MHz floor keeps the chip from sleeping.** With it the idle task never tried to sleep, core 1 took about
  7000 interrupts a second and the CPU was at 240 MHz for 78% of the time (`power why`). With 80 MHz the first
  sleeps appeared at once. At 40 MHz ESP-IDF retimes flash and PSRAM at every switch (`clk_utils.c:33`); the cause
  was not pinned down further.
- **Sleeping in the 10 ms gaps of a busy service task costs more than it saves**: hence the 20 ms threshold.
- **The cable distorts the sleep runs.** With a host connected every wake starts a USB enumeration: on the bus the
  chip slept a fifth of the time, off the bus four fifths.
- 95 mW against the 248 mW of the same state before the power work is 62% less: about 56 h on the 5.3 Wh of the
  battery (1400 mAh at 3.8 V), from a run of 90 seconds on a full battery with the first minutes' traffic after
  boot in it. **Still to do:** a run of hours on battery with the cable out, read from the power log (`sleep_pct`,
  `ma_mean`); keys, a URC from the sleeping modem and a voice note with light sleep on.
- What is left of the awake time (18%): the service task's 10 passes a second, the UI loop, `kbd` and `modem`
  looking four times a second each, the bench's own gauge read every second, and 13 sleeps a second with their
  entry and exit.

## Other consumers (datasheets and sources, 2026-12-12)

| Part | Figure | State in the firmware |
|---|---|---|
| ESP32-S3, both cores idle | 32.9 mA at 240 MHz, 22.0 at 80, 13.2 at 40; light sleep 0.24 mA plus PSRAM (datasheet v2.2, tables 5-9 and 5-10) | 80 MHz floor and light sleep |
| SX1262 in RX | 5.3 mA with DC-DC and boosted gain, 10.1 mA on the LDO (Semtech datasheet rev 1.2, table 3-5; 5.6 mA in the S62F datasheet) | DC-DC and boosted gain already. RX duty cycling cannot pay off: the network sends 18-symbol preambles (RNode firmware `Config.h`), which leaves 2 symbols of sleep per cycle by RadioLib's rule |
| ES8311 codec | 8 mA in operation, 0 µA in power-down (`ES8311.DS.txt` DC characteristics) | **fixed 2026-12-12:** after the first voice note it stayed in operation until the next reboot; `AudioDevice::end` now runs Espressif's `es8311_suspend` sequence, and so does boot |
| DRV2605L haptics | 0.6 mA ready, 1.9 µA standby (`drv2605.txt:324`) | **fixed 2026-12-12:** an alert left it ready; the loop now returns it to standby when the effect ends |
| CST3530 touch | no public datasheet; the application note names an "LP scan" switch (`D0 00 04 AB`) and LilyGO's driver keeps it off | unchanged; bench test `touch lp on`, then a check that touches still arrive |
| BHI260AP IMU (unused) | 7.3 µA asleep, 0.95 to 2.8 mA running; nothing for the boot ROM without firmware (datasheet table 115) | rail on; bench test `rail imu off` |
| microSD in SPI mode | 0.1 to 0.75 mA idle across cards (measurements; the SD specification gives none) | nothing to do short of cutting power |
| Panel GDEQ031T10 | 40 µA with the booster off, 1 µA in deep sleep (panel datasheet 3.2) | powered off after each refresh |
| SY6970 charger | 32 µA from the battery (datasheet p. 7) | - |
| LoRa TX | 103 to 107 mA at +20 dBm (S62F datasheet, table above; the device sends at +22 dBm, D9) | the device is an endpoint, not a relay (`rs_handheld_rns_open_transport` with `transport_enabled` 0, `ProtocolRuntime.cpp:294`; `transport 1` in `mesh` only says the stack is open). In the first minutes after boot it sent about 5 frames in 30 s (announce, path responses, the link to the propagation node); its share over a day is to measure (a `tx` column in the power log) |

## Wi-Fi (D29, 2026-12-08)

Off by default. While on it stays associated with modem sleep (`WiFi.setSleep(true)`, wake per DTIM); the current
while associated and idle is not measured yet (add to Q19's power run). With the default priority (Wi-Fi, then LTE)
LTE data stays off while Wi-Fi is connected, so at home the expensive link is not used.

## Power off and restart (2026-12-08)

App list > Power: **Restart** or **Power off**. Both first run the core's maintenance barrier (`Operation::Restart` /
`PowerOff`: radio quiesced, storage writes finished). If the writes fail, or are not done after 20 s, nothing is cut: a dialog says so and only
its **Force** button goes ahead without them (2026-12-24; before, a failure or 8 s without an answer counted as
success). While the writes run the latest choice wins, and a forced one is final (`app/ShutdownRequest.h`). Power
off draws an "off" picture (e-paper keeps it),
turns the modem off (`AT+CPOF`), holds the touch controller in reset (as LilyGO's `ui_shutdown_on()`), then sets
BATFET_DIS (charger REG09 bit 5, SY6970 and BQ25896, XPowersLib) to cut the battery path. With USB connected (REG0B
VBUS status not 0) that cannot switch the device off, so Bothy refuses before stopping anything. Turning it back on:
the power button on the +Z long side (owner, 2026-12-08) or USB (XPowersLib: "powered on by pressing the PWR button
or by connecting the power supply"). *Not yet tried on this board:* that the button turns it on after BATFET_DIS.
