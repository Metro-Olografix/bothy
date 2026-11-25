# 11 — Naming record

Final name: **Bothy** (2026-11-25). Meaning: Scottish open mountain shelter — no power, free, open to anyone.

GitHub collision checks run on 2026-11-25 (`gh api search/repositories`):

| Candidate | Result | Verdict |
|---|---|---|
| **Bothy** | 127 repos with the name, none related to mesh/LoRa/Reticulum | **Chosen** |
| Skein | 716 repos; one mesh overlay (TheSolar1/skein, 0★) | Runner-up |
| Murmur | 3196 repos; MeshMurmur (4★); also Mumble's server name | Rejected (confusion) |
| Cairn | CAIRN MeshCore companion firmware (cvhviz/CAIRN, 142★) + CairnMesh | Rejected |
| Starling | Starling — Reticulum chat client (Sidpatchy) | Rejected |
| Lantern | Well-known censorship-circumvention app | Rejected |
| Wren | winter-wren (microReticulum ESP32 project) | Rejected |
| WeaveOS | ~10 tiny repos; `weave-os` org taken by an AI project (router ~5.6k★); Google Weave (2015 IoT protocol with Brillo) | Rejected |
| InkOS | AI agent (~11.4k★) + e-ink Android launcher (555★) | Rejected |
| RelayOS | several small repos, one store-carry-forward SDK | Rejected |
| DriftOS | small repos + DriftOS org | Rejected |
| Earlier Italian ideas | Trabocco, Dorado, Maglia, Nassa, RetOS, MeshOS, NodOS, LoraOS | Owner wanted an English, nicer name |

Do not reuse the names of other projects' persisted storage (e.g. ratspeak's `ratdeck_*` NVS namespaces and `/ratdeck`
SD paths) — Bothy gets its own (`bothy_*`, `/bothy`).
