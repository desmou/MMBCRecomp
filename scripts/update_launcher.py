"""Take a version of the shared launcher into src/recomp-launcher.

  python scripts/update_launcher.py <clone of desmou/recomp-launcher> <tag or commit>

The launcher, its installer, the Linux launcher and the release tools are shared by the desmou recomps and kept in
desmou/recomp-launcher; this game supplies only its profile, release/game.json. The copy in src/recomp-launcher is never
edited here: change the shared launcher, then take the new version with this script. It replaces the folder with that
version's files (all but Git's own settings files; release/package.py --write-manifest then refuses any the release may not
carry) and writes src/recomp-launcher.txt: the version, its commit and a SHA-256 for each file, which
tests/test_shared_launcher.py checks the folder against. Run python release/package.py --write-manifest afterwards."""
import hashlib
from pathlib import Path
import shutil
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
COPY = ROOT / "src/recomp-launcher"
RECORD = ROOT / "src/recomp-launcher.txt"
REPOSITORY = "https://github.com/desmou/recomp-launcher"


def wanted(path):
    return not any(part.startswith(".") for part in path.split("/"))


def digest(data):
    """SHA-256 of a file as the record holds it: line ends counted as LF, as a checkout of either repository may write CRLF."""
    return hashlib.sha256(data.replace(b"\r\n", b"\n")).hexdigest()


def read_record(path=RECORD):
    """(fields, {path: sha256}) of src/recomp-launcher.txt"""
    fields, files = {}, {}
    for line in path.read_text(encoding="utf-8").splitlines():
        if not line or line.startswith("#"):
            continue
        key, _, value = line.partition(" ")
        if len(key) == 64 and value.startswith(" "):
            files[value[1:]] = key
        else:
            fields[key] = value
    return fields, files


def on_disk(folder=COPY):
    """{path: sha256} of the files in the copy (Python's caches left out)"""
    found = {}
    for path in sorted(folder.rglob("*")):
        rel = path.relative_to(folder).as_posix()
        if path.is_file() and "__pycache__" not in path.parts and path.suffix != ".pyc":
            found[rel] = digest(path.read_bytes())
    return found


def main(clone, version):
    def git(*args, data=None):
        return subprocess.run(["git", "-C", str(clone), *args], input=data, capture_output=True, check=True).stdout

    try:
        commit = git("rev-parse", "--verify", f"{version}^{{commit}}").decode().strip()
    except subprocess.CalledProcessError:
        sys.exit(f"{clone} has no tag or commit {version}: fetch it first (git fetch origin --tags)")
    tagged = subprocess.run(["git", "-C", str(clone), "rev-parse", "--verify", "--quiet", f"refs/tags/{version}"],
                            capture_output=True).returncode == 0
    entries = []
    for record in git("ls-tree", "-r", "-z", "--full-tree", commit).split(b"\0"):
        if not record:
            continue
        meta, name = record.split(b"\t", 1)
        mode, kind, oid = meta.decode().split()
        name = name.decode("utf-8")
        if kind != "blob" or mode not in ("100644", "100755"):
            sys.exit(f"{version}: {name} is not a regular file")
        if wanted(name):
            entries.append((name, oid))
    blobs = git("cat-file", "--batch", data="".join(oid + "\n" for _, oid in entries).encode())
    contents, at = {}, 0
    for name, oid in entries:
        header_end = blobs.index(b"\n", at)
        size = int(blobs[at:header_end].split()[2])
        contents[name] = blobs[header_end + 1:header_end + 1 + size]
        at = header_end + 1 + size + 1

    if COPY.exists():
        shutil.rmtree(COPY)
    for name, data in contents.items():
        target = COPY / name
        target.parent.mkdir(parents=True, exist_ok=True)
        target.write_bytes(data.replace(b"\r\n", b"\n"))  # this repository's text is LF (.gitattributes; the packager checks it)

    lines = [
        "# src/recomp-launcher is this version of the shared launcher, taken whole by scripts/update_launcher.py and not",
        "# edited here: change the shared launcher, then take the new version. tests/test_shared_launcher.py checks the folder.",
        f"repository {REPOSITORY}",
    ] + ([f"tag {version}"] if tagged else []) + [
        f"commit {commit}",
        "",
    ] + [f"{digest(contents[name])}  {name}" for name in sorted(contents)]
    RECORD.write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    print(f"src/recomp-launcher is now {version if tagged else 'commit'} {commit[:12]}: {len(contents)} files")
    print("Next: python release/package.py --write-manifest, then the unit tests.")


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(Path(sys.argv[1]).resolve(), sys.argv[2])
