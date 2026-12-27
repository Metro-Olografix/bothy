<p align="center">
  <img src="images/brand/banner.png" alt="bothyOS: Reticulum on the T-Deck Max" width="800">
</p>

<p align="center">
  Born in <a href="https://olografix.org/progetti/abruzzo-off-grid/"><b>Abruzzo Off-Grid</b></a>, the off-grid
  communications project of <a href="https://olografix.org/">Metro Olografix</a>.
</p>

Bothy is a firmware for the [LilyGO T-Deck Max](https://lilygo.cc/) (H807), an ESP32-S3 handheld with a 3.1"
e-paper touch screen, a QWERTY keyboard, an SX1262 LoRa radio, a SIMCom A7682E LTE modem and GNSS. It turns the
device into a [Reticulum](https://reticulum.network/) node that you can carry around and use instead of a phone.
Messages travel as LXMF over the LoRa mesh, and over the internet through LTE or Wi-Fi when a hub is in reach. Voice
goes out as Codec2 voice notes.

<p align="center">
  <img src="images/screens/gallery.png" alt="Ten screens of the Bothy UI: home face, apps, messages, a LoRa conversation, mesh, the Tools status page, a range test, settings, a Reticulum Relay Chat room and a public warning" width="900">
</p>

## Contents

- [Abruzzo Off-Grid](#abruzzo-off-grid)
- [On real hardware](#on-real-hardware)
- [The name](#the-name)
- [What works](#what-works)
- [Checking the network in the field](#checking-the-network-in-the-field)
- [Try it without the hardware](#try-it-without-the-hardware)
- [Build and flash](#build-and-flash)
- [Repository map](#repository-map)
- [Documentation](#documentation)
- [Licence](#licence)

## Abruzzo Off-Grid

Bothy came out of the Reticulum and LoRa experiments of [Metro Olografix](https://olografix.org/), the hacker
association founded in Pescara in 1994, as part of its
[Abruzzo Off-Grid](https://olografix.org/progetti/abruzzo-off-grid/) project ("Comunicazioni off-grid per comunità
resilienti"). Abruzzo Off-Grid is building experimental LoRa networks on the free 868 MHz band, with nodes in
Pescara, Chieti, L'Aquila and along the Adriatic coast, so that communities can still talk when centralised networks
fail or do not reach. Next to its Meshtastic mesh, Metro Olografix runs a Reticulum network, and that is the network
Bothy was built and tested on: its LoRa defaults are that network's parameters, and over LTE or Wi-Fi it reaches the
same network through a TCP hub. To join the network or help with a node, see the project page.

## On real hardware

Photos from development on the T-Deck Max, December 2026. The screens above come from the simulator; these are
the panel itself.

<table>
  <tr>
    <td width="25%"><img src="images/photos/rooms-olografix.jpg" alt="Bothy in the #olografix room on Metro Olografix's RRC hub"></td>
    <td width="25%"><img src="images/photos/lxmf-desktop-peer.jpg" alt="An LXMF conversation over LoRa with a desktop client, which shows the message's valid signature and its path"></td>
    <td width="25%"><img src="images/photos/lxmf-lora-frontlight.jpg" alt="An LXMF conversation over LoRa with the front light on"></td>
    <td width="25%"><img src="images/photos/messages-inbox.jpg" alt="The Messages list with a new LXMF message"></td>
  </tr>
  <tr>
    <td>Rooms: the association's <code>#olografix</code> channel over Reticulum Relay Chat.</td>
    <td>LXMF over LoRa with a desktop peer, which shows the signature as valid.</td>
    <td>Messages delivered over LoRa, front light on.</td>
    <td>A new LXMF message in Messages.</td>
  </tr>
</table>

## The name

The name comes from the Scottish *bothy*, a stone shelter in the hills that is always open, has no electricity and
is free for anyone passing by. The firmware follows the same idea: it works without a mobile network or a provider,
and messages go from device to device over the mesh.

> [!WARNING]
> Bothy is experimental and runs on the author's own devices. There are no binary releases (see
> [Licence](#licence)), and nothing here has been certified for anything. **It cannot place emergency calls:**
> the 112 path has not been tested end to end and is switched off.

## What works

Everything below runs on the device. `docs/09-bringup-and-test-plan.md` keeps the dated results, and
`docs/10-roadmap.md` lists what is still open for each milestone.

- Reticulum over LoRa with the EU868 defaults and continuous receive: announces, paths, and the propagation nodes
  it has heard, which it keeps across reboots.
- LTE as a data link. The modem carries PPP over CMUX into lwIP, and IP and TLS run on the ESP32, so the modem only
  ever sees encrypted bytes. The link comes up when a message needs it and goes down afterwards. A Reticulum TCP
  interface reaches your hub over it, with optional IFAC.
- A Wi-Fi station, off by default. A setting decides whether Wi-Fi or LTE carries the hub.
- LXMF messages with delivery states, contacts and propagation-node sync.
- Voice notes, recorded through the ES8311 codec and encoded with Codec2 700C on the device. Sending them to a peer
  and playing them back are still being tested.
- Rooms, a client for Reticulum Relay Chat (RRC). It connects only when you pick a hub.
- Tools: whether everything works, a LoRa range test and a log of network events
  ([below](#checking-the-network-in-the-field)). New, not yet tested on the device.
- An e-paper UI designed around what a refresh costs. The home face changes only when something does. While you
  type, the panel refreshes about every 0.75 s, and since the keyboard and the panel have their own tasks the UI
  never waits for the panel.
- GNSS time and satellite status. The clock takes UTC from the u-blox receiver before it has a position fix.
- Touch with configurable touch keys, haptics, the battery gauge, restart and power off.
- Power management: the CPU clock scales down and the chip sleeps between events, woken by the radio, the keyboard,
  the touch panel, the BOOT button and the modem. Measured on the bench at rest: 95 mW against 248 mW before; the
  run of hours on battery is still to do ([power](docs/03-power-and-sleep.md)).

Cellular calls and SMS are switched off at build time (`BOTHY_CELLULAR=0`), and so is the 112 call for now (`BOTHY_EMERGENCY_CALL=0`). Live voice calls
over Reticulum (LXST) are planned. Encryption at rest and a lock screen that actually protects anything come after
everything else has been tested. Until then, keys and settings are stored in plaintext.

## Checking the network in the field

The Tools app (`T` in the app list) is for a quick look while you are out.

- **Status** says in words whether Bothy is connected over Wi-Fi or LTE, and when LoRa last heard anybody. A
  problem comes with its reason, and opens the settings page where you can put it right.
- **Range test** asks a node of your choice once a minute, for up to 30 minutes, and shows which questions were
  answered, how strong the answer was and over how many hops. With Wi-Fi or LTE connected it asks over them too, and
  counts those answers apart.
- **Events** lists what happened: links that came and went, the hub, failed deliveries, announces.

Events and range tests are also saved as CSV files in `/bothy/tools/` on the SD card. They never contain message text,
names or network names. A range test records where you were only if you switch that on for that test.

## Try it without the hardware

The desktop simulator runs the same UI code as the firmware on an emulated 1-bit panel, with the refresh times
measured on the real one. A scripted backend stands in for the radio, the modem and the mesh.

```bash
# Fedora: dnf install SDL2-devel   Debian/Ubuntu: apt install libsdl2-dev
cmake -S sim -B sim/build && cmake --build sim/build -j
./sim/build/bothy_sim --no-lock
```

Keys, scripted events and headless screenshots are described in [`sim/README.md`](sim/README.md).

## Build and flash

You need [PlatformIO](https://platformio.org/). The firmware builds on pioarduino 55.03 (Arduino 3.3 on ESP-IDF 5.5).

```bash
scripts/fetch-codec2.sh                # Codec2 sources, pinned, into third_party/ (voice notes)
pio run -e tdeckmax                    # build
pio run -e tdeckmax -t upload          # flash over USB
pio device monitor -b 115200           # serial console: type `mesh`, `gps`, `lte`, `wifi`, ...
```

If the upload does not start, put the board in download mode: hold BOOT, tap RST, release BOOT.

The Rust core is committed prebuilt for the ESP32-S3 in `protocol/prebuilt/`. To rebuild it from source, fetch its
pinned sources with `scripts/fetch-core-sources.sh` and run
`protocol/build-xtensa-bothy.sh`. The build is reproducible, and its hashes are in `PROVENANCE.txt`.

`scripts/check-all.sh` runs every check that needs no hardware: the protocol tests, the host tests of the modem core
under ASan/UBSan, the simulator, the firmware builds and an interop run against Python RNS/LXMF.

> [!CAUTION]
> The default LoRa settings are 868.000 MHz, SF 8, BW 125 kHz and **+22 dBm**. That power is above the EU limit for
> the 868.0 to 868.6 MHz sub-band (25 mW ERP, 1 % duty cycle). Lower it in Settings > Interfaces > LoRa to what your
> jurisdiction allows before you transmit. The same page chooses the network: Abruzzo Off-Grid (default), 40C3
> (869.475 MHz, SF 7, BW 125 kHz) or parameters set by hand.

## Repository map

| Path | What is there |
|---|---|
| `src/ui/`, `src/epd/` | The UI and the e-paper refresh policy. Plain LVGL and standard C++, shared by the firmware and the simulator |
| `src/boards/tdeckmax/` | Board configuration, HAL, and the app modules: mesh, modem, PPP data link, Wi-Fi, RRC bridge |
| `src/modem/` | The modem core: AT parsing, SMS PDUs, cell broadcast, a 27.010 CMUX decoder. Portable C++, host-tested and fuzzed |
| `src/net/` | LTE on-demand and uplink policies, network events, the range test. Header-only, host-tested |
| `src/core/`, `protocol/` | The Reticulum runtime and the C ABI around the Rust core, from ratspeak-handheld |
| `src/audio/` | Codec2 adapter for voice notes |
| `sim/` | The desktop simulator |
| `docs/` | Research, hardware notes, the roadmap and every design decision |
| `AGENTS.md` | Working rules for the codebase: hardware facts, ground rules, build commands |

## Documentation

Start with [`docs/00-project-brief.md`](docs/00-project-brief.md). Every design decision is recorded with its reasons in [`docs/16-decision-log.md`](docs/16-decision-log.md). Each hardware
subsystem has its own document: [the board](docs/01-hardware-tdeck-max.md), [the modem](docs/02-modem-a7682e.md),
[power](docs/03-power-and-sleep.md), [display and audio](docs/04-display-input-audio.md) and
[LTE data](docs/14-lte-data.md). The threat model and the planned encryption are in
[`docs/13-security.md`](docs/13-security.md). Logo, palette and the rules for using them are in
[`docs/17-visual-identity.md`](docs/17-visual-identity.md).

## Licence

Bothy started from [ratspeak-handheld](https://github.com/ratspeak/ratspeak-handheld) at commit `2e91b8ed` and
keeps only what it uses. `protocol/`, `src/core/` and the Rust Reticulum/LXMF core are under the **Reticulum
License** ([`LICENSE`](LICENSE)). It is MIT with two added conditions: no use in systems designed to harm people,
and no use in AI or machine-learning training datasets. ratspeak's [`NOTICE`](NOTICE) is kept unchanged. The Rust
core is rebuilt from source without ratspeak's LXST code. Third-party components and their licences are listed in
[`THIRD_PARTY_NOTICES.md`](THIRD_PARTY_NOTICES.md).

The repository is published as source only. The e-paper driver, GxEPD2, is GPL-3.0, and GPL-3.0 cannot carry the
Reticulum License's extra conditions, so a firmware image that links both cannot be distributed. Binary releases
will come once the panel driver is replaced.
