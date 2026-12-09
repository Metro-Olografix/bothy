# tools

## img2lvgl.py — images → 1-bit LVGL C arrays

```bash
python3 -m venv .venv && .venv/bin/pip install pillow numpy

# Boot screen assets (src/ui/assets/). Re-run after editing images/.
.venv/bin/python tools/img2lvgl.py images/logo.jpg --width 192 --threshold 190 --margin 4 \
    --name img_bothy_house --out src/ui/assets/img_bothy_house.c
.venv/bin/python tools/img2lvgl.py images/logo-lettering.jpg --region 1500,0,3584,1184 --width 168 --threshold 160 \
    --name img_bothy_wordmark --out src/ui/assets/img_bothy_wordmark.c
```

`--threshold` trades detail for noise: higher keeps more of the pen strokes (the house's stones need ~190),
lower gives cleaner but emptier art. Use `--preview out.png` to check before rebuilding the simulator.
Use the JPG sources: the PNGs carry an alpha channel whose transparent pixels do not convert cleanly.

## make-demo-gif.sh

Regenerates `images/bothy-sim-demo.gif`, a captioned tour of the simulator: boot, the home face, unlock, the app
list, an LXMF conversation over LoRa (sending → sent → delivered, then a reply), the Mesh app, an incoming call, an
SMS that only buzzes, a sync that asks before turning mobile data on, and locking. Needs the simulator built
(`sim/README.md`) and ImageMagick 7.

```bash
tools/make-demo-gif.sh                 # writes images/bothy-sim-demo.gif
tools/make-demo-gif.sh /tmp/demo.gif   # or anywhere else
```

The tour and the captions are two lists at the top of the script, on the same clock (simulated ms after the shell
starts). One frame is captured per e-paper refresh, so the GIF also shows how often the panel would refresh. Re-run
it after UI changes and check that taps (e.g. `tap=120,112` on "Base camp") still land on the right row.

## make-screenshots.sh

Regenerates the README screenshots in `images/screens/`: eight screens from two scripted simulator tours (the home
face, apps, Messages, an LXMF conversation over LoRa, Mesh, Settings, a Rooms chat, a public warning), each a real
panel refresh at 2× with no smoothing, plus `gallery.png` with captions. Needs the simulator built and ImageMagick 7.

```bash
tools/make-screenshots.sh                    # writes images/screens/
BOTHY_KEEP=/tmp/shots tools/make-screenshots.sh   # keep every panel refresh, to pick new times
```

## make-brand-assets.sh

Regenerates `images/brand/` (wordmark, README banner, social preview, the mark as PNG) from `images/logo-lettering.jpg`
and `images/brand/bothy-mark.svg`. Palette and rules: `docs/17-visual-identity.md`. Needs ImageMagick 7 with SVG
support and Noto Sans.

```bash
tools/make-brand-assets.sh
```
