#!/bin/bash
# onegame.sh "<disc name without .cue>" SHORT : convert, compare with the emulator pressing no
# buttons, print a summary (pictures matching, sound bands and 4 s windows that differ).
source "$(dirname "$0")/common.sh"
name="$1"; s=$2; cue="$DISCS/$name.cue"; [ -f "$cue" ] || { echo "no cue: $cue"; exit 1; }
mkdir -p "$WORK/g/$s" && cd "$WORK/g/$s"
[ -f out/build/build.ninja ] || timeout 3000 "$BUILD/3DO to PC CLI" convert "$cue" "$WORK/g/$s/out" --name "$s" > conv.log 2>&1
exe=$(find out -maxdepth 1 -type f -perm -u+x | head -1)
[ -n "$exe" ] || { echo "$s: conversion failed"; tail -3 conv.log; exit 1; }
"$HERE/compare_exe.sh" "$s" "$WORK/g/$s/out" "$(basename "$exe")" "$cue" nobuild
o="$WORK/cmp/$s"; off=$(python3 -c "import json;print(json.load(open('$o/summary.json'))['console_ahead_s'])")
python3 "$HERE/bands.py" "$o/emulator/sound.wav" "$o/converted/sound.wav" $off 10 140 2>&1 | tail -23 | awk 'NF==4 {d=$4+0; if (d>2||d<-2) bad=bad" "$1":"$4} END {print "sound bands off by >2 dB:" (bad==""?" none":bad)}'
python3 "$HERE/levels.py" "$o/emulator/sound.wav" "$o/converted/sound.wav" $off 2>/dev/null | awk 'NR>1 {d=$7+0; if (d>3||d<-3) printf "%s(%+.0f) ", $1, d} END {print ""}' | sed 's/^/level windows off by >3 dB: /'
