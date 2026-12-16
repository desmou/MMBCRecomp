#!/usr/bin/env python3
"""The Linux launcher's settings: RecompLauncher's play options (recomplauncher.json), written to the game's own files.

The same as the Windows launcher (release/LauncherWin.cpp: Toml, parse_settings, save_settings, managed_play): [video] in
settings.toml (the runtime's player settings, over game.toml's defaults) and the title's mods in mods/state.toml, edited a
key at a time so every other line, comments included, stays as it is. The Linux archive carries this file as
Source/game_settings.py; it runs with the system's Python 3 or the build tools' own.

    game_settings.py play --game <game folder> --keys-default <keybinds.ini> [--scale N] [option ...]
        Starts settings.toml (internal resolution N, the screen's) and keybinds.ini when the game has none yet, then
        applies the options. --fullscreen and --windowed, and RecompLauncher's Big Picture mode, change the window mode for
        this run only: then it prints "restore <old> <new>", which the launcher passes to restore when the game has
        ended. An unknown option ends it with exit code 2.
    game_settings.py restore --game <game folder> <old> <new>
        Puts the window mode back to <old>, unless the game's own menu changed it from <new> meanwhile.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import sys

WIDESCREEN_MOD = "sles-00766.enhancement.widescreen"
FRAME_RATE_MOD = "sles-00766.enhancement.high-frame-rate"
LOADING_MOD = "sles-00766.enhancement.loading"
RUMBLE_MOD = "sles-00766.enhancement.rumble"

RENDERER_WORDS = ("software", "opengl", "vulkan")
SYNC_WORDS = ("immediate", "on", "adaptive", "vrr")
FILTER_WORDS = ("nearest", "bilinear", "stable", "xbr")
SCREEN_WORDS = ("raw", "crt", "composite", "trinitron")
SHAKE_WORDS = ("", "low", "medium", "high")
RATES = (120, 144, 165, 180, 240, 360)


class Toml:
    """A TOML file as the runtime writes it, edited a line at a time."""

    def __init__(self, text: str):
        self.rows = [row[:-1] if row.endswith("\r") else row for row in text.split("\n")]
        if self.rows and self.rows[-1] == "":
            self.rows.pop()

    def text(self) -> str:
        return "".join(row + "\n" for row in self.rows)

    @staticmethod
    def header(row: str) -> str:
        t = row.strip()
        if len(t) < 3 or t[0] != "[":
            return ""
        close = t.rfind("]")
        if close < 0:
            return ""
        return "".join(c for c in t[:close + 1] if not c.isspace())

    @staticmethod
    def key(row: str) -> str:
        t = row.strip()
        if not t or t[0] in "#[" or "=" not in t:
            return ""
        k = t[:t.find("=")].strip()
        if len(k) >= 2 and k[0] == '"' and k[-1] == '"':
            k = k[1:-1]
        return k

    @staticmethod
    def value(row: str) -> str:
        t = row.strip()
        v = t[t.find("=") + 1:].strip()
        if v.startswith('"'):
            end = v.find('"', 1)
            return v[1:end] if end >= 0 else v[1:]
        if "#" in v:
            v = v[:v.find("#")].strip()
        return v

    def get(self, table: str, name: str) -> str:
        current, found = "", ""
        want = f"[{table}]" if table else ""
        for row in self.rows:
            h = self.header(row)
            if h:
                current = h
                continue
            if current == want and self.key(row) == name:
                found = self.value(row)
        return found

    def set(self, table: str, name: str, literal: str) -> None:
        want = f"[{table}]"
        found = last = head = -1
        current = ""
        for i, row in enumerate(self.rows):
            h = self.header(row)
            if h:
                current = h
                if h == want:
                    head = i
                continue
            if current != want:
                continue
            if self.key(row):
                last = i
            if self.key(row) == name:
                found = i
        line = f"{name} = {literal}"
        if found >= 0:
            self.rows[found] = line
        elif head >= 0:
            self.rows.insert((last if last >= 0 else head) + 1, line)
        else:
            if self.rows and self.rows[-1].strip():
                self.rows.append("")
            self.rows += [want, line]

    def feature(self, package: str, ident: str) -> tuple[int, int, int]:
        """A [[feature]] block: its header line, the end of its own keys and its end; (-1, -1, -1) when absent."""
        for i, row in enumerate(self.rows):
            if self.header(row) != "[[feature]]":
                continue
            keys, end = -1, len(self.rows)
            package_id = feature_id = ""
            for j in range(i + 1, len(self.rows)):
                h = self.header(self.rows[j])
                if h and h not in ("[feature.values]", "[feature.resources]"):
                    end = j
                    break
                if h and keys < 0:
                    keys = j
                if keys < 0 and self.key(self.rows[j]) == "package_id":
                    package_id = self.value(self.rows[j])
                if keys < 0 and self.key(self.rows[j]) == "id":
                    feature_id = self.value(self.rows[j])
            if keys < 0:
                keys = end
            if package_id == package and feature_id == ident:
                return i, keys, end
        return -1, -1, -1

    def enabled(self, package: str, ident: str, fallback: bool) -> bool:
        begin, keys, _ = self.feature(package, ident)
        for j in range(begin + 1, keys) if begin >= 0 else ():
            if self.key(self.rows[j]) == "enabled":
                return self.value(self.rows[j]) == "true"
        return fallback

    def option(self, package: str, ident: str, name: str, fallback: str) -> str:
        begin, keys, end = self.feature(package, ident)
        values = False
        for j in range(keys, end) if begin >= 0 else ():
            h = self.header(self.rows[j])
            if h:
                values = h == "[feature.values]"
                continue
            if values and self.key(self.rows[j]) == name:
                return self.value(self.rows[j])
        return fallback

    def set_feature(self, package: str, ident: str, on: bool, name: str = "", option_value: str = "") -> None:
        enabled_line = "enabled = " + ("true" if on else "false")
        option_line = f'{name} = "{option_value}"'
        begin, keys, end = self.feature(package, ident)
        if begin < 0:
            if self.rows and self.rows[-1].strip():
                self.rows.append("")
            self.rows += ["[[feature]]", f'package_id = "{package}"', f'id = "{ident}"', enabled_line]
            if name:
                self.rows += ["[feature.values]", option_line]
            return
        if name:
            values = found = last = -1
            inside = False
            for j in range(keys, end):
                h = self.header(self.rows[j])
                if h:
                    inside = h == "[feature.values]"
                    if inside:
                        values = j
                    continue
                if inside and self.key(self.rows[j]):
                    last = j
                if inside and self.key(self.rows[j]) == name:
                    found = j
            if found >= 0:
                self.rows[found] = option_line
            elif values >= 0:
                self.rows.insert((last if last >= 0 else values) + 1, option_line)
            else:
                self.rows[keys:keys] = ["[feature.values]", option_line]
        begin, keys, end = self.feature(package, ident)
        for j in range(begin + 1, keys):
            if self.key(self.rows[j]) == "enabled":
                self.rows[j] = enabled_line
                return
        self.rows.insert(keys, enabled_line)


FIELDS = ("window", "renderer", "scale", "fps", "wide", "sync", "pgxp", "filter", "screen", "lines", "smooth", "loads",
          "shake")


def parse_settings(s: Toml, m: Toml) -> dict[str, int]:
    r = dict(window=0, renderer=1, scale=4, fps=0, wide=0, sync=1, pgxp=2, filter=0, screen=0, lines=0, smooth=0,
             loads=1, shake=2)
    video = lambda name: s.get("video", name)  # noqa: E731
    v = video("fullscreen")
    if v in ("1", "true"):
        r["window"] = 1
    elif v == "2":
        r["window"] = 2
    for i, word in enumerate(RENDERER_WORDS):
        if video("renderer") == word:
            r["renderer"] = i
    ir = video("internal_resolution")
    if ir == "display":
        r["scale"] = 0
    elif len(ir) >= 2 and ir.endswith("x") and ir[:-1].isdigit() and 1 <= int(ir[:-1]) <= 32:
        r["scale"] = int(ir[:-1])
    sync = video("vsync")
    for i, word in enumerate(SYNC_WORDS):
        if sync == word:
            r["sync"] = i
    if sync == "off":
        r["sync"] = 0
    if sync == "vsync":
        r["sync"] = 1
    # game.toml turns both PGXP corrections on.
    geometry, perspective = video("geometry_correction") != "false", video("perspective_texturing") != "false"
    r["pgxp"] = (0 if not geometry else 1 if not perspective
                 else 3 if video("pgxp_cpu_mode") == "true" and video("pgxp_culling") == "true" else 2)
    for i, word in enumerate(FILTER_WORDS):
        if video("texture_filtering") == word:
            r["filter"] = i
    for i, word in enumerate(SCREEN_WORDS):
        if video("crt_filter") == word:
            r["screen"] = i
    r["lines"] = int(video("scanlines") == "true")
    r["smooth"] = int(video("antialiasing") == "true")
    if m.enabled(FRAME_RATE_MOD, "high-frame-rate", False):
        rate = m.option(FRAME_RATE_MOD, "high-frame-rate", "frame-rate", "display")
        r["fps"] = -1 if rate == "display" else max(1, int(rate) if rate.isdigit() else 0)
    r["wide"] = int(m.enabled(WIDESCREEN_MOD, "widescreen", False))
    r["loads"] = int(m.enabled(LOADING_MOD, "loading", True))
    r["shake"] = 0
    if m.enabled(RUMBLE_MOD, "rumble", True):
        strength = m.option(RUMBLE_MOD, "rumble", "strength", "medium")
        r["shake"] = 2
        for i in range(1, 4):
            if strength == SHAKE_WORDS[i]:
                r["shake"] = i
    return r


class Game:
    def __init__(self, folder: Path):
        self.folder = folder
        self.settings_file = folder / "settings.toml"
        self.state_file = folder / "mods" / "state.toml"
        self.keys_file = folder / "keybinds.ini"

    @staticmethod
    def read(path: Path) -> str:
        try:
            return path.read_text(encoding="utf-8")
        except FileNotFoundError:
            return ""

    @staticmethod
    def write(path: Path, text: str) -> None:
        path.parent.mkdir(parents=True, exist_ok=True)
        temp = path.with_name(path.name + ".tmp")
        temp.write_text(text, encoding="utf-8", newline="\n")
        os.replace(temp, path)

    def settings_text(self, scale: int = 4) -> str:
        """settings.toml, started in the runtime's format with the resolution for this screen when there is none."""
        text = self.read(self.settings_file)
        if text:
            return text
        text = ("# psxrecomp user settings - written by the launcher. Safe to hand-edit.\n"
                "# Overrides the bundled game.toml; the command line overrides this file.\n"
                f'settings_format = 2\n\n[video]\ninternal_resolution = "{scale}x"\n')
        self.write(self.settings_file, text)
        return text

    def state_text(self) -> str:
        return self.read(self.state_file) or "format_version = 2\n"

    def current(self) -> dict[str, int]:
        return parse_settings(Toml(self.settings_text()), Toml(self.state_text()))

    def save(self, now: dict[str, int]) -> None:
        s, m = Toml(self.settings_text()), Toml(self.state_text())
        was = parse_settings(s, m)
        if now == was:
            return
        quoted = lambda v: f'"{v}"'  # noqa: E731
        flag = lambda on: "true" if on else "false"  # noqa: E731
        if now["window"] != was["window"]:
            s.set("video", "fullscreen", str(now["window"]))
        if now["renderer"] != was["renderer"]:
            s.set("video", "renderer", quoted(RENDERER_WORDS[now["renderer"]]))
        if now["scale"] != was["scale"]:
            s.set("video", "internal_resolution", quoted(f"{now['scale']}x" if now["scale"] else "display"))
        if now["sync"] != was["sync"]:
            s.set("video", "vsync", quoted(SYNC_WORDS[now["sync"]]))
        if now["pgxp"] != was["pgxp"]:
            s.set("video", "geometry_correction", flag(now["pgxp"] > 0))
            s.set("video", "perspective_texturing", flag(now["pgxp"] > 1))
            s.set("video", "pgxp_cpu_mode", flag(now["pgxp"] > 2))
            s.set("video", "pgxp_culling", flag(now["pgxp"] > 2))
        if now["filter"] != was["filter"]:
            s.set("video", "texture_filtering", quoted(FILTER_WORDS[now["filter"]]))
        if now["screen"] != was["screen"]:
            s.set("video", "crt_filter", quoted(SCREEN_WORDS[now["screen"]]))
        if now["lines"] != was["lines"]:
            s.set("video", "scanlines", flag(now["lines"]))
        if now["smooth"] != was["smooth"]:
            s.set("video", "antialiasing", flag(now["smooth"]))
        if now["fps"] != was["fps"]:
            if now["fps"]:
                m.set_feature(FRAME_RATE_MOD, "high-frame-rate", True, "frame-rate",
                              "display" if now["fps"] < 0 else str(now["fps"]))
            else:
                m.set_feature(FRAME_RATE_MOD, "high-frame-rate", False)
            # The in-between images are shown by the render and present threads (docs/ENHANCEMENTS.md).
            s.set("video", "render_thread", flag(now["fps"] != 0))
            s.set("video", "present_thread", flag(now["fps"] != 0))
        if now["wide"] != was["wide"]:
            m.set_feature(WIDESCREEN_MOD, "widescreen", bool(now["wide"]))
        if now["loads"] != was["loads"]:
            m.set_feature(LOADING_MOD, "loading", bool(now["loads"]))
        if now["shake"] != was["shake"]:
            if now["shake"]:
                m.set_feature(RUMBLE_MOD, "rumble", True, "strength", SHAKE_WORDS[now["shake"]])
            else:
                m.set_feature(RUMBLE_MOD, "rumble", False)
        if s.text() != self.read(self.settings_file):
            self.write(self.settings_file, s.text())
        if m.text() != self.read(self.state_file):
            self.write(self.state_file, m.text())


def apply_options(settings: dict[str, int], args: list[str]) -> int:
    """Applies RecompLauncher's play options to `settings`; returns the window mode for this run (-1: as it is)."""
    window = 1 if os.environ.get("RECOMPLAUNCHER_MODE") == "bigpicture" else -1
    words = {"--renderer=": ("renderer", RENDERER_WORDS), "--vsync=": ("sync", ("off", "on", "adaptive", "vrr")),
             "--pgxp=": ("pgxp", ("off", "geometry", "on", "full")), "--textures=": ("filter", FILTER_WORDS),
             "--screen=": ("screen", SCREEN_WORDS), "--scanlines=": ("lines", ("off", "on")),
             "--smooth=": ("smooth", ("off", "on")), "--shorter-loads=": ("loads", ("off", "on")),
             "--rumble=": ("shake", ("off", "low", "medium", "high"))}
    i = 0
    while i < len(args):
        arg, known = args[i], False
        if arg in ("--fullscreen", "--windowed"):
            window, known = int(arg == "--fullscreen"), True
        elif arg == "--renderer" and i + 1 < len(args):
            # RecompLauncher profiles of release 0.1.0 passed the renderer as two words.
            arg = "--renderer=" + args[i + 1]
            i += 1
        if arg.startswith("--resolution="):
            v = arg[13:]
            if v == "display":
                settings["scale"], known = 0, True
            elif v.isdigit() and 1 <= int(v) <= 12 and v == str(int(v)):
                settings["scale"], known = int(v), True
        elif arg.startswith("--fps="):
            v = arg[6:]
            if v == "off":
                settings["fps"], known = 0, True
            elif v == "display":
                settings["fps"], known = -1, True
            elif v in {str(r) for r in RATES}:
                settings["fps"], known = int(v), True
        elif arg in ("--aspect=4:3", "--aspect=16:9"):
            settings["wide"], known = int(arg == "--aspect=16:9"), True
        elif not known:
            for prefix, (field, choices) in words.items():
                if arg.startswith(prefix) and arg[len(prefix):] in choices:
                    settings[field], known = choices.index(arg[len(prefix):]), True
                    break
        if not known:
            raise SystemExit(f"Unsupported play option {args[i]}. Review the launch options (recomplauncher.json lists them).")
        i += 1
    return window


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    play = sub.add_parser("play")
    play.add_argument("--game", type=Path, required=True)
    play.add_argument("--keys-default", type=Path, required=True)
    play.add_argument("--scale", type=int, default=4)
    restore = sub.add_parser("restore")
    restore.add_argument("--game", type=Path, required=True)
    restore.add_argument("old", type=int)
    restore.add_argument("new", type=int)
    args, rest = parser.parse_known_args()
    game = Game(args.game)
    if args.command == "restore":
        if rest:
            parser.error(f"unrecognized arguments: {' '.join(rest)}")
        after = game.current()
        if after["window"] == args.new:
            after["window"] = args.old
            game.save(after)
        return 0
    game.settings_text(min(9, max(2, args.scale)))
    # The game writes its default keybinds.ini only when it first starts, so the launcher starts the file from the same
    # text (release/keybinds.ini, the runtime's own defaults).
    if not game.keys_file.is_file():
        game.write(game.keys_file, args.keys_default.read_text(encoding="utf-8"))
    was = game.current()
    settings = dict(was)
    try:
        window = apply_options(settings, rest)
    except SystemExit as exc:
        print(exc, file=sys.stderr)
        return 2
    if window >= 0 and settings["window"] != window and not (window == 1 and settings["window"] == 2):
        print(f"restore {settings['window']} {window}")
        settings["window"] = window
    if settings != was:
        game.save(settings)
    return 0


if __name__ == "__main__":
    sys.exit(main())
