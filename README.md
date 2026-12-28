# ossys-dos

The MS-DOS personality: a component of OSSys. It runs MS-DOS programs (`.exe`
and `.com` files, and batch files, `.bat`) on OSSys, each in a window of its
own, in a whole emulated PC: DOSBox Staging 0.83.0, built for WebAssembly, with
its interpreting cores (normal, simple, full and prefetch) and its dynamic
recompiler with a back end of OSSys's own that writes WebAssembly (below),
Sound Blaster, AdLib,
Gravis UltraSound, General MIDI through FluidSynth, the Roland MT-32 through
libmt32emu (with the user's own ROMs), and a VGA or SVGA screen drawn by SDL
into the window.

Licence: GPL-2.0-or-later, as DOSBox Staging. NOTICE says which files are under
which licence.

Optional: an image built without it simply has no MS-DOS personality. It builds
on the base and on ossys-lgpl (FluidSynth and libmt32emu).

## The dynamic core

Staging's dynamic cores write machine code into memory and jump to it, which a
WebAssembly program cannot do. `ports/dosbox-staging/src/risc_wasm.h` is a back
end for its portable recompiler (dynrec) that writes WebAssembly instead: each
block of x86 code becomes a function, and `src/risc_wasm_run.h` gathers the
blocks that have run 50 times into modules of up to 48 and loads them into the
program with OSSys's `<ossys/code.h>`; until then, and for everything the
recompiler leaves alone, the normal core interprets
(`patches/0009-dynamic-core-in-webassembly.patch`). `core = auto`, OSSys's
setting, is this core in real and protected mode; `core = normal` in a
machine's or a program's `dosbox.conf` is the interpreter alone. Processor-bound
code runs 2.6 to 5.8 times as fast at `cycles = max` (a loop writing the screen
1.3 to 1.65). What would gain nothing is the normal core's, so that nothing is
slower than with `core = normal`: blocks that end in a callback, an INT or an
IRET, single-stepping, code in a page written to as data, and the whole machine
for a few milliseconds at a time while a program is in DOS call after call or
waiting at a prompt; REP MOVS, STOS and LODS are helpers written as the normal
core's loops are. `DOSBOX_JIT_STATS=1` in the environment prints what was
compiled when DOSBox ends (`DOSBOX_JIT_LEAVE=0` and `DOSBOX_JIT_STRINGS=0` turn
those two off, for comparing). `tests/workloads.ts` holds the DOS programs,
written there as bytes, that check it against the interpreter: an instruction
test of 252 sections, 16-bit protected mode (a call gate, an interrupt gate, a
32-bit segment, faults returned from), 32-bit protected mode, paging with page
faults, the trap flag with the timer interrupting, code that changes itself,
the sieve and a timer count.

## How it plugs in

A personality is two files in the image: its program, and its manifest in
/usr/lib/personalities/<name>.json (the base's docs/ref/system.md, "Loadable
personalities"). This component's manifest is
`ports/dosbox-staging/personality.json`:

- it recognises a file starting `MZ` (any name) and a `.com` or `.bat` file,
  and starts it as `/usr/systems/dos/bin/dosbox --ossys-open <file>
  [arguments]`, from bash (`./HELLO.COM`), from execve and posix_spawn, and
  by a double-click in the Filer;
- the program, `/usr/systems/dos/bin/dosbox`, is marked as the personality
  `dos`'s. It reaches what OSSys's own programs do unless the user has chosen
  to confine MS-DOS programs (Configure ▸ System, "MS-DOS programs: confine
  its programs"; the base's ADR 0138). Confined, it is held to the manifest's
  reach: the process,
  Wimp, audio and personalities interfaces; `/home` and `/tmp` to read and
  write (`/home/!Boot` read-only, as for every confined personality),
  `/usr/systems/dos` and `/usr/share/soundfonts` to read; no other programs,
  no network, no printing; the clipboard;
- `/usr/systems/dos` (the program, its resources and OSSys's settings) is the
  group `dos`'s, for its members alone (`component.json`'s `image-groups`): a
  user outside it is told "MS-DOS programs are for members of the group dos".
  Configure ▸ System ▸ Personalities turns it off;
- confined, what the user opens with DOS or drops on its window outside that reach (a
  host folder mounted elsewhere, `/apps`, the computer's files in
  `/host/dropped`) is lent to it for as long as it runs (the base's ADR 0136):
  Open with DOS lends a folder itself and an image's folder, a double-click of
  a program or image its folder (the file alone in the root of a mount), a
  drop each path dropped,
  read-write where the place may be written. The front end needs nothing for
  it: it opens the path it is given, and a lent folder DOS may not write to
  keeps its writes in `~/DOS/Saves` as any other does. Tasks shows the loans
  ("dosbox (DOS), lent /host/games").

The front end (`ports/dosbox-staging/src/ossys_front.cpp`) turns
`--ossys-open` into DOSBox Staging's command line: OSSys's settings
(`/usr/systems/dos/dosbox-ossys.conf`), then the machine folder's
`~/DOS/dosbox.conf` if there is one, then a `dosbox.conf` beside the program,
each later one winning (that last given as a `--conf` too, with
`--nolocalconf`, since Staging would otherwise read it first); the program's
folder as C:, the program run with its arguments, and the window closed when it
ends. A 32-bit Windows program is refused, saying so, with status 126, and so
is a 16-bit one where there is no Windows 3.1 machine. With no file (`dosbox`
alone) it gives the DOS prompt, in
`~/DOS` when that folder exists (Staging then mounts `~/DOS/drives/c` as C:).

On the desktop (stage 3, the base's ADR 0125): the window takes the desktop's
keys while it has the keyboard (F12, Ctrl-F2, Ctrl-Alt-arrows go to DOS; the
window switcher and Shift-Ctrl-F12 stay the desktop's: `TakeDesktopKeys` in
`ossys_front.cpp`, one line to turn it round); the DOS menu, the desktop's own,
opens on a menu click with Ctrl held or the Menu key (Pause, Capture the mouse,
Send keys, Speed, Paste as typing, Mute, Screenshot, Quit); emulation and sound
pause while the window cannot be seen (`patches/0003-desktop-menu-and-pause.patch`).
`!Boot` (installed as `/usr/systems/dos/!Boot`, the manifest's `desktop.start`)
gives the Filer DOS's pictures for `.exe`, `.com` and `.bat` files.

Files and images (stage 5a): a DOSBox configuration (`dosbox.conf`, or a
directory `!Name` holding one, which the Filer shows as DOS's application) runs
from its folder; a CD image (`.cue`, `.iso`) is D:, a floppy's (`.ima`, or an
`.img` of 2.88 MB at most) A:, beside the machine folder's C:; a larger `.img`
is C:; a folder is C:. `.iso` and `.img` come by the Filer's Open with DOS
(the manifest's `desktop.open-with`). A program in a folder DOS may not write
to keeps its writes in `~/DOS/Saves/<the folder's name>`, an overlay on C:
(`patches/0004-files-and-images.patch`). A disc image or folder dropped on a
DOS window is mounted in that machine.

Sound (stage 4): Staging's mixer goes through SDL's OSS driver to `/dev/dsp`,
which since the base's 26 Dec 2026 change holds what it buffers to the two
fragments SDL asks for (the base's ADR 0018, its note), about 21 ms here.
General MIDI goes by the MPU-401 to FluidSynth with the system's soundfont.

The picture and speed (27 Dec 2026): Staging hands each frame that changed to
the desktop at the DOS picture's own size (640 by 400 for mode 13h and text,
640 by 480, ...), and the desktop scales it to the window the user has, in the
shape Staging's own draw rectangle has: 4 to 3, or square pixels with `aspect
= false`; smoothed with `output = texture`, sharp with `output = texturenb`
(`patches/0008-the-dos-picture-at-its-own-size.patch`, over the base's
`SDL_OSSYS_PresentPicture`; the base's ADR 0154). The window keeps its size
when DOS changes mode. SDL's software renderer, which stretched every frame to
an 800 by 600 window on the emulation's thread, is used only for a capture of
the window's picture, or with `SDL_OSSYS_PICTURE=0` in the environment (the
picture as it was before, to compare). A frame is presented only when it changed
(`patches/0007-present-what-changed.patch`: Staging otherwise stretches and
pushes all 70 frames a second, changed or not), and a present never waits for
the screen (`SDL_OSSYS_PACE=0`, set by the front end: the wait once made
`cycles = max` fall to 200 cycles a millisecond, since Staging lowers the
cycles whenever a millisecond tick comes more than 15 ms late). `cpu_cycles =
max` in a `dosbox.conf` now gives the machine's speed: over 100 million
instructions a second in a browser on the machine it was measured on.

The application `apps/Utilities/!DOS` (the group's, as `/usr/systems/dos` is)
gives the prompt in the machine folder `~/DOS`, which it makes the first time:
`drives/c` (C:), a commented `dosbox.conf`, `Saves`, `Captures`, `ROMs` and
`SoundFonts`.

Windows 3.1 (stage 7, the base's ADR 0126): `apps/Utilities/!Win31` makes the
machine `~/DOS/Windows` from the user's own installed Windows disc image (a PC
hard disc's image with Windows in C:\WINDOWS: a raw `.img`, a RISC OS DOSDisc
file, a fixed-size `.vhd`), copied there as `Windows.img` or used where it is
(its file `disc` names which), and starts it: `dosbox --ossys-windows`, which
mounts the disc as C: (its geometry from its partition table where Staging
cannot work it out, and `patches/0005-mount-geometry.patch` so that MOUNT takes
the geometry options at all) and runs WIN under Staging's own DOS. A 16-bit
Windows program (`NE`) opened runs in that machine, its folder as the next
free drive (E:, since the machine's `drives/d` is D:, for drivers' files). The
seamless mouse is VBMOUSE.DRV of VBADOS 0.67 (GPL-2.0-or-later, the released
binary checked by SHA-256, with the release's source in
`/usr/systems/dos/doc/vbados`), which !Win31 installs into the machine's copy
only when the user says so (`!Run --mouse`), saying what it changed.
`patches/0006-imul-word-flags.patch` mends Staging's IMUL of words, whose wrong
overflow flag made Windows' VGA driver leave the pointer's marks on the screen
at every upward move, whichever mouse driver it had.

Where things are is set in one place each: the program's path is the
manifest's `program` (the recipe installs everything under the directory above
its `bin/`, and compiles that directory into the front end), and the machine
folder is `MachineFolder` in `ossys_front.cpp`.

## How it is built

`pnpm ports`, in the base, runs its one recipe, `ports/dosbox-staging/build.sh`
(`component.json`'s `ports`), after the base's own and ossys-lgpl's. It sources
the base's `toolchains/ports/lib.sh` (through `OSSYS_ROOT`), fetches DOSBox
Staging's release (checked by its SHA-256), applies `patches/` and adds the
front end, and builds it with Staging's CMake and ninja as a cross build with
ossys-c++ (threads and C++ exceptions). It links the libraries the base's
recipes build (SDL 2, SDL2_image, libpng, zlib, SpeexDSP, Opus, opusfile, iir1)
and ossys-lgpl's (FluidSynth, libmt32emu). The program, its resources and doc/
are staged in `.cache/ports/systems/dos`, outside `out/`; the manifest goes
into `out/usr/lib/personalities/dos.json`. The program is built in
`.cache/dos/build`.

## Tests

Its own tests are in `tests/`, run from a base checkout against the image as
built there:

    pnpm components check ossys-dos            # its Vitest files, and its specs in Chromium
    pnpm components check ossys-dos --record   # the same; once they pass, `tested-with` in component.json

`tests/dos.test.ts` (the whole stack in Node): a `.COM` program, written as
bytes by the test, run from bash, its batch file writing into the folder; what
the confinement keeps from it; a Windows program refused; the personality
refused when turned off and to a user outside the group. `tests/dos.spec.ts`
(Chromium): a DOS window opens and shows the prompt; a batch file
double-clicked in the Filer, drawn with DOS's sprite, records the keys DOS is
given (F12 and Ctrl-F2 reach it, the switcher's does not, the DOS menu's Send
keys does); `!DOS` makes the machine folder, and iconised, emulation pauses;
a floppy's image opened by Open with DOS is A:, and a folder dropped on the
window D:. `tests/dos.test.ts` also opens images (made by Staging's MAKEIMG and,
for a CD, by the test) and an application directory, each with its drives, and
keeps a program's writes into a read-only folder in `~/DOS/Saves`.
`tests/win31.spec.ts` (Chromium) needs the owner's Windows disc image, named by
`OSSYS_WIN31_MEDIA`, and is skipped without it: the image uploaded into /home,
!Win31's first run, and Program Manager used to start Notepad, which saves a
file, before Windows is left; then VBMOUSE.DRV put in, Windows started again,
and the seamless pointer taken down and up the screen must leave it as it was.

## What the user supplies

DOS programs, games and their data, the Roland MT-32's ROMs and any other
soundfont are the user's own, never in this repository or the image. So are
Windows 3.1 (an installed disc image, for !Win31) and any driver for it that is
Microsoft's, Creative's or S3's (`/apps/Docs/Windows31.html` says which).

## Corresponding source

What an OSSys image carries from this component is built from three things, which
together are its complete corresponding source, with the scripts that control its
compilation and installation:

- DOSBox Staging's release, which its recipe (`ports/dosbox-staging/build.sh`) names by
  URL and SHA-256 and refuses in any other form (the image's
  `/usr/systems/dos/doc/SOURCE` repeats both), with Asio's, which it names the same way;
- this repository at the commit the base's `components.json` pins: the recipes, the
  patches, the files compiled with the programs, and the edits the recipes make in place;
- the base repository at the commit the image was built from: its `toolchains/` (`lib.sh`,
  `ossys-cc`, the C library's port, the scripts that pin the compilers) and the files of
  its own that recipes compile in (`packages/c` among them).

Whoever distributes binaries built from this component (an image, or a site that serves
one: a browser fetching the image's files receives copies of them) must give those who
receive them that source, under the same licence. The way that suits every licence here
is to offer it from the same place as the binaries: copies of this repository and of the
base at their commits, and a copy of each release the recipes name, since those addresses
are third parties' and may change. For programs under version 3 of the GPL, LGPL or AGPL
sent over a network, that equivalent access from the same place (or from another server
the distributor makes sure stays available) is what the licence asks (GPL-3.0 section
6(d)). For programs under version 2 of the GPL or 2.1 of the LGPL, and under version 3
only with copies on a physical medium (GPL-3.0 section 6(b)), a written offer will do
instead (GPL-2.0 section 3(b), LGPL-2.1 section 6(c)), worded for instance:

    For at least three years from the date you received this copy, <distributor> will
    give anyone who asks, for no more than the cost of making and sending it, a complete
    machine-readable copy of the corresponding source of the programs in this OSSys
    image that are under the GNU GPL, LGPL or AGPL, on a medium customarily used for
    software interchange. Write to <address>. Each program's SOURCE note in
    /usr/share/doc (or its application's doc/) names its release, the changes made to
    it and the recipe it was built with.

The libraries linked into the program from the base and from ossys-lgpl are built by
those repositories' recipes, whose own SOURCE notes are in /usr/share/doc.

## Where it lives

Its repository is named in the base's `components.json`
(https://github.com/ossyscloud/ossys-dos), which pins the commit the base is
built with (none yet: it is still in the base's tree). In a checkout of the
base it sits at `components/ossys-dos`.
