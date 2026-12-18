/*
 * The Dreamcast renderer (dc_render.h). Per frame and per set: each group
 * whose bounding box is in view has its strips transformed on the CPU,
 * runs of on-screen triangles sent as PVR strips, triangles across the
 * near plane clipped one by one. Opaque strips go to the OP list,
 * alpha-tested ones to PT, blended ones to TR (the PVR sorts those per
 * pixel); the frame's sets are queued and each list drawn once.
 */
#include "dc_render.h"
#include "dcm.h"

#include <dc/pvr.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define NEAR_CLIP 0.2f
#define FAR_CLIP 4000.0f /* metres: groups wholly beyond are skipped */

enum { PASS_OP, PASS_PT, PASS_TR, PASSES };
#define HDR_VARIANTS 4

typedef struct {
    pvr_ptr_t vram;      /* NULL: not in VRAM, the tint stands in */
    uint32_t tint;
    uint16_t w, h;
    uint8_t mip, nvar;
    uint32_t mode2_size, mode3; /* the .dt's size bits and format word */
    struct {
        uint16_t key;    /* pass | src << 2 | dst << 5, + 1 */
        pvr_poly_hdr_t hdr;
    } var[HDR_VARIANTS]; /* compiled headers, made on first use */
} dc_tex;

typedef struct {
    dcm_set n;
    uint8_t *pass; /* per group: 1 << PASS_* of its strips */
    dcm_group *g;
    dcm_strip *s;
    dcm_vert *v;
} dc_set;

struct dc_course {
    int ntex;
    dc_tex *tex;
    dc_set set[DCM_SETS];
};

static dc_tex untextured; /* the headers of strips without a texture */

int dc_render_init(void)
{
    pvr_init_params_t params = {
        .opb_sizes = {PVR_BINSIZE_32, PVR_BINSIZE_0, PVR_BINSIZE_16, PVR_BINSIZE_0, PVR_BINSIZE_16},
        .vertex_buf_size = 1024 * 1024,
        .dma_enabled = 0,
        .fsaa_enabled = 0,
        .autosort_disabled = 0,
        .opb_overflow_count = 3,
    };
    if (pvr_init(&params))
        return 1;
    pvr_set_bg_color(0.45f, 0.6f, 0.8f);
    return 0;
}

/* ---- passes and headers ---------------------------------------------------- */

enum { PASS_NONE = 7 }; /* not drawn: blends by the frame's alpha */
static int strip_pass(const dcm_strip *s)
{
    if (s->flags & DCM_STRIP_DEST_ALPHA)
        return PASS_NONE;
    return s->flags & DCM_STRIP_BLEND ? PASS_TR : s->flags & DCM_STRIP_ALPHA_TEST ? PASS_PT : PASS_OP;
}

/* One colour's factor k + m * alpha as a PVR blend factor (1 + a, which
   the PVR cannot do, as one; -a, a subtraction, as zero). */
static int blend_factor(int k, int m)
{
    return m > 0 ? (k ? PVR_BLEND_ONE : PVR_BLEND_SRCALPHA)
           : m < 0 ? (k ? PVR_BLEND_INVSRCALPHA : PVR_BLEND_ZERO)
                   : (k ? PVR_BLEND_ONE : PVR_BLEND_ZERO);
}

/* GS ALPHA (A, B, C, D: 2 bits each from bit 0; A, B, D pick Cs, Cd or 0,
   C picks As, Ad or FIX): out = (A - B) * C + D, with C as the source
   alpha here (FIX is put in the vertex alpha; Ad, which the 16-bit frame
   does not keep, read as As). */
static void gs_blend(uint8_t alpha, int *src, int *dst)
{
    int a = alpha & 3, b = alpha >> 2 & 3, d = alpha >> 6 & 3;
    *src = blend_factor(d == 0, (a == 0) - (b == 0));
    *dst = blend_factor(d == 1, (a == 1) - (b == 1));
}

static const pvr_poly_hdr_t *strip_header(dc_tex *t, int pass, int src, int dst)
{
    uint16_t key = (uint16_t)((pass | src << 2 | dst << 5) + 1);
    for (int i = 0; i < t->nvar; i++)
        if (t->var[i].key == key)
            return &t->var[i].hdr;
    int slot = t->nvar < HDR_VARIANTS ? t->nvar++ : 0;
    static const int lists[PASSES] = {PVR_LIST_OP_POLY, PVR_LIST_PT_POLY, PVR_LIST_TR_POLY};
    pvr_poly_cxt_t cxt;
    if (t->vram) {
        pvr_poly_cxt_txr(&cxt, lists[pass], PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED, t->w, t->h,
                         t->vram, PVR_FILTER_BILINEAR);
        if (t->mip) {
            cxt.txr.mipmap = PVR_MIPMAP_ENABLE;
            cxt.txr.mipmap_bias = PVR_MIPBIAS_NORMAL;
        }
        if (pass != PASS_OP) {
            cxt.txr.alpha = PVR_TXRALPHA_ENABLE;
            cxt.txr.env = PVR_TXRENV_MODULATEALPHA;
        }
    } else
        pvr_poly_cxt_col(&cxt, lists[pass]);
    cxt.gen.culling = PVR_CULLING_NONE;
    /* layers lie on the surfaces they decorate: equal depth passes */
    cxt.depth.comparison = PVR_DEPTHCMP_GEQUAL;
    if (pass == PASS_TR) {
        cxt.gen.alpha = PVR_ALPHA_ENABLE;
        cxt.blend.src = src;
        cxt.blend.dst = dst;
    }
    pvr_poly_hdr_t *h = &t->var[slot].hdr;
    pvr_poly_compile(h, &cxt);
    if (t->vram) {
        h->mode2 = (h->mode2 & ~0x3Fu) | t->mode2_size;
        h->mode3 = t->mode3;
    }
    t->var[slot].key = key;
    return h;
}

/* ---- loading -------------------------------------------------------------- */

static int read_all(FILE *f, void *p, size_t n)
{
    return !n || fread(p, 1, n, f) == n;
}

void dc_course_free(dc_course *c)
{
    if (!c)
        return;
    for (int i = 0; i < c->ntex; i++)
        if (c->tex[i].vram)
            pvr_mem_free(c->tex[i].vram);
    free(c->tex);
    for (int s = 0; s < DCM_SETS; s++) {
        free(c->set[s].pass);
        free(c->set[s].g);
        free(c->set[s].s);
        free(c->set[s].v);
    }
    free(c);
}

dc_course *dc_course_load(const char *path)
{
    FILE *f = fopen(path, "rb");
    dc_course *c = f ? calloc(1, sizeof *c) : NULL;
    dcm_header h;
    if (!c || !read_all(f, &h, sizeof h) || h.magic != DCM_MAGIC || h.ntex > 65535)
        goto fail;
    c->ntex = (int)h.ntex;
    c->tex = calloc(h.ntex + 1, sizeof *c->tex);
    uint8_t *dt = NULL;
    size_t dt_cap = 0;
    if (!c->tex)
        goto fail;
    for (int i = 0; i < c->ntex; i++) {
        dcm_texture t;
        if (!read_all(f, &t, sizeof t) || t.size < 64 || t.size > 512 * 1024)
            goto fail_dt;
        if (t.size > dt_cap) {
            uint8_t *grown = realloc(dt, t.size);
            if (!grown)
                goto fail_dt;
            dt = grown;
            dt_cap = t.size;
        }
        if (!read_all(f, dt, t.size) || memcmp(dt, "DcTx", 4))
            goto fail_dt;
        /* pvrtex's .dt header (file_dctex.h): +8 header size in 32-byte
           units - 1, +10 codebook entries - 1, +16 the PVR's texture word */
        uint32_t chunk, pvr_type;
        memcpy(&chunk, dt + 4, 4);
        memcpy(&pvr_type, dt + 16, 4);
        size_t head = ((size_t)dt[9] + 1) * 32;
        size_t bytes = (chunk <= t.size ? chunk : t.size) - head;
        int vq = (pvr_type >> 30) & 1, mip = (int32_t)pvr_type < 0;
        dc_tex *x = &c->tex[i];
        x->tint = t.tint;
        /* keep some VRAM back for the frame's vertices to grow into */
        if (head >= t.size || pvr_mem_available() <= bytes + 256 * 1024 ||
            !(x->vram = pvr_mem_malloc(bytes)))
            continue;
        pvr_txr_load(dt + head, x->vram, bytes);
        /* size and format from the .dt (fDtSetTAParameters); a VQ codebook
           smaller than 256 entries starts the texture early */
        uintptr_t addr = (uintptr_t)x->vram;
        if (vq)
            addr = addr - 2048 + ((size_t)dt[10] + 1) * 8;
        x->w = t.w;
        x->h = t.h;
        x->mip = (uint8_t)mip;
        x->mode2_size = pvr_type & 0x3Fu;
        x->mode3 = (pvr_type & 0xFC000000u) | (0x1ffffffu & (uint32_t)(addr >> 3));
    }
    free(dt);
    for (int s = 0; s < DCM_SETS; s++) {
        dc_set *d = &c->set[s];
        if (!read_all(f, &d->n, sizeof d->n))
            goto fail;
        d->g = malloc(sizeof *d->g * d->n.ngroups + 1);
        d->s = malloc(sizeof *d->s * d->n.nstrips + 1);
        d->v = malloc(sizeof *d->v * d->n.nverts + 1);
        d->pass = calloc(d->n.ngroups + 1, 1);
        if (!d->g || !d->s || !d->v || !d->pass ||
            !read_all(f, d->g, sizeof *d->g * d->n.ngroups) ||
            !read_all(f, d->s, sizeof *d->s * d->n.nstrips) ||
            !read_all(f, d->v, sizeof *d->v * d->n.nverts))
            goto fail;
        for (unsigned gi = 0; gi < d->n.ngroups; gi++)
            for (unsigned si = 0; si < d->g[gi].nstrips; si++)
                d->pass[gi] |= (uint8_t)(1u << strip_pass(&d->s[d->g[gi].first_strip + si]) & 7u);
    }
    fclose(f);
    return c;
fail_dt:
    free(dt);
fail:
    if (f)
        fclose(f);
    dc_course_free(c);
    return NULL;
}

/* ---- drawing -------------------------------------------------------------- */

typedef struct {
    float x, y, z, u, v;
    uint32_t argb;
    uint32_t oc; /* outcodes: 1 left, 2 right, 4 top, 8 bottom, 16 near, 32 guard band */
} cv;

static float depth_scale, focal;
static dc_stats *st;
static const pvr_poly_hdr_t *last_hdr;

#define BATCH 64
static pvr_vertex_t batch[BATCH];
static int nbatch;

static void flush(void)
{
    if (nbatch)
        pvr_prim(batch, (size_t)nbatch * sizeof *batch);
    nbatch = 0;
}

static void header(const pvr_poly_hdr_t *h)
{
    if (h == last_hdr)
        return;
    flush();
    pvr_prim(h, sizeof *h);
    last_hdr = h;
}

static void emit(const cv *c, int eol)
{
    pvr_vertex_t *o = &batch[nbatch++];
    float iz = 1.0f / c->z;
    o->flags = eol ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
    o->x = 320.0f + focal * c->x * iz;
    o->y = 240.0f - focal * c->y * iz;
    o->z = iz * depth_scale;
    o->u = c->u;
    o->v = c->v;
    o->argb = c->argb;
    o->oargb = 0;
    st->verts++;
    if (nbatch == BATCH)
        flush();
}

static cv lerp(const cv *a, const cv *b)
{
    float t = (NEAR_CLIP - a->z) / (b->z - a->z);
    cv o = {a->x + (b->x - a->x) * t, a->y + (b->y - a->y) * t, NEAR_CLIP,
            a->u + (b->u - a->u) * t, a->v + (b->v - a->v) * t, t < 0.5f ? a->argb : b->argb, 0};
    return o;
}

/* A triangle clipped against the near plane, as a 3 or 4 vertex strip. */
static void triangle(const cv *in)
{
    cv poly[4];
    int n = 0;
    for (int i = 0; i < 3; i++) {
        const cv *a = &in[i], *b = &in[(i + 1) % 3];
        if (a->z >= NEAR_CLIP)
            poly[n++] = *a;
        if ((a->z >= NEAR_CLIP) != (b->z >= NEAR_CLIP))
            poly[n++] = lerp(a, b);
    }
    if (n < 3)
        return;
    emit(&poly[0], 0);
    emit(&poly[1], 0);
    if (n == 4) {
        emit(&poly[3], 0);
        emit(&poly[2], 1);
    } else {
        emit(&poly[2], 1);
    }
}

/* in view: not all eight corners past one plane of the frustum */
static int box_visible(const dcm_group *g, const float m[12])
{
    uint32_t all = 0x7f;
    for (int c = 0; c < 8; c++) {
        float p[3] = {c & 1 ? g->hi[0] : g->lo[0], c & 2 ? g->hi[1] : g->lo[1],
                      c & 4 ? g->hi[2] : g->lo[2]};
        float x = m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3];
        float y = m[4] * p[0] + m[5] * p[1] + m[6] * p[2] + m[7];
        float z = m[8] * p[0] + m[9] * p[1] + m[10] * p[2] + m[11];
        float sx = focal * x, sy = focal * y;
        all &= (uint32_t)((sx < -320 * z) | (sx > 320 * z) << 1 | (sy > 240 * z) << 2 |
                          (sy < -240 * z) << 3 | (z < NEAR_CLIP) << 4 | (z > FAR_CLIP) << 6);
    }
    return !all;
}

static void draw_set(const dc_course *c, const dc_set *d, const float m[12], int pass)
{
    static cv *buf;
    static unsigned cap;
    for (unsigned gi = 0; gi < d->n.ngroups; gi++) {
        const dcm_group *g = &d->g[gi];
        if (!(d->pass[gi] & 1u << pass) || !box_visible(g, m))
            continue;
        st->groups += pass == PASS_OP;
        if (g->nverts > cap) {
            cv *nb = realloc(buf, sizeof *buf * g->nverts);
            if (!nb)
                return;
            buf = nb;
            cap = g->nverts;
        }
        /* the group's vertices into camera space, once each */
        const dcm_vert *v = d->v + g->first_vert;
        for (unsigned i = 0; i < g->nverts; i++) {
            cv *o = &buf[i];
            o->x = m[0] * v[i].x + m[1] * v[i].y + m[2] * v[i].z + m[3];
            o->y = m[4] * v[i].x + m[5] * v[i].y + m[6] * v[i].z + m[7];
            o->z = m[8] * v[i].x + m[9] * v[i].y + m[10] * v[i].z + m[11];
            o->u = v[i].u;
            o->v = v[i].v;
            o->argb = v[i].argb;
            float sx = focal * o->x, sy = focal * o->y, z = o->z;
            o->oc = (uint32_t)((sx < -320 * z) | (sx > 320 * z) << 1 | (sy > 240 * z) << 2 |
                               (sy < -240 * z) << 3 | (z < NEAR_CLIP) << 4 |
                               (fabsf(sx) > 4096 * z || fabsf(sy) > 4096 * z) << 5);
        }
        cv *sv = buf;
        for (unsigned si = 0; si < g->nstrips; si++) {
            const dcm_strip *s = &d->s[g->first_strip + si];
            int n = s->len;
            if (strip_pass(s) != pass) {
                sv += n;
                continue;
            }
            dc_tex *t = s->tex >= 0 && s->tex < c->ntex ? &c->tex[s->tex] : NULL;
            if (t && !t->vram) /* not in VRAM: its average colour, modulated */
                for (int j = 0; j < n; j++) {
                    uint32_t a = sv[j].argb, b = t->tint;
                    sv[j].argb = (a & 0xff000000u) |
                                 ((a >> 16 & 255) * (b >> 16 & 255) / 255) << 16 |
                                 ((a >> 8 & 255) * (b >> 8 & 255) / 255) << 8 |
                                 (a & 255) * (b & 255) / 255;
                }
            int src = PVR_BLEND_SRCALPHA, dst = PVR_BLEND_INVSRCALPHA;
            if (pass == PASS_TR) {
                gs_blend(s->blend, &src, &dst);
                if ((s->blend >> 4 & 3) == 2) { /* C = FIX: the strip's alpha */
                    uint32_t a = s->fixed_alpha >= 128 ? 255u : (uint32_t)s->fixed_alpha * 2u;
                    for (int j = 0; j < n; j++)
                        sv[j].argb = (sv[j].argb & 0xffffffu) | a << 24;
                }
            }
            header(strip_header(t && t->vram ? t : &untextured, pass, src, dst));
            for (int j = 0; j + 2 < n;) {
                uint32_t and3 = sv[j].oc & sv[j + 1].oc & sv[j + 2].oc,
                         or3 = sv[j].oc | sv[j + 1].oc | sv[j + 2].oc;
                if (and3 & 15) {
                    j++;
                    continue;
                }
                if (or3 & 48) {
                    triangle(&sv[j]);
                    j++;
                    continue;
                }
                int k = j;
                while (k + 3 < n && !(sv[k + 1].oc & sv[k + 2].oc & sv[k + 3].oc & 15) &&
                       !((sv[k + 1].oc | sv[k + 2].oc | sv[k + 3].oc) & 48))
                    k++;
                int count = k - j + 3;
                st->strips++;
                for (int i = 0; i < count; i++)
                    emit(&sv[j + i], i == count - 1);
                j = k + 1;
            }
            sv += n;
        }
    }
}

static float cam_m[12], sky_m[12];
static dc_cam cur_cam;

/* The frame's sets, drawn once per list by dc_render_end. */
typedef struct {
    const dc_course *c;
    const dc_set *d;
    float m[12], depth_scale;
} queued;
static queued queue[64];
static int nqueue;

static void enqueue(const dc_course *c, const dc_set *d, const float m[12], float scale)
{
    if (nqueue == (int)(sizeof queue / sizeof queue[0]) || !d->n.ngroups)
        return;
    queued *q = &queue[nqueue++];
    q->c = c;
    q->d = d;
    memcpy(q->m, m, sizeof q->m);
    q->depth_scale = scale;
}

void dc_render_begin(const dc_cam *cam, dc_stats *stats)
{
    static dc_stats dummy;
    st = stats ? stats : &dummy;
    memset(st, 0, sizeof *st);
    focal = cam->focal;
    cur_cam = *cam;
    /* world -> camera rows; the sky is centred on the eye */
    for (int k = 0; k < 3; k++) {
        const float *a = k == 0 ? cam->r : k == 1 ? cam->u : cam->f;
        for (int j = 0; j < 3; j++)
            cam_m[k * 4 + j] = sky_m[k * 4 + j] = a[j];
        cam_m[k * 4 + 3] = -(a[0] * cam->eye[0] + a[1] * cam->eye[1] + a[2] * cam->eye[2]);
        sky_m[k * 4 + 3] = 0;
    }
    nqueue = 0;
}

void dc_render_course(const dc_course *c)
{
    if (!c)
        return;
    for (int i = 0; i < c->ntex; i++)
        st->tex_missing += !c->tex[i].vram;
    /* the sky dome (40 m) behind everything, then the rest with its depth
       scaled up past it (the GL renderer clears depth) */
    enqueue(c, &c->set[DCM_SKY], sky_m, 1.0f);
    enqueue(c, &c->set[DCM_FAR], cam_m, 256.0f);
    enqueue(c, &c->set[DCM_WORLD], cam_m, 256.0f);
}

void dc_render_model(const dc_course *mdl, const float pos[3], const float rot[9])
{
    if (!mdl)
        return;
    /* camera = A (rot p + pos - eye): rows A rot, translation A (pos - eye) */
    float m[12], d[3] = {pos[0] - cur_cam.eye[0], pos[1] - cur_cam.eye[1], pos[2] - cur_cam.eye[2]};
    for (int k = 0; k < 3; k++) {
        const float *a = &cam_m[k * 4];
        for (int j = 0; j < 3; j++)
            m[k * 4 + j] = a[0] * rot[j] + a[1] * rot[3 + j] + a[2] * rot[6 + j];
        m[k * 4 + 3] = a[0] * d[0] + a[1] * d[1] + a[2] * d[2];
    }
    enqueue(mdl, &mdl->set[DCM_WORLD], m, 256.0f);
}

void dc_render_end(void)
{
    static const int lists[PASSES] = {PVR_LIST_OP_POLY, PVR_LIST_PT_POLY, PVR_LIST_TR_POLY};
    pvr_wait_ready();
    pvr_scene_begin();
    for (int pass = 0; pass < PASSES; pass++) {
        pvr_list_begin(lists[pass]);
        last_hdr = NULL;
        for (int i = 0; i < nqueue; i++) {
            depth_scale = queue[i].depth_scale;
            draw_set(queue[i].c, queue[i].d, queue[i].m, pass);
        }
        flush();
        pvr_list_finish();
    }
    pvr_scene_finish();
}

void dc_chase_cam(const float pos[3], const float rot[9], dc_cam *cam)
{
    /* the car faces -z in its own frame; rot is row-major, world = rot * model */
    float fwd[3] = {-rot[2], -rot[5], -rot[8]};
    float flat = sqrtf(fwd[0] * fwd[0] + fwd[2] * fwd[2]);
    if (flat < 1e-4f)
        flat = 1;
    fwd[0] /= flat;
    fwd[2] /= flat;
    fwd[1] = 0;
    float target[3] = {pos[0], pos[1] + 1.0f, pos[2]};
    cam->eye[0] = pos[0] - fwd[0] * 6.0f;
    cam->eye[1] = pos[1] + 2.2f;
    cam->eye[2] = pos[2] - fwd[2] * 6.0f;
    float f[3] = {target[0] - cam->eye[0], target[1] - cam->eye[1], target[2] - cam->eye[2]};
    float l = sqrtf(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    for (int k = 0; k < 3; k++)
        cam->f[k] = f[k] / l;
    /* right = forward x up(0,1,0), up = right x forward */
    float r[3] = {-cam->f[2], 0, cam->f[0]};
    l = sqrtf(r[0] * r[0] + r[2] * r[2]);
    for (int k = 0; k < 3; k++)
        cam->r[k] = r[k] / l;
    cam->u[0] = cam->r[1] * cam->f[2] - cam->r[2] * cam->f[1];
    cam->u[1] = cam->r[2] * cam->f[0] - cam->r[0] * cam->f[2];
    cam->u[2] = cam->r[0] * cam->f[1] - cam->r[1] * cam->f[0];
    cam->focal = 240.0f / tanf(22.5f * 3.14159265f / 180.0f); /* 45 degrees vertical */
}
