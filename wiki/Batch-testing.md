# Batch testing your library

**Drag the folder that holds your disc images onto `Batch-Test.bat` and leave it running.**
Overnight works well. It converts every game, runs each one for about 90 seconds without a
window, and writes a report with screenshots.

This is different from [Batch convert](Converting-games#batch-convert) in the window: batch
convert only converts, while the batch tester also runs each game and records how far it got.

## What it does for each game

1. Converts it into `games\<Name>\`, so the launcher shows it afterwards.
2. Runs it without a window for about 90 seconds of game time: 30 seconds untouched for logos
   and intros, then pressing Start, A, C and directions every 2.5 seconds to get through menus.
3. Saves its log, its diagnosis and five screenshots to `batch-results\<Name>\`.

## What you get at the end

| File | What it holds |
|---|---|
| `batch-results\report.html` | Every game with its result, diagnosis and screenshots |
| `summary.csv` | One row per game, with a **Diagnosis** column |
| `problems.txt` | Missing OS features, most common first, then the diagnosis of every game that crashed, stalled or stopped |
| `batch-results-<date>.zip` | All of the above, ready to send. No game data goes into it. |

## Results

| Result | Meaning |
|---|---|
| **Running** | Still going and drawing at the end |
| **Waiting for input** | A still picture, but the game was reading the controller to the end (a menu or title screen) |
| **Stalled** | The picture stopped changing and the game was not waiting for input |
| **Deadlock** | Every thread was waiting and nothing could wake them (a thread waiting for a button press doesn't count: a paused game isn't deadlocked) |
| **Screen stuck** | No runtime verdict, and the last two screenshots are identical |
| **Exited** | The game ended itself |
| **Crashed** | See its `tdort_report.txt` |
| **Timed out** | Ran past the time limit |
| **Conversion failed** | The converter or the compiler stopped with an error (when it wrote nothing, the detail gives its exit code and the free disk space) |
| **Not tested** | Less than 3 GB was free on the games drive, so the game was skipped; free some space and run the batch again, which tests these and any failed conversions again |
| **Conversion timed out** | Still converting after 60 minutes |

The status follows the runtime's diagnosis (`tdort_report.txt`), so the Status and Diagnosis
columns agree. "Waiting for input" usually just means a menu that needs a particular button:
check the screenshots before treating it as a bug. A failed memory request (AllocMem) is
listed as a problem only for games that stalled, crashed or stopped: some games size their
memory by asking until a request fails.

## Duplicates and multi-disc games

Copies of the same disc (an `.iso` and a `.cue` of one game, or a folder from an earlier
extract) count as one. The tester keeps the best copy (`.cue`, then `.iso`, then a folder,
then `.bin`, then a `.chd`, then a `.zip` / `.7z` / `.rar`) and lists the skipped ones.
Packed discs are found like the others; of a multi-part RAR only `part1` is a game. Discs of one game (`(Disc 1 of 2)`, `(Disc 2 of 2)`)
are converted together.

## Options

Games already tested are skipped, so you can close the window and start again later. From a
PowerShell prompt:

| Option | Does |
|---|---|
| `tools\batch-test.ps1 <folder> -Rerun` | Tests everything again |
| `-Only "Gex*"` | Picks games by name |
| `-Frames 9000` | Runs each game longer (60 frames = 1 second) |
| `-TimeoutMinutes 20` | Time limit per game |
| `-ConvertTimeoutMinutes 90` | Time limit per conversion |
| `-Opera` | Also runs each disc in the Opera emulator with the same buttons and scores how closely the pictures match (the OperaMatch column: % of frames that look the same after the console's boot logo; each game links its comparison report). Needs `tools\reference\Setup-Reference.ps1` run once. About three times slower |
| `-OperaTimeoutMinutes 45` | Time limit per Opera comparison |

## Antivirus

Windows Defender may quarantine the converter partway through a batch: it is unsigned, freshly
built on your PC, starts hundreds of compiler processes and writes hundreds of new programs,
which its behaviour checks can mistake for malware. The batch then stops with a message saying
the converter is gone. Restore it (Windows Security > Virus & threat protection > Protection
history > Actions > Restore), add the whole `3DO to PC` folder under Exclusions, and run the
batch again: games already tested are skipped.
