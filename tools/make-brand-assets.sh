#!/usr/bin/env bash
# Build the brand assets in images/brand/ from the two masters (see docs/brand.md):
#   images/logo-lettering.jpg   the ink drawing of the bothy with the "bothyOS" wordmark
#   images/brand/bothy-mark.svg the mark reduced to flat shapes for small sizes
# Outputs: wordmark.png (ink on paper), banner.png (README header), social-preview.png (1280x640, the size GitHub asks
# for), bothy-mark-512.png and bothy-mark-32.png. Needs ImageMagick 7 (`magick`, with SVG support) and, for the
# tagline, Noto Sans (BOTHY_FONT=/path/to/font.ttf to use another file).
#
#   tools/make-brand-assets.sh
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SRC="$ROOT/images/logo-lettering.jpg"
MARK="$ROOT/images/brand/bothy-mark.svg"
OUT="$ROOT/images/brand"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

command -v magick >/dev/null || { echo "ImageMagick 7 (magick) not found" >&2; exit 1; }
FONT="${BOTHY_FONT:-$(fc-match -f '%{file}' 'Noto Sans:style=Bold' 2>/dev/null || true)}"
FONT_REG="${BOTHY_FONT_REGULAR:-$(fc-match -f '%{file}' 'Noto Sans:style=Regular' 2>/dev/null || true)}"

# The palette is the e-paper panel's, as the simulator draws it (sim/EpdPanelSim.cpp).
INK='#1C1C1E'
PAPER='#E8E5DC'
STONE='#8A867C'

TAGLINE='Reticulum on the T-Deck Pro'
SUBLINE='LoRa mesh · LTE data link · e-paper · LXMF messages and voice notes'
CREDIT='Born in Abruzzo Off-Grid · Metro Olografix'

# Wordmark: grey levels mapped onto ink and paper, trimmed, a little margin.
magick "$SRC" -colorspace Gray -level 8%,92% +level-colors "$INK,$PAPER" \
    -fuzz 4% -trim +repage -bordercolor "$PAPER" -border 40 -resize 1600x -strip "$OUT/wordmark.png"

# README banner: the wordmark, the tagline under it.
magick "$OUT/wordmark.png" -resize 1100x "$WORK/wm.png"
if [[ -n "$FONT" ]]; then
    magick -size 1600x560 "xc:$PAPER" \
        "$WORK/wm.png" -gravity north -geometry +0+40 -composite \
        -font "$FONT" -pointsize 40 -fill "$INK" -gravity south -annotate +0+96 "$TAGLINE" \
        -font "${FONT_REG:-$FONT}" -pointsize 24 -fill "$STONE" -gravity south -annotate +0+52 "$SUBLINE" \
        -strip "$OUT/banner.png"
else
    magick -size 1600x560 "xc:$PAPER" "$WORK/wm.png" -gravity center -composite -strip "$OUT/banner.png"
fi

# Social preview (1280x640): same layout, ink rule along the bottom like the panel's status line.
magick "$OUT/wordmark.png" -resize 980x "$WORK/wm2.png"
magick -size 1280x640 "xc:$PAPER" \
    "$WORK/wm2.png" -gravity north -geometry +0+70 -composite \
    ${FONT:+-font "$FONT"} -pointsize 38 -fill "$INK" -gravity south -annotate +0+138 "$TAGLINE" \
    ${FONT_REG:+-font "$FONT_REG"} -pointsize 24 -fill "$STONE" -gravity south -annotate +0+92 "$CREDIT" \
    -fill "$INK" -draw "rectangle 0,600 1280,640" -strip "$OUT/social-preview.png"

# The mark at app-icon and favicon sizes.
magick -background none -density 1200 "$MARK" -resize 512x512 -strip "$OUT/bothy-mark-512.png"
magick -background none -density 300 "$MARK" -resize 32x32 -strip "$OUT/bothy-mark-32.png"

echo "brand assets in $OUT"
