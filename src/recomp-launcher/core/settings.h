// Settings, as the profile describes them (consoles/<console>.json and the game's own): where each is kept, the words
// read as each choice, what the game is given, and RecompLauncher's Play words. The tables are written into game.h by
// tools/recomp_profile.py; tests make up their own.
#pragma once
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace core {

// The launcher's pages, numbered as launcher_view::Page numbers them.
enum Page : int { Home, Display, Picture, Game, Controls, Build };

enum class Store {
    Keys,      // a line of the game's own settings file (PlayStation 2: keys.ini), which the game reads itself
    Launcher,  // a line of launcher.ini, given to the game as arguments when it starts
    File,      // a value of one of the console's TOML files (core/toml.h), which the game reads itself
};

// A value of one of the console's files (Store::File): the file's name, the value's path (core/toml.h) and a TOML
// literal. In a choice's `match`, a literal starting with ! holds when the value is anything else.
struct Assign {
    std::string_view file, path, literal;
};

struct Choice {
    std::string_view label;    // what the list shows (UTF-8)
    std::string_view value;    // what is written: "on", "120", "sharp_edges", "-1"
    std::string_view reads;    // other words read as this choice, '|' between them, compared as squash() makes them
    std::string_view args;     // Launcher: what the game is given for it, '|' between arguments ("--fullscreen")
    std::string_view feature;  // Launcher: an entry of --features ("smooth_motion=2")
    std::string_view play;     // RecompLauncher's words for it, '|' between them; "--x" alone is a whole argument
    // Store::File:
    std::string_view literal;          // what is written at the setting's key (empty: the value, as the setting writes it)
    std::span<const Assign> sets = {};  // what is written instead, when it is chosen (several values, in order)
    std::span<const Assign> match = {}; // the values that make it this choice: the choice whose conditions all hold
                                        // and are the most wins, before the setting's key is read
    bool hidden = false;               // not in the list until a file says it
};

// Numbers that are not one of the choices but are read all the same, and shown as an added choice.
struct Other {
    int least = 0, most = 0;   // most 0: none
    int cap = 0;               // a number above it is read as it (0: none)
    int digits = 0;            // at most this many digits (0: the number is read as atoi does, from the start)
    std::string_view suffix;   // taken off the end before reading ("nits")
    std::string_view label;    // the added choice's label, {} for the number ("{} fps")
    int play_most = 0;         // RecompLauncher's --name=N takes such a number up to this (0: only the choices)
    std::span<const Assign> sets = {};  // (a File setting) written before the number itself, as a mod it needs turned on
    int floor = 0;             // a number below it, or a text atoi reads as one, is read as it (0: none)
};

enum class Automatic { None, Scale, Rate };

struct Setting {
    std::string_view name;     // also RecompLauncher's setting and, with - for _, its Play option (--name=word)
    std::string_view label;
    int page;                  // the page it is shown on (the launcher's own numbering)
    int slot;                  // its place on that page, from the top (the table's order is the order lines are written)
    Store store;
    std::string_view key;      // the line's name as written ("sharp_2d"); lines are matched by squash(key)
    std::span<const Choice> choices;
    int standard;              // the default choice
    Other other{};
    Automatic automatic = Automatic::None;
    bool linux_too = true;     // false: not offered on Linux
    bool play_kept = true;     // a Play option for it is written to its file (false: for that run only)
    // Store::File:
    std::string_view file;     // the file its key is in
    std::string_view number;   // how a number is written, {} for it ("{}x"); a number is read only in that form
    bool quoted = false;       // its values are TOML strings
    std::span<const Assign> absent = {};  // the values a file that lacks them has (the game's own defaults)
};

// The value each setting has: a choice's value, or an Other number as text.
struct Values {
    std::vector<std::string> value;
    bool operator==(const Values&) const = default;
};

// Letters and digits only, lower case: how names and values of settings files are compared.
std::string squash(std::string_view);
// The value the game reads for a name (squashed): the last active line that sets it; a line starting with #, ; or [
// does not count, nor what follows " #".
std::string line_value(std::string_view text, std::string_view name);
// The text with the name's last active line replaced by `line` (a trailing \r kept), or `line` added at the end.
std::string with_line(std::string_view text, std::string_view name, std::string_view line);

// What screen the game starts on, for the settings a first start picks (Automatic).
struct Screen {
    int width = 0, height = 0, hz = 0;  // 0: not known
};

// The index of a choice whose value is `value`, or -1.
int choice_of(const Setting&, std::string_view value);
// The defaults, with the Automatic ones picked for the screen (each step of the scale adds `lines` of picture, from
// `least` to `most` steps).
Values defaults(std::span<const Setting>, const Screen&, int lines, int least = 1, int most = 6);
// The values read from the two files; what a file does not say keeps `base` (the defaults).
Values read(std::span<const Setting>, std::string_view keys_text, std::string_view launcher_text, const Values& base);
// The keys file with each Keys setting that differs between `was` and `now` written.
std::string write_keys(std::span<const Setting>, std::string text, const Values& was, const Values& now);
// The files the settings are kept in, by name: "keys" (Store::Keys), "launcher" (launcher.ini) and the console's own.
using Texts = std::map<std::string, std::string, std::less<>>;
// The values read from the files; what the files do not say keeps `base` (the defaults).
Values read(std::span<const Setting>, const Texts&, const Values& base);
// The files with each Keys and File setting that differs between `was` and `now` written, in the table's order.
Texts write(std::span<const Setting>, Texts, const Values& was, const Values& now);
// The TOML literal a File setting's value is written as.
std::string literal_of(const Setting&, std::string_view value);
// A TOML file's text as it is compared and written: lines ending in \n, the last one too.
std::string toml_normal(std::string_view text);

// launcher.ini with each Launcher setting's line, and the other lines kept.
// New lines end as `crlf` says (Windows writes \r\n, as its own profile functions did); a line replaced keeps its end.
std::string write_launcher(std::span<const Setting>, std::string_view text, const Values&, bool crlf = false);
// The label a value shows: its choice's, or Other's with the number.
std::string label_of(const Setting&, std::string_view value);

// launcher.ini's own lines: key=value under [Launcher]; keys compared without case.
std::string ini_value(std::string_view text, std::string_view key);
std::string with_ini(std::string_view text, std::string_view key, std::string_view value, bool crlf = false);

// What the game is given for the Launcher settings: each chosen args, then one --features with the features joined.
std::vector<std::string> game_arguments(std::span<const Setting>, const Values&);

// RecompLauncher's Play arguments applied to the values: `kept` gets what is written to the files (play_kept), `run`
// everything, for this run. A setting the Linux launcher does not offer is passed over, its argument added to
// `ignored`. "--name value" is read as "--name=value". A whole argument ("--fullscreen") that the value's own choice
// also has leaves the value as it is (fullscreen asked for, exclusive fullscreen kept). Returns the first argument no
// setting knows (empty: all were known).
std::string apply_play(std::span<const Setting>, std::span<const std::string> args, Values& kept, Values& run,
                       bool linux_launcher, std::vector<std::string>& ignored);
}
