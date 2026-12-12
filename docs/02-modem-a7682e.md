# 02 — Modem: SIMCom A7682E (LTE Cat-1)

Sources: `hardware/A7682E_Hardware_Design_V1.05.pdf`, `hardware/A76XX_series/A76XX_Series_AT_Command_Manual_V1.09.pdf`,
`A76XX Series_Sleep Mode_Application Note_V1.03`, `A76XX Series_IMS XML File Update_Application Note_V1.00`,
`A76XX Series_Audio_Application Note_V1.03`, `A011_A7682M7 Firmware Release Note` (all in LilyGO repo),
LilyGO factory firmware `examples/factory/factory.ino`, Meck `examples/companion_radio/ui-new/ModemManager.cpp`.

## Capabilities

- LTE-FDD **B1/B3/B5/B7/B8/B20**; GSM/GPRS/EDGE **900/1800 MHz**; no LTE-TDD. Covers EU/Italy.
- LTE Cat-1: DL 10 Mbps / UL 5 Mbps. EDGE 236.8 kbps, GPRS 85.6 kbps.
- Supply 3.4–4.2 V (typ 3.8 V); peak current up to **2 A** (2G bursts) — below 3.4 V RF performance degrades.
- Voice calls, SMS, data. TCP/IP/IPv4/IPv6/Multi-PDP/FTP(S)/HTTP(S)/DNS, RNDIS/PPP/ECM, SSL, FOTA via USB/FOTA.
- **No GNSS** in the modem (board has a separate MIA-M10Q). LBS (cell-based location) available.
- AT command set "compatible with SIM800 series" (SIMCom); TinyGSM model `TINY_GSM_MODEM_SIM7672` is what LilyGO uses.
- `AT+CMUX` (UART multiplexer) is supported, basic mode only, frame size 1–1500, NO_SAVE (§10.2.8). Needed for
  PPP data + AT at the same time. **In use since D24 (2026-12-08):** `AT+CMUX=0` right after `ATE0`/`AT+CMEE`, AT on
  DLCI 1, PPP on DLCI 2; verified on the device without a SIM (`14` "Status").
- Internal TLS (`AT+CSSLCFG`) supports SSL3.0 up to **TLS 1.2 only** — no TLS 1.3. Bothy does TLS on the ESP32 (`14`).
- Firmware in the field: release note covers A011B05A7682M7 (2023-01-28). The owner's unit runs **A7682M7_V1.11.1**
  (`AT+CGMR` A011B15A7682M7, build B15V01_241119), read 2026-12-08.
- Module VDD_EXT = 1.8 V, max 50 mA; it powers the RS0104 level shifter's modem side.

## Hardware hookup on the T-Deck Max (summary; see `01`)

UART1: MCU TX GPIO10 → modem RXD, modem TXD → MCU RX GPIO11, 115200 8N1. RI → GPIO7, DTR ← GPIO8.
**RI with the modem off (device, 2026-12-08):** after `AT+CPOF` and P00 LOW the RS0104 is unpowered on the modem
side and GPIO7 floats: as a plain `INPUT` it produced ~880 false falling edges in seconds. Configure GPIO7 as
`INPUT_PULLUP` (no false edges seen) and keep the RI wake source disabled while the modem is off.
Power rail: XL9555 P00 (SGM6609 boost). PWRKEY: XL9555 P10 via NPN. Mic: dedicated MEMS mic → MICP/MICN.
Speaker: SPK1P/N → RS2257 switch (XL9555 P12 HIGH) → NS4150B amp (XL9555 P06 HIGH) → loudspeaker.

## Power-up sequence (from LilyGO factory firmware)

```text
XL9555 P10 (PWRKEY_EN) = LOW        // key released
XL9555 P00 (6609_EN)   = HIGH       // enable modem rail
delay(1500)                         // let SGM6609 + modem rails settle (cold-start delay)
if (AT answers within 1500 ms) -> already on, done
else:
  P10 = LOW;  delay(100)
  P10 = HIGH; delay(1100)           // PWRKEY pulse (NPN pulls modem PWRKEY low)
  P10 = LOW
  poll "AT" every ~200 ms (1000 ms timeout each) until OK
```

Power-off: Meck uses `AT+CPOF` (wait OK up to 5 s), then cut the rail (P00 LOW) with PWRKEY released.

Measured on the device (2026-12-08, `test_modem`): from a cold rail the modem answered `AT` 11.1 s after P00 went
HIGH (silent for 1.5 s → PWRKEY pulse → ~8.5 s more). Warm (rail already on, modem running): 1.5 s. Firmware
`A7682M7_V1.11.1` (`AT+CGMR` `A011B15A7682M7`). `at*imsrcfg="switch"` answers `ERROR` if asked right after boot and
`"switch","on"` once the modem has settled: retry it, do not treat the first `ERROR` as "no IMS".
Likewise `AT+CPIN?` with an empty tray answers `+CME ERROR: 13` (SIM failure) for a while after a cold boot and
only then `+CME ERROR: 10` (not inserted): the core retries 13 while booting (2026-12-08).

## Init sequence used by Meck on this hardware (good starting point)

```text
AT            (retry until OK)
ATE0          echo off
AT+GSN        IMEI
AT+CIMI       IMSI
AT+CMGF=1     SMS text mode
AT+CSCS="GSM" character set (consider "UCS2" for non-ASCII SMS)
AT+CNMI=2,1,0,0,0   new SMS -> +CMTI: <mem>,<index> URC
AT+CTZU=1     auto time-zone update from network (Bothy: clock source during testing, D17; not for security, `13` §9)
AT+CLIP=1     caller ID URC (+CLIP:) on RING
AT+CSDVC=3    voice device = speaker phone   (1 = handset, 3 = speaker phone)
AT+CLVL=3     speaker volume
AT+CREG?      registration (poll)
AT+COPS=3,0 / AT+COPS?   operator name
AT+CCLK?      network time
AT+CMGD=1,4   delete all stored SMS (Meck does this at boot after reading)
```

Bothy differences from Meck's sequence (owner decisions in `16`):

- **SMS policy (D14):** read each SMS, write it to the SD card, and delete it from the SIM (`AT+CMGD=<index>`) only
  after the write succeeded. Never `AT+CMGD=1,4` blindly at boot. No SIM PIN: `+CPIN: SIM PIN` is an error state.
- **`AT+CFGRI=1`** after every modem boot (NO_SAVE), so that every URC pulses RI and wakes the ESP32 from light
  sleep; with the default 0 only SMS and calls do, and other URCs can reach a sleeping UART and be lost (`03`).
- **`AT+CURCD=100,1`** after every modem boot (NO_SAVE, AT manual 10.2.11 "Configure the delay time and number of
  URC"): each URC leaves 100 ms after it is due, so that the ESP32, woken from light sleep by RI, is listening when
  the bytes start (`03` "Light sleep in the firmware"). The manual limits the command to "platform 1601" modules;
  **the A7682E answered OK (2026-12-12)**. With the modem awake and before the delay was set, the first byte
  followed RI by 4 to 13 ms (`[modem] RI: first byte after N ms`); the delay with the modem asleep is still to see.
- **PDU mode (`AT+CMGF=0`)** instead of text mode, see `13` §9 and roadmap step A6.
- **No `AT+CNMP` write during testing (D15):** the modem stays in automatic mode.

LilyGO factory additionally does `AT+CLIP=1` and reads `AT+CGMM` / `ATI` for the model.

## Calls

| Action | Command / URC |
|---|---|
| Dial | `ATD<number>;` (semicolon = voice) |
| Answer | `ATA` |
| Hang up | `AT+CHUP` (Meck/LilyGO) |
| Call state | `AT+CLCC` → `+CLCC: <id>,<dir>,<stat>,<mode>,<mpty>,"<number>",<type>` (LilyGO parses with `"+CLCC: %d,%d,%d,%d,%d,\"%31[^\"]\",%d"`; Meck polls it during calls) |
| Incoming | URC `RING` + `+CLIP: "<number>",...` |
| End / failure | `NO CARRIER`, `BUSY` |
| DTMF | `AT+VTS=<digit>` (`AT+VTD` tone duration) |
| Volume | `AT+CLVL=<n>`; `AT+COUTGAIN` out gain; `AT+CMICGAIN=(0-7)` mic gain (default 4) |
| Mute | `AT+CMUT` mic, `AT+VMUTE` speaker |
| Audio device | `AT+CSDVC=1|3` (handset / speaker phone) |
| Other | `AT+CCWA` call waiting, `AT+CCFC` forwarding, `AT+CHLD` supplementary, `AT+CVHU`, `AT+CEER` last error |
| Ringtone (modem-side) | Meck uploads a WAV/AMR with `AT+CFTRANRX="c:/file",<len>` then `AT+CCMXPLAY="C:/file",0,0`; stop `AT+CCMXSTOP`; `AT+SIMTONE` for simple tones; free space `AT+FSMEM` |
| TTS (test) | `AT+CTTSPARAM=1,3,0,1,1,0`, `AT+CTTS=2,"..."` (LilyGO factory test) |

**Board-side audio routing during a call (firmware duty):** set XL9555 P12 HIGH (modem → speaker) and P06 HIGH
(amp on); restore previous values after the call (LilyGO saves/restores both).

There is no earpiece → calls are speakerphone. Echo cancellation: no dedicated AEC command found in the manual;
`AT+CSDVC=3` selects the speaker-phone profile. Test echo on real calls.

## SMS

| Action | Command |
|---|---|
| Text mode | `AT+CMGF=1` |
| Send | `AT+CMGS="<number>"` → `>` prompt → text → Ctrl-Z (0x1A) → `+CMGS: <mr>` |
| New SMS indication | `AT+CNMI=2,1,0,0,0` → `+CMTI: "SM",<index>` |
| Read | `AT+CMGR=<index>`; list unread `AT+CMGL="REC UNREAD"` |
| Delete | `AT+CMGD=<index>` or `AT+CMGD=1,4` (all) |
| Storage | `AT+CPMS` |
| Concatenated SMS | `AT+CCONCINDEX` report index (CAT1 modules) |

## Sleep and wake (Sleep Mode app note V1.03 + AT manual)

- `AT+CSCLK=<status>`: 0 = off (UART always on), **1 = DTR sleep** (module sleeps when DTR is HIGH, wakes when DTR
  LOW), 2 = RX sleep (wake by sending data on RX). Not saved (NO_SAVE) → set after every boot.
- Conditions to enter sleep: CSCLK enabled + DTR high (mode 1) + USB disconnected/suspended (USB is not wired on this
  board) + module idle (no data, no audio, no AT in progress). Entering sleep takes **~10–20 s**.
- **In sleep the module still receives paging, SMS and incoming calls.**
- **Measured 2026-12-08 (CMUX up):** with CSCLK=1 and DTR HIGH the module ignores UART input on every CMUX DLCI
  (no echo, no answer) while still sending URCs on them. Pull DTR LOW before writing on any DLCI and keep it LOW for
  the whole PPP session (`Modem::holdAwake`, `docs/14` "Status").
- RI behaviour (UART): normally HIGH.
  - URC: LOW ~60 ms (only if `AT+CFGRI=1`).
  - SMS: LOW ~120 ms.
  - Incoming voice (incl. VoLTE) call: LOW ~5900 ms, HIGH ~100 ms, repeated until answered/hung up.
  - `AT+CFGRI=<status>[,<URC_time>[,<SMS_time>]]`, default `0,60,120` → with 0, RI fires on SMS (and calls, always).
    URC_time 10–6000 ms, SMS_time 20–6000 ms. NO_SAVE.
- NETLIGHT LED: off = power off/sleep; 200 ms on/off = data or 4G registered; 800 ms = 2G/3G registered; on = searching/call.
- Current (VBAT 3.8 V, no USB): **LTE sleep typ 2 mA, LTE idle typ 12 mA; GSM sleep typ 3 mA, GSM idle typ 16 mA**
  (BS_PA_MFRMS=2). Hardware design summary: sleep < 2 mA.
- Do **not** rely on PSM for a phone use case (it makes the device unreachable). Use CSCLK DTR sleep.

## Network mode

`AT+CNMP=<mode>`: 2 automatic, 13 GSM only, 14 WCDMA only, 38 LTE only (`+CNMP: (2,13,14,38)`). AUTO_SAVE, so every
write is an NV write that needs owner approval (AGENTS.md); Bothy only reads it during testing (D15).
`AT+CNBP` band preference. `AT+CREG?` / `AT+CEREG?` / `AT+CGREG?` registration, `AT+CSQ` signal, `AT+CPSI?` serving cell.

## VoLTE / IMS

- A76XX modules **support VoLTE**. Implementation requires an IMS PDN and operator-specific IMS parameters stored
  in an **IMS XML file** (`Settings_preferences.xml`). Not all operators are bundled (storage limits); the file can be
  customised.
- SIMCom's example XML includes **TIM Italy** (`<operator id="TIM_IT" c="22201">`: XCAP APN `xcap.tim.it`, XCAP port
  8080, XCAP root URI `mtasxdms`, IMS PDP type IPv4, try default PDP after XCAP failure). Other Italian operators
  (Vodafone/Fastweb 22210, WindTre 22288, Iliad 22250) are **not** in the example — check `AT*IMSREAD` on your unit.
- Check whether IMS is enabled: `at*imsrcfg="switch"` → `*IMSRCFG: "switch","on"` if supported, `ERROR` if not.
  (Side effect: with IMS on, `AT+CUSD` (USSD) returns ERROR until IMS is switched off: `at*imsrcfg="switch",off`.)
- IMS XML update procedure (production mode — be careful):
  1. `AT*PROD=1` (enter production mode)
  2. Write file: `AT+CFTRANRX="c:/Settings_preferences.xml",<LEN>` (or `AT+CFTPSGETFILE` / `AT+HTTPREADFILE`)
  3. `AT+FSPRESET="Settings_preferences.xml",1` (move to root)
  4. `AT*IMSREAD` (check version date)
  5. `AT*MRD_CDF=U,Settings_preferences.xml` (sync into RD)
  6. `AT*PROD=0`
  7. `AT+CRESET` (takes effect after reset)
- Whether the operator accepts this device on VoLTE (IMEI/TAC whitelisting, SIM plan) **can only be tested with a SIM**.
  Without VoLTE the modem falls back to 2G (CSFB) for voice — see `07-cellular-italy.md`.
- Third-party data point: an Iliad Italy **M2M** SIM did not register IMS on a Quectel module (no VoLTE on those M2M
  SIMs, voice needs CS fallback) — avoid M2M SIMs for voice.

## Data bearer and DNS on TIM (measured 2026-12-08)

- The LTE attach bearer is context 1 with the network's APN `lte.tim.it.mnc001.mcc222.gprs`. PPP over it comes up
  with an IPv4 address, but IPCP brings **no DNS** and no IP packet comes back (TCP to a reachable server by address
  gets no answer; the data DLCI received only the PPP negotiation).
- `AT+CDNSCFG?` (manual V1.09 §15.2.20, NO_SAVE) shows only the modem stack's own resolvers: `0.0.0.0` when unset.
- `AT+CGCONTRDP` (3GPP TS 27.007 §10.1.23; **not in SIMCom's manual**, answers on this firmware) lists one line per
  active context: cid 1 had empty gateway and DNS fields; cid 8 is IMS (`"IMS"` APN), its addresses are P-CSCF, not DNS.
- With context 1 set to **`ibox.tim.it`** (D28, `AT+CGDCONT=1,"IP","ibox.tim.it"`, AUTO_SAVE) IPCP brings TIM's DNS
  and traffic flows (hub reached over TCP). Bothy's DNS order: IPCP, then `AT+CGCONTRDP`, then Quad9 (D27).

## SIM

- Nano-SIM (inferred — combo socket, see `08`). SIM1 interface with detect line (`USIM_DET`) wired → hot-swap
  detection possible (`AT+UIMHOTSWAPON`, `AT+UIMHOTSWAPLEVEL`). SIM2 unused.
- Useful: `AT+CPIN?`, `AT+CICCID`, `AT+SPIC` (PIN/PUK retries), `AT+CSPN` (provider name).

## A7682E vs A7670G (LilyGO doc, 2026-08-17)

Same Cat-1 speeds; A7670G adds many FDD bands + LTE-TDD + quad-band GSM, is 24×24 mm vs 19.6×19.6 mm, not
pin-compatible. Both: no GNSS, 1.8 V IO, ≥2 A peak supply, analog MIC + differential SPK. A Max board variant with
A7670G exists. AT private commands, URC text, IMS/VoLTE, audio and sleep current may differ — use neutral
`modem_*` naming and detect the model at runtime (`ATI` / `AT+SIMCOMATI`).
