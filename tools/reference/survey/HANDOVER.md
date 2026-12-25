# Game survey: handover

Notes for picking up the game-by-game survey (convert a disc, compare it with the reference
emulator, fix what differs) in a new session. Written 2026-12-25, at commit 91bb4d0.

## Setting up

1. Clone the repo and build the app (`cmake -G Ninja` into e.g. `/tmp/b`, then `ninja`; the
   tests are `ctest`, 9 of them). The CLI is `"/tmp/b/3DO to PC CLI"`.
2. Build the reference emulator: `tools/reference/build.sh ~/opera-ref`, then copy the FZ-1
   BIOS into `~/opera-ref/sys/panafz1.bin`. The BIOS comes from the owner's drive; it is never
   committed.
3. Stage discs from the owner's drive (`F:\Batch Test\New Full Batch - All Games`) with the
   device bridge, at most 400 MB a file. **Staged files can't be deleted and fill the disk:**
   stage a few at a time, and delete each game's conversion (`$WORK/g/<short>`) and
   recordings (`$WORK/cmp/<short>`) once done with it.
4. Point the scripts at things (defaults in `common.sh`):
   `export REF=~/opera-ref BUILD=/tmp/b DISCS="/mnt/user-data/uploads/Batch Test/New Full Batch - All Games" WORK=/tmp/survey`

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

| Game | Pictures | Notes |
|---|---|---|
| Mazer | 90.0% | Fixed: GetAudioTime moves within a frame (`TDORT_OLD_AUDIO_TIME`) |
| Lucienne's Quest | 99.1% | Fixed: the game's Env.request beats an attached envelope (`TDORT_OLD_ENV_REQUEST`) |
| Bust-A-Move | | Fixed: sampler.dsp always 16-bit (`TDORT_OLD_SAMPLER_WIDTH`) |
| Flashback, Wolfenstein 3D, Doom, NFS, Gex | | Fixed: VBL delays of n fields wait n frames (`TDORT_OLD_VBL_DELAY`) |
| Icebreaker, Cannon Fodder, CyberDillo, Foes of Ali, Trip'd | 98.7-100% | Clean |
| Out of This World | 99.5% | Clean; the console waits ~7 s more before the logo film (open) |
| Shanghai: Triple-Threat | 99.2% | Clean; see "8-bit uncoded" below |
| Putt-Putt Goes to the Moon | 99.8% | Idle sounds after 112 s differ: likely random idle clips |
| Quarantine | 95.5% | Intro film sound 6 dB loud (open) |
| Slayer | 92.7% | Attract demo music silent on the console (open) |
| Syndicate | 58.7% | Last 3.5 s of the intro film cut (open) |
| Theme Park | 41% | Intro film 12% slow (open) |
| SSF2T | | Fight sound differences come from fight drift |

## Open leads

- **Syndicate:** ours read 21186 KB of `/STREAMS/INTRO.stream` against the console's 21890 KB.
  The console reads each block ~305 frames earlier (5 s more read-ahead) while playback stays
  in step; both stop reading at about the same moment and the console plays out its buffer.
  Ours starts film playback ~5 s later relative to the first read. DataStream (LinkAttachments,
  SendMsg to the stream port, DeleteItem at the end).
- **Theme Park:** INTRO.FLC through a 128 KB disk stream; each picture waits 71 ms less the
  time it took (two microsecond-timer reads, then a timer delay of e.g. 33334 us). Ours is 12%
  slower than the console. Tried (in `experiments/timer-exact-and-stream-readahead.diff`):
  delays that end at their exact cycle instead of a frame start (15% slow), stream read-ahead
  (20% fast), both (10% fast). Neither alone or together matches; the console is ~80 ms a
  picture. Doom, Quarantine, Icebreaker and Syndicate didn't move with the patch.
- **Quarantine:** the intro film's sound (adpcmduck22s.dsp, block headers F7 7F, 4-byte header
  in memory, 1512 bytes a block) plays at twice the console's level in every band below 6 kHz,
  even with the half level Gex needed (`TDORT_OLD_DUCK_LEVEL`). Both games load the same step
  table through PlayControl and use the same player. The stream's left and right codes are the
  same code one sample apart (mono made stereo). Waveforms line up (correlation 0.93 in
  60-2000 Hz) at a clean -6.0 dB. The emulator also has strong 11-20 kHz images (no
  interpolation of the 22 kHz stream) that ours lacks.
- **Slayer:** in the attract demo, "Intro II.aiff" (fixedstereosample into directout,
  amplitude 30719) plays in ours; the console streams the file at full rate (its reads show
  it) yet outputs only door and impact sounds. The title music (Lion.aiff) uses the same
  players and the console plays it. The console starts streaming it ~8 s earlier relative to
  the demo appearing.
- **Out of This World:** after the boot logo the console shows black ~7 s before the logo
  film (it reads Logo.Cine throughout); ours shows the film ~1 s after its first read.
  Everything after lines up.
- **8-bit uncoded cels:** we fill the low bits only when the cel sets PRE0's REP8, as the
  hardware documentation says; Opera always replicates. Shanghai's photos come out a little
  darker here. Left as documented unless real hardware shows otherwise.
- **JumpGate:** silent on a fresh start without NVRAM, and the emulator is too; waiting on the
  owner's tester.
- **PO'ed:** the demo drifts after 84 s (timing).
- Untracked probe: `tools/reference/dspprobe/mapcelprobe.c` (MapCel timing, about 875 clocks
  a call on the console against our 200 per OS call; applying it didn't change Flashback, so
  it isn't in).

## Not yet surveyed (small US discs in the batch folder)

Putt-Putt Joins the Parade, Fatty Bear's Birthday Surprise, Real Pinball (59 MB), Slam 'n Jam
'95, Orbatak, Shootout at Old Tucson, Icebreaker II, BioFury, OnSide Soccer, and most of the
larger discs (Total Eclipse, Killing Time, Star Control II, Return Fire, Samurai Shodown,
Space Hulk, Lemmings, Twisted, Pebble Beach Golf Links, FIFA, Immercenary, Burning Soldier,
Captain Quazar, Wing Commander III...).
