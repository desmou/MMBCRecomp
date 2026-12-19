// Where a launcher keeps what: the program, the player's files (user) and what can be made again (local).
// docs/V2.md "Layout, exactly" is the table this follows. Nothing here touches the disk except to look.
#pragma once
#include <filesystem>
#include <string>

namespace core {
namespace fs = std::filesystem;

enum class Mode {
    Standard,    // installed for this account (Windows: numbered folders, registered; Linux: ~/.local/bin)
    Portable,    // portable.txt beside the launcher: everything in Data beside it
    Managed,     // started by RecompLauncher, which names the data folder
    Standalone,  // a downloaded launcher, not yet installed: it writes nothing until the player chooses
};

// The facts a layout is decided from. Each system's launcher gathers them; tests make them up.
struct Facts {
    bool windows = true;
    fs::path program;          // the launcher's own file
    std::string app;           // the display name: "Example Quest Recomp" (folders on Windows)
    std::string id;            // the slug: "example-quest-recomp" (folders and the program's name on Linux)
    std::string support;       // the first 16 digits of the embedded files' digest
    std::string build;         // the launcher's build number (its numbered folder; portable.txt holds it)
    // Windows: the account's folders, or the test account's (<test>\Local, <test>\Roaming, <test>\Programs)
    fs::path local_appdata, roaming_appdata, programs;
    // Linux: ${XDG_DATA_HOME:-~/.local/share}, ~/.local/bin and ${XDG_CACHE_HOME:-~/.cache}
    fs::path data_home, bin_home, cache_home;
    // RecompLauncher: RECOMPLAUNCHER=1 or RECOMPLAUNCHER_DATA (absolute; empty means <program folder>/recompdata)
    bool managed = false;
    fs::path managed_data;
    // <ENV>_DATA: a test's own folder for everything, as a Portable installation would use
    fs::path test_data;
    // Linux before v2: the folder below <cache_home>/<id> that held the build tools ("" for <cache_home>/<id> itself)
    std::string legacy_tools;
};

struct Layout {
    Mode mode = Mode::Standalone;
    fs::path program_dir;      // the launcher's folder
    fs::path standard_root;    // Windows Standard: the folder holding the numbered launcher folders (InstallDir)
    fs::path user, local;      // empty while Standalone
    fs::path source, installations, tools, logs, updater;
    bool chosen_folder = false;  // Windows Standard in a folder the player chose before v2: local stays in it
};

// The marker a launcher folder carries: installed.txt (Standard) or portable.txt (Portable).
inline constexpr const char* standard_marker = "installed.txt";
inline constexpr const char* portable_marker = "portable.txt";

// The folder for Windows' default Standard installation (Programs\<app>).
fs::path default_standard_root(const Facts&);
// Whether a folder beside a launcher is a data folder an earlier launcher made (Saturn: Data; PlayStation 2 on
// Linux: Data), which makes it Portable.
bool legacy_portable(const fs::path& program_dir);
// Whether a data folder holds anything an installation writes (its build, settings or saves), not only an update setting.
bool has_installation(const fs::path& data);

Layout decide(const Facts&);
// Fills the derived folders (source, installations, ...) from mode, user and local.
void derive(Layout&, const Facts&);
// Two paths name the same place (compared without regard to case on Windows, after making them absolute).
bool same_place(const fs::path&, const fs::path&, bool windows);
}
