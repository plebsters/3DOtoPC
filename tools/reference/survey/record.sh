#!/bin/bash
# record.sh GAMEDIR EXE OUTDIR FRAMES [VAR=value]... : headless run from fresh NVRAM recording
# frames.tsv, thumbs.bin and sound.wav into OUTDIR (to set against an existing emulator recording).
d=$1; exe=$2; o=$3; f=$4; shift 4; rm -rf "$o"; mkdir -p "$o"; cd "$d" && rm -rf nvram
env "$@" TDORT_HEADLESS=1 TDORT_FRAMES=$f TDORT_RECORD="$o" timeout 3000 "./$exe" > "$o/run.log" 2>&1
