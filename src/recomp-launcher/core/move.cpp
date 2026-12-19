#include "move.h"
#include <chrono>
#include <cstdio>
#include <ctime>
#include <fstream>
#include <algorithm>
#include <system_error>

namespace core {
namespace {
fs::path utf8(const std::string& text) { return fs::path(std::u8string(text.begin(), text.end())); }
std::string text(const fs::path& path) {
    auto u = path.u8string();
    return std::string(u.begin(), u.end());
}
std::string date_of(const fs::path& path) {
    std::error_code ec;
    auto when = fs::last_write_time(path, ec);
    if (ec) return "unknown";
    auto system = std::chrono::system_clock::now() +
        std::chrono::duration_cast<std::chrono::system_clock::duration>(when - fs::file_time_type::clock::now());
    std::time_t t = std::chrono::system_clock::to_time_t(system);
    std::tm parts{};
#ifdef _WIN32
    gmtime_s(&parts, &t);
#else
    gmtime_r(&t, &parts);
#endif
    char out[40];
    std::snprintf(out, sizeof out, "%04d-%02d-%02d", parts.tm_year + 1900, parts.tm_mon + 1, parts.tm_mday);
    return out;
}
bool same_bytes(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (fs::file_size(a, ec) != fs::file_size(b, ec) || ec) return false;
    std::ifstream x(a, std::ios::binary), y(b, std::ios::binary);
    std::vector<char> p(1 << 20), q(1 << 20);
    while (x && y) {
        x.read(p.data(), p.size());
        y.read(q.data(), q.size());
        if (x.gcount() != y.gcount() || !std::equal(p.begin(), p.begin() + x.gcount(), q.begin())) return false;
    }
    return x.eof() && y.eof();
}
// Every file below `a` is below `b` with the same bytes.
bool same_tree(const fs::path& a, const fs::path& b) {
    std::error_code ec;
    if (fs::is_regular_file(a, ec)) return fs::is_regular_file(b, ec) && same_bytes(a, b);
    for (auto it = fs::recursive_directory_iterator(a, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec)) {
        auto there = b / fs::relative(it->path(), a);
        if (it->is_directory(ec)) {
            if (!fs::is_directory(there, ec)) return false;
        } else if (!fs::is_regular_file(there, ec) || !same_bytes(it->path(), there)) {
            return false;
        }
    }
    return !ec;
}

struct Mover {
    std::ofstream& log;
    void note(const std::string& line) { log << line << '\n'; log.flush(); }

    void make_parent(const fs::path& path) {
        std::error_code ec;
        fs::create_directories(path.parent_path(), ec);
        if (ec) throw Busy(path.parent_path());
    }
    // A whole file or folder to a place where nothing is: a rename, or across drives a copy that is checked before the
    // original goes.
    void place(const fs::path& from, const fs::path& to) {
        make_parent(to);
        bool across = false;
        if (!copy_always && system::rename(from, to, across)) {
            note("moved " + text(from) + " -> " + text(to));
            return;
        }
        auto pending = to;
        pending += ".moving";
        std::error_code ec;
        fs::remove_all(pending, ec);
        fs::copy(from, pending, fs::copy_options::recursive | fs::copy_options::copy_symlinks, ec);
        if (ec || !same_tree(from, pending)) {
            fs::remove_all(pending, ec);
            throw Busy(from);
        }
        if (!system::rename(pending, to, across)) throw Busy(to);
        fs::remove_all(from, ec);
        if (ec) throw Busy(from);
        note("copied " + text(from) + " -> " + text(to));
    }
    // The one of two that is not kept under the name goes beside it under an earlier name.
    void keep_beside(const fs::path& loser, const fs::path& name_of) {
        auto spot = earlier_name(name_of, date_of(loser));
        place(loser, spot);
        note("kept " + text(spot) + " beside " + text(name_of));
    }
    void move(const fs::path& from, const fs::path& to) {
        std::error_code ec;
        if (!fs::exists(fs::symlink_status(from, ec))) return;  // nothing left: an earlier run moved it
        if (system::is_link(from)) return;                    // the link a finished move leaves
        if (!fs::exists(fs::symlink_status(to, ec))) { place(from, to); return; }
        const bool from_dir = fs::is_directory(from, ec), to_dir = fs::is_directory(to, ec);
        if (from_dir && to_dir) {
            std::vector<fs::path> children;
            for (const auto& entry : fs::directory_iterator(from, ec)) children.push_back(entry.path());
            if (ec) throw Busy(from);
            for (const auto& child : children) move(child, to / child.filename());
            fs::remove(from, ec);
            if (ec) throw Busy(from);
            return;
        }
        if (!from_dir && !to_dir && same_bytes(from, to)) {
            fs::remove(from, ec);
            if (ec) throw Busy(from);
            note("same as " + text(to) + ": removed " + text(from));
            return;
        }
        // Files of the same name with different contents, or a file where a folder is: the newer keeps the name.
        auto when = [&](const fs::path& p) { return fs::last_write_time(p, ec); };
        if (!from_dir && !to_dir && when(from) > when(to)) {
            keep_beside(to, to);
            place(from, to);
        } else {
            keep_beside(from, to);
        }
    }
    void link(const fs::path& at, const fs::path& target) {
        std::error_code ec;
        if (system::is_link(at)) return;
        if (fs::exists(fs::symlink_status(at, ec))) {
            // Something is there again: an older launcher made it after the move. It joins the rest first.
            move(at, target);
        }
        make_parent(at);
        system::link_folder(at, target);
        note("linked " + text(at) + " -> " + text(target));
    }
    void retire(const fs::path& path) {
        std::error_code ec;
        if (!fs::exists(fs::symlink_status(path, ec))) return;
        if (system::is_link(path)) {
            system::remove_link(path);
            note("removed the link " + text(path));
            return;
        }
        auto parked = path.parent_path() / utf8(".old-" + text(path.filename()));
        fs::remove_all(parked, ec);
        bool across = false;
        if (!system::rename(path, parked, across)) throw Busy(path);
        fs::remove_all(parked, ec);
        note("removed " + text(path));
    }
    void write(const fs::path& path, const std::string& contents) {
        std::error_code ec;
        if (fs::exists(path, ec)) return;
        make_parent(path);
        std::ofstream out(path, std::ios::binary);
        out << contents;
        if (!out.flush()) throw Busy(path);
        note("wrote " + text(path));
    }
    // A build folder records where its compiler and libraries were. When they move, CMake throws its whole cache away at
    // the next configure, with the settings given beside the new compiler (a game's own -D values among them); without
    // its configuration, the folder is configured afresh with all of them. As the runtime's configure.sh forgets one.
    void forget(const fs::path& installations) {
        std::error_code ec;
        if (!fs::is_directory(installations, ec)) return;
        std::vector<fs::path> configured;
        fs::recursive_directory_iterator it(installations, fs::directory_options::skip_permission_denied, ec), end;
        for (; !ec && it != end; it.increment(ec)) {
            if (!it->is_directory(ec) || it->is_symlink(ec)) { it.disable_recursion_pending(); continue; }
            if (it->path().filename() == "CMakeFiles" || it.depth() >= 3) it.disable_recursion_pending();
            if (fs::is_regular_file(it->path() / "CMakeCache.txt", ec)) {
                configured.push_back(it->path());
                it.disable_recursion_pending();
            }
        }
        for (const auto& dir : configured) {
            for (const char* name : {"CMakeFiles", "CMakeCache.txt", "build.ninja", "cmake_install.cmake", ".port-config", ".pack-config"})
                fs::remove_all(dir / name, ec);
            note("forgot the build configuration in " + text(dir));
        }
    }
    void run(const Step& s) {
        switch (s.kind) {
        case Step::Move: move(s.from, s.to); break;
        case Step::Link: link(s.from, s.to); break;
        case Step::Retire: retire(s.from); break;
        case Step::Write: write(s.to, s.text); break;
        case Step::Forget: forget(s.from); break;
        }
    }
};

const char* const kinds[] = {"move", "link", "retire", "write", "forget"};
std::string escaped(const std::string& value) {
    std::string out;
    for (char c : value) {
        if (c == '\\') out += "\\\\";
        else if (c == '\t') out += "\\t";
        else if (c == '\n') out += "\\n";
        else if (c == '\r') out += "\\r";
        else out += c;
    }
    return out;
}
std::string unescaped(const std::string& value) {
    std::string out;
    for (size_t i = 0; i < value.size(); ++i) {
        if (value[i] != '\\' || i + 1 == value.size()) { out += value[i]; continue; }
        char c = value[++i];
        out += c == 't' ? '\t' : c == 'n' ? '\n' : c == 'r' ? '\r' : c;
    }
    return out;
}
std::vector<std::string> fields(const std::string& line) {
    std::vector<std::string> out;
    size_t from = 0;
    for (size_t tab; (tab = line.find('\t', from)) != std::string::npos; from = tab + 1) out.push_back(line.substr(from, tab - from));
    out.push_back(line.substr(from));
    return out;
}
}

bool copy_always = false;

Busy::Busy(const fs::path& where) : std::runtime_error("in use: " + text(where)), path(where) {}

fs::path earlier_name(const fs::path& path, const std::string& date) {
    const auto stem = text(path.stem()), ext = text(path.extension());
    std::error_code ec;
    for (int n = 1;; ++n) {
        auto name = stem + " (earlier " + date + (n > 1 ? " " + std::to_string(n) : "") + ")" + ext;
        auto spot = path.parent_path() / utf8(name);
        if (!fs::exists(fs::symlink_status(spot, ec))) return spot;
    }
}

Journal read_journal(const fs::path& path) {
    Journal j;
    std::ifstream in(path, std::ios::binary);
    std::string line;
    if (!std::getline(in, line) || line != "recomp-launcher moves 1") return j;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        auto f = fields(line);
        if (f.size() == 5 && f[0] == "step") {
            Step s{Step::Move, utf8(unescaped(f[2])), utf8(unescaped(f[3])), unescaped(f[4])};
            bool known = false;
            for (int k = 0; k < 5; ++k)
                if (f[1] == kinds[k]) { s.kind = static_cast<Step::Kind>(k); known = true; }
            if (!known) return {};
            j.steps.push_back(s);
            j.done.push_back(false);
        } else if (f.size() == 2 && f[0] == "done") {
            size_t n = std::strtoul(f[1].c_str(), nullptr, 10);
            if (n < j.done.size()) j.done[n] = true;
        }
    }
    return j;
}

void run(const Plan& plan, const fs::path& journal, const fs::path& log_path) {
    std::error_code ec;
    fs::create_directories(log_path.parent_path(), ec);
    std::ofstream log(log_path, std::ios::binary | std::ios::app);
    Mover mover{log};
    auto finish = [&](const Journal& j) {
        std::ofstream record(journal, std::ios::binary | std::ios::app);
        for (size_t i = 0; i < j.steps.size(); ++i) {
            if (j.done[i]) continue;
            mover.run(j.steps[i]);
            record << "done\t" << i << '\n';
            record.flush();
        }
        record.close();
        fs::remove(journal, ec);
    };
    if (fs::exists(journal, ec)) {
        mover.note("finishing the move an earlier start began");
        finish(read_journal(journal));
    }
    if (plan.steps.empty()) return;
    fs::create_directories(journal.parent_path(), ec);
    {
        std::ofstream out(journal, std::ios::binary | std::ios::trunc);
        out << "recomp-launcher moves 1\n";
        for (const auto& s : plan.steps)
            out << "step\t" << kinds[s.kind] << '\t' << escaped(text(s.from)) << '\t' << escaped(text(s.to)) << '\t'
                << escaped(s.text) << '\n';
        if (!out.flush()) throw Busy(journal);
    }
    Journal j{plan.steps, std::vector<bool>(plan.steps.size(), false)};
    finish(j);
    for (const auto& line : plan.told) mover.note("told: " + line);
}

Plan plan(const Layout& l, const Facts& f, const PlayerFiles& files) {
    Plan p;
    if (l.mode == Mode::Managed || l.mode == Mode::Standalone || l.local.empty()) return p;
    std::error_code ec;
    auto present = [&](const fs::path& path) { return fs::exists(fs::symlink_status(path, ec)) && !system::is_link(path); };
    auto add = [&](Step::Kind kind, const fs::path& from, const fs::path& to, std::string contents = {}) {
        p.steps.push_back({kind, from, to, std::move(contents)});
    };
    if (f.windows && l.mode == Mode::Standard) {
        // PlayStation 2, before v2: the build and tools in Data beside the numbered launcher folders.
        const auto old = l.standard_root / "Data";
        if (!l.chosen_folder && present(old) && fs::is_directory(old, ec)) {
            add(Step::Move, old, l.local);
            add(Step::Link, old, l.local);
            add(Step::Forget, l.installations, {});
            p.told.push_back("The game's build and its tools moved from " + text(old) + " to " + text(l.local) + ".");
        }
    }
    if (l.mode == Mode::Standard && !same_place(l.user, l.local, f.windows)) {
        // Saturn, before v2: the player's files beside the build, in local.
        bool moved = false;
        for (const auto& name : files.names) {
            const auto from = l.local / utf8(name);
            if (!present(from)) continue;
            add(Step::Move, from, l.user / utf8(name));
            if (fs::is_directory(from, ec)) add(Step::Link, from, l.user / utf8(name));
            moved = true;
        }
        if (moved) p.told.push_back("Your saves and settings moved from " + text(l.local) + " to " + text(l.user) + ".");
    }
    if (!f.windows && l.mode == Mode::Standard) {
        // Saturn on Linux, before v2: everything under the display name.
        const auto old = f.data_home / utf8(f.app);
        if (!same_place(old, l.local, false) && present(old) && fs::is_directory(old, ec)) {
            add(Step::Move, old, l.local);
            add(Step::Link, old, l.local);
            p.told.push_back("Your saves, settings and build moved from " + text(old) + " to " + text(l.local) + ".");
        }
        // PlayStation games on Linux, before v2: the tool cache (or a folder of it).
        const auto cache = f.legacy_tools.empty() ? f.cache_home / utf8(f.id) : f.cache_home / utf8(f.id) / f.legacy_tools;
        if (present(cache) && fs::is_directory(cache, ec)) {
            add(Step::Move, cache, l.tools);
            add(Step::Forget, l.installations, {});
        }
    }
    if (l.mode == Mode::Portable && f.test_data.empty()) {
        // PlayStation 2, before v2: the launcher's unpacked files beside it, and the update settings in Data.
        if (f.windows)
            for (const char* name : {"Source", "Notices", "WinSparkle.dll", "launcher-support.txt"})
                if (present(l.program_dir / name)) add(Step::Retire, l.program_dir / name, {});
        // On Linux, the archive's Source folder and icon beside the script (the program carries both now).
        if (!f.windows && fs::is_regular_file(l.program_dir / "Source/scripts/prepare_linux.sh", ec)) {
            add(Step::Retire, l.program_dir / "Source", {});
            if (present(l.program_dir / "icon.png")) add(Step::Retire, l.program_dir / "icon.png", {});
        }
        if (present(l.local / "updates.ini")) add(Step::Move, l.local / "updates.ini", l.updater / "updates.ini");
        if (!fs::exists(l.program_dir / portable_marker, ec)) add(Step::Write, {}, l.program_dir / portable_marker, f.build + "\n");
    }
    return p;
}
}
