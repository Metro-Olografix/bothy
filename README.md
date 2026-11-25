# Bothy

Firmware for the **LilyGO T-Deck Max (H807)**: a Reticulum/LXMF node over LoRa that also works as a phone (SMS and
voice calls through the SIMCom A7682E modem). The name comes from the Scottish *bothy*, an always-open mountain
shelter with no electricity, free for anyone passing by.

Status: **Phase A** of `docs/10-roadmap.md` (work without hardware). Nothing in this tree runs on a T-Deck Max yet.

## Where things are

| Path | What |
|---|---|
| `CLAUDE.md` | Working rules for the repo (hardware facts, ground rules, build commands) |
| `docs/` | Research, decisions and plan. Start with `docs/00-project-brief.md`; decisions in `docs/16-decision-log.md`; plan in `docs/10-roadmap.md` |
| `src/ui/`, `src/epd/` | Bothy UI and e-paper refresh policy (LVGL/standard C++ only, shared by firmware and simulator) |
| `sim/` | Desktop simulator (SDL2 + LVGL 8.3.11). See `sim/README.md` |
| `src/core/`, `src/boards/`, `protocol/`, `launcher/`, `vendor/`, `tools/*.py` | Inherited from ratspeak-handheld (see below) |
| `scripts/fetch-references.sh` | Clones the upstream repos and datasheets analysed in `docs/` into `references/` (git-ignored) |

## Simulator

```bash
cmake -S sim -B sim/build && cmake --build sim/build -j
./sim/build/bothy_sim            # default PIN 1234
ctest --test-dir sim/build
```

## Origin and licence

Bothy is a fork of [ratspeak-handheld](https://github.com/ratspeak/ratspeak-handheld) at commit `2e91b8ed`
(2026-11-21); the upstream history is kept and the remote is called `upstream`. Ratspeak's original README is in
`README.ratspeak.md`.

The forked code is under the **Reticulum License** in `LICENSE` (MIT terms plus two conditions: no use in systems
designed to harm humans, no use in AI/ML training datasets). Keep `LICENSE`, `NOTICE` and
`THIRD_PARTY_NOTICES.md` in every copy. `NOTICE` explains that rsLXST (voice memos) is non-commercial with no
derivatives: Bothy rebuilds the Rust protocol core without it and does not use the prebuilt
`libratspeak_protocol.a` (decision D3 in `docs/16-decision-log.md`).

Bothy is developed with an AI assistant; the human design decisions are recorded in `docs/16-decision-log.md`.
Bothy is for the owner's private use (D4).

Third-party datasheets, SIMCom manuals and LilyGO product photos are not committed; fetch them with
`scripts/fetch-references.sh`.
