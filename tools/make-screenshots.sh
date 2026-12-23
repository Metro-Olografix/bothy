#!/usr/bin/env bash
# Build the README screenshots in images/screens/ from the desktop simulator (sim/), one PNG per screen, plus a
# captioned gallery. Every screen is a real panel refresh of the shared UI code (src/ui/), at 2x with no smoothing so
# the 1-bit pixels stay sharp. Needs a built simulator (see sim/README.md) and ImageMagick 7 (`magick`).
#
#   tools/make-screenshots.sh [out_dir]     (default: images/screens)
#
# A tour is a list of simulator events (times in ms after the shell starts); a shot is "tour|time|name|caption": the
# last panel refresh at or before that simulated time (ms since the simulator started, boot included, as in the
# snapshot file names) becomes <name>.png. The data on screen is the fake backend's seed
# (sim/FakeBackend.cpp): no real identity, number or message.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SIM="$ROOT/sim/build/bothy_sim"
OUT="${1:-$ROOT/images/screens}"
WORK="${BOTHY_KEEP:-$(mktemp -d)}"
[[ -n "${BOTHY_KEEP:-}" ]] || trap 'rm -rf "$WORK"' EXIT

[[ -x "$SIM" ]] || { echo "build the simulator first: cmake -S sim -B sim/build && cmake --build sim/build -j" >&2; exit 1; }
command -v magick >/dev/null || { echo "ImageMagick 7 (magick) not found" >&2; exit 1; }
FONT="${BOTHY_FONT:-$(fc-match -f '%{file}' 'Noto Sans:style=Bold' 2>/dev/null || true)}"

INK='#1C1C1E'
PAPER='#E8E5DC'

run_tour() {  # run_tour <dir> <run_ms> <event>...
    local dir="$1" ms="$2"; shift 2
    mkdir -p "$dir"
    local args=()
    for e in "$@"; do args+=(--event "$e"); done
    "$SIM" --headless --no-lock --run-ms "$ms" --snap-dir "$dir" "${args[@]}" >/dev/null
}

pick() {  # pick <dir> <time_ms>: the last snapshot taken at or before time_ms
    local dir="$1" t="$2" best=""
    for f in "$dir"/*.bmp; do
        local ms; ms="$(basename "$f" | sed -E 's/^[0-9]+_0*([0-9]+)ms_.*/\1/')"
        (( ms <= t )) && best="$f"
    done
    [[ -n "$best" ]] || { echo "no snapshot before $t ms in $dir" >&2; exit 1; }
    echo "$best"
}

# ---- tour 1: home, apps, an LXMF conversation, mesh, settings, a public warning ----
run_tour "$WORK/t1" 50000 \
    "1500:touch=center" "4000:key=m" "7000:tap=120,112" "9000:type=Heading up to the ridge" "10000:key=enter" \
    "20000:touch=center" "22000:key=e" "26000:touch=center" "28000:key=s" "32000:touch=center" \
    "34000:touch=center" "43000:alert"

# ---- tour 2: Rooms (Reticulum Relay Chat): connect to the scripted hub, open #hut ----
run_tour "$WORK/t2" 30000 \
    "1500:touch=center" "3000:tap=60,72" "5000:rrc_connect" "13000:tap=60,128" "14000:key=enter" "17000:rrc"

# ---- tour 3: Tools (D45): Status, then three minutes of a range test ----
run_tour "$WORK/t3" 215000 \
    "1500:touch=center" "3500:key=t" "8000:tap=60,300" "11000:tap=100,66" "14000:tap=100,66" "17000:tap=205,32"

SHOTS=(
    "t1|7000|home|The home face"
    "t1|9000|apps|Apps"
    "t1|11000|messages|Messages over LXMF"
    "t1|24000|conversation|Sent over LoRa, delivered, answered"
    "t1|29000|mesh|Mesh: identity, interfaces, nodes"
    "t3|12500|tools|Tools: is it working?"
    "t3|214900|range|Range test over LoRa"
    "t1|35000|settings|Settings by Reticulum interface"
    "t2|29900|rooms|Rooms: Reticulum Relay Chat"
    "t1|49990|warning|A public warning (IT-alert)"
)

mkdir -p "$OUT"
tiles=()
for s in "${SHOTS[@]}"; do
    IFS='|' read -r tour t name caption <<<"$s"
    src="$(pick "$WORK/$tour" "$t")"
    # 2x nearest-neighbour, framed like the panel in its bezel.
    magick "$src" -filter point -resize 200% -bordercolor "$INK" -border 12 "$OUT/$name.png"
    if [[ -n "$FONT" ]]; then
        magick "$OUT/$name.png" -background "$PAPER" -fill "$INK" -font "$FONT" -pointsize 26 \
            -gravity north -splice 0x0 -gravity south -splice 0x56 \
            -annotate +0+16 "$caption" "$WORK/tile-$name.png"
    else
        cp "$OUT/$name.png" "$WORK/tile-$name.png"
    fi
    tiles+=("$WORK/tile-$name.png")
done

magick montage "${tiles[@]}" -tile 5x -geometry +28+24 -background "$PAPER" "$WORK/gallery.png"
magick "$WORK/gallery.png" -bordercolor "$PAPER" -border 24 -strip "$OUT/gallery.png"
echo "screenshots in $OUT"
