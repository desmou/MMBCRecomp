#define WIN32_LEAN_AND_MEAN
#include "WindowsBundle.h"
#include "channel.h"
#include <objbase.h>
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

namespace {
struct Staging {
    fs::path path;
    Staging() {
        GUID guid;
        wchar_t id[40], temp[32768];
        DWORD count = GetTempPathW(32768, temp);
        if (!count || count >= 32768 || FAILED(CoCreateGuid(&guid)) || !StringFromGUID2(guid, id, 40))
            throw std::runtime_error("Windows could not locate a temporary folder for setup.");
        path = fs::path(temp) / (std::wstring(L"MegaManBattleChase-") + id);
        if (!fs::create_directory(path)) throw std::runtime_error("Windows could not create the temporary setup folder.");
    }
    ~Staging() { std::error_code ec; fs::remove_all(path, ec); }
};

void unpack(int id, const fs::path& dest) {
    HMODULE app = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(app, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
    DWORD size = res ? SizeofResource(app, res) : 0;
    auto bytes = res ? static_cast<const char*>(LockResource(LoadResource(app, res))) : nullptr;
    if (!bytes || !size) throw std::runtime_error("This launcher is missing its embedded setup files.");
    std::ofstream file(dest, std::ios::binary);
    file.write(bytes, size);
    file.close();
    if (!file) throw std::runtime_error("Windows could not write the temporary setup files.");
}

HANDLE run(const fs::path& program, const std::vector<std::wstring>& args, DWORD flags) {
    std::wstring line = quote(program.wstring());
    for (const auto& arg : args) line += L" " + quote(arg);
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, flags, nullptr, nullptr, &si, &pi))
        throw std::runtime_error("Windows could not start the launcher or its setup worker.");
    CloseHandle(pi.hThread);
    return pi.hProcess;
}
}

fs::path install(const std::wstring& mode, const fs::path& folder) {
    Staging stage;
    auto archive = stage.path / L"support.zip", script = stage.path / L"location.ps1", result = stage.path / L"result.txt";
    unpack(201, archive);
    unpack(202, script);
    wchar_t system[MAX_PATH];
    UINT n = GetSystemDirectoryW(system, MAX_PATH);
    if (!n || n >= MAX_PATH) throw std::runtime_error("Windows could not locate its setup worker.");
    std::vector<std::wstring> args{L"-NoLogo", L"-NoProfile", L"-NonInteractive", L"-STA", L"-ExecutionPolicy", L"Bypass",
        L"-File", script.wstring(), L"-Archive", archive.wstring(), L"-Digest", MMBC_SUPPORT_SHA,
        L"-Build", MMBC_BUILD_W, L"-LauncherFile", executable().wstring(), L"-ResultFile", result.wstring()};
    if (!mode.empty()) args.insert(args.end(), {L"-Mode", mode});
    if (!mode.empty() && mode != L"Existing") args.push_back(L"-Silent");
    if (!folder.empty()) args.insert(args.end(), {L"-Destination", folder.wstring()});
    HANDLE worker = run(fs::path(system) / L"WindowsPowerShell/v1.0/powershell.exe", args, CREATE_NO_WINDOW);
    WaitForSingleObject(worker, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(worker, &code);
    CloseHandle(worker);
    std::ifstream reply(result, std::ios::binary);
    std::string line;
    std::getline(reply, line);
    if (code) throw std::runtime_error(line.empty() ? "Setup failed. Check that the selected folder is writable." : line);
    return fs::path(std::u8string(line.begin(), line.end()));
}

void open_launcher(const fs::path& exe, const fs::path& disc) {
    std::vector<std::wstring> args;
    if (!disc.empty()) args = {L"--setup-disc", disc.wstring()};
    CloseHandle(run(exe, args, 0));
}
}
