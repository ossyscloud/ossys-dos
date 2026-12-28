#!/usr/bin/env bash
# DOSBox Staging 0.83.0, the PC emulator of the MS-DOS personality: the program, its resources, OSSys's configuration
# and the personality's manifest.
#
#   /usr/systems/dos/bin/dosbox          the program, marked as the confined personality dos's (the custom section
#                                        "ossys.confine"), for the group dos (component.json's image-groups): staged in
#                                        .cache/ports/systems/dos, never in out/, which goes into the image whole
#   /usr/systems/dos/resources/          Staging's resources: code pages and keyboard layouts (FreeDOS's), translations,
#                                        mapper files, the Y: drive's tools; not the OpenGL shaders or the web server's
#   /usr/systems/dos/dosbox-ossys.conf   OSSys's settings (beside this file), which the front end gives Staging first
#   /usr/systems/dos/!Boot               the pictures of the files DOS runs, acted on at the desktop's start for the
#                                        group's members (the manifest's desktop.start; !Boot beside this file)
#   /apps/Utilities/!DOS                 the application (the component's apps/), the DOS prompt in the machine folder
#                                        ~/DOS, which it makes the first time: the group's too, staged in
#                                        .cache/ports/systems/dos-apps
#   /apps/Utilities/!Win31               the application that makes and starts the Windows 3.1 machine ~/DOS/Windows from
#                                        the user's own installed Windows disc image (ADR 0126): the group's too
#   /usr/systems/dos/win31/              VBMOUSE.DRV and its OEMSETUP.INF, VBADOS 0.67's Windows 3.x mouse driver (by
#                                        Javier S. Pedro, GPL-2.0-or-later), the release's binary checked by SHA-256 and
#                                        not built here (that needs Open Watcom); !Win31 installs it into the machine's
#                                        copy of the user's Windows when asked
#   /usr/systems/dos/doc/                the licences, the SOURCE note, this recipe and OSSys's changes; doc/vbados,
#                                        VBADOS's licence, its SOURCE note and the source archive of the same release
#   /usr/lib/personalities/dos.json      the manifest (personality.json beside this file), in out/ for everyone, as
#                                        every manifest is: the Personalities module shows it only to the group's members
#
# Where the program lives is the manifest's `program` (decision 5 of the plan): everything here follows from it.
#
# Licences: DOSBox Staging is GPL-2.0-or-later (LICENSE), with the libraries it carries in src/libs under their own
# (licenses/); OSSys's changes (patches/, src/) are under the same licence. Linked in: FluidSynth
# (LGPL-2.1-or-later) and libmt32emu (LGPL-2.1-or-later) from ossys-lgpl; SpeexDSP, Opus and opusfile (BSD-3-Clause),
# iir1 (MIT), SDL 2 and SDL2_image (Zlib), libpng, zlib, and the C and C++ run-times, from the base; Asio 1.28.0
# (header only, BSL-1.0).
#
# The build is Staging's CMake and ninja (the build machine's), as a cross build: a toolchain file names ossys-cc and
# ossys-c++, with threads and C++ exceptions (Staging throws, and so do iir1 and FluidSynth), and without Asyncify
# (OSSYS_CC_NOASYNCIFY: the program forks only to restart itself, which then fails, saying so). Left out: OpenGL
# (texture output in software through SDL), ALSA, ManyMouse, the debugger and the tests. The cores: the interpreting
# ones (normal, simple, full, prefetch) and the dynamic recompiler, dynrec, with a back end of OSSys's own that writes
# WebAssembly (src/risc_wasm.h, the code generator, and src/risc_wasm_run.h, which makes modules of the blocks that
# run often and loads them by <ossys/code.h>: hence OSSYS_CC_JIT, a table that can grow; ADR 0156 of the base's
# documents). What the patches change, each with its reason, is in patches/*.patch; the front end,
# src/ossys_front.cpp, says what it does at its top.
#
# DOSBOX_JOBS sets ninja's jobs (6); DOSBOX_KEEP_SOURCE=1 builds the source already unpacked in .cache/dos/src as it is,
# without unpacking and patching it again (for work on the patches).
source "${OSSYS_ROOT:?the base checkout: pnpm ports sets it}/toolchains/ports/lib.sh"
here="$(port dosbox-staging)"
"$(port sdl2-libs)/build.sh"
OSSYS_PORT_THREADS=1 "$(port libcxx)/build.sh"
"$(port fluidsynth)/build.sh"
"$(port mt32emu)/build.sh"
for lib in iir1 speexdsp opusfile; do "$(port "$lib")/build.sh"; done

export OSSYS_CC_THREADS=1 OSSYS_CXX_EXCEPTIONS=1 OSSYS_CC_NOASYNCIFY=1 OSSYS_CC_JIT=1
dev="$ports/dev-threads" version=0.83.0
program="$(python3 -I -c 'import json, sys; print(json.load(open(sys.argv[1]))["program"])' "$here/personality.json")"
prefix="$(dirname "$(dirname "$program")")"
stage="$ports/systems/dos"
work="$repo/.cache/dos"
jobs="${DOSBOX_JOBS:-6}"
up_to_date dosbox-staging "$repo/.cache/sysroot-threads/.built-from" "$here"/patches/*.patch "$here"/src/* "$here/personality.json" \
  "$here/dosbox-ossys.conf" "$here/!Boot/!Boot" "$here/!Boot/!Sprites"/* "$here/../../apps/Utilities/!DOS/!Boot" "$here/../../apps/Utilities/!DOS/!Run" "$here/../../apps/Utilities/!DOS/!Sprites"/* \
  "$here/../../apps/Utilities/!Win31"/!{Boot,Run,RunImage.py} "$here/../../apps/Utilities/!Win31/!Sprites"/* \
  "$dev"/lib/lib{SDL2,SDL2_image,png16,z,fluidsynth,mt32emu,iir_static,speexdsp,opusfile,opus,ogg}.a \
  && [ -f "$stage/bin/dosbox" ] && [ -f "$stage/win31/VBMOUSE.DRV" ] && [ -f "$out/usr/lib/personalities/dos.json" ] && exit 0
command -v cmake >/dev/null && command -v ninja >/dev/null || { echo "port: dosbox-staging: needs cmake and ninja (scripts/setup-dev.sh installs them)" >&2; exit 1; }

# --- The sources: the release (GitHub's archive of the tag), OSSys's patches, and the front end. ---
url="https://github.com/dosbox-staging/dosbox-staging/archive/refs/tags/v$version.tar.gz" sha=9b36be5a666784adaeffa560bd0950691f851a76bdb97e7ae3c989561e91caf3
tarball="$ports/dosbox-staging-$version.tar.gz"
[ -f "$tarball" ] || curl -fsSL -o "$tarball" "$url"
echo "$sha  $tarball" | sha256sum -c - >/dev/null
src="$work/src"
if [ -z "${DOSBOX_KEEP_SOURCE:-}" ] || [ ! -f "$src/CMakeLists.txt" ]; then
  rm -rf "$src" && mkdir -p "$src"
  tar -xzf "$tarball" -C "$src" --strip-components=1
  for p in "$here"/patches/*.patch; do patch -s -p1 -d "$src" < "$p"; done
fi
install -m 644 "$here/src/ossys_front.cpp" "$here/src/ossys_front.h" "$src/src/misc/"
# The dynamic recompiler's WebAssembly back end (patches/0009), and the list of the functions the decoder has
# generated code call, each named so that the compiler gives its type: every function whose address the decoder's
# sources take as a void pointer.
install -m 644 "$here/src/risc_wasm.h" "$here/src/risc_wasm_run.h" "$src/src/cpu/core_dynrec/"
python3 -I -c '
import re, sys
names = set()
for f in sys.argv[2:]:
    text = re.sub(r"/\*.*?\*/", "", open(f).read(), flags=re.S)
    names.update(re.findall(r"\(\s*void\s*\*\s*\)\s*\(?\s*&?\s*([A-Za-z_]\w*)\s*[,)]", text))
names -= {"val", "mem", "func", "op1", "op2", "data", "dest", "ptr"}
open(sys.argv[1], "w").write("".join(f"WASM_HELPER({n})\n" for n in sorted(names)))' \
  "$src/src/cpu/core_dynrec/wasm_helpers.inc" "$src"/src/cpu/core_dynrec/{decoder.h,decoder_basic.h,decoder_opcodes.h,operators.h,dyn_fpu.h,dyn_mmx.h}
# Asio, header only (BSL-1.0), the version Widelands' recipe fetches too: Staging's IPX and serial-over-TCP use it.
asio="$ports/asio-1.28.0"
if [ ! -f "$asio/include/asio.hpp" ]; then
  afile="$ports/asio-1.28.0.tar.bz2"
  [ -f "$afile" ] || curl -fsSL -o "$afile" "https://downloads.sourceforge.net/project/asio/asio/1.28.0%20%28Stable%29/asio-1.28.0.tar.bz2"
  echo "5ff6111ec8cbe73a168d997c547f562713aa7bd004c5c02326f0e9d579a5f2ce  $afile" | sha256sum -c - >/dev/null
  rm -rf "$asio" && mkdir -p "$asio"
  python3 -I -c "
import sys, tarfile
t = tarfile.open(sys.argv[1])
ms = [m for m in t.getmembers() if '/' in m.name]
for m in ms: m.name = m.name.split('/', 1)[1]
t.extractall(sys.argv[2], members=ms, filter='data')" "$afile" "$asio"
fi

# --- The program, by CMake and ninja. ---
build="$work/build"
mkdir -p "$build/cmake/SDL2" "$build/cmake/SDL2_image" "$build/compat/linux"
# Asio reads <linux/version.h> to choose epoll and eventfd, which OSSys's C library has not got (as Widelands'
# recipe does): a stand-in naming a kernel, and both turned off, so that Asio uses select.
printf '#define LINUX_VERSION_CODE 0x60000\n#define KERNEL_VERSION(a, b, c) (((a) << 16) + ((b) << 8) + (c))\n' > "$build/compat/linux/version.h"
# loguru takes PATH_MAX from <linux/limits.h>, which is the C library's <limits.h> here.
printf '#include <limits.h>\n' > "$build/compat/linux/limits.h"
# Where the program is installed, for the front end and for finding its resources without /proc (patches/0002).
printf '#define OSSYS_DOS_PREFIX "%s"\n' "$prefix" > "$build/compat/ossys_prefix.h"
cat > "$build/ossys.cmake" <<EOF
# Written by components/ossys-dos/ports/dosbox-staging/build.sh: OSSys as CMake's target.
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR wasm32)
set(CMAKE_C_COMPILER "$CC")
set(CMAKE_CXX_COMPILER "$repo/toolchains/musl/ossys-c++")
set(CMAKE_AR "$AR")
set(CMAKE_RANLIB "$RANLIB")
set(CMAKE_FIND_ROOT_PATH "$dev" "$build/cmake")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_PACKAGE ONLY)
EOF
# SDL 2 and SDL2_image as CMake packages: the SDL port's own configuration names a shared library, and SDL2_image's
# recipe installs none.
cat > "$build/cmake/SDL2/SDL2Config.cmake" <<EOF
if(NOT TARGET SDL2::SDL2)
  add_library(SDL2::SDL2 INTERFACE IMPORTED)
  set_target_properties(SDL2::SDL2 PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "$dev/include;$dev/include/SDL2"
    INTERFACE_LINK_LIBRARIES "$dev/lib/libSDL2.a;m")
endif()
set(SDL2_FOUND TRUE)
EOF
cat > "$build/cmake/SDL2_image/SDL2_imageConfig.cmake" <<EOF
if(NOT TARGET SDL2_image::SDL2_image)
  add_library(SDL2_image::SDL2_image INTERFACE IMPORTED)
  set_target_properties(SDL2_image::SDL2_image PROPERTIES INTERFACE_INCLUDE_DIRECTORIES "$dev/include/SDL2"
    INTERFACE_LINK_LIBRARIES "$dev/lib/libSDL2_image.a")
endif()
set(SDL2_image_FOUND TRUE)
EOF
# Every C++ file: Staging's headers count on standard headers that others bring in under libstdc++, which libc++
# does not do.
force=()
for h in cstdlib cstring cstdio string vector array algorithm memory cmath iterator functional optional map set utility limits exception sstream; do force+=(-include "$h"); done
# SIMDe (the vendored SSE in C, for the Voodoo card) would take clang's _Float16 for WebAssembly, which clang
# refuses for this target, as it does for Emscripten: its portable half-precision type instead.
simde="-DSIMDE_FLOAT16_API=SIMDE_FLOAT16_API_PORTABLE"
if [ ! -f "$build/build.ninja" ] || [ "$here/build.sh" -nt "$build/build.ninja" ]; then
  rm -f "$build/CMakeCache.txt"
  quietly "$build/configure.log" env PKG_CONFIG_LIBDIR="$dev/lib/pkgconfig" PKG_CONFIG_PATH= \
    cmake -S "$src" -B "$build" -G Ninja -DIS_PRESET_USED=ON \
    -DCMAKE_TOOLCHAIN_FILE="$build/ossys.cmake" -DCMAKE_BUILD_TYPE=Release -DCMAKE_SKIP_RPATH=ON -DCMAKE_INSTALL_PREFIX="$prefix" \
    -DPKG_CONFIG_EXECUTABLE="$(command -v pkg-config)" \
    -DSDL2_DIR="$build/cmake/SDL2" -DSDL2_image_DIR="$build/cmake/SDL2_image" -DMT32Emu_DIR="$dev/lib/cmake/MT32Emu" \
    -Diir_DIR="$dev/lib/cmake/iir" -DFluidSynth_DIR="$dev/lib/cmake/fluidsynth" \
    -DCMAKE_C_FLAGS="-pthread -w $simde -isystem $build/compat" \
    -DCMAKE_CXX_FLAGS="-pthread -fexceptions -w $simde ${force[*]} -isystem $asio/include -isystem $build/compat -isystem $repo/packages/c/include -DASIO_STANDALONE -DASIO_DISABLE_EPOLL -DASIO_DISABLE_EVENTFD -include $build/compat/ossys_prefix.h" \
    -DCMAKE_C_FLAGS_RELEASE="-O2 -DNDEBUG" -DCMAKE_CXX_FLAGS_RELEASE="-O2 -DNDEBUG" \
    -DCMAKE_EXE_LINKER_FLAGS="-pthread -fexceptions -Wl,--strip-all" \
    -DCMAKE_CXX_STANDARD_LIBRARIES="-L$dev/lib -lpng16 -lz -lm" \
    -DOPT_OPENGL=OFF -DOPT_MT32EMU=ON -DOPT_TESTS=OFF -DOPT_MANYMOUSE=OFF -DOPT_DEBUGGER=OFF -DOPT_ALSA=OFF -DUSE_SYSTEM_LIBS=ON
fi
grep -q 'midi/mt32.cpp' "$build/build.ninja" && grep -q 'decoders/opus.cpp' "$build/build.ninja" \
  || { echo "port: dosbox-staging: CMake left out MT-32 or Opus (see $build/configure.log)" >&2; exit 1; }
# (Linked afresh each time: ninja does not know the libraries given by -l.)
rm -f "$build/dosbox"
quietly "$build/build.log" nice ninja -C "$build" -j"$jobs" dosbox

# --- Stage it as the image has it. ---
rm -rf "$stage" && mkdir -p "$stage/bin" "$stage/doc/ossys" "$stage/doc/libraries"
install -m 755 "$build/dosbox" "$stage/bin/dosbox"
# Marked as the confined personality dos's program: a custom section "ossys.confine" holding its name (section id 0,
# size 17: the name's length, the name, then "dos").
printf '\000\021\015ossys.confinedos' >> "$stage/bin/dosbox"
cp -r "$build/resources" "$stage/resources"
rm -rf "$stage/resources/shaders" "$stage/resources/shader-presets" "$stage/resources/webserver"
install -m 644 "$here/dosbox-ossys.conf" "$stage/dosbox-ossys.conf"
cp -R "$here/!Boot" "$stage/!Boot"
# The application (the component's apps/Utilities/!DOS), the group's as the tree it opens.
rm -rf "$ports/systems/dos-apps" && mkdir -p "$ports/systems/dos-apps/Utilities"
cp -R "$here/../../apps/Utilities/!DOS" "$here/../../apps/Utilities/!Win31" "$ports/systems/dos-apps/Utilities/"
rm -rf "$ports/systems/dos-apps/Utilities/!Win31/__pycache__"
install -D -m 644 "$here/personality.json" "$out/usr/lib/personalities/dos.json"

# The licences, the note, this recipe and OSSys's changes.
install -m 644 "$src/LICENSE" "$stage/doc/COPYING"
cp -r "$src/licenses" "$stage/doc/licenses"
install -m 644 -t "$stage/doc" "$src/README.md"
install -m 644 "$here/build.sh" "$stage/doc/ossys/build.sh"
install -m 644 -t "$stage/doc/ossys" "$here"/patches/*.patch "$here"/src/* "$here/dosbox-ossys.conf"
lib="$stage/doc/libraries"
tar -xzOf "$ports/opus-1.6.1.tar.gz" opus-1.6.1/COPYING > "$lib/opus.COPYING"
tar -xzOf "$ports/opusfile-0.12.tar.gz" opusfile-0.12/COPYING > "$lib/opusfile.COPYING"
tar -xzOf "$ports/speexdsp-1.2.1.tar.gz" speexdsp-1.2.1/COPYING > "$lib/speexdsp.COPYING"
tar -xzOf "$ports/1.11.1.tar.gz" iir1-1.11.1/COPYING > "$lib/iir1.COPYING"
tar -xzOf "$ports/munt-2.8.4.tar.gz" munt-munt_2_8_4/mt32emu/COPYING.LESSER.txt > "$lib/mt32emu.COPYING.LESSER"
tar -xzOf "$ports/fluidsynth-2.6.3.tar.gz" fluidsynth-2.6.3/LICENSE > "$lib/fluidsynth.LICENSE"
python3 -I -c 'import bz2, sys, tarfile; sys.stdout.buffer.write(tarfile.open(fileobj=bz2.open(sys.argv[1])).extractfile("asio-1.28.0/LICENSE_1_0.txt").read())' "$ports/asio-1.28.0.tar.bz2" > "$lib/asio.LICENSE_1_0.txt"
musl="$(cut -d' ' -f1 "$repo/.cache/sysroot-threads/.built-from")"
tar -xzOf "$repo/.cache/toolchains/musl-$musl.tar.gz" "musl-$musl/COPYRIGHT" > "$lib/musl.COPYRIGHT"
cat > "$stage/doc/SOURCE" <<EOT
DOSBox Staging $version, as built for OSSys: the program $program, its resources ($prefix/resources) and
OSSys's settings for it ($prefix/dosbox-ossys.conf), the MS-DOS personality's (/usr/lib/personalities/dos.json).

DOSBox Staging is free software under the GNU General Public License, version 2 or (at your option) any later
version (COPYING, here); the libraries it carries in src/libs are under the licences in licenses/. OSSys's changes
to it are under the same licence as DOSBox Staging.

  DOSBox Staging's release (GitHub's archive of the tag v$version):
                      $url
                      SHA-256 $sha

OSSys's changes are in ossys/: the patches (patch -p1 in the release's directory), each saying what it changes and
why, OSSys's front end (ossys_front.cpp and ossys_front.h, put into src/misc), which turns the words OSSys
starts a DOS program with into Staging's command line, and the dynamic recompiler's WebAssembly back end
(risc_wasm.h and risc_wasm_run.h, put into src/cpu/core_dynrec); ossys/build.sh (OSSys's
components/ossys-dos/ports/dosbox-staging/build.sh, copied here) builds it and gives the configuration, and
ossys/dosbox-ossys.conf is OSSys's settings.

Compiled for WebAssembly by OSSys's ossys-c++ (clang and wasm-ld of wasi-sdk, with threads and C++ exceptions,
then a Binaryen pass that checks for signals in its loops), and statically linked with, each built by its recipe in
OSSys's toolchains/ports or a component's ports:
  FluidSynth 2.6.3 (GNU LGPL 2.1 or later: libraries/fluidsynth.LICENSE), for General MIDI, with the soundfont
    TimGM6mb (GNU GPL version 2: /usr/share/doc/timgm6mb);
  libmt32emu 2.8.6 of Munt 2.8.4 (GNU LGPL 2.1 or later: libraries/mt32emu.COPYING.LESSER), for the Roland MT-32,
    whose ROMs are not included;
  SpeexDSP 1.2.1, Opus 1.6.1 and opusfile 0.12 (BSD-3-Clause: libraries/), libogg 1.3.6 (BSD-3-Clause:
    /usr/share/doc/libogg), iir1 1.11.1 (MIT: libraries/iir1.COPYING);
  SDL 2.32.10 with OSSys's video driver and SDL2_image 2.8.12 (zlib licence), libpng 1.6.59 (libpng licence),
    zlib 1.4 (zlib licence);
  Asio 1.28.0, header only (the Boost Software Licence 1.0: libraries/asio.LICENSE_1_0.txt);
  libc++, libc++abi and libunwind of LLVM (Apache-2.0 WITH LLVM-exception);
  musl $musl, the C library, with OSSys's port to wasm32, threaded (MIT: libraries/musl.COPYRIGHT);
  compiler-rt's builtins, from LLVM (Apache-2.0 WITH LLVM-exception).
EOT

# --- VBMOUSE.DRV, VBADOS's Windows 3.x mouse driver: the released binary (not built: that needs Open Watcom), with
# the source archive of the same release beside its licence. VBMOUSE.DRV uses Staging's absolute INT 33h extension.
vbados=0.67
vzip="$ports/vbados_0_67.zip" vsrc="$ports/vbados-$vbados.tar.gz"
[ -f "$vzip" ] || curl -fsSL -o "$vzip" "https://depot.javispedro.com/vbox/vbados/releases/vbados_0_67.zip"
echo "824d74731d719ff4c8ca7914f6f93e554812fca3a9ef8c44317c1da728184d27  $vzip" | sha256sum -c - >/dev/null
[ -f "$vsrc" ] || curl -fsSL -o "$vsrc" "https://git.javispedro.com/cgit/vbados.git/snapshot/vbados-0.67.tar.gz"
echo "ad93163858a943b2f75e4ecde2839a06c7341fe90f11503508f860d74c2e0cf7  $vsrc" | sha256sum -c - >/dev/null
mkdir -p "$stage/win31" "$stage/doc/vbados"
python3 -I -c '
import sys, zipfile
z = zipfile.ZipFile(sys.argv[1])
for name in ("VBMOUSE.DRV", "OEMSETUP.INF"):
    open(sys.argv[2] + "/" + name, "wb").write(z.read(name))' "$vzip" "$stage/win31"
echo "6d55493289a71fc99e99f8f8cce9232b74bdeac9ac85abc4724a2381900f7c72  $stage/win31/VBMOUSE.DRV" | sha256sum -c - >/dev/null
tar -xzOf "$vsrc" "vbados-$vbados/COPYING" > "$stage/doc/vbados/COPYING"
install -m 644 "$vsrc" "$stage/doc/vbados/"
cat > "$stage/doc/vbados/SOURCE" <<EOT
VBMOUSE.DRV and OEMSETUP.INF ($prefix/win31) are VBADOS $vbados's Windows 3.x mouse driver and its setup file:
  VBMouse - win16 mouse driver. Copyright (C) 2022 Javier S. Pedro.
It is free software under the GNU General Public License, version 2 or (at your option) any later version (COPYING,
here). OSSys ships the project's released binary unchanged and does not build it (it is built with Open Watcom):

  The release's binaries:  https://depot.javispedro.com/vbox/vbados/releases/vbados_0_67.zip
                           SHA-256 824d74731d719ff4c8ca7914f6f93e554812fca3a9ef8c44317c1da728184d27
                           (VBMOUSE.DRV in it: SHA-256 6d55493289a71fc99e99f8f8cce9232b74bdeac9ac85abc4724a2381900f7c72)
  Its source (the tag v$vbados): vbados-$vbados.tar.gz, here, from
                           https://git.javispedro.com/cgit/vbados.git/snapshot/vbados-$vbados.tar.gz
                           SHA-256 ad93163858a943b2f75e4ecde2839a06c7341fe90f11503508f860d74c2e0cf7
                           (its vboxdev.h, which the Windows driver does not use, is Oracle's, under the MIT licence
                           written at its top; its nls/ tables are under the Unicode licence in nls/license.txt)

OSSys's !Win31 (/apps/Utilities/!Win31, the component ossys-dos's) copies VBMOUSE.DRV into the user's own Windows when
the user asks, and sets SYSTEM.INI as OEMSETUP.INF's entry says; components/ossys-dos/ports/dosbox-staging/build.sh
fetches and checks both archives.
EOT
mark_built dosbox-staging
echo "port: dosbox-staging $version -> $program (staged in $stage): $(( $(stat -c %s "$stage/bin/dosbox") / 1024 )) KiB, resources $(du -sk "$stage/resources" | cut -f1) KiB"
