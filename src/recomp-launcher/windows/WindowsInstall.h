// Installing the launcher on Windows (docs/V2.md "Layout, exactly"): a Standard installation (numbered launcher folders
// in Programs\<app>, registered in HKCU\Software\<app>, a Start menu shortcut) or a Portable one (the launcher and
// portable.txt in a folder of the player's). The launcher is one file: everything else it needs it unpacks itself.
#pragma once
#include <windows.h>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace install {
namespace fs = std::filesystem;

// The Windows account's folders, or the test account's when <ENV>_TEST_ACCOUNT names a folder: it moves the
// registration, the Start menu shortcut, the folders and the window's names aside, so tests never touch the player's own.
struct Account {
    fs::path test;                       // empty: the real account
    fs::path local, roaming, programs;   // %LOCALAPPDATA%, %APPDATA%, %LOCALAPPDATA%\Programs
    fs::path start_menu;                 // the Start menu's Programs folder
    std::wstring registry_key;           // Software\<app> or Software\<app> (test)
    std::wstring suffix;                 // "" or ".Test", after the names of windows and locks
};
const Account& account();
fs::path default_root();  // Programs\<app>

// The Standard installation registered in this account: its folder, its newest launcher's number and file.
struct Registered {
    DWORD build = 0;
    fs::path root, exe;
};
Registered registered();

// The file `from` put in the place of `to`, whole or not at all; a running program there is moved aside first and
// removed when it can be.
void put(const fs::path& from, const fs::path& to);

// Installs this launcher. Standard: into <root>\<build>, registered, with the shortcut; a newer registered launcher is
// returned instead. Portable: into `folder`, with portable.txt. Returns the launcher to open.
fs::path standard(const fs::path& root);
fs::path portable(const fs::path& folder);

// An update's hand-over in the Saturn launchers' form (--apply-update <their exe> <pid> <pid>): a launcher alone in
// Programs\<app> becomes a Standard installation there; one beside a Data folder stays Portable, under its own name.
fs::path adopt(const fs::path& target);

// An installation the player points at (Use existing installation…): updated to this launcher if it is older.
fs::path existing(const fs::path& folder);

// What the installation dialog returns: Standard or Portable and the folder, or nothing when cancelled.
struct Choice {
    bool portable = false;
    fs::path folder;
};
// mode: "Standard" or "Portable" (the choice it starts on) or "Existing" (only a folder, of an installation).
std::optional<Choice> ask(HWND owner, const std::wstring& mode, const fs::path& folder);

// Waits up to 30 s for each process to end (the launcher an update replaces, and its updater).
void wait_for(std::initializer_list<DWORD> pids);

// Starts a launcher, with arguments.
void open(const fs::path& exe, const std::vector<std::wstring>& args = {});
}
