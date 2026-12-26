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
//     program on its command line, which leaves when it ends), with its arguments; a folder DOS may not write to
//     (a game in a read-only place) has its writes kept in ~/DOS/Saves/<folder's name>, an overlay on C:;
//   - a DOSBox configuration (a file named dosbox.conf or ending so, or an application directory holding one: the
//     Filer runs its dosbox.conf) runs from its folder, whose drives/ Staging mounts;
//   - a CD image (.iso, .cue) is D: and a floppy image (.ima, or an .img of 2.88 MB at most) A:, beside the machine
//     folder's C:; a larger .img is a hard disc's, C:; a folder is C: (with its writes kept so where DOS may not
//     write);
//   - a 16-bit Windows program (NE) or a 32-bit Windows one (PE) is refused, saying so, with status 126 (MZ, LE and
//     LX programs run: DOS extenders such as DOS/4GW put LE programs behind an MZ stub);
//   - with no file, the DOS prompt, in the machine folder when there is one (Staging mounts its drives/c as C:);
//   - Staging's information lines are not written to standard error (only errors are), so that a program the Filer
//     starts opens no console unless something goes wrong;
//   - the window takes the desktop's keys while it has the keyboard (TakeDesktopKeys: F12, Ctrl-F2 and Ctrl-Alt-Left
//     and -Right go to DOS; the window switcher and Shift-Ctrl-F12 stay the desktop's), and emulation pauses while
//     the window is out of sight (PauseWhenHidden).
//
// Any other command line is Staging's own, unchanged.
//
// The DOS menu, the desktop's own menu drawn by OSSys and not inside the guest, opens on a menu click with Ctrl held
// (a plain menu click is the DOS program's right button) and on the keyboard's Menu key: Pause, Capture the mouse,
// Send keys (the keys a browser or the computer keeps from a page), Speed, Paste as typing, Mute, Screenshot, Quit.
// A disc image or folder dropped on the window is mounted in that machine: a CD image as the first free drive from D:,
// a floppy image as A: (or B:), a hard disc's as the first free from C:, a folder as the first free from D:.
#include "misc/ossys_front.h"

#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <fcntl.h>
#include <unistd.h>

#include <SDL.h>
#include <SDL_ossys.h>

#include "audio/mixer.h"
#include "config/setup.h"
#include "dos/dos.h"
#include "dos/programs/mount.h"
#include "gui/clipboard.h"
#include "gui/common.h"
#include "gui/mapper.h"
#include "hardware/input/keyboard.h"
#include "hardware/input/mouse.h"
#include "hardware/pic.h"
#include "ints/bios.h"

// Staging's mapper, by a handler's name (patches/0003); whether emulation is paused (gui/private/common.h).
bool MAPPER_OssysRun(const char* name);
bool GFX_IsPaused();

namespace {

// Decision 2 of the plan (ADR 0125), in one place: whether a DOS window takes the desktop's keys while it has the
// keyboard. False leaves every key the desktop keeps with the desktop, as for any other program.
constexpr bool TakeDesktopKeys = true;
// Whether emulation and sound pause while the window cannot be seen.
constexpr bool PauseWhenHidden = true;

// Where the program and its files are (the personality's manifest names the program: OSSYS_DOS_PREFIX is the
// directory above its bin/, given by the recipe).
#ifndef OSSYS_DOS_PREFIX
#define OSSYS_DOS_PREFIX "/usr/systems/dos"
#endif
// The machine folder, in the home directory (decision 6 of the plan): its dosbox.conf, and drives/c as C:.
constexpr const char* MachineFolder = "DOS";

bool quiet = false;

// The largest floppy disc image (2.88 MB): an .img up to this is a floppy's, larger a hard disc's.
constexpr std::uintmax_t LargestFloppy = 2949120;

// Where writes to a C: that DOS may not change go (OSSYS_Overlay, for Staging's AUTOEXEC.BAT), or "".
std::string overlay = {};

std::string lower(std::string text)
{
	for (auto& c : text) {
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}
	return text;
}

std::string in_quotes(const std::filesystem::path& path)
{
	return "\"" + path.string() + "\"";
}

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

// A folder DOS may not write to (a read-only place, or one outside what the personality may change) keeps its writes
// in the machine folder's Saves/<its name>, made here: "" where DOS may write, or no such folder can be made.
std::string saves_for(const std::filesystem::path& folder)
{
	// (Tried by making a file there and taking it away again: access() says a confined program's read-only places may
	// be written to.)
	const auto probe = folder / (".ossys-dos-" + std::to_string(getpid()));
	if (const int fd = open(probe.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600); fd >= 0) {
		close(fd);
		unlink(probe.c_str());
		return "";
	}
	std::error_code ec;
	auto name = folder.filename().string();
	if (name.empty()) {
		name = "root";
	}
	const auto saves = home() / MachineFolder / "Saves" / name;
	std::filesystem::create_directories(saves, ec);
	return std::filesystem::is_directory(saves, ec) ? saves.string() : "";
}

} // namespace

bool OSSYS_Quiet()
{
	return quiet;
}

std::string OSSYS_Overlay()
{
	return overlay;
}

std::vector<std::string> OSSYS_FrontEnd(int argc, char* argv[])
{
	std::vector<std::string> args(argv, argv + argc);
	const bool open = argc >= 2 && std::strcmp(argv[1], "--ossys-open") == 0;
	if (!open && argc != 1) {
		return args;
	}
	quiet = true;
	// The video driver fits the picture to the window, scaled, as the window is resized; and the window takes the
	// desktop's keys (SDL_ossyshop_wimp.c).
	setenv("SDL_OSSYS_FIT", "1", 0);
	if (TakeDesktopKeys) {
		setenv("SDL_OSSYS_CAPTURE_KEYS", "1", 0);
	}

	std::vector<std::string> out = {args[0], "--noprimaryconf"};
	out.emplace_back("--conf");
	out.emplace_back(OSSYS_DOS_PREFIX "/dosbox-ossys.conf");
	std::error_code ec;
	const auto machine = home() / MachineFolder;
	if (std::filesystem::is_regular_file(machine / "dosbox.conf", ec)) {
		out.emplace_back("--conf");
		out.emplace_back((machine / "dosbox.conf").string());
	}
	// Screenshots and recordings into the machine folder's Captures (the DOS menu's Screenshot), where !DOS made one.
	if (std::filesystem::is_directory(machine / "Captures", ec)) {
		out.emplace_back("--set");
		out.emplace_back("capture_dir=" + (machine / "Captures").string());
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
	const auto commands = [&out](std::initializer_list<std::string> lines) {
		for (const auto& line : lines) {
			out.emplace_back("-c");
			out.emplace_back(line);
		}
	};
	// The prompt in the machine folder (C: its drives/c), for an image beside it.
	const auto in_machine = [&]() {
		if (std::filesystem::is_directory(machine, ec)) {
			out.emplace_back("--working-dir");
			out.emplace_back(machine.string());
		}
	};

	// A configuration: a file named so, or a folder holding dosbox.conf (an application !Name's run file).
	auto conf = file;
	if (std::filesystem::is_directory(file, ec) && std::filesystem::is_regular_file(file / "dosbox.conf", ec)) {
		conf = file / "dosbox.conf";
	}
	const auto name = lower(conf.filename().string());
	if (name.size() >= 11 && name.ends_with("dosbox.conf") && std::filesystem::is_regular_file(conf, ec)) {
		// (One named dosbox.conf, in the working directory, is Staging's own local configuration.)
		out.emplace_back("--working-dir");
		out.emplace_back(conf.parent_path().string());
		if (conf.filename() != "dosbox.conf") {
			out.emplace_back("--conf");
			out.emplace_back(conf.string());
		}
		return out;
	}
	if (std::filesystem::is_directory(file, ec)) {
		// A folder: C:, its writes kept apart where DOS may not write there.
		out.emplace_back("--working-dir");
		out.emplace_back(file.string());
		out.emplace_back(file.string());
		if (const auto saves = saves_for(file); !saves.empty()) {
			commands({"@mount c " + in_quotes(saves) + " -t overlay >NUL"});
		}
		return out;
	}
	const auto ext = lower(file.extension().string());
	if (ext == ".iso" || ext == ".cue") {
		in_machine();
		commands({"@mount d " + in_quotes(file) + " -t iso", "@d:"});
		return out;
	}
	if (ext == ".ima" || ext == ".img") {
		const auto size = std::filesystem::file_size(file, ec);
		if (ec) {
			std::fprintf(stderr, "%s: %s\n", argv[2], ec.message().c_str());
			std::exit(127);
		}
		if (ext == ".ima" || size <= LargestFloppy) {
			in_machine();
			commands({"@mount a " + in_quotes(file) + " -t floppy", "@a:"});
		} else {
			// (A hard disc's image is C:, so the machine folder's drives/c is not mounted: its own folder is the working one.)
			out.emplace_back("--working-dir");
			out.emplace_back(file.parent_path().string());
			commands({"@mount c " + in_quotes(file) + " -t hdd", "@c:"});
		}
		return out;
	}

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
	// runs the program with what follows it as its arguments, and leaves when it ends. Where DOS may not write there,
	// its writes go to the machine folder's Saves (an overlay Staging's AUTOEXEC.BAT mounts on C:, patches/0004).
	overlay = saves_for(file.parent_path());
	out.emplace_back("--working-dir");
	out.emplace_back(file.parent_path().string());
	out.emplace_back(file.string());
	for (int i = 3; i < argc; ++i) {
		out.emplace_back(argv[i]);
	}
	return out;
}

// ---- The DOS menu ---------------------------------------------------------------------------------------------------

namespace {

// Keys a browser or the computer keeps from a page, sent to DOS as pressed: the modifiers first, released last.
struct SentKeys {
	const char* name;
	std::vector<KBD_KEYS> keys;
};
const std::vector<SentKeys> sent_keys = {
        {"Ctrl-Alt-Del", {KBD_leftctrl, KBD_leftalt, KBD_delete}},
        {"Alt-Tab", {KBD_leftalt, KBD_tab}},
        {"Alt-Esc", {KBD_leftalt, KBD_esc}},
        {"Ctrl-Esc", {KBD_leftctrl, KBD_esc}},
        {"Alt-F4", {KBD_leftalt, KBD_f4}},
        {"Ctrl-W", {KBD_leftctrl, KBD_w}},
        {"Ctrl-T", {KBD_leftctrl, KBD_t}},
        {"Ctrl-N", {KBD_leftctrl, KBD_n}},
        {"Ctrl-Tab", {KBD_leftctrl, KBD_tab}},
        {"F11", {KBD_f11}},
        {"F12", {KBD_f12}},
        {"Print Screen", {KBD_printscreen}},
};

// The speeds offered, in cycles a millisecond (0: as fast as possible).
const std::vector<int> speeds = {3000, 6000, 12000, 25000, 50000, 0};

// What each entry of the menu last shown does.
enum class Act { None, Pause, Capture, Send, Speed, SpeedField, Paste, Mute, Screenshot, Quit };
struct Entry {
	Act act;
	int arg;
};
std::vector<Entry> shown = {};
bool menu_press_taken = false;
// Whether Ctrl is held, as the events so far say (SDL's own modifier state is the state after every event already
// queued, which may hold Ctrl's release that followed the click).
bool ctrl_held = false;

std::string with_commas(int n)
{
	auto digits = std::to_string(n);
	for (int at = static_cast<int>(digits.size()) - 3; at > 0; at -= 3) {
		digits.insert(static_cast<size_t>(at), ",");
	}
	return digits;
}

std::string cpu_setting(const char* name)
{
	auto* cpu = get_section("cpu");
	return cpu ? cpu->GetString(name) : std::string();
}

// Both speeds, real and protected mode, set as the CONFIG command sets them while running.
void set_speed(const std::string& value)
{
	auto* cpu = get_section("cpu");
	if (!cpu) {
		return;
	}
	for (const char* name : {"cpu_cycles", "cpu_cycles_protected"}) {
		auto* property = cpu->GetProperty(name);
		if (property && cpu->HandleInputLine(std::string(name) + "=" + value)) {
			cpu->ExecuteUpdate(*property);
		}
	}
}

// Paste as typing: the clipboard's text, a key at a time into the BIOS's keyboard buffer as it has room.
std::string pasting = {};
size_t pasted = 0;

uint16_t bios_key(const unsigned char c)
{
	// (The scan code a program reading the keys rather than the characters looks for: the US layout's.)
	static const char* const rows[] = {"1234567890-=", "qwertyuiop[]", "asdfghjkl;'`", "zxcvbnm,./"};
	static const uint8_t firsts[] = {0x02, 0x10, 0x1e, 0x2c};
	if (c == '\n') {
		return 0x1c0d;
	}
	if (c == '\t') {
		return 0x0f09;
	}
	if (c == ' ') {
		return 0x3920;
	}
	const auto lower = static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
	for (int r = 0; r < 4; ++r) {
		if (const char* at = lower ? std::strchr(rows[r], lower) : nullptr) {
			return static_cast<uint16_t>(((firsts[r] + (at - rows[r])) << 8) | c);
		}
	}
	return c;
}

void paste_some(uint32_t)
{
	while (pasted < pasting.size()) {
		auto c = static_cast<unsigned char>(pasting[pasted]);
		if (c == '\r') {
			// ("\r\n" is one Return.)
			if (pasted + 1 < pasting.size() && pasting[pasted + 1] == '\n') {
				++pasted;
				continue;
			}
			c = '\n';
		}
		if (!BIOS_AddKeyToBuffer(bios_key(c))) {
			PIC_AddEvent(paste_some, 20.0);
			return;
		}
		++pasted;
	}
	pasting.clear();
	pasted = 0;
}

void send_keys(const std::vector<KBD_KEYS>& keys)
{
	for (const auto key : keys) {
		KEYBOARD_AddKey(key, true);
	}
	for (auto key = keys.rbegin(); key != keys.rend(); ++key) {
		KEYBOARD_AddKey(*key, false);
	}
}

// The first drive from `from` to `to` with nothing mounted, or 0.
char free_drive(const char from, const char to = 'Y')
{
	for (char letter = from; letter <= to; ++letter) {
		if (!Drives[static_cast<size_t>(letter - 'A')]) {
			return letter;
		}
	}
	return 0;
}

// A file or folder dropped on the window, mounted by Staging's MOUNT as typed at the prompt (it says what it did).
void mount_dropped(const std::filesystem::path& path)
{
	std::error_code ec;
	const auto ext = lower(path.extension().string());
	char letter = 0;
	std::string type = {};
	if (std::filesystem::is_directory(path, ec)) {
		letter = free_drive('D');
	} else if (ext == ".iso" || ext == ".cue") {
		letter = free_drive('D');
		type   = " -t iso";
	} else if (ext == ".ima" || (ext == ".img" && std::filesystem::file_size(path, ec) <= LargestFloppy && !ec)) {
		letter = free_drive('A', 'B');
		type   = " -t floppy";
	} else if (ext == ".img") {
		letter = free_drive('C');
		type   = " -t hdd";
	}
	if (!letter) {
		return;
	}
	MOUNT mount;
	delete mount.cmd;
	mount.cmd = new CommandLine("MOUNT", std::string(1, letter) + " " + in_quotes(path) + type);
	mount.Run();
}

void show_menu()
{
	std::vector<SDL_OSSYS_MenuEntry> entries = {};
	std::vector<std::string> texts = {};
	texts.reserve(64);
	shown.clear();
	const auto add = [&](std::string text, int parent, Act act, int arg = 0, bool ticked = false, bool separator = false,
	                     const char* field = nullptr) {
		texts.push_back(std::move(text));
		entries.push_back({texts.back().c_str(), parent, field, SDL_FALSE, ticked ? SDL_TRUE : SDL_FALSE,
		                   separator ? SDL_TRUE : SDL_FALSE});
		shown.push_back({act, arg});
		return static_cast<int>(entries.size()) - 1;
	};
	add("Pause", -1, Act::Pause, 0, GFX_IsPaused());
	add("Capture the mouse", -1, Act::Capture, 0, false, true);
	const int send = add("Send keys", -1, Act::None);
	for (size_t i = 0; i < sent_keys.size(); ++i) {
		add(sent_keys[i].name, send, Act::Send, static_cast<int>(i));
	}
	const int speed = add("Speed", -1, Act::None);
	const auto real = cpu_setting("cpu_cycles"), protected_mode = cpu_setting("cpu_cycles_protected");
	for (const int cycles : speeds) {
		const auto value = cycles ? std::to_string(cycles) : std::string("max");
		add(cycles ? with_commas(cycles) + " cycles" : "As fast as possible", speed, Act::Speed, cycles,
		    real == value && (protected_mode == value || protected_mode == "auto"), cycles == 0);
	}
	static std::string typed = {};
	typed = real;
	add("Cycles", speed, Act::SpeedField, 0, false, false, typed.c_str());
	add("Paste as typing", -1, Act::Paste, 0, false, true);
	add("Mute", -1, Act::Mute, 0, MIXER_IsManuallyMuted());
	add("Screenshot", -1, Act::Screenshot, 0, false, true);
	add("Quit", -1, Act::Quit);
	// (The texts stay put: reserved above, and no more are added than that.)
	SDL_OSSYS_ShowMenu("DOS", entries.data(), static_cast<int>(entries.size()));
}

void chosen(const int index, const char* text)
{
	if (index < 0 || static_cast<size_t>(index) >= shown.size()) {
		return;
	}
	const auto [act, arg] = shown[static_cast<size_t>(index)];
	switch (act) {
	case Act::Pause:
		if (GFX_IsPaused()) {
			GFX_OssysResume();
		} else {
			GFX_OssysPause(false);
		}
		break;
	case Act::Capture: MOUSE_ToggleUserCapture(true); break;
	case Act::Send: send_keys(sent_keys[static_cast<size_t>(arg)].keys); break;
	case Act::Speed: set_speed(arg ? std::to_string(arg) : std::string("max")); break;
	case Act::SpeedField:
		if (text && std::atoi(text) > 0) {
			set_speed(std::to_string(std::atoi(text)));
		} else if (text && std::strcmp(text, "max") == 0) {
			set_speed("max");
		}
		break;
	case Act::Paste:
		if (pasting.empty() && CLIPBOARD_HasText()) {
			pasting = CLIPBOARD_PasteText();
			pasted  = 0;
			paste_some(0);
		}
		break;
	case Act::Mute: MAPPER_OssysRun("hand_mute"); break;
	case Act::Screenshot: MAPPER_OssysRun("hand_scrshot"); break;
	case Act::Quit: GFX_RequestExit(true); break;
	case Act::None: break;
	}
}

} // namespace

bool OSSYS_PauseWhenHidden()
{
	return quiet && PauseWhenHidden;
}

bool OSSYS_HandleEvent(const SDL_Event& event)
{
	if (!quiet) {
		return false;
	}
	if (event.type == SDL_DROPFILE) {
		if (event.drop.file) {
			mount_dropped(event.drop.file);
			SDL_free(event.drop.file);
		}
		return true;
	}
	if (event.type == SDL_OSSYS_MenuEventType()) {
		chosen(event.user.code, static_cast<const char*>(event.user.data1));
		SDL_free(event.user.data1);
		return true;
	}
	if ((event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) &&
	    (event.key.keysym.scancode == SDL_SCANCODE_LCTRL || event.key.keysym.scancode == SDL_SCANCODE_RCTRL)) {
		ctrl_held = event.type == SDL_KEYDOWN;
	}
	// The menu click with Ctrl held, and its release; the Menu key, down and up.
	if (event.type == SDL_MOUSEBUTTONDOWN && event.button.button == SDL_BUTTON_RIGHT && ctrl_held) {
		menu_press_taken = true;
		show_menu();
		return true;
	}
	if (event.type == SDL_MOUSEBUTTONUP && event.button.button == SDL_BUTTON_RIGHT && menu_press_taken) {
		menu_press_taken = false;
		return true;
	}
	if ((event.type == SDL_KEYDOWN || event.type == SDL_KEYUP) && event.key.keysym.scancode == SDL_SCANCODE_APPLICATION) {
		if (event.type == SDL_KEYDOWN && !event.key.repeat) {
			show_menu();
		}
		return true;
	}
	return false;
}
