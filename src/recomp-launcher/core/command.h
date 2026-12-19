// Command lines from the profile's templates: the setup worker's, the game's, and their environments
// (consoles/<console>.json "setup", "play", "verify", "environment").
//
// A template is a list of items. An item is text in which {name} stands for a value; an item that is one {name} alone
// and names a list (the game's settings, extra arguments) is replaced by the list's items. Conditions are items of
// their own: "\x01?flag" begins a part kept only when the flag is set ("\x01?!flag" when it is not), "\x01:" begins
// what is kept otherwise, "\x01." ends it. tools/recomp_profile.py writes them from the JSON form
// {"if": "flag", "then": [...], "else": [...]}.
#pragma once
#include <map>
#include <set>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace core {

struct Context {
    std::map<std::string, std::string, std::less<>> values;
    std::map<std::string, std::vector<std::string>, std::less<>> lists;
    std::set<std::string, std::less<>> flags;
};

struct TemplateError : std::runtime_error {
    using std::runtime_error::runtime_error;
};

// The template's items with its values put in. A name the context has no value for throws TemplateError.
std::vector<std::string> expand(std::span<const std::string_view> items, const Context&);
// One text item with its values put in.
std::string fill(std::string_view text, const Context&);

// A Windows command line: each argument quoted as CommandLineToArgvW reads it back.
std::string windows_quote(std::string_view argument);
std::string windows_command_line(std::span<const std::string> arguments);
}
