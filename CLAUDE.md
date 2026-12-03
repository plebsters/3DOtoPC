# 3DO to PC: notes for Claude Code

3DO to PC turns 3DO discs into native Windows programs. The converter reads the disc
(Opera file system), disassembles the ARM60 programs, translates them to C++ and builds
a .exe with a bundled compiler (zig, CMake and Ninja in `toolchain\`). Every converted game
links `tdort`, the runtime: the CPU, memory map, interpreter for code the translation
missed, graphics (the cel engine), sound, input, and an HLE replacement for the 3DO OS
(Portfolio). Most fixes land in the runtime.

The README is the full manual. Its "Status" section is the change log; read it before
changing behaviour. The wiki lives in `wiki/` and is published from main by
`.github/workflows/wiki.yml`.

## Layout

| Path | What |
|---|---|
| `core/` | Converter: Opera FS, disassembler, analysis, C++ emitter, toolchain discovery, C API (`tdo/api.h`). `core/src/pipeline.cpp` runs a conversion (cue sheets, PAL detection, game.cfg) |
| `runtime/` | `tdort`: `src/hle_*.cpp` is the OS replacement (kernel, graphics, audio, file, tasks, input), `gfx.cpp` the cel engine, `audio.cpp` the mixer, `platform_win32.cpp` / `platform_null.cpp` (headless) |
| `runtime/include/tdort/portfolio_abi.h` | Folio vector numbers, struct offsets |
| `cli/` | `3DO to PC CLI` |
| `gui/TdoConverter/` | WPF app (C#, P/Invoke into `tdocore.dll`): Single game, Batch convert, and Compare (`MainWindow.Compare.cs`: records a play-through with `TDORT_RECORD_INPUT`, runs `tools/reference/compare.py`); `gui/Launcher/` is the game launcher |
| `tests/` | Unit tests and end-to-end tests on synthetic discs (`ctest`) |
| `tools/batch-test.ps1` | Converts and runs a whole library headless; `Batch-Test.bat` starts it |
| `tools/reference/` | Console comparison: `compare.py` (report, side-by-side video), `ref_runner.c` (headless libretro frontend for the Opera core), `Setup-Reference.ps1`, `Make-Comparison.ps1`, button scripts in `presses/` |

## Building and testing

- Windows: `Build-App.bat` builds everything into `dist\`. Or:
  `cmake -S . -B build -G "Visual Studio 17 2022" -A x64`, `cmake --build build --config Release`,
  `ctest --test-dir build -C Release`.
- The converter caches the compiled runtime per runtime version in `cache\`. After editing
  `runtime/`, make sure a conversion picks up the new sources (pass `--runtime <repo>\runtime`
  to the CLI, or delete `cache\`), or the game is built with the old runtime.
- Run a converted game headless: `Game.exe --headless` with `TDORT_FRAMES=3000`,
  `TDORT_PRESS=600-605:P,900:A` (U D L R A B C P=Play X=Stop l r), `TDORT_SNAP=1500,2900`.
  It writes `tdort.log` and `tdort_report.txt` (verdict: RUNNING, WAITING FOR INPUT?,
  STALLED, CRASHED, EXITED). `--trace` logs every OS call; `TDORT_MEM_TRACE=1` logs
  allocations. The README's "Debugging a converted game" lists every variable.
- Before calling a runtime change done, run a few known-good games headless with and without
  it and compare verdicts, cels drawn and audio cues: Slam 'n Jam '95, John Madden Football,
  Gex, Escape from Monster Manor, Real Pinball, Burning Soldier, Alone in the Dark,
  Crash 'n Burn, Jurassic Park Interactive, Creature Shock, Brain Dead 13.
- The batch test results (`batch-results-<date>.zip`: `summary.csv`, `problems.txt`, a folder
  per game with `tdort.log`, `tdort_report.txt`, snapshots) are the main signal for the
  whole library (about 346 discs).

## Conventions

- **Every behaviour change gets an off switch**: an environment variable
  `TDORT_OLD_<NAME>=1` that brings back the old behaviour, listed in the README's table of
  environment variables. Games depend on exact OS behaviour, so a fix for one can break
  another.
- **Comments name the game and the symptom** that led to the code, e.g. "Road Rash takes
  all the memory it is told about but 36 KB...". Keep doing that; it is how later fixes
  avoid undoing earlier ones.
- **Each fix gets an entry in the README's Status section** saying what the player saw, the
  cause and the fix, in plain words.
- Prefer behaving like the real console over special cases for one game.
- Converted games and the tool make no network connections. The launcher's box-art button
  is the only online feature.
- Opera (the libretro 3DO emulator) and the console BIOS are used only by the comparison
  tools in `tools/reference/`, never in the converter or in converted games. The BIOS is
  never shipped; users put their own in `tools/reference/bios/panafz1.bin`.

## Rules from the owner

- Facts about the 3DO OS (struct layouts, tag numbers, what a call returns) may be checked
  against any reference, but no OS source code is copied into this project.
- Don't push to GitHub or open pull requests unless asked. Pushing to a branch and opening
  a PR for the owner to merge has been the usual flow.
- Ask before deleting files you didn't create.
- The owner's email address stays private: keep it out of commits, docs and pages.
- Game discs and BIOS files are the owner's; never commit or upload them.

## Open work (as of Nov 29, 2026)

- Killing Time: screen fades are missing (the console fades; the game uses no graphics
  folio call for them, maybe direct VDL memory writes).
- Escape from Monster Manor: ceiling and floor are dark grey on the console, pure black here.
- Converted audio has about 3-5 dB more treble than the Opera recording (maybe Opera's
  smoothing; check against a real console before changing anything).
- Stalls from the Nov 29 batch: Space Shuttle (every thread waits; same engine as Oceans
  Below, which the LoadProgram timing fix got to its menu), Fun 'n Games (black screen from frame 10), Carrier (exits with code 1 at
  start-up), Sampler III (call through a null pointer after its menu), Pro Yakyuu Virtual
  Stadium demo (jump outside RAM in its timer task).
- Conversion speed-ups: write generated files only when they change; consider -O1 for
  the generated code.
- The Dark Eye: menu (display-info fix) and entering the game (empty-wait fix) work in
  headless tests; untested further in.
- Possible later: an Xbox (UWP dev mode) build of converted games; a Direct3D 11 drawing
  path with filters.

The compatibility list (`wiki/Game-compatibility.md`) is generated from the owner's
compatibility sheet; update both when batch results change.
