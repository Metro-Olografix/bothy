#!/usr/bin/env bash
# End-to-end tests of the firmware with real radios and a real network. See README.md.
#   tools/e2e/run.sh --list | --self-test | [scenario ...] [options]
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
py="$here/../interop/.venv/bin/python"
if [ ! -x "$py" ]; then
    echo "missing $py: run tools/interop/run.sh once, it creates the venv" >&2
    exit 2
fi
exec "$py" -I -B "$here/run.py" "$@"
