// SPDX-License-Identifier: GPL-3.0-only
// The Linux launcher's own file and the files it carries (a ZIP after the program, which the packager appends), and its
// installation for this user (XDG). The Windows launcher's counterparts are WindowsBundle.h and WindowsInstall.h.
#pragma once
#include <filesystem>
#include <string>
#include <vector>

namespace bundle {
std::filesystem::path executable();
// The ZIP the program carries: its bytes, after the program, then their count (8 bytes, little-endian) and the tail
// mark the packager names (channel.h LAUNCHER_TAIL). Throws std::runtime_error with a message for the player.
std::string carried();
// A program on PATH, as a shell finds it; empty if none.
std::filesystem::path on_path(const std::string& name);
// A file, folder or web page opened in what this desktop opens it with (xdg-open).
void open_outside(const std::string& what);
// Starts a program on its own (its own session, not waited for), with arguments.
void open(const std::filesystem::path& program, const std::vector<std::string>& args = {});
} // namespace bundle

namespace install {
// ~/.local/bin, ${XDG_DATA_HOME:-~/.local/share} and ${XDG_CACHE_HOME:-~/.cache}
std::filesystem::path bin_home();
std::filesystem::path data_home();
std::filesystem::path cache_home();
// Where a launcher installed for this user lives: ~/.local/bin/<id>.
std::filesystem::path standard_program();
// Copies this program there (unless it is that one), with an entry in the applications menu and its icon, and returns it.
std::filesystem::path standard();
// An entry in the applications menu that opens `program`, with the launcher's icon.
void shortcut(const std::filesystem::path& program);
// Takes the applications menu's entry and its icon away (the program and the player's files stay).
void remove_shortcut();
} // namespace install
