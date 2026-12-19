#include "layout.h"
#include <cctype>
#include <stdexcept>
#include <system_error>

namespace core {
namespace {
std::u8string folded(const fs::path& path, bool windows) {
    auto text = fs::absolute(path).lexically_normal().generic_u8string();
    while (text.size() > 1 && text.back() == u8'/') text.pop_back();
    if (windows)
        for (auto& c : text)
            if (c < 0x80) c = static_cast<char8_t>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}
fs::path utf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }
}

bool same_place(const fs::path& a, const fs::path& b, bool windows) {
    if (a.empty() || b.empty()) return false;
    return folded(a, windows) == folded(b, windows);
}

fs::path default_standard_root(const Facts& f) { return f.programs / utf8(f.app); }

bool has_installation(const fs::path& data) {
    std::error_code ec;
    if (!fs::is_directory(data, ec)) return false;
    // A downloaded PlayStation 2 launcher writes Data\updates.ini alone when its update box is changed: that is not
    // an installation. Anything an installation writes is.
    for (const char* name : {"launcher.ini", "keys.ini", "settings.ini", "Installations", "Source", "saves", "Memory Cards"})
        if (fs::exists(data / name, ec)) return true;
    return false;
}

bool legacy_portable(const fs::path& program_dir) { return has_installation(program_dir / "Data"); }

void derive(Layout& l, const Facts& f) {
    if (l.local.empty()) return;
    if (l.mode == Mode::Managed) {
        l.source = l.local / "cache/support" / utf8(f.support);
        l.tools = l.local / "cache/tools";
    } else {
        l.source = l.local / "Source" / utf8(f.support);
        l.tools = l.local / "Tools";
    }
    l.installations = l.local / "Installations";
    l.logs = l.local / "logs";
    l.updater = l.local / "Updater";
}

Layout decide(const Facts& f) {
    Layout l;
    l.program_dir = f.program.parent_path();
    std::error_code ec;
    if (f.managed) {
        if (!f.managed_data.empty() && !f.managed_data.is_absolute())
            throw std::runtime_error("RecompLauncher must supply an absolute data folder.");
        l.mode = Mode::Managed;
        l.user = l.local = f.managed_data.empty() ? l.program_dir / "recompdata" : f.managed_data;
    } else if (!f.test_data.empty()) {
        l.mode = Mode::Portable;
        l.user = l.local = fs::absolute(f.test_data);
    } else if (f.windows) {
        const auto parent = l.program_dir.parent_path();
        if (fs::is_regular_file(l.program_dir / standard_marker, ec)) {
            l.mode = Mode::Standard;
            l.standard_root = parent;
            l.user = f.roaming_appdata / utf8(f.app);
            l.chosen_folder = !same_place(parent, default_standard_root(f), true);
            l.local = l.chosen_folder ? parent / "Data" : f.local_appdata / utf8(f.app);
        } else if (fs::is_regular_file(l.program_dir / portable_marker, ec) || legacy_portable(l.program_dir)) {
            l.mode = Mode::Portable;
            l.user = l.local = l.program_dir / "Data";
        } else {
            l.mode = Mode::Standalone;
        }
    } else {
        if (same_place(l.program_dir, f.bin_home, false) && f.program.filename() == utf8(f.id)) {
            l.mode = Mode::Standard;
            l.user = l.local = f.data_home / utf8(f.id);
        } else if (fs::is_regular_file(l.program_dir / portable_marker, ec) || legacy_portable(l.program_dir)) {
            l.mode = Mode::Portable;
            l.user = l.local = l.program_dir / "Data";
        } else {
            l.mode = Mode::Standalone;
        }
    }
    derive(l, f);
    return l;
}
}
