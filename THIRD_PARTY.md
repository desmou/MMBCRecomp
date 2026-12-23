# Credits and licenses

| Component | How this project uses it | Upstream |
| --- | --- | --- |
| PSXRecomp | The recompiler, the PlayStation runtime, the renderers and the release packager are Matthew Stanley's work at `e49a2b8`, a pinned submodule. It uses the PolyForm Noncommercial License 1.0.0 with additional permissions that keep the software and its games free to download and play. | [Source](https://github.com/RetroPortingToolKit/psxrecomp/tree/e49a2b82f3686e29c408fb6fa73b2b43e5a082b4) · [Included license](psxrecomp/LICENSE) · [Additional permissions](psxrecomp/PERMISSIONS.md) |
| Components inside PSXRecomp | PSXRecomp carries its own third-party code, including OpenBIOS (PCSX-Redux's free PS1 BIOS, which this port boots instead of a Sony BIOS image), libchdr, libwebp, json11, xBR and TinyCC. Its attribution file names each one with its license. | [Third-party attribution](psxrecomp/THIRD_PARTY_ATTRIBUTION.md) · [OpenBIOS notice](psxrecomp/bios/OpenBIOS.LICENSE) |
| recomp-ui | The game's own menus are Matthew Stanley's MIT-licensed work at `0e41fc2`, a pinned submodule. | [Source](https://github.com/RetroPortingToolKit/recomp-ui/tree/0e41fc28e67185e6f64613ae037d09b76c1f7ac4) · [Included license](recomp-ui/LICENSE) |
| Shared cores | PSXRecomp pins Matthew Stanley's shared cores as submodules: the MIPS recompiler, audio, diagnostics, input, mod, persistence and presentation cores under the MIT license, and the image core under the PolyForm Noncommercial License 1.0.0. Each carries a license scope note for the material it includes. | [mips-recomp-core](https://github.com/mstan/mips-recomp-core) · [recomp-audio-core](https://github.com/mstan/recomp-audio-core) · [recomp-diagnostics-core](https://github.com/mstan/recomp-diagnostics-core) · [recomp-input-core](https://github.com/mstan/recomp-input-core) · [recomp-mod-core](https://github.com/mstan/recomp-mod-core) · [recomp-persistence-core](https://github.com/mstan/recomp-persistence-core) · [recomp-presentation-core](https://github.com/mstan/recomp-presentation-core) · [recomp-image-core](https://github.com/mstan/recomp-image-core) |
| recomp-net and retcomm-rbengine | PSXRecomp pins these MIT-licensed netplay libraries as submodules. | [recomp-net](https://github.com/RetroPortingToolKit/recomp-net) · [rbengine](https://github.com/RetroPortingToolKit/rbengine) |
| SDL3 | Windowing, input and audio. SDL3 uses the zlib license. | [SDL licensing](https://www.libsdl.org/license.php) |
| cmake-clang-v1 toolchain pack | The build tools: llvm-mingw clang (on Linux, LLVM clang and lld with an Ubuntu 22.04 build sysroot), CMake, Ninja, SDL3, zlib and Python. The release does not include them: the launcher downloads version 1.0.14 for the player's system, checks its SHA-256, and uses it to build the game there. Each tool keeps its own license. | [v1.0.14 release](https://github.com/RetroPortingToolKit/RetroPorting-Toolchains/releases/tag/v1.0.14) |
| WinSparkle 0.9.4 | The standalone Windows launcher contains the publisher's x64 DLL, which checks for, verifies and installs launcher updates, with its MIT and Expat notices and the notices for the libraries used to build it. These include wxWidgets with its binary distribution exception, Expat, Ed25519 and OpenSSL with the original SSLeay terms. This product includes software developed by the OpenSSL Project for use in the OpenSSL Toolkit, and cryptographic software written by Eric Young. The WebView2 SDK notices accompany the Windows update UI. | [Publisher release](https://github.com/vslavik/winsparkle/releases/tag/v0.9.4) · [Pinned components](https://github.com/vslavik/winsparkle/tree/v0.9.4/3rdparty) · [WebView2 SDK 1.0.3967.48](https://www.nuget.org/packages/Microsoft.Web.WebView2/1.0.3967.48) |
| LLVM-MinGW 20261117 | The Windows launcher is compiled with this toolchain and statically links its Windows runtime code, under the LLVM, MinGW-w64 runtime and winpthreads notices from that exact x64 release. | [Toolchain release](https://github.com/mstorsjo/llvm-mingw/releases/tag/20261117) |
| SDL 3, Dear ImGui 1.92.9b, Inter 4.1, libstdc++ | The Linux launcher links SDL 3 (zlib license) and Dear ImGui (MIT) for its window, carries the Inter typeface (SIL Open Font License 1.1), and statically links GCC's C++ library (GPL-3.0 with the GCC Runtime Library Exception). Their notices are in `Notices/linux-launcher.txt` beside it. | [SDL](https://www.libsdl.org/license.php) · [Dear ImGui](https://github.com/ocornut/imgui/releases/tag/v1.92.9b) · [Inter](https://github.com/rsms/inter/releases/tag/v4.1) |
| libwebp | PSXRecomp's image decoding. The source the launcher carries includes the archive PSXRecomp pins (commit `4fa2191`, checked against its SHA-256), so the player's build downloads nothing else. BSD 3-clause license. | [Source](https://github.com/webmproject/libwebp/tree/4fa21912338357f89e4fd51cf2368325b59e9bd9) |

## What this project adds

The title declaration (`game.toml`, `title.toml`), the function seeds, the
title's mods (the rumble plugin `src/rumble.c`; the resident loader `src/loading.c`, with
its generated file catalog `src/loading_files.h` and `tools/gen_file_catalog.py`; the high frame
rate plugin `src/frame_interp.c` with its builder `src/frame_interp_core.c` and
`src/frame_interp.h`; the widescreen plugin `src/widescreen.c`), packaging data, the release
tooling (the setup workers `scripts/prepare_windows.ps1` and `scripts/prepare_linux.sh`, the
player-side build `scripts/build_game.py`, and `release/source_bundle.py`)
and its documentation. The high frame rate design
(capture the finished draw lists at `DrawOTag`, pair them by producer identity, re-project from
recorded transforms into PSXRecomp's private presentation target) follows Matthew Stanley's
[TombaRecomp](https://github.com/mstan/TombaRecomp) frame generation. It was written for this game,
and no code is taken from it. The catalog holds file sizes and hashes only, no game data. These are covered by
[LICENSE](LICENSE).

The launchers for Windows and Linux, their installer and icon, the packager and the update and release
tooling are the launcher the author's recomps share (GPL-3.0-only, [its license](src/recomp-launcher/LICENSE)),
kept here in full in `src/recomp-launcher` at the version `src/recomp-launcher.txt` names; the scripts in
`release/` hand over to its tools. It grew from the launchers of the author's other recomps (Galerians Ash
Recomp, Mega Man X8 Recomp, Contra: Shattered Soldier Recomp and Command Mission Recomp) and from this
game's own earlier launcher. This game supplies its names, settings and artwork in `release/game.json`;
the artwork (the wheel and bolt emblem, the dial and the road) is original and drawn in code from that
file. `release/game.json` is licensed under GPL-3.0-only, as the shared launcher it is compiled into
is, so that the launchers built from the two are under that one license. The game's source the launcher
carries, which the player's PC builds the game from, is a separate work under [LICENSE](LICENSE).

The installed Windows launcher has a `Notices` folder with the notices of what it links and
carries; `release/notices` holds them in the source, and the packager takes WinSparkle's own notices
from its pinned SDK archive.

## Game data

*Mega Man: Battle & Chase* is © Capcom. This repository contains none of the
game: no disc image, no extracted files and no code generated from it, and
neither does a release, which builds the game from the player's disc on the
player's PC. The `disc/`, `build/` and `saves/` folders are made from your own
disc on your own computer and are never committed. Each third-party component retains its own
license.
