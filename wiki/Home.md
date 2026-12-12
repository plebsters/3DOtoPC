# 3DO to PC

**3DO to PC turns a 3DO disc you own into a native Windows program.** You give it a disc image
(`.cue`, `.iso`, `.bin` or `.chd`, or a `.zip`, `.7z` or `.rar` holding one), and it reads the disc, translates the game's ARM code into C++,
compiles it, and gives you a `.exe` that runs on any Windows 10 or 11 PC.

Everything happens on your own PC. There is no network code in the converter or in the
games it makes, and no emulator is involved when you play: the game's code runs as a normal
Windows program, with a replacement for the 3DO's operating system built in.

**[Download the latest release](https://github.com/plebsters/3DOtoPC/releases/latest)** · [Source code](https://github.com/plebsters/3DOtoPC) · [Report a problem](https://github.com/plebsters/3DOtoPC/issues)

## Start here

| I want to… | Read |
|---|---|
| Install it | [Installing](Installing) |
| Convert one game or a whole library | [Converting games](Converting-games) |
| Know the keys, controller buttons, save states and display options | [Playing](Playing) |
| See which games work | [Game compatibility](Game-compatibility) |
| Fix a game that stops or crashes | [Troubleshooting](Troubleshooting) |
| Test my whole collection overnight | [Batch testing](Batch-testing) |
| Understand how it works | [How it works](How-it-works) |
| Compare a converted game with the real console | [Comparing with the console](Comparing-with-the-console) |
| Use the command line | [Command line](Command-line) |
| Build 3DO to PC from source | [Building from source](Building-from-source) |
| Read common questions | [FAQ](FAQ) |

## What you get

- **A real Windows program per game**, in its own folder with the game's files, a cover
  picture and an icon taken from the disc.
- **No Visual Studio, no SDKs, no downloads.** The installer brings its own compiler
  (zig/clang, CMake and Ninja) and needs no administrator rights.
- **Keyboard and Xbox controller** support, save states in any game, window sizes up to
  1920x1440, fullscreen, scanlines, and up to **4x the 3DO's resolution** for 3D games.
- **The 3DO's own speed.** The CPU, the cel engine and the CD drive are timed like the
  console's, so games run at the speed they were made for.
- **A diagnosis report** after every run, so a game that stops can usually be explained
  without the disc.

## You need

- A 3DO disc image that you made from your own disc.
- Windows 10 or 11, 64-bit.
- About 1 GB of disk space for 3DO to PC, plus roughly the disc's size for each converted game.

No 3DO BIOS is needed to convert or play games.
