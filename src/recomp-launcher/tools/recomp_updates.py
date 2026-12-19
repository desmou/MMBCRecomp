"""Verify the Windows updater SDK, configure the release channel and sign a release's update feed.

  python release/update_tools.py                      fetch and verify the pinned WinSparkle SDK
  python release/update_tools.py sign DIST [--key F]  write DIST/appcast.xml for the launcher in DIST, signed with
                                                      the private update key (default: <env>_UPDATE_KEY or
                                                      ~/.config/<id>/update-signing.key, with env and id
                                                      from release/game.json: its maintainer_folder
                                                      in place of id when it has one)
  Testing: sign --public-key K --download-url URL signs with a test key for a launcher built with --public-key K, and
  points the feed at URL in place of the release's download.
"""
import argparse
import base64
import hashlib
import html
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
from urllib.parse import urlsplit
import urllib.request
from xml.sax.saxutils import quoteattr
import zipfile
import recomp_profile

WIN_SDK = ("https://github.com/vslavik/winsparkle/releases/download/v0.9.4/WinSparkle-0.9.4.zip",
           "6037df37fc263bd1650a1c4949681a9d40ffe991d01f35892a406cb5d103c976")
WIN_ROOT = "WinSparkle-0.9.4/"
GAME = recomp_profile.game()
REPOSITORY = "https://github.com/" + GAME["repository"]
OFFICIAL_FEED = REPOSITORY + "/releases/latest/download/appcast.xml"
PUBLIC_KEY_FILE = recomp_profile.root() / "release/update-public-key.txt"
APP = GAME["app"]
EXE = recomp_profile.windows_exe(GAME)


def cache_dir():
    return Path(os.environ.get(GAME["env"] + "_UPDATE_TOOLS", Path.home() / ".cache" / recomp_profile.maintainer_folder(GAME) / "update-tools"))


def private_key_file():
    return Path(os.environ.get(GAME["env"] + "_UPDATE_KEY", Path.home() / ".config" / recomp_profile.maintainer_folder(GAME) / "update-signing.key"))


def official_key(text=None):
    """The project's public update key (base64 Ed25519), as committed in release/update-public-key.txt."""
    value = (text if text is not None else PUBLIC_KEY_FILE.read_text(encoding="ascii")).strip()
    validate_key(value)
    return value


def sdk(cache, spec, download=False):
    url, digest = spec
    path = cache / url.rsplit("/", 1)[1]
    if download and not path.exists():
        cache.mkdir(parents=True, exist_ok=True)
        with tempfile.TemporaryDirectory(dir=cache) as tmp:
            pending = Path(tmp) / path.name
            with urllib.request.urlopen(url, timeout=90) as response, pending.open("wb") as out:
                shutil.copyfileobj(response, out)
            with pending.open("rb") as stream:
                if hashlib.file_digest(stream, "sha256").hexdigest() != digest:
                    raise ValueError(f"Unexpected publisher digest for {path.name}")
            pending.replace(path)
    if not path.is_file():
        raise ValueError(f"Missing {path.name}. Run release/update_tools.py to fetch the pinned updater SDK.")
    with path.open("rb") as stream:
        if hashlib.file_digest(stream, "sha256").hexdigest() != digest:
            raise ValueError(f"Unexpected publisher digest for {path.name}")
    return path


def validate_url(value):
    url = urlsplit(value)
    # Accessing port also checks its syntax and range.
    _ = url.port
    if (not value.isascii() or not url.hostname or url.username is not None or url.password is not None
            or url.query or url.fragment or any(ord(ch) < 33 or ch in '\\"<>\\\\' for ch in value)
            or not (url.scheme == "https" or url.scheme == "http" and url.hostname in ("127.0.0.1", "localhost", "::1"))):
        raise ValueError("Use an HTTPS update URL. HTTP is allowed only for loopback testing.")
    return value


def validate_key(key):
    try:
        if len(base64.b64decode(key, validate=True)) == 32:
            return key
    except ValueError:
        pass
    raise ValueError("Provide the base64 Ed25519 public key for this update feed.")


def validate_channel(url, key):
    if not url and not key:
        return
    validate_url(url)
    validate_key(key)


def channel(feed, public_key):
    url = (OFFICIAL_FEED if public_key else "") if feed is None else feed
    validate_channel(url, public_key)
    return url


def windows_files(cache, development=None):
    sources = {"WinSparkle.dll": "x64/Release/WinSparkle.dll", "Notices/WinSparkle.txt": "COPYING",
               "Notices/WinSparkle-expat.txt": "COPYING.expat"}
    with zipfile.ZipFile(sdk(cache, WIN_SDK)) as archive:
        if development is not None:
            for file in ("include/winsparkle.h", "include/winsparkle-version.h", "x64/Release/WinSparkle.lib"):
                (development / Path(file).name).write_bytes(archive.read(WIN_ROOT + file))
        return {name: archive.read(WIN_ROOT + file) for name, file in sources.items()}


def signing_tool(cache):
    tool = cache / "tool/winsparkle-tool.exe"
    with zipfile.ZipFile(sdk(cache, WIN_SDK)) as archive:
        data = archive.read(WIN_ROOT + "bin/winsparkle-tool.exe")
    if not tool.is_file() or tool.read_bytes() != data:
        tool.parent.mkdir(parents=True, exist_ok=True)
        tool.write_bytes(data)
    return tool


def notes_summary(notes):
    """The release notes' text before the Download section, as HTML paragraphs for the update dialog."""
    body = notes.split("### Download", 1)[0]
    lines = [line for line in body.splitlines()[1:] if line.strip() and not line.startswith(">")]
    paragraphs = []
    for line in lines:
        text = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", line.lstrip("#- ").strip())
        text = text.replace("*", "").replace("`", "")
        paragraphs.append(("<h3>%s</h3>" if line.startswith("#") else "<p>%s</p>") % html.escape(text))
    return "".join(paragraphs)


def appcast(build, version, exe_size, signature, notes, url=None):
    url = url or f"{REPOSITORY}/releases/download/v{version}/{EXE}"
    return (
        "<?xml version='1.0' encoding='utf-8'?>\n"
        '<rss xmlns:sparkle="http://www.andymatuschak.org/xml-namespaces/sparkle" version="2.0">\n'
        "  <channel>\n"
        f"    <title>{html.escape(APP)}</title>\n"
        "    <item>\n"
        f"      <title>{html.escape(APP)} {version}</title>\n"
        f"      <sparkle:version>{build}</sparkle:version>\n"
        f"      <sparkle:shortVersionString>{version}</sparkle:shortVersionString>\n"
        f"      <description>{html.escape(notes_summary(notes))}</description>\n"
        f"      <enclosure url={quoteattr(url)} length=\"{exe_size}\" type=\"application/octet-stream\" "
        f"sparkle:os=\"windows-x64\" sparkle:version=\"{build}\" sparkle:shortVersionString=\"{version}\" "
        f"sparkle:edSignature={quoteattr(signature)} />\n"
        "    </item>\n"
        "  </channel>\n"
        "</rss>\n")


def sign(dist, key_file, cache, root, public_key=None, url=None):
    """Signs the launcher in a release folder and writes appcast.xml beside it; checks the signature with the public key."""
    public_key = public_key or official_key()
    validate_key(public_key)
    if url is not None:
        validate_url(url)
    exe = dist / EXE
    if not exe.is_file():
        raise ValueError(f"No {EXE} in {dist}")
    if not key_file.is_file():
        raise ValueError(f"No private update key at {key_file}")
    build, version = (root / "release/version.txt").read_text(encoding="ascii").split()
    tool = signing_tool(cache)
    out = subprocess.run([tool, "sign", "--private-key-file", key_file, exe], check=True, capture_output=True, text=True).stdout
    signature = out.strip().splitlines()[-1].strip()
    validate_signature = base64.b64decode(signature, validate=True)
    if len(validate_signature) != 64:
        raise ValueError("The signing tool did not return an Ed25519 signature")
    public = subprocess.run([tool, "public-key", "--private-key-file", key_file], check=True, capture_output=True, text=True).stdout
    if public_key not in public:
        raise ValueError("This private key does not belong to release/update-public-key.txt" if public_key == official_key()
                         else "This private key does not belong to --public-key")
    notes = (root / f"release/notes-{version}.md").read_text(encoding="utf-8")
    feed = dist / "appcast.xml"
    feed.write_text(appcast(build, version, exe.stat().st_size, signature, notes, url), encoding="utf-8", newline="\n")
    subprocess.run([tool, "verify", "--public-key", public_key, "--signature", signature, exe], check=True,
                   capture_output=True)
    return feed


def run():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", nargs="?", choices=("fetch", "sign"), default="fetch")
    parser.add_argument("dist", nargs="?", type=Path)
    parser.add_argument("--cache", type=Path, default=cache_dir())
    parser.add_argument("--key", type=Path, default=private_key_file())
    parser.add_argument("--public-key", help="testing: the public key of a test --key")
    parser.add_argument("--download-url", help="testing: where the feed says the launcher is")
    args = parser.parse_args()
    if args.command == "sign":
        if not args.dist:
            parser.error("sign needs the release folder")
        print(sign(args.dist.resolve(), args.key, args.cache, recomp_profile.root(), args.public_key,
                   args.download_url))
    else:
        print(sdk(args.cache, WIN_SDK, download=True))
