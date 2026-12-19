#include "settings.h"
#include "toml.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>

namespace core {
namespace {
std::string_view trim(std::string_view s) {
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.remove_prefix(1);
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.remove_suffix(1);
    return s;
}
std::string lower(std::string_view s) {
    std::string out(s);
    for (auto& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}
std::vector<std::string_view> rows_of(std::string_view text) {
    std::vector<std::string_view> rows;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find('\n', pos);
        rows.push_back(text.substr(pos, end == std::string_view::npos ? std::string_view::npos : end - pos));
        pos = end == std::string_view::npos ? text.size() : end + 1;
    }
    return rows;
}
std::vector<std::string_view> words(std::string_view list) {
    std::vector<std::string_view> out;
    while (!list.empty()) {
        auto bar = list.find('|');
        out.push_back(list.substr(0, bar));
        if (bar == std::string_view::npos) break;
        list.remove_prefix(bar + 1);
    }
    return out;
}
// A file's value as it is compared with the choices: squashed in the game's file, as written (lower case) in launcher.ini.
std::string normal(Store store, std::string_view value) { return store == Store::Keys ? squash(value) : lower(trim(value)); }
bool all_digits(std::string_view s) { return !s.empty() && std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; }); }

// The value a file's text gives a setting, or empty when it gives none the setting knows.
std::string value_from(const Setting& s, std::string_view found) {
    if (found.empty()) return {};
    auto v = normal(s.store, found);
    // (a unit after a number, "200 nits", is taken off before anything is compared, as the 1.1.0 launcher did)
    const auto suffix = normal(s.store, s.other.suffix);
    if (!suffix.empty() && v.size() >= suffix.size() && v.ends_with(suffix)) v.resize(v.size() - suffix.size());
    for (const auto& c : s.choices) {
        if (normal(s.store, c.value) == v) return std::string(c.value);
        for (auto w : words(c.reads))
            if (normal(s.store, w) == v) return std::string(c.value);
    }
    if (!s.other.most) return {};
    std::string_view number = v;
    int n;
    if (s.other.digits) {
        if (!all_digits(number) || number.size() > static_cast<size_t>(s.other.digits)) return {};
        n = std::atoi(std::string(number).c_str());
    } else {
        n = std::atoi(std::string(number).c_str());
    }
    if (s.other.floor && n < s.other.floor) n = s.other.floor;
    if (n < s.other.least || n > s.other.most) return {};
    if (s.other.cap && n > s.other.cap) n = s.other.cap;
    auto text = std::to_string(n);
    for (const auto& c : s.choices)
        if (c.value == text) return std::string(c.value);
    return text;
}
}

std::string squash(std::string_view text) {
    std::string out;
    for (unsigned char c : text)
        if (std::isalnum(c)) out += static_cast<char>(std::tolower(c));
    return out;
}

std::string line_value(std::string_view text, std::string_view name) {
    std::string found;
    for (auto row : rows_of(text)) {
        row = trim(row);
        if (row.empty() || row[0] == '#' || row[0] == ';' || row[0] == '[') continue;
        if (auto hash = row.find(" #"); hash != std::string_view::npos) row = trim(row.substr(0, hash));
        auto eq = row.find('=');
        if (eq != std::string_view::npos && squash(row.substr(0, eq)) == name) found = std::string(trim(row.substr(eq + 1)));
    }
    return found;
}

std::string with_line(std::string_view text, std::string_view name, std::string_view line) {
    auto rows = rows_of(text);
    int found = -1;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        auto t = trim(rows[i]);
        auto eq = t.find('=');
        if (eq != std::string_view::npos && t[0] != '#' && t[0] != ';' && squash(t.substr(0, eq)) == name) found = i;
    }
    std::string out;
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        if (i == found) {
            out += line;
            if (!rows[i].empty() && rows[i].back() == '\r') out += '\r';
        } else {
            out += rows[i];
        }
        out += '\n';
    }
    if (found < 0) {
        out += line;
        out += '\n';
    }
    return out;
}

int choice_of(const Setting& s, std::string_view value) {
    for (size_t i = 0; i < s.choices.size(); ++i)
        if (s.choices[i].value == value) return static_cast<int>(i);
    return -1;
}

Values defaults(std::span<const Setting> settings, const Screen& screen, int lines, int least, int most) {
    Values v;
    for (const auto& s : settings) {
        std::string value(s.choices[s.standard].value);
        if (s.automatic == Automatic::Scale && screen.width > 0 && screen.height > 0 && lines > 0) {
            const int fit = std::min(screen.height, screen.width * 3 / 4);
            const auto scale = std::to_string(std::clamp((fit + lines - 1) / lines, least, most));
            if (choice_of(s, scale) >= 0) value = scale;
        }
        if (s.automatic == Automatic::Rate && screen.hz > 0)
            for (int rate : {120, 180, 240})
                if (screen.hz >= rate - 5 && screen.hz <= rate + 5 && choice_of(s, std::to_string(rate)) >= 0)
                    value = std::to_string(rate);
        v.value.push_back(value);
    }
    return v;
}

namespace {
std::string unquote(std::string_view literal) {
    if (literal.size() >= 2 && literal.front() == '"' && literal.back() == '"') literal = literal.substr(1, literal.size() - 2);
    return std::string(literal);
}
std::string_view text_of(const Texts& texts, std::string_view file) {
    auto it = texts.find(file);
    return it == texts.end() ? std::string_view{} : std::string_view(it->second);
}
// A File setting's value in its files, or what the game takes when they do not say (its `absent`), or nothing.
std::optional<std::string> file_value(const Setting& s, const Texts& texts, std::string_view file, std::string_view path) {
    if (auto v = toml::get(text_of(texts, file), path)) return v;
    for (const auto& a : s.absent)
        if (a.file == file && a.path == path) return unquote(a.literal);
    return std::nullopt;
}
bool holds(const Setting& s, const Texts& texts, const Assign& condition) {
    const bool other = !condition.literal.empty() && condition.literal[0] == '!';
    const auto wanted = unquote(other ? condition.literal.substr(1) : condition.literal);
    const auto v = file_value(s, texts, condition.file, condition.path);
    if (!v) return other;
    return other ? *v != wanted : *v == wanted;
}
bool digits_only(std::string_view s) { return all_digits(s); }
// A value as the setting writes it before quoting: a number in its form ("4" as "4x"), anything else as it is.
std::string formed(const Setting& s, std::string_view value) {
    std::string text(value);
    if (!s.number.empty() && digits_only(value))
        if (auto at = s.number.find("{}"); at != std::string_view::npos)
            text = std::string(s.number.substr(0, at)) + text + std::string(s.number.substr(at + 2));
    return text;
}
// The value a File setting's files give it, or empty when they give none it knows.
std::string file_setting(const Setting& s, const Texts& texts) {
    int best = -1;
    size_t most = 0;
    for (size_t c = 0; c < s.choices.size(); ++c) {
        const auto& match = s.choices[c].match;
        if (match.empty() || match.size() <= most) continue;
        if (std::all_of(match.begin(), match.end(), [&](const Assign& a) { return holds(s, texts, a); })) {
            best = static_cast<int>(c);
            most = match.size();
        }
    }
    if (best >= 0) return std::string(s.choices[best].value);
    if (s.key.empty()) return {};
    const auto found = file_value(s, texts, s.file, s.key);
    if (!found) return {};
    for (const auto& c : s.choices) {
        if (!c.match.empty()) continue;
        if (unquote(c.literal.empty() ? formed(s, c.value) : c.literal) == *found) return std::string(c.value);
        for (auto w : words(c.reads))
            if (!w.empty() && w == *found) return std::string(c.value);
    }
    if (!s.other.most) return {};
    std::string_view number = *found;
    if (!s.number.empty()) {
        const auto at = s.number.find("{}");
        const auto prefix = s.number.substr(0, at), suffix = s.number.substr(at + 2);
        if (number.size() < prefix.size() + suffix.size() || !number.starts_with(prefix) || !number.ends_with(suffix)) return {};
        number = number.substr(prefix.size(), number.size() - prefix.size() - suffix.size());
    }
    if (s.other.digits && (!all_digits(number) || number.size() > static_cast<size_t>(s.other.digits))) return {};
    int n = std::atoi(std::string(number).c_str());
    if (s.other.floor && n < s.other.floor) n = s.other.floor;
    if (n < s.other.least || n > s.other.most) return {};
    if (s.other.cap && n > s.other.cap) n = s.other.cap;
    return std::to_string(n);
}
}

Values read(std::span<const Setting> settings, const Texts& texts, const Values& base) {
    Values v = base;
    for (size_t i = 0; i < settings.size(); ++i) {
        const auto& s = settings[i];
        std::string value;
        if (s.store == Store::File) value = file_setting(s, texts);
        else if (s.store == Store::Keys) value = value_from(s, line_value(text_of(texts, "keys"), squash(s.key)));
        else value = value_from(s, ini_value(text_of(texts, "launcher"), s.key));
        if (!value.empty()) v.value[i] = value;
    }
    return v;
}

Values read(std::span<const Setting> settings, std::string_view keys_text, std::string_view launcher_text, const Values& base) {
    return read(settings, Texts{{"keys", std::string(keys_text)}, {"launcher", std::string(launcher_text)}}, base);
}

std::string literal_of(const Setting& s, std::string_view value) {
    for (const auto& c : s.choices)
        if (c.value == value && !c.literal.empty()) return std::string(c.literal);
    auto text = formed(s, value);
    return s.quoted ? "\"" + text + "\"" : text;
}

std::string toml_normal(std::string_view text) { return toml::normal(text); }

Texts write(std::span<const Setting> settings, Texts texts, const Values& was, const Values& now) {
    for (size_t i = 0; i < settings.size(); ++i) {
        const auto& s = settings[i];
        if (was.value[i] == now.value[i]) continue;
        if (s.store == Store::Keys) {
            texts["keys"] = with_line(texts["keys"], squash(s.key), std::string(s.key) + " = " + now.value[i]);
        } else if (s.store == Store::File) {
            const int c = choice_of(s, now.value[i]);
            if (c >= 0 && !s.choices[c].sets.empty()) {
                for (const auto& a : s.choices[c].sets) texts[std::string(a.file)] = toml::set(texts[std::string(a.file)], a.path, a.literal);
            } else if (!s.key.empty()) {
                if (c < 0)
                    for (const auto& a : s.other.sets) texts[std::string(a.file)] = toml::set(texts[std::string(a.file)], a.path, a.literal);
                texts[std::string(s.file)] = toml::set(texts[std::string(s.file)], s.key, literal_of(s, now.value[i]));
            }
        }
    }
    return texts;
}

std::string write_keys(std::span<const Setting> settings, std::string text, const Values& was, const Values& now) {
    for (size_t i = 0; i < settings.size(); ++i) {
        const auto& s = settings[i];
        if (s.store != Store::Keys || was.value[i] == now.value[i]) continue;
        text = with_line(text, squash(s.key), std::string(s.key) + " = " + now.value[i]);
    }
    return text;
}

std::string write_launcher(std::span<const Setting> settings, std::string_view text, const Values& v, bool crlf) {
    std::string out(text);
    for (size_t i = 0; i < settings.size(); ++i)
        if (settings[i].store == Store::Launcher) out = with_ini(out, settings[i].key, v.value[i], crlf);
    return out;
}

std::string label_of(const Setting& s, std::string_view value) {
    for (const auto& c : s.choices)
        if (c.value == value) return std::string(c.label);
    std::string label(s.other.label);
    if (auto at = label.find("{}"); at != std::string::npos) label.replace(at, 2, value);
    return label;
}

std::string ini_value(std::string_view text, std::string_view key) {
    const auto wanted = lower(key);
    for (auto row : rows_of(text)) {
        row = trim(row);
        if (row.empty() || row[0] == '#' || row[0] == ';' || row[0] == '[') continue;
        auto eq = row.find('=');
        if (eq != std::string_view::npos && lower(trim(row.substr(0, eq))) == wanted) return std::string(trim(row.substr(eq + 1)));
    }
    return {};
}

std::string with_ini(std::string_view text, std::string_view key, std::string_view value, bool crlf) {
    const char* end = crlf ? "\r\n" : "\n";
    const auto wanted = lower(key);
    auto rows = rows_of(text);
    std::string out;
    bool done = false;
    for (auto row : rows) {
        auto t = trim(row);
        auto eq = t.find('=');
        const bool cr = !row.empty() && row.back() == '\r';
        if (!done && !t.empty() && t[0] != '#' && t[0] != ';' && t[0] != '[' && eq != std::string_view::npos &&
            lower(trim(t.substr(0, eq))) == wanted) {
            out += std::string(trim(t.substr(0, eq))) + "=" + std::string(value) + (cr ? "\r" : "");
            done = true;
        } else {
            out += row;
        }
        out += '\n';
    }
    if (!done) {
        if (rows.empty()) out = std::string("[Launcher]") + end;
        out += std::string(key) + "=" + std::string(value) + end;
    }
    return out;
}

std::vector<std::string> game_arguments(std::span<const Setting> settings, const Values& v) {
    std::vector<std::string> args;
    std::string features;
    for (size_t i = 0; i < settings.size(); ++i) {
        const auto& s = settings[i];
        if (s.store != Store::Launcher) continue;
        const int c = choice_of(s, v.value[i]);
        if (c < 0) continue;
        for (auto a : words(s.choices[c].args))
            if (!a.empty()) args.emplace_back(a);
        if (!s.choices[c].feature.empty()) {
            if (!features.empty()) features += ',';
            features += s.choices[c].feature;
        }
    }
    if (!features.empty()) {
        args.emplace_back("--features");
        args.push_back(features);
    }
    return args;
}

std::string apply_play(std::span<const Setting> settings, std::span<const std::string> args, Values& kept, Values& run,
                       bool linux_launcher, std::vector<std::string>& ignored) {
    auto option_of = [](const Setting& s) {
        std::string option = "--" + std::string(s.name);
        std::replace(option.begin(), option.end(), '_', '-');
        return option;
    };
    for (size_t n = 0; n < args.size(); ++n) {
        auto arg = args[n];
        // "--name value", as RecompLauncher profiles of some games' first releases passed it
        if (arg.find('=') == std::string::npos && n + 1 < args.size())
            for (const auto& s : settings)
                if (arg == option_of(s)) { arg += "=" + args[++n]; break; }
        bool known = false;
        auto take = [&](size_t i, const std::string& value) {
            known = true;
            if (linux_launcher && !settings[i].linux_too) {
                ignored.push_back(arg);
                return;
            }
            run.value[i] = value;
            if (settings[i].play_kept) kept.value[i] = value;
        };
        for (size_t i = 0; i < settings.size() && !known; ++i) {
            const auto& s = settings[i];
            const auto option = option_of(s);
            // A whole argument the value's own choice has too keeps the value.
            if (arg.starts_with("--") && arg.find('=') == std::string::npos)
                if (int c = choice_of(s, run.value[i]); c >= 0)
                    for (auto w : words(s.choices[c].play))
                        if (w == arg) { take(i, run.value[i]); break; }
            for (const auto& c : s.choices) {
                if (known) break;
                for (auto w : words(c.play.empty() ? c.value : c.play)) {
                    const bool match = w.starts_with("--") ? arg == w : arg == option + "=" + std::string(w);
                    if (match) { take(i, std::string(c.value)); break; }
                }
            }
            if (!known && s.other.play_most && arg.starts_with(option + "=")) {
                const auto number = arg.substr(option.size() + 1);
                const int value = all_digits(number) && number.size() <= 9 ? std::atoi(number.c_str()) : -1;
                if (value >= s.other.least && value <= s.other.play_most && std::to_string(value) == number) take(i, number);
            }
        }
        if (!known) return arg;
    }
    return {};
}
}
