# Playing

**Start a converted game from the launcher, or run its `.exe` directly.** Press **F1** in the
game window to see every key, **F2** to see the button mapping, **Shift+F2** to change it, and
**Esc** (or Back+Start on the controller) for the pause menu.

## Controls

| 3DO button | Keyboard | Xbox controller |
|---|---|---|
| D-pad | Arrow keys | D-pad or left stick |
| A / B / C | Z / X / C | A / B / X |
| L / R | A / S | LB / RB |
| Play (Start) | Enter | Start |
| X (Stop) | Backspace | Back |
| Next disc | F4 | |
| Pause menu | Esc | Back + Start |
| Fast-forward (hold) | Tab | Right trigger |
| Rewind (hold) | R | Left trigger |

**Player 2:** plug in a second controller and it is the 3DO's second control pad, with the
same buttons as player 1's controller. Two-player games (Slam 'n Jam, fighting and sports
games) see two pads.

**Fast-forward** runs the game at 3× speed without sound, for intros and loading.
**Rewind** goes back up to the last 20 seconds. A key or trigger you gave to a 3DO button
(see below) is that button instead.

### Changing the buttons

**In the launcher:** **Buttons…** at the top (or right-click a game, **Buttons…**). Choose
*Every game* or *<game> only*, click a box and press the key or controller button for it
(Delete: none, Esc: leave it), then **Save**. **Standard buttons** puts back the ones above;
**Remove this game's own buttons** makes a game use the every-game ones again.

**In a game:** press **Shift+F2**. It asks for each 3DO button in turn (Up, Down, Left, Right, A,
B, C, L, R, Play, Stop): press a key to change its key, or a controller button to change its
controller button; the other one stays as it was (go through again to change both).
**Esc** keeps what it has and goes on, **Delete** leaves it without a key, **F2** stops without
saving. At the end choose where to save:

| Key | Saves |
|---|---|
| Enter | for every converted game (`%APPDATA%\3DO to PC\controls.cfg`) |
| G | for this game only (`controls.cfg` next to its `.exe`; it wins over the one for every game) |
| D | back to the standard buttons above, for every game |
| Esc or F2 | nothing |

A key or button you give to one 3DO button is taken off any other. The controller's triggers
(LT / RT), Y and the stick clicks (LS / RS) can be used too. The left stick always works as
the D-pad, and F1 to F12 and Esc stay the window's own keys. **F2** shows the mapping in use
and says when it is the game's own. `controls.cfg` is a text file
(`key.A=0x5A` is a Windows key code, `pad.A=A` a controller button, `none` for none); delete
it to go back to the standard buttons.

## Pause menu

Press **Esc**, or **Back and Start together** on the controller. The game stops and a menu
offers everything the F-keys do, so a controller alone reaches it all:

| Line | Does |
|---|---|
| Resume | back to the game (Esc, B or Start do the same) |
| Save state / Load state | the slot (left/right to choose 1 to 9), when it was saved and a picture of it |
| Change buttons | the same as Shift+F2 |
| Fullscreen, Picture shape, Look, Detail | left/right or A to change |
| Volume | 0 to 100% |
| In the background | pause the game while you use another window, or keep it running |
| Next disc | for multi-disc games (as F4) |
| Quit | closes the game, keeping your place (below) |

Keyboard: arrows, Enter or Space, Esc. Controller: D-pad or left stick, A, B.

## Continue where you left off

Closing a game (Quit in the menu, or the window's close button) saves where you are, as
`savestates\resume.state`. Next time, **Play** in the launcher asks **Continue** or **Start
over**. A game closed in its first five seconds, one that crashed, or one that ended by
itself keeps the place it had. Running the game's `.exe` yourself starts it from the beginning
(add `--resume` to continue).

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
| F9 | Look: **Sharp**, **Smooth** (filtered), **Scanlines** (best at 3x or more), **Sharp smooth** (crisp, without shimmer at in-between sizes), **CRT** (curved tube, glowing scanlines, phosphor mask) |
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
- **Drop discs onto the launcher** to add games (`.cue`, `.iso`, `.bin`, `.chd`, `.zip`, `.7z`,
  `.rar`, or a folder of them). They are converted in the background, one after another; the
  footer shows how far it got, and each game appears when it's ready.
- The footer shows what the [compatibility list](Game-compatibility) says about the selected
  game: playable or not, how far testing got, how closely it matched the console.
- **Add to Steam** puts every game in your Steam library with its cover (right-click a game
  for just that one). Close Steam first. To continue where you left off when starting from
  Steam, add `--resume` to the game's launch options there.
- **Play** on a game you closed mid-way asks **Continue** (from where you left off) or
  **Start over**; with a controller, left/right and A.
- **Buttons…** sets the keys and controller buttons (see [Changing the buttons](#changing-the-buttons)).
- **Update N games** appears when games were made by an older version of 3DO to PC. It
  rebuilds them from their own `data` folders with this version (a few minutes each; other games
  can be played meanwhile), keeping their covers and the games' own saves. Save states and
  places to continue from, saved before, don't load in the rebuilt games. Each game's
  `update.log` says what happened.

## Patches and cheats

A `patches.cfg` text file next to a game can change its memory when it runs: a patch (a fix,
or a widescreen or frame-rate change worked out for that game) or a cheat (a value held every
frame). Each `[section]` is one; `on=0` turns it off. `expect=` lines check the bytes are the
ones the patch was made for, so a patch for another release of the disc is left out.
`tdort.log` says what was applied. No patches come with 3DO to PC yet. The format is in the
[README](https://github.com/plebsters/3DOtoPC#patches-and-cheats-patchescfg).

## HD texture packs

> **Experimental:** new, and tried mostly on Escape from Monster Manor. Some games may have
> pictures that aren't replaced, or that look out of place. **HD textures** in the pause menu
> switches the pack off at any time.

A pack swaps a game's pictures (walls, sprites, menus) for finer ones when you play at Detail
2× or more (F12). The launcher makes one for you: right-click a game → **HD textures…** →
**Make an HD texture pack**. It reads the game's pictures from its files and upscales each 4×
with an AI upscaler (Real-ESRGAN, on your graphics card; *Smooth* works without one). Then
press **Play now**: it sets Detail 4× for you. **HD textures** in the pause menu turns the
pack off and on, to compare.

Some pictures are only made while the game runs: **Play and collect more**, play the parts
you want covered, and come back to upscale the new pictures. A game made by an older 3DO to
PC is updated first (saves kept).

Everything happens on your PC. By hand, without the launcher:

1. `"3DO to PC CLI" textures <game folder>` saves the pictures in the disc files to
   `textures\dump`; playing with that folder there adds each new picture the game draws.
2. Upscale them into `textures\` with `tools\hd\upscale_textures.py` (an AI upscaler, on the
   CPU), or paint your own: same file names, any size, with the `.plut`/`.rows` files beside
   them copied too.
3. Play at Detail 2× to 4×.

Movies, and pictures a game draws pixel by pixel, aren't replaced. Packs made from your
discs are the game's art: keep them to yourself. Details in the
[README](https://github.com/plebsters/3DOtoPC#hd-texture-packs).
