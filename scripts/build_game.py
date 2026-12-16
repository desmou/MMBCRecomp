#!/usr/bin/env python3
"""Build Mega Man Battle & Chase on the player's PC from the player's own disc.

Run by the setup worker with the toolchain pack's own Python:

    <tools>/python/python.exe build_game.py --tools <pack> --source <source> --disc <cue> --home <dir>    (Windows)
    <tools>/python/bin/python3 build_game.py --tools <pack> --source <source> --disc <cue> --home <dir>   (Linux)

<tools> is the cmake-clang-v1 pack for the system (clang, CMake, Ninja, SDL3,
zlib, Python; on Linux also the sysroot it compiles against), <source> the
public source the launcher carries (release/source_bundle.py), <disc> the
player's .cue. PSXRecomp's own generation checks the dump against
game.toml [prepare_disc] before it reads anything, extracts ROCKBC.EXE and
recompiles it, then the runtime and the game are compiled.

The build sees only the pack: PATH holds its tools and the system's own
(Windows, or /usr/bin and /bin), and home, temporary and cache folders point
into <home>, so nothing installed on the PC (another compiler, Python, a
developer's caches) takes part. Each step prints a "progress <fraction> <step>"
line for the launcher's status line, scaled into --progress LO HI. The
finished game is <source>/build/release/<exe>.

With --install DIR the game is then copied out of the build tree: DIR/game
gets what the game runs from (the same files PSXRecomp's release staging
takes: the executable, game.toml, assets, OpenBIOS, mods, controls) and the
license notices, and DIR/disc the checked copy of the disc. The build tree
itself can then be deleted. Windows stops at 260 characters in a path, and
the build tree is up to 165 deep, so the source must be built in a short
folder; the installation can be anywhere.
"""
from __future__ import annotations

import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import time

WINDOWS = os.name == "nt"
EXE = "Mega_Man_-_Battle___Chase" + (".exe" if WINDOWS else "")


def tool(tools: Path, name: str) -> Path:
    """A program of the pack's bin folder."""
    return tools / "bin" / (name + ".exe" if WINDOWS else name)


def pack_python(tools: Path) -> Path:
    return tools / "python" / "python.exe" if WINDOWS else tools / "python" / "bin" / "python3"


def say(text: str) -> None:
    print(text, flush=True)


SPAN = (0.0, 1.0)
NINJA = re.compile(r"^\[(\d+)/(\d+)\] ")


def progress(fraction: float, step: str) -> None:
    lo, hi = SPAN
    say(f"progress {lo + (hi - lo) * fraction:.3f} {step}")


GIT_SHIM = r"""
/* Stand-in for git in the player's build: the source is not a repository and
 * git is not installed. The framework asks git only for the revision it
 * stamps into the build ("rev-parse"); every other command fails, which the
 * framework already treats as "no repository". */
#include <stdio.h>
#include <string.h>
int main(int argc, char **argv) {
    const char *rev = "@REVISION@";
    if (argc >= 2 && strcmp(argv[1], "rev-parse") == 0) {
        int n = (int)strlen(rev);
        for (int i = 2; i < argc; ++i)
            if (strncmp(argv[i], "--short=", 8) == 0) { int k = 0; sscanf(argv[i] + 8, "%d", &k); if (k > 0 && k < n) n = k; }
            else if (strcmp(argv[i], "--short") == 0 && n > 7) n = 7;
        printf("%.*s\n", n, rev);
        return 0;
    }
    fputs("git is not part of this build\n", stderr);
    return 1;
}
"""


def bundle_revision(source: Path) -> str:
    """The title commit SOURCE_MANIFEST.txt records, or "release" for an uncommitted tree."""
    try:
        for line in (source / "SOURCE_MANIFEST.txt").read_text(encoding="utf-8").splitlines():
            if line.startswith("# title "):
                rev = line[8:].strip()
                return rev if all(c in "0123456789abcdef" for c in rev) and len(rev) >= 12 else "release"
    except OSError:
        pass
    return "release"


def make_git_shim(tools: Path, home: Path, source: Path) -> Path:
    shim = home / "shim"
    shim.mkdir(parents=True, exist_ok=True)
    (shim / "git.c").write_text(GIT_SHIM.replace("@REVISION@", bundle_revision(source)), encoding="utf-8")
    output = shim / ("git.exe" if WINDOWS else "git")
    env = None if WINDOWS else dict(os.environ, LD_LIBRARY_PATH=str(tools / "lib"))
    subprocess.run([str(tool(tools, "clang")), "-O1", "-o", str(output), str(shim / "git.c")], check=True, env=env)
    return shim


def sealed_env(tools: Path, home: Path, shim: Path) -> dict[str, str]:
    return windows_env(tools, home, shim) if WINDOWS else linux_env(tools, home, shim)


def linux_env(tools: Path, home: Path, shim: Path) -> dict[str, str]:
    """The Linux build's environment: the pack's tools (as its env.sh sets them) before the system's own, which the
    build uses only for the shell and file commands, and home, temporary and cache folders inside <home>."""
    env = {k: os.environ[k] for k in ("USER", "LOGNAME") if k in os.environ}
    for name in ("Profile", "Cache", "Config", "Data", "Temp"):
        (home / name).mkdir(parents=True, exist_ok=True)
    env.update({
        "PATH": os.pathsep.join([str(shim), str(tools / "bin"), str(tools / "python" / "bin"), "/usr/bin", "/bin"]),
        "HOME": str(home / "Profile"), "XDG_CACHE_HOME": str(home / "Cache"),
        "XDG_CONFIG_HOME": str(home / "Config"), "XDG_DATA_HOME": str(home / "Data"),
        "TMPDIR": str(home / "Temp"), "LANG": "C.UTF-8", "LC_ALL": "C.UTF-8",
        # The pack's lld loads the libxml2 and ICU it carries (the pack's env.sh).
        "LD_LIBRARY_PATH": str(tools / "lib"),
        # The compiler builds against the pack's own sysroot: no pkg-config file of the system may answer for it.
        "PKG_CONFIG_LIBDIR": str(tools / "deps" / "lib" / "pkgconfig"), "PKG_CONFIG_PATH": "",
        "RETCOMM_TOOLCHAIN_DIR": str(tools), "PSXRECOMP_TOOLCHAIN_DIR": str(tools),
        "RETCOMM_TOOLCHAIN_CACHE": str(home / "Cache" / "toolchains"),
        "CCACHE_DISABLE": "1",
        # Every dependency archive is in the source (release/source_bundle.py): the build downloads nothing.
        "PSX_DEPS_OFFLINE": "1",
        "PYTHONNOUSERSITE": "1", "PYTHONUTF8": "1", "PYTHONIOENCODING": "utf-8",
        "CC": str(tool(tools, "clang")), "CXX": str(tool(tools, "clang++")),
        "AR": str(tool(tools, "llvm-ar")), "RANLIB": str(tool(tools, "llvm-ranlib")),
    })
    return env


def windows_env(tools: Path, home: Path, shim: Path) -> dict[str, str]:
    system = os.environ.get("SystemRoot", r"C:\Windows")
    keep = ("SystemRoot", "windir", "SystemDrive", "COMSPEC", "PATHEXT", "OS", "NUMBER_OF_PROCESSORS",
            "PROCESSOR_ARCHITECTURE", "PROCESSOR_IDENTIFIER", "PROCESSOR_LEVEL", "PROCESSOR_REVISION",
            "ProgramData", "ProgramFiles", "ProgramFiles(x86)", "ProgramW6432", "CommonProgramFiles",
            "USERNAME", "USERDOMAIN", "COMPUTERNAME")
    env = {k: os.environ[k] for k in keep if k in os.environ}
    for name in ("Local", "Roaming", "Temp", "Profile"):
        (home / name).mkdir(parents=True, exist_ok=True)
    env.update({
        "PATH": os.pathsep.join([str(shim), str(tools / "bin"), str(tools / "python"),
                                 str(Path(system) / "System32"), system,
                                 str(Path(system) / "System32" / "WindowsPowerShell" / "v1.0")]),
        "USERPROFILE": str(home / "Profile"), "HOME": str(home / "Profile"),
        "LOCALAPPDATA": str(home / "Local"), "APPDATA": str(home / "Roaming"),
        "TEMP": str(home / "Temp"), "TMP": str(home / "Temp"),
        # The framework finds its compiler here; no shared or system copy is used.
        "RETCOMM_TOOLCHAIN_DIR": str(tools), "PSXRECOMP_TOOLCHAIN_DIR": str(tools),
        "RETCOMM_TOOLCHAIN_CACHE": str(home / "Local" / "toolchains"),
        "CCACHE_DISABLE": "1",
        # Every dependency archive is in the source (release/source_bundle.py): the build downloads nothing.
        "PSX_DEPS_OFFLINE": "1",
        "PYTHONNOUSERSITE": "1", "PYTHONUTF8": "1", "PYTHONIOENCODING": "utf-8",
        "CC": str(tools / "bin" / "clang.exe"), "CXX": str(tools / "bin" / "clang++.exe"),
    })
    return env


def copy_tree(src: Path, dst: Path) -> None:
    shutil.copytree(src, dst, dirs_exist_ok=True)


def install(source: Path, dest: Path) -> None:
    """Copy the runtime payload and the checked disc out of the build tree."""
    built = source / "build" / "release"
    game, disc = dest / "game", dest / "disc"
    for old in (game, disc):
        if old.exists():
            shutil.rmtree(old)
    game.mkdir(parents=True)
    for name in (EXE, "game.toml", "psx_game_version.txt"):
        shutil.copy2(built / name, game / name)
    for name in ("input.ini", "keybinds.ini", "replay-diagnostics.py"):
        if (built / name).is_file():
            shutil.copy2(built / name, game / name)
    for dll in [*built.glob("*.dll"), *built.glob("*.so"), *built.glob("*.so.*")]:
        shutil.copy2(dll, game / dll.name)
    for tree in ("assets", "mods"):
        copy_tree(built / tree, game / tree)
    (game / "bios").mkdir()
    for name in ("openbios.bin", "OpenBIOS.LICENSE"):
        shutil.copy2(built / "bios" / name, game / "bios" / name)
    licenses = game / "licenses"
    licenses.mkdir()
    for notice in sorted((source / "psxrecomp" / "runtime" / "licenses").iterdir()):
        if notice.is_file():
            shutil.copy2(notice, licenses / notice.name)
    for src, name in ((source / "LICENSE", "LICENSE"), (source / "THIRD_PARTY.md", "THIRD_PARTY.md"),
                      (source / "psxrecomp" / "LICENSE", "psxrecomp-LICENSE"),
                      (source / "psxrecomp" / "PERMISSIONS.md", "psxrecomp-PERMISSIONS.md"),
                      (source / "psxrecomp" / "THIRD_PARTY_ATTRIBUTION.md", "psxrecomp-THIRD_PARTY_ATTRIBUTION.md"),
                      (source / "recomp-ui" / "LICENSE", "recomp-ui-LICENSE")):
        if src.is_file():
            shutil.copy2(src, licenses / name)
    disc.mkdir()
    for item in (source / "disc").iterdir():
        if item.suffix.lower() in (".cue", ".bin") or item.name.endswith(".disc-receipt.json"):
            shutil.move(str(item), str(disc / item.name))
    if (source / "SOURCE_MANIFEST.txt").is_file():
        shutil.copy2(source / "SOURCE_MANIFEST.txt", dest / "SOURCE_MANIFEST.txt")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--tools", type=Path, required=True)
    parser.add_argument("--source", type=Path, required=True)
    parser.add_argument("--disc", type=Path, required=True)
    parser.add_argument("--home", type=Path, required=True)
    parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) - 1))
    parser.add_argument("--progress", type=float, nargs=2, metavar=("LO", "HI"), default=(0.0, 1.0))
    parser.add_argument("--install", type=Path, help="copy the finished game and disc copy into this folder")
    args = parser.parse_args()
    global SPAN
    SPAN = tuple(args.progress)
    # The launcher reads this output from a pipe or a log file: always UTF-8.
    sys.stdout.reconfigure(encoding="utf-8", errors="replace")
    tools, source, home = args.tools.resolve(), args.source.resolve(), args.home.resolve()
    python = pack_python(tools)
    cmake = tool(tools, "cmake")
    for need in (python, cmake, tool(tools, "clang"), tool(tools, "ninja")):
        if not need.is_file():
            say(f"error The build tools are incomplete: {need} is missing.")
            return 2
    if not (source / "game.toml").is_file():
        say(f"error The game's source is incomplete: {source / 'game.toml'} is missing.")
        return 2
    env = sealed_env(tools, home, make_git_shim(tools, home, source))
    command = [str(python), str(source / "psxrecomp" / "tools" / "title.py"), "build",
               "--project-root", str(source), "--mode", "release", "--disc", str(args.disc.resolve()),
               "--cmake", str(cmake), "--jobs", str(args.jobs),
               # The release build otherwise also compiles a backend for Sony's SCPH-1001 BIOS from a retail image,
               # which a player does not have: this port boots the free OpenBIOS the framework carries.
               "--cmake-arg=-DPSXRECOMP_BIOS_STEMS=OpenBIOS"]
    progress(0.05, "Checking the disc and translating the game")
    started = time.monotonic()
    say("+ " + subprocess.list2cmdline(command))
    with subprocess.Popen(command, cwd=source, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, encoding="utf-8", errors="replace") as proc:
        # Two ninja runs: the recompiler (with the disc's translation after it), then the game itself.
        compiling, shown = False, 0.05
        for line in proc.stdout:
            sys.stdout.write(line)
            sys.stdout.flush()
            if not compiling and "psxrecomp_cli.py rebuild" in line:
                compiling, shown = True, 0.35
                progress(shown, "Compiling the game")
                continue
            count = NINJA.match(line)
            if count and int(count.group(2)) > 0:
                done = int(count.group(1)) / int(count.group(2))
                at = 0.35 + 0.6 * done if compiling else 0.05 + 0.25 * done
                if at >= shown + 0.02:
                    shown = at
                    progress(at, "Compiling the game" if compiling else "Building the translator")
        code = proc.wait()
    minutes = (time.monotonic() - started) / 60
    exe = source / "build" / "release" / EXE
    if code != 0 or not exe.is_file():
        say(f"error The build stopped (exit {code}) after {minutes:.1f} minutes. The log above says where.")
        return 1
    say(f"built {exe} in {minutes:.1f} minutes")
    if args.install:
        progress(0.97, "Copying the game into place")
        install(source, args.install.resolve())
        say(f"installed {args.install.resolve() / 'game' / EXE}")
    progress(1.0, "Built")
    return 0


if __name__ == "__main__":
    sys.exit(main())
