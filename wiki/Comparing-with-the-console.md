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
| Escape from Monster Manor, Slayer, Fun 'n Games, Creature Shock | Music streamed through fixedstereosample played at the wrong speed | Fixed |
| Quarantine | Levels made of many small files loaded 2.5 s slower | Fixed (now 1.3 s) |
| V-Goal Soccer '96 | Its title scene ran at 30 pictures a second, the console's at 60 | Fixed |
| Olympic Games, Olympic Soccer, Olympic Summer Games | A 20-second black screen at start (a too-long memory list) | Fixed |
| Johnny Bazookatone, Doom | Short screens shown at the top instead of centred | Fixed |
| Syndicate, MegaRace, Rise of the Robots (PAL discs) | Compared at 60 Hz against a 50 Hz game | Fixed in the comparison |
| All tested | Speed matches the console (99–100%), loudness within 0.5 dB | — |

## Setup (Linux or WSL)

    tools/reference/build.sh ~/opera-ref
    cp panafz1.bin ~/opera-ref/sys/      # the FZ-1 BIOS, dumped from your own console
    export OPERA_CORE=~/opera-ref/src/opera_libretro.so REF_RUNNER=~/opera-ref/ref_runner OPERA_SYSTEM=~/opera-ref/sys

You need Python 3 with numpy, scipy, matplotlib and Pillow. The BIOS is Panasonic's
copyrighted firmware; 3DO to PC doesn't include it.

### Other BIOS files (optional)

Some discs check the console they run on, and on the US FZ-1 BIOS they stop on a message
instead of playing, so their comparison scores nothing. Put these next to `panafz1.bin`
(in `tools\reference\bios` on Windows) if you have them, and comparisons use them by
themselves:

| File | Used for | Example |
|---|---|---|
| `panafz1-kanji.bin` | every game (the Japanese consoles' Kanji ROM) | Sword & Sorcery: "this machine has no Kanji ROM" |
| `panafz10e-anvil.bin` | PAL discs (European FZ-10) | Soccer Kid: "only compatible with PAL 3DO systems" |
| `panafz1j.bin` | discs named "(Japan)" (Japanese FZ-1) | |

A PAL disc is also compared with the console in PAL mode, both sides at 50 frames a second.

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

**Each video:** double-click `Make-Comparison.bat` and choose:

1. the converted game's .exe
2. its disc image (.cue, .iso or .chd, or a .zip, .7z or .rar holding one: it is unpacked
   for Opera first)
3. a button script, or none (examples in `tools\reference\presses`)
4. the layout: console | 1x, console | 4x, or console | 1x | 4x
5. how many seconds to record

The video lands in `comparisons\<game>\`. It takes a few minutes: both versions are played
through, the console's buttons are moved screen by screen to match its loading times, and
the clip with the most gameplay is picked (up to 45 seconds; `-Clip 30-75` picks your own).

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

## Reading a report

- The first seconds always differ: the console shows its own 3DO logo while it boots.
- Looping animations, such as a menu sign swinging, match at many shifts, so their timing isn't
  measured; their picture difference is the animation's phase, not an error.
- Replayed button presses can land on slightly different game frames, so long gameplay
  stretches drift apart after a few turns.
- Opera is very close to the console but not perfect. Where the two disagree, a real console
  decides.
