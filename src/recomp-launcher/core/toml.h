// A game's own TOML settings file, changed a line at a time: what the launcher's settings read and write when the game
// keeps them in TOML (PSXRecomp's settings.toml and mods/state.toml). Everything else in the file, comments included,
// is left as it is: a launcher before version 2 wrote these files by the same rules, which tests/core/test_files.cpp
// keeps.
//
// A path names one value:
//   "table.key"                    key in [table] ("key" alone: before the first table)
//   "@package/feature.key"         a key of the [[feature]] block whose package_id and id are those
//   "@package/feature.values.key"  a key of that block's [feature.values]
#pragma once
#include <optional>
#include <string>
#include <string_view>

namespace core::toml {

// The value at `path`, its quotes taken off (a bare value without a trailing comment), or nothing when the file has
// none. The last line that sets it counts.
std::optional<std::string> get(std::string_view text, std::string_view path);

// The text with the value at `path` set to the TOML literal `literal` ("\"opengl\"", "true", "2"): the line that has
// it, else a new line after its table's last key, else a new table (or [[feature]] block) at the end of the file.
// Lines end in \n afterwards, as the runtime writes them.
std::string set(std::string_view text, std::string_view path, std::string_view literal);

// The text as set() leaves it: lines ending in \n (a \r before it taken off), the last one too.
std::string normal(std::string_view text);

}
