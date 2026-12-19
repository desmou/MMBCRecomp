#!/usr/bin/env python3
"""The public source the player's PC builds the game from.

The release carries no game: the setup on the player's PC builds it from this
source and the player's own disc. This module lists that source and writes it
out, as a folder (for a build test) or a ZIP (for the launcher to embed).

What goes in:
  - the title's own files: what git tracks or would track (`.gitignore`
    honoured), so `disc/`, `build/` and `saves/` never enter;
  - `psxrecomp/` and `recomp-ui/` as their pinned commits track them, nested
    submodules included, less what a build does not read (documentation,
    tests and fixtures, framework development tools);
  - the dependency archives the build would otherwise download (VENDOR),
    from PSXRecomp's own pins in third_party/deps.manifest and checked
    against their SHA-256, so the player's build downloads nothing but its
    tools (build_game.py sets PSX_DEPS_OFFLINE).

Guards: a file in the title's own tree with a disc, save or program suffix is
refused, as is any file under a folder a build or a disc writes. Every file
must be a regular file. The written bundle lists every file with its SHA-256
in SOURCE_MANIFEST.txt, with the commits it came from.
"""
from __future__ import annotations

import argparse
import hashlib
import os
from pathlib import Path, PurePosixPath
import shutil
import subprocess
import sys
import urllib.request
import zipfile

ROOT = Path(__file__).resolve().parents[1]
FRAMEWORKS = ("psxrecomp", "recomp-ui")
# Title files that are not source: recomplauncher.json names the installation the source makes (release/package.py
# keeps its id in step), so it can change without the source changing.
OUTSIDE = ("recomplauncher.json",)
# Title files the game's build does not read: the launcher (the shared launcher's copy, src/recomp-launcher) and its
# release tooling and tests, and the documents. They stay out of the bundle, so a change to them keeps the installation
# the launcher builds (its id is the bundle's digest).
NOT_BUILT = ("release/", "docs/", "README.md", ".gitattributes", ".gitignore", "src/recomp-launcher/",
             "src/recomp-launcher.txt", "tests/", "scripts/update_launcher.py")


def built(rel: str) -> bool:
    return rel not in OUTSIDE and not rel.startswith(NOT_BUILT)

# Never in the title's own tree: disc images and tracks, saves, programs.
REFUSED_SUFFIXES = {".bin", ".cue", ".iso", ".chd", ".img", ".ccd", ".sub", ".sbi", ".ecm", ".pbp",
                    ".mcd", ".mcr", ".srm", ".state", ".exe", ".dll", ".elf", ".psx", ".cpe", ".zip", ".7z",
                    ".pyc"}
REFUSED_PARTS = {"disc", "build", "saves", "dist", "work", "generated", "build-package"}

# Pinned in psxrecomp/third_party/deps.manifest, not in the framework tree, needed by this build. libchdr is
# vendored already; SDL3 and zlib come prebuilt in the toolchain pack; netplay and OpenXR are off.
VENDOR = ("psx_libwebp",)
VENDOR_CACHE = ROOT / "build" / "deps-cache"

# Framework paths a build of this title does not read.
FRAMEWORK_PRUNE = (
    "psxrecomp/docs/",
    "psxrecomp/accuracy/",
    "psxrecomp/tests/",
    # recompiler/tests and runtime/tests stay: the recompiler's CMake declares
    # their test programs whether or not tests are built.
    "psxrecomp/runtime/tests/fixtures/",
    "psxrecomp/recompiler/lib/ELFIO/tests/",
    "psxrecomp/recompiler/lib/ELFIO/examples/",
    "psxrecomp/recompiler/lib/toml11/tests/",
    "psxrecomp/tools/tests/",
    "psxrecomp/.cache/",
    "psxrecomp/.github/",
    "recomp-ui/.github/",
    "recomp-ui/docs/",
    "recomp-ui/tests/",
)


def git_files(repo: Path, *args: str) -> list[str]:
    out = subprocess.run(["git", "-C", str(repo), "ls-files", "-z", *args],
                         check=True, capture_output=True).stdout.decode("utf-8")
    return [f for f in out.split("\0") if f]


def commit(repo: Path) -> str:
    return subprocess.run(["git", "-C", str(repo), "rev-parse", "HEAD"],
                          capture_output=True, text=True).stdout.strip() or "uncommitted"


def dirty(repo: Path) -> list[str]:
    out = subprocess.run(["git", "-C", str(repo), "status", "--porcelain", "--ignore-submodules=none"],
                         check=True, capture_output=True, text=True).stdout
    return [line for line in out.splitlines() if line.strip()]


def title_dirty() -> list[str]:
    """Uncommitted changes in the title's own tree, OUTSIDE excepted."""
    return [line for line in dirty(ROOT) if line[3:].strip('"') not in OUTSIDE]


def title_commit() -> str:
    """The last commit that changed the source: a commit that changes only files outside it keeps the bundle, and so
    the installation id, as it was."""
    out = subprocess.run(["git", "-C", str(ROOT), "log", "-1", "--format=%H", "--", ".",
                          *[f":(exclude){name.rstrip('/')}" for name in OUTSIDE + NOT_BUILT]],
                         capture_output=True, text=True).stdout.strip()
    if not out:
        return "uncommitted"
    changed = [line for line in title_dirty() if built(line[3:].strip('"').split(" -> ")[-1])]
    return out + "-modified" if changed else out


def collect(full: bool = False) -> list[tuple[str, Path]]:
    """(path in the bundle, file on disk), sorted."""
    files: dict[str, Path] = {}
    for rel in git_files(ROOT, "--cached", "--others", "--exclude-standard"):
        if rel in FRAMEWORKS:
            continue  # the submodule entries themselves
        pure = PurePosixPath(rel)
        if pure.parts[0] in FRAMEWORKS or not built(rel):
            continue
        if REFUSED_PARTS.intersection(pure.parts[:-1]) or pure.suffix.lower() in REFUSED_SUFFIXES:
            raise SystemExit(f"source_bundle: refused, not public source: {rel}")
        files[rel] = ROOT / rel
    for framework in FRAMEWORKS:
        for rel in git_files(ROOT / framework, "--recurse-submodules"):
            path = f"{framework}/{rel}"
            if not full and path.startswith(FRAMEWORK_PRUNE):
                continue
            files[path] = ROOT / framework / rel
    for rel, disk in vendored():
        files.setdefault(rel, disk)
    for rel, disk in files.items():
        if not disk.is_file() or disk.is_symlink():
            raise SystemExit(f"source_bundle: not a regular file: {rel}")
    return sorted(files.items())


def sha256_of(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def vendored() -> list[tuple[str, Path]]:
    """VENDOR's archives, fetched once into VENDOR_CACHE and checked against their pins."""
    pins = {}
    for line in (ROOT / "psxrecomp" / "third_party" / "deps.manifest").read_text(encoding="utf-8").splitlines():
        fields = line.split()
        if len(fields) == 4 and not line.startswith("#"):
            pins[fields[0]] = fields[1:]
    out = []
    for name in VENDOR:
        if name not in pins:
            raise SystemExit(f"source_bundle: {name} has no pin in psxrecomp/third_party/deps.manifest")
        file, sha, url = pins[name]
        rel = f"psxrecomp/third_party/{file}"
        disk = ROOT / rel
        if not disk.is_file():
            disk = VENDOR_CACHE / file
            if not disk.is_file() or sha256_of(disk) != sha:
                VENDOR_CACHE.mkdir(parents=True, exist_ok=True)
                part = disk.with_name(file + ".part")
                print(f"source_bundle: fetching {url}", file=sys.stderr)
                with urllib.request.urlopen(url, timeout=120) as response, part.open("wb") as f:
                    shutil.copyfileobj(response, f)
                part.replace(disk)
        if sha256_of(disk) != sha:
            raise SystemExit(f"source_bundle: {file} does not match its pin {sha}")
        out.append((rel, disk))
    return out


def manifest(entries: list[tuple[str, Path]]) -> str:
    lines = ["# Public source of Mega Man Battle & Chase Recomp, as built on the player's PC.",
             f"# title {title_commit()}"]
    lines += [f"# {fw} {commit(ROOT / fw)}" for fw in FRAMEWORKS]
    for rel, disk in entries:
        lines.append(f"{hashlib.sha256(disk.read_bytes()).hexdigest()}  {rel}")
    return "\n".join(lines) + "\n"


def write_folder(entries, dest: Path) -> None:
    if dest.exists() and any(dest.iterdir()):
        raise SystemExit(f"source_bundle: {dest} is not empty")
    for rel, disk in entries:
        out = dest / rel
        out.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(disk, out)
        if os.access(disk, os.X_OK) and disk.suffix in ("", ".sh", ".py"):
            out.chmod(0o755)
    (dest / "SOURCE_MANIFEST.txt").write_text(manifest(entries), encoding="utf-8", newline="\n")


def write_zip(entries, dest: Path) -> None:
    with zipfile.ZipFile(dest, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for rel, disk in entries:
            info = zipfile.ZipInfo(rel, date_time=(2026, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            info.external_attr = (0o755 if os.access(disk, os.X_OK) and disk.suffix in ("", ".sh", ".py")
                                  else 0o644) << 16
            z.writestr(info, disk.read_bytes())
        info = zipfile.ZipInfo("SOURCE_MANIFEST.txt", date_time=(2026, 1, 1, 0, 0, 0))
        info.compress_type = zipfile.ZIP_DEFLATED
        z.writestr(info, manifest(entries))


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    out = parser.add_mutually_exclusive_group(required=True)
    out.add_argument("--folder", type=Path, help="write the source into this new or empty folder")
    out.add_argument("--zip", type=Path, help="write the source as this ZIP")
    out.add_argument("--list", action="store_true", help="print the files and their total size")
    parser.add_argument("--full", action="store_true", help="keep the framework files a build does not read")
    parser.add_argument("--allow-dirty", action="store_true",
                        help="accept uncommitted framework changes (never for a published release)")
    args = parser.parse_args()
    for fw in FRAMEWORKS:
        changes = dirty(ROOT / fw)
        if changes and not args.allow_dirty:
            raise SystemExit(f"source_bundle: {fw} has uncommitted changes:\n  " + "\n  ".join(changes[:10]))
    entries = collect(args.full)
    if args.list:
        total = sum(disk.stat().st_size for _, disk in entries)
        for rel, _ in entries:
            print(rel)
        print(f"{len(entries)} files, {total / 1e6:.1f} MB", file=sys.stderr)
    elif args.folder:
        write_folder(entries, args.folder)
        print(f"{len(entries)} files -> {args.folder}")
    else:
        write_zip(entries, args.zip)
        print(f"{len(entries)} files -> {args.zip} ({args.zip.stat().st_size / 1e6:.1f} MB)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
