# Bothy desktop simulator

Runs the real Bothy UI code (`src/ui/`) on LVGL 8.3.11 inside an SDL2 window, with an emulated
240×320 1-bit e-paper panel. Use it to design screens before (or without) the T-Deck Max on the desk.

![Simulator tour](../images/bothy-sim-demo.gif)

(Regenerate with `tools/make-demo-gif.sh`.)

After the boot screen the simulator runs the whole UI, driven by a fake backend that plays the part of the modem,
Reticulum/LXMF, the voice-note pipeline and the power manager. It shows only features implemented below the UI
(`docs/10`): LXMF messages with voice notes, public warnings (IT-alert), contacts, Rooms (RRC), the mesh,
Tools and settings. Cellular calls and SMS are frozen by D24 (2026-12-08), like in the firmware (`BOTHY_CELLULAR=0`):
`--cellular` shows their UI again. The 112 call is off as well for now (D39); `--emergency` shows it. Deferred scope (messenger gateway, D1) and features with nothing behind
them yet (notes) are not in the UI. Like the device, the simulator starts unlocked (D13: no boot passphrase until encryption
lands); the lock screen and PIN still exist as UI.

The UI aims for as little friction and distraction as possible:

- **Home is a quiet face**: the house logo, the time and the day. A thin line on top shows the phone network
  (bars + "4G", or "no SIM"), the mesh (LoRa) and the battery; a missing SD card appears there only while it is
  missing. The bottom line shows what waits for you: new messages, new lines in Rooms (unmuted rooms, D48), and missed calls when cellular calls are on (`--cellular`; 112 never calls back),
  as counts. No status bar. The same face is the
  lock screen; the PIN pad appears only when you touch the screen or press a key (a digit counts as the first
  PIN digit) and goes away again after 20 s.
- **Circle** goes from the face to the app list (Messages, Rooms, Contacts, Mesh, Tools, Settings, Lock, Power), and back. From
  inside an app it goes to the app list, so switching apps takes two presses. Unlocking lands on the app list too.
  On the face, a letter opens its app directly; the app list shows the letter of each (M, R, C, E, T, S; L locks).
- **New messages only buzz.** Their counts show on the face and in the app list. Banners over the open app are
  opt-in (Settings > Display). Settings > Privacy > Home screen chooses between no message icons, counts
  (default) and counts plus the newest message's text. Calls, public warnings and a low battery are the only
  things that interrupt.
- The status bar (app list, apps, calls) shows time, signal and battery, plus only what is unusual: LoRa down or
  RX only, a missing SD card.

## Build and run

Needs a C++17 compiler, CMake ≥ 3.16 and SDL2 development files (`dnf install SDL2-devel` /
`apt install libsdl2-dev`). LVGL is downloaded by CMake the first time (pinned tarball + SHA-256).

```bash
cmake -S sim -B sim/build
cmake --build sim/build -j
./sim/build/bothy_sim                 # window, 2x scale; lock-screen PIN is 1234
./sim/build/bothy_sim --no-lock --demo
./sim/build/bothy_sim --scale 3 --fail storage --fail lora="SX1262 busy timeout"
ctest --test-dir sim/build            # host tests (refresh policy, text helpers, read state, Tools)
```

Offline: after `scripts/fetch-references.sh`, add
`-DFETCHCONTENT_SOURCE_DIR_LVGL=$PWD/references/T-Deck-MAX/lib/lvgl` to the first cmake command.

| Option | Effect |
|---|---|
| `--scale N` | window scale (default 2) |
| `--device [BMP]` | draw the panel inside the T-Deck Max product photo and make its three touch keys clickable (default scale 1). Build the frame once with `sim/make-device-frame.sh` (needs ImageMagick; the photo stays a local, git-ignored file) |
| `--shot MS:FILE` | save the whole window, frame included, as BMP at MS ms; repeatable. Without a display: `SDL_VIDEODRIVER=offscreen` |
| `--instant` | refreshes take 0 ms: handy for pure layout work |
| `--fail STAGE[=text]` | make a boot stage fail (`io`, `storage`, `input`, `lora`, `reticulum`, `modem`); the shell then starts with that part missing |
| `--headless --run-ms N --snap-dir DIR` | no window, virtual time; one BMP per panel refresh (CI, screenshots) |
| `--locked` | start on the lock screen (the device starts unlocked, D13) |
| `--no-lock` | never auto-lock |
| `--cellular` | cellular calls and SMS on (off by default, D24) |
| `--emergency` | the 112 call on while cellular is off (off by default, D39) |
| `--pin DIGITS` | lock-screen PIN (default `1234`) |
| `--fresh` | first-boot state: no conversations, contacts or call log |
| `--demo` | an LXMF message, an SMS and an incoming call during the first minute (the SMS and the call are ignored unless `--cellular`, as on the device) |
| `--event MS:NAME[=ARG]` | run an event MS ms after the shell starts; repeatable (see below) |

### Keys and mouse

The mouse is the touch screen. The three capacitive keys under the display (heart, circle, send, as in
LilyGO's product photo) are drawn below the panel and can be clicked, or pressed with **F1** heart, **F2** circle,
**F3** send. By default heart = back, circle = face ↔ app list, send = the screen's main action (send, call, answer,
unlock); Settings > Touch keys changes them. The device's controller (CST66xx) reports three keys, ids 0..2; the
firmware maps them to heart / circle / send in that order, still to be confirmed by touching them (`docs/09` Q9).
App list > Power: Restart reboots the simulator like F5; Power off shows the "off" picture, and is refused while
the battery is charging (the `charge` event), as on USB on the device.

| Key | Effect |
|---|---|
| typed text, Enter, Backspace | the shell first (PIN, app letters, send in a thread, call on the keypad), then the focused field |
| Esc | back (from the app list: the face) |
| Tab / Shift+Tab, Up / Down | move the keyboard focus (the device has no arrows or trackball; this stands in for its key combos) |
| letters on the face or app list | **M**essages, **R**ooms, **C**ontacts, M**e**sh, **T**ools, **S**ettings, **L**ock (**P**hone with `--cellular`); s**Y**nc (propagation node) on the app list |
| Ctrl+1 … Ctrl+9 | incoming SMS, incoming call, incoming LXMF, incoming voice note, remote hang-up, announce heard, battery 8 %, pull/insert the SIM+SD tray, public warning |
| F4 | keyboard mic key: start / send a voice note in an LXMF conversation (D21) |
| F5 / F6 / F7 / F8 / F9 | reboot / outline the last refreshed area (red partial, blue full) / full refresh / screenshot / lock |
| PageDown / PageUp | the device's BOOT button: short press = page down, hold = page up |
| Ctrl+Q | quit |

### Scripted events (`--event`)

Times count from the moment the shell starts (after the boot screen). Names: `sms`, `call`, `lxmf`, `alert` (public warning, D19),
`memo` (incoming voice note), `rrc` (a line in a joined RRC room, D31; scripted hub in `FakeRrc.cpp`), `rrc_connect`
(connect to the scripted hub; never at boot, D32), `rrc_drop` (RRC connection lost, back after 3 s), `rrc_dir_fail` (the next
room list does not come), `service_busy` (toggle: every send is refused at once), `flush_fail` / `flush_stall` (the
next restart or power off cannot finish its writes / needs 30 s), `lora` (toggle: the radio fails), `hub` (toggle: the hub stops answering), `clock` (toggle: the clock is not
set), `quiet` (toggle: nobody is heard on LoRa), `hangup`, `announce`, `battery=N`, `charge`, `tray`, plus input: `tap=X,Y`, `type=TEXT`,
`key=enter|esc|tab|up|down|left|right|bksp`, `touch=left|center|right`, `scroll=down|up`, `lock`, `open=APP`
(`messages`, `rrc`, `phone`, `contacts`, `mesh`, `tools`, `settings`). A tap before the panel shows the page is ignored, as on
the device: leave about 2 s after a change of page. Example: a headless tour that unlocks,
opens Messages and receives a call, with one BMP per panel refresh:

```bash
./sim/build/bothy_sim --headless --instant --run-ms 20000 --snap-dir /tmp/snaps \
  --event 500:type=1234 --event 700:key=enter --event 2000:key=m --event 5000:call
```

### What the fake backend does (`FakeBackend.cpp`)

Deterministic and scripted; timings only aim to feel plausible and are **not** measurements.

- The modem registers 5 s after start. SMS fail if the modem is not registered; any message whose text contains
  "fail" fails; "refuse" is refused by the service after it was accepted (the bubble offers to send it again).
- An access code whose passphrase contains "refuse" is refused, and Settings goes back to the previous one.
- "Base camp" has two older pages of history (hold BOOT / `scroll=up` at the top).
- "Base camp" is an echo bot: every LXMF message you send it comes back a few seconds later. LXMF messages go
  sending → sent → delivered (delivery proof).
- LoRa TX off ("RX only", radio silence) or LoRa down queues LXMF messages. With a hub set (the seed sets
  `hub.example.org`) and LTE data on demand, the firmware's `src/net/DataPolicy.h` brings the simulated link up 15 s
  later (3 s to IP, 2 s to the hub), the queued messages leave "via LTE", and the link goes down after the linger.
  Sync now also brings it up.
- Voice notes record until Send or the 15 s limit; a sent note goes through the LXMF delivery states, playback lasts
  as long as the note.
- Wi-Fi (D29): a scan finds "Casa", "Rifugio" (secured) and "Guest" (open); a saved network among them joins in
  1.5 s (a password containing "wrong" fails). The uplink priority from Settings decides whether the hub goes over
  Wi-Fi or LTE; a change of uplink reconnects the hub (2 s).
- Tools (D45): the status follows the simulated links; a range test gets a fixed mix of answers (every fourth question
  stays unanswered, and with the hub connected some answers come from it).
- Pulling the tray removes both SIM and SD card (`docs/08`, inferred).
- Logs follow the firmware rule: no phone numbers, no message text.

## What is emulated, and how faithfully

- **Pixels**: identical to the device. `src/ui/lv_conf.h` is shared and uses `LV_COLOR_DEPTH 1`, like
  LilyGO's own LVGL config for this panel, so text and images are thresholded exactly as on the device.
- **Refresh timing**: the panel shows a new frame only when `src/epd/EpdRefreshPolicy` (shared with the future
  device driver) decides to refresh. Partial refresh takes 705 ms and full refresh 1207 ms, measured on the device
  on 2026-12-08 with `test_epd` (GxEPD2 budgets are 700 / 1100; docs/04). Full refreshes flash; partial refreshes fade.
- **Ghosting**: pixels that go ink → paper through partial refreshes keep a faint grey until a full refresh.
  This is a rough visual cue, not a model of the real waveform. The lock screen always asks for a full refresh,
  so nothing of the previous screen stays visible under it (`docs/13` §10).
- **Boot timing**: `FakeBoot.cpp` stage durations are guesses. Replace them with measurements from the bench.
- **Fonts**: the built-in Montserrat has ASCII only. `text::foldForFont` turns "città" into "citta" and "·" into
  "-" until a Latin-1 font is generated (TODO in `src/ui/Text.h`).
- The window title counts partial and full refreshes, and the console logs each one (`[epd] …`).
  Watch these numbers when designing: every refresh costs time and battery.

## UI rules the code follows (e-paper)

- No animation: the text cursor does not blink (`w::textarea`), scrolling has no momentum, the call timer shows
  minutes, the clock changes once per minute.
- A page is rebuilt from the Model whenever its data changes. That is cheap for the panel, because the refresh
  policy works on the pixels that actually changed.
- Ages on a page (Tools) are looked at every 10 s and shown in whole minutes, so the panel refreshes at most once a
  minute for them.
- Navigation and rebuilds are deferred to the next `shell::tick()`, so a click handler never deletes its own button.

## Layout

```
src/ui/            portable UI (LVGL + standard C++, no Arduino)
  Model.h          everything the UI shows, as plain data
  Backend.h        the interface the firmware (modem task, Reticulum core, audio, power) implements
  Shell.*          home face (also the lock screen), PIN pad, app list, status bar, call screen, banners
  App.*            App API from docs/15 §2 (lifecycle) + PagedApp helper
  Widgets.*        rows, buttons, text areas, modal dialogs, keyboard focus groups
  Text.*           untrusted-text sanitiser, font folding, SMS length, time formatting
  Health.*         the verdict of Tools > Status, in words
  apps/            Messages, Rooms, Phone, Contacts, Mesh, Tools, Settings
  BootScreen.*, Theme.*, lv_conf.h, assets/
src/epd/           EpdRefreshPolicy: when/how to refresh; shared by simulator and device
sim/               SDL2 host: main.cpp, EpdPanelSim (panel model), FakeBoot (boot sequence),
                   FakeBackend (scripted services), tests/
```

The device side (GxEPD2 flush, `SharedSPILock`, busy callback) will reuse `src/ui` and `src/epd`
unchanged; only the flush callback, the boot sequence and a `Backend` implementation are hardware specific.
