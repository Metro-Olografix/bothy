# Bothy

Firmware for the **LilyGO T-Deck Max (H807)**: a Reticulum/LXMF node over LoRa and, through the SIMCom A7682E as a
data link, over LTE. Messages are LXMF, voice is Codec2 voice notes (live calls over Reticulum later); cellular calls
and SMS are frozen except 112 (owner decision D24, 2026-12-08). The name comes from the Scottish *bothy*, an always-open mountain
shelter with no electricity, free for anyone passing by.

Status (2026-12-08, evening): **Phase B** of `docs/10-roadmap.md`. The firmware runs the mesh over LoRa and, since
the evening, over LTE end to end: PPP over CMUX with APN `ibox.tim.it` (D28), the owner's Reticulum hub over TCP with
an access code (IFAC, D26), data on demand (D25). Also on the device: voice notes, GNSS time, touch with configurable
touch keys, haptics, battery gauge, the boot screen, and a Power menu (restart, power off). Settings are organised by
Reticulum interface (D25). What is open is listed per milestone in `docs/10`; results are in `docs/09`. Wi-Fi is
in since D29 (station, off by default, uplink priority in Settings).

## Where things are

| Path | What |
|---|---|
| `CLAUDE.md` | Working rules for the repo (hardware facts, ground rules, build commands) |
| `docs/` | Research, decisions and plan. Start with `docs/00-project-brief.md`; decisions in `docs/16-decision-log.md`; plan in `docs/10-roadmap.md` |
| `src/ui/`, `src/epd/` | Bothy UI and e-paper refresh policy (LVGL/standard C++ only, shared by firmware and simulator) |
| `sim/` | Desktop simulator (SDL2 + LVGL 8.3.11). See `sim/README.md` |
| `src/core/`, `protocol/` | From ratspeak-handheld, with Bothy's changes (see below) |
| `src/modem/`, `src/entropy/`, `src/boards/tdeckmax/`, `src/bringup/` | Telephony core, key entropy, T-Deck Max board code, bring-up envs |
| `scripts/fetch-references.sh` | Clones the upstream repos and datasheets analysed in `docs/` into `references/` (git-ignored) |

## Simulator

```bash
cmake -S sim -B sim/build && cmake --build sim/build -j
./sim/build/bothy_sim            # default PIN 1234
ctest --test-dir sim/build
```

## Origin and licence

Bothy started as a fork of [ratspeak-handheld](https://github.com/ratspeak/ratspeak-handheld) at commit `2e91b8ed`
and became a standalone repository (decision D23): it keeps only what it uses, `protocol/` (the C ABI crate around
the Rust Reticulum/LXMF core) and `src/core/` (ratspeak's C++ runtime), both under the **Reticulum License** in
`LICENSE` with ratspeak's `NOTICE` kept unchanged. The Rust core sources are fetched into `third_party/`
(`scripts/fetch-core-sources.sh`). ratspeak's LXST code (rsLXST) is not included (D3). See `THIRD_PARTY_NOTICES.md`.

Bothy is developed with an AI assistant; the human design decisions are recorded in `docs/16-decision-log.md`.
Bothy is for the owner's private use (D4).
