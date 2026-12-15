#ifndef MMBC_FRAME_INTERP_H
#define MMBC_FRAME_INTERP_H
/*
 * High frame rate for Mega Man Battle & Chase: host-only frame records and
 * the in-between image builder. No guest execution, guest pointers or
 * graphics API here; src/frame_interp.c fills records from guest RAM and hands
 * the triangles to the framework's private presentation target.
 *
 * Every 3D polygon the game draws comes from one of six emitters, each called
 * by a model drawer with the GTE transform already loaded (camera times the
 * object's world matrix). The plugin records, for every drawn polygon, the
 * emitter call (identity = drawer, object, view, model face list, occurrence),
 * that call's transform and projection, and the polygon's own model-space
 * vertices. An in-between image is the newer frame's draw list in its own
 * order, with each such polygon re-projected from its model vertices through
 * a transform blended between the two frames' transforms for the same call:
 *
 *   POSE   both transforms are rotation x per-axis scale: rotation by
 *          shortest-arc quaternion, scale and translation linearly.
 *   LERP   otherwise: each vertex moves linearly in view space.
 *   NONE   no call of that identity in the older frame, a cut (large turn or
 *          jump), a vertex too close to the camera, or a packet no capture
 *          knows: drawn as the newer frame drew it.
 *
 * Three other kinds of content move by their own rules:
 *
 *   billboards  sprites standing at a world point (trees, items, effects):
 *               the anchor is re-projected and the quad keeps its shape,
 *               scaled by the change in depth.
 *   dynamic     polygons whose world vertices are rebuilt each frame (kart
 *               shadows): each vertex moves linearly in world space, under
 *               the blended camera.
 *   sky         the panorama is rebuilt from its tile map at a blended yaw
 *               and pitch.
 *
 * The overlay list (HUD, minimap) is drawn from the older frame until the
 * newer image is due, so its numbers change when the native ones do.
 *
 * Correspondence comes only from those identities, never from screen
 * positions or draw order. f in [0,1] always lies between two completed
 * frames; nothing extrapolates.
 */
#include <stdint.h>
#include "presentation_gpu.h"

#ifdef __cplusplus
extern "C" {
#endif

enum {
    FI_MAX_PACKETS = 8192,
    FI_MAX_WORDS = 65536,
    FI_MAX_CALLS = 2048,
    FI_CALL_HASH = 4096,      /* power of two, at least 2 x FI_MAX_CALLS */
    FI_MAX_FACES = 8192,
    FI_FACE_HASH = 16384,     /* power of two, at least 2 x FI_MAX_FACES */
    FI_MAX_TRIANGLES = 32768,
    FI_MAX_SKIES = 4,
    FI_SKY_MAP = 480          /* 8 rows x 20 tiles x (u, v, CLUT) */
};

enum FiFaceKind {
    FI_FACE_MODEL = 0,        /* fixed model vertices under the call's transform */
    FI_FACE_DYNAMIC = 1,      /* vertices rebuilt every frame (shadows) */
    FI_FACE_BILLBOARD = 2     /* v[0] is the anchor; the quad scales with 1/depth */
};

/* The panorama behind a view (FUN_8004A0DC): up to 11 x 9 sprites of
 * 32 x 32 placed from the camera's yaw and pitch, after a draw-mode packet
 * that sets their texture page. In the list the mode packet comes first, then
 * the tiles. */
typedef struct FiSky {
    uint32_t key;             /* the mode packet's offset within its buffer */
    uint32_t mode;            /* physical address of the mode packet */
    uint32_t tiles;           /* physical address of the first tile packet */
    uint32_t command;         /* the tiles' first GP0 word (sprite op, colour) */
    int32_t scroll_x;         /* yaw * 10 >> 6: 0..639, wraps at 640 */
    int32_t scroll_y;         /* pitch * 10 / 36 */
    int32_t base;             /* map row offset of the top row (0 or 60) */
    uint16_t clut[2];         /* tiles above / below the map */
    uint8_t map[FI_SKY_MAP];  /* 8 rows x 20 columns of (u, v, CLUT - 0x7BC0) */
} FiSky;

typedef struct FiXform {
    double r[9];              /* row-major GTE rotation, divided by 4096 */
    double t[3];              /* GTE translation */
    double h, ofx, ofy;       /* GTE projection: H, OFX/OFY in pixels */
} FiXform;

typedef struct FiCall {
    uint64_t key;             /* drawer, object, view, face list, occurrence */
    int32_t first_face;       /* its first face, or -1 */
    FiXform x;
} FiCall;

typedef struct FiFace {
    uint32_t packet;          /* physical address of the packet's tag */
    uint32_t call;            /* index into calls */
    uint32_t nv;              /* 3 or 4 packet vertices */
    uint32_t kind;            /* FiFaceKind */
    int16_t v[4][3];          /* model/world vertices in packet order (anchor: v[0]) */
} FiFace;

typedef struct FiPacket {
    uint32_t addr;            /* physical address of the tag */
    uint32_t word;            /* first GP0 word in words[] */
    uint32_t nwords;
    int32_t face;             /* index into faces, or -1 */
    int32_t sky;              /* mode packet of sky i: i; a tile of sky i: -2 - i;
                                 else -1 */
} FiPacket;

typedef struct FiFrame {
    uint64_t seq;
    int refuse;               /* overflow or an unsupported command: never a pair */
    int buffer;               /* the game's double-buffer index, 0 or 1 */
    int draw_x, draw_y;       /* top-left of the first drawing area in the list */
    uint32_t npackets, nwords, ncalls, nfaces, nskies;
    uint32_t matched_faces;   /* faces whose packet is in the list (seal) */
    uint32_t overlay;         /* first packet of the overlay (HUD) list */
    FiPacket packets[FI_MAX_PACKETS];      /* draw order */
    uint32_t words[FI_MAX_WORDS];
    FiCall calls[FI_MAX_CALLS];
    FiFace faces[FI_MAX_FACES];
    FiSky skies[FI_MAX_SKIES];
    int32_t call_hash[FI_CALL_HASH];
    int32_t face_hash[FI_FACE_HASH];
} FiFrame;

/* ---- Building a record (emulation thread) ---- */
void fi_frame_begin(FiFrame *frame, uint64_t seq, int buffer);
/* A new emitter call. Returns its index, or -1 when full (the record refuses). */
int fi_frame_call(FiFrame *frame, uint64_t key, const FiXform *x);
/* One drawn polygon of call `call`. Returns 0 when full. */
int fi_frame_face(FiFrame *frame, uint32_t call, uint32_t packet, uint32_t nv,
                  uint32_t kind, const int16_t v[4][3]);
/* One panorama. Returns 0 when full. */
int fi_frame_sky(FiFrame *frame, const FiSky *sky);
/* The packets appended from now on belong to the overlay (HUD) list. */
void fi_frame_overlay(FiFrame *frame);
/* Append one draw-list packet (its GP0 words, without the tag). */
int fi_frame_packet(FiFrame *frame, uint32_t addr, const uint32_t *words, uint32_t n);
/* Attach faces to packets, index calls, validate the command stream. Returns
 * 1 when the record can take part in a pair. */
int fi_frame_seal(FiFrame *frame);

void fi_xform_from_gte(FiXform *x, const uint32_t ctrl[32]);

/* ---- The in-between image (render thread) ---- */
typedef struct FiOutput {
    PsxPresentationTriangle *triangles;
    PsxPresentationMaterial *materials;
    uint32_t triangle_cap, material_cap;
    uint32_t triangle_count, material_count;
    /* Statistics of the last build: packets by motion, calls by decision. */
    uint32_t pose, lerp, none, near_refused, dynamic, billboard, sky;
    uint32_t calls_pose, calls_lerp, calls_new, calls_cut;
} FiOutput;

typedef struct FiBuildParams {
    uint64_t texture_version; /* the newer record's retained VRAM */
    int display_x, display_y; /* the displayed (older) buffer's origin */
    uint8_t filter;           /* presentation texture filter */
    uint8_t basis31;          /* fill colour basis: 0 = k*8/255, 1 = k/31 */
    uint8_t perspective;      /* perspective-correct UVs on re-projected polygons */
    double cut_turn;          /* larger per-frame turns are cuts, radians */
    double cut_jump;          /* larger per-frame translations are cuts, GTE units */
} FiBuildParams;

/* Is (older, newer) a pair the builder can blend? */
int fi_pair_ok(const FiFrame *older, const FiFrame *newer);
/* Build the newer list at blend f (0 = older, 1 = newer) at the displayed
 * buffer's position. 0 means refuse: keep the native image. */
int fi_build(const FiFrame *older, const FiFrame *newer, double f,
             const FiBuildParams *params, FiOutput *out);

#ifdef __cplusplus
}
#endif
#endif
