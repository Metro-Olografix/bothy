# Third-party notices (Bothy)

Bothy is published as source only; no firmware binaries are distributed (decision D36 in `docs/16-decision-log.md`,
which revisits D4). This file lists what the source tree and the firmware contain; check every licence again before
any binary release.

## Code derived from ratspeak-handheld and Reticulum (Reticulum License)

`protocol/` (the C ABI crate around the Rust core) and `src/core/` come from ratspeak-handheld at commit `2e91b8ed`
(https://github.com/ratspeak/ratspeak-handheld), with Bothy's modifications. The protocol core built from
`third_party/rsReticulumLite` and `third_party/rsLXMFLite` (fetched by `scripts/fetch-core-sources.sh`) is derived from
Mark Qvist's Reticulum and LXMF reference implementations. All of it is under the Reticulum License in `LICENSE`
(MIT terms plus two conditions: no use in systems designed to harm humans, no use in AI/ML training datasets).
ratspeak's original notice is kept unchanged in `NOTICE`; the licences of the Rust crates the core depends on are in
`licenses/`.

rsLXST (LXST, Mark Qvist, CC BY-NC-ND / Ratspeak-only licence) is **not** part of Bothy (D3). Live voice calls with
LXST are on hold (D22).

## Libraries linked into the firmware

| Component | Licence | Note |
|---|---|---|
| ESP-IDF 5.5 | Apache-2.0 | framework |
| Arduino-ESP32 3.3 | LGPL-2.1 | framework |
| LVGL 8.3.11 | MIT | UI |
| GxEPD2 1.5.5 | **GPL-3.0** | e-paper driver. GPL-3.0 does not allow the Reticulum License's extra conditions: a firmware image with both cannot be distributed. Fine for private use; replace before any distribution. |
| Adafruit TCA8418, GFX, BusIO | BSD / MIT | keyboard; GFX is a GxEPD2 dependency |
| ArduinoJson 7.4.3 | MIT | |
| joltwallet/littlefs | MIT | ESP-IDF component |
| Codec2 (David Rowe) | LGPL-2.1 | voice notes (D21), fetched by `scripts/fetch-codec2.sh`; keep it relinkable if ever distributed |

Bring-up envs only: RadioLib 6.4.2 (MIT). Test and host tools: Python RNS/LXMF (Reticulum License, interop harness
only), libFuzzer/clang (Apache-2.0 with LLVM exception).

Datasheets, SIMCom manuals, 3GPP/ETSI specifications and LilyGO material are not committed; `scripts/fetch-references.sh`
fetches them for reading.
