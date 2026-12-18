#!/usr/bin/env bash
# Run every check that needs no hardware: host tests, interop, simulator, and the firmware and bring-up builds.
# Usage: scripts/check-all.sh [--quick]   (--quick skips the bring-up envs and the interop harness)
# Exits non-zero on the first failure and prints a summary line per step.
set -euo pipefail
cd "$(dirname "$0")/.."
export PATH="$HOME/.cargo/bin:$PATH"
quick=0; [ "${1:-}" = "--quick" ] && quick=1
results=()
step() {  # name command...
    local name="$1"; shift
    printf '== %s\n' "$name"
    if "$@" > ".pio/check-$name.log" 2>&1; then results+=("PASS  $name"); else
        results+=("FAIL  $name (log: .pio/check-$name.log)"); printf '%s\n' "${results[@]}"; exit 1; fi
}
mkdir -p .pio
step localization-check python3 scripts/check-localizations.py
step core-tests      bash -c 'cd protocol && cargo +system test --offline'
step audio-tests     bash -c 'scripts/fetch-codec2.sh >/dev/null && cmake -S tests/audio -B tests/audio/build >/dev/null && cmake --build tests/audio/build -j && ctest --test-dir tests/audio/build --output-on-failure'
step entropy-tests   bash -c 'cmake -S tests/entropy -B tests/entropy/build >/dev/null && cmake --build tests/entropy/build -j && ctest --test-dir tests/entropy/build --output-on-failure'
if [ -f tests/host/CMakeLists.txt ]; then
step modem-tests     bash -c 'cmake -S tests/host -B tests/host/build >/dev/null && cmake --build tests/host/build -j && ctest --test-dir tests/host/build --output-on-failure'
fi
step simulator       bash -c 'cmake -S sim -B sim/build >/dev/null && cmake --build sim/build -j && ctest --test-dir sim/build --output-on-failure && ./sim/build/bothy_sim --headless --instant --run-ms 8000 --snap-dir .pio/check-snaps'
step firmware        pio run -e tdeckmax
step firmware-release pio run -e tdeckmax_release
if [ $quick = 0 ]; then
    step interop     tools/interop/run.sh
    for e in test_boot test_i2c_scan test_xl9555 test_kbd test_epd test_touch test_sd test_lora test_modem; do
        step "$e" pio run -e "$e"
    done
fi
printf '%s\n' "${results[@]}"
