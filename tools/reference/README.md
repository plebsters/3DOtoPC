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

Two more `ref_runner` options help find what a converted game does differently:

- `--reads` writes `reads.tsv`: every read of the disc image (frame, byte offset, length).
  `disc_reads.py <disc> reads.tsv` lists which disc files were read over which frames, and
  `disc_reads.py <disc> reads.tsv --tdort tdort.log` compares that with a converted game run
  with `TDORT_LOG_READS=1`: per file, the frames and kilobytes each side read, and the files
  only one side read (a film or sound stream the converted game skips shows up there). The
  converted game doesn't read the OS or program files from the disc, so those show as
  console-only by design.
- `--dump N` writes the core's memory after frame N (`dram.bin`, `vram.bin`, 32-bit words in
  the host's byte order), to compare frame buffers or game state with `TDORT_DUMPMEM`.

## Reading the report

- The first seconds always differ: the console shows its own 3DO logo while it boots.
- Looping animations (a menu sign swinging) match at many shifts, so their timing is
  not measured; their picture difference is the animation's phase, not an error.
- Opera is very close to the console but not perfect. Where the two disagree, the console
  itself (or a capture from one) decides.

## The Compare tab (easiest)

The **Compare** tab in the 3DO to PC window makes the side-by-side video for you, from a
play-through you record yourself:

1. **Game:** choose the converted game's .exe. Games converted with this version remember
   their disc (`disc=` in `game.cfg`), so the disc fills itself in; otherwise choose it.
2. **Buttons:** click **Record a play-through**. The game opens in its window; play with your
   controller or keyboard, then close the window. Every button press is saved with its
   frame in `comparisons\recordings\<game>\<date time>.txt`. The game starts with no saves
   while recording (your saves are moved aside and put back afterwards), as the replays do,
   so the same presses lead to the same game. Pick a recording from the list, use a button
   file of your own, or choose "No buttons".
3. **Video:** choose the panels (console | 1x | 4x, or two of them, or 3DO to PC on its own:
   1x | 4x, 1x only or 4x only, which needs no console, BIOS or disc) and which part to show,
   then **Make the video**. It replays your presses on 3DO to PC at 1x and 4x and on the
   console (each console press waits for the screen it belongs to, since the console loads
   more slowly), lines them up and writes `comparisons\<game>\<game> - console vs 3DO to PC
   ….mp4`. **Open the video** plays it when it is done.

The first time, **Set up…** installs Python and ffmpeg if they are missing, gets the Opera
emulator core and builds `ref_runner.exe`; **Choose BIOS…** copies your console's FZ-1 BIOS
in as `tools\reference\bios\panafz1.bin`.

Replays are frame-exact on 3DO to PC. On the console they line up well for menus, intros
and the first minute or two of play; after that, random events or a load finishing a frame
later can make the two drift apart, so keep recordings short.

In the video the console side is kept in step: its delay is measured again every second
from the picture, and the console panel repeats or skips the odd frame to follow it (never
by more than a quarter of a frame per frame, so it stays smooth). The shift being applied
shows in the panel's corner, e.g. `sync +14.85 s`. To fine-tune by eye, set **Console
offset** on the Compare tab (`--nudge N` for `compare.py video`): N frames, + shows the
console later in its run, - earlier; 60 frames is a second. Untick **Re-sync the console
every second** (`--no-sync`) for the old behaviour, one delay for the whole clip. Re-sync
keeps the two in step in time; if the games really diverge (an enemy appears elsewhere),
they are no longer showing the same moment, and no shift can change that.

The console's head start is measured from the game's first picture when that is clearer
than the sound, and each step's presses wait for the matching screen even when the console
loads a level many seconds slower (Captain Quazar: about 12 s). The Compare tab saves its
messages as `compare log.txt` next to the video; send that file if a run lines up badly.

Recordings are plain text, one press a line (`600-605:P` holds Play on frames 600 to 605),
so they also work with `Make-Comparison.bat`, `compare.py --press @file` and
`TDORT_PRESS=@file`.

## Side-by-side videos on Windows

`Make-Comparison.bat` (in the 3DO to PC folder) makes a video like the ones on the
3DO to PC YouTube channel: the console on the left, the converted game on the right, lined
up on gameplay, with the converted game's sound on the first audio track and the console's
on the second.

**Once:** run `tools\reference\Setup-Reference.ps1` (Make-Comparison.bat runs it for you
the first time). It installs Python 3 and ffmpeg with winget if you don't have them, adds
numpy, scipy, matplotlib and Pillow, takes the Opera core from RetroArch (or downloads it
from the libretro buildbot), and builds `ref_runner.exe` with the compiler 3DO to PC ships.
Then put your console's FZ-1 BIOS in `tools\reference\bios\panafz1.bin`.
For Japanese games, also put a Japanese console's Kanji ROM there as `panafz1-kanji.bin`
(or `panafz1j-kanji.bin`, `panafz10ja-anvil-kanji.bin`): games such as Sword & Sorcery
check for it and stop on a "no Kanji ROM" message on the emulator without it, so their
comparison scores nothing. `--font none` or `COMPARE_NO_FONT=1` leaves it out.
A PAL game (`display=pal` in its game.cfg) is compared with the console in PAL mode,
both at 50 frames a second. `COMPARE_OLD_PAL=1`: both at 60, as before.
Some discs check the console they run on: Soccer Kid's PAL disc says "only compatible
with PAL 3DO systems" on a US BIOS. With a European BIOS (`panafz10e-anvil.bin`) or a
Japanese one (`panafz1j.bin`) in the same folder, a PAL disc is compared on the European
one and a disc named "(Japan)" on the Japanese one; otherwise the FZ-1 (U) is used.
`--bios <file>` picks one; `COMPARE_OLD_BIOS=1`: always `panafz1.bin`.
A PAL game that showed 384-wide screens (Powers Kingdom) is compared in Opera's 384-wide
PAL mode (`pal2`), others in the 320-wide one (`pal1`); `COMPARE_PAL_MODE=pal1` or `pal2`
sets it. On the US BIOS `pal2` gives garbled pictures; it needs the European one.

**Each video:** double-click `Make-Comparison.bat` and choose:

1. the converted game's .exe
2. its disc image (.cue, .iso or .chd)
3. a button script, or none (examples in `tools\reference\presses`)
4. the layout: console | 1x, console | 4x, or console | 1x | 4x
5. how many seconds to record

The video lands in `comparisons\<game>\`. It takes a few minutes: both versions are played
through, and each of the console's button presses and releases is placed where the console's
picture matches the converted game's at that moment (the emulator runs ahead, looks, and goes
back), so loading and frame-rate differences don't send the two players to different places.
The clip with the most gameplay is picked (up to 45 seconds; `-Clip 30-75` picks your own).
This needs the `ref_runner.exe` built by this version's `Setup-Reference.ps1`; an older one
places the buttons screen by screen, as before.

Without the questions:

    tools\reference\Make-Comparison.ps1 -Game games\Gex\Gex.exe -Disc D:\3DO\Gex.cue `
        -Press tools\reference\presses\gex.txt -Layout both -Seconds 80

A button script is one press per line, `start-end:buttons` in the converted game's frames
(60 a second), with `#` comments:

    # skip the logos, then start
    600-605:P      # Play
    900-1500:A     # hold A

On Linux the same thing is `compare.py video --game … --disc … --press @file --layout both --out dir`.
For 3DO to PC on its own use `--layout pc-1x`, `pc-4x` or `pc-both` (`--disc` is then
optional). The video starts 2 s before your first press unless you give `--clip`, has only
the converted game's sound, and is named `<game> - 3DO to PC 1x.mp4` (or `4x`, `1x and 4x`).

## Measuring the DSP's sound blocks (`dspprobe`)

`dspprobe/` holds small programs for the 3DO itself that play the console's sound building
blocks at known settings, so a recording on the reference emulator shows exactly how each
setting sounds. They only use the audio folio, as a game does (black-box measurement).

* `probe.c`: noise, sawtooth and svfilter (`noise.dsp`, `sawtooth.dsp`, `svfilter.dsp`) over a
  grid of Frequency, Resonance and Amplitude, a sawtooth through a filter, and plain noise.
* `patchprobe.c`: a game's own patch instruments (Shock Wave's `Cockpit.pch`, `TravelInst.pch`,
  `PlayerShot.pch`) at the settings the game uses. It is built with the patch files taken from
  your own disc and must not be committed or shared.
* `mondoprobe.c`: Shockwave 2's patch (`PXSW2MondoPatch`) over a set of its knob settings, set
  with `TweakKnob` as the game does (`build.sh OUTDIR --mondo FILE`; the same rule applies).

Build (needs clang and lld): `dspprobe/build.sh OUTDIR` (or `--patches DIR`) gives
`OUTDIR/LaunchMe`, a position-independent program. The reference BIOS doesn't run a changed
`LaunchMe`, so copy a disc you own and write the program over the blocks of a program its
`LaunchMe` starts (Shock Wave's `La_FrontEnd`; `disc_reads.py`'s `Disc` class gives the
blocks), then run that copy with `ref_runner … --opt opera_dsp_threaded=disabled`. The same
`LaunchMe` runs in a converted game (put it in the game's `data` folder).

`dspprobe/analyze.py sound.wav --table` reads a probe recording: it finds the sync markers,
gives each filter setting's response (relative to the plain noise), the sawtooth's pitch and
level, the filter's Amplitude, and the noise's spectrum and autocorrelation.
`dspprobe/noise_psd.py` prints the noise spectrum table the runtime uses.

What it found is written up at `old_dsp_blocks()` in `runtime/src/audio.cpp`. Two things to
know when writing probes: the reference BIOS has no `GetAudioFrameCount` or `SampleSystemTime`
(calling them ends the task), so time is a counted loop and the analysis measures it from the
markers; and stopping and starting an instrument doesn't clear its DSP state.

## Surveying many games

`survey/` holds the scripts for converting a disc and comparing it with no buttons pressed in one step, the tools for digging into the differences, and `survey/HANDOVER.md`: what has been surveyed, the leads still open, and how to set up in a new session.
