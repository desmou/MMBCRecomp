#!/usr/bin/env bash
# Mega Man Battle & Chase Recomp for Linux: sets up the game from your own disc image and starts it.
# The release archive holds this file as "mega-man-battle-and-chase-recomp", beside the Source folder (source.zip, the
# setup worker scripts/prepare_linux.sh, game_settings.py and the default keybinds.ini).
if [ -z "${BASH_VERSION:-}" ] || [ "${BASH_VERSINFO:-0}" -lt 4 ]; then
  echo "mega-man-battle-and-chase-recomp needs bash 4 or newer" >&2; exit 1
fi
set -euo pipefail

app="Mega Man Battle & Chase Recomp"
id=mega-man-battle-and-chase-recomp
serial=SLES-00766
disc_cue="Mega Man - Battle & Chase (Europe).cue"
runner=Mega_Man_-_Battle___Chase
self="$(realpath "$0")"
dir="$(dirname "$self")"
source_dir="$dir/Source"
for need in source.zip scripts/prepare_linux.sh game_settings.py keybinds.ini; do
  if [ ! -f "$source_dir/$need" ]; then
    echo "The launcher files are incomplete: Source/$need is missing. Unpack the release archive again." >&2
    exit 1
  fi
done

# Player data: Data beside the launcher for a portable copy, otherwise the XDG data folder. MMBC_DATA wins over both, and
# RecompLauncher's own data folder (RECOMPLAUNCHER_DATA, its {data}) over everything. The build tools (2.5 GB) are kept
# where the Windows launcher keeps them for the same kind of installation: in RecompLauncher's {data}/cache/tools, in
# Data/Tools for a portable copy, and otherwise in the XDG cache folder, which they can be deleted from at any time.
set_data() {
  if [ -n "${RECOMPLAUNCHER_DATA:-}" ]; then
    data="$RECOMPLAUNCHER_DATA"; tools="${MMBC_TOOL_CACHE:-$data/cache/tools}"
  elif [ -n "${MMBC_DATA:-}" ]; then
    data="$MMBC_DATA"; tools="${MMBC_TOOL_CACHE:-$data/Tools}"
  elif [ -d "$dir/Data" ]; then
    data="$dir/Data"; tools="${MMBC_TOOL_CACHE:-$data/Tools}"
  else
    data="${XDG_DATA_HOME:-$HOME/.local/share}/$id"; tools="${MMBC_TOOL_CACHE:-${XDG_CACHE_HOME:-$HOME/.cache}/$id/tools}"
  fi
  installations="$data/Installations"
  region="$installations/$(runtime_id)/$serial"
  cards="$data/Memory Cards"
}

# The installation is named after the first 16 digits of the SHA-256 of the source the game is built from, as on Windows,
# so the Windows and Linux launchers and RecompLauncher (recomplauncher.json's prepare.done) look in the same folder, and
# a new launcher version builds the game again from the disc copy the installation kept.
runtime_id() { sha256sum < "$source_dir/source.zip" | cut -c1-16; }

usage() {
  cat << EOF
$app for Linux

  $(basename "$0") setup <disc.cue|disc.chd> [--portable] [--no-shortcut]
                       check your Mega Man: Battle & Chase (Europe) disc image ($serial) and build the game from it
  $(basename "$0") [play] [--fullscreen|--windowed] [--resolution=1-12|display] [--fps=off|display|120|144|...] [...]
                       start the game (the default); a setting given here is kept, the window mode only for this run
  $(basename "$0") rebuild     build the game again from the disc copy the installation kept
  $(basename "$0") verify      run the game's first 2,000 pictures without a window
  $(basename "$0") check       check that this PC has what the setup needs
  $(basename "$0") keys        open keybinds.ini (keyboard and controller)
  $(basename "$0") folders     show where the game, memory cards, settings and logs are
  $(basename "$0") shortcut    add the game to the applications menu ($(basename "$0") shortcut --remove takes it away)

--portable keeps the game, the build tools and the memory cards in a Data folder beside this launcher. The play settings
are those of recomplauncher.json: --renderer=opengl|software, --aspect=4:3|16:9, --vsync=on|off|adaptive|vrr,
--pgxp=off|geometry|on|full, --textures=nearest|bilinear|stable|xbr, --screen=raw|crt|composite|trinitron,
--scanlines=on|off, --smooth=on|off, --shorter-loads=on|off, --rumble=off|low|medium|high. In play, F1 opens the
game's own menu with the same settings and more.
EOF
}

ready() { [ -f "$1/ready" ] && [ "$(tr -d '[:space:]' < "$1/ready")" = "$serial" ] && [ -x "$1/game/$runner" ]; }

# An installation an earlier launcher version built, whose disc copy a new build can reuse.
previous_installation() {
  local candidate
  for candidate in "$installations"/*/"$serial"; do
    [ "$candidate" != "$region" ] && [ -f "$candidate/disc/$disc_cue" ] && { printf '%s\n' "$candidate"; return 0; }
  done
  return 1
}

# Removes installations earlier launcher versions built, once this version's own is ready.
forget_previous() {
  local candidate
  for candidate in "$installations"/*/; do
    [ "${candidate%/}" != "$(dirname "$region")" ] || continue
    [ -d "$candidate$serial" ] && rm -rf "${candidate%/}"
  done
}

worker() { bash "$source_dir/scripts/prepare_linux.sh" --build-root "$(dirname "$region")" --tools "$tools" "$@"; }

run_setup() {
  mkdir -p "$data/logs"
  local log="$data/logs/setup.log"
  echo "Setting up $app in $(dirname "$region") (log: $log)"
  # The terminal shows the steps (a new one, or every tenth of the way) and the reasons; the log keeps the tools' whole
  # output.
  local shown=-100 step= percent
  if worker "$@" 2>&1 | tee "$log" \
      | while IFS= read -r line; do
          case "$line" in
            "progress "*)
              line="${line#progress }"
              percent="$(awk -v f="${line%% *}" 'BEGIN { printf "%d", f * 100 }')"
              if [ "${line#* }" != "$step" ] || (( percent >= shown + 10 || percent == 100 )); then
                printf '[%3d%%] %s\n' "$percent" "${line#* }"
                shown=$percent step="${line#* }"
              fi ;;
            "error "*) printf '%s\n' "${line#error }" ;;
            "  - "*|"  sudo "*|"  curl "*|"Install "*|"disc ok: "*|"kept "*) printf '%s\n' "$line" ;;
          esac
        done && ready "$region"; then
    return 0
  fi
  echo "Setup did not finish. The whole output is in $log" >&2
  return 1
}

# RecompLauncher's setup step (recomplauncher.json's prepare): it reads the worker's own progress and wrong-input lines, so
# they go to it unfiltered, with the whole output also in the log. Without --game (the launcher no longer has the image),
# a finished build is kept as it is, and otherwise the build is made again from the disc copy an installation kept.
managed_prepare() {
  local image= arg target code=0
  for arg in "$@"; do
    case "$arg" in
      --game=*) image="${arg#--game=}" ;;
      *) echo "error Use --prepare-content --game=PATH (unknown option $arg)."; return 2 ;;
    esac
  done
  if [ -z "$image" ] && ready "$region"; then echo "progress 1 Already built"; return 0; fi
  mkdir -p "$data/logs"
  local args=(--managed)
  if [ -n "$image" ]; then
    args+=(--image "$(realpath -m "$image")")
    ! ready "$region" || args+=(--built)
  elif [ -f "$region/disc/$disc_cue" ]; then
    args+=(--reuse "$region")
  elif target="$(previous_installation)"; then
    args+=(--reuse "$target")
  else
    echo "error Select the image of your Mega Man Battle & Chase (Europe) disc (SLES-00766) to build."
    return 1
  fi
  echo "progress 0.01 Preparing the launcher files"
  worker "${args[@]}" 2>&1 | tee "$data/logs/setup.log" || code=${PIPESTATUS[0]}
  [ "$code" = 0 ] || return "$code"
  ready "$region" || { echo "error The build finished without a game. The whole output is in $data/logs/setup.log"; return 1; }
  forget_previous
}

# A first start picks the resolution that fills the screen, as the Windows launcher does: each step adds the console's 240
# lines.
screen_scale() {
  local mode width=1920 height=1080 lines scale
  if command -v xrandr > /dev/null && mode="$(xrandr --current 2> /dev/null | grep -m 1 -E '^ +[0-9]+x[0-9]+ .*\*')"; then
    width="$(sed -E 's/^ +([0-9]+)x.*/\1/' <<< "$mode")"
    height="$(sed -E 's/^ +[0-9]+x([0-9]+).*/\1/' <<< "$mode")"
  fi
  lines=$(( height < width * 3 / 4 ? height : width * 3 / 4 ))
  scale=$(( (lines + 239) / 240 ))
  (( scale < 2 )) && scale=2
  (( scale > 9 )) && scale=9
  printf '%s\n' "$scale"
}

settings() {
  local python
  python="$(command -v python3 || true)"
  [ -n "$python" ] || python="$tools/cmake-clang-v1-v1.0.14-linux-x64/python/bin/python3"
  [ -x "$python" ] || { echo "Python 3 is needed to change the game's settings. Install python3 with your package manager." >&2; exit 1; }
  "$python" -I "$source_dir/game_settings.py" "$@"
}

ensure_built() {
  ready "$region" && return 0
  local previous
  if previous="$(previous_installation)"; then
    echo "The launcher was updated: building the game again from the disc copy your installation kept."
    run_setup --reuse "$previous" || exit 1
    forget_previous
  else
    echo "The game is not set up yet. Run: $0 setup \"/path/to/$disc_cue\"" >&2
    exit 1
  fi
}

play() {
  ensure_built
  mkdir -p "$cards" "$data/logs"
  local restore code=0
  restore="$(settings play --game "$region/game" --keys-default "$source_dir/keybinds.ini" --scale "$(screen_scale)" "$@")" || exit 2
  # For tests: more runtime arguments, separated by spaces.
  read -r -a extra <<< "${MMBC_GAME_ARGS:-}"
  cd "$region/game"
  echo "Starting $app (log: $data/logs/play.log)"
  # --no-launcher: this launcher and RecompLauncher stand in for the runtime's own launcher window.
  "./$runner" --no-launcher --disc "$region/disc/$disc_cue" --memcard-dir "$cards" "${extra[@]}" \
    > "$data/logs/play.log" 2>&1 || code=$?
  # Back to the player's own window mode, unless the game's menu changed it meanwhile.
  if [ -n "$restore" ]; then
    read -r _ old new <<< "$restore"
    settings restore --game "$region/game" "$old" "$new" || true
  fi
  return "$code"
}

# An argument of a desktop entry's Exec line: quoted, with \ " ` $ escaped, and every backslash doubled again for the
# entry's string escapes (Desktop Entry Specification, "The Exec key").
desktop_quote() { printf '"%s"' "$(printf '%s' "$1" | sed -e 's/\\/\\\\\\\\/g' -e 's/["`$]/\\\\&/g')"; }

shortcut() {
  local apps="${XDG_DATA_HOME:-$HOME/.local/share}/applications" icons="${XDG_DATA_HOME:-$HOME/.local/share}/icons/hicolor/256x256/apps"
  if [ "${1:-}" = --remove ]; then
    rm -f "$apps/$id.desktop" "$icons/$id.png"
    echo "Removed $app from the applications menu."
    return 0
  fi
  mkdir -p "$apps"
  local icon= exec
  if [ -f "$dir/icon.png" ]; then mkdir -p "$icons"; cp -f "$dir/icon.png" "$icons/$id.png"; icon="Icon=$id"; fi
  exec="$(desktop_quote "$self")"
  [ "$data" = "${XDG_DATA_HOME:-$HOME/.local/share}/$id" ] || exec="env MMBC_DATA=$(desktop_quote "$data") $exec"
  cat > "$apps/$id.desktop.tmp" << EOF
[Desktop Entry]
Type=Application
Name=$app
Comment=Mega Man: Battle & Chase, built from your own PlayStation disc
Exec=$exec play
${icon}
Terminal=false
Categories=Game;
StartupWMClass=$runner
EOF
  mv -f "$apps/$id.desktop.tmp" "$apps/$id.desktop"
  command -v update-desktop-database > /dev/null && update-desktop-database "$apps" 2> /dev/null || true
  echo "Added $app to the applications menu."
}

set_data
command="${1:-play}"
[ $# -eq 0 ] || shift
case "$command" in
  setup)
    image= portable=0 make_shortcut=1
    for arg in "$@"; do
      case "$arg" in
        --portable) portable=1 ;;
        --no-shortcut) make_shortcut=0 ;;
        -*) echo "unknown option $arg" >&2; exit 2 ;;
        *) [ -z "$image" ] || { echo "Give one disc image." >&2; exit 2; }; image="$arg" ;;
      esac
    done
    [ -n "$image" ] || { usage >&2; exit 2; }
    image="$(realpath "$image")"
    if [ "$portable" = 1 ]; then mkdir -p "$dir/Data"; set_data; fi
    built=()
    ! ready "$region" || built=(--built)
    run_setup --image "$image" "${built[@]}" || exit 1
    forget_previous
    [ "$make_shortcut" = 0 ] || shortcut
    echo "Ready. Start the game from the applications menu, or with: $self"
    ;;
  # RecompLauncher's commands (recomplauncher.json): the same as the Windows launcher's.
  --prepare-content) managed_prepare "$@" ;;
  --play) play "$@" ;;
  play|--*=*|--fullscreen|--windowed|--renderer)
    [ "$command" = play ] || set -- "$command" "$@"
    play "$@" ;;
  rebuild)
    target="$region"
    ready "$region" || target="$(previous_installation)" || { echo "There is no installation to rebuild. Run setup first." >&2; exit 1; }
    rm -f "$region/ready"
    run_setup --reuse "$target" || exit 1
    forget_previous ;;
  verify)
    ready "$region" || { echo "The game is not set up yet." >&2; exit 1; }
    mkdir -p "$data/logs" "$data/verify"
    cd "$region/game"
    # A hidden OpenGL window, no sound and no controllers; the runtime stops by itself after 2,000 pictures. The memory
    # cards of the run go to a folder of their own, so the player's are not touched.
    code=0
    PSX_RUNTIME_PERF_DIAG=1 PSX_BENCH_WINDOW=1:2000 PSX_BENCH_EXIT=1 SDL_AUDIODRIVER=dummy \
      "./$runner" --no-launcher --headless-opengl --disc "$region/disc/$disc_cue" --memcard-dir "$data/verify" \
      > "$data/logs/verify.log" 2>&1 || code=$?
    rm -rf "$data/verify"
    if [ "$code" = 0 ] && grep -q 'self_exit=normal frame=2000' "$data/logs/verify.log" \
        && grep -q 'bios phase: end=game_entry' "$data/logs/verify.log"; then
      echo "The game started from the disc and ran its first 2,000 pictures."
    else
      tail -n 15 "$data/logs/verify.log"
      echo "The game did not run its first 2,000 pictures (exit $code). The whole output is in $data/logs/verify.log" >&2
      exit 1
    fi ;;
  check) worker --check-tools ;;
  keys)
    ensure_built
    settings play --game "$region/game" --keys-default "$source_dir/keybinds.ini" --scale "$(screen_scale)" > /dev/null
    if command -v xdg-open > /dev/null; then xdg-open "$region/game/keybinds.ini" > /dev/null 2>&1 & else echo "$region/game/keybinds.ini"; fi ;;
  folders)
    echo "Game:          $region/game"
    echo "Disc copy:     $region/disc"
    echo "Memory cards:  $cards"
    echo "Settings:      $region/game/settings.toml, $region/game/mods/state.toml"
    echo "Keys:          $region/game/keybinds.ini"
    echo "Build tools:   $tools"
    echo "Logs:          $data/logs" ;;
  shortcut) shortcut "$@" ;;
  -h|--help|help) usage ;;
  *) echo "unknown command $command" >&2; usage >&2; exit 2 ;;
esac
