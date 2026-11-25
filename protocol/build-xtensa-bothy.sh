#!/usr/bin/env bash
# Build Bothy's Rust protocol core for the ESP32-S3 (roadmap step A3, owner decision D3).
#
# Output: prebuilt/bothy-xtensa-esp32s3/small/libratspeak_protocol.a + PROVENANCE.txt next to it.
# Only the SMALL profile (node state in PSRAM) is built: it is the one the T-Deck Max uses (docs/05).
# rsLXST is not a dependency (Cargo.toml), so the archive holds no LXST/Codec2 code; the script checks it.
#
# Derived from ratspeak's build-xtensa.sh: same compiler, profile, -Zbuild-std and path remapping, so the
# bytes do not depend on where the checkout lives. Ratspeak's release-identity checks are not used because
# they require rsLXST and the sibling-directory layout.
#
# Needs: the esp Rust toolchain from espup (`espup install --targets esp32s3 --toolchain-version 1.95.0.0`),
# and the sources from scripts/fetch-core-sources.sh. The build runs offline; once per toolchain, cache the
# standard library's own dependencies for -Zbuild-std:
#   cargo +esp fetch --manifest-path "$(rustc +esp --print sysroot)/lib/rustlib/src/rust/library/Cargo.toml"
# Usage: protocol/build-xtensa-bothy.sh
set -euo pipefail
cd "$(dirname "$0")"
repo="$(cd .. && pwd -P)"
export PATH="$HOME/.cargo/bin:$PATH"

# Toolchain pinned by ratspeak-handheld 2e91b8ed (its tools/release_identity.json "archive_toolchain").
expected_toolchain="rustc 1.95.0-nightly (95e5bda86 2026-04-15) (1.95.0.0)"
ver="$(rustc +esp --version)"
test "$ver" = "$expected_toolchain" || { echo "ERROR: esp toolchain is '$ver', expected '$expected_toolchain'" >&2; exit 1; }

# Sources: the commits scripts/fetch-core-sources.sh checks out. Refuse dirty or moved checkouts.
declare -A pins=(
    [rsReticulumLite]=cc28bcf0a51d1eb17bad1932afdba58d70db4542
    [rsLXMFLite]=c1a352b2316b476e21406e64b7564c3d0f0e303e
    [rsReticulum]=184bbfe59f1e089af802df2de706688b82dd49d2
    [rsLXMF]=2520ee1594034ee522f06301670fbe8e5064f28d
)
for name in rsReticulumLite rsLXMFLite rsReticulum rsLXMF; do
    dir="$repo/third_party/$name"
    test -d "$dir/.git" || { echo "ERROR: $dir missing; run scripts/fetch-core-sources.sh" >&2; exit 1; }
    test "$(git -C "$dir" rev-parse HEAD)" = "${pins[$name]}" || { echo "ERROR: $name is not at ${pins[$name]}" >&2; exit 1; }
    git -C "$dir" diff --quiet HEAD && test -z "$(git -C "$dir" status --porcelain)" \
        || { echo "ERROR: $name has local changes" >&2; exit 1; }
done
test ! -e "$repo/third_party/rsLXST" || { echo "ERROR: third_party/rsLXST must not exist (D3)" >&2; exit 1; }

# Build through one fixed stage path and remap it, the registry and the sysroot (ratspeak's method).
stage=/tmp/bothy-protocol-xtensa
mkdir "$stage" || { echo "ERROR: $stage exists (concurrent or interrupted build)" >&2; exit 1; }
trap 'rm -f -- "$stage/bothy"; rmdir -- "$stage"' EXIT
ln -s "$repo" "$stage/bothy"
remaps=(
    "--remap-path-prefix=$stage=/bothy"
    "--remap-path-prefix=${CARGO_HOME:-$HOME/.cargo}/registry/src=/cargo/registry/src"
    "--remap-path-prefix=$(rustc +esp --print sysroot)/lib/rustlib/src/rust=/rustc/$(rustc +esp -vV | sed -n 's/^commit-hash: //p')"
)
export CARGO_ENCODED_RUSTFLAGS="$(IFS=$'\x1f'; echo "${remaps[*]}")"

cargo +esp build -p ratspeak-handheld-protocol \
    --manifest-path "$stage/bothy/protocol/Cargo.toml" \
    --profile xtensa \
    --target xtensa-esp32s3-none-elf \
    --no-default-features \
    --features profile-small \
    -Zbuild-std=core,alloc \
    --locked --offline

out=prebuilt/bothy-xtensa-esp32s3/small
mkdir -p "$out"
cp target/xtensa-esp32s3-none-elf/xtensa/libratspeak_protocol.a "$out/"

# D3 check: no LXST or Codec2 code in the archive.
lxst_hits="$(strings "$out/libratspeak_protocol.a" | grep -ci -E 'lxst_embedded|lxst_codec2|codec2' || true)"
test "$lxst_hits" = "0" || { echo "ERROR: $lxst_hits LXST/Codec2 strings in the archive" >&2; exit 1; }

{
    echo "built: $(date -u +%Y-%m-%dT%H:%M:%SZ)"
    echo "built-by: protocol/build-xtensa-bothy.sh"
    echo "toolchain: $ver"
    echo "bothy-commit: $(git -C "$repo" rev-parse HEAD)$(git -C "$repo" diff --quiet HEAD -- protocol ':!protocol/prebuilt' || echo ' +dirty')"
    echo "profile: small (features: profile-small; lxst off)"
    for name in rsReticulumLite rsLXMFLite rsReticulum rsLXMF; do
        echo "$name: ${pins[$name]}"
    done
    echo "lxst-strings: $lxst_hits"
    echo "small.sha256: $(sha256sum "$out/libratspeak_protocol.a" | cut -d' ' -f1)"
} > "$out/../PROVENANCE.txt"
cat "$out/../PROVENANCE.txt"
