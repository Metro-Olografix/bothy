#!/usr/bin/env bash
# Bothy roadmap step A9 ("interop, host"): run every Python RNS/LXMF <-> Rust core interop check.
#
#   tools/interop/run.sh               # build, run, print the table; exit 1 on any FAIL or XPASS
#   tools/interop/run.sh --verbose     # also print details for passing rows and RNS debug logs
#   tools/interop/run.sh --upstream    # first re-run the checks that already ship with the core
#                                      # sources (see below), then the A9 table
#
# Offline except for the first run: creating the venv fetches the pinned rns/lxmf wheels from
# PyPI and cargo fetches crates from crates.io; if third_party/codec2 is missing, scripts/fetch-codec2.sh
# clones it from GitHub. No RNS interface is ever opened.
# Voice memo rows (AUD, D21) need Bothy's Codec2 library and upstream c2enc/c2dec: built here from
# tests/audio's CMake project into work/audio-build (no sanitizers; rust/build.rs links the libraries).
# Uses the system Rust (`cargo +system`, see CLAUDE.md); the core's rust-toolchain.toml pin
# (1.87.0) is not needed for a host build.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
repo="$(cd "$here/../.." && pwd)"
venv="$here/.venv"
py="$venv/bin/python"

upstream=0
args=()
for a in "$@"; do
    if [ "$a" = "--upstream" ]; then upstream=1; else args+=("$a"); fi
done

if [ ! -x "$py" ]; then
    python3 -m venv "$venv"
    "$venv/bin/pip" install --quiet --upgrade pip
fi
if ! "$py" -I -c 'import RNS, LXMF, sys; sys.exit(not (RNS.__version__ == "1.6.1" and LXMF.__version__ == "1.3.1"))' 2>/dev/null; then
    "$venv/bin/pip" install --quiet --require-virtualenv -r "$here/requirements.txt"
fi

if [ "$upstream" = 1 ]; then
    # Existing coverage in third_party/ (fetched sources, not modified; build output goes to work/):
    # rns-lite-core / lxmf-lite-core unit tests, Rust<->Rust compat tests against the trusted
    # rsReticulum / rsLXMF ports, and fixtures generated earlier by upstream Python RNS/LXMF.
    target="$here/work/target-upstream"
    for crate in rsReticulumLite rsLXMFLite; do
        echo "== cargo test: third_party/$crate"
        if ! out="$(CARGO_TARGET_DIR="$target" cargo +system test --locked --quiet \
                --manifest-path "$repo/third_party/$crate/Cargo.toml" 2>&1)"; then
            echo "$out" | tail -40
            echo "upstream tests failed in third_party/$crate" >&2
            exit 1
        fi
        echo "$out" | grep -E "^test result" | grep -v " 0 passed" || true
    done
    # rsReticulumLite's live Resource gate (vectors/run.sh) pins RNS 1.6.0 and cargo +1.89.0; run
    # the same emitter + unmodified verifier against the pinned 1.6.1 venv instead.
    echo "== Resource transfer gate (rsReticulumLite/vectors) against RNS 1.6.1"
    vec="$repo/third_party/rsReticulumLite/vectors"
    CARGO_TARGET_DIR="$target" cargo +system test --locked --quiet \
        --manifest-path "$repo/third_party/rsReticulumLite/Cargo.toml" -p rns-lite-core \
        --test resource_vectors emit_resource_transfer_for_python -- --exact --nocapture 2>/dev/null \
      | "$py" -I -B -c '
import sys, RNS
sys.path.insert(0, sys.argv[1])
import gen_resource_vectors as g; g.TARGET_RNS = RNS.__version__
import verify_rust_resource as v; v.TARGET_RNS = RNS.__version__
sys.exit(v.main())' "$vec"
    echo
fi

[ -f "$repo/third_party/codec2-generated/COMMIT" ] || "$repo/scripts/fetch-codec2.sh"
audio="$here/work/audio-build"
cmake -S "$repo/tests/audio" -B "$audio" -DCMAKE_BUILD_TYPE=Release -DCMAKE_POSITION_INDEPENDENT_CODE=ON >/dev/null
cmake --build "$audio" -j --target bothy_codec2_plain bothy_speech_signal c2enc c2dec >/dev/null
BOTHY_AUDIO_LIB_DIR="$audio" cargo +system build --release --locked --quiet --manifest-path "$here/rust/Cargo.toml"

# -I: isolated mode, so nothing from the working directory shadows RNS/LXMF modules.
exec "$py" -I -B "$here/interop.py" --rust-bin "$here/rust/target/release/bothy-interop" \
    --c2enc "$audio/upstream/c2enc" --c2dec "$audio/upstream/c2dec" ${args[@]+"${args[@]}"}
