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
  "2500|key=1"          # any key on the locked face opens the PIN pad; a digit is the first PIN digit
  "3200|type=234"
  "3600|key=enter"      # unlock → app list
  "6000|key=m"          # Messages
  "8500|tap=120,112"    # "Base camp" (LXMF echo bot)
  "10500|type=Heading up to the ridge"
  "11500|key=enter"     # send over LoRa: sending → sent → delivered, then the echo comes back
  "21500|touch=center"  # circle → app list
  "23000|key=r"         # Mesh
  "26500|touch=center"  # app list
  "27500|touch=center"  # face
  "29500|call"          # incoming call over the face
  "32000|key=enter"     # answer
  "36500|hangup"
  "39000|sms"           # an SMS only buzzes; the count appears at the bottom of the face
  "42000|touch=center"  # app list
  "43500|key=y"         # sync: data is off, so Bothy asks first
  "45500|key=tab"
  "46000|key=enter"     # turn on data on demand → data.. → data → off again
  "53500|key=l"         # lock: full refresh, back to the quiet face
)

# ---- captions: "time|text", shown from that time on (same clock as EVENTS; negative = during boot) ----
CAPTIONS=(
  "-99999|Boot: one square per hardware stage"
  "0|Home: time and day; status on top, messages below"
  "2500|Press any key: the PIN pad appears"
  "3600|Unlocked: straight to the app list"
  "6000|Messages: LXMF, SMS and bridged chats in one list"
  "8500|A conversation over the LoRa mesh"
  "11500|Sent over LoRa: sending, sent, delivered"
  "17000|The reply arrives over the mesh"
  "21500|Circle key: back to the app list"
  "23000|Mesh: identity, LoRa interface, nodes heard"
  "26500|Circle key: the app list"
  "27500|Circle again: the quiet home face"
  "29500|Incoming call: speakerphone, answer or decline"
  "32000|On the call: minutes only, so the panel stays still"
  "36500|Call ended"
  "38500|A new SMS only buzzes: the count shows below"
  "42000|App list with unread and missed counts"
  "43200|Sync asks before turning mobile data on"
  "46000|Data goes up for the sync, then off again"
  "53500|Locked: full refresh, no ghost of the last screen"
)

args=()
for e in "${EVENTS[@]}"; do args+=(--event "${e%%|*}:${e#*|}"); done
"$SIM" --headless --run-ms 64000 --snap-dir "$WORK" "${args[@]}" >"$WORK/log.txt" 2>&1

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
