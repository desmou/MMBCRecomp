# Mega Man Battle & Chase Recomp v0.2.1 — Linux (experimental)

Play the European PlayStation release of *Mega Man: Battle & Chase* on Windows x64, and now try it on Linux x64 (experimental). The launcher builds a native game on your PC from your own disc.

> **European PlayStation disc required.** Use a `.cue`/`.bin` or `.chd` image of your own disc (`SLES-00766`).

### In this release

- **Linux x64 (experimental).** Unpack the archive and run `./mega-man-battle-and-chase-recomp setup` followed by the path of your disc image. It checks the disc as the Windows launcher does, downloads the same release of the build tools for Linux once (830 MB, checked against its SHA-256: no compiler or development package of your system is used), builds the game and adds it to the applications menu. It needs glibc 2.35 or newer (Ubuntu 22.04, Debian 12, Fedora 36, SteamOS 3 or later), an OpenGL 3.3 driver, and `curl` (or `wget`) and `unzip`.
- **RecompLauncher on Linux.** The Linux archive carries `recomplauncher.json` too: RecompLauncher can build the game from your disc and start it with the same settings as on Windows.
- **Windows: nothing new to do.** Updating builds the game again from the disc copy your installation kept, as every update does, and keeps your settings and memory cards. The game itself is unchanged from 0.2.0.

### Download

- **Windows x64.** Open the standalone EXE, click **Choose disc…**, choose Standard or Portable and select a writable folder. First setup needs internet and about 1.2 GB beyond your image, with 1 GB more on the system drive while it builds. [Windows launcher](https://github.com/desmou/MMBCRecomp/releases/download/v0.2.1/Mega-Man-Battle-and-Chase-Recomp-Windows-x64.exe)
- **Linux x64 (experimental).** Unpack the archive, then run `./mega-man-battle-and-chase-recomp setup "/path/to/Mega Man - Battle & Chase (Europe).cue"` in the unpacked folder. First setup needs internet and about 4 GB beyond your image (the build tools take 2.5 GB of it). [Linux archive](https://github.com/desmou/MMBCRecomp/releases/download/v0.2.1/Mega-Man-Battle-and-Chase-Recomp-v0.2.1-Linux-x64.tar.gz)
- **RecompLauncher.** Extract the ZIP (Windows) or the archive (Linux) to a library folder, keeping the launcher and `recomplauncher.json` together, then choose **Add a build**. [Windows x64 ZIP](https://github.com/desmou/MMBCRecomp/releases/download/v0.2.1/Mega-Man-Battle-and-Chase-Recomp-v0.2.1-Windows-x64.zip)
- **Source archives.** GitHub supplies the source for this tag. [Tagged source](https://github.com/desmou/MMBCRecomp/tree/v0.2.1)

### Known limitations

The Linux version has no window of its own yet: it is set up and started from a terminal or the applications menu, and the game's own menu (F1) changes its settings. It was tested under WSL on Windows 11 (Ubuntu 24.04): setup from the disc, a run into the attract demo and play in a window; it has not been tested on a Linux PC, a Steam Deck, or with a controller. High frame rate and widescreen are experimental: high frame rate has been checked in a Grand Prix race, and adds no frames while widescreen is on. Sound, a complete playthrough, hands-on controller testing, AMD and Intel graphics cards and Windows 10 remain open. [Player guide](https://github.com/desmou/MMBCRecomp/blob/v0.2.1/README.md) · [Component notices](https://github.com/desmou/MMBCRecomp/blob/v0.2.1/THIRD_PARTY.md)
