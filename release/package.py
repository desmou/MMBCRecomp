#!/usr/bin/env python3
"""Build the standalone Windows launcher, the RecompLauncher ZIP and the Linux archive from committed source. None of
them contains the game.

The launchers carry the source the game is built from (release/source_bundle.py: source.zip) and the setup worker
(scripts/prepare_windows.ps1, scripts/prepare_linux.sh). On the player's PC it fetches the pinned build tools and
builds the game from the player's own disc (scripts/build_game.py). This script compiles the Windows launcher with the
same cmake-clang-v1 pack and writes, in dist/<version>-<id>/:

  Mega-Man-Battle-and-Chase-Recomp-Windows-x64.exe                 the standalone launcher (the same name each release,
                                                                   so the update feed and older launchers find it)
  Mega-Man-Battle-and-Chase-Recomp-v<version>-Windows-x64.zip      the launcher and recomplauncher.json, for RecompLauncher
  Mega-Man-Battle-and-Chase-Recomp-v<version>-Linux-x64.tar.gz     the Linux launcher (release/launcher_linux.sh), the same
                                                                   source.zip, the Linux worker and recomplauncher.json
  SHA256SUMS

Then `python release/update_tools.py sign dist/<folder>` signs the launcher and writes appcast.xml, and
`python release/check_release.py dist/<folder>` checks the folder before it is published.

What the launcher embeds (resources): 201 the support ZIP (Source/: source.zip, the worker, the default keys and the
player's documents; Notices/; WinSparkle.dll), 202 the install worker (release/install_windows.ps1), 203 the update
channel, and the icon drawn by release/launcher_icon.py.

Each launcher's game installation is named after the first 16 digits of source.zip's SHA-256, and only what the game
build reads is in source.zip: a change to the launcher alone keeps the installation. recomplauncher.json's `done`
paths are rewritten to match (commit that change: it leaves the source, and so the id, as it is). The Linux archive
carries the same source.zip, so the Windows and Linux launchers and RecompLauncher use the same installation folder.
Before anything is written the title and the frameworks must be at their committed state (unless --allow-dirty, which
marks the output as not for publication).

    python release/package.py [--tools <cmake-clang-v1 pack>] [--allow-dirty] [--linux-only]
"""
from __future__ import annotations

import argparse
import gzip
import hashlib
import io
import json
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import struct
import subprocess
import sys
import tarfile
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import launcher_icon  # noqa: E402
import source_bundle  # noqa: E402
import update_tools  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
WORK = ROOT / "build-release"
APP = "Mega Man Battle & Chase Recomp"
PROJECT = "Mega-Man-Battle-and-Chase-Recomp"
WINDOWS_EXE = f"{PROJECT}-Windows-x64.exe"
# The Linux archive's top folder and its launcher, the script RecompLauncher runs on Linux.
LINUX_DIR = PROJECT
LINUX_LAUNCHER = "mega-man-battle-and-chase-recomp"
REPOSITORY = "desmou/MMBCRecomp"
SERIAL = "SLES-00766"
DISC_BIN = "Mega Man - Battle & Chase (Europe).bin"   # the checked copy the installation keeps (keeps_copy)
LAUNCHER = ("LauncherWin.cpp", "LauncherView.cpp", "LauncherView.h", "WindowsBundle.cpp", "WindowsBundle.h",
            "WindowsUpdates.cpp", "WindowsUpdates.h")

MANIFEST = """<?xml version="1.0" encoding="UTF-8" standalone="yes"?>
<assembly xmlns="urn:schemas-microsoft-com:asm.v1" manifestVersion="1.0">
  <assemblyIdentity type="win32" name="MMBCRecomp.Launcher" version="1.0.0.0" processorArchitecture="amd64"/>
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


def sha(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def release_version() -> tuple[int, str]:
    match = re.fullmatch(r"([1-9][0-9]{0,8}) ([0-9]+\.[0-9]+\.[0-9]+)\n?",
                         (ROOT / "release/version.txt").read_text(encoding="ascii"))
    if not match:
        raise SystemExit("package: release/version.txt must hold an increasing build number and a three-part version")
    return int(match[1]), match[2]


def find_tools(given: Path | None) -> Path:
    candidates = [given] if given else []
    for var in ("RETCOMM_TOOLCHAIN_DIR", "PSXRECOMP_TOOLCHAIN_DIR"):
        if os.environ.get(var):
            candidates.append(Path(os.environ[var]))
    candidates.append(Path.home() / ".local/share/retcomm/toolchains/cmake-clang-v1/latest")
    for c in candidates:
        if c and (c / "bin" / "clang++.exe").is_file() and (c / "bin" / "windres.exe").is_file():
            return c.resolve()
    raise SystemExit("package: no cmake-clang-v1 pack found; pass --tools")


def check_bundle(zip_path: Path, entries) -> None:
    """source.zip lists every file with its digest, and holds only what source_bundle allows."""
    with zipfile.ZipFile(zip_path) as z:
        names = sorted(n for n in z.namelist() if n != "SOURCE_MANIFEST.txt")
        listed = {}
        for line in z.read("SOURCE_MANIFEST.txt").decode("utf-8").splitlines():
            if line and not line.startswith("#"):
                digest, name = line.split("  ", 1)
                listed[name] = digest
        if names != sorted(listed) or names != sorted(rel for rel, _ in entries):
            raise SystemExit("package: the source ZIP and its manifest list different files")
        for name in names:
            if sha(z.read(name)) != listed[name]:
                raise SystemExit(f"package: {name} in the source ZIP does not match its manifest")
            parts = name.split("/")
            if parts[0] not in source_bundle.FRAMEWORKS:
                suffix = os.path.splitext(name)[1].lower()
                if (suffix in source_bundle.REFUSED_SUFFIXES or source_bundle.REFUSED_PARTS.intersection(parts[:-1])
                        or not source_bundle.built(name)):
                    raise SystemExit(f"package: refused file in the source ZIP: {name}")


def write_archive(target: Path, prefix: str, files: dict[str, bytes]) -> None:
    """A ZIP with the same bytes for the same files: fixed dates and order. A ZIP inside is stored as it is."""
    expected = {(prefix + "/" if prefix else "") + name: data for name, data in files.items()}
    with zipfile.ZipFile(target, "x") as archive:
        for name, data in sorted(expected.items()):
            item = zipfile.ZipInfo(name, (2000, 1, 1, 0, 0, 0))
            item.create_system = 3
            item.external_attr = (stat.S_IFREG | 0o644) << 16
            item.compress_type = zipfile.ZIP_STORED if name.endswith(".zip") else zipfile.ZIP_DEFLATED
            archive.writestr(item, data)
    with zipfile.ZipFile(target) as archive:
        if sorted(archive.namelist()) != sorted(expected):
            raise SystemExit("package: archive contents differ from the approved file list")
        for name, data in expected.items():
            if archive.read(name) != data:
                raise SystemExit(f"package: archive verification failed: {name}")


def done_paths(install_id: str) -> list[str]:
    # What the launcher leaves when the game is built: the marker it writes last, and the disc copy the next build is
    # made from.
    region = "{data}/Installations/" + install_id + "/" + SERIAL + "/"
    return [region + "ready", region + "disc/" + DISC_BIN]


def sync_profile(path: Path, install_id: str) -> bool:
    """Rewrite the installation's folder name in recomplauncher.json, leaving every other byte as it is."""
    text = path.read_text(encoding="utf-8")
    updated = re.sub(r"(\{data\}/Installations/)[0-9a-f]{16}(/)", lambda m: m[1] + install_id + m[2], text)
    if updated != text:
        path.write_text(updated, encoding="utf-8", newline="\n")
    return updated != text


def check_profile(profile: dict, install_id: str) -> None:
    if profile.get("repo") != REPOSITORY:
        raise SystemExit(f"package: recomplauncher.json names another repository than {REPOSITORY}")
    # Of these, RecompLauncher runs the first made for the player's system: the EXE on Windows, the script on Linux.
    if (profile["start"]["program"] != [WINDOWS_EXE, LINUX_LAUNCHER]
            or profile["prepare"]["program"] != [WINDOWS_EXE, LINUX_LAUNCHER]
            or profile["prepare"]["done"] != done_paths(install_id)):
        raise SystemExit("package: recomplauncher.json's program or preparation paths are not this launcher's")


def check_windows_launcher(binary: bytes) -> None:
    if binary[:2] != b"MZ" or len(binary) < 64:
        raise ValueError("Expected a Windows executable")
    pe = struct.unpack_from("<I", binary, 60)[0]
    if (len(binary) < pe + 94 or binary[pe:pe+4] != b"PE\0\0"
            or struct.unpack_from("<H", binary, pe + 4)[0] != 0x8664
            or struct.unpack_from("<H", binary, pe + 24)[0] != 0x20b
            or struct.unpack_from("<H", binary, pe + 92)[0] != 2):
        raise ValueError("Expected a 64-bit x86 Windows GUI launcher")


def windows_resources(binary: bytes, resource_type: int = 10) -> dict[int, bytes]:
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


def launcher_art(directory: Path | None):
    """The icon, and optional artwork in place of the drawn one: icon.png, backdrop.jpg (16:9) and title-logo.png."""
    if directory is None:
        return launcher_icon.windows_icon(), {}
    try:
        from PIL import Image
    except ImportError as exc:
        raise SystemExit("package: --launcher-art requires Pillow on the packaging machine") from exc

    def read(name, fmt):
        data = (directory / name).read_bytes()
        with Image.open(io.BytesIO(data)) as image:
            if image.format != fmt or image.width * image.height > 16_777_216 or getattr(image, "is_animated", False):
                raise SystemExit(f"package: expected a single {fmt} image of at most 16 megapixels for {name}")
            image.load()
            return data, image.copy()
    _, portrait = read("icon.png", "PNG")
    backdrop_data, backdrop = read("backdrop.jpg", "JPEG")
    logo_data, logo = read("title-logo.png", "PNG")
    if portrait.width != portrait.height or portrait.width < 256:
        raise SystemExit("package: icon.png must be square and at least 256 pixels wide")
    if backdrop.width * 9 != backdrop.height * 16:
        raise SystemExit("package: backdrop.jpg must have a 16:9 aspect ratio")
    if logo.convert("RGBA").getchannel("A").getextrema() != (0, 255):
        raise SystemExit("package: title-logo.png must have both transparent and opaque pixels")
    portrait = portrait.convert("RGBA")
    icon = launcher_icon.windows_icon(lambda size: portrait.resize((size, size), Image.Resampling.LANCZOS).tobytes())
    return icon, {204: ("backdrop.jpg", backdrop_data), 205: ("title-logo.png", logo_data)}


def player_documents(display: str) -> dict[str, bytes]:
    names = ("README.md", "THIRD_PARTY.md", "LICENSE", f"release/notes-{display}.md")
    missing = [n for n in names if not (ROOT / n).is_file()]
    if missing:
        raise SystemExit(f"package: missing {', '.join(missing)}")
    return {Path(name).name: (ROOT / name).read_bytes() for name in names}


def support_payload(source_zip: bytes, display: str, update_cache: Path, work: Path) -> dict[str, bytes]:
    """The files the launcher unpacks next to itself: the build's source, its worker, the default keys and the player's
    documents under Source, the notices of what the launcher links and carries under Notices, and the updater."""
    payload = {"Source/source.zip": source_zip,
               "Source/scripts/prepare_windows.ps1": (ROOT / "scripts/prepare_windows.ps1").read_bytes(),
               "Source/keybinds.ini": (ROOT / "release/keybinds.ini").read_bytes()}
    payload.update({"Source/" + name: data for name, data in player_documents(display).items()})
    payload.update({"Notices/" + p.name: p.read_bytes() for p in sorted((ROOT / "release/notices").glob("*.txt"))})
    for name, data in payload.items():
        if name.endswith((".ps1", ".md", ".ini", ".txt")) and b"\r\n" in data:
            raise SystemExit(f"package: {name} has CRLF line ends")
    # WinSparkle.dll beside the launcher and its notices (as its publisher wrote them) with the others; its header and
    # import library go to the work folder for the compiler.
    payload.update(update_tools.windows_files(update_cache, work))
    return payload


def linux_files(source_zip: bytes, display: str, profile: bytes) -> dict[str, tuple[bytes, int]]:
    """The Linux archive's files below its top folder, with their modes: the launcher, its icon for the applications
    menu, recomplauncher.json for RecompLauncher (as in the Windows ZIP), and under Source the game's source (the same
    source.zip as the Windows launcher's), the Linux worker, the settings helper, the default keys and the player's
    documents."""
    files = {LINUX_LAUNCHER: ((ROOT / "release/launcher_linux.sh").read_bytes(), 0o755),
             "icon.png": (launcher_icon.png(256), 0o644),
             "recomplauncher.json": (profile, 0o644),
             "Source/source.zip": (source_zip, 0o644),
             "Source/scripts/prepare_linux.sh": ((ROOT / "scripts/prepare_linux.sh").read_bytes(), 0o755),
             "Source/game_settings.py": ((ROOT / "release/game_settings.py").read_bytes(), 0o644),
             "Source/keybinds.ini": ((ROOT / "release/keybinds.ini").read_bytes(), 0o644)}
    files.update({"Source/" + name: (data, 0o644) for name, data in player_documents(display).items()})
    for name, (data, _) in files.items():
        if name.endswith((".sh", ".py", ".md", ".ini", ".txt")) and b"\r\n" in data:
            raise SystemExit(f"package: {name} has CRLF line ends")
    return files


def write_tarball(target: Path, prefix: str, files: dict[str, tuple[bytes, int]]) -> None:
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
            raise SystemExit("package: the Linux archive's contents differ from the approved file list")
        for name, (data, mode) in files.items():
            member = members[prefix + "/" + name]
            if archive.extractfile(member).read() != data or member.mode != mode:
                raise SystemExit(f"package: Linux archive verification failed: {name}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--tools", type=Path, help="the cmake-clang-v1 pack that compiles the launcher")
    parser.add_argument("--allow-dirty", action="store_true",
                        help="accept uncommitted changes; the output is then not for publication")
    parser.add_argument("--update-tools", type=Path, default=update_tools.cache_dir(),
                        help="where the pinned WinSparkle SDK is kept (fetched on first use)")
    parser.add_argument("--feed-url", help="testing: the update feed the launcher reads, in place of the project's")
    parser.add_argument("--public-key", help="testing: the base64 Ed25519 key for --feed-url's updates")
    parser.add_argument("--launcher-art", type=Path, help="embed icon.png, backdrop.jpg and title-logo.png from this folder")
    parser.add_argument("--output", type=Path, default=ROOT / "dist")
    parser.add_argument("--linux-only", action="store_true",
                        help="write only the Linux archive, which needs no compiler on the packaging machine")
    args = parser.parse_args()
    if args.linux_only and (args.tools or args.feed_url or args.public_key or args.launcher_art):
        parser.error("--linux-only builds no Windows launcher")
    tools = None if args.linux_only else find_tools(args.tools)
    build, display = release_version()
    for fw in source_bundle.FRAMEWORKS:
        if source_bundle.dirty(ROOT / fw) and not args.allow_dirty:
            raise SystemExit(f"package: {fw} has uncommitted changes")
    changes = source_bundle.title_dirty()
    if changes and not args.allow_dirty:
        raise SystemExit("package: uncommitted changes; commit them first:\n  " + "\n  ".join(changes[:20]))
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True)

    # The game's source, and the installation it makes.
    entries = source_bundle.collect()
    source_zip = WORK / "source.zip"
    source_bundle.write_zip(entries, source_zip)
    check_bundle(source_zip, entries)
    install_id = sha(source_zip.read_bytes())[:16]
    print(f"source: {len(entries)} files, {source_zip.stat().st_size / 1e6:.1f} MB, installation {install_id}")
    if sync_profile(ROOT / "recomplauncher.json", install_id):
        print(f"recomplauncher.json: now names installation {install_id} (commit it)")
    profile_bytes = (ROOT / "recomplauncher.json").read_bytes()
    check_profile(json.loads(profile_bytes), install_id)
    linux = linux_files(source_zip.read_bytes(), display, profile_bytes)
    linux_tar = f"{PROJECT}-v{display}-Linux-x64.tar.gz"
    out = args.output.resolve()
    if args.linux_only:
        result = WORK / "artifacts"
        result.mkdir()
        write_tarball(result / linux_tar, LINUX_DIR, linux)
        (result / "SHA256SUMS").write_bytes(f"{sha((result / linux_tar).read_bytes())}  {linux_tar}\n".encode("ascii"))
        destination = out / f"{display}-linux-{install_id}"
        if destination.exists():
            raise SystemExit(f"package: {destination} exists already; delete it or choose another --output")
        out.mkdir(parents=True, exist_ok=True)
        shutil.move(str(result), str(destination))
        note = " (uncommitted changes: not for publication)" if args.allow_dirty else ""
        print(f"Linux: {destination / linux_tar}{note}")
        print(f"installation folder: Installations/{install_id}/{SERIAL}")
        print(destination)
        return 0

    # The update channel: the project's feed and key, or a test channel that never takes a release's name.
    official = update_tools.official_key()
    key = args.public_key if args.public_key is not None else official
    feed = update_tools.channel(args.feed_url, key)
    update_tools.sdk(args.update_tools, update_tools.WIN_SDK, download=True)

    payload = support_payload(source_zip.read_bytes(), display, args.update_tools, WORK)
    support = WORK / "support.zip"
    write_archive(support, APP, payload)
    support_hash = sha(support.read_bytes())
    version = support_hash[:16]
    if (feed, key) != (update_tools.OFFICIAL_FEED, official):
        version += "-feed-" + sha(f"{feed}\n{key}".encode())[:12]
    (icon_file, icon_images), images = launcher_art(args.launcher_art)
    if args.launcher_art:
        version += "-art-" + sha(icon_file + b"".join(data for _, data in images.values()))[:12]

    location = (ROOT / "release/install_windows.ps1").read_bytes()
    channel = json.dumps(dict(build=build, version=display, feed=feed, public_key=key), sort_keys=True).encode("ascii")
    (WORK / "location.ps1").write_bytes(location)
    (WORK / "update.json").write_bytes(channel)
    (WORK / "launcher.ico").write_bytes(icon_file)
    (WORK / "launcher.manifest").write_text(MANIFEST, encoding="utf-8", newline="\n")
    for name, data in images.values():
        (WORK / name).write_bytes(data)
    (WORK / "bundle.rc").write_text('1 ICON "launcher.ico"\n1 24 "launcher.manifest"\n201 RCDATA "support.zip"\n'
                                    '202 RCDATA "location.ps1"\n203 RCDATA "update.json"\n' +
                                    "".join(f'{rid} RCDATA "{name}"\n' for rid, (name, _) in images.items()),
                                    encoding="ascii")
    for name in LAUNCHER:
        shutil.copyfile(ROOT / "release" / name, WORK / name)
    (WORK / "channel.h").write_text(
        f"#define MMBC_FEED {json.dumps(feed)}\n#define MMBC_KEY {json.dumps(key)}\n"
        f'#define MMBC_SUPPORT_SHA L"{support_hash}"\n#define MMBC_RUNTIME_ID L"{install_id}"\n'
        f'#define MMBC_VERSION_W L"{display}"\n#define MMBC_BUILD_NUMBER {build}\n#define MMBC_BUILD_W L"{build}"\n'
        f'#define MMBC_RELEASES_W L"https://github.com/{REPOSITORY}/releases"\n', encoding="ascii")
    env = dict(os.environ, PATH=str(tools / "bin") + os.pathsep + os.environ.get("PATH", ""))
    subprocess.run([str(tools / "bin" / "windres.exe"), "-O", "coff", "-i", "bundle.rc", "-o", "bundle.o"],
                   cwd=WORK, env=env, check=True)
    exe = WORK / (APP + ".exe")
    subprocess.run([str(tools / "bin" / "clang++.exe"), "-std=c++20", "-Os", "-static", "-s", "-municode", "-mwindows",
                    # No build time or build id in the exe: the same commit gives the same launcher, byte for byte.
                    "-Wl,--no-insert-timestamp", "-Wl,--build-id=none", "-I.",
                    *[n for n in LAUNCHER if n.endswith(".cpp")], "bundle.o",
                    "-Wl,--delayload=WinSparkle.dll", "WinSparkle.lib", "-ldelayimp", "-o", exe.name,
                    "-lcomdlg32", "-lshell32", "-lgdi32", "-lgdiplus", "-lcomctl32", "-ldwmapi", "-luxtheme",
                    "-luser32", "-ladvapi32", "-lole32", "-lshlwapi"],
                   cwd=WORK, env=env, check=True)
    binary = exe.read_bytes()
    if sorted(windows_resources(binary, 3).values()) != sorted(icon_images.values()):
        raise SystemExit("package: the linked icon differs from the drawn one")
    if windows_resources(binary) != {201: support.read_bytes(), 202: location, 203: channel,
                                     **{rid: data for rid, (_, data) in images.items()}}:
        raise SystemExit("package: the linked resources differ from the packaged inputs")

    out.mkdir(parents=True, exist_ok=True)
    destination = out / f"{display}-{version}"
    if destination.exists():
        raise SystemExit(f"package: {destination} exists already; delete it or choose another --output")
    result = WORK / "artifacts"
    result.mkdir()
    (result / WINDOWS_EXE).write_bytes(binary)
    catalog_zip = f"{PROJECT}-v{display}-Windows-x64.zip"
    write_archive(result / catalog_zip, "", {WINDOWS_EXE: binary, "recomplauncher.json": profile_bytes})
    write_tarball(result / linux_tar, LINUX_DIR, linux)
    written = [WINDOWS_EXE, catalog_zip, linux_tar]
    (result / "SHA256SUMS").write_bytes(
        "".join(f"{sha((result / name).read_bytes())}  {name}\n" for name in written).encode("ascii"))
    shutil.move(str(result), str(destination))
    note = " (uncommitted changes: not for publication)" if args.allow_dirty else ""
    print(f"launcher: {destination / WINDOWS_EXE} ({len(binary) / 1e6:.1f} MB){note}")
    print(f"RecompLauncher: {destination / catalog_zip}{note}")
    print(f"Linux: {destination / linux_tar}{note}")
    print(f"installation folder: Installations/{install_id}/{SERIAL}")
    print(destination)
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        sys.exit(f"package: {exc}")
