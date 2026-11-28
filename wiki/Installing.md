# Installing

**Download `3DO2PC-<version>-Setup.exe` from the [Releases](https://github.com/plebsters/3DOtoPC/releases) page and run it.**
That is all: the installer includes everything needed to convert and play games.

## What the installer does

- Installs for your user account in `%LOCALAPPDATA%\Programs\3DO to PC`, so no administrator
  rights are needed. It also offers an all-users install in Program Files.
- Adds Start-menu shortcuts for **3DO to PC** (the converter), **3DO Launcher** (your game
  library), the converted-games folder and the uninstaller, plus optional desktop shortcuts.
- Creates a `games\` folder next to the program, where converted games go, and a `cache\`
  folder for the compiled runtime.
- Includes the compiler that builds games (`toolchain\`: zig 0.17.1 with clang and the
  MinGW-w64 headers, CMake 3.31.6, Ninja 1.11.1) and the .NET runtime for the windows.

Nothing else is downloaded or installed. You do **not** need Visual Studio, the Windows SDK,
the .NET runtime or the Visual C++ Redistributable.

## The first conversion

The first game you convert takes about three minutes longer than later ones. The compiler
builds its copy of the C runtime once and keeps it in `cache\`, and 3DO to PC compiles its
own runtime library once per version. Later conversions reuse both.

## Upgrading and uninstalling

- Running a newer Setup upgrades the install in place. The compiler folder is replaced
  fresh, so nothing old is left behind.
- Uninstalling removes the program and its cache but **keeps the games you converted**.
- After an upgrade, games you converted earlier still run. To give them the newer runtime's
  fixes, convert them again (see [Converting games](Converting-games#converting-a-game-again)).

## Without the installer

The release also has a zip (`3DO2PC-v<version>-windows.zip`). Unzip it anywhere and run
`3DO to PC.exe`. Keep the whole folder together: the program needs `tdocore.dll`,
`runtime\` and `toolchain\` beside it.
