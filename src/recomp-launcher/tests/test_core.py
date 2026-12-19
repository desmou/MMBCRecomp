"""The portable core (core/), built and run against made-up games.

Windows: set RECOMP_LAUNCHER_CXX to LLVM-MinGW's x86_64-w64-mingw32-clang++. Linux: run on Linux with g++ on the PATH,
or on Windows set RECOMP_LAUNCHER_WSL to a WSL distribution with g++ (for example Ubuntu-24.04). Without either, the
tests are skipped.
"""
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

SOURCES = ["core/layout.cpp", "core/move.cpp", "core/build.cpp", "tests/core/test_core.cpp"]
SETTINGS = ["core/settings.cpp", "core/toml.cpp", "tests/core/test_settings.cpp"]
COMMANDS = ["core/settings.cpp", "core/toml.cpp", "core/command.cpp", "tests/core/test_command.cpp"]
FILES = ["core/settings.cpp", "core/toml.cpp", "tests/core/test_files.cpp"]


def wsl_path(path: Path) -> str:
    text = str(path.resolve()).replace("\\", "/")
    return f"/mnt/{text[0].lower()}{text[2:]}"


def oracle_profile(profile):
    """The facts of a profile the 1.1.0 launcher's code (tests/core/test_settings.cpp) reads, as it read them."""
    options = "".join(f'    Option{{"{o["name"].replace("_", "")}", "{o["name"]}", "--{o["name"].replace("_", "-")}", '
                      f'{1 if o["default"] == "on" else 0}}},\n' for o in profile["options"])
    return ("#pragma once\n#include <array>\nnamespace profile {\n"
            f"inline constexpr bool ultrawide = {'true' if profile['picture']['ultrawide'] else 'false'};\n"
            f"inline constexpr int picture_lines = {profile['picture']['lines']};\n"
            + "".join(f'inline constexpr const char* {key} = "{profile[key]}";\n'
                      for key in ("serial", "game_dir", "build_dir", "memory_card"))
            +
            "struct Option { const char* key; const char* name; const char* flag; int standard; };\n"
            f"inline constexpr std::array<Option, {len(profile['options'])}> options{{{{\n{options}}}}};\n}}\n")


def settings_folders(temp):
    """A folder of generated headers for each made-up profile."""
    folders = []
    for n, make in enumerate((test_profile.example, test_profile.with_display_option)):
        profile = recomp_profile.check(make())
        folder = Path(temp) / f"profile{n}"
        folder.mkdir()
        (folder / "game_settings.h").write_bytes(recomp_profile.settings_header(profile))
        (folder / "game_commands.h").write_bytes(recomp_profile.commands_header(profile))
        (folder / "oracle_profile.h").write_text(oracle_profile(profile), encoding="utf-8")
        folders.append(folder)
    return folders


def archives(temp):
    """Archives as Python's zipfile makes them (stored, and deflated at each level), the folder each was made from, and
    ones the reader must refuse."""
    import random
    import zipfile
    rng = random.Random(20261218)
    source = Path(temp) / "source"
    files = {"README.md": "# A game\n" * 50, "scripts/build_game.py": "print('hi')\n" * 3000,
             "scripts/empty.txt": "", "tree/deep/er/notes – é.txt": "accents ünïcode ✓\n",
             "data/random.bin": bytes(rng.getrandbits(8) for _ in range(300000)),
             "data/runs.bin": bytes([0] * 100000 + [1, 2, 3] * 40000), "data/one.bin": b"x"}
    for name, body in files.items():
        path = source / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(body if isinstance(body, bytes) else body.encode("utf-8"))
    made = []
    for n, (method, level) in enumerate([(zipfile.ZIP_STORED, None), (zipfile.ZIP_DEFLATED, 1), (zipfile.ZIP_DEFLATED, 6),
                                         (zipfile.ZIP_DEFLATED, 9)]):
        archive = Path(temp) / f"a{n}.zip"
        with zipfile.ZipFile(archive, "w", method, compresslevel=level) as z:
            z.writestr("tree/", "")
            for name in files:
                z.write(source / name, name)
        made.append(archive)
    refused = []
    for n, name in enumerate(["../outside.txt", "/rooted.txt", "C:/drive.txt", "a/../../b.txt", "bad?.txt", "trailing./x.txt"]):
        archive = Path(temp) / f"bad{n}.zip"
        with zipfile.ZipFile(archive, "w") as z:
            z.writestr(name, "no")
        refused.append(archive)
    damaged = Path(temp) / "damaged.zip"
    data = bytearray(made[2].read_bytes())
    data[200] ^= 0xFF
    damaged.write_bytes(bytes(data))
    refused.append(damaged)
    return source, made, refused


def discs(temp):
    """Small disc images of each kind core/disc reads (tests/core/test_disc.cpp says what each must be)."""
    root = Path(temp) / "discs"
    sync = b"\x00" + b"\xff" * 10 + b"\x00"

    def raw(data, mode=1):
        """2048-byte sectors as 2352-byte ones (mode 2: form 1, with its subheader)."""
        out = bytearray()
        for n in range(0, len(data), 2048):
            head = sync + bytes([0, 2, n // 2048 % 75, mode])
            out += head + (b"\x00" * 8 if mode == 2 else b"") + data[n:n + 2048].ljust(2048, b"\x00")
            out += b"\x00" * (2352 - len(out) % 2352 if len(out) % 2352 else 0)
        return bytes(out)

    def saturn(product, n, m, title="EXAMPLE QUEST"):
        head = (b"SEGA SEGASATURN " + b"SEGA TP T-99    " + product.ljust(10).encode() + b"V1.001" + b"19970101" +
                f"CD-{n}/{m}".ljust(8).encode() + b"JTUE      " + b" " * 22 + title.ljust(112).encode())
        return head.ljust(2048 * 20, b"\x00")

    def iso9660(cnf):
        sectors = [b"\x00" * 2048] * 16
        root = bytearray(2048)

        def record(name, lba, size, flags=0):
            body = bytes([0]) + lba.to_bytes(4, "little") + lba.to_bytes(4, "big") + size.to_bytes(4, "little")
            body += size.to_bytes(4, "big") + b"\x00" * 7 + bytes([flags, 0, 0]) + b"\x01\x00\x00\x01" + bytes([len(name)]) + name
            body = bytes([len(body) + 1 + (len(body) + 1) % 2]) + body
            return body.ljust(body[0], b"\x00")
        at = 0
        for entry in (record(b"\x00", 18, 2048, 2), record(b"\x01", 18, 2048, 2), record(b"README.TXT;1", 20, 5),
                      record(b"SYSTEM.CNF;1", 21, len(cnf))):
            root[at:at + len(entry)] = entry
            at += len(entry)
        pvd = bytearray(2048)
        pvd[0:6] = b"\x01CD001"
        pvd[156:156 + 34] = record(b"\x00", 18, 2048, 2)
        sectors += [bytes(pvd), b"\xffCD001".ljust(2048, b"\x00"), bytes(root), b"\x00" * 2048, b"hello".ljust(2048, b"\x00"),
                    cnf.ljust(2048, b"\x00")]
        return b"".join(sectors)

    def write(name, data):
        path = root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)

    def cue(name, bin_name, mode="MODE1/2352", index="00:00:00", pregap=None):
        lines = [f'FILE "{bin_name}" BINARY', f"  TRACK 01 {mode}"]
        if pregap:
            lines.append(f"    INDEX 00 00:00:00")
        lines.append(f"    INDEX 01 {index}")
        lines += ['FILE "audio.bin" BINARY', "  TRACK 02 AUDIO", "    INDEX 01 00:00:00"]
        write(name, ("\r\n".join(lines) + "\r\n").encode())

    write("saturn/Game (Disc 1).bin", raw(saturn("T-9999H", 1, 4)))
    cue("saturn/Game (Disc 1).cue", "Game (Disc 1).bin")
    write("saturn/Game (Disc 2).iso", saturn("T-9999H", 2, 4))
    write("saturn/inside/Game (Disc 3).bin", raw(saturn("T-9999H", 3, 4)))
    cue("saturn/inside/Game (Disc 3).cue", "Game (Disc 3).bin")
    write("beside/Game (Disc 4).mdf", raw(saturn("T-9999H", 4, 4)))
    write("beside/Game (Disc 4).mds", b"MEDIA DESCRIPTOR")
    write("elsewhere/Game (Disc 3) copy.iso", saturn("T-9999H", 3, 4))
    write("saturn/Other.iso", saturn("T-9997G", 1, 1, "ANOTHER"))
    write("saturn/game.chd", b"MComprHD" + b"\x00" * 100)
    write("saturn/missing.cue", b'FILE "nothing.bin" BINARY\r\n  TRACK 01 MODE1/2352\r\n    INDEX 01 00:00:00\r\n')
    write("ps2/game.iso", iso9660(b"BOOT2 = cdrom0:\\TEST_123.45;1\r\nVER = 1.00\r\nVMODE = NTSC\r\n"))
    ps1 = raw(iso9660(b"BOOT = cdrom:\\TSTP_999.99;1\r\nTCB = 4\r\n"), mode=2)
    write("ps1/Movies.bin", b"\x00" * 2352 * 150 + ps1)
    cue("ps1/movies.cue", "Movies.bin", "MODE2/2352", "00:02:00", pregap=True)
    cue("ps1/lower.cue", "MOVIES.BIN", "MODE2/2352", "00:02:00", pregap=True)
    return root


class CoreTests(unittest.TestCase):
    def run_disc_test(self, build_and_run):
        with tempfile.TemporaryDirectory() as temp:
            folder = discs(temp)
            result = build_and_run(temp, folder)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn(" 0 failed", result.stdout)

    @unittest.skipUnless(os.environ.get("RECOMP_LAUNCHER_CXX") and sys.platform == "win32", "RECOMP_LAUNCHER_CXX is not set")
    def test_disc_windows(self):
        def run(temp, folder):
            program = Path(temp) / "test_disc.exe"
            subprocess.run([os.environ["RECOMP_LAUNCHER_CXX"], "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-static",
                            "-Icore", "core/disc.cpp", "tests/core/test_disc.cpp", "-o", str(program)], cwd=ROOT, check=True)
            return subprocess.run([str(program), str(folder)], capture_output=True, text=True)
        self.run_disc_test(run)

    @unittest.skipUnless(os.environ.get("RECOMP_LAUNCHER_WSL") and sys.platform == "win32", "RECOMP_LAUNCHER_WSL is not set")
    def test_disc_linux_in_wsl(self):
        def run(temp, folder):
            script = (f"set -e; cd '{wsl_path(ROOT)}'; t=$(mktemp -d); g++ -std=c++20 -O1 -Wall -Wextra -Werror -Icore "
                      f"core/disc.cpp tests/core/test_disc.cpp -o $t/test_disc; $t/test_disc '{wsl_path(folder)}'; rm -rf $t")
            return subprocess.run(["wsl.exe", "-d", os.environ["RECOMP_LAUNCHER_WSL"], "--", "bash", "-c", script],
                                  capture_output=True, text=True, env={**os.environ, "MSYS_NO_PATHCONV": "1"})
        self.run_disc_test(run)

    @unittest.skipUnless(os.environ.get("RECOMP_LAUNCHER_WSL") and sys.platform == "win32", "RECOMP_LAUNCHER_WSL is not set")
    def test_zip_linux_in_wsl(self):
        with tempfile.TemporaryDirectory() as temp:
            source, made, refused = archives(temp)
            steps = [f"g++ -std=c++20 -O1 -Wall -Wextra -Werror -Icore core/zip.cpp tests/core/test_zip.cpp -o $t/test_zip"]
            steps += [f"$t/test_zip '{wsl_path(a)}' $t/out{n} '{wsl_path(source)}'" for n, a in enumerate(made)]
            steps += [f"$t/test_zip '{wsl_path(a)}' --refused" for a in refused]
            script = f"set -e; cd '{wsl_path(ROOT)}'; t=$(mktemp -d); " + "; ".join(steps) + "; rm -rf $t"
            result = subprocess.run(["wsl.exe", "-d", os.environ["RECOMP_LAUNCHER_WSL"], "--", "bash", "-c", script],
                                    capture_output=True, text=True, env={**os.environ, "MSYS_NO_PATHCONV": "1"})
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertEqual(result.stdout.count("7 files, 0 wrong"), len(made), result.stdout)

    @unittest.skipUnless(os.environ.get("RECOMP_LAUNCHER_CXX") and sys.platform == "win32", "RECOMP_LAUNCHER_CXX is not set")
    def test_install_windows(self):
        """The installer, for a made-up game, under its test account: it writes only in a temporary folder and under
        HKCU\\Software\\Example Quest Recomp (test), which the test removes."""
        profile = recomp_profile.check(test_profile.example())
        with tempfile.TemporaryDirectory() as temp:
            work = Path(temp) / "work"
            work.mkdir()
            (work / "game.h").write_bytes(recomp_profile.header(profile))
            (work / "channel.h").write_text('#define LAUNCHER_FEED ""\n#define LAUNCHER_KEY ""\n#define LAUNCHER_VERSION_W L"1.0.0"\n'
                                            '#define LAUNCHER_BUILD_NUMBER 7\n#define LAUNCHER_BUILD_W L"7"\n', encoding="ascii")
            program = Path(temp) / "test_install.exe"
            subprocess.run([os.environ["RECOMP_LAUNCHER_CXX"], "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-static",
                            "-I", str(work), "-Iwindows", "windows/WindowsInstall.cpp", "core/build.cpp",
                            "tests/windows/test_install.cpp", "-o", str(program), "-lole32", "-luuid", "-lshell32",
                            "-ladvapi32", "-lgdi32", "-luser32"], cwd=ROOT, check=True)
            account = Path(temp) / "account"
            account.mkdir()
            env = {**os.environ, f"{profile['env']}_TEST_ACCOUNT": str(account)}
            result = subprocess.run([str(program)], capture_output=True, text=True, env=env)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn(" 0 failed", result.stdout)

    @unittest.skipUnless(os.environ.get("RECOMP_LAUNCHER_CXX") and sys.platform == "win32", "RECOMP_LAUNCHER_CXX is not set")
    def test_zip_windows(self):
        with tempfile.TemporaryDirectory() as temp:
            program = Path(temp) / "test_zip.exe"
            subprocess.run([os.environ["RECOMP_LAUNCHER_CXX"], "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-static",
                            "-Icore", "core/zip.cpp", "tests/core/test_zip.cpp", "-o", str(program)], cwd=ROOT, check=True)
            source, made, refused = archives(temp)
            for n, archive in enumerate(made):
                result = subprocess.run([str(program), str(archive), str(Path(temp) / f"out{n}"), str(source)],
                                        capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
                self.assertIn("7 files, 0 wrong", result.stdout)
            for archive in refused:
                result = subprocess.run([str(program), str(archive), "--refused"], capture_output=True, text=True)
                self.assertEqual(result.returncode, 0, f"{archive.name}: {result.stdout + result.stderr}")

    @unittest.skipUnless(os.environ.get("RECOMP_LAUNCHER_CXX") and sys.platform == "win32", "RECOMP_LAUNCHER_CXX is not set")
    def test_windows(self):
        with tempfile.TemporaryDirectory() as temp:
            program = Path(temp) / "test_core.exe"
            subprocess.run([os.environ["RECOMP_LAUNCHER_CXX"], "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-static",
                            *SOURCES, "core/system_windows.cpp", "-o", str(program)], cwd=ROOT, check=True)
            result = subprocess.run([str(program), str(Path(temp) / "run")], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    @unittest.skipUnless(os.environ.get("RECOMP_LAUNCHER_CXX") and sys.platform == "win32", "RECOMP_LAUNCHER_CXX is not set")
    def test_settings_windows(self):
        with tempfile.TemporaryDirectory() as temp:
            for folder in settings_folders(temp):
                for name, sources in (("test_settings", SETTINGS), ("test_command", COMMANDS)):
                    program = folder / f"{name}.exe"
                    subprocess.run([os.environ["RECOMP_LAUNCHER_CXX"], "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror",
                                    "-static", "-Icore", f"-I{folder}", *sources, "-o", str(program)], cwd=ROOT, check=True)
                    result = subprocess.run([str(program)], capture_output=True, text=True)
                    self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    @unittest.skipUnless(os.environ.get("RECOMP_LAUNCHER_WSL") and sys.platform == "win32", "RECOMP_LAUNCHER_WSL is not set")
    def test_settings_linux_in_wsl(self):
        with tempfile.TemporaryDirectory() as temp:
            for folder in settings_folders(temp):
                script = (f"set -e; cd '{wsl_path(ROOT)}'; t=$(mktemp -d); g++ -std=c++20 -O1 -Wall -Wextra -Werror -Icore "
                          f"-I'{wsl_path(folder)}' {' '.join(SETTINGS)} -o $t/test_settings; $t/test_settings; "
                          f"g++ -std=c++20 -O1 -Wall -Wextra -Werror -Icore -I'{wsl_path(folder)}' {' '.join(COMMANDS)} "
                          f"-o $t/test_command; $t/test_command; rm -rf $t")
                result = subprocess.run(["wsl.exe", "-d", os.environ["RECOMP_LAUNCHER_WSL"], "--", "bash", "-c", script],
                                        capture_output=True, text=True, env={**os.environ, "MSYS_NO_PATHCONV": "1"})
                self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    @unittest.skipUnless(os.environ.get("RECOMP_LAUNCHER_CXX") and sys.platform == "win32", "RECOMP_LAUNCHER_CXX is not set")
    def test_files_windows(self):
        with tempfile.TemporaryDirectory() as temp:
            program = Path(temp) / "test_files.exe"
            subprocess.run([os.environ["RECOMP_LAUNCHER_CXX"], "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", "-static",
                            "-Icore", *FILES, "-o", str(program)], cwd=ROOT, check=True)
            result = subprocess.run([str(program)], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
            self.assertIn(" 0 failed", result.stdout)

    @unittest.skipUnless(os.environ.get("RECOMP_LAUNCHER_WSL") and sys.platform == "win32", "RECOMP_LAUNCHER_WSL is not set")
    def test_files_linux_in_wsl(self):
        script = (f"set -e; cd '{wsl_path(ROOT)}'; t=$(mktemp -d); g++ -std=c++20 -O1 -Wall -Wextra -Werror -Icore "
                  f"{' '.join(FILES)} -o $t/test_files; $t/test_files; rm -rf $t")
        result = subprocess.run(["wsl.exe", "-d", os.environ["RECOMP_LAUNCHER_WSL"], "--", "bash", "-c", script],
                                capture_output=True, text=True, env={**os.environ, "MSYS_NO_PATHCONV": "1"})
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)
        self.assertIn(" 0 failed", result.stdout)

    @unittest.skipUnless(sys.platform.startswith("linux") and shutil.which("g++"), "not on Linux with g++")
    def test_linux(self):
        with tempfile.TemporaryDirectory() as temp:
            program = Path(temp) / "test_core"
            subprocess.run(["g++", "-std=c++20", "-O1", "-Wall", "-Wextra", "-Werror", *SOURCES, "core/system_posix.cpp",
                            "-o", str(program)], cwd=ROOT, check=True)
            result = subprocess.run([str(program), str(Path(temp) / "run")], capture_output=True, text=True)
            self.assertEqual(result.returncode, 0, result.stdout + result.stderr)

    @unittest.skipUnless(os.environ.get("RECOMP_LAUNCHER_WSL") and sys.platform == "win32", "RECOMP_LAUNCHER_WSL is not set")
    def test_linux_in_wsl(self):
        sources = " ".join(SOURCES + ["core/system_posix.cpp"])
        script = (f"set -e; cd '{wsl_path(ROOT)}'; t=$(mktemp -d); "
                  f"g++ -std=c++20 -O1 -Wall -Wextra -Werror {sources} -o $t/test_core; $t/test_core $t/run; rm -rf $t")
        result = subprocess.run(["wsl.exe", "-d", os.environ["RECOMP_LAUNCHER_WSL"], "--", "bash", "-c", script],
                                capture_output=True, text=True, env={**os.environ, "MSYS_NO_PATHCONV": "1"})
        self.assertEqual(result.returncode, 0, result.stdout + result.stderr)


if __name__ == "__main__":
    unittest.main()
