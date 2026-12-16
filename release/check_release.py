"""Check a release folder before it is published: the files the packager actually wrote, not a list of expected names.

  python release/check_release.py dist/<release folder> [--platforms windows-x64,linux-x64] [--live]

Fails, with one line per problem, when a file is not one of the release's kinds, when a supported system and processor
does not have exactly one package or has one with the wrong extension, when a package is not a valid archive or lacks the
program or recomplauncher.json a launcher starts, when a Linux program is not executable, when the Linux archive's
source.zip would build another installation than recomplauncher.json names, when SHA256SUMS or appcast.xml disagree with
the files, or when a catalog pattern in release/launcher-catalogs.json matches no package, several, or the package of
another system. --live also reads the live catalogs and reports how they would pick from this folder; that report never
changes the result, since this repository does not keep those catalogs.
"""
import argparse
import hashlib
import io
import json
from pathlib import Path, PurePosixPath
import re
import stat
import sys
import tarfile
import urllib.request
import zipfile
import xml.etree.ElementTree as ET

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "release"))
import package  # noqa: E402

PROJECT = "Mega-Man-Battle-and-Chase-Recomp"
# Catalog packages, one per system and processor, named PROJECT-v<version>-<System>-<processor>.<extension>.
PLATFORMS = {
    "windows-x64": {"os": "windows", "label": "Windows-x64", "extension": "zip", "program": package.WINDOWS_EXE},
    "linux-x64": {"os": "linux", "label": "Linux-x64", "extension": "tar.gz", "program": package.LINUX_LAUNCHER},
}
PACKAGE = re.compile(rf"^{PROJECT}-v(?P<version>[0-9]+\.[0-9]+\.[0-9]+(?:-[0-9A-Za-z.]+)?)-(?P<label>[A-Za-z]+-[A-Za-z0-9_]+)"
                     r"\.(?P<extension>zip|tar\.gz|tar\.xz|tar\.zst|7z|AppImage)$")
# The standalone Windows launcher and its update feed: not catalog packages, and kept under the same name each release
# so the update feed and older launchers find it.
STANDALONE = package.WINDOWS_EXE
SUMS, FEED = "SHA256SUMS", "appcast.xml"
WINDOWS_PROGRAM = (".exe", ".cmd", ".bat")
# What the Linux launcher and its worker run after the archive is unpacked, below its one top folder.
LINUX_EXECUTABLES = (package.LINUX_LAUNCHER, "Source/scripts/prepare_linux.sh")
LINUX_FILES = ("icon.png", "Source/game_settings.py", "Source/keybinds.ini")


def wild(pattern, name):
    """RecompLauncher's file pattern: * any run of characters, ? one, letter case ignored."""
    regex = "".join(".*" if c == "*" else "." if c == "?" else re.escape(c) for c in pattern.lower())
    return re.fullmatch(regex, name.lower(), re.S) is not None


def infer_platform(filename):
    """Quiver's reading of a file name: (system, processor)."""
    s = filename.lower()
    if re.search(r"windows|(?<!dar)win(?:32|64)|(?:^|[^a-z])win(?:[^a-z]|$)|\.exe$|\.msi$|\.bat$|\.cmd$", s):
        os_ = "windows"
    elif re.search(r"linux|appimage|flatpak|steamdeck|\.deb$|\.rpm$", s):
        os_ = "linux"
    elif re.search(r"macos|darwin|osx|(?:^|[^a-z])mac(?:[^a-z]|$)|\.dmg$", s):
        os_ = "macos"
    else:
        os_ = "unknown"
    if re.search(r"aarch64|arm64", s):
        arch = "arm64"
    elif re.search(r"x86[_-]64|amd64|x64|(?<!dar)win(?:dows)?[ _.-]?64|linux[ _.-]?64|(?:^|[^a-z0-9])64[ _-]?bit", s):
        arch = "x64"
    else:
        arch = "unknown"
    return os_, arch


def first_program(programs, os_):
    """The entry of start.program or prepare.program RecompLauncher runs on a system."""
    for program in programs:
        if program.lower().endswith(WINDOWS_PROGRAM) == (os_ == "windows"):
            return program
    return None


def safe(name):
    path = PurePosixPath(name)
    return not path.is_absolute() and ".." not in path.parts and "\\" not in name


def hoisted(names):
    """The archive's paths below its one top folder, as launchers unpack it ('' when there is none)."""
    tops = {PurePosixPath(n).parts[0] for n in names if PurePosixPath(n).parts}
    if len(tops) == 1 and any(len(PurePosixPath(n).parts) > 1 for n in names):
        return tops.pop() + "/"
    return ""


def read_archive(path, extension):
    """{path below the top folder: (data, mode, is_file)} of a zip or tar; raises ValueError for an invalid archive."""
    entries = {}
    try:
        if extension == "zip":
            with zipfile.ZipFile(path) as archive:
                bad = archive.testzip()
                if bad:
                    raise ValueError(f"{bad} is damaged")
                for info in archive.infolist():
                    mode = info.external_attr >> 16
                    entries[info.filename.rstrip("/")] = (None if info.is_dir() else archive.read(info), mode, not info.is_dir())
        else:
            with tarfile.open(path, "r:" + extension.split(".")[1]) as archive:
                for member in archive.getmembers():
                    if not (member.isfile() or member.isdir()):
                        raise ValueError(f"{member.name} is a link or device, which launchers do not unpack the same way")
                    data = archive.extractfile(member).read() if member.isfile() else None
                    entries[member.name.rstrip("/")] = (data, member.mode, member.isfile())
    except (zipfile.BadZipFile, tarfile.TarError, EOFError, OSError, ValueError) as exc:
        raise ValueError(f"not a valid {extension} archive ({exc})") from exc
    unsafe = [name for name in entries if not safe(name)]
    if unsafe:
        raise ValueError(f"unsafe paths {unsafe[:3]}")
    top = hoisted(list(entries))
    return {name[len(top):]: value for name, value in entries.items() if name.startswith(top) and name != top.rstrip("/")}


def classify(names, version):
    """{platform: [file]} for the catalog packages, plus the problems with the other files."""
    packages, problems = {}, []
    for name in names:
        if name in (STANDALONE, SUMS, FEED):
            continue
        match = PACKAGE.match(name)
        if not match:
            problems.append(f"{name}: not one of this release's file kinds ({PROJECT}-v<version>-<System>-<processor>.<extension>, "
                            f"{STANDALONE}, {SUMS} or {FEED})")
            continue
        if match["version"] != version:
            problems.append(f"{name}: carries version {match['version']}, but this release is {version}")
        platform = next((key for key, p in PLATFORMS.items() if p["label"].lower() == match["label"].lower()), None)
        if platform is None:
            problems.append(f"{name}: {match['label']} is not a system and processor this project releases for")
            continue
        packages.setdefault(platform, []).append(name)
    return packages, problems


def check_package(folder, name, platform, problems):
    """The package's manifest, after checking it holds what its launchers start."""
    spec = PLATFORMS[platform]
    try:
        files = read_archive(folder / name, spec["extension"])
    except ValueError as exc:
        problems.append(f"{name}: {exc}")
        return None
    def need(path, executable=False):
        entry = files.get(path)
        if entry is None or not entry[2]:
            problems.append(f"{name}: {path} is missing after unpacking")
            return None
        if executable and not entry[1] & 0o111:
            problems.append(f"{name}: {path} is not executable (mode {stat.filemode(entry[1] | stat.S_IFREG)})")
        return entry[0]
    raw = need("recomplauncher.json")
    manifest = None
    if raw is not None:
        try:
            manifest = json.loads(raw)
        except ValueError as exc:
            problems.append(f"{name}: recomplauncher.json does not parse ({exc})")
    if spec["os"] == "windows":
        binary = need(spec["program"])
        if binary is not None:
            try:
                package.check_windows_launcher(binary)
            except ValueError as exc:
                problems.append(f"{name}: {spec['program']}: {exc}")
    else:
        for path in LINUX_EXECUTABLES:
            need(path, executable=True)
        for path in LINUX_FILES:
            need(path)
        # The installation is named after source.zip's digest: it must be the one recomplauncher.json's done paths name.
        source = need("Source/source.zip")
        if source is not None and manifest is not None:
            done = " ".join(manifest.get("prepare", {}).get("done", []))
            install_id = hashlib.sha256(source).hexdigest()[:16]
            if f"/Installations/{install_id}/" not in done:
                problems.append(f"{name}: Source/source.zip builds installation {install_id}, which recomplauncher.json's "
                                f"prepare.done does not name")
    if manifest is not None:
        for step in ("start", "prepare"):
            programs = manifest.get(step, {}).get("program", [])
            chosen = first_program(programs, spec["os"])
            if chosen is None:
                problems.append(f"{name}: recomplauncher.json's {step}.program names no program for {spec['os']}: {programs}")
            elif chosen != spec["program"]:
                problems.append(f"{name}: RecompLauncher would run {chosen} on {spec['os']}, not {spec['program']}")
            else:
                need(chosen, executable=spec["os"] != "windows")
    return raw


def check_sums(folder, names, problems):
    path = folder / SUMS
    if not path.is_file():
        problems.append(f"{SUMS} is missing")
        return
    listed = {}
    for line in path.read_text(encoding="ascii").splitlines():
        match = re.fullmatch(r"([0-9a-f]{64})  (\S+)", line)
        if not match:
            problems.append(f"{SUMS}: unreadable line {line!r}")
            continue
        listed[match[2]] = match[1]
    for name in sorted(set(names) - {SUMS, FEED}):
        if name not in listed:
            problems.append(f"{SUMS} does not list {name}")
        elif hashlib.sha256((folder / name).read_bytes()).hexdigest() != listed[name]:
            problems.append(f"{name}: its SHA-256 differs from {SUMS}")
    for name in sorted(set(listed) - set(names)):
        problems.append(f"{SUMS} lists {name}, which is not in the folder")


def check_feed(folder, version, problems, notes):
    path = folder / FEED
    if not path.is_file():
        notes.append(f"{FEED} is not there yet: sign the release (release/update_tools.py sign) before publishing it")
        return
    exe = folder / STANDALONE
    try:
        item = ET.parse(path).getroot().find("channel/item")
        enclosure = item.find("enclosure")
    except (ET.ParseError, AttributeError) as exc:
        problems.append(f"{FEED}: does not parse ({exc})")
        return
    sparkle = "{http://www.andymatuschak.org/xml-namespaces/sparkle}"
    if enclosure is None:
        problems.append(f"{FEED}: has no download")
        return
    if not enclosure.get("url", "").endswith(f"/v{version}/{STANDALONE}"):
        problems.append(f"{FEED}: downloads {enclosure.get('url')}, not v{version}'s {STANDALONE}")
    if enclosure.get(sparkle + "shortVersionString") != version:
        problems.append(f"{FEED}: is for version {enclosure.get(sparkle + 'shortVersionString')}, not {version}")
    if exe.is_file() and enclosure.get("length") != str(exe.stat().st_size):
        problems.append(f"{FEED}: gives {STANDALONE} {enclosure.get('length')} bytes, but it has {exe.stat().st_size}")


def check_selectors(names, packages, catalogs, problems):
    """Each catalog pattern must pick exactly the package of its own system."""
    for catalog, entry in catalogs.items():
        if not isinstance(entry, dict):
            continue
        for platform, selector in entry.get("assets", {}).items():
            pattern = selector.get("pattern")
            if pattern is None:
                continue
            own = packages.get(platform, [])
            picked = [name for name in names if wild(pattern, name)]
            where = f"{catalog} {entry.get('entry')} assets.{PLATFORMS.get(platform, {}).get('os', platform)} ({selector.get('status')})"
            if not picked:
                problems.append(f"{where}: {pattern} matches no file of this release{'; the package is ' + own[0] if own else ''}")
            elif len(picked) > 1:
                problems.append(f"{where}: {pattern} matches {len(picked)} files: {', '.join(picked)}")
            elif picked[0] not in own:
                problems.append(f"{where}: {pattern} matches {picked[0]}, which is not the {platform} package")


def check(folder, platforms, catalogs, version):
    """(problems, notes, manifests by package) for a release folder."""
    problems, notes = [], []
    names = sorted(p.name for p in folder.iterdir() if p.is_file())
    if any(p.is_dir() for p in folder.iterdir()):
        problems.append("the release folder holds folders, which are not uploaded")
    packages, found = classify(names, version)
    problems += found
    for platform in platforms:
        own = packages.get(platform, [])
        spec = PLATFORMS[platform]
        if not own:
            problems.append(f"no {platform} package: expected {PROJECT}-v{version}-{spec['label']}.{spec['extension']}")
        elif len(own) > 1:
            problems.append(f"{len(own)} {platform} packages, where launchers need one: {', '.join(own)}")
    manifests = {}
    for platform, own in packages.items():
        spec = PLATFORMS[platform]
        for name in own:
            if platform not in platforms:
                problems.append(f"{name}: {platform} is not one of the systems this check was given ({', '.join(platforms)})")
            if not name.endswith("." + spec["extension"]):
                problems.append(f"{name}: a {platform} package is a .{spec['extension']}")
                continue
            if infer_platform(name) != (spec["os"], "x64"):
                problems.append(f"{name}: launchers that read the name take it for {infer_platform(name)}")
            manifests[name] = check_package(folder, name, platform, problems)
    if len({m for m in manifests.values() if m is not None}) > 1:
        problems.append("the packages carry different recomplauncher.json files")
    if "windows-x64" in platforms:
        if STANDALONE not in names:
            problems.append(f"the standalone launcher {STANDALONE} is missing")
        else:
            try:
                package.check_windows_launcher((folder / STANDALONE).read_bytes())
            except ValueError as exc:
                problems.append(f"{STANDALONE}: {exc}")
            check_feed(folder, version, problems, notes)
    check_sums(folder, names, problems)
    # Only the patterns of the systems this folder is for: a Linux-only build has no Windows package to match.
    selectors = {name: dict(entry, assets={p: s for p, s in entry.get("assets", {}).items() if p in platforms})
                 for name, entry in catalogs.items() if isinstance(entry, dict)}
    check_selectors(names, packages, selectors, problems)
    return problems, notes


def fetch_json(url):
    request = urllib.request.Request(url, headers={"User-Agent": "release-check"})
    with urllib.request.urlopen(request, timeout=60) as response:
        return json.load(io.TextIOWrapper(response, encoding="utf-8"))


def live_report(names, catalogs):
    """Lines saying what each live catalog lists and how it would pick from these files."""
    lines = []
    rl = catalogs["recomplauncher"]
    try:
        entry = next(app for app in fetch_json(rl["catalog"])["apps"] if app.get("id") == rl["entry"])
        lines.append(f"RecompLauncher {rl['entry']}: tag {entry.get('tag')}, systems {entry.get('systems')}, "
                     f"assets {json.dumps(entry.get('assets'))}, files {json.dumps({k: v.get('name') for k, v in (entry.get('files') or {}).items()})}")
        for platform, selector in rl["assets"].items():
            os_ = PLATFORMS[platform]["os"]
            live = (entry.get("assets") or {}).get(os_)
            picked = [n for n in names if live and wild(live, n)]
            if live is None:
                said = [n for n in names if infer_platform(n)[0] == os_ and n not in (STANDALONE,)]
                lines.append(f"  {os_}: no pattern; the launcher would guess from names: {said or 'nothing'} "
                             f"(expected {selector['status']} pattern {selector.get('pattern')})")
            else:
                lines.append(f"  {os_}: {live} -> {picked or 'no match'}"
                             + ("" if live == selector.get("pattern") else f" (this repository expects {selector.get('pattern')})"))
    except Exception as exc:  # a report only
        lines.append(f"RecompLauncher: could not read the catalog ({exc})")
    q = catalogs.get("quiver")
    if q is None:
        return lines
    try:
        app = fetch_json(q["catalog"])["entry"]
        releases = fetch_json(q["catalog"] + "/releases")["items"]
        lines.append(f"Quiver {q['entry']}: supportedOS {app.get('supportedOS')}, verified {json.dumps(app.get('verified'))}, "
                     f"preferredExecutables {json.dumps((app.get('launcher') or {}).get('preferredExecutables'))}")
        for release in releases:
            lines.append(f"  {release.get('version')}{' (prerelease)' if release.get('prerelease') else ''}: offers "
                         f"{[a['filename'] for a in release.get('assets', [])]}")
        lines.append("  this release's files as Quiver reads them: "
                     + ", ".join(f"{n} -> {'/'.join(infer_platform(n))}" for n in names if n not in (SUMS, FEED)))
    except Exception as exc:  # a report only
        lines.append(f"Quiver: could not read the catalog ({exc})")
    return lines


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--platforms", default=",".join(PLATFORMS),
                        help="the systems this folder must have a package for (default: all the project releases for)")
    parser.add_argument("--catalogs", type=Path, default=ROOT / "release/launcher-catalogs.json")
    parser.add_argument("--version", help="default: release/version.txt's")
    parser.add_argument("--live", action="store_true", help="also report what the live catalogs would pick")
    args = parser.parse_args()
    platforms = [p for p in args.platforms.split(",") if p]
    unknown = sorted(set(platforms) - set(PLATFORMS))
    if unknown:
        parser.error(f"unknown platforms {unknown}; known: {sorted(PLATFORMS)}")
    version = args.version or (ROOT / "release/version.txt").read_text(encoding="ascii").split()[1]
    catalogs = json.loads(args.catalogs.read_text(encoding="utf-8"))
    if not args.folder.is_dir():
        sys.exit(f"release check: {args.folder} is not a folder")
    problems, notes = check(args.folder, platforms, catalogs, version)
    names = sorted(p.name for p in args.folder.iterdir() if p.is_file())
    for name in names:
        print(f"  {name}")
    for note in notes:
        print(f"note: {note}")
    if args.live:
        print("Live catalogs (a report only; this repository does not keep them):")
        for line in live_report(names, catalogs):
            print("  " + line)
    if problems:
        for problem in problems:
            print(f"release check: {problem}", file=sys.stderr)
        sys.exit(1)
    print(f"Release {version} checked: {len(names)} files, packages for {', '.join(platforms)}")


if __name__ == "__main__":
    main()
