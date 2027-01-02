# 3DO to PC — 3DO games → native Windows programs

Turns a 3DO disc image you own into a native Windows `.exe`. Everything runs
on the local PC: disc reading, analysis, code generation and compilation.
There is no network code anywhere in the tool or in the games it produces.

**[Download](https://github.com/plebsters/3DOtoPC/releases/latest)** · **[Wiki](https://github.com/plebsters/3DOtoPC/wiki)** (install, converting, playing,
game compatibility, troubleshooting) · **[Issues](https://github.com/plebsters/3DOtoPC/issues)**

> **No Visual Studio needed.** The installer includes everything: its own compiler
> (zig/clang with the MinGW-w64 headers and libraries, plus CMake and Ninja) and the .NET
> runtime for its windows. Install it, then convert games. Nothing else to download, no
> Windows SDK, no Visual C++ Redistributable, no administrator rights. The games it builds
> run on any Windows 10 or 11 PC. (Building 3DO to PC itself from source still uses Visual
> Studio; see [One-time setup](#one-time-setup).)

```
 disc.iso/.bin ──► Opera FS reader ──► data\ (extracted files)
                         │
                    LaunchMe (AIF)
                         │
                  control-flow analysis ──► listing.txt
                         │
                 C++ emitter (src\recomp_*.cpp)
                         │
         local CMake + MSVC/clang-cl  ──►  Game.exe  +  data\
                                              │
                         tdort runtime: hybrid dispatcher
                          ├─ recompiled block found & unmodified → native code
                          ├─ otherwise → ARM60 interpreter (same semantics)
                          ├─ SWIs / folio vectors → Portfolio HLE
                          └─ Win32 window, XInput, frame pacing
```

## One-time setup

**To use 3DO to PC:** run the installer (`3DO2PC-<version>-Setup.exe`, from the GitHub release
or `Build-Installer.bat`). That's all: it includes the compiler that builds converted games
(`toolchain\`: zig, CMake and Ninja) and the .NET runtime the windows need. Visual Studio,
the Windows SDK, the .NET runtime and the Visual C++ Redistributable are **not** needed, and
nothing asks for administrator rights. The games it builds use only DLLs that come with
Windows 10 and 11. The first conversion takes about three minutes longer, once: zig builds
its copy of the C runtime into `cache\zig`.

**To build 3DO to PC itself from source** (developers): double-click
**`Install-Prerequisites.bat`** (it asks for administrator rights). It installs only what's
missing: Build Tools for Visual Studio 2022 (C++ x64 compiler, Windows SDK, C++ CMake tools)
and the .NET 8 SDK (for the window apps; add `-SkipDotNet` to skip it).

## Building the Windows app

Double-click **`Build-App.bat`**. It finds Visual Studio / Build Tools, builds the C++ core,
then builds the WPF apps (if the .NET 8 SDK is installed, self-contained) into **`dist\`**:
`3DO to PC.exe` (the app), `3DO to PC CLI.exe` (command line), `tdocore.dll`, `runtime\`, and
`toolchain\`, the compiler for converting games, which `toolchain\Get-Toolchain.ps1` downloads
once (pinned versions from PyPI, checked by SHA-256, kept in `build\downloads`). Keep those
together; copy the whole `dist\` folder if you move it.

## Windows installer

Double-click **`Build-Installer.bat`** to make **`installer\Output\3DO2PC-<version>-Setup.exe`**:
one file that installs 3DO to PC like any other Windows program. It runs `Build-App.bat`, then
packs `dist\` with **Inno Setup 6** (free; if it's missing, the script offers to install it
with winget). Give a version as the first argument (`Build-Installer.bat 1.2`), or it uses
today's date. The script is `installer\3DO2PC.iss`.

What Setup does:

- Installs for the current user by default, in `%LOCALAPPDATA%\Programs\3DO to PC` (no
  administrator rights needed); it also offers an all-users install in Program Files.
- Adds Start-menu shortcuts for **3DO to PC**, **3DO Launcher**, the converted-games folder,
  the tool setup and the uninstaller, and optional desktop shortcuts.
- Creates a `games\` folder next to the apps (the launcher looks there first) and a `cache\`
  folder for the compiled runtime, both writable.
- Includes everything needed to convert and play games: the compiler (`toolchain\`) and the
  .NET runtime of the two windows. Nothing else is downloaded or installed.
- Installs `toolchain\` fresh on every upgrade (no leftovers from an older version).
- Upgrades an older install in place. Uninstalling removes the program and its cache but
  keeps the games you converted.

The GitHub build makes the same installer (artifact **3DO2PC-windows-setup**), and a version
tag attaches it to the release next to the zip.

### An installer for one game

A converted game can be packed into its own **`<Game> Setup.exe`**, which installs it on any
Windows 10 or 11 PC (64-bit) without 3DO to PC. Three ways to make one, all needing Inno Setup 6
(free, the same tool as above):

- In **3DO Launcher**, right-click the game and choose **Make an installer…**.
- Drop the game's folder on **`Make-Game-Installer.bat`**.
- `"3DO to PC CLI" installer <game folder> [<out_dir>] [--title NAME] [--saves]`

The Setup goes to an `installers` folder beside `games\`. It has the game's cover as its icon,
installs for the current user (`%LOCALAPPDATA%\Programs\<Game>`, no administrator rights; the
game saves beside its .exe), and adds a Start-menu shortcut, an optional desktop shortcut and an
uninstaller. Uninstalling asks before deleting saved games.

It holds only what the game needs: the .exe, its disc files (every disc of a multi-disc game),
the cover, its settings and a finished HD texture pack. Logs, build files, screenshots and the
disc's path on your PC are left out; your saves go in only with `--saves` (the launcher asks).
A game over 4 GB gets `.bin` files beside the Setup; keep them together. **The Setup contains the
files of your disc: it is for your own PCs, not for sharing.** Windows may warn about an
"unknown publisher", as the Setup isn't signed (More info, Run anyway).

## The 3DO to PC window

The window has three pages, picked at the top: **Single game**, **Batch convert** and
**Compare** (see [The Compare tab](#the-compare-tab-record-once-replay-on-the-console)). The
pill at the top right says which compiler was found (normally the bundled zig/clang).

**Single game**

- **Choose disc…** (or drop a .cue, .iso, .bin or .chd, or a .zip, .7z or .rar holding one,
  onto the window; see [Disc formats](#disc-formats)). The game name and
  **Save to** folder fill in as `games\<title>\` in the app's folder (title from the file
  name, tags like "(1994)(EU-US)[!]" left out), which is where the launcher looks. A name or
  folder you type yourself is kept.
- **Cover:** the card shows the picture the game will get as its window and exe icon (see
  *Cover art* below). **Change cover…** picks another picture (or drop a .png/.jpg onto the
  window); **Use the disc's** goes back to the one found.
- A multi-disc game is found by name, as below: choosing any disc converts all of them
  together from disc 1.
- **Advanced** (click Show):
  - **Build the .exe** (on): compile the generated C++ into the game's .exe with the
    compiler shown at the top. Off, the converter stops after writing the project (the
    game's files in `data\`, the generated `src\*.cpp`, `CMakeLists.txt`) without compiling,
    for looking at the code or building it later by hand (`cmake -S out -B out\build`).
  - **Extra function discovery** (on): also look for code by its function prologues, so code
    the game reaches only through pointers and jump tables is translated too. It was off by
    default in the app (the command line always had it on): Blade Force converted that way
    ran 98% of its code in the interpreter (`stats: recomp=0.2M interp=12.9M` in its log),
    with it 96% runs natively. Off costs nothing but speed; it is there to compare.
  - **Release build** (on): an optimised game. Off: a Debug build, slower, for debugging.
  - **Runtime hints**: the `interp_hits.txt` a converted game writes, so code it had to
    interpret gets compiled next time.
- The progress card shows the five steps (Read disc, Analyze, Generate code, Compile, Done);
  the log under it has **Copy** and **Open output folder**. **Inspect disc** lists the disc's
  files in the log.

**Batch convert**

- **Add discs…**, **Add a folder…** (searched to any depth) or drop discs and folders onto the
  page. Discs of one game become one row and are converted together; a .bin next to its .cue
  counts once. A row can be removed with its ×.
- **Settings for all:** where the games go (`games\` by default), **Skip games already
  converted** (a folder that already has an .exe; delete it to convert again), **Keep going
  after a failure**, and the same Advanced options as the Single game page.
- **Start** converts the waiting rows one after another into `<folder>\<title>\`. **Pause**
  stops after the current game (Start then goes on with the rest); **Stop** stops after the
  current game and leaves the rest out. A conversion in progress is never cut off. At the end
  the log lists what converted, failed or was skipped, and is saved as `batch-log.txt` in that
  folder.

## Cover art

Each converted game gets a cover: `cover.png` in its folder, the icon of its .exe (in
Explorer, the taskbar and the launcher) and of its window. The converter looks, in order, for

1. a picture you chose (**Change cover…**, or `--cover picture.png` on the command line);
2. a picture next to the disc: `<disc name>.png` / `.jpg`, or `cover`, `folder` or `boxart`
   `.png` / `.jpg` in the disc's folder;
3. the title screen stored on the disc (`BannerScreen`, which most discs have; the
   developer-kit sample picture some discs carry is ignored).

With none of these the game keeps the 3DO to PC icon. Nothing is looked up online.
`"3DO to PC CLI" cover game.cue cover.png` saves the cover a conversion would use.

## Disc formats

3DO to PC reads a disc as:

* a disc image: `.iso`, `.bin` or `.img` (2048- or 2352-byte sectors), or a `.cue` sheet
  pointing at one (Redump and TOSEC sets both work);
* a **`.chd`** (MAME's compressed disc format, as made by `chdman createcd`): its first data
  track is unpacked to an `.iso`;
* a **`.zip`**, **`.7z`** or **`.rar`** holding a disc: the archive is unpacked and the `.cue`
  inside is used (else a `.chd` inside, else the largest `.iso` / `.bin` / `.img`). Of a
  multi-part RAR (`Game.part1.rar`, `Game.part2.rar`, ...) give any part, with all parts
  in the same folder;
* a folder holding the disc's files (the one with `LaunchMe` in it).

A packed disc is unpacked into a temporary folder inside the output folder (the system's
temporary folder for `inspect` and `cover`) and deleted as soon as the game files are out,
so converting needs the disc's unpacked size free for a moment. A `.7z` is unpacked in
memory, so it also needs that much free memory. Password-protected archives can't be read.
`"3DO to PC CLI" unpack game.7z folder\` unpacks one for use elsewhere and prints the
image's path. The Opera comparison (Compare tab, `-Opera`) unpacks `.zip` / `.7z` / `.rar`
discs the same way; Opera reads a `.chd` itself.

## Multi-disc games

Drop disc 1 on **Convert-3DO.bat**: discs named like `Game (Disc 1 of 2).cue` find their
other discs in the same folder by name (or drop them all at once). Batch-Test.bat groups
them the same way. From the command line: `"3DO to PC CLI" convert disc1.cue games\Game
--disc disc2.cue --disc disc3.cue`.

Disc 1 is converted; the others are unpacked beside it as `data_disc2`, `data_disc3`, ...
Converting again removes `data_disc` folders left over from an earlier conversion that are
not part of this one.
When the game asks for a file that only another disc has (what happens after "insert
disc 2"), that disc goes in by itself. If a game does not notice, press **F4** in the game
window to put in the next disc. (The 3DO to PC window converts single discs for now.)

## Batch testing a whole library

Drag the folder that holds your 3DO disc images (`.iso` / `.cue` / `.bin` / `.chd`, or `.zip`
/ `.7z` / `.rar` holding them) or extracted
game folders onto **Batch-Test.bat** and leave it running (overnight works well).
For each game it:

1. converts it into `games\<Name>\` (same as Convert-3DO.bat, so the launcher shows it),
2. runs it without a window for about 90 seconds of game time: 30 s untouched for logos and
   intros, then pressing Start / A / C / directions every 2.5 s to get through menus,
3. saves its log and five screenshots to `batch-results\<Name>\`.

At the end it writes `batch-results\report.html` (every game with its result,
diagnosis and screenshots), `summary.csv`, `problems.txt` (missing OS features, most common
first, then the diagnosis of every game that crashed, stalled or stopped) and
**`batch-results-<date>.zip`** to send back. No game data goes into the zip.

Each game's folder in `batch-results\` also holds its `tdort_report.txt` (see
[Diagnosis report](#diagnosis-report)), and its one-line verdict goes into the
**Diagnosis** column of `summary.csv`.

Copies of the same disc (an `.iso` and a `.cue` of one game, two releases, or a folder from
an earlier extract) count as one disc: the batch tester keeps the best copy (`.cue`, then
`.iso`, then a folder, then `.bin`, then a `.chd`, then an archive) and lists the skipped ones. Only a different disc
number (`(Disc 2 of 2)`) makes another disc.

Results come from the runtime's own verdict on the whole run: **Running** (still going and
drawing at the end), **Waiting for input** (a still picture, but the game read the controller
to the end: a menu or title screen), **Stalled**, **Deadlock**, **Exited**, **Crashed**. Without
a verdict, the last two screenshots decide: **Screen stuck** when they are identical. Also
**Timed out**, **Conversion failed**,
**Conversion timed out** (still converting after 60 minutes; `-ConvertTimeoutMinutes 90`
allows longer), **Not tested** (under 3 GB free on the games drive).

Games already tested are skipped, so you can close the window and start again later; games
that failed to convert or weren't tested are tried again.
Options (from a PowerShell prompt): `tools\batch-test.ps1 <folder> -Rerun` tests everything
again, `-Only "Gex*"` picks games by name, `-Frames 9000` runs longer, `-TimeoutMinutes 20`.

## Comparing with the console

`tools/reference/compare.py` runs a converted game and the same disc in the Opera emulator
(with your console's BIOS), both without a window and with the same button presses, and
writes a report: frame rate over time, speed, picture differences with the most different
moments side by side, and the sound (loudness, balance, frequencies, clicks, missing
sounds). Setup and use: [tools/reference/README.md](tools/reference/README.md).

On Windows, `Make-Comparison.bat` makes a side-by-side video (console | 1x, | 4x, or all
three) lined up on gameplay; `tools\reference\Setup-Reference.ps1` installs what it needs once.

## The Compare tab: record once, replay on the console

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
3. **Video:** choose the panels (console | 1x | 4x, or two of them) and which part to show,
   then **Make the video**. It replays your presses on 3DO to PC at 1x and 4x and on the
   console (each console press waits for the screen it belongs to, since the console loads
   more slowly), lines them up and writes `comparisons\<game>\<game> - console vs 3DO to PC
   ….mp4`. **Open the video** plays it when it is done.

Under **3DO to PC side**, two boxes, both off by default: **Smoothing** records the 3DO to PC
panels with the pause menu's Smoothing on (off shows the game as it draws, unblended, next to
the console), and **HD textures in the 4x panel** uses the game's texture pack from its
`textures` folder, if it has one. The panel labels say "smoothed" and "HD textures" when they
are on. On the command line: `compare.py video --smooth --hd`, or `Make-Comparison.bat -Smooth -Hd`.

The first time, **Set up…** installs Python and ffmpeg if they are missing, gets the Opera
emulator core and builds `ref_runner.exe`; **Choose BIOS…** copies your console's FZ-1 BIOS
in as `tools\reference\bios\panafz1.bin`.

Replays are frame-exact on 3DO to PC. On the console they line up well for menus, intros
and the first minute or two of play; after that, random events or a load finishing a frame
later can make the two drift apart, so keep recordings short.

Recordings are plain text, one press a line (`600-605:P` holds Play on frames 600 to 605),
so they also work with `Make-Comparison.bat`, `compare.py --press @file` and
`TDORT_PRESS=@file`.

## OS coverage report

`tools/api_coverage.py` lists, folio by folio, which 3DO OS calls the runtime
implements, which are placeholders and which are missing, by comparing the runtime
with the function tables of the Portfolio OS sources (only call names and numbers
are read from them; get a copy with `git clone https://github.com/trapexit/portfolio_os`):

    set TDORT_DUMP_API=api.tsv & set TDORT_FRAMES=1 & games\Gex\Gex.exe --headless
    python tools\api_coverage.py path\to\portfolio_os api.tsv --usage batch-results

`--usage` ranks the gaps by how many games in a batch test called them.

Current result: **all 330 calls** of the eight folios have an implementation.

| Folio | Calls |
|---|---|
| Kernel (tasks, memory, items, signals, messages, I/O) | 78 |
| Graphics | 79 |
| Audio | 87 |
| File | 29 |
| Operamath | 27 |
| JString (Japanese text) | 16 |
| Compression | 8 |
| International | 6 |

Nine of them deliberately answer "not supported" because what they need doesn't exist on a
PC: overlay screens (`DisplayOverlay`), RAM fonts (`OpenRAMFont`), links on the read-only
disc (`CreateLink`), overlays (`LoadOverlay`), supervisor code (`callbacksuper`), driver-only
`CompleteIO`, and two internal file-system entry points. About 25 more accept the call and
do the minimum because nothing here needs more (DSP resource accounting, master tuning,
audio input, `Forbid`/`Permit`, `ControlMem`). SWIs 0x100–0x1FF (the debugger folio, absent
on retail consoles) are ignored and leave the registers alone, as the ROM does.

## Game launcher

`dist\"3DO Launcher.exe"` shows every converted game as a tile and starts it with a
double-click, Enter, or the A button on an Xbox controller.

- It scans the `games\` folder next to `dist\` (where the converter puts games).
  **Games folder…** points it at any other folder; the choice is remembered.
  A game is any folder holding an `.exe` and a `data` folder.
- Search box (Ctrl+F) and sorting by name, recently played or most played.
- Box art: **Get box art** downloads a cover for every game that has none, from
  the free [libretro thumbnails](https://github.com/libretro-thumbnails/The_3DO_Company_-_3DO)
  collection (USA covers preferred). Right-click a tile → **Choose box art online…**
  to search the collection with a preview and pick a different cover, or
  **Set cover image from file…** to use your own. Covers are saved as `cover.png`
  in the game's folder; games without one get a placeholder tile.
- Controller: D-pad or left stick to move, A or Start to play, Y to rescan,
  B to clear the search. The launcher minimises while a game runs and comes back
  when it exits.
- **Play** on a game closed mid-way asks **Continue** or **Start over** (see
  [Pause menu and continuing later](#pause-menu-and-continuing-later)).
- **Buttons…**: keys and controller buttons for every game or the selected one.
- **Drop discs on the launcher** (`.cue`, `.iso`, `.bin`, `.chd`, `.zip`, `.7z`, `.rar`, or a
  folder of them) to add them: each is converted in the background into the games folder
  with the CLI, one after another, the footer saying how far it got (`add.log` in the game's
  folder). Discs named `(Disc 1 of 2)` bring the others along.
- The footer shows what the compatibility list says about the selected game (status, how far
  testing got, console match, and what the 60 fps option does for it where it was tried), from `Game-compatibility.md` next to the launcher (the wiki
  page, copied in by Build-App.bat).
- **Add to Steam** (all games), or right-click a game: non-Steam shortcuts in every Steam
  account on the PC (`userdata\<id>\config\shortcuts.vdf`, the old one kept as `.bak`), with
  the cover as the library picture. Steam has to be closed first (it rewrites the file when it
  quits). A game added again is updated, not added twice. Add `--resume` to its launch options
  in Steam to continue where you left off.
- **Make an installer…** (right-click a game): a Windows Setup program for that one game, to put
  it on another of your PCs (see [An installer for one game](#an-installer-for-one-game)).
- **Update N games** (all of them), or right-click a game for **Update this game** (Ctrl- or
  Shift-click to select several first: **Update the N selected games**), shows when games were
  built by an older 3DO to PC: each game's
  `game.cfg` records the converter's fingerprint (`converter=`, the hash of the converter's and
  runtime's sources; `"3DO to PC CLI" version` prints the installed one). It rebuilds them one at
  a time from their own `data` folders with the CLI next to the launcher (same name, other
  discs, `interp_hits.txt` and cover), writing `update.log` in each game's folder. Save states
  and resume places from before are dropped or refused; the games' NVRAM saves stay.
  Converting again from `data` keeps the original disc in `game.cfg`, so its "(PAL)" / region
  tags still decide PAL or NTSC.
- Play count and last-played time are kept in `%AppData%\3DO to PC\launcher.json`.
  Nothing goes online except box art, and only when you ask for it.

## GitHub builds

`.github/workflows/build.yml` builds the project on GitHub on every push and pull request:

- **Tests (Linux)** builds the converter and runtime and runs the automated tests.
- **Windows package** builds everything `Build-App.bat` builds (converter app, launcher,
  CLI, `tdocore.dll`, runtime) and attaches it to the run as **3DO2PC-windows**
  (Actions tab → the run → Artifacts).
- It also packs the installer (`3DO2PC-<version>-Setup.exe`, artifact **3DO2PC-windows-setup**).
- Pushing a tag such as `v1.0` (`git tag v1.0 && git push origin v1.0`) also creates a
  GitHub release with `3DO2PC-v1.0-windows.zip` and `3DO2PC-1.0-Setup.exe`.

`.gitignore` keeps build output, converted games and disc images out of the repository.

## Quick test (drag and drop)

1. Install **Build Tools for Visual Studio 2022** (free) with the **Desktop development with C++**
   workload. That's the only requirement; nothing else is downloaded.
2. Unzip this folder anywhere.
3. Drag a disc image (`.iso`, `.bin`, `.cue`, `.chd`, `.zip`, `.7z`, `.rar`) or a folder of extracted game files (the one
   containing `LaunchMe`) onto **`Convert-3DO.bat`**.

The script builds the converter (first time only), converts the game into `games\<Name>\`,
compiles `<Name>.exe`, runs it, then shows the end of `tdort.log` and highlights it in
Explorer. That log lists every OS call the game needed that isn't implemented yet.
Drop the same game again and the code it had to interpret is recompiled (`interp_hits.txt`).

## How the hybrid design works

* **One definition of ARM semantics.** `runtime/include/tdort/arm_exec.h`
  is used by both the interpreter and the recompiled code. Generated code is
  `exec(c, <insn constant>, <pc constant>)` per instruction; `exec` is
  force-inlined so the compiler folds the decode away. The two paths can't
  disagree, and recompiling bytes that turn out to be data does no harm.
* **Indirect jumps** (`mov pc, rX`, `ldr pc, …`, jump tables, returns) go
  back to the dispatcher. If the target has no recompiled block, it is
  interpreted.
* **Feedback loop.** On exit, the game writes `interp_hits.txt`: the
  addresses it had to interpret, in the LaunchMe and (as `m <file hash> <offset>` lines) in
  the programs it loaded. Pass that file back as **Runtime hints** (GUI) or `--hints` (CLI),
  or use the launcher's **Update games**, which does it for you, and those blocks get
  recompiled on the next build.
* **Every program on the disc.** Besides the LaunchMe, the converter translates the
  other programs it finds on the disc(s) (front ends, movie players, game parts started
  with `LoadProgram` or `LoadCode`; the disc's `System` folder is skipped, since the
  runtime replaces the OS). These programs are loaded at an address chosen at run time,
  so their code is written relative to the load address. When the game starts one, the
  runtime recognises the file by its hash and, once the program has relocated itself and
  reaches its entry point, switches on each translated block whose bytes still match.
  The log says `program "TF": 5960 of 5974 translated blocks match and run natively`.
* **CPU timing.** The ARM60 runs at 12.5 MHz with no cache, so instructions
  take different times: a register move 1 clock, a load 4, a branch 4, a
  multiple-register store about 1 per register plus 3. `runtime/include/tdort/arm_timing.h`
  holds the table (from the ARM6 datasheet: S = 1 clock, N = 2, I = 1). The
  translator adds it up per block when it writes the C++, and the interpreter
  adds it per instruction, so both paths run at the same speed. A multiply takes
  1 to 16 extra clocks by its multiplier's significant bits, charged as it runs.
  `DrawCels` also costs CPU time, because the CPU waits while the cel engine draws:
  the engine renders about 9 million pixels a second, a rotated, skewed or
  perspective cel costs per opaque source texel (the engine walks them one by
  one), a list costs whichever count is larger, plus 64 clocks per CCB. That is the
  Opera reference's model, which the timing is measured against. Operamath's matrix
  and vector calls cost what the console's routines spend (about 48 clocks a vector
  through MADAM's matrix unit, plus setup). The cost of a non-sequential memory access is a run-time setting
  (`TDORT_N_CLOCKS`), so it can be tuned without converting the game again.
  A non-sequential access costs 3 clocks, from the Opera hardware specification. Each OS
  call costs what the console's OS spends on it, timed on the reference emulator over six
  games (SendIO about 1,000 clocks, CreateItem 3,400, DeleteItem 2,300), and so do the folio
  calls that don't enter the kernel (MapCel 896, DisplayScreen 1,312, an item lookup 96, reading
  the audio clock 32); calls not in those tables cost 200 (`TDORT_OS_CYCLES` sets one cost for
  all). Disc reads move about 300 KB a second, as a
  2x drive does: an asynchronous read finishes when the drive would be done, and a
  synchronous one (`DoIO`) makes its task wait for the drive. Several small reads can
  finish in the same frame. SPORT copies (VRAM fills and page copies) finish at the
  next vertical blank, as on the console. Frames end on a fixed timeline of
  12.5 MHz / 60 Hz clocks; work that runs past a frame's end (a long cel list)
  comes off the next frames, so a game that needs more slows down, as on the
  console. DisplayScreen sets what the next field shows and returns, as on the
  console; it does not wait.
* **Self-modifying code / overlays.** Writes into recompiled code are tracked
  in 64-byte granules. A block whose bytes change falls back to the
  interpreter permanently. A LaunchMe hash check turns on interpreter-only
  mode if the generated code doesn't match the disc.

## Layout

| Path | What |
|---|---|
| `core/` | Converter: Opera FS, disassembler, analysis, C++ emitter, toolchain discovery, C API (`tdo/api.h`) |
| `runtime/` | `tdort`, linked into every converted game: CPU, memory map, interpreter, dispatcher, HLE, gfx, platform |
| `cli/` | `3DO to PC CLI` command line |
| `tools/hd/` | `Get-Upscaler.ps1` (the Real-ESRGAN upscaler into `dist\upscaler`), `upscale_textures.py` (a pack by hand, with Python) |
| `gui/TdoConverter/` | C# WPF front end (P/Invoke into `tdocore.dll`) |
| `third_party/` | Disc unpacking, built from source: libchdr (CHD, BSD-3-Clause, with miniz and zstd), the LZMA SDK's 7z decoder (public domain), UnRAR (freeware licence: unpacking only); licences are next to each |
| `tests/` | Unit tests; end-to-end tests on synthetic discs: a hand-assembled ARM program, and a C program (`tests/guest/`) compiled for the 3DO CPU that exercises the OS replacement |

## Building (Windows)

1. Install **Visual Studio 2022 or Build Tools** with the *Desktop development with C++* workload, and the **.NET 8 SDK**.
2. Native core:
   ```
   cmake -S . -B build -G "Visual Studio 17 2022" -A x64
   cmake --build build --config Release
   ctest --test-dir build -C Release
   ```
3. GUI: `dotnet build gui\TdoConverter -c Release`. This copies `tdocore.dll` and `runtime\` next to the app.
   (`Build-App.bat` does steps 2-3 for you.)

### Faster conversions: the runtime library cache

The runtime library (the Portfolio replacement, about 60% of the compile work) is the same
for every game, so it is compiled once per runtime version and kept in `cache/` next to the
converter (or in the temp folder if that one isn't writable). Each conversion then compiles
only the game's own translated code: a small game takes about 9 s instead of 26 s on a
2-core machine. A new package changes the runtime, so its first conversion builds the cache
again, once. The build also uses every CPU core (`--parallel`), with Ninja or the Visual
Studio generator. Set `TDO_NO_RUNTIME_CACHE=1` to build the runtime with each game as
before; delete `cache/` to clear it.

Converting a game again (after an update, or in a batch re-test) only rewrites the
generated files whose text changed, and keeps the game's `build` folder, so code that
is the same as last time isn't compiled again. Usually only the runtime library (once)
and the link are left: Oceans Below took 81 s the first time and 3 s the second, or 20 s
after a runtime change, including that runtime's one-time build. `TDO_OLD_WRITE_ALL=1`
rewrites every file as before.

The translated code is compiled with `-O1` rather than `-O2`: it compiles about 30% faster
(Crash 'n Burn 66 s instead of 90 s, Gex 120 s instead of 174 s) and the games run no slower, since most of
each frame is the runtime's own work, which stays at `-O2`. `TDO_OLD_O2=1` brings back `-O2`.
Changing this setting makes the next conversion of each game compile it once in full.

Programs the game loads from the disc are translated so they run wherever they land,
and each block is written relative to its own first instruction. Blocks with the same
instructions, in one program or several, are compiled once and shared. Samurai Shodown
has a separate program for every pair of fighters, each carrying the same engine, and
used to compile the same blocks about 90 times (over 3,600 files). The conversion log
shows how much was shared ("Other programs: N blocks, M different").

### Compiler used for converted games (all local)
1. `toolchain\` next to the app (what the installer ships): `zig\` (clang with the MinGW-w64
   headers and libraries; `zig-cc.exe`, `zig-c++.exe`, `zig-ar.exe`... are small front ends
   built from `toolchain\zigwrap.cpp`), `cmake\`, `ninja\` and `zig-windows.cmake`. Set
   `TDO_NO_BUNDLED_TOOLCHAIN=1` to skip it.
2. Visual Studio / Build Tools, found through `vswhere.exe`.
3. `cmake` on `PATH`.

## CLI

```
"3DO to PC CLI" inspect  game.iso
"3DO to PC CLI" convert  game.iso out\ [--name N] [--hints interp_hits.txt] [--cover pic.png] [--no-build] [--debug]
"3DO to PC CLI" cover    game.iso cover.png
"3DO to PC CLI" unpack   game.7z folder\
"3DO to PC CLI" version
"3DO to PC CLI" toolchain
```
`game.iso` can be any disc the converter reads ([Disc formats](#disc-formats)), packed ones included.
To re-convert a game after updating 3DO to PC, convert its own `data` folder into the same
folder: `"3DO to PC CLI" convert out\data out\ --name N` (add `--disc out\data_disc2` and so
on for multi-disc games). The game files are reused in place, not copied again.
Converted game flags: `--interp` (interpreter only), `--trace` (log HLE calls), `--headless`.
Each run writes `tdort.log`. Every unimplemented SWI or folio call is logged
once with its arguments, so the log is the to-do list for that game.

## Playing: keyboard and controller

| 3DO button | Keyboard |
|---|---|
| D-pad | Arrow keys |
| A / B / C | Z / X / C |
| L / R | A / S |
| Play/Pause (Start) | Enter |
| X (Stop) | Backspace |
| Next disc | F4 |
| Pause menu | Esc (controller: Back + Start) |

An Xbox controller works too (XInput): D-pad or left stick, A / B / X for 3DO A / B / C,
LB / RB for L / R, Start for Play and Back for Stop.

Press **F2** in the game window to see the mapping in use on screen (keyboard and controller
side by side); press F2 again to hide it.

**Changing the buttons:** in the launcher, **Buttons…** (every game, or the selected game
only: click a box, press the key or controller button). In a game, **Shift+F2** asks for each 3DO button in turn: press a key or a
controller button for it; only the kind you press changes (Esc keeps it, Delete clears the key,
F2 stops). Then Enter saves it
for every game (`%APPDATA%\3DO to PC\controls.cfg`), G for this game only (`controls.cfg`
next to its `.exe`, which wins), D goes back to the standard buttons. One key and one controller
button per 3DO button; the triggers, Y and the stick clicks can be used; the left stick is always
the D-pad and F1-F12 / Esc stay the window's keys. The file is plain text (`key.A=0x5A`,
`pad.A=A`); delete it for the standard buttons.

### Pause menu and continuing later

**Esc**, or **Back+Start** together on the controller, pauses the game and shows a menu with
everything the F-keys do: Resume, Save / Load state (left/right picks the slot, which shows
when it was saved), Change buttons, Fullscreen, Picture shape, Look, Detail, Next disc and
Quit. Keyboard: arrows, Enter / Space, Esc. Controller: D-pad or stick, A, B. The game's time
stands still while the menu (or Shift+F2) is up.

Closing a game (Quit, or the window's close button) saves where it is as
`savestates\resume.state`, except in its first five seconds, after a crash or when the game
ended itself. The launcher's **Play** then offers **Continue** or **Start over**; `<game>.exe
--resume` continues by hand. A place from another conversion is refused and the game starts
over. `TDORT_OLD_QUIT=1`: closing saves nothing.

**Fast-forward and rewind:** hold **Tab** (or the controller's right trigger) to run at 3×
speed, without sound; hold **R** (or the left trigger) to go back in time, about five times
faster than it went forward, up to the last 20 seconds (`TDORT_REWIND_SECONDS`, 0 = off;
it keeps a snapshot of the machine every quarter second, packed to about 1 MB by leaving out
runs of zero bytes, so 20 seconds take about 100 MB of memory). A key or trigger
given to a 3DO button in `controls.cfg` is that button instead.

Rewind and save states (version 13) keep everything the OS replacement holds for a game.
Version 11 left out each screen's display averaging (below): Road Rash turns it on once at
start, so its movies came back with their dither after a load. States from version 10 on
still load after an update: the parts added since are skipped and keep what this run of the
game set (Road Rash sets its averaging at start, so it is right again). Older ones can't be
loaded. `TDORT_OLD_STATE_VERSIONS=1`: only states of this version load.
Version 10 still left out each event listener's settings (focus listener or observer, queue
size, dropped events, the focus it was told about): after a rewind Killing Time's player kept
spinning, the turn button's release never reaching the game.
Version 9 left out the items each task had opened, which the graphics folio checks before a
task may draw: Road Rash rewound and then stopped, its Renderer thread refused DrawCels and
DisplayScreen ("not owned or opened") and the game waiting for a picture that never came. It
also left out each screen's colours (SetScreenColor tables, background, PAL mode), the screen
groups added, the last screen shown, the CD drive's timing and a short-delay remainder. A
state saved by an older version isn't loaded (the game starts from its beginning, as after
any change of the save format).

**Player 2:** a second controller is the 3DO's second control pad, with the same buttons as
player 1's controller; the game is told there are two pads (`EB_DescribePods`) and each pad's
events carry its own pod number, as on a console with two pads chained. With the second
controller plugged in and untouched, games run exactly as with one (Slam 'n Jam: the same
picture every frame). `TDORT_OLD_ONE_PAD=1`: never a second pad.

**In the background:** a game pauses while another window has the focus (pause menu: *In the
background: pause / keep running*; `TDORT_OLD_BACKGROUND=1` always keeps running), and the
pause menu has a **Volume** setting (both kept in `display.cfg`). **Smoothing** (pause menu,
kept there too) turns off the smoothing of movies, video and the console's display blending
(below), for players who prefer sharp pixels everywhere.
**60 fps** (pause menu, for a game with a 60 fps patch; kept for that game) gives it a
higher frame rate with a faster console: see [Patches and cheats](#patches-and-cheats-patchescfg).

**Save slot pictures:** each save state also keeps a small picture (`slotN.thumb`), shown
beside Save / Load state in the pause menu.

### HD texture packs

> **Experimental.** HD texture packs are new and tried mostly on Escape from Monster Manor.
> Other games may have pictures that aren't found, or replacements that look out of place.
> The pause menu's **HD textures** switches a pack off at any time, and at Detail 1× a game
> is always as on the console. Reports are welcome.

A pack replaces a game's pictures (walls, sprites, menus) with finer ones, drawn at the F12
detail level (2× to 4×); at 1× the game is as on the console. Everything a game draws with
the cel engine can be replaced; movies and pictures a game makes pixel by pixel with the CPU
can't.

**The easy way: the launcher.** Right-click a game → **HD textures…** → **Make an HD texture
pack**. One button does it all, with a progress bar and Stop:

1. A game an older 3DO to PC made is **updated** first (it couldn't show a pack; saves kept).
2. The game's pictures are **read from its disc files** (`3DO to PC CLI textures`, below).
3. Each is **upscaled** 4× into the pack: *Detailed* (Real-ESRGAN x4plus: walls, photos,
   painted art; the default), *Drawn art* (Real-ESRGAN x4plus-anime), *Fast*
   (realesr-animevideov3), on the graphics card through Vulkan; or *Smooth* (bicubic, no
   graphics card needed) and *Pixel-doubled* (looks like no pack: a check). Transparent parts
   stay transparent. Letters and dots (smaller than 16×16) are left as they are.

Then **Play now** (a tick sets Detail 4× for you). Some pictures are only made while the game
runs: **Play and collect more** saves each new one the game shows, and the button then
upscales the new ones. When the game's files gave only a few pictures (fewer than 100, and
fewer than 100 collected: Gex keeps its art in its own format and gives 6), the result says
so and points to **Play and collect more**. *More options*: the style, redoing the pack, upscaling letters too,
each picture with the game's version beside the pack's, **Delete the pack** (the pictures
found stay).

The upscaler is Real-ESRGAN ncnn Vulkan (MIT; its models BSD-3-Clause, from the official
Real-ESRGAN v0.2.5.0 release; `upscaler\NOTICES.txt`), built from source with ncnn 20261020
by `.github/workflows/upscaler.yml` (`tools/upscaler/`: a processor path, reads kept inside
the pictures) and published once as this project's pre-release `upscaler-ncnn-20261020-3`.
`tools\hd\Get-Upscaler.ps1` puts the program and the models in `dist\upscaler` when
Build-App.bat runs (two pinned downloads, checked by SHA-256), so the installer has them and
nothing is downloaded on the PC it's installed on. Without a graphics card that has Vulkan, the AI styles fall back to Smooth
and say so.

Each AI result is checked against the picture it was made from (averaged back down, it must be
within 20 levels; good upscales measured 0-11). On some graphics cards and drivers the upscaler
gives solid black or coloured noise (Road Rash and The Need for Speed on one PC: 80-147 levels
off). The cause seen so far is the graphics driver dropping the upscaler partway through
("vkQueueSubmit failed -4", device lost, on an RTX 5080: 79 pictures came out right, the
other 6005 of that run black; retrying made the card cut out until the PC was restarted). So
the pictures go in batches of 64 with small tiles (`-t 128 -j 1:1:1`), and at the first sign
of a lost device the upscaler is stopped at once, nothing more is sent to the graphics card,
the rest is enlarged smoothly, and the AI upscaler stays off on that PC
(`%APPDATA%\3DO to PC\upscaler-off.txt`) until it's turned back on under *More options*.
Results that are off for other reasons are enlarged smoothly too, with a note saying so.

The AI can also run **on the processor**, without the graphics card at all: *More options* →
"Run the AI on the processor", and automatically on a PC whose graphics driver crashed (the
rest of that run goes on with the processor too). It's the same network and model, run by
ncnn on the CPU (`-g -1`, all cores): the official Real-ESRGAN build has no processor path,
so 3DO to PC builds its own (tools/upscaler/, below) with one put back, written after
realsr-ncnn-vulkan's. On 2 cores, *Fast* did about 115,000 pixels a second and *Detailed*
about 3,200; results within 0.6-3.5 levels of the pictures, like the graphics card's. A pack made before this check is
repaired the next time the button is pressed: broken pictures are taken out and made again
(`textures\checked.txt` lists the pictures already checked). `textures\upscaler.log` keeps the
upscaler's output and which pictures were broken.

**By hand:**

1. **Collect** the pictures into `textures\dump` next to the game's `.exe`:
   - `"3DO to PC CLI" textures <game folder>` reads the disc files: the standard cel files
     (CCB/PLUT/PDAT chunks, ANIM frames), Escape from Monster Manor's `.loaf` wall files, and
     stream files (a 3DO DataStreamer file: its objects are put back together from their
     JOIN pieces and read like the rest, plus Killing Time's `CARY` texture sets).
     Monster Manor: 140 files, 591 pictures in 1.5 seconds. Killing Time: 2,724 pictures
     (walls, floors, monsters, items) from its 670 MB `ZStream` in 4 seconds, where 8 were
     found before; its HUD text is built while playing, and its actors are video (below).
   - and/or play with that folder there (or `TDORT_DUMP_TEXTURES=1`): each new picture the
     game draws is saved once, as `<fingerprint>.png`.
2. **Make the pack:** put a replacement with the same name in `textures\` (any size; it
   covers the whole picture; transparency kept), with the `.plut` and `.rows` files beside
   it copied too. `tools\hd\upscale_textures.py` makes a pack from a dump with an AI
   upscaler (OpenCV's EDSR, on the CPU, about 2 seconds a picture).
3. **Play** at Detail 2× or more. The pause menu's **HD textures** turns the pack off and on,
   to compare. `tdort.log` says whether a pack was found, and at the end how many cels were
   drawn from it.

How a picture is found. Its name is a fingerprint of the cel's pixel data and format (not its
colours), the same whether it was read from a file or caught while drawing. The `.plut` file
keeps the colours the picture was saved with: a game that draws the same picture darker or
tinted (Monster Manor shades walls by distance) gets the replacement shaded the same way;
other colours are another picture (saved as `<fingerprint+colours>.png`). The `.rows` file
keeps a fingerprint of each row: a game that draws only part of a picture (Monster Manor's
walls cut off at a door) gets that part of the replacement.

Each finer pixel takes the replacement's texel at the same place in the picture; the 3DO's
blending (translucent and shaded cels) still applies on top. The nearest texel is used (a
replacement 4× the size, at 4× detail, is about one texel a pixel); `TDORT_HD_BILINEAR=1`
blends four, at about twice the cost. A replacement takes about two thirds of a megabyte of
memory per 512×512 picture, loaded the first time it's drawn.

**Mipmaps.** Each replacement is also kept halved again and again, down to 1×1 (each texel the
average of the opaque ones under it). A cel drawn small, like a wall far down a corridor,
takes its texels from the copy with about one texel per finer pixel; sampling the full
picture there skipped most of its texels, and far walls sparkled as the player moved.
Monster Manor's first corridor at 4× (frames 1400-1419): fine-detail noise down 14% over the
whole screen, the far stone wall calm instead of speckled; pictures drawn near full size are
unchanged. `TDORT_OLD_HD_MIPMAPS=1`: none.

**Pictures a game draws itself.** A movie frame or a picture the game decodes and writes
pixel by pixel isn't a cel, so a pack can't replace it; at 2× detail and up it used to come
through as plain blocks, one per pixel. A big area written at once (at least 3000 pixels,
filling at least half the area they span, not all one colour) is now enlarged smoothly
(Catmull-Rom bicubic, across then down, on up to 4 cores: about 10 ms on one core for a full
screen at 4×); small writes (text, dots) stay sharp. Only the pixels the game changed are
redone, so finer cel drawing beside them stays. `tdort.log` says how often it happened.
A screen the game writes with no cels drawn at all (Killing Time's intro movies) is
enlarged smoothly the same way while it keeps changing in big areas, and for a second after.
`TDORT_OLD_PIXEL_BLOCKS=1`: blocks always.

**Video actors.** Killing Time's people are video frames drawn as cels: a new picture at the
same address every few frames (the policeman is 96×216, 16-bit). Each frame was saved as a
new picture to collect and listed in `missing.txt`, though a pack can never cover a video.
A cel whose picture changes at the same address at least 4 times, each within half a second
of the last, is now taken as video: it isn't collected or listed. It is drawn in blocks as
before: drawn smoothed (bilinear) it looked blurred. `TDORT_VIDEO_SMOOTH=1`: smoothed at 2×-4×.
`tdort.log` says how many were drawn. `TDORT_OLD_VIDEO_CELS=1`: collected and listed, as before.

**Upscaled video (experimental, off by default).** Upscaled movies flicker and look strange:
the AI upscales each frame on its own, so the detail it makes up changes every frame. So movie
frames are only collected when **Movies too** is ticked in the HD textures window (it writes
`textures\video\collect.txt`; unticking deletes that file, and the frames already collected
stay). Delete `textures\video` to go back to plain movies. With it on, while collecting each video frame
is saved once to `textures\video\dump\<fingerprint>.png`, apart from the pictures. The
launcher's **Make an HD texture pack** upscales them with the chosen style into
`textures\video\`, and at 2×-4× a frame found there is drawn from it (the game's own
translucency and shading still apply on top); one not there is drawn as before. Only the
last 64 frames are kept loaded. A film the game writes onto the screen itself, with no cels
(Killing Time's intro), is kept as whole screens: while it plays (a big change to the screen,
as for the smooth enlarging), each screen is saved to `textures\video\screen\dump\`, the
launcher upscales them into `textures\video\screen\`, and a screen found there is shown
as it is. Killing Time's films (actors and intro) are compressed in its own formats, so the
frames come from playing (each scene once), not from the disc. `tdort.log` counts the
frames saved and drawn. `TDORT_OLD_VIDEO_PACK=1`: no video frames saved or drawn.

**Crash 'n Burn's movies, from the disc.** Its films live in `BIGFILE` (129 movies, plus
`EXTRA.0`-`EXTRA.2`) in Crystal Dynamics' own block codec. With **Movies too** ticked, the
texture collector (**Collect pictures** / **Make an HD texture pack**) decodes all of them, no playing needed: the
128×96 racer and track movies go to `textures\video\dump\` named as the game's video cels
are, and the 256×144 intro scenes to `textures\video\screen\dump\` as the screens the game
shows (drawn on black at the same place). About 22,400 distinct frames, 390 MB of PNGs before
upscaling. The decoder is our own, written from the game's code (its `FMV_DecompressFrame`);
checked by playing: every intro screen (377 of 377) and racer frame (1036 of 1036) shown was
found in the collected set.

**Display averaging.** The console's display can blend each pixel with its neighbours across
and down (EnableHAvg / EnableVAvg). Road Rash turns both on, and its movies are dithered for
it: the calls were ignored, so at 2×-4× the dither came through as a grid of blocks. Each
screen's setting is now kept, and a picture the game writes itself is blended 1-2-1 that way
before it is enlarged smoothly, as on the console. Cel drawing at 2×-4× is not blended (it
is already drawn finer). At 1× the whole picture is blended, as the console's display does it.
`TDORT_OLD_DISPLAY_AVG=1`: the calls are ignored, as before.

**Outlines.** A sprite's transparency is upscaled by the AI too, as a black-and-white picture
(always with Fast: a mask needs no more), so its edge follows the shape instead of the original
pixels' steps.

**One picture at a time.** Under *More options*, with a picture picked in the list: redo it in
another style (Drawn for a cartoon, say), **Edit it…** in your image editor (the game uses the
saved file next time it starts), or **Use the game's own** to take it out of the pack. After a
game has run with a pack, `textures\missing.txt` lists the pictures (16×16 and up) it drew
without a replacement, most drawn first; the list shows them with • at the top, and the
status line says how many weren't collected. Choosing a style for each picture automatically
was tried and left out: on Monster Manor no simple measure told drawn art from painted.

**How long it takes.** While upscaling, the window estimates the time left. Detailed on the
processor is slow (about 10 seconds a full-screen picture on the PC it was tried on); Stop keeps what's
done and the button goes on from there. Storing the network's numbers at half precision made
no difference on the processor (bf16: 18% faster, only on processors with AVX512-BF16).

**Repeating textures.** Walls and floors repeat one picture side by side, and an upscaler
treats a picture's edges as edges, so a seam could show where copies meet. The launcher (and
`upscale_textures.py`) wraps a picture that repeats around itself, 16 pixels of its far side
on each side, before upscaling, and cuts that back off afterwards. A picture repeats across
when it has no transparency and the jump from its last column to its first is no bigger than
the biggest jump between neighbouring columns inside it (the same down). Monster Manor: its
stone walls both ways and its bookshelves across; the full-screen pictures and the door in
its frame not. With Real-ESRGAN (Detailed) a bookshelf's seam went from 16 times a normal
neighbouring step to 5.7, and the stone walls lost the blurred band along their seams.

Escape from Monster Manor (the prototype): the disc files give 591 pictures, which cover every
picture bigger than 9×9 the game draws on a walk of the first floor (stone, wood and bookshelf
walls, the window, cobwebs, the reaper, the gun, the title art); only letters and dots are
caught by playing. Upscaled 4× with EDSR, the stone and wood show grain instead of blocks. At
4× detail on a 2-core PC a frame took 12 ms with the pack, 6 ms without. A pack of each
picture just enlarged pixel for pixel draws the same picture as no pack (apart from texel
edges with bilinear), which checks the mapping. Packs made from your discs are the game's art:
keep them to yourself.

### Patches and cheats (`patches.cfg`)

A text file next to the game (beside `data`) can change the game's memory: patches (a fix,
or a widescreen or frame-rate change worked out for that game) and cheats (a value held every
frame). Each `[section]` is one:

```
[Infinite lives]
on=1                        # 0: kept in the file but not used
frame=600                   # from this frame on (default 1, once the game has started)
every=1                     # write again every frame (a cheat holding a value)
expect=0012AB40 E3A00003    # bytes that must be there first, else the patch is left out
write=0012AB40 E3A00009     # bytes to write (hex), at a hex address
```

`expect` keeps a patch made for one release of a disc off another. Patched code runs through
the interpreter where it no longer matches the translation. `tdort.log` says which patches
were applied or left out.

**60 fps.** A section with `fps60=1` belongs to the pause menu's **60 fps** switch instead of
`on=`: it is applied while the switch is on and undone (its `expect` bytes written back, so
each write needs one) while it is off, also after loading a save state made either way. The
switch also runs the console up to four times faster (four times the CPU clocks a frame, so
the cel engine's drawing takes a quarter of the time), while the clock the game reads (timers,
`SampleSystemTime`) keeps real time. The PC has to draw up to three times as many pictures at
the chosen resolution, so in a window the speed-up follows the PC: when its frames come close
to a screen refresh it backs off, down to the console's own speed, and climbs again when
there is room. The game keeps its pace and only draws fewer pictures meanwhile (no slowdown);
`tdort.log` says every 10 seconds how fast the console ran and how long the PC's frames took. The switch shows only for a game with a 60 fps patch, is
off by default and is kept for that game (`fps60.cfg` next to it). `boost=N` in a 60 fps
section sets how many times faster the console runs with the switch on (1-16, default 4); a
section can have no writes at all when the game needs only the speed.

**Trying the switch on another game.** In the launcher, right-click the game and tick
**60 fps (experimental)**: it adds a speed-only section to the game's `patches.cfg` (named
`[60 fps (experimental)]`) and turns the switch on; untick it to remove the section. The
first time, the launcher explains that some games count movement per picture and play too
fast (PO'ed). Every game shows the same item, off until the player ticks it: for a game
whose converter already added a 60 fps patch, ticking turns that patch's switch on and
unticking turns it off (the patch stays). The pause menu's item reads **60 fps
(experimental)** too. By hand, add this to the game's `patches.cfg` (make the file if there
is none):

```
[60 fps test]
fps60=1
boost=6
```

The pause menu then has the 60 fps switch, and every 10 seconds `tdort.log` says how many
new pictures a second the game drew and whether the switch was on (`pictures, frames ...: 23.4
new a second, 60 fps off`). Play a while with it off, then on: if the number goes up and the
game still plays at its own speed (walking, turning, timers), the game needs only the speed;
if it stays the same, its code holds the picture rate and needs a patch worked out. The
converter adds the
patches it knows to a game's `patches.cfg` when the program holds the bytes they expect:

| Game | Patch | Result |
|---|---|---|
| Crash 'n Burn | 60 fps races | races draw every refresh (60 a second, 20 on the console); the physics follow elapsed time, so the race is not faster |
| Demolition Man | 60 fps | no code change, `boost=6`: about 52 pictures a second; a user found it plays well |
| Captain Quazar | 60 fps | no code change, `boost=6`: 58-60 pictures a second; a user found it plays well |
| Wolfenstein 3D | 60 fps | no code change, `boost=6`: about 50 pictures a second in play; a user found it plays well, turning included |
| Return Fire | 60 fps | no code change, `boost=6`: 60 pictures a second in play; a user found it plays well |
| BattleSport | 60 fps | no code change, `boost=6`: 60 pictures a second in a match; a user found it plays normally |
| Road Rash | 60 fps | no code change, `boost=6`: 60 pictures a second in a race (about 11 on the console); the race keeps its own clock, and a user found it plays at normal speed |
| Killing Time | 60 fps | no code change, `boost=6`: 60 pictures a second (about 11 on the console, 30 at the usual x4); it moves and turns by elapsed time, so the speed stays the same (turning measured about 17% quicker than at 11 a second, which loses some time each picture) |

### Save states

| Key | Does |
|---|---|
| F5 | Save the game exactly where it is, into the current slot |
| F6 | Load the current slot |
| F3 | Choose the slot (1 to 9; the message shows which) |

A save state is the whole machine at that moment (memory, the game's tasks, open files,
sound, timers), so it works in any game at any point, not only where the game lets you save.
States are files in a `savestates` folder next to the game (`slot1.state` ... `slot9.state`,
about 4 MB each). A state only loads into the same converted game: after re-converting a
game, older states are refused ("made by another game or conversion") because the
translated code may differ. The game's own saves (NVRAM) are separate and still work as before.
For testing without a window: `TDORT_STATE_SAVE=<frame>:<slot>` and `TDORT_STATE_LOAD=<frame>:<slot>`.

### Display options (change them while playing)

| Key | Does |
|---|---|
| F1 | Shows the keys (display and save states) on screen |
| F2 | Shows the button mapping (keyboard and controller); F2 again hides it |
| F4 | Puts the next disc of a multi-disc game in the drive |
| F10 | Screenshot: saves the game picture (320x240 times the F12 detail level) as a PNG in a `screenshots` folder next to the game's .exe, named after the game with the date and time |
| F7 | Window size: 2x, 3x, 4x, 5x, 6x (640x480 up to 1920x1440; limited to what fits the screen) |
| F8 | Picture shape: **4:3** (black bars), **Pixel perfect** (4:3 at a whole-number size, so every pixel is the same size), **Stretch** to the window |
| F9 | Look: **Sharp** pixels, **Smooth** (filtered), **Scanlines** (CRT-style dark lines; best at 3x or more), **Sharp smooth** (crisp pixels that don't shimmer at sizes between whole multiples), **CRT** (curved glass, glowing scanlines, a phosphor mask, darker corners; the last two need Direct3D 11, else they show as Smooth / Scanlines) |
| F11 or Alt+Enter | Fullscreen on and off (a borderless window over the whole monitor, so switching is instant) |
| Ctrl+F | Frame counter (top right): frames per second the window shows, how many times a second the game's picture actually changed, and the milliseconds each frame took to make (average, worst, and the budget, 16.7 at 60 Hz), then D3D11 or GDI (how the window is drawn). Over budget means the game slows down and the sound can click |
| F12 | Detail: draws the game at 1x, 2x, 3x or 4x the 3DO's resolution (320x240 up to 1280x960). 3D games, and sprites that turn or shrink, get smooth edges and the full detail of far-away textures. 1x is the picture exactly as on the console. Default 2x |

A short message in a rounded panel at the top left confirms each change (F1 lists every key). The settings are kept in
`%APPDATA%\3DO to PC\display.cfg` and apply to every converted game; delete the file to go
back to the defaults (3x window, 4:3, sharp, 2x detail). You can also drag the window to any size: the
picture keeps its shape.

**How the detail setting works.** The game still draws into its own 320x240 screens exactly
as on the console, so it behaves the same at every level. Each cel is also drawn a second
time into a finer copy of the screen, and that copy is what you see. Pixels the game writes
itself (movies, screen clears, some text) are copied into the finer picture as they are, so
full-motion video and hand-drawn screens look the same as at 1x. The textures themselves are
not changed: a wall close to the camera still shows its original texels. The finer
picture is drawn by worker threads on your other CPU cores while the game runs on, so the
game's own thread does little extra work; on a PC with few cores, 3x and 4x can still slow a
game down (and then the sound clicks, since frames come late). Go back to 2x or 1x if that
happens. With **Sharp** look and a window size that is not a multiple of the detail level, pixel
edges can look uneven; **Smooth** (F9) or a matching size (F7) avoids that.

## Diagnosis report

Every run writes **`tdort_report.txt`** next to the game's `.exe` when it ends (window
closed, frame limit, exit or crash). Its first line is a **VERDICT**:

| Verdict | Meaning |
|---|---|
| `RUNNING` | the picture was still changing at the end |
| `WAITING FOR INPUT?` | the picture stopped changing but the game is still reading the controller (usually a menu) |
| `BLACK SCREEN` | the screen has been black for a while, though the game is still reading the controller (after Quit was chosen, or a fault) |
| `STALLED` | the picture stopped changing; names the main thread that is stuck and what it waits for, or, if none is, what each long-waiting thread waits for |
| `DEADLOCK` | every thread is waiting and nothing can wake them (a thread waiting on a controller port counts as wakeable: a button press wakes it) |
| `CRASH` | the reason, address and thread |
| `EXITED` | the game ended itself |

What a thread waits for is spelled out: a message port and how many messages are unread,
an audio cue, a timer or I/O completion, a signal from another thread, or the reply to a
message (and whether that message is still queued or another thread took it without
replying). Below the verdict come every thread's state and last ten OS calls, ports with
unread messages, the last disc reads (file, block, destination address), free memory, and
the problems the log reported (files not found, out of memory, unsupported calls). When a
game overwrites its own code, `tdort.log` says who wrote it: game code near an address, or
an OS call such as a disc read. Most stalls can be explained from this file alone, without the
game's disc.

## Debugging a converted game

`tdort.log` (next to the game's .exe) records the first OS calls, every unimplemented call,
a task status line every 2 s (each task's state, pending/waited signals and a stack
backtrace), crash reports, the diagnosis verdict, and at exit the most-called OS functions.

Converted game flags: `--headless` (no window), `--trace` (log every OS call and task
switch), `--interp` (interpreter only).

Environment variables:

| Variable | Effect |
|---|---|
| `TDORT_FRAMES=n` | headless: stop after n frames (default 600) |
| `TDORT_SNAP=300,600` | headless: save `snap_<frame>.bmp` of the screen at those frames |
| `TDORT_PRESS=1900-1906:P,2100:A` | headless: hold buttons on frame ranges (U D L R A B C P=Play X=Stop l r); `@file` reads them from a file, one or more a line, `#` comments |
| `TDORT_AUTO_RESUME=1` | batch tests: when the picture freezes right after a Play/Pause press (a pause screen), press Play/Pause once more; logged as `test input:` |
| `TDORT_RECORD_INPUT=file` | write the buttons held on each frame to that file in the `TDORT_PRESS` format, to replay later (the Compare tab uses it); loading a save state ends the recording |
| `TDORT_WAV=file.wav` | headless: record the sound |
| `TDORT_RECORD=dir` | headless: record a hash and thumbnail of every frame, the sound and the `TDORT_SNAP` pictures into that folder, for `tools/reference/compare.py` |
| `TDORT_AUDIO_LIST=1` | name each kind of sound instrument the game creates, and how it is played, on the console window (an "effect" is passed through as is) |
| `TDORT_RECORD_VIDEO=file` | headless: write every frame as raw 24-bit RGB (a named pipe into ffmpeg makes a video) |
| `TDORT_TRACE_ALL=1` | with `--trace`: also log repeated identical calls |
| `TDORT_TRACE_READS=1` | log every file read |
| `TDORT_MEM_TRACE=1` | log allocations and frees of 1 KB and more (`=all`: every size) |
| `TDORT_WATCH=2AFA64` | log when that memory word changes (checked at each OS call); in code, also who first wrote over it |
| `TDORT_BREAK=3C6C8,2C27C` | log the frame, the registers and 8 words at the stack each time code reaches one of those addresses |
| `TDORT_BREAK_DUMP=2ABE20` | with `TDORT_BREAK`, also log 32 words at that address (or `r4`: at the address in that register) |
| `TDORT_NULLREAD=1` | when a disc read goes to address 0, log the caller chain |
| `TDORT_DUMP_SWITCH=<thread>` | log that thread's frame pointer and saved frame each time it resumes |
| `TDORT_DUMPMEM=frame:addr:len` | write guest memory to `mem_<frame>.bin` |
| `TDORT_SLEEP_TRACE=1` | log audio-clock sleeps and the tags of `CreateSample`/`SetAudioItemInfo` |
| `TDORT_AUDIO_STATUS=1` | keep the status line going past 60 s, with the active voices |
| `TDORT_SPEED_TRACE=1` | every 2 s: how many frames used all the CPU, and the average CPU load |
| `TDORT_TIMING=old` | old speed model: one clock per instruction and free drawing (games get about twice the CPU) |
| `TDORT_OS_RESERVE_KB=128` | DRAM left out of the free memory games are told about (default 128) |
| `TDORT_OLD_LOADWAIT=1` | `LoadSample` reads the disc instantly instead of waiting for the drive |
| `TDORT_OLD_STREAM_DECODE=1` | each streamed SDX2/ADPCM buffer starts its decoder from zero |
| `TDORT_OLD_MATH=1` | `multiply.dsp` and the other arithmetic instruments add their inputs, as before |
| `TDORT_PRE0_BGND=1` | a cel's preamble BGND bit also keeps its 000 pixels opaque (old behaviour) |
| `TDORT_OLD_DEFINE_SAMPLE=1` | `DefineSampleHere` plays the sound from the file image instead of a copy (`=2`: copy into the OS's memory, not the game's allocator) |
| `TDORT_OLD_BADSWI=1` | an SWI naming no folio (16 or more) returns 0 in r0 instead of being ignored |
| `TDORT_OLD_WHERE_FRAMES=1` | `WhereAttachment` returns sample frames instead of a byte offset |
| `TDORT_NO_VDL_CLUT=1` | colour words in a display list (VDL) are ignored; the standard ramp is used |
| `TDORT_OLD_FB_MSB=1` | the cel engine leaves frame-buffer bit 15 clear instead of writing the pixel's P bit |
| `TDORT_OLD_WHERE_ENDED=1` | sound: a sample played to its end stays at its end for `WhereAttachment`, not on the console's block of silence (Insector War hangs on its character selection) |
| `TDORT_OLD_VOICE_START=1` | sound: a second voice of the same sample, made after the first one started, begins at the same moment, not 4 ms later (MegaRace's speech too loud and without its slight echo) |
| `TDORT_OLD_CONNECT_NAME=1` | sound: a connection is made even when the sound program has no port of that name (Jurassic Park Interactive's films 3.7 dB too loud) |
| `TDORT_OLD_CONNECT_ADD=1` | sound: two sources connected to one input add up, instead of the second replacing the first (Flopon World 4 dB too loud) |
| `TDORT_OLD_BLACK_SCREEN=1` | diagnosis: a black screen counts as waiting for a button |
| `TDORT_OLD_REBOOT=1` | a program that restarts the console closes the game instead (the European 3DO Interactive Sampler's Orion Off-Road demo) |
| `TDORT_OLD_PROTECTION=1` | a program started by the main program can write over the main program's code through a null pointer (the European 3DO Interactive Sampler crashes) |
| `TDORT_OLD_SEM_END=1` | a semaphore stays locked when the task holding it ends (PaTaank stops for good) |
| `TDORT_OLD_OWNER_FIELD=1` | SetItemOwner leaves the owner written in the item's own structure as it was (Samurai Shodown ends after the second fight) |
| `TDORT_OLD_DEAD_TASKS=1` | the structures of ended tasks keep their memory when it runs out (Sample This! crashes after a few films) |
| `TDORT_OLD_ABORT_TIME=1` | a cancelled disc read still takes the drive's time (Woody Woodpecker's cartoon freezes after some minutes) |
| `TDORT_OLD_UNLOAD=1` | sound: unloading an instrument leaves its attached sounds and envelopes and the instruments made from it (MegaRace runs out of memory after about ten films) |
| `TDORT_OLD_NAME_LEAK=1` | names of deleted items and program arguments are never given back (Gateway to English stops about 9 minutes in) |
| `TDORT_OLD_STACK_TAG=1` | threads' stacks left behind by an older C library are not reclaimed when memory runs out (F1GP quits after a few minutes) |
| `TDORT_OLD_ITEM_PAGES=1` | the system's structures (threads, messages, ...) are put in the game's free memory instead of pages of their own (Super Street Fighter II Turbo crashes about 6 minutes into its demo loop) |
| `TDORT_OLD_ALLOC_LOW=1` | large allocations take the lowest free block instead of preferring memory above 512 KB |
| `TDORT_OLD_CUE_SIGNALS=1` | a deleted audio cue keeps its signal bit allocated (old behaviour) |
| `TDORT_OLD_PRI_CAP=1` | a thread more than 15 above its creator's priority is capped even when the priority is valid (10-199) |
| `TDORT_LOG_MSGDATA=1` | logs every `SendMsg` (with the first data words) and `ReplyMsg` (debugging) |
| `TDORT_OLD_IO_MSG=1` | an I/O completion message is a plain message with result io_Error, whatever OS the disc was made with |
| `TDORT_OLD_ITEM_NUMBERS=1` | game items are numbered right after the runtime's own (they start at 64 otherwise) |
| `TDORT_OLD_SEMAPHORE=1` | `UnlockSemaphore` frees the semaphore and lets the waiters retry instead of giving it to the first waiter |
| `TDORT_OLD_HELD_BUTTONS=1` | a new event listener's update frames include buttons that were already held when it started |
| `TDORT_OLD_CONTROLMEM_SCREENS=1` | a screen group still frees a frame buffer its task gave to another task with `ControlMem` |
| `TDORT_OLD_WAIT_ANY=1` | `WaitSignal` on signals the task never allocated waits instead of failing at once |
| `TDORT_OLD_NVRAM_ROOT=1` | "/NVRAM" (without a file name) is the disc's root, as before |
| `TDORT_OLD_CARET=1` | "^" in a path goes one folder up instead of to the disc's root |
| `TDORT_OLD_SETVDL=1` | `SetVDL` returns 0 for a screen that has no custom VDL yet (instead of the item for its own VDL) |
| `TDORT_OLD_PROGLOAD=1` | LoadProgram finishes at once instead of taking the drive's time (the loader and the new program both wait for the read) |
| `TDORT_OLD_NVRAM_BLOCKS=1` | NVRAM files are listed with 2048-byte blocks (by ReadDirectory) instead of 1-byte blocks |
| `TDORT_OLD_PACKED_SKIPX=1` | Packed cels ignore PRE0's skip count (draw every pixel of a row, from the cel's position) |
| `TDORT_OLD_SCREEN_ITEM_DELETE=1` | DeleteItem of a screen group or screen also deletes its screens and bitmaps (the console does that only in DeleteScreenGroup) |
| `TDORT_OLD_SCREEN_VDL=1` | CreateScreenGroup gives screens no VDL item (one is made when SetVDL asks) |
| `TDORT_OLD_IO_OWNER=1` | any task may send any IOReq (the console refuses one the task doesn't own, NOTOWNER) |
| `TDORT_OLD_REPLY_QUEUED=1` | ReplyMsg replies to a message still waiting on a port (the console refuses it, BADPRIV, and leaves it untouched) |
| `TDORT_OLD_ERROR_CODES=1` | kernel errors are the runtime's old generic codes (0x810101xx) instead of the console's (BADITEM 0xD57B9001, NOTOWNER 0xD57B9012, ...) |
| `TDORT_OLD_MSG_RULES=1` | message calls skip the console's checks: sending a message another task holds or one still on a port, GetMsg/WaitPort on another task's port, GetThisMsg rules, CreateMsg's reply port; deleting a message or port no longer cleans up |
| `TDORT_OLD_SIGNAL_RULES=1` | AllocSignal returns an error when none is left and gives out any bit; FreeSignal and SendSignal accept any bits; SendSignal(0) is not the caller |
| `TDORT_OLD_IO_RULES=1` | SendIO/DoIO restart a request still in progress and accept unknown ioi_Flags (the console refuses both) |
| `TDORT_OLD_ITEM_RULES=1` | any task may change any item's owner or priority; UnlockSemaphore by a task not holding it returns 0; LockSemaphore takes any wait argument |
| `TDORT_OLD_CUE_ALLOC=1` | an audio cue gets its signal the first time it fires, from the top bit down (the console gives the creating task's lowest free bit when the cue is made) |
| `TDORT_OLD_GFX_RULES=1` | graphics calls skip the console's checks: drawing into, displaying or changing a screen or bitmap the task neither owns nor opened; Add/RemoveScreenGroup always succeed; pixels are bounded by the whole bitmap rather than the clip window; SetCEControl stores nothing |
| `TDORT_OLD_GFX_PRIMS=1` | FillRect plots the rectangle directly instead of drawing it as a cel, as the console does (a rectangle given right to left drew nothing) |
| `TDORT_OLD_STREAM_WAIT=1` | disk stream reads (ReadDiskStream) take no time, as before, instead of waiting for the drive |
| `TDORT_FPS60=1` / `=0` | the 60 fps switch on or off, whatever the pause menu says (tests) |
| `TDORT_FPS60_BOOST=4` | how many times faster the console runs with the 60 fps switch (1-16; default: the patch's `boost=`, else 4) |
| `TDORT_OLD_MONO_DATA=1` | a mono player (`dcsqxdmono`...) reads a sample declared stereo as stereo (Alone in the Dark's narrator then speaks twice too fast) |
| `TDORT_OLD_NO_MODULE_HINTS=1` | `interp_hits.txt` lists only the LaunchMe's interpreted spots, not those of the programs it loads |
| `TDORT_OLD_FOREIGN_FREE=1` | FreeMem of another program's memory frees it (Blade Force's movie player then frees the game's buffer, and level 1 crashes) |
| `TDORT_OLD_MSR_SHIFT=1` | the register form of MSR writes the register unshifted (Blade Force's level 1 is then a grey screen) |
| `TDORT_OLD_READ_ORIGIN=1` | a `SetReadAddress` buffer is read from its corner, not from the clip origin (Alone in the Dark then shows a black block over Carnby where furniture is in front of him) |
| `TDORT_OLD_HLE_ITEM_LEAK=1` | an item made in the runtime's own area (the game's memory full) never gives its place back: Road Rash's races then print "HLE heap exhausted" hundreds of times |
| `TDORT_OLD_NO_PICTURE_COUNT=1` | no "pictures ... new a second" lines in `tdort.log` for a game with a 60 fps section (the shown pictures not compared) |
| `TDORT_OLD_FPS60_BOOST=1` | the 60 fps switch always runs the console 4 times faster (a patch's `boost=` ignored; Killing Time then draws 30 a second) |
| `TDORT_FPS60_ADAPT=0` / `=1` | the 60 fps switch's speed-up fixed (as first made) / following the PC's frame time also headless (by default it follows in a window only) |
| `TDORT_OLD_HI_CAP=1` | at most 6 workers draw the finer picture, as before (now one per CPU thread but one, up to 12) |
| `TDORT_OLD_FRAME_THREADS=1` | the finer picture's colour conversion, shrinking and movie smoothing start and join new threads every frame, as before (now helper threads kept for the run) |
| `TDORT_OLD_DUMP_SYNC=1` | collected pictures (and video frames) are compressed and saved on the game's thread, as before (now on a thread of their own) |
| `TDORT_OLD_QUAD_DIVIDE=1` | at 2-4x, a turned or skewed texel's edges worked out with a division per row, as before (the same pixels, slower) |
| `TDO_OLD_NO_KNOWN_PATCHES=1` | (converting) known patches are not added to `patches.cfg`, as before |
| `TDORT_OLD_STREAM_FILE=1` | a disk stream's file field (`st_OpenFile`) is left 0, as before, instead of holding the open file (Theo the Dinosaur's reads then fail) |
| `TDORT_OLD_NO_ACCESS=1` | no stand-in for Access, the OS's dialog server: a game looking for the "access" port doesn't find it, as before |
| `TDORT_OLD_REPORT_NOTES=1` | the diagnosis verdict's "Log problems" also lists missing save files and, for a game waiting for input, failed AllocMem calls |
| `TDORT_OLD_TURNED_RECT=1` | a rectangular cel turned a quarter (rotated 90 degrees, no perspective) costs the cel engine's per-texel time, as before, instead of its pixels |
| `TDORT_OLD_OPEN_WAIT=1` | opening or loading a file takes no drive time beyond its data, as before |
| `TDORT_OLD_DEADLOCK=1` | the diagnosis calls a DEADLOCK even when a thread fell asleep in the last 2 seconds, as before |
| `TDORT_OLD_DIR_END=1` | reading a disc's directories goes on until an entry flagged as the last, as before, instead of stopping at the block's first free byte |
| `TDORT_OLD_SPORT_WAIT=1` | a synchronous SPORT request (DoIO: screen clears and VRAM copies) returns at once, as before, instead of waiting for the next vertical blank |
| `TDORT_OLD_TURNED_FILL=1` | each texel of a cel turned a quarter is drawn row by row with both ends of each span, as before, instead of as an upright rectangle |
| `TDORT_OLD_OPEN_BLOCK=1` | opening a file returns at once, as before, instead of waiting for disc reads already queued on the drive |
| `TDORT_OLD_INS_LOAD=1` | loading an instrument (LoadInstrument, LoadInsTemplate) costs no disc time, as before |
| `TDORT_OLD_PORT_SIGNAL=1` | tasks: a message port's signal stays set after WaitPort or WaitIO slept until its message came (Winning Post's music faded out as soon as it started) |
| `TDORT_OLD_ENV_COPY=1` | sound: an envelope's points are copied when it is made, not read when it starts (Lucienne's Quest: most of the game's music silent) |
| `TDORT_OLD_LOOP_RATIO=1` | sound: a compressed sample's loop points are placed without its compression ratio (Yamada Kamachi Bijutsukan's music played once and stopped) |
| `TDORT_OLD_KNOB_VALUE=1` | sound: a knob's current value is not given to a game that asks (BioFury hangs soon after play begins) |
| `TDORT_OLD_KNOB_RANGE=1` | sound: a mixer's gains and a player's volume take values beyond full level (Space Hulk: effects eight times too loud and distorted) |
| `TDORT_OLD_SAMPLE_INFO=1` | sound: a compressed sample reports a width of 1 byte, and a scanned file only the length scanned (Star Control II: no music after its opening film) |
| `TDORT_OLD_SCAVENGE=1` | sound: ScavengeInstrument makes a new instrument instead of naming one to take over (Dragon Tycoon Edge's MIDI music stops) |
| `TDORT_OLD_LOOP_END=1` | sound: a loop that ends at an odd last byte of an 8-bit sample played as 16-bit is dropped (Paddock Note '95's race music stops) |
| `TDORT_OLD_ZERO_FRAMES=1` | sound: a sound file that says it has 0 frames is silent (MegaRace's effects) |
| `TDORT_OLD_VDL_BACKGROUND=1` | display: a display list's background colours are left out (National/Panasonic Collection: black specks in the gold backgrounds) |
| `TDORT_OLD_VDL_LINES=1` | display: only the first 64 entries of a display list are read, in line pairs (Virtuoso and National/Panasonic Collection: only the top quarter of the screen) |
| `TDORT_OLD_PROGRAM_PRI=1` | tasks: a program started without a priority gets 100, not its starter's (Live! 3DO Magazine CD-ROM 3: Alone in the Dark's demo stays black) |
| `TDORT_OLD_VBL_COUNT=1` | timing: the timer device's vertical blank count is worked out from the clock, not moved on by the blank itself (Slam 'n Jam '95's demo 4% fast) |
| `TDORT_OLD_EVENT_COST=1` | timing: the event broker's messages to the game take no time (Slam 'n Jam '95's demo game a little fast) |
| `TDORT_OLD_LOST_EVENTS=1` | a listener whose queue was full is told the buttons' state at the pad's next change, not as soon as it has room, and the last event of that message has no pad number (Wolfenstein 3D saw a button as held and skipped a menu) |
| `TDORT_OLD_FIRST_UPDATE=1` | a new event listener gets a "control button update" at once, as before, instead of at the pad's first change |
| `TDORT_OLD_QUICK_SENDIO=1` | SendIO with IO_QUICK on a disc read makes the sender sleep until the read ends, as before, instead of letting it run in the background |
| `TDORT_OLD_SAMPLE_BITS=1` | fixedstereosample and the other "...sample" players read data in the sample's own format, as before (a 1-channel buffer then played twice as long) |
| `TDORT_OLD_SOLO_LOAD=1` | a game's disc reads are instant while it has only one task, as before |
| `TDORT_OLD_OPEN_SELF=1` | opening a file also waits for that open's own drive time, as before (each file in a load costs a frame more) |
| `TDORT_OLD_SPORT_BLANK=1` | every synchronous SPORT transfer waits for the next vertical blank, as before (not the blank of the frame it is made in) |
| `TDORT_OLD_AUDIO_RULES=1` | audio calls given a wrong item succeed as before (Release/Stop/Pause/Resume/BendInstrument, Start/Release/StopAttachment), and SignalAtTime / AbortTimerCue / SleepUntilTime take any cue, posted any number of times |
| `TDORT_OLD_CE_CONTROL=1` | draw into every bitmap as with the default CE control word, and ignore the preamble's blue-LSB setting (TLLSB) |
| `TDORT_OLD_DRAWTO=1` | DrawTo draws a plain one-pixel line instead of the console's skewed one-pixel cel |
| `TDORT_OLD_QUAD_CENTRES=1` | rotated, skewed and perspective cels fill only the pixels whose centres they cover, as before (thin ones came out thinner than the console's) |
| `TDORT_OLD_FILE_RULES=1` | file calls as before: no `{this\|that}` alternatives in paths, every failed lookup ER_Fs_NoFile, reads of any length, a read starting past the end of a file fails, CMD_STATUS without driver/family/flags, FSSTAT on the disc reports its size |
| `TDORT_OLD_BROKER=1` | the event broker as before: every listener gets every pad event, no focus, at most 4 unanswered messages per listener, events dropped silently |
| `TDORT_OLD_DISPLAY_WIDTH=1` | the display reads screens 320 pixels wide, whatever their bitmap's width |
| `TDORT_OLD_DISPLAY_WAIT=1` | DisplayScreen ends the frame, as before (Super Street Fighter II Turbo's fights run at half speed again) |
| `TDORT_OLD_CEL_TIMING=1` | the cel engine costs half a clock per pixel written plus 40 per cel (with `TDORT_CEL_CYCLES`), as before |
| `TDORT_OLD_FRAME_BUDGET=1` | every frame gets a full CPU budget; time a frame runs over is lost |
| `TDORT_OLD_MUL_TIMING=1` | every multiply costs 4 cycles, whatever its multiplier |
| `TDORT_OLD_MATH_TIMING=1` | Operamath's matrix and vector calls cost nothing beyond the OS call |
| `TDORT_CEL_STATS=1` | log each frame's drawing work and CPU use at DisplayScreen (timing comparisons) |
| `TDORT_OLD_FREE_ZERO=1` | FreeMemToMemList(s) with a size of 0 frees the block even when it is a running thread's stack |
| `TDORT_OLD_SYSTEM_ALIASES=1` | `$audio`, `$folios`, `$devices`, `$drivers`, `$tasks` and `$scripts` are not defined unless a boot script defines them |
| `TDORT_OLD_SENDMSG_RESULT=1` | SendMsg leaves the message's result field as it was instead of clearing it |
| `TDORT_OLD_SCREENCOLORS=1` | SetScreenColor, SetScreenColors and ResetScreenColors are accepted and ignored: no palette fades, and 0 pixels are always black |
| `TDORT_OLD_EMPTY_WAIT=1` | WaitSignal(0) returns at once even when other tasks are waiting to run |
| `TDORT_OLD_DISPLAYINFO=1` | GetFirstDisplayInfo returns no list of display types (games built with the SDK's CreateBasicDisplay then make 200-line screens) |
| `TDORT_OLD_LINK_GAP=1` | a sound buffer that ends leaves one silent sample before the buffer linked after it starts |
| `TDORT_OLD_DETACH_LINK=1` | deleting an attachment that has played to its end does not start the attachment linked after it |
| `TDORT_LOG_CHAIN=1` | logs sample attachments that end with nothing linked, or are deleted while playing (debugging) |
| `TDORT_OLD_CEL_SRC_ALIGN=1` | cels read their source data from the exact address, even when it isn't word-aligned |
| `TDORT_OLD_READ_ADDRESS=1` | `SetReadAddress` is ignored: blended cel pixels read the buffer being drawn into |
| `TDORT_WRITE_WATCH=<hex addr>[,<hex len>]` | logs every guest store into that range with its pc (exact with `--interp`; debugging) |
| `TDORT_PIXEL_WHO=<hex addr>` | logs every cel write to that frame-buffer address, with the cel's flags and PLUT (debugging) |
| `TDORT_OLD_FOLIO_INFO=1` | `GetAudioFolioInfo` fills in nothing (sample rate and master volume stay 0) |
| `TDORT_OLD_FSSTAT=1` | the file system query for size and free space (FSSTAT) is not answered |
| `TDORT_OLD_DELETE_ANY=1` | any task may delete any item (the console allows only the owner) |
| `TDORT_LOG_AUDIO_ITEMS=1` | logs every audio item made and every item deleted (debugging) |
| `TDORT_HI_THREADS=n` | worker threads drawing the finer picture (default: CPU threads - 1, at most 12; 0 = on the game's thread) |
| `TDORT_HI_STATS=1` | prints how long the game waited for those workers (debugging) |
| `TDORT_OLD_PAL_SHADOW=1` | a PAL screen (384x288) at 2×-4× is its 1x picture enlarged, as before: no finer cel drawing or HD pack (Killing Time's European disc: blocks when still, smoothed when moving) |
| `TDO_OLD_EUROPE_NTSC=1` | (converting) a disc tagged only "(Europe)" or a European country is converted as NTSC, as before: Wolfenstein 3D's and Way of the Warrior's European discs then show their "can not run on an NTSC 3DO" screen |
| `TDORT_PAL=0/1` | NTSC (60 Hz) or PAL (50 Hz), overriding the game's `game.cfg` (`display=pal`, written for discs tagged "(PAL)") |
| `TDORT_OLD_EXEC_THREAD=1` | ExecuteAsThread reads the name and priority from the stack and starts the module without KernelBase (the old way) |
| `TDORT_OLD_TASK_AIF=1` | CreateItem of a task from a program image in memory is refused (the old way) |
| `TDORT_OLD_NVRAM_DELETE=1` | deleting an open save file leaves it open (fails on Windows) |
| `TDORT_OLD_PORT_SIGNALS=1` | deleted message ports keep their signal bits allocated |
| `TDORT_OLD_CSTARTUP=1` | the kernel's cstartup leaves r4-r6 as they were (the old way) |
| `TDORT_OLD_CHILD_PROGRAMS=1` | programs keep running after the program that started them ends |
| `TDORT_OLD_DELETE_R0=1` | a task deleting itself leaves DeleteItem's result in the next task's r0 |
| `TDORT_OLD_SHORT_DELAY=1` | timer delays under half a frame only yield (the task doesn't sleep) |
| `TDORT_OLD_THREAD_ITEMS=1` | a thread's ports, messages and I/O requests stay after it ends |
| `TDORT_LOG_FILE_IO=1` | logs every file-device command (file, command, offset, sizes) |
| `TDORT_GDI=1` | the window draws with GDI instead of Direct3D 11 |
| `TDORT_HI_DUMP=file` | with `TDORT_HI_THREADS=0`, writes every batch of finer-picture rows to the file (for benchmarking the rasterizer) |
| `TDORT_OLD_PIXC_TABLES=1` | the pixel processor computes every pixel (no lookup tables) |
| `TDORT_OLD_CEL_DECODE=1` | the 1x cel engine decodes every source pixel (no per-cel table) |
| `TDORT_OLD_QUAD_BOX=1` | the 1x cel engine tests the old, wider box around each pixel quad |
| `TDORT_OLD_FILL_QUAD=1` | the 1x cel engine fills polygons pixel by pixel as before |
| `TDORT_OLD_PLUT_READ=1` | HD textures: a picture dumped in an earlier session has its `.plut` read from disk the first time it is drawn (Doom with a big dump folder was then unplayable) |
| `TDORT_OLD_DUMP_WAIT=1` | HD textures: one PNG writer, the game waits for it when 512 are queued, `.plut`/`.rows` written on the game's thread |
| `TDORT_OLD_STATE_PATHS=1` | save states: an open file is reopened only by the path exactly as saved (a Windows save loaded on Linux left Need for Speed's track closed) |
| `TDORT_OLD_NO_PATCH=1` | sound: patch instruments (`.pch.ins`, built from the DSP's blocks) stay silent, as before (Shock Wave's engine and weapon sounds) |
| `TDORT_OLD_PATCH_FILTER=1` | sound: a patch's filter is damped by 1 + Resonance / 4 with the earlier frequency scale, so it doesn't ring (Shock Wave's shot at a lower, duller pitch than on the console) |
| `TDORT_OLD_CODEC_STEPS=1` | sound: compressed samples (SDX2, ADPCM) played slower than one a frame are held as steps, not interpolated (Shock Wave's film and briefing voices crackled) |
| `TDORT_OLD_OSC_AMP=1` | sound: a patch's oscillators are scaled by what drives their amplitude (Operation JumpGate's missiles were all but silent) |
| `TDORT_OLD_DECODER_RATE=1` | sound: the full-rate SDX2/ADPCM decoders (`dcsqxdmono` and the like) take a start rate like a sampler, not a fixed 44.1 kHz (Operation JumpGate's lasers 2.7 times too high) |
| `TDORT_OLD_SAMPLER_RATE=1` | sound: `sampler.dsp`'s Frequency knob and start rate on the 0x4000 scale, not 0x8000 (Shock Wave's and JumpGate's cockpit sounds and effects twice too fast, thin) |
| `TDORT_OLD_DSP_BLOCKS=1` | sound: the DSP blocks as before they were measured on the console: a patch's filter fitted (never rings), white noise, oscillators and envelopes at full level whatever drives their amplitude, a patch's state cleared at each start (Shock Wave's cockpit beep at the wrong pitch, its shots a quarter as loud) |
| `TDORT_OLD_PATCH_LINKS=1` | sound: a patch's links that name the block's output (`connect Filter output to Output`), an add block's inputs and knob values above 32767 are read as before (Shockwave 2's cockpit start-up sweep and its A and C button sounds were silent) |
| `TDORT_OLD_TEMPLATE_NAME=1` | sound: an instrument made from an image in memory without a name is "custom" and passes its input through, instead of taking the name stored in the image (Road Rash's race music was silent) |
| `TDORT_OLD_PATCH_SAMPLER=1` | sound: a sample player inside a patch makes no sound, as before (Road Rash's guitar and bass notes) |
| `TDORT_OLD_FREQUENCY_DOUBLED=1` | sound: a sample player's `AF_TAG_FREQUENCY` is doubled for the players whose recorded speed is 0x8000, as before (Slam 'n Jam's crowd and court sounds and Real Pinball's effects an octave high and thin) |
| `TDORT_OLD_ADPCM_FIFOS=1` | sound: `adpcmst2` and `adpcmstereo` play their two streams as one, both on both speakers, not stream 0 on the left and stream 1 on the right (Real Doom's level music dead centre and 3 dB too loud) |
| `TDORT_OLD_PATCH_FILES=1` | sound: only `.pch` files are read as patches, not a game's own `.dsp` files that carry a patch description (Blade Force's helicopter silent) |
| `TDORT_OLD_PATCH_BLOCKS=1` | sound: a patch's `timesplus` block passes its input through, `rednoise` plays plain noise and `_lfo` oscillators run at full speed without a pulse width (Blade Force's helicopter silent) |
| `TDORT_OLD_DUCK_LEVEL=1` | sound: movie sound played by the duck players (`adpcmduck22S.dsp`) at full level, not half (Gex's opening films 6 dB too loud) |
| `TDORT_OLD_DUCK_BUILD=1` | sound: every build of the duck movie player plays at half level, also the one without an `Amplitude` knob (Quarantine's intro film 6 dB too loud) |
| `TDORT_OLD_DUCK_CONTROL=1` | sound: a duck movie player plays whatever its `PlayControl` knob says, not only at 1 (Gex played the end of its first film again while loading the next film's player) |
| `TDORT_OLD_SCREEN_BYPASS=1` | display: pixels with bit 15 skip colours set with `SetScreenColor(s)` (Gex's title stayed half lit in black and pale blue when it faded to black) |
| `TDORT_OLD_MARIA=1` | cel engine: a cel with the MARIA flag (CCB bit 12) fills each source pixel's whole area when scaled up, not only its first pixel (Alone in the Dark's credits swelled into brown blocks instead of dissolving into dots) |
| `TDORT_OLD_OPERAMATH=1` | maths: Operamath's 16.16 multiplies round down instead of toward zero, a signed divide that overflows gives the limit of its sign, and AbsVec3_F16 is exact (PO'ed's recorded demo left its path sooner) |
| `TDORT_OLD_VBL_DELAY=1` | timer: a vertical-blank delay of n fields waits (n + 1) / 2 frames, not n (Flashback's title menu ran at 30 frames a second instead of 20) |
| `TDORT_OLD_SAMPLER_WIDTH=1` | sound: `sampler.dsp` plays a sample at its declared width, not always as 16-bit (Bust-A-Move's bubble sounds, declared 8-bit over 16-bit data, played as harsh noise) |
| `TDORT_OLD_ENV_REQUEST=1` | sound: an `envelope.dsp` with an envelope attached plays the envelope's level even after the game sets `Env.request` itself (Lucienne's Quest's music, held at its fade-in envelope's 16384, played 3.5 dB quiet) |
| `TDORT_OLD_OS_COST=1` | timing: every OS call costs 200 clocks, not what the console's OS spends on it (Wolfenstein, Doom and Theme Park ran ahead of the console) |
| `TDORT_SECTOR_CLOCKS=2600` | timing: CPU clocks the console's disc driver uses for each 2048-byte sector it reads |
| `TDORT_OLD_SECTOR_COST=1` | timing: reading the disc takes the CPU no time (Syndicate's intro film 0.7 s short) |
| `TDORT_FRAME_CLOCKS=9000` | timing: CPU clocks the console's OS uses each frame for interrupts and upkeep (5000 = as before, 0 = none) |
| `TDORT_OLD_TIMER_WAKE=1` | timer: a task wakes from a microsecond delay at once, not 2,000 clocks later (Doom's demos ran ahead of the console) |
| `TDORT_OLD_EXIT_COST=1` | timing: a task that ends is closed at once, not in the time the console takes to free its items (Wolfenstein 3D lost a press after its logo film was skipped) |
| `TDORT_OLD_STREAM_COST=1` | timing: reading from a disk stream costs 200 clocks, not the copy and refill work (Theme Park's intro film) |
| `TDORT_OLD_STREAM_AHEAD=1` | disc: a disk stream reads nothing ahead, so each read waits for all its bytes (Theme Park's intro film loaded each picture in 33 ms, the console in 12 to 18) |
| `TDORT_OLD_TIMER_ROUND=1` | timer: a microsecond delay is rounded to whole frames, not ended at its exact time (Theme Park's intro film ran slow in some scenes and fast in others) |
| `TDORT_OLD_AUDIO_TIME=1` | timing: `GetAudioTime` moves once a frame, not during it (Mazer's demo, paced by it, ran at 11.8 pictures a second where the console runs 14) |
| `TDORT_OLD_VRAM_PAGES=1` | memory: video memory of a page or more packed byte by byte, not in whole 2 KB pages from a page boundary (Real Doom's screen clears wiped its texture records) |
| `TDORT_OLD_VDL_BANDS=1` | display: a display list shows its first entry's buffer from the top, not the first entry that shows memory from the line it starts on (Real Doom's screen stayed black) |
| `TDORT_OLD_PIXC_MS2=1` | cel engine: multiplier select 2 divides by the PIXC's divide, as select 3 does, not by the divide coded in the cel colour (Real Doom's floor and ceiling lighting came out tinted) |
| `TDORT_OLD_VDL_CLUT_LINES=1` | display: a display list's colour table is looked up by buffer line, not by the line of the picture (Real Doom's view showed a light band at the top and dark status bar labels) |
| `TDORT_OLD_VDL_BYPASS=1` | display: a pixel with bit 15 set always skips the colour table, even when the display list turns that off (Real Doom showed bright speckles on distant walls) |
| `TDORT_OLD_HALF_LINES=1` | 2x-4x: a cel of two-line rows (LRFORM) half a pixel apart draws every line in the finer picture, not only those that drew at 1x (Real Doom's monsters had black stripes) |
| `TDORT_OLD_READ_OTHER_SYNC=1` | 2x-4x: cels drawn at 1x against another buffer (SetReadAddress) update the finer picture only where a pixel's value changed (Real Doom's floors and ceilings kept thin lines of the last frame) |
| `TDORT_OLD_VDL_STRIPS=1` | display: a display list whose later entries show other memory is shown from its first entry's memory alone (Real Doom's episode film had the next screen's top in its bottom 40 lines) |
| `TDORT_SMOOTH=0` / `=1` | the pause menu's Smoothing off / on, whatever the window says (comparison videos set it to 0) |
| `TDORT_HD=0` / `=1` | the pause menu's HD textures off / on (comparison videos: 0 unless HD textures is ticked) |
| `TDORT_SCALE=1..4` | internal resolution, overriding the F12 setting (headless snapshots are taken at that size too) |
| `TDORT_TRACE_FROM=<frame>` | turns on `--trace` logging at that frame (debugging a long session) |
| `TDORT_SMALL_ALLOC_FLOOR_KB=0` | no floor for small allocations (the size in KB; default 32 KB plus `TDORT_OS_RESERVE_KB`; 0 turns it off) |
| `TDORT_OLD_SMALL_FLOOR=1` | small (under 256-byte) requests can use the memory left out of what games are told is free (`TDORT_OS_RESERVE_KB`), as before; the floor is 32 KB only |
| `TDORT_OLD_REC_FPS=1` | a recording (`TDORT_RECORD`) says 60 frames a second and takes thumbnails from the picture's own height, as before, even for a PAL game |
| `TDORT_OLD_BACKGROUND=1` | the game keeps running while another window has the focus, whatever the pause menu says |
| `TDORT_OLD_ONE_PAD=1` | a second controller is not the 3DO's second control pad (player 2) |
| `TDORT_DUMP_TEXTURES=1` | save every picture the game draws to `textures\dump\` (making the folder; see [HD texture packs](#hd-texture-packs)) |
| `TDORT_HD_BILINEAR=1` | an HD texture pack is blended from four texels instead of the nearest one |
| `TDORT_OLD_PIXEL_BLOCKS=1` | pictures a game writes itself (movies, decoded pictures) come to 2×-4× as blocks, not enlarged smoothly |
| `TDORT_OLD_STATE_VERSIONS=1` | only save states of this version load (an update made every earlier save unloadable, as before) |
| `TDORT_OLD_DISPLAY_AVG=1` | EnableHAvg / EnableVAvg are accepted and ignored: Road Rash's dithered movies show a grid of blocks at 2×-4× |
| `TDORT_OLD_VIDEO_PACK=1` | video frames aren't saved to `textures\video\dump` while collecting, nor drawn from upscaled ones in `textures\video` |
| `TDORT_OLD_VIDEO_DUMP=1` | video frames are saved whenever pictures are collected, as before (now only with `textures\video\collect.txt`, the HD textures window's **Movies too**) |
| `TDORT_VIDEO_SMOOTH=1` | video cels (Killing Time's actors) drawn smoothed (bilinear) at 2×-4× instead of in blocks |
| `TDORT_OLD_VIDEO_CELS=1` | a cel whose picture keeps changing at one address (Killing Time's video actors) is collected, listed as missing and drawn in blocks at 2×-4×, as before |
| `TDORT_OLD_HD_MIPMAPS=1` | an HD texture pack's pictures without mipmaps (far walls sample the full-size picture and sparkle) |
| `TDORT_OLD_PACK_ROWS=1` | HD textures: a picture drawn only in part (a wall cut off by a door or the screen's edge) never gets its replacement, as before (Slayer's dungeon walls had blocky strips) |
| `TDORT_OLD_VIDEO_PACKED=1` | HD textures: a picture the pack has is still taken for video, and drawn in blocks, when its place in memory changes quickly (PO'ed's and Slayer's walls), as before |
| `TDORT_REWIND_SECONDS=<s>` | how far back rewind can go (default 20, about 100 MB; 0: no rewind, no snapshots kept) |
| `TDORT_TEST_REWIND=<from>-<to>` | headless tests: hold rewind on those frames |
| `TDORT_PRESS2=...` | headless tests: buttons on player 2's pad, as `TDORT_PRESS` (a second pad is plugged in while set) |
| `TDORT_OLD_QUIT=1` | closing the game window saves no place to continue from (`savestates\resume.state`, the launcher's Continue) |
| `TDORT_OLD_SCREEN_TOP=1` | a screen shorter than the display (192 or 200 lines) shows from the top line, as before, instead of centred as the OS shows it |
| `TDORT_OLD_PAL_FIELD=1` | a PAL game's 320-wide screens are shown in 240 lines from the top, as before, instead of centred in the 288-line PAL field |
| `TDORT_OLD_REQ_COST=1` | disc requests cost only their data, an open costs 7680 bytes, and every request starts at its frame, as before |
| `TDORT_CD_REQ_BYTES=<n>` | drive time of a disc request besides its data (default 1024 bytes; a read that carries on from the last one pays none) |
| `TDORT_CD_LOAD_BYTES=<n>` | drive time of a whole-file load or a disk-stream read of a block or more, besides its data (default 3584 bytes) |
| `TDORT_OLD_SCREEN_DELETE=1` | deleting a screen group keeps its screens, bitmaps and frame buffers |
| `TDORT_OLD_CSG_BITMAPS=1` | `CreateScreenGroup` makes as many bitmaps per screen as asked, instead of one as the OS does |
| `TDORT_OLD_STACK_FREE=1` | a thread's tag 24 value is freed as its stack when it dies, whatever it points to |
| `TDORT_OLD_EOF_ZERO=1` | a disc read past the end of a chunk file reads zeros instead of a `FILL` chunk |
| `TDORT_OLD_STACK_GROW=1` | memory a growing stack reaches is not kept for the task |
| `TDORT_OLD_SAMPLETIME=1` | `SampleSystemTime` returns its two values in the old order |
| `TDORT_CEL_TRACE=1` | log every cel drawn, each `DrawCels` target (bitmap, size, clip) and each clip change, to stderr |
| `TDORT_CEL_CYCLES=0.5` | with `TDORT_OLD_CEL_TIMING=1`: CPU clocks lost per pixel the cel engine draws (0 = drawing is free) |
| `TDORT_N_CLOCKS=3` | clocks per non-sequential memory access (default 3, from the hardware specification; 2 = as before December 2026, games get more CPU) |
| `TDORT_CPI=2` | divides the clocks per frame (default 1); higher gives games less CPU per frame |
| `TDORT_OLD_IO=1` | old I/O behaviour (timer `SendIO` sleeps the caller, `WaitIO` returns at once), as a fallback |
| `TDORT_DEBUG_IO=1` | log deferred I/O completions and `AbortIO` |
| `TDORT_CD_SPEED=5120` | disc read speed in bytes per frame for asynchronous reads (default 5120, a 2x drive; 0 = instant) |
| `TDORT_CD_OPEN_BYTES=7680` | drive time of opening a file (default 2048 bytes plus `TDORT_CD_REQ_BYTES`: one directory block; 7680 with `TDORT_OLD_REQ_COST`) |
| `TDORT_CD_SYNC=0` | synchronous disc reads (`DoIO`) finish at once instead of waiting for the drive |
| `TDORT_OS_CYCLES=200` | the same CPU clocks charged for every OS call, instead of each call's measured cost (0 = OS calls are free) |
| `TDORT_OLD_BITMAP=1` | `CreateItem` of a bitmap makes a bare item, as before (fallback) |
| `TDORT_DEBUG_DISPLAY=1` | log `DisplayScreen` and `DrawCels` targets |
| `TDORT_DUMP_API=api.tsv` | write the table of implemented OS calls (for `api_coverage.py`) |

## Status

**Milestone 1 (done):** Opera FS (2048/2352-byte sectors, nested dirs; discs packed in CHD,
ZIP, 7z or RAR files are unpacked first, see [Disc formats](#disc-formats)), AIF parsing,
ARMv3 decode/disassembly/execution, analysis, C++ emission, local build,
hybrid dispatch, write invalidation, hint feedback, Win32 window/input (buttons can be
changed in a game with Shift+F2 or in the launcher, for every game or one; a pause menu on
Esc / Back+Start; games continue where they were closed; the launcher updates games an
older version built, adds games dropped on it, shows each game's compatibility notes and
adds games to Steam; fast-forward, rewind, player 2, save slot pictures, CRT and
sharp-smooth looks, pause in the background, volume, patches.cfg).

**Milestone 2 (done): Portfolio OS replacement** (`runtime/src/hle_*.cpp`). Numbers come
from the public Portfolio SDK headers (structure offsets measured by compiling them for
big-endian ARM, SWI numbers and vector indices read from them). The leaked Portfolio
sources are used only for interface facts (call names, numbers, documented behaviour); no
code is taken from them. All of it is in `runtime/include/tdort/portfolio_abi.h` as plain
numbers.

* **An installer for one game:** right-click a game in the launcher, **Make an installer…**,
  `Make-Game-Installer.bat` or `"3DO to PC CLI" installer` packs one converted game into its own
  Windows Setup program with Inno Setup (see [above](#an-installer-for-one-game)).
* **Kernel:** items, tasks and threads (priority scheduling with time slices; the creator
  gets `SIGF_DEADTASK`, or the exit message it asked for, when a program or thread ends), signals,
  message ports, semaphores, memory (first-fit DRAM then VRAM, `MEMTYPE_FILL`, `FROMTOP`,
  `STARTPAGE`/`SYSTEMPAGESIZE` page alignment, `INPAGE`, free-page bitmaps), lists
  including `UniversalInsertNode` (runs the game's compare function), `SetFunction`,
  `SetItemOwner`, tag lists, errors.
* **I/O:** `SendIO` is asynchronous as on the console: timer delays complete on their due
  frame with `SIGF_IODONE` or a reply message, SPORT transfers at the next vertical blank.
  `DoIO` waits; `WaitIO` blocks until done and takes the completion; `AbortIO` ends a
  pending request with `ER_Aborted`; each request starts with a clear error. Reads past the
  end of a file return the full length, as the drive does.
* **Devices:** timer (VBL and microsecond units, delays and time reads), SPORT (VRAM
  clear/copy), CD-ROM status, file devices.
* **File folio:** files, directories, streams (`OpenDiskStream`), aliases, NVRAM saves,
  `LoadProgram`, code modules (`LoadCode`, `ExecuteAsSubroutine`, `ExecuteAsThread`,
  `UnloadCode`), multi-disc lookup.
* **Graphics folio:** screen groups, bitmaps (also `CreateItem` of a bitmap over the game's
  own buffer), `DisplayScreen`, VDLs (basic), cel drawing,
  `MapCel`, pens, `MoveTo`/`DrawTo` lines, `FillRect`, `WritePixel`/`ReadPixel`, text with
  a built-in 8x8 font (`DrawText8`/`DrawText16`/`DrawChar`), `QueryGraphics`.
* **Event broker:** controller events, focus, pod descriptions; a listener that isn't
  reading keeps at most 4 unread events, so it can't starve the others.
* **Audio folio** (host mixer, `waveOut` output): sample players by template (`sampler`,
  `varmono*`, `fixedmono/stereo*`, `halfmono*`, SDX2 and ADP4 decoders), mixers, envelopes
  (also on `envelope.dsp` instruments, ending with their cue), attachments, loops, cues,
  `LinkAttachments`, the audio clock at the rate the game sets (`SetAudioRate`,
  `SetAudioDuration`), `SleepUntilTime`, samples made from an AIFF image in memory
  (`CreateSample` with `AF_TAG_IMAGE_ADDRESS`, left in place or copied), samples attached to
  an instrument template (given to every instrument made from it), `AbandonInstrument` and
  `AdoptInstrument` (hands back only an abandoned instrument, as the music library expects).
* **C library output:** `printf` goes to the log; `sprintf` writes through the output
  routine the C library passes, so names built with it (`CAM000`) are right.
* **Operamath, International** (English/US locale, number and date formatting, string
  compare/convert), **Compression** (LZSS compressor and decompressor), **JString**
  (Shift-JIS, Unicode, ASCII, romaji, hiragana, katakana).

**Milestone 3 (done): CEL engine, input, threads.** Software rasterizer for CCB chains
(packed/unpacked, all bit depths, PLUTs, pixel processor, corner engine, clipping),
controller input from keyboard and Xbox pad, NVRAM saves, debug console, crash reports.

**Milestone 4 (done): real games.** Compatibility is tracked in the "3DO to PC —
Compatibility Status" sheet. Playable: Real Pinball, Slam 'n Jam '95, Gex, Burning Soldier,
Crash 'n Burn, Demolition Man, John Madden Football, FIFA International Soccer. Movies play in
Sewer Shark, Corpse Killer, Night Trap, Drug Wars (menu) and Dragon's Lair. Partly working: Brain Dead 13 (video
scenes play), Creature Shock (intro plays), Doom (reaches E1M1), Captain Quazar, Escape from
Monster Manor, Alone in the Dark, Jurassic Park Interactive, Another World, Ballz, Cannon
Fodder, Hell, Cyberia (reaches the name entry), Dragon Lore (intro with sound and the main
menu).

Fixes found by running games (each a difference from the real OS):
* EZFlix movies (Zhadnost, Killing Time): the library decodes its video on the sound chip:
  `ezflix225.dsp` (and the older `vpp4.dsp`) turn each 16-bit word of the compressed Y, Y and
  UV planes into four delta pairs from two 16-entry tables (loaded from a fourth FIFO), and
  the ARM code adds them up into the picture. The runtime does that translation natively,
  so the movies play (they showed a flat grey box). Their sound is ordinary SDX2 stereo
  through the streaming library and plays as before. `TDORT_NO_VPP=1` turns it off.
* Twisted: The Game Show: disc reads finished at once, so its own streaming code reached a
  "wait" chunk before the stream's subscribers had answered its start command; the chunk
  clears the pending answers, the start ran twice and failed, and the opening was dropped.
  Asynchronous disc reads now take as long as on a 2x CD drive (about 5 KB a frame, one
  request at a time); `TDORT_CD_SPEED=<bytes per frame>` changes it, `0` makes reads instant.
* Road Rash: its own memory manager walks the kernel's free-memory lists (`kb_MemFreeLists`)
  to find which bank an address is in; the lists were empty, so it read through address 0
  and looped at start-up. The kernel's and the task's lists now hold one `MemList` per bank.
  It then took all the memory it was told was free but 36 KB, and its track loader ran out
  ("Game Loading", then a deadlock): the console's OS fills a few hundred KB of DRAM that the
  runtime keeps elsewhere, so 128 KB at the top of DRAM is now left out of the free-page
  bits games read (`TDORT_OS_RESERVE_KB`; still allocatable). `TDORT_OLD_MEMLISTS=1` empties
  the lists again.
* Need for Speed / OverDrivin': the main task lowers itself to priority 80 with `SetItemPri`,
  starts its controller thread at 92 and spins until that thread has run. `SetItemPri`
  changed only the item's copy of the priority, not the scheduler's, so the thread never ran
  (black screen). `TDORT_OLD_SETPRI=1` brings back the old behaviour.
* Lemmings: a program started with `LoadProgram` begins in the folder its file is in, as
  the file folio does (`FILETASK_TAG_CURRENTDIRECTORY`), not in its creator's current
  directory. Lemmings changes to `/CD-ROM/LemmingsData`, then starts its movie players from
  the disc's top folder, which open `LogoEA.str` and `Intro.Film` there by name.
  `TDORT_OLD_PROGRAM_CWD=1` brings back the old behaviour.
* Return Fire: the menu froze after the first button press. The menu program starts its
  music thread's fade-out and waits until the volume reaches zero; the music thread only
  steps the fade when the video field count has moved on since its last pass. Between
  starting the music and fading it, the menu loads its two sound effects with
  `LoadSample`, which read the disc instantly, so everything happened in one field and
  the fade never began. `LoadSample` (and `LoadSampleHere`, `ScanSample`) now make the
  caller wait for the drive like other synchronous disc reads (`TDORT_OLD_LOADWAIT=1`: no
  wait; `TDORT_CD_SYNC=0` also turns it off).
* Need for Speed sound: a streamed delta-coded sound (SDX2, ADPCM) restarted its decoder
  from zero at each linked buffer, which put a step in the wave at every buffer change
  (pops and crackle in the intro movie: 24 clicks in 12 seconds before, 4 after). The
  decoder state now carries on into the linked buffer, as on the DSP, where it belongs to
  the instrument (`TDORT_OLD_STREAM_DECODE=1`: reset). `multiply.dsp`, `timesplus.dsp`,
  `subtract.dsp` and `add.dsp` now compute their output from their `InputA`/`InputB`/
  `InputC` knobs (a connected instrument or a set value) instead of adding their inputs;
  Need for Speed scales each engine voice's left and right level with `multiply.dsp`, so
  the engines played at full level, unpanned (`TDORT_OLD_MATH=1`: the old sum).
* Return Fire: bushes had black boxes around them and the palm trees' shadows were dark
  rectangles. Their cels set the BGND bit in the preamble word, which the runtime took to
  mean "000 pixels are opaque". The cel engine only goes by the CCB's BGND flag (Opera, the
  reference 3DO emulator, never tests the preamble bit), so 000 pixels of these cels are
  now transparent. `TDORT_PRE0_BGND=1` brings back the old behaviour.
* Need for Speed: static and clicks while driving. The game loads each sound family (engine,
  collisions) into a scratch buffer, defines its samples with `DefineSampleHere`, then
  reuses the buffer for car data. The folio copies a sample's sound out of the image (into
  memory from the caller's alloc function); the runtime played it from the image, so once
  the buffer was reused the engine played whatever was written over it (a click at every
  loop, about four a second). `DefineSampleHere` now copies the sound, as `CreateSample`
  with an image already did (`TDORT_OLD_DEFINE_SAMPLE=1`: play it from the image).
* Wing Commander III printed "Clock failed." at start-up: `OwnAudioClock` returned 0, but
  it returns an item (the owner key for `SetAudioRate` and `DisownAudioClock`). It now
  returns one, and the game sets its clock (225 Hz).
* Wing Commander III then stayed black at frame 130. Its movie player waits until
  `WhereAttachment` reaches the end of a 2940-byte sound buffer; the call returned a
  position in sample frames (at most 1470), so the wait never ended. It now returns a byte
  offset, as the folio does (frames times the bytes per frame as the instrument reads the
  data; `TDORT_OLD_WHERE_FRAMES=1`: frames as before). The intro movies now play.
* Wing Commander III's movies looked like coloured noise. Their frames are stored for a
  colour table that the game's display list (VDL) loads, not for the standard ramp, and VDL
  colours were ignored. `SubmitVDL` now reads the list's colour words line by line and the
  screen is shown through that table (a 0 pixel stays black, the background colour);
  lists that load the standard ramp change nothing (`TDORT_NO_VDL_CLUT=1`: ignore VDL
  colours).
* Wing Commander III's movies still had false-colour speckles and outlines (faces, sky,
  the Origin logo). Each frame marks the pixels whose colour is not in the scene's table
  by setting their top bit, and the display shows those pixels' RGB directly instead of
  looking them up. The cel engine dropped that bit when it wrote the frame buffer. It now
  keeps the pixel's P bit (as decoded, before the CCB's P-mode override) in bit 15, and a
  screen shown through a VDL colour table bypasses the table for such pixels
  (`TDORT_OLD_FB_MSB=1`: bit 15 stays clear). The intro movies now look right.
* Twisted stopped making progress after a while: the board stayed on the spinner, or a
  game screen stood still. Every audio cue takes a signal bit from its task, and the bits
  were never given back when the cue was deleted. Twisted makes new cues for each stream,
  so after about 23 of them the task had no bits left and new cues got signal 0. Their sound
  buffers never reported completion, and its streamer printed "A buffer completion signal
  was received out of order!" and stalled. Deleting a cue now frees its bit
  (`TDORT_OLD_CUE_SIGNALS=1`: keep them as before). The game now plays round after round.
* Shock Wave 2 froze a few seconds into the first mission: the cockpit stayed on screen
  but nothing moved and the controls did nothing. The game's sound thread asks for
  priority 119 under its 99 main task, and it must take each instrument and sample chunk
  the main task hands it (one slot) before the next one arrives. The runtime capped the
  thread to its creator's priority, so the main task overwrote chunks it had not taken yet;
  the thread never got all seven, never started the game clock, and time stood still.
  Priorities in the valid user range (10-199) are now kept; only a request above 199 is
  still capped (`TDORT_OLD_PRI_CAP=1`: cap any jump of more than 15 as before). The ship
  now flies and the radio messages stream in. The same fix stops Slam 'n Jam freezing on
  "End of 1st quarter": its sound thread ("snm", priority 175) was capped the same way.
* Quarterback Attack stayed on a black screen. Its buffer thread gets two kinds of
  message on one port: commands from the main program (small messages carrying a number
  from 1 to 24) and disc-read completions, which it recognises as small messages carrying
  the IOReq's item number. Three things were different from the console:
  - The completion message was a plain one. The kernel makes it a small message, with
    io_Error as the result and ioi_User as the size, for discs made with an OS newer than
    1.4. For older discs it sends a plain message with result and size 0 (the kernel
    keeps that for Digital Pictures' earlier titles such as Night Trap). The runtime now
    reads the disc's OS version from its `rom_tags` file (`DiscOsVersion` returns it too)
    and does the same (`TDORT_OLD_IO_MSG=1`: plain message as before).
  - Its IOReq was item 24, so the completion read as command 24. On the console the OS
    has made dozens of items before a game starts, so game items now start at 64
    (`TDORT_OLD_ITEM_NUMBERS=1`: number them as before).
  - Skipping the intro froze it. The display thread unlocks and relocks a semaphore every
    frame, and the main task, waiting for it at a lower priority, never got it: the
    runtime freed the semaphore and let the waiters race for it. The kernel hands a
    released semaphore to the first task waiting for it, and so does the runtime now
    (`TDORT_OLD_SEMAPHORE=1`: race as before).
  The intro, menus and plays now run.
* Olympic Soccer now gets through its menus into a match with the earlier memory fix
  (the 32 KB floor for small allocations).
* Sewer Shark could not leave its pause screen. It makes a new event listener as it
  unpauses, and the runtime's first update to a new listener held the whole pad, so
  Start, still held from the unpause press, paused the game again at once. The console's
  broker only reports changes, so buttons already held when a listener starts are now
  left out of its updates until they are let go (`TDORT_OLD_HELD_BUTTONS=1`: report
  them). Pausing and unpausing now work, and the intro, story and game play run.
* Samurai Shodown's fighters were drawn wrong (dark, broken or missing sprites). The
  character select program makes the two screens, gives their frame buffers to the fight
  program with `ControlMem` and exits. The runtime then deleted its screen group and, with
  it, freed the buffers it had given away; the fight program's next big allocation landed
  on top of the screens, and drawing filled its sprite tables with pixels. A buffer given
  away now belongs to the new task (`TDORT_OLD_CONTROLMEM_SCREENS=1`: free it as before).
* PAL discs: a disc file tagged "(PAL)", a European release only (Redump "(Europe)",
  "(Germany)" and the other European countries, No-Intro "(EU)"; not "(USA, Europe)" or
  "(US-EU)", which run on both, nor
  "(NTSC Version)"), or a game whose program says it needs PAL
  ("Unknown screen refresh rate", "European PAL machine"), gets `display=pal` in the game's
  new `game.cfg` (settings beside the game's data folder, read at start; edit it by hand
  for another PAL-only disc). The game then runs at 50
  fields a second and is told it is on a PAL console (QueryGraphics field rate 50, field
  time 20 ms, display type PAL; the vblank timer, timer delays and the audio clock follow).
  The default picture size stays 320x240. At 2×-4× a PAL screen (384x288) is drawn finer
  like any other (its own hi-res copy, with the HD pack) and shrunk to the window's picture. Way of the Warrior's European disc showed
  "this version is for a European PAL machine but your machine is U.S. NTSC" and stopped;
  Powers Kingdom quit with "Unknown screen refresh rate 60". `TDORT_PAL=0/1` overrides
  the file.
* ExecuteAsThread took the thread's name and priority from the wrong places (the name is
  the 4th argument, in a register; only the priority is on the stack) and started the
  module without KernelBase, which a module's start-up code takes from r7 (r5/r6: argc,
  argv). F1GP's and Royal Pro Wrestling's modules jumped to address 0 at once
  (`TDORT_OLD_EXEC_THREAD=1`: the old way).
* A program a game loads itself and starts with CreateItem (CREATETASK_TAG_AIF, the image
  size and a command line) now runs where it is, as a task of its own, like LoadProgram.
  Sangokushi IV starts "open.x" this way and quit at once (`TDORT_OLD_TASK_AIF=1`: refused).
* Save memory: deleting a file the game still has open failed on Windows (Windows doesn't
  delete open files); the open handles are now closed first. Psychic Detective writes a
  test file, deletes it while open, and quit with "Error while deleting NVRAM file"
  (`TDORT_OLD_NVRAM_DELETE=1`: the old way).
* Message ports give back the signal they allocated for themselves when deleted, as the
  kernel does. Penthouse Interactive makes ports for each movie; after about 23 its main
  task had no signals left and it quit with "problem sending/receiving a signal"
  (`TDORT_OLD_PORT_SIGNALS=1`: kept).
* The Kanji font of Japanese consoles (/rom2/System/Graphics/Fonts/Kanji16.4) is in the
  console, not on most discs. Some Japanese discs carry a copy (Blue Forest Story, Sword &
  Sorcery); the converter now keeps one it finds in its cache and copies it into later
  games whose programs ask for it. Twinkle Knights quit with "theCCB is NULL" without it:
  convert one of those discs first, then Twinkle Knights again.
* No Visual Studio needed to convert games: the installer now ships its own compiler in
  `toolchain\`: zig 0.17.1 (clang with the MinGW-w64 headers and libraries), CMake 3.31.6 and
  Ninja 1.11.1, with front-end programs so CMake sees an ordinary compiler, and the C library
  sources zig has for other systems left out (about 340 MB unpacked). Unlike the Nov 22 test
  build (clang-cl, which still needed Microsoft's C runtime and Windows SDK files), it needs
  nothing from Microsoft, and the games it builds use only DLLs that come with Windows. The
  converter tries it before Visual Studio. The window apps are self-contained (the .NET runtime
  is included) and tdocore.dll and the CLI carry their C++ runtime, so a PC needs nothing but
  the installer. The GitHub build converts a test disc with the bundled compiler alone and
  runs the result. `xinput1_4` is linked by name with MinGW (MSVC's xinput.lib is the same DLL).
* Streamed sound clicked: when one buffer of a stream ended, the next one linked after it
  started on the following sample, leaving one silent sample at every buffer change (a
  tiny click, dozens a minute in music and movie sound). Found by comparing with the
  console (`tools/reference/compare.py`): Killing Time had 92 such samples in 90 seconds and
  Pebble Beach 40 in a minute; both now have none. The linked buffer now starts in the same
  sample, as on the DSP (`TDORT_OLD_LINK_GAP=1`: the gap).
* Super Street Fighter II Turbo's speed menu: the blinking box sat beside the "1" instead
  of behind it, as on the console. The menu text is a packed cel whose preamble says to
  skip the first 12 pixels of every row; unpacked cels did that, but packed cels drew the
  whole row, so the text landed 12 pixels right of the console's. Packed cels now skip
  them too; measured against the console, the box, digits and labels now line up to the
  pixel. `TDORT_OLD_PACKED_SKIPX=1`: packed cels ignore the skip count.
* Waialae Country Club and Pebble Beach Golf Links printed "Delete failed" for screens,
  bitmaps and VDLs (10 to 30 times a run) when they left a scene. On the console a plain
  DeleteItem of a screen group or screen only unhooks it (the folio's screen deletion there
  is commented out); only DeleteScreenGroup takes the screens, their VDLs and the bitmaps it
  made. Here DeleteItem took them too, so the games' own deletes that followed found them
  gone. And CreateScreenGroup now gives each screen its VDL item (scr_VDLItem), which the
  games delete themselves; it is also the default SetVDL hands back. Snow Job, which the
  cascade was added for, calls DeleteScreenGroup, so it keeps it. Both games now delete
  everything without an error. `TDORT_OLD_SCREEN_ITEM_DELETE=1`, `TDORT_OLD_SCREEN_VDL=1`.
* Crayon Shin-chan - Puzzle Daimaou no Nazo stalled on a black screen. Its music thread waits
  for the vertical blank with the main program's timer request. On the console, SendIO and
  DoIO of a request the task doesn't own fail with NOTOWNER and send nothing; the request
  still reads done, so the thread's WaitIO returns at once. Here the request was sent, and
  its completion signalled its owner, so the music thread waited forever. They now refuse
  it as the console does, and the game plays on into its puzzles. `TDORT_OLD_IO_OWNER=1`:
  anyone may send any request (`TDORT_LOG_IO_OWNER=1` logs each refusal).
* Sewer Shark was reported as a DEADLOCK in the batch. It was paused: the batch presses
  Play/Pause at frame 4500, and the game pauses as on the console (its stream threads wait
  on their ports, LaunchMe on the controller's event port) until the next press. The report
  no longer calls threads deadlocked when one of them waits on a controller port, and the
  1.x SDKs' WaitPort vector (kernel -24) is now named WaitPort there, so its port isn't
  shown as a signal mask. Pressing Play/Pause again carries on into the sewers. Report only;
  the game itself is unchanged.
* Kernel calls checked against the console's OS, call by call (messages, signals, I/O,
  semaphores, items), and changed where they differed. Errors are the console's own codes
  (`TDORT_OLD_ERROR_CODES`). Message calls refuse what the console refuses: sending a
  message another task holds or one still on a port, taking messages from another task's
  port, a message without a reply port of the creator's; deleting a message takes it off
  its port, and deleting a port sends its messages back to their senders with BADITEM
  (`TDORT_OLD_MSG_RULES`). AllocSignal returns 0 when no signal is left and clears a signal
  still pending on the bit it gives; FreeSignal and SendSignal refuse bits that aren't
  allocated (SendSignal(0) signals the caller) (`TDORT_OLD_SIGNAL_RULES`). A request still
  in progress can't be sent again (Gex sends one twice), and only a request's owner may
  wait for or abort it (`TDORT_OLD_IO_RULES`, `TDORT_OLD_IO_OWNER`). Only an item's owner
  may change its owner or priority, message ports and messages keep their owner, and
  UnlockSemaphore by a task not holding it is NOTOWNER (`TDORT_OLD_ITEM_RULES`). Each
  refusal is logged ("refused as on the console") the first few times.
* The event broker follows the console's: listeners have a category (focus, observer, focus
  UI, ignore-all) and a queue limit (3 unless they ask, up to 20). The newest focus listener
  holds the focus and only it, and observers, hear the pad; focus changes are told
  (Giving/Losing Focus) and pass on when the focused listener's task ends. A message goes
  out only when a triggering event happened, with captured events alongside. A listener
  past its queue limit loses events and its next message says so (EventQueueOverflow).
  EB_SetFocus only accepts focus listeners; EB_GetFocus returns 0 with none.
  `TDORT_OLD_BROKER`.
* File calls checked against the console's file folio and file driver. Paths take
  `{this|that}` alternatives (the first that exists wins). A failed lookup reports what went
  wrong as the folio does: ER_Fs_BadName (an unknown `$alias`, a name of 32 characters or
  more), ER_Fs_NotADirectory (a path through a file; also ChangeDirectory to a file),
  ER_Fs_NoFile. A disc read must be whole 2048-byte blocks, and one that starts past the end
  of a file gets what follows instead of failing (the driver doesn't check). CMD_STATUS fills
  the driver identity, family, flags and read-only flag; FSSTAT on the disc reports zeros,
  as the disc driver has no figures. `TDORT_OLD_FILE_RULES`.
* A comparison video says where it stops being comparable: compare.py prints (and the Compare
  tab shows, and a "- note.txt" beside the video keeps) the moment the two games went different
  ways or got out of step for good. In Escape from Monster Manor's corridor the player brushes a
  wall on one side and walks clear on the other (a sub-pixel difference in position), so the
  same walk takes 8.7 s here and 4.6 s on the console; the note marks 0:34 of the 46-second clip.
* Comparisons place every button press and release on the console where its picture matches
  the converted game's at that moment, not by time alone: `ref_runner --control` runs the
  emulator ahead, finds the match, goes back to a saved state and presses there. Where the
  picture is still, a press waits until the console shows the same still picture. Escape from
  Monster Manor's 46-second walk: 70.7% of frames match the console (52% before both fixes).
  Needs `ref_runner.exe` rebuilt (Setup-Reference.ps1); an older one places buttons screen by
  screen as before.
* Disc requests take the console's time. Each request costs a little drive time besides its
  data (an open is one, its directory block), a read that carries straight on from the last
  one costs none, and a task that waited for the drive asks again where the drive finished,
  not at the next frame. AI Shougi loads 175 one-block files after its title: 1.2 frames a
  file on the console, 2 here, so the load ran 3 s long and every press after it landed
  somewhere else; its Opera match went from 13% to 99%. Escape from Monster Manor's and
  Quarantine's loads still match. `TDORT_OLD_REQ_COST`.
* A PAL game shows the whole 288-line PAL field, as a European console does: its 320-wide
  screens (PAL is the default display type there) are centred in it, and only a screen
  made as NTSC sits in the top 240 lines. Battle Chess's 244-line board lost its last 4
  lines and every picture sat high; on the European BIOS its Opera match went from 38% to
  75%, and Syndicate's is 97.7%. `TDORT_OLD_PAL_FIELD`.
* Battle Chess's European disc is a PAL disc: it shows a "This is not a PAL TV system!"
  picture (notpal.cel) on an NTSC console. The converter now takes that picture's name
  as a sign of a PAL disc, as it does Powers Kingdom's "Unknown screen refresh rate"
  message, so the game runs at 50 Hz as on a European console.
* A screen shorter than the display is centred, as the OS's display list shows it: Johnny
  Bazookatone's 192-line screens start on line 24 and Doom's 200-line ones on line 20.
  Both showed from the top, so every frame sat too high; their Opera matches went from
  0.6% to 77.7% (Johnny Bazookatone) and 24.9% to 95.1% (Doom). `TDORT_OLD_SCREEN_TOP`.
* Comparisons of PAL games: the recording said 60 frames a second for a game running at
  50, and the console ran at 60 (NTSC), so Syndicate's PAL demo looked 20% fast and its
  film drifted 10 s ahead. The recording now gives the game's rate, the console is run in
  PAL mode for a PAL game, and thumbnails take a 240-line picture from a 288-line field as
  a PAL console shows it. Syndicate went from 26.6% to 97.6%. `TDORT_OLD_REC_FPS`,
  `COMPARE_OLD_PAL`.
* Japanese games that check for the Kanji ROM (Sword & Sorcery) stopped on a "no Kanji
  ROM" message on the emulator and scored nothing. Comparisons give Opera a Kanji ROM when
  one is next to the BIOS (`panafz1-kanji.bin`; see tools/reference/README.md).
* Olympic Games (the demo) sat on a black screen for 25 s; the console shows its menu
  after 6. It takes the memory left after its pool in 52-byte blocks until AllocMem fails,
  then bubble-sorts its list of them. Here the 128 KB that games aren't told about could
  be taken that way too, so it got 4,100 blocks where the console has at most 1,750, and
  the sort took 20 s. Small requests now stop short of that memory as well; its black
  screen lasts 4.4 s. `TDORT_OLD_SMALL_FLOOR`.
* Loads of many small files ran long. Opening a file waited for its own drive time and
  then the first read waited again, so each file took 3 to 4 frames where the console
  takes 1.5. Quarantine's level load took 644 frames (the console's: 488); now 571, and
  its Opera match went from 92.5% to 95.3%. An open still waits for reads queued before
  it (Casper's film), and Escape from Monster Manor's loads still match the console's.
  `TDORT_OLD_OPEN_SELF`.
* The first SPORT transfer in a frame goes in that frame's vertical blank. V-Goal Soccer
  '96 waits for the blank with a timer and then clears its next buffer; that clear waited
  for another blank, so its 60-a-second title scene ran at 30. Its Opera match went from
  54.1% to 72.8%. A second transfer in the same frame still waits, as Mortal Kombat II
  needs. `TDORT_OLD_SPORT_BLANK`.
* Music streamed through fixedstereosample (Slayer, Escape from Monster Manor, Fun 'n Games,
  Creature Shock) played at the wrong speed. That player reads 16-bit stereo whatever the
  sample says, and these games stream 44.1 kHz stereo music through 1-channel sample
  buffers; read in the sample's format, each 20 KB buffer lasted twice as long. Slayer now
  refills its music buffers every 7 frames, as on the console (it was every 14). The
  "...sample" players are 16-bit and read in the instrument's channels.
  `TDORT_OLD_SAMPLE_BITS`. And a game's disc reads take the drive's time even before it
  starts a second task (`TDORT_OLD_SOLO_LOAD`).
* Comparisons keep short taps short: a release that comes within half a second of its
  press is placed the same time after the press on the console, not by picture (a menu
  changes on the press, not the release). Slayer's 6-frame menu taps had become 1 to 74
  frames long on the console, so some were missed and some repeated. `COMPARE_OLD_TAPS=1`:
  releases are placed like presses.
* Film and loading timing, found with the -Opera batch scores (Gex 8.6%, Casper 29.9%):
  - Gex skipped its intro film and went straight to its menu, 50 seconds ahead of the
    console. Its film player sends its disc reads with SendIO and IO_QUICK; a read the drive
    can't finish at once runs in the background on the console, but here the player slept
    through each 116 KB read, fell 23 frames behind its own sound and gave the film up. It
    also got a "control button update" as it started, which the console's broker only sends
    on a change. The film now plays in step with the console. `TDORT_OLD_QUICK_SENDIO`,
    `TDORT_OLD_FIRST_UPDATE`.
  - Casper started its logo and intro films 1.9 s and 3.2 s early. Loading an instrument
    reads its .dsp file from the disc, behind any reads already queued: the film's sound
    decoder waited behind the film's own eight 128 KB buffer reads. Instrument loads now cost
    their disc time, and a file opened while the drive is busy waits its turn. Casper's
    intro now stays within a frame or two of the console from the first logo to the film.
    `TDORT_OLD_INS_LOAD`, `TDORT_OLD_OPEN_BLOCK`.
* A texel of a cel turned a quarter (HDX and VDY zero) is drawn as the upright rectangle it
  is, the pixels whose centres it covers. Drawn row by row with both span ends included,
  texels smaller than a pixel wrote each pixel twice: Escape from Monster Manor's facing
  walls wrote 22,684 pixels where the Opera reference draws 11,342, and a translucent
  turned cel would blend twice. The first walking picture now draws 49,963 pixels against
  the console's 49,923 (it was 73,522), and looks the same. `TDORT_OLD_TURNED_FILL`.
* A synchronous SPORT request (DoIO on the VRAM mover: screen clears, page copies) waits
  for the next vertical blank, when the console moves the data. Mortal Kombat II (v12.0)
  clears its screen that way every frame while a music thread one priority below starts the
  music; returning at once, the main thread never slept, the music never started, and the
  game sat on a black screen waiting for it. It now plays through its story, character
  select and fights. `TDORT_OLD_SPORT_WAIT`.
* Discs whose directories don't flag their last entry (Mortal Kombat II v12.0, The Eye of
  Typhoon) failed to convert with "corrupt directory entry": the reader went on past the
  last entry into unused bytes. It now stops at the directory block's first free byte, as
  the 3DO's file system does. `TDORT_OLD_DIR_END`.
* The diagnosis no longer calls a DEADLOCK when a thread fell asleep in the last 2 seconds:
  it was woken a moment ago and will be again. ESPN Baseball waits for a sound cue about
  every 66 frames, and a test that ended 64 frames into one wait was reported as a
  deadlock. `TDORT_OLD_DEADLOCK`.
* Escape from Monster Manor's 3D draws at the console's pace. Its two facing walls are
  rectangles turned a quarter, which the cel engine (and the Opera reference) draws span by
  span, at the cost of their pixels; they were charged per texel, 100,000 texels a picture
  more than the console, and the first walk drew 90 pictures where the console draws 108
  (now 112). Pictures per held direction now match the console within 3 to 6% (the corridor
  walk was 150 against 126, now 151 against 142). `TDORT_OLD_TURNED_RECT`.
* Opening a file costs drive time (finding it, moving the head, whole last sectors): 1.5
  frames of reading a file, measured in Opera while Monster Manor loads its first level (670
  sectors in 170 requests took 324 frames where the data alone takes 252). That level now
  becomes ready within 3 frames of the console's (it was a second early). Every game's loads
  are a little slower, as on the console. `TDORT_OLD_OPEN_WAIT` (`TDORT_CD_OPEN_BYTES` sets the amount).
* Disk stream reads (ReadDiskStream) wait for the drive, as synchronous reads already did.
  Escape from Monster Manor loads each level (about 1 MB) through disk streams; that took
  no time here, so its first level opened 3.8 s sooner than on the console (now 0.9 s), and a
  replayed walk began 3.8 s further into the level, ending in a different room. A 46-second
  walk now matches the console for its first 32 seconds. Other games that read streams load
  a little slower, as on the console. `TDORT_OLD_STREAM_WAIT`.
* Batch tests can compare every game with the Opera emulator (`-Opera`): the same disc and
  buttons, lined up by sound and picture, scored as the share of frames that look the same
  once the console has booted (`compare.py` now writes `summary.json`). The diagnosis
  verdict's "Log problems" no longer lists save files that don't exist yet, or failed
  AllocMem calls of a game still reading the controller (memory probing): they were most of
  a batch's problem list. `TDORT_OLD_REPORT_NOTES`.
* Audio calls checked against the console's audio folio. Errors are the folio's own codes
  (AF_ERR_..., with `TDORT_OLD_ERROR_CODES`). Release/Stop/Pause/Resume/BendInstrument and
  Start/Release/StopAttachment refuse anything that is not an instrument (attachment) with
  AF_ERR_BADITEM instead of succeeding. SignalAtTime, AbortTimerCue and SleepUntilTime need
  a cue the caller owns (AF_ERR_BADITEM, AF_ERR_NOTOWNER): any number used to get a signal
  bit made up for it. A cue already waiting for its time cannot be posted again
  (AF_ERR_INUSE, the first time stands); it used to signal twice. `TDORT_OLD_AUDIO_RULES`.
* The cel engine follows the target bitmap's CE control word (SetCEControl): B15POS and
  B0POS decide the written pixel's bit 15 and bit 0 (0, 1, or the decoder's own), SWAPHV
  swaps them, and PDCLSB (packed cels) or the preamble's TLLSB (unpacked cels) the blue
  LSB of a decoded colour. Bit 15 matters to the display: with a VDL colour table it shows
  the pixel's own colour. Club 3DO, Creature Shock and Slam 'n Jam '95 clear B15POS;
  before, every bitmap was drawn as with the default. ASCALL, CFBDSUB and CFBDLSB are
  still not modelled (nor in Opera) and are logged. `TDORT_OLD_CE_CONTROL`.
* Rotated, skewed and perspective cels are drawn row by row, as Opera does: corners cut to
  whole pixels, every pixel row from the top corner down crosses two edges, and the span
  between them is drawn with both ends. A texel narrower than a pixel still marks the
  pixels it passes through; testing pixel centres dropped them. DrawTo now draws its line
  as the folio does, a skewed one-pixel cel: Battle Chess's selection outline has the
  console's two-pixel slanted edges. `TDORT_OLD_QUAD_CENTRES`, `TDORT_OLD_DRAWTO`.
* The batch test presses Play/Pause singly again and watches for a pause screen instead
  (`TDORT_AUTO_RESUME`): when the picture was moving, then froze within a second of a
  Play/Pause press and stayed frozen two more seconds, it presses Play/Pause once more.
  Pressing in pairs (Dec 7 batch) only moved which games ended paused: Club 3DO,
  Creature Shock, Samurai Shodown and Who Shot Johnny Rock sat on their pause screens.
* Graphics calls checked against the console's graphics folio. Errors are the folio's own
  codes (GRAFERR_..., with `TDORT_OLD_ERROR_CODES`). A task may draw into, display, clip or
  recolour only a screen or bitmap it owns or has opened, and opening a screen opens its
  bitmap too, as on the console (Return Fire's Choose program draws into its launcher's
  screens that way); OpenItem now records what each task opened. DisplayScreen checks its
  second screen (same group). AddScreenGroup/RemoveScreenGroup refuse a group added twice
  or not added. ReadPixel/WritePixel/GetPixelAddress count from the bitmap's corner within
  the clip window's size and report pixels outside it; WritePixel moves the pen. A bitmap's
  cel engine control word starts as the console's default and SetCEControl sets it (the cel
  engine still draws as with the default; a game using other bits is logged once). FillRect
  is drawn as a cel, as the console does (`TDORT_OLD_GFX_PRIMS`). All with
  `TDORT_OLD_GFX_RULES`.
* An audio cue gets its signal when it's made, the creating task's lowest free bit, as the
  audio folio does; it used to get one the first time it fired, from the top bit down.
  Cannon Fodder's music thread waits on 0x100, the bit its first cue has on the console,
  and its front end signals it there. `TDORT_OLD_CUE_ALLOC=1`.
* Oyaji Hunter Mahjong went black after its first movie. Its launcher sends the movie
  program one message twice; the second carries where to write the next scene's number.
  When the movie ends, the program replies to that message (still waiting on its port) and
  then reads it. On the console that reply is refused because the message hasn't been
  received yet; here it went through and blanked the pointer, so the program never named
  the next scene. ReplyMsg now refuses a queued message, and the game goes on into its
  story scenes. `TDORT_OLD_REPLY_QUEUED=1`.
* Powers Kingdom (Europe) showed torn stripes: it draws 384-wide PAL screens, and the display
  read every screen 320 pixels wide. The display now reads a screen with its bitmap's own
  line width and shrinks 384x288 to 320x240. `TDORT_OLD_DISPLAY_WIDTH=1`: 320 wide.
* Frame rates now follow the console's, measured scene by scene against the Opera reference
  (`tools/reference/compare.py`) in Super Street Fighter II Turbo, Escape from Monster
  Manor, Alone in the Dark, Captain Quazar, Pro Yakyuu, John Madden Football, Jurassic Park
  Interactive, Real Pinball and Burning Soldier. Five changes, each with an off switch:
  - DisplayScreen no longer ends the frame (it only sets what the next field shows, as on
    the console). Street Fighter's fights ran at half speed: its loop waits on its own
    1-field timer, so it waited twice. Its round timer now drops 1.5 a second, as on the
    console. `TDORT_OLD_DISPLAY_WAIT=1`.
  - The cel engine's time is counted as the Opera reference counts it (9 million pixels a
    second; mapped cels per opaque texel; 64 clocks per CCB) instead of half a clock per
    pixel written. Monster Manor's walls squeeze 300,000 to 600,000 texels a frame into
    60,000 pixels; it ran at 30 to 60 frames a second where the console runs at 11 to 28,
    and now runs at 12 to 21. `TDORT_OLD_CEL_TIMING=1`.
  - Frames end on a fixed timeline, so a frame that overruns (a 4-frame cel list) takes
    time from the next ones; before, every frame got a full budget and the overrun was
    lost. `TDORT_OLD_FRAME_BUDGET=1`.
  - A multiply costs 1 to 16 cycles by its multiplier, as on the ARM60, instead of 4.
    Fixed-point 3D code mostly pays 10 to 16. Takes effect when a game is converted
    again. `TDORT_OLD_MUL_TIMING=1`.
  - Operamath's matrix and vector calls cost what the console's routines spend.
    Alone in the Dark's 3D ran at 52 to 60 frames a second where the console runs at 30;
    with these two changes it runs at 30. `TDORT_OLD_MATH_TIMING=1`.
  Street Fighter's intro now keeps pace with the console from start to end (it drifted by
  up to 9 seconds). Still different: Casper's intro movie (30 frames a second, the console
  about 17; not drawing time, the console's CPU is mostly idle there) and Alone in the
  Dark's opening (20 against 17.5), both as before these changes.
* Pro Yakyuu Virtual Stadium crashed right after its first save (its timer thread jumped
  into garbage). The game finds the size of its save by listing `/nvram` and reads the
  entry's block count, which for NVRAM is the size in bytes: NVRAM files use 1-byte blocks.
  The listing here gave disc-sized 2048-byte blocks, so the 16928-byte save was 9 blocks;
  the game took a 9-byte buffer for its 14-team table, wrote 1 KB into it and over the
  timer thread's stack. NVRAM entries now have 1-byte blocks, as their file status already
  said. Found by running the game on the Opera reference, where the table lies far from
  that stack. The game now saves and goes on to its menus, schedule and league leaders.
  `TDORT_OLD_NVRAM_BLOCKS=1` lists NVRAM files with 2048-byte blocks again.
* Sampler III crashed (a jump to 0) when you picked something in its menu: its Section1
  program frees its joystick thread's stack with a size of 0 while the thread runs. Here
  the whole block went back to the pool, the music thread was given that memory and wrote
  over the stack. A size-0 free of a block that is still a running thread's stack is now
  ignored. Sampler III runs its sections, goes back to its menu and starts the demos (PGA
  Tour's EA logo, for one). A first version ignored every size-0 free, as the console's
  kernel does; that made Escape from Monster Manor and Konpeki no Kantai run out of memory
  (the Dec 3 batch: exit code 20, and a crash after a failed allocation), because their C
  libraries free every block with a size of 0 here. Those still free the whole block.
  `TDORT_OLD_FREE_ZERO=1` frees the block in every case.
* Carrier: Fortress at Sea quit with code 1 at start-up ("cannot load
  $audio/dsp/fixedmono8.dsp"): it opens the system's sound instruments by path through
  `$audio`, which the console's boot program defines (with `$folios`, `$devices`,
  `$drivers`, `$tasks` and `$scripts`, all under `$boot/System`) before any script runs.
  Only the scripts' aliases were known here. The six are now there, and a game or script
  can still redefine them. Carrier plays its Panasonic logo movie and goes on into the
  game. `TDORT_OLD_SYSTEM_ALIASES=1` leaves them undefined.
* 60 fps: Crash 'n Burn's races draw a picture every third refresh on the console (20 a
  second; 15 standing still), as fast as its CPU and cel engine allow, and never more often
  than every second refresh: the race loop waits until a number of refreshes computed from
  a target rate have passed, 2 or more. A patch makes that 1, and the pause menu's 60 fps
  switch applies it and runs the console four times faster with the clock kept to real time
  (see Patches and cheats): 60 pictures a second, the cars where they would be at 20. At 4x
  the PC's frames came close to a refresh with several cars on screen and races slowed
  down: the speed-up now follows the PC's frame time (fewer pictures, never a slower race),
  and turned texels at 2-4x step their edges without a division per row (about 4% faster,
  the same pixels). The finer picture is drawn by up to 12 workers (was 6; a 20-core PC had
  most idle), and the per-frame helper threads are kept instead of started every frame. A run that
  was also collecting pictures (16,949 new in one race session) had frames of 60-120 ms while
  each new picture was compressed and saved mid-frame: they are saved on a thread of their
  own now (the same files; the worst frame in a test went from 552 ms to 22 ms). Save
  states are version 13 (the clock's correction), 10 and up still load. The converter adds
  the patch to Crash 'n Burn's `patches.cfg`.
* 60 fps: Killing Time draws a picture about every fifth refresh on the console (11 a
  second). It waits for just one refresh after each picture and moves and turns by the
  time that passed, so it needs no code change: the 60 fps switch at 4x gave 30 pictures a
  second (each took a little over one refresh to make), at 6x 60. A 60 fps section can now
  say how fast (`boost=6`), and the converter adds one with no writes to Killing Time's
  `patches.cfg`, recognised by its program's first instructions (two releases known). A full turn holding Right
  took 1.44 s at 11 pictures a second and 1.23 s at 60 (the game loses a little time on
  each slow picture). `TDORT_OLD_FPS60_BOOST=1` keeps 4x.
* For a game with a 60 fps section, `tdort.log` says every 10 seconds how many new pictures
  a second it drew and whether the switch was on, so a game can be tried with a test
  section and one log (see Patches and cheats). Measured here: Killing Time 11.1 off, 60.0
  on, the same as counting changed snapshots. `TDORT_OLD_NO_PICTURE_COUNT=1` leaves it out.
* Real Doom (a homebrew build of 3DO Doom) hung on entering a level and showed a black screen.
  It asks for 128,000-byte screens in video memory, then clears each as 63 whole 2 KB pages; the
  next block, packed right after the third screen, held its texture records, which lost their
  buffer pointers to that clear, and drawing then wrote over the game's own code. Video memory
  of a page or more is now given in whole pages from a page boundary (`TDORT_OLD_VRAM_PAGES=1`:
  packed). Its display lists start with 20 blank lines, then the view and status bar from one
  buffer; the runtime showed the first entry's buffer (none), so the screen stayed black. The
  first entry that shows memory is now shown from the line it starts on, and a list set on the
  screen already showing takes effect at once (`TDORT_OLD_VDL_BANDS=1`: as before). It lights its
  floors and ceilings by copying them from a textured buffer through cels whose colour is the
  light (pixel processor multiplier select 2). That select takes each channel's divide from the
  colour's own low 2 bits, as the console's cel engine does; the runtime used the PIXC's divide,
  so the light colours (2A61, 6D53, ...) tinted floors green and purple
  (`TDORT_OLD_PIXC_MS2=1`: as before). Its display list also loads darker colours from line 20,
  where the view starts; the runtime looked the colour table up by buffer line, so the top 20
  lines of the view used the blank lines' standard colours and showed as a light band, and the
  status bar's top labels took the view's colours and came out too dark. The table is now read
  by the line of the picture (`TDORT_OLD_VDL_CLUT_LINES=1`: by buffer line). And its list's
  display control turns off the colour-table bypass for pixels with bit 15 set, which the
  runtime always allowed: those pixels showed their raw colours, as bright speckles on distant
  walls and stray lines elsewhere. A list that turns the bypass off is now obeyed
  (`TDORT_OLD_VDL_BYPASS=1`: bit 15 always bypasses). Measured against the reference emulator's
  memory and picture at the start of E1M1: the frame buffer is identical and the picture within
  3 levels in 255 on average (the emulator's output has 5-6 bits a channel). A save state now keeps where
  the picture sits (version 16): one loaded while the game was paused showed the view from the
  top, with the light band back, until the game set its display again. At 2x-4x internal resolution two more
  faults showed. Its monsters had black stripes: it turns each sprite a quarter from a scratch
  strip of its screen with a cel of two-line rows half a pixel apart, and only one line of each
  pair lands on a pixel at 1x; the finer picture drew both, and the other lines are dark. It now
  draws only the lines that drew something at 1x, each widened over the line it hides
  (`TDORT_OLD_HALF_LINES=1`: every line). And thin red and dark lines showed on floors and
  ceilings: those are lit at 1x from another buffer, and the finer picture took only the pixels
  whose value changed, so where a lit pixel came out the same as last frame the previous
  frame's finer detail (a fireball's edge) stayed. Every pixel those cels write now replaces the
  finer picture's (`TDORT_OLD_READ_OTHER_SYNC=1`: only changed values). The episode film after choosing a level
  showed the wrong picture in its bottom 40 lines: its display list shows 200 lines from the
  screen and the last 40 from a strip elsewhere in memory, and the runtime showed all 240 from
  the screen, so the bottom was the top of the next screen. Entries that show other memory are
  now shown too (`TDORT_OLD_VDL_STRIPS=1`: only the first entry's memory; save states are
  version 18).
* Shock Wave: the engine and weapon sounds were missing (issue #13). They aren't recorded
  sounds but patches: instruments built from the DSP's building blocks with the patch tools
  (`TravelInst.pch.ins`: noise through a filter; `PlayerShot.pch.ins`: noise through a ringing
  filter with pitch and volume envelopes; `Cockpit.pch.ins`: a filtered sawtooth). The runtime
  only knew instruments by name, so these played nothing. Their files describe the patch in
  words (the CRDC chunk), and they are now played from that: noise, oscillators, a
  state-variable filter and envelopes (`TDORT_OLD_NO_PATCH=1`: silent as before). The filter's
  scales and the blocks' levels were fitted to recordings of the console (the Opera emulator)
  flying and firing in the first mission: the engine comes out within about 1.3 times the
  console's level with the same balance of low and high, the gunfire within about 4 dB.
  After that fix the reporter heard the shot at a different pitch from the console, and the
  voices in the films and briefings crackle. The shot's filter rings: its Resonance of -32000
  makes it sing at its frequency, a zap that follows the pitch envelope and peaks near 2.8 kHz.
  Damped as before, it was a lower, duller noise (4% of its sound at 2.5-3 kHz; 26% on the
  console). The filter's damping and frequency scales were fitted again to the console's shot,
  and a ringing filter is turned down by the square root of its damping to keep the shot's
  level; the engine hum comes out a little quieter, closer to the console
  (`TDORT_OLD_PATCH_FILTER=1`: as before). The voices are 22 kHz compressed (SDX2) samples
  played at half speed, and only uncompressed samples were interpolated: each sample was held
  for two frames, a step heard as crackle, with 2-3 times the console's sound above 8 kHz.
  Compressed samples played slower than one a frame are now interpolated too; the intro
  film's sound then matches the console's in level, sample-to-sample steps and sound above
  8 kHz to within a few percent
  (`TDORT_OLD_CODEC_STEPS=1`: as before). Save states are version 17 (the decoder's previous
  frame).
* Shock Wave: Operation JumpGate (issue #13): its missiles were almost silent and its lasers
  too high. The missile plays the cockpit patch, a sawtooth through a filter with its
  Amplitude wired to both, at about a fifth of full level; the runtime applied the level at the
  sawtooth and again at the filter, which left it at about 200 in 32767. Oscillators in a patch
  now play at full level whatever drives their amplitude, as the noise and envelopes already
  did (`TDORT_OLD_OSC_AMP=1`: scaled); the original Shock Wave's engine hum is unchanged. The
  lasers are 44.1 kHz SDX2 sounds started through `dcsqxdmono.dsp` with a rate of 44100; that
  decoder plays at a fixed 44.1 kHz (it has no Frequency knob), but the runtime took the rate
  as the knob and played them 2.7 times too fast. The full-rate decoders (`dcsqxdmono`,
  `dcsqxdstereo`, `adpcmmono`, `adpcmstereo`) are now fixed rate (`TDORT_OLD_DECODER_RATE=1`:
  as before). JumpGate needs a Shock Wave save to start, as on the console.
  The voices and effects in both games still sounded thin. Their cockpit and effect sounds are
  5.5-11 kHz samples played through `sampler.dsp`, whose Frequency knob (default 0x8000) gives
  the recorded speed at 0x8000; the runtime used 0x4000, so they played twice too fast. In Shock
  Wave's flight the cockpit hum peaked near 470 Hz (55-170 Hz on the console); now 55-120 Hz,
  and the flight sound's balance of low and high is within a few dB of the console's below 6 kHz
  (`TDORT_OLD_SAMPLER_RATE=1`: 0x4000, as before). Real Pinball also uses `sampler.dsp`: if its
  effects now sound too low, that switch brings back the old speed.
* Shock Wave, Operation JumpGate, Shock Wave 2: the sounds built from the DSP's blocks (the
  engines, the cockpit hum and beeps, the shots, the missiles) were fitted by ear and by
  recordings of play. They are now measured: a small program for the 3DO itself
  (`tools/reference/dspprobe`) plays the console's noise, sawtooth and filter, and the games'
  own patch instruments, at known settings on the reference emulator, and `analyze.py` reads the
  recording. What it showed: the filter is a state-variable filter whose Frequency knob is its
  coefficient (knob / 32768) and Resonance its damping, so at Resonance 0 it rings at its own
  frequency and keeps ringing, and in a patch negative Resonance makes the ring grow to full
  level; starting an instrument doesn't clear the ring; noise is not white (little below 250 Hz,
  neighbouring samples anti-correlated) and Amplitude scales it, the sawtooth and the envelopes.
  The cockpit beep (Shock Wave and JumpGate) is a sawtooth at 8.8 kHz with the filter ringing at
  7.35 kHz: it now plays as on the console (it was 5.5 kHz and 3.5 kHz, a quarter as loud). In
  JumpGate's flight every band from 0 to 16 kHz is within 3 dB of the console's (the beep's band
  was 20 dB down). Shock Wave's shots ring up over a burst to the console's level (they were a
  quarter as loud; 1.6 thousand rms in a burst, the console 1.7), and its flight sound's high end
  is close to the console's (it was 10 dB short above 3 kHz); its engine is still a few dB louder
  around 100 Hz (`TDORT_OLD_DSP_BLOCKS=1`: as before).
* Shockwave 2: the sweep heard as the cockpit starts up and the sounds of the A and C buttons
  were silent. They come from the game's one patch instrument (noise and a sawtooth, mixed by
  an add block, into a filter). Its links name the output they come from ("connect Filter output
  to Output"), and the runtime skipped such links, so nothing reached the output; the add
  block's two inputs were dropped too. Both are read now, and knob values above 32767 wrap to
  16 bits as on the console (the knobs' range is 0-65535). `dspprobe/mondoprobe.c` plays the
  patch on the reference emulator: its sawtooth and filter settings match to within 1 dB, and
  in play the start-up sweeps and the A and C sounds match the emulator's level and timing; the
  tail of the A sound, which is noise, is 2-3 dB quieter (`TDORT_OLD_PATCH_LINKS=1`: as before).
* Road Rash: the music during a race was silent. The game builds its race music's instruments
  (`sampler.dsp` players, a `mixer8x2.dsp` and a guitar and bass patch) from images in memory
  without giving them a name; the runtime called them "custom" and passed their input through, so
  the music's mixer never reached the output. The name stored in each image is used now
  (`TDORT_OLD_TEMPLATE_NAME=1`: "custom"). The guitar and bass patch plays each note's sample
  through a sample player inside the patch, which patches didn't have; it plays the samples
  attached to the instrument like `sampler.dsp` (`TDORT_OLD_PATCH_SAMPLER=1`: silent). A knob
  whose range is wider than 16 bits (the patch's Frequency, default 33000) keeps its value. Found
  by an audit that lists every instrument each game creates (`TDORT_AUDIO_LIST=1`); in the other
  13 games tested every instrument is one the runtime plays.
* The European 3DO Interactive Sampler plays its Orion Off-Road demo. Its launcher leaves a note in the
  console's memory and crashes the console on purpose, by a write to address 0; the disc starts again,
  finds the note and runs the demo. The converted game closed there, and played the demo only when
  started again by hand. It starts again by itself now, in the same window (`TDORT_OLD_REBOOT=1`: closes).
* Syndicate's intro film ended 0.7 s early. The game shows it for a fixed number of passes of its loop,
  one a field unless decoding a picture takes longer, and the converted game decoded about 5% faster:
  the console's disc driver uses some 2,600 clocks for each sector that streams in
  (`TDORT_OLD_SECTOR_COST=1`: none), and its OS 9,000 clocks a field, not 5,000 (`TDORT_FRAME_CLOCKS`).
  The film now ends with the console's. Bust-A-Move's demo, which gained 1.25 s in a minute, stays within
  0.1 s; Doom gains 1.1 s in 135 s instead of 1.6, and Slam 'n Jam '95 a little less than before.
* Jurassic Park Interactive's films were 3.7 dB too loud and Flopon World 4 dB. The first connects its
  film player's left and right output, then an "Output" it doesn't have, which the console refuses
  (`TDORT_OLD_CONNECT_NAME=1`). The second connects left and then right to one mixer input, where the
  second replaces the first (`TDORT_OLD_CONNECT_ADD=1`). Both are within 0.1 dB of the
  console now. Virtuoso tries "Output" first and its two sides after that: its music was 6 dB too quiet.
* MegaRace's speech was up to 3.5 dB too loud. It plays each sentence on two voices, and making the second
  takes the console about 4 ms, which gives a slight echo; here both began at once
  (`TDORT_OLD_VOICE_START=1`).
* The diagnosis and the batch test name a black screen: The Perfect General, Family Feud and Naoko to
  Hide-bou ended the play test on one, and were listed as waiting for a button
  (`TDORT_OLD_BLACK_SCREEN=1`).
* Five discs that stopped or crashed in the ten-minute play test of all 372:
  - PaTaank stopped for good: a task ended while holding a semaphore, and the one waiting for it
    never got it. It is handed on now, as on the console (`TDORT_OLD_SEM_END=1`).
  - Samurai Shodown ended itself after the second fight: SetItemOwner didn't change the owner
    in the item's own structure, which the game reads (`TDORT_OLD_OWNER_FIELD=1`).
  - Sample This! crashed after a few films: the structures of ended tasks stayed in the middle of
    memory. They are given back when memory runs out (`TDORT_OLD_DEAD_TASKS=1`).
  - Woody Woodpecker's cartoon froze after some minutes: the player cancels thousands of disc
    reads, and each still took the drive's time (`TDORT_OLD_ABORT_TIME=1`). Save states: version 25.
  - The European 3DO Interactive Sampler crashed starting its Dragon's Lair demo: its menu writes
    through a null pointer, which here was the main program's code. Such writes by another program
    are dropped (`TDORT_OLD_PROTECTION=1`).
* MegaRace crashed after about ten films. It loads a 66 KB sound for each film, attaches it to an
  instrument and unloads only the instrument; the console frees the attached sound with it, here it
  stayed until a film found no memory. Unloading an instrument or its template now takes the attached
  sounds and envelopes and the instruments made from it along (`TDORT_OLD_UNLOAD=1`).
* Three faults found by ten minutes of random play in 174 games. Insector War hung on its character
  selection: it waits for a sound by the length of another, longer one, which ends on the console
  because a finished sound's channel is on a block of silence far away
  (`TDORT_OLD_WHERE_ENDED=1`). Gateway to English stopped after about 9 minutes: the names of deleted
  items and the arguments of programs were never given back and filled the runtime's own small area
  (`TDORT_OLD_NAME_LEAK=1`); seven more games filled it. F1GP ran out of memory and quit: an older
  C library asks the kernel to free a thread's stack without saying which, and it was ignored; such
  stacks are now reclaimed when memory runs out (`TDORT_OLD_STACK_TAG=1`). Save states: version 24.
* Super Street Fighter II Turbo crashed when left on its demo loop for about 6 minutes. It unloads its
  fighters' code after a demo fight but still calls into it on the next frames; a thread's structure
  was put over that code in between. The system's structures now have pages of their own, from the
  bottom of memory, as on the console (`TDORT_OLD_ITEM_PAGES=1`). Save states: version 23.
* BioFury hung a few seconds into play. It fades a sound out by reading the volume knob's current
  value and setting it a step lower until it reaches 0; the value was never given, so the loop did
  not end (`TDORT_OLD_KNOB_VALUE=1`).
* Space Hulk's sound effects were about 9 dB too loud and badly distorted. It sets mixer gains far
  beyond full level, which the console limits to the range in the mixer's file, 0 to 0x7FFF; so are
  every system player's volumes now (`TDORT_OLD_KNOB_RANGE=1`).
* Ten faults found by the first comparison of the whole collection (372 discs) with the
  reference emulator:
  - Winning Post's music was silent after its opening. A task that sleeps in WaitPort (or WaitIO
    with a reply port) until a message comes uses up the port's signal on the console; here it
    stayed set, and the music program, waiting next for its signals, took it for a new command
    and faded the tune out as soon as it started (`TDORT_OLD_PORT_SIGNAL=1`).
  - Lucienne's Quest: most of its music was silent. It fills in its fade's points after making
    the envelope, just before starting it; the console reads them where they are, and so does
    the runtime now, when it starts (`TDORT_OLD_ENV_COPY=1`).
  - Yamada Kamachi Bijutsukan's music played once and stopped. A compressed file's loop points
    were placed as if it were not compressed, past its end, and the loop was dropped
    (`TDORT_OLD_LOOP_RATIO=1`). Takeru and four more discs load such files.
  - Paddock Note '95's race music stopped after one play: its loop ends at an odd last byte, and
    rescaled for a 16-bit player that came out a frame past the end (`TDORT_OLD_LOOP_END=1`).
  - Star Control II had no music after its opening film. It picks a player for each file by its
    compression, width, channels and rate, and a compressed file's width was given as 1 byte; the
    console gives the width before compression, and the whole file's length for a scanned one
    (`TDORT_OLD_SAMPLE_INFO=1`).
  - Dragon Tycoon Edge's MIDI music stopped when its notes were used up. ScavengeInstrument names
    the instrument that is best taken over; here it made a new one, which the music library
    didn't know (`TDORT_OLD_SCAVENGE=1`).
  - MegaRace's effects were silent. Their files say 0 frames; the console plays what the sound
    chunk holds (`TDORT_OLD_ZERO_FRAMES=1`).
  - Virtuoso and National/Panasonic Collection showed only the top 64 lines. They send a display
    list with an entry for each line, from the buffer's second line; up to 288 entries are read
    now, and a PAL game's list fills the PAL field (`TDORT_OLD_VDL_LINES=1`).
  - National/Panasonic Collection's gold backgrounds had black specks: its pictures' display lists
    give a background colour for each line, which is what a 0 pixel shows
    (`TDORT_OLD_VDL_BACKGROUND=1`).
  - Live! 3DO Magazine CD-ROM 3's Alone in the Dark demo stayed black. A program started without
    a priority gets its starter's, not 100 (`TDORT_OLD_PROGRAM_PRI=1`). 91.8% before, 98.3% now.
* Slam 'n Jam '95's demo ran up to 4% fast. It waits until the timer device's vertical blank count
  has gone up by 4 since a picture began, and the runtime worked that count out from the clock,
  so it stepped part way through a field and one picture in five was a field short. The vertical
  blank moves the count on now (`TDORT_OLD_VBL_COUNT=1`: as before). And the event broker takes
  time: on the console each message to a game costs 10,208 clocks with the switch there and
  back, and this game gets one every field (`TDORT_OLD_EVENT_COST=1`: none).
* Slam 'n Jam '95's crowd and court sounds and Real Pinball's effects played an octave high and
  thin. Both games start them through `sampler.dsp` with `AF_TAG_FREQUENCY` (0x4000, 0x2000 and
  so on; 8192). The runtime doubled that value for players whose recorded speed is 0x8000, a rule
  made for Real Pinball from a comparison that wasn't in step. Each instrument file says how its
  knob's value is converted, and every sample player's, on all 26 discs checked, says not at all,
  so the value now goes in as it is, like `AF_TAG_RATE`'s (`TDORT_OLD_FREQUENCY_DOUBLED=1`:
  doubled). Slam 'n Jam's demo, 40-120 Hz: 5.2 dB down before, 0.5 now, and 150-800 Hz from 2.7
  dB up to level; Real Pinball's Demonstration, in step throughout, was up to 11 dB out and is
  within 0.5 dB in nearly every band. Super Street Fighter II Turbo's fight sounds and one of
  Gex's come closer too; 22 other games are unchanged.
* Real Doom: its level music was dead centre and 3 dB louder than on the console. It plays it
  through `adpcmst2.dsp`, which decodes two ADPCM streams, `InFIFO0` for the left speaker and
  `InFIFO1` for the right, and the game feeds it two chains of buffers, one per stream. The
  runtime played it as one mono player, so the two sides were added and sent to both speakers.
  Each stream now goes to its own side (`adpcmstereo.dsp` is built the same way and is treated
  the same; none of the tested games starts it). The music's level and left/right balance match
  the emulator's to 0.1 dB (`TDORT_OLD_ADPCM_FIFOS=1`: as before).
* Blade Force: the helicopter's rotor sound was missing, so the mission was 4 dB quieter than on
  the console (7 dB at 250-400 Hz) and silent as it began. The sound is a patch saved as
  `BladeData/Sounds/Copter.dsp`: red noise through a filter whose frequency a pulse LFO swings,
  by way of a `timesplus` block. Only `.pch` files were read as patches, so it played as an
  unknown instrument; read as one, its `timesplus` block passed nothing on (the parser lowercases
  `inputA`), its noise ignored its rate and its LFO ran 256 times too fast. A game's own `.dsp`
  file with a patch description is now read as a patch (the system's are not; none of the other
  tested games has one), `timesplus` gives A x B + C, `rednoise` joins a new random value at its
  rate to the last with a straight line, and `_lfo` oscillators run 256 times slower with their
  pulse width. The mission's level and every band from 40 Hz to 2 kHz match the emulator's to
  about 1 dB, and the rotor beats about 8 times a second on both (`TDORT_OLD_PATCH_FILES=1`,
  `TDORT_OLD_PATCH_BLOCKS=1`: as before).
* Gex: compared with the reference emulator with no buttons pressed (the opening films, the
  title and the demo). The films' sound was a steady 6.0 dB too loud in every band: the duck movie
  players now play at half level, and the films match the emulator's level to 0.1 dB
  (`TDORT_OLD_DUCK_LEVEL=1`: as before). Between the first two films the next film's player is
  loaded through its knobs while it runs (`PlayControl` 0x8000 + n writes `InitValue` into its
  table n), over the last film's buffer; the console is silent meanwhile, and ours played 1.1 s of
  the old film again. A duck player now plays only while `PlayControl` is 1, or if it was never
  given one (`TDORT_OLD_DUCK_CONTROL=1`: as before). When the title fades to black (all its
  colours set to 0 with `SetScreenColors`), the half of its pixels with bit 15 set stayed lit:
  colours set on a screen now apply to every pixel, as the emulator's even fade shows, and the
  screen is black for those 4 s as on the console (`TDORT_OLD_SCREEN_BYPASS=1`: as before;
  Crash 'n Burn, which sets its colours this way often, is unchanged). The first film starts about
  half a second later than on the console, picture and sound together, and the gap before the
  second film is that much shorter.
* Alone in the Dark: compared with the reference emulator with no buttons pressed (the opening,
  the credits and the menu). The credits dissolve by drawing their letters 2.5 times larger with
  the cel flag MARIA (CCB bit 12) set, which makes each source pixel write only the first screen
  pixel of its area: scattered dots. The flag was ignored, so the letters swelled into brown blocks
  that covered the screen for about 9 s. It is now obeyed, at 1x and at 2x-4x (where that pixel is
  drawn as its block), and the menu also comes up on time, since the cel engine's time counts the
  pixels written. Pictures matching the emulator went from 94.4% to 99.4%; the sound matches in
  every band to 0.1 dB. Crash 'n Burn, Doom, Shock Wave, Gex, Theo, Real Doom, Blade Force and
  Need for Speed draw the same frames as before (`TDORT_OLD_MARIA=1`: as before).
* Operamath, measured: `tools/reference/dspprobe/mathprobe.c` calls the folio's routines and
  SWIs with 100 sets of inputs on the reference emulator (its BIOS's own code), and
  `mathcheck.py` reads the results from a memory dump. MulUF16, the divides, the reciprocals,
  Dot3_F16, MulVec3Mat33_F16 and Cross3_F16 matched the runtime in every case. MulSF16,
  MulScalarF16 and MulManyF16 round toward zero (ours rounded down: every negative product was
  1 lower), a signed divide that overflows gives 0x7FFFFFFF whatever its sign, and AbsVec3_F16
  takes the root of 32 bits of the 16.16 sum of squares, so long vectors wrap. The runtime now
  does the same (`TDORT_OLD_OPERAMATH=1`: as before). PO'ed calls MulSF16 about 100,000 times a
  minute; its recorded attract-mode demo now stays on the console's path to about 84 s instead of
  74 s (later the two drift by a frame or two at a time). Gex's no-buttons comparison matches 95.9%
  of pictures and Alone in the Dark's 99.4%, as before or better.
* Vertical-blank delays: a timer request on the vertical-blank unit (WaitVBL and the like) for n
  fields now waits n of our frames (60 a second, 50 on PAL); it waited (n + 1) / 2. Flashback's
  title menu asks for 3 fields a frame and ran at 30 frames a second where the console runs at
  20, so it started its demo after 68 s instead of 102: its no-buttons comparison went from 85.3%
  to 100% of pictures matching. Gex's one-second waits (60 fields) between its opening films took
  half a second (its first film now starts within 0.01 s of the console's), Doom's, Real Doom's,
  Alone in the Dark's and Wolfenstein's 3-second waits took 1.5 s, and Need for Speed's attract
  sequence fell out of step for 40 s. Wolfenstein went from 90.6% to 96.9%; Need for Speed's
  pictures from 30 s to 70 s now match (a mean difference of 3, was about 50); Road Rash and Doom
  are as before (`TDORT_OLD_VBL_DELAY=1`: as before).
* Bust-A-Move: compared with the reference emulator with no buttons pressed, its how-to-play demo
  had 6-10 dB too much sound above 3 kHz. Its bubble sounds are made from memory with
  AF_TAG_WIDTH 1 (8-bit) over 16-bit data and played with `sampler.dsp`, which reads 16-bit
  samples whatever the sample says (`varmono8.dsp`, the 8-bit player, keeps a SampleHold and a
  Toggle to take two samples from each word; `sampler.dsp` has neither). Read as 8-bit, each
  sound played as noise for twice its length. `sampler.dsp` now always reads 16-bit samples, and
  the demo matches the emulator in every band to 0.7 dB. Shock Wave, Shockwave 2 and Crash 'n Burn
  give it 16-bit samples anyway (`TDORT_OLD_SAMPLER_WIDTH=1`: as before).
* Lucienne's Quest: compared with the reference emulator with no buttons pressed, its music from
  the second minute on played a steady 3.5 dB below the console in every band. The music player's
  `Amplitude` comes from an `envelope.dsp` with an envelope attached that fades in to 16384 and
  holds there (its sustain point); the game then sets that instrument's `Env.request` to 24576
  itself. The audio folio plays an envelope by setting `Env.request` at each of its points, so a
  value the game sets holds until the envelope's next point. It now does here too, and the music
  matches the emulator to 0.1 dB (`TDORT_OLD_ENV_REQUEST=1`: as before).
* Mazer: compared with the reference emulator with no buttons pressed, its gameplay demo ran at
  11.8 pictures a second where the console runs 14, ended 4 s late, and the attract loop fell
  out of step after it (47.8% of pictures matching). The game paces each picture by polling
  `GetAudioTime`, which moved only at frame starts here; each 70 ms picture waited for a fifth
  vertical blank. The audio clock now moves during a frame too (the console's audio timer ticks
  240 times a second), the demo runs at 14 and 90% of pictures match. Lucienne's Quest,
  Icebreaker, Quarantine, Doom, Syndicate, Slayer and Out of This World compare as before
  (`TDORT_OLD_AUDIO_TIME=1`: as before).
* Console speed: the reference emulator's CPU ran about 23% fast until its November 2026
  versions, which also made the console's microsecond clock run 1.23 times slow (its OS sets
  the clock by timing a loop at boot). Real Pinball's title menu, which waits 60 s, lasted
  73 s on the old reference and 59.9 s on the corrected one; ours, 59.4 s, was right.
  Against the corrected reference our own CPU was too fast, so: a non-sequential memory access
  costs 3 clocks, not 2 (`TDORT_N_CLOCKS=2`: as before); each OS call costs what the console's
  OS spends, not a flat 200 clocks (`TDORT_OLD_OS_COST=1`); reads from a disk stream cost the
  copy and refill (`TDORT_OLD_STREAM_COST=1`) but the stream reads ahead while the game works
  (`TDORT_OLD_STREAM_AHEAD=1`); and microsecond delays end at their exact time
  (`TDORT_OLD_TIMER_ROUND=1`). Pictures matching with no buttons, against the corrected
  reference: Wolfenstein 3D 70.7% to 96.6%, Doom 74.7% to 87.0%, Mazer 90.4% to 96.8%;
  Lucienne's Quest, Slayer and Real Pinball as before; Slam 'n Jam 94.9% to 94.3%, Putt-Putt
  Joins the Parade 100% to 99.2%, Quarantine 94.8% to 93.4%. Theme Park's intro film now runs
  a steady 5 to 9% fast. Save states made before this load as before.
* Quarantine: its intro film's sound was a steady 6 dB too loud below 6 kHz. Its disc carries
  another build of the movie player `adpcmduck22s.dsp` than the other discs do, without an
  `Amplitude` knob, which plays at half the usual one's level. The runtime now tells the two
  apart from the disc's own file, and the film matches the emulator to 0.5 dB up to 4 kHz
  (`TDORT_OLD_DUCK_BUILD=1`: as before).
* Bust-A-Move: its how-to-play demo ran about 10% fast. It maps 20 cels a picture, and calls
  that don't enter the kernel all cost 200 clocks; each now costs what the console spends, more
  for some (MapCel 896) and less for others (reading the audio clock 32). Pictures matching:
  76.6% to 92.5%. Mazer went from 96.8% to 93.8% and Slam 'n Jam from 94.3% to 92.7%,
  Syndicate from 96.0% to 93.9%; Doom,
  Wolfenstein 3D, Lucienne's Quest and Putt-Putt Joins the Parade moved by 0.4 points or less
  (`TDORT_OLD_OS_COST=1`: one cost for every call, kernel calls too).
* Games that ran slightly ahead of the console: two small costs were missing. The console's OS
  uses at least 5,000 clocks a frame for interrupts and upkeep (`TDORT_FRAME_CLOCKS=0`: none, as
  before), and a task waiting on a microsecond delay wakes about 2,000 clocks after it ends
  (`TDORT_OLD_TIMER_WAKE=1`: at once, as before). Over 140 s Doom's demos now gain 2.0 s on the
  console instead of 3.3 s, and Syndicate's intro 1.2 s instead of 2.4 s; Bust-A-Move's demo gains 1.3 s
  in its first minute instead of 2.4 s. Across
  20 games the share of pictures in step with the console changed by 0.3 points or less.
* Wolfenstein 3D: in a batch test with button presses it left the console's path in the menus
  (41.9% of pictures matching). Two causes. A game that doesn't read the pad for a while (here
  while it loads) can have at most 3 unread button messages; the rest are dropped, and the
  console then sends the buttons' current state as soon as there is room. Ours waited for the
  next button change, and that message's last event carried no pad number, so games ignored it:
  a released button stayed held for the game, which went through its Select Scenario menu
  (`TDORT_OLD_LOST_EVENTS=1`: as before). And closing a task now takes the time the console
  spends freeing its items one by one, 5.5 frames for the film's streaming thread with 267 of
  them (`TDORT_OLD_EXIT_COST=1`: at once, as before). The same test now matches 91.9%; Doom,
  Mazer, Gex, Super Street Fighter II Turbo, Slam 'n Jam and Putt-Putt Joins the Parade score
  within a point of before.
* Comparing with the console: the emulator seeds its random numbers from the clock, so a game
  that uses them scored differently on each run (Mazer by 6 points). `compare.py` now gives it a
  fixed seed (`COMPARE_SEED=random`: as before).
* Save states: a disc stream whose file couldn't be opened again when a save was loaded made
  the game's next read crash (Need for Speed's track, from a save made on Windows and loaded in
  the Linux test build). Such a stream now reads nothing instead. The path is also looked up
  again with `/` between folders and each name matched regardless of case, as the 3DO's file
  system does, so Windows saves load in the Linux build (`TDORT_OLD_STATE_PATHS=1`: only the
  path as saved).
* HD textures: walls drawn in part never used the pack. A picture drawn in part is found by its
  rows, but the list of the pack's rows was made before the pack's pictures were known, and came
  out empty: Slayer's dungeon walls and PO'ed's had blocky strips beside finished ones
  (`TDORT_OLD_PACK_ROWS=1`). Their walls, loaded into one place by turns, were also taken for video
  and skipped; a picture the pack has isn't video now (`TDORT_OLD_VIDEO_PACKED=1`). PO'ed's first
  level, 9500 frames at 4×: 99% of its cels drawn from the pack, 94% before.
* HD textures made Doom unplayable once its dump folder had grown to 100,000+ pictures (every
  wall strip is one). A picture dumped in an earlier session had its `.plut` colours read from
  disk the first time it was drawn, during play: one file a picture, thousands a second. Those
  are no longer read (only this session's colours are compared; a picture from an earlier
  session drawn in new colours isn't dumped again): a second Doom session opened 437 `.plut`
  files, now none. Collecting new pictures never makes the game wait either: with 256 PNGs
  queued, a new picture is left for the next time it is drawn (it waited behind 512 before),
  the `.plut` and `.rows` files are written by the writer threads too, and there are up to four
  of those. `TDORT_OLD_PLUT_READ=1` reads the colours again; `TDORT_OLD_DUMP_WAIT=1` brings back
  one writer that the game waits for.
* Comparison videos: the 3DO to PC panels were recorded with Smoothing on (a headless run
  had no pause menu to turn it off), so they were blended and smoothed where the console's
  picture isn't. They are now recorded with it off (`TDORT_SMOOTH=0`) unless the Compare tab's
  **Smoothing** box is ticked (`--smooth`, `-Smooth`), and HD textures are a choice too: off
  by default, or **HD textures in the 4x panel** (`--hd`, `-Hd`). The panel labels say which.
* Alone in the Dark's narrator spoke twice too fast and high (a chipmunk), with 60 fps on or
  off. It streams the voice into sample buffers it declares stereo and plays them with the
  mono SDX2 player (`dcsqxdmono`); the sound engine read them as stereo, two bytes a frame,
  so a buffer lasted half as long. A "...mono..." player now reads one channel whatever the
  sample says, as the DSP program does (checked: the opening narration lasts 29 s, from 15 s,
  the same with 60 fps on). `TDORT_OLD_MONO_DATA=1` takes the sample's channels.
* Runtime hints for the programs a game loads: `interp_hits.txt` listed only the LaunchMe's
  interpreted spots, so code in programs loaded later (Blade Force's `bf`, movie players,
  Creature Shock's `fly`) that the conversion missed stayed interpreted however often the game
  was updated. They are now written as `m <file hash> <offset>` and the converter adds them
  to that program's analysis. Checked on Blade Force converted without function discovery
  (320 blocks in `bf`, as a user's app conversion had): one play into level 1, then a
  conversion with its hints gave 3,699 blocks, and the same play ran 99.7% of its blocks
  natively (`recomp=12.3M interp=31K`, from `0.35M` and `5.6M`). An older converter skips
  the new lines. `TDORT_OLD_NO_MODULE_HINTS=1` leaves them out.
* The converter app's **Extra function discovery** is now on by default. It was off (the
  command line had it on), so games converted with the app had only the code reached by
  direct jumps translated; code reached through pointers and jump tables ran in the
  interpreter. A user's Blade Force log: `program "bf": 306 of 320 translated blocks`,
  `stats: recomp=209952 interp=12918534`; with discovery 5,064 of 5,081 blocks and 96% of
  the blocks run natively. Games converted with the app before should be converted again.
* Blade Force: a crash entering level 1, then a grey screen. Two causes.
  The game allocates a 384 KB buffer at start and lets each movie's player program write
  into it (ControlMem); the player frees it as it quits. On the console that free goes to
  the player's own free list and the buffer stays the game's; here it was freed, level 1's
  map was loaded there and its textures over the map, and drawing jumped through a word of
  texture. FreeMem of another program's memory now leaves it with its owner (threads of
  one program, and memory given away with MEMC_GIVE, free as before).
  `TDORT_OLD_FOREIGN_FREE=1` frees it anyway. Then the level drew nothing but a grey
  clear (a narrow strip of the view at times): its 3D code sets the flags with `msr cpsr,
  ip, ror #7`, and the register form of MSR was taken unshifted, so the flags stayed
  clear and the map cells were culled. The ARM60 passes that register through the barrel
  shifter like any operand; it now does here (checked: level 1 draws in full and plays).
  `TDORT_OLD_MSR_SHIFT=1` takes the register unshifted.
* Alone in the Dark: a black block over Carnby by the attic chair (with 60 fps on or off).
  The game draws furniture in front of its characters by copying the clean background
  inside a clip window around it (SetReadAddress, with the read address already moved to
  the clip origin, as the console's cel engine takes it); the read added the origin a
  second time, wrapped round and read black. A read address is now read from the clip
  origin (Pebble Beach's is 0,0). `TDORT_OLD_READ_ORIGIN=1` reads from the buffer's corner.
* 60 fps tried by a user with the launcher's option: BattleSport, Return Fire,
  Wolfenstein 3D, Captain Quazar and Demolition Man play normally at 60 (the converter now adds their sections); Space Hulk,
  Total Eclipse and Star Control II keep their own frame rate (about 15, 20 and 14); Iron Angel of the Apocalypse plays far too fast (its
  movement is counted per picture, like PO'ed); Alone in the Dark plays normally but the
  narrator reading notes spoke too fast (it did with 60 fps off too: fixed, below). Blade Force crashed entering level 1 (fixed, below);
  at 60 fps it plays at its normal speed but the helicopter's rotor spins too fast (the
  animation steps once a picture), so it has no patch. Every game's 60 fps stays off until
  the player ticks it.
* Launcher: right-click a game, **60 fps (experimental)**, to try the 60 fps switch on any
  game without editing files (a speed-only section in `patches.cfg`, the switch turned on;
  untick to remove). Games with a 60 fps patch from the converter show it as built in. The
  first use explains that some games play too fast (PO'ed). Users found Burning Soldier and
  Star Wars: Rebel Assault work well this way.
* 60 fps for Road Rash: like Killing Time, only the speed (`boost=6`): a user's log showed
  60 new pictures a second in a race, and the race played at its normal speed. The
  converter adds the section for the release with its main at 0x68B2C. PO'ed was tried
  too: it waits 62.5 ms a picture, and with that shortened it reached 60 but its
  movement is counted per picture (the game ran fast), so it has no patch.
* Rewind failed on its first step back in every game ("A rewind snapshot was damaged; the
  game can't continue from it"): its snapshots carry no version, and since older save
  states could load, reading one skipped every field added from version 10 on. A
  snapshot is now read as this version. Checked: Killing Time rewinds 21 steps, 60 fps
  off and on.
* Road Rash fills its memory, so items it creates later go in the runtime's own area, which
  was never given back: after a few minutes of racing (sooner with the 60 fps switch) a
  user's log said "HLE heap exhausted" hundreds of times. A deleted item's place there is
  now reused by the next item of the same size (not kept in save states: after a load,
  reuse starts again). `TDORT_OLD_HLE_ITEM_LEAK=1` turns it off.
* Theo the Dinosaur (a Macromedia Director player) quit at start, in two ways. It reads its
  resources (`launchme.Asset`) by opening a disk stream and making its own read requests to
  the stream's file (`st_OpenFile`, the Stream's first word); that was 0, every request was
  refused ("bad device item 0") and the reads failed. Then it reported the error through
  Access, the OS's dialog server, whose port "access" didn't exist, so it quit. A disk stream
  now holds its open file (the open counted once on the drive), and a stand-in for Access
  answers every request as if its first button were pressed and writes the dialog's text to
  `tdort.log`. Theo plays its intros and shows its title screen. `TDORT_OLD_STREAM_FILE=1`:
  the stream's file is left 0; `TDORT_OLD_NO_ACCESS=1`: no "access" port.
* Fun 'n Games stayed on a black screen from frame 10: the game sends its sound task one
  message over and over, and the task replies to a command only if the message's result is
  not already 1 (it answers some commands early and marks them that way). On the console
  SendMsg sets the result back to 0; here the 1 from the task's previous reply was still
  there, so the second command was never answered and the game waited for good. SendMsg now
  clears the result. Fun 'n Games shows the Williams logo, its intro, the menu and the
  activities, with music. `TDORT_OLD_SENDMSG_RESULT=1` leaves the result alone.
* Killing Time cut straight from one picture to the next where the console fades: between
  scenes it fades the screen's colours to black in steps with SetScreenColors and puts them
  back with ResetScreenColors, and those calls were accepted and ignored. Each screen now
  keeps the 32 colours set on it, and the picture shows through them at once if the screen
  is on show; ResetScreenColors brings back the standard ramp. Killing Time now fades out
  from the name screen, stays black while the level loads and fades the forest in.
* Escape from Monster Manor's ceilings and floors were pure black; on the console they are
  dark grey. The game sets its own colours (lifting the darkest ones) and a dark grey
  background colour, which is what a 0 pixel shows, with the same calls as above. Both
  are now used: the ceiling is the game's 1A1A1A grey, and its fades work too.
  `TDORT_OLD_SCREENCOLORS=1` ignores the colour calls as before.
* Converting a game took longer than it needed: the translated code was compiled with
  `-O2`, and measured on Crash 'n Burn and Gex, `-O1` compiles about 30% faster with no
  difference in how fast the games run or what they draw. Converted games now use `-O1`
  for the translated code (the runtime keeps `-O2`). `TDO_OLD_O2=1` brings back `-O2`.
* Re-converting a game rebuilt all of its translated code even when nothing in it had
  changed, so a batch re-test of the library spent most of the night compiling the same
  code again. The converter deleted and rewrote every generated source file, which gave
  them all a new date, and wrote the game's CMakeLists.txt twice, which threw away the
  build settings. Generated files are now written only when their text changes, and
  CMakeLists.txt once. A re-conversion compiles only what changed, usually nothing but
  the link (Oceans Below: 81 s, then 3 s). `TDO_OLD_WRITE_ALL=1` rewrites every file.
* Oceans Below stopped on a black screen after the 3DO logo, with every thread waiting: its
  display program starts a low-priority helper thread and later signals it with the bit the
  helper picks on its first line. On the console the helper gets to run while the main
  program loads the next programs from the disc; here those loads were instant, so the helper
  never ran and was signalled with 0. Programs now load at the drive's speed like other disc
  reads: the loader waits, and the new program starts when it has been read. Oceans Below
  reaches its safety notice and the dive-boat menu. `TDORT_OLD_PROGLOAD=1` brings back
  instant loads.
* The Dark Eye froze when you entered the game from the head map: its music thread
  (priority 130) finishes with `for (;;) WaitSignal(0);`, which sleeps on the console, but
  here it returned at once, so the thread ran nonstop and the main program (priority 100)
  never ran again. With other tasks around, an empty WaitSignal now gives way until the next
  frame and then returns 0 (Gex's movie player still polls that way).
  `TDORT_OLD_EMPTY_WAIT=1` brings back the old behaviour.
* The Dark Eye stopped on "MENU LOAD FAILED - PLEASE REPORT": the OS returned no list of
  display types (GetFirstDisplayInfo), so the SDK's CreateBasicDisplay kept its fallback of
  200-line screens and the game rejected its 320x240 menu pictures. Games now get the list a
  console builds (NTSC 320x240; on a PAL disc, PAL narrow and wide), with the same 240-line
  height QueryGraphics reports. `TDORT_OLD_DISPLAYINFO=1` brings back the old answer.
* New: the Compare tab records a play-through (`TDORT_RECORD_INPUT`) and replays it on
  3DO to PC and on the console to make a side-by-side video. The converter now writes the
  disc's path into `game.cfg`, and `TDORT_PRESS` / `ref_runner --press` accept `@file`.
* Rise of the Robots quit after 2 seconds: its US disc was converted as a PAL game, because
  its program has the same "unknown screen refresh rate" message as Powers Kingdom, and it
  showed its "NTSC only" screen and quit. The program's words now count only for a disc not
  tagged US or JP, and never for a program with an "NTSC only" screen.
* Malformed .cue sheets: a sheet whose FILE line has an extra quote (`FILE ""name.iso" BINARY`,
  as Multimedia Shinsho's has) failed with "cannot open disc image". Stray quotes are now
  dropped, and when the image a sheet names isn't there, an image with the sheet's own name
  (.iso, .bin or .img) is used.
* Cover art: a converted game gets a cover (a picture you choose or put next to the disc, else
  the title screen on the disc) as `cover.png`, its exe's icon and its window's icon. See
  *Cover art*.
* New look for the 3DO to PC window: a dark theme with **Single game** and **Batch convert**
  pages. Single game shows the cover and the five conversion steps, with the build options
  folded under Advanced; Batch convert has a queue (add discs or whole folders, drag and drop,
  remove rows), per-game status and progress, skip/keep-going settings, and Pause and Stop.
  Each front end (zig-c++.exe...) has its tool built in: with spaces in the install path Ninja
  starts them by their short names (ZIG-C_~1.EXE), and the first test build took the tool from
  that name and failed ("unknown command: C_~1"). The installer then left out zig's `lib\std\Build\Cache`
  folder (its "leave out cache\" rule matched any folder named Cache); the rules now apply only
  at the top of the package, and the GitHub build installs the Setup into a folder with spaces
  and converts a test disc with the installed copy.
* A program's start-up code calls the kernel's cstartup, which hands back the argument count
  and list and leaves argc in r4, argv in r5 and 0 in r6; r6 was left holding argv. Winning
  Post's opening program sends LaunchMe a message whose size is that untouched r6, and
  LaunchMe copied 1.8 MB over its own stack and crashed after the opening
  (`TDORT_OLD_CSTARTUP=1`: registers untouched).
* When a program ends, the programs it started end too, unless it gave them to another task
  with SetItemOwner (a child task is one of its items, and its items are deleted with it).
  Furopon World's logo program left its music program running; the title's own music program
  then made a second port with the same name, the title found the old one and waited forever
  on a black screen. Samurai Shodown hands its fight program to LaunchMe first, so it keeps
  running (`TDORT_OLD_CHILD_PROGRAMS=1`: programs always outlive the one that started them).
* A task that deletes itself no longer leaves DeleteItem's result in the next task's r0 (the
  switch happens inside the delete). Ide Yousuke Meijin no Shin Jissen Mahjong's main task
  was waiting on its scheduler signal when a worker deleted itself; the wait became a wait on
  no signals, returned at once, two workers ran together and the game stayed on "Now Loading"
  (`TDORT_OLD_DELETE_R0=1`: as before).
* Timer delays shorter than half a frame add up, and the task sleeps a frame each time they
  make a whole one, so lower-priority tasks get to run as on the console. Mahjong Gokuu
  Tenjiku's timer thread (priority 150) ticks every 3 ms; each delay finished at once, it
  never stopped running and the main program never started (black screen)
  (`TDORT_OLD_SHORT_DELAY=1`: those delays only yield).
* A thread's own items (message ports, messages, I/O requests) are deleted when it ends, as
  the kernel frees every task's resources; only programs' items were before. Royal Pro
  Wrestling's logo thread left its message port behind; its movie thread then made a port
  with the same name, LaunchMe sent its start message to the dead one, and the two waited
  on each other after the logo. The opening movie, title, mode select and matches now run
  (`TDORT_OLD_THREAD_ITEMS=1`: a thread's items outlive it).
* The window now shows the picture through Direct3D 11: the game's picture is uploaded once
  a frame and the graphics card scales it into the window with the chosen look (sharp,
  smooth, scanlines), and the message and frame-counter panels are blended on top. Before,
  every screen pixel was scaled and filtered on the CPU and copied with GDI, which at 1440p
  or 4K fullscreen took a large part of each frame. Nothing new is needed to build or run
  (d3d11.dll and d3dcompiler_47.dll come with Windows 10 and 11 and are loaded at start);
  if Direct3D isn't available or the device fails, the window falls back to the GDI path
  as before. The Ctrl+F counter ends with "D3D11" or "GDI" to show which is in use
  (`TDORT_GDI=1`: always GDI).
* The finer picture's worker threads share the work better: they take turns by stripes of
  8 game lines when a frame's pixel quads are large (16 rows at 2x, 32 at 4x, instead of 8),
  so far fewer quads are set up by two workers; a quad in another worker's stripe is dropped
  before most of its setup, columns of a tall row (a wall) that can't reach a worker's
  stripe are skipped in one step, and quads smaller than a pixel that cover no pixel centre
  are dropped at once. On recorded frames the slowest of 6 workers needs 28% less time in a
  Crash 'n Burn race at 4x and 53% less in Monster Manor's corridors at 3x; one worker alone
  is 45% faster in Monster Manor. The pictures are identical with 1, 2, 4 and 6 workers.
* Faster cel decoding, the same picture: a cel's pixels with 8 bits or fewer are decoded once
  per value per cel (decoding depends only on the cel's flags, preamble and colour table) and
  16-bit pixels reuse the last value; source bits are read from a 4-byte window instead of
  one bit at a time. With the changes below, a Crash 'n Burn race at 1x takes half the
  instructions it did (regression at 1x and 2x, movies and race pictures byte for byte the
  same; `TDORT_OLD_CEL_DECODE=1`: decode every pixel).
* Faster again, with the same picture and sound: a Crash 'n Burn race at 1x now takes 36%
  fewer instructions for the whole emulation. The sound mixer worked out every connection's
  port names, gain knob names and knob values for each output sample (string searches,
  number parsing, map lookups: about 14% of the time); these are now worked out once and
  kept until a knob changes. Each source pixel of a cel is a small quad that usually covers
  less than one screen pixel: the quad is now dropped at once when no pixel centre lies
  within its corners, only pixels whose centres can be inside are tested, a single
  candidate pixel is tested directly, and the blended colour is worked out only when a
  pixel is written. Pictures (1x and 2x regression, movies, Crash 'n Burn at 1x and 4x) and
  the sound of all test games are byte for byte the same (`TDORT_OLD_QUAD_BOX=1`: the old
  quad bounds).
* Faster drawing, the same picture: the pixel processor now looks each control value up in
  a table of all its cases (made once, 9 KB) instead of working out every pixel; the 1x
  cel engine steps its edge tests across a polygon instead of recomputing them per pixel,
  and sets up the blend once per polygon; the finer picture's rows work out their clip
  window and blend modes once per row; and the sound mixer no longer builds a string for
  every knob it reads each sample. A Crash 'n Burn race runs about 11% faster at 1x and at
  4x (the whole emulation, headless). Pictures were compared byte for byte with the old
  code at 1x to 4x in Crash 'n Burn, Monster Manor and Samurai Shodown, and the regression
  and movie tests give the same results (`TDORT_OLD_PIXC_TABLES=1`, `TDORT_OLD_FILL_QUAD=1`:
  the old code).
* Pebble Beach Golf Links: the course (fairways, rough, bunkers) was drawn in shades of
  blue. Each patch of the course is drawn into a spare buffer, then a shading polygon is
  drawn into the display buffer with SetReadAddress pointing at the spare one, so the
  polygon's blend reads the patch and writes the shaded result. The runtime kept the
  SetReadAddress setting but blended against the display buffer, where the hole's sea
  image lay, so the shading landed on the water. Blends now read the buffer
  SetReadAddress names (`TDORT_OLD_READ_ADDRESS=1`: as before); such draws are made at 1x.
  The flyover and the shot screens show green fairways, bunkers and water.
* The Lost Files of Sherlock Holmes: its opening video and scenes were rows of streaks.
  It draws pictures as hundreds of small packed tiles whose source pointers are often only
  2-byte aligned; the cel engine fetches whole 32-bit words and ignores the low two
  address bits, and the runtime read from the exact byte, so every row was shifted. Cel
  source addresses are now rounded down to a word (`TDORT_OLD_CEL_SRC_ALIGN=1`: as before).
  The title scene, the prologue and the first scenes at Baker Street draw correctly.
* Wing Commander III ignored the pad from its first interactive screen (the hangar): the
  cursor never moved. Its event thread waits on every signal it owns, read from its own
  task structure (t_AllocatedSigs), and the runtime left that at 0xFF when the thread made
  its message port, so the port's signal (0x100) never woke it. Allocating a port's or an
  audio cue's signal now updates the task structure too. The hangar, the ship's rooms and
  their hotspots work.
* Japanese discs with Shift-JIS file names failed to convert ("No mapping for the Unicode
  character exists in the target multi-byte code page", seen with The Doraemons demo):
  Windows can't make a file whose name isn't valid UTF-8. In such names every byte from
  0x80 up is now stored as %XX, like the characters Windows refuses, and the runtime finds
  the files under their original names.
* Batch conversion: a .cue and the .iso it points to, both picked, are converted once
  instead of once plus an "already converted" skip; different discs with the same title
  (a sampler's JP and two US releases, say) each get their own folder, named after the
  whole file name, instead of all but the first being skipped; and each game's exe and
  window are named after the game, not the volume label "CD-ROM" most discs carry (with no
  name given, a "CD-ROM" label falls back to the disc file's name). The "CMAKE_C_COMPILER
  not used" CMake warning is gone.
* Wing Commander III's movies went silent after the first minute (and most of the intro
  had no sound). Its streamer chains small sound buffers with LinkAttachments, waits for
  WhereAttachment to reach a buffer's end, then detaches it at once. The runtime noticed
  the end only at the next output frame, so the buffer was deleted first and the link to
  the next one went with it; the chain stopped. A buffer deleted after playing to its end
  now starts the one linked after it, as the DSP does (`TDORT_OLD_DETACH_LINK=1`: as
  before). The intro and the opening scenes play with sound throughout.
* Dragon Lore's load-game screen and menus were covered in colour noise after the intro
  movie. The movie shows through display lists (VDLs) with their own colour table; to go
  back, the game hands SetVDL the item it got back from its first SetVDL, which on the
  console is the VDL the screen was made with. The runtime returned 0 there, so the
  "restore" changed nothing and the movie's colours stayed. A screen's own VDL now has an
  item, and setting it back gives the screen its normal colours (`TDORT_OLD_SETVDL=1`: as
  before). Save states from earlier packages can't be loaded (the format changed).
* Creature Shock was silent: it reads the audio folio's master volume (GetAudioFolioInfo,
  normally 0x7FFF) and scales every volume by it, and the runtime answered without filling
  it in, so everything played at volume 0. The folio's settings are now returned: 44,100 Hz
  and the master volume (`TDORT_OLD_FOLIO_INFO=1`: as before). Intro, music and effects play.
* The file system query for size and free space (FSSTAT) is answered: the save memory is
  32 KB with what the saved files leave free, the disc is full. Creature Shock checked it
  before making its settings file and made none (`TDORT_OLD_FSSTAT=1`: not answered).
* Flying Nightmares (no input in flight) needs no change: its flight commands are button
  combos pressed together, e.g. L+Up / L+Down for the throttle and R+B to release the
  brakes; the D-pad steers. Holding L first and then pressing Up counts as L alone, as on
  the console.
* Cyberia refused to start a game after the difficulty screen ("not enough backup memory...
  there must be 600 bytes available") and opened the storage manager, which listed the disc's
  own files as saves (12 MB used). "/NVRAM" itself was read as the disc's root (only
  "/NVRAM/<file>" went to the save folder). "/NVRAM" now is the save folder
  (`TDORT_OLD_NVRAM_ROOT=1`: as before); the arcade and puzzle levels can be chosen, the game
  makes its save file and the story begins.
* Cyberia then stopped at the first camera scene after the opening movie (black screen). Its
  loader thread asks the sound thread to stop the music and waits for the reply on a signal
  it never allocated; the reply goes to the camera player. On the console such a wait fails
  at once (ILLEGALSIGNAL) and loading goes on; here it waited forever. WaitSignal now
  returns that error for signals the task doesn't own, counting the low bits the console
  would have given the task's audio cues (`TDORT_OLD_WAIT_ANY=1`: wait anyway). The briefing
  and the camera scenes after it play.
* The finer picture is now recorded one cel row at a time (8 bytes per pixel instead of a
  60-byte command per pixel), so the game's own thread spends much less time on it: Slam
  'n Jam's game play took 6.6 ms a frame at 2x and 8.8 at 4x here, against 7.8 and 10.2
  before (4.9 at 1x). Ctrl+F shows a frame counter to check a game on your PC.
* Family Feud ran out of memory a few questions into a game ("FILE Cache is now empty"),
  then froze. DefineSampleHere takes the game's own alloc and free functions: the folio
  copies the sound into memory from the game's alloc, and UnloadSample hands it back through
  the game's free. Family Feud's file cache keeps a sound file locked until that free comes,
  and the runtime never called either, so nothing ever left the cache. The runtime now calls
  the game's functions as the folio does (`TDORT_OLD_DEFINE_SAMPLE=2`: copy into the OS's
  memory as before); 8 minutes of play through the Bullseye rounds and the main board ran with
  no memory errors. Save states from earlier packages can't be loaded (the format changed).
* Higher detail levels slowed games down and made the sound click on your PC: all the extra
  drawing ran on the game's thread. The finer picture is now drawn by worker threads (up to
  6, one fewer than your CPU's threads), and the 3x/4x picture is converted for the window
  on several cores. The picture is identical to drawing it on one thread
  (`TDORT_HI_THREADS=0` does that).
* Iron Angel of the Apocalypse said "Not enough memory" and showed an empty 3D view: its
  files are named "^/IronManData/...", and "^" (the root of the filesystem being searched)
  was read as "one folder up", so once it changed into a floor's folder nothing loaded.
  Now "^" goes to the disc's root (`TDORT_OLD_CARET=1`: as before); the logos, title and
  first floor (corridors, doors, map) work.
* Every game crashed at start-up on Windows in the package with the new detail setting
  (Crash 'n Burn, Killing Time, Road Rash...): until a game shows its first screen, the
  finer picture was empty and the window read from a null pointer. Fixed; the headless
  platform now reads every presented picture too, so tests catch this.
* Sailor Moon S's fights had no sound and stood still (timer stuck at 99). Its music
  thread "unloads" the fight's mixer when a track ends, but the mixer belongs to the main
  task; on the console that DeleteItem fails (only the owner may delete an item), here it
  worked and the mixer was gone. DeleteItem and the audio Unload/Delete calls now refuse
  items the calling task doesn't own (`TDORT_OLD_DELETE_ANY=1`: as before).
* Higher internal resolution (F12, `TDORT_SCALE`): every cel drawn into a screen-sized
  bitmap is also drawn into a 2x-4x copy of it, with the same pixel processor, so 3D games
  (Crash 'n Burn's tracks, for example) show smooth polygon edges and far textures in full.
  The game's own bitmaps are untouched: regression runs at 2x give the same results as at 1x.
* Theme Park's world map was covered in garbage (rows of orange and black stripes). The
  game loads its sprite data, then adds the data's address to each offset in the sprite
  table, but only to offsets smaller than that address. On the console the OS fills low
  memory, so the data lands high and every offset gets moved; here the 480 KB block was
  given out at 0x1230, so all but the first 32 sprites pointed into the wrong place.
  Allocations of 64 KB or more now come from above the first 512 KB of DRAM when there is
  room there, and from lower memory only when there isn't (`TDORT_OLD_ALLOC_LOW=1`: lowest
  fit as before).
* Lost Eden stopped at frame 10. It calls a function by way of two path strings stored in
  front of it ("ED/C/VIRGIN"), whose bytes decode as conditional SWIs with folio numbers
  that don't exist; on the console they don't run. The runtime answered them by zeroing
  r0, which was the function's argument. SWIs whose folio number is 16 or more are now
  ignored and leave the registers alone (`TDORT_OLD_BADSWI=1`: zero r0 as before).
* Olympic Summer Games (and Olympic Soccer, same engine) waited forever at start-up. They
  size a pool from AvailMem and then take whatever is left in 52-byte blocks until
  AllocMem fails, so the SDK's CreateThread couldn't get a 1 KB stack afterwards. The
  first small (< 256 bytes) request that would leave less than 32 KB of DRAM is now
  refused, once, which ends that loop; ordinary requests still get the memory
  (`TDORT_SMALL_ALLOC_FLOOR_KB=0`: no floor).
* Snow Job looped forever at start-up, then ran out of VRAM after the intro. Games walk a
  screen group's `sg_ScreenList`, which was missing; and `DeleteScreenGroup` did nothing,
  so each scene's frame buffers stayed allocated. Screen groups now carry their screen
  list, and deleting a group (DeleteScreenGroup or DeleteItem) deletes its screens and
  bitmaps and frees the frame buffers the OS allocated (`TDORT_OLD_SCREEN_DELETE=1`: keep).
* Star Control II crashed at start-up and then on a black screen; it now reaches gameplay.
  Two causes. First, it asks `CreateScreenGroup` for 4 bitmaps per screen but passes one
  buffer per screen. The OS makes one bitmap per screen whatever the count says (its
  screen code forces it to 1), so screen n takes entry n of the buffer array. The runtime
  honoured the count, gave the second screen garbage addresses, and clearing that "screen"
  through the SPORT device wiped the game's code (`TDORT_OLD_CSG_BITMAPS=1`: honour it).
  Second, its threads are created with tag 24 holding values that aren't stacks (code
  addresses, once its memory manager's handle table). Tag 24 is "free this stack when the
  thread dies", so the table was freed while in use, handed out again, and its memory
  manager fell apart. The tag is now taken as a stack only when it points into the
  thread's stack (`TDORT_OLD_STACK_FREE=1`: any value).
* Shadow - War of Succession froze on the difficulty menu when a button was pressed, and
  other games could get stray writes from the same cause. The math folio's `DivRemSF16`
  and `DivRemUF16` put the quotient in r0 and then took r0 as the address for the
  remainder, so the remainder went to the quotient's address. Shadow divides a timer value
  every frame, and the remainders landed across its own code; once its input queue pointer
  was hit, the joypad task looped forever. The remainder now goes where the caller asked
  (and is also returned in r1, as the OS routine does). Shadow now reaches the fights.
* Cowboy Casino stopped during the first poker hand. Its animation streamer reads a stream
  file 96 KB at a time and walks each buffer by the chunk sizes. The last read went past
  the end of the file, which read as zeros, so the streamer met a chunk of size 0 and
  never moved on. On a real disc that part of the buffer holds the next file's blocks,
  which are chunks as well. For a chunk file ("SHDR", "CCB ", ...) the part past the end
  now holds one `FILL` chunk, which streamers skip (`TDORT_OLD_EOF_ZERO=1`: zeros).
* VR Stalker crashed after the intro: its program's stack grew 32 KB below the program
  into free memory, `AllocMem` then gave that memory out and its zero fill wiped the
  stack. When a stack grows, the memory it reaches is now kept for that task
  (`TDORT_OLD_STACK_GROW=1`: not kept).
* Primal Rage stopped at frame 60: `SampleSystemTime` returned the time in the wrong
  registers (seconds in r0, microseconds in r1, as the OS does), so the game's timing
  loop never saw time pass (`TDORT_OLD_SAMPLETIME=1`: the old order).
* BattleSport could not be converted ("cannot write ...eye.anim\new"): the disc has two
  names under art/anims that differ only in case, which Windows can't store side by side.
  The console uses the first match, so the converter now keeps the first and lists the
  skipped ones in the conversion log.
* Doom: its game screens are 320x200. The display always showed 240 lines from the screen's
  buffer, so the bottom 40 lines were the start of the next buffer in memory (the top of
  the view again, under the status bar). A screen now shows as many lines as its bitmap
  has, at the top, with black below. `TDORT_FULL_DISPLAY=1` brings back the old behaviour.
* Samurai Shodown: the fighter-select program loads the stage background and makes the
  screens, starts the fight program, gives it those blocks with `ControlMem(..., MEMC_GIVE,
  task)` and exits. `ControlMem` did nothing, so the blocks were freed with the select
  program and the fight program's own data was loaded over them: no background, and fighters
  drawn dark. `MEMC_GIVE` now hands the memory to the other task (or, with task 0, back to
  the system). `TDORT_OLD_CONTROLMEM=1` brings back the old behaviour.
* Wolfenstein 3D: the game calls `SetClipWidth(bitmap, 0)` before drawing its 3D view. The
  graphics folio refuses a clip window that doesn't fit the bitmap (`GRAFERR_BADCLIP`) and
  leaves the clip as it was; the runtime clamped it to 1 pixel, so only the leftmost column
  of the view was drawn. `SetClipWidth`, `SetClipHeight` and `SetClipOrigin` now accept and
  refuse exactly what the folio does (`SetClipOrigin` also rounds Y down to an even line).
  `TDORT_OLD_CLIP=1` brings back the old behaviour.
* The Coven, Plumbers Don't Wear Ties: with one task, `WaitPort` on an empty port gave up
  with an error, since nothing could ever send there. Now that disc reads take drive time,
  the reply to a read still on its way arrives there a few frames later: the games reported
  "Failure in WaitReadDoneBlockFile" and quit. `WaitPort` and `WaitSignal` now wait while
  an I/O request of the task is still in progress.
* Corpse Killer: event broker "button pressed" and "button released" frames carried the whole
  pad, where the console's pad driver puts only the buttons that just went down or came up.
  The game clears held buttons from released frames, so its gun fired on its own and the
  crosshair kept sliding to the screen edges. (`TDORT_OLD_PAD_EVENTS=1` restores the old way.)
* Sewer Shark, Corpse Killer, Night Trap (Digital Pictures' movie engine): messages created
  with `CREATEMSG_TAG_MSG_IS_SMALL` didn't get the `MESSAGE_SMALL` flag, so the video thread
  rejected every command ("Video: Unknown message!") and all threads waited forever. The
  intros now play.
* Night Trap: a missing file returned the kernel's generic "not found" instead of the file
  folio's `ER_Fs_NoFile` error (`0xD556F101`), so the game never created its save file and
  retried forever. Sewer Shark's boot file is called `Launchme`; it is now found in any case.
* FIFA International Soccer: its movie player makes a bitmap with `CreateItem` (width,
  height, buffer tags) and decodes the Cinepak frames into `bm_Buffer`. The runtime made a
  bare item with no bitmap fields, so the frames went to address 0 and the screen stayed
  blank. The intro movies now play and the game reaches a full match.
* Super Street Fighter II Turbo: its music thread (the highest priority) sleeps with
  `SleepUntilTime` until a time already past, in a loop. The folio still waits for the next
  audio-timer tick there; the runtime returned at once, so no other thread ever ran. Now a
  task gets at most one such return per audio tick (4 a frame) and then waits for the frame.
* Putt-Putt Goes to the Moon asks for `$boot/HEGAMES/$boot/HEGAMES/puttmoon.he0`. The file
  folio expands an alias in any part of a path, and `$boot` (`/cd-rom`) goes back to the root,
  so this is `/cd-rom/HEGAMES/puttmoon.he0`. The runtime only expanded a leading alias.
* FIFA International Soccer: `LookupItem(0)` gave 0 instead of KernelBase (item 0 is the
  kernel). The 1.x `WaitIO` looks up `io_MsgItem`, which is 0 without a reply port, and read
  garbage, so its timer task polled forever at the highest priority.
* Zhadnost and Killing Time now get past their logos, and their EZFlix movies play (above).
* Myst, 3DO Multi Game Sampler 3: the discs have file names Windows can't store (`?`, `<`,
  `>`), so conversion failed. Such characters are now stored as `%XX` and the runtime reads
  the names back exactly (`tdort/host_name.h`).
* PO'ed, Cyberia's joystick check, Creature Shock: messages created with a data area
  (`CREATEMSG_TAG_DATA_SIZE`) didn't get one, so the event broker couldn't answer
  `EB_DescribePods` and PO'ed quit with "could not connect to event broker". Creature Shock
  now skips its intro with Start and reaches the mission menu.
* Immercenary: `ExecuteAsSubroutine` started code modules without argc, argv and KernelBase
  in r5-r7 (and with r0 wrong), so its Cinepak module crashed at once.
* Super Street Fighter II Turbo, 3DO Magazine 2: threads with tiny stacks (256 bytes) run past
  their limit; the C library then calls the kernel to grow the stack (vector -31), which
  wasn't there. The stack limit is now the kernel's (base + 128) and the stack grows.
* `printf`/`sprintf` text now goes through the C library's own output routine (the fifth
  argument of the kernel call), as on the console, whatever the library version.
* Dragon Lore: `CreateSample` ignored an AIFF image in memory, so its sound buffer had no
  address and the next movie read its first block over address 0 and crashed; samples
  attached to an instrument template were refused; `AdoptInstrument` made a new instrument
  instead of returning an abandoned one, which the music library reports as an error.
* Cyberia: `sprintf` output was lost (the C library passes its own output routine), so the
  camera file names came out as `CAM00` and the game retried a missing file forever, taking
  minutes per frame. Its other programs (TF, 3DOCAM, SELECTMENU) now run translated:
  3000 frames take 6 seconds instead of more than 8 minutes.
* Cyberia: threads ending sent no `SIGF_DEADTASK`, so its movie player waited forever for
  its streaming threads after the intro.
* Creature Shock: an envelope on an `envelope.dsp` instrument never ended, so its end cue
  never fired; `SendIO` returned a stale `ER_Aborted` after `AbortIO`.
* Brain Dead 13: `MEMTYPE_STARTPAGE` was ignored; the game clears whole pages, which wiped
  a thread stack sharing the page.
* Crash 'n Burn: the audio clock ignored `SetAudioRate` (128 Hz), so the race music played
  almost twice too fast.
* John Madden Football: the boot program's unread controller events used up the event
  pool, so Game Setup got no input; debugger SWIs zeroed a register.
* Doom: microsecond timer delays ended at once; Captain Quazar: items of ended programs
  were never freed; Jurassic Park Interactive: the clock didn't advance while idle.

**Testing:** `tests/` holds unit tests and end-to-end tests on synthetic discs. The guest
program `tests/guest/api.c` (compiled for the 3DO CPU) checks 20 groups of OS behaviour,
including callbacks into game code, compression round trips, Japanese text conversion,
page-aligned memory, asynchronous timers, `WaitIO` and `AbortIO`. `tests/guest/audio.c` checks the
audio folio the same way, including samples from an AIFF image, template attachments and
`AdoptInstrument`. Every change is also run
against the local game builds before release.

**Not done yet:**
* Sound DSP effects (reverb, filters, echo) pass the sound through unchanged.
* Light gun and mouse are untested.
* CPU timing counts the ARM60's clocks per instruction, the cel engine's drawing time, a
  flat cost per OS call and the CD drive's speed. Not modelled: DRAM page timing (the
  memory cost is a single datasheet figure), how much longer some OS calls take than
  others, disc seek time, and load time for programs started with `LoadCode` /
  `LoadProgram` (they load at once).

## Roadmap

1. Speed model: per-call OS costs, disc seek time (instruction, drawing, OS call and drive timing are done).
2. Cinepak / streaming-movie library, DSP effects, more input devices.
3. Recompiler optimizations: direct block chaining, register caching, jump-table recovery.
4. Per-game patches for widescreen and 60 fps (the patches.cfg mechanism, button remapping and the 60 fps switch are done, with Crash 'n Burn's and Killing Time's 60 fps patches; the others need working out game by game), and an Xbox UWP platform layer.
5. Picture: (done: 2x-4x internal resolution, F12; the Direct3D 11 presenter; Sharp smooth and
   CRT looks) texture filtering for the finer picture, xBR and FSR 1 scaling, and driver frame
   generation (NVIDIA Smooth Motion, AMD AFMF).
6. HD texture packs: (done: collecting from disc files and while playing, replacement at
   detail 2×-4× with shading and cut-down versions, one-button packs in the launcher with
   Real-ESRGAN, a prototype for Escape from Monster Manor, mipmaps for far walls, Killing
   Time's stream file) more games' own file formats, and trying more games.
