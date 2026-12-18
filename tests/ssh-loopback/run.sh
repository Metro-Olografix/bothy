#!/usr/bin/env bash
# Host transport qualification (OpenSSL backend); device build uses Mbed TLS.
set -euo pipefail
root="$(cd "$(dirname "$0")/../.." && pwd)"
lib="${1:-$root/third_party/libssh2-1.11.1}"
work="$(mktemp -d)"
trap 'rm -rf "$work"' EXIT
cp -r "$root/tests/ssh-loopback/"{shim,client.cpp,server.py} "$work/"
cmake -S "$lib" -B "$work/libbuild" -DCRYPTO_BACKEND=OpenSSL -DBUILD_SHARED_LIBS=OFF -DBUILD_EXAMPLES=OFF -DBUILD_TESTING=OFF
cmake --build "$work/libbuild" -j2
c++ -std=c++17 -I"$work/shim" -I"$root/src" -I"$root/src/boards/tdeckmax" -I"$lib/include" "$work/client.cpp" "$root/src/boards/tdeckmax/app/SshWorker.cpp" "$work/libbuild/src/libssh2.a" -lcrypto -lz -pthread -o "$work/client"
ssh-keygen -q -t rsa -b 3072 -N '' -f "$work/hostkey"
python3 "$work/server.py"
