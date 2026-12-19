"""The Linux launcher (linux/), built for a made-up game and run: its commands for a terminal and for RecompLauncher, where
it keeps what (installed for the user, Portable, RecompLauncher's folder), the files of earlier launchers it moves, the
setup worker and the game it starts (stand-ins that record how they were started), and its pages drawn without a window.

Building it needs a clang++ that targets Linux, with lld: RECOMP_LAUNCHER_LINUX_CXX, or the plain clang++ beside
RECOMP_LAUNCHER_CXX (LLVM-MinGW's), or on Linux the Linux pack's own; and RECOMP_LAUNCHER_LINUX_TOOLS, the folder holding
the pinned Linux build-tool pack, Dear ImGui and Inter (the packager's tool cache: what is missing there is downloaded).
Running it needs Linux, or RECOMP_LAUNCHER_WSL on Windows. Without these the tests are skipped.
"""
import json
import os
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tests"))

import recomp_profile  # noqa: E402
import test_profile  # noqa: E402

TOOLS = os.environ.get("RECOMP_LAUNCHER_LINUX_TOOLS")
WSL = os.environ.get("RECOMP_LAUNCHER_WSL") if os.name == "nt" else None
RUNS = os.name != "nt" or bool(WSL)
RUNTIME_ID = "0123456789abcdef"

# The setup worker's stand-in: it records how it was started and makes a build the launcher takes as ready, whose game
# is a stand-in too. A disc image that reads "wrong" is refused as the real worker refuses one.
WORKER = r"""#!/usr/bin/env bash
set -e
{ printf 'worker %s\n' "$*"; printf 'cwd %s\ntools %s\npid %s\n' "$PWD" "${EXQ_TOOL_CACHE:-}" "$$"; } >> "$EXQ_TEST_RECORD"
root= image= reuse=
while [ $# -gt 0 ]; do
  case "$1" in
    --build-root) root="$2"; shift ;;
    --image) image="$2"; shift ;;
    --reuse) reuse="$2"; shift ;;
    --check-tools) echo "Every tool is there."; exit 0 ;;
  esac
  shift
done
from="${image:-$reuse/games/exq/disc.iso}"
if [ "$(cat "$from")" = wrong ]; then
  echo "wrong-input game That is not the disc."; echo "Linux setup: That is not the disc."; exit 3
fi
if [ "$(cat "$from")" = slow ]; then echo "progress 0.1 Waiting"; sleep 60; fi
echo "progress 0.5 Compiling"
region="$root/SLES-12345"
mkdir -p "$region/build/native-exq" "$region/games/exq"
[ "$from" -ef "$region/games/exq/disc.iso" ] || cp "$from" "$region/games/exq/disc.iso"
cat > "$region/build/native-exq/ps2run" << 'GAME'
#!/bin/sh
{ echo "cwd $PWD"; for a in "$@"; do echo "arg $a"; done
  env | grep -E '^(EXQ_TOOL_CACHE|PS2_WINDOW_TITLE|SDL_AUDIODRIVER)=' | sort; } > "$EXQ_TEST_RECORD.game"
echo "frame limit reached"
GAME
chmod +x "$region/build/native-exq/ps2run"
echo SLES-12345 > "$region/ready"
echo "progress 1 Ready to play"
"""
KEYS = "# keys.ini of a made-up game\n# scale = 1\n# fps = off\nwidescreen = off\ndpad_up = Up\n"


def compiler():
    given = os.environ.get("RECOMP_LAUNCHER_LINUX_CXX")
    if given:
        return Path(given)
    windows = os.environ.get("RECOMP_LAUNCHER_CXX")
    if windows:
        plain = Path(windows).with_name("clang++" + Path(windows).suffix)
        if plain.is_file():
            return plain
    return "pack" if os.name != "nt" and TOOLS else None  # (on Linux, the Linux pack's own: setUpClass unpacks it)


def to_linux(path):
    if os.name != "nt":
        return str(path)
    text = str(Path(path).resolve()).replace("\\", "/")
    return f"/mnt/{text[0].lower()}{text[2:]}"


@unittest.skipUnless(TOOLS and compiler() and RUNS,
                     "set RECOMP_LAUNCHER_LINUX_TOOLS, a Linux-targeting clang++ and (on Windows) RECOMP_LAUNCHER_WSL")
class LinuxLauncher(unittest.TestCase):
    shape = staticmethod(test_profile.example)

    @classmethod
    def setUpClass(cls):
        cls.work = Path(tempfile.mkdtemp(prefix="rl-linux-"))
        game = cls.work / "game"
        (game / "release").mkdir(parents=True)
        cls.profile = cls.shape()
        (game / recomp_profile.PROFILE).write_text(json.dumps(cls.profile), encoding="utf-8")
        recomp_profile.use(game)
        import recomp_icon
        import recomp_package
        shared = {f"{folder}/{name}": (ROOT / folder / name).read_bytes().replace(b"\r\n", b"\n")
                  for folder, names in (("linux", recomp_package.LINUX_SOURCES), ("core", recomp_package.LINUX_CORE_FILES))
                  for name in names}
        payload = {"scripts/prepare_linux.sh": WORKER.encode(), "scripts/keys.ini": KEYS.encode(), "keybinds.ini": b"[keys]\n",
                   "README.md": b"# Example Quest Recomp\n"}
        build = cls.work / "build"
        build.mkdir()
        cxx = compiler()
        cxx = recomp_package.pack_compiler(Path(TOOLS)) if cxx == "pack" else cxx
        program, notices = recomp_package.linux_program(build, cxx, Path(TOOLS), recomp_profile.game(), shared, payload,
                                                        7, "1.2.3", RUNTIME_ID, recomp_icon.png(256))
        cls.notices = notices
        (cls.work / "program").write_bytes(program)
        cls.id = cls.profile["id"]
        cls.root = cls.run_shell("mktemp -d /tmp/rl-linux-XXXXXX").stdout.strip()
        cls.run_shell(f'cp "{to_linux(cls.work / "program")}" "{cls.root}/program" && chmod +x "{cls.root}/program"')

    @classmethod
    def tearDownClass(cls):
        if getattr(cls, "root", None):
            cls.run_shell(f'rm -rf "{cls.root}"')
        shutil.rmtree(cls.work, ignore_errors=True)

    @classmethod
    def run_shell(cls, script, env=""):
        command = ["wsl", "-d", WSL, "--exec", "bash", "-c", env + script] if WSL else ["bash", "-c", env + script]
        return subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace")

    def sh(self, case, script, code=0):
        """Runs `script` for one case: its own home folder ($HOME), the program in $D as downloaded, $P its name, and the
        stand-ins' record in $R. Returns the output; the exit code must be `code`."""
        env = (f'set -e\nT="{self.root}/{case}"; export HOME="$T/home" EXQ_TEST_RECORD="$T/record"; D="$T/dl"; P="{self.id}"; '
               f'R="$T/record"\nunset XDG_DATA_HOME XDG_CACHE_HOME RECOMPLAUNCHER RECOMPLAUNCHER_DATA RECOMPLAUNCHER_MODE '
               'EXQ_DATA EXQ_GAME_ARGS DISPLAY WAYLAND_DISPLAY\nexport SDL_VIDEO_DRIVER=dummy\n'
               f'if [ ! -d "$T" ]; then mkdir -p "$HOME" "$D"; cp "{self.root}/program" "$D/$P"; printf disc > "$D/disc.cue"; fi\n'
               'cd "$T"\n')
        result = self.run_shell(script, env)
        self.assertEqual(result.returncode, code, f"{script}\n--- stdout\n{result.stdout[-3000:]}\n--- stderr\n{result.stderr[-3000:]}")
        return result.stdout + result.stderr

    def test_commands(self):
        self.assertEqual(self.sh("commands", '"$D/$P" --version'), "7 1.2.3\n")
        usage = self.sh("commands", '"$D/$P" help')
        self.assertIn("example-quest-recomp setup <disc.cue|.bin|.iso> [--portable] [--no-shortcut]", usage)
        self.assertIn("[--aspect=4:3|16:9]", usage)
        self.assertIn("(resolution, frame rate, picture look, widescreen, free camera, keys)", usage)
        self.assertIn("unknown command", self.sh("commands", '"$D/$P" fly', code=2))
        self.assertIn("The game is not set up yet. Run: example-quest-recomp setup /path/to/Example-Quest-Europe.cue",
                      self.sh("commands", '"$D/$P" play', code=1))
        self.assertIn(b"Dear ImGui", self.notices)
        # A downloaded program writes nothing until it is told to.
        self.assertEqual(self.sh("commands", 'find "$T" -mindepth 1 | sort'),
                         f"{self.root}/commands/dl\n{self.root}/commands/dl/disc.cue\n{self.root}/commands/dl/{self.id}\n"
                         f"{self.root}/commands/home\n")

    def test_setup_play_and_verify_for_this_user(self):
        data = '"$HOME/.local/share/$P"'
        out = self.sh("user", '"$D/$P" setup "$D/disc.cue"')
        self.assertIn("[ 50%] Compiling", out)
        self.assertIn("Ready. Start the game", out)
        record = self.sh("user", 'cat "$R"')
        self.assertIn(f"worker --build-root {self.root}/user/home/.local/share/{self.id}/Installations/{RUNTIME_ID} "
                      f"--image {self.root}/user/dl/disc.cue", record)
        self.assertIn(f"tools {self.root}/user/home/.local/share/{self.id}/Tools", record)
        entry = self.sh("user", 'cat "$HOME/.local/share/applications/$P.desktop"; test -x "$HOME/.local/bin/$P"; '
                                'test -s "$HOME/.local/share/icons/hicolor/256x256/apps/$P.png"')
        self.assertIn(f'Exec="{self.root}/user/home/.local/bin/{self.id}"\n', entry)
        self.assertIn("Name=Example Quest Recomp\n", entry)

        out = self.sh("user", '"$HOME/.local/bin/$P" play --scale=3 --fullscreen --hdr=on')
        self.assertIn("HDR is not available on Linux: --hdr=on is ignored.", out)
        game = self.sh("user", 'cat "$R.game"').splitlines()
        region = f"{self.root}/user/home/.local/share/{self.id}/Installations/{RUNTIME_ID}/SLES-12345"
        data_path = f"{self.root}/user/home/.local/share/{self.id}"
        self.assertEqual(game[0], f"cwd {region}")
        args = [line[4:] for line in game if line.startswith("arg ")]
        self.assertEqual(args[:4], ["--disc", "games/exq/disc.iso", "--game-dir", "games/exq"])
        self.assertIn("--fullscreen", args)
        self.assertEqual(args[-4:], ["--quick-dir", data_path, "--memcard", f"{data_path}/Memory Cards/exq.ps2"][-4:])
        self.assertIn(f"EXQ_TOOL_CACHE={data_path}/Tools", game)
        self.assertIn("PS2_WINDOW_TITLE=Example Quest", game)
        self.assertNotIn("SDL_AUDIODRIVER=dummy", game)
        keys = self.sh("user", f'cat {data}/keys.ini; test -d {data}/"Memory Cards"; test ! -e {data}/launcher.ini')
        self.assertIn("\nscale = 3\n", keys)  # (written; full screen was for that run only)

        self.assertIn("The game ran its first 600 pictures.", self.sh("user", '"$HOME/.local/bin/$P" verify'))
        game = self.sh("user", 'cat "$R.game"').splitlines()
        self.assertIn("SDL_AUDIODRIVER=dummy", game)
        self.assertEqual([line for line in game if line.startswith("arg ")][-2:], ["arg --frames", "arg 600"])

        self.assertEqual(self.sh("user", '"$HOME/.local/bin/$P" --prepare-content'), "progress 1 Already built\n")
        self.assertIn(f"Memory card:   {data_path}/Memory Cards/exq.ps2", self.sh("user", '"$HOME/.local/bin/$P" folders'))
        self.sh("user", '"$HOME/.local/bin/$P" shortcut --remove; test ! -e "$HOME/.local/share/applications/$P.desktop"')

    def test_a_new_version_builds_again_from_the_image_kept(self):
        # An earlier version's build and its tool cache where the launcher before version 2 kept them, and the new
        # version's archive unpacked somewhere: its play acts on that installation.
        old = '"$HOME/.local/share/$P/Installations/aaaaaaaaaaaaaaaa/SLES-12345"'
        self.sh("update", f'mkdir -p {old}/build/native-exq {old}/games/exq "$HOME/.cache/$P/libraries-1"\n'
                          f'printf old > {old}/games/exq/disc.iso; : > {old}/build/native-exq/ps2run; chmod +x {old}/build/native-exq/ps2run\n'
                          f'echo SLES-12345 > {old}/ready; printf lib > "$HOME/.cache/$P/libraries-1/lib.a"')
        out = self.sh("update", '"$D/$P" play')
        self.assertIn("The launcher was updated: building the game again", out)
        record = self.sh("update", 'cat "$R"')
        self.assertIn(f"--reuse {self.root}/update/home/.local/share/{self.id}/Installations/aaaaaaaaaaaaaaaa/SLES-12345", record)
        self.assertIn("arg games/exq/disc.iso", self.sh("update", 'cat "$R.game"'))
        self.assertEqual(self.sh("update", f'cat "$HOME/.local/share/$P/Installations/{RUNTIME_ID}/SLES-12345/games/exq/disc.iso"; '
                                           'cat "$HOME/.local/share/$P/Tools/libraries-1/lib.a"; test ! -e "$HOME/.cache/$P"; '
                                           f'test -f {old}/ready'), "oldlib")

    def test_recomplauncher(self):
        out = self.sh("managed", 'export RECOMPLAUNCHER_DATA="$T/rl"; "$D/$P" --prepare-content --game="$D/disc.cue"')
        self.assertIn("progress 0.5 Compiling\n", out)
        self.assertIn(f"tools {self.root}/managed/rl/cache/tools", self.sh("managed", 'cat "$R"'))
        self.sh("managed", f'test -f "$T/rl/Installations/{RUNTIME_ID}/SLES-12345/ready"; test ! -e "$HOME/.local"')
        self.sh("managed", 'export RECOMPLAUNCHER_DATA="$T/rl"; "$D/$P" --play --scale=2')
        game = self.sh("managed", 'cat "$R.game"')
        self.assertIn("arg --window\n", game)
        self.sh("managed", 'export RECOMPLAUNCHER_DATA="$T/rl" RECOMPLAUNCHER_MODE=bigpicture; "$D/$P" --play')
        self.assertIn("arg --fullscreen\n", self.sh("managed", 'cat "$R.game"'))
        self.assertIn("Unsupported Play option", self.sh("managed", 'export RECOMPLAUNCHER_DATA="$T/rl"; "$D/$P" --play --fly=yes',
                                                         code=1))
        self.assertEqual(self.sh("managed", 'export RECOMPLAUNCHER_DATA="$T/rl"; "$D/$P" --prepare-content'),
                         "progress 1 Already built\n")

    def test_portable(self):
        self.sh("portable", '"$D/$P" setup --portable --no-shortcut "$D/disc.cue"')
        self.assertEqual(self.sh("portable", f'cat "$D/portable.txt"; test -f "$D/Data/Installations/{RUNTIME_ID}/SLES-12345/ready"; '
                                             'test ! -e "$HOME/.local"'), "7")
        self.assertIn(f"Settings:      {self.root}/portable/dl/Data/keys.ini", self.sh("portable", '"$D/$P" folders'))
        # The archive before version 2, unpacked over by this one: its Source folder and icon go, the player's files stay.
        self.sh("legacy", 'mkdir -p "$D/Source/scripts" "$D/Data"; : > "$D/Source/scripts/prepare_linux.sh"; : > "$D/icon.png"; '
                          'echo "scale = 2" > "$D/Data/keys.ini"')
        self.sh("legacy", '"$D/$P" folders')
        self.assertEqual(self.sh("legacy", 'ls "$D"'), f"Data\ndisc.cue\n{self.id}\nportable.txt\n")
        self.assertEqual(self.sh("legacy", 'cat "$D/Data/keys.ini"'), "scale = 2\n")

    def test_a_wrong_disc(self):
        out = self.sh("wrong", 'printf wrong > "$D/bad.cue"; "$D/$P" setup "$D/bad.cue"', code=3)
        self.assertIn("Linux setup: That is not the disc.", out)
        self.assertIn("Setup did not finish.", out)

    def window(self, case, steps, code=0):
        """The window, on SDL's dummy video driver (no display needed), taking `steps` (LauncherLinux.cpp: Steps)."""
        return self.sh(case, f"cat > \"$T/steps.txt\" << STEPS\n{steps}\nSTEPS\n"
                             'EXQ_TEST_SCRIPT="$T/steps.txt" timeout 120 "$D/$P"', code)

    def test_the_window_of_an_installation(self):
        self.sh("window", '"$D/$P" setup --portable --no-shortcut "$D/disc.cue"')
        # Graphics, Resolution's list, its third choice; then Play, and back once the game has ended.
        self.window("window", "wait 5\nclick 160 360\nclick 776 236\nwait 5\nclick 700 312\nwait 5\n"
                              "capture $T/graphics.png\nclick 160 228\nwait 5\nuntil Example Quest is installed on this PC")
        self.assertIn("\nscale = 3\n", self.sh("window", 'cat "$D/Data/keys.ini"'))
        game = self.sh("window", 'cat "$R.game"')
        self.assertIn("arg --window\n", game)
        self.assertIn(f"arg {self.root}/window/dl/Data\n", game)
        self.assertEqual(self.sh("window", 'head -c 24 "$T/graphics.png" | tail -c 8 | od -An -tx1').split(),
                         ["00", "00", "03", "e8", "00", "00", "02", "3a"])
        # A step the window cannot take ends it with code 3.
        self.assertIn("test step 2 could not be taken: fly", self.window("window", "wait 5\nfly", code=3))

    def test_the_window_of_a_downloaded_launcher(self):
        # A disc dropped on it: the player is asked where the launcher lives first, and keeps it here (Portable).
        self.window("download", "wait 5\ndrop $D/disc.cue\nwait 5\ncapture $T/question.png\nclick 592 323\n"
                                "until Setup complete. Select Play.")
        self.assertEqual(self.sh("download", f'cat "$D/portable.txt"; test -f "$D/Data/Installations/{RUNTIME_ID}/SLES-12345/ready"; '
                                             'test ! -e "$HOME/.local"'), "7")
        self.assertIn(f"--image {self.root}/download/dl/disc.cue", self.sh("download", 'cat "$R"'))

    def test_the_window_updates_an_installation_of_the_shell_launcher(self):
        # Version 1's Linux launcher stayed where it was unpacked and kept the game and saves in the XDG data folder. The
        # program opened from a download asks to update it: No keeps it apart (the first-setup window), Yes installs the
        # program for the user and opens that one, which finds the installation.
        earlier = f"$HOME/.local/share/{self.id}"
        self.sh("shell", f'mkdir -p "{earlier}/Memory Cards"; printf "scale = 2\\n" > "{earlier}/keys.ini"; '
                         f'printf card > "{earlier}/Memory Cards/exq.card"')
        asked = self.window("shell", "answer no\nwait 5\nuntil for a new installation")
        self.assertIn(f"question: Example Quest Recomp is set up for this user by an earlier version, with its game and saves "
                      f"in\n{self.root}/shell/home/.local/share/{self.id}\n\nUpdate it to 1.2.3?", asked)
        self.sh("shell", f'test ! -e "$HOME/.local/bin/{self.id}"')
        self.window("shell", "answer yes")
        self.sh("shell", f'for i in $(seq 50); do pgrep -f "$HOME/.local/bin/{self.id}" > /dev/null && break; sleep 0.1; done; '
                         f'pkill -f "$HOME/.local/bin/{self.id}"; cmp "$D/$P" "$HOME/.local/bin/{self.id}"; '
                         f'grep -qx "Exec=\\"$HOME/.local/bin/{self.id}\\"" "$HOME/.local/share/applications/{self.id}.desktop"; '
                         f'test "$(cat "{earlier}/Memory Cards/exq.card")" = card')
        # A question the window was not asked is a test step that cannot be taken.
        self.assertIn("could not be taken: answer yes", self.window("closing-question", "answer yes", code=3))

    def test_one_setup_at_a_time(self):
        # A second setup of the same installation is refused before it touches the running one's log; once that one has
        # ended (here stopped), a setup starts again.
        self.sh("one", '"$D/$P" setup --portable --no-shortcut "$D/disc.cue"; printf slow > "$D/slow.cue"; : > "$R"')
        out = self.sh("one", '"$D/$P" setup --portable --no-shortcut "$D/slow.cue" > "$T/first.out" 2>&1 & first=$!\n'
                             'for i in $(seq 100); do grep -q "^pid " "$R" && break; sleep 0.1; done\n'
                             'code=0; "$D/$P" setup --portable --no-shortcut "$D/disc.cue" || code=$?; echo "second $code"\n'
                             'grep -c "progress 0.1 Waiting" "$D/Data/logs/setup.log"; kill -TERM $first; wait $first || true')
        self.assertIn("Another setup is building this installation. Wait for it to finish.", out)
        self.assertIn("second 1\n1\n", out)
        self.assertEqual(self.sh("one", 'grep -c "^pid " "$R"'), "1\n")
        # The first was stopped by a signal, as Ctrl+C in its terminal would: what its worker started has ended with it.
        pid = [line[4:] for line in self.sh("one", 'cat "$R"').splitlines() if line.startswith("pid ")][-1]
        self.sh("one", f"sleep 1; if kill -0 {pid} 2> /dev/null || pgrep -g {pid} > /dev/null; then exit 1; fi")
        self.sh("one", 'for i in $(seq 50); do "$D/$P" setup --portable --no-shortcut "$D/disc.cue" > /dev/null 2>&1 && exit 0; sleep 0.2; done; exit 1')

    def test_closing_the_window_during_a_setup(self):
        self.sh("closing", '"$D/$P" setup --portable --no-shortcut "$D/disc.cue"; printf slow > "$D/slow.cue"; : > "$R"')
        # The question, answered "Stop and close": the worker and what it started are stopped with the window.
        self.window("closing", "wait 5\ndrop $D/slow.cue\nuntil Building from your disc\nclose\nwait 5\n"
                               "capture $T/closing.png\nclick 407 323")
        pid = [line[4:] for line in self.sh("closing", 'cat "$R"').splitlines() if line.startswith("pid ")][-1]
        self.sh("closing", f"sleep 1; if kill -0 {pid} 2> /dev/null || pgrep -g {pid} > /dev/null; then exit 1; fi")
        # A signal (kill, or the session ending) asks nothing: the setup is stopped and the program ends.
        self.sh("closing", ': > "$R"; printf "wait 5\\ndrop $D/slow.cue\\nuntil Building from your disc\\nuntil (never shown)\\n" > "$T/term.txt"\n'
                           'EXQ_TEST_SCRIPT="$T/term.txt" "$D/$P" & w=$!\n'
                           'for i in $(seq 100); do grep -q "^pid " "$R" && break; sleep 0.1; done; sleep 0.5; kill -TERM $w\n'
                           'for i in $(seq 50); do kill -0 $w 2> /dev/null || break; sleep 0.1; done; ! kill -0 $w 2> /dev/null; wait $w')
        pid = [line[4:] for line in self.sh("closing", 'cat "$R"').splitlines() if line.startswith("pid ")][-1]
        self.sh("closing", f"sleep 1; if kill -0 {pid} 2> /dev/null || pgrep -g {pid} > /dev/null; then exit 1; fi")

    def test_pages(self):
        size = self.sh("pages", '"$D/$P" --screenshot "$T/shot"; "$D/$P" --screenshot "$T/big" 150\n'
                                'for f in "$T"/shot-*.png "$T"/big-home.png; do head -c 24 "$f" | tail -c 8 | od -An -tx1; done')
        rows = [line.split() for line in size.splitlines() if line.strip()]
        self.assertEqual(len(rows), 7)
        for row in rows[:6]:
            self.assertEqual((int("".join(row[:4]), 16), int("".join(row[4:]), 16)), (1000, 570))
        self.assertEqual((int("".join(rows[6][:4]), 16), int("".join(rows[6][4:]), 16)), (1500, 855))
        self.assertEqual(self.sh("pages", 'ls "$T" | grep -c "^shot-"'), "6\n")


@unittest.skipUnless(TOOLS and compiler() and RUNS,
                     "set RECOMP_LAUNCHER_LINUX_TOOLS, a Linux-targeting clang++ and (on Windows) RECOMP_LAUNCHER_WSL")
class PlayStationLauncher(LinuxLauncher):
    """The program of a made-up PlayStation game (test_profile.playstation): its settings in the build's own files."""
    shape = staticmethod(test_profile.playstation)

    def test_commands(self):
        usage = self.sh("ps1", '"$D/$P" help')
        self.assertIn("example-racer-recomp setup <disc.cue|.chd> [--portable] [--no-shortcut]", usage)
        self.assertIn("[--resolution=1-12|display]", usage)
        self.assertIn("F10 opens the game's own menu", usage)

    def test_pages(self):
        self.sh("ps1", '"$D/$P" --screenshot "$T/shot"')
        self.assertEqual(self.sh("ps1", 'ls "$T" | grep -c "^shot-"'), "6\n")


for name in [n for n in vars(LinuxLauncher) if n.startswith("test_")]:
    if name not in vars(PlayStationLauncher):
        setattr(PlayStationLauncher, name, None)  # (the PlayStation 2 cases: their stand-in build is of that console)


class Packager(unittest.TestCase):
    """The packager's Linux parts that need no compiler: the archive's files and the program's carried ZIP."""

    @classmethod
    def setUpClass(cls):
        cls.work = Path(tempfile.mkdtemp(prefix="rl-package-"))
        (cls.work / "release").mkdir()
        (cls.work / recomp_profile.PROFILE).write_text(json.dumps(test_profile.example()), encoding="utf-8")
        recomp_profile.use(cls.work)
        import recomp_package
        cls.package = recomp_package

    @classmethod
    def tearDownClass(cls):
        shutil.rmtree(cls.work, ignore_errors=True)

    def test_names_and_files(self):
        self.assertEqual(self.package.package_names("1.2.3"),
                         {"windows-x64": "Example-Quest-Recomp-v1.2.3-Windows-x64.zip",
                          "linux-x64": "Example-Quest-Recomp-v1.2.3-Linux-x64.tar.gz"})
        source = {"recomplauncher.json": b"{}", "README.md": b"r", "VERIFICATION.md": b"v", "tests/verify_player.py": b"t",
                  "THIRD_PARTY.md": b"n", "LICENSE": b"l", "release/notes-1.2.3.md": b"x"}
        files = self.package.linux_files(source, "1.2.3", b"\x7fELF", b"notices")
        self.assertEqual(files["example-quest-recomp"], (b"\x7fELF", 0o755))
        self.assertEqual(sorted(files), ["LICENSE", "Notices/linux-launcher.txt", "README.md", "THIRD_PARTY.md",
                                         "VERIFICATION.md", "example-quest-recomp", "notes-1.2.3.md", "recomplauncher.json",
                                         "verify_player.py"])

    def test_the_carried_zip(self):
        import io
        import struct
        import zipfile
        raw = io.BytesIO()
        with zipfile.ZipFile(raw, "w") as archive:
            archive.writestr("a.txt", "a")
        carried = raw.getvalue()
        program = b"\x7fELF" + b"\0" * 60 + carried + struct.pack("<Q", len(carried)) + self.package.LINUX_TAIL
        self.assertEqual(self.package.linux_carried(program), carried)
        self.assertIsNone(self.package.linux_carried(program[:-1]))
        self.assertIsNone(self.package.linux_carried(b"\x7fELF" + struct.pack("<Q", 1 << 40) + self.package.LINUX_TAIL))
        with self.assertRaisesRegex(ValueError, "not a 64-bit x86 Linux program"):
            self.package.check_linux_launcher(b"MZ" + program)
        elf = bytearray(program)
        elf[4] = 2
        struct.pack_into("<H", elf, 18, 0x3E)
        with self.assertRaisesRegex(ValueError, "its support files lack"):
            self.package.check_linux_launcher(bytes(elf))
        with self.assertRaisesRegex(ValueError, "glibc 2.36"):
            self.package.check_linux_launcher(bytes(elf) + b"GLIBC_2.36\0")


if __name__ == "__main__":
    unittest.main()
