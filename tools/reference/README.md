# Comparing a converted game with the console

`compare.py` runs a converted game and the same disc in the Opera 3DO emulator, both
without a window, with the same button presses, and writes `report.html`:

- **Frame rate:** how many times a second each draws a new picture, over time.
- **Speed:** whether the converted game runs faster or slower than the console (measured
  inside stretches without jumps), and the moments where one gets ahead (loading times,
  a scene skipped at a different moment).
- **Picture:** how different matching frames look over time, with the most different
  moments shown side by side (emulator left, converted right).
- **Sound:** loudness over time, overall level, left/right balance, frequency balance,
  clicks, stretches where only one side has sound, and spectrograms of both.

The two recordings are lined up by their sound (by their picture when there is little
sound); the console starts later because of its boot screen and the drive's loading.

## Setup (Linux or WSL)

    tools/reference/build.sh ~/opera-ref
    cp panafz1.bin ~/opera-ref/sys/         # the FZ-1 BIOS, from your own console
    export OPERA_CORE=~/opera-ref/src/opera_libretro.so REF_RUNNER=~/opera-ref/ref_runner OPERA_SYSTEM=~/opera-ref/sys

Python 3 with numpy, matplotlib and Pillow. The emulator is only the reference: nothing
of it goes into 3DO to PC or into converted games.

## Use

    python3 tools/reference/compare.py run --game games/Casper/Casper --disc Casper.iso \
        --frames 3600 --press "1500-1505:P,2200-2205:P" --out report_casper

`--frames` counts the converted game's frames (60 a second). `--press` holds buttons
on frame ranges, as `TDORT_PRESS` does (U D L R A B C P=Play X=Stop l r). With buttons,
a first short run measures how far ahead the console is, and each press is moved to the
same moment of the game on the console.

`compare.py analyze <emulator dir> <converted dir> <report dir>` redoes the report from
existing recordings. A converted game records with `TDORT_RECORD=<dir>` (headless), and
`ref_runner` writes the same files: `frames.tsv`, `thumbs.bin` (40x30 RGB per frame),
`sound.wav`, `info.txt`.

## Reading the report

- The first seconds always differ: the console shows its own 3DO logo while it boots.
- Looping animations (a menu sign swinging) match at many shifts, so their timing is
  not measured; their picture difference is the animation's phase, not an error.
- Opera is very close to the console but not perfect. Where the two disagree, the console
  itself (or a capture from one) decides.

## A side-by-side video

Both recorders can also write every frame as raw RGB: `TDORT_RECORD_VIDEO=<file>` for the
converted game, `--video <file>` for `ref_runner`. A named pipe into ffmpeg turns each into
a video (`ffmpeg -f rawvideo -pix_fmt rgb24 -s 320x240 -r 60 -i <pipe> ...`, `-r 59.94` for the
emulator); `hstack` then puts them side by side, each started at the same moment of the game
(the report's lag).
