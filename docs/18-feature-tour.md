# Bothy on the T-Deck Pro

> [!NOTE]
> **T-Deck Pro · A7682E.** The tester installed Bothy 4.10 on this model and
> reports that everything tried worked except **BT Chat**. A fix is pending.
> This field report predates the build target rename. Check the exact PCB revision
> against the [hardware notes](01-hardware-tdeck-pro.md) before flashing.


[Home](../README.md) · [Integration and test plan](19-integration.md) · [Abruzzo Off-Grid](https://olografix.org/progetti/abruzzo-off-grid/)

Bothy started as a handheld Reticulum node in Metro Olografix’s Abruzzo Off-Grid project.
You can still exchange LXMF messages over LoRa without a SIM. This proposal puts those
conversations alongside nearby chat, cellular services and a set of offline tools.

<p align="center">
  <img src="../images/screens/bothy-tour.gif" width="396" alt="Bothy on T-Deck Pro — animated tour of apps, settings and controls in Italian">
</p>

![Simulator views of the launcher, app groups, controls, alarm and SSH](../images/screens/overview.png)

## First minutes

1. Set a six-digit PIN or a longer passphrase. Keep it safe. There is no factory PIN.
2. Choose English, Italiano or Español in Settings. Search works with localized labels.
   Pick one of four font families and three sizes, then choose a built-in wallpaper or
   prepare one for microSD with [the converter](../scripts/lockscreen-wallpaper.py).
3. Check your time zone and clock. Set time manually, use GNSS or let NTP run on an
   available uplink. You can change the default server, pool.ntp.org, or disable NTP.
4. Choose the links you need. Wi-Fi, modem power and LTE data start off on fresh installs.
   Check the antenna, region and transmit settings before using LoRa.

## Find your way around

Tap a tile or use its shortcut letter. Back returns to the parent group. The physical
keyboard and docked touch keyboard support text entry. Adjust shortcut badges, touch keys,
BOOT behavior and haptic feedback in Settings. The status bar shows radio and battery state.

Quick controls bring LTE, Wi-Fi, LoRa, GNSS, Bluetooth, SD, audio, keyboard lighting
and inversion onto one screen. Adjust volume from 0 to 100% and frontlight from 0 to 3.
Inversion applies to the whole display, including boot, games and the PIN pad.
Lock and Sleep are separate actions. With the default mapping, BOOT locks the device
or brings up PIN entry. RST remains a hardware reset.

## Choose a conversation

| Open | What you can do | What you need |
| --- | --- | --- |
| Phone and Contacts | Place and receive calls, manage contacts and review calls | A compatible SIM, modem and operator for cellular calls |
| Messaging → SMS | Read and send cellular texts | Mobile service. Ordinary SMS lacks LXMF’s end-to-end protection |
| Messaging → LoRa → LXMF Direct | Send private messages, check delivery and use voice notes | A reachable Reticulum peer over radio or an IP link |
| Messaging → LoRa → RRC Chat | Discover, enter or bookmark a hub and join rooms | A reachable RRC destination. Room membership affects privacy |
| Messaging → LoRa → LXMF node | Announce your identity, inspect paths and propagation options | A configured node |
| Messaging → BT Chat | Known issue on the tested Pro. Chat and file exchange need a fix | Two compatible Bothy devices with BLE |
| Messaging → ESP-NOW | Exchange short messages without Internet | Wi-Fi on the same channel and a shared random [room key](espnow-chat-v1.md) |

The Reticulum over IP setting selects a TCP transport and uplink preference independently
of the RRC room. New LXMF configurations require ratchets, so some older peers may be
unreachable. Live Reticulum voice calling remains outside this proposal.

## Work offline

| Open | How to use it |
| --- | --- |
| Utilities → Calculator | Evaluate expressions, powers, roots, logarithms and trigonometry in degrees or radians. |
| Utilities → Calendar and Tasks | Add a dated event and mark it as a task. Completing it updates the same calendar record. Standalone tasks remain separate. |
| Utilities → Notes | Save short text notes or record local mono WAV clips on microSD. These recordings are separate from LXMF voice notes. |
| Utilities → Navigation | Enable local GPS and inspect your position when a fix is available. |
| Utilities → RSS | Fetch feeds over an available Wi-Fi or mobile data link. |
| Utilities → Alarm | Set up to eight one-shot or daily alarms. Choose a melody or compatible MP3/WAV file. Snooze lasts nine minutes. |
| Media → Player | Play local MP3 and compatible PCM WAV files. |
| Media → Stream | Save direct MP3 URLs and view ICY titles, station information and session traffic. Playlists, AAC and HLS are unsupported. |
| Media → Library | Read plain text, Markdown source, logs, CSV and PBM pages. Browse small ZIP/EPUB entries as text. [Convert PDFs on a computer](../scripts/prepare-document.py) first. |
| Tools → Files | Browse the card, create folders, copy, rename, delete and extract supported entries. |
| Tools → Steps | View and reset the motion sensor’s count independently of wake gestures. |
| Tools → SSH | Connect to a server by entering its independently verified SHA256 host fingerprint and your credentials. Send commands, read output and interrupt with Ctrl-C. |
| Games | Steer through Trail, return the ball in Rebound or arrange pieces in Stack. Pause with the left touch key. Music, effects and scores are available. |

**Alarm behavior matters.** Set a reliable clock first. Alarms can interrupt playback,
recording or SSH and temporarily raise volume to at least 75% even on mute. A missing
audio file falls back to a built-in melody. During a call the device uses vibration.
A powered-off device cannot ring. Test sleep and wake on your own hardware before relying on it.

## Connections, privacy and alerts

- Configure DHCP or static IPv4 and DNS per saved Wi-Fi network. Mobile settings cover
  SIM PIN/PUK entry, remaining attempts when available, provider information and USSD.
  Data usage separates received and transmitted PPP bytes by lifetime, month and reset period.
  Your carrier may count traffic differently.
- Customize sound and vibration by event, compose a melody or pulse pattern, or use a
  compatible SD alert. Motion wake and step counting depend on the sensor.
- Start [USB configuration](usb-configuration-v1.md) explicitly on an unlocked device.
  Use a trusted computer. Locking or leaving the page closes the session.
- Radio silence limits transmissions. A confirmed emergency action can temporarily power
  the modem. New phone journals on SD are encrypted. Other files and old records can remain readable.

## Emergency controls

Five rapid BOOT presses open separate sliders for a configured contact, 112 and shutdown,
including from the locked screen. Opening the panel alone does not place a call.
Optional fall detection offers a cancellation window before attempts to notify selected
SMS or LXMF contacts. It can miss falls or trigger when the device is dropped. A shared
position may be stale or unavailable. The detector never automatically calls 112.

**Keep a working phone available.** The emergency path has no end-to-end hardware
qualification. Never place a test call to 112.
