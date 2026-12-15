# How the release works

The public release contains none of the game. It is a launcher that builds the game on the
player's PC from the player's own disc, as the other recomps in this family do (MM8Recomp,
MMX8Recomp, CSSRecomp). The owner chose this model on 2026-12-15.

## The pieces

| File | What it does |
| --- | --- |
| `release/source_bundle.py` | Lists the public source: the title's own files as git tracks them, and `psxrecomp/` and `recomp-ui/` at their pinned commits less what a build does not read (documentation, tests, fixtures, CI). It adds the one dependency archive the build would otherwise download (libwebp, from PSXRecomp's own pin in `third_party/deps.manifest`, checked against its SHA-256). It refuses any disc, save or program file in the title's tree, and writes `SOURCE_MANIFEST.txt` with every file's SHA-256 and the commits. |
| `launcher/Launcher.cpp` | The launcher: a small Win32 window (choose disc, progress, Play, Open log, Open folder; a disc image dropped on the exe starts the build at once) and the RecompLauncher commands `--prepare-content --game=PATH` and `--play`. Play in the window opens the game's own launcher (Settings, Mods, Controls) with the disc chosen; `--play` starts the game directly with `--no-launcher` and passes its other arguments on. It carries the source ZIP and the setup worker as resources 201 and 202. |
| `scripts/prepare_windows.ps1` | The setup worker. It checks the disc image, fetches the build tools, unpacks the source into a short work folder, runs `build_game.py`, carries settings over from the last installation, writes `ready`, and deletes the work folder. |
| `scripts/build_game.py` | Runs PSXRecomp's own `title.py build --mode release` with only the tool pack on `PATH` and with home, temporary and cache folders inside the work folder. It then copies the runtime payload into the installation. |
| `release/package.py` | Builds the source ZIP, checks it against its manifest, compiles the launcher with the tool pack's clang and `windres`, and checks that the finished launcher holds the ZIP byte for byte. It writes `dist/` (launcher, RecompLauncher ZIP, a `.sha256` for each) and keeps `recomplauncher.json`'s `done` paths in step with the installation id. |

## Making a release

1. Commit everything. `release/package.py` refuses uncommitted changes, in the title or in the
   frameworks.
2. Run `python release/package.py`. It writes `dist/` and updates the installation id in
   `recomplauncher.json`.
3. Commit `recomplauncher.json`. The source records the last commit that changed the source, and
   this file is not part of it, so that commit leaves the id as it is. Running the packager again
   gives the same source ZIP and the same launcher, byte for byte (the linker writes no build
   time), so anyone can check a published launcher against its commit.
4. Publish the files in `dist/` as the release for `VERSION`.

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
   copy of the disc that the game reads), then `ready`. `game\` holds what PSXRecomp's own
   release staging takes: the executable, `game.toml`, `psx_game_version.txt`, `assets\`,
   OpenBIOS, `mods\`, the controls files and the license notices. `<id>` is the first 16 hex
   digits of the source ZIP's SHA-256, so every launcher version builds its own installation.
   `settings.toml`, `keybinds.ini`, `input.ini` and `mods\state.toml` are copied from the newest
   earlier installation.

The standalone launcher keeps everything in `Data\` beside itself. Under RecompLauncher
(`RECOMPLAUNCHER=1` or `RECOMPLAUNCHER_DATA=<folder>`) the tools go to `cache\tools`, the
unpacked support files to `cache\support\<id>`, and installations, saves and logs to the data
folder.

## Where this differs from PSXRecomp

PSXRecomp's own release packager (`psxrecomp/tools/package_title_release.py`, configured by
`packaging/release.toml`) ships the compiled game. `psxrecomp/docs/ci/BUNDLED_RELEASES.md`
retires setup-host distribution: "never ship a stub that asks the player to … download
compilers". This title deliberately does the reverse, on its owner's decision. So the release
tooling here is the title's own, and the framework is used unchanged, only through `title.py
build`. `packaging/release.toml` stays for developer builds and is not used for public releases.

## Checks

Run on 2026-12-15 on the development PC (Windows 11, i9-12900K, 24 threads). RecompLauncher
mode was run with its environment variables (`RECOMPLAUNCHER=1`, `RECOMPLAUNCHER_DATA`), not
from RecompLauncher itself.

| Check | Result |
| --- | --- |
| Clean-room build of the exported source, with only the pack's tools | Compiled in 1.2 minutes (23 jobs). The game booted on OpenBIOS from the PAL disc with OpenGL at 4x and ran 5,250 frames with no errors in its log. |
| `--prepare-content` from an empty data folder | Disc checked, pack downloaded and checked, game built and installed in 117 s. Both `done` files are there, the work folder is gone, and the pack was the only download. |
| `--play` | Started `game\Mega_Man_-_Battle___Chase.exe` with the installation's disc copy, `--memcard-dir <data>\saves` and the forwarded `--renderer opengl`. It ran 1,575 frames and wrote its memory cards to `<data>\saves`. |
| The Japanese disc offered instead | Refused at once: `wrong-input game … its track is 650880720 bytes, not 339243072`, exit code 3, before any download. |
| A data folder whose path is 141 characters long | Refused at once with the path-length message, before any download. The first version of the worker failed there while unpacking the pack. |
| Standalone launcher, `--prepare-content` in an empty folder | Built into `Data\` beside the exe in 124 s. |
| Standalone window | Captured with nothing built, during a build started by a dropped disc image (status from the log, bar moving, buttons disabled), and when done (Play enabled). That build was a new launcher version: it carried `settings.toml` and `keybinds.ini` over from the older installation. |
| Packaging | The source ZIP matches its manifest file by file, holds no disc, save or program file from the title's tree, and sits in the launcher byte for byte. |

## Not yet done

- Linux. The pack exists for Linux x64 (833 MB), but there is no worker or launcher build for it yet.
- Signed updates. A release is checked only by its `.sha256` files.
- The launcher window has not been used by hand, and its Play button has not been pressed (it
  opens a visible game window). The runtime supports that route: a `--disc` on the command line
  seeds its launcher's disc.
- RecompLauncher itself has not run the manifest; only its environment was reproduced.
- PSXRecomp's PGO training and the title's cached overlay code are not used, because the
  player's build has neither. The game has no code overlays, so only PGO's speed gain is lost.
