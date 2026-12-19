// Public Windows launcher. The game is built on this PC from the player's own disc image.
// Where it keeps what, the settings, the commands and the builds come from core/ and the game's profile; this file is
// the window and what only Windows does.
#define WIN32_LEAN_AND_MEAN
#include "LauncherView.h"
#include "game.h"
#include "game_commands.h"
#include "game_settings.h"
#include "WindowsBundle.h"
#include "WindowsInstall.h"
#include "WindowsUpdates.h"
#include "channel.h"
#include "../core/build.h"
#include "../core/command.h"
#include "../core/layout.h"
#include "../core/move.h"
#include "../core/settings.h"
#include "../core/toml.h"
#include "../core/zip.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <commdlg.h>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <shellapi.h>
#include <shlobj.h>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <vector>
#include <windows.h>

namespace fs = std::filesystem;
namespace view = launcher_view;
using view::Page;
namespace {
constexpr auto app_name = GAME_APP_W;
const std::span<const core::Setting> table(game::settings);

core::Facts facts;
core::Layout layout;
fs::path source, data, user, root, region, previous, log_path, previous_installations, pending_disc;
bool portable, standalone, managed;
HWND main_window, status, action, log_button, rebuild, choose_disc, check_update;
HWND keys_button, saves_button, rebuild_game;
// A setting's list on its page: the setting (its place in game::settings) and the value of each item.
struct Field {
    HWND box;
    size_t setting;
    std::vector<std::string> values;
};
std::vector<Field> fields;
HWND change_folder, alternate_disc, automatic_updates;
HWND display_hint, picture_hint, game_hint, controls_hint;
HMENU options;
HANDLE child = nullptr, setup_job = nullptr;
bool preparing = false;
// Set while an approved launcher update installs, so nothing else starts.
bool reserved = false;
std::streamoff log_seen = 0;
core::Progress progress;

std::wstring env(const wchar_t* key) {
    DWORD size = GetEnvironmentVariableW(key, nullptr, 0);
    if (!size) return {};
    std::wstring value(size, L'\0');
    DWORD used = GetEnvironmentVariableW(key, value.data(), size);
    value.resize(used);
    return value;
}
// Text between core (UTF-8) and Windows (UTF-16).
std::string utf8(const std::wstring& text) {
    int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n, nullptr, nullptr);
    return out;
}
std::string utf8(const fs::path& path) { return utf8(path.wstring()); }
std::wstring wide(std::string_view text) {
    int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), out.data(), n);
    return out;
}
std::vector<std::wstring> wide(const std::vector<std::string>& items) {
    std::vector<std::wstring> out;
    for (const auto& item : items) out.push_back(wide(item));
    return out;
}

core::ReadyRule ready_rule() {
    return {game::commands::ready_line, game::commands::ready_prefix, game::commands::ready_files_windows};
}
bool ready(const fs::path& build) { return !build.empty() && core::ready(build, ready_rule()); }
fs::path playable() { return ready(region) ? region : fs::path{}; }
using bundle::quote;

// The values every command and the environment take.
core::Context context() {
    core::Context c;
    wchar_t system[MAX_PATH];
    UINT length = GetSystemDirectoryW(system, MAX_PATH);
    if (length && length < MAX_PATH) c.values["system32"] = utf8(std::wstring(system, length));
    for (auto [name, path] : {std::pair{"source", &source}, {"root", &root}, {"region", &region}, {"user", &user}, {"local", &data},
                              {"tools", &layout.tools}, {"installations", &layout.installations}})
        c.values[name] = utf8(*path);
    if (!previous.empty()) {
        c.values["previous"] = utf8(previous);
        c.flags.insert("previous");
    }
    if (managed) c.flags.insert("managed");
    if (env(GAME_ENV_W L"_NO_AUDIO") == L"1") c.flags.insert("no_audio");
    return c;
}
// The game compiles vector programs it meets for the first time while it runs, with the compiler that built it: the
// environment is set again before each start, so a build made just now is found.
void environment() {
    auto c = context();
    for (const auto& v : game::commands::environment_windows) {
        if (!v.flag.empty() && !c.flags.count(v.flag)) continue;
        auto value = core::fill(v.value, c);
        if (v.file && !fs::is_regular_file(fs::path(wide(value)))) continue;
        if (!SetEnvironmentVariableW(wide(core::fill(v.name, c)).c_str(), wide(value).c_str()))
            throw std::runtime_error("Cannot set the game's environment.");
    }
}

void paths() {
    facts = {};
    facts.windows = true;
    facts.program = bundle::executable();
    facts.app = GAME_APP;
    facts.id = GAME_ID;
    facts.support = utf8(std::wstring(LAUNCHER_SUPPORT_SHA).substr(0, 16));
    facts.build = std::to_string(LAUNCHER_BUILD_NUMBER);
    const auto& account = install::account();
    facts.local_appdata = account.local;
    facts.roaming_appdata = account.roaming;
    facts.programs = account.programs;
    fs::path library_data = env(L"RECOMPLAUNCHER_DATA");
    facts.managed = env(L"RECOMPLAUNCHER") == L"1" || !library_data.empty();
    facts.managed_data = library_data;
    facts.test_data = env(GAME_ENV_W L"_DATA");
    facts.legacy_tools = game::commands::legacy_linux_tools;
    // For tests, as before version 2: the builds' folder, whose parent holds the rest.
    fs::path installations = env(GAME_ENV_W L"_INSTALL_ROOT");
    if (!installations.empty() && !facts.managed) facts.test_data = fs::absolute(installations).parent_path();
    layout = core::decide(facts);
    if (!installations.empty() && !facts.managed) layout.installations = fs::absolute(installations);
    managed = layout.mode == core::Mode::Managed;
    standalone = layout.mode == core::Mode::Standalone;
    portable = layout.mode != core::Mode::Standard;
    source = layout.source;
    data = layout.local;
    user = layout.user;
    previous_installations.clear();
    if (layout.mode == core::Mode::Standard) {
        // installed.txt names the builds' folder of an installation that was moved elsewhere.
        std::string prior;
        std::getline(std::ifstream(layout.program_dir / core::standard_marker), prior);
        while (!prior.empty() && (prior.back() == '\r' || prior.back() == ' ')) prior.pop_back();
        if (!prior.empty()) previous_installations = wide(prior);
        if (!previous_installations.is_absolute()) previous_installations.clear();
    }
    root = standalone ? fs::path{} : fs::absolute(layout.installations) / LAUNCHER_RUNTIME_ID;
    region = standalone ? fs::path{} : root / wide(game::commands::region);
    if (!standalone) environment();
    updates::set_location(portable, layout.updater, source / L"WinSparkle.dll", managed);
    // The last setup's log: in the logs folder, or in the build's folder where launchers before version 2 wrote it.
    log_path.clear();
    if (!standalone)
        for (const auto& log : {layout.logs / L"setup.log", root / L"setup.log"})
            if (fs::is_regular_file(log)) { log_path = log; break; }
}

void find_previous(const fs::path& base, fs::path& found) {
    std::error_code ec;
    if (base.empty() || !fs::is_directory(base, ec)) return;
    auto candidate = core::previous_build(base, root, game::commands::region, ready_rule());
    if (!candidate.empty() && (found.empty() || fs::last_write_time(candidate / L"ready", ec) > fs::last_write_time(found / L"ready", ec)))
        found = candidate;
}

// The embedded files (resource 201, a ZIP): the setup worker and the game's sources, the player's documents, the notices
// and the updater. Each release unpacks them once into its own folder (source), whole or not at all.
std::string_view resource(int id) {
    HMODULE app = GetModuleHandleW(nullptr);
    HRSRC res = FindResourceW(app, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10));
    DWORD size = res ? SizeofResource(app, res) : 0;
    auto bytes = res ? static_cast<const char*>(LockResource(LoadResource(app, res))) : nullptr;
    if (!bytes || !size) throw std::runtime_error("This launcher is missing its embedded setup files.");
    return {bytes, size};
}
bool have_support() {
    if (source.empty()) return false;
    std::string digest;
    std::getline(std::ifstream(source / L"unpacked.txt"), digest);
    return wide(digest) == LAUNCHER_SUPPORT_SHA && fs::is_regular_file(source / L"scripts/prepare_windows.ps1");
}
void unpack_support() {
    fs::create_directories(source.parent_path());
    auto temp = source.parent_path() / (L".unpacking-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    fs::remove_all(temp, ec);
    try {
        core::zip::unpack(resource(201), temp);
        std::ofstream(temp / L"unpacked.txt", std::ios::binary) << utf8(std::wstring(LAUNCHER_SUPPORT_SHA)) << "\n";
        if (fs::exists(source, ec)) core::retire(source);
        fs::rename(temp, source);
    } catch (const core::zip::Damaged&) {
        fs::remove_all(temp, ec);
        throw std::runtime_error("This launcher's embedded files are damaged. Download it again.");
    } catch (const fs::filesystem_error&) {
        fs::remove_all(temp, ec);
        if (have_support()) return;  // another launcher of this release unpacked them at the same time
        throw std::runtime_error("Windows could not unpack the launcher's files. Check that the folder is writable.");
    }
}

// Before anything reads the player's files: an earlier layout's are moved to this one (core/move.h). False when something
// holds a file: the player is told what to close.
bool move_layout(bool interactive) {
    if (layout.mode == core::Mode::Standalone || layout.mode == core::Mode::Managed) return true;
    core::PlayerFiles files;
    for (auto name : game::commands::player_files) files.names.emplace_back(name);
    auto plan = core::plan(layout, facts, files);
    const auto journal = layout.local / L"moving.journal";
    std::error_code ec;
    if (plan.steps.empty() && !fs::exists(journal, ec)) return true;
    try {
        core::run(plan, journal, layout.logs / L"moved.log");
    } catch (const core::Busy& busy) {
        auto text = L"Your " GAME_APP_W L" files are moving to their new place, and Windows reports this one in use:\n\n" +
            busy.path.wstring() + L"\n\nClose the game and any window showing that folder, then open the launcher again. "
            L"Nothing is lost: the move goes on from where it stopped.";
        if (interactive) MessageBoxW(nullptr, text.c_str(), app_name, MB_ICONWARNING);
        else std::fprintf(stderr, "%s\n", utf8(text).c_str());
        return false;
    }
    if (!plan.told.empty() && interactive) {
        std::string text;
        for (const auto& line : plan.told) text += line + "\n";
        MessageBoxW(nullptr, wide(text).c_str(), app_name, MB_ICONINFORMATION);
    }
    return true;
}

// Installing from a downloaded launcher, or into a folder the player chooses again: the installation dialog, then the
// installed launcher opens (with the disc that was chosen) unless it is this one.
bool install_location(const fs::path& disc = {}, bool interactive = true, bool choose_again = false) {
    if (!choose_again && !standalone) {
        if (!have_support()) unpack_support();
        return true;
    }
    if (managed) return false;
    fs::path exe;
    if (!interactive) {
        exe = install::portable(layout.program_dir);  // --prepare on a downloaded launcher: Portable, where it is
    } else {
        auto registered = install::registered();
        auto choice = install::ask(main_window, L"Standard", registered.build ? registered.root : install::default_root());
        if (!choice) return false;
        exe = choice->portable ? install::portable(choice->folder) : install::standard(choice->folder);
    }
    if (interactive && !fs::equivalent(exe.parent_path(), layout.program_dir)) {
        bundle::open_launcher(exe, disc);
        DestroyWindow(main_window);
        return false;
    }
    // Installed where it is (Portable beside it): this launcher goes on as that installation.
    paths();
    if (!move_layout(interactive)) return false;
    if (!have_support()) unpack_support();
    return true;
}

void open_text(HWND owner, const fs::path& path) {
    if (reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", path.c_str(), nullptr, nullptr, SW_SHOW)) > 32) return;
    wchar_t system[MAX_PATH];
    UINT length = GetSystemDirectoryW(system, MAX_PATH);
    if (length && length < MAX_PATH) {
        fs::path editor = fs::path(system) / L"notepad.exe";
        if (reinterpret_cast<INT_PTR>(ShellExecuteW(owner, L"open", editor.c_str(),
                quote(path.wstring()).c_str(), nullptr, SW_SHOW)) > 32) return;
    }
    throw std::runtime_error("Windows could not open the text file. Install Notepad or choose a default text editor.");
}

fs::path choose(HWND owner, const wchar_t* title, const wchar_t* filter) {
    wchar_t path[32768]{};
    OPENFILENAMEW dlg{};
    dlg.lStructSize = sizeof(dlg);
    dlg.hwndOwner = owner;
    dlg.lpstrTitle = title;
    dlg.lpstrFilter = filter;
    dlg.lpstrFile = path;
    dlg.nMaxFile = 32768;
    dlg.Flags = OFN_EXPLORER | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (portable) dlg.Flags |= OFN_DONTADDTORECENT;
    return GetOpenFileNameW(&dlg) ? fs::path(path) : fs::path{};
}

// The setup worker: checks the disc image, fetches the build tools and builds the game below `root`.
// `reuse` builds from the disc image that the installation in `input` kept.
std::vector<std::wstring> setup(const fs::path& input, bool reuse = false) {
    if (!have_support()) install_location({}, false);
    auto c = context();
    c.values["input"] = utf8(fs::absolute(input));
    if (ready(region)) c.flags.insert("built");
    if (reuse) c.flags.insert("reuse");
    return wide(core::expand(game::commands::setup_windows, c));
}

void write_setting(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    auto temp = path;
    temp += L"." + std::to_wstring(GetCurrentProcessId()) + L".tmp";
    std::ofstream stream(temp, std::ios::binary | std::ios::trunc);
    stream << text;
    stream.close();
    DWORD failure = stream ? ERROR_SUCCESS : ERROR_WRITE_FAULT;
    if (stream) {
        for (int i = 0; i < 6; ++i) {
            if (MoveFileExW(temp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return;
            failure = GetLastError();
            if (failure != ERROR_SHARING_VIOLATION && failure != ERROR_ACCESS_DENIED) break;
            Sleep(20);
        }
    }
    if (failure != ERROR_SUCCESS) {
        std::error_code ec;
        fs::remove(temp, ec);
        throw std::system_error(failure, std::system_category(), "Windows could not save the setting to the game folder");
    }
}

// The game's own settings file (keys.ini): its quick menu (F1) writes the same lines. The launcher changes single lines
// and leaves the rest, comments included, as it is. launcher.ini holds what the launcher gives the game when it starts.
// A game that keeps its settings in its build (settings_in_build) has them in its own TOML files (game::commands::files).
fs::path keys_file() { return wide(core::fill(game::commands::keys_file, context())); }
fs::path launcher_file() { return user / L"launcher.ini"; }
fs::path file_path(const game::commands::File& f) { return wide(core::fill(f.path, context())); }
constexpr bool kept_in(core::Store store) {
    for (const auto& s : game::settings)
        if (s.store == store) return true;
    return false;
}
// The settings wait for the build when the build holds them, and otherwise for an installation.
bool settings_locked() { return game::commands::settings_in_build ? !ready(region) : standalone; }
std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
// A first start picks the resolution that fills this PC's screen, and made pictures only on a screen that refreshes
// at one of the offered rates (core::defaults).
core::Screen screen() {
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (!EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode)) return {};
    return {static_cast<int>(mode.dmPelsWidth), static_cast<int>(mode.dmPelsHeight), static_cast<int>(mode.dmDisplayFrequency)};
}
core::Values plain() { return core::defaults(table, {}, game::picture_lines); }
core::Values automatic() { return core::defaults(table, screen(), game::picture_lines, game::scale_least, game::scale_most); }
core::Values parse(const std::string& keys) { return core::read(table, keys, read_file(launcher_file()), plain()); }
// The game writes its default keys.ini only when there is none, so the launcher starts the file from the same text.
std::string keys_text() {
    auto text = read_file(keys_file());
    if (!text.empty()) return text;
    text = read_file(source / wide(game::commands::keys_template));
    if (text.empty()) throw std::runtime_error("The launcher files are incomplete. Open the launcher again to restore them.");
    text = core::write_keys(table, text, parse(text), automatic());
    write_setting(keys_file(), text);
    return text;
}
// The game's TOML files as they are, or as a missing one starts. One the console makes (create) is written once the game
// is built, with the values picked for this screen (Automatic), as the game would start it.
core::Texts file_texts() {
    core::Texts texts;
    for (const auto& f : game::commands::files) {
        auto text = read_file(file_path(f));
        texts[std::string(f.name)] = text.empty() ? std::string(f.text) : text;
    }
    return texts;
}
void make_files() {
    if (game::commands::settings_in_build && !ready(region)) return;
    std::error_code ec;
    const auto values = automatic();
    for (const auto& f : game::commands::files) {
        if (!f.create || fs::exists(file_path(f), ec)) continue;
        std::string text(f.text);
        for (size_t i = 0; i < table.size(); ++i)
            if (table[i].store == core::Store::File && table[i].file == f.name && table[i].automatic != core::Automatic::None)
                text = core::toml::set(text, table[i].key, core::literal_of(table[i], values.value[i]));
        write_setting(file_path(f), text);
    }
}
core::Values current_settings() {
    if (game::commands::settings_in_build && !ready(region)) return plain();
    make_files();
    auto texts = file_texts();
    auto keys = read_file(keys_file());
    texts["keys"] = keys;
    texts["launcher"] = read_file(launcher_file());
    return core::read(table, texts, keys.empty() && kept_in(core::Store::Keys) ? automatic() : plain());
}
// The File settings as wanted: every file of the game written when one of them changed (each as the runtime writes it).
void save_files(const core::Values& wanted) {
    make_files();
    auto texts = file_texts();
    auto was = core::read(table, texts, plain());
    bool changed = false;
    for (size_t i = 0; i < table.size(); ++i)
        if (table[i].store == core::Store::File && wanted.value[i] != was.value[i]) changed = true;
    if (!changed) return;
    auto out = core::write(table, texts, was, wanted);
    for (const auto& f : game::commands::files) {
        auto text = core::toml_normal(out[std::string(f.name)]);
        if (text != read_file(file_path(f))) write_setting(file_path(f), text);
    }
}
// The settings as wanted written where each is kept: keys.ini lines that changed, launcher.ini, and the game's files.
void save_settings(const core::Values& wanted) {
    if (kept_in(core::Store::Keys) || kept_in(core::Store::Launcher)) {
        auto text = keys_text();
        auto was = parse(text);
        bool keys = false, launcher = false;
        for (size_t i = 0; i < table.size(); ++i)
            if (wanted.value[i] != was.value[i] && table[i].store != core::Store::File)
                (table[i].store == core::Store::Keys ? keys : launcher) = true;
        if (keys) write_setting(keys_file(), core::write_keys(table, text, was, wanted));
        if (launcher) write_setting(launcher_file(), core::write_launcher(table, read_file(launcher_file()), wanted, true));
    }
    if (kept_in(core::Store::File)) save_files(wanted);
}
// Folders an earlier release named otherwise take their new names; then the folders the game expects are made.
void player_folders() {
    std::error_code ec;
    for (const auto& r : game::commands::renamed)
        if (!fs::exists(user / wide(r.to), ec) && fs::is_directory(user / wide(r.from), ec)) fs::rename(user / wide(r.from), user / wide(r.to), ec);
    for (auto folder : game::commands::folders_made) fs::create_directories(user / wide(folder));
}

std::vector<std::string> extra_arguments() {
    // For tests: more arguments for the game, separated by spaces (--frames 600 ends a PlayStation 2 game's run by itself).
    std::vector<std::string> out;
    std::istringstream words(utf8(env(GAME_ENV_W L"_GAME_ARGS")));
    for (std::string word; words >> word;) out.push_back(word);
    return out;
}
std::vector<std::wstring> game_command(bool verify, const core::Values* run = nullptr) {
    auto selected = playable();
    if (selected.empty()) throw std::runtime_error("Choose the image of your " GAME_DISC " disc to complete setup first.");
    auto c = context();
    c.values["region"] = utf8(selected);
    if (!verify) {
        player_folders();
        if (kept_in(core::Store::Keys)) keys_text();
        make_files();
    }
    c.lists["settings"] = core::game_arguments(table, run ? *run : current_settings());
    c.lists["extra"] = extra_arguments();
    return wide(verify ? core::expand(game::commands::verify_windows, c) : core::expand(game::commands::play_windows, c));
}
fs::path game_folder(bool verify) {
    auto c = context();
    c.values["region"] = utf8(playable());
    return wide(core::fill(verify ? game::commands::verify_folder : game::commands::play_folder, c));
}

void start(const std::vector<std::wstring>& args, bool install, bool verify = false, const wchar_t* run_log = L"play.log") {
    updates::cancel();
    environment();
    auto logs = layout.logs;
    fs::create_directories(logs);
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    // One setup at a time in an installation, refused before it touches the running one's log: the worker inherits the
    // lock's handle and holds it until it ends.
    HANDLE lock = INVALID_HANDLE_VALUE;
    if (install) {
        lock = CreateFileW((logs / L"setup.lock").c_str(), GENERIC_WRITE, 0, &sa, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (lock == INVALID_HANDLE_VALUE && GetLastError() == ERROR_SHARING_VIOLATION)
            throw std::runtime_error("Another setup is building this installation. Wait for it to finish.");
        fs::create_directories(root);  // a build was tried for this version (WM_APP + 1)
    }
    log_path = logs / (install ? L"setup.log" : verify ? L"verify.log" : run_log);
    HANDLE log = CreateFileW(log_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (log == INVALID_HANDLE_VALUE) {
        if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);
        throw std::runtime_error("Cannot write the log in the game data folder.");
    }
    HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = input;
    si.hStdOutput = si.hStdError = log;
    std::wstring line;
    for (const auto& arg : args) { if (!line.empty()) line += L' '; line += quote(arg); }
    PROCESS_INFORMATION pi{};
    auto working = install ? source : game_folder(verify);
    if (working.empty() || !fs::is_directory(working)) working = source;
    BOOL ok = CreateProcessW(args[0].c_str(), line.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, working.c_str(), &si, &pi);
    CloseHandle(log);
    if (lock != INVALID_HANDLE_VALUE) CloseHandle(lock);  // (the worker's copy keeps it)
    if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
    if (!ok) throw std::runtime_error("Windows could not start the program. Check the selected game folder and its log.");
    if (install) {
        setup_job = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!setup_job || !SetInformationJobObject(setup_job, JobObjectExtendedLimitInformation, &limits, sizeof(limits))
            || !AssignProcessToJobObject(setup_job, pi.hProcess)) {
            TerminateProcess(pi.hProcess, 1);
            CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
            if (setup_job) CloseHandle(setup_job);
            setup_job = nullptr;
            throw std::runtime_error("Windows could not start a cancellable setup process.");
        }
    }
    child = pi.hProcess;
    preparing = install;
    log_seen = 0;
    progress = {};
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
}

DWORD finish() {
    DWORD code = 1;
    GetExitCodeProcess(child, &code);
    CloseHandle(child);
    child = nullptr;
    if (setup_job) { CloseHandle(setup_job); setup_job = nullptr; }
    return code;
}

// RecompLauncher captures the prepare process's standard output and tracks Play until exit.
void prune();
// RecompLauncher's setup step. Once this version's build is ready, the builds of earlier versions go (prune), keeping
// the newest of them, as a Portable installation does.
int managed_prepare(const std::vector<std::wstring>& args) {
    fs::path image;
    if (args.size() == 2 && args[1].starts_with(L"--game=")) image = args[1].substr(7);
    else if (args.size() != 1) throw std::runtime_error("Use --prepare-content --game=PATH.");
    if (image.empty() && ready(region)) {
        std::puts("progress 1 Already built");
        std::fflush(stdout);
        prune();
        return 0;
    }
    // Without the image the build starts again from the copy an installation kept.
    auto retained = fs::is_regular_file(fs::path(wide(core::fill(game::commands::kept_disc, context())))) ? region : previous;
    if (image.empty() && retained.empty()) throw std::runtime_error("Select the image of your " GAME_DISC " disc (" GAME_SERIAL ") to build.");
    std::puts("progress 0.01 Preparing the launcher files");
    std::fflush(stdout);
    start(setup(image.empty() ? retained : image, image.empty()), true);
    std::ifstream log(log_path, std::ios::binary);
    if (!log) throw std::runtime_error("Could not read the setup log.");
    char buffer[8192];
    DWORD state;
    do {
        state = WaitForSingleObject(child, 200);
        log.clear();
        while (log.read(buffer, sizeof(buffer)) || log.gcount()) {
            std::fwrite(buffer, 1, log.gcount(), stdout);
        }
        std::fflush(stdout);
    } while (state == WAIT_TIMEOUT);
    if (state != WAIT_OBJECT_0) throw std::runtime_error("Could not wait for disc setup.");
    DWORD code = finish();
    if (!code) prune();
    return int(code);
}

int setting_index(std::string_view name) {
    for (size_t i = 0; i < table.size(); ++i)
        if (table[i].name == name) return static_cast<int>(i);
    return -1;
}
int managed_play(const std::vector<std::wstring>& args) {
    if (!ready(region)) throw std::runtime_error("Set up your " GAME_DISC " disc before pressing Play.");
    if (!have_support()) install_location({}, false);
    if (kept_in(core::Store::Keys)) keys_text();
    auto was = current_settings();
    auto kept = was, run = was;
    const bool big_picture = env(L"RECOMPLAUNCHER_MODE") == L"bigpicture";
    // The window as RecompLauncher's mode wants it, for this run; launcher.ini's choice is the launcher's own window's.
    // (A game that keeps its window in its own files: Big Picture makes it fullscreen for the run.)
    if (int window = setting_index("window"); window >= 0 && game::commands::window_by_mode)
        run.value[window] = big_picture ? "1" : "0";
    std::vector<std::string> words, ignored;
    if (big_picture && !game::commands::window_by_mode) words.push_back("--fullscreen");
    for (size_t i = 1; i < args.size(); ++i) {
        std::string word;
        for (wchar_t c : args[i]) word += c < 128 ? static_cast<char>(c) : '?';
        words.push_back(word);
    }
    if (!core::apply_play(table, words, kept, run, false, ignored).empty())
        throw std::runtime_error("Unsupported Play option. Review your RecompLauncher launch options.");
    // A File setting for this run only is written with the rest, and put back after the game unless its menu changed it.
    auto written = kept;
    std::vector<size_t> for_run;
    for (size_t i = 0; i < table.size(); ++i)
        if (table[i].store == core::Store::File && run.value[i] != kept.value[i]) {
            written.value[i] = run.value[i];
            for_run.push_back(i);
        }
    if (written != was) save_settings(written);
    start(game_command(false, &run), false);
    WaitForSingleObject(child, INFINITE);
    auto code = int(finish());
    if (!for_run.empty()) {
        auto after = current_settings();
        bool back = false;
        for (size_t i : for_run)
            if (after.value[i] == run.value[i]) { after.value[i] = kept.value[i]; back = true; }
        if (back) save_settings(after);
    }
    return code;
}

bool open(const fs::path& exe) {
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, nullptr, SW_SHOW)) > 32;
}

// An older launcher opened by hand hands over to the newest Standard installation.
bool open_installed_version() {
    auto installed = install::registered();
    return installed.build > LAUNCHER_BUILD_NUMBER && open(installed.exe);
}

// A downloaded launcher opened by hand, with a Standard installation on this PC, opens that installation instead of
// offering a new one: at once if it is this version or newer, after asking if it is older (the update installs this
// launcher beside it, which then builds the game again from the disc image the installation kept). No, or an
// installation this account no longer has, leaves the choice of a new or portable installation.
bool hand_over_to_installation() {
    auto installed = install::registered();
    if (!installed.build) return false;
    if (installed.build >= LAUNCHER_BUILD_NUMBER) return open(installed.exe);
    if (FindWindowW(bundle::window_class().c_str(), nullptr)) {
        MessageBoxW(nullptr, GAME_APP_W L" is open. Close it, then open this launcher again to update your installation.",
                    app_name, MB_ICONINFORMATION);
        return true;
    }
    auto question = std::wstring(L"An earlier version of " GAME_APP_W L" is installed on this PC, in\n") +
        installed.root.wstring() + L"\n\nUpdate it to " LAUNCHER_VERSION_W L"? Your saves and settings are kept. If this "
        L"version changes the game itself, it is built again once from the disc image your installation kept.\n\n"
        L"Choose No to set up a separate installation instead.";
    if (MessageBoxW(nullptr, question.c_str(), app_name, MB_YESNO | MB_ICONQUESTION) != IDYES) return false;
    auto launcher = install::standard(installed.root);
    if (launcher.empty()) return false;
    bundle::open_launcher(launcher);
    return true;
}

// Which of these folder names a launcher has compiled in (in UTF-16, as the build id and the sources' digest are).
std::string named_in(const fs::path& exe, const std::vector<std::string>& names) {
    auto bytes = read_file(exe);
    for (const auto& name : names) {
        std::string needle;
        for (char c : name) { needle += c; needle += '\0'; }
        if (bytes.find(needle) != std::string::npos) return name;
    }
    return {};
}
std::vector<std::string> folders_named(const fs::path& base) {
    std::vector<std::string> out;
    std::error_code ec;
    for (const auto& entry : fs::directory_iterator(base, ec)) {
        auto name = utf8(entry.path().filename());
        if (core::build_name(name) && entry.is_directory(ec)) out.push_back(name);
    }
    return out;
}

// Once the game is built, an installation keeps that build and the one before it, so the previous version still
// opens from its own launcher; older builds go, and in a Standard installation the launchers older than the previous
// version's (core::tidy). Each launcher has its build's folder name compiled in. Builds in an installation that was
// moved, a newer launcher's, and RecompLauncher's library are left alone.
std::vector<fs::path> prune_builds() {
    std::error_code ec;
    auto base = root.parent_path();
    std::vector<core::Launcher> launchers;
    int own = 0;
    if (layout.mode == core::Mode::Standard) {
        auto app = layout.program_dir;
        own = core::launcher_number(utf8(app.filename()));
        if (own) {
            auto builds = folders_named(base);
            for (const auto& entry : fs::directory_iterator(app.parent_path(), ec)) {
                int number = core::launcher_number(utf8(entry.path().filename()));
                auto exe = entry.path() / (std::wstring(app_name) + L".exe");
                if (!number || !fs::is_regular_file(exe, ec) || !fs::is_regular_file(entry.path() / core::standard_marker, ec)) continue;
                launchers.push_back({number, entry.path(), named_in(exe, builds)});
            }
        }
    }
    auto tidy = core::tidy(base, root, game::commands::region, ready_rule(), own, launchers);
    core::clear_leftovers(base);
    for (const auto& build : tidy.builds) core::retire(build);
    for (const auto& folder : tidy.launchers) core::retire(folder);
    std::vector<fs::path> kept;
    for (const auto& l : launchers)
        if (std::find(tidy.launchers.begin(), tidy.launchers.end(), l.folder) == tidy.launchers.end())
            kept.push_back(l.folder / (std::wstring(app_name) + L".exe"));
    return kept;
}
// Each release unpacks its files into a folder of its own (source); the others go, but a kept launcher's.
void prune_support(const std::vector<fs::path>& kept_launchers) {
    std::error_code ec;
    auto parent = source.parent_path();
    auto names = folders_named(parent);
    std::vector<std::string> keep{utf8(source.filename())};
    for (const auto& exe : kept_launchers)
        if (auto name = named_in(exe, names); !name.empty()) keep.push_back(name);
    core::clear_leftovers(parent);
    for (const auto& name : names)
        if (std::find(keep.begin(), keep.end(), name) == keep.end()) core::retire(parent / wide(name));
}
// Tidying never stops the launcher: what could not be removed now is left for the next time.
void prune() {
    if (standalone || !ready(region)) return;
    try {
        prune_support(prune_builds());
    } catch (...) {}
}

void item(HWND box, int value, const wchar_t* label) {
    LRESULT index = SendMessageW(box, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label));
    SendMessageW(box, CB_SETITEMDATA, index, value);
}
int index_of(HWND box, int value) {
    int count = static_cast<int>(SendMessageW(box, CB_GETCOUNT, 0, 0));
    for (int i = 0; i < count; ++i)
        if (static_cast<int>(SendMessageW(box, CB_GETITEMDATA, i, 0)) == value) return i;
    return -1;
}
int selected(HWND box) {
    return static_cast<int>(SendMessageW(box, CB_GETITEMDATA, SendMessageW(box, CB_GETCURSEL, 0, 0), 0));
}
// The lists show each setting's value; a number that is none of the choices is added to its list, as it is read.
void read_settings() {
    auto values = current_settings();
    for (auto& f : fields) {
        const auto& value = values.value[f.setting];
        auto at = std::find(f.values.begin(), f.values.end(), value);
        if (at == f.values.end()) {
            item(f.box, static_cast<int>(f.values.size()), wide(core::label_of(table[f.setting], value)).c_str());
            f.values.push_back(value);
            at = f.values.end() - 1;
        }
        SendMessageW(f.box, CB_SETCURSEL, index_of(f.box, static_cast<int>(at - f.values.begin())), 0);
    }
}
// A list changed. A launcher.ini setting is written alone (keys.ini is made only when one of its own changes); for a
// keys.ini setting, every keys.ini list is written where it differs from the file, as 1.1.0 did, and likewise for the
// game's own files.
void store_settings(const Field& changed) {
    auto values = current_settings();
    const auto store = table[changed.setting].store;
    if (store == core::Store::Launcher) {
        values.value[changed.setting] = changed.values[selected(changed.box)];
        write_setting(launcher_file(), core::write_launcher(table, read_file(launcher_file()), values, true));
        return;
    }
    for (const auto& f : fields)
        if (table[f.setting].store == store) values.value[f.setting] = f.values[selected(f.box)];
    save_settings(values);
    if (store == core::Store::File) read_settings();
}
const Field* field_of(HWND box) {
    for (const auto& f : fields)
        if (f.box == box) return &f;
    return nullptr;
}

void refresh(const wchar_t* message = nullptr) {
    bool current = ready(region);
    bool installed = current || !previous.empty();
    SetWindowTextW(status, message ? message : current ? GAME_TITLE_W L" is installed on this PC."
        : installed ? L"Use Update Game to build this version from your installed disc image."
        : standalone ? GAME_CHOOSE_W L" for a new installation, or use an existing Standard or Portable installation."
        : L"Click " GAME_CHOOSE_W L" to select " GAME_DISC_CHOICE_W L" " GAME_DISC_W L" disc (" GAME_SERIAL_W L").");
    bool idle = !child && !reserved;
    EnableWindow(action, current && idle);
    EnableWindow(choose_disc, idle && !current);
    EnableWindow(check_update, idle && !managed);
    if (managed) SetWindowTextW(check_update, L"Updated by RecompLauncher");
    SetWindowTextW(rebuild, standalone ? L"Use existing installation…" : L"Update Game");
    EnableWindow(change_folder, idle && !managed);
    EnableWindow(alternate_disc, idle && !current);
    EnableWindow(automatic_updates, idle && updates::configured());
    SendMessageW(automatic_updates, BM_SETCHECK, updates::automatic() ? BST_CHECKED : BST_UNCHECKED, 0);
    EnableWindow(rebuild, idle && !managed);
    EnableWindow(rebuild_game, (idle || game::commands::build_opens_game_folder) && current);
    EnableMenuItem(options, 104, MF_BYCOMMAND | (idle && !managed ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(options, 105, MF_BYCOMMAND | (updates::configured() ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(options, 106, MF_BYCOMMAND | (idle && !current ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(options, 107, MF_BYCOMMAND | (idle && !managed ? MF_ENABLED : MF_GRAYED));
    CheckMenuItem(options, 105, MF_BYCOMMAND | (updates::automatic() ? MF_CHECKED : MF_UNCHECKED));
    const bool locked = settings_locked();
    for (const auto& f : fields) EnableWindow(f.box, idle && !locked);
    EnableWindow(log_button, !log_path.empty());
    EnableWindow(keys_button, idle && !locked);
    EnableWindow(saves_button, !standalone);
    SetWindowTextW(display_hint, locked ? L"Graphics settings unlock after disc setup." : GAME_DISPLAY_HINT_W);
    if (picture_hint) SetWindowTextW(picture_hint, locked ? L"Picture settings unlock after disc setup." : GAME_PICTURE_HINT_W);
    SetWindowTextW(game_hint, locked ? L"Game settings unlock after disc setup." : L"");
    SetWindowTextW(controls_hint, locked ? L"Complete disc setup to edit your keys." : GAME_TEXT_CONTROLS_UNLOCKED_W);
    view::set_install_state(installed, current, standalone, portable);
}

void click(bool disc = false, bool reuse = false, fs::path input = {}) {
    if (child) return;
    if (!disc && !reuse) {
        if (playable().empty()) return;
        start(game_command(false), false);
        refresh(L"Playing. Close the game to return here.");
        ShowWindow(main_window, SW_MINIMIZE);
    } else {
        if (ready(region) && input != region) { refresh(); return; }
        if (input.empty()) input = reuse ? previous : choose(main_window, L"Choose the image of your " GAME_DISC_W L" disc",
                                                             GAME_SYSTEM_W L" disc images" GAME_DISC_PATTERN_W L"All files\0*.*\0");
        if (input.empty()) return;
        if (!install_location(input)) return;
        read_settings();
        start(setup(input, reuse), true);
        refresh(L"Checking the disc, fetching the build tools and compiling. Open Log shows progress.");
    }
    SetTimer(main_window, 1, 300, nullptr);
}

// The setup worker prints "progress <0-1> <step>" lines between the tools' own output (core::Progress). The status line
// shows the latest step; the log is read on from where the last look ended.
void build_progress(bool failed = false) {
    std::ifstream stream(log_path, std::ios::binary);
    if (stream) {
        stream.seekg(log_seen);
        std::string more{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
        log_seen += static_cast<std::streamoff>(more.size());
        progress.feed(more);
    }
    auto shown = [](const std::string& text) { return wide(std::string_view(text).substr(0, 160)); };
    if (failed) {
        progress.finish();
        if (!progress.last.empty()) SetWindowTextW(status, (L"Setup stopped. Open Log for details.\r\n" + shown(progress.last)).c_str());
        return;
    }
    if (progress.fraction < 0) return;
    const int percent = std::clamp(static_cast<int>(progress.fraction * 100 + 0.5), 0, 100);
    SetWindowTextW(status, (L"Building from your disc  ·  " + std::to_wstring(percent) + L"%\r\n" + shown(progress.step)).c_str());
}

void show_page(int command) {
    switch (command) {
    case view::Home:
        view::change_page(Page::Home);
        break;
    case view::Graphics:
    case view::Display:
        view::change_page(Page::Display);
        break;
    case view::Picture:
        view::change_page(Page::Picture);
        break;
    case view::Game:
        view::change_page(Page::Game);
        break;
    case view::Controls:
        view::change_page(Page::Controls);
        break;
    case view::Build:
        view::change_page(Page::Build);
        break;
    }
}

// The settings of one page, in the order of their slots, each a row 45 apart from `top`, with control ids from 300 by
// their place in game::settings. Returns the place below the last.
int settings_page(Page page, int top) {
    std::vector<size_t> on_page;
    for (size_t i = 0; i < table.size(); ++i)
        if (table[i].page == static_cast<int>(page)) on_page.push_back(i);
    std::stable_sort(on_page.begin(), on_page.end(), [](size_t a, size_t b) { return table[a].slot < table[b].slot; });
    int y = top;
    for (size_t i : on_page) {
        const auto& s = table[i];
        Field f{view::field(page, wide(s.label).c_str(), 300 + static_cast<int>(i), y), i, {}};
        for (const auto& choice : s.choices) {
            if (choice.hidden) continue;  // (listed once a file says it)
            item(f.box, static_cast<int>(f.values.size()), wide(choice.label).c_str());
            f.values.emplace_back(choice.value);
        }
        fields.push_back(std::move(f));
        y += 45;
    }
    return y;
}

LRESULT CALLBACK window_proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    try {
        switch (msg) {
        case WM_CREATE: {
            main_window = h;
            view::initialize(h);
            options = CreatePopupMenu();
            AppendMenuW(options, MF_STRING, 104, L"Check for Updates…");
            AppendMenuW(options, MF_STRING, 105, L"Check Automatically");
            AppendMenuW(options, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(options, MF_STRING, 106, L"Set Up from Disc…");
            AppendMenuW(options, MF_STRING, 107, L"Choose Installation Folder…");

            action = view::button(Page::All, L"Play", IDOK, 28, 204, 265, 49);
            choose_disc = view::button(Page::All, GAME_CHOOSE_W, 106, 28, 204, 265, 49);
            rebuild = view::button(Page::All, L"Use existing installation…", 103, 28, 261, 265, 29);
            view::button(Page::All, L"Home", view::Home, 28, 306, 265, 34);
            view::button(Page::All, L"Graphics", view::Graphics, 28, 343, 265, 34);
            view::button(Page::All, L"Game settings", view::Game, 28, 380, 265, 34);
            view::button(Page::All, L"Controls", view::Controls, 28, 417, 265, 34);
            view::button(Page::All, L"Build & updates", view::Build, 28, 454, 265, 34);
            status = view::label(Page::All, L"", 48, 522, 922, 43);
            SetWindowLongPtrW(status, GWLP_ID, 150);

            view::button(Page::Display, L"Display", view::Display, 375, 118, 143, 33);
            view::button(Page::Display, L"Picture", view::Picture, 526, 118, 143, 33);
            // The note fills the page below the settings, however many the game has.
            const int hint_top = settings_page(Page::Display, 177) - 1;
            display_hint = view::label(Page::Display, L"", 376, hint_top, 562, 489 - hint_top);

            const int picture_note = settings_page(Page::Picture, 177) - 1;
            // A game's own note for the page (picture_hint) stands where the Display page's does; else the console's.
            if (GAME_PICTURE_HINT_W[0]) picture_hint = view::label(Page::Picture, L"", 376, 446, 562, 44);
            else view::label(Page::Picture, GAME_TEXT_PICTURE_NOTE_W, 376, picture_note, 548, 28);

            view::label(Page::Game, GAME_TEXT_GAME_W, 376, 132, 548, 62);
            saves_button = view::button(Page::Game, L"Open saves folder", 123, 375, 206, 222, 38);
            view::label(Page::Game, GAME_TEXT_DURING_PLAY_W, 376, 268, 548, 62);
            settings_page(Page::Game, 345);
            game_hint = view::label(Page::Game, L"", 376, 421, 548, 35);

            // below the two device cards drawn at the top of the page (launcher_view::input_devices)
            constexpr int controls_top = view::device_cards_bottom + 16;
            const int controls_end = settings_page(Page::Controls, controls_top);
            view::label(Page::Controls, GAME_TEXT_CONTROLS_W, 376, controls_end + 2, 562, 42);
            keys_button = view::button(Page::Controls, L"Edit keys…", 108, 375, controls_end + 52, 240, 40);
            controls_hint = view::label(Page::Controls, L"", 632, controls_end + 62, 306, 24);

            change_folder = view::button(Page::Build, L"Choose installation folder…", 107, 375, 140, 270, 38);
            alternate_disc = view::button(Page::Build, L"Set up from disc…", 151, 653, 140, 285, 38);
            check_update = view::button(Page::Build, L"Check for Updates…", 104, 375, 202, 270, 38);
            rebuild_game = view::button(Page::Build, GAME_TEXT_BUILD_BUTTON_W, 109, 653, 202, 285, 38);
            log_button = view::button(Page::Build, L"Open Log", 102, 375, 270, 270, 38);
            view::button(Page::Build, L"Setup Guide", 101, 653, 270, 285, 38);
            view::label(Page::Build, GAME_TEXT_BUILD_W, 376, 330, 562, 60);
            automatic_updates = view::checkbox(Page::Build, L"Check for launcher updates automatically", 105, 376, 404, 562);
            read_settings();
            view::layout();
            refresh();
            return 0;
        }
        case WM_SIZE:
            view::layout();
            return 0;
        case WM_PAINT:
            view::paint();
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PRINTCLIENT:
            view::paint(reinterpret_cast<HDC>(wp));
            return 0;
        case WM_DRAWITEM:
            if (lp && view::draw_item(*reinterpret_cast<DRAWITEMSTRUCT *>(lp)))
                return TRUE;
            break;
        case WM_MEASUREITEM: {
            auto m = reinterpret_cast<MEASUREITEMSTRUCT *>(lp);
            if (m && m->CtlType == ODT_COMBOBOX) {
                m->itemHeight = 25;
                return TRUE;
            }
            break;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN:
        case WM_CTLCOLORLISTBOX:
            return view::colors(reinterpret_cast<HDC>(wp), reinterpret_cast<HWND>(lp));
        case WM_DPICHANGED: {
            const RECT &r = *reinterpret_cast<const RECT *>(lp);
            SetWindowPos(h, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top,
                         SWP_NOZORDER | SWP_NOACTIVATE);
            return 0;
        }
        case WM_GETMINMAXINFO: {
            auto limits = reinterpret_cast<MINMAXINFO *>(lp);
            MONITORINFO m{};
            m.cbSize = sizeof(m);
            GetMonitorInfoW(MonitorFromWindow(h, MONITOR_DEFAULTTONEAREST), &m);
            const int dpi = view::window_dpi(h);
            limits->ptMinTrackSize.x = std::min<LONG>(MulDiv(740, dpi, 96), m.rcWork.right - m.rcWork.left);
            limits->ptMinTrackSize.y = std::min<LONG>(MulDiv(455, dpi, 96), m.rcWork.bottom - m.rcWork.top);
            return 0;
        }
        case WM_SETTINGCHANGE:
            if (main_window)
                view::theme_changed();
            break;
        case WM_SYSCOMMAND:
            if ((wp & 0xfff0) == SC_KEYMENU && (lp == 'o' || lp == 'O')) {
                POINT p{0, 0};
                ClientToScreen(h, &p);
                TrackPopupMenu(options, TPM_LEFTALIGN | TPM_TOPALIGN, p.x, p.y, 0, h, nullptr);
                return 0;
            }
            break;
        case WM_COMMAND:
            if (LOWORD(wp) >= view::Home && LOWORD(wp) <= view::Picture) {
                show_page(LOWORD(wp));
                return 0;
            }
            if (LOWORD(wp) == IDCANCEL && view::current_page() != Page::Home) {
                view::change_page(Page::Home);
                SetFocus(IsWindowEnabled(action) ? action : choose_disc);
                return 0;
            }
            if (LOWORD(wp) == IDOK) click();
            if (LOWORD(wp) == 101) {
                if (standalone)
                    MessageBoxW(h,
                                L"Select " GAME_CHOOSE_W L" and open " GAME_DISC_OPEN_W L" " GAME_DISC_W L" "
                                L"disc (" GAME_SERIAL_W L").\n\n"
                                L"Choose a writable folder. Portable keeps the game and saves together. Standard "
                                L"adds a Start menu shortcut and stores your saves in your Windows profile.\n\n"
                                L"Allow " GAME_SETUP_SPACE_W L" and internet access for the first build, "
                                L"which takes " GAME_BUILD_TIME_W L". "
                                L"If the game is already installed, select Use existing installation… on Home.",
                                L"Setup Guide", MB_OK | MB_ICONINFORMATION);
                else
                    open_text(h, source / L"README.md");
            }
            if (LOWORD(wp) == 102) open_text(h, log_path);
            if (LOWORD(wp) == 123 && !standalone) {
                player_folders();
                const auto saves = user / wide(game::commands::saves_folder);
                fs::create_directories(saves);
                ShellExecuteW(h, L"open", saves.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            }
            if (LOWORD(wp) == 108 && !settings_locked() && !child && !reserved) {
                keys_text();
                open_text(h, keys_file());
            }
            if (LOWORD(wp) == 109 && game::commands::build_opens_game_folder && ready(region)) {
                const auto folder = game_folder(false);
                fs::create_directories(folder);
                ShellExecuteW(h, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            } else if (LOWORD(wp) == 109 && !child && !reserved && ready(region)) click(false, true, region);
            if (LOWORD(wp) == 103 && !managed && !child && !reserved) {
                if (standalone) {
                    auto registered = install::registered();
                    if (auto choice = install::ask(h, L"Existing", registered.build ? registered.root : fs::path{})) {
                        bundle::open_launcher(install::existing(choice->folder));
                        DestroyWindow(h);
                    }
                } else click(false, true);
            }
            if (LOWORD(wp) == 104 && !managed && !child && !reserved) {
                if (!updates::configured()) {
                    if (reinterpret_cast<INT_PTR>(ShellExecuteW(h, L"open", LAUNCHER_RELEASES_W, nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
                        refresh(L"Open the project's Releases page on GitHub in a browser to check for updates.");
                }
                else if (install_location()) updates::check(h, true);
            }
            if (LOWORD(wp) == 105 && updates::configured()) {
                updates::set_automatic(!updates::automatic());
                if (!updates::automatic()) updates::cancel();
                refresh();
            }
            if (LOWORD(wp) == 106 || LOWORD(wp) == 151)
                click(true);
            if (LOWORD(wp) == 107 && !child && !reserved && install_location({}, true, true)) {
                read_settings();
                refresh();
            }
            if (HIWORD(wp) == CBN_SELCHANGE && !child && !reserved && !settings_locked())
                if (auto changed = field_of(reinterpret_cast<HWND>(lp))) store_settings(*changed);
            return 0;
        case WM_APP + 1:
            if (!standalone && !install_location()) return 0;
            if (!pending_disc.empty()) click(true, false, pending_disc);
            else if (!managed && !standalone && !ready(region) && !previous.empty() && !fs::exists(root))
                click(false, true);
            else if (!child) prune();
            if (IsWindow(h) && !child && !standalone) updates::check(h, false);
            return 0;
        case WM_COPYDATA: {
            auto packet = reinterpret_cast<const COPYDATASTRUCT*>(lp);
            if (packet->dwData != 1 || !packet->lpData || packet->cbData > 65536 || packet->cbData < sizeof(wchar_t) ||
                packet->cbData % sizeof(wchar_t) || child || reserved) return FALSE;
            auto str = static_cast<const wchar_t*>(packet->lpData);
            std::wstring path(str, packet->cbData / sizeof(wchar_t));
            if (path.back() != L'\0') return FALSE;
            path.pop_back();
            if (path.find(L'\0') != std::wstring::npos || !fs::path(path).is_absolute() || !fs::is_regular_file(path)) return FALSE;
            pending_disc = path;
            PostMessageW(h, WM_APP + 2, 0, 0);
            return TRUE;
        }
        case WM_APP + 2:
            click(true, false, pending_disc);
            return 0;
        case updates::reserve_install:
            if (child || !updates::owns_check(static_cast<DWORD>(wp))) return FALSE;
            reserved = true;
            refresh(L"Installing the launcher update…");
            SetTimer(h, 2, 500, nullptr);
            return TRUE;
        case updates::installer_started:
            if (reserved && updates::owns_check(static_cast<DWORD>(wp))) DestroyWindow(h);
            return 0;
        case WM_TIMER:
            if (wp == 2) {
                if (!updates::running()) { KillTimer(h, 2); reserved = false; refresh(); }
                return 0;
            }
            if (child && WaitForSingleObject(child, 0) == WAIT_OBJECT_0) {
                DWORD code = finish();
                KillTimer(h, 1);
                ShowWindow(h, SW_RESTORE);
                read_settings();
                if (!code && preparing) prune();
                refresh(code ? (preparing ? L"Setup stopped. Open Log for the error." : L"The game stopped. Open Log for the error.") :
                        preparing ? L"Setup complete. Select Play." : nullptr);
                if (code && preparing) build_progress(true);
                updates::check(h, false);
            } else if (child && preparing) build_progress();
            return 0;
        case WM_CLOSE:
            if (child && !preparing) { ShowWindow(h, SW_MINIMIZE); return 0; }
            DestroyWindow(h);
            return 0;
        case WM_DESTROY:
            if (options)
                DestroyMenu(options);
            view::destroy();
            updates::cancel();
            if (setup_job) { CloseHandle(setup_job); setup_job = nullptr; }
            PostQuitMessage(0);
            return 0;
        }
    } catch (const std::exception& e) { MessageBoxW(h, wide(e.what()).c_str(), app_name, MB_ICONERROR); }
    return DefWindowProcW(h, msg, wp, lp);
}

// The game's test run (as setup's last step does): its exit, and what its log must show (verify_expect).
int verify() {
    if (game::commands::verify_windows_exit_only) {
        start(game_command(true), false, true);
        WaitForSingleObject(child, INFINITE);
        return int(finish());
    }
    std::error_code ec;
    const fs::path scratch = game::commands::verify_scratch.empty() ? fs::path{} : fs::path(wide(core::fill(game::commands::verify_scratch, context())));
    if (!scratch.empty()) fs::create_directories(scratch, ec);
    auto args = game_command(true);
    for (const auto& v : game::commands::verify_environment_windows)
        SetEnvironmentVariableW(wide(v.name).c_str(), wide(v.value).c_str());
    start(args, false, true);
    WaitForSingleObject(child, INFINITE);
    const auto code = int(finish());
    if (!scratch.empty()) fs::remove_all(scratch, ec);
    const auto log = read_file(log_path);
    bool shown = code == 0 || game::commands::verify_exit_ignored;
    for (auto expected : game::commands::verify_expect)
        if (log.find(expected) == std::string::npos) shown = false;
    if (shown) {
        std::printf("%s\n", std::string(game::commands::verify_passed).c_str());
        return 0;
    }
    std::fprintf(stderr, "%s (exit %d). The whole output is in %s\n", std::string(game::commands::verify_failed).c_str(), code,
                 utf8(log_path).c_str());
    return code ? code : 1;
}

DWORD pid_of(const std::wstring& text) {
    if (text.empty() || text.size() > 10 || text.find_first_not_of(L"0123456789") != std::wstring::npos)
        throw std::runtime_error("Use --apply-update with the launcher's process numbers.");
    return static_cast<DWORD>(std::stoul(text));
}
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
    int n = 0;
    auto raw = CommandLineToArgvW(GetCommandLineW(), &n);
    if (!raw) return 1;
    std::vector<std::wstring> args(raw + 1, raw + n);
    LocalFree(raw);
    try {
        paths();
        if (managed && !args.empty() && (args[0] == L"--apply-update" || args[0] == L"--install" ||
                args[0] == L"--check-release" || args[0] == L"/S")) {
            std::fprintf(stderr, "RecompLauncher manages this installation and its updates.\n");
            return 2;
        }
        // An update hands over: this family's form (--apply-update Portable|Standard <folder> <pid> <pid>) or the Saturn
        // launchers' (--apply-update <their exe> <pid> <pid>). The launcher it replaces and its updater may hold files
        // until they exit.
        if (args.size() == 5 && args[0] == L"--apply-update" && (args[1] == L"Portable" || args[1] == L"Standard") &&
            fs::path(args[2]).is_absolute()) {
            install::wait_for({pid_of(args[3]), pid_of(args[4])});
            bundle::open_launcher(args[1] == L"Portable" ? install::portable(args[2]) : install::standard(args[2]));
            return 0;
        }
        if (args.size() == 4 && args[0] == L"--apply-update" && fs::path(args[1]).is_absolute() &&
            fs::path(args[1]).extension() == L".exe") {
            install::wait_for({pid_of(args[2]), pid_of(args[3])});
            bundle::open_launcher(install::adopt(args[1]));
            return 0;
        }
        if (args.size() == 4 && args[0] == L"--check-release")
            return updates::worker(reinterpret_cast<HWND>(std::stoull(args[1])), args[2] == L"manual", std::stoul(args[3]));
        if (args.size() == 3 && args[0] == L"--install" && (args[1] == L"Portable" || args[1] == L"Standard") &&
            fs::path(args[2]).is_absolute())
            return (args[1] == L"Portable" ? install::portable(args[2]) : install::standard(args[2])).empty() ? 1 : 0;
        const bool window_wanted = args.empty() || args[0] == L"--setup-disc";
        if (!move_layout(window_wanted)) return 1;
        find_previous(root.parent_path(), previous);
        if (!previous_installations.empty() && previous_installations != root.parent_path())
            find_previous(previous_installations, previous);
        if (managed && !args.empty() && args[0] == L"--prepare-content") return managed_prepare(args);
        if (managed && !args.empty() && args[0] == L"--play") return managed_play(args);
        if (args.size() == 2 && args[0] == L"--setup-disc") pending_disc = fs::absolute(args[1]);
        else if (!args.empty()) {
            if (args[0] == L"--prepare" && args.size() == 2) start(setup(args[1]), true);
            else if (args[0] == L"--update-game" && ready(region) && args.size() == 1) return 0;
            else if (args[0] == L"--update-game" && !previous.empty() && args.size() == 1) start(setup(previous, true), true);
            else if (args[0] == L"--verify" && args.size() == 1) return verify();
            else throw std::runtime_error("Use --prepare IMAGE for first setup, --update-game to rebuild an installation, or --verify.");
            WaitForSingleObject(child, INFINITE);
            bool built = preparing;
            DWORD code = finish();
            if (!code && built) prune();
            return int(code);
        }
        if (pending_disc.empty() && !portable && open_installed_version()) return 0;
        if (standalone && args.empty() && hand_over_to_installation()) return 0;
        std::wstring window_class = bundle::window_class();
        if (portable) {
            auto folder = layout.program_dir.wstring();
            CharLowerBuffW(folder.data(), static_cast<DWORD>(folder.size()));
            window_class += L".Portable." + std::to_wstring(std::hash<std::wstring>{}(folder));
        }
        HANDLE single = CreateMutexW(nullptr, FALSE, (L"Local\\" + window_class).c_str());
        if (!single || GetLastError() == ERROR_ALREADY_EXISTS) {
            if (auto other = FindWindowW(window_class.c_str(), nullptr)) {
                ShowWindow(other, SW_RESTORE); SetForegroundWindow(other);
                if (!pending_disc.empty()) {
                    auto path = pending_disc.wstring();
                    COPYDATASTRUCT packet{1, static_cast<DWORD>((path.size()+1)*sizeof(wchar_t)), path.data()};
                    SendMessageTimeoutW(other, WM_COPYDATA, 0, reinterpret_cast<LPARAM>(&packet), SMTO_ABORTIFHUNG, 2000, nullptr);
                }
            }
            return 0;
        }
        view::enable_dpi();
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = window_proc;
        wc.hInstance = instance;
        auto window_icon = [&](int width, int height) {
            return static_cast<HICON>(LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON,
                                                 GetSystemMetrics(width), GetSystemMetrics(height), LR_SHARED));
        };
        wc.hIcon = window_icon(SM_CXICON, SM_CYICON);
        wc.hIconSm = window_icon(SM_CXSMICON, SM_CYSMICON);
        wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));
        wc.hbrBackground = nullptr;
        wc.lpszClassName = window_class.c_str();
        if (!RegisterClassExW(&wc)) return 1;
        const DWORD style = WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN;
        const RECT r = view::initial_bounds(style);
        auto h = CreateWindowW(wc.lpszClassName, GAME_APP_W L" " LAUNCHER_VERSION_W, style, r.left, r.top,
                               r.right - r.left, r.bottom - r.top, nullptr, nullptr, instance, nullptr);
        if (!h) return 1;
        ShowWindow(h, show);
        PostMessageW(h, WM_APP + 1, 0, 0);
        SetFocus(IsWindowEnabled(action) ? action : choose_disc);
        MSG msg;
        while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
            if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN && msg.hwnd) {
                wchar_t cls[16]{};
                GetClassNameW(msg.hwnd, cls, 16);
                if (_wcsicmp(cls, L"BUTTON") == 0) {
                    SendMessageW(msg.hwnd, BM_CLICK, 0, 0);
                    continue;
                }
            }
            if (!IsDialogMessageW(h, &msg)) { TranslateMessage(&msg); DispatchMessageW(&msg); }
        }
        return 0;
    } catch (const std::exception& e) {
        if (args.empty() || (!managed && (args[0] == L"--setup-disc" || args[0] == L"--apply-update" || args[0] == L"/S")))
            MessageBoxW(nullptr, wide(e.what()).c_str(), app_name, MB_ICONERROR);
        else std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
