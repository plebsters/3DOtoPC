# FAQ

**Is this an emulator?**
No. An emulator interprets the console's code while you play. 3DO to PC translates the
game's code into a Windows program ahead of time and replaces the 3DO's operating system, so
the game runs as native code. A small interpreter covers code that couldn't be translated.

**Do I need a 3DO BIOS?**
No. Converted games don't use the BIOS; the runtime replaces the OS. Only the developer tool
for [comparing with the console](Comparing-with-the-console) needs one, for the emulator.

**Do I need Visual Studio?**
No. The installer includes its own compiler. Visual Studio is only needed to build 3DO to PC
itself from source.

**Does it go online?**
No. There is no network code in the converter or in converted games. The launcher's **Get box
art** button is the only exception, and only when you press it.

**Where do I get games?**
From your own discs. Make an image (`.cue`/`.bin`, `.iso` or `.chd`, packed in a `.zip`, `.7z` or `.rar` if you like) of a disc you own. 3DO to PC
doesn't include or download games, and the project can't help find them.

**Can I share the games I convert?**
A converted game contains the original game's files and code, so it is as copyrighted as the
disc. Keep it for yourself.

**Which games work?**
See [Game compatibility](Game-compatibility). 119 of 343 listed games are playable so far,
and most of the rest start and run.

**Why does the first conversion take so long?**
The compiler builds its runtime once (about 3 minutes). Later conversions only compile the
game's own code.

**Why is a game slow or the sound crackly?**
Usually the detail level. Press F12 to go down to 2x or 1x. Ctrl+F shows whether frames take
longer than 16.7 ms.

**Why do games run at the same speed as on the 3DO, not faster?**
On purpose. Games were written for the 3DO's speed: their movement, music and timing depend
on it. The runtime counts the console's CPU clocks and gives each frame what the console had.

**Can I play at a higher resolution?**
Yes, up to 4x (1280x960) with F12. 3D shapes get smooth edges; the original textures stay as
they were.

**What happens to my saves when I update?**
The game's own saves (`nvram\`) keep working, including after you convert it again. Save
states (F5) only load into the same conversion.

**Does it run on Mac or Linux?**
Converted games are Windows programs. The converter and runtime build on Linux for testing,
but there is no Mac or Linux player.
