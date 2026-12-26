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

#endif
