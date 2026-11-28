# Comparing with the console

**`tools/reference/compare.py` plays the same disc in a converted game and in the Opera 3DO
emulator, with the same button presses, and reports where they differ.** It is a developer
tool for checking accuracy: frame rate, speed, picture and sound.

The emulator is only the reference. Nothing of it goes into 3DO to PC or into converted games.

## What the report shows

- **Frame rate:** how many times a second each draws a new picture, over time. Many 3DO games
  run at 20 or 30.
- **Speed:** whether the converted game runs faster or slower than the console, and the moments
  where one gets ahead (a loading time or a scene skipped at a different moment).
- **Picture:** how different matching frames look over time, with the most different moments
  shown side by side.
- **Sound:** loudness over time, overall level, left/right balance, frequency balance, clicks,
  stretches where only one side has sound, and spectrograms.

The two recordings are lined up automatically by their sound, or by their picture when there
is little sound. The console starts later because of its boot screen and drive loading.

## What it has found so far

| Game | Finding | Status |
|---|---|---|
| Killing Time, Pebble Beach | One silent sample at every change of streamed sound buffer (tiny clicks) | Fixed |
| Killing Time | Fades to black and back (after the intro, into the title, before the level) are missing | Open |
| Crash 'n Burn | The race loads about 5 s faster than the console and holds 20 pictures a second where the console drops to 10–20 | Open |
| Casper | Play skips the intro movie earlier than on the console | Open |
| All tested | Speed matches the console (99–100%), loudness within 0.5 dB | — |

## Setup (Linux or WSL)

    tools/reference/build.sh ~/opera-ref
    cp panafz1.bin ~/opera-ref/sys/      # the FZ-1 BIOS, dumped from your own console
    export OPERA_CORE=~/opera-ref/src/opera_libretro.so REF_RUNNER=~/opera-ref/ref_runner OPERA_SYSTEM=~/opera-ref/sys

You need Python 3 with numpy, scipy, matplotlib and Pillow. The BIOS is Panasonic's
copyrighted firmware; 3DO to PC doesn't include it.

## Running a comparison

    python3 tools/reference/compare.py run --game games/Casper/Casper --disc Casper.iso \
        --frames 3600 --press "1500-1505:P,2200-2205:P" --out report_casper

- `--frames` counts the converted game's frames (60 a second).
- `--press` holds buttons on frame ranges: U D L R A B C, P = Play, X = Stop, l r = shoulders.
  The console's presses are moved to the same moment of the game automatically, so its
  longer loading doesn't throw them off.
- Open `report_casper/report.html`.

`compare.py analyze <emulator dir> <converted dir> <report dir>` redoes a report from
existing recordings.

## Side-by-side videos

Both sides can write every frame as raw video (`TDORT_RECORD_VIDEO=<file>` for the converted
game, `--video <file>` for the emulator runner). Piped into ffmpeg and stacked with `hstack`,
started at the same moment of the game, they make a side-by-side comparison video.

## Reading a report

- The first seconds always differ: the console shows its own 3DO logo while it boots.
- Looping animations, such as a menu sign swinging, match at many shifts, so their timing isn't
  measured; their picture difference is the animation's phase, not an error.
- Replayed button presses can land on slightly different game frames, so long gameplay
  stretches drift apart after a few turns.
- Opera is very close to the console but not perfect. Where the two disagree, a real console
  decides.
