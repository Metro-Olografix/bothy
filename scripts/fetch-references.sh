#!/usr/bin/env bash
# Clone every upstream repo analysed during Bothy research, pinned to the exact commits used (2026-11-25).
# Usage: scripts/fetch-references.sh [target_dir]   (default: ./references, which should be git-ignored)
set -euo pipefail
DEST="${1:-references}"
mkdir -p "$DEST"

fetch() {  # name url commit
  local name="$1" url="$2" commit="$3"
  if [ -d "$DEST/$name/.git" ]; then
    echo "== $name already present, checking out $commit"
  else
    echo "== cloning $name"
    git clone -q --filter=blob:none "$url" "$DEST/$name"
  fi
  git -C "$DEST/$name" fetch --quiet origin "$commit" 2>/dev/null || true
  git -C "$DEST/$name" checkout --quiet "$commit" \
    || echo "!! could not check out $commit for $name (history rewritten?) — staying on default branch"
}

fetch T-Deck-MAX        https://github.com/Xinyuan-LilyGO/T-Deck-MAX.git      64a94511ce8180d8b9fe9a755d48f5b24d874fa9
fetch ratspeak-handheld https://github.com/ratspeak/ratspeak-handheld.git     2e91b8edf0698207e825b3d1d017ec196f2cf5a4
fetch microReticulum    https://github.com/attermann/microReticulum.git       5dd9af9c0559271c0efba97ed24cf4d8600c90a6
fetch ratdeck           https://github.com/ratspeak/ratdeck.git               405814e9766819e200e502d3d3b659bbb201333c
fetch Meck              https://github.com/pelgraine/Meck.git                 9606b4202786490e872ab9f469c33cfb631450b3
# esp_modem (CMUX, PPP) and its A76xx notes, for the D24 LTE data link (Apache-2.0)
fetch esp-protocols     https://github.com/espressif/esp-protocols.git        c789aebbb27a29bcf98fdce277100220221755c2

# Optional, unpinned (useful context):
# git clone https://github.com/Xinyuan-LilyGO/T-Deck-Pro.git      "$DEST/T-Deck-Pro"
# git clone https://github.com/Xinyuan-LilyGO/LilyGo-Modem-Series.git "$DEST/LilyGo-Modem-Series"
# git clone https://github.com/markqvist/Reticulum.git            "$DEST/Reticulum"
# git clone https://github.com/markqvist/LXMF.git                 "$DEST/LXMF"
# git clone https://github.com/markqvist/RNode_Firmware.git       "$DEST/RNode_Firmware"

# Optional: text extracts of the PDFs for grep (needs poppler-utils)
if command -v pdftotext >/dev/null 2>&1; then
  mkdir -p "$DEST/_txt"
  find "$DEST/T-Deck-MAX/hardware" -iname '*.pdf' -print0 | while IFS= read -r -d '' f; do
    pdftotext -layout "$f" "$DEST/_txt/$(basename "${f%.*}").txt" 2>/dev/null || true
  done
  echo "== PDF text extracts in $DEST/_txt"
fi
echo "done."
