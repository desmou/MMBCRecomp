// The settings table against the launcher it replaces: the PlayStation 2 launcher's own reading and writing of keys.ini
// (recomp-launcher 1.1.0, windows/LauncherWin.cpp), copied here as the oracle, run on many made-up files.
// tests/test_core.py writes game_settings.h and oracle_profile.h for a made-up game and builds this.
#include "game_settings.h"
#include "oracle_profile.h"
#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <sstream>
#include <string>
#include <vector>

static int failures = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

namespace oracle {
// ---- copied from recomp-launcher 1.1.0 windows/LauncherWin.cpp (game:: replaced by profile::) ----
struct Settings {
    int scale = 1, fps = 0, look = 5, sharp = 1, wide = 0;
    int sync = 0, counter = 0, zone = 0;
    int hdr = 0, paper = 0, peak = 600;
    int prompts = 0;
    std::array<int, profile::options.size()> own = defaults();
    bool operator==(const Settings&) const = default;
    static constexpr std::array<int, profile::options.size()> defaults() {
        std::array<int, profile::options.size()> values{};
        for (size_t i = 0; i < values.size(); ++i) values[i] = profile::options[i].standard;
        return values;
    }
};
const char* const look_words[] = {"crisp", "crisp_edges", "soft", "soft_edges", "sharp", "sharp_edges"};
const char* const sharp_words[] = {"soft", "sharp", "sharpest"};
const char* const sync_words[] = {"fast", "on", "off"};
const char* const counter_words[] = {"off", "on", "graph"};
const int zones[] = {0, 5, 10, 15, 20, 25, 30};
const int papers[] = {0, 80, 100, 120, 160, 200, 240, 280, 320, 400};
const int peaks[] = {0, 400, 600, 800, 1000, 1500, 2000};
const char* const prompt_words[] = {"auto", "original", "playstation", "xbox", "switch"};
std::string squash(const std::string& text) {
    std::string out;
    for (unsigned char c : text)
        if (std::isalnum(c)) out += static_cast<char>(std::tolower(c));
    return out;
}
std::string trim(const std::string& s) {
    size_t a = 0, b = s.size();
    while (a < b && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}
std::string line_value(const std::string& text, const std::string& name) {
    std::string found;
    std::istringstream rows(text);
    for (std::string row; std::getline(rows, row);) {
        row = trim(row);
        if (row.empty() || row[0] == '#' || row[0] == ';' || row[0] == '[') continue;
        if (auto hash = row.find(" #"); hash != std::string::npos) row = trim(row.substr(0, hash));
        auto eq = row.find('=');
        if (eq != std::string::npos && squash(row.substr(0, eq)) == name) found = squash(row.substr(eq + 1));
    }
    return found;
}
std::string with_line(const std::string& text, const std::string& name, const std::string& line) {
    std::vector<std::string> rows;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        rows.push_back(text.substr(pos, end == std::string::npos ? std::string::npos : end - pos));
        pos = end == std::string::npos ? text.size() : end + 1;
    }
    int found = -1;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        auto t = trim(rows[i]);
        auto eq = t.find('=');
        if (eq != std::string::npos && t[0] != '#' && t[0] != ';' && squash(t.substr(0, eq)) == name) found = i;
    }
    if (found >= 0) rows[found] = line + (!rows[found].empty() && rows[found].back() == '\r' ? "\r" : "");
    else rows.push_back(line);
    std::string out;
    for (const auto& row : rows) out += row + "\n";
    return out;
}
Settings parse_settings(const std::string& text) {
    Settings s;
    if (auto v = line_value(text, "scale"); v.size() == 1 && v[0] >= '1' && v[0] <= '6') s.scale = v[0] - '0';
    if (auto v = line_value(text, "fps"); !v.empty()) {
        int n = std::atoi(v.c_str());
        if (n >= 70 && n <= 480) s.fps = n;
    }
    auto look = line_value(text, "look"), sharp = line_value(text, "sharp2d");
    for (int i = 0; i < 6; ++i) if (look == squash(look_words[i]) || look == std::to_string(i)) s.look = i;
    for (int i = 0; i < 3; ++i) if (sharp == sharp_words[i] || sharp == std::to_string(i)) s.sharp = i;
    auto wide = line_value(text, "widescreen");
    if (wide == "on" || wide == "1" || wide == "yes" || wide == "169") s.wide = 1;
    if (profile::ultrawide && (wide == "ultrawide" || wide == "2" || wide == "fill")) s.wide = 2;
    auto sync = line_value(text, "vsync"), counter = line_value(text, "showfps"), zone = line_value(text, "stickdeadzone");
    for (int i = 0; i < 3; ++i) if (sync == sync_words[i]) s.sync = i;
    if (sync == "1" || sync == "yes") s.sync = 1;
    if (sync == "0" || sync == "no") s.sync = 2;
    for (int i = 0; i < 3; ++i) if (counter == counter_words[i] || counter == std::to_string(i)) s.counter = i;
    if (!zone.empty() && zone.back() == '%') zone.pop_back();
    if (zone.size() && zone.size() <= 2 && std::all_of(zone.begin(), zone.end(), ::isdigit)) s.zone = std::min(std::stoi(zone), 50);
    auto hdr = line_value(text, "hdr"), paper = line_value(text, "hdrpaperwhite"), peak = line_value(text, "hdrpeak");
    if (hdr == "on" || hdr == "1" || hdr == "yes" || hdr == "auto") s.hdr = 1;
    if (paper.ends_with("nits")) paper.resize(paper.size() - 4);
    if (paper == "windows" || paper == "auto" || paper == "0") s.paper = 0;
    else if (paper.size() && paper.size() <= 4 && std::all_of(paper.begin(), paper.end(), ::isdigit) && std::stoi(paper) >= 40 && std::stoi(paper) <= 1000)
        s.paper = std::stoi(paper);
    if (peak.ends_with("nits")) peak.resize(peak.size() - 4);
    if (peak == "off" || peak == "0" || peak == "no") s.peak = 0;
    else if (peak.size() && peak.size() <= 5 && std::all_of(peak.begin(), peak.end(), ::isdigit) && std::stoi(peak) >= 100 && std::stoi(peak) <= 10000)
        s.peak = std::stoi(peak);
    auto prompts = line_value(text, "buttonprompts");
    for (int i = 0; i < 5; ++i) if (prompts == prompt_words[i]) s.prompts = i;
    if (prompts == "automatic") s.prompts = 0;
    if (prompts == "game" || prompts == "ps2") s.prompts = 1;
    if (prompts == "ps" || prompts == "psx") s.prompts = 2;
    if (prompts == "nintendo" || prompts == "nintendoswitch") s.prompts = 4;
    for (size_t i = 0; i < profile::options.size(); ++i) {
        auto value = line_value(text, profile::options[i].key);
        if (value == "on" || value == "1" || value == "yes") s.own[i] = 1;
        if (value == "off" || value == "0" || value == "no") s.own[i] = 0;
    }
    return s;
}
std::string settings_text(std::string text, const Settings& was, const Settings& now) {
    if (now.scale != was.scale) text = with_line(text, "scale", "scale = " + std::to_string(now.scale));
    if (now.fps != was.fps) text = with_line(text, "fps", "fps = " + (now.fps ? std::to_string(now.fps) : std::string("off")));
    if (now.look != was.look) text = with_line(text, "look", std::string("look = ") + look_words[now.look]);
    if (now.sharp != was.sharp) text = with_line(text, "sharp2d", std::string("sharp_2d = ") + sharp_words[now.sharp]);
    if (now.wide != was.wide)
        text = with_line(text, "widescreen", now.wide == 2 ? "widescreen = ultrawide" : now.wide ? "widescreen = on" : "widescreen = off");
    if (now.sync != was.sync) text = with_line(text, "vsync", std::string("vsync = ") + sync_words[now.sync]);
    if (now.counter != was.counter) text = with_line(text, "showfps", std::string("show_fps = ") + counter_words[now.counter]);
    if (now.zone != was.zone) text = with_line(text, "stickdeadzone", "stick_deadzone = " + std::to_string(now.zone));
    if (now.hdr != was.hdr) text = with_line(text, "hdr", now.hdr ? "hdr = on" : "hdr = off");
    if (now.paper != was.paper)
        text = with_line(text, "hdrpaperwhite", "hdr_paper_white = " + (now.paper ? std::to_string(now.paper) : std::string("windows")));
    if (now.peak != was.peak) text = with_line(text, "hdrpeak", "hdr_peak = " + (now.peak ? std::to_string(now.peak) : std::string("off")));
    if (now.prompts != was.prompts) text = with_line(text, "buttonprompts", std::string("button_prompts = ") + prompt_words[now.prompts]);
    for (size_t i = 0; i < profile::options.size(); ++i)
        if (now.own[i] != was.own[i])
            text = with_line(text, profile::options[i].key, std::string(profile::options[i].name) + (now.own[i] ? " = on" : " = off"));
    return text;
}
Settings automatic_settings(int width, int height, int hz) {
    Settings s;
    const int lines = std::min(height, width * 3 / 4);
    s.scale = std::clamp((lines + profile::picture_lines - 1) / profile::picture_lines, 1, 6);
    for (int rate : {120, 180, 240})
        if (hz >= rate - 5 && hz <= rate + 5) s.fps = rate;
    return s;
}
// managed_play's reading of RecompLauncher's arguments (the window mode apart: it is for the run only).
bool play(const std::vector<std::string>& args, Settings& settings, bool& fullscreen) {
    auto word = [](const std::string& arg, size_t from) { return arg.substr(from); };
    for (const auto& arg : args) {
        bool known = false;
        if (arg == "--fullscreen" || arg == "--windowed") { fullscreen = arg == "--fullscreen"; known = true; }
        else if (arg.starts_with("--scale=") && arg.size() == 9 && arg[8] >= '1' && arg[8] <= '6') { settings.scale = arg[8] - '0'; known = true; }
        else if (arg == "--fps=off" || arg == "--fps=60") { settings.fps = 0; known = true; }
        else if (arg == "--fps=120" || arg == "--fps=180" || arg == "--fps=240") { settings.fps = std::stoi(arg.substr(6)); known = true; }
        else if (arg.starts_with("--look=")) {
            for (int n = 0; n < 6; ++n) if (word(arg, 7) == look_words[n]) { settings.look = n; known = true; }
        } else if (arg.starts_with("--sharp-2d=")) {
            for (int n = 0; n < 3; ++n) if (word(arg, 11) == sharp_words[n]) { settings.sharp = n; known = true; }
        } else if (arg == "--aspect=4:3" || arg == "--aspect=16:9" || (profile::ultrawide && arg == "--aspect=ultrawide")) {
            settings.wide = arg == "--aspect=ultrawide" ? 2 : arg == "--aspect=16:9" ? 1 : 0;
            known = true;
        }
        else if (arg.starts_with("--vsync=")) {
            for (int n = 0; n < 3; ++n) if (word(arg, 8) == sync_words[n]) { settings.sync = n; known = true; }
        } else if (arg.starts_with("--fps-counter=")) {
            for (int n = 0; n < 3; ++n) if (word(arg, 14) == counter_words[n]) { settings.counter = n; known = true; }
        } else if (arg.starts_with("--stick-deadzone=")) {
            for (int z : zones) if (word(arg, 17) == std::to_string(z)) { settings.zone = z; known = true; }
        } else if (arg == "--hdr=off" || arg == "--hdr=on") { settings.hdr = arg == "--hdr=on"; known = true; }
        else if (arg.starts_with("--hdr-paper-white=")) {
            for (int n : papers) if (word(arg, 18) == (n ? std::to_string(n) : "windows")) { settings.paper = n; known = true; }
        } else if (arg.starts_with("--hdr-peak=")) {
            for (int n : peaks) if (word(arg, 11) == (n ? std::to_string(n) : "off")) { settings.peak = n; known = true; }
        } else if (arg.starts_with("--button-prompts=")) {
            for (int n = 0; n < 5; ++n) if (word(arg, 17) == prompt_words[n]) { settings.prompts = n; known = true; }
        }
        for (size_t n = 0; n < profile::options.size(); ++n)
            if (arg == std::string(profile::options[n].flag) + "=on" || arg == std::string(profile::options[n].flag) + "=off") {
                settings.own[n] = arg.ends_with("=on");
                known = true;
            }
        if (!known) return false;
    }
    return true;
}
// ---- end of the copy ----

// The old values as the table's.
core::Values values(const Settings& s, bool fullscreen) {
    core::Values v;
    for (const auto& setting : game::settings) {
        const std::string name(setting.name);
        std::string value;
        if (name == "scale") value = std::to_string(s.scale);
        else if (name == "fps") value = s.fps ? std::to_string(s.fps) : "off";
        else if (name == "look") value = look_words[s.look];
        else if (name == "sharp_2d") value = sharp_words[s.sharp];
        else if (name == "aspect") value = s.wide == 2 ? "ultrawide" : s.wide ? "on" : "off";
        else if (name == "vsync") value = sync_words[s.sync];
        else if (name == "fps_counter") value = counter_words[s.counter];
        else if (name == "stick_deadzone") value = std::to_string(s.zone);
        else if (name == "hdr") value = s.hdr ? "on" : "off";
        else if (name == "hdr_paper_white") value = s.paper ? std::to_string(s.paper) : "windows";
        else if (name == "hdr_peak") value = s.peak ? std::to_string(s.peak) : "off";
        else if (name == "button_prompts") value = prompt_words[s.prompts];
        else if (name == "window") value = fullscreen ? "1" : "0";
        else
            for (size_t i = 0; i < profile::options.size(); ++i)
                if (name == profile::options[i].name) value = s.own[i] ? "on" : "off";
        v.value.push_back(value);
    }
    return v;
}
}

static std::mt19937 rng(20261218);
static int pick(int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); }
template <class T> static const T& any(const std::vector<T>& list) { return list[pick(static_cast<int>(list.size()))]; }

static std::string made_up_file() {
    std::vector<std::string> names = {"scale", "fps", "look", "sharp_2d", "Sharp 2D", "widescreen", "vsync", "show_fps",
                                      "stick_deadzone", "hdr", "hdr_paper_white", "hdr peak", "button_prompts", "keys", "w"};
    for (const auto& o : profile::options) names.push_back(o.name);
    std::vector<std::string> values = {"1", "2", "3", "6", "7", "0", "off", "on", "yes", "no", "16:9", "ultrawide", "fill",
                                       "120", "144", "60", "100", "480", "481", "70", "69", "120fps", "sharp", "sharp_edges",
                                       "Crisp Edges", "soft", "sharpest", "5", "4", "fast", "graph", "10%", "07", "99", "123",
                                       "200 nits", "40", "1000", "1001", "0nits", "windows", "auto", "automatic", "600nits",
                                       "10000", "PS2", "psx", "Nintendo Switch", "xbox", "game", ""};
    std::vector<std::string> prefix = {"", "", "", "# ", ";", "[", "  "};
    std::string text;
    int rows = pick(12);
    for (int i = 0; i < rows; ++i) {
        text += any(prefix) + any(names) + (pick(2) ? " = " : "=") + any(values);
        if (pick(5) == 0) text += " # a comment";
        text += pick(4) == 0 ? "\r\n" : "\n";
    }
    if (pick(3) == 0 && !text.empty()) text.pop_back();
    return text;
}

static oracle::Settings made_up_settings() {
    oracle::Settings s;
    s.scale = 1 + pick(6);
    const int rates[] = {0, 120, 180, 240};
    s.fps = rates[pick(4)];
    s.look = pick(6);
    s.sharp = pick(3);
    s.wide = pick(profile::ultrawide ? 3 : 2);
    s.sync = pick(3);
    s.counter = pick(3);
    s.zone = oracle::zones[pick(7)];
    s.hdr = pick(2);
    s.paper = oracle::papers[pick(10)];
    s.peak = oracle::peaks[pick(7)];
    s.prompts = pick(5);
    for (auto& o : s.own) o = pick(2);
    return s;
}

int main() {
    const std::span<const core::Setting> table(game::settings);
    const auto standard = core::defaults(table, {}, profile::picture_lines);
    CHECK(standard == oracle::values(oracle::Settings{}, false));
    // Reading: whatever the file says, the same values.
    for (int n = 0; n < 20000; ++n) {
        auto text = made_up_file();
        auto mine = core::read(table, text, "", standard);
        auto theirs = oracle::values(oracle::parse_settings(text), false);
        CHECK(mine == theirs);
        if (mine != theirs) { std::fprintf(stderr, "file:\n%s\n", text.c_str()); break; }
    }
    // Writing: from what a file says to other values, the same file.
    for (int n = 0; n < 20000; ++n) {
        auto text = made_up_file();
        auto was = oracle::parse_settings(text);
        auto now = pick(3) ? made_up_settings() : was;
        auto mine = core::write_keys(table, text, core::read(table, text, "", standard), oracle::values(now, false));
        auto theirs = oracle::settings_text(text, was, now);
        CHECK(mine == theirs);
        if (mine != theirs) { std::fprintf(stderr, "file:\n%s\nmine:\n%s\ntheirs:\n%s\n", text.c_str(), mine.c_str(), theirs.c_str()); break; }
    }
    // The first start's settings for each kind of screen.
    for (int width : {640, 800, 1024, 1280, 1366, 1600, 1920, 2560, 3440, 3840, 5120, 7680})
        for (int height : {480, 600, 720, 768, 900, 1080, 1200, 1440, 1600, 2160, 4320})
            for (int hz : {0, 50, 59, 60, 75, 100, 115, 119, 120, 125, 126, 144, 165, 175, 180, 185, 200, 235, 240, 245, 360}) {
                auto mine = core::defaults(table, {width, height, hz}, profile::picture_lines);
                CHECK(mine == oracle::values(oracle::automatic_settings(width, height, hz), false));
            }
    // RecompLauncher's Play arguments: the same accepted, the same refused, the same values.
    std::vector<std::string> words = {"--fullscreen", "--windowed", "--scale=1", "--scale=6", "--scale=7", "--scale=", "--fps=off",
                                      "--fps=60", "--fps=120", "--fps=144", "--look=sharp_edges", "--look=crisp", "--look=5",
                                      "--sharp-2d=sharpest", "--aspect=4:3", "--aspect=16:9", "--aspect=ultrawide",
                                      "--vsync=on", "--vsync=1", "--fps-counter=graph", "--stick-deadzone=10",
                                      "--stick-deadzone=12", "--hdr=on", "--hdr=auto", "--hdr-paper-white=windows",
                                      "--hdr-paper-white=200", "--hdr-paper-white=0", "--hdr-peak=off", "--hdr-peak=2000",
                                      "--button-prompts=xbox", "--button-prompts=ps", "--frames", "600", "--window"};
    for (const auto& o : profile::options) {
        words.push_back(std::string(o.flag) + "=on");
        words.push_back(std::string(o.flag) + "=off");
        words.push_back(std::string(o.flag) + "=1");
    }
    for (int n = 0; n < 20000; ++n) {
        std::vector<std::string> args;
        for (int i = pick(5); i > 0; --i) args.push_back(any(words));
        auto was = made_up_settings();
        bool full = pick(2), old_full = full;
        auto theirs = was;
        bool ok = oracle::play(args, theirs, old_full);
        auto kept = oracle::values(was, full), run = kept;
        std::vector<std::string> ignored;
        auto unknown = core::apply_play(table, args, kept, run, false, ignored);
        CHECK(unknown.empty() == ok);
        if (ok) {
            CHECK(kept == oracle::values(theirs, full));         // the window mode is not kept
            CHECK(run == oracle::values(theirs, old_full));     // ... but is this run's
        }
    }
    // On Linux, HDR's arguments are passed over and named.
    {
        auto kept = standard, run = standard;
        std::vector<std::string> ignored;
        std::vector<std::string> args = {"--hdr=on", "--scale=2"};
        CHECK(core::apply_play(table, args, kept, run, true, ignored).empty());
        CHECK(ignored.size() == 1 && ignored[0] == "--hdr=on");
    }
    // launcher.ini: the window mode, as the 1.1.0 launcher wrote it ([Launcher] Fullscreen=1) and reads it back.
    {
        auto v = core::read(table, "", "[Launcher]\r\nFullscreen=1\r\n", standard);
        CHECK(v == oracle::values(oracle::Settings{}, true));
        CHECK(core::game_arguments(table, v) == std::vector<std::string>{"--fullscreen"});
        CHECK(core::game_arguments(table, standard) == std::vector<std::string>{"--window"});
        CHECK(core::write_launcher(table, "", v) == "[Launcher]\nFullscreen=1\n");
        CHECK(core::write_launcher(table, "[Launcher]\r\nfullscreen=1\r\n", standard) == "[Launcher]\r\nfullscreen=0\r\n");
        CHECK(core::write_launcher(table, "", v, true) == "[Launcher]\r\nFullscreen=1\r\n");  // as WritePrivateProfileString writes it
        CHECK(core::ini_value("disc=C:\\a b\\c.cue\nfullscreen=0\n", "DISC") == "C:\\a b\\c.cue");
    }
    // Labels: an unlisted number shows as the profile says.
    for (const auto& s : game::settings) {
        if (s.name == "fps") CHECK(core::label_of(s, "144") == "144 fps");
        if (s.name == "hdr_peak") CHECK(core::label_of(s, "700") == "Up to 700 nits");
        if (s.name == "stick_deadzone") CHECK(core::label_of(s, "0") == "The game's own");
    }
    std::printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
