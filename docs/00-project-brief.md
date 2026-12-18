# 00 — Project brief: Bothy

> [!NOTE]
> **T-Deck Pro · A7682E.** The tester installed Bothy 4.10 on this model and
> reports that everything tried worked except **BT Chat**. A fix is pending.
> This field report predates the build target rename. Check the exact PCB revision
> against the [hardware notes](01-hardware-tdeck-pro.md) before flashing.


Research snapshot date: 2026-11-25. Everything in `docs/` was collected on that date; facts marked
*inferred*, *estimate* or *unverified* and the open questions in `09` are not verified. Re-check anything that may have moved (firmware versions, operator networks, upstream repos).

## What Bothy is

Bothy is a custom firmware for the **LilyGO T-Deck Pro**, an ESP32-S3 handheld with a 3.1" e-paper
touch display, QWERTY keyboard, SX1262 LoRa, A7682E LTE Cat-1 modem, GNSS, ES8311 audio codec and haptics.

Bothy was born as part of the Reticulum and LoRa experiments of Metro Olografix in its **Abruzzo Off-Grid** project
(https://olografix.org/progetti/abruzzo-off-grid/): experimental LoRa networks around Pescara, Chieti, L'Aquila and
the Adriatic coast. "The owner's network" in these docs is Metro Olografix's Reticulum network (owner, 2026-12-09); the
project page still describes only the Meshtastic mesh.

The name comes from the Scottish *bothy*: an always-open mountain shelter with no electricity, free for anyone
passing by. It describes the intent: an open, off-grid, ownerless communicator.

## Goals (as stated by the owner)

1. Use the device as a **phone substitute when out and about**. Originally voice calls and SMS through the A7682E;
   since **D24 (2026-12-08)** messages and voice go over Reticulum (LXMF, Codec2 voice notes, later LXST calls) and
   cellular calls/SMS are frozen except **112**.
2. Run **Reticulum** natively on the device to join a **LoRa mesh network the owner is helping to build**, and (D24)
   over LTE through a TCP interface to the owner's transport node.
3. **Use the 4G connection as the device's internet link** (added 2026-11-25, deferred by D1, back by D24): IP data
   through the A7682E (PPP over CMUX, IP/TLS on the ESP32), on demand. See `14-lte-data.md`.
4. **Launch apps, including Signal, Telegram and WhatsApp conversations** (added 2026-11-25). These cannot run
   natively on an ESP32-S3; the proposed design is an owner-run gateway bridging them to LXMF. See
   `15-apps-and-messengers.md`.
5. No existing firmware does both phone and Reticulum (verified 2026-11-25): Bothy must be built.

Goals 3 and 4 were **deferred by the owner on 2026-11-25** (`16-decision-log.md`, D1). On 2026-12-08 **D24** brought
goal 3 back (the modem is a data link for Reticulum); goal 4 (apps, messenger gateway, `15`) stays deferred.

## Key decisions made so far

| Decision | Rationale |
|---|---|
| Name: **Bothy** | Chosen after collision checks (see `11-naming.md`). |
| Reticulum over **LoRa only** (phase 1) — superseded by D24: LoRa + LTE (TCP hub over PPP/CMUX) | Owner decision; simplified modem integration (plain AT over UART) until D24. |
| Base: **ratspeak-handheld**, Rust core **rebuilt without rsLXST** (owner, 2026-11-25, D3) | The prebuilt core contains LXST code under a non-commercial, no-derivatives licence (verified 2026-11-25); voice memos dropped in v1 (back with upstream Codec2 by D21; they run on the device since 2026-12-08). |
| Toolchain: **pioarduino 55.03.x, `arduino, espidf`, IDF 5.5** (owner, 2026-11-25, D2) | IDF 4.4 is end-of-life; proven first by step A2 (S0) in `10`. |
| **Private use only** (D4; since D36 the source is public, no binaries), **no eFuse burning**, phone works before unlock / mesh after (owner, 2026-11-25, D4–D7) | See `16-decision-log.md`. |
| **Strong encryption deferred until everything else is tested**; no SIM PIN; modem in automatic mode during testing; network time for the clock (owner, 2026-11-25, D13–D17) | Supersedes the unlock and lock parts of D5/D6 and the LTE-only step of D11 for the test phase. The entropy fix stays. See `16`. |
| LoRa defaults **868.000 MHz, BW 125, SF 8, CR 4/5, +22 dBm**; operator **TIM**, aim for **LTE-only** (owner, 2026-11-25, D9–D11) | The network's parameters; +22 dBm exceeds the EU 868.0–868.6 MHz limit, accepted by the owner; the channel straddles the 868.0 MHz edge (D16). |
| Earlier recommendation: **ratspeak-handheld** (fork and add a `tdeckpro` board) | Most complete MCU Reticulum+LXMF stack found: Rust core with ratchets, propagation nodes, voice messages, board abstraction, LVGL 8.3.11 (same as LilyGO repo). See `05-reticulum-stacks.md`. |
| Alternative base: **microReticulum** (Apache-2.0) | Permissive license, interop-tested vs Python RNS 1.2.9, but **no Ratchets, no Channel/Buffer, no LXMF** — you would write LXMF yourself. |
| Phone features: new module on top of A7682E AT interface | No Reticulum firmware has telephony. Meck (MeshCore-based, MIT) has a working modem manager on the same hardware family to use as reference. |
| Region: EU868 | Owner is in Italy. Buy/flash the 868 MHz variant. |
| LTE data: **PPP over CMUX, IP and TLS on the ESP32** (proposed 2026-11-25, deferred by D1, **back by D24** 2026-12-08: CMUX works on the device) | The modem's own TLS stops at 1.2 and would hold plaintext in the baseband. Needs the IDF-based build from S0. See `14`. |
| Messengers via an **owner-run gateway over LXMF** (proposed 2026-11-25, **deferred** 2026-11-25, D1) | WhatsApp/Signal clients cannot run on the ESP32 and their protocols/terms rule out a native client; mautrix bridges + a Matrix↔LXMF bridge reuse the LXMF stack Bothy already needs. See `15`. |
| Apps: **built-in, signed with the firmware** in v1 (proposed 2026-11-25, **deferred** 2026-11-25, D1) | No process isolation on the S3; loading unsigned code would expose the keys. Sandboxed (WASM) apps later. See `15` §2. |

## Feasibility verdict (summary)

Feasible. Hardware is not the bottleneck; the work is integration, an e-ink UI, and power management.

- All wake sources are direct ESP32-S3 GPIOs (LoRa DIO1, modem RI, keyboard INT, touch INT).
- Modem can sleep (~2 mA LTE) and still receive calls/SMS, waking the host via RI.
- Calls have a dedicated MEMS mic wired to the modem; modem audio reaches the speaker via an analog switch → no
  audio processing on the ESP32 during calls.
- Shared SPI (e-paper + SD + SX1262) is manageable with a bus mutex; GxEPD2 releases the bus during BUSY waits.
- VoLTE is supported by the A76XX family through per-operator IMS XML config (TIM Italy is in SIMCom's example);
  2G CSFB fallback still exists in Italy today.
- Rough effort estimate (author's judgement, not a measured fact): a prototype that sends LXMF over LoRa and SMS
  via the modem = a few weeks of evenings starting from ratspeak-handheld; a daily-driver phone replacement =
  months, mostly power management and robustness.

## Known UX constraints to design around

- **Calls are speakerphone only**: there is no earpiece capsule; modem audio goes to the loudspeaker amp. (D24: the
  cellular path is used for 112 only; Reticulum calls will need echo cancellation on the ESP32 for the same reason.)
  Use `AT+CSDVC=3` (speaker phone profile). Echo behaviour must be tested.
- **E-paper refresh**: measured on the device 705 ms partial / 1207 ms full (GxEPD2 budgets 700 / 1100).
  Batch keystrokes; never refresh per keypress.
- **Battery** 1400 mAh: the BQ27220 reports a design capacity of 1400 mAh (2026-12-08); the label is still unread.
- **SIM and microSD share one tray** (inferred, see `08-case-and-sim.md`): removing the SIM removes the SD card.

## Document map

| File | Content |
|---|---|
| `01-hardware-tdeck-pro.md` | Full hardware reference: SoC, pin map, buses, XL9555, power rails, variants |
| `02-modem-a7682e.md` | Modem: bands, power-up, AT command set for calls/SMS, sleep/RI, VoLTE/IMS |
| `03-power-and-sleep.md` | Power budget, wake sources, sleep strategy |
| `04-display-input-audio.md` | E-paper, touch, keyboard, audio routing, haptics, GNSS |
| `05-reticulum-stacks.md` | MCU Reticulum stacks compared, porting notes |
| `06-related-firmware.md` | Other firmwares for T-Deck Pro/Max worth reading |
| `07-cellular-italy.md` | 2G/3G/VoLTE situation in Italy |
| `08-case-and-sim.md` | Case STL analysis, openings, SIM/SD tray, custom case notes |
| `09-bringup-and-test-plan.md` | Open questions to verify on real hardware + test checklists |
| `10-roadmap.md` | Roadmap: Phase A without hardware (A1–A10), hardware milestones M0–M5, phase C (encryption, deferred), open questions mapped to steps |
| `11-naming.md` | Name search and collision checks |
| `12-sources.md` | Every source used, with URLs and pinned commits |
| `13-security.md` | Threat model, ESP32-S3 security features and limits, data-at-rest design, mesh/cellular hardening, security plan and owner decisions |
| `14-lte-data.md` | LTE data: PPP over CMUX vs modem TCP/IP, coexistence with calls/SMS, power cost, Reticulum over LTE, Wi-Fi |
| `15-apps-and-messengers.md` | App model and launcher, why Signal/Telegram/WhatsApp cannot run natively, the owner-run gateway design, security and licensing costs |
| `16-decision-log.md` | Owner decisions with date and consequences (also the record of human design decisions asked for in `13` §8) |
