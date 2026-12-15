// Mega Man Battle & Chase Recomp: the launcher. It contains no game: it carries the port's public source and its
// setup worker, and builds the game on this PC from the player's own disc.
//
// Opened by itself it shows a small window: choose the disc image, watch the build, then Play. A disc image dropped on
// the launcher (its path as the one argument) starts the build straight away. Everything it makes is kept in a Data
// folder beside it (portable):
//   Data\Installations\<id>\SLES-00766\   the built game in game\, its checked disc copy in disc\
//                                         (<id>: the first 16 digits of the embedded source's SHA-256)
//   Data\Tools\                           the build tools, shared by installations
//   Data\saves\                           memory cards
//   Data\logs\setup.log                   the last setup's output
//
// RecompLauncher starts it with RECOMPLAUNCHER=1 or RECOMPLAUNCHER_DATA=<folder> and one of
//   --prepare-content --game=<image>      build from the disc (progress lines on standard output)
//   --play [runtime arguments]            start the built game and wait for it
// and then keeps everything under its data folder (cache\tools, cache\support, Installations, saves, logs).
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00   // Windows 10: per-monitor DPI queries
#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <shlobj.h>

#include <cstdio>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#ifndef MMBC_SUPPORT_SHA
#error "Build with package.py: MMBC_SUPPORT_SHA names the embedded source."
#endif
#ifndef MMBC_VERSION
#define MMBC_VERSION L"development"
#endif

namespace fs = std::filesystem;

namespace {
const wchar_t* const kApp = L"Mega Man Battle & Chase Recomp";
const wchar_t* const kSerial = L"SLES-00766";
const wchar_t* const kGameExe = L"game\\Mega_Man_-_Battle___Chase.exe";
const wchar_t* const kDiscCue = L"disc\\Mega Man - Battle & Chase (Europe).cue";
enum { kSourceZip = 201, kWorker = 202 };

bool managed = false;
fs::path data, tools, installations, region, support, logs;

std::wstring env(const wchar_t* key) {
    DWORD size = GetEnvironmentVariableW(key, nullptr, 0);
    if (!size) return {};
    std::wstring value(size, L'\0');
    value.resize(GetEnvironmentVariableW(key, value.data(), size));
    return value;
}

fs::path executable() {
    std::wstring path(32768, L'\0');
    DWORD size = GetModuleFileNameW(nullptr, path.data(), DWORD(path.size()));
    if (!size || size == path.size()) throw std::runtime_error("Windows could not locate the launcher.");
    path.resize(size);
    return path;
}

std::wstring id16() { return std::wstring(MMBC_SUPPORT_SHA).substr(0, 16); }

void locate() {
    auto app = executable().parent_path();
    fs::path library = env(L"RECOMPLAUNCHER_DATA");
    managed = env(L"RECOMPLAUNCHER") == L"1" || !library.empty();
    if (managed) {
        if (!library.empty() && !library.is_absolute())
            throw std::runtime_error("RecompLauncher must supply an absolute data folder.");
        data = library.empty() ? app / L"recompdata" : library;
        tools = data / L"cache\\tools";
        support = data / L"cache\\support" / id16();
    } else {
        data = app / L"Data";
        tools = data / L"Tools";
        support = data / L"Support" / id16();
    }
    installations = data / L"Installations";
    region = installations / id16() / kSerial;
    logs = data / L"logs";
}

bool ready(const fs::path& folder) {
    std::wifstream file(folder / L"ready");
    std::wstring marker;
    std::getline(file, marker);
    return marker == kSerial && fs::is_regular_file(folder / kGameExe) && fs::is_regular_file(folder / kDiscCue);
}

// The newest finished installation of an earlier launcher version: its settings carry over.
fs::path previous() {
    fs::path found;
    std::error_code ec;
    if (!fs::is_directory(installations, ec)) return found;
    for (const auto& entry : fs::directory_iterator(installations, fs::directory_options::skip_permission_denied, ec)) {
        auto candidate = entry.path() / kSerial;
        if (entry.path().filename() == id16() || !ready(candidate)) continue;
        if (found.empty() || fs::last_write_time(candidate / L"ready") > fs::last_write_time(found / L"ready"))
            found = candidate;
    }
    return found;
}

void unpack(int id, const fs::path& dest) {
    HMODULE app = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(app, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
    DWORD size = res ? SizeofResource(app, res) : 0;
    auto bytes = res ? static_cast<const char*>(LockResource(LoadResource(app, res))) : nullptr;
    if (!bytes || !size) throw std::runtime_error("This launcher is missing its embedded setup files.");
    fs::create_directories(dest.parent_path());
    auto temp = dest;
    temp += L".part";
    {
        std::ofstream file(temp, std::ios::binary | std::ios::trunc);
        file.write(bytes, size);
        if (!file) throw std::runtime_error("Windows could not write the setup files to the data folder.");
    }
    fs::rename(temp, dest);
}

// The source and the worker, written once per launcher version.
void ensure_support() {
    auto done = support / L"unpacked.txt";
    std::wifstream mark(done);
    std::wstring digest;
    std::getline(mark, digest);
    if (digest == MMBC_SUPPORT_SHA && fs::is_regular_file(support / L"source.zip")) return;
    fs::create_directories(support);
    unpack(kSourceZip, support / L"source.zip");
    unpack(kWorker, support / L"prepare_windows.ps1");
    std::wofstream(done) << MMBC_SUPPORT_SHA << L"\n";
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

std::wstring command_line(const std::vector<std::wstring>& args) {
    std::wstring line;
    for (const auto& arg : args) { if (!line.empty()) line += L' '; line += quote(arg); }
    return line;
}

std::vector<std::wstring> worker(const fs::path& image) {
    wchar_t system[MAX_PATH];
    UINT n = GetSystemDirectoryW(system, MAX_PATH);
    if (!n || n >= MAX_PATH) throw std::runtime_error("Windows could not locate PowerShell.");
    std::vector<std::wstring> args{(fs::path(system) / L"WindowsPowerShell\\v1.0\\powershell.exe").wstring(),
        L"-NoLogo", L"-NoProfile", L"-NonInteractive", L"-ExecutionPolicy", L"Bypass",
        L"-File", (support / L"prepare_windows.ps1").wstring(),
        L"-Image", fs::absolute(image).wstring(), L"-Support", (support / L"source.zip").wstring(),
        L"-Root", region.wstring(), L"-Tools", tools.wstring()};
    auto prior = previous();
    if (!prior.empty()) args.insert(args.end(), {L"-Previous", prior.wstring()});
    return args;
}

// Starts a program. With `out` its standard output and error go there; a job object ends it with the launcher.
PROCESS_INFORMATION spawn(const std::vector<std::wstring>& args, const fs::path& cwd, HANDLE out, HANDLE job) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{sizeof(si)};
    if (out) {
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = input;
        si.hStdOutput = si.hStdError = out;
    }
    auto line = command_line(args);
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(args[0].c_str(), line.data(), nullptr, nullptr, out != nullptr,
                             (out ? CREATE_NO_WINDOW : 0) | CREATE_SUSPENDED, nullptr, cwd.c_str(), &si, &pi);
    if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
    if (!ok) throw std::runtime_error("Windows could not start the setup or the game.");
    if (job) AssignProcessToJobObject(job, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    return pi;
}

HANDLE kill_on_close_job() {
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job) SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    return job;
}

std::vector<std::wstring> game_args(bool own_launcher, const std::vector<std::wstring>& extra) {
    fs::create_directories(data / L"saves");
    std::vector<std::wstring> args{(region / kGameExe).wstring()};
    if (!own_launcher) args.push_back(L"--no-launcher");
    args.insert(args.end(), {L"--disc", (region / kDiscCue).wstring(), L"--memcard-dir", (data / L"saves").wstring()});
    args.insert(args.end(), extra.begin(), extra.end());
    return args;
}

DWORD wait(PROCESS_INFORMATION& pi) {
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    return code;
}

// ---- RecompLauncher and command line ---------------------------------------------------------------------------

int prepare_content(const std::vector<std::wstring>& args) {
    fs::path image;
    for (size_t i = 1; i < args.size(); ++i)
        if (args[i].starts_with(L"--game=")) image = args[i].substr(7);
    if (image.empty()) {
        if (ready(region)) { std::puts("progress 1 Already built"); return 0; }
        throw std::runtime_error("Select the image of your Mega Man: Battle & Chase (Europe) disc to build the game.");
    }
    std::puts("progress 0.01 Preparing the setup files");
    std::fflush(stdout);
    ensure_support();
    HANDLE job = kill_on_close_job();
    auto pi = spawn(worker(image), support, GetStdHandle(STD_OUTPUT_HANDLE), job);
    DWORD code = wait(pi);
    if (job) CloseHandle(job);
    return int(code);
}

int play(const std::vector<std::wstring>& args) {
    if (!ready(region))
        throw std::runtime_error("Build the game from your Mega Man: Battle & Chase (Europe) disc before pressing Play.");
    std::vector<std::wstring> extra(args.begin() + 1, args.end());
    auto pi = spawn(game_args(false, extra), (region / kGameExe).parent_path(), nullptr, nullptr);
    return int(wait(pi));
}

// ---- The window ------------------------------------------------------------------------------------------------

enum { kChoose = 101, kPlay = 102, kLog = 103, kFolder = 104, kTimer = 1 };
HWND window, status, bar, choose_button, play_button, log_button;
HANDLE child = nullptr, child_job = nullptr;
fs::path log_path;
std::streamoff log_seen = 0;
std::string log_rest, last_error;

std::wstring widen(const std::string& text) {
    int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), n);
    return out;
}

void show(const std::wstring& text) { SetWindowTextW(status, text.c_str()); }

void refresh() {
    bool building = child != nullptr, built = ready(region);
    EnableWindow(choose_button, !building);
    EnableWindow(play_button, !building && built);
    EnableWindow(log_button, fs::is_regular_file(logs / L"setup.log"));
    SetWindowTextW(choose_button, built ? L"Rebuild from disc…" : L"Choose disc…");
    ShowWindow(bar, building ? SW_SHOW : SW_HIDE);   // only a build has progress to show
    if (!building) {
        SendMessageW(bar, PBM_SETPOS, 0, 0);
        show(built ? L"Ready. Press Play." :
             L"Choose the image of your Mega Man: Battle & Chase (Europe) disc: its .cue with the .bin beside it, "
             L"or a .chd. The launcher downloads its build tools (210 MB) and builds the game on this PC.");
    }
}

void read_log(bool final) {
    std::ifstream file(log_path, std::ios::binary);
    if (!file) return;
    file.seekg(log_seen);
    std::string chunk((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    log_seen += std::streamoff(chunk.size());
    log_rest += chunk;
    size_t at;
    while ((at = log_rest.find('\n')) != std::string::npos || (final && !log_rest.empty())) {
        std::string line = log_rest.substr(0, at == std::string::npos ? log_rest.size() : at);
        log_rest.erase(0, at == std::string::npos ? log_rest.size() : at + 1);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.starts_with("progress ")) {
            auto space = line.find(' ', 9);
            double fraction = std::atof(line.substr(9, space - 9).c_str());
            SendMessageW(bar, PBM_SETPOS, WPARAM(fraction * 1000), 0);
            if (space != std::string::npos) show(widen(line.substr(space + 1)) + L"…");
        } else if (line.starts_with("error ")) {
            last_error = line.substr(6);
        }
    }
}

void start_build(const fs::path& image) {
    ensure_support();
    fs::create_directories(logs);
    log_path = logs / L"setup.log";
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE log = CreateFileW(log_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (log == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot write the setup log in the Data folder.");
    child_job = kill_on_close_job();
    try {
        auto pi = spawn(worker(image), support, log, child_job);
        child = pi.hProcess;
    } catch (...) {
        CloseHandle(log);
        throw;
    }
    CloseHandle(log);
    log_seen = 0;
    log_rest.clear();
    last_error.clear();
    SendMessageW(bar, PBM_SETPOS, 0, 0);
    show(L"Starting the setup…");
    SetTimer(window, kTimer, 400, nullptr);
    refresh();
}

void poll() {
    read_log(false);
    if (!child || WaitForSingleObject(child, 0) == WAIT_TIMEOUT) return;
    DWORD code = 1;
    GetExitCodeProcess(child, &code);
    CloseHandle(child);
    child = nullptr;
    if (child_job) { CloseHandle(child_job); child_job = nullptr; }
    KillTimer(window, kTimer);
    read_log(true);
    refresh();
    if (code != 0)
        show(L"The setup stopped: " + (last_error.empty() ? std::wstring(L"see the log.") : widen(last_error)));
}

fs::path pick_disc() {
    wchar_t path[32768] = L"";
    OPENFILENAMEW dlg{sizeof(dlg)};
    dlg.hwndOwner = window;
    dlg.lpstrFilter = L"Disc image (.cue, .chd)\0*.cue;*.chd\0All files\0*.*\0";
    dlg.lpstrFile = path;
    dlg.nMaxFile = 32768;
    dlg.lpstrTitle = L"Your Mega Man: Battle & Chase (Europe) disc image";
    dlg.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
    return GetOpenFileNameW(&dlg) ? fs::path(path) : fs::path{};
}

void fail(const std::exception& e) {
    MessageBoxW(window, widen(e.what()).c_str(), kApp, MB_OK | MB_ICONERROR);
}

LRESULT CALLBACK proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    try {
        switch (msg) {
        case WM_COMMAND:
            switch (LOWORD(wp)) {
            case kChoose:
                if (auto image = pick_disc(); !image.empty()) start_build(image);
                return 0;
            case kPlay: {
                auto pi = spawn(game_args(true, {}), (region / kGameExe).parent_path(), nullptr, nullptr);
                CloseHandle(pi.hProcess);
                DestroyWindow(hwnd);
                return 0;
            }
            case kLog:
                ShellExecuteW(hwnd, L"open", (logs / L"setup.log").c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                return 0;
            case kFolder:
                fs::create_directories(data);
                ShellExecuteW(hwnd, L"open", data.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                return 0;
            }
            break;
        case WM_TIMER:
            poll();
            return 0;
        case WM_CTLCOLORSTATIC:   // text on the window's own background, not the dialog grey
            SetBkMode(HDC(wp), TRANSPARENT);
            return LRESULT(GetSysColorBrush(COLOR_WINDOW));
        case WM_CLOSE:
            if (child && MessageBoxW(hwnd, L"Stop the setup? The build is lost and starts again next time.", kApp,
                                     MB_YESNO | MB_ICONQUESTION) != IDYES)
                return 0;
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (child_job) CloseHandle(child_job);   // ends the setup with the window
            PostQuitMessage(0);
            return 0;
        }
    } catch (const std::exception& e) {
        fail(e);
        refresh();
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

int run_window(HINSTANCE instance, int show_cmd, const fs::path& image) {
    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_PROGRESS_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    WNDCLASSW wc{};
    wc.lpfnWndProc = proc;
    wc.hInstance = instance;
    wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = HBRUSH(COLOR_WINDOW + 1);
    wc.lpszClassName = L"MMBCRecompLauncher";
    RegisterClassW(&wc);
    UINT dpi = GetDpiForSystem();
    auto px = [dpi](int v) { return MulDiv(v, int(dpi), 96); };
    RECT rect{0, 0, px(560), px(200)};
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    AdjustWindowRect(&rect, style, FALSE);
    window = CreateWindowW(wc.lpszClassName, kApp, style, CW_USEDEFAULT, CW_USEDEFAULT,
                           rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, instance, nullptr);
    NONCLIENTMETRICSW metrics{sizeof(metrics)};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(metrics), &metrics, 0, dpi);
    HFONT font = CreateFontIndirectW(&metrics.lfMessageFont);
    metrics.lfMessageFont.lfHeight = MulDiv(metrics.lfMessageFont.lfHeight, 3, 2);
    metrics.lfMessageFont.lfWeight = FW_SEMIBOLD;
    HFONT heading = CreateFontIndirectW(&metrics.lfMessageFont);
    auto make = [&](const wchar_t* cls, const wchar_t* text, DWORD extra, int x, int y, int w, int h, int id, HFONT f) {
        HWND hwnd = CreateWindowW(cls, text, WS_CHILD | WS_VISIBLE | extra, px(x), px(y), px(w), px(h), window,
                                  HMENU(INT_PTR(id)), instance, nullptr);
        SendMessageW(hwnd, WM_SETFONT, WPARAM(f), TRUE);
        return hwnd;
    };
    make(L"STATIC", kApp, SS_NOPREFIX, 20, 14, 520, 28, 0, heading);   // no mnemonics: the title has an "&"
    status = make(L"STATIC", L"", SS_NOPREFIX, 20, 48, 520, 52, 0, font);
    bar = make(PROGRESS_CLASSW, L"", 0, 20, 104, 520, 16, 0, font);
    SendMessageW(bar, PBM_SETRANGE32, 0, 1000);
    choose_button = make(L"BUTTON", L"Choose disc…", BS_PUSHBUTTON, 20, 144, 150, 32, kChoose, font);
    play_button = make(L"BUTTON", L"Play", BS_DEFPUSHBUTTON, 180, 144, 110, 32, kPlay, font);
    log_button = make(L"BUTTON", L"Open log", BS_PUSHBUTTON, 300, 144, 110, 32, kLog, font);
    make(L"BUTTON", L"Open folder", BS_PUSHBUTTON, 420, 144, 120, 32, kFolder, font);
    refresh();
    ShowWindow(window, show_cmd);
    if (!image.empty()) {   // a disc image dropped on the launcher: build from it straight away
        try {
            start_build(image);
        } catch (const std::exception& e) {
            fail(e);
            refresh();
        }
    }
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(window, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    return 0;
}
}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show_cmd) {
    // A launcher started from a console (or by RecompLauncher with pipes) writes there.
    if (AttachConsole(ATTACH_PARENT_PROCESS) && GetFileType(GetStdHandle(STD_OUTPUT_HANDLE)) == FILE_TYPE_UNKNOWN) {
        std::freopen("CONOUT$", "w", stdout);
        std::freopen("CONOUT$", "w", stderr);
    }
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args(argv + 1, argv + argc);
    LocalFree(argv);
    try {
        locate();
        if (!args.empty() && args[0] == L"--version") {
            std::printf("%ls %ls (source %ls)\n", kApp, MMBC_VERSION, MMBC_SUPPORT_SHA);
            return 0;
        }
        if (!args.empty() && args[0] == L"--prepare-content") return prepare_content(args);
        if (!args.empty() && args[0] == L"--play") return play(args);
        if (args.size() == 1 && !args[0].starts_with(L"--") && fs::is_regular_file(args[0]))
            return run_window(instance, show_cmd, args[0]);
        if (!args.empty())
            throw std::runtime_error("Use --prepare-content --game=PATH, --play, --version or a disc image.");
        return run_window(instance, show_cmd, {});
    } catch (const std::exception& e) {
        if (!args.empty()) {
            std::printf("error %s\n", e.what());
            std::fflush(stdout);
        } else {
            MessageBoxW(nullptr, widen(e.what()).c_str(), kApp, MB_OK | MB_ICONERROR);
        }
        return 1;
    }
}
