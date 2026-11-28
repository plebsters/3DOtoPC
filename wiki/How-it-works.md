# How it works

**3DO to PC is a static recompiler plus a replacement for the 3DO's operating system.** It
translates a game's ARM code into C++ ahead of time, compiles it into a Windows program, and
links it with a runtime that does what the console's OS and hardware did.

```
 disc.iso/.bin ──► disc reader ──► data\ (the disc's files)
                        │
                   LaunchMe and the other programs on the disc
                        │
                 control-flow analysis
                        │
                C++ generator (src\recomp_*.cpp)
                        │
          local compiler (zig/clang)  ──►  Game.exe  +  data\
                                             │
                        runtime: hybrid dispatcher
                         ├─ compiled block found and unchanged → native code
                         ├─ otherwise → ARM60 interpreter (same rules)
                         ├─ OS calls → Portfolio replacement
                         └─ window, controller, sound, frame pacing
```

## The conversion

1. **Read the disc.** The Opera file system (2048- or 2352-byte sectors) is read and the
   disc's files are copied into `data\`.
2. **Find the code.** The main program (`LaunchMe`) and every other program on the disc
   (front ends, movie players, game parts loaded later) are analysed to find their code
   blocks and how they connect.
3. **Generate C++.** Each block becomes C++ that calls the same instruction routine the
   interpreter uses, so the compiler folds the decoding away.
4. **Compile** with the bundled compiler into the game's `.exe`.

## While the game runs

- **One set of ARM rules.** The interpreter and the compiled code share one definition of
  every instruction, so the two can't disagree. Compiling bytes that turn out to be data
  does no harm.
- **Indirect jumps** (returns, jump tables) go back to a dispatcher. A target with no compiled
  block is interpreted.
- **Feedback.** On exit the game writes `interp_hits.txt`, the addresses it had to interpret.
  Give that back as **Runtime hints** and those blocks are compiled next time.
- **Programs loaded later** are compiled too. When the game loads one, the runtime recognises
  it by its hash and switches on each compiled block whose bytes still match.
- **Self-modifying code.** Writes into compiled code are tracked; a block whose bytes change
  falls back to the interpreter.

## The OS replacement

The 3DO's operating system, Portfolio, is replaced by the runtime: the kernel (tasks,
threads, signals, messages, memory), file system, graphics (screens, the cel engine, display
lists), audio (the DSP's instruments, samples, mixers, envelopes), the event broker
(controllers), and the math, international, compression and Japanese-text folios. All 330
calls of its eight folios have an implementation.

Its interface numbers come from the public Portfolio SDK headers. The leaked Portfolio
sources are used only for interface facts (call names, numbers, documented behaviour); no
code is taken from them.

## Timing

The 3DO's ARM60 runs at 12.5 MHz with no cache, so the runtime counts each instruction's
clocks, as the console's CPU would spend them. The cel engine's drawing time, OS call costs
and a 2x CD drive's speed (about 300 KB a second) are counted too. Each frame gets
12.5 MHz / 60 Hz of clocks, so a game that needs more slows down, as on the console.

## Picture and sound

- The game draws into its own 320x240 screens exactly as on the console. With higher detail
  (F12), each shape is also drawn into a finer copy of the screen, by worker threads on other
  CPU cores; that copy is shown. The window draws through Direct3D 11, or GDI as a fallback.
- Sound is mixed at 44.1 kHz from the game's DSP instruments and played through Windows.
