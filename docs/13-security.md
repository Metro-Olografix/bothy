# 13 — Security: threat model, what the hardware can deliver, and the plan

Research snapshot: 2026-11-25. Sources are listed inline and in `12-sources.md` → "Security". Items marked
*inferred* or *unverified* are not facts yet: do not build hard assumptions on them (see AGENTS.md).

**Status after the owner decisions (2026-11-25): this document is the design for a later phase, not the current
plan.** Read it with these corrections:

- **D7, never burn eFuses.** Everything that needs an eFuse is out: Secure Boot, flash encryption, PSRAM
  encryption, HMAC-based NVS encryption, the eFuse HMAC branch of the key hierarchy in §6, the debug-lock bits and
  the eFuse budget in §4, the release keys in §11 and the original S5 in §12. The sentence "flash encryption is
  mandatory" in §3 describes what the hardware would need, not what Bothy does. Threat T1 in §2 is **not** met: the
  device can be reflashed over USB.
- **D13, strong encryption deferred until everything else is tested.** §6 and §10 (key hierarchy, encrypted
  stores, lock, duress PIN, shred) are phase C in `10`. Until then data is in plaintext. Only the entropy fix in §7
  is built now.
- **Gap found in the review, to settle before phase C:** without eFuses the ESP32-S3's USB-Serial-JTAG stays
  enabled, so a running, screen-locked device can *probably* have its RAM (KEK, identity key) read over the USB
  port (*inferred* from the chip defaults, not tested). The screen PIN, auto-lock and wrong-attempt shred of D6 then
  only protect a powered-off device. A shred also cannot undo a flash copy taken earlier, and overwriting an NVS
  entry does not erase the old value from the flash page.
- **D14, D15, D17:** no SIM PIN, automatic network mode and network time for the clock during testing; the
  matching rows in §9 come back with phase C.

The owner's goal is "the highest security level achievable" on the T-Deck Max. This document says what that level
actually is, what stands in the way in the planned code base, and in which order to build it.

## 1. The honest ceiling

The ESP32-S3 is a general-purpose MCU, not a secure element. With everything enabled it gives you signed boot,
encrypted flash and PSRAM, encrypted key storage and locked debug ports. That stops a thief, a border/customs
style "plug it in and copy it" examination, and a remote attacker who only has radio access.

It does **not** stop a well-equipped lab with physical access and time:

- The S3 has **no hardware glitch detector** (Espressif, AR2026-005). In AR2026-005 Espressif confirms recovery of
  AES-128 keys from the S3's general-purpose AES peripheral with voltage fault injection; no fix exists.
- Espressif's AR2023-007 (a CPA side-channel attack on XTS-AES plus a glitch, demonstrated on ESP32-C3/C6) says the
  CPA part is "theoretically" applicable to the S3. No S3 demonstration has been published.
- No Key Manager, no TEE, no per-task isolation on the S3 in ESP-IDF.

Consequence for the design: **hardware-bound keys alone are not enough.** Anything that must survive a lab attack
has to depend on a secret the user knows (passphrase/PIN through a slow KDF), so that a powered-off, locked device
holds only ciphertext whose key is not on the device.

## 2. Threat model

| # | Attacker | Capability | Target level |
|---|---|---|---|
| T1 | Thief / finder | Holds the device, USB cable, esptool, SD card reader | **Defeat completely**: no data, no identity, no reflash to a trojan |
| T2 | Forensic examiner (police/customs tooling, a few days) | T1 + desoldering flash, reading the SD card, cheap glitching | Defeat for a powered-off/locked device: only ciphertext; passphrase not brute-forceable cheaply |
| T3 | Lab attacker (weeks, fault injection, side channels) | T2 + AR2026-005-class attacks | Cannot be fully defeated on this chip; the user passphrase is the last line |
| T4 | Remote attacker via radio inputs | Crafted LoRa/Reticulum packets, crafted SMS, USSD, cell broadcast, a hostile base station | **Defeat**: memory-safe/bounded parsers, no code paths triggered by message content |
| T5 | Network observer | Cellular operator / IMSI catcher; LoRa listener with a direction finder | SMS/calls cannot be protected end-to-end; minimise metadata; LXMF for content |
| T6 | Compromised modem baseband | Lies on UART, floods RI, records the call mic, talks to the network on its own | Contain it: UART-only boundary, power cut, strict parser |
| T7 | Supply chain | Tampered prebuilt libraries, dependencies, toolchain | Rebuild from pinned source, record hashes, minimise dependencies |
| T8 | Messenger gateway compromise (added 2026-11-25, see `15`) | Takes over the owner's gateway server that bridges Signal/Telegram/WhatsApp to LXMF | Out of the device's control: the gateway holds every bridged session key. Owner-run, single tenant, disk encryption; the device treats gateway messages like any other LXMF peer |

## 3. Board-level attack surface (from the schematic, `T-Deck Pro Max V0.1 25-09-11`, read 2026-11-25)

- **External flash and PSRAM are separate chips** (U7 W25Q128 flash, U8 APS6404 PSRAM, page 2). They can be
  desoldered and read → flash encryption is mandatory, not optional.
- **P6 is a 4-pin 1.0 mm connector with VDD3V3, U0TXD, U0RXD, GND** (page 2): a UART0 port. UART0 is the ROM
  bootloader's serial port (download mode + boot log). Whether P6 is reachable from outside the case, and whether
  it is the "QWIIC slot" mentioned in LilyGO's comparison sheet, is *unverified* (check on the unit).
- **USB-C goes to the ESP32-S3's native USB** (USB_DP/USB_DM, page 2): USB-Serial-JTAG → ROM download, JTAG and
  the app console all on the same connector.
- **The modem reaches the ESP32 only through TXD/RXD/DTR/RI** via an RS0104 level shifter whose modem side is
  powered by the modem's VDD_EXT (page 6). Modem I2C, GPIOs, UART3, DBG_UART, RTS/CTS/DCD are not connected;
  modem USB goes only to test points TP3–TP6 (page 5). There is no DMA or shared memory → a compromised baseband
  can only send bytes, toggle RI and play audio when the ESP32 routes it (P12 HIGH).
- **The call microphone is powered by the modem's mic line** (*inferred* from page 6: MEMS mic U22 VDD/OUT on
  MICP, ground return via 2.2 kΩ to MICN). With the modem rail off (XL9555 P00 LOW) the call mic has no power.
  With the modem on, the modem decides when it listens (`AT+CREC` can record without a call).
- **The ES8311 microphone (MIC-4103)** is a separate mic under ESP32 control.
- **The SIM and the microSD share one tray** (*inferred*, see `08`): the SD card is the easiest thing to take →
  everything on it must be encrypted.
- **E-paper keeps its last image with no power.** Whatever is on screen when the device sleeps, locks, crashes or
  runs flat stays readable. The lock and shutdown paths must draw a neutral screen *before* sleeping (this is a
  design consequence, not a datasheet fact).

## 4. ESP32-S3 security features (source: ESP-IDF stable docs for esp32s3, IDF v6.1.1 at the time of writing)

| Feature | What the S3 offers | Notes for Bothy |
|---|---|---|
| Secure Boot v2 | **RSA-3072 (RSA-PSS) only** on S3; up to 3 key digests in eFuse, revocable | ECDSA secure boot is only on newer chips. Revoke unused slots. |
| Flash encryption | XTS-AES-128 (1 key block) or XTS-AES-256 (2 blocks); development or release mode | **Also encrypts PSRAM** through the cache. Does **not** cover NVS (needs NVS encryption), partitions not flagged `encrypted`, or the SD card. XTS leaks equality of identical 16-byte blocks. |
| NVS encryption | Flash-encryption scheme (`nvs_keys` partition) or **HMAC scheme** (key derived at runtime from an eFuse `HMAC_UP` key; nothing stored in flash) | The HMAC scheme exists from **ESP-IDF 5.2**; it does not exist in IDF 4.4. Page headers stay in clear. |
| HMAC peripheral | HMAC-SHA256 with an eFuse key software cannot read; upstream mode returns the MAC to software | Use it to derive a per-device key (e.g. HMAC(eFuse key, "bothy-sd-v1")) — the root never leaves hardware, the derived key does sit in RAM. |
| Digital Signature (DS) | RSA up to 4096-bit with an HMAC-wrapped private key | No ECDSA peripheral on S3; not useful for Reticulum keys (Ed25519/X25519). |
| Debug lock | `DIS_PAD_JTAG`, `DIS_USB_JTAG`, `SOFT_DIS_JTAG` (HMAC re-enable), `DIS_USB_SERIAL_JTAG`, `DIS_USB_SERIAL_JTAG_DOWNLOAD_MODE`, `DIS_USB_OTG(_DOWNLOAD_MODE)`, `DIS_DOWNLOAD_MODE` or `ENABLE_SECURITY_DOWNLOAD` | The bootloader hard-disables JTAG by default once SB or FE is on. Secure Download Mode still allows plain flash writes but no reads, no RAM loading, no eFuse writes. |
| Anti-rollback | `SECURE_VERSION` eFuse, 16 bits on S3 → **only 16 bumps per device lifetime** | Bump it only for security fixes. |
| Memory protection | PMS-based I/D split (`CONFIG_ESP_SYSTEM_MEMPROT_FEATURE`), on by default | **Not available for S3 on IDF 4.4**; available from IDF 5.0. |
| Stack/heap | Stack canaries (`COMPILER_STACK_CHECK_MODE`), end-of-stack watchpoint, heap poisoning | No HW stack guard on S3. |
| Task isolation | Only the beta `esp-privilege-separation` framework (C3/S3) | Not for the first iterations. |
| RNG | True random **only** with Wi-Fi/BT on, inside `bootloader_random_enable()`, or in the bootloader | **Otherwise "pseudo-random only"** — critical for Bothy, which keeps Wi-Fi/BT off (see §7). |
| Key Manager / TEE | Not on S3 | — |

**eFuse key-block budget (6 blocks):** Secure Boot 1 + flash encryption 1 (AES-128) or 2 (AES-256, not BLOCK9)
+ HMAC root for NVS/SD keys 1 + optional HMAC for JTAG re-enable 1 → at most one block spare.

**Ordering traps** (Espressif enablement workflows):
1. Flash encryption first, then Secure Boot, then NVS keys, then `ENABLE_SECURITY_DOWNLOAD`/`DIS_DOWNLOAD_MODE`
   **last** (after it, espefuse cannot burn anything).
2. On first boot, flash encryption write-protects `DIS_ICACHE`, and on the S3 that same write-protect bit also
   locks `DIS_USB_JTAG`, `DIS_USB_SERIAL_JTAG`, `DIS_PAD_JTAG`, `DIS_USB_OTG`, `DIS_DOWNLOAD_MANUAL_ENCRYPT`, and
   more. **Decide every USB/JTAG bit before enabling flash encryption.**
3. Flash encryption in development mode can be turned off only once per chip (3-bit counter).
4. All of this is **irreversible**. Per AGENTS.md, burning eFuses is a destructive operation: owner approval first,
   rehearse on a spare unit.

**What a locked device still allows:** signed OTA performed by the running app from any source (SD card, our own
USB CDC protocol, even LoRa). The app checks the signature before switching partitions, the bootloader checks it
again on every boot. To keep a USB update path, leave `DIS_USB_SERIAL_JTAG` unburned and burn only the JTAG and
download-mode bits.

### Known attacks — be precise about the chip

| Attack | Chip | Relevance to the S3 |
|---|---|---|
| AR2026-005 (2026-06): voltage FI + DFA recovers AES-128 keys from the general-purpose AES peripheral | **ESP32-S3** | Applies. Not the XTS flash-encryption engine. Matters if a long-lived key is used through the hardware AES. Needs board-level work (remove decoupling cap, FPGA crowbar). |
| AR2023-007 (2024-01): CPA on XTS-AES + glitch bypasses Secure Boot | ESP32-C3, C6 | "Theoretically" applicable to S3 per Espressif; not demonstrated on S3. |
| AR2023-005 / CVE-2023-35818: EMFI into download mode | ESP32 (V3) | **Does not apply** to S2/C3/S3 (ROM countermeasures). |
| LimitedResults/Raelize eFuse glitching, Ledger SCA | ESP32 (V1/V3) | Original ESP32 only. |
| CVE-2025-27840 "Bluetooth HCI backdoor" | Original ESP32 only | Espressif AR2025-004: C, S and H series unaffected. |
| AR2022-004: USB OTG / Serial-JTAG download eFuses | **ESP32-S3** | Burn `DIS_USB_SERIAL_JTAG_DOWNLOAD_MODE` separately. |
| AR2022-006: rare eFuse mis-burn of bootloader-generated keys | All, incl. S3 | Fixed in IDF ≥ 4.4.2 / 5.0. |

## 5. The toolchain problem (affects the agreed architecture)

ratspeak-handheld builds with PlatformIO `espressif32@6.7.0`, `framework = arduino`, which is **Arduino-ESP32
2.0.16 on ESP-IDF 4.4.7**. That has four security consequences:

1. **ESP-IDF 4.4 is end-of-life since July 2024** (Espressif AR2024-008): no more security fixes.
2. The Arduino framework ships a **prebuilt bootloader and sdkconfig**: setting `CONFIG_SECURE_BOOT*` /
   `CONFIG_SECURE_FLASH_ENC*` in `platformio.ini` does nothing (PlatformIO forum thread, Espressif's reply quoted
   there: you need Arduino as an ESP-IDF component, `framework = arduino, espidf`).
3. **No memory protection** for the S3 on IDF 4.4.
4. **No HMAC-based NVS encryption** on IDF 4.4.

Versions current on 2026-11-25: Arduino-ESP32 4.0.0 (IDF 6.1.1, released 2026-11-19) and 3.3.13 (IDF 5.5.6);
community platform `pioarduino` 61.04.00 (Arduino 4.0.0) and 55.03.313 (Arduino 3.3.13); official PlatformIO
platform 8.0.0 (Arduino 3.3.12 / IDF 5.5.5).

**Recommendation:** build Bothy on `pioarduino` 55.03.x (Arduino 3.3.x on IDF 5.5) with
`framework = arduino, espidf`, so the bootloader and sdkconfig are compiled from source, with separate
`sdkconfig.defaults` per env (`tdeckmax` dev, `tdeckmax_release`). Arduino 4.0 is too fresh (days old, Bluetooth
refactor). *Unverified:* that pioarduino hybrid builds produce a working SB+FE bootloader for the S3, and that the
ratspeak Arduino-2.x code and prebuilt Rust core port cleanly to Arduino 3.3 / IDF 5.5. **This is the first thing
to prove (milestone S0, §12)**, because switching frameworks after M1–M3 costs far more than switching now.

## 6. Data at rest: key hierarchy

What ratspeak does today (verified in code, `references/ratspeak-handheld` @ 2e91b8ed):

- The identity private key (64 bytes, X25519 + Ed25519 seed) is stored **in plaintext** on LittleFS
  (`/identity/identity.key`, `src/core/reticulum/IdentityManager.cpp:306-326`) and mirrored **in plaintext into
  NVS** key `privkey` (`IdentityManager.cpp:611-645`).
- Messages are plaintext JSON on LittleFS/SD (`src/core/storage/MessageRecord.h:385-390`).
- Ratchet ring and peer ratchets are plaintext on LittleFS.
- The partition table has no `nvs_keys`, no `encrypted` flag, and a `coredump` partition
  (`partitions/standalone-16mb.csv`). A coredump can contain keys in RAM.
- "Identity backup" = `esptool read-flash` of the whole chip; imported key files on SD are never deleted.
- Factory reset erases NVS but only unlinks files on LittleFS/SD (data recoverable).

Proposed Bothy design (author's design; nothing below exists yet).
**Owner decision D7 (2026-11-25): no eFuses are burned**, so the `eFuse HMAC_UP key` branch below is dropped: the KEK
is derived from the passphrase alone, and a copied flash/SD can be attacked offline, bounded only by the KDF cost and
the passphrase strength.

```text
user passphrase ──► slow KDF (Argon2id in PSRAM if fast enough, else PBKDF2-HMAC-SHA256, high iterations)
                         │
eFuse HMAC_UP key ──► HMAC("bothy-kek-v1") ─┐   (ties the KEK to this chip: a copied flash/SD is useless elsewhere)
                         ▼                   ▼
                    KEK = HKDF(kdf_out ‖ hmac_out)
                         │ wraps
         ┌───────────────┼────────────────────────────┐
   identity key     storage key pair (X25519)     DB key (symmetric, contacts/settings/ratchets)
                    public half stays unwrapped
```

- **Locked but still receiving.** A Reticulum node must decrypt incoming traffic while locked, so the identity key
  has to stay in RAM while the device is on. Data written while locked is encrypted to the **public** storage key
  (sealed-box style), so only an unlocked device can read the message store. After a reboot the device stays
  locked (no mesh RX) until the passphrase is entered. Cost: the user must unlock after every reboot.
- **SD card:** every file encrypted and authenticated (AEAD, e.g. ChaCha20-Poly1305 or AES-GCM in software), with
  file names that leak nothing. SMS and LXMF stores both live here.
- **Crypto-shredding:** wipe = destroy the wrapped keys (overwrite the NVS entries and the eFuse-bound salt), not
  deleting files. Erasing flash blocks and the SD is a bonus, not the guarantee.
- **Duress PIN:** a second PIN that crypto-shreds silently and shows an empty device.
- **Wrong-PIN policy:** exponential delay; after N failures, shred (owner decides N).
- **Ratchet keys** only give forward secrecy if old ones are actually destroyed — with encryption at rest plus key
  rotation, a retired ratchet key is unreadable once its wrapping entry is overwritten.
- **Avoid the hardware AES peripheral for long-lived keys** given AR2026-005 (software AES/ChaCha in the Rust core
  instead). Software crypto is not glitch-proof either, but it removes the one published S3 attack path.
  *Author's judgement, not an Espressif recommendation.*
- **Disable the flash coredump** in release builds (or ensure the coredump partition is encrypted).
- **No plaintext backup.** Identity export = file encrypted with a user passphrase, shown as a one-time screen or
  written to SD and then shredded.

## 7. Entropy (a bug to fix before any key is generated)

`RustEntropy::fill` uses `esp_random()` and assumes "RF subsystem enabled on all three boards"
(`references/ratspeak-handheld/src/core/protocol/RustEntropy.h:8-25`). ESP-IDF states `esp_random()` is only
pseudo-random unless Wi-Fi/BT is running or `bootloader_random_enable()` is active. ratspeak never calls
`bootloader_random_enable()` (grep), and Bothy will keep Wi-Fi and BT off. **The identity created on first boot
could come from a pseudo-random source.**

Fix: wrap every key generation (identity, ratchets, ephemeral X25519, IVs, storage keys) in
`bootloader_random_enable()` / `bootloader_random_disable()` (it uses the SAR ADC: no ADC or RF use inside the
window), feed it into a DRBG, and add a basic health test (repetition/adaptive proportion) at boot.
microReticulum has the same caveat (ChaCha pool stirred from `esp_random()`, seed saved in plaintext NVS).

## 8. Reticulum and LXMF layer

### What the protocol gives (RNS 1.6.1, LXMF 1.3.1)

- Identity = X25519 + Ed25519; packets use ephemeral X25519 → HKDF → AES-256-CBC + HMAC-SHA256 (encrypt-then-MAC,
  constant-time compare, Fernet version/timestamp dropped). Links have ephemeral keys and forward secrecy.
- **Ratchets** give forward secrecy to non-link packets; enforcement is opt-in per destination and LXMF defaults to
  `enforce_ratchets=False`.
- **IFAC** keeps outsiders off an interface and masks headers from non-members. It does not authenticate
  individual senders, has no replay protection, and its KDF has no stretching → **use a high-entropy (≥128-bit
  random) passphrase**, never a word.
  If the core refuses an edited code (2026-12-24), nothing changes: the interface goes on with the setting it had and
  the edit is not saved. A saved code that is refused at boot leaves the interface closed in both directions, never
  clear (`src/net/IfacGate.h`).
- **LXMF** messages are signed with Ed25519: authentic, but **not deniable** — a decrypted message proves who wrote it.
  Propagation nodes learn recipient hash, size and timing, not sender or content.
- **Metadata that always leaks on LoRa:** announces carry the destination hash, public keys, sender's Unix time
  (in `random_hash`), optional ratchet, and `app_data` (LXMF display name). Path requests are plaintext and since
  1.6.0 include the requester's transport identity hash. Every transmission can be direction-found.
- **No independent audit, no CVEs** for RNS/LXMF as of 2026-11-25. The "not externally audited" sentence was removed
  from the manual in 1.1.3 without an audit being announced. Self-reported fixes exist (IFAC 0.3.8/0.4.1/0.4.8,
  link forward secrecy only since 0.3.12, decompression bomb in Resources 1.1.9).
- **Network stamps (interop deadline; C ABI support added 2026-11-25, see `16` status notes):** RNS 1.6.1 emits proof-of-work stamps on announces, path requests and link
  requests; **1.6.2 will drop unstamped ones by default.** The ratspeak announce builder adds no destination stamp
  (`references/ratspeak-handheld/protocol/src/announce.rs:57-134`); path requests are unstamped too (verified
  2026-11-25 by `tools/interop`: 48-byte 1.6 format, accepted by RNS 1.6.1, dropped with `STAMPS_ENFORCED`) → Bothy may stop
  being reachable once the owner's network moves to 1.6.2.

### ratspeak-handheld gaps (verified in code @ 2e91b8ed unless marked)

| Area | Finding | Bothy action |
|---|---|---|
| IFAC | **Wired 2026-12-08 (D25):** masked/unmasked at the LoRa and TCP drivers (`src/core/transport/Ifac.h`); the hub uses it (D26). Before: implemented in the Rust Lite core, **not wired** in the firmware ("No handheld IFAC is configured", `src/core/protocol/RustInterfacePump.cpp:343`) | Wire it; required if the owner's network uses IFAC (2026-12-08: no IFAC seen on the owner's network; D8 open) |
| Ratchets | Always on, **never enforced**; ring of 64 keys rotating every 12 h (upstream: 512 every 30 min) → ~32-day exposure window | Enforce on Bothy's own LXMF destination after interop tests; shorter rotation |
| Announces | Always include a display name (device-derived fallback); `stamp_cost` nil; periodic every 30 min | No-name option, manual announce, set an inbound stamp cost |
| USB console | Always compiled, unauthenticated: set frequency/TX power, send LXMF as the device identity, remote UI that dumps visible labels as JSON (`src/core/diagnostics/DeviceDiagnostics.cpp:385-470`) | **Compile out of release builds** |
| Wi-Fi/TCP/Auto | Always built, off only at runtime; GitHub release check contacts api.github.com | Remove at compile time for Bothy phase 1 (LoRa only). **Done 2026-11-25:** `HAS_WIFI false` on the T-Deck Max; the interface pump guards its TCP/Auto/Wi-Fi calls, and those drivers, `WiFiConnection`, `NetworkCoordinator` and the release check are not in the build (`src/CMakeLists.txt`). **2026-12-08 (D24):** the TCP client is back for the LTE hub (`HAS_TCP_CLIENT`); Wi-Fi and AutoInterface stay out (Wi-Fi remains an owner decision, §13 item 7); the GitHub release check stays out |
| Lock screen | None | Required (§10) |
| Rust core | `#![forbid(unsafe_code)]`, no heap, fixed tables, announce airtime cap 2 %; FFI crate uses `unsafe` | Keep the bounded design; fuzz parsers on host (cargo-fuzz) |
| Prebuilt `.a` | sha256 matches `PROVENANCE.txt` (self-consistency only); no signature; single author; nightly esp Rust | Rebuild from the pinned sources ourselves, record our hashes |

### Licensing items that affect the fork (verified)

- `references/ratspeak-handheld/NOTICE`: **rsLXST (voice memos) is licensed for "non-commercial use only. No
  derivatives or use outside Ratspeak is permitted."** `protocol/Cargo.toml` depends on `lxst-codec2` and
  `lxst-embedded` without a feature flag, and the prebuilt `.a` does contain LXST code (verified 2026-11-25, see `05` and D3). A Bothy
  fork must rebuild the core **without LXST** or get a licence from its author.
- The Reticulum maintainer's `AGENTS.md` in the RNS repo (1.6.1) argues that primarily machine-generated
  copies/ports of RNS are derivative works of the licensed code and that "clean-room" claims for them do not hold.
  Bothy is developed with an AI assistant: **keep the Reticulum License notices on everything derived from
  ratspeak/RNS, keep a record of human design decisions, and do not describe any Bothy code as a clean-room
  implementation.** Not legal advice; ask the owner whether to seek the maintainer's view.
- **Upstream endorsement (RNS README, master f55c0c6):** the "Community Implementations" section lists only
  **microReticulum** (C++, MCU) and **Reticulum-Go** as implementations with "sensible security and development
  practices" and ≥ 18 months of development, and warns that users of unlisted implementations carry the
  responsibility. **ratspeak is not listed.** Its earlier AGPL licensing was criticised by the maintainer
  (`docs/history/2026_09_18_Yes_I_am_Angry.md`); a note added in November 2026 says Ratspeak corrected it within
  hours and all Ratspeak code is now under the Reticulum License. Ratspeak is also the credited reporter of two
  RNS security fixes (1.1.9, 1.6.1).
- **Neither base has been audited.** ratspeak's core uses standard RustCrypto/dalek crates (`aes` 0.8.4, `cbc`,
  `ed25519-dalek` 2.2.0, `x25519-dalek` 2.0.1, `hkdf`, `hmac`, `sha2`) and has a SECURITY.md; microReticulum uses a
  fork of rweather/Crypto, has no SECURITY.md, a non-constant-time token MAC compare
  (`src/microReticulum/Cryptography/Token.cpp:65-78`), and still no ratchets.

## 9. Cellular layer (A7682E)

What cannot be fixed by firmware: SMS and calls are encrypted only on the radio hop (operator and lawful intercept
see everything); silent (type-0) SMS and SIM OTA/STK messages are handled inside the modem/SIM and never reach the
host; the network always knows the serving cell. The 5GMap study (Tor Vergata, WONS 2024) tested three of the
four main Italian operators and found NAS null ciphering negotiable on all three (the only NAS option on two), so a
"null cipher" alarm would be noise in Italy even if the modem reported it — and the A76XX AT manual exposes
**no ciphering indicator**.

What the firmware can do (AT manual V1.09 section numbers in brackets):

| Measure | How | Notes |
|---|---|---|
| **Hard modem kill** ("airplane" / privacy mode) | `AT+CPOF`, then XL9555 P00 LOW | Also cuts the call mic (*inferred*, §3). No calls/SMS while off. |
| **Least functionality** | Never use `AT+CFOTA`, `AT+CLBS`, or the modem's internal TCP/SSL/HTTP/MQTT stacks for user data; read `AT+AUTOREGCFG` once and confirm it is off [33.2.2]. A PDP context is opened **only** for PPP to the ESP32, only while the user has data on (`14`) | Before the LTE data scope (2026-11-25) this row said "no PDP contexts, bar data on the SIM"; that still applies to a user who keeps data off. |
| **SIM PIN** | `AT+CLCK="SC",1,<pin>`, `AT+CPIN`, `AT+SPIC` [6.2] | Enter PIN at boot from the user; never store it in plaintext. |
| **SIM change alarm** | Compare `AT+CICCID` / `AT+CIMI` against stored hashes; `AT+UIMHOTSWAPON` | |
| **"Allow 2G" toggle** | `AT+CNMP=38` (LTE only) | **AUTO_SAVE = NV write → owner approval (AGENTS.md).** Without working VoLTE, LTE-only means **no calls at all** (CSFB needs 2G). Re-allow 2G for 112 calls, as Android does. |
| **Downgrade / jamming monitor** | `AT+CNSMOD=1` RAT-change URC [4.2.11], `AT+CPSI?` [4.2.9], `AT+CREG=2`, `AT+CNETCI`, `AT+SJDR`/`AT+SJDCFG` jamming (firmware ≥ A011B04) [36] | Plus a GNSS-tagged local cell table: unknown strong cell, LAC change while stationary, 2G cell with no neighbours. Weak heuristics; a compromised modem can fake them. |
| **Clock** | Do not trust NITZ (`AT+CTZU=1` lets a fake cell set the time); use GNSS time for anything security-relevant | |
| **Undocumented commands** | Probe `AT+CSHELL=?` and similar once on the real unit | `AT+CSHELL` is a root shell on SIMCom SIM7600G (CVE-2025-26412); no A76XX advisory found. |

**AT parser hardening (T4/T6):** treat every byte from the modem as attacker-controlled (SMS sender/body, CLIP
number, CNAP name, USSD, cell broadcast).

- Bounded line reader (e.g. 512 B), drop overlong lines, resync on CR/LF.
- One grammar per URC/response instead of free-form `sscanf`; always give `%[...]` a width.
- Phone numbers: whitelist `[0-9+*#]`, cap at about 32 characters. Validate before building `ATD…;`, so a `;` or CR
  in a stored contact can never inject a second command.
- **Prefer PDU mode (`AT+CMGF=0`)**: the SMS body arrives as hex, so it cannot smuggle CR/LF or a fake `OK`/`+CLIP`
  line into the stream (text-mode injection is *inferred*, not tested). The PDU decoder must check every length
  field (address length, UDHL ≤ UDL, septet counts, concatenation IE ranges, UCS2 surrogates) — these are exactly
  the oFono bug sites (CVE-2023-4233, CVE-2024-7547, CVE-2024-7539). Fuzz it host-side.
- Strip control and bidi characters before displaying names or SMS text.
- Match responses to the pending command; ignore unsolicited `OK`/`RING`.
- Never act on SMS content automatically. Rate-limit RI wakes (battery-drain DoS).
- Never log numbers or SMS text by default (already a AGENTS.md rule).
- Keep cell broadcast enabled: IT-alert (Italy's public warning system) uses it.

**End-to-end confidentiality:** encrypted-SMS apps are dead (Silence, last release 2019). LXMF over LoRa is Bothy's
end-to-end encrypted channel. A Bothy-to-Bothy encrypted binary-SMS mode is possible in theory (operator still sees
who/when) — idea for "Later", not a commitment.

## 10. UI, physical and operational security

- **Lock screen** with auto-lock timeout; passphrase on boot, short PIN for re-unlock while the KEK is in RAM
  (owner decides the policy). The keyboard makes a real passphrase practical.
- **E-paper hygiene:** draw a neutral lock screen before every sleep, lock, and low-battery shutdown; notification
  previews off on the lock screen by default.
- **Duress PIN** and **wrong-PIN shred** (§6).
- **Privacy modes** wired to the XL9555: modem off (P00), GNSS off (P02), LoRa TX off or RX-only, ES8311 mic path off.
  **As built (2026-12-24):** Settings > Privacy > Microphone is a *software* switch: `voice/AudioDevice` refuses every
  capture, the console's included, and a take in progress is stopped and discarded. No XL9555 pin is known to cut the
  ES8311 microphone's supply, so the UI no longer claims a power rail. Radio silence also refuses and stops Wi-Fi scans.
- **No USB data while locked:** in release builds the USB-Serial-JTAG console is either compiled out or limited to
  a signed-update protocol that only works when unlocked.
- **Wipe on tamper?** The board has no tamper switch; the IMU (BHI260AP) could detect case opening only
  heuristically — not planned.
- **Time:** GNSS time for certificates/ratchet ages; never NITZ alone.

## 11. Build, update and supply chain

- **Signed updates only:** Secure Boot v2 release key kept offline (not on the development laptop); app-side
  signature check before `esp_ota_set_boot_partition()`; anti-rollback only for security fixes (16 bumps max).
- **Dev vs release units:** development boards never get release eFuses (at most Secure Boot with a separate dev
  key). Release keys on release units only. Rehearse the full burn sequence on a **spare T-Deck Max** first.
- **Rebuild the Rust core** from the pinned rsReticulumLite/rsLXMFLite commits without LXST, compare with ratspeak's
  `PROVENANCE.txt`, publish Bothy's own hashes. Aim for reproducible firmware builds (pinned toolchain, pinned
  libraries, `SOURCE_DATE_EPOCH`).
- **Minimise dependencies:** no Wi-Fi/BLE stacks compiled in (since D24, 2026-12-08, the LTE data scope of `14` is back: its lwIP/PPP/mbedTLS path is
  compiled in, off by default; BLE stays out); review each Arduino library pulled in
  (GxEPD2, SensorLib, Adafruit drivers, HynTouch) and pin exact versions.
- **Compiler hardening:** `CONFIG_COMPILER_STACK_CHECK_MODE_STRONG`, memory protection on (IDF ≥ 5.0), heap
  poisoning in dev builds, `-Wformat-security`, no `printf` of attacker data with a non-literal format.
- **Host-side tests and fuzzing:** PDU decoder, AT line parser, LXMF/announce parsers, storage format.

## 12. Plan: security work per milestone

Re-mapped on 2026-11-25 to the owner decisions: see `10-roadmap.md` → "Security track" (S5 reduced to no-eFuse
release hygiene by D7; S7 deferred with LTE data and apps by D1, LTE data back in M3 by D24). The table below is the original plan.

| Step | When | Scope |
|---|---|---|
| **S0 Toolchain decision** | **Before M0 code** | Prove `pioarduino` 55.03.x with `framework = arduino, espidf` builds a blink + SB/FE-capable bootloader for the Max; check that ratspeak code and the Rust core link on Arduino 3.3/IDF 5.5. Owner decides (§13). |
| S1 Entropy + no plaintext keys | M1 | `bootloader_random_enable` window for all key generation; identity never written in plaintext; own NVS namespaces; coredump off. |
| S2 Storage encryption + lock | M2 | KEK hierarchy (§6), encrypted SD/LittleFS stores, lock screen, e-paper hygiene, duress PIN. |
| S3 Hardened telephony | M3 | PDU-mode parser with fuzz tests, SIM PIN, SIM-change alarm, least-functionality modem config, modem kill switch. |
| S4 Mesh hardening | M1/M5 | IFAC wired, ratchets enforced on own destination, announce privacy options, RNS 1.6 stamps. |
| S5 Device lock-down | Before "daily carry" (M5) | Release env, Secure Boot v2 + flash encryption (release) + HMAC NVS encryption + JTAG/download eFuses, signed OTA from SD. **Owner approval and spare-unit rehearsal first.** |
| S7 Connectivity and apps | LTE data: M3 (D24, 2026-12-08); apps/gateway deferred (D1; was M6/M7) | §14: TLS on the ESP32 with pinning, data-off default, per-app encrypted storage, gateway threat T8 documented for the owner. |
| S6 Cell monitor | Later | Downgrade/jamming URCs, GNSS-tagged cell table, "Allow 2G" toggle (needs VoLTE confirmed + NV-write approval). |

## 13. Decisions for the owner

**Status 2026-11-25: closed.** The owner's answers are recorded in `16-decision-log.md` (D1–D11): item 1 → D2
(pioarduino IDF 5.5), 2 → D3/D4 (ratspeak rebuilt without LXST, private use, no maintainer contact for now),
3 → D5/D6 (phone works before unlock, mesh waits; balanced lock policy with shred and duress PIN), 4 → D7 (**never
burn eFuses**: no Secure Boot, no flash encryption, KEK from the passphrase only), 5 → D11 (aim for LTE-only),
6 → D8 (unknown, to ask the network), 7 and 8 → D1 (deferred with LTE data and the gateway; LTE data back by D24, 2026-12-08). The list below is kept
as the original question set.

1. **Toolchain:** move from `espressif32@6.7.0` Arduino (IDF 4.4, EOL, no SB/FE through PlatformIO) to
   `pioarduino` + `arduino, espidf` on IDF 5.5? (Recommended; it changes the "agreed" base build.)
2. **Fork terms:** rebuild ratspeak's Rust core without LXST (lose voice memos or rewrite them under a clean
   licence) or ask for a licence? And how to handle the Reticulum maintainer's position on machine-generated ports.
   Re-weigh the base itself: ratspeak (ratchets + LXMF, not endorsed upstream) vs microReticulum (endorsed, no
   ratchets, no LXMF, crypto library needs hardening).
3. **Unlock policy:** passphrase at every boot (no mesh RX until unlocked) — acceptable for a phone substitute?
   Auto-lock timeout, PIN length, wrong-PIN shred threshold, duress PIN yes/no.
4. **eFuse lock-down:** on which unit and when; keep a USB update path (leave `DIS_USB_SERIAL_JTAG` unburned) or
   SD-card-only updates; XTS-AES-128 vs 256 (256 costs one more key block).
5. **2G policy:** LTE-only requires confirmed VoLTE on the owner's SIM; otherwise keep 2G and use the monitor only.
6. **Network side:** does the owner's Reticulum network use or plan IFAC, ratchet enforcement, RNS 1.6.2 stamps?
7. **Wi-Fi** (added 2026-11-25): keep it compiled out, or compile it in, off by default, as a cheaper link than LTE
   for syncs at home (`14` §7)?
8. **Messenger gateway** (added 2026-11-25): accept that Signal/WhatsApp end-to-end encryption ends at the owner's
   gateway (`15` §6)? Which services to bridge, and is a bridged WhatsApp account's ban risk acceptable? If Bothy
   is ever distributed, confirm that the project never runs a shared gateway for other people.

## 14. LTE data, apps and the messenger gateway (added 2026-11-25)

The scope in `14` and `15` adds an IP link and a gateway. Security rules that follow from it:

- **TLS on the ESP32, never in the modem.** The A76XX TLS stack stops at TLS 1.2 and would hold plaintext in the
  baseband (T6). Use PPP over CMUX and mbedTLS on the ESP32, with certificate pinning for the owner's own servers.
- **Data off by default**, on per request, visible in the status bar while up. The modem kill switch (§9) also
  kills data.
- **State 2026-12-08:** data on demand by default (D25), shown in the status bar while up; IFAC on the hub
  interface (D26). The access codes are in NVS in plaintext until phase C (D13), like the identity; the console
  `ifac` command never echoes them, and `apn` no longer prints the context address (it identifies the subscriber).
  When the network gives no DNS, lookups (the hub's name) go to Quad9 (D27); with `ibox.tim.it` TIM's DNS is used.
- **Wi-Fi (D29)** is compiled in and **off by default**; station only (no AP, no AutoInterface yet). Saved
  passwords are in NVS `bothy_wifi` in plaintext until phase C; the IDF driver's own credential store is not used.
  Network names from a scan are untrusted input: sanitised before display, never logged. Radio silence turns it off.
- **Power off** leaves an "off" picture on the e-paper (it keeps its image without power), not the last screen.
- **New parsers from the network** (PPP/LCP, DNS, TLS, any HTTP/JSON an app uses) are T4 attack surface: keep them
  in maintained ESP-IDF components, keep versions pinned, and fuzz any parser Bothy writes itself.
- **Apps:** only built-in apps signed with the firmware in v1. No native code loaded at runtime unless Bothy checks
  its signature first; a future sandbox (WASM) gets no access to keys, raw sockets or the modem (`15` §2).
- **Per-app storage** under `/bothy/apps/<app_id>/`, encrypted with the same key hierarchy (§6).
- **Gateway messages are untrusted input** like any LXMF message: no code paths triggered by their content, control
  and bidi characters stripped before display (same rules as SMS, §9).

## Unverified (add to `09` open questions where testable)

- P6 reachability from outside the case and whether it is the QWIIC slot; the call-mic power path on the real board.
- ~~T-Deck Max ESP32-S3 chip revision and date code, and whether any eFuse is pre-burned by LilyGO.~~ Verified
  2026-12-08: rev v0.2, no security eFuse burned, no key purpose set (`09` Q12).
- pioarduino hybrid build producing a working SB+FE bootloader (moot with D7). ~~ratspeak + Rust core on Arduino 3.3 /
  IDF 5.5~~: verified on the device 2026-12-08 (M1).
- Whether ratspeak emits RNS 1.6 stamps on path requests. (The prebuilt `libratspeak_protocol.a` does contain LXST:
  verified 2026-11-25, D3.)
- A7682E: ASR SoC model; SIM Toolkit/OTA handling; FOTA image signing; whether the network can push FOTA; behaviour
  of the LTE default bearer; `AT+CSHELL` or similar hidden commands; SMS over SGs in LTE-only mode on Italian
  operators (Q22 in `09`); text-mode SMS line injection.
- Whether a running device's RAM can be read through USB-Serial-JTAG when no eFuse is burned (see the status note at
  the top).
- Argon2id cost on the S3 with PSRAM; RX latency of sealing incoming messages at rest.
- A published side-channel break of the S3 XTS-AES engine (none known; Espressif says "theoretical").

## Tools logs (D45, 2026-12-24)

`/bothy/tools/events.csv` and `range.csv` are plain text on the SD card, like the power log. An event is a kind and two
numbers: the type has no text field, so no message, name, network name or access code can get in. They still tell when
the device was on, and when and how it was connected. `range.csv` holds the first 8 digits of the address asked for and,
only if switched on for that test, **where the device was**. That position is never written to NVS
(`GPSManager::setLocationSaved`). Phase C should cover both files; until then, delete them before handing over the card.
