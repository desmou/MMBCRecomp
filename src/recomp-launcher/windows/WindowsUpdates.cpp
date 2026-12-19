// A check has its own short-lived process so a slow/offline feed can never hold up Play.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <winsparkle.h>
#include <ctime>
#include <filesystem>
#include <stdexcept>
#include <string>
#include "WindowsUpdates.h"
#include "WindowsBundle.h"
#include "channel.h"
#include "game.h"

namespace updates {
namespace {
HANDLE check_process, cancel_event, finished;
HWND parent;
bool quiet;
bool visible_check;
bool portable, externally_managed;
std::filesystem::path ini, install_folder, library;
DWORD sequence_number = 0;
std::wstring event_name(DWORD pid, DWORD sequence) {
    return L"Local\\" GAME_NAMES_W L"Update." + std::to_wstring(pid) + L"." + std::to_wstring(sequence);
}

DWORD setting(const wchar_t* name, DWORD fallback) {
    if (portable) return GetPrivateProfileIntW(L"Launcher", name, fallback, ini.c_str());
    DWORD value, bytes = sizeof(value);
    return RegGetValueW(HKEY_CURRENT_USER, bundle::registry_key().c_str(), name, RRF_RT_REG_DWORD, nullptr, &value, &bytes) == ERROR_SUCCESS ? value : fallback;
}
void record(const wchar_t* name, DWORD value) {
    if (portable) {
        if (!ini.parent_path().empty()) std::filesystem::create_directories(ini.parent_path());
        if (!WritePrivateProfileStringW(L"Launcher", name, std::to_wstring(value).c_str(), ini.c_str()))
            throw std::runtime_error("Could not save the portable update settings.");
        return;
    }
    if (RegSetKeyValueW(HKEY_CURRENT_USER, bundle::registry_key().c_str(), name, REG_DWORD, &value, sizeof(value)) != ERROR_SUCCESS)
        throw std::runtime_error("Could not save the update settings.");
}
void dismissed() { SetEvent(finished); }
void no_update() { if (quiet) dismissed(); }
int may_install() {
    DWORD_PTR allowed = 0;
    return SendMessageTimeoutW(parent, reserve_install, GetCurrentProcessId(), 0, SMTO_ABORTIFHUNG, 4000, &allowed) && allowed;
}
void installed() { PostMessageW(parent, installer_started, GetCurrentProcessId(), 0); dismissed(); }

std::wstring config_name(const char* name) { return std::wstring(name, name + std::char_traits<char>::length(name)); }
int config_read(const char* name, wchar_t* value, size_t length, void*) {
    return GetPrivateProfileStringW(L"WinSparkle", config_name(name).c_str(), L"", value, static_cast<DWORD>(length), ini.c_str()) != 0;
}
void config_write(const char* name, const wchar_t* value, void*) {
    WritePrivateProfileStringW(L"WinSparkle", config_name(name).c_str(), value, ini.c_str());
}
void config_delete(const char* name, void*) { config_write(name, nullptr, nullptr); }

int apply_update(const wchar_t* verified_exe) {
    DWORD pid = 0;
    if (!GetWindowThreadProcessId(parent, &pid)) return -1;
    std::wstring line = bundle::quote(verified_exe) + L" --apply-update " + (portable ? L"Portable " : L"Standard ") +
        bundle::quote(install_folder.wstring()) + L" " + std::to_wstring(pid) + L" " + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(verified_exe, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return -1;
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
    return 1;
}
}
void set_location(bool enabled, const std::filesystem::path& updater, const std::filesystem::path& dll, bool managed) {
    externally_managed = managed;
    portable = enabled;
    ini = updater / L"updates.ini";
    library = dll;
    auto app = bundle::executable().parent_path();
    install_folder = portable ? app : app.parent_path();
}
bool configured() { return !externally_managed && sizeof(LAUNCHER_FEED) > 1 && sizeof(LAUNCHER_KEY) > 1; }
bool automatic() { return configured() && setting(L"AutomaticChecks", 1) != 0; }
void set_automatic(bool enabled) { record(L"AutomaticChecks", enabled); }

void cancel() {
    if (cancel_event) { SetEvent(cancel_event); CloseHandle(cancel_event); cancel_event = nullptr; }
    if (check_process) { CloseHandle(check_process); check_process = nullptr; }
}

void check(HWND owner, bool manual) {
    if (!configured()) return;
    auto now = static_cast<DWORD>(std::time(nullptr));
    DWORD last = setting(L"LastCheck", 0);
    if (!manual && (!automatic() || (last <= now && now - last < 86400))) return;
    if (running() && (!manual || visible_check)) return;
    cancel();
    wchar_t exe[32768];
    DWORD size = GetModuleFileNameW(nullptr, exe, 32768);
    if (!size || size == 32768) throw std::runtime_error("Cannot locate the launcher.");
    ++sequence_number;
    cancel_event = CreateEventW(nullptr, TRUE, FALSE, event_name(GetCurrentProcessId(), sequence_number).c_str());
    if (!cancel_event) throw std::runtime_error("Cannot start an update check.");
    std::wstring args = L"\"" + std::wstring(exe) + L"\" --check-release " +
        std::to_wstring(reinterpret_cast<UINT_PTR>(owner)) + (manual ? L" manual " : L" scheduled ") + std::to_wstring(sequence_number);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe, args.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        cancel();
        throw std::runtime_error("Cannot start the updater.");
    }
    CloseHandle(pi.hThread);
    check_process = pi.hProcess;
    visible_check = manual;
    record(L"LastCheck", now);
}

int worker(HWND owner, bool manual, DWORD sequence) {
    DWORD pid = 0;
    wchar_t type[80]{};
    GetClassNameW(owner, type, 80);
    std::wstring expected = bundle::window_class();
    if (portable) {
        auto folder = bundle::executable().parent_path().wstring();
        CharLowerBuffW(folder.data(), static_cast<DWORD>(folder.size()));
        expected += L".Portable." + std::to_wstring(std::hash<std::wstring>{}(folder));
    }
    if (!configured() || type != expected ||
        !GetWindowThreadProcessId(owner, &pid)) return 2;
    parent = owner;
    quiet = !manual;
    HANDLE host = OpenProcess(SYNCHRONIZE, FALSE, pid);
    HANDLE stop = OpenEventW(SYNCHRONIZE, FALSE, event_name(pid, sequence).c_str());
    finished = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!host || !stop || !finished) return 2;
    if (library.empty() || !LoadLibraryExW(library.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        if (manual) MessageBoxW(owner, L"Windows could not open the updater. Run the launcher installation again to repair it.",
                                GAME_APP_W, MB_ICONERROR);
        return 2;
    }
    win_sparkle_config_methods_t config{config_read, config_write, config_delete, nullptr};
    if (portable) win_sparkle_set_config_methods(&config);
    else {
        auto key = bundle::registry_key() + L"\\WinSparkle";
        win_sparkle_set_registry_path(std::string(key.begin(), key.end()).c_str());
    }
    win_sparkle_set_app_details(GAME_UPDATER_NAME_W, GAME_UPDATER_NAME_W, LAUNCHER_VERSION_W);
    win_sparkle_set_app_build_version(LAUNCHER_BUILD_W);
    win_sparkle_set_appcast_url(LAUNCHER_FEED);
    if (!win_sparkle_set_eddsa_public_key(LAUNCHER_KEY)) return 2;
    // The launcher owns the daily schedule and the player's preference.
    win_sparkle_set_automatic_check_for_updates(0);
    win_sparkle_set_can_shutdown_callback(may_install);
    win_sparkle_set_shutdown_request_callback(installed);
    win_sparkle_set_user_run_installer_callback(apply_update);
    win_sparkle_set_did_not_find_update_callback(no_update);
    win_sparkle_set_error_callback(no_update);
    win_sparkle_set_update_dismissed_callback(dismissed);
    win_sparkle_init();
    if (manual) win_sparkle_check_update_with_ui(); else win_sparkle_check_update_without_ui();
    HANDLE waits[]{host, stop, finished};
    WaitForMultipleObjects(3, waits, FALSE, INFINITE);
    win_sparkle_cleanup();
    CloseHandle(host); CloseHandle(stop); CloseHandle(finished);
    return 0;
}

bool owns_check(DWORD pid) { return check_process && GetProcessId(check_process) == pid; }
bool running() { return check_process && WaitForSingleObject(check_process, 0) == WAIT_TIMEOUT; }
}
