#!/usr/bin/env python3
"""Build the standalone Windows launcher, the RecompLauncher ZIP and the Linux archive from reviewed source.

The Linux program is cross-compiled with clang (LLVM-MinGW's on Windows, the system's on Linux) against the pinned Linux
build-tool pack's system root and SDL 3, with Dear ImGui and the Inter typeface, all fetched once and checked by their
SHA-256 (--tool-cache).

The shared launcher's packager: a game's release/package.py runs it with the game's profile, release/game.json
(recomp_profile.use comes first)."""
import argparse
import gzip
import hashlib
import io
import json
import os
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import struct
import subprocess
import sys
import tarfile
import tempfile
import urllib.request
import zipfile
import recomp_icon as launcher_icon
import recomp_profile
import recomp_updates as update_tools

GAME = recomp_profile.game()
ROOT = recomp_profile.root()
MANIFEST = "release/public-files.sha256"
APP = GAME["app"]
WINDOWS_EXE = recomp_profile.windows_exe(GAME)
LINUX_DIR = GAME["files"]
LINUX_LAUNCHER = GAME["id"]
REPOSITORY = GAME["repository"]
SERIAL = GAME["serial"]
TRANSLATOR = "ps2-native-recomp"
VENDORED = "src/" + TRANSLATOR
CONSOLE = recomp_profile.console(GAME)
# A console whose game is built from a source ZIP the game's own script makes (release/source_bundle.py: its frameworks
# and its title's files), not from a copy of the translator: the build's folder name is that ZIP's digest.
BUNDLE = CONSOLE["source"] == "bundle"
# The shared launcher, a copy of one commit of desmou/recomp-launcher (scripts/update_launcher.py).
LAUNCHER_VENDOR = recomp_profile.VENDOR
MODES = {"100644": 0o644, "100755": 0o755}

# The launcher's own sources: the shared launcher's windows folder and the core both systems' launchers share. The
# packager writes game.h, game_settings.h, game_commands.h and channel.h beside them.
LAUNCHER = ("LauncherWin.cpp", "LauncherView.cpp", "LauncherView.h", "WindowsBundle.cpp", "WindowsBundle.h",
            "WindowsInstall.cpp", "WindowsInstall.h", "WindowsUpdates.cpp", "WindowsUpdates.h")
CORE = ("build", "command", "disc", "layout", "move", "settings", "toml", "zip")
CORE_FILES = tuple(f"{name}.{kind}" for name in CORE for kind in ("cpp", "h")) + ("system_windows.cpp",)
# The Linux program's own sources (linux/), on the same core; the packager writes game_linux.h, game_settings.h,
# game_commands.h, channel.h and linux_assets.h beside them.
LINUX_SOURCES = ("LauncherLinux.cpp", "LinuxView.cpp", "LinuxView.h", "LinuxBundle.cpp", "LinuxBundle.h")
LINUX_CORE_FILES = tuple(f"{name}.{kind}" for name in CORE for kind in ("cpp", "h")) + ("system_posix.cpp",)
# What the Linux program is made with: the Linux build-tool pack (its system root, SDL 3, clang's files for Linux), Dear
# ImGui and the Inter typeface, each pinned by its SHA-256.
LINUX_PACK = ("https://github.com/TechnicallyComputers/retcomm-toolchains/releases/download/v1.0.14/cmake-clang-v1-linux-x64.zip",
              "597c8d343a3cf02ba6f6b2ae7cf6fe2fef125dde8feff62a144e8dd3da3d484e")
IMGUI = ("https://github.com/ocornut/imgui/archive/refs/tags/v1.92.9b.tar.gz",
         "21d8a0a565e85dce943e375db00812c2f3f0ab21f3f0f7964e364a63422d7f99", "imgui-1.92.9b/")
INTER = ("https://github.com/rsms/inter/releases/download/v4.1/Inter-4.1.zip",
         "9883fdd4a49d4fb66bd8177ba6625ef9a64aa45899767dde3d36aa425756b11e")
# After the program: the support ZIP, its size (8 bytes, little-endian) and this mark (LinuxBundle.cpp reads them back).
LINUX_TAIL = b"RLAUNCH2"
# The oldest glibc the program may ask for (Ubuntu 22.04's).
LINUX_GLIBC = (2, 35)
# The setup worker and the game's inputs (the profile's scripts): build_game.sh checks the disc again and passes the
# game's own inputs to the translator on both systems. The Windows build's folder name (runtime_revision) is made from them.
SCRIPTS = tuple(GAME["scripts"])
# The Linux setup worker, which only the Linux archive carries: the Windows build's folder name does not change with it.
LINUX_SCRIPTS = tuple(GAME["linux_scripts"])
# What the build on the player's PC needs from ps2-native-recomp: its build files, the translator, the runtime, the
# window program, the scripts and the test sources CMakeLists.txt names. Only text of these kinds is taken, so a disc
# image, anything read from one, a build folder or generated code can never enter the source or the launcher.
TRANSLATOR_FILES = ("CMakeLists.txt", "LICENSE")
TRANSLATOR_FOLDERS = {
    "cmake": {".cmake", ".txt"},
    "recomp": {".cpp", ".hpp", ".h", ".inc"},
    "runtime": {".cpp", ".hpp", ".h", ".inc", ".wgsl"},
    "host": {".cpp", ".hpp", ".h", ".inc", ".rc"},
    "scripts": {".sh", ".py", ".awk", ".ps1"},
    "tests": {".cpp", ".hpp", ".h"},
}
TEXT_NAMES = {"LICENSE", "NOTICE"}
PRIVATE_PARTS = {"build", "games", "generated", "third_party", "downloads", "tools", "work", "dist", "__pycache__",
                 "extract", "captures", "private", "AGENTS.md", "CLAUDE.md", "GOAL.md", "VALIDATION.md", "PROGRESS.md", "DEVELOPMENT.md"}
PRIVATE_SUFFIXES = {".iso", ".chd", ".cso", ".bin", ".cue", ".img", ".elf", ".ps2", ".state", ".exe", ".dll", ".a", ".o",
                    ".obj", ".zip", ".7z", ".png", ".jpg", ".wav", ".pss", ".afs"}
# Public files outside src/ that are not .md, .py, .cpp, .h or .txt.
PUBLIC_NAMES = {"recomplauncher.json", ".github/workflows/community.yml", "release/launcher-catalogs.json",
                recomp_profile.PROFILE, *SCRIPTS, *LINUX_SCRIPTS,
                # where each game kept its own copy of the launcher before it was shared: its history holds them
                "release/install_windows.ps1", "release/launcher_linux.sh", "tests/windows_install.ps1"}
# What the copy of the shared launcher may hold: its sources, templates, tools and tests, as text.
LAUNCHER_FOLDERS = {"windows", "linux", "core", "consoles", "docs", "tools", "tests"}
LAUNCHER_KINDS = {".cpp", ".h", ".py", ".ps1", ".sh", ".md", ".txt", ".json"}
# The compiler of the launcher itself. The game is compiled on the player's PC with the tools scripts/portable.ps1 names.
LLVM_MINGW = ("https://github.com/mstorsjo/llvm-mingw/releases/download/20261117/llvm-mingw-20261117-ucrt-x86_64.zip",
              "4d002e330a0f703625aa5ccbc37e96f8f824413e163bfc7336774aabd2c3a412")


def sha(data):
    return hashlib.sha256(data).hexdigest()


def text(path, name):
    """A source file as UTF-8 text with LF line ends, whatever the checkout made of them."""
    if not path.is_file() or path.is_symlink():
        raise ValueError(f"Expected a regular source file: {name}")
    data = path.read_bytes()
    if b"\x00" in data:
        raise ValueError(f"Binary data in a source file: {name}")
    try:
        data.decode("utf-8")
    except UnicodeDecodeError as exc:
        raise ValueError(f"Not UTF-8 text: {name}") from exc
    return data.replace(b"\r\n", b"\n")


def allowed(name):
    """Whether a path below ps2-native-recomp is part of what the player's build needs."""
    path = PurePosixPath(name)
    if (path.is_absolute() or ".." in path.parts or not path.parts or PRIVATE_PARTS.intersection(path.parts)
            or any(part.startswith(".") for part in path.parts) or path.suffix.lower() in PRIVATE_SUFFIXES):
        return False
    if len(path.parts) == 1:
        return name in TRANSLATOR_FILES
    kinds = TRANSLATOR_FOLDERS.get(path.parts[0])
    return kinds is not None and (path.suffix in kinds or path.name in TEXT_NAMES)


def launcher_allowed(name):
    """Whether a path below the shared launcher's repository belongs in a game's copy of it."""
    path = PurePosixPath(name)
    if (path.is_absolute() or ".." in path.parts or not path.parts or str(path) != name
            or any(part.startswith(".") or part == "__pycache__" for part in path.parts)):
        return False
    if len(path.parts) == 1:
        return name in {"README.md", "LICENSE"}
    return path.parts[0] in LAUNCHER_FOLDERS and path.suffix in LAUNCHER_KINDS


def public(name):
    """Whether a path may be part of the public source."""
    path = PurePosixPath(name)
    if (path.is_absolute() or str(path) != name or ".." in path.parts or not path.parts or name == MANIFEST
            or any(p.startswith(".") and p not in {".github", ".gitignore", ".gitattributes"} for p in path.parts)):
        return False
    if name.startswith(VENDORED + "/"):
        return allowed(name[len(VENDORED) + 1:])
    if name.startswith(LAUNCHER_VENDOR + "/"):
        return launcher_allowed(name[len(LAUNCHER_VENDOR) + 1:])
    # which version of the fork src/ps2-native-recomp is (scripts/update_runtime.py), and of the shared launcher
    # src/recomp-launcher (scripts/update_launcher.py)
    if name in (VENDORED + ".txt", LAUNCHER_VENDOR + ".txt"):
        return True
    if PRIVATE_PARTS.intersection(path.parts) or path.suffix.lower() in PRIVATE_SUFFIXES or path.parts[0] == "src":
        return False
    return (path.suffix in {".md", ".py", ".cpp", ".h", ".txt"} or path.name in {"LICENSE", ".gitignore", ".gitattributes"}
            or name in PUBLIC_NAMES)


def manifest_entries(data):
    entries = {}
    for row in data.decode("ascii").splitlines():
        match = re.fullmatch(r"([0-9a-f]{64})  ([a-zA-Z0-9._/-]+)", row)
        if not match:
            raise ValueError("Invalid line in release manifest")
        digest, name = match.groups()
        if name in entries or not public(name):
            raise ValueError(f"Disallowed release path: {name}")
        entries[name] = digest
    if not entries:
        raise ValueError("Empty release manifest")
    return entries


def approved_source(root, worktree=False):
    # A maintainer checkout exports immutable Git blobs. A source ZIP can
    # rebuild itself using the same list of reviewed paths and digests.
    if (root / ".git").exists() and not worktree:
        def git(*args):
            return subprocess.check_output(["git", "-C", root, *args])
        rev = git("rev-parse", "--verify", "HEAD^{commit}").decode().strip()
        tree = {}
        for record in git("ls-tree", "-rz", "--full-tree", rev).split(b"\0"):
            if record:
                meta, raw_name = record.split(b"\t", 1)
                mode, kind, oid = meta.decode().split()
                tree[os.fsdecode(raw_name)] = (mode, kind, oid)

        def read(name):
            if name not in tree:
                raise ValueError(f"Missing committed release file: {name}")
            mode, kind, oid = tree[name]
            if mode not in MODES or kind != "blob":
                raise ValueError(f"Expected a regular committed file: {name}")
            return git("cat-file", "blob", oid)
    else:
        def read(name):
            path = root / name
            if path.resolve() != path or not path.is_file():
                raise ValueError(f"Expected a regular source file: {name}")
            return path.read_bytes()

    listing = read(MANIFEST)
    source = {}
    for name, expected in manifest_entries(listing).items():
        data = read(name)
        if sha(data) != expected:
            raise ValueError(f"Review the contents and update the release digest for {name}")
        data.decode("utf-8")
        if b"\x00" in data or b"\r\n" in data:
            raise ValueError(f"Binary data or CRLF line ends in public source: {name}")
        source[name] = data
    source[MANIFEST] = listing
    return source


def write_manifest(root):
    """List every file Git would publish, with its digest. Anything that is not public source stops the run. In an
    unpacked source archive, which has no Git, the files of its top folder and of its source folders are listed."""
    if (root / ".git").exists():
        listing = subprocess.check_output(["git", "-C", root, "ls-files", "-z", "--cached", "--others", "--exclude-standard"])
        names = [os.fsdecode(n) for n in listing.split(b"\0") if n]
    else:
        names = [p.name for p in root.iterdir() if p.is_file() and public(p.name)]
        for parent in (".github", "src", "scripts", "release", "tests"):
            for path in (root / parent).rglob("*"):
                relative = path.relative_to(root).as_posix()
                if path.is_file() and "__pycache__" not in path.parts and relative != MANIFEST:
                    names.append(relative)
    rows = []
    for name in sorted(names):
        if name == MANIFEST or not (root / name).exists():
            continue
        if not public(name):
            raise ValueError(f"Not public source: {name}. Remove it or add it to .gitignore.")
        data = (root / name).read_bytes()
        if b"\x00" in data or b"\r\n" in data:
            raise ValueError(f"Binary data or CRLF line ends: {name}")
        data.decode("utf-8")
        rows.append(f"{sha(data)}  {name}\n")
    (root / MANIFEST).write_bytes("".join(rows).encode("ascii"))
    return len(rows)


def import_translator(root, clone):
    """Copy the build's part of a ps2-native-recomp working tree into src/, replacing what is there."""
    if not (clone / "scripts/port.sh").is_file():
        raise ValueError(f"Not a {TRANSLATOR} tree: {clone}")
    files = {}
    for path in sorted(clone.rglob("*")):
        name = path.relative_to(clone).as_posix()
        if path.is_file() and allowed(name):
            files[name] = text(path, name)
    target = root / VENDORED
    if target.exists():
        shutil.rmtree(target)
    for name, data in files.items():
        (target / name).parent.mkdir(parents=True, exist_ok=True)
        (target / name).write_bytes(data)
    return len(files)


CONTROLS_MANIFEST = """<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <dependency>
    <dependentAssembly>
      <assemblyIdentity type="win32" name="Microsoft.Windows.Common-Controls" version="6.0.0.0"
                        processorArchitecture="*" publicKeyToken="6595b64144ccf1df" language="*"/>
    </dependentAssembly>
  </dependency>
</assembly>
"""


# Resource 1, which Windows applies to the whole launcher, for a console whose launchers were made with it
# (windows_manifest "window"): their controls are Common Controls 6's, the DPI awareness and the UTF-8 code page are
# declared. A console's "dialog" launchers have none: their window keeps the controls it was made with.
WINDOW_MANIFEST = """<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <assemblyIdentity type="win32" name="{name}.Launcher" version="1.0.0.0" processorArchitecture="amd64"/>
  <trustInfo xmlns="urn:schemas-microsoft-com:asm.v3">
    <security><requestedPrivileges><requestedExecutionLevel level="asInvoker" uiAccess="false"/></requestedPrivileges></security>
  </trustInfo>
  <application xmlns="urn:schemas-microsoft-com:asm.v3">
    <windowsSettings>
      <dpiAwareness xmlns="http://schemas.microsoft.com/SMI/2016/WindowsSettings">PerMonitorV2</dpiAwareness>
      <activeCodePage xmlns="http://schemas.microsoft.com/SMI/2019/WindowsSettings">UTF-8</activeCodePage>
    </windowsSettings>
  </application>
  <dependency><dependentAssembly>
    <assemblyIdentity type="win32" name="Microsoft.Windows.Common-Controls" version="6.0.0.0"
                      processorArchitecture="*" publicKeyToken="6595b64144ccf1df" language="*"/>
  </dependentAssembly></dependency>
</assembly>
"""


def window_manifest():
    """The launcher's resource 1, or None (the console's windows_manifest); named after the game's repository."""
    if CONSOLE["windows_manifest"] != "window":
        return None
    return WINDOW_MANIFEST.format(name=REPOSITORY.rsplit("/", 1)[1])


def release_version(source):
    match = re.fullmatch(r"([1-9][0-9]{0,8}) ([0-9]+\.[0-9]+\.[0-9]+)\n?", source["release/version.txt"].decode())
    if not match:
        raise ValueError("Expected an increasing build number and a three-part display version.")
    return int(match[1]), match[2]


_bundle = None


def bundle_module():
    """The game's release/source_bundle.py (the profile's source_bundle), which makes source.zip: collect() and
    write_zip(entries, path), with FRAMEWORKS, dirty(repo), title_dirty(), built(path), REFUSED_SUFFIXES and
    REFUSED_PARTS."""
    global _bundle
    if _bundle is None:
        import importlib.util
        spec = importlib.util.spec_from_file_location("source_bundle", ROOT / GAME["source_bundle"])
        _bundle = importlib.util.module_from_spec(spec)
        sys.modules["source_bundle"] = _bundle
        spec.loader.exec_module(_bundle)
    return _bundle


def check_bundle(zip_path, entries, bundle):
    """source.zip lists every file with its digest, and holds only what the game's source_bundle allows."""
    with zipfile.ZipFile(zip_path) as z:
        names = sorted(n for n in z.namelist() if n != "SOURCE_MANIFEST.txt")
        listed = {}
        for line in z.read("SOURCE_MANIFEST.txt").decode("utf-8").splitlines():
            if line and not line.startswith("#"):
                digest, name = line.split("  ", 1)
                listed[name] = digest
        if names != sorted(listed) or names != sorted(rel for rel, _ in entries):
            raise ValueError("The source ZIP and its manifest list different files")
        for name in names:
            if sha(z.read(name)) != listed[name]:
                raise ValueError(f"{name} in the source ZIP does not match its manifest")
            parts = name.split("/")
            if parts[0] not in bundle.FRAMEWORKS:
                suffix = os.path.splitext(name)[1].lower()
                if (suffix in bundle.REFUSED_SUFFIXES or bundle.REFUSED_PARTS.intersection(parts[:-1])
                        or not bundle.built(name)):
                    raise ValueError(f"Refused file in the source ZIP: {name}")


def source_zip(work):
    """The game's source.zip, made by its source_bundle from the files of its title and its frameworks."""
    bundle = bundle_module()
    entries = bundle.collect()
    target = Path(work) / "source.zip"
    bundle.write_zip(entries, target)
    check_bundle(target, entries, bundle)
    return target.read_bytes()


def committed_source(root, worktree=False):
    """For a bundle console: the committed files of the title outside its frameworks, with its whole tree (frameworks
    included) as committed; or (worktree) the files Git tracks as they are on disk. (Its public files are what
    source_bundle takes, so it keeps no list of them.)"""
    if worktree:
        listing = subprocess.check_output(["git", "-C", root, "ls-files", "-sz"])
        source = {}
        for record in listing.split(b"\0"):
            if record:
                meta, raw_name = record.split(b"\t", 1)
                if meta.split()[0].decode() in MODES:
                    name = os.fsdecode(raw_name)
                    if (Path(root) / name).is_file():
                        source[name] = (Path(root) / name).read_bytes().replace(b"\r\n", b"\n")
        return source
    bundle = bundle_module()
    changes = list(bundle.title_dirty()) + [f"{fw}: {line}" for fw in bundle.FRAMEWORKS
                                                         for line in bundle.dirty(root / fw)]
    if changes:
        raise ValueError("Commit the changes before packaging:\n  " + "\n  ".join(changes[:20]))
    listing = subprocess.check_output(["git", "-C", root, "ls-tree", "-rz", "--full-tree", "HEAD"])
    source = {}
    for record in listing.split(b"\0"):
        if not record:
            continue
        meta, raw_name = record.split(b"\t", 1)
        mode, kind, oid = meta.decode().split()
        if kind == "blob" and mode in MODES:
            source[os.fsdecode(raw_name)] = oid
    blobs = subprocess.run(["git", "-C", root, "cat-file", "--batch"], input="".join(f"{oid}\n" for oid in source.values()).encode(),
                           capture_output=True, check=True).stdout
    at = 0
    for name in source:
        header_end = blobs.index(b"\n", at)
        size = int(blobs[at:header_end].split()[2])
        source[name] = blobs[header_end + 1:header_end + 1 + size]
        at = header_end + 1 + size + 1
    return source


def game_source(root, worktree=False):
    """The reviewed source the packager reads: the listed public files (approved_source) or, for a bundle console, the
    committed ones (committed_source)."""
    return committed_source(root, worktree) if BUNDLE else approved_source(root, worktree)


def runtime_files(source, icon, bundle_zip=None):
    """Everything the game's build is made from, by its path under Source."""
    if BUNDLE:  # (the source ZIP, which holds the scripts too, and the files the console's launcher starts from)
        return {"source.zip": bundle_zip, **{target: source[name] for target, name in CONSOLE["support_files"].items()}}
    files = {TRANSLATOR + name[len(VENDORED):]: data for name, data in source.items() if name.startswith(VENDORED + "/")}
    for name in ("CMakeLists.txt", "LICENSE", "scripts/port.sh", "scripts/setup.sh", "scripts/portable.ps1", "host/main.cpp"):
        if f"{TRANSLATOR}/{name}" not in files:
            raise ValueError(f"Missing {VENDORED}/{name}")
    # The game's window and ps2run.exe carry the launcher's icon (host/ps2run.rc reads assets/icon.ico).
    files[f"{TRANSLATOR}/assets/icon.ico"] = icon
    for name in SCRIPTS:
        files[name] = source[name]
    return files


def runtime_revision(files):
    if BUNDLE:
        return sha(files["source.zip"])
    digest = hashlib.sha256()
    for name in sorted(files):
        digest.update(name.encode() + b"\0" + hashlib.sha256(files[name]).digest())
    return digest.hexdigest()


def player_documents(source, version):
    """What the release archives carry for players to read: the guide, notices, license and release notes, and the
    documents the game's profile adds (documents)."""
    names = ("README.md", *GAME.get("documents", []), "THIRD_PARTY.md", "LICENSE", f"release/notes-{version}.md")
    return {name: source[name] for name in names}


def done_paths(revision):
    # RecompLauncher has one list for every system, so it names only what both launchers leave: the marker each writes
    # last, after the game's test run, and the disc image the next build is made from.
    region = "{data}/Installations/" + revision[:16] + "/" + SERIAL + "/"
    return [region + name for name in ("ready", recomp_profile._template_text(CONSOLE["done_kept"], GAME, "done_kept"))]


def check_profile(profile, revision):
    if profile.get("repo") != REPOSITORY:
        raise ValueError(f"recomplauncher.json names another repository than {REPOSITORY}.")
    # Of these, RecompLauncher runs the first made for the player's system: the EXE on Windows, the script on Linux.
    if (profile["start"]["program"] != [WINDOWS_EXE, LINUX_LAUNCHER] or profile["prepare"]["program"] != [WINDOWS_EXE, LINUX_LAUNCHER]
            or profile["prepare"]["done"] != done_paths(revision)):
        raise ValueError("Update the RecompLauncher program or preparation paths for this runtime "
                         "(release/package.py --write-manifest).")


def sync_profile(path, revision):
    """Rewrite the runtime's folder name in prepare.done, leaving every other byte of the file as it is."""
    source = path.read_text(encoding="utf-8")
    updated = re.sub(r"(\{data\}/Installations/)[0-9a-f]{16}(/)", lambda m: m[1] + revision[:16] + m[2], source)
    if updated != source:
        path.write_text(updated, encoding="utf-8", newline="\n")
    return updated != source


def check_windows_launcher(binary):
    if binary[:2] != b"MZ" or len(binary) < 64:
        raise ValueError("Expected a Windows executable")
    pe = struct.unpack_from("<I", binary, 60)[0]
    if (len(binary) < pe + 94 or binary[pe:pe+4] != b"PE\0\0"
            or struct.unpack_from("<H", binary, pe + 4)[0] != 0x8664
            or struct.unpack_from("<H", binary, pe + 24)[0] != 0x20b
            or struct.unpack_from("<H", binary, pe + 92)[0] != 2):
        raise ValueError("Expected a 64-bit x86 Windows GUI launcher")


def windows_resources(binary, resource_type=10):
    """Read a numbered resource type directly from the x64 PE (10 selects RCDATA)."""
    check_windows_launcher(binary)
    pe = struct.unpack_from("<I", binary, 60)[0]
    sections = struct.unpack_from("<H", binary, pe + 6)[0]
    optional_size = struct.unpack_from("<H", binary, pe + 20)[0]
    table_rva, table_size = struct.unpack_from("<II", binary, pe + 24 + 128)
    def file_offset(rva, size):
        for i in range(sections):
            header = pe + 24 + optional_size + 40 * i
            address, raw_size, offset = struct.unpack_from("<III", binary, header + 12)
            delta = rva - address
            if 0 <= delta <= raw_size - size and offset + delta + size <= len(binary):
                return offset + delta
        raise ValueError("Invalid PE resource address")
    base = file_offset(table_rva, table_size)
    def children(offset):
        if not 0 <= offset <= table_size - 16:
            raise ValueError("Invalid PE resource directory")
        named, ids = struct.unpack_from("<HH", binary, base + offset + 12)
        first = offset + 16
        if first + 8 * (named + ids) > table_size:
            raise ValueError("Invalid PE resource count")
        return dict(struct.iter_unpack("<II", binary[base + first:base + first + 8 * (named + ids)]))
    subtree = 1 << 31
    root = children(0).get(resource_type, 0)
    if not root & subtree:
        raise ValueError("Missing launcher resource directory")
    result = {}
    for key, entry in children(root ^ subtree).items():
        if not entry & subtree:
            raise ValueError("Invalid launcher resource")
        leaves = list(children(entry ^ subtree).values())
        if len(leaves) != 1 or leaves[0] > table_size - 16:
            raise ValueError("Invalid launcher resource variant")
        rva, size = struct.unpack_from("<II", binary, base + leaves[0])
        start = file_offset(rva, size)
        result[key] = binary[start:start + size]
    return result


def launcher_art(directory):
    if directory is None:
        return launcher_icon.windows_icon(), {}
    try:
        from PIL import Image
    except ImportError as exc:
        raise ValueError("--launcher-art requires Pillow on the packaging machine") from exc

    def read(name, fmt):
        data = (directory / name).read_bytes()
        with Image.open(io.BytesIO(data)) as image:
            if image.format != fmt or image.width * image.height > 16_777_216 or getattr(image, "is_animated", False):
                raise ValueError(f"Expected a single {fmt} image of at most 16 megapixels for {name}")
            image.load()
            return data, image.copy()

    _, portrait = read("icon.png", "PNG")
    backdrop_data, backdrop = read("backdrop.jpg", "JPEG")
    logo_data, logo = read("title-logo.png", "PNG")
    if portrait.width != portrait.height or portrait.width < 256:
        raise ValueError("icon.png must be square and at least 256 pixels wide")
    if backdrop.width * 9 != backdrop.height * 16:
        raise ValueError("backdrop.jpg must have a 16:9 aspect ratio")
    if logo.convert("RGBA").getchannel("A").getextrema() != (0, 255):
        raise ValueError("title-logo.png must have both transparent and opaque pixels")
    portrait = portrait.convert("RGBA")
    icon = launcher_icon.windows_icon(
        lambda size: portrait.resize((size, size), Image.Resampling.LANCZOS).tobytes())
    return icon, {204: ("backdrop.jpg", backdrop_data), 205: ("title-logo.png", logo_data)}


def write_archive(target, prefix, files):
    expected = {(prefix + "/" if prefix else "") + name: data for name, data in files.items()}
    with zipfile.ZipFile(target, "x") as archive:
        for name, data in sorted(expected.items()):
            item = zipfile.ZipInfo(name, (2000, 1, 1, 0, 0, 0))
            item.create_system = 3
            item.external_attr = (stat.S_IFREG | 0o644) << 16
            item.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(item, data)
    with zipfile.ZipFile(target) as archive:
        if sorted(archive.namelist()) != sorted(expected):
            raise ValueError("Archive contents differ from the approved file list")
        for name, data in expected.items():
            if archive.read(name) != data:
                raise ValueError(f"Archive verification failed: {name}")


def support_payload(source, version, icon, bundle_zip=None):
    """The files the launcher unpacks into its own folder (Source/<16 digits> of its data, docs/V2.md): the build's
    source and the player's documents, and the notices of the code linked into the launcher under Notices."""
    runtime = runtime_files(source, icon, bundle_zip)
    payload = dict(runtime)
    if BUNDLE:  # (the Windows setup worker beside it, as the Linux archive carries the Linux one)
        payload.update({name: source[name] for name in SCRIPTS})
    payload.update(player_documents(source, version))
    payload.update({"Notices/" + Path(name).name: data for name, data in source.items()
                    if name.startswith("release/notices/")})
    return payload, runtime_revision(runtime)


def linux_payload(source, version, icon, bundle_zip=None):
    """The files the Linux program carries and unpacks into its own folder: the build's source, the Linux setup worker
    and the player's documents (linux_program adds the notices of the code linked into it)."""
    payload = dict(runtime_files(source, icon, bundle_zip))
    payload.update({name: source[name] for name in LINUX_SCRIPTS})
    payload.update(player_documents(source, version))
    return payload


def linux_files(source, version, program, notices):
    """The Linux archive's files below its top folder, with their modes: the program (which carries everything it
    unpacks), recomplauncher.json for RecompLauncher (as in the Windows ZIP), the player's documents and the notices."""
    files = {LINUX_LAUNCHER: (program, 0o755), "recomplauncher.json": (source["recomplauncher.json"], 0o644),
             "Notices/linux-launcher.txt": (notices, 0o644)}
    for name, data in player_documents(source, version).items():
        files[PurePosixPath(name).name] = (data, 0o644)
    return files


def cached(cache, url, digest):
    """A pinned download, kept once in the tool cache and checked against its SHA-256 each time."""
    path = cache / url.rsplit("/", 1)[1]
    if not path.is_file():
        cache.mkdir(parents=True, exist_ok=True)
        pending = path.with_name(path.name + f".{os.getpid()}.part")
        request = urllib.request.Request(url, headers={"User-Agent": "recomp-package"})
        with urllib.request.urlopen(request, timeout=90) as response, pending.open("wb") as out:
            shutil.copyfileobj(response, out)
        pending.replace(path)
    with path.open("rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest() != digest:
            raise ValueError(f"{path} is not the pinned file (SHA-256 {digest}): delete it to download it again")
    return path


def linux_pack(cache):
    """Of the Linux build-tool pack, what the program is made with: its system root, SDL 3, and clang's headers and
    runtime for Linux. Unpacked once beside the pinned zip (or RECOMP_LAUNCHER_LINUX_PACK: one already unpacked)."""
    given = os.environ.get("RECOMP_LAUNCHER_LINUX_PACK")
    if given:
        return Path(given)
    url, digest = LINUX_PACK
    folder = cache / f"linux-pack-{digest[:16]}"
    if (folder / "unpacked.txt").is_file():
        return folder
    archive = cached(cache, url, digest)
    stage = folder.with_name(folder.name + ".part")
    shutil.rmtree(stage, ignore_errors=True)
    wanted = re.compile(r"(sysroot|deps)/.+|lib/clang/\d+/(include/.+|lib/x86_64-unknown-linux-gnu/"
                        r"(libclang_rt\.builtins\.a|clang_rt\.crt(begin|end)\.o))")
    with zipfile.ZipFile(archive) as pack:
        for item in pack.infolist():
            if not item.is_dir() and wanted.fullmatch(item.filename):
                pack.extract(item, stage)
    (stage / "unpacked.txt").write_text("complete\n", encoding="ascii")
    shutil.rmtree(folder, ignore_errors=True)
    stage.rename(folder)
    return folder


def c_array(name, data):
    lines = [f"extern const unsigned char {name}[] = {{"]
    for start in range(0, len(data), 24):
        lines.append(",".join(str(b) for b in data[start:start + 24]) + ",")
    lines.append(f"}};\nextern const unsigned long {name}_size = {len(data)};\n")
    return "\n".join(lines)


def glibc_needed(binary):
    """The newest glibc version an ELF program asks for."""
    found = {tuple(int(n) for n in m.split(b".")) for m in re.findall(rb"GLIBC_(\d+(?:\.\d+)+)\0", binary)}
    return max(found) if found else (0,)


def linux_carried(program):
    """The support ZIP a Linux program carries after itself, as LinuxBundle.cpp reads it back (None: it carries none)."""
    if len(program) < 16 or program[-8:] != LINUX_TAIL:
        return None
    size = struct.unpack_from("<Q", program, len(program) - 16)[0]
    if size < 22 or size > len(program) - 16:
        return None
    return program[len(program) - 16 - size:-16]


def linux_carried_names():
    """What the Linux program's support files must hold: its worker, the build's source and the guide."""
    if BUNDLE:  # (the source ZIP, which holds the game's scripts, and the Linux worker beside it)
        return (*LINUX_SCRIPTS, "source.zip", *CONSOLE["support_files"], "README.md", "Notices/linux-launcher.txt")
    return (*LINUX_SCRIPTS, *SCRIPTS, "README.md", "Notices/linux-launcher.txt")


def check_linux_launcher(program):
    """A Linux launcher: a 64-bit x86 Linux program for glibc 2.35 or older, carrying its support ZIP with the setup worker."""
    if program[:4] != b"\x7fELF" or program[4] != 2 or struct.unpack_from("<H", program, 18)[0] != 0x3E:
        raise ValueError("not a 64-bit x86 Linux program")
    if glibc_needed(program) > LINUX_GLIBC:
        raise ValueError(f"asks for glibc {'.'.join(map(str, glibc_needed(program)))}, newer than "
                         f"{'.'.join(map(str, LINUX_GLIBC))}")
    carried = linux_carried(program)
    if carried is None:
        raise ValueError("carries no support files")
    try:
        with zipfile.ZipFile(io.BytesIO(carried)) as archive:
            names = set(archive.namelist())
            if archive.testzip() is not None:
                raise ValueError("its support files are damaged")
    except zipfile.BadZipFile as exc:
        raise ValueError(f"its support files are not a ZIP ({exc})") from exc
    missing = [name for name in linux_carried_names() if name not in names]
    if missing:
        raise ValueError(f"its support files lack {missing[:3]}")


def pack_compiler(cache):
    """On a Linux PC, the Linux pack's own clang++ and lld (with the libraries they load and the configuration files that
    give them its system root), unpacked once into the pack's folder: a Linux PC needs no compiler of its own."""
    folder = linux_pack(cache)
    program = folder / "bin/clang++"
    if (folder / "compiler.txt").is_file():
        return program
    url, digest = LINUX_PACK
    wanted = re.compile(r"bin/(clang\+\+|clang\+\+\.cfg|ld\.lld)|lib/lib[^/]+\.so[.0-9]*")
    with zipfile.ZipFile(cached(cache, url, digest)) as pack:
        for item in pack.infolist():
            if not item.is_dir() and wanted.fullmatch(item.filename):
                target = folder / item.filename
                pending = target.with_name(target.name + ".part")
                target.parent.mkdir(parents=True, exist_ok=True)
                with pack.open(item) as data, pending.open("wb") as out:
                    shutil.copyfileobj(data, out)
                pending.chmod(0o755 if item.filename.startswith("bin/") and not item.filename.endswith(".cfg") else 0o644)
                pending.replace(target)
    (folder / "compiler.txt").write_text("complete\n", encoding="ascii")
    return program


def linux_compiler(given, windows_cxx, cache=None):
    """The clang++ that compiles the Linux program: --linux-cxx; on Windows the plain clang++ beside LLVM-MinGW's
    (LLVM-MinGW's target-named compilers choose Windows by their name) or the one on PATH; on Linux the pack's own."""
    if given:
        return Path(given)
    if windows_cxx:
        plain = Path(windows_cxx).with_name("clang++" + Path(windows_cxx).suffix)
        if plain.is_file():
            return plain
    if os.name != "nt" and cache is not None:
        return pack_compiler(cache)
    found = shutil.which("clang++")
    if not found:
        raise ValueError("No clang++ for the Linux launcher: give --linux-cxx (clang with lld), or use --fetch-windows-tools")
    return Path(found)


def linux_program(work, cxx, cache, profile, shared, payload, build, version, runtime_id, icon_png):
    """The Linux program for a profile, built in `work` from the shared launcher's sources (shared: "linux/<name>" and
    "core/<name>" to their bytes), carrying `payload` (its path to its bytes) with the notices of what is linked in it.
    Returns the program and those notices. Nothing here depends on the game being packaged, so tests build it for
    made-up games."""
    pack = linux_pack(cache)
    sysroot = pack / "sysroot"
    clang_files = sorted((pack / "lib/clang").iterdir())[-1]
    for folder, names in (("linux", LINUX_SOURCES), ("core", LINUX_CORE_FILES)):
        (work / folder).mkdir(exist_ok=True)
        for name in names:
            (work / folder / name).write_bytes(shared[f"{folder}/{name}"])
    (work / "game_linux.h").write_bytes(recomp_profile.linux_header(profile))
    (work / "game_settings.h").write_bytes(recomp_profile.settings_header(profile))
    (work / "game_commands.h").write_bytes(recomp_profile.commands_header(profile))
    url, digest, top = IMGUI
    imgui = work / "imgui"
    imgui.mkdir()
    with tarfile.open(cached(cache, url, digest), "r:gz") as archive:
        imgui_license = archive.extractfile(top + "LICENSE.txt").read().decode("utf-8")
        for name in ("imgui.cpp", "imgui_draw.cpp", "imgui_tables.cpp", "imgui_widgets.cpp", "imgui.h", "imgui_internal.h",
                     "imconfig.h", "imstb_rectpack.h", "imstb_textedit.h", "imstb_truetype.h",
                     "backends/imgui_impl_sdl3.cpp", "backends/imgui_impl_sdl3.h", "backends/imgui_impl_sdlrenderer3.cpp",
                     "backends/imgui_impl_sdlrenderer3.h"):
            (imgui / PurePosixPath(name).name).write_bytes(archive.extractfile(top + name).read())
    url, digest = INTER
    with zipfile.ZipFile(cached(cache, url, digest)) as archive:
        fonts = {variable: archive.read(f"extras/ttf/{face}.ttf") for variable, face in
                 (("font_regular", "Inter-Regular"), ("font_bold", "Inter-Bold"), ("font_title", "Inter-BlackItalic"),
                  ("font_medium", "Inter-Medium"))}
        inter_license = archive.read("LICENSE.txt").decode("utf-8")
    assets = {**fonts, "launcher_icon_png": icon_png}
    (work / "linux_assets.h").write_text(
        "// Written by the packager: the Inter typeface (SIL Open Font License 1.1) and the launcher's icon\n#pragma once\n" +
        "".join(f"extern const unsigned char {n}[];\nextern const unsigned long {n}_size;\n" for n in assets), encoding="ascii")
    (work / "linux_assets.cpp").write_text('#include "linux_assets.h"\n' + "".join(c_array(n, d) for n, d in assets.items()),
                                           encoding="ascii")
    sdl_license = (pack / "deps/share/licenses/SDL3/LICENSE.txt").read_text(encoding="utf-8")
    notices = (f"{profile['id']} is {profile['app']}'s Linux launcher (GPL-3.0-only: LICENSE). Linked into it are the "
               "following, each under its own license.\n")
    for title, body in (("Dear ImGui 1.92.9b (github.com/ocornut/imgui)", imgui_license),
                        ("The Inter typeface 4.1 (github.com/rsms/inter)", inter_license),
                        ("SDL 3 (libsdl.org)", sdl_license),
                        ("GCC's C++ library, libstdc++ 12 (gcc.gnu.org), linked in statically: GPL-3.0 (its text is the "
                         "LICENSE beside this launcher) with the GCC Runtime Library Exception 3.1", "")):
        notices += f"\n\n==== {title} ====\n\n{body.strip()}\n" if body else f"\n\n==== {title} ====\n"
    notices = notices.encode("utf-8")
    support = work / "support-linux.zip"
    write_archive(support, "", {**payload, "Notices/linux-launcher.txt": notices})
    carried = support.read_bytes()
    (work / "channel.h").write_text(
        f'#define LAUNCHER_VERSION "{version}"\n#define LAUNCHER_BUILD_NUMBER {build}\n#define LAUNCHER_BUILD "{build}"\n'
        f'#define LAUNCHER_SUPPORT_SHA "{sha(carried)}"\n#define LAUNCHER_RUNTIME_ID "{runtime_id}"\n'
        f'#define LAUNCHER_TAIL "{LINUX_TAIL.decode("ascii")}"\n', encoding="ascii")
    # (the compiler's own headers, which match it; the pack's clang runtime for Linux, which LLVM-MinGW does not have)
    target = ["--target=x86_64-unknown-linux-gnu", f"--sysroot={sysroot}"]
    includes = ["-isystem", str(sysroot / "usr/include/c++/12"), "-isystem", str(sysroot / "usr/include/x86_64-linux-gnu/c++/12"),
                "-I.", "-Ilinux", "-Icore", "-Iimgui", f"-I{pack / 'deps/include'}"]
    common = [str(cxx), *target, *includes, "-std=c++20", "-O2", "-DNDEBUG", "-fPIE", "-ffunction-sections", "-fdata-sections",
              f"-ffile-prefix-map={work}=.", "-c"]
    # (libstdc++ 12's std::stable_sort calls its own deprecated get_temporary_buffer, which newer clang reports)
    own = ["-Wall", "-Wextra", "-Wno-missing-field-initializers", "-Wno-deprecated-declarations", "-finput-charset=UTF-8"]
    units = [(f"linux/{name}", own) for name in LINUX_SOURCES if name.endswith(".cpp")]
    units += [(f"core/{name}", own) for name in LINUX_CORE_FILES if name.endswith(".cpp")]
    units += [(f"imgui/{name}", []) for name in ("imgui.cpp", "imgui_draw.cpp", "imgui_tables.cpp", "imgui_widgets.cpp",
                                                   "imgui_impl_sdl3.cpp", "imgui_impl_sdlrenderer3.cpp")]
    units.append(("linux_assets.cpp", []))

    def compile_unit(unit):
        name, warnings = unit
        result = subprocess.run([*common, *warnings, name, "-o", name + ".o"], cwd=work, capture_output=True, text=True)
        if result.returncode:
            raise ValueError(f"{name} did not compile:\n{result.stdout}{result.stderr}")
        if warnings and (result.stdout or result.stderr):
            print(result.stdout + result.stderr, end="", file=sys.stderr)  # (the launcher's own warnings)
        return name + ".o"
    with ThreadPoolExecutor(max_workers=min(8, os.cpu_count() or 1)) as pool:
        objects = list(pool.map(compile_unit, units))
    subprocess.run([str(cxx), *target, "-resource-dir", str(clang_files), "-fuse-ld=lld", "--rtlib=compiler-rt",
                    "--unwindlib=libgcc", f"-L{sysroot / 'usr/lib/gcc/x86_64-linux-gnu/12'}", "-pie", "-static-libstdc++",
                    "-Wl,--gc-sections", "-Wl,--build-id=none", "-s", *objects, str(pack / "deps/lib/libSDL3.a"), "-lm",
                    "-o", "launcher"], cwd=work, check=True)
    program = (work / "launcher").read_bytes() + carried + struct.pack("<Q", len(carried)) + LINUX_TAIL
    if linux_carried(program) != carried:
        raise ValueError("The Linux launcher's support files differ from the ones packed")
    return program, notices


def linux_launcher(source, work, cxx, cache, build, version, icon, bundle_zip=None):
    """This game's Linux program, and the notices of what is linked into it."""
    shared = {f"{folder}/{name}": source[f"{LAUNCHER_VENDOR}/{folder}/{name}"]
              for folder, names in (("linux", LINUX_SOURCES), ("core", LINUX_CORE_FILES)) for name in names}
    payload = linux_payload(source, version, icon, bundle_zip)
    program, notices = linux_program(work, cxx, cache, GAME, shared, payload, build, version,
                                     runtime_revision(runtime_files(source, icon, bundle_zip))[:16], launcher_icon.png(256))
    check_linux_launcher(program)
    return program, notices


def package_names(display):
    """The catalog packages' names, by system and processor (release/check_release.py and release/launcher-catalogs.json
    select them by these names)."""
    return {"windows-x64": f"{GAME['files']}-v{display}-Windows-x64.zip",
            "linux-x64": f"{GAME['files']}-v{display}-Linux-x64.tar.gz"}


def write_tarball(target, prefix, files):
    """A gzip tar of `files` (name -> (data, mode)) below `prefix`, the same bytes for the same files."""
    with open(target, "xb") as raw:
        with (gzip.GzipFile(filename="", mode="wb", fileobj=raw, mtime=0) as packed,
              tarfile.open(fileobj=packed, mode="w", format=tarfile.PAX_FORMAT) as archive):
            folders = sorted({prefix} | {prefix + "/" + str(parent) for name in files
                                         for parent in PurePosixPath(name).parents if str(parent) != "."})
            for folder in folders:
                item = tarfile.TarInfo(folder)
                item.type, item.mode, item.mtime = tarfile.DIRTYPE, 0o755, 946684800
                archive.addfile(item)
            for name, (data, mode) in sorted(files.items()):
                item = tarfile.TarInfo(prefix + "/" + name)
                item.size, item.mode, item.mtime = len(data), mode, 946684800
                archive.addfile(item, io.BytesIO(data))
    with tarfile.open(target) as archive:
        members = {m.name: m for m in archive.getmembers() if m.isfile()}
        if sorted(members) != sorted(prefix + "/" + name for name in files):
            raise ValueError("Archive contents differ from the approved file list")
        for name, (data, mode) in files.items():
            member = members[prefix + "/" + name]
            if archive.extractfile(member).read() != data or member.mode != mode:
                raise ValueError(f"Archive verification failed: {name}")


def windows_launcher(source, work, compiler, build, version, feed, key, cache, artwork=None, bundle_zip=None):
    cc = compiler or shutil.which("x86_64-w64-mingw32-clang++")
    if not cc:
        raise ValueError("Supply --windows-cxx with the x64 LLVM-MinGW compiler, or use --fetch-windows-tools")
    filename = APP + ".exe"
    for folder, names in (("windows", LAUNCHER), ("core", CORE_FILES)):
        (work / folder).mkdir(exist_ok=True)
        for name in names:
            (work / folder / name).write_bytes(source[f"{LAUNCHER_VENDOR}/{folder}/{name}"])
    (work / "game.h").write_bytes(recomp_profile.header(GAME))
    (work / "game_settings.h").write_bytes(recomp_profile.settings_header(GAME))
    (work / "game_commands.h").write_bytes(recomp_profile.commands_header(GAME))
    (icon_file, icon_images), images = artwork if artwork is not None else launcher_art(None)
    payload, revision = support_payload(source, version, icon_file, bundle_zip)
    # The updater: WinSparkle.dll with the unpacked files, its notices with the others, and its header and import library
    # in the work folder for the compiler.
    payload.update(update_tools.windows_files(cache, work))
    support = work / "support.zip"
    write_archive(support, "", payload)
    support_hash = sha(support.read_bytes())
    channel = json.dumps(dict(build=build, version=version, feed=feed, public_key=key), sort_keys=True).encode("ascii")
    (work / "update.json").write_bytes(channel)
    (work / "launcher.ico").write_bytes(icon_file)
    for name, data in images.values():
        (work / name).write_bytes(data)
    # Resource 3 (a manifest Windows does not apply by itself): the installation dialog activates it for its own controls,
    # so they have the system's look, while the launcher's window keeps the controls it was made with.
    (work / "controls.manifest").write_text(CONTROLS_MANIFEST, encoding="ascii")
    window = window_manifest()
    if window:
        (work / "launcher.manifest").write_text(window, encoding="utf-8", newline="\n")
    (work / "bundle.rc").write_text('1 ICON "launcher.ico"\n' + ('1 24 "launcher.manifest"\n' if window else '') +
                                    '3 24 "controls.manifest"\n201 RCDATA "support.zip"\n'
                                    '203 RCDATA "update.json"\n' +
                                    ''.join(f'{rid} RCDATA "{name}"\n' for rid, (name, _) in images.items()),
                                    encoding="ascii")
    cc = Path(cc)
    windres = cc.with_name(cc.name.replace("clang++", "windres"))
    if windres == cc or not windres.is_file():
        raise ValueError("Use the LLVM-MinGW clang++ compiler with its matching windres resource compiler")
    subprocess.run([windres, "-i", "bundle.rc", "-o", "bundle.o"], cwd=work, check=True)
    (work / "channel.h").write_text(
        f'#define LAUNCHER_FEED {json.dumps(feed)}\n#define LAUNCHER_KEY {json.dumps(key)}\n'
        f'#define LAUNCHER_SUPPORT_SHA L"{support_hash}"\n'
        f'#define LAUNCHER_VERSION_W L"{version}"\n#define LAUNCHER_BUILD_NUMBER {build}\n#define LAUNCHER_BUILD_W L"{build}"\n'
        f'#define LAUNCHER_RELEASES_W L"https://github.com/{REPOSITORY}/releases"\n',
        encoding="ascii")
    subprocess.run([cc, "-std=c++20", "-Os", "-static", "-s", "-municode", "-mwindows",
                    "-Wl,--no-insert-timestamp", "-Wl,--build-id=none", f'-DLAUNCHER_RUNTIME_ID=L"{revision[:16]}"',
                    "-I.", "-Iwindows", "-Icore", *(f"windows/{name}" for name in LAUNCHER if name.endswith(".cpp")),
                    *(f"core/{name}" for name in CORE_FILES if name.endswith(".cpp")), "bundle.o",
                    "-Wl,--delayload=WinSparkle.dll", "WinSparkle.lib", "-ldelayimp", "-o", filename,
                    "-lcomdlg32", "-lshell32", "-lgdi32", "-lgdiplus", "-lcomctl32", "-ldwmapi", "-luxtheme",
                    "-luser32", "-ladvapi32", "-lole32", "-luuid", "-lshlwapi"],
                   cwd=work, check=True)
    binary = (work / filename).read_bytes()
    if sorted(windows_resources(binary, 3).values()) != sorted(icon_images.values()):
        raise ValueError("Linked Windows icon differs from the supplied artwork")
    if windows_resources(binary) != {201: support.read_bytes(), 203: channel,
                                     **{rid: data for rid, (_, data) in images.items()}}:
        raise ValueError("Linked Windows resources differ from the packaged inputs")
    return binary


def check_running(source):
    """Every Python file of the repository this run has loaded (the game's release scripts and the copy of the shared
    launcher) is the committed and reviewed one, and so is the profile."""
    for module in list(sys.modules.values()):
        path = getattr(module, "__file__", None)
        if not path:
            continue
        path = Path(path).resolve()
        if not path.is_relative_to(ROOT):
            continue
        name = path.relative_to(ROOT).as_posix()
        if path.read_bytes().replace(b"\r\n", b"\n") != source.get(name):
            raise ValueError(f"Run the committed and reviewed packaging script: {name} differs from it")
    if recomp_profile.check(json.loads(source[recomp_profile.PROFILE])) != GAME:
        raise ValueError(f"Commit {recomp_profile.PROFILE} before packaging")


def fetch_windows_tools(cache, work):
    url, digest = LLVM_MINGW
    archive = cache / url.rsplit("/", 1)[1]
    if not archive.exists():
        cache.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=cache) as tmp:
            pending = Path(tmp) / archive.name
            with urllib.request.urlopen(url, timeout=90) as response, pending.open("wb") as out:
                shutil.copyfileobj(response, out)
            pending.replace(archive)
    with archive.open("rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest() != digest:
            raise ValueError(f"Unexpected publisher digest for {archive.name}. Delete it and run again.")
    with zipfile.ZipFile(archive) as bundle:
        bundle.extractall(work)
    return work / Path(archive.stem) / "bin/x86_64-w64-mingw32-clang++.exe"


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--windows-cxx", type=Path, help="x64 LLVM-MinGW C++ compiler for the Windows launcher")
    parser.add_argument("--fetch-windows-tools", action="store_true",
                        help="obtain the pinned Windows-hosted LLVM-MinGW before packaging")
    parser.add_argument("--tool-cache", type=Path,
                        default=Path(os.environ.get(GAME["env"] + "_PACKAGE_TOOLS",
                                                    Path.home() / ".cache" / recomp_profile.maintainer_folder(GAME) / "package-tools")))
    parser.add_argument("--update-tools", type=Path, default=update_tools.cache_dir(),
                        help="where the pinned WinSparkle SDK is kept (fetched on first use)")
    parser.add_argument("--feed-url", help="testing: the update feed the launcher reads, in place of the project's")
    parser.add_argument("--public-key", help="testing: the base64 Ed25519 key for --feed-url's updates")
    parser.add_argument("--launcher-art", type=Path,
                        help="embed icon.png, backdrop.jpg and title-logo.png from this directory")
    parser.add_argument("--output", type=Path, default=ROOT / "dist")
    parser.add_argument("--check", action="store_true", help="verify reviewed source without building")
    parser.add_argument("--linux-cxx", type=Path,
                        help="clang++ (with lld) that cross-compiles the Linux launcher; by default the one beside "
                             "--windows-cxx, else clang++ on PATH")
    parser.add_argument("--linux-only", action="store_true", help="write only the Linux archive")
    parser.add_argument("--write-manifest", action="store_true",
                        help="maintainers: after reviewing a change, write the runtime's folder name into "
                             "recomplauncher.json and every file's digest into " + MANIFEST)
    parser.add_argument("--import-translator", type=Path,
                        help=f"maintainers: replace {VENDORED} with the build's part of this {TRANSLATOR} working tree")
    args = parser.parse_args()
    if args.import_translator:
        print(f"{import_translator(ROOT, args.import_translator.resolve())} files in {VENDORED}")
        return
    if args.write_manifest and BUNDLE:
        # (a bundle console keeps no list of public files: its source_bundle decides them; only the build's folder name)
        with tempfile.TemporaryDirectory() as tmp:
            revision = sha(source_zip(tmp))
        if sync_profile(ROOT / "recomplauncher.json", revision):
            print("Updated recomplauncher.json for installation " + revision[:16])
        print("recomplauncher.json names installation " + revision[:16])
        return
    if args.write_manifest:
        write_manifest(ROOT)
        files = runtime_files(approved_source(ROOT, worktree=True), launcher_art(None)[0][0])
        if sync_profile(ROOT / "recomplauncher.json", runtime_revision(files)):
            print("Updated recomplauncher.json for runtime " + runtime_revision(files)[:16])
        print(f"{write_manifest(ROOT)} files in {MANIFEST}")
        return
    source = committed_source(ROOT) if BUNDLE else approved_source(ROOT)
    check_running(source)
    bundle_zip = None
    if BUNDLE:
        with tempfile.TemporaryDirectory() as tmp:
            bundle_zip = source_zip(tmp)
        # (the committed files the packager reads, and the source the game is built from)
        version = sha("".join(f"{name} {sha(data)}\n" for name, data in sorted(source.items())).encode() + bundle_zip)[:16]
    else:
        version = sha(source[MANIFEST])[:16]
    build, display = release_version(source)
    artwork = launcher_art(args.launcher_art) if args.launcher_art else None
    icon = (artwork or launcher_art(None))[0][0]
    payload, revision = support_payload(source, display, icon, bundle_zip)
    check_profile(json.loads(source["recomplauncher.json"]), revision)
    if artwork:
        (ico, _), images = artwork
        version += "-art-" + sha(ico + b"".join(data for _, data in images.values()))[:12]
    official = update_tools.official_key(source["release/update-public-key.txt"].decode("ascii"))
    key = args.public_key if args.public_key is not None else official
    feed = update_tools.channel(args.feed_url, key)
    if (feed, key) != (update_tools.OFFICIAL_FEED, official):
        # A launcher for a test feed never takes the name of a release.
        version += "-feed-" + sha(f"{feed}\n{key}".encode())[:12]
    if args.check:
        print(f"Verified {len(source)} public source files ({version})")
        return
    if args.fetch_windows_tools and (os.name != "nt" or args.windows_cxx):
        parser.error("--fetch-windows-tools takes the place of --windows-cxx on Windows")
    out = args.output.resolve()
    out.mkdir(parents=True, exist_ok=True)
    destination = out / f"{display}-{version}"
    if destination.exists():
        raise ValueError(f"Output already exists: {destination}. Choose another --output for a rebuild.")
    with tempfile.TemporaryDirectory(prefix=".pack-", dir=out) as tmp:
        work = Path(tmp)
        if args.fetch_windows_tools:
            args.windows_cxx = fetch_windows_tools(args.tool_cache, work / "toolchain")
        result = work / "artifacts"
        result.mkdir()
        written = []
        if not args.linux_only:
            # LLVM-MinGW selects the target from the invoked name.
            compiler = args.windows_cxx.absolute() if args.windows_cxx else None
            update_tools.sdk(args.update_tools, update_tools.WIN_SDK, download=True)
            binary = windows_launcher(source, work, compiler, build, display, feed, key, args.update_tools, artwork, bundle_zip)
            (result / WINDOWS_EXE).write_bytes(binary)
            catalog_zip = package_names(display)["windows-x64"]
            write_archive(result / catalog_zip, "", {WINDOWS_EXE: binary, "recomplauncher.json": source["recomplauncher.json"]})
            written += [WINDOWS_EXE, catalog_zip]
        linux_tar = package_names(display)["linux-x64"]
        linux_work = work / "linux-build"
        linux_work.mkdir()
        program, notices = linux_launcher(source, linux_work, linux_compiler(args.linux_cxx, args.windows_cxx, args.tool_cache), args.tool_cache,
                                          build, display, icon, bundle_zip)
        write_tarball(result / linux_tar, LINUX_DIR, linux_files(source, display, program, notices))
        written.append(linux_tar)
        (result / "SHA256SUMS").write_bytes(
            "".join(f"{sha((result / name).read_bytes())}  {name}\n" for name in written).encode("ascii"))
        result.rename(destination)
    print(destination)


def run():
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        sys.exit(f"package: {exc}")
