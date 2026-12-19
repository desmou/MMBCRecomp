// The Windows installer (windows/WindowsInstall.cpp) under a test account: tests/test_core.py builds it with a made-up
// game's game.h and a channel.h of launcher number 7, and runs it with <ENV>_TEST_ACCOUNT set to an empty folder. It
// writes only there and under HKCU\Software\<app> (test), which it removes at the end.
#define WIN32_LEAN_AND_MEAN
#include "WindowsInstall.h"
#include "WindowsBundle.h"
#include "channel.h"
#include "game.h"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>

namespace fs = std::filesystem;
namespace bundle {
fs::path executable() {
    wchar_t path[32768];
    return fs::path(std::wstring(path, GetModuleFileNameW(nullptr, path, 32768)));
}
std::wstring quote(const std::wstring& a) { return L"\"" + a + L"\""; }
}

static int checks = 0, failed = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failed; std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); } } while (0)
template <class F> static std::string refused(F f) {
    try { f(); } catch (const std::exception& e) { return e.what(); }
    return {};
}
static std::string text(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
static void put(const fs::path& p, const std::string& body) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << body;
}
static DWORD registered_number() {
    DWORD n = 0, size = sizeof(n);
    RegGetValueW(HKEY_CURRENT_USER, install::account().registry_key.c_str(), L"InstalledBuild", RRF_RT_REG_DWORD, nullptr, &n, &size);
    return n;
}
static void set_registered(const fs::path& root, DWORD build) {
    const auto& key = install::account().registry_key;
    auto folder = root.wstring();
    RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), L"InstallDir", REG_SZ, folder.c_str(), DWORD((folder.size() + 1) * sizeof(wchar_t)));
    RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), L"InstalledBuild", REG_DWORD, &build, sizeof(build));
}

int main() {
    const auto& a = install::account();
    if (a.test.empty() || a.registry_key.find(L"(test)") == std::wstring::npos) return 2;
    const std::wstring exe = GAME_APP_W L".exe";
    const auto self = text(bundle::executable());
    const fs::path root = install::default_root();
    CHECK(root == a.test / L"Programs" / GAME_APP_W);
    CHECK(a.suffix == L".Test");

    // A Standard installation: the launcher in <root>\7, registered, with the shortcut and an empty installed.txt.
    auto launcher = install::standard(root);
    CHECK(launcher == root / L"7" / exe);
    CHECK(text(launcher) == self);
    CHECK(fs::exists(root / L"7/installed.txt") && text(root / L"7/installed.txt").empty());
    CHECK(fs::exists(a.start_menu / (std::wstring(GAME_APP_W) + L".lnk")));
    CHECK(registered_number() == 7 && install::registered().exe == launcher);
    CHECK(!fs::exists(root / (L"." GAME_SHORT_W L"-install.lock")));  // 1.1.0 left its lock behind
    // Installing again changes nothing.
    CHECK(install::standard(root) == launcher && text(launcher) == self);

    // A newer launcher is registered: it is the one to open.
    put(root / L"9" / exe, "newer");
    put(root / L"9/installed.txt", "");
    set_registered(root, 9);
    CHECK(install::standard(root) == root / L"9" / exe);
    CHECK(!refused([&] { install::existing(root); }).empty());  // already newer
    fs::remove_all(root / L"9");
    set_registered(root, 7);

    // A Standard installation moved from a folder of 1.1.0 that kept its Data: installed.txt names its builds.
    const fs::path chosen = a.test / L"Games" / GAME_APP_W;
    put(chosen / L"Data/Installations/0123456789abcdef/ready", "x");
    put(chosen / L"5" / exe, "old");
    put(chosen / L"5/installed.txt", "");
    set_registered(chosen, 5);
    auto moved = install::standard(root);
    CHECK(text(root / L"7/installed.txt") == (chosen / L"Data/Installations").string());
    CHECK(moved == root / L"7" / exe && install::registered().root == root);
    // Use existing installation, pointed at the numbered folder: its installed.txt carries over.
    put(chosen / L"5/installed.txt", "C:\\Earlier\\Installations");
    CHECK(install::existing(chosen / L"5") == chosen / L"7" / exe);
    CHECK(text(chosen / L"7/installed.txt") == "C:\\Earlier\\Installations");
    CHECK(install::registered().root == chosen);
    set_registered(root, 7);

    // Portable: the launcher and portable.txt. Not into a Standard installation's folder, nor Standard into a Portable's.
    const fs::path carry = a.test / L"USB" / GAME_APP_W;
    CHECK(install::portable(carry) == carry / exe && text(carry / L"portable.txt") == "7");
    CHECK(refused([&] { install::portable(root); }).find("standard installation") != std::string::npos);
    CHECK(refused([&] { install::standard(carry); }).find("contains a launcher") != std::string::npos);
    CHECK(install::existing(carry) == carry / exe);
    // A Portable folder of 1.1.0 (its Source beside it, portable.txt "3") and a Saturn one (a Data folder).
    const fs::path old_portable = a.test / L"Old";
    put(old_portable / exe, "old");
    put(old_portable / L"Source/scripts/prepare_windows.ps1", "");
    put(old_portable / L"portable.txt", "3");
    CHECK(install::existing(old_portable) == old_portable / exe && text(old_portable / L"portable.txt") == "7");
    const fs::path saturn_portable = a.test / L"Saturn";
    put(saturn_portable / L"Some Name.exe", "saturn");
    put(saturn_portable / L"Data/settings.ini", "");
    CHECK(install::adopt(saturn_portable / L"Some Name.exe") == saturn_portable / L"Some Name.exe");
    CHECK(text(saturn_portable / L"Some Name.exe") == self && text(saturn_portable / L"portable.txt") == "7");

    // A Saturn Standard installation from before v2: the launcher alone in Programs\<app>. It becomes a numbered
    // installation, and the launcher at the old place is this one (it hands over to the installation when opened).
    fs::remove_all(root);
    RegDeleteTreeW(HKEY_CURRENT_USER, a.registry_key.c_str());
    put(root / exe, "saturn standard");
    CHECK(install::registered().build == 0);
    CHECK(install::existing(root) == root / L"7" / exe);
    CHECK(text(root / exe) == self && install::registered().build == 7);
    fs::remove_all(root);
    RegDeleteTreeW(HKEY_CURRENT_USER, a.registry_key.c_str());
    put(root / exe, "saturn standard");
    CHECK(install::adopt(root / exe) == root / L"7" / exe && text(root / exe) == self);

    // A registration whose launcher is gone does not stop an installation; a folder of nothing is refused, and made by none.
    set_registered(a.test / L"Removed copy", 20);
    CHECK(install::registered().build == 0);
    CHECK(install::standard(a.test / L"Reinstall") == a.test / L"Reinstall/7" / exe && install::registered().build == 7);
    const fs::path missing = a.test / L"never installed";
    CHECK(refused([&] { install::existing(missing); }).find("Choose the folder") != std::string::npos && !fs::exists(missing));
    // Updating a Portable installation leaves its Data alone.
    put(carry / L"Data/Memory Cards/card.ps2", "portable save");
    put(carry / exe, "previous launcher");
    CHECK(install::portable(carry) == carry / exe && text(carry / exe) == self);
    CHECK(text(carry / L"Data/Memory Cards/card.ps2") == "portable save");

    // One setup at a time in a folder.
    const fs::path busy = a.test / L"Busy";
    fs::create_directories(busy);
    HANDLE held = CreateFileW((busy / (L"." GAME_SHORT_W L"-install.lock")).c_str(), GENERIC_READ, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    CHECK(refused([&] { install::portable(busy); }).find("Another setup") != std::string::npos);
    CloseHandle(held);
    CHECK(install::portable(busy) == busy / exe);

    // Folders as typed.
    CHECK(!refused([&] { install::portable(L"relative\\folder"); }).empty());
    CHECK(install::portable((a.test / L"Typed").wstring() + L"\\  ") == a.test / L"Typed" / exe);

    // Waiting for processes that have ended.
    install::wait_for({GetCurrentProcessId() ^ 0x7FFFFFF0u});

    RegDeleteTreeW(HKEY_CURRENT_USER, a.registry_key.c_str());
    std::printf("%d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
