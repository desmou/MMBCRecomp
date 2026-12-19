#define WIN32_LEAN_AND_MEAN
#include "WindowsInstall.h"
#include "WindowsBundle.h"
#include "channel.h"
#include "game.h"
#include "../core/build.h"
#include <commctrl.h>
#include <objbase.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <algorithm>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace install {
namespace {
constexpr auto app = GAME_APP_W;

std::wstring env(const wchar_t* key) {
    DWORD size = GetEnvironmentVariableW(key, nullptr, 0);
    if (!size) return {};
    std::wstring value(size, L'\0');
    value.resize(GetEnvironmentVariableW(key, value.data(), size));
    return value;
}
fs::path known(const KNOWNFOLDERID& id) {
    PWSTR found = nullptr;
    if (FAILED(SHGetKnownFolderPath(id, 0, nullptr, &found)))
        throw std::runtime_error("Windows could not locate this account's folders.");
    fs::path path = found;
    CoTaskMemFree(found);
    return path;
}
std::string narrow(const std::wstring& text) {
    int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
    std::string out(n > 0 ? n - 1 : 0, '\0');
    if (n > 1) WideCharToMultiByte(CP_UTF8, 0, text.c_str(), -1, out.data(), n, nullptr, nullptr);
    return out;
}
bool same(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    return fs::equivalent(a, b, ec);
}
// A folder as the dialog and the update hand-over give it: a full path on a drive or a share, without a slash at the end.
fs::path full_folder(const std::wstring& typed) {
    std::wstring value = typed;
    while (!value.empty() && iswspace(value.front())) value.erase(value.begin());
    while (!value.empty() && iswspace(value.back())) value.pop_back();
    const bool drive = value.size() >= 3 && iswalpha(value[0]) && value[1] == L':' && (value[2] == L'\\' || value[2] == L'/');
    const bool share = value.size() > 2 && value[0] == L'\\' && value[1] == L'\\';
    if (!drive && !share) throw std::runtime_error("Enter a full folder path or choose Browse.");
    wchar_t out[32768];
    DWORD n = GetFullPathNameW(value.c_str(), 32768, out, nullptr);
    if (!n || n >= 32768) throw std::runtime_error("Enter a full folder path or choose Browse.");
    std::wstring result(out, n);
    while (result.size() > 3 && (result.back() == L'\\' || result.back() == L'/')) result.pop_back();
    return result;
}
std::wstring exe_name() { return std::wstring(app) + L".exe"; }
void write_text(const fs::path& path, const std::string& text) {
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
    if (!out.flush()) throw std::runtime_error("Windows could not write " + narrow(path.wstring()) + ".");
}
// A marker's text, as 1.1.0 read it (Trim()): installed.txt holds a folder, portable.txt a launcher's number.
std::string read_line(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    std::string text{std::istreambuf_iterator<char>(in), {}};
    const auto first = text.find_first_not_of(" \t\r\n"), last = text.find_last_not_of(" \t\r\n");
    return first == std::string::npos ? std::string() : text.substr(first, last - first + 1);
}

// One setup at a time in a folder: a lock file there, gone when the setup ends.
struct FolderLock {
    HANDLE file;
    explicit FolderLock(const fs::path& folder) {
        fs::create_directories(folder);
        auto path = folder / (L"." GAME_SHORT_W L"-install.lock");
        file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                           FILE_ATTRIBUTE_HIDDEN | FILE_FLAG_DELETE_ON_CLOSE, nullptr);
        if (file == INVALID_HANDLE_VALUE) throw std::runtime_error("Another setup is installing into this folder. Wait for it to finish.");
    }
    ~FolderLock() { CloseHandle(file); }
};
// And one Standard installation at a time in the account, since they share its registration.
struct AccountLock {
    HANDLE mutex;
    AccountLock() {
        mutex = CreateMutexW(nullptr, FALSE, (L"Local\\" GAME_NAMES_W L"Setup" + account().suffix).c_str());
        if (mutex) WaitForSingleObject(mutex, INFINITE);
    }
    ~AccountLock() {
        if (mutex) { ReleaseMutex(mutex); CloseHandle(mutex); }
    }
};

void shortcut(const fs::path& program) {
    const auto& a = account();
    fs::create_directories(a.start_menu);
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IShellLinkW* link = nullptr;
    IPersistFile* file = nullptr;
    HRESULT made = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_IShellLinkW, reinterpret_cast<void**>(&link));
    if (SUCCEEDED(made)) {
        link->SetPath(program.c_str());
        link->SetArguments(L"");
        link->SetWorkingDirectory(program.parent_path().c_str());
        link->SetIconLocation(program.c_str(), 0);
        link->SetDescription(GAME_APP_W L": the " GAME_SYSTEM_W L" game, built on this PC from your own disc");
        made = link->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(&file));
        if (SUCCEEDED(made)) made = file->Save((a.start_menu / (std::wstring(app) + L".lnk")).c_str(), TRUE);
    }
    if (file) file->Release();
    if (link) link->Release();
    if (SUCCEEDED(com)) CoUninitialize();
    if (FAILED(made)) throw std::runtime_error("Windows could not make the Start menu shortcut.");
}

void enroll(const fs::path& root) {
    const auto& key = account().registry_key;
    const std::wstring folder = root.wstring();
    const DWORD build = LAUNCHER_BUILD_NUMBER;
    if (RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), L"InstallDir", REG_SZ, folder.c_str(),
                        static_cast<DWORD>((folder.size() + 1) * sizeof(wchar_t))) != ERROR_SUCCESS ||
        RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), L"InstalledBuild", REG_DWORD, &build, sizeof(build)) != ERROR_SUCCESS)
        throw std::runtime_error("Windows could not register the installation in this account.");
}

// The numbered launcher folders of a Standard installation, newest first.
std::vector<std::pair<int, fs::path>> numbered(const fs::path& root) {
    std::vector<std::pair<int, fs::path>> out;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(root, ec)) {
        int n = core::launcher_number(narrow(entry.path().filename().wstring()));
        if (n && fs::is_regular_file(entry.path() / exe_name(), ec) && fs::is_regular_file(entry.path() / L"installed.txt", ec))
            out.emplace_back(n, entry.path());
    }
    std::sort(out.begin(), out.end(), [](auto& a, auto& b) { return a.first > b.first; });
    return out;
}
// Any numbered folder holding a launcher, as the portable check of 1.1.0 looks for.
bool has_numbered(const fs::path& root) {
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(root, ec)) {
        const auto name = entry.path().filename().wstring();
        if (!name.empty() && name.find_first_not_of(L"0123456789") == std::wstring::npos && fs::is_regular_file(entry.path() / exe_name(), ec))
            return true;
    }
    return false;
}
// A Portable installation: this family's (portable.txt, or the Source folder of 1.1.0) or a Saturn launcher's (Data).
bool portable_folder(const fs::path& folder) {
    std::error_code ec;
    return fs::is_regular_file(folder / exe_name(), ec) &&
        (fs::is_regular_file(folder / L"portable.txt", ec) || fs::is_regular_file(folder / L"Source/scripts/prepare_windows.ps1", ec) ||
         fs::is_directory(folder / L"Data", ec));
}
}

const Account& account() {
    static const Account a = [] {
        Account a;
        auto test = env(GAME_ENV_W L"_TEST_ACCOUNT");
        if (!test.empty()) {
            a.test = test;
            if (!a.test.is_absolute()) throw std::runtime_error(GAME_ENV "_TEST_ACCOUNT must name an absolute folder.");
            a.local = a.test / L"Local";
            a.roaming = a.test / L"Roaming";
            a.programs = a.test / L"Programs";
            a.start_menu = a.test / L"Start Menu";
            a.registry_key = L"Software\\" GAME_APP_W L" (test)";
            a.suffix = L".Test";
        } else {
            a.local = known(FOLDERID_LocalAppData);
            a.roaming = known(FOLDERID_RoamingAppData);
            a.programs = a.local / L"Programs";
            a.start_menu = known(FOLDERID_Programs);
            a.registry_key = L"Software\\" GAME_APP_W;
        }
        return a;
    }();
    return a;
}

fs::path default_root() { return account().programs / app; }

Registered registered() {
    Registered found;
    DWORD size = sizeof(found.build);
    const auto& key = account().registry_key;
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), L"InstalledBuild", RRF_RT_REG_DWORD, nullptr, &found.build, &size) != ERROR_SUCCESS
        || !found.build) return {};
    wchar_t base[32768];
    DWORD bytes = sizeof(base);
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), L"InstallDir", RRF_RT_REG_SZ, nullptr, base, &bytes) != ERROR_SUCCESS) return {};
    found.root = base;
    found.exe = found.root / std::to_wstring(found.build) / exe_name();
    std::error_code ec;
    if (!found.root.is_absolute() || !fs::is_regular_file(found.exe, ec)) return {};
    return found;
}

void put(const fs::path& from, const fs::path& to) {
    if (same(from, to)) return;
    fs::create_directories(to.parent_path());
    const fs::path pending = to.wstring() + L".new";
    if (!CopyFileW(from.c_str(), pending.c_str(), FALSE))
        throw std::runtime_error("Windows could not copy the launcher into " + narrow(to.parent_path().wstring()) + ". Check that the folder is writable.");
    if (MoveFileExW(pending.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return;
    const fs::path aside = to.wstring() + L".old";
    DeleteFileW(aside.c_str());
    if (MoveFileExW(to.c_str(), aside.c_str(), MOVEFILE_REPLACE_EXISTING) && MoveFileExW(pending.c_str(), to.c_str(), MOVEFILE_WRITE_THROUGH)) {
        if (!DeleteFileW(aside.c_str())) MoveFileExW(aside.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        return;
    }
    DeleteFileW(pending.c_str());
    throw std::runtime_error("Windows could not replace " + narrow(to.wstring()) + ". Close " GAME_APP " and try again.");
}

namespace {
fs::path standard_into(const fs::path& chosen, const fs::path* reuse) {
    const fs::path root = full_folder(chosen.wstring());
    AccountLock account_lock;
    auto reg = registered();
    if (reg.build > LAUNCHER_BUILD_NUMBER) return reg.exe;  // a newer launcher looks after the installation
    FolderLock folder_lock(root);
    std::error_code ec;
    // Saturn's Standard launcher, before v2, stood alone in the default folder: a folder the player chose is another
    // launcher's, and stays its own.
    const bool alone = fs::is_regular_file(root / exe_name(), ec);
    if (alone && !same(root, default_root()))
        throw std::runtime_error("This folder contains a launcher. Choose a separate folder for the standard installation.");
    // A build folder an installation moved from is remembered, so a new launcher can build again from its disc image.
    std::string prior;
    if (reuse) {
        if (!reuse->empty()) prior = read_line(*reuse / L"installed.txt");
    } else if (reg.build && !same(reg.root, root) && fs::is_directory(reg.root / L"Data/Installations", ec)) {
        prior = narrow((reg.root / L"Data/Installations").wstring());
    } else if (reg.build) {
        prior = read_line(reg.root / std::to_wstring(reg.build) / L"installed.txt");
    }
    const fs::path target = root / std::to_wstring(LAUNCHER_BUILD_NUMBER);
    const fs::path launcher = target / exe_name();
    put(bundle::executable(), launcher);
    write_text(target / L"installed.txt", prior);
    // The launcher that stood alone becomes this one, which hands over to the registered installation when opened: a
    // pinned shortcut to it keeps working.
    if (alone) put(bundle::executable(), root / exe_name());
    shortcut(launcher);
    enroll(root);
    return launcher;
}

fs::path portable_at(const fs::path& launcher) {
    const fs::path folder = launcher.parent_path();
    FolderLock lock(folder);
    std::error_code ec;
    if (has_numbered(folder) || fs::is_regular_file(folder / L"installed.txt", ec))
        throw std::runtime_error("This folder contains a standard installation. Choose a separate folder for the portable copy.");
    put(bundle::executable(), launcher);
    const auto build = std::to_string(LAUNCHER_BUILD_NUMBER);
    if (read_line(folder / L"portable.txt") != build) write_text(folder / L"portable.txt", build);
    return launcher;
}
}

fs::path standard(const fs::path& root) { return standard_into(root, nullptr); }
fs::path portable(const fs::path& folder) { return portable_at(full_folder(folder.wstring()) / exe_name()); }

fs::path adopt(const fs::path& target) {
    std::error_code ec;
    const fs::path folder = target.parent_path();
    if (same(folder, default_root()) && !fs::is_directory(folder / L"Data", ec)) return standard(folder);
    return portable_at(target);
}

namespace {
struct Found {
    bool portable;
    fs::path folder, newest;  // newest: a Standard installation's newest launcher folder, if it has one
};
Found existing_installation(const fs::path& chosen) {
    fs::path folder = full_folder(chosen.wstring());
    std::error_code ec;
    if (fs::is_regular_file(folder / L"installed.txt", ec) && core::launcher_number(narrow(folder.filename().wstring())))
        folder = folder.parent_path();
    int installed = 0;
    bool is_portable = false;
    fs::path newest;
    if (portable_folder(folder)) {
        is_portable = true;
        installed = std::atoi(read_line(folder / L"portable.txt").c_str());
    } else if (auto list = numbered(folder); !list.empty()) {
        installed = list.front().first;
        newest = list.front().second;
    } else if (same(folder, default_root()) && fs::is_regular_file(folder / exe_name(), ec)) {
        // A Saturn launcher's Standard installation from before v2: the launcher alone in Programs\<app>.
    } else {
        throw std::runtime_error("Choose the folder containing your installed " GAME_APP " launcher or its numbered Standard installation.");
    }
    if (installed > LAUNCHER_BUILD_NUMBER)
        throw std::runtime_error("This installation already has a newer launcher. Open the launcher in that folder.");
    return {is_portable, folder, newest};
}
}

fs::path existing(const fs::path& chosen) {
    auto found = existing_installation(chosen);
    if (found.portable) return portable(found.folder);
    auto reg = registered();
    if (reg.build > LAUNCHER_BUILD_NUMBER && !same(reg.root, found.folder))
        throw std::runtime_error("A newer Standard launcher is registered. Use that launcher to update the selected folder.");
    return standard_into(found.folder, &found.newest);
}

void wait_for(std::initializer_list<DWORD> pids) {
    for (DWORD pid : pids) {
        HANDLE old = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (!old) {
            if (GetLastError() == ERROR_INVALID_PARAMETER) continue;  // it has ended already
            throw std::runtime_error("Windows could not wait for the open launcher to exit.");
        }
        DWORD result = WaitForSingleObject(old, 30000);
        CloseHandle(old);
        if (result != WAIT_OBJECT_0) throw std::runtime_error("Close the running launcher and retry the update.");
    }
}

void open(const fs::path& exe, const std::vector<std::wstring>& args) {
    std::wstring line = bundle::quote(exe.wstring());
    for (const auto& a : args) line += L" " + bundle::quote(a);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(exe.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, exe.parent_path().c_str(), &si, &pi))
        throw std::runtime_error("Windows could not start the launcher.");
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

// ---- The installation dialog ----
namespace {
enum { id_standard = 1001, id_portable, id_folder, id_browse, id_install, id_cancel };
struct Dialog {
    HWND window = nullptr, standard_button, portable_button, folder, standard_hint, portable_hint, label;
    bool existing = false, done = false;
    std::optional<Choice> result;
    fs::path standard_default, portable_default;
    HFONT font = nullptr;
    int dpi = 96;
    int px(int v) const { return MulDiv(v, dpi, 96); }
};
Dialog* active = nullptr;

std::wstring text_of(HWND h) {
    int n = GetWindowTextLengthW(h);
    std::wstring s(n, L'\0');
    GetWindowTextW(h, s.data(), n + 1);
    return s;
}

void browse(Dialog& d) {
    IFileOpenDialog* picker = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&picker)))) return;
    DWORD options = 0;
    picker->GetOptions(&options);
    picker->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    picker->SetTitle(L"Choose the installation folder");
    std::error_code ec;
    fs::path start = text_of(d.folder);
    if (!start.empty() && fs::is_directory(start, ec)) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
            picker->SetFolder(item);
            item->Release();
        }
    }
    if (SUCCEEDED(picker->Show(d.window))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(picker->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
                SetWindowTextW(d.folder, path);
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    picker->Release();
}

void accept(Dialog& d) {
    try {
        auto folder = full_folder(text_of(d.folder));
        SetWindowTextW(d.folder, folder.c_str());
        if (d.existing) existing_installation(folder);
        d.result = Choice{!d.existing && SendMessageW(d.portable_button, BM_GETCHECK, 0, 0) == BST_CHECKED, folder};
        d.done = true;
    } catch (const std::exception& e) {
        auto text = std::string(e.what());
        std::wstring wide(text.begin(), text.end());
        MessageBoxW(d.window, wide.c_str(), d.existing ? L"Use existing installation" : GAME_APP_W L" Setup", MB_OK | MB_ICONWARNING);
    }
}

LRESULT CALLBACK dialog_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    Dialog* d = active;
    switch (msg) {
    case WM_COMMAND:
        if (!d) break;
        switch (LOWORD(wp)) {
        case id_standard:
        case id_portable: {
            const bool to_portable = LOWORD(wp) == id_portable;
            const auto now = text_of(d->folder);
            if (to_portable && now == d->standard_default.wstring()) SetWindowTextW(d->folder, d->portable_default.c_str());
            if (!to_portable && now == d->portable_default.wstring()) SetWindowTextW(d->folder, d->standard_default.c_str());
            return 0;
        }
        case id_browse: browse(*d); return 0;
        case id_install:
        case IDOK: accept(*d); return 0;
        case id_cancel:
        case IDCANCEL: d->done = true; return 0;
        }
        break;
    case WM_CLOSE:
        if (d) d->done = true;
        return 0;
    }
    return DefWindowProcW(h, msg, wp, lp);
}
}

std::optional<Choice> ask(HWND owner, const std::wstring& mode, const fs::path& initial) {
    Dialog d;
    d.existing = mode == L"Existing";
    auto reg = registered();
    d.standard_default = reg.build ? reg.root : default_root();
    d.portable_default = bundle::executable().parent_path();
    HINSTANCE instance = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = dialog_proc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = L"RecompLauncherSetup";
    wc.hIcon = static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED));
    RegisterClassExW(&wc);
    HMONITOR monitor = MonitorFromWindow(owner, MONITOR_DEFAULTTOPRIMARY);
    UINT x_dpi = 96, y_dpi = 96;
    using GetDpi = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    if (auto shcore = LoadLibraryW(L"shcore.dll"))
        if (auto get = reinterpret_cast<GetDpi>(reinterpret_cast<void*>(GetProcAddress(shcore, "GetDpiForMonitor")))) get(monitor, 0, &x_dpi, &y_dpi);
    d.dpi = static_cast<int>(y_dpi);
    const int width = 540, height = d.existing ? 126 : 222;
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | DS_MODALFRAME, ex = WS_EX_DLGMODALFRAME;
    RECT r{0, 0, d.px(width), d.px(height)};
    AdjustWindowRectEx(&r, style, FALSE, ex);
    MONITORINFO m{};
    m.cbSize = sizeof(m);
    GetMonitorInfoW(monitor, &m);
    const int w = r.right - r.left, hgt = r.bottom - r.top;
    const int x = (m.rcWork.left + m.rcWork.right - w) / 2, y = (m.rcWork.top + m.rcWork.bottom - hgt) / 2;
    // The dialog's controls take the system's look from the manifest the packager puts in resource 3; the launcher's
    // own window, made without it, keeps its controls as they were. Without the resource the dialog has the classic look.
    ACTCTXW context{};
    context.cbSize = sizeof(context);
    context.dwFlags = ACTCTX_FLAG_RESOURCE_NAME_VALID | ACTCTX_FLAG_HMODULE_VALID;
    context.hModule = instance;
    context.lpResourceName = MAKEINTRESOURCEW(3);
    HANDLE controls = CreateActCtxW(&context);
    ULONG_PTR cookie = 0;
    if (controls != INVALID_HANDLE_VALUE && !ActivateActCtx(controls, &cookie)) {
        ReleaseActCtx(controls);
        controls = INVALID_HANDLE_VALUE;
    }
    d.window = CreateWindowExW(ex, wc.lpszClassName, d.existing ? L"Use existing installation" : GAME_APP_W L" Setup", style, x, y, w, hgt,
                               owner, nullptr, instance, nullptr);
    auto release_context = [&] {
        if (controls == INVALID_HANDLE_VALUE) return;
        DeactivateActCtx(0, cookie);
        ReleaseActCtx(controls);
        controls = INVALID_HANDLE_VALUE;
    };
    if (!d.window) {
        release_context();
        throw std::runtime_error("Windows could not open the installation dialog.");
    }
    NONCLIENTMETRICSW metrics{};
    metrics.cbSize = sizeof(metrics);
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0);
    metrics.lfMessageFont.lfHeight = -MulDiv(9, d.dpi, 72);
    d.font = CreateFontIndirectW(&metrics.lfMessageFont);
    auto make = [&](const wchar_t* cls, const wchar_t* text, DWORD style_bits, int id, int cx, int cy, int cw, int ch) {
        HWND c = CreateWindowExW(cls == std::wstring(L"EDIT") ? WS_EX_CLIENTEDGE : 0, cls, text, WS_CHILD | WS_VISIBLE | style_bits,
                                 d.px(cx), d.px(cy), d.px(cw), d.px(ch), d.window, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), instance, nullptr);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(d.font), TRUE);
        return c;
    };
    const int top = d.existing ? -96 : 0;
    if (!d.existing) {
        d.standard_button = make(L"BUTTON", L"Standard", BS_AUTORADIOBUTTON | WS_GROUP | WS_TABSTOP, id_standard, 16, 10, 490, 24);
        d.standard_hint = make(L"STATIC", L"Add a Start menu shortcut and use this Windows account's saves.", 0, 0, 36, 35, 492, 22);
        d.portable_button = make(L"BUTTON", L"Portable", BS_AUTORADIOBUTTON | WS_TABSTOP, id_portable, 16, 58, 490, 24);
        d.portable_hint = make(L"STATIC", L"Keep the launcher, game, tools, settings and saves together in this folder.", 0, 0, 36, 83, 496, 22);
    }
    d.label = make(L"STATIC", d.existing ? L"Choose the folder containing your Standard or Portable installation." : L"Installation folder",
                   0, 0, 16, d.existing ? 15 : 114, 495, 20);
    d.folder = make(L"EDIT", initial.c_str(), ES_AUTOHSCROLL | WS_TABSTOP | WS_GROUP, id_folder, 16, d.existing ? 42 : 136, 410, 26);
    make(L"BUTTON", L"Browse...", BS_PUSHBUTTON | WS_TABSTOP, id_browse, 434, d.existing ? 40 : 134, 90, 28);
    make(L"BUTTON", d.existing ? L"Use folder" : L"Install", BS_DEFPUSHBUTTON | WS_TABSTOP, id_install, 336, top + 181 + (d.existing ? -3 : 0), 90, 28);
    make(L"BUTTON", L"Cancel", BS_PUSHBUTTON | WS_TABSTOP, id_cancel, 434, top + 181 + (d.existing ? -3 : 0), 90, 28);
    if (!d.existing) SendMessageW(mode == L"Portable" ? d.portable_button : d.standard_button, BM_SETCHECK, BST_CHECKED, 0);
    release_context();
    const bool owner_enabled = owner && IsWindowEnabled(owner);
    if (owner_enabled) EnableWindow(owner, FALSE);
    active = &d;
    ShowWindow(d.window, SW_SHOW);
    SetFocus(d.folder);
    MSG msg;
    while (!d.done && GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN && msg.hwnd == d.folder) { accept(d); continue; }
        if (!IsDialogMessageW(d.window, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
    }
    active = nullptr;
    if (owner_enabled) EnableWindow(owner, TRUE);
    DestroyWindow(d.window);
    DeleteObject(d.font);
    if (owner) SetForegroundWindow(owner);
    return d.result;
}
}
