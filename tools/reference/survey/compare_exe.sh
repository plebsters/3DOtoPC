#!/bin/bash
# compare_exe.sh SHORT GAMEDIR EXE CUE [nobuild] : rebuild a converted game against the current
# runtime (run "ninja" in $BUILD first to copy the runtime sources), compare with no buttons.
source "$(dirname "$0")/common.sh"
s=$1; d=$2; exe=$3; cue="$4"
if [ "$5" != nobuild ]; then
  c=$(grep -o "$BUILD/cache/runtime-[0-9a-f]*" "$d/build/build.ninja" | head -1)
  (cd "$c/build" && ninja >/dev/null 2>&1; cd "$d/build" && ninja >/dev/null 2>&1)
fi
o="$WORK/cmp/$s"; rm -rf "$o"
timeout 3600 python3 "$REPO/tools/reference/compare.py" run --game "$d/$exe" --disc "$cue" --frames $FRAMES \
  --core "$REF/src/opera_libretro.so" --runner "$REF/ref_runner" --system "$REF/sys" --out "$o" > "$o.log" 2>&1
python3 -c "import json;d=json.load(open('$o/summary.json'));print('$s: pictures matching %.1f%%, median %.1f, console ahead %.2f s'%(d['matching_pct'],d['median_diff'],d['console_ahead_s']))"
