/*
 * Rumble for Mega Man Battle & Chase (SLES-00766).
 *
 * The game predates the DualShock and never drives a pad motor. This plugin
 * reads each human kart once per guest VBlank and turns race events into host
 * rumble through psx_mod_set_host_rumble(), using the same strengths and
 * lengths as the other Mega Man recomps (MM8Recomp games/megaman8/src/rumble.cpp):
 *
 *   Launched into the air     strong   (large 1.0, small on)  500 ms
 *   Hit by an attack          medium+  (large 0.8, small on)  300 ms
 *   Fell off / respawned      medium   (large 0.6)            250 ms
 *   Hit by an item effect     medium   (large 0.5)            200 ms
 *   Stalled start             light    (large 0.3)            150 ms
 *   Boost                     light    (large 0.3, small on)  100 ms
 *   Wall or kart collision    tap, scaled by the speed lost    80 ms
 *                             (at most one every 300 ms)
 *
 * Evidence (Ghidra decompile of ROCKBC.EXE, PAL; runtime traces 2026-12-14):
 *   human karts      0x80135234 (P1), +0x14C (P2); CPU karts 0x800CEF18 x6
 *   kart+0x02 state  1 driving, 2 hit (FUN_800554b8, 20 attack callers),
 *                    5 launched (FUN_8005548c sets upward velocity),
 *                    6 stalled start (countdown over-rev, FUN_8004dbb4),
 *                    7/8/10 item effects (set by item objects on their target),
 *                    9 fall/respawn (FUN_800506bc)
 *   kart+0x9E speed  signed short; the speedometer shows it x4 km/h
 *                    (FUN_8006af10)
 *   kart+0xC2        2 while boosting (start boost sets it, FUN_8004dbb4)
 *   0x80160FFD       number of human players (1 or 2)
 */
#include <stdint.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include "mod_plugins.h"

#define PLUGIN_ID   "sles-00766.rumble"
#define PACKAGE_ID  "sles-00766.enhancement.rumble"
#define FEATURE_ID  "rumble"

#define KART_P1         0x80135234u
#define KART_STRIDE     0x14Cu
#define KART_STATE      0x02u
#define KART_SPEED      0x9Eu
#define KART_BOOST      0xC2u
#define HUMAN_PLAYERS   0x80160FFDu

/* Guest VBlank rate: the PAL disc runs at 50 Hz. */
#define VBLANK_HZ       50
#define MS(ms)          (((ms) * VBLANK_HZ + 999) / 1000)

/* A one-frame speed loss of this many units (x4 km/h) or more is a collision.
 * Releasing the accelerator loses 3 a frame and braking less than this. */
#define CRASH_DROP      10

typedef struct {
    int     seen;        /* previous-frame values below are valid */
    uint8_t state;
    uint8_t boost;
    int16_t speed;
    int     crash_cool;  /* frames before another collision tap */
    int     frames_left; /* current pulse */
    float   large;
    int     small;
} Seat;

static Seat  s_seat[2];
static float s_scale = 1.0f;
static int   s_log = -1; /* MMBC_RUMBLE_LOG=1 prints each pulse to stderr */

static void pulse(Seat* s, float large, int small, int ms)
{
    int frames = MS(ms);
    if (s_log < 0) { const char* e = getenv("MMBC_RUMBLE_LOG"); s_log = e && *e == '1'; }
    if (s_log) fprintf(stderr, "[rumble] seat %d large %.2f small %d %d ms\n",
                       (int)(s - s_seat), large, small, ms);
    if (s_log) fflush(stderr);
    /* A stronger or longer event replaces a weaker one already running. */
    if (s->frames_left > 0 && s->large > large && s->frames_left >= frames) return;
    s->large = large;
    s->small = small;
    s->frames_left = frames;
}

static void read_strength(void)
{
    char v[16] = {0};
    s_scale = 1.0f;
    if (psx_mod_option_value(PACKAGE_ID, FEATURE_ID, "strength", v, sizeof v)) {
        if (strcmp(v, "low") == 0) s_scale = 0.6f;
        else if (strcmp(v, "high") == 0) s_scale = 1.3f;
    }
}

static void forget(void)
{
    memset(s_seat, 0, sizeof s_seat);
}

static void on_activate(void)
{
    forget();
    read_strength();
}

static void on_vblank(void)
{
    uint8_t humans = psx_mod_read_byte(HUMAN_PLAYERS);
    int seats = humans == 2 ? 2 : 1;

    for (int p = 0; p < seats; ++p) {
        Seat* s = &s_seat[p];
        uint32_t kart = KART_P1 + (uint32_t)p * KART_STRIDE;
        uint8_t state = psx_mod_read_byte(kart + KART_STATE);
        uint8_t boost = psx_mod_read_byte(kart + KART_BOOST);
        int16_t speed = (int16_t)psx_mod_read_half(kart + KART_SPEED);

        if (s->seen && state != s->state) {
            switch (state) {
            case 5:  pulse(s, 1.0f, 1, 500); break;          /* launched */
            case 2:  pulse(s, 0.8f, 1, 300); break;          /* hit by an attack */
            case 9:  pulse(s, 0.6f, 0, 250); break;          /* fell / respawned */
            case 7: case 8: case 10:
                     pulse(s, 0.5f, 0, 200); break;          /* item effect */
            case 6:  pulse(s, 0.3f, 0, 150); break;          /* stalled start */
            default: break;
            }
        }
        if (s->seen && boost == 2 && s->boost != 2) pulse(s, 0.3f, 1, 100);
        if (s->seen && state == 1 && s->state == 1) {
            int drop = s->speed - speed;
            /* Scraping a wall keeps losing speed for several frames: one tap. */
            if (drop >= CRASH_DROP && s->crash_cool == 0) {
                s->crash_cool = MS(300);
                float k = drop >= 40 ? 1.0f : (float)drop / 40.0f;
                pulse(s, 0.25f + 0.45f * k, 0, 80);
            }
        }
        if (s->crash_cool > 0) s->crash_cool--;
        s->seen = 1;
        s->state = state;
        s->boost = boost;
        s->speed = speed;

        if (s->frames_left > 0) {
            float large = s->large * s_scale;
            if (large > 1.0f) large = 1.0f;
            psx_mod_set_host_rumble((uint32_t)p, (uint32_t)s->small,
                                    (uint32_t)(large * 255.0f + 0.5f));
            s->frames_left--;
        }
    }
    if (seats == 1) s_seat[1].seen = 0;
}

PSX_MOD_CONSTRUCTOR(mmbc_register_rumble) {
    (void)psx_mod_register_activation_plugin(PLUGIN_ID, on_activate);
    (void)psx_mod_register_vblank_plugin(PLUGIN_ID, on_vblank);
    (void)psx_mod_register_savestate_plugin(PLUGIN_ID, forget);
    (void)psx_mod_register_session_reset_plugin(PLUGIN_ID, forget);
}
