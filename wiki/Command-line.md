# Command line

**`3DO to PC CLI.exe` does everything the window does, for scripts and batch jobs.** It sits
next to `3DO to PC.exe`.

```
"3DO to PC CLI" inspect   game.iso
"3DO to PC CLI" convert   game.iso out\ [--name N] [--hints interp_hits.txt] [--cover pic.png] [--no-build] [--debug]
"3DO to PC CLI" cover     game.iso cover.png
"3DO to PC CLI" unpack    game.7z folder\
"3DO to PC CLI" toolchain
```

`game.iso` can be any disc 3DO to PC reads: an `.iso`, `.bin`, `.img` or `.cue`, a `.chd`, a
`.zip`, `.7z` or `.rar` holding one, or a folder of the disc's files
([Disc formats](Converting-games#disc-formats)).

| Command | Does |
|---|---|
| `inspect` | Lists the disc's volume and files, and the main program's header |
| `unpack` | Unpacks a `.chd`, `.zip`, `.7z` or `.rar` disc into a folder and prints the path of the disc image in it (for other tools; `convert` unpacks by itself) |
| `convert` | Converts a disc (or an extracted folder) into `out\` and builds the game |
| `cover` | Saves the cover a conversion would use |
| `toolchain` | Shows which compiler would build the games |
| `textures` | Saves the pictures in a converted game's disc files to its `textures\dump` folder, for an [HD texture pack](Playing#hd-texture-packs) (`textures <game folder>`) |

## Options for convert

| Option | Does |
|---|---|
| `--name N` | Names the `.exe` and its window (default: the disc's title) |
| `--hints FILE` | Compiles the code listed in a game's `interp_hits.txt` |
| `--cover FILE` | Uses this picture as the cover and icon |
| `--disc FILE` | Another disc of a multi-disc game (repeat for each) |
| `--no-build` | Writes the C++ project without compiling it |
| `--debug` | A Debug build instead of an optimised one |

## Examples

Convert a game into the games folder:

    "3DO to PC CLI" convert "D:\3DO\Gex (1995)(Crystal Dynamics)(US).cue" games\Gex --name Gex

A two-disc game:

    "3DO to PC CLI" convert "Night Trap (Disc 1 of 2).cue" games\NightTrap --disc "Night Trap (Disc 2 of 2).cue"

Convert again after an update, from the game's own files (no disc needed):

    "3DO to PC CLI" convert games\Gex\data games\Gex --name Gex

## Flags of a converted game

| Flag | Does |
|---|---|
| `--headless` | Runs without a window |
| `--trace` | Logs every OS call and task switch to `tdort.log` |
| `--interp` | Interpreter only |
