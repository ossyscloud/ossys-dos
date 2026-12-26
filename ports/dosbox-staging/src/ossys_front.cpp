// SPDX-License-Identifier: GPL-2.0-or-later
//
// OSSys's front end for DOSBox Staging: turns the words OSSys starts a DOS program with into Staging's command line.
// The personality's manifest (personality.json) starts a recognised file as
//
//   dosbox --ossys-open <file> [arguments]
//
// and the !DOS application, or someone at a shell, as `dosbox --ossys-open` or plain `dosbox`. What it does:
//
//   - the configuration is OSSys's (dosbox-ossys.conf beside the program's directory), then the machine folder's
//     dosbox.conf if there is one, then the program's folder's own dosbox.conf (Staging's local configuration); no
//     primary configuration is made or read in ~/.config;
//   - an MS-DOS program (.exe, .com) or batch file (.bat) runs with its folder as C: (Staging's own handling of a
//     program on its command line, which leaves when it ends), with its arguments;
//   - a 16-bit Windows program (NE) or a 32-bit Windows one (PE) is refused, saying so, with status 126 (MZ, LE and
//     LX programs run: DOS extenders such as DOS/4GW put LE programs behind an MZ stub);
//   - with no file, the DOS prompt, in the machine folder when there is one (Staging mounts its drives/c as C:);
//   - Staging's information lines are not written to standard error (only errors are), so that a program the Filer
//     starts opens no console unless something goes wrong.
//
// Any other command line is Staging's own, unchanged.
#include "misc/ossys_front.h"

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

namespace {

// Where the program and its files are (the personality's manifest names the program: OSSYS_DOS_PREFIX is the
// directory above its bin/, given by the recipe).
#ifndef OSSYS_DOS_PREFIX
#define OSSYS_DOS_PREFIX "/usr/systems/dos"
#endif
// The machine folder, in the home directory (decision 6 of the plan): its dosbox.conf, and drives/c as C:.
constexpr const char* MachineFolder = "DOS";

bool quiet = false;

// What kind of MZ executable a file is: "" for one DOS runs (or not MZ at all), else the kind of new header.
std::string new_header(const std::filesystem::path& file)
{
	std::ifstream in(file, std::ios::binary);
	unsigned char mz[64] = {};
	if (!in.read(reinterpret_cast<char*>(mz), sizeof mz)) {
		return "";
	}
	if (!((mz[0] == 'M' && mz[1] == 'Z') || (mz[0] == 'Z' && mz[1] == 'M'))) {
		return "";
	}
	// A new header is there only where the relocation table starts at 0x40 or later (the usual test; plain DOS
	// programs may have anything at 0x3c otherwise).
	const unsigned relocations = mz[0x18] | (mz[0x19] << 8);
	if (relocations < 0x40) {
		return "";
	}
	const unsigned long at = mz[0x3c] | (mz[0x3d] << 8) | (mz[0x3e] << 16) |
	                         (static_cast<unsigned long>(mz[0x3f]) << 24);
	unsigned char sig[4] = {};
	in.seekg(static_cast<std::streamoff>(at));
	if (!in.read(reinterpret_cast<char*>(sig), sizeof sig)) {
		return "";
	}
	if (sig[0] == 'P' && sig[1] == 'E' && sig[2] == 0 && sig[3] == 0) {
		return "PE";
	}
	if (sig[0] == 'N' && sig[1] == 'E') {
		return "NE";
	}
	return "";
}

std::filesystem::path home()
{
	const char* h = std::getenv("HOME");
	return h && *h ? std::filesystem::path(h) : std::filesystem::path("/home");
}

} // namespace

bool OSSYS_Quiet()
{
	return quiet;
}

std::vector<std::string> OSSYS_FrontEnd(int argc, char* argv[])
{
	std::vector<std::string> args(argv, argv + argc);
	const bool open = argc >= 2 && std::strcmp(argv[1], "--ossys-open") == 0;
	if (!open && argc != 1) {
		return args;
	}
	quiet = true;
	// The video driver fits the picture to the window, scaled, as the window is resized.
	setenv("SDL_OSSYS_FIT", "1", 0);

	std::vector<std::string> out = {args[0], "--noprimaryconf"};
	out.emplace_back("--conf");
	out.emplace_back(OSSYS_DOS_PREFIX "/dosbox-ossys.conf");
	std::error_code ec;
	const auto machine = home() / MachineFolder;
	if (std::filesystem::is_regular_file(machine / "dosbox.conf", ec)) {
		out.emplace_back("--conf");
		out.emplace_back((machine / "dosbox.conf").string());
	}

	if (argc <= 2) {
		// The prompt: in the machine folder, whose drives/ Staging mounts, if there is one.
		if (std::filesystem::is_directory(machine, ec)) {
			out.emplace_back("--working-dir");
			out.emplace_back(machine.string());
		}
		return out;
	}

	const auto file = std::filesystem::absolute(argv[2], ec);
	const auto kind = new_header(file);
	if (kind == "PE") {
		std::fprintf(stderr, "%s: a 32-bit Windows program: MS-DOS programs only run here\n", argv[2]);
		std::exit(126);
	}
	if (kind == "NE") {
		std::fprintf(stderr, "%s: a 16-bit Windows program: it needs Windows 3.1, which is not set up here\n", argv[2]);
		std::exit(126);
	}
	if (!std::filesystem::is_regular_file(file, ec)) {
		std::fprintf(stderr, "%s: %s\n", argv[2], std::strerror(ENOENT));
		std::exit(127);
	}
	// Its folder is the working directory, so that a dosbox.conf beside it is read; Staging mounts the folder as C:,
	// runs the program with what follows it as its arguments, and leaves when it ends.
	out.emplace_back("--working-dir");
	out.emplace_back(file.parent_path().string());
	out.emplace_back(file.string());
	for (int i = 3; i < argc; ++i) {
		out.emplace_back(argv[i]);
	}
	return out;
}
