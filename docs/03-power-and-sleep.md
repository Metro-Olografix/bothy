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

What light sleep has to handle is in "Light sleep on ESP-IDF 5.5.6" below (read from the sources, nothing measured
yet).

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

## Light sleep on ESP-IDF 5.5.6: what the sources say (2026-12-10, plan step 4)

Read from the installed sources (`~/.platformio/packages/framework-espidf` 5.5.6, Arduino core 3.3.13) and from the
generated `sdkconfig.tdeckmax`. **Nothing here is measured on the device yet**; items marked *to test* cannot be
settled from the sources.

**Pins are isolated in light sleep unless told otherwise.** `CONFIG_PM_SLP_DISABLE_GPIO=y` is already set, selected by
`CONFIG_ESP_SLEEP_GPIO_RESET_WORKAROUND=y` together with tickless idle (`esp_hw_support/Kconfig:146`). At boot every
GPIO gets "disabled, no pull" as its sleep configuration (`sleep_gpio.c` `esp_sleep_config_gpio_isolate`). A pin
keeps its level in sleep only after `gpio_sleep_sel_dis(pin)`. As the firmware is today:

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
the modes for it: `attachInterrupt(pin, fn, ONLOW_WE / ONHIGH_WE)`. The wake overhead the IDF budgets on the S3 is
8.6 ms as configured (382 µs with `CONFIG_PM_SLP_IRAM_OPT=y`, ~2.1 KB of IRAM), far below RI's 60 ms pulse.

**Idle time.** `CONFIG_FREERTOS_IDLE_TIME_BEFORE_SLEEP=8`: the chip sleeps only when every task is blocked for at
least 8 ms. Today no gap is that long (the service task wakes every 1 ms), which is why plan step 3 comes first.

**USB console.** The USB Serial/JTAG pads and clock are switched off in every light sleep (`sleep_console.c`), so the
port drops. `CONFIG_USJ_NO_AUTO_LS_ON_CONNECTION=y` (available here, off today) holds a no-light-sleep lock while
the host sends SOF packets; it works with Arduino's HWCDC, and a power bank does not count as a host.
`usb_serial_jtag_is_connected()` tells the firmware. *To test:* whether a cable plugged in while the device is
already sleeping is noticed (the check runs only in the awake windows).

**UART.** The driver holds a PM lock only while transmitting. Bytes received while the chip sleeps are lost. UART
wake exists for UART1 but always loses the first characters, and UART2 (GNSS) has none on the S3. So: a
no-light-sleep lock while the modem is awake (DTR LOW: AT traffic, PPP) and while the GNSS receiver is on; with the
modem asleep, RI as a level wake is the lossless route (and Q20 says what RI announces). Both UARTs run from the
XTAL, so frequency scaling does not disturb the baud rate.

**Front light and keyboard backlight.** Arduino's `ledcAttach` uses the XTAL clock and cannot ask for output in
sleep. The IDF driver can: `ledc_channel_config_t.sleep_mode = LEDC_SLEEP_MODE_KEEP_ALIVE` keeps the clock powered
and the pin driven. The two lights move to the IDF LEDC driver; the extra sleep current of a light that is on is *to
measure* (the IDF calls it "the high-power-consumption mode").

**Buses.** I2C (Arduino Wire on the IDF `i2c_master` driver) holds a no-light-sleep lock for each transaction: safe.
Arduino's SPI takes no lock but busy-waits, so a transfer cannot be interrupted; the gap is a task that blocks with
a chip select held low, which is why the CS pins need `gpio_sleep_sel_dis`. I2S holds a lock from channel enable to
disable: the ES8311 channel must be disabled when no voice note is running, or the chip never sleeps.

**Frequency scaling.** `esp_pm_configure{max, min, light_sleep_enable}`: 80/160/240 MHz from the PLL, 40 MHz (the
XTAL) is the safe minimum. The CPU runs at the maximum whenever a task runs, and drops in the idle hook.

**RAM.** `CONFIG_PM_POWER_DOWN_CPU_IN_LIGHT_SLEEP=y` (−650 µA in sleep, 8.6 KB of internal RAM) and
`CONFIG_PM_RESTORE_CACHE_TAGMEM_AFTER_LIGHT_SLEEP=y` (up to 9 KB) are on: up to ~17.6 KB of internal RAM, the scarce
resource for voice notes with Wi-Fi up (`04`). *To test:* free internal RAM after `esp_pm_configure`, and a voice
note with Wi-Fi and the hub up.

**Clock.** In light sleep time is kept by the RTC slow clock, here the internal 136 kHz RC oscillator
(`CONFIG_RTC_CLK_SRC_INT_RC=y`), recalibrated against the XTAL before every sleep. The sources give no accuracy
figure: *to measure* against GNSS/SNTP; the GNSS daily refresh is the correction.

During bring-up `CONFIG_PM_PROFILING=y` gives `esp_pm_dump_locks` (who is keeping the chip awake).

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
