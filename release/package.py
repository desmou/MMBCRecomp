#!/usr/bin/env python3
"""Build the Windows launcher and the RecompLauncher ZIP. Neither contains the game.

The launcher carries the public source (release/source_bundle.py) and the setup
worker (scripts/prepare_windows.ps1); on the player's PC it fetches the pinned
build tools and builds the game from the player's own disc
(scripts/build_game.py). This script compiles the launcher with the same
cmake-clang-v1 pack and writes, in dist/:

  Mega-Man-Battle-and-Chase-Recomp-Windows-x64.exe                 the launcher
  Mega-Man-Battle-and-Chase-Recomp-v<version>-RecompLauncher.zip   launcher + recomplauncher.json
  each with a .sha256 beside it.

The installation folder is named after the first 16 digits of the source ZIP's
SHA-256; recomplauncher.json's `done` paths are rewritten to match (commit
that change: it leaves the source, and so the id, as it is). Before anything
is written the title and the frameworks must be at their committed state
(unless --allow-dirty, which marks the output as not for publication), and the
finished launcher's embedded source is read back and checked file by file.

    python release/package.py [--tools <cmake-clang-v1 pack>] [--allow-dirty]
"""
from __future__ import annotations

import argparse
import hashlib
import io
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import source_bundle  # noqa: E402

ROOT = Path(__file__).resolve().parents[1]
DIST = ROOT / "dist"
WORK = ROOT / "build-release"
EXE = "Mega-Man-Battle-and-Chase-Recomp-Windows-x64.exe"
SERIAL = "SLES-00766"
DISC_BIN = "Mega Man - Battle & Chase (Europe).bin"   # the checked copy the installation keeps (keeps_copy)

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


def sha256(path: Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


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


def write_sidecar(path: Path) -> None:
    (path.parent / (path.name + ".sha256")).write_text(f"{sha256(path)}  {path.name}\n", encoding="utf-8",
                                                       newline="\n")


def embedded_zip(exe: Path, expected: bytes) -> None:
    """The source ZIP must sit in the launcher byte for byte."""
    data = exe.read_bytes()
    if data.find(expected) < 0:
        raise SystemExit("package: the launcher does not contain the source ZIP it was built with")


def check_bundle(zip_path: Path, entries) -> None:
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
            if hashlib.sha256(z.read(name)).hexdigest() != listed[name]:
                raise SystemExit(f"package: {name} in the source ZIP does not match its manifest")
            parts = name.split("/")
            if parts[0] not in source_bundle.FRAMEWORKS:
                suffix = os.path.splitext(name)[1].lower()
                if suffix in source_bundle.REFUSED_SUFFIXES or source_bundle.REFUSED_PARTS.intersection(parts[:-1]):
                    raise SystemExit(f"package: refused file in the source ZIP: {name}")


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--tools", type=Path)
    parser.add_argument("--allow-dirty", action="store_true",
                        help="accept uncommitted framework changes; the output is then not for publication")
    args = parser.parse_args()
    tools = find_tools(args.tools)
    version = (ROOT / "VERSION").read_text(encoding="utf-8").strip()
    for fw in source_bundle.FRAMEWORKS:
        if source_bundle.dirty(ROOT / fw) and not args.allow_dirty:
            raise SystemExit(f"package: {fw} has uncommitted changes")
    changes = source_bundle.title_dirty()
    if changes and not args.allow_dirty:
        raise SystemExit("package: uncommitted changes; commit them first:\n  " + "\n  ".join(changes[:20]))
    if WORK.exists():
        shutil.rmtree(WORK)
    WORK.mkdir(parents=True)
    DIST.mkdir(exist_ok=True)

    entries = [(rel, disk) for rel, disk in source_bundle.collect() if rel not in source_bundle.OUTSIDE]
    source_zip = WORK / "source.zip"
    source_bundle.write_zip(entries, source_zip)
    check_bundle(source_zip, entries)
    digest = sha256(source_zip)
    install_id = digest[:16]
    print(f"source: {len(entries)} files, {source_zip.stat().st_size / 1e6:.1f} MB, sha256 {digest}")

    shutil.copyfile(ROOT / "scripts" / "prepare_windows.ps1", WORK / "prepare_windows.ps1")
    (WORK / "launcher.manifest").write_text(MANIFEST, encoding="utf-8", newline="\n")
    icon = ROOT / "psxrecomp" / "assets" / "psxrecomp.ico"
    rc = ["1 24 \"launcher.manifest\"", "201 RCDATA \"source.zip\"", "202 RCDATA \"prepare_windows.ps1\""]
    if icon.is_file():
        shutil.copyfile(icon, WORK / "app.ico")
        rc.insert(0, "1 ICON \"app.ico\"")
    (WORK / "launcher.rc").write_text("\n".join(rc) + "\n", encoding="utf-8", newline="\n")
    env = dict(os.environ, PATH=str(tools / "bin") + os.pathsep + os.environ.get("PATH", ""))
    subprocess.run([str(tools / "bin" / "windres.exe"), "-O", "coff", "-i", "launcher.rc", "-o", "launcher.res"],
                   cwd=WORK, env=env, check=True)
    exe = DIST / EXE
    subprocess.run([str(tools / "bin" / "clang++.exe"), "-std=c++20", "-O2", "-static", "-municode", "-mwindows",
                    f'-DMMBC_SUPPORT_SHA=L"{digest}"', f'-DMMBC_VERSION=L"{version}"',
                    str(ROOT / "launcher" / "Launcher.cpp"), str(WORK / "launcher.res"), "-o", str(exe),
                    "-lcomctl32", "-lcomdlg32", "-lshell32", "-lole32", "-luser32", "-lgdi32", "-s",
                    # No build time in the exe: the same commit gives the same launcher, byte for byte.
                    "-Wl,--no-insert-timestamp"],
                   env=env, check=True)
    embedded_zip(exe, source_zip.read_bytes())
    write_sidecar(exe)

    config = json.loads((ROOT / "recomplauncher.json").read_text(encoding="utf-8"))
    region = f"{{data}}/Installations/{install_id}/{SERIAL}"
    done = f"{region}/ready"
    config["prepare"]["done"] = [done, f"{region}/disc/{DISC_BIN}"]
    launcher_json = json.dumps(config, indent=2, ensure_ascii=False) + "\n"
    if (ROOT / "recomplauncher.json").read_text(encoding="utf-8") != launcher_json:
        (ROOT / "recomplauncher.json").write_text(launcher_json, encoding="utf-8", newline="\n")
        print(f"recomplauncher.json: done -> {done}")
    bundle = DIST / f"Mega-Man-Battle-and-Chase-Recomp-v{version}-RecompLauncher.zip"
    with zipfile.ZipFile(bundle, "w", compression=zipfile.ZIP_DEFLATED) as z:
        for name, data in ((EXE, exe.read_bytes()), ("recomplauncher.json", launcher_json.encode("utf-8")),
                           ("LICENSE", (ROOT / "LICENSE").read_bytes()),
                           ("THIRD_PARTY.md", (ROOT / "THIRD_PARTY.md").read_bytes())):
            info = zipfile.ZipInfo(name, date_time=(2026, 1, 1, 0, 0, 0))
            info.compress_type = zipfile.ZIP_DEFLATED
            z.writestr(info, data)
    write_sidecar(bundle)
    note = " (uncommitted changes: not for publication)" if args.allow_dirty else ""
    print(f"launcher: {exe} ({exe.stat().st_size / 1e6:.1f} MB){note}")
    print(f"RecompLauncher: {bundle}{note}")
    print(f"installation folder: Installations/{install_id}/{SERIAL}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
