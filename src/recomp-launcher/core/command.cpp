#include "command.h"

namespace core {
namespace {
bool control(std::string_view item) { return !item.empty() && item[0] == '\x01'; }
}

std::string fill(std::string_view text, const Context& c) {
    std::string out;
    for (size_t i = 0; i < text.size();) {
        if (text[i] != '{') { out += text[i++]; continue; }
        auto end = text.find('}', i);
        if (end == std::string_view::npos) throw TemplateError("A template has { without }: " + std::string(text));
        auto name = text.substr(i + 1, end - i - 1);
        auto found = c.values.find(name);
        if (found == c.values.end()) throw TemplateError("A template names a value the launcher does not have: {" + std::string(name) + "}");
        out += found->second;
        i = end + 1;
    }
    return out;
}

std::vector<std::string> expand(std::span<const std::string_view> items, const Context& c) {
    std::vector<std::string> out;
    // Each open condition: whether its part is being kept, and whether the one around it is.
    struct Open { bool keep, outer; };
    std::vector<Open> open;
    bool keep = true;
    for (auto item : items) {
        if (control(item)) {
            auto what = item.substr(1);
            if (what.starts_with("?")) {
                auto flag = what.substr(1);
                const bool negated = flag.starts_with("!");
                if (negated) flag.remove_prefix(1);
                const bool set = c.flags.count(flag) != 0;
                open.push_back({set != negated, keep});
                keep = keep && open.back().keep;
            } else if (what == ":") {
                if (open.empty()) throw TemplateError("A template's else has no if");
                open.back().keep = !open.back().keep;
                keep = open.back().outer && open.back().keep;
            } else if (what == ".") {
                if (open.empty()) throw TemplateError("A template's end has no if");
                keep = open.back().outer;
                open.pop_back();
            } else {
                throw TemplateError("A template has an unknown condition");
            }
            continue;
        }
        if (!keep) continue;
        if (item.size() > 2 && item.front() == '{' && item.back() == '}' && item.find('{', 1) == std::string_view::npos) {
            auto name = item.substr(1, item.size() - 2);
            if (auto list = c.lists.find(name); list != c.lists.end()) {
                out.insert(out.end(), list->second.begin(), list->second.end());
                continue;
            }
        }
        out.push_back(fill(item, c));
    }
    if (!open.empty()) throw TemplateError("A template's if has no end");
    return out;
}

std::string windows_quote(std::string_view value) {
    std::string out(1, '"');
    size_t slashes = 0;
    for (char ch : value) {
        if (ch == '\\') { ++slashes; continue; }
        out.append(ch == '"' ? 2 * slashes + 1 : slashes, '\\');
        out += ch;
        slashes = 0;
    }
    out.append(2 * slashes, '\\');
    return out + '"';
}

std::string windows_command_line(std::span<const std::string> arguments) {
    std::string line;
    for (const auto& a : arguments) {
        if (!line.empty()) line += ' ';
        line += windows_quote(a);
    }
    return line;
}
}
