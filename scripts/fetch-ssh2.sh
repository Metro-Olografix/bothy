#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p third_party
archive="${1:-third_party/libssh2-1.11.1.tar.gz}"
if [[ ! -f "$archive" ]]; then curl --fail --location --proto '=https' https://libssh2.org/download/libssh2-1.11.1.tar.gz -o "$archive"; fi
printf '%s  %s\n' d9ec76cbe34db98eec3539fe2c899d26b0c837cb3eb466a56b0f109cabf658f7 "$archive" | sha256sum -c -
tar -xzf "$archive" -C third_party
