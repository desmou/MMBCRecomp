#pragma once
#include <windows.h>
#include <filesystem>

namespace updates {
constexpr UINT reserve_install = WM_APP + 20;
constexpr UINT installer_started = WM_APP + 21;
void set_location(bool portable, const std::filesystem::path& data, bool managed);
bool configured();
bool automatic();
void set_automatic(bool enabled);
void check(HWND owner, bool manual);
void cancel();
bool owns_check(DWORD pid);
bool running();
int worker(HWND owner, bool manual, DWORD sequence);
}
