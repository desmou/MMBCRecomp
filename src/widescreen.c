/*
 * Widescreen 16:9 for Mega Man Battle & Chase (SLES-00766). Experimental.
 *
 * Races are drawn native-wide: the game's own projection draws past the 4:3
 * edges into PSXRecomp's wider surface, so the course is seen wider at its
 * original proportions. Title, menus and other 2D screens stay 4:3.
 *
 * What the game needed (addresses from the Ghidra decompile of the PAL
 * ROCKBC.EXE):
 *
 *   culling     every 3D polygon emitter, the billboards, the shadows and the
 *               sky reject by screen X against the view's clip box at
 *               scratchpad 0x1F80003C / 0x1F80003E (0 and the view width,
 *               set by FUN_8001519c). Those loads are listed in game.toml
 *               [widescreen.cull] clip_edge_x_load_sites: on the full-width
 *               race views the 0 and 320 bounds move out by the reveal; the
 *               lower panel's view (200 wide) keeps its right bound.
 *   sky         FUN_8004A0DC lays the panorama out as 11 columns of 32 x 32
 *               tiles from x = 0. At the row start (0x8004A184, every row)
 *               this plugin starts the row two tiles further left (x = -64,
 *               column index + 18, which the game's own wrap brings back to
 *               column - 2), and the [mod_immediate] group 1 selector moves
 *               the row end from 0x160 to 0x1A0: 15 columns, -64..416.
 *   width       the view layouts at 0x8009D920 (x, y, width, height, three
 *               views per layout) make full-screen views 319 wide, so column
 *               319 is never drawn: a dark line at the old right edge of a
 *               wide frame. The package's [[patch]] entries make them 320.
 *   HUD         the overlay list (0x80103B88 + buffer * 0x2C3B0) holds the
 *               HUD. At its DrawOTag (FUN_800150F0) the pieces overlapping
 *               a full-width view (current layout at 0x8013A3A8; the
 *               split-screen course map spans both views) are joined
 *               into groups in two steps. First the pieces other than
 *               windows (48 x 32 or larger): side by side up to 2 pixels
 *               apart (the speed and its "km/h"), stacked when they touch
 *               (a portrait and its bar), and same-size pieces on one text
 *               row up to a glyph apart (the words of a line). Then each
 *               window takes every group lying wholly inside it (the pause
 *               and retire windows and their lines, even a line such as
 *               "End" that sits in the left half). The speed readout, which
 *               the retire window covers, stays with the portrait's group.
 *               A group in the left half is anchored to the left edge, one in
 *               the right half to the right edge, one across the middle (the
 *               pause window, the start lights) stays centred. The lower
 *               panel of a one-player race (its small 3D view and the course
 *               map) stays centred as a whole, as does anything nearly as
 *               wide as the screen (a fade).
 *   scene       races are the frames whose course terrain was drawn
 *               (FUN_8004AFA8) in the last few VBlanks.
 */
#include "mod_plugins.h"
#include "cpu_state.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define PLUGIN "sles-00766.widescreen"

#define FLIP_DRAWOTAG   0x800150F0u
#define TERRAIN_DRAWER  0x8004AFA8u
#define SKY_ROW_START   0x8004A184u   /* lui t6, 0xFF: t1 = column, t2 = x */
#define SKY_ROW_WORD    0x3C0E00FFu
#define BUFFER_INDEX    0x80131B34u
#define BUFFER_STRIDE   0x2C3B0u
#define LIST_OVERLAY    0x80103B88u
#define SKY_GROUP       1u            /* game.toml [mod_immediate] group */
#define VIEW_LAYOUT     0x8013A3A8u   /* 3 x (x, y, width, height) halfwords */

/* VBlanks after the last terrain draw that still count as a race. The game
 * draws every third VBlank. */
#define WORLD_GRACE     8u

static int s_enabled;
static uint32_t s_vblank;
static uint32_t s_world_vblank;
static int s_world_seen;

/* Diagnostics (mmbc_ws_stats). */
static uint32_t st_hud_lists, st_hud_left, st_hud_right, st_hud_centre, st_sky_rows;

static uint32_t phys(uint32_t a) { return a & 0x1FFFFFFFu; }

static void on_vblank(void) {
    if (s_enabled) ++s_vblank;
}

static int race_scene(void) {
    return s_enabled && s_world_seen && s_vblank - s_world_vblank <= WORLD_GRACE;
}

static void on_terrain(CPUState *cpu, uint32_t address) {
    (void)cpu; (void)address;
    if (!s_enabled) return;
    s_world_vblank = s_vblank;
    s_world_seen = 1;
}

static void on_sky_row(CPUState *cpu, uint32_t address) {
    (void)address;
    if (!s_enabled) return;
    /* t2 (x) = 0 and t1 (column) = s3 (first column) at every row start. */
    if (cpu->gpr[10] != 0 || cpu->gpr[9] != cpu->gpr[19]) return;
    cpu->gpr[10] = (uint32_t)-64;
    cpu->gpr[9] = cpu->gpr[19] + 18u;
    ++st_sky_rows;
}

/* Words of the GP0 command at w[0], 0 when unknown or truncated. */
static unsigned command_words(const uint32_t *w, unsigned avail) {
    const uint32_t op = w[0] >> 24;
    unsigned n = 1;
    if (op == 0x02) n = 3;
    else if (op >= 0x20 && op < 0x40) {
        const unsigned nv = (op & 0x08) ? 4 : 3;
        n = 1 + nv * (1 + ((op & 0x04) != 0)) + ((op & 0x10) ? nv - 1 : 0);
    } else if (op >= 0x40 && op < 0x60) {
        if (op & 0x08) return 0;
        n = (op & 0x10) ? 4 : 3;
    } else if (op >= 0x60 && op < 0x80) {
        n = 2 + ((op & 0x04) != 0) + (((op >> 3) & 3) == 0);
    } else if (op >= 0x80 && op < 0xE0) {
        return 0;
    }
    return n <= avail ? n : 0;
}

static int32_t sext11(uint32_t v) { return ((int32_t)(v << 21)) >> 21; }

/* Extent of one drawing command, in draw coordinates. */
static int command_extent(const uint32_t *c, int *x0, int *x1, int *y0, int *y1) {
    const uint32_t op = c[0] >> 24;
    if (op >= 0x20 && op < 0x40) {
        const unsigned nv = (op & 0x08) ? 4 : 3, tex = (op & 0x04) != 0,
                       gouraud = (op & 0x10) != 0;
        unsigned k = 1;
        *x0 = *y0 = 1 << 20; *x1 = *y1 = -(1 << 20);
        for (unsigned v = 0; v < nv; ++v) {
            if (v && gouraud) ++k;
            const int x = sext11(c[k] & 0x7FF), y = sext11((c[k] >> 16) & 0x7FF);
            if (x < *x0) *x0 = x;
            if (x > *x1) *x1 = x;
            if (y < *y0) *y0 = y;
            if (y > *y1) *y1 = y;
            k += 1 + tex;
        }
        return 1;
    }
    if (op >= 0x60 && op < 0x80) {
        const unsigned size = (op >> 3) & 3, tex = (op & 0x04) != 0;
        int w = size == 1 ? 1 : size == 2 ? 8 : 16, h = w;
        if (size == 0) {
            w = (int)(c[2 + tex] & 0x3FF);
            h = (int)((c[2 + tex] >> 16) & 0x1FF);
        }
        *x0 = sext11(c[1] & 0x7FF);
        *y0 = sext11((c[1] >> 16) & 0x7FF);
        *x1 = *x0 + w;
        *y1 = *y0 + h;
        return 1;
    }
    return 0;
}

/* The vertical bands of the current layout's full-width views. */
typedef struct Bands { int n; int top[3], bottom[3]; } Bands;

static void full_width_bands(Bands *b) {
    b->n = 0;
    for (uint32_t v = 0; v < 3; ++v) {
        const int x = (int16_t)psx_mod_read_half(VIEW_LAYOUT + v * 8u);
        const int y = (int16_t)psx_mod_read_half(VIEW_LAYOUT + v * 8u + 2u);
        const int w = (int16_t)psx_mod_read_half(VIEW_LAYOUT + v * 8u + 4u);
        const int h = (int16_t)psx_mod_read_half(VIEW_LAYOUT + v * 8u + 6u);
        if (x != 0 || w < 319 || h <= 0) continue;
        b->top[b->n] = y;
        b->bottom[b->n] = y + h;
        ++b->n;
    }
}

/* Any overlap counts: the split-screen course map straddles both views. */
static int over_full_width_view(const Bands *b, int y0, int y1) {
    for (int i = 0; i < b->n; ++i)
        if (y0 < b->bottom[i] && y1 > b->top[i]) return 1;
    return 0;
}

/* One drawing command of the overlay list. */
#define MAX_PIECES  384
#define SIDE_GAP    2       /* pixels between side-by-side pieces that join */
#define WINDOW_W    48      /* a window: at least this wide ... */
#define WINDOW_H    32      /* ... and this tall */
#define WINDOW_SLACK 8      /* a group this far past a window is still in it */
#define WIDE_PIECE  256     /* this wide or wider: a fade, never anchored */

typedef struct Piece {
    uint32_t word;          /* the word before the GP0 command */
    int16_t x0, x1, y0, y1;
    int16_t group;          /* -1: not over a full-width view, or a fade */
} Piece;

static Piece s_pieces[MAX_PIECES];

static int group_of(int i) {
    while (s_pieces[i].group != i) {
        s_pieces[i].group = s_pieces[s_pieces[i].group].group;
        i = s_pieces[i].group;
    }
    return i;
}

static int is_window(const Piece *p) {
    return p->x1 - p->x0 >= WINDOW_W && p->y1 - p->y0 >= WINDOW_H;
}

/* Two pieces (neither a window) of one group. */
static int joined(const Piece *a, const Piece *b) {
    if (a->y0 == b->y0 && a->y1 == b->y1) {
        const int gap = a->y1 - a->y0;   /* a glyph: one word space */
        return a->x0 <= b->x1 + gap && b->x0 <= a->x1 + gap;
    }
    if (a->y0 < b->y1 && b->y0 < a->y1)  /* side by side */
        return a->x0 <= b->x1 + SIDE_GAP && b->x0 <= a->x1 + SIDE_GAP;
    return a->x0 < b->x1 && b->x0 < a->x1 &&   /* stacked */
           a->y0 <= b->y1 && b->y0 <= a->y1;
}

static void join(int i, int j) {
    const int a = group_of(i), b = group_of(j);
    if (a != b) s_pieces[b].group = (int16_t)a;
}

/* Anchor the HUD groups of the overlay list to the side of the screen they
 * are drawn on. A group across the middle stays centred. */
static void anchor_overlay(uint32_t list) {
    uint32_t addr = phys(list), words[64];
    Bands bands;
    int n = 0;
    full_width_bands(&bands);
    for (unsigned guard = 0; guard < 512 && n < MAX_PIECES; ++guard) {
        const uint32_t tag = psx_mod_read_word(0x80000000u | addr);
        const unsigned len = tag >> 24;
        if (len && len <= 64) {
            for (unsigned i = 0; i < len; ++i)
                words[i] = psx_mod_read_word(0x80000000u | (addr + 4u + i * 4u));
            for (unsigned i = 0; i < len && n < MAX_PIECES;) {
                const unsigned cw = command_words(words + i, len - i);
                if (!cw) break;
                int x0, x1, y0, y1;
                if (command_extent(words + i, &x0, &x1, &y0, &y1)) {
                    Piece *p = &s_pieces[n];
                    /* The tag names the word before the command. */
                    p->word = 0x80000000u | (addr + i * 4u);
                    p->x0 = (int16_t)x0; p->x1 = (int16_t)x1;
                    p->y0 = (int16_t)y0; p->y1 = (int16_t)y1;
                    p->group = (x1 - x0 < WIDE_PIECE &&
                                over_full_width_view(&bands, y0, y1)) ? (int16_t)n : -1;
                    ++n;
                }
                i += cw;
            }
        }
        const uint32_t next = tag & 0xFFFFFFu;
        if (next == 0xFFFFFFu) break;
        addr = next;
    }
    /* Step 1: the pieces other than windows. */
    for (int i = 0; i < n; ++i) {
        if (s_pieces[i].group < 0 || is_window(&s_pieces[i])) continue;
        for (int j = i + 1; j < n; ++j)
            if (s_pieces[j].group >= 0 && !is_window(&s_pieces[j]) &&
                joined(&s_pieces[i], &s_pieces[j]))
                join(i, j);
    }
    /* A group's extent, kept in its root. */
    static int16_t gx0[MAX_PIECES], gx1[MAX_PIECES], gy0[MAX_PIECES], gy1[MAX_PIECES];
    for (int i = 0; i < n; ++i) { gx0[i] = gy0[i] = 32767; gx1[i] = gy1[i] = -32768; }
    for (int i = 0; i < n; ++i) {
        if (s_pieces[i].group < 0 || is_window(&s_pieces[i])) continue;
        const int g = group_of(i);
        if (s_pieces[i].x0 < gx0[g]) gx0[g] = s_pieces[i].x0;
        if (s_pieces[i].x1 > gx1[g]) gx1[g] = s_pieces[i].x1;
        if (s_pieces[i].y0 < gy0[g]) gy0[g] = s_pieces[i].y0;
        if (s_pieces[i].y1 > gy1[g]) gy1[g] = s_pieces[i].y1;
    }
    /* Step 2: windows join the windows they overlap and take the groups
     * lying wholly inside them. */
    for (int w = 0; w < n; ++w) {
        const Piece *pw = &s_pieces[w];
        if (pw->group < 0 || !is_window(pw)) continue;
        for (int v = w + 1; v < n; ++v) {
            const Piece *pv = &s_pieces[v];
            if (pv->group >= 0 && is_window(pv) && pw->x0 <= pv->x1 &&
                pv->x0 <= pw->x1 && pw->y0 <= pv->y1 && pv->y0 <= pw->y1)
                join(w, v);
        }
        for (int g = 0; g < n; ++g) {
            if (s_pieces[g].group != g || is_window(&s_pieces[g])) continue;
            if (gx0[g] >= pw->x0 - WINDOW_SLACK && gx1[g] <= pw->x1 + WINDOW_SLACK &&
                gy0[g] >= pw->y0 - WINDOW_SLACK && gy1[g] <= pw->y1 + WINDOW_SLACK)
                join(w, g);
        }
    }
    /* Each group's final horizontal extent. */
    for (int i = 0; i < n; ++i) { gx0[i] = 32767; gx1[i] = -32768; }
    for (int i = 0; i < n; ++i) {
        if (s_pieces[i].group < 0) continue;
        const int g = group_of(i);
        if (s_pieces[i].x0 < gx0[g]) gx0[g] = s_pieces[i].x0;
        if (s_pieces[i].x1 > gx1[g]) gx1[g] = s_pieces[i].x1;
    }
    for (int i = 0; i < n; ++i) {
        int edge = 0;
        if (s_pieces[i].group >= 0) {
            const int g = group_of(i);
            edge = gx1[g] <= 160 ? -1 : gx0[g] >= 160 ? 1 : 0;
        }
        psx_mod_anchor_hud_primitive(s_pieces[i].word, edge);
        if (edge < 0) ++st_hud_left; else if (edge > 0) ++st_hud_right;
        else ++st_hud_centre;
    }
}

static void on_flip(CPUState *cpu, uint32_t address) {
    (void)cpu; (void)address;
    if (!race_scene()) return;
    const uint32_t buffer = psx_mod_read_half(BUFFER_INDEX) & 1u;
    anchor_overlay(LIST_OVERLAY + buffer * BUFFER_STRIDE);
    ++st_hud_lists;
}

static int stats_command(const char *args, char *reply, int cap) {
    (void)args;
    return snprintf(reply, (size_t)cap,
        "{\"enabled\":%d,\"race\":%d,\"reveal\":%d,\"margin\":%d,\"hud_lists\":%u,"
        "\"hud_left\":%u,\"hud_right\":%u,\"hud_centre\":%u,\"sky_rows\":%u}",
        s_enabled, race_scene(), (int)psx_mod_widescreen_view_x_margin(),
        (int)psx_mod_widescreen_x_margin(), st_hud_lists, st_hud_left, st_hud_right,
        st_hud_centre, st_sky_rows);
}

static void ws_activate(void) {
    s_enabled = 1;
    s_world_seen = 0;
    (void)psx_mod_set_fixed_display_aspect(16, 9);
    (void)psx_mod_set_immediate_selector(SKY_GROUP, 1);
    psx_mod_set_world_scene_predicate(race_scene);
    psx_mod_set_native_wide_projection_correction(1);
    fprintf(stdout, "mmbc: widescreen 16:9 active (native-wide races)\n");
    fflush(stdout);
}

static void ws_deactivate(void) {
    s_enabled = 0;
    s_world_seen = 0;
}

static void ws_restore(void) {
    s_world_seen = 0;
}

PSX_MOD_CONSTRUCTOR(mmbc_register_widescreen) {
    (void)psx_mod_register_activation_plugin(PLUGIN, ws_activate);
    (void)psx_mod_register_session_reset_plugin(PLUGIN, ws_deactivate);
    (void)psx_mod_register_savestate_plugin(PLUGIN, ws_restore);
    (void)psx_mod_register_vblank_plugin(PLUGIN, on_vblank);
    (void)psx_mod_register_command("mmbc_ws_stats", stats_command);
    /* Listed in game.toml [recompiler] mod_function_entry_funcs. */
    (void)psx_mod_register_function_entry_plugin(PLUGIN, FLIP_DRAWOTAG, on_flip);
    (void)psx_mod_register_function_entry_plugin(PLUGIN, TERRAIN_DRAWER, on_terrain);
    /* Listed in game.toml [recompiler] mod_instruction_sites. */
    (void)psx_mod_register_instruction_plugin(PLUGIN, SKY_ROW_START, SKY_ROW_WORD, on_sky_row);
}
