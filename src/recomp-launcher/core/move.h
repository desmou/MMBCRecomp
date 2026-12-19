// Moving the files of an earlier layout to this one (docs/V2.md "Earlier layouts"). A plan is a list of steps, written to
// a journal before the first starts; each step can be run again after an interruption and does only what is left.
#pragma once
#include "layout.h"
#include <stdexcept>
#include <string>
#include <vector>

namespace core {

struct Step {
    enum Kind {
        Move,    // from → to, merged file by file into what is already there; nothing is overwritten
        Link,    // at `from`, a link to the folder `to` (Windows: a junction; Linux: a symbolic link)
        Retire,  // `from` is renamed .old-<name>, then removed
        Write,   // `to` is written with `text`, if it does not exist
        Forget,  // below `from`, each build folder's CMake configuration goes (its compiled files stay): the next build
                 // configures it again where its tools now are
    };
    Kind kind;
    fs::path from, to;
    std::string text;
    bool operator==(const Step&) const = default;
};

struct Plan {
    std::vector<Step> steps;
    std::vector<std::string> told;  // what the player is told once the plan has run, one line each
};

// What one console's games keep in the player's folder (user), by name below it.
struct PlayerFiles {
    std::vector<std::string> names;
};

// A step could not run because something holds a file: the launcher says what to close and stops.
struct Busy : std::runtime_error {
    fs::path path;
    explicit Busy(const fs::path& where);
};

// What has to move for a launcher with this layout: looks at the disk, changes nothing.
Plan plan(const Layout&, const Facts&, const PlayerFiles&);

// What the system does that std::filesystem does not: links to folders, and telling a move across drives from a file
// in use. system_windows.cpp and system_posix.cpp provide them.
namespace system {
// A link at `at` to the folder `target`.
void link_folder(const fs::path& at, const fs::path& target);
// Whether `at` is a link to a folder (a junction or a symbolic link).
bool is_link(const fs::path& at);
// Removes a link without touching what it leads to.
void remove_link(const fs::path& at);
// Renames; false with `across` set when the two are on different drives, which needs a copy instead.
// Anything else that stops it throws Busy.
bool rename(const fs::path& from, const fs::path& to, bool& across);
}
// For tests: every move copies, as a move across drives does.
extern bool copy_always;

// Runs the plan, recording it in `journal` first and each finished step as it goes. A journal left by an interrupted run
// is finished before the plan. `log` gets a line for each thing moved. Throws Busy.
void run(const Plan&, const fs::path& journal, const fs::path& log);

// The name a file or folder is kept under beside `path` when another of the same name stays: "<stem> (earlier
// <yyyy-mm-dd>)<ext>", with " 2", " 3", ... added if that is taken too.
fs::path earlier_name(const fs::path& path, const std::string& date);

// The steps of a journal, and which of them are done (for tests and for finishing an interrupted run).
struct Journal {
    std::vector<Step> steps;
    std::vector<bool> done;
};
Journal read_journal(const fs::path&);
}
