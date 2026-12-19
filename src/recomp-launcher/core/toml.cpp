#include "toml.h"
#include <cctype>
#include <vector>

namespace core::toml {
namespace {
std::string trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return std::string(s);
}

struct Rows {
    std::vector<std::string> rows;
    explicit Rows(std::string_view text) {
        size_t pos = 0;
        while (pos < text.size()) {
            size_t end = text.find('\n', pos);
            std::string row(text.substr(pos, end == std::string_view::npos ? std::string_view::npos : end - pos));
            if (!row.empty() && row.back() == '\r') row.pop_back();
            rows.push_back(std::move(row));
            pos = end == std::string_view::npos ? text.size() : end + 1;
        }
    }
    std::string text() const {
        std::string out;
        for (const auto& row : rows) out += row + "\n";
        return out;
    }
    int size() const { return static_cast<int>(rows.size()); }
};

// "[video]" for a table header line, "" for any other line.
std::string header(const std::string& row) {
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
std::string key(const std::string& row) {
    auto t = trim(row);
    if (t.empty() || t[0] == '#' || t[0] == '[') return {};
    auto eq = t.find('=');
    if (eq == std::string::npos) return {};
    auto k = trim(std::string_view(t).substr(0, eq));
    if (k.size() >= 2 && k.front() == '"' && k.back() == '"') k = k.substr(1, k.size() - 2);
    return k;
}
// The value of a "key = value" line, without its quotes or a trailing comment.
std::string value(const std::string& row) {
    auto t = trim(row);
    auto v = trim(std::string_view(t).substr(t.find('=') + 1));
    if (!v.empty() && v[0] == '"') {
        auto end = v.find('"', 1);
        return v.substr(1, end == std::string::npos ? std::string::npos : end - 1);
    }
    if (auto hash = v.find('#'); hash != std::string::npos) v = trim(std::string_view(v).substr(0, hash));
    return v;
}

struct Path {
    bool feature = false;
    std::string table, package, id, name;  // name: the key; for a feature, "values.<key>" names one of its values
    bool values() const { return feature && name.rfind("values.", 0) == 0; }
    std::string value_key() const { return name.substr(7); }
};
Path parse(std::string_view path) {
    Path p;
    if (!path.empty() && path[0] == '@') {
        p.feature = true;
        auto slash = path.find('/');
        p.package = std::string(path.substr(1, slash == std::string_view::npos ? std::string_view::npos : slash - 1));
        auto rest = slash == std::string_view::npos ? std::string_view{} : path.substr(slash + 1);
        auto dot = rest.find('.');
        p.id = std::string(rest.substr(0, dot));
        p.name = dot == std::string_view::npos ? std::string() : std::string(rest.substr(dot + 1));
        return p;
    }
    auto dot = path.rfind('.');
    if (dot != std::string_view::npos) p.table = std::string(path.substr(0, dot));
    p.name = std::string(dot == std::string_view::npos ? path : path.substr(dot + 1));
    return p;
}

// A [[feature]] block: its header line, the end of its own keys (where its first subtable starts) and its end (the
// next table that is not one of its subtables).
struct Block { int begin = -1, keys = -1, end = -1; };
Block feature(const Rows& r, const std::string& package, const std::string& id) {
    for (int i = 0; i < r.size(); ++i) {
        if (header(r.rows[i]) != "[[feature]]") continue;
        Block b{i, -1, r.size()};
        std::string package_id, feature_id;
        for (int j = i + 1; j < r.size(); ++j) {
            auto h = header(r.rows[j]);
            if (!h.empty() && h != "[feature.values]" && h != "[feature.resources]") { b.end = j; break; }
            if (!h.empty() && b.keys < 0) b.keys = j;
            if (b.keys < 0 && key(r.rows[j]) == "package_id") package_id = value(r.rows[j]);
            if (b.keys < 0 && key(r.rows[j]) == "id") feature_id = value(r.rows[j]);
        }
        if (b.keys < 0) b.keys = b.end;
        if (package_id == package && feature_id == id) return b;
    }
    return {};
}
}

std::string normal(std::string_view text) { return Rows(text).text(); }

std::optional<std::string> get(std::string_view text, std::string_view path_text) {
    const Rows r(text);
    const auto p = parse(path_text);
    std::optional<std::string> found;
    if (!p.feature) {
        std::string current;
        const auto want = p.table.empty() ? std::string() : "[" + p.table + "]";
        for (const auto& row : r.rows) {
            if (auto h = header(row); !h.empty()) { current = h; continue; }
            if (current == want && key(row) == p.name) found = value(row);
        }
        return found;
    }
    const auto b = feature(r, p.package, p.id);
    if (b.begin < 0) return found;
    if (!p.values()) {
        for (int j = b.begin + 1; j < b.keys; ++j)
            if (key(r.rows[j]) == p.name) return value(r.rows[j]);
        return found;
    }
    bool inside = false;
    for (int j = b.keys; j < b.end; ++j) {
        if (auto h = header(r.rows[j]); !h.empty()) { inside = h == "[feature.values]"; continue; }
        if (inside && key(r.rows[j]) == p.value_key()) return value(r.rows[j]);
    }
    return found;
}

std::string set(std::string_view text, std::string_view path_text, std::string_view literal) {
    Rows r(text);
    const auto p = parse(path_text);
    auto& rows = r.rows;
    if (!p.feature) {
        const auto want = p.table.empty() ? std::string() : "[" + p.table + "]";
        int found = -1, last = -1, head = -1, first_table = -1;
        std::string current;
        for (int i = 0; i < r.size(); ++i) {
            if (auto h = header(rows[i]); !h.empty()) {
                current = h;
                if (first_table < 0) first_table = i;
                if (h == want) head = i;
                continue;
            }
            if (current != want) continue;
            if (!key(rows[i]).empty()) last = i;
            if (key(rows[i]) == p.name) found = i;
        }
        const auto line = p.name + " = " + std::string(literal);
        if (found >= 0) rows[found] = line;
        else if (want.empty()) rows.insert(rows.begin() + (last >= 0 ? last + 1 : first_table >= 0 ? first_table : r.size()), line);
        else if (head >= 0) rows.insert(rows.begin() + (last >= 0 ? last : head) + 1, line);
        else {
            if (!rows.empty() && !trim(rows.back()).empty()) rows.push_back("");
            rows.push_back(want);
            rows.push_back(line);
        }
        return r.text();
    }
    auto b = feature(r, p.package, p.id);
    if (b.begin < 0) {
        // A feature the file does not name gets a block of its own at the end, as the runtime writes them.
        if (!rows.empty() && !trim(rows.back()).empty()) rows.push_back("");
        rows.insert(rows.end(), {"[[feature]]", "package_id = \"" + p.package + "\"", "id = \"" + p.id + "\""});
        b = feature(r, p.package, p.id);
    }
    if (!p.values()) {
        const auto line = p.name + " = " + std::string(literal);
        for (int j = b.begin + 1; j < b.keys; ++j)
            if (key(rows[j]) == p.name) { rows[j] = line; return r.text(); }
        rows.insert(rows.begin() + b.keys, line);
        return r.text();
    }
    const auto line = p.value_key() + " = " + std::string(literal);
    int values = -1, found = -1, last = -1;
    bool inside = false;
    for (int j = b.keys; j < b.end; ++j) {
        if (auto h = header(rows[j]); !h.empty()) {
            inside = h == "[feature.values]";
            if (inside) values = j;
            continue;
        }
        if (inside && !key(rows[j]).empty()) last = j;
        if (inside && key(rows[j]) == p.value_key()) found = j;
    }
    if (found >= 0) rows[found] = line;
    else if (values >= 0) rows.insert(rows.begin() + (last >= 0 ? last : values) + 1, line);
    else rows.insert(rows.begin() + b.keys, {"[feature.values]", line});
    return r.text();
}

}
