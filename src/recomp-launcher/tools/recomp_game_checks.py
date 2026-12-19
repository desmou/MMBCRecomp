"""The checks every game that uses this launcher runs against its own profile and files, from its own tests:

    # tests/test_shared_launcher.py of the game
    from pathlib import Path
    import sys
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "release"))
    import package  # noqa: E402,F401  (the shared packager with this game's profile)
    from recomp_game_checks import *  # noqa: E402,F401,F403

They cover what the game shares with every other: the copy of this repository it took, the release scripts that hand
over to the tools here, its profile, RecompLauncher's manifest (recomplauncher.json) against the launchers' settings,
commands and folders, what the packages carry, the release check on made-up release folders, and the update feed.
What is the game's own (its disc, its patches, its worker's checks) stays in the game's tests. Every fixture is
made up; nothing here reads a disc image."""
import base64
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import struct
import subprocess
import tarfile
import tempfile
import unittest
import xml.etree.ElementTree as ET
import zipfile

import recomp_profile
import recomp_package as package
import recomp_release_check as check_release
import recomp_updates as update_tools
from recomp_history import check_history

ROOT = recomp_profile.root()
GAME = recomp_profile.game()
SPARKLE = "{http://www.andymatuschak.org/xml-namespaces/sparkle}"
__all__ = ["SharedLauncherCopy", "SharedProfile", "SharedRecompLauncher", "SharedPackages", "SharedLinuxArchive",
           "SharedReleaseBoundary", "SharedReleaseFolders", "SharedUpdates"]


def manifest():
    return json.loads((ROOT / "recomplauncher.json").read_text(encoding="utf-8"))


def play_options(profile=None):
    """Every Play option the launchers take (core::apply_play), each with its setting's name and the choice it sets: a
    choice's play words, or its value; a word starting with -- is a whole argument, any other follows --name=."""
    found = {}
    for setting in recomp_profile.settings(profile):
        option = "--" + setting["name"].replace("_", "-")
        for choice in setting["choices"]:
            for word in (choice.get("play") or choice["value"]).split("|"):
                found.setdefault(word if word.startswith("--") else f"{option}={word}",
                                 (setting["name"], choice["value"], setting.get("linux", True)))
    return found


def windows_exe():
    """The smallest file check_windows_launcher takes for a 64-bit x86 Windows GUI program."""
    data = bytearray(256)
    data[:2] = b"MZ"
    struct.pack_into("<I", data, 60, 64)
    data[64:68] = b"PE\0\0"
    struct.pack_into("<H", data, 68, 0x8664)
    struct.pack_into("<H", data, 88, 0x20b)
    struct.pack_into("<H", data, 156, 2)
    return bytes(data)


def linux_program(names=None):
    """The smallest file check_linux_launcher takes: an x86-64 ELF header, then the carried ZIP holding `names` (by
    default what the check looks for), its size and the mark."""
    raw = io.BytesIO()
    with zipfile.ZipFile(raw, "w") as archive:
        for name in names if names is not None else (*package.LINUX_SCRIPTS, *package.SCRIPTS, "README.md",
                                                       "Notices/linux-launcher.txt"):
            archive.writestr(name, "x")
    elf = bytearray(64)
    elf[:4] = b"\x7fELF"
    elf[4] = 2
    struct.pack_into("<H", elf, 18, 0x3E)
    carried = raw.getvalue()
    return bytes(elf) + carried + struct.pack("<Q", len(carried)) + package.LINUX_TAIL


class SharedLauncherCopy(unittest.TestCase):
    """src/recomp-launcher is a version of the shared launcher, taken whole by scripts/update_launcher.py."""

    @classmethod
    def setUpClass(cls):
        spec = importlib.util.spec_from_file_location("update_launcher", ROOT / "scripts/update_launcher.py")
        cls.update = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(cls.update)

    def test_record_names_a_version(self):
        fields, files = self.update.read_record()
        self.assertEqual(fields.get("repository"), self.update.REPOSITORY)
        self.assertRegex(fields.get("commit", ""), r"^[0-9a-f]{40}$")
        if "tag" in fields:
            self.assertRegex(fields["tag"], r"^v\d+\.\d+\.\d+$")
        for name in ("windows/LauncherWin.cpp", "windows/WindowsInstall.cpp", "linux/LauncherLinux.cpp",
                     "core/layout.cpp", f"consoles/{GAME.get('console', 'ps2')}.json", "tools/recomp_package.py",
                     "tools/recomp_profile.py", "tools/recomp_game_checks.py"):
            self.assertIn(name, files)

    def test_copy_is_that_version(self):
        fields, recorded = self.update.read_record()
        found = self.update.on_disk()
        changed = sorted(p for p in recorded.keys() & found.keys() if recorded[p] != found[p])
        problems = ([f"changed: {p}" for p in changed] + [f"added: {p}" for p in sorted(found.keys() - recorded.keys())]
                    + [f"removed: {p}" for p in sorted(recorded.keys() - found.keys())])
        self.assertFalse(problems, f"src/recomp-launcher is no longer {fields.get('tag') or fields.get('commit')}; make the "
                                   "change in the shared launcher and take it with scripts/update_launcher.py:\n  "
                                   + "\n  ".join(problems[:20]))

    def test_every_file_of_the_copy_may_be_published(self):
        for name in self.update.on_disk():
            self.assertTrue(package.launcher_allowed(name), name)

    def test_release_scripts_are_the_shared_tools(self):
        # (a bundle console's game keeps no list of public files for the history check to hold each commit to)
        for script, tool in (("package.py", "recomp_package"), ("update_tools.py", "recomp_updates"),
                             ("check_release.py", "recomp_release_check"), ("check_history.py", "recomp_history"),
                             ("launcher_icon.py", "recomp_icon")):
            if package.BUNDLE and script == "check_history.py":
                continue
            text = (ROOT / "release" / script).read_text(encoding="utf-8")
            self.assertTrue(text.endswith(f'from shared_launcher import adopt\n\nadopt(__name__, "{tool}")\n'), script)
            self.assertLess(len(text.splitlines()), 15, script)
        # What games kept of their own launchers before it was shared, and the version 1 installer and Linux script.
        for name in ("release/LauncherWin.cpp", "release/LauncherView.cpp", "release/install_windows.ps1",
                     "release/launcher_linux.sh", "tests/shared_launcher_files.py", "tests/windows_install.ps1"):
            self.assertFalse((ROOT / name).exists(), name)


class SharedProfile(unittest.TestCase):
    """release/game.json: whole, and everything the packager writes from it builds."""

    def test_profile(self):
        profile = recomp_profile.check(json.loads((ROOT / recomp_profile.PROFILE).read_text(encoding="utf-8")))
        for name in profile["scripts"] + profile["linux_scripts"] + profile.get("documents", []):
            self.assertTrue((ROOT / name).is_file(), name)
        self.assertEqual(package.WINDOWS_EXE, f"{profile['files']}-Windows-x64.exe")
        self.assertEqual(package.LINUX_LAUNCHER, profile["id"])
        console = recomp_profile.console(profile)
        template = console.get("support_files", {}).get(console["keys_template"], console["keys_template"])
        self.assertTrue((ROOT / template).is_file(), template)
        for name in console.get("support_files", {}).values():
            self.assertTrue((ROOT / name).is_file(), name)

    def test_headers(self):
        for write in (recomp_profile.header, recomp_profile.linux_header, recomp_profile.settings_header,
                      recomp_profile.commands_header):
            text = write().decode("utf-8")
            self.assertNotIn("@@", text, write.__name__)
            self.assertIn("#pragma once", text, write.__name__)

    def test_settings(self):
        table = recomp_profile.settings()
        names = [s["name"] for s in table]
        self.assertEqual(len(names), len(set(names)))
        places = [(s["page"], s["slot"]) for s in table]
        self.assertEqual(len(places), len(set(places)), "two settings at one place")
        # The game's own settings follow the console's, on their pages, as their profile names them.
        for option in GAME["options"]:
            (setting,) = [s for s in table if s["name"] == option["name"]]
            self.assertEqual(setting["default"], option["default"])
            self.assertEqual([c["value"] for c in setting["choices"]], [value for value, _ in option["choices"]])


class SharedRecompLauncher(unittest.TestCase):
    """recomplauncher.json, as RecompLauncher reads it, against what the launchers do."""

    @classmethod
    def setUpClass(cls):
        cls.profile = manifest()
        cls.console = recomp_profile.console()

    def test_programs_and_steps(self):
        self.assertEqual(self.profile["format"], 1)
        programs = [package.WINDOWS_EXE, package.LINUX_LAUNCHER]
        self.assertEqual(self.profile["start"], {"program": programs, "args": ["--play"]})
        prepare = self.profile["prepare"]
        self.assertEqual(prepare["program"], programs)
        discs = [d["name"] for d in recomp_profile.discs(GAME)]
        self.assertEqual([i["id"] for i in self.profile["inputs"]], discs)
        self.assertEqual(prepare["args"], ["--prepare-content"] + [f"--{name}={{input:{name}}}" for name in discs])
        self.assertIs(prepare["keeps_copy"], True)
        for step in ("start", "prepare"):
            self.assertEqual(check_release.first_program(self.profile[step]["program"], "windows"), package.WINDOWS_EXE)
            self.assertEqual(check_release.first_program(self.profile[step]["program"], "linux"), package.LINUX_LAUNCHER)

    def test_done_names_what_both_launchers_find_ready(self):
        # One list serves both systems: the marker both write last and the files both look for.
        region = recomp_profile._template_text(self.console["region"], GAME, "region")
        prefix = rf"^\{{data\}}/Installations/[0-9a-f]{{16}}/{region}/"
        done = self.profile["prepare"]["done"]
        for path in done:
            self.assertRegex(path, prefix)
        ready = self.console["ready"]
        both = [recomp_profile._template_text(f, GAME, "ready") for f in ready["windows"] if f in ready["linux"]]
        kept = recomp_profile._template_text(self.console["done_kept"], GAME, "done_kept")
        self.assertIn(kept, both)
        self.assertEqual([path.split(f"/{region}/", 1)[1] for path in done], ["ready", kept])
        self.assertEqual(self.profile["prepare"]["done"], package.done_paths(self.profile["prepare"]["done"][0].split("/")[2]))

    def test_folders_and_saves_are_the_players_files(self):
        player = {recomp_profile._template_text(name, GAME, "player_files") for name in self.console["player_files"]}
        self.assertEqual(self.profile["folders"]["game"], [{"path": "{data}/Installations"}])
        self.assertEqual(self.profile["folders"]["logs"], [{"path": "{data}/logs"}])
        for entry in self.profile["folders"]["saves"]:
            self.assertIn(entry["path"].split("/")[1], player, entry)
        for path in self.profile["saves"]:
            self.assertTrue(path.startswith("{data}/"), path)
            self.assertIn(path.split("/")[1], player, path)

    def test_every_setting_is_a_play_option(self):
        options = play_options()
        names = {s["name"] for s in recomp_profile.settings()}
        for setting in self.profile["settings"]:
            self.assertEqual(setting.get("in", "args"), "args", setting["id"])
            self.assertIn(setting["id"], names)
            self.assertEqual(setting["choices"][0]["args"], [], f"{setting['id']}: the first choice is the launcher's own")
            for choice in setting["choices"][1:]:
                for arg in choice["args"]:
                    self.assertIn(arg, options, f"{setting['id']}: {choice['label']}")
                    self.assertEqual(options[arg][0], setting["id"], arg)


class SharedPackages(unittest.TestCase):
    """What the launchers carry and unpack: the build's source, the setup workers, the documents and notices."""

    @classmethod
    def setUpClass(cls):
        cls.source = package.game_source(ROOT, worktree=True)
        cls.build, cls.version = package.release_version(cls.source)
        cls.icon = package.launcher_art(None)[0][0]
        cls.zip = None
        if package.BUNDLE:  # (made by the game's source_bundle from the working tree, and checked as the packager does)
            with tempfile.TemporaryDirectory() as tmp:
                cls.zip = package.source_zip(tmp)
        cls.payload, cls.revision = package.support_payload(cls.source, cls.version, cls.icon, cls.zip)
        cls.linux = package.linux_payload(cls.source, cls.version, cls.icon, cls.zip)

    def test_only_text_and_the_icon(self):
        icon = f"{package.TRANSLATOR}/assets/icon.ico"
        for payload in (self.payload, self.linux):
            if package.BUNDLE:
                self.assertEqual(payload["source.zip"], self.zip)
                payload = {name: data for name, data in payload.items() if name != "source.zip"}
            else:
                self.assertEqual(payload[icon], self.icon)
            for name, data in payload.items():
                self.assertFalse(package.PRIVATE_PARTS.intersection(Path(name).parts), name)
                self.assertLess(len(data), 2_000_000, name)
                if name == icon:
                    continue
                self.assertNotIn(Path(name).suffix.lower(), package.PRIVATE_SUFFIXES, name)
                self.assertNotIn(b"\0", data, name)
                self.assertNotIn(b"\r\n", data, name)
                data.decode("utf-8")
            self.assertLess(sum(map(len, payload.values())), 12_000_000)

    def test_has_what_setup_runs(self):
        documents = ("README.md", "THIRD_PARTY.md", "LICENSE", f"release/notes-{self.version}.md", *GAME.get("documents", []))
        translator = [f"{package.TRANSLATOR}/{name}" for name in ("CMakeLists.txt", "LICENSE", "scripts/port.sh",
                                                                   "scripts/setup.sh")]
        if package.BUNDLE:
            translator = ["source.zip", *package.CONSOLE["support_files"]]
            for name in package.SCRIPTS:
                self.assertIn(name, self.payload)
            for name in (*documents, *translator):
                self.assertIn(name, self.payload)
                self.assertIn(name, self.linux)
            for name in package.LINUX_SCRIPTS:
                self.assertIn(name, self.linux)
            return
        for name in (*package.SCRIPTS, *documents, *translator):
            self.assertIn(name, self.payload)
            self.assertIn(name, self.linux)
        for name in package.LINUX_SCRIPTS:
            self.assertIn(name, self.linux)
        self.assertTrue([name for name in self.payload if name.startswith("Notices/")])

    def test_documents_and_the_launcher_do_not_rename_the_build_folder(self):
        if package.BUNDLE:
            # The build folder is named by source.zip, which holds none of the launcher, its release scripts or the tests.
            self.assertEqual(self.revision, package.sha(self.zip))
            bundle = package.bundle_module()
            for name in self.source:
                if (name.startswith((package.LAUNCHER_VENDOR + "/", "release/", "tests/", "scripts/update_launcher.py"))
                        or name in (package.LAUNCHER_VENDOR + ".txt", "recomplauncher.json", "README.md")):
                    self.assertFalse(bundle.built(name), f"{name} would rename the build folder")
            with zipfile.ZipFile(io.BytesIO(self.zip)) as archive:
                for name in archive.namelist():
                    self.assertFalse(name.startswith((package.LAUNCHER_VENDOR + "/", "release/", "tests/")), name)
            return
        runtime = package.runtime_files(self.source, self.icon)
        self.assertEqual(package.runtime_revision(runtime), self.revision)
        self.assertFalse([name for name in runtime if name.endswith(".md")])
        changed = dict(self.source, **{name: self.source[name] + b"\n" for name in self.source
                                       if name.startswith(package.LAUNCHER_VENDOR + "/") or name in package.LINUX_SCRIPTS
                                       or name.endswith(".md")})
        self.assertEqual(package.runtime_revision(package.runtime_files(changed, self.icon)), self.revision)
        script = package.SCRIPTS[0]
        changed = dict(self.source, **{script: self.source[script] + b"\n"})
        self.assertNotEqual(package.runtime_revision(package.runtime_files(changed, self.icon)), self.revision)

    def test_manifest_names_this_runtime(self):
        package.check_profile(json.loads(self.source["recomplauncher.json"]), self.revision)

    def test_every_vendored_file_is_build_source(self):
        records = (package.VENDORED + ".txt", package.LAUNCHER_VENDOR + ".txt")
        vendored = [name for name in self.source if name.startswith("src/") and name not in records]
        for name in vendored:
            if package.BUNDLE and not name.startswith(package.LAUNCHER_VENDOR + "/"):
                continue  # (the game's own source)
            if name.startswith(package.LAUNCHER_VENDOR + "/"):
                self.assertTrue(package.launcher_allowed(name[len(package.LAUNCHER_VENDOR) + 1:]), name)
            else:
                self.assertTrue(name.startswith(package.VENDORED + "/") and package.allowed(name[len(package.VENDORED) + 1:]),
                                name)

    def test_windows_launcher_check(self):
        with self.assertRaisesRegex(ValueError, "Windows executable"):
            package.check_windows_launcher(b"not a program")
        console = bytearray(windows_exe())
        struct.pack_into("<H", console, 156, 3)
        with self.assertRaisesRegex(ValueError, "GUI launcher"):
            package.check_windows_launcher(bytes(console))
        package.check_windows_launcher(windows_exe())

    def test_linux_launcher_check(self):
        package.check_linux_launcher(linux_program())
        with self.assertRaisesRegex(ValueError, "its support files lack"):
            package.check_linux_launcher(linux_program(["README.md"]))


class SharedLinuxArchive(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.source = package.game_source(ROOT, worktree=True)
        cls.version = package.release_version(cls.source)[1]
        cls.files = package.linux_files(cls.source, cls.version, linux_program(), b"notices")

    def test_what_it_holds(self):
        self.assertEqual(self.files[package.LINUX_LAUNCHER][1], 0o755)
        self.assertEqual(self.files["recomplauncher.json"][0], self.source["recomplauncher.json"])
        for name in check_release.LINUX_FILES + ("recomplauncher.json",):
            self.assertIn(name, self.files)
        for name in self.files:
            self.assertNotIn(Path(name).suffix.lower(), package.PRIVATE_SUFFIXES, name)

    def test_archive_is_the_same_bytes_each_time(self):
        with tempfile.TemporaryDirectory() as tmp:
            first, second = Path(tmp) / "a.tar.gz", Path(tmp) / "b.tar.gz"
            package.write_tarball(first, package.LINUX_DIR, self.files)
            package.write_tarball(second, package.LINUX_DIR, self.files)
            self.assertEqual(first.read_bytes(), second.read_bytes())
            with tarfile.open(first) as archive:
                self.assertEqual(archive.getmember(f"{package.LINUX_DIR}/{package.LINUX_LAUNCHER}").mode, 0o755)
                self.assertTrue(all(m.name == package.LINUX_DIR or m.name.startswith(package.LINUX_DIR + "/")
                                    for m in archive.getmembers()))
            with self.assertRaises(FileExistsError):
                package.write_tarball(first, package.LINUX_DIR, self.files)


@unittest.skipIf(package.BUNDLE, "a bundle console's source is what its source_bundle takes: no list of public files")
class SharedReleaseBoundary(unittest.TestCase):
    """approved_source and the history check on a made-up repository."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name).resolve()
        (self.root / "release").mkdir()
        self.code = b"print('fixture')\n"
        (self.root / "main.py").write_bytes(self.code)
        self.listing = self.root / package.MANIFEST
        self.pin("main.py", self.code)

    def pin(self, name, data):
        self.listing.write_bytes(f"{hashlib.sha256(data).hexdigest()}  {name}\n".encode("ascii"))

    def git(self, *args):
        subprocess.run(["git", "-C", self.root, *args], check=True, capture_output=True)

    def test_private_files_never_enter_archive(self):
        for name in ("own-disc.iso", "secret.cpp", "card.ps2", "save.bkr"):
            (self.root / name).write_text("synthetic private data")
        archive = self.root / "candidate.zip"
        package.write_archive(archive, "Source", package.approved_source(self.root))
        with zipfile.ZipFile(archive) as result:
            self.assertEqual(set(result.namelist()), {"Source/main.py", "Source/" + package.MANIFEST})
            self.assertEqual(result.read("Source/main.py"), self.code)

    def test_changed_data_disguised_binary_and_links_fail(self):
        path = self.root / "main.py"
        path.write_text("changed")
        with self.assertRaisesRegex(ValueError, "digest"):
            package.approved_source(self.root)
        data = b"fake\0payload"
        path.write_bytes(data)
        self.pin("main.py", data)
        with self.assertRaisesRegex(ValueError, "Binary"):
            package.approved_source(self.root)
        path.rename(self.root / "original")
        try:
            path.symlink_to("original")
        except OSError as exc:
            if getattr(exc, "winerror", None) == 1314:
                return  # Windows can reserve symbolic links for Developer Mode.
            raise
        with self.assertRaisesRegex(ValueError, "regular"):
            package.approved_source(self.root)

    def test_private_names_and_traversal_fail(self):
        game = GAME["game_dir"]
        for name in ("secret.iso", "assets.dat", "../main.py", "build/a.cpp", ".git/config.py",
                     f"{package.VENDORED}/{game}/entries.txt", f"{package.VENDORED}/generated/a.cpp",
                     "src/other/a.cpp", "release//main.py"):
            self.pin(name, b"fixture")
            with self.subTest(name=name), self.assertRaisesRegex(ValueError, "Disallowed"):
                package.approved_source(self.root)

    def test_git_reads_only_named_blobs_at_one_commit(self):
        self.git("init", "-q")
        self.git("add", "main.py", package.MANIFEST)
        self.git("-c", "user.name=Fixture", "-c", "user.email=fixture@localhost", "commit", "-qm", "fixture")
        (self.root / "main.py").write_text("uncommitted changes")
        (self.root / "secret.iso").write_text("synthetic private file")
        self.git("add", "main.py", "secret.iso")
        self.assertEqual(package.approved_source(self.root), {"main.py": self.code, package.MANIFEST: self.listing.read_bytes()})

    def test_history_finds_a_deleted_file_on_another_branch(self):
        self.git("init", "-qb", "main")
        self.git("config", "user.name", "Fixture")
        self.git("config", "user.email", "fixture@localhost")
        self.git("add", "main.py", package.MANIFEST)
        self.git("commit", "-qm", "reviewed source")
        self.assertEqual(check_history(self.root), 1)
        self.git("checkout", "-qb", "other")
        (self.root / "fake-disc.iso").write_text("synthetic fixture")
        self.git("add", "fake-disc.iso")
        self.git("commit", "-qm", "fixture extra")
        self.git("rm", "fake-disc.iso")
        self.git("commit", "-qm", "remove extra")
        self.git("checkout", "-q", "main")
        with self.assertRaisesRegex(ValueError, "fake-disc.iso"):
            check_history(self.root)


VERSION = "9.8.7"


def catalogs():
    """release/launcher-catalogs.json, or {} for a game that records no catalog entries (as check_release.py reads it)."""
    path = ROOT / "release/launcher-catalogs.json"
    return json.loads(path.read_text(encoding="utf-8")) if path.is_file() else {}


class SharedReleaseFolders(unittest.TestCase):
    """The release check (release/check_release.py) on made-up release folders like the packager's."""

    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.folder = Path(self.tmp.name)
        self.profile = (ROOT / "recomplauncher.json").read_bytes()
        self.catalogs = catalogs()
        self.names = package.package_names(VERSION)

    def linux_files(self, profile=None, launcher_mode=0o755):
        files = {name: (b"x", 0o644) for name in check_release.LINUX_FILES}
        files[package.LINUX_LAUNCHER] = (linux_program(), launcher_mode)
        files["recomplauncher.json"] = (profile or self.profile, 0o644)
        return files

    @staticmethod
    def write_tar(path, files, compression):
        with tarfile.open(path, "w:" + compression) as archive:
            for name, (data, mode) in sorted(files.items()):
                info = tarfile.TarInfo(f"{package.LINUX_DIR}/{name}")
                info.size, info.mode = len(data), mode
                archive.addfile(info, io.BytesIO(data))

    def release(self, folder=None, linux=("tar.gz",), profile=None, launcher_mode=0o755, extra=(), sums=True):
        folder = folder or self.folder
        (folder / check_release.STANDALONE).write_bytes(windows_exe())
        with zipfile.ZipFile(folder / self.names["windows-x64"], "w") as archive:
            archive.writestr(package.WINDOWS_EXE, windows_exe())
            archive.writestr("recomplauncher.json", profile or self.profile)
        stem = self.names["linux-x64"].removesuffix(".tar.gz")
        for extension in linux:
            self.write_tar(folder / f"{stem}.{extension}", self.linux_files(profile, launcher_mode), extension.split(".")[1])
        for name in extra:
            (folder / name).write_bytes(b"extra")
        if sums:
            names = sorted(p.name for p in folder.iterdir())
            (folder / check_release.SUMS).write_text(
                "".join(f"{hashlib.sha256((folder / n).read_bytes()).hexdigest()}  {n}\n" for n in names), encoding="ascii")
        return folder

    def run_check(self, folder=None, platforms=None):
        return check_release.check(folder or self.folder, list(platforms or check_release.PLATFORMS), self.catalogs,
                                   VERSION)[0]

    def test_a_release_like_the_packagers_passes(self):
        self.assertEqual(self.run_check(self.release()), [])

    def test_linux_in_another_format_is_refused(self):
        problems = self.run_check(self.release(linux=("tar.xz",)))
        self.assertTrue(any("a linux-x64 package is a .tar.gz" in p for p in problems), problems)

    def test_a_missing_or_second_package_is_refused(self):
        problems = self.run_check(self.release(linux=()))
        self.assertTrue(any(p.startswith("no linux-x64 package") for p in problems), problems)
        with tempfile.TemporaryDirectory() as tmp:
            problems = self.run_check(self.release(Path(tmp), linux=("tar.gz", "tar.xz")))
            self.assertTrue(any("2 linux-x64 packages" in p for p in problems), problems)

    def test_a_linux_only_folder_passes_when_only_linux_is_asked_for(self):
        name = self.names["linux-x64"]
        self.write_tar(self.folder / name, self.linux_files(), "gz")
        (self.folder / check_release.SUMS).write_text(
            f"{hashlib.sha256((self.folder / name).read_bytes()).hexdigest()}  {name}\n", encoding="ascii")
        self.assertEqual(self.run_check(platforms=["linux-x64"]), [])
        self.assertTrue(any(p.startswith("no windows-x64 package") for p in self.run_check()))

    def test_an_archive_that_does_not_open_is_refused(self):
        self.release(sums=False)
        (self.folder / self.names["linux-x64"]).write_bytes(b"not an archive")
        self.assertTrue(any("not a valid tar.gz archive" in p for p in self.run_check()))

    def test_a_launcher_that_is_not_executable_or_not_a_program_is_refused(self):
        problems = self.run_check(self.release(launcher_mode=0o644))
        self.assertTrue(any(f"{package.LINUX_LAUNCHER} is not executable" in p for p in problems), problems)

    def test_a_manifest_without_a_linux_program_is_refused(self):
        profile = json.loads(self.profile)
        for step in ("start", "prepare"):
            profile[step]["program"] = [package.WINDOWS_EXE]
        problems = self.run_check(self.release(profile=json.dumps(profile).encode()))
        self.assertTrue(any("start.program names no program for linux" in p for p in problems), problems)
        self.assertTrue(any("prepare.program names no program for linux" in p for p in problems), problems)

    def test_checksums_unknown_files_and_versions(self):
        self.release()
        zip_path = self.folder / self.names["windows-x64"]
        zip_path.write_bytes(zip_path.read_bytes() + b"\0")
        self.assertTrue(any("SHA-256 differs" in p for p in self.run_check()))
        with tempfile.TemporaryDirectory() as tmp:
            other = self.names["linux-x64"].replace(f"v{VERSION}", "v1.0.0").replace("x64", "arm64")
            problems = self.run_check(self.release(Path(tmp), extra=("notes.txt", other)))
            self.assertTrue(any(p.startswith("notes.txt: not one of") for p in problems), problems)
            self.assertTrue(any("carries version 1.0.0" in p for p in problems), problems)
            self.assertTrue(any("Linux-arm64 is not a system" in p for p in problems), problems)

    def test_the_update_feed_must_name_this_releases_launcher(self):
        self.release()
        feed = ('<rss xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle"><channel><item><enclosure '
                f'url="https://example.com/v1.0.0/{check_release.STANDALONE}" length="1" sparkle:shortVersionString="1.0.0"/>'
                '</item></channel></rss>')
        (self.folder / check_release.FEED).write_text(feed, encoding="utf-8")
        problems = self.run_check()
        self.assertTrue(any(f"not v{VERSION}'s" in p for p in problems), problems)
        self.assertTrue(any("is for version 1.0.0" in p for p in problems), problems)

    def test_the_catalog_patterns_pick_the_packagers_names(self):
        for platform, selector in self.catalogs.get("recomplauncher", {}).get("assets", {}).items():
            self.assertEqual([n for n in self.names.values() if check_release.wild(selector["pattern"], n)],
                             [self.names[platform]])
        for platform, name in self.names.items():
            self.assertEqual(check_release.infer_platform(name), (check_release.PLATFORMS[platform]["os"], "x64"), name)
            self.assertRegex(name, check_release.PACKAGE)
        self.assertEqual(check_release.infer_platform(package.WINDOWS_EXE), ("windows", "x64"))


class SharedUpdates(unittest.TestCase):
    """The launcher's update channel and the feed a release signs."""

    def test_production_and_offline_channels(self):
        key = base64.b64encode(bytes(range(32))).decode()
        self.assertEqual(update_tools.channel(None, ""), "")
        self.assertEqual(update_tools.channel(None, key), update_tools.OFFICIAL_FEED)
        self.assertEqual(update_tools.OFFICIAL_FEED,
                         f"https://github.com/{package.REPOSITORY}/releases/latest/download/appcast.xml")
        loopback = "http://127.0.0.1:8011/appcast.xml"
        self.assertEqual(update_tools.channel(loopback, key), loopback)
        for url, signing_key in [(loopback, ""), (None, "badkey"), ("", key), ("http://example.com/appcast.xml", key),
                                 ("https://user:pass@example.com/channel", key), ("https://example.com:invalid/channel", key)]:
            with self.subTest(url=url), self.assertRaises(ValueError):
                update_tools.channel(url, signing_key)

    def test_official_key_is_an_ed25519_public_key(self):
        self.assertEqual(len(base64.b64decode(update_tools.official_key(), validate=True)), 32)

    def test_feed_names_the_release_and_its_notes(self):
        build, version = (ROOT / "release/version.txt").read_text(encoding="ascii").split()
        self.assertGreater(int(build), 0)
        notes = (ROOT / f"release/notes-{version}.md").read_text(encoding="utf-8")
        signature = base64.b64encode(bytes(64)).decode()
        item = ET.fromstring(update_tools.appcast(build, version, 1234, signature, notes)).find("channel/item")
        self.assertEqual(item.find(SPARKLE + "version").text, build)
        self.assertEqual(item.find(SPARKLE + "shortVersionString").text, version)
        enclosure = item.find("enclosure")
        self.assertEqual(enclosure.get("url"),
                         f"https://github.com/{package.REPOSITORY}/releases/download/v{version}/{package.WINDOWS_EXE}")
        self.assertEqual((enclosure.get("length"), enclosure.get(SPARKLE + "edSignature"), enclosure.get(SPARKLE + "os")),
                         ("1234", signature, "windows-x64"))
        description = item.find("description").text
        self.assertNotIn("](", description)
        self.assertNotIn("**", description)
