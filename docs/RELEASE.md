# How the release works

The public release contains none of the game. It is a launcher that builds the game on the
player's PC from the player's own disc, as the other recomps in this family do (MM8Recomp,
MMX8Recomp, CSSRecomp). The owner chose this model on 2026-12-15.

## The pieces

| File | What it does |
| --- | --- |
| `release/source_bundle.py` | Lists the source the game is built from: the title's own files as git tracks them, less the launcher and release tooling (`release/`, `src/recomp-launcher/`, `scripts/update_launcher.py`), the tests (`tests/`), the documents (`docs/`, `README.md`) and `recomplauncher.json`, which the build does not read; and `psxrecomp/` and `recomp-ui/` at their pinned commits less what a build does not read (documentation, tests, fixtures, CI). It adds the one dependency archive the build would otherwise download (libwebp, from PSXRecomp's own pin in `third_party/deps.manifest`, checked against its SHA-256). It refuses any disc, save or program file in the title's tree, and writes `SOURCE_MANIFEST.txt` with every file's SHA-256 and the commits. |
| `src/recomp-launcher/`, `release/game.json` | The launcher the author's recomps share, kept in full at the version `src/recomp-launcher.txt` names (`scripts/update_launcher.py <clone> <commit>` takes a new one; it is never edited here), built with this game's profile `release/game.json`: its names, its four mods' settings, its picture, emblem and icon. What every PlayStation game shares is the launcher's `consoles/ps1.json`. The Windows launcher has Home, Graphics (Display, Picture), Game settings, Controls and Build & updates pages. Its settings are the game's own files in the installation's `game\` folder: `[video]` in `settings.toml` and the title's mods in `mods\state.toml`, edited a key at a time so every other line stays. Play starts the game with `--no-launcher`, the installation's disc copy and `--memcard-dir <Memory Cards>`. For RecompLauncher it answers `--prepare-content --game=PATH` and `--play` with launch options (`--fullscreen`/`--windowed` for one run; `--renderer=`, `--resolution=`, `--fps=`, `--aspect=`, `--vsync=`, `--pgxp=`, `--textures=`, `--screen=`, `--scanlines=`, `--smooth=`, `--shorter-loads=`, `--rumble=` saved to the same files). It installs itself: Standard (a numbered folder per launcher build under the chosen folder, a Start menu shortcut, `HKCU\Software\Mega Man Battle & Chase Recomp`, the game, its tools and logs in `%LOCALAPPDATA%\Mega Man Battle & Chase Recomp`, memory cards in `%APPDATA%`) or Portable (`portable.txt`; everything in `Data` beside it). A folder of release 0.1.0 (a `Data\Installations` beside the launcher) carries on as Portable. Launcher updates go through WinSparkle 0.9.4: a check once a day in a separate process, an `appcast.xml` feed at the latest release, and Ed25519 signatures checked against `release/update-public-key.txt`. The Linux launcher (`mega-man-battle-and-chase-recomp` in the archive's top folder) is a program with a window and the commands `setup <disc> [--portable]`, `play`, `rebuild`, `verify`, `check`, `keys`, `folders` and `shortcut`, and the same `--prepare-content` and `--play` for RecompLauncher. The installation id is the same digest of `source.zip`, so Windows, Linux and RecompLauncher use the same folder names. |
| `scripts/prepare_windows.ps1` | The setup worker. It checks the disc image, fetches the build tools, unpacks the source into a short work folder, runs `build_game.py`, carries `settings.toml`, `keybinds.ini`, `input.ini` and `mods\state.toml` over from the last installation (or from the one it rebuilds), writes `ready`, and deletes the work folder. |
| `scripts/build_game.py` | Runs PSXRecomp's own `title.py build --mode release` with only the tool pack on `PATH` (and, on Linux, the system's `/usr/bin` and `/bin` after it, for the shell and file commands) and with home, temporary and cache folders inside the work folder. It then copies the runtime payload into the installation. The same script builds on Windows and on Linux. |
| `scripts/prepare_linux.sh` | The Linux setup worker, step for step the Windows one: the same disc check (with `sha1sum`), the Linux build of the same pack (below), the source unpacked into a work folder beside the installation, `build_game.py` with the pack's Python, the same carried files, `ready`, and the work folder deleted. Exit code 3 and `wrong-input game <reason>` for a wrong disc. |
| `release/package.py` | Hands over to the shared launcher's packager: it builds the source ZIP with `release/source_bundle.py` from committed files and checks it against its manifest, compiles the launchers (Windows with LLVM-MinGW 20261117, `--fetch-windows-tools`; Linux with the Linux build of the `cmake-clang-v1` pack), embeds the support files (the source ZIP, the worker, the default keys, the documents, the notices and `WinSparkle.dll`) and the update channel, reads them back from the finished programs, writes the Linux archive and reads it back, and writes `dist/<version>-<id>/`: the launcher, the RecompLauncher ZIP, the Linux archive and `SHA256SUMS`. It keeps `recomplauncher.json`'s `done` paths in step with the installation id (`--write-manifest`). |
| `release/check_release.py` | Hands over to the shared launcher's release check, which checks a release folder before it is published: the file names, the packages' contents (the Windows ZIP's launcher; the Linux archive's executable launcher and worker, and that its `source.zip` builds the installation `recomplauncher.json` names), `SHA256SUMS`, `appcast.xml`, and the RecompLauncher catalog patterns in `release/launcher-catalogs.json`. |

## Making a release

1. Set `release/version.txt` to the next build number and version, and write
   `release/notes-<version>.md` (its text before "Download" is what the update dialog shows).
2. Commit everything. `release/package.py` refuses uncommitted changes, in the title or in the
   frameworks.
3. Run `python release/package.py --fetch-windows-tools`. It writes `dist/<version>-<id>/` and updates the installation id
   in `recomplauncher.json`; commit that file. It is not part of the source, so that commit leaves
   the id as it is. Running the packager again gives the same source ZIP and the same launcher,
   byte for byte (the linker writes no build time), so anyone can check a published launcher
   against its commit.
4. Run `python release/update_tools.py sign dist/<folder>`. It signs the launcher with the private
   key (`%USERPROFILE%\.config\mmbc-recomp\update-signing.key`, never committed), checks the
   signature against the committed public key and writes `appcast.xml`.
5. Run `python release/check_release.py dist/<folder>`.
6. Publish the five files of the folder as the release `v<version>`, titled "Mega Man Battle & Chase
   Recomp v<version>", with the release notes. Older launchers read `appcast.xml` from the latest
   release.

The update key is the only copy: keep a backup of it. Without it, players' launchers cannot accept
another update.

## On the player's PC

1. **Disc.** The `.cue` must name one track, the `.bin` must be beside it, 339,243,072 bytes, SHA-1
   `e5b2d0b8459c637eb16b0595ce6d7a95883d13b2` (the Redump dump of SLES-00766). Anything else is
   refused at once with `wrong-input game <reason>` and exit code 3. A `.chd` is passed on, and
   PSXRecomp checks its track digests before it reads anything. PSXRecomp's generation checks
   the dump again against `game.toml [prepare_disc]`.
2. **Tools.** The `cmake-clang-v1` pack 1.0.14 for Windows x64 (llvm-mingw clang 22.1.8, CMake
   3.31.12, Ninja 1.13.2, SDL3 3.4.10, zlib, Python 3.12.13), from
   `https://github.com/RetroPortingToolKit/RetroPorting-Toolchains/releases/download/v1.0.14/cmake-clang-v1-windows-x64.zip`,
   209,497,009 bytes, SHA-256 `28da9742385e7ff875b3d9311e8ed89dbdc84f27b6ecba2bc0d0acc11f6d2b4d`.
   It is downloaded once, checked, unpacked, and the ZIP is deleted. Installations share it.
3. **Build.** The source is unpacked into `%TEMP%\mmbc-<id>` (or `C:\mmbc-<id>` if the temporary
   folder's path is too long). Windows stops at 260 characters in a path, and PSXRecomp's build tree
   reaches 165 characters below the source folder, so the build cannot run inside a data folder of
   any length. The build runs offline (`PSX_DEPS_OFFLINE=1`). It links only the OpenBIOS backend
   (`PSXRECOMP_BIOS_STEMS=OpenBIOS`), because PSXRecomp's default list also compiles Sony's
   SCPH-1001 BIOS from a retail image that a player does not have. git is not installed, so a
   stand-in `git.exe` answers `rev-parse` with the title commit from `SOURCE_MANIFEST.txt`.
4. **Installation.** `Installations\<id>\SLES-00766\` holds `game\` and `disc\` (the checked
   copy of the disc that the game reads, and that a launcher update builds from), then `ready`. `game\` holds what PSXRecomp's own
   release staging takes: the executable, `game.toml`, `psx_game_version.txt`, `assets\`,
   OpenBIOS, `mods\`, the controls files and the license notices. `<id>` is the first 16 hex
   digits of the source ZIP's SHA-256, so every launcher version builds its own installation.
   `settings.toml`, `keybinds.ini`, `input.ini` and `mods\state.toml` are copied from the newest
   earlier installation.

A Standard installation keeps the game, the tools, the unpacked support files (`Source\<id>`) and the
logs in `%LOCALAPPDATA%\Mega Man Battle & Chase Recomp` (in `Data\` beside its numbered launcher
folders when the player chose another folder), and the memory cards in
`%APPDATA%\Mega Man Battle & Chase Recomp\Memory Cards`. Releases up to 0.2.1 kept the game and the
tools in `Data\` beside the numbered folders; the first start of a later launcher moves them, leaves a
link in their place and lists each step in `logs\moved.log`. A Portable one keeps all of it in
`Data\` beside itself. On Linux it is `~/.local/share/mega-man-battle-and-chase-recomp` (or `Data/`
beside a portable launcher), the tools in its `Tools` folder; releases up to 0.2.1 kept them in
`~/.cache/mega-man-battle-and-chase-recomp/tools`, which the first start of a later launcher moves. Under RecompLauncher (`RECOMPLAUNCHER=1` or
`RECOMPLAUNCHER_DATA=<folder>`) the tools go to `cache\tools`, the unpacked support files to
`cache\support\<id>`, and installations, memory cards and logs to the data folder.

### On Linux

The same steps, with these differences. **Tools:** the `cmake-clang-v1` pack 1.0.14 for Linux x64 (LLVM
clang and lld 22.1.8 with an Ubuntu 22.04 build sysroot, CMake 3.31.12, Ninja 1.13.2, SDL3 3.4.10 and
zlib as static libraries, Python 3.12.13), from
`https://github.com/RetroPortingToolKit/RetroPorting-Toolchains/releases/download/v1.0.14/cmake-clang-v1-linux-x64.zip`,
833,435,449 bytes, SHA-256 `597c8d343a3cf02ba6f6b2ae7cf6fe2fef125dde8feff62a144e8dd3da3d484e`,
2.5 GB unpacked. The pack's clang compiles against its own sysroot and never reads `/usr/include`, so
no compiler or development package of the system takes part; the build's environment also hides
the system's `pkg-config` files. The player needs only `curl` or `wget`, `unzip` (or Python 3) and
glibc 2.35 (the pack's clang and lld need 2.34; the game is linked against the sysroot's 2.35).
**Build:** in `Installations/<id>/work` (Linux has no path-length limit), deleted afterwards. git is
not installed in the build's `PATH` either, so a stand-in `git` answers `rev-parse` as on Windows.
**Game:** `Mega_Man_-_Battle___Chase`, which links SDL3 statically and loads the system's OpenGL, X11
or Wayland, and sound libraries at run time.

## Where this differs from PSXRecomp

PSXRecomp's own release packager (`psxrecomp/tools/package_title_release.py`, configured by
`packaging/release.toml`) ships the compiled game. `psxrecomp/docs/ci/BUNDLED_RELEASES.md`
retires setup-host distribution: "never ship a stub that asks the player to … download
compilers". This title deliberately does the reverse, on its owner's decision. So the release
tooling here is the title's own, and the framework is used unchanged, only through `title.py
build`. `packaging/release.toml` stays for developer builds and is not used for public releases.

## Checks

Run on the development PC (Windows 11, i9-12900K, 24 threads). RecompLauncher mode was run with its
environment variables (`RECOMPLAUNCHER=1`, `RECOMPLAUNCHER_DATA`), not from RecompLauncher itself.

Release 0.1.0 (2026-12-15):

| Check | Result |
| --- | --- |
| Clean-room build of the exported source, with only the pack's tools | Compiled in 1.2 minutes (23 jobs). The game booted on OpenBIOS from the PAL disc with OpenGL at 4x and ran 5,250 frames with no errors in its log. |
| `--prepare-content` from an empty data folder | Disc checked, pack downloaded and checked, game built and installed in 117 s. Both `done` files are there, the work folder is gone, and the pack was the only download. |
| The Japanese disc offered instead | Refused at once: `wrong-input game … its track is 650880720 bytes, not 339243072`, exit code 3, before any download. |
| A data folder whose path is 141 characters long | Refused at once with the path-length message, before any download. |

Release 0.2.0, the new launcher (2026-12-15):

| Check | Result |
| --- | --- |
| Upgrade from 0.1.0 | The new launcher, put in a 0.1.0 folder, became a Portable installation, found the 0.1.0 build, rebuilt from its disc copy without asking, carried `settings.toml`, and moved `Data\saves` to `Data\Memory Cards` on Play. |
| Settings pages | Every control of the Display, Picture, Game settings and Controls pages, changed in the window, wrote the expected key to `settings.toml` or `mods\state.toml` (and back), leaving the other lines as they were. The values were shown again by a new launcher session. |
| Play | The game started with the launcher's settings; its log shows OpenGL, 4x, the CRT model, and high frame rate active at 144 with the render and present threads. It wrote its memory cards to `Memory Cards`. |
| RecompLauncher `--prepare-content` | Built from the disc into an empty data folder; both `done` files there, exit code 0. |
| RecompLauncher `--play` with launch options | `--windowed --renderer opengl --resolution=3 --fps=120 --aspect=16:9 --vsync=off --pgxp=full --textures=xbr --screen=composite --scanlines=on --smooth=off --shorter-loads=off --rumble=low` were written to the game's files; its log shows 3x, widescreen and high frame rate active. Closing the game window returned exit code 0. |
| Standard installation | `--install Standard` made the numbered folder, the Start menu shortcut and the registry key; the game built beside it, and Play put the memory cards in `%APPDATA%`. All of it was removed afterwards. |
| Update | A launcher built for a loopback feed and a test key found a signed 0.2.1 in `appcast.xml`, downloaded it, checked its signature, closed, and `--apply-update` reinstalled the Portable folder and opened the new launcher. The project key signed and verified a release folder; `check_release.py` passed it. |
| Packaging | The source ZIP matches its manifest file by file and holds no disc, save or program file; the linked exe holds the support ZIP, the installer and the update channel byte for byte, and the drawn icon. |

Release 0.2.1, the Linux version (2026-12-16), under WSL 2 on the same PC (Ubuntu 24.04, glibc 2.39,
Mesa llvmpipe OpenGL 4.5 through WSLg), from the packaged archive unpacked in the Linux file system:

| Check | Result |
| --- | --- |
| The Japanese disc, and a `.bin` instead of its `.cue` | Refused at once, before any download, with the same reasons as on Windows; under RecompLauncher (`--prepare-content`) with `wrong-input game …` and exit code 3. |
| `setup --portable` from an empty folder | Disc checked, pack downloaded and checked (`checksum ok`), unpacked, game built (1.2 minutes) and installed in 2 m 48 s; the work folder is gone, and the applications menu entry starts the portable copy. |
| `verify` | The game booted on OpenBIOS from the PAL disc, reached the game's own code at picture 1,031 and stopped by itself at 2,000, with no error. |
| Play | The game opened its window and showed the attract demo in 3D at 5x (picked for the screen), with its memory cards in `Memory Cards`. |
| RecompLauncher `--prepare-content`, then `--play` with launch options | Built from the disc into an empty data folder; both `done` files there. Every launch option of `recomplauncher.json` was written to `settings.toml` or `mods/state.toml` as the Windows launcher writes it, and the game's log shows 3x, widescreen and high frame rate at 120 in effect. Big Picture's fullscreen for one run, and putting it back afterwards, were checked with the settings helper alone. |
| Upgrade and `rebuild` | With an earlier installation id in `Installations`, `play` built the new one from its disc copy, carried `settings.toml` and removed the old one; `rebuild` built it again and kept the settings. |

The shared launcher, version 2 (2026-12-19, not released; launcher `src/recomp-launcher` at the commit
`src/recomp-launcher.txt` names, installation `8264ab4836d98e05`), against 0.2.1's published launcher.
Test installations used `MMBC_TEST_ACCOUNT` (a folder for the account's folders, the registry key
`... (test)`); 0.2.1, which has no such switch, was only installed Portable:

| Check | Result |
| --- | --- |
| Launcher pages | All six pages, opened from a download and from a Portable folder with a ready build, are pixel-identical to 0.2.1's (PrintWindow at 2200×1300). |
| Settings | RecompLauncher's `--play` from the same `settings.toml` and `mods\state.toml` with the same options, with a stand-in game, in 1,500 random cases (odd values, comments, quoted keys, repeated keys and blocks, CRLF, other tables, wrong options, Big Picture, the game's own menu changing the window mode during the run) and 40 cases of frame rates the mod cannot take: both files during and after the run, the game's command line and the exit code are 0.2.1's. The first start's `settings.toml` is 0.2.1's. |
| Portable upgrade from 0.2.1 | 0.2.1 installed Portable and built the game (3 minutes). The new launcher installed over it as `--apply-update` does: 0.2.1's unpacked files retired, its update choice moved to `Data\Updater`, the game, its settings, keys, mods, memory cards, save states and tools byte-identical; `--verify` passed. |
| Standard upgrade from 0.2.1 | 0.2.1's Standard layout (its own files in a numbered folder, `Data` beside it, memory cards in Roaming, the test registry key): a new numbered folder, the registry key and Start menu shortcut point to it, the game and tools moved to the account's local folder with a link left at `Data`, each step in `logs\moved.log`; every file identical; `--verify` passed. A downloaded launcher of the same build handed over to it. |
| Update to a new installation | From a 0.2.1 Portable folder, `--update-game` built `8264ab4836d98e05` from the disc copy 0.2.1 kept in 134 s, carried `settings.toml`, `keybinds.ini` and `mods\state.toml`, kept the memory cards, and kept 0.2.1's build as the previous one; `--verify` passed. A first try stopped in CMake's configure step (it could not run Ninja for a test compile) while a Linux build ran alongside; the retry passed. |
| RecompLauncher | `--prepare-content` into an empty data folder built the game (1.7 minutes) with both `done` files there; again without the disc, `Already built`. The game is 0.2.1's build but for its build time stamps. A second prepare during the build was refused (another setup is building it). |
| Linux (WSL, the same PC) | 0.2.1's script set the game up (not portable, under a made-up `HOME`, 3 minutes). The new program, from its unpacked folder: the tools moved from `~/.cache` to `Tools`, `--install` put it in `~/.local/bin` and the applications menu, every file identical, `verify` passed. With a new installation, `--update-game` built it in 94 s and carried the settings, keys and memory cards. |
| Packaging | The shared packager's source ZIP is `source_bundle.py`'s, checked against its manifest; the release scripts' and launcher's own files stay out of it (`tests/test_shared_launcher.py`). |

Since these checks (2026-12-23), `README.md` and `THIRD_PARTY.md` say that `release/game.json` is GPL-3.0-only,
as the shared launcher is. Both are in the source the player's PC builds from, so the installation is now
`b15a6c284fc69545`; the game's code and the launcher are unchanged, and an update from 0.2.1 still builds the
game once.

## Not yet done

- Linux on a Linux PC, a Steam Deck, another distribution or a graphics driver other than WSLg's,
  and with a controller. RecompLauncher's Linux build has not run the manifest; only its
  environment was reproduced, as on Windows.
- RecompLauncher itself has not run the manifest; only its environment was reproduced. The
  `mmbcrecomp` catalog entry does not exist yet (`release/launcher-catalogs.json`).
- PSXRecomp's PGO training and the title's cached overlay code are not used, because the
  player's build has neither. The game has no code overlays, so only PGO's speed gain is lost.
