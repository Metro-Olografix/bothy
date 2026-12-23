#!/usr/bin/env bash
# Build images/bothy-sim-demo.gif: a scripted tour of the simulator (sim/), one frame per e-paper refresh,
# with a caption under each frame. Needs a built simulator (see sim/README.md) and ImageMagick 7 (`magick`).
#
#   tools/make-demo-gif.sh [output.gif]
#
# Timings in the tour are simulated milliseconds after the shell starts. The GIF keeps the order of the panel
# refreshes; each frame is shown for the real time until the next refresh, clamped to 0.6–2.4 s so waits do not drag.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
SIM="$ROOT/sim/build/bothy_sim"
OUT="${1:-$ROOT/images/bothy-sim-demo.gif}"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

[[ -x "$SIM" ]] || { echo "build the simulator first: cmake -S sim -B sim/build && cmake --build sim/build -j" >&2; exit 1; }
command -v magick >/dev/null || { echo "ImageMagick 7 (magick) not found" >&2; exit 1; }

# ---- the tour: "time|event" (simulator --event) ----
EVENTS=(
  "2500|touch=center"   # circle → app list
  "5000|key=m"          # Messages
  "7500|tap=120,112"    # "Base camp" (LXMF echo bot)
  "9500|type=Heading up to the ridge"
  "10500|key=enter"     # send over LoRa: sending → sent → delivered, then the echo comes back
  "20500|touch=center"  # app list
  "22500|key=t"         # Tools: Status
  "26500|tap=60,300"    # Range test
  "29500|tap=100,66"    # Ask: the nodes heard
  "32000|tap=100,66"    # the first of them
  "34500|tap=205,32"    # Start
  "41500|touch=left"    # heart = back: ends the test
  "43500|tap=180,300"   # Events
  "47000|touch=center"  # app list
  "49000|key=e"         # Mesh
  "52500|touch=center"  # app list
  "54000|touch=center"  # face
  "56500|lxmf"          # a new message only buzzes; the count appears at the bottom of the face
)

# ---- captions: "time|text", shown from that time on (same clock as EVENTS; negative = during boot) ----
CAPTIONS=(
  "-99999|Boot: one square per hardware stage"
  "0|Home: time and day; status on top, messages below"
  "2500|Circle key: the app list"
  "5000|Messages over LXMF"
  "7500|A conversation over the LoRa mesh"
  "10500|Sent over LoRa: sending, sent, delivered"
  "16500|The reply arrives over the mesh"
  "20500|Circle key: back to the app list"
  "22500|Tools: is it working, and through what"
  "26500|Range test: a question a minute over the air"
  "29500|Ask one of the nodes heard"
  "34500|Each answer: how strong, how many hops"
  "41500|Leaving the page ends the test"
  "43500|Events: what happened on the network"
  "47000|Circle key: the app list"
  "49000|Mesh: address, LoRa interface, nodes heard"
  "52500|Circle key: the app list"
  "54000|Circle again: the quiet home face"
  "55800|A new message only buzzes: the count shows below"
)

args=()
for e in "${EVENTS[@]}"; do args+=(--event "${e%%|*}:${e#*|}"); done
"$SIM" --headless --run-ms 66000 --snap-dir "$WORK" "${args[@]}" >"$WORK/log.txt" 2>&1

# Shell start = boot done; snapshot names carry absolute simulated ms.
start=$(sed -n 's/^\[boot\] \([0-9]*\) ms: boot done.*/\1/p' "$WORK/log.txt" | head -1)
[[ -n "$start" ]] || { echo "boot did not finish; see $WORK/log.txt" >&2; exit 1; }

# A frame is captured when its refresh ends, up to ~1.1 s after the input that caused it: look the caption up
# that much earlier so it describes the frame, not the next step.
CAPTION_LAG_MS=1000

caption_at() {  # $1 = shell-relative ms of the frame
  local t=$(( $1 - CAPTION_LAG_MS )) best="" c
  for c in "${CAPTIONS[@]}"; do
    (( ${c%%|*} <= t )) && best="${c#*|}"
  done
  printf '%s' "$best"
}

mapfile -t snaps < <(cd "$WORK" && ls -1 [0-9]*_*ms_*.bmp | sort)
frames=()
times=()
for f in "${snaps[@]}"; do
  ms=$(sed 's/^[0-9]*_0*\([0-9]*\)ms_.*/\1/' <<<"$f")
  ms=${ms:-0}
  rel=$(( ms - start ))
  out="$WORK/frame_${f%.bmp}.png"
  # Panel at 2x, dark bezel, caption strip.
  magick "$WORK/$f" -filter point -resize 200% -bordercolor '#262628' -border 20 \
    \( -size 520x64 xc:'#262628' -fill '#e8e5dc' -font Noto-Sans -pointsize 19 -gravity center \
       -annotate +0-6 "$(caption_at "$rel")" \) -append "$out"
  frames+=("$out")
  times+=("$ms")
done

# Frame delays (1/100 s): time to the next refresh, clamped.
gif_args=()
n=${#frames[@]}
for ((i = 0; i < n; i++)); do
  if ((i + 1 < n)); then d=$(( (times[i + 1] - times[i]) / 10 )); else d=300; fi
  ((d < 60)) && d=60
  ((d > 240)) && ((i + 1 < n)) && d=240
  gif_args+=(-delay "$d" "${frames[i]}")
done
magick "${gif_args[@]}" -loop 0 -colors 32 -layers OptimizeTransparency "$OUT"
echo "wrote $OUT ($n frames, $(du -h "$OUT" | cut -f1))"
