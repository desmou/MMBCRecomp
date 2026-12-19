// The command templates (consoles/ps2.json) against the command lines the 1.1.0 launcher made (windows/LauncherWin.cpp
// setup() and game_command(), copied as the oracle), and the template rules themselves.
#include "command.h"
#include "game_commands.h"
#include "game_settings.h"
#include "oracle_profile.h"
#include <cstdio>
#include <filesystem>
#include <sstream>

namespace fs = std::filesystem;
static int failures = 0, checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { std::fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #x); ++failures; } } while (0)

#ifdef _WIN32
static std::string show(const std::vector<std::string>& v) {
    std::string out;
    for (auto& s : v) out += "[" + s + "] ";
    return out;
}

namespace oracle {
// ---- after recomp-launcher 1.1.0 windows/LauncherWin.cpp, with narrow strings ----
std::vector<std::string> setup(const fs::path& system, const fs::path& source, const fs::path& root, bool managed, bool ready,
                               const fs::path& input, bool reuse) {
    auto worker = source / "scripts/prepare_windows.ps1";
    std::vector<std::string> command{(system / "WindowsPowerShell/v1.0/powershell.exe").string(),
        "-NoLogo", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", worker.string(),
        "-BuildRoot", root.string()};
    if (managed) {
        command.push_back("-Managed");
        if (ready) command.push_back("-Built");
    }
    command.insert(command.end(), {reuse ? "-Reuse" : "-Image", fs::absolute(input).string()});
    return command;
}
std::vector<std::string> game_command(const fs::path& selected, const fs::path& user, bool verify, bool fullscreen,
                                      const std::string& extra_args) {
    const std::string runner = std::string(profile::build_dir) + "/ps2run.exe", disc_image = std::string(profile::game_dir) + "/disc.iso";
    std::vector<std::string> args{(selected / runner).string(), "--disc", disc_image, "--game-dir", profile::game_dir};
    if (verify) {
        args.insert(args.end(), {"--frames", "600"});
        return args;
    }
    args.insert(args.end(), {fullscreen ? "--fullscreen" : "--window", "--quick-dir", user.string(),
                             "--memcard", (user / ("Memory Cards/" + std::string(profile::memory_card))).string()});
    std::istringstream extra(extra_args);
    for (std::string word; extra >> word;) args.push_back(word);
    return args;
}
// ---- end ----
}
#endif

int main() {
    // The rules: conditions, else, nesting, lists and values.
    {
        core::Context c;
        c.values = {{"a", "A"}, {"b", "B b"}};
        c.lists = {{"many", {"x", "y"}}, {"none", {}}};
        c.flags = {"yes"};
        const std::string_view t[] = {"{a}", "\x01?yes", "1", "\x01?no", "2", "\x01:", "3", "\x01.", "\x01:", "4", "\x01.",
                                      "\x01?!no", "5{b}", "\x01.", "{many}", "{none}", "pre{a}post"};
        CHECK(core::expand(t, c) == (std::vector<std::string>{"A", "1", "3", "5B b", "x", "y", "preApost"}));
        bool thrown = false;
        const std::string_view bad[] = {"{missing}"};
        try { core::expand(bad, c); } catch (const core::TemplateError&) { thrown = true; }
        CHECK(thrown);
        const std::string_view open[] = {"\x01?yes", "1"};
        thrown = false;
        try { core::expand(open, c); } catch (const core::TemplateError&) { thrown = true; }
        CHECK(thrown);
        CHECK(core::windows_quote("C:\\a b\\") == "\"C:\\a b\\\\\"");
        CHECK(core::windows_quote("say \"hi\"") == "\"say \\\"hi\\\"\"");
    }
#ifdef _WIN32
    const fs::path system = "C:\\Windows\\system32", source = "C:\\Users\\p\\AppData\\Local\\Game\\Source\\0123456789abcdef";
    const fs::path root = "C:\\Users\\p\\AppData\\Local\\Game\\Installations\\fedcba9876543210";
    const fs::path region = root / profile::serial, user = "C:\\Users\\p\\AppData\\Roaming\\Game";
    for (bool managed : {false, true})
        for (bool ready : {false, true})
            for (bool reuse : {false, true}) {
                const fs::path input = reuse ? region : fs::path("D:\\discs\\My Game (USA).iso");
                core::Context c;
                c.values = {{"system32", system.string()}, {"source", source.string()}, {"root", root.string()},
                            {"input", fs::absolute(input).string()}};
                if (managed) c.flags.insert("managed");
                if (ready) c.flags.insert("built");
                if (reuse) c.flags.insert("reuse");
                auto mine = core::expand(game::commands::setup_windows, c);
                auto theirs = oracle::setup(system, source, root, managed, ready, input, reuse);
                CHECK(mine == theirs);
                if (mine != theirs) std::fprintf(stderr, "%s\n%s\n", show(mine).c_str(), show(theirs).c_str());
            }
    const std::span<const core::Setting> table(game::settings);
    auto standard = core::defaults(table, {}, profile::picture_lines);
    for (bool fullscreen : {false, true})
        for (std::string extra : {"", "--frames 600", "  --rtc   1700000000 "}) {
            auto values = standard;
            for (size_t i = 0; i < table.size(); ++i)
                if (table[i].name == "window") values.value[i] = fullscreen ? "1" : "0";
            core::Context c;
            c.values = {{"region", region.string()}, {"user", user.string()}};
            c.lists["settings"] = core::game_arguments(table, values);
            c.lists["extra"];
            std::istringstream words(extra);
            for (std::string w; words >> w;) c.lists["extra"].push_back(w);
            auto mine = core::expand(game::commands::play_windows, c);
            auto theirs = oracle::game_command(region, user, false, fullscreen, extra);
            CHECK(mine == theirs);
            if (mine != theirs) std::fprintf(stderr, "%s\n%s\n", show(mine).c_str(), show(theirs).c_str());
            CHECK(core::expand(game::commands::verify_windows, c) == oracle::game_command(region, user, true, fullscreen, extra));
        }
#endif
    std::printf("%d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
