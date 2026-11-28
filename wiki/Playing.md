# Playing

**Start a converted game from the launcher, or run its `.exe` directly.** Press **F1** in the
game window to see every key, and **F2** to see the button mapping.

## Controls

| 3DO button | Keyboard | Xbox controller |
|---|---|---|
| D-pad | Arrow keys | D-pad or left stick |
| A / B / C | Z / X / C | A / B / X |
| L / R | A / S | LB / RB |
| Play (Start) | Enter | Start |
| X (Stop) | Backspace | Back |
| Next disc | F4 | |

## Save states

| Key | Does |
|---|---|
| F5 | Save the game exactly where it is, into the current slot |
| F6 | Load the current slot |
| F3 | Choose the slot (1 to 9) |

A save state is the whole machine at that moment (memory, the game's tasks, open files,
sound, timers), so it works in any game at any point, not only where the game lets you save.
States are files in `savestates\` next to the game, about 4 MB each. A state only loads into
the same conversion: after converting a game again, older states are refused. The game's own
saves (in `nvram\`) are separate and keep working.

## Display options

Change these while playing. They are kept in `%APPDATA%\3DO to PC\display.cfg` and apply to
every converted game; delete that file to go back to the defaults (3x window, 4:3, sharp, 2x
detail).

| Key | Does |
|---|---|
| F7 | Window size: 2x to 6x (640x480 up to 1920x1440, limited to what fits the screen) |
| F8 | Picture shape: **4:3** with black bars, **Pixel perfect** (4:3 at a whole-number size), **Stretch** |
| F9 | Look: **Sharp**, **Smooth** (filtered), **Scanlines** (best at 3x or more) |
| F11 or Alt+Enter | Fullscreen on and off |
| F12 | Detail: draws the game at 1x, 2x, 3x or 4x the 3DO's resolution (up to 1280x960) |
| F10 | Screenshot, saved as a PNG in `screenshots\` next to the game |
| Ctrl+F | Frame counter: frames shown, how often the picture really changed, and how long each frame took |

You can also drag the window to any size; the picture keeps its shape.

### What the detail setting does

The game still draws into its own 320x240 screens exactly as on the console, so it behaves
the same at every level. Each shape is also drawn a second time into a finer copy of the
screen, and that copy is what you see. 3D games and sprites that turn or shrink get smooth
edges and the full detail of far-away textures. Movies and hand-drawn screens look the same
as at 1x. Textures are not invented: a wall close to the camera still shows its original
pixels.

The finer picture is drawn by worker threads on your other CPU cores. On a PC with few cores,
3x and 4x can slow a game down, and then the sound clicks; go back to 2x or 1x if that
happens. **1x is the picture exactly as on the console.**

## The launcher

**3DO Launcher** shows every converted game as a tile with its cover. Start one with a
double-click, Enter, or the A button.

- It lists the `games\` folder; **Games folder…** points it at another folder.
- Search with Ctrl+F; sort by name, recently played or most played.
- Controller: D-pad or left stick to move, A or Start to play, Y to rescan, B to clear the search.
- Right-click a tile → **Set cover image from file…** to use your own picture.
- **Get box art** downloads covers from the free libretro thumbnails collection. This is the
  only thing in 3DO to PC that goes online, and only when you ask for it.
- The launcher minimises while a game runs and comes back when it exits.
