# 08 — Case, SIM/microSD tray, custom enclosure

## Case files available

LilyGO repo `case/` (STL only, **no STEP**), all in one assembly coordinate frame (mm):

| File | Part | Bounding box (x, y, z) | Faces |
|---|---|---|---|
| `surface-covre.stl` (sic) | front cover | x −59.93…60.22, y −7.0…0.6, z −32.93…32.93 | 9 160 |
| `middle-bezel.stl` | middle frame | x −57.48…58.25, y −11.1…−4.6, z −31.31…31.31 | 44 658 |
| `rear-cover.stl` | rear cover (Pro) | x −59.92…60.22, y −12.4…−2.6, z −32.93…32.93 | 25 350 |
| `rear-cover-max.stl` | rear cover (Max) | same bbox | 25 564 |
| `key.stl` | side key strip | x 7.7…27.7, y −9.71…−3.5, z 26.89…33.6 | 988 |

Axes: **X = long axis (120.15 mm)**, **Z = short axis (65.85 mm)**, **Y = thickness** (front/screen at +Y, back at −Y;
assembled stack ≈ 13 mm, y −12.4…0.6). All meshes watertight.

Pro vs Max rear cover: geometrically almost identical (volumes 9359.7 vs 9346.4 mm³); the only difference is a small
area on the **+X short side** at z ≈ −7.9…−3, y ≈ −6.8…−5.2.

## Openings found by ray-casting the assembled case (`scripts/case/sides.py`)

| Side | Position (along X or Z) | Size | Interpretation |
|---|---|---|---|
| −Z long side | x 36…45, y −8…−5 | ~9 × 3.3 mm | **USB-C** |
| −Z long side | x 10…28, y −7.5…−5 | **~17 × 2.5 mm** | **SIM + microSD tray slot** (see below) |
| +Z long side | x 8…28 | key strip (`key.stl`) | side buttons |
| +Z long side | x 33…40 | ~7 × 2.5 mm | another button/switch (likely the power button added on Max; 2026-12-08: the two side buttons the owner found are RST and BOOT, see `04`) |
| +Z long side | x ≈ −45 | two tiny holes | LEDs or mic (unverified) |
| −X short side | z ≈ −18 | round Ø ≈ 6 mm | likely 3.5 mm headphone jack (U23 on schematic) |
| −X short side | z −8…+7 | 6 small holes in a row | likely speaker grille |
| +X short side | z −13, −11 near front | 2 small holes | likely microphone ports |
| +X short side | z ≈ −7…−3 | recess (backed by inner part) | likely SMA antenna area (differs between Pro and Max rear covers) |

Orientation inference: LilyGO's photo with the external antenna shows the SMA at the top centre → **+X = top**.
With the screen facing you and +X up, **+Z is the right edge and −Z is the left edge**. So: left edge = USB-C (upper)
and the card tray just below it; right edge = buttons. **This orientation is inferred, not documented — confirm on the unit.**
The orientation-independent fact: the tray slot is on the same long side as USB-C, next to it towards the middle.

## SIM / microSD socket (inferred)

- Schematic p.6: one combo part **WL-SIM3IN2-238** (U24) carries **both** SIM1 (VCC/RST/CLK/DATA/VPP/DET) and microSD
  (DAT0–3/CMD/CLK/VDD/VSS) contacts.
- "3-in-2" connectors are push/pin-eject **tray** connectors that take **2 nano-SIM or 1 nano-SIM + 1 microSD**
  (example of the class: JAE ST19, 1.3 × **17.49** × 28.15 mm). The ~17 mm slot in the case matches this class.
- No LilyGO document, wiki or product page states SIM location/size (checked T-Deck Pro and Max wiki pages).
  A manuals.plus user manual for the Pro only says "SIM-Card & TF-Card Slots".
- Conclusions to verify on reception: **nano-SIM**, shares the **tray with the microSD**, likely **eject pin**.
  Consequence: removing the SIM removes the SD card → unmount/stop SD writes first (Bothy stores messages on SD).
- SIM detect (USIM_DET) is wired → hot-swap detection possible.

## Screw / fixing points (from cross-sections)

Six fixing points at roughly (x, z): (47.6, −28.1), (−50.6, −28.2), (−50.7, 27.9), (0.3, 28.3), (47.3, 28.3), (−1.2, −28.2),
plus (−56.6, −13.7) in the bezel. Hole diameters: ~1.6–1.7 mm in the middle bezel, ~1.1–1.2 mm pilots and ~3.0–4.1 mm
counterbores in the front cover; rear cover has holes at (47.7, 1.2) and (39.7, 12.4) Ø ~2.0 mm. Screw type not
documented — measure the screws.

## Designing a custom case

- Easiest: redesign the **rear cover**; reuse front cover and bezel interfaces (snap/screw features) exactly.
- STL-only: convert mesh → solid (FreeCAD Mesh→Part / Fusion "Mesh to BRep") or model from scratch using the STLs as
  reference bodies.
- Keep openings: USB-C + tray (one long side), buttons (other long side), antenna/SMA end, jack + speaker end, mic holes.
- **Material: no metal-filled or carbon-fibre filaments** — internal LoRa antenna (default), GNSS and LTE antennas.
  Plain PETG/ASA are fine (heat in pockets/cars → avoid PLA).
- External LoRa antenna: SMA; select with XL9555 P04 LOW.

## Tools in this kit

`scripts/case/render.py` (8 views), `scripts/case/sections.py` (cross-sections at 4 heights),
`scripts/case/sides.py` (ray-cast opening maps of the 4 sides). Requires `pip install trimesh numpy matplotlib rtree embreex`.
