#pragma once
#include <windows.h>
#include <filesystem>

namespace updates {
constexpr UINT reserve_install = WM_APP + 20;
constexpr UINT installer_started = WM_APP + 21;
// Portable and RecompLauncher's installations keep the update settings in <updater>\updates.ini, a Standard one in the
// account's registration. The updater (WinSparkle.dll) is one of the launcher's unpacked files.
void set_location(bool portable, const std::filesystem::path& updater, const std::filesystem::path& dll, bool managed);
bool configured();
bool automatic();
void set_automatic(bool enabled);
void check(HWND owner, bool manual);
void cancel();
bool owns_check(DWORD pid);
bool running();
int worker(HWND owner, bool manual, DWORD sequence);
}
