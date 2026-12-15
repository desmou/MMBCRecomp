// Public Windows launcher. The game is built on this PC from the player's own disc image.
//
// Standard and Portable installations, signed updates and RecompLauncher's managed mode work as in the author's other
// recomp launchers. What is Battle & Chase's own: the game is PSXRecomp's, so its settings are the runtime's own files
// beside the game (settings.toml, and mods/state.toml for the title's mods), which the launcher's pages edit in place.
#define WIN32_LEAN_AND_MEAN
#include "LauncherView.h"
#include "WindowsBundle.h"
#include "WindowsUpdates.h"
#include "channel.h"
#include <algorithm>
#include <cctype>
#include <commdlg.h>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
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
constexpr auto app_name = L"Mega Man Battle & Chase Recomp";
constexpr auto serial = L"SLES-00766";
constexpr auto runner = L"game/Mega_Man_-_Battle___Chase.exe";
constexpr auto disc_cue = L"disc/Mega Man - Battle & Chase (Europe).cue";
constexpr auto disc_bin = L"disc/Mega Man - Battle & Chase (Europe).bin";

fs::path source, data, user, root, region, previous, log_path, previous_installations, pending_disc;
bool portable, standalone, managed;
HWND main_window, status, action, log_button, rebuild, choose_disc, check_update;
HWND window_mode, renderer, resolution, frame_rate, aspect_ratio, vsync, pgxp, textures, screen_model, scanlines, smoothing;
HWND shorter_loads, rumble, keys_button, saves_button, game_button;
HWND change_folder, alternate_disc, automatic_updates;
HWND display_hint, picture_hint, game_hint, controls_hint;
HMENU options;
HANDLE child = nullptr, setup_job = nullptr;
bool preparing = false;
// Set while an approved launcher update installs, so nothing else starts.
bool reserved = false;
std::streamoff log_seen = 0;
std::string log_rest, log_step, log_line;

std::wstring env(const wchar_t* key) {
    DWORD size = GetEnvironmentVariableW(key, nullptr, 0);
    if (!size) return {};
    std::wstring value(size, L'\0');
    DWORD used = GetEnvironmentVariableW(key, value.data(), size);
    value.resize(used);
    return value;
}

void paths() {
    auto app = bundle::executable().parent_path();
    source = app / L"Source";
    auto marker = app / L"installed.txt";
    portable = !fs::is_regular_file(marker);
    // Release 0.1.0 kept its Data folder beside the launcher with no marker: the new launcher in that folder carries on
    // there as a Portable installation.
    standalone = portable && !fs::is_regular_file(app / L"portable.txt") && !fs::is_regular_file(source / L"scripts/prepare_windows.ps1")
        && !fs::is_directory(app / L"Data/Installations");
    data = (portable ? app : app.parent_path()) / L"Data";
    user = data;
    fs::path installations = env(L"MMBC_INSTALL_ROOT");
    fs::path library_data = env(L"RECOMPLAUNCHER_DATA");
    managed = env(L"RECOMPLAUNCHER") == L"1" || !library_data.empty();
    if (managed) {
        if (!library_data.empty() && !library_data.is_absolute())
            throw std::runtime_error("RecompLauncher must supply an absolute data folder.");
        data = user = library_data.empty() ? app / L"recompdata" : library_data;
        // Sixteen digits name the folder, as for the game's build, to leave room in Windows' 259-character
        // paths for a deep library folder. launcher-support.txt holds the whole digest.
        source = data / L"cache/support" / std::wstring(MMBC_SUPPORT_SHA).substr(0, 16) / L"Source";
        portable = true;
        standalone = false;
        installations = data / L"Installations";
    } else if (!installations.empty()) {
        data = user = fs::absolute(installations).parent_path();
    } else if (!portable) {
        // A Standard installation keeps the game's build beside the numbered launcher folders, and the memory cards
        // in the Windows account. installed.txt names the build folder of an installation moved elsewhere.
        std::string prior;
        std::getline(std::ifstream(marker), prior);
        if (!prior.empty()) previous_installations = std::u8string(prior.begin(), prior.end());
        if (!previous_installations.is_absolute()) previous_installations.clear();
        wchar_t roaming[MAX_PATH];
        if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, SHGFP_TYPE_CURRENT, roaming)))
            throw std::runtime_error("Windows could not locate this account's game settings.");
        user = fs::path(roaming) / app_name;
    }
    if (installations.empty()) installations = data / L"Installations";
    auto tools = data / (managed ? L"cache/tools" : L"Tools");
    if (!SetEnvironmentVariableW(L"MMBC_TOOL_CACHE", tools.c_str()))
        throw std::runtime_error("Cannot set the build tools folder.");
    if (env(L"MMBC_NO_AUDIO") == L"1") SetEnvironmentVariableW(L"SDL_AUDIODRIVER", L"dummy");
    updates::set_location(portable, data, managed);
    root = fs::absolute(installations) / MMBC_RUNTIME_ID;
    region = root / serial;
    auto setup_log = (managed ? data / L"logs" : root) / L"setup.log";
    if (fs::is_regular_file(setup_log)) log_path = setup_log;
}

bool ready(const fs::path& region) {
    std::string marker;
    std::ifstream file(region / L"ready");
    std::getline(file, marker);
    if (marker != "SLES-00766") return false;
    for (auto name : {runner, disc_cue, disc_bin})
        if (!fs::is_regular_file(region / name)) return false;
    return true;
}

void find_previous(const fs::path& base, fs::path& found) {
    std::error_code ec;
    if (!fs::is_directory(base, ec)) return;
    for (const auto& entry : fs::directory_iterator(base, fs::directory_options::skip_permission_denied)) {
        auto name = entry.path().filename().wstring();
        if (name.size() != 16 || name.find_first_not_of(L"0123456789abcdef") != std::wstring::npos || entry.path() == root) continue;
        auto candidate = entry.path() / serial;
        if (ready(candidate) && (found.empty() || fs::last_write_time(candidate / L"ready") > fs::last_write_time(found / L"ready")))
            found = candidate;
    }
}

fs::path playable() { return ready(region) ? region : fs::path{}; }

using bundle::quote;

bool have_support() {
    std::string digest;
    std::getline(std::ifstream(source.parent_path() / L"launcher-support.txt"), digest);
    return std::wstring(digest.begin(), digest.end()) == MMBC_SUPPORT_SHA &&
        fs::is_regular_file(source / L"scripts/prepare_windows.ps1") && fs::is_regular_file(source / L"source.zip");
}

bool install_location(const fs::path& disc = {}, bool interactive = true, bool choose_again = false) {
    if (!choose_again && have_support()) return true;
    if (managed) {
        if (choose_again) return false;
        bundle::install(L"Managed", source.parent_path());
        if (!have_support()) throw std::runtime_error("Reinstall the game package from RecompLauncher.");
        return true;
    }
    auto app = source.parent_path();
    bool prompt = interactive && (standalone || choose_again);
    auto exe = prompt ? bundle::install() : bundle::install(portable ? L"Portable" : L"Standard", portable ? app : app.parent_path());
    if (exe.empty()) return false;
    if (interactive && !fs::equivalent(exe.parent_path(), app)) {
        bundle::open_launcher(exe, disc);
        DestroyWindow(main_window);
        return false;
    }
    paths();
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

void open_folder(HWND owner, const fs::path& folder) {
    fs::create_directories(folder);
    ShellExecuteW(owner, L"open", folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

fs::path choose(HWND owner, const wchar_t* title, const wchar_t* filter) {
    wchar_t path[32768]{};
    OPENFILENAMEW dlg{sizeof(dlg)};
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
// `reuse` builds from the disc copy that the installation in `input` kept.
std::vector<std::wstring> setup(const fs::path& input, bool reuse = false) {
    if (!have_support()) install_location({}, false);
    wchar_t system[MAX_PATH];
    UINT length = GetSystemDirectoryW(system, MAX_PATH);
    if (!length || length >= MAX_PATH) throw std::runtime_error("Cannot locate Windows PowerShell.");
    auto worker = source / L"scripts/prepare_windows.ps1";
    std::vector<std::wstring> command{(fs::path(system) / L"WindowsPowerShell/v1.0/powershell.exe").wstring(),
        L"-NoLogo", L"-NoProfile", L"-NonInteractive", L"-ExecutionPolicy", L"Bypass", L"-File", worker.wstring(),
        L"-BuildRoot", root.wstring()};
    if (managed) {
        command.push_back(L"-Managed");
        if (ready(region)) command.push_back(L"-Built");
    }
    command.insert(command.end(), {reuse ? L"-Reuse" : L"-Image", fs::absolute(input).wstring()});
    // The earlier installation's settings come along (with -Reuse, the worker takes them from the reused one).
    if (!reuse && !previous.empty()) command.insert(command.end(), {L"-Previous", previous.wstring()});
    return command;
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

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

// A TOML file as the runtime writes it, edited a line at a time: the launcher sets single keys and leaves every other
// line, comments included, as it is. Tables are found by their header lines ([video], [[feature]], [feature.values]).
struct Toml {
    std::vector<std::string> rows;
    explicit Toml(const std::string& text) {
        std::string row;
        std::istringstream in(text);
        while (std::getline(in, row)) {
            if (!row.empty() && row.back() == '\r') row.pop_back();
            rows.push_back(row);
        }
    }
    std::string text() const {
        std::string out;
        for (const auto& row : rows) out += row + "\n";
        return out;
    }
    // "[video]" for a table header line, "" for any other line.
    static std::string header(const std::string& row) {
        auto t = trim(row);
        if (t.size() < 3 || t[0] != '[') return {};
        auto close = t.rfind(']');
        if (close == std::string::npos) return {};
        std::string out;
        for (char c : t.substr(0, close + 1))
            if (!std::isspace(static_cast<unsigned char>(c))) out += c;
        return out;
    }
    // The key of a "key = value" line, "" for any other line.
    static std::string key(const std::string& row) {
        auto t = trim(row);
        if (t.empty() || t[0] == '#' || t[0] == '[') return {};
        auto eq = t.find('=');
        if (eq == std::string::npos) return {};
        auto k = trim(t.substr(0, eq));
        if (k.size() >= 2 && k.front() == '"' && k.back() == '"') k = k.substr(1, k.size() - 2);
        return k;
    }
    // The value of a "key = value" line, without its quotes or a trailing comment.
    static std::string value(const std::string& row) {
        auto t = trim(row);
        auto v = trim(t.substr(t.find('=') + 1));
        if (!v.empty() && v[0] == '"') {
            auto end = v.find('"', 1);
            return v.substr(1, end == std::string::npos ? std::string::npos : end - 1);
        }
        if (auto hash = v.find('#'); hash != std::string::npos) v = trim(v.substr(0, hash));
        return v;
    }
    // The last value of `name` in [table] (the top of the file for an empty table), or "".
    std::string get(const std::string& table, const std::string& name) const {
        std::string current, found;
        const auto want = table.empty() ? std::string() : "[" + table + "]";
        for (const auto& row : rows) {
            if (auto h = header(row); !h.empty()) { current = h; continue; }
            if (current == want && key(row) == name) found = value(row);
        }
        return found;
    }
    // Sets `name` in [table] to the TOML value `literal`: the existing line, else a new line after the table's last
    // key, else a new table at the end of the file.
    void set(const std::string& table, const std::string& name, const std::string& literal) {
        const auto want = "[" + table + "]";
        int found = -1, last = -1, head = -1;
        std::string current;
        for (int i = 0; i < int(rows.size()); ++i) {
            if (auto h = header(rows[i]); !h.empty()) {
                current = h;
                if (h == want) head = i;
                continue;
            }
            if (current != want) continue;
            if (!key(rows[i]).empty()) last = i;
            if (key(rows[i]) == name) found = i;
        }
        const auto line = name + " = " + literal;
        if (found >= 0) rows[found] = line;
        else if (head >= 0) rows.insert(rows.begin() + (last >= 0 ? last : head) + 1, line);
        else {
            if (!rows.empty() && !trim(rows.back()).empty()) rows.push_back("");
            rows.push_back(want);
            rows.push_back(line);
        }
    }
    // A [[feature]] block of mods/state.toml: its header line, the end of its own keys (where its first subtable
    // starts) and its end (the next table that is not one of its subtables).
    struct Block { int begin = -1, keys = -1, end = -1; };
    Block feature(const std::string& package, const std::string& id) const {
        for (int i = 0; i < int(rows.size()); ++i) {
            if (header(rows[i]) != "[[feature]]") continue;
            Block b{i, -1, int(rows.size())};
            std::string package_id, feature_id;
            for (int j = i + 1; j < int(rows.size()); ++j) {
                auto h = header(rows[j]);
                if (!h.empty() && h != "[feature.values]" && h != "[feature.resources]") { b.end = j; break; }
                if (!h.empty() && b.keys < 0) b.keys = j;
                if (b.keys < 0 && key(rows[j]) == "package_id") package_id = value(rows[j]);
                if (b.keys < 0 && key(rows[j]) == "id") feature_id = value(rows[j]);
            }
            if (b.keys < 0) b.keys = b.end;
            if (package_id == package && feature_id == id) return b;
        }
        return {};
    }
    // Whether a feature is on, and an option of it: the manifest's default when the file does not say.
    bool enabled(const std::string& package, const std::string& id, bool fallback) const {
        auto b = feature(package, id);
        for (int j = b.begin + 1; b.begin >= 0 && j < b.keys; ++j)
            if (key(rows[j]) == "enabled") return value(rows[j]) == "true";
        return fallback;
    }
    std::string option(const std::string& package, const std::string& id, const std::string& name, const std::string& fallback) const {
        auto b = feature(package, id);
        bool values = false;
        for (int j = b.keys; b.begin >= 0 && j < b.end; ++j) {
            if (auto h = header(rows[j]); !h.empty()) { values = h == "[feature.values]"; continue; }
            if (values && key(rows[j]) == name) return value(rows[j]);
        }
        return fallback;
    }
    // Turns a feature on or off, and sets one of its options when `name` is given. A feature the file does not name
    // gets a block of its own at the end, as the runtime writes them.
    void set_feature(const std::string& package, const std::string& id, bool on, const std::string& name = {},
                     const std::string& option_value = {}) {
        const auto enabled_line = std::string("enabled = ") + (on ? "true" : "false");
        const auto option_line = name + " = \"" + option_value + "\"";
        auto b = feature(package, id);
        if (b.begin < 0) {
            if (!rows.empty() && !trim(rows.back()).empty()) rows.push_back("");
            rows.insert(rows.end(), {"[[feature]]", "package_id = \"" + package + "\"", "id = \"" + id + "\"", enabled_line});
            if (!name.empty()) rows.insert(rows.end(), {"[feature.values]", option_line});
            return;
        }
        if (!name.empty()) {
            int values = -1, found = -1, last = -1;
            bool inside = false;
            for (int j = b.keys; j < b.end; ++j) {
                if (auto h = header(rows[j]); !h.empty()) {
                    inside = h == "[feature.values]";
                    if (inside) values = j;
                    continue;
                }
                if (inside && !key(rows[j]).empty()) last = j;
                if (inside && key(rows[j]) == name) found = j;
            }
            if (found >= 0) rows[found] = option_line;
            else if (values >= 0) rows.insert(rows.begin() + (last >= 0 ? last : values) + 1, option_line);
            else rows.insert(rows.begin() + b.keys, {"[feature.values]", option_line});
        }
        b = feature(package, id);
        for (int j = b.begin + 1; j < b.keys; ++j)
            if (key(rows[j]) == "enabled") { rows[j] = enabled_line; return; }
        rows.insert(rows.begin() + b.keys, enabled_line);
    }
};

// The title's mods (mods/preloaded/packages), each with one feature of the same name.
constexpr auto widescreen_mod = "sles-00766.enhancement.widescreen";
constexpr auto frame_rate_mod = "sles-00766.enhancement.high-frame-rate";
constexpr auto loading_mod = "sles-00766.enhancement.loading";
constexpr auto rumble_mod = "sles-00766.enhancement.rumble";

// The launcher's settings, read from and written to the game's own files: [video] in settings.toml (the runtime's
// player settings, over game.toml's defaults), and the title's mods in mods/state.toml.
struct Settings {
    int window = 0;    // [video] fullscreen: 0 windowed, 1 borderless fullscreen, 2 exclusive fullscreen
    int renderer = 1;  // [video] renderer: 1 OpenGL, 0 software, 2 Vulkan
    int scale = 4;     // [video] internal_resolution: 1 to 12 times the console's 240 lines, 0 the window's own
    int fps = 0;       // High Frame Rate: 0 off (the game's own 16.7 images a second), -1 the screen's refresh rate, or a rate
    int wide = 0;      // Widescreen: 0 4:3, 1 16:9 in races
    int sync = 1;      // [video] vsync: 1 on, 0 off, 2 adaptive, 3 variable refresh
    int pgxp = 2;      // [video] geometry_correction, perspective_texturing, then pgxp_cpu_mode and pgxp_culling:
                       // 0 off, 1 geometry, 2 geometry and textures, 3 all four
    int filter = 0;    // [video] texture_filtering: 0 nearest, 1 bilinear, 2 stable, 3 xBR
    int screen = 0;    // [video] crt_filter: 0 raw, 1 crt, 2 composite, 3 trinitron
    int lines = 0;     // [video] scanlines: 0 off, 1 on
    int smooth = 0;    // [video] antialiasing (smooth scaling of the picture to the window): 0 off, 1 on
    int loads = 1;     // Shorter Loads: 1 on, 0 off
    int shake = 2;     // Rumble: 0 off, 1 low, 2 medium, 3 high
    bool operator==(const Settings&) const = default;
};
const char* const renderer_words[] = {"software", "opengl", "vulkan"};
const char* const sync_words[] = {"immediate", "on", "adaptive", "vrr"};
const char* const filter_words[] = {"nearest", "bilinear", "stable", "xbr"};
const char* const screen_words[] = {"raw", "crt", "composite", "trinitron"};
const char* const shake_words[] = {"", "low", "medium", "high"};
const int rates[] = {120, 144, 165, 180, 240, 360};

fs::path game_dir() { return region / L"game"; }
fs::path settings_file() { return game_dir() / L"settings.toml"; }
fs::path state_file() { return game_dir() / L"mods/state.toml"; }
fs::path keys_file() { return game_dir() / L"keybinds.ini"; }
// Memory cards and save states. RecompLauncher's profile names the same folder.
fs::path cards() {
    auto folder = user / L"Memory Cards";
    // Release 0.1.0 kept them in a folder named saves.
    std::error_code ec;
    if (!fs::exists(folder, ec) && fs::is_directory(data / L"saves", ec)) fs::rename(data / L"saves", folder, ec);
    return folder;
}

Settings parse_settings(const Toml& s, const Toml& m) {
    Settings r;
    auto video = [&](const char* name) { return s.get("video", name); };
    if (auto v = video("fullscreen"); v == "1" || v == "true") r.window = 1;
    else if (v == "2") r.window = 2;
    for (int i = 0; i < 3; ++i) if (video("renderer") == renderer_words[i]) r.renderer = i;
    auto ir = video("internal_resolution");
    if (ir == "display") r.scale = 0;
    else if (ir.size() >= 2 && ir.back() == 'x') {
        int n = std::atoi(ir.c_str());
        if (n >= 1 && n <= 32) r.scale = n;
    }
    auto sync = video("vsync");
    for (int i = 0; i < 4; ++i) if (sync == sync_words[i]) r.sync = i;
    if (sync == "off") r.sync = 0;
    if (sync == "vsync") r.sync = 1;
    // game.toml turns both PGXP corrections on.
    const bool geometry = video("geometry_correction") != "false", perspective = video("perspective_texturing") != "false";
    r.pgxp = !geometry ? 0 : !perspective ? 1 : video("pgxp_cpu_mode") == "true" && video("pgxp_culling") == "true" ? 3 : 2;
    for (int i = 0; i < 4; ++i) if (video("texture_filtering") == filter_words[i]) r.filter = i;
    for (int i = 0; i < 4; ++i) if (video("crt_filter") == screen_words[i]) r.screen = i;
    r.lines = video("scanlines") == "true";
    r.smooth = video("antialiasing") == "true";
    if (m.enabled(frame_rate_mod, "high-frame-rate", false)) {
        auto rate = m.option(frame_rate_mod, "high-frame-rate", "frame-rate", "display");
        r.fps = rate == "display" ? -1 : std::max(1, std::atoi(rate.c_str()));
    }
    r.wide = m.enabled(widescreen_mod, "widescreen", false);
    r.loads = m.enabled(loading_mod, "loading", true);
    r.shake = 0;
    if (m.enabled(rumble_mod, "rumble", true)) {
        auto strength = m.option(rumble_mod, "rumble", "strength", "medium");
        r.shake = 2;
        for (int i = 1; i < 4; ++i) if (strength == shake_words[i]) r.shake = i;
    }
    return r;
}

// A first start picks the resolution that fills this PC's screen: each step adds the console's 240 lines.
int automatic_scale() {
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    if (!EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode)) return 4;
    const int lines = static_cast<int>(std::min<DWORD>(mode.dmPelsHeight, mode.dmPelsWidth * 3 / 4));
    return std::clamp((lines + 239) / 240, 2, 9);
}
// The runtime writes settings.toml when one of its own menus changes a setting; until then the launcher starts the
// file, in the runtime's format, with the resolution for this screen.
std::string settings_text() {
    auto text = read_file(settings_file());
    if (!text.empty()) return text;
    text = "# psxrecomp user settings - written by the launcher. Safe to hand-edit.\n"
           "# Overrides the bundled game.toml; the command line overrides this file.\n"
           "settings_format = 2\n\n[video]\ninternal_resolution = \"" + std::to_string(automatic_scale()) + "x\"\n";
    write_setting(settings_file(), text);
    return text;
}
std::string state_text() {
    auto text = read_file(state_file());
    return text.empty() ? std::string("format_version = 2\n") : text;
}
Settings current_settings() { return parse_settings(Toml(settings_text()), Toml(state_text())); }

void save_settings(const Settings& now) {
    Toml s(settings_text()), m(state_text());
    const auto was = parse_settings(s, m);
    if (now == was) return;
    auto quoted = [](const std::string& v) { return "\"" + v + "\""; };
    auto flag = [](int on) { return std::string(on ? "true" : "false"); };
    if (now.window != was.window) s.set("video", "fullscreen", std::to_string(now.window));
    if (now.renderer != was.renderer) s.set("video", "renderer", quoted(renderer_words[now.renderer]));
    if (now.scale != was.scale) s.set("video", "internal_resolution", quoted(now.scale ? std::to_string(now.scale) + "x" : "display"));
    if (now.sync != was.sync) s.set("video", "vsync", quoted(sync_words[now.sync]));
    if (now.pgxp != was.pgxp) {
        s.set("video", "geometry_correction", flag(now.pgxp > 0));
        s.set("video", "perspective_texturing", flag(now.pgxp > 1));
        s.set("video", "pgxp_cpu_mode", flag(now.pgxp > 2));
        s.set("video", "pgxp_culling", flag(now.pgxp > 2));
    }
    if (now.filter != was.filter) s.set("video", "texture_filtering", quoted(filter_words[now.filter]));
    if (now.screen != was.screen) s.set("video", "crt_filter", quoted(screen_words[now.screen]));
    if (now.lines != was.lines) s.set("video", "scanlines", flag(now.lines));
    if (now.smooth != was.smooth) s.set("video", "antialiasing", flag(now.smooth));
    if (now.fps != was.fps) {
        if (now.fps) m.set_feature(frame_rate_mod, "high-frame-rate", true, "frame-rate", now.fps < 0 ? "display" : std::to_string(now.fps));
        else m.set_feature(frame_rate_mod, "high-frame-rate", false);
        // The in-between images are shown by the render and present threads (docs/ENHANCEMENTS.md).
        s.set("video", "render_thread", flag(now.fps != 0));
        s.set("video", "present_thread", flag(now.fps != 0));
    }
    if (now.wide != was.wide) m.set_feature(widescreen_mod, "widescreen", now.wide);
    if (now.loads != was.loads) m.set_feature(loading_mod, "loading", now.loads);
    if (now.shake != was.shake) {
        if (now.shake) m.set_feature(rumble_mod, "rumble", true, "strength", shake_words[now.shake]);
        else m.set_feature(rumble_mod, "rumble", false);
    }
    if (auto text = s.text(); text != read_file(settings_file())) write_setting(settings_file(), text);
    if (auto text = m.text(); text != read_file(state_file())) write_setting(state_file(), text);
}

// The game writes its default keybinds.ini only when it first starts, so the launcher starts the file from the same
// text (release/keybinds.ini, the runtime's own defaults).
void keys_text() {
    if (fs::is_regular_file(keys_file())) return;
    auto text = read_file(source / L"keybinds.ini");
    if (text.empty()) throw std::runtime_error("The launcher files are incomplete. Open the launcher again to restore them.");
    write_setting(keys_file(), text);
}

std::vector<std::wstring> game() {
    auto selected = playable();
    if (selected.empty()) throw std::runtime_error("Choose the image of your Mega Man Battle & Chase (Europe) disc to complete setup first.");
    settings_text();
    auto saves = cards();
    fs::create_directories(saves);
    // --no-launcher: the launcher's pages stand in for the runtime's own launcher window.
    std::vector<std::wstring> args{(selected / runner).wstring(), L"--no-launcher", L"--disc", (selected / disc_cue).wstring(),
                                   L"--memcard-dir", saves.wstring()};
    // For tests: more runtime arguments, separated by spaces.
    std::wistringstream extra(env(L"MMBC_GAME_ARGS"));
    for (std::wstring word; extra >> word;) args.push_back(word);
    return args;
}

void start(const std::vector<std::wstring>& args, bool install, const wchar_t* run_log = L"play.log") {
    updates::cancel();
    auto logs = managed ? data / L"logs" : root;
    fs::create_directories(logs);
    log_path = logs / (install ? L"setup.log" : run_log);
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE log = CreateFileW(log_path.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                             CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (log == INVALID_HANDLE_VALUE) throw std::runtime_error("Cannot write the log in the game data folder.");
    HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa, OPEN_EXISTING, 0, nullptr);
    STARTUPINFOW si{sizeof(si)};
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = input;
    si.hStdOutput = si.hStdError = log;
    std::wstring line;
    for (const auto& arg : args) { if (!line.empty()) line += L' '; line += quote(arg); }
    PROCESS_INFORMATION pi{};
    auto working = install ? source : game_dir();
    if (!install && playable().empty()) working = source;
    BOOL ok = CreateProcessW(args[0].c_str(), line.data(), nullptr, nullptr, TRUE,
                             CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, working.c_str(), &si, &pi);
    CloseHandle(log);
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
    log_rest.clear(); log_step.clear(); log_line.clear();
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
int managed_prepare(const std::vector<std::wstring>& args) {
    fs::path image;
    if (args.size() == 2 && args[1].starts_with(L"--game=")) image = args[1].substr(7);
    else if (args.size() != 1) throw std::runtime_error("Use --prepare-content --game=PATH.");
    if (image.empty() && ready(region)) {
        std::puts("progress 1 Already built");
        return 0;
    }
    // Without the image the build starts again from the copy an installation kept.
    auto retained = fs::is_regular_file(region / disc_cue) ? region : previous;
    if (image.empty() && retained.empty())
        throw std::runtime_error("Select the image of your Mega Man Battle & Chase (Europe) disc (SLES-00766) to build.");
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
    return int(finish());
}

int managed_play(const std::vector<std::wstring>& args) {
    if (!ready(region)) throw std::runtime_error("Set up your Mega Man Battle & Chase (Europe) disc before pressing Play.");
    if (!have_support()) install_location({}, false);
    // Full screen for this run only: Big Picture, or --fullscreen / --windowed.
    int window = env(L"RECOMPLAUNCHER_MODE") == L"bigpicture" ? 1 : -1;
    const auto was = current_settings();
    auto settings = was;
    auto word = [](const std::wstring& arg, size_t from) {
        std::string out;
        for (wchar_t c : arg.substr(from)) out += c < 128 ? static_cast<char>(c) : '?';
        return out;
    };
    auto pick = [&](const std::wstring& arg, const wchar_t* prefix, const char* const* words, int count, int& into) {
        const size_t n = std::wcslen(prefix);
        if (!arg.starts_with(prefix)) return false;
        for (int i = 0; i < count; ++i)
            if (words[i][0] && word(arg, n) == words[i]) { into = i; return true; }
        return false;
    };
    const char* const on_off[] = {"off", "on"};
    const char* const pgxp_words[] = {"off", "geometry", "on", "full"};
    const char* const shake_args[] = {"off", "low", "medium", "high"};
    const char* const renderer_args[] = {"software", "opengl", "vulkan"};
    const char* const sync_args[] = {"off", "on", "adaptive", "vrr"};
    for (size_t i = 1; i < args.size(); ++i) {
        const auto& arg = args[i];
        bool known = false;
        if (arg == L"--fullscreen" || arg == L"--windowed") { window = arg == L"--fullscreen"; known = true; }
        // RecompLauncher profiles of release 0.1.0 passed the renderer as two words.
        else if (arg == L"--renderer" && i + 1 < args.size()) {
            known = pick(L"--renderer=" + args[i + 1], L"--renderer=", renderer_args, 3, settings.renderer);
            ++i;
        } else if (arg.starts_with(L"--resolution=")) {
            auto v = word(arg, 13);
            if (v == "display") { settings.scale = 0; known = true; }
            else if (int n = std::atoi(v.c_str()); n >= 1 && n <= 12 && v == std::to_string(n)) { settings.scale = n; known = true; }
        } else if (arg.starts_with(L"--fps=")) {
            auto v = word(arg, 6);
            if (v == "off") { settings.fps = 0; known = true; }
            else if (v == "display") { settings.fps = -1; known = true; }
            else for (int r : rates) if (v == std::to_string(r)) { settings.fps = r; known = true; }
        } else if (arg == L"--aspect=4:3" || arg == L"--aspect=16:9") { settings.wide = arg == L"--aspect=16:9"; known = true; }
        else known = pick(arg, L"--renderer=", renderer_args, 3, settings.renderer) ||
                     pick(arg, L"--vsync=", sync_args, 4, settings.sync) ||
                     pick(arg, L"--pgxp=", pgxp_words, 4, settings.pgxp) ||
                     pick(arg, L"--textures=", filter_words, 4, settings.filter) ||
                     pick(arg, L"--screen=", screen_words, 4, settings.screen) ||
                     pick(arg, L"--scanlines=", on_off, 2, settings.lines) ||
                     pick(arg, L"--smooth=", on_off, 2, settings.smooth) ||
                     pick(arg, L"--shorter-loads=", on_off, 2, settings.loads) ||
                     pick(arg, L"--rumble=", shake_args, 4, settings.shake);
        if (!known) throw std::runtime_error("Unsupported Play option. Review your RecompLauncher launch options.");
    }
    int restore = -1;
    if (window >= 0 && settings.window != window && !(window == 1 && settings.window == 2)) {
        restore = settings.window;
        settings.window = window;
    }
    if (settings != was) save_settings(settings);
    start(game(), false);
    WaitForSingleObject(child, INFINITE);
    auto code = int(finish());
    // Back to the player's own window mode, unless the game's menu changed it meanwhile.
    if (restore >= 0) {
        auto after = current_settings();
        if (after.window == window) { after.window = restore; save_settings(after); }
    }
    return code;
}

// An older launcher opened by hand hands over to the newest Standard installation.
bool open_installed_version() {
    constexpr auto prefs = L"Software\\Mega Man Battle & Chase Recomp";
    DWORD build = 0, size = sizeof(build);
    if (RegGetValueW(HKEY_CURRENT_USER, prefs, L"InstalledBuild", RRF_RT_REG_DWORD, nullptr, &build, &size) != ERROR_SUCCESS
        || build <= MMBC_BUILD_NUMBER) return false;
    wchar_t base[32768];
    DWORD bytes = sizeof(base);
    if (RegGetValueW(HKEY_CURRENT_USER, prefs, L"InstallDir", RRF_RT_REG_SZ, nullptr, base, &bytes) != ERROR_SUCCESS) return false;
    auto exe = fs::path(base) / std::to_wstring(build) / (std::wstring(app_name) + L".exe");
    if (!fs::path(base).is_absolute() || !fs::is_regular_file(exe)) return false;
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, nullptr, SW_SHOW)) > 32;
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
void show(HWND box, int value, const std::wstring& unlisted) {
    if (index_of(box, value) == -1) item(box, value, unlisted.c_str());
    SendMessageW(box, CB_SETCURSEL, index_of(box, value), 0);
}
// The controls show the installation's settings; with no installation yet, the defaults.
void read_settings() {
    auto s = ready(region) ? current_settings() : Settings{};
    show(window_mode, s.window, L"");
    show(renderer, s.renderer, L"");
    show(resolution, s.scale, std::to_wstring(s.scale) + L"×");
    show(frame_rate, s.fps, std::to_wstring(s.fps) + L" fps");
    show(aspect_ratio, s.wide, L"");
    show(vsync, s.sync, L"");
    show(pgxp, s.pgxp, L"");
    show(textures, s.filter, L"");
    show(screen_model, s.screen, L"");
    show(scanlines, s.lines, L"");
    show(smoothing, s.smooth, L"");
    show(shorter_loads, s.loads, L"");
    show(rumble, s.shake, L"");
}
void store_settings() {
    if (!ready(region)) return;
    Settings s;
    s.window = selected(window_mode);
    s.renderer = selected(renderer);
    s.scale = selected(resolution);
    s.fps = selected(frame_rate);
    s.wide = selected(aspect_ratio);
    s.sync = selected(vsync);
    s.pgxp = selected(pgxp);
    s.filter = selected(textures);
    s.screen = selected(screen_model);
    s.lines = selected(scanlines);
    s.smooth = selected(smoothing);
    s.loads = selected(shorter_loads);
    s.shake = selected(rumble);
    save_settings(s);
}

void refresh(const wchar_t* message = nullptr) {
    bool current = ready(region);
    bool installed = current || !previous.empty();
    SetWindowTextW(status, message ? message : current ? L"Mega Man Battle & Chase is installed on this PC."
        : installed ? L"Use Update Game to build this version from your installed disc image."
        : standalone ? L"Choose disc… for a new installation, or use an existing Standard or Portable installation."
        : L"Click Choose disc… to select the image of your Mega Man Battle & Chase (Europe) disc (SLES-00766).");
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
    EnableWindow(game_button, current);
    EnableMenuItem(options, 104, MF_BYCOMMAND | (idle && !managed ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(options, 105, MF_BYCOMMAND | (updates::configured() ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(options, 106, MF_BYCOMMAND | (idle && !current ? MF_ENABLED : MF_GRAYED));
    EnableMenuItem(options, 107, MF_BYCOMMAND | (idle && !managed ? MF_ENABLED : MF_GRAYED));
    CheckMenuItem(options, 105, MF_BYCOMMAND | (updates::automatic() ? MF_CHECKED : MF_UNCHECKED));
    // The settings are the installation's own files, so they wait for the game to be built.
    for (auto control : {window_mode, renderer, resolution, frame_rate, aspect_ratio, vsync, pgxp, textures, screen_model, scanlines,
                         smoothing, shorter_loads, rumble})
        EnableWindow(control, idle && current);
    EnableWindow(log_button, !log_path.empty());
    EnableWindow(keys_button, idle && current);
    EnableWindow(saves_button, !standalone);
    SetWindowTextW(display_hint, !current ? L"Graphics settings unlock after disc setup."
        : L"Widescreen shows more of the course in races. A higher frame rate adds in-between images of races with "
          L"OpenGL, and none while Widescreen is on.");
    SetWindowTextW(picture_hint, !current ? L"Picture settings unlock after disc setup."
        : L"PGXP keeps the 3D steady with OpenGL: no jumping corners or bending textures. Full also keeps small polygons "
          L"from flickering out.");
    SetWindowTextW(game_hint, !current ? L"Game settings unlock after disc setup." : L"");
    SetWindowTextW(controls_hint, !current ? L"Complete disc setup to edit your keys." : L"");
    view::set_install_state(installed, current, standalone, portable);
}

void click(bool disc = false, bool reuse = false, fs::path input = {}) {
    if (child) return;
    if (!disc && !reuse) {
        if (playable().empty()) return;
        start(game(), false);
        refresh(L"Playing. Close the game to return here.");
        ShowWindow(main_window, SW_MINIMIZE);
    } else {
        if (ready(region) && input != region) { refresh(); return; }
        if (input.empty()) input = reuse ? previous : choose(main_window, L"Choose the image of your Mega Man Battle & Chase (Europe) disc",
                                                             L"PlayStation disc images (*.cue, *.chd)\0*.cue;*.chd\0All files\0*.*\0");
        if (input.empty()) return;
        if (!install_location(input)) return;
        start(setup(input, reuse), true);
        refresh(L"Checking the disc, fetching the build tools and compiling. Open Log shows progress.");
    }
    SetTimer(main_window, 1, 300, nullptr);
}

// The setup worker prints "progress <0-1> <step>" lines between the tools' own output. The status line shows the
// latest step; the log is read on from where the last look ended.
void build_progress(bool failed = false) {
    std::ifstream stream(log_path, std::ios::binary);
    if (!stream) return;
    stream.seekg(log_seen);
    std::string more{std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>()};
    log_seen += static_cast<std::streamoff>(more.size());
    log_rest += more;
    size_t from = 0;
    for (size_t end; (end = log_rest.find('\n', from)) != std::string::npos; from = end + 1) {
        auto line = log_rest.substr(from, end - from);
        while (!line.empty() && line.back() == '\r') line.pop_back();
        // A download meter rewrites its line: what stands after the last carriage return is what a console shows.
        if (auto cr = line.rfind('\r'); cr != std::string::npos) line.erase(0, cr + 1);
        line = trim(line);
        if (line.starts_with("progress ")) log_step = line.substr(9);
        else if (line.starts_with("error ")) log_line = line.substr(6);
        else if (!line.empty() && !line.starts_with("wrong-input ")) log_line = line;
    }
    log_rest.erase(0, from);
    auto wide = [](const std::string& text) {
        wchar_t label[512]{};
        MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(std::min<size_t>(text.size(), 200)), label, 511);
        return std::wstring(label);
    };
    if (failed) {
        if (!log_line.empty()) SetWindowTextW(status, (L"Setup stopped. Open Log for details.\r\n" + wide(log_line)).c_str());
        return;
    }
    if (log_step.empty()) return;
    char* label = nullptr;
    const double done = std::strtod(log_step.c_str(), &label);
    const int percent = std::clamp(static_cast<int>(done * 100 + 0.5), 0, 100);
    SetWindowTextW(status, (L"Building from your disc  ·  " + std::to_wstring(percent) + L"%\r\n" + wide(trim(label))).c_str());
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
            choose_disc = view::button(Page::All, L"Choose disc…", 106, 28, 204, 265, 49);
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
            window_mode = view::field(Page::Display, L"Window mode", 110, 177);
            item(window_mode, 0, L"Windowed");
            item(window_mode, 1, L"Fullscreen (borderless)");
            item(window_mode, 2, L"Fullscreen (exclusive)");
            renderer = view::field(Page::Display, L"Renderer", 111, 222);
            item(renderer, 1, L"OpenGL (sharper 3D)");
            item(renderer, 0, L"Software (the original picture)");
            resolution = view::field(Page::Display, L"Resolution", 112, 267);
            // the game draws 240 lines a picture: each step adds 240 (automatic_scale)
            item(resolution, 0, L"Match the window");
            const wchar_t* sizes[] = {L"1× (original)", L"2× (480p)", L"3× (720p)", L"4× (960p)", L"5× (1080p)", L"6× (1440p)",
                                      L"7×", L"8×", L"9× (4K)"};
            for (int scale = 1; scale <= 9; ++scale) item(resolution, scale, sizes[scale - 1]);
            frame_rate = view::field(Page::Display, L"Frame rate (experimental)", 113, 312);
            item(frame_rate, 0, L"Original (off)");
            item(frame_rate, -1, L"The screen's refresh rate");
            for (int rate : rates) item(frame_rate, rate, (std::to_wstring(rate) + L" fps").c_str());
            aspect_ratio = view::field(Page::Display, L"Aspect ratio", 114, 357);
            item(aspect_ratio, 0, L"Original (4:3)");
            item(aspect_ratio, 1, L"Widescreen (16:9, experimental)");
            vsync = view::field(Page::Display, L"VSync", 115, 402);
            item(vsync, 1, L"On (waits for the screen)");
            item(vsync, 0, L"Off (tearing allowed)");
            item(vsync, 2, L"Adaptive");
            item(vsync, 3, L"Variable refresh (G-SYNC, FreeSync)");
            display_hint = view::label(Page::Display, L"", 376, 446, 562, 44);

            pgxp = view::field(Page::Picture, L"PGXP", 116, 177);
            item(pgxp, 3, L"Full (adds CPU precision and culling)");
            item(pgxp, 2, L"Steady geometry and textures");
            item(pgxp, 1, L"Steady geometry");
            item(pgxp, 0, L"Off (the original wobble)");
            textures = view::field(Page::Picture, L"Texture filtering", 117, 222);
            item(textures, 0, L"Nearest (the original pixels)");
            item(textures, 1, L"Bilinear (smooth)");
            item(textures, 2, L"Stable 3D (OpenGL)");
            item(textures, 3, L"xBR (smooth edges)");
            screen_model = view::field(Page::Picture, L"Screen", 118, 267);
            item(screen_model, 0, L"Clean picture");
            item(screen_model, 1, L"CRT");
            item(screen_model, 2, L"Composite");
            item(screen_model, 3, L"Trinitron");
            scanlines = view::field(Page::Picture, L"Scanlines", 119, 312);
            item(scanlines, 0, L"Off");
            item(scanlines, 1, L"On");
            smoothing = view::field(Page::Picture, L"Scaling to the window", 120, 357);
            item(smoothing, 0, L"Sharp");
            item(smoothing, 1, L"Smooth");
            picture_hint = view::label(Page::Picture, L"", 376, 446, 562, 44);

            view::label(Page::Game,
                        L"The game saves to PlayStation memory cards in the Memory Cards folder, with your save states. "
                        L"F5 makes a quick save of the whole game and Shift+F5 loads it.",
                        376, 132, 548, 62);
            saves_button = view::button(Page::Game, L"Open saves folder", 123, 375, 206, 222, 38);
            view::label(Page::Game,
                        L"During play:  F10 menu  ·  F5 quick save  ·  Shift+F5 quick load  ·  F7 save states\n"
                        L"Tab fast forward  ·  Alt+Enter full screen",
                        376, 268, 548, 62);
            shorter_loads = view::field(Page::Game, L"Shorter loads", 121, 345);
            item(shorter_loads, 1, L"On (data from memory)");
            item(shorter_loads, 0, L"Off (the original CD drive)");
            game_hint = view::label(Page::Game, L"", 376, 421, 548, 35);

            // below the two device cards drawn at the top of the page (launcher_view::input_devices)
            constexpr int controls_top = view::device_cards_bottom + 16;
            rumble = view::field(Page::Controls, L"Rumble", 122, controls_top);
            item(rumble, 2, L"Medium");
            item(rumble, 3, L"High");
            item(rumble, 1, L"Low");
            item(rumble, 0, L"Off");
            view::label(Page::Controls,
                        L"A controller works as soon as it is plugged in. Edit keys opens keybinds.ini, where each button "
                        L"of the PlayStation controller has its keys, for each player.",
                        376, controls_top + 47, 562, 42);
            keys_button = view::button(Page::Controls, L"Edit keys…", 108, 375, controls_top + 97, 240, 40);
            controls_hint = view::label(Page::Controls, L"", 632, controls_top + 107, 306, 24);

            change_folder = view::button(Page::Build, L"Choose installation folder…", 107, 375, 140, 270, 38);
            alternate_disc = view::button(Page::Build, L"Set up from disc…", 151, 653, 140, 285, 38);
            check_update = view::button(Page::Build, L"Check for Updates…", 104, 375, 202, 270, 38);
            game_button = view::button(Page::Build, L"Open game folder", 109, 653, 202, 285, 38);
            log_button = view::button(Page::Build, L"Open Log", 102, 375, 270, 270, 38);
            view::button(Page::Build, L"Setup Guide", 101, 653, 270, 285, 38);
            view::label(Page::Build,
                        L"The game folder holds the game built on this PC, its settings (settings.toml) and its mods folder. "
                        L"A launcher update builds the game again from the disc copy kept there.",
                        376, 330, 562, 60);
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
            MONITORINFO m{sizeof(m)};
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
                                L"Select Choose disc… and open the .cue file (with its .bin beside it) or the .chd image "
                                L"made from your own Mega Man Battle & Chase (Europe) disc (SLES-00766).\n\n"
                                L"Choose a writable folder. Portable keeps the game and saves together. Standard "
                                L"adds a Start menu shortcut and stores your saves in your Windows profile.\n\n"
                                L"Allow about 1.2 GB beyond the disc image, 1 GB more on the system drive while the game "
                                L"builds, and internet access for the first build, which takes a few minutes. "
                                L"If the game is already installed, select Use existing installation… on Home.",
                                L"Setup Guide", MB_OK | MB_ICONINFORMATION);
                else
                    open_text(h, source / L"README.md");
            }
            if (LOWORD(wp) == 102) open_text(h, log_path);
            if (LOWORD(wp) == 123 && !standalone) open_folder(h, cards());
            if (LOWORD(wp) == 109 && ready(region)) open_folder(h, game_dir());
            if (LOWORD(wp) == 108 && !child && !reserved && ready(region)) {
                keys_text();
                open_text(h, keys_file());
            }
            if (LOWORD(wp) == 103 && !managed && !child && !reserved) {
                if (standalone) {
                    auto installed = bundle::install(L"Existing");
                    if (!installed.empty()) {
                        bundle::open_launcher(installed);
                        DestroyWindow(h);
                    }
                } else click(false, true);
            }
            if (LOWORD(wp) == 104 && !managed && !child && !reserved) {
                if (!updates::configured()) {
                    if (reinterpret_cast<INT_PTR>(ShellExecuteW(h, L"open", MMBC_RELEASES_W, nullptr, nullptr, SW_SHOWNORMAL)) <= 32)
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
            if (HIWORD(wp) == CBN_SELCHANGE && !child && !reserved && LOWORD(wp) >= 110 && LOWORD(wp) <= 122) {
                store_settings();
                read_settings();
            }
            return 0;
        case WM_APP + 1:
            if (!standalone && !install_location()) return 0;
            if (!pending_disc.empty()) click(true, false, pending_disc);
            else if (!managed && !standalone && !ready(region) && !previous.empty() && !fs::exists(root / L"setup.log"))
                click(false, true);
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
    } catch (const std::exception& e) { MessageBoxA(h, e.what(), "Mega Man Battle & Chase Recomp", MB_ICONERROR); }
    return DefWindowProcW(h, msg, wp, lp);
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
        if (args.size() == 5 && args[0] == L"--apply-update" && (args[1] == L"Portable" || args[1] == L"Standard") &&
            fs::path(args[2]).is_absolute()) {
            // The portable launcher and the updater DLL may both be locked until these processes exit.
            for (size_t i : {3, 4}) {
                DWORD pid = std::stoul(args[i]);
                HANDLE old = OpenProcess(SYNCHRONIZE, FALSE, pid);
                if (!old && GetLastError() == ERROR_INVALID_PARAMETER) continue;
                if (!old) throw std::runtime_error("Windows could not wait for the open launcher to exit.");
                DWORD result = WaitForSingleObject(old, 30000);
                CloseHandle(old);
                if (result != WAIT_OBJECT_0) throw std::runtime_error("Close the running launcher and retry the update.");
            }
            bundle::open_launcher(bundle::install(args[1], args[2]));
            return 0;
        }
        if (args.size() == 4 && args[0] == L"--check-release")
            return updates::worker(reinterpret_cast<HWND>(std::stoull(args[1])), args[2] == L"manual", std::stoul(args[3]));
        if (args.size() == 3 && args[0] == L"--install" && (args[1] == L"Portable" || args[1] == L"Standard") &&
            fs::path(args[2]).is_absolute())
            return bundle::install(args[1], args[2]).empty() ? 1 : 0;
        find_previous(root.parent_path(), previous);
        if (!previous_installations.empty() && previous_installations != root.parent_path())
            find_previous(previous_installations, previous);
        if (managed && !args.empty() && args[0] == L"--prepare-content") return managed_prepare(args);
        if (managed && !args.empty() && args[0] == L"--play") return managed_play(args);
        if (args.size() == 2 && args[0] == L"--setup-disc") pending_disc = fs::absolute(args[1]);
        // A disc image dropped on the launcher.
        else if (args.size() == 1 && !args[0].starts_with(L"--") && fs::is_regular_file(args[0])) pending_disc = fs::absolute(args[0]);
        else if (!args.empty()) {
            if (args[0] == L"--prepare" && args.size() == 2) start(setup(args[1]), true);
            else if (args[0] == L"--update-game" && ready(region) && args.size() == 1) return 0;
            else if (args[0] == L"--update-game" && !previous.empty() && args.size() == 1) start(setup(previous, true), true);
            else throw std::runtime_error("Use --prepare IMAGE for first setup, or --update-game to rebuild an installation.");
            WaitForSingleObject(child, INFINITE);
            return int(finish());
        }
        if (pending_disc.empty() && !portable && open_installed_version()) return 0;
        std::wstring window_class = L"MegaManBattleChaseRecompLauncher";
        if (portable) {
            auto folder = source.parent_path().wstring();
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
        WNDCLASSEXW wc{sizeof(wc)};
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
        auto h = CreateWindowW(wc.lpszClassName, L"Mega Man Battle & Chase Recomp " MMBC_VERSION_W, style, r.left, r.top,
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
        if (args.empty() || (!managed && (args[0] == L"--setup-disc" || args[0] == L"--apply-update" || args[0] == L"/S" ||
                                          !args[0].starts_with(L"--"))))
            MessageBoxA(nullptr, e.what(), "Mega Man Battle & Chase Recomp", MB_ICONERROR);
        else std::fprintf(stderr, "%s\n", e.what());
        return 1;
    }
}
