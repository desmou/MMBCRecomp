# Mega Man Battle & Chase Recomp

[![PolyForm Noncommercial 1.0.0](https://img.shields.io/badge/license-PolyForm%20Noncommercial%201.0.0-blue)](LICENSE)

An unofficial native PC port, in progress, of the PlayStation kart racer *Mega Man: Battle & Chase*
(Europe), made by static recompilation on [PSXRecomp](https://github.com/RetroPortingToolKit/psxrecomp).
The game's MIPS code is translated to C ahead of time and runs on PSXRecomp's own PlayStation
runtime. The console's BIOS is the free OpenBIOS from PCSX-Redux: no Sony BIOS image is needed.

> **An early preview.** The game boots from the disc and plays its attract demo in 3D at four times
> the PlayStation's resolution with PGXP. It has not yet been played by hand. See [Status](#status).

**No game files are included.** You need a disc image you made from your own *Mega Man: Battle &
Chase* (Europe) disc. This project cannot help you find game files.

## What the port adds

All of it is optional. With everything off, the game runs as it did on a PAL PlayStation.

- **Higher resolution.** OpenGL draws at 1x–32x the original resolution (4x by default).
- **PGXP, in full.** Polygons keep their exact positions instead of snapping to whole pixels, so they
  stop wobbling, and textures stop warping. Both are on by default. The launcher's **Full** PGXP
  setting adds two more: CPU propagation, which keeps the precision through the game's own maths,
  and precise culling, which decides from the exact positions which polygons face away and are
  hidden, so small or thin polygons stop flickering out. With all four on, every polygon in the
  attract demo was drawn from exact positions.
- **Picture options.** A CRT screen model with scanlines, smoothing, texture and movie filtering,
  and post-processing (FXAA, bloom, shaders).
- **The recomps' launcher.** The same launcher as the author's other recomps: it builds the game from
  your disc, keeps it up to date with signed updates, and sets the game's graphics, enhancements and
  rumble on its Graphics, Game settings and Controls pages.
- **What PSXRecomp gives every port:** keys and gamepads set up to your liking, save states,
  high-quality SPU audio, and input replays.
- **Shorter loads.** The game's data files are read from a verified copy in memory instead of a
  double-speed CD drive, while the game's own loader still runs and handles every byte. Going from
  the last menu into a Versus race takes 12.8 s instead of 17.1 s; the file loads in that span
  drop from 5.2 s to under 1 s. What remains is the game's own work: decompression, screen fades
  and the pre-race intro. Music and voices still stream from the drive. Only files that match the
  original disc are served this way; anything else loads from the drive as before. On by default;
  turn it off on the launcher's Game settings page to load exactly as the original drive did.
- **Rumble.** The game never used the pad motor; a controller that can rumble now shakes when your
  kart is hit by an attack, launched into the air, caught by an item or falls off, taps when it hits
  a wall or another kart, and gives a light pulse on a boost or a stalled start. In Versus mode each
  player's own pad rumbles. It is on at Medium; the launcher's Controls page turns it off or sets Low,
  Medium or High (60%, 100%, 130%), the same scale as the other Mega Man recomps. It only reads the game's
  memory and changes nothing in the game. `MMBC_RUMBLE_LOG=1` prints each pulse to the console.
- **Original-disc check.** The game starts only from a dump that matches the original disc, byte for
  byte.
- **High frame rate (experimental, off by default).** The game draws 16.7 images per second; this
  adds images in between, up to your display's refresh rate or a rate you choose (50 to 360). Each
  in-between is drawn from the game's own 3D models, trees, shadows and sky, moved part of the way
  toward the next image, which the game has already finished. It adds no input delay, and every
  original image still appears on time. The HUD changes when the original does. It needs OpenGL
  with the render and present threads on, which the launcher turns on with it. So far it has only
  been checked in a Grand Prix race; choose a frame rate on the launcher's Graphics page.

- **Widescreen 16:9 (experimental, off by default).** Races show more of the course to the left and
  right, at the original proportions, drawn by the game's own 3D engine rather than stretched. The
  HUD moves to the screen edges; the pause menu, the lap table and the one-player lower panel stay
  in the middle. Title, menus and the select screens stay 4:3. Checked in Grand Prix, Versus split
  screen and Time Attack races. High Frame Rate adds no frames while this is on. Choose the aspect
  ratio on the launcher's Graphics page.

Details of each enhancement are in [docs/ENHANCEMENTS.md](docs/ENHANCEMENTS.md).

## The disc

| | |
| --- | --- |
| Product number | `SLES-00766` |
| Tracks | one data track (MODE2/2352) |
| Size | 339,243,072 bytes |
| CRC32 | `40b21cd3` |
| SHA-256 | `5ac6d77538645128b1426fc7d84a6681f3a285ed1d8ecab0bdbf273a2a89d354` |

The disc boots `SLES_007.66`, a small loader that plays the Capcom logo and then loads
`ROCKBC.EXE`, which is the whole game. The game is the part translated ahead of time. This is the
official English release. The Japanese *Rockman: Battle & Chase* and the *Mega Man X Collection*
release are different programs and are not what this is made from.

## Playing

The release contains none of the game. Its launcher carries this port's source and builds the game
on your PC from your own disc, as the other recomps in this family do. Windows x64 is the main
platform; an experimental [Linux version](#on-linux-x64-experimental) builds the game the same way.

### With the launcher (Windows x64)

1. Download `Mega-Man-Battle-and-Chase-Recomp-Windows-x64.exe` and start it.
2. Press **Choose disc…** and pick your disc image: the `.cue` with its `.bin` beside it, or a
   `.chd`. It must be the European disc and match the dump below exactly; another disc or a
   changed image is refused before anything is downloaded.
3. Choose **Standard** (a Start menu shortcut; memory cards and save states in your Windows profile)
   or **Portable** (everything in one folder), and the folder.
4. The launcher downloads its build tools once (the `cmake-clang-v1` 1.0.14 pack, 210 MB, checked
   against its SHA-256) and builds the game. On a 24-thread desktop PC the whole setup took about two
   minutes; it takes longer with fewer cores. You can also drop the disc image on the launcher to
   start straight away.
5. Press **Play**.

The launcher's pages set the game's own settings, so the game's menus and the launcher always agree:

| Page | Settings |
| --- | --- |
| Graphics: Display | Window mode, renderer (OpenGL or software), resolution (1× to 9×, or the window's), frame rate (experimental), aspect ratio (widescreen, experimental), VSync |
| Graphics: Picture | PGXP (off, geometry, geometry and textures, or full), texture filtering, screen look (clean, CRT, composite, Trinitron), scanlines, sharp or smooth scaling |
| Game settings | Shorter loads; the memory card folder; the keys used during play |
| Controls | Rumble; **Edit keys…** opens `keybinds.ini` |
| Build & updates | The installation folder, update checks, the game folder, the setup log and the setup guide |

The launcher checks for a new version once a day (**Check for Updates…** on the Build & updates
page) and installs only releases signed with the project's key. A new version builds the game
again from the copy of your disc that the installation kept, and keeps your settings.

Where things are kept:

| | Standard | Portable |
| --- | --- | --- |
| Launcher | `%LOCALAPPDATA%\Programs\Mega Man Battle & Chase Recomp\<build>` (the folder you chose) | the folder you chose |
| Game, with its checked disc copy and its settings (`Installations\<id>\SLES-00766`), the build tools (`Tools`, 0.8 GB) and the logs | `%LOCALAPPDATA%\Mega Man Battle & Chase Recomp` (`Data` in a folder you chose) | `Data` |
| Memory cards and save states | `%APPDATA%\Mega Man Battle & Chase Recomp\Memory Cards` | `Data\Memory Cards` |

The installation takes 0.36 GB, and the build needs about 1 GB more on the system drive while it
runs. The first start after an update from 0.2.1 or earlier tidies a Standard installation in the
default folder: the game, its settings and the build tools move from
`%LOCALAPPDATA%\Programs\Mega Man Battle & Chase Recomp\Data` to `%LOCALAPPDATA%\Mega Man Battle & Chase Recomp`,
and a link is left in their place for the earlier launcher. Memory cards do not move. The launcher
says once where things went, and `logs\moved.log` lists each step. From 0.1.0, put the new launcher in
the old launcher's folder and open it: it carries on there as a Portable installation, builds the new
version from the old installation's disc copy, and moves `Data\saves` to `Data\Memory Cards`.

**RecompLauncher:** `Mega-Man-Battle-and-Chase-Recomp-v<version>-Windows-x64.zip` holds the same
launcher with `recomplauncher.json`, and the Linux archive carries the same file. RecompLauncher asks
for the disc, runs the same build, keeps the files in its own data folder and starts the game; its
Settings page offers the same choices as the launcher's pages.

### On Linux x64 (experimental)

The Linux launcher has a window, as on Windows, and the same commands in a terminal; in play the game's
own menu (F10) changes its settings too. It needs an x64 PC with glibc 2.35 or newer (Ubuntu 22.04, Debian 12, Fedora 36, SteamOS 3 or later), an OpenGL 3.3 driver,
`curl` (or `wget`) and `unzip`, and about 4 GB free beyond your disc image. No compiler or
development package is needed: setup downloads the Linux build of the same `cmake-clang-v1` 1.0.14
pack the Windows launcher uses (830 MB; clang with its own build sysroot, CMake, Ninja, SDL3 and
Python), checks it against its SHA-256, and builds with it alone.

Unpack **Mega-Man-Battle-and-Chase-Recomp-vX.Y.Z-Linux-x64.tar.gz** and open
**mega-man-battle-and-chase-recomp** in the unpacked folder. Choose your disc image, then **Install**
(the launcher goes to `~/.local/bin` and the applications menu, the game and memory cards to
`~/.local/share/mega-man-battle-and-chase-recomp`) or **Keep it here** (a `Data` folder beside the
launcher). In a terminal the same is:

```sh
./mega-man-battle-and-chase-recomp setup "/path/to/Mega Man - Battle & Chase (Europe).cue"   # add --portable to keep it here
./mega-man-battle-and-chase-recomp play
```

Setup checks the disc as on Windows (another disc or a changed image is refused before anything is
downloaded) and builds the game. `play` starts it; it takes the same settings as RecompLauncher, kept
for later starts (`--resolution=5`, `--fps=144`, `--aspect=16:9`, `--rumble=high` and so on;
`--fullscreen` and `--windowed` apply to that start only). `./mega-man-battle-and-chase-recomp help`
lists the other commands: `rebuild`, `verify` (a 2,000-picture run without a window), `check`, `keys`,
`folders` and `shortcut`. A new version of the launcher builds the game again from the disc copy the
installation kept, and keeps your settings. The first start of a launcher newer than 0.2.1 moves the
build tools from `~/.cache/mega-man-battle-and-chase-recomp/tools` to the `Tools` folder below.

| | Linux | Linux, portable |
| --- | --- | --- |
| Game, with its checked disc copy and its settings | `~/.local/share/mega-man-battle-and-chase-recomp/Installations/<id>/SLES-00766` | `Data/Installations/<id>/SLES-00766` |
| Memory cards and save states | `~/.local/share/mega-man-battle-and-chase-recomp/Memory Cards` | `Data/Memory Cards` |
| Build tools (2.5 GB, safe to delete after setup) | `~/.local/share/mega-man-battle-and-chase-recomp/Tools` | `Data/Tools` |

### Building it yourself

You need:

- Your disc as an image: a `.cue` with its `.bin`.
- Python 3, and the build tools PSXRecomp uses (CMake, Ninja and clang from the `cmake-clang-v1`
  toolchain pack, or MSYS2's MinGW-w64). See [psxrecomp/docs/BUILDING.md](psxrecomp/docs/BUILDING.md).

```sh
git clone --recursive https://github.com/desmou/MMBCRecomp
cd MMBCRecomp
python psxrecomp/tools/title.py build --project-root . --mode release --disc "C:/path/to/Mega Man - Battle & Chase (Europe).cue"
```

The first build checks the disc, copies what the build needs into `disc/` (git ignores it),
translates the game's code and compiles it. The game is
`build/release/Mega_Man_-_Battle___Chase.exe`. Start it and choose your disc on its Home page, or
start it straight into the game:

```sh
build/release/Mega_Man_-_Battle___Chase.exe --no-launcher --disc "disc/Mega Man - Battle & Chase (Europe).cue"
```

### Controls

| PlayStation | Keyboard | Gamepad |
| --- | --- | --- |
| D-pad | Arrow keys | D-pad / left stick |
| Cross, Circle | X, S | South, east buttons |
| Square, Triangle | Z, A | West, north buttons |
| L1, R1 | Q, W | Shoulders |
| L2, R2 | E, R | Triggers |
| Start, Select | Enter, Right Shift | Start, Back |

The keyboard column is the default `keybinds.ini`; the gamepad column is the usual layout and has not
been checked button by button. Keys and buttons are changed in `keybinds.ini` beside the game:
**Edit keys…** on the launcher's Controls page opens it.

## Status

| | |
| --- | --- |
| Start-up | Boots on OpenBIOS from the original disc to the game's entry; the disc check passes. |
| Attract demo | Plays, in 3D, at 4x with PGXP (OpenGL), seen in window captures. |
| Races | Grand Prix race on STREET reached and driven with scripted input (2026-12-14); not yet played by hand. |
| Sound | Not yet checked on this disc. |
| Speed | 50 Hz, as on a PAL PlayStation. |
| Widescreen | Experimental: Grand Prix, Versus and Time Attack races checked with scripted input (2026-12-15). |

## Saves and removal

With the launcher, memory cards are `card1.mcd` and `card2.mcd` in the `Memory Cards` folder
(**Open saves folder** on the Game settings page), with the save states; settings
(`settings.toml`), keys (`keybinds.ini`) and enhancement choices (`mods\state.toml`) are beside the
game in its installation folder (**Open game folder** on the Build & updates page). Deleting a
Portable folder removes everything. A Standard installation is removed by deleting its folder, its
Start menu shortcut, `%LOCALAPPDATA%\Mega Man Battle & Chase Recomp`, `%APPDATA%\Mega Man Battle & Chase Recomp`
and the registry key `HKEY_CURRENT_USER\Software\Mega Man Battle & Chase Recomp`. RecompLauncher keeps the same files in
its own data folder.

On Linux, deleting `~/.local/share/mega-man-battle-and-chase-recomp`, the launcher in `~/.local/bin`
and the menu entry (`mega-man-battle-and-chase-recomp shortcut --remove`) removes everything; a
portable folder is deleted as a whole.

In a build of your own, memory cards are in `saves/` beside the game (or where `--memcard-dir`
points), and the settings files are beside the game in `build/release/`. Deleting the folder removes
everything.

Releases are made with `python release/package.py`; [docs/RELEASE.md](docs/RELEASE.md) describes
how the launcher builds the game and what it checks.

## License

[PolyForm Noncommercial License 1.0.0](LICENSE), the license of the PSXRecomp framework this port is
built on, with PSXRecomp's [additional permissions](psxrecomp/PERMISSIONS.md).
`release/game.json`, this game's part of the launcher the author's recomps share, is GPL-3.0-only, as
that launcher is. [THIRD_PARTY.md](THIRD_PARTY.md) lists every component and its license.

This project is not affiliated with Capcom or Sony. *Mega Man* and *Battle & Chase* are trademarks of
Capcom. Developed with AI assistance (Claude).
