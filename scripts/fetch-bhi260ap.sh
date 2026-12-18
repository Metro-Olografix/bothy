#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
dest=src/boards/tdeckpro/hal/bosch/BHI260AP.fw.h
tmp="$(mktemp)"
trap 'rm -f "$tmp"' EXIT
curl -fL --retry 2 'https://raw.githubusercontent.com/boschsensortec/BHI2xy_SensorAPI/177681d120ac42760c9f19505697ccd5c7103e87/firmware/bhi260ap/BHI260AP.fw.h' -o "$tmp"
printf '%s  %s\n' d72c44cef2fade4050a5b12a8649f6e38ab9008253ed5ad90f25066b099cee29 "$tmp" | sha256sum -c -
install -m 644 "$tmp" "$dest"

python3 scripts/pack-bhi260ap.py
