# ossys-dos

The MS-DOS personality: a component of OSSys. It runs MS-DOS programs (`.exe`
and `.com` files, and batch files, `.bat`) on OSSys, each in a window of its
own, in a whole emulated PC: DOSBox Staging 0.83.0, built for WebAssembly, with
its interpreting cores (normal, simple, full and prefetch; the dynamic cores,
which write machine code and jump to it, cannot run here), Sound Blaster, AdLib,
Gravis UltraSound, General MIDI through FluidSynth, the Roland MT-32 through
libmt32emu (with the user's own ROMs), and a VGA or SVGA screen drawn by SDL
into the window.

Licence: GPL-2.0-or-later, as DOSBox Staging. NOTICE says which files are under
which licence.

Optional: an image built without it simply has no MS-DOS personality. It builds
on the base and on ossys-lgpl (FluidSynth and libmt32emu).

## How it plugs in

A personality is two files in the image: its program, and its manifest in
/usr/lib/personalities/<name>.json (the base's docs/ref/system.md, "Loadable
personalities"). This component's manifest is
`ports/dosbox-staging/personality.json`:

- it recognises a file starting `MZ` (any name) and a `.com` or `.bat` file,
  and starts it as `/usr/systems/dos/bin/dosbox --ossys-open <file>
  [arguments]`, from bash (`./HELLO.COM`), from execve and posix_spawn, and
  by a double-click in the Filer;
- the program, `/usr/systems/dos/bin/dosbox`, is marked as the confined
  personality `dos`'s, and so is held to the manifest's reach: the process,
  Wimp, audio and personalities interfaces; `/home` and `/tmp` to read and
  write (`/home/!Boot` read-only, as for every confined personality),
  `/usr/systems/dos` and `/usr/share/soundfonts` to read; no other programs,
  no network, no printing; the clipboard;
- `/usr/systems/dos` (the program, its resources and OSSys's settings) is the
  group `dos`'s, for its members alone (`component.json`'s `image-groups`): a
  user outside it is told "MS-DOS programs are for members of the group dos".
  Configure ▸ System ▸ Personalities turns it off.

The front end (`ports/dosbox-staging/src/ossys_front.cpp`) turns
`--ossys-open` into DOSBox Staging's command line: OSSys's settings
(`/usr/systems/dos/dosbox-ossys.conf`), then the machine folder's
`~/DOS/dosbox.conf` if there is one, then a `dosbox.conf` beside the program;
the program's folder as C:, the program run with its arguments, and the window
closed when it ends. A 16-bit or 32-bit Windows program is refused, saying so,
with status 126. With no file (`dosbox` alone) it gives the DOS prompt, in
`~/DOS` when that folder exists (Staging then mounts `~/DOS/drives/c` as C:).
Nothing here makes `~/DOS`.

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
(Chromium): a DOS window opens and shows the prompt.

## What the user supplies

DOS programs, games and their data, the Roland MT-32's ROMs and any other
soundfont are the user's own, never in this repository or the image.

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
