# Converting games

**Open 3DO to PC, choose a disc, and press Convert.** A few minutes later the game is a
`.exe` in `games\<title>\`, and the [launcher](Playing#the-launcher) lists it.

The window has three pages, picked at the top: **Single game**, **Batch convert** and **Compare**
([side-by-side videos with the console](Comparing-with-the-console)). The pill
at the top right shows which compiler was found (normally "bundled zig/clang").

## Single game

1. **Choose disc…**, or drop a disc onto the window: a `.cue`, `.iso`, `.bin` or `.chd`, or a
   `.zip`, `.7z` or `.rar` holding one (see [Disc formats](#disc-formats)).
2. Check the **Game name** and **Save to** folder. They fill in as `games\<title>\`, with the
   title taken from the file name and tags such as "(1994)(EU-US)[!]" left out. A name or
   folder you type yourself is kept.
3. Press **Convert**.

The progress card shows the five steps: **Read disc**, **Analyze**, **Generate code**,
**Compile**, **Done**. The log under it has **Copy** and **Open output folder**.
**Inspect disc** lists the disc's files in the log without converting.

A small game converts in under a minute on a modern PC; a large one with many programs on the
disc can take several minutes. Almost all the time is the compiler.

### Cover art

The cover card shows the picture the game will get, as `cover.png` in its folder and as the
icon of its `.exe` and window. 3DO to PC looks, in this order, for:

1. a picture you choose with **Change cover…** (or drop a `.png` / `.jpg` onto the window);
2. a picture next to the disc: `<disc name>.png` / `.jpg`, or `cover`, `folder` or `boxart`
   `.png` / `.jpg` in the disc's folder;
3. the title screen stored on the disc (`BannerScreen`, which most discs have).

**Use the disc's** goes back to the picture found automatically. With none of these, the game
keeps the 3DO to PC icon. Nothing is looked up online.

### Advanced options

Click **Show** under Advanced. The defaults suit almost every game.

| Option | Default | What it does |
|---|---|---|
| **Build the .exe** | On | Compiles the generated C++ into the game's `.exe`. Off: stops after writing the project (the game's files in `data\`, the generated `src\*.cpp` and `CMakeLists.txt`), for reading the code or building it later by hand. |
| **Extra function discovery** | Off | Also looks for code by its function prologues. Try it when a game reaches code the converter missed (the log and `tdort_report.txt` say so). |
| **Release build** | On | An optimised game. Off: a Debug build, slower, only useful for debugging. |
| **Runtime hints** | Empty | The `interp_hits.txt` a converted game writes when it had to interpret code. Give it back here and that code is compiled next time. |

## Batch convert

1. **Add discs…**, **Add a folder…** (searched to any depth), or drop discs and folders onto
   the page. Discs of one game become one row; a `.bin` next to its `.cue` counts once. Remove
   a row with its ×.
2. Set **Settings for all**: where the games go (`games\` by default), **Skip games already
   converted** (a folder that already has an `.exe`), **Keep going after a failure**, and the
   same Advanced options as the Single game page.
3. Press **Start**.

**Pause** stops after the current game; **Start** then goes on with the rest. **Stop** stops
after the current game and leaves the rest out. A conversion in progress is never cut off.
At the end the log lists what converted, failed or was skipped, and is saved as
`batch-log.txt` in the games folder.

## Disc formats

A disc can be:

* a disc image: `.iso`, `.bin` or `.img`, or a `.cue` sheet pointing at one (Redump and
  TOSEC sets both work);
* a **`.chd`** (MAME's compressed disc format, from `chdman createcd`);
* a **`.zip`**, **`.7z`** or **`.rar`** holding a disc: the `.cue` inside is used, else a
  `.chd` inside, else the largest `.iso` / `.bin` / `.img`. For a multi-part RAR
  (`Game.part1.rar`, `Game.part2.rar`, ...) keep all the parts in one folder;
* a folder of the disc's files (the one with `LaunchMe` in it).

A packed disc is unpacked into a temporary folder in the game's output folder and deleted as
soon as the game files are out, so converting needs the disc's unpacked size (up to about
700 MB) free for a moment. A `.7z` is unpacked in memory and needs that much free memory
too. Password-protected archives can't be read. When a folder holds both a packed and an
unpacked copy of a disc, the unpacked one is used.

## Multi-disc games

Discs named like `Game (Disc 1 of 2).cue` are found by name in the same folder. Choosing any
of them converts all of them together, starting from disc 1. Disc 1 is converted and the
others are unpacked beside it as `data_disc2`, `data_disc3` and so on.

When the game asks for a file only another disc has (what happens after "insert disc 2"),
that disc goes in by itself. If a game doesn't notice, press **F4** while playing to put in
the next disc.

## Converting a game again

After updating 3DO to PC, the launcher's **Update games** button rebuilds every game an older
version made, without the discs ([The launcher](Playing#the-launcher)). Or convert a game again
yourself: choose the same disc and the same folder. Your game's own saves (`nvram\`) stay. Save states made
before are refused afterwards, because the translated code can differ.

From the command line you can also re-convert from the game's own `data` folder, without
the disc:

    "3DO to PC CLI" convert games\Gex\data games\Gex --name Gex

## Where things go

    games\
      Gex\
        Gex.exe          the game
        data\            the disc's files
        cover.png        the cover
        nvram\           the game's own saves
        savestates\      F5 save states
        screenshots\     F10 screenshots
        tdort.log        log of the last run
        tdort_report.txt diagnosis of the last run
