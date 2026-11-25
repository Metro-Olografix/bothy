# 16 — Decision log

Human design decisions taken by the owner, with the date and the reason. Bothy is developed with an AI assistant;
`13-security.md` §8 asks for a record of the human decisions behind the code (Reticulum maintainer's `AGENTS.md`,
RNS 1.6.1). Add a row whenever the owner decides something; never rewrite old rows, add a new one that supersedes them.

## 2026-11-25 — closing the open owner decisions (`13` §13, scope of `14`/`15`)

| # | Topic | Decision | Consequence |
|---|---|---|---|
| D1 | Scope: LTE data (`14`, ex-M6) and apps + messenger gateway (`15`, ex-M7) | **Deferred.** Bothy is LoRa mesh + calls/SMS. The two docs stay as research for later. | Wi-Fi (`13` §13 item 7) and the gateway questions (item 8) are moot for now. Q17–Q21 in `09` are parked. Simulator items labelled "proposed" go behind feature flags that are off. |
| D2 | Toolchain (`13` §13 item 1) | **pioarduino 55.03.x, `framework = arduino, espidf`, Arduino 3.3 / ESP-IDF 5.5.** Proven first by S0 (build-only). | Supersedes `espressif32@6.7.0` in CLAUDE.md. Because of D7 the Secure Boot argument no longer applies; the remaining reasons are IDF 4.4 end-of-life and memory protection. If S0 fails, falling back to 6.7.0 is acceptable for a while (see `10` → Risks). |
| D3 | Reticulum base (`13` §13 item 2) | **ratspeak-handheld, with the Rust core rebuilt from source without rsLXST.** | Verified 2026-11-25: the prebuilt `libratspeak_protocol.a` @ 2e91b8ed contains LXST code (645 `lxst_embedded`/`codec2` strings), so the prebuilt library is not used. Voice memos are dropped in v1. |
| D4 | Distribution | **Private use only** (the owner's own devices). | Keep the Reticulum License notices and this log; no contact with the Reticulum maintainer for now. Revisit D3/D4 together before any public release. CE/RED and "one gateway per user" do not apply. |
| D5 | Unlock after reboot (`13` §13 item 3) | **Phone works, mesh waits.** Before the boot passphrase: modem on, calls ring (number only, contacts are encrypted), SMS sealed to the public storage key. LoRa/LXMF starts after unlock. | The telephony task must run without the KEK; the store needs a sealed-box write path (`13` §6). |
| D6 | Lock policy (`13` §13 item 3) | **Balanced:** auto-lock 2 min; screen PIN ≥ 6 digits; a longer passphrase at boot; exponential delay; crypto-shred after 10 wrong attempts; duress PIN that wipes silently. | With D7 the wrong-attempt counter only stops attempts on the device; an attacker who copies flash/SD attacks offline, bounded by the KDF and passphrase strength. The boot passphrase must be strong (≥ 12 characters or 5 diceware words, recommendation). |
| D7 | eFuse lock-down (`13` §13 item 4) | **Never burn eFuses.** Bothy stays a device without Secure Boot, flash encryption or burned key blocks. | No eFuse HMAC key: the KEK comes from the passphrase only. USB download mode stays open, so threat T1 "no reflash to a trojan" is **not** met; a reflashed device can capture the passphrase on next use. S5 shrinks to the release build hygiene that needs no eFuse. |
| D8 | Network features (`13` §13 item 6) | **Unknown yet;** the owner will ask the network. | Bothy implements IFAC, ratchet enforcement and RNS 1.6 stamps as settings until the answer arrives (owner task A10 in `10`). |
| D9 | LoRa radio defaults (CLAUDE.md: owner approval) | **868.000 MHz, BW 125 kHz, SF 8, CR 4/5, TX +22 dBm** (the SX1262 maximum) as the default. | The owner was told on 2026-11-25 that the 868.0–868.6 MHz sub-band is limited to 25 mW ERP (~14 dBm) at 1 % duty cycle under ETSI EN 300 220, so +22 dBm (~160 mW conducted) exceeds it; the owner chose +22 dBm and takes the responsibility. Settings must let the user lower it. The OCP limit (140 mA) stays as in CLAUDE.md. |
| D10 | Operator | **TIM** (Italy). | SIMCom's IMS XML example covers TIM, so the VoLTE path is the documented one. |
| D11 | 2G policy (`13` §13 item 5) | **Aim for LTE-only.** VoLTE on TIM becomes a must-pass test in M3; if it fails, the owner decides again. | Switching to LTE-only writes modem NV (`AT+CNMP` saved mode): ask the owner again at the moment of the write, as CLAUDE.md requires. |
| D12 | Roadmap location | `docs/10-roadmap.md`. | — |

## 2026-11-25 — after the adversarial review of `docs/`

These rows supersede parts of D5, D6, D9 and D11 above; the old rows are kept as the record.

| # | Topic | Decision | Consequence |
|---|---|---|---|
| D13 | Strong encryption (`13` §6, §10; roadmap A7, S2) | **Deferred until everything else is tested** (after M5). Covers the passphrase-derived KEK, encrypted stores, sealed-box writes while locked, the lock policy of D6 and the encrypted identity backup. **The entropy fix (S1) stays in M1.** | Supersedes D5 and D6 for the test phase: there is no boot passphrase, so the mesh starts at boot together with the phone, and identity, messages and SMS are stored in plaintext. `13` stays as the design for the later phase C in `10`. The lock screen in the simulator stays as UI; on the device it protects nothing until phase C. D7 is unchanged. |
| D14 | SIM PIN and SMS storage | **No SIM PIN.** The owner disables the PIN on the SIM. Incoming SMS are read, written to the SD card, and deleted from the SIM only after the write succeeded. | The telephony task has no PIN entry path for now; `AT+CPIN?` answering `SIM PIN` is reported as an error state. SIM storage never fills up. Revisit the SIM PIN with phase C. |
| D15 | Network mode during testing | **The modem stays in automatic mode (`AT+CNMP=2`, the factory value). Bothy does not write `AT+CNMP=38` during testing.** VoLTE is tested by watching the serving cell during a call (Q4). | Supersedes the "then LTE-only" part of D11 for M3: the M3 acceptance tests run in automatic mode, and 112 stays reachable through 2G. LTE-only comes back to the owner when Q4 and Q22 (SMS in LTE-only) have results. |
| D16 | LoRa centre frequency | **868.000 MHz confirmed by the owner as the network's frequency.** | Corrects the regulatory wording of D9: a 125 kHz channel centred on 868.000 MHz spans 867.9375–868.0625 MHz, so it straddles the lower edge of the 868.0–868.6 MHz sub-band and half of it lies in the range below 868.0 MHz (see `07`). Bothy matches the network regardless. The rules on transmitting apply to private use too; D4 only removes the placing-on-the-market obligations. |
| D17 | Clock source during testing | **Network time (NITZ) for the displayed clock and message timestamps; GNSS time replaces it whenever there is a fix; the last known time is saved so the clock never runs backwards after a reboot.** | The rule "never trust network time for security" in `13` §9 stays and comes back with phase C. |
| D18 | Modem NV writes for the telephony core (CLAUDE.md asks before NV writes) | **Allowed:** `AT+CMGF=0` (PDU mode), `AT+CNMI` (new-SMS and cell-broadcast routing), `AT+CLIP=1` (caller ID), `AT+CTZU=1` (network time, D17). All four are AUTO_SAVE (A76XX manual V1.09 §1.4). | The modem core reads each value first and writes only if it differs, so in practice once per modem. Every other NV write (`AT+CNMP`, `AT*PROD`, IMS XML, `AT+IPREX`, `AT+CPMS=`, ...) still needs the owner at that moment. |
| D19 | Cell broadcast / IT-alert (`13` §9: "keep cell broadcast enabled") | **Show IT-alerts on Bothy.** Cell broadcasts are routed to the ESP32 (CNMI broadcast field, inside the D18 write), parsed with the same hardening as SMS, and shown as an interrupting alert like a call. | New `+CBM` parser and fuzz target in `src/modem`; UI alert screen in `src/ui`. Which message identifiers IT-alert uses must come from a source, not memory. |
| D20 | Undecodable incoming SMS | **Store the raw PDU on SD, then delete it from the SIM** (same store-then-delete order as D14). | The SIM never fills up with messages Bothy cannot read; the raw PDU stays available for inspection. |

## Status notes (not decisions)

- 2026-11-25, D8: stamps, IFAC and ratchet enforcement are in the protocol C ABI and interoperate with RNS 1.6.1 /
  LXMF 1.3.1 (`tools/interop`, PASS 79). Defaults until the network answers: stamps emitted but not enforced, IFAC
  off, ratchet enforcement off. Firmware wiring is an M1 step (`10`, "M1 wiring of the D8 network policy").
