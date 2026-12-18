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
| libssh2 1.11.1 | BSD-3-Clause | SSH-2 client, linked with ESP-IDF Mbed TLS. Pinned upstream archive; see licenses/libssh2-COPYING.txt. |
| ESP-IDF 5.5 | Apache-2.0 | framework |
| Arduino-ESP32 3.3 | LGPL-2.1 | framework |
| LVGL 8.3.11 | MIT | UI, including existing fallback symbol glyphs |
| Bothy Ink bitmap strikes (Open Sans raster derivatives) | Apache-2.0 | Committed BDFs and full notices in `licenses/INK-FONTS.md`. Historical X11 BDF assets remain under their original Adobe/DEC permissive license. |
| Atkinson Hyperlegible bitmap derivatives | OFL-1.1 | See licenses/INK-FONTS.md and Atkinson-Hyperlegible-OFL.txt. |
| DejaVu Sans Mono bitmap derivatives | Bitstream Vera / DejaVu | See licenses/DejaVu.txt. |
| ProgCleanCo bitmap derivatives | MIT | Original ProggyCleanConsole raster, see licenses/ProgCleanCo-MIT.txt. |
| GxEPD2 1.5.5 | **GPL-3.0** | e-paper driver. GPL-3.0 does not allow the Reticulum License's extra conditions: a firmware image with both cannot be distributed. Fine for private use; replace before any distribution. |
| Adafruit TCA8418, GFX, BusIO | BSD / MIT | keyboard; GFX is a GxEPD2 dependency |
| ArduinoJson 7.4.3 | MIT | |
| joltwallet/littlefs | MIT | ESP-IDF component |
| Bosch Sensortec BHI2xy SensorAPI | BSD-3-Clause | Pinned commit 177681d120ac42760c9f19505697ccd5c7103e87; license in src/boards/tdeckmax/hal/bosch/LICENSE. RAM firmware fetched separately using scripts/fetch-bhi260ap.sh. |
| Codec2 (David Rowe) | LGPL-2.1 | voice notes (D21), fetched by `scripts/fetch-codec2.sh`; keep it relinkable if ever distributed |

Bring-up envs only: RadioLib 6.4.2 (MIT). Test and host tools: Python RNS/LXMF (Reticulum License, interop harness
only), libFuzzer/clang (Apache-2.0 with LLVM exception).

Datasheets, SIMCom manuals, 3GPP/ETSI specifications and LilyGO material are not committed; `scripts/fetch-references.sh`
fetches them for reading.

## Media and SSH dependencies

The build uses chmorgan/esp-libhelix-mp3 1.0.3 (Helix fixed-point MP3 decoder,
RPSL, see the dependency LICENSE and source notices). The decoder is fetched separately.
Binary redistribution remains subject to review.

The SSH client requires [libssh2 1.11.1](https://libssh2.org/download/libssh2-1.11.1.tar.gz)
(BSD-3-Clause, upstream AUTHORS/COPYING) with ESP-IDF's Mbed TLS backend.
It opens outbound connections only. See [integration notes](docs/19-integration.md).
