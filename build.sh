#!/bin/sh
# Builds dsp.so for Move (aarch64 Linux), tests it, and packs shmove-module.tar.gz.
# Needs node, `pip install ziglang`, and Schwung's sources: ./build.sh path/to/schwung/src/
set -e
cd "$(dirname "$0")"
ZIG="python3 -m ziglang cc -Wall -Wextra -Isrc"
$ZIG -target wasm32-wasi -mexec-model=reactor -O2 -fvisibility=hidden -Wl,--export-dynamic tests/sim.c -o /tmp/shmove_sim.wasm
node tests/test.mjs /tmp/shmove_sim.wasm "$1"
$ZIG -target aarch64-linux-gnu.2.17 -O2 -s -shared -fPIC -fvisibility=hidden src/shmove.c -o shmove/dsp.so
tar --owner=0 --group=0 -czf shmove-module.tar.gz shmove
