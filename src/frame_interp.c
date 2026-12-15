/*
 * High frame rate for Mega Man Battle & Chase (SLES-00766). Experimental.
 *
 * The game updates and draws one image every third VBlank (VSync(3) in its
 * main loop FUN_800149e8): 16.7 images per second at 50 Hz. Each image stays
 * on screen for three VBlanks. This plugin keeps the game's logic, timing and
 * every native image unchanged and replaces the repeated presents in between,
 * and the framework's extra display-rate slots, with images drawn from the
 * displayed frame and the next one the game has already finished
 * (frame_interp.h). No guest code runs and no guest state changes.
 *
 * Why a finished pair exists. FUN_80013D0C's loop, per game frame k:
 *   FUN_800149e8  DrawSync, uploads, VSync(3), swap: PutDispEnv shows the
 *                 image drawn by the previous DrawOTag
 *   FUN_80014c04  links the list built in frame k-1
 *   FUN_800150f0  DrawOTag of that list (0x80103B68 / 0x80103B88 + buffer *
 *                 0x2C3B0, buffer = halfword 0x80131B34 after the swap)
 *   the rest      builds frame k's list into the other buffer
 * So when the image of list n first reaches the screen, list n+1 has been
 * captured at its DrawOTag. In-betweens move toward the next original image;
 * nothing is predicted and no frame of latency is added.
 *
 * Capture (addresses from the Ghidra decompile of the PAL ROCKBC.EXE):
 *   model drawers  FUN_8004B4A8 (rigid objects and kart parts, a0 = object),
 *                  FUN_8004AA2C (objects with level-of-detail models),
 *                  FUN_8004B0C4 (course props, a0 = record),
 *                  FUN_8004AFA8 (course terrain blocks, a0 = block index)
 *   emitters       FUN_8008784C/80087A70, 80087D18/80087F00, 80088134/80088338
 *                  (triangles/quads; a0 = face list; the drawer has loaded the
 *                  GTE rotation, translation and projection)
 *   link sites     each emitter's `sw t8,(t0)` that hangs a finished polygon
 *                  in the list: t8 = packet, a0 = its face (vertex i at
 *                  a0 + 8i: x, y, z halfwords)
 *   view           the list each emitter links into (scratchpad 0x1F800014)
 *                  tells the buffer and the view (0x3000 bytes per view)
 *   billboards     FUN_8004C504 (course scenery, link 0x8004C8F0) and
 *                  FUN_8004CCC4 (object sprites, link 0x8004CFBC; s2 =
 *                  object): the projected anchor is at scratchpad 0x1F800210
 *                  (x, y, z halfwords), the GTE holds the camera
 *   shadows        FUN_8004BA80 (a0 = object; link 0x8004C394): four world
 *                  corners at scratchpad 0x1F800298 + 8i, the GTE holds the
 *                  camera
 *   sky            FUN_8004A0DC (a1 = its mode packet): scroll at scratchpad
 *                  0x1F800204 / 0x1F800208, tile map at 0x8013724C, CLUTs at
 *                  a3, first tile at the prim pointer 0x1F800034
 *   (each link is `sw v0,(v1)` with v0 = the packet)
 *
 * Presentation: the framework calls on_present at every native present
 * (50 Hz). The first present of a new image keeps the native image; the
 * repeated ones show the in-between at k/H (k = presents since the image
 * changed, H = the last hold, normally 3). Extra display-rate slots between
 * presents fill in at (k + slot) / H.
 *
 * Requirements: OpenGL with the render and present threads.
 */
#include "mod_plugins.h"
#include "cpu_state.h"
#include "presentation_gpu.h"
#include "gpu_render.h"
#include "gpu_gl_renderer.h"
#include "frame_interp.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PKG "sles-00766.enhancement.high-frame-rate"
#define FEATURE "high-frame-rate"
#define PLUGIN "sles-00766.high-frame-rate"

/* ---- Guest layout (SLES-00766) ---- */
#define FLIP_DRAWOTAG     0x800150F0u
#define BUFFER_INDEX      0x80131B34u   /* halfword */
#define BUFFER_STRIDE     0x2C3B0u
#define BUFFER_REGION     0x000D77DCu   /* physical start of buffer 0's lists */
#define LIST_MAIN         0x80103B68u
#define LIST_OVERLAY      0x80103B88u
#define VIEW_OT_BASE      0x000FDB4Cu   /* physical, buffer 0, view 0 */
#define VIEW_OT_STRIDE    0x3000u
#define SP_OT             0x1F800014u
#define LINK_WORD         0xAD180000u   /* sw $t8, 0($t0) */
#define LINK_V0_WORD      0xAC620000u   /* sw $v0, 0($v1) */
#define SP_ANCHOR         0x1F800210u   /* billboard anchor x, y, z */
#define SP_SHADOW         0x1F800298u   /* shadow corners, 8 bytes apart */
#define SP_PRIM_SPRITE    0x1F800034u
#define SKY_MAP           0x8013724Cu
#define COURSE_INDEX      0x80160FE8u

/* Call identity kinds (bits 56..63 of a key). */
enum { KIND_RIGID = 1, KIND_LOD = 2, KIND_PROP = 3, KIND_TERRAIN = 4,
       KIND_SCENERY = 5, KIND_SHADOW = 6, KIND_SPRITE = 7 };

#define SLOTS 6
enum { SLOT_FREE, SLOT_BUILDING, SLOT_SUBMITTED, SLOT_READY };

typedef struct Slot {
    FiFrame *frame;
    _Atomic int state;
    uint64_t version;       /* render thread only */
    int pinned;             /* render thread only */
} Slot;

static Slot s_slots[SLOTS];
static int s_enabled;
static int s_log;

/* Emulation thread. */
static int s_building[2] = { -1, -1 };   /* slot per game buffer */
static int s_call[2] = { -1, -1 };       /* current emitter call per buffer */
static uint64_t s_owner;                 /* current drawer identity */
static uint32_t s_shadow_owner;          /* object of the shadow being drawn */
static uint64_t s_seq = 1;
enum { OCC_CAP = 4096 };
static struct { uint64_t key; uint32_t count, gen; } s_occ[2][OCC_CAP];
static uint32_t s_occ_gen[2] = { 1, 1 };

/* Render thread. */
static int s_latch_old = -1, s_latch_new = -1;
static int s_latch_x, s_latch_y;
static int s_hold_k = -1, s_hold_len = 3;
static int s_last_x = -1, s_last_y = -1;
static FiOutput s_out;

/* Diagnostics (mmbc_hfr_stats). */
static _Atomic uint64_t st_flips, st_refused, st_dropped, st_snap_fail, st_presents,
    st_latched, st_unlatched, st_repeat_built, st_extra_built, st_build_refused;
static _Atomic uint64_t st_last_faces, st_last_packets, st_last_calls, st_last_matched;
static _Atomic uint64_t st_last_motion;   /* pose | lerp<<16 | none<<32 | near<<48 */
static _Atomic uint64_t st_last_calls_plan; /* pose | lerp<<16 | new<<32 | cut<<48 */
static _Atomic uint64_t st_last_hold;
static _Atomic uint64_t st_last_extra;    /* dynamic | billboard<<16 | sky<<32 */

static uint32_t phys(uint32_t a) { return a & 0x1FFFFFFFu; }

/* Debug export (mmbc_hfr_shots DIR): at the next paired new image, the
 * in-betweens at f = 0, 1/3, 2/3 and 1 as PNGs. Read on the GL owner. */
static char s_shot_dir[512];
static _Atomic int s_shot_armed;

static int frame_rate_value(const char *value) {
    static const struct { const char *value; int fps; } choices[] = {
        { "display", 0 }, { "360", 360 }, { "240", 240 }, { "180", 180 },
        { "165", 165 }, { "144", 144 }, { "120", 120 }, { "60", 60 }, { "50", 50 }
    };
    for (size_t i = 0; value && i < sizeof choices / sizeof choices[0]; ++i)
        if (!strcmp(value, choices[i].value)) return choices[i].fps;
    return -1;
}

static int frame_rate_changed(const char *option, const char *value) {
    if (!s_enabled || !option || strcmp(option, "frame-rate")) return 0;
    const int fps = frame_rate_value(value);
    return fps >= 0 ? psx_presentation_gpu_set_target_fps(fps) : 0;
}

static int shots_command(const char *args, char *reply, int cap) {
    if (!args || !*args || strlen(args) >= sizeof s_shot_dir)
        return snprintf(reply, (size_t)cap, "{\"error\":\"usage: DIR\"}");
    strcpy(s_shot_dir, args);
    atomic_store(&s_shot_armed, 1);
    return snprintf(reply, (size_t)cap, "{\"armed\":1}");
}

static int stats_command(const char *args, char *reply, int cap) {
    (void)args;
    const uint64_t mo = atomic_load(&st_last_motion), pl = atomic_load(&st_last_calls_plan),
                   ex = atomic_load(&st_last_extra);
    return snprintf(reply, (size_t)cap,
        "{\"flips\":%llu,\"refused\":%llu,\"dropped\":%llu,\"snap_fail\":%llu,"
        "\"presents\":%llu,\"latched\":%llu,\"unlatched\":%llu,\"repeat_built\":%llu,"
        "\"extra_built\":%llu,\"build_refused\":%llu,\"hold\":%llu,"
        "\"last\":{\"packets\":%llu,\"calls\":%llu,\"faces\":%llu,\"matched\":%llu,"
        "\"pose\":%llu,\"lerp\":%llu,\"none\":%llu,\"near\":%llu,"
        "\"calls_pose\":%llu,\"calls_lerp\":%llu,\"calls_new\":%llu,\"calls_cut\":%llu,"
        "\"dynamic\":%llu,\"billboard\":%llu,\"sky\":%llu}}",
        (unsigned long long)atomic_load(&st_flips), (unsigned long long)atomic_load(&st_refused),
        (unsigned long long)atomic_load(&st_dropped), (unsigned long long)atomic_load(&st_snap_fail),
        (unsigned long long)atomic_load(&st_presents), (unsigned long long)atomic_load(&st_latched),
        (unsigned long long)atomic_load(&st_unlatched), (unsigned long long)atomic_load(&st_repeat_built),
        (unsigned long long)atomic_load(&st_extra_built), (unsigned long long)atomic_load(&st_build_refused),
        (unsigned long long)atomic_load(&st_last_hold),
        (unsigned long long)atomic_load(&st_last_packets), (unsigned long long)atomic_load(&st_last_calls),
        (unsigned long long)atomic_load(&st_last_faces), (unsigned long long)atomic_load(&st_last_matched),
        (unsigned long long)(mo & 0xFFFF), (unsigned long long)((mo >> 16) & 0xFFFF),
        (unsigned long long)((mo >> 32) & 0xFFFF), (unsigned long long)(mo >> 48),
        (unsigned long long)(pl & 0xFFFF), (unsigned long long)((pl >> 16) & 0xFFFF),
        (unsigned long long)((pl >> 32) & 0xFFFF), (unsigned long long)(pl >> 48),
        (unsigned long long)(ex & 0xFFFF), (unsigned long long)((ex >> 16) & 0xFFFF),
        (unsigned long long)((ex >> 32) & 0xFFFF));
}

/* ---- Records being built ---- */

static int acquire_slot(void) {
    for (int i = 0; i < SLOTS; ++i) {
        int expected = SLOT_FREE;
        if (atomic_compare_exchange_strong(&s_slots[i].state, &expected, SLOT_BUILDING))
            return i;
    }
    return -1;
}

static void begin_record(int buffer) {
    if (s_building[buffer] >= 0) atomic_store(&s_slots[s_building[buffer]].state, SLOT_FREE);
    s_building[buffer] = acquire_slot();
    s_call[buffer] = -1;
    if (++s_occ_gen[buffer] == 0) {
        memset(s_occ[buffer], 0, sizeof s_occ[buffer]);
        s_occ_gen[buffer] = 1;
    }
    if (s_building[buffer] < 0) { atomic_fetch_add(&st_dropped, 1); return; }
    fi_frame_begin(s_slots[s_building[buffer]].frame, s_seq++, buffer);
}

static void forget_records(void) {
    for (int b = 0; b < 2; ++b) {
        if (s_building[b] >= 0) atomic_store(&s_slots[s_building[b]].state, SLOT_FREE);
        s_building[b] = -1;
        s_call[b] = -1;
    }
    s_owner = 0;
}

/* Which buffer and view the list at scratchpad 0x1F800014 belongs to. */
static int list_buffer(int *view) {
    const uint32_t ot = phys(psx_mod_read_word(SP_OT));
    if (ot < VIEW_OT_BASE) return -1;
    const uint32_t off = ot - VIEW_OT_BASE;
    const int buffer = (int)(off / BUFFER_STRIDE);
    if (buffer > 1) return -1;
    *view = (int)((off % BUFFER_STRIDE) / VIEW_OT_STRIDE);
    return buffer;
}

static uint32_t occurrence(int buffer, uint64_t key) {
    uint32_t h = (uint32_t)(key ^ (key >> 29) ^ (key >> 47)) & (OCC_CAP - 1);
    for (unsigned probe = 0; probe < 64; ++probe, h = (h + 1) & (OCC_CAP - 1)) {
        if (s_occ[buffer][h].gen != s_occ_gen[buffer]) {
            s_occ[buffer][h].gen = s_occ_gen[buffer];
            s_occ[buffer][h].key = key;
            s_occ[buffer][h].count = 1;
            return 0;
        }
        if (s_occ[buffer][h].key == key) return s_occ[buffer][h].count++;
    }
    return 0xFFFF;
}

/* ---- Hooks (emulation thread) ---- */

static void on_drawer(CPUState *cpu, uint32_t address) {
    if (!s_enabled) return;
    const uint64_t kind = address == 0x8004B4A8u ? KIND_RIGID : address == 0x8004AA2Cu ? KIND_LOD :
                          address == 0x8004B0C4u ? KIND_PROP : KIND_TERRAIN;
    const uint32_t a0 = cpu->gpr[4];
    s_owner = (kind << 56) | (kind == KIND_TERRAIN ? a0 : phys(a0));
}

static void on_emitter(CPUState *cpu, uint32_t address) {
    if (!s_enabled) return;
    int view = 0;
    const int buffer = list_buffer(&view);
    if (buffer < 0 || s_building[buffer] < 0) return;
    FiFrame *frame = s_slots[s_building[buffer]].frame;
    uint64_t key = s_owner ^ ((uint64_t)phys(cpu->gpr[4]) << 20) ^
                   ((uint64_t)view << 52) ^ ((uint64_t)(address & 0xFFFF) << 4);
    key ^= (uint64_t)occurrence(buffer, key) * 0x9E3779B97F4A7C15ull;
    FiXform x;
    fi_xform_from_gte(&x, cpu->gte_ctrl);
    s_call[buffer] = fi_frame_call(frame, key, &x);
}

static void on_link(CPUState *cpu, uint32_t address, uint32_t nv) {
    if (!s_enabled) return;
    const uint32_t packet = phys(cpu->gpr[24]);
    if (packet < BUFFER_REGION) return;
    const int buffer = (int)((packet - BUFFER_REGION) / BUFFER_STRIDE);
    if (buffer > 1 || s_building[buffer] < 0 || s_call[buffer] < 0) return;
    const uint32_t face = cpu->gpr[4];
    int16_t v[4][3];
    memset(v, 0, sizeof v);
    for (uint32_t i = 0; i < nv; ++i)
        for (uint32_t k = 0; k < 3; ++k)
            v[i][k] = (int16_t)psx_mod_read_half(face + i * 8u + k * 2u);
    (void)address;
    fi_frame_face(s_slots[s_building[buffer]].frame, (uint32_t)s_call[buffer], packet, nv,
                  FI_FACE_MODEL, v);
}
static void on_link3(CPUState *cpu, uint32_t address) { on_link(cpu, address, 3); }
static void on_link4(CPUState *cpu, uint32_t address) { on_link(cpu, address, 4); }

/* A packet its drawer links itself (v0 at `sw v0,(v1)`): one call of its own
 * under the camera the GTE holds, with one face. */
static void record_linked(CPUState *cpu, uint64_t kind, uint64_t owner, uint32_t face_kind,
                          const int16_t v[4][3]) {
    const uint32_t packet = cpu->gpr[2] & 0xFFFFFFu;
    if (packet < BUFFER_REGION) return;
    const int buffer = (int)((packet - BUFFER_REGION) / BUFFER_STRIDE);
    int view = 0;
    if (buffer > 1 || s_building[buffer] < 0 || list_buffer(&view) != buffer) return;
    FiFrame *frame = s_slots[s_building[buffer]].frame;
    uint64_t key = (kind << 56) ^ owner ^ ((uint64_t)view << 52);
    key ^= (uint64_t)occurrence(buffer, key) * 0x9E3779B97F4A7C15ull;
    FiXform x;
    fi_xform_from_gte(&x, cpu->gte_ctrl);
    const int call = fi_frame_call(frame, key, &x);
    if (call >= 0) fi_frame_face(frame, (uint32_t)call, packet, 4, face_kind, v);
}

static void read_anchor(int16_t v[4][3]) {
    memset(v, 0, sizeof(int16_t) * 12);
    for (uint32_t k = 0; k < 3; ++k) v[0][k] = (int16_t)psx_mod_read_half(SP_ANCHOR + k * 2u);
}

static void on_scenery_link(CPUState *cpu, uint32_t address) {
    (void)address;
    if (!s_enabled) return;
    int16_t v[4][3];
    read_anchor(v);
    /* Course scenery stands still: its place names it. */
    const uint64_t owner = (uint64_t)(uint16_t)v[0][0] | ((uint64_t)(uint16_t)v[0][1] << 16) |
                           ((uint64_t)(uint16_t)v[0][2] << 32);
    record_linked(cpu, KIND_SCENERY, owner, FI_FACE_BILLBOARD, v);
}

static void on_sprite_link(CPUState *cpu, uint32_t address) {
    (void)address;
    if (!s_enabled) return;
    int16_t v[4][3];
    read_anchor(v);
    record_linked(cpu, KIND_SPRITE, phys(cpu->gpr[18]), FI_FACE_BILLBOARD, v);
}

static void on_shadow(CPUState *cpu, uint32_t address) {
    (void)address;
    if (s_enabled) s_shadow_owner = phys(cpu->gpr[4]);
}

static void on_shadow_link(CPUState *cpu, uint32_t address) {
    (void)address;
    if (!s_enabled) return;
    int16_t v[4][3];
    for (uint32_t i = 0; i < 4; ++i)
        for (uint32_t k = 0; k < 3; ++k)
            v[i][k] = (int16_t)psx_mod_read_half(SP_SHADOW + i * 8u + k * 2u);
    record_linked(cpu, KIND_SHADOW, s_shadow_owner, FI_FACE_DYNAMIC, v);
}

static void on_sky(CPUState *cpu, uint32_t address) {
    (void)address;
    if (!s_enabled) return;
    const uint32_t mode = phys(cpu->gpr[5]);
    if (mode < BUFFER_REGION) return;
    const int buffer = (int)((mode - BUFFER_REGION) / BUFFER_STRIDE);
    if (buffer > 1 || s_building[buffer] < 0) return;
    FiSky sky;
    memset(&sky, 0, sizeof sky);
    sky.key = (mode - BUFFER_REGION) % BUFFER_STRIDE;
    sky.mode = mode;
    sky.tiles = phys(psx_mod_read_word(SP_PRIM_SPRITE));
    /* The tiles' opcode is preset in the prim buffer; the shade is written. */
    const uint32_t shade = psx_mod_read_byte(0x1F8000C3u);
    sky.command = ((uint32_t)psx_mod_read_byte(0x80000000u | (sky.tiles + 7u)) << 24) |
                  shade | (shade << 8) | (shade << 16);
    sky.scroll_x = (int32_t)psx_mod_read_word(0x1F800204u);
    sky.scroll_y = (int32_t)psx_mod_read_word(0x1F800208u);
    const int flag = (int8_t)psx_mod_read_byte(0x1F800218u);
    const int course = (int8_t)psx_mod_read_byte(COURSE_INDEX);
    sky.base = (flag != 0 || course == 11) ? 0 : 0x3C;
    sky.clut[0] = psx_mod_read_half(cpu->gpr[7]);
    sky.clut[1] = psx_mod_read_half(cpu->gpr[7] + 2u);
    for (uint32_t i = 0; i < FI_SKY_MAP; i += 4) {
        const uint32_t word = psx_mod_read_word(SKY_MAP + i);
        for (uint32_t k = 0; k < 4 && i + k < FI_SKY_MAP; ++k) sky.map[i + k] = (uint8_t)(word >> (k * 8));
    }
    (void)fi_frame_sky(s_slots[s_building[buffer]].frame, &sky);
}

static void on_snapshot(void *user, uint64_t version);

static void walk_list(FiFrame *frame, uint32_t start) {
    uint32_t addr = phys(start);
    uint32_t words[256];
    for (unsigned guard = 0; !frame->refuse && guard < FI_MAX_PACKETS + 64; ++guard) {
        const uint32_t tag = psx_mod_read_word(0x80000000u | addr);
        const unsigned len = tag >> 24;
        if (len) {
            for (unsigned i = 0; i < len && i < 256; ++i)
                words[i] = psx_mod_read_word(0x80000000u | (addr + 4u + i * 4u));
            if (!fi_frame_packet(frame, addr, words, len)) break;
        }
        const uint32_t next = tag & 0xFFFFFFu;
        if (next == 0xFFFFFFu) return;
        addr = next;
    }
    frame->refuse = 1;   /* runaway list */
}

static void on_flip(CPUState *cpu, uint32_t address) {
    (void)cpu; (void)address;
    if (!s_enabled) return;
    const int buffer = (int)(psx_mod_read_half(BUFFER_INDEX) & 1u);
    const int slot = s_building[buffer];
    if (slot >= 0) {
        FiFrame *frame = s_slots[slot].frame;
        walk_list(frame, LIST_MAIN + (uint32_t)buffer * BUFFER_STRIDE);
        fi_frame_overlay(frame);
        walk_list(frame, LIST_OVERLAY + (uint32_t)buffer * BUFFER_STRIDE);
        if (!fi_frame_seal(frame)) atomic_fetch_add(&st_refused, 1);
        atomic_fetch_add(&st_flips, 1);
        atomic_store(&st_last_packets, frame->npackets);
        atomic_store(&st_last_calls, frame->ncalls);
        atomic_store(&st_last_faces, frame->nfaces);
        atomic_store(&st_last_matched, frame->matched_faces);
        /* A refused record still goes through in order, so the pair logic
         * sees the gap rather than pairing across it. */
        s_building[buffer] = -1;
        atomic_store(&s_slots[slot].state, SLOT_SUBMITTED);
        if (!psx_presentation_gpu_snapshot_async(on_snapshot, &s_slots[slot])) {
            atomic_fetch_add(&st_snap_fail, 1);
            atomic_store(&s_slots[slot].state, SLOT_FREE);
        }
    }
    /* This buffer's next list is built after the next swap. */
    begin_record(buffer);
    s_owner = 0;
}

/* ---- Render thread ---- */

static void prune(void) {
    for (;;) {
        int ready = 0, oldest = -1;
        for (int i = 0; i < SLOTS; ++i) {
            if (atomic_load(&s_slots[i].state) != SLOT_READY) continue;
            ++ready;
            if (s_slots[i].pinned) continue;
            if (oldest < 0 || s_slots[i].frame->seq < s_slots[oldest].frame->seq) oldest = i;
        }
        if (ready <= 3 || oldest < 0) return;
        psx_presentation_gpu_release(s_slots[oldest].version);
        s_slots[oldest].version = 0;
        atomic_store(&s_slots[oldest].state, SLOT_FREE);
    }
}

static void on_snapshot(void *user, uint64_t version) {
    Slot *slot = (Slot *)user;
    if (!version) { atomic_fetch_add(&st_snap_fail, 1); atomic_store(&slot->state, SLOT_FREE); return; }
    slot->version = version;
    slot->pinned = 0;
    atomic_store(&slot->state, SLOT_READY);
    prune();
}

static void unlatch(void) {
    if (s_latch_old >= 0) s_slots[s_latch_old].pinned = 0;
    if (s_latch_new >= 0) s_slots[s_latch_new].pinned = 0;
    s_latch_old = s_latch_new = -1;
}

/* The image now on display and the newest finished record after it. */
static void latch(int x, int y) {
    unlatch();
    int newest = -1;
    for (int i = 0; i < SLOTS; ++i) {
        if (atomic_load(&s_slots[i].state) != SLOT_READY) continue;
        if (newest < 0 || s_slots[i].frame->seq > s_slots[newest].frame->seq) newest = i;
    }
    if (newest < 0) return;
    const FiFrame *nf = s_slots[newest].frame;
    for (int i = 0; i < SLOTS; ++i) {
        if (i == newest || atomic_load(&s_slots[i].state) != SLOT_READY) continue;
        const FiFrame *of = s_slots[i].frame;
        if (!fi_pair_ok(of, nf) || of->draw_x != x || of->draw_y != y) continue;
        /* A frame without re-projected models (menus, cuts to 2D) gains
         * nothing: keep the native images. */
        if (nf->matched_faces < 16 || of->matched_faces < 16) continue;
        s_latch_old = i;
        s_latch_new = newest;
        s_slots[i].pinned = s_slots[newest].pinned = 1;
        s_latch_x = x;
        s_latch_y = y;
        return;
    }
}

static uint64_t render(double f) {
    if (s_latch_old < 0 || s_latch_new < 0 || !s_out.triangles) return 0;
    const Slot *older = &s_slots[s_latch_old], *newer = &s_slots[s_latch_new];
    if (atomic_load(&older->state) != SLOT_READY || atomic_load(&newer->state) != SLOT_READY)
        return 0;
    FiBuildParams params;
    memset(&params, 0, sizeof params);
    params.texture_version = newer->version;
    params.display_x = s_latch_x;
    params.display_y = s_latch_y;
    const int filter = gr_texture_filter();
    params.filter = (uint8_t)(filter == 2 ? 0 : (filter < 0 || filter > 3 ? 0 : filter));
    params.basis31 = gl_renderer_accurate_blending() ? 0 : 1;
    params.perspective = 1;
    params.cut_turn = 1.0;
    params.cut_jump = 6000.0;
    if (!fi_build(older->frame, newer->frame, f, &params, &s_out)) {
        atomic_fetch_add(&st_build_refused, 1);
        return 0;
    }
    atomic_store(&st_last_motion, (uint64_t)(s_out.pose & 0xFFFF) |
                 ((uint64_t)(s_out.lerp & 0xFFFF) << 16) |
                 ((uint64_t)(s_out.none & 0xFFFF) << 32) | ((uint64_t)s_out.near_refused << 48));
    atomic_store(&st_last_calls_plan, (uint64_t)(s_out.calls_pose & 0xFFFF) |
                 ((uint64_t)(s_out.calls_lerp & 0xFFFF) << 16) |
                 ((uint64_t)(s_out.calls_new & 0xFFFF) << 32) | ((uint64_t)s_out.calls_cut << 48));
    atomic_store(&st_last_extra, (uint64_t)(s_out.dynamic & 0xFFFF) |
                 ((uint64_t)(s_out.billboard & 0xFFFF) << 16) | ((uint64_t)(s_out.sky & 0xFFFF) << 32));
    if (!psx_presentation_gpu_render(s_out.triangles, s_out.triangle_count,
                                     s_out.materials, s_out.material_count)) {
        atomic_fetch_add(&st_build_refused, 1);
        return 0;
    }
    return psx_presentation_gpu_output_version();
}

static double hold_phase(double within) {
    double f = ((double)s_hold_k + within) / (double)s_hold_len;
    return f < 0 ? 0 : f > 1 ? 1 : f;
}

static int on_present(void *user, int x, int y, int w, int h, int repeated, int crop[4]) {
    (void)user;
    atomic_fetch_add(&st_presents, 1);
    /* Native-wide races are presented by the wide compositor, which this
     * 4:3 builder cannot redraw: with widescreen on, keep the native images. */
    if (psx_mod_widescreen_view_x_margin() > 0) { unlatch(); s_hold_k = -1; return 0; }
    const int new_image = !repeated || x != s_last_x || y != s_last_y;
    s_last_x = x; s_last_y = y;
    if (new_image) {
        if (s_hold_k >= 0) {
            const int len = s_hold_k + 1;
            if (len >= 2 && len <= 8) s_hold_len = len;
            atomic_store(&st_last_hold, (uint64_t)len);
        }
        s_hold_k = 0;
        latch(x, y);
        atomic_fetch_add(s_latch_old >= 0 ? &st_latched : &st_unlatched, 1);
        if (s_latch_old >= 0 && atomic_exchange(&s_shot_armed, 0)) {
            static const double fs[4] = { 0.0, 1.0 / 3.0, 2.0 / 3.0, 1.0 };
            for (unsigned i = 0; i < 4; ++i) {
                char path[600];
                snprintf(path, sizeof path, "%s/hfr_%llu_f%u.png", s_shot_dir,
                         (unsigned long long)s_slots[s_latch_old].frame->seq, i);
                if (render(fs[i])) psx_presentation_gpu_write_png(path, x, y, w, h);
            }
            fprintf(stdout, "mmbc: hfr shots of record %llu written to %s\n",
                    (unsigned long long)s_slots[s_latch_old].frame->seq, s_shot_dir);
            fflush(stdout);
        }
        return 0;   /* the native image itself */
    }
    if (s_hold_k >= 0) ++s_hold_k;
    /* One present past the usual hold (a late frame) shows the newer image,
     * which is what the game shows next. A longer wait is not a game frame
     * (a load, a direct VRAM write): give the screen back to the native image. */
    if (s_latch_old < 0 || s_hold_k <= 0 || s_hold_k > s_hold_len) return 0;
    if (!render(hold_phase(0.0))) return 0;
    atomic_fetch_add(&st_repeat_built, 1);
    crop[0] = x; crop[1] = y; crop[2] = w; crop[3] = h;
    return 1;
}

static uint64_t on_prepare(void *user, double alpha) {
    (void)user;
    if (s_latch_old < 0 || s_hold_k < 0 || s_hold_k >= s_hold_len ||
        psx_mod_widescreen_view_x_margin() > 0) return 0;
    /* alpha runs 0.5 (this native present) to 1.0 (the next one). */
    double within = 2.0 * alpha - 1.0;
    within = within < 0 ? 0 : within > 1 ? 1 : within;
    const uint64_t version = render(hold_phase(within));
    if (version) atomic_fetch_add(&st_extra_built, 1);
    return version;
}

/* ---- Lifecycle ---- */

static int allocate(void) {
    if (s_out.triangles) return 1;
    for (int i = 0; i < SLOTS; ++i) {
        if (!s_slots[i].frame) s_slots[i].frame = (FiFrame *)calloc(1, sizeof(FiFrame));
        if (!s_slots[i].frame) return 0;
    }
    s_out.triangle_cap = FI_MAX_TRIANGLES;
    s_out.material_cap = FI_MAX_TRIANGLES;
    s_out.triangles = (PsxPresentationTriangle *)calloc(s_out.triangle_cap, sizeof *s_out.triangles);
    s_out.materials = (PsxPresentationMaterial *)calloc(s_out.material_cap, sizeof *s_out.materials);
    if (!s_out.triangles || !s_out.materials) {
        free(s_out.triangles); free(s_out.materials);
        s_out.triangles = NULL; s_out.materials = NULL;
        return 0;
    }
    return 1;
}

static void hfr_deactivate(void) {
    if (!s_enabled) return;
    s_enabled = 0;
    psx_presentation_gpu_set_native_display_rate(0);
    psx_presentation_gpu_set_display_rate(NULL);
    psx_presentation_gpu_set_provider(NULL, NULL);
    unlatch();
    for (int i = 0; i < SLOTS; ++i) {
        if (atomic_load(&s_slots[i].state) == SLOT_READY && s_slots[i].version)
            psx_presentation_gpu_release(s_slots[i].version);
        s_slots[i].version = 0;
        s_slots[i].pinned = 0;
        atomic_store(&s_slots[i].state, SLOT_FREE);
    }
    s_building[0] = s_building[1] = -1;
    s_call[0] = s_call[1] = -1;
    s_hold_k = -1;
}

static void hfr_activate(void) {
    if (!allocate()) {
        fprintf(stderr, "mmbc: high frame rate could not allocate its records\n");
        return;
    }
    const char *log = getenv("MMBC_HFR_LOG");
    s_log = log && *log && strcmp(log, "0");
    s_enabled = 1;
    forget_records();
    begin_record(0);
    begin_record(1);
    s_hold_k = -1;
    s_hold_len = 3;
    psx_presentation_gpu_set_provider(on_present, NULL);
    psx_presentation_gpu_set_display_rate(on_prepare);
    psx_presentation_gpu_set_native_display_rate(1);
    char value[32] = "display";
    int fps = 0;
    if (psx_mod_option_value(PKG, FEATURE, "frame-rate", value, sizeof value)) {
        const int selected = frame_rate_value(value);
        if (selected >= 0) fps = selected;
    }
    (void)psx_presentation_gpu_set_target_fps(fps);
    fprintf(stdout, "mmbc: high frame rate active (OpenGL, render + present threads, target %s)\n",
            fps ? value : "display refresh rate");
    fflush(stdout);
}

static void hfr_restore(void) {
    /* A loaded state is a different timeline: no pair spans it. */
    if (!s_enabled) return;
    s_seq += 2;
    forget_records();
    begin_record(0);
    begin_record(1);
}

typedef struct Hook { uint32_t address; PSXModFunctionEntryCallback callback; } Hook;
/* Every address is listed in game.toml [recompiler] mod_function_entry_funcs. */
static const Hook k_entries[] = {
    { FLIP_DRAWOTAG, on_flip },
    { 0x8004B4A8u, on_drawer }, { 0x8004AA2Cu, on_drawer },
    { 0x8004B0C4u, on_drawer }, { 0x8004AFA8u, on_drawer },
    { 0x8008784Cu, on_emitter }, { 0x80087A70u, on_emitter },
    { 0x80087D18u, on_emitter }, { 0x80087F00u, on_emitter },
    { 0x80088134u, on_emitter }, { 0x80088338u, on_emitter },
    { 0x8004BA80u, on_shadow }, { 0x8004A0DCu, on_sky },
};
/* Every address is listed in game.toml [recompiler] mod_instruction_sites. */
static const Hook k_links[] = {
    { 0x80087A20u, on_link3 }, { 0x80087CC8u, on_link4 },
    { 0x80087EB0u, on_link3 }, { 0x800880E4u, on_link4 },
    { 0x800882E8u, on_link3 }, { 0x80088538u, on_link4 },
};
static const Hook k_v0_links[] = {
    { 0x8004C8F0u, on_scenery_link }, { 0x8004CFBCu, on_sprite_link },
    { 0x8004C394u, on_shadow_link },
};

PSX_MOD_CONSTRUCTOR(mmbc_register_high_frame_rate) {
    (void)psx_mod_register_activation_plugin(PLUGIN, hfr_activate);
    (void)psx_mod_register_session_reset_plugin(PLUGIN, hfr_deactivate);
    (void)psx_mod_register_savestate_plugin(PLUGIN, hfr_restore);
    (void)psx_mod_register_option_changed_plugin(PLUGIN, frame_rate_changed);
    (void)psx_mod_register_command("mmbc_hfr_stats", stats_command);
    (void)psx_mod_register_command("mmbc_hfr_shots", shots_command);
    for (size_t i = 0; i < sizeof k_entries / sizeof k_entries[0]; ++i)
        (void)psx_mod_register_function_entry_plugin(PLUGIN, k_entries[i].address,
                                                     k_entries[i].callback);
    for (size_t i = 0; i < sizeof k_links / sizeof k_links[0]; ++i)
        (void)psx_mod_register_instruction_plugin(PLUGIN, k_links[i].address, LINK_WORD,
                                                  k_links[i].callback);
    for (size_t i = 0; i < sizeof k_v0_links / sizeof k_v0_links[0]; ++i)
        (void)psx_mod_register_instruction_plugin(PLUGIN, k_v0_links[i].address, LINK_V0_WORD,
                                                  k_v0_links[i].callback);
}
