#!/bin/bash
# Builds the reference side of tools/reference/compare.py (Linux or WSL):
# the Opera 3DO emulator core (libretro, open source) and ref_runner, which
# runs it without a window and records picture, sound and frame timing.
#   tools/reference/build.sh [work dir]      (default: ~/opera-ref)
# Then put the BIOS (panafz1.bin, dumped from your own console) in <work dir>/sys.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
WORK="${1:-$HOME/opera-ref}"
# Not older than 821b759 (2026-11-27): before it the emulated CPU ran about 23% fast and the
# console's microsecond clock 1.23 times slow, so anything timed by it was compared wrongly.
OPERA_COMMIT=ad9d717a44076282f059830ddf52f716bbd844d2   # the version compare.py was tested with
mkdir -p "$WORK/sys"
if [ ! -d "$WORK/src" ]; then
  git clone -q https://github.com/libretro/opera-libretro "$WORK/src"
fi
git -C "$WORK/src" fetch -q --depth=1 origin "$OPERA_COMMIT" 2>/dev/null || true
git -C "$WORK/src" checkout -q "$OPERA_COMMIT" 2>/dev/null || echo "note: using the Opera version already there"
make -C "$WORK/src" -j"$(nproc)" >/dev/null
cc -O2 -Wall -o "$WORK/ref_runner" "$HERE/ref_runner.c" -ldl
echo "Built. For compare.py:"
echo "  export OPERA_CORE=$WORK/src/opera_libretro.so REF_RUNNER=$WORK/ref_runner OPERA_SYSTEM=$WORK/sys"
[ -f "$WORK/sys/panafz1.bin" ] || echo "Put the BIOS in $WORK/sys/panafz1.bin"
