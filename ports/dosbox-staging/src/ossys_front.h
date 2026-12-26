// SPDX-License-Identifier: GPL-2.0-or-later
//
// OSSys's front end for DOSBox Staging (ossys_front.cpp): the words OSSys starts a DOS program with, turned into
// Staging's command line.
#ifndef DOSBOX_OSSYS_FRONT_H
#define DOSBOX_OSSYS_FRONT_H

#include <string>
#include <vector>

// The command line to run: Staging's own, or for `--ossys-open [file [arguments]]` (or no arguments at all) the one
// that opens the file, or the prompt, as OSSys does. May end the program, saying why (a Windows program).
std::vector<std::string> OSSYS_FrontEnd(int argc, char* argv[]);

// Whether Staging's information lines are kept from standard error (only its errors written).
bool OSSYS_Quiet();

// Where writes to C: go when DOS may not write to the program's folder (its AUTOEXEC.BAT mounts it on C: as an overlay,
// patches/0004), or "".
std::string OSSYS_Overlay();

union SDL_Event;

// An event the front end takes before Staging sees it (the DOS menu: its choices, and the clicks and the key that open
// it): true if it was taken. Called from Staging's event loop, and from the loop that waits while it is paused.
bool OSSYS_HandleEvent(const SDL_Event& event);

// Whether emulation and sound pause while the window is out of sight (iconised, another workspace, a hidden tab).
bool OSSYS_PauseWhenHidden();

// Staging's side (sdl_gui.cpp, patches/0003): emulation and sound paused until the window is seen again
// (`until_shown`), or until OSSYS_Resume; and the end of a pause.
void GFX_OssysPause(bool until_shown);
void GFX_OssysResume();

#endif
