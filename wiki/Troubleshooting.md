# Troubleshooting

**Start with `tdort_report.txt` next to the game's `.exe`.** Every run writes it when the game
ends, and its first line says what happened. Most problems can be explained from that file
alone, without the disc.

## The verdict

| Verdict | Meaning |
|---|---|
| `RUNNING` | The picture was still changing at the end |
| `WAITING FOR INPUT?` | The picture stopped changing, but the game is still reading the controller (usually a menu) |
| `BLACK SCREEN` | The screen has been black for a while, though the game is still reading the controller (after Quit was chosen, or a fault) |
| `STALLED` | The picture stopped changing; names the thread that is stuck and what it waits for |
| `DEADLOCK` | Every thread is waiting and nothing can wake them |
| `CRASH` | The reason, the address and the thread |
| `EXITED` | The game ended itself |

Below the verdict come every thread's state and last ten OS calls, message ports with unread
messages, the last disc reads, free memory, and problems the log reported (files not found,
out of memory, unsupported calls).

## Common problems

| Problem | What to try |
|---|---|
| The conversion fails at **Compile** | Check the top-right pill says a compiler was found. Copy the log and open an issue with it. |
| The first conversion is very slow | Normal: the compiler builds its runtime once (about 3 minutes). Later conversions are much faster. |
| The game is slow or the sound clicks | Press F12 to lower the detail to 2x or 1x, and Ctrl+F to see whether frames take longer than 16.7 ms. |
| The picture looks uneven with **Sharp** | Use a window size that is a multiple of the detail level (F7), or **Smooth** (F9). |
| The game asks for disc 2 and nothing happens | Press F4 to put in the next disc. |
| A save state won't load | States only load into the same conversion; after converting again, older ones are refused. |
| The game stops at the same place every time | Send its `tdort_report.txt` and `tdort.log` in an issue. |
| The game reached code the converter missed | The log says so. Convert again with **Extra function discovery**, or give its `interp_hits.txt` as **Runtime hints**. |

## Reporting a problem

Open an [issue](https://github.com/plebsters/3DOtoPC/issues) with:

- the game's name and the disc's region (US, EU, JP);
- the 3DO to PC version;
- what you did and what happened (a screenshot helps: F10);
- `tdort_report.txt` and `tdort.log` from the game's folder.

These files hold no game data. Please don't attach disc images or game files.

## Logs and debugging

`tdort.log` records the first OS calls, every call the runtime doesn't implement, a status
line for every task every 2 seconds, crash reports and, at exit, the most-called OS functions.

A converted game also takes these flags:

| Flag | Does |
|---|---|
| `--headless` | Runs without a window (with `TDORT_FRAMES=n` to stop after n frames) |
| `--trace` | Logs every OS call and task switch |
| `--interp` | Runs everything in the interpreter instead of the compiled code |

The README lists every environment variable for testing and debugging, including scripted
button presses (`TDORT_PRESS`), screenshots at set frames (`TDORT_SNAP`), sound recording
(`TDORT_WAV`) and the `TDORT_OLD_*` switches that turn a single fix off. If a game got worse
after an update, the matching `TDORT_OLD_*` switch shows whether that fix is the cause.
