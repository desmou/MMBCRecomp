#!/usr/bin/env bash
# Setup worker of the Linux launcher: builds Mega Man Battle & Chase (Europe, SLES-00766) on this PC from the player's own
# disc, as scripts/prepare_windows.ps1 does on Windows. The launcher shows its "progress <0-1> <step>" lines and keeps its
# whole output in setup.log (RecompLauncher reads the same lines on the launcher's standard output).
#
#   prepare_linux.sh --build-root <dir> (--image <file> | --reuse <folder>) [--tools <dir>] [--previous <dir>] [--managed] [--built]
#   prepare_linux.sh --check-tools
#
#   --image <file>      the player's .cue (with its .bin beside it) or .chd (first setup, or a new copy)
#   --reuse <folder>    build from the disc copy an installation kept (<folder>/disc), instead of --image: an earlier
#                       installation, or this one to build it again
#   --build-root <dir>  this launcher's installation folder: <dir>/SLES-00766 is made and filled. Its name is the first 16
#                       digits of the SHA-256 of the source the game is built from (../source.zip beside this script)
#   --tools <dir>       where the build tools are kept, shared by installations (default: $MMBC_TOOL_CACHE)
#   --previous <dir>    an earlier finished installation, whose settings are carried over (default: the --reuse folder,
#                       else this installation's own)
#   --managed           started by RecompLauncher: a wrong file is also named in a "wrong-input game <reason>" line
#   --built             the launcher found a finished build: once the disc checks out, return at once
#   --check-tools       only check that this PC has what setup needs
#
# Steps: check the disc image, fetch the pinned cmake-clang-v1 pack for Linux (checked against its SHA-256: clang, lld, a
# build sysroot, CMake, Ninja, SDL3, zlib and Python, so no compiler or development package of the system takes part),
# unpack the source in a work folder beside the installation, run scripts/build_game.py there with the pack's own Python,
# and let it copy the game and the disc copy into the installation. The work folder is then deleted, whether the build
# finished or not. Nothing from the disc goes anywhere else.
if [ -z "${BASH_VERSION:-}" ] || [ "${BASH_VERSINFO:-0}" -lt 4 ]; then
  echo "error The Linux setup needs bash 4 or newer." >&2; exit 1
fi
set -euo pipefail

Serial=SLES-00766
DiscCue='Mega Man - Battle & Chase (Europe).cue'
GameExe='Mega_Man_-_Battle___Chase'
# The one known good dump (Redump): the data track of the European disc.
TrackSize=339243072
TrackSha1=e5b2d0b8459c637eb16b0595ce6d7a95883d13b2
# The build tools: cmake-clang-v1 1.0.14 for Linux x64 (clang 22 with lld and an Ubuntu 22.04 sysroot, CMake, Ninja,
# SDL3, zlib, Python 3.12), the same release as the Windows pack.
PackTag=v1.0.14
PackUrl="https://github.com/RetroPortingToolKit/RetroPorting-Toolchains/releases/download/$PackTag/cmake-clang-v1-linux-x64.zip"
PackSize=833435449
PackSha256=597c8d343a3cf02ba6f6b2ae7cf6fe2fef125dde8feff62a144e8dd3da3d484e
# The pack's clang and lld need glibc 2.34; the game is linked against the pack's glibc 2.35.
GlibcNeeded=2.35
# Kept from one installation to the next: the runtime keeps them beside the game. (Memory cards and save states are in
# the launcher's Memory Cards folder, outside the installations.)
Carried=(settings.toml keybinds.ini input.ini mods/state.toml)

say() { printf '%s\n' "$*"; }
step() { say "progress $1 $2"; }
work=
managed=0
finished=0
fail() { finished=1; say "error $*"; exit 1; }
wrong() {
  finished=1
  [ "$managed" = 0 ] || say "wrong-input game $*"
  say "error $*"
  exit 3
}
on_exit() {
  local code=$?
  if [ -n "$work" ] && [ -d "$work" ]; then rm -rf "$work" || say "  could not delete the work folder $work"; fi
  [ "$code" = 0 ] || [ "$finished" = 1 ] || say "error The setup stopped (exit $code). The lines above say where."
}
trap on_exit EXIT

image= reuse= build_root= tools="${MMBC_TOOL_CACHE:-}" previous= built=0 check_only=0 track= pack=
while [ $# -gt 0 ]; do
  case "$1" in
    --image) image="${2:?--image needs a file}"; shift ;;
    --reuse) reuse="${2:?--reuse needs a folder}"; shift ;;
    --build-root) build_root="${2:?--build-root needs a folder}"; shift ;;
    --tools) tools="${2:?--tools needs a folder}"; shift ;;
    --previous) previous="${2:?--previous needs a folder}"; shift ;;
    --managed) managed=1 ;;
    --built) built=1 ;;
    --check-tools) check_only=1 ;;
    *) fail "unknown option $1" ;;
  esac
  shift
done

here="$(cd "$(dirname "$0")" && pwd)"

# The commands that install what is missing, for the package manager this system has.
install_hint() {
  if command -v apt-get > /dev/null; then say "  sudo apt install curl unzip"
  elif command -v dnf > /dev/null; then say "  sudo dnf install curl unzip"
  elif command -v pacman > /dev/null; then say "  sudo pacman -S --needed curl unzip"
  elif command -v zypper > /dev/null; then say "  sudo zypper install curl unzip"
  else say "  curl (or wget) and unzip"
  fi
}

glibc_version() { getconf GNU_LIBC_VERSION 2> /dev/null | awk '{ print $2 }'; }

check_tools() {
  local missing=() glibc
  [ "$(uname -s)" = Linux ] || fail "This setup is for Linux. On Windows use the Windows launcher."
  case "$(uname -m)" in x86_64|amd64) ;; *) fail "The build needs an x64 (Intel or AMD) PC; this one is $(uname -m)." ;; esac
  glibc="$(glibc_version)"
  if [ -z "$glibc" ]; then
    fail "This system's C library is not glibc. The build tools and the game need glibc $GlibcNeeded or newer (Ubuntu 22.04, Debian 12, Fedora 36, SteamOS 3 or later)."
  elif [ "$(printf '%s\n%s\n' "$GlibcNeeded" "$glibc" | sort -V | head -n 1)" != "$GlibcNeeded" ]; then
    fail "This system has glibc $glibc. The build tools and the game need glibc $GlibcNeeded or newer (Ubuntu 22.04, Debian 12, Fedora 36, SteamOS 3 or later)."
  fi
  command -v curl > /dev/null || command -v wget > /dev/null || missing+=("curl or wget, to download the build tools")
  command -v unzip > /dev/null || command -v python3 > /dev/null || missing+=("unzip, to unpack the build tools and the source")
  for program in sha1sum sha256sum df awk; do command -v "$program" > /dev/null || missing+=("$program"); done
  if [ ${#missing[@]} -gt 0 ]; then
    say "error The setup needs these, which are not installed:"
    for item in "${missing[@]}"; do say "  - $item"; done
    say "Install them with your package manager, for example:"
    install_hint
    fail "Install the missing programs, then run setup again."
  fi
}

free_kib() { df -Pk "$1" | awk 'NR == 2 { print $4 }'; }
need_space() {  # folder, MB needed, what for
  local free
  free=$(free_kib "$1")
  [ "$free" -ge $(( $2 * 1024 )) ] || fail "Not enough free space for $3 in $1: $((free / 1024)) MB free, about $2 MB needed."
}

# Unpacks a ZIP with its files' modes (the pack's programs and the source's scripts are executable).
unpack() {
  if command -v unzip > /dev/null; then
    unzip -q -o "$1" -d "$2"
  else
    python3 -I - "$1" "$2" << 'EOF'
import sys, zipfile
from pathlib import Path
with zipfile.ZipFile(sys.argv[1]) as archive:
    for info in archive.infolist():
        target = Path(archive.extract(info, sys.argv[2]))
        mode = (info.external_attr >> 16) & 0o777
        if mode and not info.is_dir():
            target.chmod(mode)
EOF
  fi
}

download() {
  if command -v curl > /dev/null; then curl -fsSL --retry 3 --connect-timeout 30 -o "$2" "$1"
  else wget -q -O "$2" "$1"
  fi
}

if [ "$check_only" = 1 ]; then check_tools; say "This PC has what the setup needs."; exit 0; fi

# The track a .cue names (in $track): one, beside the .cue.
cue_track() {
  local cue="$1" folder files=() line name
  folder="$(dirname "$cue")"
  while IFS= read -r line || [ -n "$line" ]; do
    line="${line%$'\r'}"
    if [[ "$line" =~ ^[[:space:]]*FILE[[:space:]]+\"([^\"]+)\"[[:space:]]+[A-Za-z0-9]+ ]]; then files+=("${BASH_REMATCH[1]}")
    elif [[ "$line" =~ ^[[:space:]]*FILE[[:space:]]+([^[:space:]]+)[[:space:]]+[A-Za-z0-9]+ ]]; then files+=("${BASH_REMATCH[1]}")
    fi
  done < "$cue"
  [ ${#files[@]} -gt 0 ] || wrong "This .cue file names no track. Pick the .cue that came with your disc image."
  [ ${#files[@]} -eq 1 ] || wrong "This .cue names several track files; the European disc has one. Pick the image of Mega Man: Battle & Chase (Europe)."
  name="${files[0]//\\//}"
  [ -f "$folder/$name" ] || wrong "The track the .cue names is not beside it: ${files[0]}. Keep the .bin next to the .cue."
  track="$folder/$name"
}

check_disc() {
  local path="$1" kind size sha1
  [ -f "$path" ] || wrong "The disc image is not there: $path"
  kind="${path##*.}"; kind="${kind,,}"
  [ "$kind" != chd ] || return 0   # PSXRecomp checks a CHD's track digests itself, before it reads anything else
  [ "$kind" = cue ] || wrong "Pick the .cue file of your disc image (with its .bin beside it), or a .chd."
  cue_track "$path"
  size="$(stat -c %s "$track")"
  [ "$size" = "$TrackSize" ] || wrong "This is not the European Mega Man: Battle & Chase disc (SLES-00766): its track is $size bytes, not $TrackSize."
  step 0.02 'Checking the disc image'
  sha1="$(sha1sum < "$track" | cut -c1-40)"
  [ "$sha1" = "$TrackSha1" ] || wrong "This image does not match the European Mega Man: Battle & Chase disc (SLES-00766). Make a new image of your disc; a changed or patched image cannot be used."
}

ready() { [ -f "$1/ready" ] && [ "$(tr -d '[:space:]' < "$1/ready")" = "$Serial" ] && [ -x "$1/game/$GameExe" ]; }

# The unpacked pack (in $pack), downloaded and checked first when it is not there yet.
get_pack() {
  pack="$tools/cmake-clang-v1-$PackTag-linux-x64"
  local zip="$tools/cmake-clang-v1-$PackTag-linux-x64.zip" ok=0 need got sha
  if [ -f "$pack/unpacked.ok" ] && [ "$(cat "$pack/unpacked.ok")" = "$PackSha256" ]; then return 0; fi
  mkdir -p "$tools"
  if [ -f "$zip" ] && [ "$(stat -c %s "$zip")" = "$PackSize" ] && [ "$(sha256sum < "$zip" | cut -c1-64)" = "$PackSha256" ]; then ok=1; fi
  if [ "$ok" = 0 ]; then
    need_space "$tools" 3500 "the build tools (0.8 GB to download, 2.5 GB unpacked)"
    step 0.06 'Downloading the build tools (830 MB)'
    say "  $PackUrl"
    rm -f "$zip.part"
    download "$PackUrl" "$zip.part" || { rm -f "$zip.part"; fail "The build tools could not be downloaded. Check the internet connection and try again."; }
    got="$(stat -c %s "$zip.part")"
    sha="$(sha256sum < "$zip.part" | cut -c1-64)"
    if [ "$got" != "$PackSize" ] || [ "$sha" != "$PackSha256" ]; then
      rm -f "$zip.part"
      fail "The downloaded build tools are not the expected file (size $got, SHA-256 $sha). Try again; if it repeats, a proxy or filter may be changing downloads."
    fi
    mv -f "$zip.part" "$zip"
    say '  checksum ok'
  else
    need_space "$tools" 2600 "the build tools (2.5 GB unpacked)"
  fi
  step 0.12 'Unpacking the build tools'
  rm -rf "$pack"
  unpack "$zip" "$pack" || fail "The build tools could not be unpacked into $pack."
  for need in bin/clang bin/clang++ bin/cmake bin/ninja python/bin/python3 sysroot; do
    [ -e "$pack/$need" ] || fail "The build tools are incomplete: $need is missing."
  done
  printf '%s\n' "$PackSha256" > "$pack/unpacked.ok"
  rm -f "$zip"
}

[ -n "$tools" ] || fail "The launcher did not name a folder for the build tools."
[ -n "$build_root" ] || fail "The launcher did not name the installation folder."
build_root="$(realpath -m "$build_root")"
tools="$(realpath -m "$tools")"
region="$build_root/$Serial"
if [ -n "$reuse" ]; then
  reuse="$(realpath -m "$reuse")"
  image="$reuse/disc/$DiscCue"
  [ -n "$previous" ] || previous="$reuse"
fi
[ -n "$image" ] || fail "Choose the image of your Mega Man: Battle & Chase (Europe) disc."
# Building this installation again keeps its own settings.
if [ -z "$previous" ] && [ -d "$region/game" ]; then previous="$region"; fi

# The source the game is built from, and the installation it makes, are named by its digest.
source_zip="$(dirname "$here")/source.zip"
[ -f "$source_zip" ] || fail "The launcher files are incomplete: Source/source.zip is missing. Unpack the release archive again."
id="$(basename "$build_root")"
digest="$(sha256sum < "$source_zip" | cut -c1-64)"
if ! [[ "$id" =~ ^[0-9a-f]{16}$ ]] || [ "${digest:0:16}" != "$id" ]; then
  fail "The launcher files do not match this launcher. Unpack the release archive again."
fi

step 0.01 'Checking the disc image'
image="$(realpath -m "$image")"
check_disc "$image"
say "disc ok: $image"
if [ "$built" = 1 ] && ready "$region"; then step 1 'Already built'; finished=1; exit 0; fi
check_tools

mkdir -p "$region"
exec 9> "$build_root/build.lock"
if command -v flock > /dev/null && ! flock -n 9; then fail "Another setup is building this installation. Wait for it to finish."; fi

get_pack
say "build tools: $pack"

step 0.13 'Unpacking the game source'
rm -f "$region/ready"
need_space "$build_root" 1500 "the game's build (1 GB while it builds, 0.4 GB afterwards)"
work="$build_root/work"
rm -rf "$work"
mkdir -p "$work"
tree="$work/source"
say "work folder: $work"
# The settings to carry, kept aside first: the build replaces the installation's game folder, which may be the one they
# come from.
kept="$work/kept"
if [ -n "$previous" ] && [ -d "$previous/game" ]; then
  for name in "${Carried[@]}"; do
    if [ -f "$previous/game/$name" ]; then
      mkdir -p "$(dirname "$kept/$name")"
      cp -f "$previous/game/$name" "$kept/$name"
    fi
  done
fi
unpack "$source_zip" "$tree" || fail "The game's source could not be unpacked into $tree."

step 0.15 'Translating and compiling the game (several minutes)'
code=0
"$pack/python/bin/python3" "$tree/scripts/build_game.py" --tools "$pack" --source "$tree" --disc "$image" \
  --home "$work/home" --install "$region" --progress 0.15 0.98 2>&1 || code=$?
[ "$code" = 0 ] || fail "The game did not build (exit $code). The lines above say where it stopped."

for name in "${Carried[@]}"; do
  if [ -f "$kept/$name" ]; then
    mkdir -p "$(dirname "$region/game/$name")"
    cp -f "$kept/$name" "$region/game/$name"
    say "kept $name"
  fi
done
printf '%s\n' "$Serial" > "$region/ready.tmp"
mv -f "$region/ready.tmp" "$region/ready"
step 1 'Ready to play'
finished=1
