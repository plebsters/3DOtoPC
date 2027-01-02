# Game survey: handover

Notes for picking up the game-by-game survey (convert a disc, compare it with the reference
emulator, fix what differs) in a new session. Updated 2026-12-30.

**Read this first: scores from before the reference changed don't compare with new ones.** The
Opera version pinned until today ran its CPU about 23% fast, which made the console's
microsecond clock 1.23 times slow. `build.sh` now pins ad9d717, which has that fixed; delete an
older `~/opera-ref/src` and build again. Rows marked "old ref" below have not been re-run.

## Setting up

1. Clone the repo and build the app (`cmake -G Ninja` into e.g. `/tmp/b`, then `ninja`; the
   tests are `ctest`, 9 of them). The CLI is `"/tmp/b/3DO to PC CLI"`.
2. Build the reference emulator: `tools/reference/build.sh ~/opera-ref`, then copy the FZ-1
   BIOS into `~/opera-ref/sys/panafz1.bin`. The BIOS is `panafz1.bin` on the owner's Desktop; it is
   never committed.
3. Stage discs from the owner's drive (`F:\Batch Test\New Full Batch - All Games`) with the
   device bridge, at most 400 MB a file. **Staged files can't be deleted and fill the disk:**
   stage a few at a time, and delete each game's conversion (`$WORK/g/<short>`) and
   recordings (`$WORK/cmp/<short>`) once done with it.
4. Point the scripts at things (defaults in `common.sh`):
   `export REF=~/opera-ref BUILD=/tmp/b DISCS="/mnt/user-data/uploads/New Full Batch - All Games" WORK=/tmp/survey`

## The loop

    tools/reference/survey/onegame.sh "Mazer (USA)" mazer

converts the disc, runs it and the emulator for 9000 frames pressing no buttons (the
cleanest comparison: no press timing to line up), and prints pictures matching, sound
bands more than 2 dB off and 4 s windows more than 3 dB off. Then dig with:

- `levels.py`, `bands.py` (sound), `picrate.py` (pictures per second), `track.py` (which
  console moment each converted second matches: drift, loops, skipped scenes). The offset
  argument is `console_ahead_s` from `$WORK/cmp/<short>/summary.json`. The emulator's sound
  has a moving DC offset, so the level tools high-pass at 40 Hz.
- `record.sh` re-records only the converted side with environment switches set, to set
  against the emulator recording you already have (saves the 5 minutes the emulator takes).
- After changing the runtime: `ninja` in `$BUILD` (copies the runtime sources into the build;
  without it a game's runtime cache rebuilds from the old copy), then `compare_exe.sh`.
- Runtime logging: `TDORT_AUDIO_STATUS=1` (players and levels every 120 frames),
  `TDORT_SPEED_TRACE=1`, `TDORT_LOG_READS=1` (disc reads, in `tdort.log`), `TDORT_DEBUG_IO=1`.
  `ref_runner ... --reads` logs the console's disc reads (`reads.tsv`: frame, byte offset in
  the .bin, length; sector = (offset - 16) / 2352 for raw 2352-byte images).
- Before committing a change that every game sees, re-run a handful of compared games and
  check their scores did not move.

- Scores are repeatable since `compare.py` gives the emulator a fixed random seed. Without it
  Mazer moved by 6 points from run to run.
- Judge timing changes with `insync.py`, not the percentage alone. `compare.py`'s score holds one
  offset for the whole run, so a game in step but 0.1 s off in one scene loses points: Mazer,
  Slam 'n Jam and Syndicate seemed to get worse with the library call costs and had not.
- Discs over 400 MB: the owner splits them into 350 MB `.partN` files; join with `cat` and check
  the size against the drive's listing.
- To time OS calls on the console, patch a **copy** of the Opera sources (never the reference's
  own): note the cycle count at each user-mode SWI and again when the PC is back at its return
  address with the same stack pointer. That is where the table in `runtime.cpp` comes from.

## Rules that stand

- Every runtime behaviour change gets a `TDORT_OLD_*` off switch, a README settings-table row
  and a Status entry, and comments naming the game and the symptom.
- Commits as plebsters. Push only when the owner says to, each time. No Claude attribution on
  GitHub posts. Keep the owner's email out of everything.
- Never commit or upload discs, BIOS files or anything made from disc contents (art, packs,
  probe builds that embed disc data).
- Don't copy 3DO OS code, Opera code, or code from repositories without a licence. Reading
  Opera to understand the hardware is fine; measuring with probe programs is the clean route.
- Don't modify the Opera sources the reference is built from. Ask before deleting files you
  didn't create. Converted games and the app make no network connections. Never run the AI
  upscaler on the owner's GPU.

## Surveyed (no buttons, 9000 frames)

Corrected reference:

| Game | Pictures | Notes |
|---|---|---|
| Real Pinball | 98.6% | Was 54.9% on the old reference: its menu's 60 s wait ran 73 s there |
| Slayer | 98.4% | Solved by the reference: the attract demo's music matches |
| Wolfenstein 3D | 96.2% | Was 70.7% before the timing changes. With presses 41.9%, then 91.9%: a button stuck after an event queue overflow (`TDORT_OLD_LOST_EVENTS`) |
| Mazer | 93.8% | 96.8% before the library call costs |
| Doom | 86.7% | Was 74.7%; the demos still drift by up to 5 s |
| Lucienne's Quest | 99.0% | |
| Putt-Putt Joins the Parade | 99.4% | |
| Flashback, Trip'd, Icebreaker, Shanghai, Shootout at Old Tucson | 100% | Shanghai: see "8-bit uncoded" below |
| Foes of Ali 99.8%, Putt-Putt Goes to the Moon 99.7%, Out of This World 99.7%, Cannon Fodder 98.7% | | Clean |
| Bust-A-Move | 92.5% | Was 76.6%: MapCel's cost |
| CyberDillo | 88.7% | Drifts by 1-2 s between 20 s and 75 s (open) |
| Fatty Bear's Birthday Surprise | 99.7% | Before the timing changes |
| Slam 'n Jam '95 | 92.7% | Before the fixes below; with the batch tester's presses 92.2% then, 97.9% now |
| Quarantine | 93.0% | Fixed: its own build of the duck player (`TDORT_OLD_DUCK_BUILD`) |
| Theme Park | drift | Film a steady 5-9% fast (open); no single offset fits, use `track.py` |
| Syndicate | 93.9% | 96.0% before the library call costs; the film's cut end is fixed since |
| Orbatak | n/a | Attract mode picks a random table; timing and both tables look right |
| BioFury, Icebreaker II, OnSide Soccer | 100% | Only a still first screen without buttons. With presses all three reach play and draw correctly, but the presses land at different moments, so no score |

With `insync.py` (pictures in step when the offset may follow the game):

| Game | In step | Notes |
|---|---|---|
| JumpGate, Flashback, Trip'd, Icebreaker, Putt-Putt Joins the Parade | 100% | |
| Syndicate, Doom, Out of This World, Foes of Ali | 99.9% | Doom's demos gain 2.0 s in 140 s (open) |
| Cannon Fodder 99.8%, Super Street Fighter II Turbo 99.7%, Lucienne's Quest 99.7% | | |
| Gex 99.6%, Wolfenstein 3D 99.4%, PO'ed 98.3%, Mazer 98.1% | | PO'ed's old drift after 84 s is gone |
| Slam 'n Jam '95 | 97.6% | Fixed: its sounds an octave high (`TDORT_OLD_FREQUENCY_DOUBLED`) and the vertical blank count (`TDORT_OLD_VBL_COUNT`, `TDORT_OLD_EVENT_COST`). Gains about 1 s in 90 s still |
| Real Pinball, Demonstration (menu: `D`, `D`, `A` once it is up, frame 1950 on) | 100% | Its effects play alike on both sides: use it to check `sampler.dsp` |
| Need for Speed | n/a | Plays random car clips; logos, titles and timing line up |

## First full batch (372 discs, build 4176a0d, batch tester's presses, 26 December 2026)

No crashes, no failed conversions; 371 scored, median 95.3%, 192 at 95% or better. Most low
scores are presses landing at another moment, random opponents, or the reference itself (no
kanji font: Sword & Sorcery; Warner Music Group doesn't boot there; its runner died on Captain J).

Fixed since: Virtuoso, National/Panasonic Collection (`TDORT_OLD_VDL_LINES`; the second not
tried), Live! Magazine 3 (`TDORT_OLD_PROGRAM_PRI`), and music that stopped while the pictures
matched: Winning Post (`TDORT_OLD_PORT_SIGNAL`), Lucienne's Quest (`TDORT_OLD_ENV_COPY`), Yamada
Kamachi (`TDORT_OLD_LOOP_RATIO`). Picture scores don't show that: read "Sound only in the
emulator" and the loudness in each report.html.

Batch tester again on 26 of them (build 33e7664): music back, loudness within 0.4 dB, in 3D Atlas,
Demolition Man, Moon Cradle, Sangokushi IV, Nobunaga no Yabou, Takeru, Yu Yu Hakusho, Sesame Street,
Princess Maker 2 and Ultraman Powered; Endlessly's stuck picture gone; Virtuoso 2.8% to 93.9%, Slam
'n Jam 92.2% to 97.9%. Nishimura Kyoutarou's 16.8% was the comparison lined up 11 s out, since fixed
in `compare.py`. Fixed since, not tried on the discs: Paddock Note '95 (`TDORT_OLD_LOOP_END`),
MegaRace's effects (`TDORT_OLD_ZERO_FRAMES`).

Fixed from their discs: Star Control II silent from 35 s (`TDORT_OLD_SAMPLE_INFO`; 98.7% now),
Dragon Tycoon Edge from 41 s (`TDORT_OLD_SCAVENGE`; 99.9%), National/Panasonic Collection's black
specks (`TDORT_OLD_VDL_BACKGROUND`). The last one's photos on its "Wide" page were never missing:
they come up to a second sooner than on the console, which is its remaining difference (87.5%, in
step 99.9%).

Tried on the discs since (build 002cfde): MegaRace 97.7%, Paddock Note '95 99.1%, Nishimura 95.2%, no
silent music. 60 more games of the first batch on the same build: none worse than 0.2 points but Space
Hulk (random play), Microcosm 86.9% to 99.2%.

Fixed after that: BioFury hung a few seconds into play (`TDORT_OLD_KNOB_VALUE`); the batch's presses
don't reach it. Space Hulk's effects 9 dB too loud and distorted (`TDORT_OLD_KNOB_RANGE`; the beta disc
from +8.5 to +0.4 dB, 37 clicks to 0). Not tried yet on the others that were too loud in the batch: Blood
Angels +10.5 dB, Lemmings +5.2, Flopon World +4.0, Jurassic Park +3.7, Samurai Shodown +2.5, Captain
Quazar +2.2, MegaRace +1.3. Not done: mixer8x2amp's own Amplitude knob is ignored (Return Fire plays it).
Return Fire - Maps O' Death's +12 dB is no fault: it repeats its "original game needed" screen, as on
the console, and only Opera is silent after the first time.

Long play test (no emulator): `play_presses.py SEED FRAMES` writes random play; run a game headless with
it for 36000 frames (10 minutes, about a minute to run) and read the verdict in tdort_report.txt. It
finds BioFury's old hang (`TDORT_OLD_KNOB_VALUE=1`) with both seeds tried. 37 local games, seeds 1 and
2: Super Street Fighter II Turbo crashed 6:23 into its demo loop (`TDORT_OLD_ITEM_PAGES`), nothing else.
The batch tester does the same on Windows: `batch-test.ps1 FOLDER -Frames 36000 -PressFile
tools\play-test-presses.txt -Hours 8` (seed 1; it stops after 8 hours and carries on next time).
Not faults: Operation JumpGate wants a Shock Wave save; Dragon Tycoon Edge and the Flopon World demo end
themselves; a pause left on by the random presses reads as "waiting for input".

First night of the play test on the discs (build 15f778f, 174 games, 20th Century Video Almanac to Mad
Dog McCree): 160 kept going, 10 ended themselves, 3 stopped, 1 crashed. Fixed: Insector War
(`TDORT_OLD_WHERE_ENDED`), Gateway to English (`TDORT_OLD_NAME_LEAK`), F1GP (`TDORT_OLD_STACK_TAG`).
3DO Interactive Sampler (Europe) crashed starting its Dragon's Lair demo, since fixed
(`TDORT_OLD_PROTECTION`). Open: Jiei Shoubou Katsudou no Gakushuu
stops at a chapter menu, its MPEG audio thread calling the FMVAudioDevice stub over and over (a Video
CD module disc). Not faults: Cowboy Casino takes no button while a direction is held, in Opera
too; Insector War's quit screen; Family Feud is black from 33 s in Opera as well.

Next 23 games (build 5cef822, Mahjong Gokuu Tenjiku to Nemurenu Yoru): MegaRace crashed, fixed
(`TDORT_OLD_UNLOAD`, UnloadInsTemplate frees the attached samples). Mind Teazzer stops when a button is
pressed while its menu loads (frames 1817-1851): the press is handled before the menu opens its music and
the game starts a sound it doesn't have. Read from its code, not compared in Opera. Murphy da yo ends
itself after its ending music. Family Feud plays well for the owner on Windows.
Play test for V2.3 (163 games so far): no crashes. Not faults: Jammit's exit code -60 is its own QUIT.
Kyuumei Kyuukyuu Teate no ABC stalls in a lesson film (Video CD module, as Jiei Shoubou). Immortal Desire
ends itself after much jogging ("Failure in forward/backward": a message from a pool it freed, item 0x100
in both) and draws a film shifted when a direction is held while choosing it: both the same in Opera.
The converter takes a converted game's data folder as a disc, so files from there are enough to rebuild a
game whose disc image is too big to copy.

The rest (build 5cef822; all 372 done, 29 December): 340 kept going or waited for a button, 21 ended
themselves, 11 crashed or stopped. Fixed since, played ten minutes on
Windows on 30 December without a stop, as did MegaRace, F1GP and Gateway to English: PaTaank
(`TDORT_OLD_SEM_END`), Samurai Shodown (`TDORT_OLD_OWNER_FIELD`), Sample This! (`TDORT_OLD_DEAD_TASKS`), Woody Woodpecker
(`TDORT_OLD_ABORT_TIME`), the European Sampler (`TDORT_OLD_PROTECTION`). Not faults: World Cup Golf (the
presses chose Quit), Plumbers Don't Wear Ties (a still picture with speech). Not looked into: Hell ends with
code 1, Storage Manager with -6.
Of the 31 games compared before and after, only Icebreaker and Yamada Kamachi changed, both by the cancelled
reads: still 99.8% in step with Opera, but after its one cancelled read Yamada is now 0.3 s early (0.1 s
late before), so the console doesn't give all of a started read's time back.
"Waiting for input" hides black screens: the pictures of all 372 show three that stay black. Naoko to
Hide-bou (Kanji 1) is not a fault (its closing credits, then black). Open: The Perfect General, black since
frame 4220 after Play/Pause at 4172 in its intro film, though the
owner paused it (also quickly) and played it without trouble. Family Feud is
the game's own: skip the Eurocom film and press A twice in the black load after it, and the picture stays
away in Opera too.
Loudness: Jurassic Park Interactive and Flopon World are level with Opera now (`TDORT_OLD_CONNECT_NAME`,
`TDORT_OLD_CONNECT_ADD`), and so is Virtuoso, 6 dB too quiet before; the other 30 games of the sweep are
unchanged. MegaRace plays its speech on two voices of
one sample, 3.8 to 4.8 ms apart on the console and together here, up to 3.5 dB louder: now 4.2 ms
(`TDORT_OLD_VOICE_START`), for a second voice of the same sample only. For every voice it moved sounds by
4 to 16 ms in 14 of the 31 games, not measured against the console.
The European Sampler's Orion Off-Road demo writes `/NVRAM/LaunchOrionOffroad`, then a word to address 0 to
crash the console into a restart; the game starts again in the same window (`Runtime::wants_reboot`). Tested
up to loading `$boot/OrionOffroad`, whose files were missing here. Its Dragon's Lair demo, started
again after some other demos, may find too little memory in one piece (seen here with files missing).

Open: Tanjou's title colours; SPORT command 5 with no length (Pyramid Intruder and
others; command 3 does nothing on the console either).

## Open leads

- **Syndicate**: done. Its film stops after 6470 passes of its loop (the limit at 889B4+38), one a field or two
  when a picture takes longer, so its length measures the CPU time left over. The console had 44 more
  long passes: the disc driver's work per sector (`TDORT_SECTOR_CLOCKS`, 2600) and the OS's work per field
  (`TDORT_FRAME_CLOCKS`, 9000, was 5000). Checked with 5000/0, 7000/2600 and 9000/2600 in 18 games: none
  worse, Bust-A-Move, Doom, Slam 'n Jam, Lucienne's Quest and Super Street Fighter II closer. To time
  passes, log the PC in a scratch copy of the **reference's** Opera; an older copy runs the CPU 23% fast.
- **Theme Park:** the old "12% slow" was partly the reference. The film loop reads the clock,
  loads and decodes a picture, reads it again, and waits 4 ticks of 1/60 s less the ticks that
  took; drawing falls outside the timed part. The patch in `experiments/` (exact delays, stream
  read-ahead) is now in the runtime, with measured OS call and stream costs. Per picture the two
  nearly agree (load 18 ms on both; drawing 9-12 ms here, 10-12 there; setting up the delay
  0.6 ms here, 1.4 there), but the film is still 5-9% fast. CreateItem costs the console up to
  10,000 clocks in this game (3,400 charged).
- **8-bit uncoded cels:** we fill the low bits only when the cel sets PRE0's REP8, as the
  hardware documentation says; Opera always replicates. Shanghai's photos come out a little
  darker here. Left as documented unless real hardware shows otherwise.
- **JumpGate:** silent on a fresh start without NVRAM, and the emulator is too; waiting on the
  owner's tester.
- **PO'ed:** the demo drifts after 84 s (old reference; run it again, it was timing).
- Untracked probe: `tools/reference/dspprobe/mapcelprobe.c` (MapCel timing, about 875 clocks
  a call on the console against our 200 per OS call; applying it didn't change Flashback, so
  it isn't in).

## Not yet surveyed (small US discs in the batch folder)

Most of the larger discs (Total Eclipse, Killing Time, Star Control II, Return Fire, Samurai Shodown,
Space Hulk, Lemmings, Twisted, Pebble Beach Golf Links, FIFA, Immercenary, Burning Soldier,
Captain Quazar, Wing Commander III...).
