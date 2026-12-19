// The game's build: whether one is ready, the builds of other versions, what is tidied away once this version's is made,
// and the setup worker's output (its progress lines).
#pragma once
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace core {
namespace fs = std::filesystem;

// What a ready build has: `ready` whose first line is `line` (or begins with it), and these files below the build.
struct ReadyRule {
    std::string_view line;
    bool prefix = false;
    std::span<const std::string_view> files;
};
bool ready(const fs::path& build, const ReadyRule&);

// Sixteen lower-case hex digits: the name of a build folder (the runtime id) or a sources folder.
bool build_name(std::string_view);
// A numbered launcher folder's number (1 to 999999999), or 0.
int launcher_number(std::string_view);

// The newest ready build of another version below `installations` (each <16 digits>/<region>), or empty.
fs::path previous_build(const fs::path& installations, const fs::path& root, std::string_view region, const ReadyRule&);

// A numbered launcher folder of a Standard installation, and the build folder name its launcher has inside it.
struct Launcher {
    int number;
    fs::path folder;
    std::string build;  // empty: none of the builds there
};
// What tidying removes once this version's build is ready: every build but this one and the previous version's, and in a
// Standard installation the launchers older than the previous version's. Nothing when a newer launcher is there.
struct Tidy {
    std::vector<fs::path> builds, launchers;
};
Tidy tidy(const fs::path& installations, const fs::path& root, std::string_view region, const ReadyRule&, int own,
          std::span<const Launcher> launchers);
// A folder is renamed .old-<name> before it is removed: Windows refuses to rename one in use, so nothing is removed from
// under a running program. Leftover .old- folders go too.
void retire(const fs::path& folder);
void clear_leftovers(const fs::path& parent);

// The setup worker's output as it comes: "progress <0-1> <step>" lines set the step; any other line is remembered as the
// last. A download meter rewrites its line with carriage returns: what follows the last one counts.
struct Progress {
    double fraction = -1;  // -1: no step yet
    std::string step, last, wrong;  // wrong: the reason of a "wrong-input <input> <reason>" line
    std::string wrong_input;
    void feed(std::string_view more);
    void finish();  // the rest, as a line, once the worker has ended
private:
    std::string rest;
    void line(std::string text);
};
}
