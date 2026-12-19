#define WIN32_LEAN_AND_MEAN
#include "WindowsBundle.h"
#include "WindowsInstall.h"
#include "channel.h"
#include "game.h"
#include <fstream>
#include <stdexcept>
#include <vector>

namespace fs = std::filesystem;
namespace bundle {
fs::path executable() {
    wchar_t path[32768];
    DWORD size = GetModuleFileNameW(nullptr, path, 32768);
    if (!size || size == 32768) throw std::runtime_error("Windows could not locate the launcher.");
    return std::wstring(path, size);
}

std::wstring quote(const std::wstring& value) {
    std::wstring out(1, L'"');
    size_t slashes = 0;
    for (wchar_t ch : value) {
        if (ch == L'\\') { ++slashes; continue; }
        out.append(ch == L'"' ? 2 * slashes + 1 : slashes, L'\\');
        out += ch;
        slashes = 0;
    }
    out.append(2 * slashes, L'\\');
    return out + L'"';
}

fs::path test_account() { return install::account().test; }
std::wstring registry_key() { return install::account().registry_key; }
std::wstring window_class() { return GAME_NAMES_W L"Launcher" + install::account().suffix; }

namespace {
HANDLE run(const fs::path& program, const std::vector<std::wstring>& args, DWORD flags) {
    std::wstring line = quote(program.wstring());
    for (const auto& arg : args) line += L" " + quote(arg);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, flags, nullptr, nullptr, &si, &pi))
        throw std::runtime_error("Windows could not start the launcher.");
    CloseHandle(pi.hThread);
    return pi.hProcess;
}
}

void open_launcher(const fs::path& exe, const fs::path& disc) {
    std::vector<std::wstring> args;
    if (!disc.empty()) args = {L"--setup-disc", disc.wstring()};
    CloseHandle(run(exe, args, 0));
}
}
