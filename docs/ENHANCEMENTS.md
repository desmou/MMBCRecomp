# Mega Man Battle & Chase — enhancement plan

This title is built from the European PAL disc, SLES-00766, the official English release.
The earlier Japanese (SLPS-00764) declaration is retired.

Framework-wide enhancement work is tracked in
[psxrecomp/docs/ENHANCEMENTS.md](../psxrecomp/docs/ENHANCEMENTS.md). This file is the
title's own queue. Following PSXRecomp's settings standard, anything that changes the
picture, sound or play is a **mod** on the Mods page; Settings holds only PC and system
choices.

## Done

| Enhancement | How | Checked |
| --- | --- | --- |
| English text | Built from the PAL disc, whose text is English | Disc and region detected as PAL (2026-12-14); menus not yet seen |
| Internal resolution 4x | `game.toml [video] internal_resolution`; player-adjustable on the Display page | Attract demo at 4x, OpenGL (window captures 2026-12-14) |
| PGXP, full | Built with full coverage (`title.toml [build] pgxp = true`: every game object compiled with `PSX_PGXP=1`). Vertex correction and perspective-correct textures on by default (`game.toml [video]`). CPU propagation and precise culling are player-only settings (PGXP page; `video.pgxp_cpu_mode`, `video.pgxp_culling`) with no title key, so they start off | All four on, PAL attract demo (2026-12-14): 1,164,078 vertex lookups, 100% dataflow hits, 0 mismatches / fallbacks / rejects; 388,026 triangles all precise, none mixed; precise culling corrected 210,186 of 576,571 back-face decisions; clean window capture, no errors |
| CRT filter, image filtering, post-processing, enhanced SPU audio | PSXRecomp player settings, no title work | Offered by the runtime; not individually checked on this game |
| Save states, input replays | PSXRecomp runtime | Worked on the Japanese build (2026-12-11); not yet re-checked on PAL |
| Original-disc check | `game.toml [game] required_disc_sha256` + `required_disc_fps` | PAL boot from the original dump passes (2026-12-14) |
| Shorter loads | Title-owned resident loader `src/loading.c` (in `title.toml [build] hook_sources`), package `mods/preloaded/packages/sles-00766.enhancement.loading` (on by default). The game reads every data file through one loader task (`FUN_8001e0d0`: file table at `0x8009F4A8`, then PsyQ `CdRead`). At the end of libcd's CD interrupt dispatcher (instruction hook `0x8008FB64`, in `game.toml [recompiler] mod_instruction_sites`), right after the real `ReadN` is acknowledged and before any sector arrives, `psx_mod_resident_cd_read()` delivers the whole verified file through the CD-DMA RAM path and leaves the last sector in the drive buffer; libcd is set to one sector left. On the loader task's next run (function-entry hook, `mod_function_entry_funcs`), the adapter clears the request register as libcd's DataReady handler does and runs the game's own DataReady callback once: it re-reads that sector, checks its header, copies it, restores the callbacks, sends Pause and completes. Pack: 320 stock data files (30 MB; XA and movies stay on the drive), catalogued with sizes and SHA-256 by `tools/gen_file_catalog.py`, `REQUIRE_STOCK`; the loader, libcd read, CD interrupt dispatcher and file table must hash as on the original disc. `MMBC_LOADING_LOG=1` prints each decision | A/B from the same savestates (2026-12-15). Boot to attract demo: 9 file loads take 48 frames instead of 352 (1.0 s vs 7.0 s); the demo course is ready at frame 1499 instead of 1793. Versus race from the last menu confirmation: 8 files load in 42 frames instead of 262, Cross to kart driving 638 instead of 856 frames (12.8 s vs 17.1 s), repeated within one frame. Every load completed through the game's callback (remaining 0); XA music streams during the race (`ReadS`, mode `0xC8`); attract demo and race render correctly. Not yet checked: a savestate taken in the sub-frame window between delivery and completion (designed to fall back on libcd's own retry), Grand Prix saves, netplay |
| Rumble | Title plugin `src/rumble.c` (listed in `title.toml [build] hook_sources`), package `mods/preloaded/packages/sles-00766.enhancement.rumble` (on by default, Low/Medium/High). Each VBlank it reads the human karts (P1 `0x80135234`, P2 +`0x14C`; count at `0x80160FFD`): state byte +`0x02` (2 attack hit, 5 launched, 7/8/10 item effects, 9 fall/respawn, 6 stalled start), speed +`0x9E` (shown x4 km/h; a one-frame loss of 10+ is a collision, at most one tap per 300 ms) and boost +`0xC2` = 2. Found from a Ghidra decompile of the PAL `ROCKBC.EXE` and runtime traces | PAL race from a savestate (2026-12-14): wall hits tap, scaled by the speed lost (first impact 0.70, scraping a wall 0.36 every ~0.36 s); turning without contact gives none; 100 s of driving and the attract demo gave no other pulses. States 2, 5, 6, 7, 8, 9, 10 and boost forced in RAM each gave its pulse. Not yet felt on a controller, and no attack hit or launch happened naturally in the test runs, so those come from the code alone |
| Launcher and release | The launcher the author's recomps share (`src/recomp-launcher`, with this game's profile `release/game.json`; Standard and Portable installations, signed updates), whose pages edit the game's `settings.toml` and `mods/state.toml`; `recomplauncher.json` (prepare: build from the disc; start: `--play` with the same settings as launch options), `scripts/prepare_windows.ps1`, `scripts/build_game.py`, `release/package.py`. The release holds no game code: the launcher builds the game from the player's disc. See [RELEASE.md](RELEASE.md) | See [RELEASE.md](RELEASE.md#checks) |
| Widescreen 16:9 (experimental) | Title plugin `src/widescreen.c` (in `title.toml [build] hook_sources`), package `mods/preloaded/packages/sles-00766.enhancement.widescreen` (off by default, channel `experimental`, Display group). Races are drawn native-wide; the game's culling, sky, view width and HUD are adjusted. See [Widescreen](#widescreen-169-experimental) below | Grand Prix (STREET), Versus split screen (SKY CIRCUIT 1) and Time Attack (SOUTH POLE) races, pause and retire menus, end-of-race lap table, title, menus and course select, hidden window (2026-12-15); details below |
| High frame rate (experimental) | Title plugin `src/frame_interp.c` with the host-only builder `src/frame_interp_core.c` (both in `title.toml [build] hook_sources`), package `mods/preloaded/packages/sles-00766.enhancement.high-frame-rate` (off by default, channel `experimental`, Display group; option Frame rate: display refresh or 50 to 360). Draws images between the game's own 16.7 per second from the two finished draw lists, through PSXRecomp's private presentation target. See [High frame rate](#high-frame-rate-experimental) below | Grand Prix race from a savestate, hidden window (2026-12-15); details below. Not yet seen on a real display above 60 Hz, in menus, story or battle modes, other courses, or through a camera cut |

## High frame rate (experimental)

**What the game does.** The main loop `FUN_80013D0C` runs one game frame per three
VBlanks (`VSync(3)` in `FUN_800149e8`): 16.7 images per second at 50 Hz, each held for
three presents. Per game frame it swaps buffers, links the list built in the previous
frame (`FUN_80014c04`) and starts it with `DrawOTag` in `FUN_800150f0` (lists at
`0x80103B68` and `0x80103B88`, plus buffer x `0x2C3B0`), then builds the next list into
the other buffer. So when image n first reaches the screen, list n+1 is already
complete. In-betweens move from n toward n+1; nothing is predicted, every native image
appears at its native time, and the method adds no frame of delay.

**Capture** (emulation thread, function-entry and instruction hooks listed in
`game.toml [recompiler]`):

- 3D polygons: the model drawers `FUN_8004B4A8` (rigid objects and kart parts),
  `FUN_8004AA2C` (level-of-detail models), `FUN_8004B0C4` (course props) and
  `FUN_8004AFA8` (terrain blocks) load camera x object into the GTE and call six
  emitters (`FUN_8008784C`, `80087A70`, `80087D18`, `80087F00`, `80088134`, `80088338`).
  At each emitter's `sw t8,(t0)` link the plugin records the packet, its model-space
  vertices (face at `a0`) and the call's GTE rotation, translation and projection. The
  call is identified by drawer, object, view, face list and occurrence.
- Billboards: course scenery (`FUN_8004C504`, link `0x8004C8F0`) and object sprites
  (`FUN_8004CCC4`, link `0x8004CFBC`): the world anchor (scratchpad `0x1F800210`) and the camera.
- Shadows (`FUN_8004BA80`, link `0x8004C394`): the four world corners rebuilt each frame
  (scratchpad `0x1F800298`).
- Sky (`FUN_8004A0DC`): the scroll derived from camera yaw and pitch, the 8 x 20 tile map
  at `0x8013724C` and its mode packet. Both 3D views (main and lower panel) have one.
- At `DrawOTag` both lists are copied, and the presentation framework takes an ordered
  snapshot of VRAM for their textures.

**Building an in-between** at blend f (render thread, `fi_build`): the newer list is
drawn in its own order, at the displayed buffer's position. Each recorded polygon is
re-projected through a transform blended between the two frames' transforms for the
same call: rotation by quaternion slerp after a polar decomposition, scale and translation
linearly, perspective-correct texturing. A billboard's anchor is re-projected and its quad
rescaled by the depth change. Shadow corners move linearly in world space. The sky is
rebuilt from its map at the blended scroll. The HUD (overlay list) comes from the
displayed frame, so its numbers change when the native ones do. A call without a partner,
a turn above 1 rad or a jump above 6000 units per game frame (a cut), or a point too close
to the camera is drawn as the newer frame has it. A pair with fewer than 16 recorded
polygons per frame (menus, 2D screens) keeps the native images.

**Presentation.** The provider keeps each new native image and replaces the repeated
presents with the in-betweens at k/3. With the render and present threads, the extra
display-rate presents fill in between. One present past the usual hold shows the newer
image. A longer wait (a load, or a direct VRAM write) goes back to the native image. It
needs OpenGL with `[video] render_thread` and `present_thread`. Without them only the
repeated 50 Hz presents are replaced.

**Checked** (Grand Prix race on STREET from a savestate, hidden window, 2026-12-15):

- 233 game frames: 0 records refused, 232 of 234 new images paired (the two unpaired are
  the first after loading the state), all 463 repeated presents replaced.
- Typical frame: 1,538 packets, 124 calls, 1,417 polygons, all found in the list.
  1,415 were re-projected, plus 21 billboards, 3 shadows and 2 skies. 46 packets were drawn
  as-is: draw environment, sky mode packets, HUD.
- The in-between at f = 0 against the native screenshot of the same image: mean absolute
  difference 3.1 / 2.3 / 2.2 (R/G/B), 2.9% of pixels differ by more than 24. Before
  billboards, shadows, sky and HUD were handled it was about 15 and 21%. The remaining
  differences are sub-pixel edges, billboard rounding, and texture or colour animation inside
  models (the newer packet's, so it changes at the first in-between).
- f = 1/3 and 2/3 show karts, course, trees and the sky panorama moving steadily between
  the two native images while driving and turning. Neither view jumped.
- With render and present threads, 10 s: 1,061 presents, 560 of them display-rate extras.
  The render thread was 15% busy, and no build was refused.
- `mmbc_hfr_stats` (JSON counters) and `mmbc_hfr_shots DIR` (writes the in-betweens at
  f = 0, 1/3, 2/3 and 1 of the next new image as PNGs) are debug-server mod commands.

**Not yet checked:** a real window on a 120/144 Hz display (felt smoothness, pacing),
menus, story and battle modes, other courses, race intro and replay cameras (cuts), the
second player's screen, Vulkan (the framework's display-rate extras require OpenGL).

## Widescreen 16:9 (experimental)

**Approach.** Races use PSXRecomp's native-wide mode: the game's own projection draws past
the 4:3 edges into a wider surface, so more of the course shows at the left and right at the
original proportions (16:9 adds 53 pixels a side at 320 wide). The plugin turns the mode on
with `psx_mod_set_fixed_display_aspect(16, 9)`, `psx_mod_set_world_scene_predicate` and
`psx_mod_set_native_wide_projection_correction`. A frame counts as a race when the course
terrain (`FUN_8004AFA8`, function-entry hook) was drawn in the last 8 VBlanks. Every other
screen (title, menus, character, course and car select, loading) is presented 4:3.

**What the game needed** (Ghidra decompile of the PAL `ROCKBC.EXE`, runtime traces):

- **Culling.** The six polygon emitters, the scenery and sprite billboards, the shadows and
  the sky reject by screen X against the view's clip box in scratchpad (`0x1F80003C` = 0 and
  `0x1F80003E` = view width, set by the view setup `FUN_8001519c`). Those 21 loads are listed
  in `game.toml [widescreen.cull] clip_edge_x_load_sites`, `clip_edge_width = 320`. On a
  full-width view the bounds move out by the reveal. The lower panel's view (200 wide) keeps
  its right bound, and its own drawing area clips it. At 4:3 the sites change nothing.
- **Sky.** `FUN_8004A0DC` lays the panorama out as 11 columns of 32 x 32 tiles from x = 0.
  At each row start (instruction hook `0x8004A184`) the plugin starts the row two tiles
  further left (x = -64, column index + 18, which the game's own wrap turns into column
  - 2). The `[mod_immediate]` site `0x8004A310` (group 1) moves the row end from `0x160` to
  `0x1A0`: 15 columns, -64 to 416.
- **View width.** The view layout table at `0x8009D920` (x, y, width, height; three views per
  layout) gives full-screen views a width of 319. `FUN_80014824` sets the drawing areas from
  it and copies the current layout to `0x8013A3A8`, so column 319 is never drawn. At 4:3 that
  is the screen edge; in a wide frame it was a dark line one pixel wide. The package's 17
  `[[patch]]` entries make those widths 320 while the feature is on (the projection centre
  moves from 159 to 160).
- **HUD.** The overlay list (`0x80103B88` + buffer x `0x2C3B0`) holds the HUD. At its
  `DrawOTag` (`FUN_800150F0`) the plugin reads every piece, groups them, and anchors each
  group with `psx_mod_anchor_hud_primitive`: left half to the left edge, right half to the
  right edge, across the middle centred. Pieces join a group when they sit side by side up
  to 2 pixels apart, are stacked and touching, or are same-size glyphs on one text row up to
  a glyph apart. A window (48 x 32 or larger) then takes every group lying wholly inside it.
  That way the pause and retire menus and the lap table stay centred with all their lines,
  while the speed readout under the retire window stays with the portrait. Pieces that do not
  overlap a full-width view (the one-player lower panel and its course map) and pieces 256 or
  more wide stay centred.

**Checked** (hidden window, 2026-12-15):

- Grand Prix race on STREET: course, trees and sky reach both edges with no gap or seam;
  portrait, speed, place at the left edge; lap, item box, time at the right; start lights
  centred; the lower panel centred at its 4:3 position. Pause menu ("PAUSED / Retire? / Yes /
  No") and the retire menu ("Retry / Course change / End") stay centred and whole, with
  the HUD at the edges. Course change returns to a 4:3 course select.
- Versus split screen on SKY CIRCUIT 1 (layout 0, 0, 320, 119 / 0, 121, 320, 119): both
  views wide, each player's HUD at the edges, the course map at the right edge. The race end
  (lap 1 time limit) lap table and the Retry / Character change / Course change / End menu
  stay centred; Retry restarts with centred start lights.
- Time Attack on SOUTH POLE: ice walls, track and roadside signs reach both edges; signs
  draw across the left edge without popping.
- Title, Grand Prix and Versus menus, character select (a 3D scene), machine name, course
  and car select: all 4:3 pillarboxed.
- With High Frame Rate also on: widescreen draws normally, and High Frame Rate builds no
  frames (0 extras, 0 refused): the framework does not offer in-betweens on native-wide
  presents. With widescreen off the game is unchanged: views 319 wide, 4:3, High Frame Rate
  699 extras in 10 s.
- `mmbc_ws_stats` (JSON counters: race, reveal, HUD groups left/right/centre, sky rows) is a
  debug-server mod command.

**Notes.** Savestates are kept per immediate selection, so states made with widescreen off do
not load with it on (and the reverse). The race-scene grace (8 VBlanks) can show one or two
wide frames as a race fades out.

**Not yet checked:** a real window, the lap banners and the finish of a full race (the
Grand Prix results and story screens), the other courses' skies, attack and item
effects near the edges, Vulkan.

## Queue

Nothing is queued. A Widescreen and High Frame Rate combination would need the framework's
wide display-rate path (a full wide redraw per in-between).

### Not planned: 60 Hz mode

Dropped by the owner on 2026-12-15 in favour of high frame rate; kept here in case it is
wanted later. Findings (2026-12-15; Ghidra decompiles of the PAL and Japanese `ROCKBC.EXE`, runtime checks):

- **Switching is easy.** The runtime takes the VBlank rate from the GPU's PAL bit (GP1(08h)
  bit 3), which libgpu's `PutDispEnv` (`FUN_80089314`) sets from `GetVideoMode()`
  (`FUN_80090420`, variable `0x800B98B0`). No game code reads the video mode; only libgpu
  and one library timeout (`FUN_80096440`) do. The game draws 320x240 even on PAL
  (vertical display 43..283), so NTSC shows the whole picture.
- **The game paces itself with a fixed `VSync(3)`** in its main loop (PAL `FUN_800149e8`,
  Japanese `FUN_80014ac4`): 16.7 updates per second at 50 Hz, 20 at 60 Hz.
- **The PAL version was retuned for that.** Pairing the two executables' functions by
  structure (1,727 pairs; 191 PAL / 226 Japanese functions unpaired) leaves 94 pairs with
  different constants. Besides text layout and the confirm button (Cross on PAL, Circle in
  Japan), many are timing: durations in frames cut to about 5/6 (`FUN_80028e44` 115/138,
  92/111, 69/83, 43/52; `FUN_800174e0` 8/10, 16/20, 4/5; `FUN_8002d5dc` 12/15, 32/40) and
  per-update amounts raised by about 6/5 (`FUN_8002d800` 6/5, 5/4, 38/32; `FUN_800321b8`
  38/32; `FUN_80026078` 189/155). Tables in data (not immediates) and the unpaired
  functions were not compared.

So switching the PAL game to NTSC timing alone would run those parts about 20% fast. A
faithful 60 Hz mode means restoring every timing value to its Japanese one (code
immediates, data tables, possibly disc files) without touching the PAL text and controls,
and checking it against the Japanese build (archived in `../_japan-archive/build`). The gain
is 20 updates per second instead of 16.7. High frame rate would draw extra frames
between updates in either case.

## Open questions for the owner

- Decided 2026-12-15: the public release builds the game from the player's disc on the
  player's PC, like the other recomps in this family; see [RELEASE.md](RELEASE.md).
