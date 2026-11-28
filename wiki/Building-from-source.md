# Building from source

**Run `Install-Prerequisites.bat`, then `Build-App.bat`.** The result is in `dist\`. You only
need this to work on 3DO to PC itself; to convert and play games, use the installer.

Get the source:

    git clone https://github.com/plebsters/3DOtoPC.git
    cd 3DOtoPC

## Prerequisites

`Install-Prerequisites.bat` (asks for administrator rights) installs only what's missing:

- Build Tools for Visual Studio 2022: the C++ x64 compiler, the Windows SDK and the C++ CMake tools.
- The .NET 8 SDK, for the two windows (add `-SkipDotNet` to skip it).

## Building

| Script | Makes |
|---|---|
| `Build-App.bat` | `dist\`: `3DO to PC.exe`, `3DO Launcher.exe`, `3DO to PC CLI.exe`, `tdocore.dll`, `runtime\`, and `toolchain\` (the compiler for games, downloaded once from PyPI with pinned versions checked by SHA-256) |
| `Build-Installer.bat [version]` | `installer\Output\3DO2PC-<version>-Setup.exe`, with Inno Setup 6 (offered through winget if missing) |

By hand:

```
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release
dotnet build gui\TdoConverter -c Release
```

## Layout

| Path | What |
|---|---|
| `core/` | The converter: disc reader, disassembler, analysis, C++ generator, compiler discovery, cover art, C API (`tdo/api.h`) |
| `runtime/` | Linked into every converted game: CPU, memory map, interpreter, dispatcher, OS replacement, graphics, sound, Windows platform |
| `cli/` | The command line |
| `gui/` | The converter window (C# WPF) and the launcher |
| `toolchain/` | The bundled compiler's front ends and CMake toolchain file |
| `tests/` | Unit tests and end-to-end tests on synthetic discs |
| `tools/` | Batch tester, OS coverage report, console comparison |
| `installer/` | The Inno Setup script |

## GitHub builds

Every push and pull request runs `.github/workflows/build.yml`:

- **Tests (Linux)** builds the converter and runtime and runs the tests.
- **Windows package** builds everything and attaches it to the run as **3DO2PC-windows**, plus
  the installer as **3DO2PC-windows-setup**. It also converts a test disc with the bundled
  compiler, installs the Setup into a folder with spaces in its name, and runs the result.
- A tag such as `v1.1` (`git tag v1.1 && git push origin v1.1`) also creates a release with
  the zip and the Setup.

## Compiler used for games

The converter looks for, in order:

1. `toolchain\` next to the program (what the installer ships). `TDO_NO_BUNDLED_TOOLCHAIN=1` skips it.
2. Visual Studio or Build Tools, found through `vswhere.exe`.
3. `cmake` on `PATH`.

The runtime library is the same for every game, so it is compiled once per version and kept
in `cache\`. Each conversion then compiles only the game's own code. `TDO_NO_RUNTIME_CACHE=1`
builds it with every game instead.
