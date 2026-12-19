"""A game's profile, release/game.json: everything the shared launcher says or draws that belongs to one game.

The launcher's tools call use(<game repository>) first; the Windows launcher reads the profile as game.h (header()), the
Linux launcher as game_linux.h (linux_header()), and both read game_settings.h and game_commands.h. README.md describes
each key.
"""
import copy
import json
from pathlib import Path
import re

PROFILE = "release/game.json"
# What every game of a console shares: its settings, the files its games keep for the player (consoles/<console>.json).
CONSOLES = Path(__file__).resolve().parents[1] / "consoles"
# The shared launcher inside a game's repository: a copy of one commit of desmou/recomp-launcher (scripts/update_launcher.py).
VENDOR = "src/recomp-launcher"

_root = None
_game = None

# Text every profile has, and what each console's games add.
TEXT = ("app", "title", "disc", "region", "serial", "system", "repository", "files", "id", "env", "short", "names")
CONSOLE_TEXT = {"ps2": ("game_dir", "build_dir", "memory_card"), "ps1": ("program", "disc_cue", "disc_bin")}
PATTERNS = {
    # The app's name is also its folder's and its program's, and stands in single quotes in the installer.
    "app": r"[A-Za-z0-9][A-Za-z0-9 &.-]*[A-Za-z0-9]",
    "title": r"[A-Za-z0-9][A-Za-z0-9 :&.-]*[A-Za-z0-9]",
    "disc": r"[A-Za-z0-9][A-Za-z0-9 :&.()-]*[A-Za-z0-9)]",
    "region": r"[A-Za-z]+",
    "serial": r"[A-Z]{4}-[0-9]{5}",
    "system": r"[A-Za-z0-9][A-Za-z0-9 ]*[A-Za-z0-9]",
    "repository": r"[A-Za-z0-9-]+/[A-Za-z0-9._-]+",
    "files": r"[A-Za-z0-9][A-Za-z0-9-]*[A-Za-z0-9]",
    "id": r"[a-z0-9][a-z0-9-]*[a-z0-9]",
    "env": r"[A-Z][A-Z0-9]*",
    "short": r"[a-z][a-z0-9]*",
    "names": r"[A-Za-z][A-Za-z0-9]*",
    "game_dir": r"games/[a-z0-9_]+",
    "build_dir": r"build/[a-z0-9_-]+",
    "memory_card": r"[a-z0-9_]+\.ps2",
    # PlayStation: the game's program in the build, and the disc's files the build keeps (disc/<name>)
    "program": r"[A-Za-z0-9][A-Za-z0-9_.-]*",
    "disc_cue": r"[A-Za-z0-9][A-Za-z0-9 &.,()'-]*\.cue",
    "disc_bin": r"[A-Za-z0-9][A-Za-z0-9 &.,()'-]*\.bin",
}
# The disc images setup reads (disc_formats), and the launcher's words for them: the choose button, Home's line, the file
# chooser's patterns, the status line's and the Setup Guide's.
DISC_WORDS = {
    ("iso",): {"choose": "Choose ISO…", "kind": "ISO image of your own disc", "patterns": ["iso"],
               "choice": "the image of your", "open": "the .iso image made from your own", "example": ".iso"},
    ("cue", "bin", "iso"): {"choose": "Choose disc…", "kind": "Your CUE + BIN or ISO", "patterns": ["cue", "bin", "iso"],
                            "choice": "the CUE + BIN or ISO image of your",
                            "open": "the CUE beside its BIN, or an ISO made from your own", "example": ".cue"},
    ("cue", "chd"): {"choose": "Choose disc…", "kind": "CUE/BIN or CHD image of your own disc", "patterns": ["cue", "chd"],
                     "choice": "the image of your", "open": "the .cue file (with its .bin beside it) or the .chd image made "
                     "from your own", "example": ".cue"},
}
# The launcher's colours. Opaque ones are #rrggbb (GDI); the drawn artwork's carry their opacity first, #aarrggbb (GDI+).
OPAQUE = ("background", "panel", "input", "white", "secondary", "accent", "action", "action_pressed", "action_hover", "ink",
          "card_rule", "frame_edge", "field_edge", "sidebar_rule", "logo_mark", "footer", "footer_rule", "disabled_text",
          "disabled_accent", "nav_current", "nav_pressed", "nav_hover", "nav_rest", "nav_rule", "button_edge")
TRANSLUCENT = ("hero_from", "hero_to", "hero_dots", "hero_grid", "hero_rows", "halo", "halo_edge", "ring", "ring_light",
               "ring_red", "tick_major", "tick_minor", "callout_line", "callout_dot", "callout_low", "sidebar_from",
               "sidebar_to", "sidebar_corner", "sidebar_stripes")
PAGES = {"Display": 1, "Controls": 2}
CONSOLE_NAMES = ("ps2", "ps1")
# The pages settings can be on, numbered as core::Page and launcher_view::Page number them.
PAGE_NUMBERS = {"display": 1, "picture": 2, "game": 3, "controls": 4}
# The kinds of shape the Home picture and the emblem are lists of (art.picture, art.emblem.items): each item's keys, and
# its number in the launchers' Item.kind.
ITEMS = {"gradient": ({"box", "from", "to", "angle"}, {"fill"}, 0), "dots": ({"x", "y", "size", "color"}, set(), 1),
         "line": ({"points", "width", "color"}, set(), 2), "polygon": ({"points", "color"}, set(), 3),
         "ellipse": ({"box", "color"}, set(), 4), "glow": ({"box", "center", "edge"}, set(), 5),
         "arc": ({"box", "start", "sweep", "width", "color"}, set(), 6), "emblem": ({"at"}, set(), 7),
         "clip": ({"box", "items"}, set(), 8)}


def use(root):
    """Read and check the profile of the game repository at root; the launcher's tools use it from then on."""
    global _root, _game
    root = Path(root).resolve()
    _game = check(json.loads((root / PROFILE).read_text(encoding="utf-8")))
    _root = root
    return _game


def root():
    if _root is None:
        raise RuntimeError("recomp_profile.use(<game repository>) comes first")
    return _root


def game():
    if _game is None:
        raise RuntimeError("recomp_profile.use(<game repository>) comes first")
    return _game


def _color(value, translucent, where):
    if not isinstance(value, str) or not re.fullmatch(r"#[0-9a-f]{8}" if translucent else r"#[0-9a-f]{6}", value):
        raise ValueError(f"{PROFILE}: {where} must be {'#aarrggbb' if translucent else '#rrggbb'} in lower case")
    return value


def _points(value, where, least, most):
    if (not isinstance(value, list) or not least <= len(value) <= most
            or any(not isinstance(p, list) or len(p) != 2 or any(not isinstance(n, (int, float)) or isinstance(n, bool) for n in p)
                   for p in value)):
        raise ValueError(f"{PROFILE}: {where} must be {least} to {most} [x, y] points")
    return value


def _number(value):
    return isinstance(value, (int, float)) and not isinstance(value, bool)


def _text(value, where, pattern=r"[^\x00-\x1f\"\\@$`]+"):
    if not isinstance(value, str) or not re.fullmatch(pattern, value):
        raise ValueError(f"{PROFILE}: {where} is missing or has characters the launcher cannot carry")
    return value


def _items(items, where, nested):
    """A list of shapes (ITEMS): the Home picture's (nested: a clip holds its own) or the emblem's."""
    if not isinstance(items, list) or not items:
        raise ValueError(f"{PROFILE}: {where} lists shapes")
    for n, item in enumerate(items):
        at = f"{where}[{n}]"
        kind = item.get("kind") if isinstance(item, dict) else None
        if kind not in ITEMS or (kind in ("emblem", "clip") and not nested):
            raise ValueError(f"{PROFILE}: {at}.kind is one of {sorted(ITEMS) if nested else sorted(set(ITEMS) - {'emblem', 'clip'})}")
        need, may, _ = ITEMS[kind]
        if not need <= set(item) - {"kind"} <= need | may:
            raise ValueError(f"{PROFILE}: {at} ({kind}) has {sorted(need)}" + (f" and may have {sorted(may)}" if may else ""))
        for key in ("color", "from", "to", "center", "edge"):
            if key in item:
                _color(item[key], True, f"{at}.{key}")
        for key in ("box", "fill"):
            if key in item and (not isinstance(item[key], list) or len(item[key]) != 4 or not all(map(_number, item[key]))):
                raise ValueError(f"{PROFILE}: {at}.{key} is [x, y, width, height]")
        if kind == "polygon":
            _points(item["points"], f"{at}.points", 3, 32)
        if kind == "line":
            _points(item["points"], f"{at}.points", 2, 2)
        for key in ("x", "y"):
            if key in item and (not isinstance(item[key], list) or len(item[key]) != 3 or not all(map(_number, item[key]))
                                or item[key][2] <= 0):
                raise ValueError(f"{PROFILE}: {at}.{key} is [from, below, step]")
        for key in ("angle", "start", "sweep", "width", "size"):
            if key in item and not _number(item[key]):
                raise ValueError(f"{PROFILE}: {at}.{key} is a number")
        if kind == "emblem" and (not isinstance(item["at"], list) or len(item["at"]) != 4 or not all(map(_number, item["at"]))):
            raise ValueError(f"{PROFILE}: {at}.at is [x, y, size, angle]")
        if kind == "clip":
            _items(item["items"], f"{at}.items", nested=True)


def _assigns(value, where, files):
    if (not isinstance(value, list) or any(not isinstance(a, list) or len(a) != 3 or not all(isinstance(x, str) for x in a)
                                           or a[0] not in files for a in value)):
        raise ValueError(f"{PROFILE}: {where} lists [file, path, literal], each file one of {sorted(files)}")


def _setting(st, where, plan):
    """One of the game's own settings, written as the console's are."""
    keys = {"name", "label", "page", "slot", "store", "choices", "default"}
    may = {"key", "other", "automatic", "linux", "play_kept", "file", "number", "quoted", "absent"}
    if not isinstance(st, dict) or not keys <= set(st) <= keys | may:
        raise ValueError(f"{PROFILE}: {where} needs {sorted(keys)} and may have {sorted(may)}")
    _text(st["name"], f"{where}.name", r"[a-z][a-z0-9]*(_[a-z0-9]+)*")
    _text(st["label"], f"{where}.label")
    if st["page"] not in PAGE_NUMBERS or not isinstance(st["slot"], int) or st["store"] not in ("keys", "launcher", "file"):
        raise ValueError(f"{PROFILE}: {where} has a page of {sorted(PAGE_NUMBERS)}, a slot, and the store keys, launcher or file")
    if "other" in st:
        other = st["other"]
        numbers = ("least", "most", "cap", "digits", "play_most", "floor")
        if (not isinstance(other, dict) or not {"most", "label"} <= set(other)
                or set(other) - {*numbers, "suffix", "label", "sets"}
                or any(not isinstance(other.get(k, 0), int) or other.get(k, 0) < 0 for k in numbers)
                or not other.get("least", 0) <= other.get("floor", 0) <= other["most"] and other.get("floor", 0)):
            raise ValueError(f"{PROFILE}: {where}.other has most and label, and may have {[*numbers, 'suffix', 'sets']} "
                             "(a floor between least and most)")
    files = {f["name"] for f in plan.get("files", [])}
    if st["store"] == "file":
        if st.get("file") not in files:
            raise ValueError(f"{PROFILE}: {where}.file is one of the console's files {sorted(files)}")
        _assigns(st.get("absent", []), f"{where}.absent", files)
        if isinstance(st.get("other"), dict):
            _assigns(st["other"].get("sets", []), f"{where}.other.sets", files)
    if not isinstance(st["choices"], list) or not st["choices"]:
        raise ValueError(f"{PROFILE}: {where}.choices lists its choices")
    for n, ch in enumerate(st["choices"]):
        if (not isinstance(ch, dict) or not {"label", "value"} <= set(ch)
                or set(ch) - {"label", "value", "reads", "args", "feature", "play", "literal", "sets", "match", "hidden"}):
            raise ValueError(f"{PROFILE}: {where}.choices[{n}] needs label and value")
        _text(ch["label"], f"{where}.choices[{n}].label")
        for key in ("sets", "match"):
            if key in ch:
                _assigns(ch[key], f"{where}.choices[{n}].{key}", files)
        if st["store"] == "file" and "key" not in st and not ch.get("sets"):
            raise ValueError(f"{PROFILE}: {where}.choices[{n}] says what it writes (sets): the setting has no key")
    if not any(ch["value"] == st["default"] for ch in st["choices"]):
        raise ValueError(f"{PROFILE}: {where}.default is not one of its choices")


def text_keys(profile):
    """The text keys of the profile: every game's, then its console's."""
    return TEXT + CONSOLE_TEXT[profile.get("console", "ps2")]


def check(profile):
    """The profile as read, once every key the launcher needs is there and well formed."""
    if not isinstance(profile, dict):
        raise ValueError(f"{PROFILE} must hold one object")
    if profile.get("console", "ps2") not in CONSOLE_NAMES:
        raise ValueError(f"{PROFILE}: console is one of {sorted(CONSOLE_NAMES)}")
    own_text = CONSOLE_TEXT[profile.get("console", "ps2")]
    known = set(TEXT) | set(own_text) | {"scripts", "linux_scripts", "picture", "display_hint", "picture_hint", "options",
                                         "settings", "texts", "setup_space", "art", "disc_formats", "build_time",
                                         "documents", "console", "discs", "source_bundle", "maintainer_folder"}
    if set(profile) - known:
        raise ValueError(f"{PROFILE}: unknown keys {sorted(set(profile) - known)}")
    for key in TEXT + own_text:
        _text(profile.get(key), key, PATTERNS[key])
    plan = console(profile)
    for key in ("scripts", "linux_scripts"):
        names = profile.get(key)
        if (not isinstance(names, list) or not names
                or any(not isinstance(n, str) or not re.fullmatch(r"scripts/[A-Za-z0-9_.-]+", n) for n in names)):
            raise ValueError(f"{PROFILE}: {key} must list files under scripts/")
    for key in ("scripts", "linux_scripts"):
        for name in plan[key + "_needed"]:
            if name not in profile[key]:
                raise ValueError(f"{PROFILE}: {key} must name {name}")
    if "source_bundle" in profile:
        _text(profile["source_bundle"], "source_bundle", r"release/[a-z_]+\.py")
    if plan.get("source") == "bundle" and "source_bundle" not in profile:
        raise ValueError(f"{PROFILE}: a {plan['system']} game names its source_bundle (release/<name>.py)")
    picture = profile.get("picture")
    sized = any(ch["label"].startswith("@picture.sizes") for st in plan["settings"] for ch in st["choices"])
    if (not isinstance(picture, dict) or set(picture) != ({"lines", "sizes", "ultrawide"} if sized else {"lines", "ultrawide"})
            or not isinstance(picture["lines"], int) or not 100 <= picture["lines"] <= 1000
            or not isinstance(picture["ultrawide"], bool)
            or (sized and (not isinstance(picture["sizes"], list) or len(picture["sizes"]) != 6))):
        raise ValueError(f"{PROFILE}: picture needs lines (one picture's height), ultrawide (true or false)"
                         + (" and six sizes" if sized else ""))
    for n, label in enumerate(picture.get("sizes", [])):
        _text(label, f"picture.sizes[{n}]")
    _text(profile.get("display_hint"), "display_hint")
    if "picture_hint" in profile:
        _text(profile["picture_hint"], "picture_hint")
    if "setup_space" in profile:
        _text(profile["setup_space"], "setup_space", r"about [^\x00-\x1f\"\\@$`]+")
    if tuple(profile.get("disc_formats") or ()) not in DISC_WORDS:
        raise ValueError(f"{PROFILE}: disc_formats is one of {[list(k) for k in DISC_WORDS]}")
    texts = profile.get("texts", {})
    if not isinstance(texts, dict) or set(texts) - set(plan["texts"]):
        raise ValueError(f"{PROFILE}: texts gives some of the console's texts: {sorted(plan['texts'])}")
    for key, value in texts.items():
        if not isinstance(value, str) or any(c in value for c in '"\\$`@'):
            raise ValueError(f"{PROFILE}: texts.{key} is text")
    discs(profile)
    _text(profile.get("build_time"), "build_time", r"[a-z][a-z ]*[a-z]")
    if "maintainer_folder" in profile:
        _text(profile["maintainer_folder"], "maintainer_folder", r"[a-z0-9]+(-[a-z0-9]+)*")
    documents = profile.get("documents", [])
    if (not isinstance(documents, list) or len(set(documents)) != len(documents)
            or any(not isinstance(n, str) or not re.fullmatch(r"(tests/)?[A-Za-z0-9_.-]+\.(md|py|txt)", n) for n in documents)):
        raise ValueError(f"{PROFILE}: documents lists files the release archives carry beside README.md, at the top or in tests/")
    options = profile.get("options")
    if not isinstance(options, list):
        raise ValueError(f"{PROFILE}: options must be a list (empty for none)")
    seen = set()
    for n, option in enumerate(options):
        where = f"options[{n}]"
        if not isinstance(option, dict) or not {"name", "label", "page", "default", "choices"} <= set(option) <= {
                "name", "label", "page", "default", "choices", "menu"}:
            raise ValueError(f"{PROFILE}: {where} needs name, label, page, default and choices (menu is optional)")
        _text(option["name"], f"{where}.name", r"[a-z][a-z0-9]*(_[a-z0-9]+)*")
        _text(option["label"], f"{where}.label")
        if option["name"] in seen or option["page"] not in PAGES or option["default"] not in ("on", "off"):
            raise ValueError(f"{PROFILE}: {where} repeats a name, or its page or default is not one the launcher has")
        seen.add(option["name"])
        choices = option["choices"]
        if (not isinstance(choices, list) or len(choices) != 2 or any(not isinstance(c, list) or len(c) != 2 for c in choices)
                or sorted(c[0] for c in choices) != ["off", "on"]):
            raise ValueError(f"{PROFILE}: {where}.choices must be [\"on\", label] and [\"off\", label], in the order shown")
        for value, label in choices:
            _text(label, f"{where}.choices")
        if "menu" in option:
            _text(option["menu"], f"{where}.menu")
    if sum(o["page"] == "Display" for o in options) > 1 or sum(o["page"] == "Controls" for o in options) > 2:
        raise ValueError(f"{PROFILE}: the Display page has room for one option and the Controls page for two")
    if options and "game_settings" not in plan:
        raise ValueError(f"{PROFILE}: a {plan['system']} game gives its own settings in full (settings), not options")
    own = profile.get("settings", [])
    if not isinstance(own, list):
        raise ValueError(f"{PROFILE}: settings lists the game's own settings, as the console's are written")
    names = {st["name"] for st in plan["settings"]} | {o["name"] for o in options}
    for n, setting in enumerate(own):
        _setting(setting, f"settings[{n}]", plan)
        if setting["name"] in names:
            raise ValueError(f"{PROFILE}: settings[{n}] has the name of another setting")
        names.add(setting["name"])
    art = profile.get("art")
    if (not isinstance(art, dict) or not {"title", "recomp", "colors", "emblem", "icon"} <= set(art)
            or len({"hero", "picture"} & set(art)) != 1 or set(art) - {"title", "recomp", "colors", "emblem", "icon", "hero", "picture"}):
        raise ValueError(f"{PROFILE}: art needs title, recomp, colors, emblem, icon, and hero or picture")
    if art["recomp"] not in ("large", "small", "inline"):
        raise ValueError(f"{PROFILE}: art.recomp is large (the title's third line), small (a line in the kicker's type) or "
                         "inline (after the title's last line, in the kicker's type)")
    if not isinstance(art["title"], list) or not 2 <= len(art["title"]) <= 3 or (len(art["title"]) == 3) != (art["recomp"] == "inline"):
        raise ValueError(f"{PROFILE}: art.title is the kicker and the title's line above RECOMP, or with RECOMP inline the "
                         "kicker and two lines")
    for n, words in enumerate(art["title"]):
        _text(words, f"art.title[{n}]")
    colors = art["colors"]
    if not isinstance(colors, dict) or set(colors) != set(OPAQUE) | set(TRANSLUCENT):
        missing, extra = sorted((set(OPAQUE) | set(TRANSLUCENT)) - set(colors or {})), sorted(set(colors or {}) - set(OPAQUE) - set(TRANSLUCENT))
        raise ValueError(f"{PROFILE}: art.colors lacks {missing} or has unknown {extra}")
    for key in OPAQUE:
        _color(colors[key], False, f"art.colors.{key}")
    for key in TRANSLUCENT:
        _color(colors[key], True, f"art.colors.{key}")
    emblem = art["emblem"]
    if isinstance(emblem, dict) and set(emblem) == {"items"}:
        _items(emblem["items"], "art.emblem.items", nested=False)
    elif not isinstance(emblem, dict) or not {"shapes", "lines"} <= set(emblem) <= {"shapes", "lines", "origin"} or not emblem["shapes"]:
        raise ValueError(f"{PROFILE}: art.emblem needs shapes and lines (and may give the origin its points are drawn around), "
                         "or items")
    if "origin" in emblem:
        _points([emblem["origin"]], "art.emblem.origin", 1, 1)
    for n, item in enumerate(emblem.get("shapes", [])):
        if not isinstance(item, dict) or set(item) != {"color", "points"}:
            raise ValueError(f"{PROFILE}: art.emblem.shapes[{n}] needs color and points")
        _color(item["color"], True, f"art.emblem.shapes[{n}].color")
        _points(item["points"], f"art.emblem.shapes[{n}].points", 3, 8)
    for n, item in enumerate(emblem.get("lines", [])):
        if (not isinstance(item, dict) or set(item) != {"color", "width", "points"}
                or not isinstance(item["width"], (int, float)) or not 0 < item["width"] <= 10):
            raise ValueError(f"{PROFILE}: art.emblem.lines[{n}] needs color, width and points")
        _color(item["color"], True, f"art.emblem.lines[{n}].color")
        _points(item["points"], f"art.emblem.lines[{n}].points", 2, 2)
    if "picture" in art:
        _items(art["picture"], "art.picture", nested=True)
    hero = art.get("hero", {"angle": 0, "emblems": [[0, 0, 1, 0]], "backdrop": []})
    if not isinstance(hero, dict) or set(hero) != {"angle", "emblems", "backdrop"}:
        raise ValueError(f"{PROFILE}: art.hero needs angle (of the background's gradient), emblems and backdrop")
    if not isinstance(hero["angle"], (int, float)) or isinstance(hero["angle"], bool) or not 0 <= hero["angle"] < 360:
        raise ValueError(f"{PROFILE}: art.hero.angle is in degrees, 0 to 360")
    if (not isinstance(hero["emblems"], list) or not 1 <= len(hero["emblems"]) <= 6
            or any(not isinstance(e, list) or len(e) != 4 or any(not _number(v) for v in e) or not 0 < e[2] <= 10
                   for e in hero["emblems"])):
        raise ValueError(f"{PROFILE}: art.hero.emblems lists one to six [x, y, size, angle], drawn in that order")
    if not isinstance(hero["backdrop"], list):
        raise ValueError(f"{PROFILE}: art.hero.backdrop lists shapes drawn behind the grid (empty for none)")
    for n, item in enumerate(hero["backdrop"]):
        if not isinstance(item, dict) or set(item) != {"color", "points"}:
            raise ValueError(f"{PROFILE}: art.hero.backdrop[{n}] needs color and points")
        _color(item["color"], True, f"art.hero.backdrop[{n}].color")
        _points(item["points"], f"art.hero.backdrop[{n}].points", 3, 32)
    icon = art["icon"]
    if not isinstance(icon, list) or not icon:
        raise ValueError(f"{PROFILE}: art.icon lists the icon's facets")
    for n, item in enumerate(icon):
        if not isinstance(item, dict) or set(item) != {"color", "points"}:
            raise ValueError(f"{PROFILE}: art.icon[{n}] needs color and points")
        _color(item["color"], False, f"art.icon[{n}].color")
        _points(item["points"], f"art.icon[{n}].points", 3, 64)
        if any(not 0 <= v <= 64 for p in item["points"] for v in p):
            raise ValueError(f"{PROFILE}: art.icon[{n}] lies outside the 64-unit square")
    return profile


def rgb(value):
    return tuple(int(value[i:i + 2], 16) for i in range(1, len(value), 2))


def windows_exe(profile):
    return profile["files"] + "-Windows-x64.exe"


def discs(profile):
    """The discs the game takes, in order: the profile's "discs", or the one disc every PlayStation 2 game has. Each has a
    name (the templates' {disc:name}), a label, the products it may be (none: the chosen disc's), a Saturn header's disc
    number (0: any) and whether setup needs it. The first is the disc the player chooses."""
    given = profile.get("discs")
    if given is None:
        return [{"name": "game", "label": profile["disc"], "products": [], "number": 0, "required": True}]
    if not isinstance(given, list) or not 1 <= len(given) <= 8:
        raise ValueError(f"{PROFILE}: discs lists one to eight discs")
    out, names = [], set()
    for n, disc in enumerate(given):
        if not isinstance(disc, dict) or not {"name", "label"} <= set(disc) <= {"name", "label", "products", "number", "required"}:
            raise ValueError(f"{PROFILE}: discs[{n}] has a name and a label, and may have products, number and required")
        _text(disc["name"], f"discs[{n}].name", r"[a-z][a-z0-9_]*")
        _text(disc["label"], f"discs[{n}].label")
        if disc["name"] in names:
            raise ValueError(f"{PROFILE}: discs[{n}].name is used twice")
        names.add(disc["name"])
        products = disc.get("products", [])
        if not isinstance(products, list) or any(not isinstance(x, str) or not re.fullmatch(r"[A-Z0-9][A-Z0-9-]{2,15}", x) for x in products):
            raise ValueError(f"{PROFILE}: discs[{n}].products lists products such as T-9999G or TEST-12345")
        number = disc.get("number", 0)
        if not isinstance(number, int) or isinstance(number, bool) or not 0 <= number <= 9:
            raise ValueError(f"{PROFILE}: discs[{n}].number is 0 (any) to 9")
        required = disc.get("required", n == 0)
        if not isinstance(required, bool) or (n == 0 and not required):
            raise ValueError(f"{PROFILE}: discs[{n}].required is true or false, and the first disc is required")
        out.append({"name": disc["name"], "label": disc["label"], "products": products, "number": number, "required": required})
    return out


def cue(profile):
    """Whether setup also reads a CUE sheet with its BIN."""
    return "cue" in profile["disc_formats"]


def option_flag(option):
    return "--" + option["name"].replace("_", "-")


def iso_example(profile):
    """The disc image the Linux launcher's help names as an example."""
    return re.sub(r"[^A-Za-z0-9]+", "-", profile["disc"]).strip("-") + (".cue" if cue(profile) else ".iso")


def _wide(text):
    return 'L"' + text + '"'


def _narrow(text):
    if not text.isascii():
        raise ValueError(f"{PROFILE}: {text!r} must be ASCII here")
    return '"' + text + '"'


def _float(n):
    return f"{float(n)!r}f"


def _argb(value):
    return "0x" + (value[1:] if len(value) == 9 else "ff" + value[1:]).upper() + "u"


def _w(text):
    """A wide C++ string literal; a line break stays one."""
    return 'L"' + text.replace("\\", "\\\\").replace('"', '\\"').replace("\n", "\\n") + '"'


def texts(profile):
    """The launcher's page texts for the game: the console's, as the profile changes them, with the system named."""
    out = dict(console(profile)["texts"])
    out.update(profile.get("texts", {}))
    return {key: value.replace("{system}", profile["system"]) for key, value in out.items()}


def disc_words(profile):
    return DISC_WORDS[tuple(profile["disc_formats"])]


ITEM_STRUCT = ["// A shape of the Home picture or the emblem (release/game.json art.picture, art.emblem.items). kind: 0 a gradient",
               "// (v: its box, the box it fills, its angle; colors from and to), 1 dots (v: x from, below, step, y from, below,",
               "// step, size), 2 a line (v: x1, y1, x2, y2, width), 3 a polygon (points), 4 an ellipse (v: its box), 5 a glow",
               "// (v: its ellipse; colors centre and edge), 6 an arc (v: box, start, sweep, width), 7 the emblem (v: x, y, size,",
               "// angle), 8 a clip to v's box until the 9 that closes it.",
               "struct Item { int kind; unsigned color, color2; float v[9]; int count; const float (*points)[2]; };"]


def _items_code(items, name, argb):
    """The C++ of a list of shapes, flat: a clip's shapes follow it, then the item that ends it."""
    lines, rows = [], []

    def walk(list_):
        for item in list_:
            kind = item["kind"]
            number = ITEMS[kind][2]
            v, color, color2, count, points = [], item.get("color", item.get("from", item.get("center", "#00000000"))), \
                item.get("to", item.get("edge", "#00000000")), 0, "nullptr"
            if kind == "gradient":
                v = item["box"] + item.get("fill", item["box"]) + [item["angle"]]
            elif kind == "dots":
                v = item["x"] + item["y"] + [item["size"]]
            elif kind == "line":
                v = item["points"][0] + item["points"][1] + [item["width"]]
            elif kind == "polygon":
                points = f"{name}_points_{len(lines)}"
                count = len(item["points"])
                lines.append(f"inline constexpr float {points}[][2] = {{" +
                             ", ".join("{" + _float(x) + ", " + _float(y) + "}" for x, y in item["points"]) + "};")
            elif kind in ("ellipse", "glow", "clip"):
                v = list(item["box"])
            elif kind == "arc":
                v = item["box"] + [item["start"], item["sweep"], item["width"]]
            elif kind == "emblem":
                v = list(item["at"])
            rows.append(f"    Item{{{number}, {argb(color)}, {argb(color2)}, {{{', '.join(_float(x) for x in v)}}}, {count}, {points}}},")
            if kind == "clip":
                walk(item["items"])
                rows.append("    Item{9, 0u, 0u, {}, 0, nullptr},")

    walk(items)
    return lines + [f"inline constexpr std::array<Item, {len(rows)}> {name}{{{{", *rows, "}};"]


def header(profile=None):
    """game.h: the profile as the C++ launcher reads it."""
    p = profile or game()
    picture, art = p["picture"], p["art"]
    lines = ["// Written by the packager from release/game.json (recomp_profile.header): change the profile, not this file.",
             "#pragma once", "#include <array>", "#include \"LauncherView.h\"", ""]
    for key in text_keys(p):
        lines.append(f"#define GAME_{key.upper()} {_narrow(p[key])}")
        lines.append(f"#define GAME_{key.upper()}_W {_wide(p[key])}")
    # (WinSparkle's dialogs read "&" in a name as a keyboard-shortcut mark and drop it)
    lines.append(f"#define GAME_UPDATER_NAME_W {_wide(p['app'].replace(' & ', ' and ').replace('&', ' and '))}")
    words = disc_words(p)
    patterns = words["patterns"]
    lines += [
        f"#define GAME_SYSTEM_UPPER_W {_wide(p['system'].upper())}",
        f"#define GAME_KICKER_W {_wide(art['title'][0])}",
        f"#define GAME_NAME_W {_wide(art['title'][1])}",
        f"#define GAME_NAME2_W {_wide(art['title'][2] if len(art['title']) > 2 else '')}  // with RECOMP inline: the title's second line",
        f"#define GAME_DISPLAY_HINT_W {_wide(p['display_hint'])}",
        f"#define GAME_PICTURE_HINT_W {_wide(p.get('picture_hint', ''))}  // (empty: the console's picture note instead)",
        f"#define GAME_BUILD_TIME_W {_wide(p['build_time'])}",
        f"#define GAME_SETUP_SPACE_W {_wide(p.get('setup_space', 'about 2 GB beyond the disc image'))}",
        "// The disc images setup reads (disc_formats): the button, the Home line, the file chooser's types and the guide.",
        f"#define GAME_CHOOSE_W {_wide(words['choose'])}",
        f"#define GAME_DISC_KIND_W {_wide(words['kind'])}",
        "#define GAME_DISC_PATTERN_W L\" (" + ", ".join("*." + x for x in patterns) + ")\\0" + ";".join("*." + x for x in patterns) + "\\0\"",
        f"#define GAME_DISC_CHOICE_W {_wide(words['choice'])}",
        f"#define GAME_DISC_OPEN_W {_wide(words['open'])}",
        "// The pages' texts (consoles/<console>.json texts, as the profile changes them).",
        *[f"#define GAME_TEXT_{key.upper()}_W {_w(value)}" for key, value in texts(p).items()],
        "",
        "namespace game {",
        f"inline constexpr int picture_lines = {picture['lines']};",
        f"inline constexpr bool ultrawide = {'true' if picture['ultrawide'] else 'false'};",
        f"inline constexpr bool recomp_small = {'true' if art['recomp'] == 'small' else 'false'};  // RECOMP under the title in the kicker's type",
        f"inline constexpr bool recomp_inline = {'true' if art['recomp'] == 'inline' else 'false'};  // RECOMP after the title's second line",
        "",
        "// A setting of the game's own, kept in keys.ini as \"name = on\" or \"name = off\".",
        "struct Option {",
        "    const char* key;         // the name as keys.ini lines are matched: letters and digits only",
        "    const char* name;        // the name as the launcher writes it",
        "    const wchar_t* flag;     // the Play option (--name=on|off)",
        "    const wchar_t* label;",
        "    launcher_view::Page page;",
        "    int standard;            // 1 on, 0 off",
        "    const wchar_t* labels[2];",
        "    int values[2];           // the choices in the order the list shows them",
        "};",
    ]
    rows = []
    for o in p["options"]:
        rows.append("    Option{" + ", ".join([
            _narrow(o["name"].replace("_", "")), _narrow(o["name"]), _wide(option_flag(o)), _wide(o["label"]),
            "launcher_view::Page::" + o["page"], "1" if o["default"] == "on" else "0",
            "{" + ", ".join(_wide(label) for _, label in o["choices"]) + "}",
            "{" + ", ".join("1" if value == "on" else "0" for value, _ in o["choices"]) + "}"]) + "},")
    lines.append(f"inline constexpr std::array<Option, {len(rows)}> options{{{{")
    lines += rows
    lines += ["}};", "", "namespace theme {"]
    colors = art["colors"]
    for key in OPAQUE:
        r, g, b = rgb(colors[key])
        lines.append(f"inline constexpr COLORREF {key} = RGB({r}, {g}, {b});")
    for key in TRANSLUCENT:
        lines.append(f"inline constexpr unsigned {key} = {_argb(colors[key])};  // ARGB")
    lines += ["}  // namespace theme", "", *ITEM_STRUCT,
              "// The emblem drawn on Home, around (0, 0): its shapes (items), or its faces, then the lines over them.",
              *_items_code(art["emblem"].get("items", []), "emblem_items", _argb),
              "// Home's picture in full (empty: the console's, with the hero's emblems and backdrop below).",
              *_items_code(art.get("picture", []), "picture_items", _argb),
              "struct Shape { unsigned color; int count; float points[8][2]; };",
              "struct Stroke { unsigned color; float width; float points[2][2]; };"]
    origin = art["emblem"].get("origin", [0, 0])
    lines.append(f"inline constexpr float emblem_origin[2] = {{{_float(origin[0])}, {_float(origin[1])}}};")
    shapes = art["emblem"].get("shapes", [])
    lines.append(f"inline constexpr std::array<Shape, {len(shapes)}> emblem_shapes{{{{")
    for s in shapes:
        points = ", ".join("{" + _float(x) + ", " + _float(y) + "}" for x, y in s["points"])
        lines.append(f"    Shape{{{_argb(s['color'])}, {len(s['points'])}, {{{points}}}}},")
    lines.append("}};")
    strokes = art["emblem"].get("lines", [])
    lines.append(f"inline constexpr std::array<Stroke, {len(strokes)}> emblem_lines{{{{")
    for s in strokes:
        points = ", ".join("{" + _float(x) + ", " + _float(y) + "}" for x, y in s["points"])
        lines.append(f"    Stroke{{{_argb(s['color'])}, {_float(s['width'])}, {{{points}}}}},")
    lines.append("}};")
    hero = art.get("hero", {"angle": 0, "emblems": [], "backdrop": []})
    lines += ["", "// Home's picture: the gradient's angle, the emblems placed on it (x, y, size, angle) and shapes behind its grid.",
              f"inline constexpr float hero_angle = {_float(hero['angle'])};",
              "struct Placement { float x, y, size, angle; };",
              f"inline constexpr std::array<Placement, {len(hero['emblems'])}> hero_emblems{{{{"]
    for x, y, size, angle in hero["emblems"]:
        lines.append(f"    Placement{{{_float(x)}, {_float(y)}, {_float(size)}, {_float(angle)}}},")
    lines += ["}};", "struct Backdrop { unsigned color; int count; float points[32][2]; };",
              f"inline constexpr std::array<Backdrop, {len(hero['backdrop'])}> hero_backdrop{{{{"]
    for s in hero["backdrop"]:
        points = ", ".join("{" + _float(x) + ", " + _float(y) + "}" for x, y in s["points"])
        lines.append(f"    Backdrop{{{_argb(s['color'])}, {len(s['points'])}, {{{points}}}}},")
    lines += ["}};", "}  // namespace game", ""]
    return "\n".join(lines).encode("utf-8")


def linux_header(profile=None):
    """game_linux.h: what the Linux launcher draws and says, from the profile, with nothing of Windows in it (texts in
    UTF-8, every colour as ARGB). game.h stays the Windows launcher's."""
    p = profile or game()
    art = p["art"]
    # the quick menu's settings after "resolution,"
    menu = ["frame rate", "picture look", "widescreen"] + [o["menu"] for o in p["options"] if "menu" in o] + ["keys"]
    aspects = "4:3|16:9|ultrawide" if p["picture"]["ultrawide"] else "4:3|16:9"
    lines = ["// Written by the packager from release/game.json (recomp_profile.linux_header): change the profile, not this file.",
             "#pragma once", "#include <array>", ""]
    for key in text_keys(p):
        lines.append(f"#define GAME_{key.upper()} {_c(p[key])}")
    lines += ["", "namespace game::art {",
              f"inline constexpr const char* kicker = {_c(art['title'][0])};",
              f"inline constexpr const char* name = {_c(art['title'][1])};",
              f"inline constexpr const char* name2 = {_c(art['title'][2] if len(art['title']) > 2 else '')};",
              f"inline constexpr bool recomp_small = {'true' if art['recomp'] == 'small' else 'false'};",
              f"inline constexpr bool recomp_inline = {'true' if art['recomp'] == 'inline' else 'false'};",
              f"inline constexpr const char* system_upper = {_c(p['system'].upper())};",
              f"inline constexpr const char* display_hint = {_c(p['display_hint'])};",
              f"inline constexpr const char* picture_hint = {_c(p.get('picture_hint', ''))};",
              f"inline constexpr const char* build_time = {_c(p['build_time'])};",
              f"inline constexpr const char* setup_space = {_c(p.get('setup_space', 'about 2 GB beyond the disc image'))};",
              f"inline constexpr bool cue = {'true' if cue(p) else 'false'};",
              f"inline constexpr const char* choose = {_c(disc_words(p)['choose'])};",
              f"inline constexpr const char* disc_kind = {_c(disc_words(p)['kind'])};",
              f"inline constexpr const char* disc_patterns = {_c(';'.join(disc_words(p)['patterns']))};",
              f"inline constexpr const char* disc_choice = {_c(disc_words(p)['choice'])};",
              *[f"inline constexpr const char* text_{key} = {_c(value)};" for key, value in texts(p).items()],
              f"inline constexpr int picture_lines = {p['picture']['lines']};",
              "// (the help's words: the disc a setup takes, an example, the aspect choices, the quick menu's settings)",
              f"inline constexpr const char* disc_arg = {_c('disc.' + '|.'.join(disc_words(p)['patterns']))};",
              f"inline constexpr const char* iso_example = {_c(iso_example(p))};",
              f"inline constexpr const char* aspects = {_c(aspects)};",
              f"inline constexpr const char* quick_menu = {_c(', '.join(menu))};",
              *[f"inline constexpr const char* usage_{key} = {_c(value.replace('{aspects}', aspects).replace('{quick_menu}', ', '.join(menu)))};"
                for key, value in console(p)["linux_usage"].items() if key != "folders"],
              "// (the folders command: a template of core/command.h)",
              f"inline constexpr const char* folders = {_c(_template_text(console(p)['linux_usage']['folders'], p, 'linux_usage'))};",
              "", "namespace theme {"]
    colors = art["colors"]
    for key in OPAQUE + TRANSLUCENT:
        lines.append(f"inline constexpr unsigned {key} = {_argb(colors[key])};")
    lines += ["}  // namespace theme", "", *ITEM_STRUCT,
              *_items_code(art["emblem"].get("items", []), "emblem_items", _argb),
              *_items_code(art.get("picture", []), "picture_items", _argb),
              "struct Shape { unsigned color; int count; float points[8][2]; };",
              "struct Stroke { unsigned color; float width; float points[2][2]; };"]
    origin = art["emblem"].get("origin", [0, 0])
    lines.append(f"inline constexpr float emblem_origin[2] = {{{_float(origin[0])}, {_float(origin[1])}}};")
    shapes = art["emblem"].get("shapes", [])
    lines.append(f"inline constexpr std::array<Shape, {len(shapes)}> emblem_shapes{{{{")
    for item in shapes:
        points = ", ".join("{" + _float(x) + ", " + _float(y) + "}" for x, y in item["points"])
        lines.append(f"    Shape{{{_argb(item['color'])}, {len(item['points'])}, {{{points}}}}},")
    lines.append("}};")
    strokes = art["emblem"].get("lines", [])
    lines.append(f"inline constexpr std::array<Stroke, {len(strokes)}> emblem_lines{{{{")
    for item in strokes:
        points = ", ".join("{" + _float(x) + ", " + _float(y) + "}" for x, y in item["points"])
        lines.append(f"    Stroke{{{_argb(item['color'])}, {_float(item['width'])}, {{{points}}}}},")
    lines.append("}};")
    hero = art.get("hero", {"angle": 0, "emblems": [], "backdrop": []})
    lines += [f"inline constexpr float hero_angle = {_float(hero['angle'])};",
              "struct Placement { float x, y, size, angle; };",
              f"inline constexpr std::array<Placement, {len(hero['emblems'])}> hero_emblems{{{{"]
    for x, y, size, angle in hero["emblems"]:
        lines.append(f"    Placement{{{_float(x)}, {_float(y)}, {_float(size)}, {_float(angle)}}},")
    lines += ["}};", "struct Backdrop { unsigned color; int count; float points[32][2]; };",
              f"inline constexpr std::array<Backdrop, {len(hero['backdrop'])}> hero_backdrop{{{{"]
    for item in hero["backdrop"]:
        points = ", ".join("{" + _float(x) + ", " + _float(y) + "}" for x, y in item["points"])
        lines.append(f"    Backdrop{{{_argb(item['color'])}, {len(item['points'])}, {{{points}}}}},")
    lines += ["}};", "}  // namespace game::art", ""]
    return "\n".join(lines).encode("utf-8")


def console(profile=None):
    """consoles/<console>.json for the profile's console."""
    p = profile or game()
    return json.loads((CONSOLES / (p.get("console", "ps2") + ".json")).read_text(encoding="utf-8"))


def _resolve(text, profile):
    """A label that names a value of the profile (@picture.sizes.2) is that value."""
    if not text.startswith("@"):
        return text
    value = profile
    for part in text[1:].split("."):
        value = value[int(part)] if isinstance(value, list) else value[part]
    return value


def settings(profile=None):
    """Every setting the launcher offers for the game: the console's, then the game's own (its options), each with its
    choices as the game has them (a choice "when" a profile value is false is left out)."""
    p = profile or game()
    c = console(p)
    out = []
    for s in c["settings"]:
        s = copy.deepcopy(s)
        s["choices"] = [dict(ch, label=_resolve(ch["label"], p)) for ch in s["choices"]
                        if "when" not in ch or _resolve("@" + ch["when"], p)]
        for ch in s["choices"]:
            ch.pop("when", None)
        out.append(s)
    own = c.get("game_settings")
    for o in p["options"]:
        page = o["page"].lower()
        slot = 1 + max([s["slot"] for s in out if s["page"] == page], default=-1)
        out.append({"name": o["name"], "label": o["label"], "page": page, "slot": slot, "store": own["store"],
                    "key": o["name"], "default": o["default"],
                    "choices": [{"label": label, "value": value, "reads": own["reads"][value]} for value, label in o["choices"]]})
    out += copy.deepcopy(p.get("settings", []))
    for s in out:
        if not any(ch["value"] == s["default"] for ch in s["choices"]):
            raise ValueError(f"setting {s['name']}: its default {s['default']!r} is not one of its choices")
    return out


def _c(text):
    """A C++ string literal of UTF-8 text, other characters as octal escapes."""
    out = []
    for byte in text.encode("utf-8"):
        ch = chr(byte)
        if ch in '"\\':
            out.append("\\" + ch)
        elif 32 <= byte < 127:
            out.append(ch)
        else:
            out.append(f"\\{byte:03o}")
    return '"' + "".join(out) + '"'


def settings_header(profile=None):
    """game_settings.h: the settings table (core/settings.h) for the game, every field given."""
    p = profile or game()
    table = settings(p)
    scale = console(p).get("scale", [1, 6])
    lines = ["// Written by the packager from release/game.json and consoles/<console>.json (recomp_profile.settings_header).",
             "#pragma once", '#include "settings.h"', "", "namespace game {",
             "// The steps an Automatic scale picks from, by the screen's height.",
             f"inline constexpr int scale_least = {scale[0]}, scale_most = {scale[1]};"]
    made = []

    def assigns(values):
        """The name of an array of core::Assign, or {} for none."""
        if not values:
            return "{}"
        made.append(values)
        name = f"assign_{len(made) - 1}"
        lines.append(f"inline constexpr core::Assign {name}[] = {{" +
                     ", ".join("{" + ", ".join(_c(x) for x in a) + "}" for a in values) + "};")
        return name

    for n, s in enumerate(table):
        rows = []
        for ch in s["choices"]:
            rows.append("    core::Choice{" + ", ".join(
                [_c(ch.get(k, "")) for k in ("label", "value", "reads", "args", "feature", "play", "literal")] +
                [assigns(ch.get("sets")), assigns(ch.get("match")), "true" if ch.get("hidden") else "false"]) + "},")
        absent = assigns(s.get("absent"))
        s["_other_sets"] = assigns((s.get("other") or {}).get("sets"))
        lines += [f"inline constexpr core::Choice choices_{n}[] = {{", *rows, "};"]
        s["_absent"] = absent
    lines.append("inline constexpr core::Setting settings[] = {")
    stores = {"keys": "Keys", "launcher": "Launcher", "file": "File"}
    for n, s in enumerate(table):
        other = s.get("other")
        other_text = ("core::Other{" + ", ".join([str(other.get("least", 0)), str(other["most"]), str(other.get("cap", 0)),
                                                str(other.get("digits", 0)), _c(other.get("suffix", "")), _c(other["label"]),
                                                str(other.get("play_most", 0)), s["_other_sets"],
                                                str(other.get("floor", 0))]) + "}"
                      if other else "core::Other{0, 0, 0, 0, \"\", \"\", 0, {}, 0}")
        automatic = {"scale": "Scale", "rate": "Rate"}.get(s.get("automatic"), "None")
        standard = [ch["value"] for ch in s["choices"]].index(s["default"])
        lines.append("    core::Setting{" + ", ".join([
            _c(s["name"]), _c(s["label"]), f"core::Page({PAGE_NUMBERS[s['page']]})", str(s["slot"]),
            f"core::Store::{stores[s['store']]}", _c(s.get("key", "")), f"choices_{n}",
            str(standard), other_text, f"core::Automatic::{automatic}", "true" if s.get("linux", True) else "false",
            "true" if s.get("play_kept", True) else "false", _c(s.get("file", "")), _c(s.get("number", "")),
            "true" if s.get("quoted") else "false", s["_absent"]]) + "},")
    lines += ["};", "}  // namespace game", ""]
    return "\n".join(lines).encode("utf-8")


# The values a command template takes when the launcher runs; every other {name} is the profile's, put in here.
RUNTIME = {"source", "root", "region", "user", "local", "tools", "installations", "input", "system32", "bash", "settings",
           "extra", "previous", "logs"}


def _template_text(text, profile, where):
    def fill(match):
        name = match[1]
        if name in RUNTIME:
            return match[0]
        if name.startswith("disc:"):
            if name[5:] not in {d["name"] for d in discs(profile)}:
                raise ValueError(f"{where}: {{{name}}} names no disc of the profile")
            return match[0]
        if name in profile and isinstance(profile[name], str):
            return profile[name]
        raise ValueError(f"{where}: {{{name}}} is neither the profile's nor one the launcher fills in")
    return re.sub(r"\{([a-z0-9_:]+)\}", fill, text)


def template(items, profile, where):
    """A template's items, flat, as core/command.h reads them, with the profile's values put in."""
    out = []
    for item in items:
        if isinstance(item, str):
            out.append(_template_text(item, profile, where))
        elif isinstance(item, dict) and set(item) <= {"if", "then", "else"} and "if" in item and "then" in item:
            flag = item["if"].lstrip("!")
            if flag.startswith("disc:") and flag[5:] not in {d["name"] for d in discs(profile)}:
                raise ValueError(f"{where}: the condition {item['if']} names no disc of the profile")
            out.append("\x01?" + item["if"])
            out += template(item["then"], profile, where)
            if "else" in item:
                out.append("\x01:")
                out += template(item["else"], profile, where)
            out.append("\x01.")
        else:
            raise ValueError(f"{where}: an item is text or {{\"if\", \"then\", \"else\"}}")
    return out


def _array(kind, name, values):
    """A list that may be empty, as a std::array."""
    return f"inline constexpr std::array<{kind}, {len(values)}> {name}{{{{" + ", ".join(values) + "}};"


def commands_header(profile=None):
    """game_commands.h: the console's command templates, environment and ready rule, for the game."""
    p = profile or game()
    c = console(p)
    lines = ["// Written by the packager from consoles/<console>.json (recomp_profile.commands_header).",
             "#pragma once", "#include <array>", "#include <string_view>", "", "namespace game::commands {",
             "struct Variable { std::string_view name, value, flag; bool file, keep; };",
             "struct Disc { std::string_view name, label, products; int number; bool required; };  // products: '|' between"]

    def items(name, values):
        lines.append(f"inline constexpr std::string_view {name}[] = {{" + ", ".join(_c(v) for v in values) + "};")

    for system in ("windows", "linux"):
        for key in ("setup", "play", "verify"):
            items(f"{key}_{system}", template(c[key][system], p, f"{key}.{system}"))
        variables = [v for v in c["environment"] if v.get("os", system) == system]
        lines.append(f"inline constexpr Variable environment_{system}[] = {{")
        for v in variables:
            lines.append("    Variable{" + ", ".join([_c(_template_text(v["name"], p, "environment")),
                                                    _c(_template_text(v["value"], p, "environment")), _c(v.get("if", "")),
                                                    "true" if v.get("file") else "false", "true" if v.get("keep") else "false"]) + "},")
        lines.append("};")
        items(f"ready_files_{system}", [_template_text(f, p, "ready") for f in c["ready"][system]])
        lines.append(_array("Variable", f"verify_environment_{system}", [
            "Variable{" + ", ".join([_c(_template_text(v["name"], p, "verify.environment")),
                                     _c(_template_text(v["value"], p, "verify.environment")), _c(""), "false", "false"]) + "}"
            for v in c["verify"].get("environment", [])]))
    lines.append("inline constexpr Disc discs[] = {")
    for d in discs(p):
        lines.append("    Disc{" + ", ".join([_c(d["name"]), _c(d["label"]), _c("|".join(d["products"])), str(d["number"]),
                                             "true" if d["required"] else "false"]) + "},")
    lines.append("};")
    lines += [f"inline constexpr std::string_view play_folder = {_c(_template_text(c['play']['folder'], p, 'play.folder'))};",
              f"inline constexpr std::string_view verify_folder = {_c(_template_text(c['verify']['folder'], p, 'verify.folder'))};",
              f"inline constexpr std::string_view region = {_c(_template_text(c['region'], p, 'region'))};",
              f"inline constexpr std::string_view ready_line = {_c(_template_text(c['ready']['line'], p, 'ready'))};",
              f"inline constexpr bool ready_prefix = {'true' if c['ready']['prefix'] else 'false'};",
              "// The game's keys: the file Edit keys opens, made from the launcher's copy when there is none.",
              f"inline constexpr std::string_view keys_file = {_c(_template_text(c['keys_file'], p, 'keys_file'))};",
              f"inline constexpr std::string_view keys_template = {_c(c['keys_template'])};",
              "// The player's files below {user}, which an earlier layout's are moved by; the folders the game expects there,",
              "// and folders an earlier release named otherwise (from, to).",
              "inline constexpr std::string_view player_files[] = {" + ", ".join(_c(n) for n in c["player_files"]) + "};",
              "inline constexpr std::string_view folders_made[] = {" + ", ".join(_c(n) for n in c["folders_made"]) + "};",
              "struct Renamed { std::string_view from, to; };",
              _array("Renamed", "renamed", ["Renamed{" + _c(a) + ", " + _c(b) + "}" for a, b in c["renamed"]]),
              "// The game's own settings files (Store::File): their name, where they are, and the text a missing one starts",
              "// from; one that is made is written as soon as the game is built (create), the others at their first change.",
              "struct File { std::string_view name, path, text; bool create; };",
              _array("File", "files", ["File{" + ", ".join([_c(f["name"]), _c(_template_text(f["path"], p, "files")),
                                                             _c(f["text"]), "true" if f["create"] else "false"]) + "}"
                                       for f in c["files"]]),
              f"inline constexpr bool settings_in_build = {'true' if c['settings_in_build'] else 'false'};"
              "  // the settings wait for the build",
              f"inline constexpr bool window_by_mode = {'true' if c['play_window'] == 'mode' else 'false'};"
              "  // RecompLauncher's mode decides the window (else Big Picture only makes it fullscreen)",
              f"inline constexpr std::string_view kept_disc = {_c(_template_text(c['kept_disc'], p, 'kept_disc'))};",
              f"inline constexpr bool build_opens_game_folder = {'true' if c['build_action'] == 'game_folder' else 'false'};"
              "  // the Build page's second button: the game's folder, or Rebuild game",
              f"inline constexpr std::string_view saves_folder = {_c(c['saves_folder'])};  // Open saves folder: below {{user}}",
              f"inline constexpr std::string_view legacy_linux_tools = {_c(c['legacy_linux_tools'])};",
              "// The test run: a folder it may write in (removed after), what its log must show, and what is said.",
              f"inline constexpr std::string_view verify_scratch = {_c(_template_text(c['verify'].get('scratch', ''), p, 'verify'))};",
              _array("std::string_view", "verify_expect", [_c(e) for e in c["verify"].get("expect", [])]),
              f"inline constexpr bool verify_exit_ignored = {'false' if c['verify']['exit_checked'] else 'true'};"
              "  // (the log alone decides)",
              f"inline constexpr bool verify_windows_exit_only = {'true' if c['verify']['windows_exit_only'] else 'false'};"
              "  // (on Windows the game's exit alone decides, and nothing is printed)",
              f"inline constexpr std::string_view verify_passed = {_c(c['verify']['passed'])};",
              f"inline constexpr std::string_view verify_failed = {_c(c['verify']['failed'])};",
              "}  // namespace game::commands", ""]
    return "\n".join(lines).encode("utf-8")


def maintainer_folder(profile=None):
    """The folder name under ~/.config and ~/.cache where a maintainer keeps the update key and the packaging tools: the
    profile's maintainer_folder, else its id."""
    p = profile or game()
    return p.get("maintainer_folder", p["id"])
