#include "build.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <system_error>

namespace core {
namespace {
std::string_view trimmed(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}
fs::path utf8(std::string_view text) { return fs::path(std::u8string(text.begin(), text.end())); }
std::string name_of(const fs::path& p) {
    auto u = p.filename().u8string();
    return std::string(u.begin(), u.end());
}
}

bool ready(const fs::path& build, const ReadyRule& rule) {
    std::string first;
    std::ifstream file(build / "ready");
    if (!std::getline(file, first)) return false;
    if (!first.empty() && first.back() == '\r') first.pop_back();
    if (rule.prefix ? !first.starts_with(rule.line) : first != rule.line) return false;
    std::error_code ec;
    for (auto name : rule.files)
        if (!fs::is_regular_file(build / utf8(name), ec)) return false;
    return true;
}

bool build_name(std::string_view name) {
    return name.size() == 16 && name.find_first_not_of("0123456789abcdef") == std::string_view::npos;
}

int launcher_number(std::string_view name) {
    if (name.empty() || name.size() > 9 || name[0] == '0' || name.find_first_not_of("0123456789") != std::string_view::npos) return 0;
    return std::atoi(std::string(name).c_str());
}

fs::path previous_build(const fs::path& installations, const fs::path& root, std::string_view region, const ReadyRule& rule) {
    std::error_code ec;
    fs::path found;
    fs::file_time_type newest{};
    for (const auto& entry : fs::directory_iterator(installations, fs::directory_options::skip_permission_denied, ec)) {
        if (!build_name(name_of(entry.path())) || entry.path() == root) continue;
        auto candidate = entry.path() / utf8(region);
        if (!ready(candidate, rule)) continue;
        auto when = fs::last_write_time(candidate / "ready", ec);
        if (found.empty() || when > newest) {
            found = candidate;
            newest = when;
        }
    }
    return found;
}

Tidy tidy(const fs::path& installations, const fs::path& root, std::string_view region, const ReadyRule& rule, int own,
          std::span<const Launcher> launchers) {
    Tidy t;
    std::error_code ec;
    std::vector<std::string> builds;
    for (const auto& entry : fs::directory_iterator(installations, ec))
        if (build_name(name_of(entry.path())) && entry.is_directory(ec)) builds.push_back(name_of(entry.path()));
    const auto current = name_of(root);
    std::string before;
    int rollback = 0;
    if (own) {
        for (const auto& l : launchers)
            if (l.number > own) return {};  // a newer launcher looks after this installation
        for (const auto& l : launchers)
            if (l.number < own && l.number > rollback && !l.build.empty() && l.build != current &&
                ready(installations / utf8(l.build) / utf8(region), rule)) {
                rollback = l.number;
                before = l.build;
            }
    }
    if (before.empty()) {
        auto found = previous_build(installations, root, region, rule);
        if (!found.empty()) before = name_of(found.parent_path());
    }
    for (const auto& b : builds)
        if (b != current && b != before) t.builds.push_back(installations / utf8(b));
    for (const auto& l : launchers)
        if (l.number < own && (rollback ? l.number < rollback : l.build != current && l.build != before)) t.launchers.push_back(l.folder);
    return t;
}

void retire(const fs::path& folder) {
    std::error_code ec;
    auto parked = folder.parent_path() / utf8(".old-" + name_of(folder));
    if (fs::exists(parked, ec)) return;
    fs::rename(folder, parked, ec);
    if (!ec) fs::remove_all(parked, ec);
}

void clear_leftovers(const fs::path& parent) {
    std::error_code ec;
    std::vector<fs::path> old;
    for (const auto& entry : fs::directory_iterator(parent, ec))
        if (name_of(entry.path()).starts_with(".old-")) old.push_back(entry.path());
    for (const auto& p : old) fs::remove_all(p, ec);
}

void Progress::line(std::string text) {
    while (!text.empty() && text.back() == '\r') text.pop_back();
    if (auto cr = text.rfind('\r'); cr != std::string::npos) text.erase(0, cr + 1);
    auto t = std::string(trimmed(text));
    if (t.starts_with("progress ")) {
        auto rest = t.substr(9);
        char* end = nullptr;
        fraction = std::strtod(rest.c_str(), &end);
        step = std::string(trimmed(end));
    } else if (t.starts_with("wrong-input ")) {
        auto rest = std::string_view(t).substr(12);
        auto space = rest.find(' ');
        wrong_input = std::string(rest.substr(0, space));
        wrong = space == std::string_view::npos ? std::string() : std::string(trimmed(rest.substr(space + 1)));
        last = t;
    } else if (!t.empty()) {
        last = t;
    }
}

void Progress::feed(std::string_view more) {
    rest += more;
    size_t from = 0;
    for (size_t end; (end = rest.find('\n', from)) != std::string::npos; from = end + 1) line(rest.substr(from, end - from));
    rest.erase(0, from);
}

void Progress::finish() {
    if (!rest.empty()) line(rest);
    rest.clear();
}
}
