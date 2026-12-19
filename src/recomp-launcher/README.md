# recomp-launcher

The launcher of desmou's PlayStation 2 recompilations, shared by every game that uses it: one place to fix the
launcher, its installer, the Linux launcher and the release tools, instead of one copy per game. Mega Man X7 Recomp,
Galerians: Ash Recomp, Mega Man X8 Recomp and Contra: Shattered Soldier Recomp use it. Each game still ships its own
launcher, named and drawn as before, with its own settings.

Version 2 (this branch, in progress) is one launcher for every console the recompilations run on: docs/V2.md holds the
decisions, the layout and the order of the work.

| Folder | What |
| --- | --- |
| `core/` | Portable C++20 both systems' launchers share: where a launcher keeps what (`layout`), moving an earlier layout's files (`move`), the settings table (`settings`), command templates (`command`), builds and the setup worker's progress (`build`), disc images (`disc`) and the ZIP reader (`zip`). |
| `consoles/` | What every game of a console shares (`ps2.json`, `ps1.json`): settings, the setup worker's and the game's command lines, the ready rule, the player's files, the texts of its pages, and whether the launcher's window has Common Controls 6 (`windows_manifest`: `window`, as the PlayStation launchers were made, or `dialog`, only the installation dialog, as the PlayStation 2 ones were). |
| `windows/` | The Windows launcher (Win32 C++ with GDI+; art drawn in code), the installer (`WindowsInstall`), the bundle and update helpers. |
| `linux/` | The Linux launcher, one program (SDL 3 and Dear ImGui, cross-compiled by the packager): its commands for a terminal and RecompLauncher and its window (`LauncherLinux`), the Windows launcher's look drawn with Dear ImGui (`LinuxView`), and its own file, the files it carries and installing it for the user (`LinuxBundle`). |
| `tools/` | The packager and release tools: `recomp_profile.py` (the game's profile), `recomp_package.py`, `recomp_updates.py` (WinSparkle feed signing), `recomp_release_check.py`, `recomp_history.py`, `recomp_icon.py`, and `recomp_game_checks.py` (the checks every game's tests run against its own profile and files). |
| `tests/` | This repository's own tests: `test_profile.py`, `test_core.py` (which builds `tests/core/*.cpp` and `tests/windows/*.cpp` for Windows and, in WSL or natively, Linux) and `test_linux.py` (the Linux program built for a made-up game and run: its commands, layouts, moves and window). |

## How a game uses it

- **A copy, not a link.** The game keeps a copy of one version in `src/recomp-launcher`, taken whole by its
  `scripts/update_launcher.py <clone> <tag or commit>`, which also writes `src/recomp-launcher.txt` (the version, its
  commit and each file's SHA-256). The game's tests check the copy against that record, and the game's packager only
  ever builds from committed files, so a release always names the launcher version it was made from.
- **A profile.** `release/game.json` holds everything that belongs to the game (see below). The packager writes it as
  `game.h` for the Windows launcher and `game_linux.h` for the Linux one, and both read `game_settings.h` and
  `game_commands.h` (the settings and command lines of its console, `consoles/<console>.json`, with the game's own).
- **Its release scripts.** `release/package.py`, `update_tools.py`, `check_release.py`, `check_history.py` and
  `launcher_icon.py` stay in the game and hand over to the tools here through `release/shared_launcher.py`, which calls
  `recomp_profile.use(<game repository>)` first. The commands of a release do not change.
- **The shared checks.** A game's `tests/test_shared_launcher.py` imports `recomp_game_checks`: its copy of the
  launcher, its profile and the headers written from it, `recomplauncher.json` against the launchers' commands,
  settings and folders, what the packages carry, the release check on made-up folders and the update feed. The game's
  own tests keep what is the game's (its disc, its patches, its setup worker).
- **Its own build.** The setup workers (`scripts/prepare_windows.ps1`, `prepare_linux.sh`, `build_game.sh`) and the
  game's inputs stay in the game and are listed in the profile: the build folder's name (the runtime id) is made from
  them and the translator, not from the launcher, so a launcher change never makes players build the game again.

A game's repository layout is the one the tools expect: `release/` (version.txt, notes-<version>.md, notices/,
update-public-key.txt, launcher-catalogs.json, public-files.sha256), `recomplauncher.json`, `src/ps2-native-recomp`.

## The profile, release/game.json

| Key | Example (Mega Man X7 Recomp) | Used for |
| --- | --- | --- |
| `app` | `Mega Man X7 Recomp` | Window, messages, program and folder names, registry key, Start menu |
| `title` | `Mega Man X7` | The game window's title, "… is installed on this PC" |
| `disc` | `Mega Man X7 (USA)` | "Choose the image of your … disc" |
| `region` | `USA` | "USA disc setup" on Home |
| `serial` | `SLUS-20487` | The build folder (`Installations/<id>/<serial>`), its `ready` marker, Home |
| `system` | `PlayStation 2` | Home (in capitals), the file chooser, the memory card text, the Linux menu entry |
| `repository` | `desmou/MMX7Recomp` | Releases page, update feed, `recomplauncher.json` check |
| `files` | `Mega-Man-X7-Recomp` | Release file names (`<files>-Windows-x64.exe`, `<files>-v<version>-…`) and the Linux archive's folder |
| `id` | `mega-man-x7-recomp` | The Linux program's name (`~/.local/bin/<id>`), its XDG data folder and applications menu entry, `~/.config/<id>` |
| `env` | `MMX7` | Environment variables: `<env>_TEST_ACCOUNT`, `_GAME_ARGS`, `_NO_AUDIO`, `_INSTALL_ROOT`, `_TOOL_CACHE`, `_DATA`, `_UPDATE_KEY`, `_UPDATE_TOOLS`, `_PACKAGE_TOOLS` |
| `maintainer_folder` | | Optional: the folder under `~/.config` (the update key) and `~/.cache` (packaging tools) in place of `id` |
| `short` | `mmx7` | The installer's lock file (`.<short>-install.lock`, removed when setup ends) |
| `names` | `MegaManX7Recomp` | Window class and locks (`<names>Launcher`, `<names>Setup`) |
| `game_dir`, `build_dir`, `memory_card` | `games/mmx7`, `build/native-mmx7`, `mmx7.ps2` | PlayStation 2: where the build keeps the disc, ps2run and SDL2, and the card's file name |
| `program`, `disc_cue`, `disc_bin` | | PlayStation: the game program's name and the disc copy's two files the build keeps (`<serial>/disc/`) |
| `source_bundle` | `release/source_bundle.py` | PlayStation: the game's script that makes `source.zip`, the source its build is made from (its digest names the build folder) |
| `scripts`, `linux_scripts` | `scripts/prepare_windows.ps1`, … | The setup workers and game inputs players receive under `Source/` |
| `picture` | `{"lines": 224, "ultrawide": true, "sizes": [6 labels]}` | One picture's height (each resolution step adds it), whether Ultrawide is offered, the resolution list's labels |
| `display_hint` | | The text under the Display page's settings |
| `picture_hint`, `setup_space` | | Optional: the Picture page's own text in place of the console's note, and the Setup Guide's space needed (`about 2 GB beyond the disc image`) |
| `disc_formats` | `["iso"]` | `["iso"]`, `["cue", "bin", "iso"]` when the game's setup also reads a CUE with its BIN, or `["cue", "chd"]`: the Choose ISO… or Choose disc… button, the file chooser, Home's line and the guide follow it |
| `discs` | | Optional: the discs the game takes, each `name` (the templates' `{disc:name}`), `label`, `products`, a Saturn header's `number` and `required`; without it one disc, the game's |
| `console` | `ps2` | Optional: the console (`consoles/<console>.json`); `ps2` when left out |
| `build_time` | `a few minutes` | How long the first build takes, in the Setup Guide |
| `documents` | | Optional: files the release archives carry beside README.md (`VERIFICATION.md`, `tests/verify_player.py`, …) |
| `options` | motion blur | The game's own on/off settings: `name` (the keys.ini line and the `--name=on\|off` Play option), `label`, `page` (`Display`, at most one; `Controls`, at most two), `default`, `choices` (`[value, label]` in list order) and an optional `menu` word for the Linux help |
| `settings` | | Optional: more settings, written as the console's are (`core::Setting`): one kept in the game's own TOML files (`store` `file`) says what each choice writes (`sets`, `[file, path, literal]`) and how it is recognised (`match`; `!x` is anything else), and what the game takes when its files do not say (`absent`). A path is `table.key`, or `@package/feature.key` for a mod's feature in a `[[feature]]` block |
| `art` | | `title` (the two lines above RECOMP, or three with `recomp` `inline`), `recomp` (`large`: RECOMP as the title's third line; `small`: a line in the kicker's type; `inline`: after the title's third line, in the kicker's type), `colors` (every colour the launcher draws: `#rrggbb`, or `#aarrggbb` for the artwork), `emblem` (`shapes` and `lines` around 0,0, or around an optional `origin`; or `items`, shapes as `picture`'s), `hero` (Home's picture: the gradient's `angle`, the `emblems` placed on it as `[x, y, size, angle]`, and `backdrop` shapes behind its grid) or `picture` (Home's picture whole, as a list of shapes: `gradient`, `dots`, `line`, `polygon`, `ellipse`, `glow`, `arc`, `emblem`, and `clip` holding its own) and `icon` (facets on a 64-unit square) |

`recomp_profile.check` lists what is missing or malformed. All art must be original: no logos, characters, box art or
screenshots of the game.

## Changing the launcher

1. Change it here, run `python -B -m unittest discover -s tests` and commit. The tests use a made-up game's profiles
   (no ultrawide, settings on the Controls page, none at all, a PlayStation game with its own picture); with `RECOMP_LAUNCHER_CXX` (LLVM-MinGW's clang++) and
   `RECOMP_LAUNCHER_WINSPARKLE` (the WinSparkle release folder) set they also compile the Windows launcher for each and
   build and run the core's tests and the installer's (under a test account); with `RECOMP_LAUNCHER_WSL` (a WSL
   distribution with g++) the core's tests also run on Linux. With `RECOMP_LAUNCHER_LINUX_TOOLS` (a folder for the
   pinned Linux build-tool pack, Dear ImGui and Inter: the packager's tool cache) and a clang++ that targets Linux
   (the plain `clang++` beside `RECOMP_LAUNCHER_CXX`, or `RECOMP_LAUNCHER_LINUX_CXX`) they build the Linux program and
   run it in that WSL distribution, its window on SDL's dummy video driver, driven by `<ENV>_TEST_SCRIPT` steps.
2. In each game that should have it: `python scripts/update_launcher.py ../recomp-launcher <commit or tag>`, then
   `python release/package.py --write-manifest` and the game's unit tests, and package it.
3. A change meant to leave a game as it was should leave its package's support archive as it was, and every launcher page
   the same to the pixel. Each game's move here was checked so against its
   last release: Mega Man X7's and Galerians: Ash's pages were the same to the pixel; Mega Man X8 and Contra, from older
   launchers, kept Home, the picture page and Build & updates to the pixel and took the newer Display, Game and Controls
   layout (Mega Man X8's Controls settings had overlapped the device cards).

A history check of a game accepts the paths where games kept their own launcher before it was shared
(`release/install_windows.ps1`, `release/launcher_linux.sh`, `tests/windows_install.ps1`).

## License

GPL-3.0-only (`LICENSE`). The launcher, packager and installer derive from those of Mega Man X8 Recomp
(desmou/MMX8Recomp), Contra: Shattered Soldier Recomp (desmou/CSSRecomp), Galerians: Ash Recomp (desmou/GARecomp) and
Mega Man X7 Recomp (desmou/MMX7Recomp), and the Windows launcher and its installer from the launcher of Command Mission
Recomp (desmou/MMXCMRecomp), all GPL-3.0-only; the original author notices are retained. The packager fetches
LLVM-MinGW and WinSparkle from their publishers and checks their digests; each game's `THIRD_PARTY.md` lists their
notices. For the Linux program it fetches the retcomm Linux build-tool pack (its system root and SDL 3), Dear ImGui and
the Inter typeface, also checked by their digests; their notices go with the program (`Notices/linux-launcher.txt`).
