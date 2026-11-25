#!/usr/bin/env bash
# Fetch the Rust protocol core sources that protocol/Cargo.toml builds against, into third_party/ (git-ignored),
# at the commits ratspeak-handheld 2e91b8ed pinned (its tools/release_identity.json, see references/ratspeak-handheld).
# rsLXST is deliberately NOT fetched: its licence forbids derivatives (NOTICE, owner decision D3).
# Usage: scripts/fetch-core-sources.sh
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p third_party

fetch() {  # name commit
  local name="$1" commit="$2" dir="third_party/$1"
  [ -d "$dir/.git" ] || git clone -q "https://github.com/ratspeak/$name.git" "$dir"
  git -C "$dir" fetch -q origin "$commit" 2>/dev/null || true
  git -C "$dir" checkout -q "$commit"
  test "$(git -C "$dir" rev-parse HEAD)" = "$commit" || { echo "!! $name is not at $commit" >&2; exit 1; }
  echo "== $name $commit"
}

# Firmware sources (linked into the device).
fetch rsReticulumLite cc28bcf0a51d1eb17bad1932afdba58d70db4542
fetch rsLXMFLite      c1a352b2316b476e21406e64b7564c3d0f0e303e
# Trusted-validation sources (path dependencies of the two above; not linked into the firmware library).
fetch rsReticulum     184bbfe59f1e089af802df2de706688b82dd49d2
fetch rsLXMF          2520ee1594034ee522f06301670fbe8e5064f28d
