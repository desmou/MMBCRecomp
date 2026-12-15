/* High frame rate for Mega Man Battle & Chase: frame records and the
 * in-between image builder. See frame_interp.h for the model. */
#include "frame_interp.h"
/* The runtime's PS1 UV sampling rules, so in-between images sample the
 * texels the native GL path samples. */
#include "../src/gpu_uv.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

static int32_t sext11(uint32_t v) { return ((int32_t)(v << 21)) >> 21; }

static uint64_t mix64(uint64_t x) {
    x ^= x >> 30; x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 27; x *= 0x94D049BB133111EBull;
    return x ^ (x >> 31);
}

/* ------------------------------------------------------------------------
 * GP0 command lengths
 * ---------------------------------------------------------------------- */

/* Words of the command at w[0], 0 when the packet ends early, 0xFFFF for a
 * VRAM transfer (never part of a pair). */
static unsigned command_words(const uint32_t *w, unsigned avail) {
    const uint32_t op = w[0] >> 24;
    unsigned n = 1;
    if (op == 0x02) n = 3;
    else if (op >= 0x20 && op < 0x40) {
        const unsigned nv = (op & 0x08) ? 4 : 3, tex = (op & 0x04) != 0,
                       gouraud = (op & 0x10) != 0;
        n = 1 + nv * (1 + tex) + (gouraud ? nv - 1 : 0);
    } else if (op >= 0x40 && op < 0x60) {
        if (op & 0x08) {
            n = 0;
            for (unsigned k = 3; k < avail; ++k)
                if ((w[k] & 0xF000F000u) == 0x50005000u) { n = k + 1; break; }
            if (!n) return 0;
        } else {
            n = (op & 0x10) ? 4 : 3;
        }
    } else if (op >= 0x60 && op < 0x80) {
        n = 2 + ((op & 0x04) != 0) + (((op >> 3) & 3) == 0);
    } else if (op >= 0x80 && op < 0xE0) {
        return 0xFFFF;
    }
    return n <= avail ? n : 0;
}

/* ------------------------------------------------------------------------
 * Records
 * ---------------------------------------------------------------------- */

void fi_frame_begin(FiFrame *frame, uint64_t seq, int buffer) {
    frame->seq = seq;
    frame->refuse = 0;
    frame->buffer = buffer;
    frame->draw_x = frame->draw_y = -1;
    frame->npackets = frame->nwords = frame->ncalls = frame->nfaces = frame->nskies = 0;
    frame->matched_faces = 0;
    frame->overlay = UINT32_MAX;
}

void fi_frame_overlay(FiFrame *frame) {
    if (frame->overlay == UINT32_MAX) frame->overlay = frame->npackets;
}

int fi_frame_sky(FiFrame *frame, const FiSky *sky) {
    if (frame->nskies >= FI_MAX_SKIES) return 0;
    frame->skies[frame->nskies++] = *sky;
    return 1;
}

int fi_frame_call(FiFrame *frame, uint64_t key, const FiXform *x) {
    if (frame->ncalls >= FI_MAX_CALLS) { frame->refuse = 1; return -1; }
    FiCall *c = &frame->calls[frame->ncalls];
    c->key = key;
    c->first_face = -1;
    c->x = *x;
    return (int)frame->ncalls++;
}

int fi_frame_face(FiFrame *frame, uint32_t call, uint32_t packet, uint32_t nv,
                  uint32_t kind, const int16_t v[4][3]) {
    if (call >= frame->ncalls || (nv != 3 && nv != 4)) return 1;
    if (frame->nfaces >= FI_MAX_FACES) { frame->refuse = 1; return 0; }
    if (frame->calls[call].first_face < 0) frame->calls[call].first_face = (int32_t)frame->nfaces;
    FiFace *f = &frame->faces[frame->nfaces++];
    f->packet = packet;
    f->call = call;
    f->nv = nv;
    f->kind = kind;
    memcpy(f->v, v, sizeof f->v);
    return 1;
}

int fi_frame_packet(FiFrame *frame, uint32_t addr, const uint32_t *words, uint32_t n) {
    if (frame->npackets >= FI_MAX_PACKETS || frame->nwords + n > FI_MAX_WORDS) {
        frame->refuse = 1;
        return 0;
    }
    FiPacket *p = &frame->packets[frame->npackets++];
    p->addr = addr;
    p->word = frame->nwords;
    p->nwords = n;
    p->face = -1;
    p->sky = -1;
    memcpy(frame->words + frame->nwords, words, n * sizeof *words);
    frame->nwords += n;
    return 1;
}

static int call_find(const FiFrame *frame, uint64_t key) {
    uint32_t h = (uint32_t)mix64(key) & (FI_CALL_HASH - 1);
    for (unsigned probe = 0; probe < FI_CALL_HASH; ++probe) {
        const int32_t i = frame->call_hash[h];
        if (i < 0) return -1;
        if (frame->calls[i].key == key) return i;
        h = (h + 1) & (FI_CALL_HASH - 1);
    }
    return -1;
}

/* Vertex count of a packet that is exactly one polygon, else 0. */
static unsigned single_polygon(const uint32_t *w, unsigned n) {
    const uint32_t op = w[0] >> 24;
    if (op < 0x20 || op >= 0x40) return 0;
    return command_words(w, n) == n ? ((op & 0x08) ? 4u : 3u) : 0u;
}

int fi_frame_seal(FiFrame *frame) {
    for (unsigned i = 0; i < FI_CALL_HASH; ++i) frame->call_hash[i] = -1;
    for (uint32_t i = 0; i < frame->ncalls; ++i) {
        uint32_t h = (uint32_t)mix64(frame->calls[i].key) & (FI_CALL_HASH - 1);
        while (frame->call_hash[h] >= 0) h = (h + 1) & (FI_CALL_HASH - 1);
        frame->call_hash[h] = (int32_t)i;
    }
    for (unsigned i = 0; i < FI_FACE_HASH; ++i) frame->face_hash[i] = -1;
    for (uint32_t i = 0; i < frame->nfaces; ++i) {
        uint32_t h = (frame->faces[i].packet * 2654435761u) & (FI_FACE_HASH - 1);
        while (frame->face_hash[h] >= 0) h = (h + 1) & (FI_FACE_HASH - 1);
        frame->face_hash[h] = (int32_t)i;   /* a later face of the same packet wins below */
    }
    frame->matched_faces = 0;
    for (uint32_t i = 0; i < frame->npackets && !frame->refuse; ++i) {
        FiPacket *p = &frame->packets[i];
        const uint32_t *w = frame->words + p->word;
        for (unsigned k = 0; k < p->nwords;) {
            const unsigned n = command_words(w + k, p->nwords - k);
            if (!n || n == 0xFFFF) { frame->refuse = 1; break; }
            if ((w[k] >> 24) == 0xE3 && frame->draw_x < 0) {
                frame->draw_x = (int)(w[k] & 0x3FF);
                frame->draw_y = (int)((w[k] >> 10) & 0x1FF);
            }
            k += n;
        }
        for (uint32_t s = 0; s < frame->nskies; ++s) {
            const FiSky *sky = &frame->skies[s];
            if (p->addr != sky->mode) continue;
            /* The tiles follow their mode packet: 0x14-byte sprites, each
             * packet also drawing its memory neighbour. */
            p->sky = (int32_t)s;
            for (uint32_t j = i + 1; j < frame->npackets; ++j) {
                FiPacket *t = &frame->packets[j];
                const uint32_t off = t->addr - sky->tiles;
                if (t->addr < sky->tiles || off >= 99u * 0x14u || off % 0x14u ||
                    (frame->words[t->word] >> 24) != (sky->command >> 24)) break;
                t->sky = -2 - (int32_t)s;
            }
            break;
        }
        const unsigned nv = single_polygon(w, p->nwords);
        if (!nv) continue;
        int32_t found = -1;
        uint32_t h = (p->addr * 2654435761u) & (FI_FACE_HASH - 1);
        for (unsigned probe = 0; probe < FI_FACE_HASH; ++probe) {
            const int32_t f = frame->face_hash[h];
            if (f < 0) break;
            if (frame->faces[f].packet == p->addr) found = f;
            h = (h + 1) & (FI_FACE_HASH - 1);
        }
        if (found >= 0 && frame->faces[found].nv == nv) {
            p->face = found;
            ++frame->matched_faces;
        }
    }
    return !frame->refuse && frame->draw_x >= 0;
}

void fi_xform_from_gte(FiXform *x, const uint32_t c[32]) {
    const int16_t m[9] = {
        (int16_t)c[0], (int16_t)(c[0] >> 16), (int16_t)c[1],
        (int16_t)(c[1] >> 16), (int16_t)c[2], (int16_t)(c[2] >> 16),
        (int16_t)c[3], (int16_t)(c[3] >> 16), (int16_t)c[4],
    };
    for (unsigned i = 0; i < 9; ++i) x->r[i] = m[i] / 4096.0;
    for (unsigned i = 0; i < 3; ++i) x->t[i] = (double)(int32_t)c[5 + i];
    x->ofx = (double)(int32_t)c[24] / 65536.0;
    x->ofy = (double)(int32_t)c[25] / 65536.0;
    x->h = (double)(c[26] & 0xFFFFu);
}

/* ------------------------------------------------------------------------
 * Transform blending
 * ---------------------------------------------------------------------- */

static void mat_mul(const double a[9], const double b[9], double o[9]) {
    for (unsigned r = 0; r < 3; ++r)
        for (unsigned c = 0; c < 3; ++c)
            o[r * 3 + c] = a[r * 3] * b[c] + a[r * 3 + 1] * b[3 + c] + a[r * 3 + 2] * b[6 + c];
}
static double mat_det(const double m[9]) {
    return m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) +
           m[2] * (m[3] * m[7] - m[4] * m[6]);
}

/* Polar decomposition M = Q S (Q a proper rotation, S symmetric) by Higham's
 * iteration. Fails for singular or reflecting matrices. */
static int polar(const double m[9], double q[9], double s[9]) {
    const double d = mat_det(m);
    if (!(d > 1e-9)) return 0;
    memcpy(q, m, 9 * sizeof *q);
    for (unsigned it = 0; it < 24; ++it) {
        const double det = mat_det(q);
        if (!(fabs(det) > 1e-12)) return 0;
        /* inverse transpose = cofactor matrix / det */
        double it_[9] = {
            (q[4] * q[8] - q[5] * q[7]) / det, -(q[3] * q[8] - q[5] * q[6]) / det, (q[3] * q[7] - q[4] * q[6]) / det,
            -(q[1] * q[8] - q[2] * q[7]) / det, (q[0] * q[8] - q[2] * q[6]) / det, -(q[0] * q[7] - q[1] * q[6]) / det,
            (q[1] * q[5] - q[2] * q[4]) / det, -(q[0] * q[5] - q[2] * q[3]) / det, (q[0] * q[4] - q[1] * q[3]) / det,
        };
        double delta = 0;
        for (unsigned i = 0; i < 9; ++i) {
            const double n = 0.5 * (q[i] + it_[i]);
            delta += fabs(n - q[i]);
            q[i] = n;
        }
        if (delta < 1e-12) break;
    }
    double qt[9] = { q[0], q[3], q[6], q[1], q[4], q[7], q[2], q[5], q[8] };
    mat_mul(qt, m, s);
    return mat_det(q) > 0.5;
}

static void quat_from_rot(const double m[9], double o[4]) {
    const double tr = m[0] + m[4] + m[8];
    if (tr > 0) {
        const double s = sqrt(tr + 1.0) * 2;
        o[0] = 0.25 * s; o[1] = (m[7] - m[5]) / s; o[2] = (m[2] - m[6]) / s; o[3] = (m[3] - m[1]) / s;
    } else if (m[0] > m[4] && m[0] > m[8]) {
        const double s = sqrt(1.0 + m[0] - m[4] - m[8]) * 2;
        o[0] = (m[7] - m[5]) / s; o[1] = 0.25 * s; o[2] = (m[1] + m[3]) / s; o[3] = (m[2] + m[6]) / s;
    } else if (m[4] > m[8]) {
        const double s = sqrt(1.0 + m[4] - m[0] - m[8]) * 2;
        o[0] = (m[2] - m[6]) / s; o[1] = (m[1] + m[3]) / s; o[2] = 0.25 * s; o[3] = (m[5] + m[7]) / s;
    } else {
        const double s = sqrt(1.0 + m[8] - m[0] - m[4]) * 2;
        o[0] = (m[3] - m[1]) / s; o[1] = (m[2] + m[6]) / s; o[2] = (m[5] + m[7]) / s; o[3] = 0.25 * s;
    }
    const double n = sqrt(o[0] * o[0] + o[1] * o[1] + o[2] * o[2] + o[3] * o[3]);
    for (unsigned i = 0; i < 4; ++i) o[i] /= n;
}

static void rot_from_quat(const double q[4], double m[9]) {
    const double w = q[0], x = q[1], y = q[2], z = q[3];
    m[0] = 1 - 2 * (y * y + z * z); m[1] = 2 * (x * y - w * z);     m[2] = 2 * (x * z + w * y);
    m[3] = 2 * (x * y + w * z);     m[4] = 1 - 2 * (x * x + z * z); m[5] = 2 * (y * z - w * x);
    m[6] = 2 * (x * z - w * y);     m[7] = 2 * (y * z + w * x);     m[8] = 1 - 2 * (x * x + y * y);
}

/* Shortest-arc slerp; returns the angle between the two rotations. */
static double slerp(const double a[4], const double b_in[4], double f, double o[4]) {
    double b[4] = { b_in[0], b_in[1], b_in[2], b_in[3] };
    double d = a[0] * b[0] + a[1] * b[1] + a[2] * b[2] + a[3] * b[3];
    if (d < 0) { d = -d; for (unsigned i = 0; i < 4; ++i) b[i] = -b[i]; }
    if (d > 1) d = 1;
    const double theta = acos(d);
    double wa = 1 - f, wb = f;
    if (theta > 1e-6) {
        const double s = sin(theta);
        wa = sin((1 - f) * theta) / s;
        wb = sin(f * theta) / s;
    }
    double n = 0;
    for (unsigned i = 0; i < 4; ++i) { o[i] = wa * a[i] + wb * b[i]; n += o[i] * o[i]; }
    n = sqrt(n);
    for (unsigned i = 0; i < 4; ++i) o[i] /= n;
    return 2 * theta;
}

enum { CALL_NEW, CALL_POSE, CALL_LERP, CALL_CUT };

typedef struct CallPlan {
    int mode;                 /* CALL_* */
    int32_t old;              /* older call index for CALL_LERP */
    double m[9], t[3];        /* blended transform for CALL_POSE */
    double h, ofx, ofy;       /* blended projection */
} CallPlan;

static void plan_call(const FiCall *o, const FiCall *n, double f,
                      const FiBuildParams *p, CallPlan *plan) {
    double qo[9], so[9], qn[9], sn[9];
    double jump = 0;
    for (unsigned i = 0; i < 3; ++i) {
        const double d = n->x.t[i] - o->x.t[i];
        jump += d * d;
    }
    plan->h = o->x.h + (n->x.h - o->x.h) * f;
    plan->ofx = o->x.ofx + (n->x.ofx - o->x.ofx) * f;
    plan->ofy = o->x.ofy + (n->x.ofy - o->x.ofy) * f;
    if (sqrt(jump) > p->cut_jump) { plan->mode = CALL_CUT; return; }
    if (polar(o->x.r, qo, so) && polar(n->x.r, qn, sn)) {
        double ao[4], an[4], af[4], rf[9], sf[9];
        quat_from_rot(qo, ao);
        quat_from_rot(qn, an);
        const double turn = slerp(ao, an, f, af);
        if (turn > p->cut_turn) { plan->mode = CALL_CUT; return; }
        rot_from_quat(af, rf);
        for (unsigned i = 0; i < 9; ++i) sf[i] = so[i] + (sn[i] - so[i]) * f;
        mat_mul(rf, sf, plan->m);
        for (unsigned i = 0; i < 3; ++i) plan->t[i] = o->x.t[i] + (n->x.t[i] - o->x.t[i]) * f;
        plan->mode = CALL_POSE;
        return;
    }
    plan->mode = CALL_LERP;
}

static void apply(const double m[9], const double t[3], const double v[3], double out[3]) {
    for (unsigned r = 0; r < 3; ++r)
        out[r] = m[r * 3] * v[0] + m[r * 3 + 1] * v[1] + m[r * 3 + 2] * v[2] + t[r];
}

/* ------------------------------------------------------------------------
 * Builder
 * ---------------------------------------------------------------------- */

typedef struct Builder {
    const FiFrame *older, *newer;
    const FiBuildParams *params;
    FiOutput *out;
    double f;
    int shift_x, shift_y;
    uint32_t e1, e2;
    int clip[4], ofs_x, ofs_y, mask_set, mask_check;
    CallPlan *plans;          /* per newer call */
    int sky_regen[FI_MAX_SKIES];          /* per newer sky: rebuild its tiles */
    double sky_x[FI_MAX_SKIES], sky_y[FI_MAX_SKIES];   /* blended scroll */
} Builder;

static uint32_t push_material(Builder *b, const PsxPresentationMaterial *m) {
    FiOutput *o = b->out;
    if (o->material_count && !memcmp(&o->materials[o->material_count - 1], m, sizeof *m))
        return o->material_count - 1;
    if (o->material_count >= o->material_cap) return UINT32_MAX;
    o->materials[o->material_count] = *m;
    return o->material_count++;
}

static int push_triangle(Builder *b, uint32_t material, uint32_t flags,
                         const PsxPresentationDrawVertex v[3]) {
    FiOutput *o = b->out;
    if (material == UINT32_MAX || o->triangle_count >= o->triangle_cap) return 0;
    PsxPresentationTriangle *t = &o->triangles[o->triangle_count++];
    memset(t, 0, sizeof *t);
    t->identity = o->triangle_count;
    t->resource = material;
    t->flags = flags;
    for (unsigned i = 0; i < 3; ++i) t->vertices[i] = v[i];
    return 1;
}

static void base_material(const Builder *b, PsxPresentationMaterial *m) {
    memset(m, 0, sizeof *m);
    m->semi = -1;
    for (unsigned i = 0; i < 4; ++i) m->clip[i] = (int16_t)b->clip[i];
    m->texture_window = b->e2 & 0xFFFFFu;
    m->filter = b->params->filter;
    m->texture_version = b->params->texture_version;
    if (b->mask_set) m->flags |= PSX_PRESENTATION_MASK_SET;
    if (b->mask_check) m->flags |= PSX_PRESENTATION_MASK_CHECK;
}

static uint16_t valid_texpage(uint32_t tp) {
    tp &= 0x1FFu;
    if (((tp >> 7) & 3) == 3) tp = (tp & ~0x180u) | 0x100u;
    return (uint16_t)tp;
}

static void color_of(uint32_t c, float out[4]) {
    out[0] = (float)(c & 0xFF) / 255.0f;
    out[1] = (float)((c >> 8) & 0xFF) / 255.0f;
    out[2] = (float)((c >> 16) & 0xFF) / 255.0f;
    out[3] = 1.0f;
}

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static int emit_fill(Builder *b, int x, int y, int w, int h, uint32_t color) {
    if (w <= 0 || h <= 0) return 1;
    PsxPresentationMaterial m;
    base_material(b, &m);
    m.flags &= ~(uint32_t)(PSX_PRESENTATION_MASK_SET | PSX_PRESENTATION_MASK_CHECK);
    m.clip[0] = (int16_t)clampi(x, 0, 1023);
    m.clip[1] = (int16_t)clampi(y, 0, 511);
    m.clip[2] = (int16_t)clampi(x + w - 1, 0, 1023);
    m.clip[3] = (int16_t)clampi(y + h - 1, 0, 511);
    m.filter = 0;
    const uint32_t mat = push_material(b, &m);
    /* A fill writes 15-bit VRAM: show it in the native renderer's basis. */
    float c[4];
    for (unsigned ch = 0; ch < 3; ++ch) {
        const unsigned k = ((color >> (ch * 8)) & 0xFFu) >> 3;
        c[ch] = b->params->basis31 ? (float)k / 31.0f : (float)(k << 3) / 255.0f;
    }
    c[3] = 1.0f;
    PsxPresentationDrawVertex v[4];
    memset(v, 0, sizeof v);
    const double xs[4] = { x, x + w, x, x + w }, ys[4] = { y, y, y + h, y + h };
    for (unsigned i = 0; i < 4; ++i) {
        v[i].x = xs[i]; v[i].y = ys[i]; v[i].reciprocal_z = 1;
        memcpy(v[i].color, c, sizeof c);
    }
    const PsxPresentationDrawVertex t0[3] = { v[0], v[1], v[2] }, t1[3] = { v[1], v[2], v[3] };
    return push_triangle(b, mat, PSX_PRESENTATION_AFFINE_UV, t0) &&
           push_triangle(b, mat, PSX_PRESENTATION_AFFINE_UV, t1);
}

/* View-space position of point v (model or world space of call `call`) at
 * the build's f. Returns 1 = blended, 2 = newer transform only. */
static int view_point(const Builder *b, uint32_t call, const double v[3], double out[3],
                      double *h, double *ofx, double *ofy) {
    const FiCall *nc = &b->newer->calls[call];
    const CallPlan *plan = &b->plans[call];
    if (plan->mode == CALL_POSE) {
        apply(plan->m, plan->t, v, out);
    } else if (plan->mode == CALL_LERP) {
        const FiCall *oc = &b->older->calls[plan->old];
        double po[3], pn[3];
        apply(oc->x.r, oc->x.t, v, po);
        apply(nc->x.r, nc->x.t, v, pn);
        for (unsigned i = 0; i < 3; ++i) out[i] = po[i] + (pn[i] - po[i]) * b->f;
    } else {
        apply(nc->x.r, nc->x.t, v, out);
        *h = nc->x.h; *ofx = nc->x.ofx; *ofy = nc->x.ofy;
        return 2;
    }
    *h = plan->h; *ofx = plan->ofx; *ofy = plan->ofy;
    return 1;
}

static int project(const double p[3], double h, double ofx, double ofy, double *x, double *y) {
    if (!(p[2] > h * 0.5) || !(p[2] > 1.0)) return 0;
    *x = ofx + h * p[0] / p[2];
    *y = ofy + h * p[1] / p[2];
    return fabs(*x) <= 4096.0 && fabs(*y) <= 4096.0;
}

/* The older frame's face of the same call, when it has the same shape. */
static const FiFace *older_face(const Builder *b, const FiFace *face) {
    const CallPlan *plan = &b->plans[face->call];
    if (plan->mode == CALL_NEW || plan->old < 0) return NULL;
    const int32_t i = b->older->calls[plan->old].first_face;
    if (i < 0) return NULL;
    const FiFace *o = &b->older->faces[i];
    return o->kind == face->kind && o->nv == face->nv ? o : NULL;
}

/* Draw-relative vertex positions of the polygon command at c. */
static unsigned polygon_points(const uint32_t *c, double *xs, double *ys) {
    const uint32_t op = c[0] >> 24;
    const unsigned count = (op & 0x08) ? 4 : 3, tex = (op & 0x04) != 0,
                   gouraud = (op & 0x10) != 0;
    unsigned k = 1;
    for (unsigned v = 0; v < count; ++v) {
        if (v && gouraud) ++k;
        xs[v] = sext11(c[k] & 0x7FF);
        ys[v] = sext11((c[k] >> 16) & 0x7FF);
        k += 1 + tex;
    }
    return count;
}

/* Draw-relative positions and view depths of one moved polygon. Returns
 * 1 = blended, 2 = newer transform only, 0 = use the packet's own positions
 * (a point too close to the camera). */
static int face_positions(Builder *b, const FiFace *face, const uint32_t *w,
                          double *xs, double *ys, double *zs) {
    const unsigned points = face->kind == FI_FACE_BILLBOARD ? 1 : face->nv;
    double v[4][3];
    for (unsigned i = 0; i < points; ++i)
        for (unsigned k = 0; k < 3; ++k) v[i][k] = face->v[i][k];
    if (face->kind != FI_FACE_MODEL) {
        /* World points rebuilt each frame move linearly between the two;
         * one that jumped (a respawn) stays where the newer frame has it. */
        const FiFace *old = older_face(b, face);
        double jump = 0;
        for (unsigned i = 0; old && i < points; ++i) {
            double d = 0;
            for (unsigned k = 0; k < 3; ++k) {
                const double e = (double)face->v[i][k] - old->v[i][k];
                d += e * e;
            }
            if (d > jump) jump = d;
        }
        if (old && sqrt(jump) <= b->params->cut_jump)
            for (unsigned i = 0; i < points; ++i)
                for (unsigned k = 0; k < 3; ++k)
                    v[i][k] = old->v[i][k] + ((double)face->v[i][k] - old->v[i][k]) * b->f;
    }
    double h, ofx, ofy;
    if (face->kind == FI_FACE_BILLBOARD) {
        /* The sprite was laid out around its projected anchor at a size
         * proportional to 1/depth: move the anchor, keep the layout and
         * rescale it by the change in depth. At f = 1 this is the packet. */
        const FiCall *nc = &b->newer->calls[face->call];
        const double an[3] = { face->v[0][0], face->v[0][1], face->v[0][2] };
        double pf[3], pn[3], xf, yf, xn, yn;
        const int r = view_point(b, face->call, v[0], pf, &h, &ofx, &ofy);
        apply(nc->x.r, nc->x.t, an, pn);
        if (!project(pf, h, ofx, ofy, &xf, &yf) ||
            !project(pn, nc->x.h, nc->x.ofx, nc->x.ofy, &xn, &yn)) return 0;
        if (polygon_points(w, xs, ys) != face->nv) return 0;
        const double grow = pn[2] / pf[2] - 1.0;
        for (unsigned i = 0; i < face->nv; ++i) {
            xs[i] += (xf - xn) + (xs[i] - xn) * grow;
            ys[i] += (yf - yn) + (ys[i] - yn) * grow;
            zs[i] = pf[2];
        }
        return r;
    }
    int result = 1;
    for (unsigned i = 0; i < face->nv; ++i) {
        double p[3];
        if (view_point(b, face->call, v[i], p, &h, &ofx, &ofy) == 2) result = 2;
        if (!project(p, h, ofx, ofy, &xs[i], &ys[i])) return 0;
        zs[i] = p[2];
    }
    return result;
}

/* A textured or plain rectangle at draw position (x, y). */
static int emit_sprite(Builder *b, double x, double y, uint32_t command, int u0, int v0,
                       uint16_t clut, int rw, int rh) {
    if (rw <= 0 || rh <= 0) return 1;
    const uint32_t op = command >> 24;
    const unsigned tex = (op & 0x04) != 0, semi = (op & 0x02) != 0, raw = tex && (op & 0x01);
    PsxPresentationMaterial m;
    base_material(b, &m);
    int u1 = u0 + rw, v1 = v0 + rh, lim[4] = { 0, 0, 255, 255 };
    if (tex) {
        m.flags |= PSX_PRESENTATION_TEXTURED;
        if (raw) m.flags |= PSX_PRESENTATION_RAW_TEXTURE;
        m.texpage = valid_texpage(b->e1);
        m.clut_x = (uint16_t)((clut & 0x3F) * 16);
        m.clut_y = (uint16_t)((clut >> 6) & 0x1FF);
        psx_uv_rect_limits(u0, v0, u1, v1, lim);
        psx_uv_rect_mirror_offset(&u0, &v0, &u1, &v1);
    } else {
        m.filter = 0;
    }
    if (semi) m.semi = (int16_t)((b->e1 >> 5) & 3);
    for (unsigned j = 0; j < 4; ++j) m.uv_limits[j] = (uint16_t)clampi(lim[j], 0, 255);
    const uint32_t mat = push_material(b, &m);
    PsxPresentationDrawVertex q[4];
    memset(q, 0, sizeof q);
    const double qx[4] = { x, x + rw, x, x + rw }, qy[4] = { y, y, y + rh, y + rh };
    const int qu[4] = { u0, u1, u0, u1 }, qv[4] = { v0, v0, v1, v1 };
    for (unsigned j = 0; j < 4; ++j) {
        q[j].x = qx[j]; q[j].y = qy[j]; q[j].reciprocal_z = 1;
        q[j].uv[0] = (float)qu[j]; q[j].uv[1] = (float)qv[j];
        color_of(command & 0xFFFFFFu, q[j].color);
    }
    const PsxPresentationDrawVertex t0[3] = { q[0], q[1], q[2] }, t1[3] = { q[1], q[2], q[3] };
    return push_triangle(b, mat, PSX_PRESENTATION_AFFINE_UV, t0) &&
           push_triangle(b, mat, PSX_PRESENTATION_AFFINE_UV, t1);
}

/* The panorama at the blended scroll, laid out as FUN_8004A0DC lays it out:
 * 11 x 9 tiles, columns wrapping at 20, rows above and below the 8-row map
 * filled with two plain tiles. */
static int emit_sky(Builder *b, uint32_t s) {
    const FiSky *sky = &b->newer->skies[s];
    const double cf = floor(b->sky_x[s] / 32.0), rf = floor(b->sky_y[s] / 32.0);
    const double sub_x = b->sky_x[s] - 32.0 * cf, sub_y = b->sky_y[s] - 32.0 * rf;
    int c0 = (int)cf % 20;
    if (c0 < 0) c0 += 20;
    for (int j = 0; j < 9; ++j) {
        const int row = sky->base + (int)rf * 20 + 20 * j;
        for (int i = 0; i < 11; ++i) {
            int col = c0 + i, u = 0, v = 0;
            uint16_t clut;
            if (col > 19) col -= 20;
            if (row < 0) {
                clut = sky->clut[0];
            } else if (row < 0x8D) {
                const int at = (row + col) * 3;
                if (at + 2 >= FI_SKY_MAP) return 0;
                u = sky->map[at];
                v = sky->map[at + 1];
                clut = (uint16_t)(sky->map[at + 2] + 0x7BC0);
            } else {
                u = 0x20;
                clut = sky->clut[1];
            }
            if (!emit_sprite(b, 32.0 * i - sub_x + b->ofs_x, 32.0 * j - sub_y + b->ofs_y,
                             sky->command, u, v, clut, 32, 32)) return 0;
        }
    }
    return 1;
}

static int emit_packet(Builder *b, const FiFrame *src, const FiPacket *p) {
    const uint32_t *w = src->words + p->word;
    const int newer = src == b->newer;
    if (newer && p->sky <= -2 && b->sky_regen[-2 - p->sky]) return 1;   /* rebuilt */
    double pxs[4], pys[4], pzs[4];
    int projected = 0, billboard = 0;
    if (newer && p->face >= 0) {
        const FiFace *face = &src->faces[p->face];
        projected = face_positions(b, face, w, pxs, pys, pzs);
        billboard = face->kind == FI_FACE_BILLBOARD;
        if (projected == 1) {
            if (face->kind == FI_FACE_DYNAMIC) b->out->dynamic++;
            else if (billboard) b->out->billboard++;
            else if (b->plans[face->call].mode == CALL_POSE) b->out->pose++;
            else b->out->lerp++;
        } else {
            if (!projected) b->out->near_refused++;
            b->out->none++;
        }
    } else {
        b->out->none++;
    }
    for (unsigned i = 0; i < p->nwords;) {
        const unsigned n = command_words(w + i, p->nwords - i);
        if (!n || n == 0xFFFF) return 0;
        const uint32_t *c = w + i;
        const uint32_t op = c[0] >> 24;
        if (op == 0xE1) b->e1 = c[0] & 0x3FFFu;
        else if (op == 0xE2) b->e2 = c[0] & 0xFFFFFu;
        else if (op == 0xE3) {
            b->clip[0] = clampi((int)(c[0] & 0x3FF) + b->shift_x, 0, 1023);
            b->clip[1] = clampi((int)((c[0] >> 10) & 0x1FF) + b->shift_y, 0, 511);
        } else if (op == 0xE4) {
            b->clip[2] = clampi((int)(c[0] & 0x3FF) + b->shift_x, 0, 1023);
            b->clip[3] = clampi((int)((c[0] >> 10) & 0x1FF) + b->shift_y, 0, 511);
        } else if (op == 0xE5) {
            b->ofs_x = sext11(c[0] & 0x7FF) + b->shift_x;
            b->ofs_y = sext11((c[0] >> 11) & 0x7FF) + b->shift_y;
        } else if (op == 0xE6) {
            b->mask_set = (c[0] & 1) != 0;
            b->mask_check = (c[0] & 2) != 0;
        } else if (op == 0x02) {
            const int x = (int)(c[1] & 0x3F0) + b->shift_x;
            const int y = (int)((c[1] >> 16) & 0x1FF) + b->shift_y;
            const int fw = (int)(((c[2] & 0x3FF) + 0xF) & ~0xFu);
            const int fh = (int)((c[2] >> 16) & 0x1FF);
            if (!emit_fill(b, x, y, fw, fh, c[0] & 0xFFFFFFu)) return 0;
        } else if (op >= 0x20 && op < 0x40) {
            const unsigned count = (op & 0x08) ? 4 : 3, tex = (op & 0x04) != 0,
                           gouraud = (op & 0x10) != 0, semi = (op & 0x02) != 0,
                           raw = tex && (op & 0x01);
            /* Billboards face the screen: their texture is affine. */
            const int persp = projected && !billboard && b->params->perspective;
            double xs[4], ys[4];
            int us[4] = { 0 }, vs[4] = { 0 };
            uint32_t colors[4];
            uint16_t clut = 0, tp = 0;
            unsigned k = 1;
            for (unsigned v = 0; v < count; ++v) {
                colors[v] = (v && gouraud) ? c[k++] & 0xFFFFFFu : c[0] & 0xFFFFFFu;
                if (projected) {
                    xs[v] = pxs[v] + b->ofs_x;
                    ys[v] = pys[v] + b->ofs_y;
                } else {
                    xs[v] = sext11(c[k] & 0x7FF) + b->ofs_x;
                    ys[v] = sext11((c[k] >> 16) & 0x7FF) + b->ofs_y;
                }
                ++k;
                if (tex) {
                    us[v] = (int)(c[k] & 0xFF);
                    vs[v] = (int)((c[k] >> 8) & 0xFF);
                    if (v == 0) clut = (uint16_t)(c[k] >> 16);
                    if (v == 1) tp = (uint16_t)(c[k] >> 16);
                    ++k;
                }
            }
            PsxPresentationMaterial m;
            base_material(b, &m);
            if (tex) {
                b->e1 = (b->e1 & ~0x1FFu) | (tp & 0x1FFu);
                m.flags |= PSX_PRESENTATION_TEXTURED;
                if (raw) m.flags |= PSX_PRESENTATION_RAW_TEXTURE;
                m.texpage = valid_texpage(tp);
                m.clut_x = (uint16_t)((clut & 0x3F) * 16);
                m.clut_y = (uint16_t)((clut >> 6) & 0x1FF);
                if (semi) m.semi = (int16_t)((tp >> 5) & 3);
            } else {
                m.filter = 0;
                if (semi) m.semi = (int16_t)((b->e1 >> 5) & 3);
            }
            if ((b->e1 & 0x200) && (gouraud || (tex && !raw)))
                m.flags |= PSX_PRESENTATION_DITHER;
            const unsigned tris = count == 4 ? 2 : 1;
            for (unsigned t = 0; t < tris; ++t) {
                const unsigned idx[3] = { t, t + 1, t + 2 };
                int ix[3], iy[3], tu[3], tv[3], lim[4] = { 0, 0, 255, 255 };
                for (unsigned j = 0; j < 3; ++j) {
                    ix[j] = (int)lround(xs[idx[j]]);
                    iy[j] = (int)lround(ys[idx[j]]);
                    tu[j] = us[idx[j]];
                    tv[j] = vs[idx[j]];
                }
                if (tex) psx_uv_tri_center_sample(ix, iy, tu, tv, persp, lim);
                PsxPresentationMaterial mt = m;
                for (unsigned j = 0; j < 4; ++j) mt.uv_limits[j] = (uint16_t)clampi(lim[j], 0, 255);
                const uint32_t mat = push_material(b, &mt);
                PsxPresentationDrawVertex dv[3];
                memset(dv, 0, sizeof dv);
                double qmax = 0;
                if (persp)
                    for (unsigned j = 0; j < 3; ++j)
                        if (1.0 / pzs[idx[j]] > qmax) qmax = 1.0 / pzs[idx[j]];
                for (unsigned j = 0; j < 3; ++j) {
                    /* Moved vertices keep their sub-pixel positions (the
                     * native image uses PGXP's); the rest stay on the native
                     * grid. */
                    dv[j].x = projected ? xs[idx[j]] : ix[j];
                    dv[j].y = projected ? ys[idx[j]] : iy[j];
                    dv[j].reciprocal_z = persp ? (1.0 / pzs[idx[j]]) / qmax : 1.0;
                    dv[j].uv[0] = (float)tu[j];
                    dv[j].uv[1] = (float)tv[j];
                    color_of(colors[idx[j]], dv[j].color);
                }
                if (!push_triangle(b, mat, persp ? 0u : PSX_PRESENTATION_AFFINE_UV, dv))
                    return 0;
            }
        } else if (op >= 0x40 && op < 0x60) {
            const unsigned gouraud = (op & 0x10) != 0, semi = (op & 0x02) != 0;
            const unsigned end = n - ((op & 0x08) ? 1 : 0);
            double px = 0, py = 0;
            uint32_t pc = 0;
            unsigned k = 1, v = 0;
            PsxPresentationMaterial m;
            base_material(b, &m);
            m.filter = 0;
            if (semi) m.semi = (int16_t)((b->e1 >> 5) & 3);
            if ((b->e1 & 0x200) && gouraud) m.flags |= PSX_PRESENTATION_DITHER;
            const uint32_t mat = push_material(b, &m);
            while (k < end) {
                uint32_t color = c[0] & 0xFFFFFFu;
                if (v && gouraud) { color = c[k++] & 0xFFFFFFu; if (k >= end) break; }
                const double x = sext11(c[k] & 0x7FF) + b->ofs_x;
                const double y = sext11((c[k] >> 16) & 0x7FF) + b->ofs_y;
                if (v) {
                    const int horizontal = fabs(x - px) >= fabs(y - py);
                    const double ex = horizontal ? 0 : 1, ey = horizontal ? 1 : 0;
                    PsxPresentationDrawVertex q[4];
                    memset(q, 0, sizeof q);
                    const double qx[4] = { px, x, px + ex, x + ex }, qy[4] = { py, y, py + ey, y + ey };
                    const uint32_t qc[4] = { pc, color, pc, color };
                    for (unsigned j = 0; j < 4; ++j) {
                        q[j].x = qx[j]; q[j].y = qy[j]; q[j].reciprocal_z = 1;
                        color_of(qc[j], q[j].color);
                    }
                    const PsxPresentationDrawVertex t0[3] = { q[0], q[1], q[2] },
                                                    t1[3] = { q[1], q[2], q[3] };
                    if (!push_triangle(b, mat, PSX_PRESENTATION_AFFINE_UV, t0) ||
                        !push_triangle(b, mat, PSX_PRESENTATION_AFFINE_UV, t1)) return 0;
                }
                px = x; py = y; pc = color;
                ++k; ++v;
            }
        } else if (op >= 0x60 && op < 0x80) {
            const unsigned size = (op >> 3) & 3, tex = (op & 0x04) != 0;
            const double x = sext11(c[1] & 0x7FF) + b->ofs_x;
            const double y = sext11((c[1] >> 16) & 0x7FF) + b->ofs_y;
            unsigned k = 2;
            int u0 = 0, v0 = 0;
            uint16_t clut = 0;
            if (tex) {
                u0 = (int)(c[k] & 0xFF);
                v0 = (int)((c[k] >> 8) & 0xFF);
                clut = (uint16_t)(c[k] >> 16);
                ++k;
            }
            int rw, rh;
            if (size == 0) { rw = (int)(c[k] & 0x3FF); rh = (int)((c[k] >> 16) & 0x1FF); }
            else if (size == 1) rw = rh = 1;
            else if (size == 2) rw = rh = 8;
            else rw = rh = 16;
            if (!emit_sprite(b, x, y, c[0], u0, v0, clut, rw, rh)) return 0;
        }
        i += n;
    }
    if (newer && p->sky >= 0 && b->sky_regen[p->sky]) {
        b->out->sky++;
        if (!emit_sky(b, (uint32_t)p->sky)) return 0;
    }
    return 1;
}

/* Decide, per newer sky, whether its tiles are rebuilt at a blended scroll. */
static void plan_skies(Builder *b) {
    for (uint32_t s = 0; s < b->newer->nskies && s < FI_MAX_SKIES; ++s) {
        const FiSky *n = &b->newer->skies[s];
        b->sky_regen[s] = 0;
        for (uint32_t o = 0; o < b->older->nskies; ++o) {
            const FiSky *old = &b->older->skies[o];
            if (old->key != n->key || old->base != n->base) continue;
            double dx = (double)(n->scroll_x - old->scroll_x);
            if (dx > 320) dx -= 640;
            if (dx <= -320) dx += 640;
            const double dy = (double)(n->scroll_y - old->scroll_y);
            /* A turn of more than a quarter of the panorama is a cut. */
            if (fabs(dx) > 160 || fabs(dy) > 120) break;
            double x = old->scroll_x + dx * b->f;
            x = fmod(x, 640.0);
            if (x < 0) x += 640.0;
            b->sky_x[s] = x;
            b->sky_y[s] = old->scroll_y + dy * b->f;
            b->sky_regen[s] = 1;
            break;
        }
    }
}

int fi_pair_ok(const FiFrame *older, const FiFrame *newer) {
    return older && newer && !older->refuse && !newer->refuse &&
           newer->seq == older->seq + 1 && older->buffer != newer->buffer &&
           older->draw_x >= 0 && newer->draw_x >= 0;
}

int fi_build(const FiFrame *older, const FiFrame *newer, double f,
             const FiBuildParams *params, FiOutput *out) {
    if (!fi_pair_ok(older, newer) || !out || !out->triangles || !out->materials) return 0;
    if (!(f >= 0.0)) f = 0.0;
    if (f > 1.0) f = 1.0;
    static CallPlan plans[FI_MAX_CALLS];
    Builder b;
    memset(&b, 0, sizeof b);
    b.older = older; b.newer = newer; b.params = params; b.out = out; b.f = f;
    b.plans = plans;
    /* The newer list draws into the other buffer; draw it where the older
     * (displayed) one is. */
    b.shift_x = params->display_x - newer->draw_x;
    b.shift_y = params->display_y - newer->draw_y;
    b.clip[0] = params->display_x; b.clip[1] = params->display_y;
    b.clip[2] = 1023; b.clip[3] = 511;
    b.ofs_x = params->display_x; b.ofs_y = params->display_y;
    out->triangle_count = out->material_count = 0;
    out->pose = out->lerp = out->none = out->near_refused = 0;
    out->dynamic = out->billboard = out->sky = 0;
    out->calls_pose = out->calls_lerp = out->calls_new = out->calls_cut = 0;
    for (uint32_t i = 0; i < newer->ncalls; ++i) {
        const int32_t o = call_find(older, newer->calls[i].key);
        CallPlan *plan = &plans[i];
        plan->old = o;
        if (o < 0) { plan->mode = CALL_NEW; out->calls_new++; continue; }
        plan_call(&older->calls[o], &newer->calls[i], f, params, plan);
        if (plan->mode == CALL_POSE) out->calls_pose++;
        else if (plan->mode == CALL_LERP) out->calls_lerp++;
        else { plan->mode = CALL_NEW; out->calls_cut++; }
    }
    plan_skies(&b);
    const uint32_t split = newer->overlay < newer->npackets ? newer->overlay : newer->npackets;
    for (uint32_t i = 0; i < split; ++i)
        if (!emit_packet(&b, newer, &newer->packets[i])) return 0;
    if (f < 1.0 && older->overlay <= older->npackets) {
        /* The HUD changes when the native image does: until the newer image
         * is due, draw the displayed frame's own overlay list. */
        b.shift_x = params->display_x - older->draw_x;
        b.shift_y = params->display_y - older->draw_y;
        for (uint32_t i = older->overlay; i < older->npackets; ++i)
            if (!emit_packet(&b, older, &older->packets[i])) return 0;
        return 1;
    }
    for (uint32_t i = split; i < newer->npackets; ++i)
        if (!emit_packet(&b, newer, &newer->packets[i])) return 0;
    return 1;
}
