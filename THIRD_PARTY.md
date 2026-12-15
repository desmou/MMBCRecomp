# Credits and licenses

| Component | How this project uses it | Upstream |
| --- | --- | --- |
| PSXRecomp | The recompiler, the PlayStation runtime, the renderers and the release packager are Matthew Stanley's work at `e49a2b8`, a pinned submodule. It uses the PolyForm Noncommercial License 1.0.0 with additional permissions that keep the software and its games free to download and play. | [Source](https://github.com/RetroPortingToolKit/psxrecomp/tree/e49a2b82f3686e29c408fb6fa73b2b43e5a082b4) · [Included license](psxrecomp/LICENSE) · [Additional permissions](psxrecomp/PERMISSIONS.md) |
| Components inside PSXRecomp | PSXRecomp carries its own third-party code, including OpenBIOS (PCSX-Redux's free PS1 BIOS, which this port boots instead of a Sony BIOS image), libchdr, libwebp, json11, xBR and TinyCC. Its attribution file names each one with its license. | [Third-party attribution](psxrecomp/THIRD_PARTY_ATTRIBUTION.md) · [OpenBIOS notice](psxrecomp/bios/OpenBIOS.LICENSE) |
| recomp-ui | The launcher window is Matthew Stanley's MIT-licensed work at `0e41fc2`, a pinned submodule. | [Source](https://github.com/RetroPortingToolKit/recomp-ui/tree/0e41fc28e67185e6f64613ae037d09b76c1f7ac4) · [Included license](recomp-ui/LICENSE) |
| Shared cores | PSXRecomp pins Matthew Stanley's shared cores as submodules: the MIPS recompiler, audio, diagnostics, input, mod, persistence and presentation cores under the MIT license, and the image core under the PolyForm Noncommercial License 1.0.0. Each carries a license scope note for the material it includes. | [mips-recomp-core](https://github.com/mstan/mips-recomp-core) · [recomp-audio-core](https://github.com/mstan/recomp-audio-core) · [recomp-diagnostics-core](https://github.com/mstan/recomp-diagnostics-core) · [recomp-input-core](https://github.com/mstan/recomp-input-core) · [recomp-mod-core](https://github.com/mstan/recomp-mod-core) · [recomp-persistence-core](https://github.com/mstan/recomp-persistence-core) · [recomp-presentation-core](https://github.com/mstan/recomp-presentation-core) · [recomp-image-core](https://github.com/mstan/recomp-image-core) |
| recomp-net and retcomm-rbengine | PSXRecomp pins these MIT-licensed netplay libraries as submodules. | [recomp-net](https://github.com/RetroPortingToolKit/recomp-net) · [rbengine](https://github.com/RetroPortingToolKit/rbengine) |
| SDL3 | Windowing, input and audio. SDL3 uses the zlib license. | [SDL licensing](https://www.libsdl.org/license.php) |
| cmake-clang-v1 toolchain pack | The build tools: llvm-mingw clang, CMake, Ninja, SDL3, zlib and Python. The release does not include them: the launcher downloads version 1.0.14 on the player's PC, checks its SHA-256, and uses it to build the game there. The launcher itself is compiled with the same pack. Each tool keeps its own license. | [v1.0.14 release](https://github.com/RetroPortingToolKit/RetroPorting-Toolchains/releases/tag/v1.0.14) |
| libwebp | PSXRecomp's image decoding. The source the launcher carries includes the archive PSXRecomp pins (commit `4fa2191`, checked against its SHA-256), so the player's build downloads nothing else. BSD 3-clause license. | [Source](https://github.com/webmproject/libwebp/tree/4fa21912338357f89e4fd51cf2368325b59e9bd9) |

## What this project adds

The title declaration (`game.toml`, `title.toml`), the function seeds, the
title's mods (the rumble plugin `src/rumble.c`; the resident loader `src/loading.c`, with
its generated file catalog `src/loading_files.h` and `tools/gen_file_catalog.py`; the high frame
rate plugin `src/frame_interp.c` with its builder `src/frame_interp_core.c` and
`src/frame_interp.h`; the widescreen plugin `src/widescreen.c`), packaging data, the release
tooling (the launcher `launcher/Launcher.cpp`, the setup worker `scripts/prepare_windows.ps1`, the
player-side build `scripts/build_game.py`, and `release/source_bundle.py` and `release/package.py`)
and its documentation. The high frame rate design
(capture the finished draw lists at `DrawOTag`, pair them by producer identity, re-project from
recorded transforms into PSXRecomp's private presentation target) follows Matthew Stanley's
[TombaRecomp](https://github.com/mstan/TombaRecomp) frame generation. It was written for this game,
and no code is taken from it. The catalog holds file sizes and hashes only, no game data. These are covered by
[LICENSE](LICENSE).

## Game data

*Mega Man: Battle & Chase* is © Capcom. This repository contains none of the
game: no disc image, no extracted files and no code generated from it, and
neither does a release, which builds the game from the player's disc on the
player's PC. The `disc/`, `build/` and `saves/` folders are made from your own
disc on your own computer and are never committed. Each third-party component retains its own
license.
