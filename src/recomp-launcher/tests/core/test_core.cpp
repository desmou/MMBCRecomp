// Tests of the portable core: made-up games in a temporary folder given as the only argument.
// tests/test_core.py compiles and runs this for Windows and, where it can, for Linux.
#include "../../core/layout.h"
#include "../../core/move.h"
#include "../../core/build.h"
#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;
using namespace core;

static int failures = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

static fs::path base;
static void put(const fs::path& path, const std::string& text) {
    fs::create_directories(path.parent_path());
    std::ofstream(path, std::ios::binary) << text;
}
static std::string get(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}
static void age(const fs::path& path, int days) {
    fs::last_write_time(path, fs::file_time_type::clock::now() - std::chrono::hours(24 * days));
}
static fs::path fresh(const char* name) {
    auto folder = base / name;
    std::error_code ec;
    fs::remove_all(folder, ec);
    fs::create_directories(folder);
    return folder;
}
static Facts windows_facts(const fs::path& account, const fs::path& program) {
    Facts f;
    f.windows = true;
    f.program = program;
    f.app = "Made Up Recomp";
    f.id = "made-up-recomp";
    f.support = "0123456789abcdef";
    f.build = "5";
    f.local_appdata = account / "Local";
    f.roaming_appdata = account / "Roaming";
    f.programs = account / "Programs";
    return f;
}
static Facts linux_facts(const fs::path& home, const fs::path& program) {
    Facts f = windows_facts(home, program);
    f.windows = false;
    f.data_home = home / ".local/share";
    f.bin_home = home / ".local/bin";
    f.cache_home = home / ".cache";
    return f;
}
static const PlayerFiles saturn{{"launcher.ini", "settings.ini", "saves", "screenshots", "pictures", "picture.png", "soundtrack"}};
static const PlayerFiles ps2{{"launcher.ini", "keys.ini", "Memory Cards", "states", "reports", "switches.txt"}};
static size_t count_files(const fs::path& folder) {
    size_t n = 0;
    for (auto& e : fs::recursive_directory_iterator(folder)) n += e.is_regular_file();
    return n;
}

static void layouts() {
    auto account = fresh("layouts");
    // Windows Standard in the default folder: local in %LOCALAPPDATA%, the player's files in %APPDATA%.
    auto program = account / "Programs/Made Up Recomp/5/Made Up Recomp.exe";
    put(program, "exe");
    put(program.parent_path() / "installed.txt", "");
    auto l = decide(windows_facts(account, program));
    CHECK(l.mode == Mode::Standard);
    CHECK(!l.chosen_folder);
    CHECK(l.local == account / "Local/Made Up Recomp");
    CHECK(l.user == account / "Roaming/Made Up Recomp");
    CHECK(l.source == account / "Local/Made Up Recomp/Source/0123456789abcdef");
    CHECK(l.tools == l.local / "Tools");
    CHECK(l.standard_root == account / "Programs/Made Up Recomp");
    // ... in a folder the player chose: local stays in its Data.
    auto chosen = account / "Games/Made Up/7/Made Up Recomp.exe";
    put(chosen, "exe");
    put(chosen.parent_path() / "installed.txt", "");
    l = decide(windows_facts(account, chosen));
    CHECK(l.mode == Mode::Standard && l.chosen_folder);
    CHECK(l.local == account / "Games/Made Up/Data");
    // The folder name is compared without regard to case.
    auto shouting = account / "PROGRAMS/MADE UP RECOMP/6/Made Up Recomp.exe";
    put(shouting, "exe");
    put(shouting.parent_path() / "installed.txt", "");
#ifdef _WIN32
    CHECK(!decide(windows_facts(account, shouting)).chosen_folder);
#endif
    // Portable: portable.txt, or a Data folder an earlier launcher made.
    auto portable = account / "Portable/Made Up Recomp.exe";
    put(portable, "exe");
    CHECK(decide(windows_facts(account, portable)).mode == Mode::Standalone);
    put(portable.parent_path() / "Data/updates.ini", "[Launcher]\n");
    CHECK(decide(windows_facts(account, portable)).mode == Mode::Standalone);  // a downloaded PS2 launcher's update box
    put(portable.parent_path() / "Data/launcher.ini", "");
    l = decide(windows_facts(account, portable));
    CHECK(l.mode == Mode::Portable && l.user == l.local && l.local == account / "Portable/Data");
    auto marked = account / "Marked/Made Up Recomp.exe";
    put(marked, "exe");
    put(marked.parent_path() / "portable.txt", "5\n");
    CHECK(decide(windows_facts(account, marked)).mode == Mode::Portable);
    // RecompLauncher: its folder, the sources and tools under cache.
    auto f = windows_facts(account, portable);
    f.managed = true;
    f.managed_data = account / "Library/made-up";
    l = decide(f);
    CHECK(l.mode == Mode::Managed && l.user == f.managed_data && l.local == f.managed_data);
    CHECK(l.source == f.managed_data / "cache/support/0123456789abcdef");
    CHECK(l.tools == f.managed_data / "cache/tools");
    f.managed_data = "relative/folder";
    bool refused = false;
    try { decide(f); } catch (const std::runtime_error&) { refused = true; }
    CHECK(refused);
    f.managed_data.clear();
    CHECK(decide(f).local == portable.parent_path() / "recompdata");
    // Linux Standard: ~/.local/bin/<id>, everything in ~/.local/share/<id>.
    auto home = fresh("home");
    auto bin = home / ".local/bin/made-up-recomp";
    put(bin, "elf");
    l = decide(linux_facts(home, bin));
    CHECK(l.mode == Mode::Standard && l.user == l.local && l.local == home / ".local/share/made-up-recomp");
    auto unpacked = home / "Downloads/Made-Up-Recomp/Made-Up-Recomp-Linux-x64";
    put(unpacked, "elf");
    CHECK(decide(linux_facts(home, unpacked)).mode == Mode::Standalone);
    put(unpacked.parent_path() / "Data/settings.ini", "");
    CHECK(decide(linux_facts(home, unpacked)).mode == Mode::Portable);
}

static void ps2_standard() {
    auto account = fresh("ps2-standard");
    auto root = account / "Programs/Made Up Recomp";
    // An earlier launcher (4) with its build and tools in Data beside it, and the player's files where they stay.
    put(root / "4/Made Up Recomp.exe", "old exe");
    put(root / "4/installed.txt", "");
    put(root / "4/Source/scripts/prepare_windows.ps1", "worker");
    put(root / "Data/Installations/aaaaaaaaaaaaaaaa/TEST-00000/ready", "TEST-00000\n");
    put(root / "Data/Tools/portable/env.ps1", "tools");
    // Its build folders, configured with the tools where they were.
    const auto build = root / "Data/Installations/aaaaaaaaaaaaaaaa/TEST-00000/build";
    for (const char* name : {"tools", "native-made"}) {
        put(build / name / "CMakeCache.txt", "CMAKE_CXX_COMPILER:FILEPATH=Data/Tools/portable/llvm-mingw/bin/clang++.exe\n");
        put(build / name / "CMakeFiles/rules.txt", "rules");
        put(build / name / "build.ninja", "ninja");
        put(build / name / "objects/game.obj", "object");
    }
    put(account / "Roaming/Made Up Recomp/keys.ini", "scale = 3\n");
    put(root / "5/Made Up Recomp.exe", "new exe");
    put(root / "5/installed.txt", "");
    auto f = windows_facts(account, root / "5/Made Up Recomp.exe");
    auto l = decide(f);
    auto p = plan(l, f, ps2);
    CHECK(p.steps.size() == 3);
    CHECK(p.steps.size() == 3 && p.steps[0].kind == Step::Move && p.steps[1].kind == Step::Link && p.steps[2].kind == Step::Forget);
    CHECK(p.told.size() == 1);
    run(p, l.local / "moving.journal", l.logs / "moved.log");
    CHECK(get(l.installations / "aaaaaaaaaaaaaaaa/TEST-00000/ready") == "TEST-00000\n");
    // The build folders lost their configuration and kept their compiled files.
    const auto moved = l.installations / "aaaaaaaaaaaaaaaa/TEST-00000/build";
    for (const char* name : {"tools", "native-made"}) {
        CHECK(!fs::exists(moved / name / "CMakeCache.txt") && !fs::exists(moved / name / "CMakeFiles"));
        CHECK(!fs::exists(moved / name / "build.ninja"));
        CHECK(get(moved / name / "objects/game.obj") == "object");
    }
    CHECK(get(l.logs / "moved.log").find("forgot the build configuration in ") != std::string::npos);
    CHECK(get(l.tools / "portable/env.ps1") == "tools");
    CHECK(system::is_link(root / "Data"));
    // The kept launcher still finds its build through the link.
    CHECK(get(root / "Data/Installations/aaaaaaaaaaaaaaaa/TEST-00000/ready") == "TEST-00000\n");
    CHECK(get(account / "Roaming/Made Up Recomp/keys.ini") == "scale = 3\n");
    CHECK(!fs::exists(l.local / "moving.journal"));
    CHECK(get(l.logs / "moved.log").find("linked") != std::string::npos);
    // A second start finds nothing to do.
    CHECK(plan(l, f, ps2).steps.empty());
    // A link is removed without what it leads to.
    system::remove_link(root / "Data");
    CHECK(!fs::exists(root / "Data") && fs::exists(l.tools / "portable/env.ps1"));
}

static void saturn_standard() {
    auto account = fresh("saturn-standard");
    auto local = account / "Local/Made Up Recomp", user = account / "Roaming/Made Up Recomp";
    // Before v2: the program alone in Programs\<app>, everything in %LOCALAPPDATA%\<app>.
    put(account / "Programs/Made Up Recomp/Made Up Recomp.exe", "old exe");
    put(local / "launcher.ini", "[Launcher]\ndisc=C:\\discs\\game.cue\n");
    put(local / "settings.ini", "older settings");
    put(local / "saves/backup.bin", "the save");
    put(local / "saves/state1.bin", "a state");
    put(local / "screenshots/one.png", "png");
    put(local / "Installations/bbbbbbbbbbbbbbbb/T-0000/ready", "T-0000 0.1.0\n");
    put(local / "Source/1111111111111111/unpacked.txt", "complete");
    // The player already has a newer settings.ini in the new place (say, from a test of v2), and the same state.
    put(user / "settings.ini", "newer settings");
    put(user / "saves/state1.bin", "a state");
    age(local / "settings.ini", 3);
    put(account / "Programs/Made Up Recomp/5/Made Up Recomp.exe", "new exe");
    put(account / "Programs/Made Up Recomp/5/installed.txt", "");
    auto f = windows_facts(account, account / "Programs/Made Up Recomp/5/Made Up Recomp.exe");
    auto l = decide(f);
    auto p = plan(l, f, saturn);
    // launcher.ini, settings.ini, saves (+ link), screenshots (+ link)
    CHECK(p.steps.size() == 6);
    run(p, l.local / "moving.journal", l.logs / "moved.log");
    CHECK(get(user / "launcher.ini").find("game.cue") != std::string::npos);
    CHECK(get(user / "settings.ini") == "newer settings");
    bool kept = false;
    for (auto& e : fs::directory_iterator(user))
        if (e.path().filename().string().starts_with("settings (earlier ")) kept = get(e.path()) == "older settings";
    CHECK(kept);
    CHECK(get(user / "saves/backup.bin") == "the save");
    CHECK(count_files(user / "saves") == 2);  // the same state was not kept twice
    CHECK(system::is_link(local / "saves") && get(local / "saves/backup.bin") == "the save");
    CHECK(!fs::exists(local / "settings.ini") && !fs::exists(local / "launcher.ini"));
    // What can be made again stays in local.
    CHECK(fs::exists(local / "Installations/bbbbbbbbbbbbbbbb/T-0000/ready"));
    CHECK(fs::exists(local / "Source/1111111111111111/unpacked.txt"));
    CHECK(plan(l, f, saturn).steps.empty());
}

static void newer_from() {
    // The file being moved is the newer: it takes the name, and the one that was there is kept beside it.
    auto account = fresh("newer-from");
    auto local = account / "Local/Made Up Recomp", user = account / "Roaming/Made Up Recomp";
    put(local / "settings.ini", "newer");
    put(user / "settings.ini", "older");
    age(user / "settings.ini", 2);
    put(account / "Programs/Made Up Recomp/5/installed.txt", "");
    auto f = windows_facts(account, account / "Programs/Made Up Recomp/5/Made Up Recomp.exe");
    auto l = decide(f);
    run(plan(l, f, saturn), l.local / "moving.journal", l.logs / "moved.log");
    CHECK(get(user / "settings.ini") == "newer");
    CHECK(count_files(user) == 2);
}

static void ps2_portable() {
    auto folder = fresh("ps2-portable");
    put(folder / "Made Up Recomp.exe", "exe");
    put(folder / "portable.txt", "4");
    put(folder / "launcher-support.txt", "digest");
    put(folder / "WinSparkle.dll", "dll");
    put(folder / "Source/scripts/prepare_windows.ps1", "worker");
    put(folder / "Notices/WinSparkle.txt", "notice");
    put(folder / "Data/updates.ini", "[Launcher]\nAutomaticChecks=0\n");
    put(folder / "Data/keys.ini", "scale = 2\n");
    put(folder / "Data/Memory Cards/game.ps2", "card");
    auto f = windows_facts(folder, folder / "Made Up Recomp.exe");
    auto l = decide(f);
    CHECK(l.mode == Mode::Portable);
    run(plan(l, f, ps2), l.local / "moving.journal", l.logs / "moved.log");
    for (const char* name : {"Source", "Notices", "WinSparkle.dll", "launcher-support.txt"}) CHECK(!fs::exists(folder / name));
    CHECK(get(folder / "Data/Updater/updates.ini").find("AutomaticChecks=0") != std::string::npos);
    CHECK(get(folder / "Data/Memory Cards/game.ps2") == "card");
    CHECK(get(folder / "portable.txt") == "4");  // not rewritten
    for (auto& e : fs::directory_iterator(folder)) CHECK(!e.path().filename().string().starts_with(".old-"));
}

static void saturn_portable() {
    auto folder = fresh("saturn-portable");
    put(folder / "Made Up Recomp.exe", "exe");
    put(folder / "Data/launcher.ini", "");
    put(folder / "Data/saves/backup.bin", "save");
    auto f = windows_facts(folder, folder / "Made Up Recomp.exe");
    auto l = decide(f);
    auto p = plan(l, f, saturn);
    CHECK(p.steps.size() == 1 && p.steps[0].kind == Step::Write);
    run(p, l.local / "moving.journal", l.logs / "moved.log");
    CHECK(get(folder / "portable.txt") == "5\n");
    CHECK(get(folder / "Data/saves/backup.bin") == "save");
}

static void linux_moves() {
    auto home = fresh("linux");
    // Saturn before v2: ~/.local/share/<app>. PlayStation 2 before v2: tools in ~/.cache/<id>.
    put(home / ".local/share/Made Up Recomp/saves/backup.bin", "save");
    put(home / ".local/share/Made Up Recomp/launcher.ini", "disc=/discs/game.cue\n");
    put(home / ".cache/made-up-recomp/libraries-0000/lib.a", "lib");
    put(home / ".local/share/made-up-recomp/Installations/aaaaaaaaaaaaaaaa/TEST-00000/build/native-made/CMakeCache.txt",
        "WGPU_DIR:PATH=.cache/made-up-recomp/libraries-0000\n");
    put(home / ".local/bin/made-up-recomp", "elf");
    auto f = linux_facts(home, home / ".local/bin/made-up-recomp");
    f.windows = false;
    auto l = decide(f);
    auto p = plan(l, f, saturn);
    CHECK(p.steps.size() == 4 && p.steps[3].kind == Step::Forget);
    run(p, l.local / "moving.journal", l.logs / "moved.log");
    CHECK(get(home / ".local/share/made-up-recomp/saves/backup.bin") == "save");
    CHECK(!fs::exists(home / ".local/share/made-up-recomp/Installations/aaaaaaaaaaaaaaaa/TEST-00000/build/native-made/CMakeCache.txt"));
    CHECK(system::is_link(home / ".local/share/Made Up Recomp"));
    CHECK(get(home / ".local/share/made-up-recomp/Tools/libraries-0000/lib.a") == "lib");
    CHECK(!fs::exists(home / ".cache/made-up-recomp"));
}

static void linux_portable() {
    // The PlayStation 2 Linux archive before v2, unpacked over by a newer one: Data beside the program makes it Portable,
    // and the folder of unpacked files and the icon the script needed go.
    auto folder = fresh("linux-portable");
    put(folder / "made-up-recomp", "elf");
    put(folder / "icon.png", "png");
    put(folder / "recomplauncher.json", "{}");
    put(folder / "Source/scripts/prepare_linux.sh", "worker");
    put(folder / "Data/keys.ini", "scale = 2\n");
    put(folder / "Data/Installations/0123456789abcdef/TEST-00000/ready", "TEST-00000\n");
    auto f = linux_facts(fresh("linux-portable-home"), folder / "made-up-recomp");
    auto l = decide(f);
    CHECK(l.mode == Mode::Portable);
    run(plan(l, f, ps2), l.local / "moving.journal", l.logs / "moved.log");
    CHECK(!fs::exists(folder / "Source") && !fs::exists(folder / "icon.png"));
    CHECK(get(folder / "recomplauncher.json") == "{}" && get(folder / "Data/keys.ini") == "scale = 2\n");
    CHECK(get(folder / "portable.txt") == "5\n");
    for (auto& e : fs::directory_iterator(folder)) CHECK(!e.path().filename().string().starts_with(".old-"));
    // A folder of that name that is not the launcher's stays.
    auto other = fresh("linux-portable-other");
    put(other / "made-up-recomp", "elf");
    put(other / "Source/notes.txt", "mine");
    put(other / "Data/keys.ini", "");
    auto g = linux_facts(fresh("linux-portable-home2"), other / "made-up-recomp");
    auto m = decide(g);
    run(plan(m, g, ps2), m.local / "moving.journal", m.logs / "moved.log");
    CHECK(get(other / "Source/notes.txt") == "mine");
}

static void copies() {
    // Across drives a move is a copy, checked, then the original removed.
    auto account = fresh("copies");
    auto local = account / "Local/Made Up Recomp", user = account / "Roaming/Made Up Recomp";
    put(local / "saves/backup.bin", std::string(3 << 20, 'x'));
    put(local / "saves/deep/er/state.bin", "state");
    put(account / "Programs/Made Up Recomp/5/installed.txt", "");
    auto f = windows_facts(account, account / "Programs/Made Up Recomp/5/Made Up Recomp.exe");
    auto l = decide(f);
    copy_always = true;
    run(plan(l, f, saturn), l.local / "moving.journal", l.logs / "moved.log");
    copy_always = false;
    CHECK(get(user / "saves/backup.bin").size() == (3u << 20));
    CHECK(get(user / "saves/deep/er/state.bin") == "state");
    CHECK(system::is_link(local / "saves"));
    CHECK(!fs::exists(user / "saves.moving"));
    CHECK(get(l.logs / "moved.log").find("copied") != std::string::npos);
}

static void interrupted() {
    // A start that stops part of the way leaves its journal; the next one finishes it.
    auto account = fresh("interrupted");
    auto local = account / "Local/Made Up Recomp", user = account / "Roaming/Made Up Recomp";
    put(local / "settings.ini", "settings");
    put(local / "saves/backup.bin", "save");
    put(account / "Programs/Made Up Recomp/5/installed.txt", "");
    auto f = windows_facts(account, account / "Programs/Made Up Recomp/5/Made Up Recomp.exe");
    auto l = decide(f);
    auto p = plan(l, f, saturn);
    CHECK(p.steps.size() == 3);
    bool busy = false;
#ifdef _WIN32
    {
        // The game holds its save open: the folder cannot be renamed.
        HANDLE held = CreateFileW((local / "saves/backup.bin").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        try { run(p, l.local / "moving.journal", l.logs / "moved.log"); } catch (const Busy& b) { busy = true; }
        CloseHandle(held);
    }
#else
    if (geteuid() != 0) {
        chmod(local.c_str(), 0555);  // the folder cannot change
        try { run(p, l.local / "moving.journal", l.logs / "moved.log"); } catch (const Busy&) { busy = true; }
        chmod(local.c_str(), 0755);
    } else {
        busy = true;  // (as root nothing is refused; the journal is tested below)
        std::ofstream(l.local / "moving.journal", std::ios::binary) << "recomp-launcher moves 1\n";
    }
#endif
    CHECK(busy);
    CHECK(fs::exists(l.local / "moving.journal"));
    // Nothing was lost on the way.
    CHECK((fs::exists(local / "saves/backup.bin") || fs::exists(user / "saves/backup.bin")));
    run(plan(l, f, saturn), l.local / "moving.journal", l.logs / "moved.log");
    CHECK(get(user / "saves/backup.bin") == "save");
    CHECK(get(user / "settings.ini") == "settings");
    CHECK(!fs::exists(l.local / "moving.journal"));

    // A journal is read back as it was written, with the steps already done marked.
    auto journal = base / "journal-test";
    {
        std::ofstream out(journal, std::ios::binary);
        out << "recomp-launcher moves 1\nstep\tmove\ta\\tb\tc\t\nstep\twrite\t\td\ttext\\nmore\ndone\t0\n";
    }
    auto j = read_journal(journal);
    CHECK(j.steps.size() == 2 && j.done.size() == 2 && j.done[0] && !j.done[1]);
    CHECK(j.steps.size() == 2 && j.steps[0].from == fs::path("a\tb") && j.steps[1].text == "text\nmore");
}

static void earlier() {
    auto folder = fresh("earlier");
    put(folder / "settings.ini", "a");
    CHECK(earlier_name(folder / "settings.ini", "2026-12-18").filename() == "settings (earlier 2026-12-18).ini");
    put(folder / "settings (earlier 2026-12-18).ini", "b");
    CHECK(earlier_name(folder / "settings.ini", "2026-12-18").filename() == "settings (earlier 2026-12-18 2).ini");
    CHECK(earlier_name(folder / "saves", "2026-01-02").filename() == "saves (earlier 2026-01-02)");
}

static void builds() {
    auto inst = fresh("builds");
    const std::string_view files[] = {"native/game.exe"};
    const ReadyRule rule{"T-1234", true, files};
    auto make = [&](const char* id, int days, bool whole) {
        auto region = inst / id / "T-1234";
        put(region / "ready", "T-1234 0.1.0\n");
        if (whole) put(region / "native/game.exe", "exe");
        age(region / "ready", days);
        return region;
    };
    auto a = make("aaaaaaaaaaaaaaaa", 30, true), b = make("bbbbbbbbbbbbbbbb", 20, true), c = make("cccccccccccccccc", 10, true);
    make("dddddddddddddddd", 1, false);  // not whole: not ready
    put(inst / "not-a-build/T-1234/ready", "T-1234\n");
    CHECK(ready(c, rule));
    CHECK(!ready(inst / "dddddddddddddddd/T-1234", rule));
    CHECK(!ready(c, ReadyRule{"T-12345", false, files}));
    CHECK(previous_build(inst, inst / "cccccccccccccccc", "T-1234", rule) == b);
    CHECK(previous_build(inst, inst / "bbbbbbbbbbbbbbbb", "T-1234", rule) == c);
    // Standard: launchers 3, 4, 5 (this one) with the builds a, b, c in them: b and launcher 4 stay for going back.
    std::vector<Launcher> launchers{{3, inst / "L3", "aaaaaaaaaaaaaaaa"}, {4, inst / "L4", "bbbbbbbbbbbbbbbb"}, {5, inst / "L5", "cccccccccccccccc"}};
    auto t = tidy(inst, inst / "cccccccccccccccc", "T-1234", rule, 5, launchers);
    CHECK(t.launchers == std::vector<fs::path>{inst / "L3"});
    CHECK(t.builds.size() == 2);  // a, and the build that is not whole
    CHECK(std::find(t.builds.begin(), t.builds.end(), inst / "bbbbbbbbbbbbbbbb") == t.builds.end());
    // A newer launcher looks after the installation: nothing is touched.
    launchers.push_back({6, inst / "L6", ""});
    t = tidy(inst, inst / "cccccccccccccccc", "T-1234", rule, 5, launchers);
    CHECK(t.builds.empty() && t.launchers.empty());
    // Portable: no launchers; the newest other ready build stays.
    t = tidy(inst, inst / "cccccccccccccccc", "T-1234", rule, 0, {});
    CHECK(t.builds.size() == 2 && std::find(t.builds.begin(), t.builds.end(), a.parent_path()) != t.builds.end());
    retire(a.parent_path());
    CHECK(!fs::exists(a.parent_path()) && !fs::exists(inst / ".old-aaaaaaaaaaaaaaaa"));
    CHECK(build_name("0123456789abcdef") && !build_name("0123456789ABCDEF") && !build_name("0123"));
    CHECK(launcher_number("12") == 12 && !launcher_number("012") && !launcher_number("1a") && !launcher_number("1234567890"));

    Progress p;
    p.feed("Note: something\nprogress 0.25 Fetching");
    CHECK(p.fraction < 0 && p.last == "Note: something");
    p.feed(" the tools\r\nDownloading 1 of 9 MB\rDownloading 5 of 9 MB\r\n");
    CHECK(p.fraction == 0.25 && p.step == "Fetching the tools");
    CHECK(p.last == "Downloading 5 of 9 MB");
    p.feed("wrong-input game That is not the disc.\nWindows setup: That is not the disc.");
    CHECK(p.wrong_input == "game" && p.wrong == "That is not the disc.");
    p.finish();
    CHECK(p.last == "Windows setup: That is not the disc.");
}

int main(int argc, char** argv) {
    if (argc != 2) { std::fprintf(stderr, "usage: test_core <empty folder>\n"); return 2; }
    base = fs::absolute(argv[1]);
    fs::create_directories(base);
    for (auto test : {layouts, ps2_standard, saturn_standard, newer_from, ps2_portable, saturn_portable, linux_moves, linux_portable, copies,
                      interrupted, earlier, builds}) {
        try { test(); } catch (const std::exception& e) { std::fprintf(stderr, "exception: %s\n", e.what()); ++failures; }
    }
    std::printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
