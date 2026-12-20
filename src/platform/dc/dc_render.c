/*
 * The Dreamcast renderer (dc_render.h). Per frame and per set: each group
 * whose bounding box is in view has its strips transformed on the CPU,
 * runs of on-screen triangles sent as PVR strips, triangles across the
 * near plane clipped one by one. Opaque strips go to the OP list,
 * alpha-tested ones to PT, blended ones to TR (the PVR sorts those per
 * pixel); the frame's sets are queued and each list drawn once.
 */
#include "../sdl/race_lights.h"
#include "dc_alive.h"
#include "dc_prof.h"
#include "dc_render.h"
#include "dcm.h"
#include "course.h"
#include "race_camera.h"

#include <dc/pvr.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "dc_shapes.h"
#include "dc_sq.h"
#if defined(__sh__) && !defined(MOON_DCSIM)
#include <dc/perfctr.h>
#endif
/* the profiler's sections inside draw_set (transform, light, send): a timer
   read each per strip; 0 leaves them out */
#ifndef DRAW_SECTIONS
#define DRAW_SECTIONS 0
#endif
#define draw_push(stage) (DRAW_SECTIONS ? swp_push(stage) : (void)0)
#define draw_pop() (DRAW_SECTIONS ? swp_pop() : (void)0)
#include "race_smoke.h"

#define NEAR_CLIP 0.2f
/* the track's code each frame (draw_runs and what it calls), side by side in
   memory: together under the SH4's 8 KB code cache, none pushes another out */
#define DC_HOT __attribute__((section(".text.dc_hot")))
#define FAR_CLIP 4000.0f /* metres: groups wholly beyond are skipped */

enum { PASS_OP, PASS_PT, PASS_TR, PASSES };
#define HDR_VARIANTS 6

typedef struct {
    pvr_ptr_t vram;      /* NULL: not in VRAM, the tint stands in */
    uint32_t tint;
    uint16_t w, h;
    uint8_t mip, nvar, clamp;
    uint32_t mode2_size, mode3; /* the .dt's size bits and format word */
    /* Its texels in main RAM, for a course whose textures come and go in
       VRAM; own: the first texture of the file with the same texels, which
       holds them (and the VRAM) for all of them. */
    uint8_t *data;
    uint32_t bytes, early, hash;
    int own, used; /* used: the frame it was last drawn in, the owner's */
    struct {
        uint16_t key;    /* pass | src << 2 | dst << 5 | cull << 8, + 1 */
        pvr_poly_hdr_t hdr;
    } var[HDR_VARIANTS]; /* compiled headers, made on first use */
} dc_tex;

typedef struct {
    dcm_set n;
    uint8_t *pass; /* per group: 1 << PASS_* of its strips */
    dcm_group *g;
    dcm_strip *s;
    dcm_vert *v;
    int8_t (*nrm)[4]; /* a car's normals and materials */
    dcm_mat *mat;
    dcm_grid *grid; /* a course: packed, v NULL */
    uint32_t *colour;
    dcm_pvert **pv, **blocks; /* each group's vertices, in blocks: no one block
                                 of 8 MB is left after the menus */
    unsigned nblocks;
    dcm_strip **gs; /* a course read while driving: each group's strips (s NULL) */
    struct dc_runs *runs; /* a course's set cut into runs (draw_runs), or NULL */
} dc_set;

struct dc_course {
    int ntex, ncam, colour;
    float cam_point[DCM_CAM_POINTS][8], hub[4][3];
    dcm_light light;
    uint8_t *lamps; /* the lamp block: road and lights on the cars */
    gt4_course road;
    gt4_course_surface *surface;
    uint8_t *vision; /* Vls0 */
    gt4_course_vision sight;
    uint8_t *shown; /* this frame's world models */
    int nmodels;
    dc_shapes *shapes; /* what shows from where, NULL not known */
    dc_tex *tex;
    dc_set set[DCM_ALL_SETS];
    dcm_sheen sheen;
    pvr_ptr_t picture; /* what its road shines with, picture_w by _h; NULL none */
    int picture_w, picture_h;
    uint32_t parts; /* a car: 1 << DCM_* of the parts its world set has */
    dcm_fit fit;
    dc_course *wheel, *wing; /* fitted parts, NULL its own */
    char wheel_label[32], wing_label[32];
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

static const pvr_poly_hdr_t *last_hdr;

unsigned dc_hdr_compiles; /* headers made since the start (pvr_poly_compile) */
static DC_HOT const pvr_poly_hdr_t *strip_header(dc_tex *t, int pass, int src, int dst, int cull,
                                          int no_depth, int fog, int small, int offset)
{
    uint16_t key = (uint16_t)((pass | src << 2 | dst << 5 | cull << 8 | no_depth << 9 | fog << 10 | small << 11 | offset << 12) + 1);
    for (int i = 0; i < t->nvar; i++)
        if (t->var[i].key == key)
            return &t->var[i].hdr;
    dc_hdr_compiles++;
    int slot = t->nvar < HDR_VARIANTS ? t->nvar++ : 0;
    if (last_hdr == &t->var[slot].hdr) /* made over: it has to be sent again */
        last_hdr = NULL;
    static const int lists[PASSES] = {PVR_LIST_OP_POLY, PVR_LIST_PT_POLY, PVR_LIST_TR_POLY};
    pvr_poly_cxt_t cxt;
    if (t->vram) {
        pvr_poly_cxt_txr(&cxt, lists[pass], PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED, t->w, t->h,
                         t->vram, PVR_FILTER_BILINEAR);
        cxt.txr.uv_clamp = t->clamp == 3 ? PVR_UVCLAMP_UV
                           : t->clamp == 2 ? PVR_UVCLAMP_V
                           : t->clamp == 1 ? PVR_UVCLAMP_U : PVR_UVCLAMP_NONE;
        cxt.gen.specular = offset ? PVR_SPECULAR_ENABLE : PVR_SPECULAR_DISABLE;
        if (small)
            cxt.fmt.uv = PVR_UVFMT_16BIT;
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
    /* from the PVR's table (haze_table): an offset colour for it would be 4 of
       28 bytes a vertex in the vertex buffer */
    cxt.gen.fog_type = fog ? PVR_FOG_TABLE : PVR_FOG_DISABLE;
    cxt.gen.culling = cull ? PVR_CULLING_CW : PVR_CULLING_NONE;
    /* layers lie on the surfaces they decorate: equal depth passes */
    cxt.depth.comparison = PVR_DEPTHCMP_GEQUAL;
    if (no_depth)
        cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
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

/* The reflection map for surfaces with their paint in them: headers of their
   own, one set a list, or it would need more than HDR_VARIANTS. */
static dc_tex *painted_map(dc_tex *t, int pass)
{
    static __attribute__((aligned(32))) struct {
        dc_tex copy, *of;
    } kept[4];
    static int next;
    int at = -1;
    for (int i = pass == PASS_TR; i < 4 && at < 0; i += 2)
        if (kept[i].of == t && kept[i].copy.vram == t->vram && kept[i].copy.mode3 == t->mode3)
            at = i;
    if (at < 0) {
        at = (next++ & 1) * 2 + (pass == PASS_TR);
        kept[at].copy = *t;
        kept[at].copy.nvar = 0;
        kept[at].of = t;
        last_hdr = NULL;
    }
    return &kept[at].copy;
}

/* ---- textures in and out of VRAM ------------------------------------------- */

static dc_course *streamed; /* the course with copies of its textures */
static int frame_no;
unsigned dc_tex_swaps, dc_tex_bytes, dc_tex_fails, dc_tex_packs;
static int gaps;      /* 1: a texture found only gaps too small, 2: and had to be left out */
static int packed_at; /* the frame they were last closed up in */

static void tex_at(dc_course *c, dc_tex *o, pvr_ptr_t vram)
{
    for (int i = o->own; i < c->ntex; i++) {
        dc_tex *x = &c->tex[i];
        if (x->own != o->own)
            continue;
        x->vram = vram;
        x->nvar = 0; /* its headers name the old place */
        x->mode3 = (x->mode3 & 0xFC000000u) |
                   (0x1ffffffu & (uint32_t)(((uintptr_t)vram - x->early) >> 3));
    }
}

/* Takes the course texture longest undrawn out of VRAM; the PVR may still
   read those of the last frames. */
int dc_render_evict(void)
{
    dc_tex *oldest = NULL;
    for (int i = 0; streamed && i < streamed->ntex; i++) {
        dc_tex *x = &streamed->tex[i];
        if (x->own == i && x->vram && x->data && x->used < frame_no - 3 &&
            (!oldest || x->used < oldest->used))
            oldest = x;
    }
    if (!oldest)
        return 0;
    pvr_mem_free(oldest->vram);
    tex_at(streamed, oldest, NULL);
    return 1;
}

/* Closes the gaps between the course's textures: all out, then those of the
   last frames back in, the large ones first. Only as a frame begins; the PVR
   must be done with the frame before. */
static void close_gaps(void)
{
    dc_course *c = streamed;
    if (!c || !gaps || frame_no - packed_at < (gaps == 2 ? 10 : 60))
        return;
    gaps = 0;
    packed_at = frame_no;
    dc_tex_packs++;
    dc_pvr_wait_render();
    for (int i = 0; i < c->ntex; i++)
        if (c->tex[i].own == i && c->tex[i].vram && c->tex[i].data) {
            pvr_mem_free(c->tex[i].vram);
            tex_at(c, &c->tex[i], NULL);
        }
    for (uint32_t below = UINT32_MAX; below;) {
        uint32_t size = 0;
        for (int i = 0; i < c->ntex; i++)
            if (c->tex[i].own == i && c->tex[i].data && c->tex[i].bytes < below &&
                c->tex[i].bytes > size)
                size = c->tex[i].bytes;
        for (int i = 0; size && i < c->ntex; i++) {
            dc_tex *x = &c->tex[i];
            if (x->own != i || !x->data || x->bytes != size || x->used < frame_no - 2)
                continue;
            pvr_ptr_t at = pvr_mem_available() >= size ? pvr_mem_malloc(size) : NULL;
            if (at) {
                pvr_txr_load(x->data, at, size);
                tex_at(c, x, at);
            }
        }
        below = size;
    }
}

/* about to be drawn: 1 if it is in VRAM, put there now if need be */
static DC_HOT int tex_need(const dc_course *c, dc_tex *t)
{
    dc_tex *o = &c->tex[t->own];
    o->used = frame_no;
    if (t->vram || !o->data || c != streamed)
        return t->vram != NULL;
    for (;;) {
        pvr_ptr_t at = pvr_mem_available() >= o->bytes ? pvr_mem_malloc(o->bytes) : NULL;
        if (at) {
            SWP_VOID(SWP_TEXTURES, pvr_txr_load(o->data, at, o->bytes));
            tex_at(streamed, o, at);
            dc_prof_count[DCP_TEX_LOADS]++;
            dc_prof_count[DCP_TEX_KB] += o->bytes;
            dc_tex_swaps++;
            dc_tex_bytes += o->bytes;
            return 1;
        }
        int split = pvr_mem_available() >= o->bytes;
        if (split && !gaps)
            gaps = 1;
        if (!(dc_video_evict && dc_video_evict()) && !dc_render_evict()) {
            if (split)
                gaps = 2;
            dc_tex_fails++;
            dc_prof_count[DCP_TEX_LEFT_OUT]++;
            return 0;
        }
    }
}

/* ---- loading -------------------------------------------------------------- */

/* newlib reads 1 KB at a time, each a trip to the PC or the disc */
static FILE *open_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (f)
        setvbuf(f, NULL, _IOFBF, 32 * 1024);
    return f;
}

static int read_all(FILE *f, void *p, size_t n)
{
    return !n || fread(p, 1, n, f) == n;
}

/* The road shine's picture is drawn every other frame and kept between: each
   one stops the CPU twice while the PVR draws (19 ms at Tsukuba's grid in
   Flycast). picture_of: the course whose picture is there, NULL for none. */
static const dc_course *picture_of;
static unsigned picture_frames;

static void runs_free(struct dc_runs *r);
void dc_course_free(dc_course *c)
{
    if (c == picture_of)
        picture_of = NULL;
    if (!c)
        return;
    if (streamed == c)
        streamed = NULL, gaps = 0;
    dc_shapes_close(c->shapes); /* its thread first */
    dc_course_free(c->wheel);
    dc_course_free(c->wing);
    for (int i = 0; i < c->ntex; i++)
        if (c->tex[i].own == i) {
            if (c->tex[i].vram)
                pvr_mem_free(c->tex[i].vram);
            free(c->tex[i].data);
        }
    free(c->tex);
    gt4_course_surface_free(c->surface);
    free(c->lamps);
    free(c->vision);
    free(c->shown);
    if (c->picture)
        pvr_mem_free(c->picture);
    for (int s = 0; s < DCM_ALL_SETS; s++) {
        free(c->set[s].pass);
        free(c->set[s].g);
        free(c->set[s].s);
        free(c->set[s].v);
        free(c->set[s].nrm);
        free(c->set[s].grid);
        free(c->set[s].colour);
        for (unsigned i = 0; i < c->set[s].nblocks; i++)
            free(c->set[s].blocks[i]);
        free(c->set[s].blocks);
        free(c->set[s].pv);
        free(c->set[s].gs);
        free(c->set[s].mat);
        runs_free(c->set[s].runs);
    }
    free(c);
}

/* ---- short texture coordinates ---------------------------------------------- */

/* The PVR can take u and v as the upper halves of two floats. Those have 8 bits,
   which is little for a large texture or one repeated often, so a strip is sent
   that way (SMALL, in its length) only where no vertex is off by more than an
   eighth of a texel. One that repeats is first moved near 0, where the bits are. */
#define SMALL 0x8000u
#define SMALL_OFF 0.125f
static float half_off(float x)
{
    union { float f; uint32_t u; } h = {x};
    h.u = (h.u + 0x8000u) & 0xffff0000u;
    return fabsf(h.f - x);
}

static void small_strips(const dc_course *c, dcm_strip *s, unsigned n, dcm_pvert *pv, float step, dcm_vert *v)
{
    float whole = pv ? 1.0f / step : 1; /* a repeat, in the units stored */
    int moves = whole == floorf(whole) && whole <= 16384;
    for (; n; n--, s++) {
        int len = s->len, ok = s->tex >= 0 && s->tex < c->ntex && s->len < SMALL && !(s->flags & DCM_STRIP_ENV);
        float by[2] = {0, 0};
        for (int k = 0; ok && k < 2; k++) {
            const dc_tex *t = &c->tex[s->tex];
            float lo = 1e9f, hi = -1e9f, most = SMALL_OFF / (float)(k ? t->h : t->w);
            for (int i = 0; i < len; i++) {
                float x = pv ? pv[i].uv[k] * step : k ? v[i].v : v[i].u;
                lo = x < lo ? x : lo;
                hi = x > hi ? x : hi;
            }
            float mid = floorf((lo + hi) * 0.5f), try[3] = {0, mid, mid + 1};
            int good = 0;
            for (int a = 0; !good && a < (moves && !(t->clamp >> k & 1) ? 3 : 1); a++) {
                if (pv && a && (fabsf(lo - try[a]) * whole > 32000 || fabsf(hi - try[a]) * whole > 32000))
                    continue;
                good = 1;
                for (int i = 0; good && i < len; i++)
                    good = half_off((pv ? pv[i].uv[k] * step : k ? v[i].v : v[i].u) - try[a]) <= most;
                by[k] = try[a];
            }
            ok = good;
        }
        for (int i = 0; ok && i < len && (by[0] != 0 || by[1] != 0); i++)
            if (pv) {
                pv[i].uv[0] = (int16_t)(pv[i].uv[0] - (int)(by[0] * whole));
                pv[i].uv[1] = (int16_t)(pv[i].uv[1] - (int)(by[1] * whole));
            } else {
                v[i].u -= by[0];
                v[i].v -= by[1];
            }
        if (ok)
            s->len |= SMALL;
        if (pv)
            pv += len;
        else
            v += len;
    }
}

static void shape_in(void *course, uint32_t g) /* a group just read (dc_shapes.c) */
{
    dc_course *c = course;
    dc_set *d = &c->set[DCM_WORLD];
    small_strips(c, d->gs[g], d->g[g].nstrips, d->pv[g], d->grid[g].uv_step, NULL);
}

/* a packed set's vertices, whole groups to a block */
static int read_blocks(FILE *f, dc_set *d)
{
    enum { BLOCK = 8192 }; /* 96 KB */
    unsigned n = d->n.ngroups, at = 0;
    d->pv = malloc(sizeof *d->pv * n + 1);
    d->blocks = malloc(sizeof *d->blocks * n + 1);
    if (!d->pv || !d->blocks)
        return 0;
    for (unsigned a = 0, b; a < n; a = b) {
        unsigned verts = 0;
        for (b = a; b < n && (b == a || verts + d->g[b].nverts <= BLOCK); b++) {
            if (d->g[b].first_vert != at + verts) /* they follow each other */
                return 0;
            verts += d->g[b].nverts;
        }
        dcm_pvert *block = malloc(sizeof *block * verts + 1);
        if (!block)
            return 0;
        d->blocks[d->nblocks++] = block;
        if (!read_all(f, block, sizeof *block * verts))
            return 0;
        for (unsigned i = a; i < b; i++)
            d->pv[i] = block + (d->g[i].first_vert - at);
        at += verts;
    }
    return at == d->n.nverts;
}

int dc_course_time_zone(const char *path)
{
    dcm_header h;
    FILE *f = open_file(path);
    int ok = f && read_all(f, &h, sizeof h) && (h.magic == DCM_MAGIC || h.magic == DCM_PACKED);
    if (f)
        fclose(f);
    return ok ? (int)h.light.time_zone : 0;
}

/* A car's paint, open while its .dcm loads: the textures from t are read
   from here instead. */
typedef struct {
    FILE *f;
    dcm_paint n;
    dcm_paint_tex *t;
    int colour, whole; /* whole: in a .dcm of its own */
} paint_file;

static void paint_open(paint_file *p, const char *path, int zone, int colour)
{
    dcm_paints h;
    uint32_t at = 0;
    memset(p, 0, sizeof *p);
    FILE *f = open_file(path);
    if (!f)
        return; /* one colour */
    if (!read_all(f, &h, sizeof h) || h.magic != DCM_PAINT_MAGIC || !h.colours || h.colours > 128 ||
        zone < 0 || zone >= DCM_ZONES) {
        fclose(f);
        return;
    }
    int n = (int)h.colours;
    p->colour = (colour % n + n) % n;
    if (fseek(f, (long)sizeof h + (zone * n + p->colour) * 4, SEEK_SET) || !read_all(f, &at, 4) || !at ||
        (p->whole = at == DCM_PAINT_WHOLE) ||
        fseek(f, (long)at, SEEK_SET) || !read_all(f, &p->n, sizeof p->n) || p->n.ntex > 4096 ||
        !(p->t = malloc(sizeof *p->t * p->n.ntex + 1)) ||
        !read_all(f, p->t, sizeof *p->t * p->n.ntex)) {
        free(p->t);
        p->t = NULL;
        fclose(f);
        return;
    }
    p->f = f;
}

/* the paint's strips, materials and vertex colours over the car's own */
static int paint_set(const paint_file *p, dc_set *d, long at)
{
    if (p->n.nstrips != d->n.nstrips || (p->n.nargb && p->n.nargb != d->n.nverts) || !p->n.nmats ||
        p->n.nmats > 255 || fseek(p->f, at, SEEK_SET))
        return 0;
    dcm_mat *mat = malloc(sizeof *mat * p->n.nmats);
    if (!mat || !read_all(p->f, d->s, sizeof *d->s * d->n.nstrips) ||
        !read_all(p->f, mat, sizeof *mat * p->n.nmats)) {
        free(mat);
        return 0;
    }
    free(d->mat);
    d->mat = mat;
    d->n.nmats = p->n.nmats;
    uint32_t some[128];
    for (unsigned i = 0; i < p->n.nargb; i++) {
        unsigned left = p->n.nargb - i, k = i % 128;
        if (!k && !read_all(p->f, some, 4 * (left < 128 ? left : 128)))
            return 0;
        d->v[i].argb = some[k];
    }
    return 1;
}

static dc_course *load(const char *path, const paint_file *paint);
dc_course *dc_course_load(const char *path)
{
    return load(path, NULL);
}

dc_course *dc_car_load(const char *disc, const char *label, int zone, int colour)
{
    char path[400], tag[32] = "";
    paint_file p;
    snprintf(path, sizeof path, "%s/dc/car/%s.pnt", disc, label);
    paint_open(&p, path, zone, colour);
    if (zone)
        snprintf(tag, sizeof tag, "_z%d", zone);
    if (p.whole)
        snprintf(tag + strlen(tag), sizeof tag - strlen(tag), "_c%d", p.colour);
    snprintf(path, sizeof path, "%s/dc/car/%s%s.dcm", disc, label, tag);
    dc_course *c = load(path, p.f ? &p : NULL);
    if (c)
        c->colour = p.colour;
    if (p.f)
        fclose(p.f);
    free(p.t);
    return c;
}

static void fit_part(const char *disc, const char *kind, const char *label, const char *none,
                     char have[32], dc_course **part)
{
    char path[400];
    if (!label || !strcmp(label, none) || strlen(label) >= 32 || strchr(label, '/'))
        label = "";
    if (!strcmp(have, label))
        return;
    strcpy(have, label);
    dc_course_free(*part);
    *part = NULL;
    if (!*label)
        return;
    snprintf(path, sizeof path, "%s/dc/%s/%s.dcm", disc, kind, label);
    if (!(*part = dc_course_load(path)))
        printf("car: no %s, its own stays on\n", path);
    else
        printf("car: %s %s fitted\n", kind, label);
}

char dc_fit_test[2][32];
void dc_car_fit(dc_course *car, const char *disc, const char *wheel, const char *wing)
{
    if (!car)
        return;
    if (*dc_fit_test[0] && (!wheel || !*wheel || !strcmp(wheel, "w000")))
        wheel = dc_fit_test[0];
    if (*dc_fit_test[1] && (!wing || !*wing || !strcmp(wing, "p000")))
        wing = dc_fit_test[1];
    fit_part(disc, "wheel", wheel, "w000", car->wheel_label, &car->wheel);
    fit_part(disc, "wing", wing, "p000", car->wing_label, &car->wing);
}

int dc_car_colour(const dc_course *car)
{
    return car ? car->colour : 0;
}

static dc_course *load(const char *path, const paint_file *paint)
{
    static int no_shapes;
    long paint_at = paint ? ftell(paint->f) : 0; /* past its texture list */
    unsigned next = 0;
    FILE *f = open_file(path);
    dc_course *c = f ? calloc(1, sizeof *c) : NULL;
    dcm_header h;
    if (!c || !read_all(f, &h, sizeof h) || (h.magic != DCM_MAGIC && h.magic != DCM_PACKED && h.magic != DCM_CAR) ||
        h.ntex > 65535 || h.ncam > DCM_CAM_POINTS || (h.magic == DCM_CAR && !read_all(f, &c->fit, sizeof c->fit)) ||
        (h.magic == DCM_PACKED && !read_all(f, &c->sheen, sizeof c->sheen)))
        goto fail;
    if (h.magic != DCM_PACKED)
        c->sheen.smoke_tex = -1;
    if (c->sheen.w >= 32 && c->sheen.w <= 256 && c->sheen.h >= 32 && c->sheen.h <= 256) {
        /* many blurs: a picture of half the size, spread by the filter */
        c->picture_w = (int)(c->sheen.blur >= 4 ? c->sheen.w / 2 : c->sheen.w);
        c->picture_h = (int)(c->sheen.blur >= 4 ? c->sheen.h / 2 : c->sheen.h);
        c->picture = pvr_mem_malloc((size_t)(c->picture_w * c->picture_h * 2));
    }
    c->lamps = h.lamp_size ? malloc(h.lamp_size) : NULL;
    if (h.lamp_size && (!c->lamps || !read_all(f, c->lamps, h.lamp_size)))
        goto fail;
    if (c->lamps && gt4_course_open(&c->road, c->lamps, h.lamp_size))
        c->surface = gt4_course_surface_create(&c->road);
    uint8_t *vision = h.vision_size ? malloc(h.vision_size) : NULL;
    c->vision = vision;
    if (h.vision_size && (!vision || !read_all(f, vision, h.vision_size)))
        goto fail;
    c->ntex = (int)h.ntex;
    c->tex = dc_calloc32(h.ntex + 1, sizeof *c->tex);
    uint8_t *dt = NULL;
    size_t dt_cap = 0;
    if (!c->tex)
        goto fail;
    for (int i = 0; i < c->ntex; i++)
        c->tex[i].own = i;
    for (int i = 0; i < c->ntex; i++) {
        dcm_texture t;
        FILE *from = f;
        if (!read_all(f, &t, sizeof t))
            goto fail_dt;
        if (paint && next < paint->n.ntex && paint->t[next].index == (uint32_t)i) {
            from = paint->f;
            if (fseek(f, (long)t.size, SEEK_CUR) || fseek(from, (long)paint->t[next].at, SEEK_SET))
                goto fail_dt;
            t = paint->t[next++].t;
        }
        if (t.size < 64 || t.size > 512 * 1024)
            goto fail_dt;
        if (t.size > dt_cap) {
            uint8_t *grown = realloc(dt, t.size);
            if (!grown)
                goto fail_dt;
            dt = grown;
            dt_cap = t.size;
        }
        if (!read_all(from, dt, t.size) || memcmp(dt, "DcTx", 4))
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
        /* keep some VRAM back: the HUD's fonts load after the course */
        if (head >= t.size)
            continue;
        x->bytes = (uint32_t)bytes;
        x->used = frame_no - 10;
        x->hash = 2166136261u;
        for (size_t k = 0; k < bytes; k++)
            x->hash = (x->hash ^ dt[head + k]) * 16777619u;
        if (h.magic == DCM_PACKED) { /* kept until it is known whether all fit */
            for (int k = 0; k < i && x->own == i; k++)
                if (c->tex[k].own == k && c->tex[k].hash == x->hash && c->tex[k].bytes == bytes &&
                    c->tex[k].data && !memcmp(c->tex[k].data, dt + head, bytes))
                    x->own = k;
            if (x->own == i && (x->data = malloc(bytes)))
                memcpy(x->data, dt + head, bytes);
        }
        /* size and format from the .dt (fDtSetTAParameters); a VQ codebook
           smaller than 256 entries starts the texture early */
        x->early = vq ? (uint32_t)(2048 - ((size_t)dt[10] + 1) * 8) : 0;
        x->w = t.w;
        x->h = t.h;
        x->mip = (uint8_t)mip;
        x->clamp = (uint8_t)t.clamp;
        x->mode2_size = pvr_type & 0x3Fu;
        x->mode3 = pvr_type & 0xFC000000u;
        if (x->own != i) {
            x->vram = c->tex[x->own].vram;
        } else {
            for (;;) {
                if (pvr_mem_available() > bytes + 576 * 1024 && (x->vram = pvr_mem_malloc(bytes)))
                    break;
                if (!dc_video_evict || !dc_video_evict())
                    break;
            }
            if (x->vram)
                pvr_txr_load(dt + head, x->vram, bytes);
        }
        if (x->vram)
            x->mode3 |= 0x1ffffffu & (uint32_t)(((uintptr_t)x->vram - x->early) >> 3);
    }
    free(dt);
    if (h.magic == DCM_PACKED) {
        /* all in, and room for the HUD and the pause menu (710 KB at Tsukuba): no
           copies needed */
        int fits = pvr_mem_available() > 800 * 1024;
        for (int i = 0; i < c->ntex; i++)
            fits = fits && c->tex[i].vram;
        for (int i = 0; fits && i < c->ntex; i++) {
            free(c->tex[i].data);
            c->tex[i].data = NULL;
        }
        if (!fits)
            streamed = c;
    }
    c->ncam = (int)h.ncam;
    memcpy(c->cam_point, h.cam_point, sizeof c->cam_point);
    c->light = h.light;
    memcpy(c->hub, h.hub, sizeof c->hub);
    if (vision && h.nmodels && (c->shown = malloc(h.nmodels))) {
        c->nmodels = (int)h.nmodels;
        gt4_course_vision_open(&c->sight, vision, h.vision_size, h.nmodels);
    }
    if (h.magic == DCM_PACKED && c->sight.data && !no_shapes)
        c->shapes = dc_shapes_open(path);
    long strips_at = 0, verts_at = 0;
    for (int s = 0; s < (h.magic == DCM_PACKED ? DCM_ALL_SETS : DCM_SETS); s++) {
        dc_set *d = &c->set[s];
        int apart = s == DCM_WORLD && dc_shapes_apart(c->shapes);
        if (!read_all(f, &d->n, sizeof d->n))
            goto fail;
        d->g = malloc(sizeof *d->g * d->n.ngroups + 1);
        d->s = malloc(apart ? 1 : sizeof *d->s * d->n.nstrips + 1);
        int packed = h.magic == DCM_PACKED;
        if (!packed)
            d->v = malloc(sizeof *d->v * d->n.nverts + 1);
        d->pass = calloc(d->n.ngroups + 1, 1);
        if (!d->g || !d->s || (!packed && !d->v) || !d->pass ||
            !read_all(f, d->g, sizeof *d->g * d->n.ngroups) ||
            (apart ? (strips_at = ftell(f)) < 0 || fseek(f, (long)(sizeof *d->s * d->n.nstrips), SEEK_CUR)
                   : !read_all(f, d->s, sizeof *d->s * d->n.nstrips)) ||
            (!packed && !read_all(f, d->v, sizeof *d->v * d->n.nverts)))
            goto fail;
        if (packed) {
            uint32_t n;
            d->grid = malloc(sizeof *d->grid * d->n.ngroups + 1);
            if (!d->grid || !read_all(f, d->grid, sizeof *d->grid * d->n.ngroups) ||
                !read_all(f, &n, 4) || n > 65536 || !(d->colour = malloc(4 * n + 4)) ||
                !read_all(f, d->colour, 4 * n) ||
                (apart ? (verts_at = ftell(f)) < 0 || fseek(f, (long)(sizeof(dcm_pvert) * d->n.nverts), SEEK_CUR)
                       : !read_blocks(f, d)))
                goto fail;
        }
        if (d->n.nmats) {
            d->nrm = malloc(sizeof *d->nrm * d->n.nverts + 1);
            d->mat = malloc(sizeof *d->mat * d->n.nmats);
            if (!d->nrm || !d->mat || !read_all(f, d->nrm, sizeof *d->nrm * d->n.nverts) ||
                !read_all(f, d->mat, sizeof *d->mat * d->n.nmats))
                goto fail;
        }
        if (paint && s == DCM_WORLD && !paint_set(paint, d, paint_at))
            goto fail;
        for (unsigned gi = 0; s == DCM_WORLD && gi < d->n.ngroups; gi++)
            c->parts |= d->g[gi].model < DCM_PARTS ? 1u << d->g[gi].model : 0;
        for (unsigned gi = 0; !apart && gi < d->n.ngroups; gi++)
            small_strips(c, d->s + d->g[gi].first_strip, d->g[gi].nstrips, d->pv ? d->pv[gi] : NULL,
                         d->grid ? d->grid[gi].uv_step : 1, d->v ? d->v + d->g[gi].first_vert : NULL);
        if (apart && d->n.ngroups == dc_shapes_groups(c->shapes))
            memcpy(d->pass, dc_shapes_pass(c->shapes), d->n.ngroups);
        for (unsigned gi = 0; !apart && gi < d->n.ngroups; gi++)
            for (unsigned si = 0; si < d->g[gi].nstrips; si++)
            {
                const dcm_strip *q = &d->s[d->g[gi].first_strip + si];
                const unsigned both = DCM_STRIP_ENV | DCM_STRIP_PAINTED;
                d->pass[gi] |= (uint8_t)(1u << strip_pass(q) & 7u);
                d->pass[gi] |= (uint8_t)((q->flags & both) == both ? 1u << PASS_TR : 0); /* its further maps */
            }
    }
    fclose(f);
    f = NULL;
    if (c->shapes) {
        dc_set *w = &c->set[DCM_WORLD], *far = &c->set[DCM_FAR];
        int ok = dc_shapes_fits(c->shapes, w->g, w->n.ngroups, far->g, far->n.ngroups);
        if (ok && dc_shapes_apart(c->shapes)) {
            w->gs = calloc(w->n.ngroups + 1, sizeof *w->gs);
            w->pv = calloc(w->n.ngroups + 1, sizeof *w->pv);
            ok = w->gs && w->pv && dc_shapes_start(c->shapes, w->g, &c->sight, c->nmodels, strips_at, verts_at, w->gs, w->pv, shape_in, c);
        }
        if (!ok) { /* of another .dcm, or no room: without it */
            int whole = dc_shapes_apart(c->shapes);
            printf("shapes: %s: its .vis is not used\n", path);
            if (whole) {
                dc_course_free(c);
                no_shapes = 1;
                c = load(path, paint);
                no_shapes = 0;
                return c;
            }
            dc_shapes_close(c->shapes);
            c->shapes = NULL;
        }
    }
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

/* A vertex as it goes out. In front of the near plane (w >= NEAR_CLIP) x, y
   are on the screen and z the PVR's depth (1/w times depth_scale); behind it
   x, y are the camera's times focal and focal_y, for the clip (triangle). */
typedef struct {
    float x, y, z, u, v;
    uint32_t argb;
    uint32_t oc; /* outcodes: 1 left, 2 right, 4 top, 8 bottom, 16 near, 32 guard band */
    uint32_t off; /* the PVR's offset colour, where the header has one */
    float w; /* the camera's depth */
} cv;

static float depth_scale, focal, focal_y;
/* the lens's centre on the screen, and how far the screen reaches from it */
static float centre_x = 320, centre_y = 240, half_w = 320, half_h = 240;
static dc_stats *st;
static const pvr_poly_hdr_t *last_hdr;

/* The course's haze: the share of fog_col at a distance is
   (1 - fog_floor) * (1 - fog_near / z), none nearer than fog_near. The PVR
   does it; what is added to the picture fades out instead (emit). */
#define COURSE_DEPTH 256.0f /* depth_scale of all that stands in the haze */
static float fog_near, fog_floor, fog_col[3];
static enum { FOG_OFF, FOG_TABLE, FOG_FADE } fog_mode;

/* The PVR looks a pixel's 1 / z, times its scale, up from 1 (far) to 256: entry
   i is at 2^(i / 16) * (16 + i % 16) / 16, straight lines between, and so is
   the haze in 1 / z. One table for the whole PVR: no scene may be in drawing
   when it changes. */
static void haze_table(void)
{
    static float now[5] = {-1};
    float want[5] = {fog_near, fog_floor, fog_col[0], fog_col[1], fog_col[2]}, table[129];
    if (fog_near <= 0 || !memcmp(now, want, sizeof now))
        return;
    memcpy(now, want, sizeof now);
    /* fog_near falls on 256; the register keeps 7 bits of the fraction */
    int e;
    float part = frexpf(fog_near * 256.0f / COURSE_DEPTH, &e);
    float scale = ldexpf(floorf(part * 256.0f) / 256.0f, e);
    for (int i = 0; i < 129; i++) {
        float iz = (float)(1 << (i >> 4)) * (float)(16 + (i & 15)) / 16.0f / (scale * COURSE_DEPTH);
        float a = (1.0f - fog_floor) * (1.0f - fog_near * iz);
        table[i] = a < 0 ? 0 : a;
    }
    pvr_fog_table_color(1, fog_col[0], fog_col[1], fog_col[2]);
    pvr_fog_far_depth(scale);
    pvr_fog_table_custom(table);
}

/* What lights a model, in its own space. */
typedef struct {
    int n;
    float dir[4][3], half[4][3], ambient[3], diffuse[4][3], specular[4][3], limit;
    float eye[3], rot[9], env_color[2];
    dc_tex *env[4]; /* the maps, added by their weights */
    float env_weight[4];
    int nenv;
} model_light;

unsigned dc_render_sent;

/* 32 bytes straight into the store queue and off to the TA (direct render):
   nothing is built in RAM first. Word by word: the queue takes no smaller. */
static inline void send32(const void *p)
{
    const uint32_t *f = p;
    uint32_t *d = pvr_dr_target();
    for (int i = 0; i < 8; i++)
        d[i] = f[i];
    pvr_dr_commit(d);
}

static int one_list; /* dc_render_translucent */
/* A menu car's floor shadow is all at one depth, between the room's and the
   car's, and only what is nearer passes: where the flattened car lies over
   itself it darkens the floor once. 0: not a shadow. */
static float flat_z;
static int set_mask; /* the sheen's mask: its alpha added to the frame's */
static DC_HOT void header(const pvr_poly_hdr_t *h)
{
    if (h == last_hdr)
        return;
    if (one_list) { /* every header must name the list it goes to */
        pvr_poly_hdr_t to = *h;
        to.cmd = (to.cmd & ~(7u << 24)) | (uint32_t)PVR_LIST_TR_POLY << 24;
        if (flat_z > 0)
            to.mode1 = (to.mode1 & ~(7u << 29)) | (uint32_t)PVR_DEPTHCMP_GREATER << 29;
        send32(&to);
    } else
        send32(h);
    last_hdr = h;
}

static int small; /* the strip's u and v go as 16-bit floats: 4 bytes less a vertex in the buffer */
/* x, y and z of a vertex in front (cv), from the camera's times focal and
   focal_y and its depth: one fsrra, no divide */
static inline void project(cv *o, float hx, float hy, float w)
{
    float iz = shz_invf_fsrra(w);
    o->x = centre_x + hx * iz;
    o->y = centre_y - hy * iz;
    o->z = iz * depth_scale;
    o->w = w;
}

typedef union {
    float f;
    uint32_t u;
} word;

/* A set with runs (runs_build) has its short-uv strips' u, v made at load:
   uv[0], uv[1] are the two 16-bit floats the PVR takes (the high halves of
   u and v, rounded), and the colour index has bit 14 (UV_MADE). draw_set
   sets these two for the set it draws. */
#define UV_MADE 0x4000u
static uint32_t uv_made, idx_mask = 0x7fffu;
static inline void pv_uv(const dcm_pvert *p, float uvs, float *u, float *v)
{
    if (p->colour & uv_made) {
        const word a = {.u = (uint32_t)(uint16_t)p->uv[0] << 16}, b = {.u = (uint32_t)(uint16_t)p->uv[1] << 16};
        *u = a.f, *v = b.f;
    } else
        *u = p->uv[0] * uvs, *v = p->uv[1] * uvs;
}

/* One vertex, already on the screen, straight to the TA: only stores */
static void emit(const cv *c, int eol)
{
    uint32_t *d = pvr_dr_target();
    word x = {c->x}, y = {c->y}, z = {flat_z > 0 ? flat_z : c->z}, u = {c->u}, v = {c->v};
    uint32_t argb = c->argb;
    if (small) {
        u.u = ((u.u + 0x8000u) & 0xffff0000u) | (v.u + 0x8000u) >> 16;
        v.u = 0;
    }
    if (fog_mode == FOG_FADE && c->w > fog_near) {
        float a = (1.0f - fog_floor) * (1.0f - fog_near * c->z / depth_scale);
        uint32_t p = argb & 0xff000000u;
        for (int k = 0; k < 3; k++)
            p |= (uint32_t)((float)(argb >> (16 - 8 * k) & 255) * (1.0f - a)) << (16 - 8 * k);
        argb = p;
    }
    d[0] = eol ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
    d[1] = x.u;
    d[2] = y.u;
    d[3] = z.u;
    d[4] = u.u;
    d[5] = v.u;
    d[6] = argb;
    d[7] = c->off;
    pvr_dr_commit(d);
    st->verts++;
    dc_render_sent++;
    dc_prof_count[DCP_VERTS_3D]++;
}

/* The camera's x times focal and y times focal_y of a vertex (cv) */
static inline float hom_x(const cv *a)
{
    return a->w >= NEAR_CLIP ? (a->x - centre_x) * a->w : a->x;
}
static inline float hom_y(const cv *a)
{
    return a->w >= NEAR_CLIP ? (centre_y - a->y) * a->w : a->y;
}
/* where a to b crosses the near plane, on the screen (rare: a divide) */
static cv lerp(const cv *a, const cv *b)
{
    float t = (NEAR_CLIP - a->w) / (b->w - a->w), ax = hom_x(a), ay = hom_y(a);
    cv o = {0, 0, 0, a->u + (b->u - a->u) * t, a->v + (b->v - a->v) * t, t < 0.5f ? a->argb : b->argb, 0,
            t < 0.5f ? a->off : b->off, 0};
    project(&o, ax + (hom_x(b) - ax) * t, ay + (hom_y(b) - ay) * t, NEAR_CLIP);
    return o;
}

/* A triangle clipped against the near plane, as a 3 or 4 vertex strip;
   odd: a strip's odd one, which winds the other way. */
static void triangle(const cv *tri, int odd)
{
    const cv in[3] = {tri[odd], tri[!odd], tri[2]};
    cv poly[4];
    int n = 0;
    for (int i = 0; i < 3; i++) {
        const cv *a = &in[i], *b = &in[(i + 1) % 3];
        if (a->w >= NEAR_CLIP)
            poly[n++] = *a;
        if ((a->w >= NEAR_CLIP) != (b->w >= NEAR_CLIP))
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
static DC_HOT int box_visible(const dcm_group *g, const float m[12])
{
    uint32_t all = 0x7f;
    for (int c = 0; c < 8; c++) {
        float p[3] = {c & 1 ? g->hi[0] : g->lo[0], c & 2 ? g->hi[1] : g->lo[1],
                      c & 4 ? g->hi[2] : g->lo[2]};
        float x = m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3];
        float y = m[4] * p[0] + m[5] * p[1] + m[6] * p[2] + m[7];
        float z = m[8] * p[0] + m[9] * p[1] + m[10] * p[2] + m[11];
        float sx = focal * x, sy = focal_y * y;
        all &= (uint32_t)((sx < -half_w * z) | (sx > half_w * z) << 1 | (sy > half_h * z) << 2 |
                          (sy < -half_h * z) << 3 | (z < NEAR_CLIP) << 4 | (z > FAR_CLIP) << 6);
    }
    return !all;
}

static int set_fog; /* the set being drawn stands in the haze (not the sky) */
static float set_bright = 1, set_opacity = 1; /* a room over another */
static int set_part, set_lamps; /* a car's part (-1: the whole set), the lamps it hides */

static float dot(const float *a, const float *b)
{
    return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}

/* Clamps without a branch (a compare and branch each on the SH4) */
static inline float max0(float x)
{
    return 0.5f * (x + fabsf(x));
}
static inline float min_of(float a, float b)
{
    return 0.5f * (a + b - fabsf(a - b));
}
static inline float sat(float x) /* 0 to 1 */
{
    return 0.5f * (fabsf(x) - fabsf(x - 1.0f) + 1.0f);
}

static inline __attribute__((always_inline)) uint32_t pack(const float c[3], uint32_t argb)
{
    return (argb & 0xff000000u) | (uint32_t)(sat(c[0]) * 255.0f) << 16 | (uint32_t)(sat(c[1]) * 255.0f) << 8 |
           (uint32_t)(sat(c[2]) * 255.0f);
}

/* The PS2's vertex lighting (VU1 0x23 / 0x52 / 0x83, as render3d.c's
   u_lvertex): ambient, diffuse and N.H to the 4th, 8th or 16th power by
   the shine, summed and stopped at the limit. What the strip's material and
   the lights give each vertex alike is worked out once (lit). */
typedef struct {
    int n, squares;
    float dir[4][3], half[4][3]; /* by 1/127: the normals stay bytes */
    float ambient[3], diffuse[4][3], specular[4][3], limit, scale;
} lit;
static void lit_strip(lit *o, const dcm_mat *k, const model_light *l)
{
    o->n = l->n;
    o->squares = 2 + (k->shine >= 6) + (k->shine >= 12);
    o->limit = l->limit;
    o->scale = k->scale;
    for (int j = 0; j < 3; j++)
        o->ambient[j] = k->ambient[j] * l->ambient[j];
    for (int i = 0; i < l->n; i++)
        for (int j = 0; j < 3; j++) {
            o->dir[i][j] = l->dir[i][j] / 127.0f;
            o->half[i][j] = l->half[i][j] / 127.0f;
            o->diffuse[i][j] = k->diffuse[j] * l->diffuse[i][j];
            o->specular[i][j] = k->specular[j] * l->specular[i][j];
        }
}
static inline __attribute__((always_inline)) void light_vertex(cv *o, const int8_t nb[4], const lit *k, int painted)
{
    const float x = nb[0], y = nb[1], z = nb[2];
    float c[3] = {k->ambient[0], k->ambient[1], k->ambient[2]};
    for (int i = 0; i < k->n; i++) {
        float d = max0(shz_dot6f(x, y, z, k->dir[i][0], k->dir[i][1], k->dir[i][2])),
              e = max0(shz_dot6f(x, y, z, k->half[i][0], k->half[i][1], k->half[i][2]));
        e *= e;
        e *= e;
        if (k->squares > 2)
            e *= e;
        if (k->squares > 3)
            e *= e;
        for (int j = 0; j < 3; j++)
            c[j] += k->diffuse[i][j] * d + k->specular[i][j] * e;
    }
    for (int j = 0; j < 3; j++) {
        c[j] = min_of(c[j], k->limit) * k->scale;
        if (painted) /* what a texel would be multiplied by stops at one */
            c[j] = sat(c[j]) * (float)(o->argb >> (16 - 8 * j) & 255) * (1.0f / 255.0f);
    }
    o->argb = pack(c, o->argb);
}

/* The reflection layer (VU1 0x215): the view ray mirrored on the normal
   looks the surroundings up; brighter toward the outline. */
static inline __attribute__((always_inline)) void reflect_vertex(cv *o, const dcm_vert *v, const int8_t nb[4], const float much[3],
                           const model_light *l, float weight)
{
    const float k = 1.0f / 127.0f, n[3] = {nb[0] * k, nb[1] * k, nb[2] * k};
    float i[3] = {v->x - l->eye[0], v->y - l->eye[1], v->z - l->eye[2]}, r[3], w[3], c[3];
    float to_one = shz_inv_sqrtf(shz_mag_sqr3f(i[0], i[1], i[2]) + 1e-12f);
    for (int j = 0; j < 3; j++)
        i[j] *= to_one;
    float s = shz_dot6f(i[0], i[1], i[2], n[0], n[1], n[2]);
    for (int j = 0; j < 3; j++)
        r[j] = i[j] - 2 * s * n[j];
    for (int j = 0; j < 3; j++)
        w[j] = shz_dot6f(l->rot[j * 3], l->rot[j * 3 + 1], l->rot[j * 3 + 2], r[0], r[1], r[2]);
    /* 1 / max(1 + w[1], 0.05), by fsrra */
    float q = DCM_ENV_SCALE * shz_invf_fsrra(0.05f + max0(0.95f + w[1])), p[2] = {w[0] * q, w[2] * q};
    /* below the map: its rim */
    float rim = min_of(1.0f, 0.98f * shz_inv_sqrtf(p[0] * p[0] + p[1] * p[1] + 1e-12f));
    o->u = 0.5f + 0.5f * rim * p[0];
    o->v = 0.5f + 0.5f * rim * p[1];
    float b = l->env_color[0] + l->env_color[1] * (s - max0(s));
    for (int j = 0; j < 3; j++)
        c[j] = much[j] * b * weight;
    o->argb = pack(c, o->argb);
}

/* What a group's vertices need to go through the matrix (draw_set) */
typedef struct {
    const dcm_vert *v;
    const dcm_pvert *pv;
    const uint32_t *colour;
    float uv;
    const float *shadow;
} group_src;

/* Vertices from .. from + n of a group onto the screen, by the matrix unit
   (loaded by draw_set): the camera's x times focal, y times focal_y and the
   depth, all the outcodes need, then the screen after one fsrra */
static void transform(const group_src *g, cv *buf, unsigned from, unsigned n)
{
    draw_push(SWP_DRAW_XFORM);
    dc_prof_count[DCP_VERTS_XFORM] += n;
    const dcm_vert *v = g->v;
    const dcm_pvert *pv = g->pv;
    const float *shadow = g->shadow;
    for (unsigned i = from; i < from + n; i++) {
        cv *o = &buf[i];
        shz_vec3_t p;
        if (pv) {
            p = shz_xmtrx_transform_point3(shz_vec3_init(pv[i].p[0], pv[i].p[1], pv[i].p[2]));
            pv_uv(&pv[i], g->uv, &o->u, &o->v);
            o->argb = g->colour[pv[i].colour & idx_mask];
        } else {
            p = shz_xmtrx_transform_point3(shz_vec3_init(v[i].x, v[i].y, v[i].z));
            o->u = v[i].u;
            o->v = v[i].v;
            o->argb = v[i].argb;
        }
        if (shadow) { /* its colour added, its alpha scaled (r3d's shadow mode) */
            float col[3], a = (float)(o->argb >> 24) * shadow[3];
            for (int k = 0; k < 3; k++)
                col[k] = (float)(o->argb >> (16 - 8 * k) & 255) / 255.0f + shadow[k];
            o->argb = pack(col, (uint32_t)(a > 255.0f ? 255.0f : a) << 24);
        }
        float sx = p.x, sy = p.y, z = p.z;
        o->oc = (uint32_t)((sx < -half_w * z) | (sx > half_w * z) << 1 | (sy > half_h * z) << 2 |
                           (sy < -half_h * z) << 3 | (z < NEAR_CLIP) << 4 |
                           (fabsf(sx) > 4096 * z || fabsf(sy) > 4096 * z) << 5);
        if (z >= NEAR_CLIP)
            project(o, sx, sy, z);
        else
            o->x = sx, o->y = sy, o->w = z;
    }
    draw_pop();
}

/* A strip's vertices on the screen (sv) as runs of triangles: those wholly
   off one side left out, those across the near plane cut */
static void send_strip(const cv *sv, int n, dc_tex *ht, int hpass, int src, int dst, int cull, int flat,
                       int offset)
{
    const int was_small = small;
    header(strip_header(ht, hpass, src, dst, cull, flat, fog_mode == FOG_TABLE, small, offset));
    for (int j = 0; j + 2 < n;) {
        uint32_t and3 = sv[j].oc & sv[j + 1].oc & sv[j + 2].oc,
                 or3 = sv[j].oc | sv[j + 1].oc | sv[j + 2].oc;
        if (and3 & 15) {
            j++;
            continue;
        }
        if (or3 & 48) {
            if (was_small && small) { /* cut, its corners are anywhere */
                small = 0;
                header(strip_header(ht, hpass, src, dst, cull, flat, fog_mode == FOG_TABLE, 0, offset));
            }
            triangle(&sv[j], j & 1);
            j++;
            continue;
        }
        int k = j;
        while (k + 3 < n && !(sv[k + 1].oc & sv[k + 2].oc & sv[k + 3].oc & 15) &&
               !((sv[k + 1].oc | sv[k + 2].oc | sv[k + 3].oc) & 48))
            k++;
        int count = k - j + 3;
        if (was_small != small) {
            small = was_small;
            header(strip_header(ht, hpass, src, dst, cull, flat, fog_mode == FOG_TABLE, small, offset));
        }
        st->strips++;
        if (cull && j & 1) /* keep the winding of a run from an odd triangle */
            emit(&sv[j], 0);
        for (int i = 0; i < count; i++)
            emit(&sv[j + i], i == count - 1);
        j = k + 1;
    }
}

/* A course group's strips of one pass, unlit, opaque or cut out (plain):
   the few tests each strip needs and no more, and a strip wholly on the
   screen goes straight to the store queue. One off the screen or across the
   near plane goes by send_strip, as before. The same picture as draw_set's
   own way. dc_render_plain (the bench's comparison): 0 draw_set's own way,
   1 plain_strip for every strip, 2 also fast_group for groups wholly on the
   screen. */
int dc_render_plain = 2;
int dc_render_runs = 1; /* a course's sets by their runs (draw_runs) */
unsigned dc_render_fast_groups; /* since the start: groups fast_group drew */

/* One plain strip of n vertices at pv; how many it sent. Strict, as DMS-Engine
   is: only a strip with a vertex behind the near plane (or past the PVR's
   reach beside the camera) is looked at triangle by triangle and cut
   (send_strip); any other goes whole to the store queue, past the screen's
   edges or not (the PVR cuts those). */
static unsigned plain_strip(const dc_course *c, const dcm_strip *s, const dcm_pvert *pv, int n, cv *buf, int pass,
                            const group_src *gs, int fog)
{
    const uint32_t *colour = gs->colour;
    const float uvs = gs->uv;
    uint32_t bad = 0;
    for (int j = 0; j < n; j++) { /* the camera's x, y (times focal) and depth */
        cv *o = &buf[j];
        shz_vec3_t p = shz_xmtrx_transform_point3(shz_vec3_init(pv[j].p[0], pv[j].p[1], pv[j].p[2]));
        o->x = p.x, o->y = p.y, o->w = p.z;
        bad |= (uint32_t)((p.z < NEAR_CLIP) | (fabsf(p.x) > 4096 * p.z) | (fabsf(p.y) > 4096 * p.z));
    }
    dc_tex *t = s->tex >= 0 && s->tex < c->ntex ? &c->tex[s->tex] : NULL;
    const int cull = (s->flags & DCM_STRIP_CULL) != 0;
    /* translucent: draw_set's blend, its fixed alpha and its layers without depth */
    int src = PVR_BLEND_SRCALPHA, dst = PVR_BLEND_INVSRCALPHA, flat = 0;
    uint32_t fixed = 0;
    if (pass == PASS_TR) {
        gs_blend(s->blend, &src, &dst);
        if ((s->blend >> 4 & 3) == 2)
            fixed = (s->fixed_alpha >= 128 ? 255u : (uint32_t)s->fixed_alpha * 2u) << 24 | 1u;
        flat = (s->flags & DCM_STRIP_NO_DEPTH) != 0;
        if (fog && dst == PVR_BLEND_ONE)
            bad = 1; /* faded towards the haze vertex by vertex (emit) */
    }
    if (bad) { /* draw_set's way: outcodes, cut at the near plane */
        const float hw = half_w, hh = half_h;
        uint32_t all = 63;
        for (int j = 0; j < n; j++) {
            cv *o = &buf[j];
            float sx = o->x, sy = o->y, z = o->w;
            pv_uv(&pv[j], uvs, &o->u, &o->v);
            o->argb = colour[pv[j].colour & idx_mask];
            if (fixed)
                o->argb = (o->argb & 0xffffffu) | (fixed & 0xff000000u);
            o->oc = (uint32_t)((sx < -hw * z) | (sx > hw * z) << 1 | (sy > hh * z) << 2 | (sy < -hh * z) << 3 |
                               (z < NEAR_CLIP) << 4 | (fabsf(sx) > 4096 * z || fabsf(sy) > 4096 * z) << 5);
            all &= o->oc;
            if (z >= NEAR_CLIP)
                project(o, sx, sy, z);
        }
        if (all & 15)
            return 0;
        if (t)
            tex_need(c, t);
        small = 0;
        if (t && !t->vram)
            for (int j = 0; j < n; j++) {
                uint32_t a = buf[j].argb, b = t->tint;
                buf[j].argb = (a & 0xff000000u) | ((a >> 16 & 255) * (b >> 16 & 255) / 255) << 16 |
                              ((a >> 8 & 255) * (b >> 8 & 255) / 255) << 8 | (a & 255) * (b & 255) / 255;
            }
        const int was = fog_mode;
        if (fog && dst == PVR_BLEND_ONE)
            fog_mode = FOG_FADE;
        send_strip(buf, n, t && t->vram ? t : &untextured, pass, src, dst, cull, flat, 0);
        fog_mode = was;
        return 0; /* send_strip counted its own */
    }
    if (t)
        tex_need(c, t);
    const int sm = (s->len & SMALL) != 0 && t && t->vram;
    const uint32_t tint = t && !t->vram ? t->tint : 0;
    header(strip_header(t && t->vram ? t : &untextured, pass, src, dst, cull, flat, fog, sm, 0));
    st->strips++;
    const float cx = centre_x, cy = centre_y, ds = depth_scale;
    for (int j = 0; j < n; j++) {
        const cv *o = &buf[j];
        float iz = shz_invf_fsrra(o->w);
        word u, v;
        pv_uv(&pv[j], uvs, &u.f, &v.f);
        uint32_t a = colour[pv[j].colour & idx_mask];
        if (fixed)
            a = (a & 0xffffffu) | (fixed & 0xff000000u);
        if (sm) {
            u.u = ((u.u + 0x8000u) & 0xffff0000u) | (v.u + 0x8000u) >> 16;
            v.u = 0;
        }
        if (tint) /* not in VRAM: its average colour, modulated */
            a = (a & 0xff000000u) | ((a >> 16 & 255) * (tint >> 16 & 255) / 255) << 16 |
                ((a >> 8 & 255) * (tint >> 8 & 255) / 255) << 8 | (a & 255) * (tint & 255) / 255;
        dc_sq_vertex(pvr_dr_target(), dc_sq_bits(j == n - 1 ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX), cx + o->x * iz,
                     cy - o->y * iz, iz * ds, u.f, v.f, dc_sq_bits(a), 0);
    }
    return (unsigned)n;
}

static __attribute__((noinline)) void plain_group(const dc_course *c, const dcm_group *g, const dcm_strip *strips, const group_src *gs,
                        cv *buf, int pass)
{
    const dcm_pvert *pv = gs->pv;
    const int fog = set_fog && fog_near > 0;
    unsigned xf = 0, sent = 0;
    fog_mode = fog ? FOG_TABLE : FOG_OFF;
    for (unsigned si = 0; si < g->nstrips; si++) {
        const dcm_strip *s = &strips[si];
        const int n = s->len & (SMALL - 1);
        if (strip_pass(s) == pass && !(s->flags & (set_lamps | DCM_STRIP_ENV))) {
            sent += plain_strip(c, s, pv, n, buf, pass, gs, fog);
            xf += (unsigned)n;
        }
        pv += n;
    }
    st->verts += sent;
    dc_render_sent += sent;
    dc_prof_count[DCP_VERTS_3D] += sent;
    dc_prof_count[DCP_VERTS_XFORM] += xf;
}

/* nothing of it needs a test (as DMS-Engine does): every corner in front of
   the near plane and within the PVR's reach (4096 screens each side, as
   plain_strip's bit 32). Past the screen's edges is fine: the PVR cuts
   triangles at them itself, and those wholly off are not drawn. */
static DC_HOT int box_inside(const dcm_group *g, const float m[12])
{
    uint32_t any = 0;
    for (int c = 0; c < 8; c++) {
        float p[3] = {c & 1 ? g->hi[0] : g->lo[0], c & 2 ? g->hi[1] : g->lo[1],
                      c & 4 ? g->hi[2] : g->lo[2]};
        float x = m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3];
        float y = m[4] * p[0] + m[5] * p[1] + m[6] * p[2] + m[7];
        float z = m[8] * p[0] + m[9] * p[1] + m[10] * p[2] + m[11];
        float sx = focal * x, sy = focal_y * y;
        any |= (uint32_t)((fabsf(sx) > 4096 * z) | (fabsf(sy) > 4096 * z) | (z < NEAR_CLIP));
    }
    return !any;
}

/* one vertex of fast_group: the same sums as plain_strip's, to the store queue */
static inline __attribute__((always_inline)) void fast_vertex(const dcm_pvert *p, float cmd, int sm, float uvs,
                                                              const uint32_t *colour, float cx, float cy, float ds)
{
    shz_vec3_t q = shz_xmtrx_transform_point3(shz_vec3_init(p->p[0], p->p[1], p->p[2]));
    float iz = shz_invf_fsrra(q.z);
    word u, v;
    pv_uv(p, uvs, &u.f, &v.f);
    if (sm) {
        u.u = ((u.u + 0x8000u) & 0xffff0000u) | (v.u + 0x8000u) >> 16;
        v.u = 0;
    }
    dc_sq_vertex(pvr_dr_target(), cmd, cx + q.x * iz, cy - q.y * iz, iz * ds, u.f, v.f, dc_sq_bits(colour[p->colour & idx_mask]),
                 0);
}

#if defined(__sh__) && !defined(MOON_DCSIM)
/* dc_fast_strip.s: fast_vertex's loop by hand, for a whole strip */
typedef struct {
    const uint32_t *colour;
    float uv_step, cx, cy, ds;
    uint32_t cmd, eol;
} dc_fast_ctx;
uint32_t dc_fast_strip(uint32_t sq, const dcm_pvert *p, unsigned n, const dc_fast_ctx *k);
uint32_t dc_fast_strip_small(uint32_t sq, const dcm_pvert *p, unsigned n, const dc_fast_ctx *k);
uint32_t dc_run_strips(uint32_t sq, const dcm_pvert *p, unsigned n, const dc_fast_ctx *k);
uint32_t dc_run_strips_small(uint32_t sq, const dcm_pvert *p, unsigned n, const dc_fast_ctx *k);
static int fast_asm = 1; /* 0: the check found it wrong, fast_vertex instead */

/* dc_fast_strip.s into RAM once, against fast_vertex's sums; at start-up,
   while no one's matrix is in XMTRX */

static int fast_check(void)
{
    static uint32_t out[16] __attribute__((aligned(64))); /* the toggle is xor 32: bit 5 clear */
    static const dcm_pvert v[2] = {{{1, 2, 3}, {256, -512}, 1}, {{40, 50, 6}, {768, 1024}, 2}};
    static const uint32_t col[3] = {0x11111111u, 0x22222222u, 0x33333333u};
    const shz_vec4_t r0 = {.x = 2, .w = 5}, r1 = {.y = 3, .w = -1}, r2 = {.z = 1, .w = 20};
    const dc_fast_ctx k = {col, 1.0f / 256, 320, 240, 1.5f, PVR_CMD_VERTEX, PVR_CMD_VERTEX_EOL};
    int ok = 1;
    for (int small = 0; small < 2; small++) {
        memset(out, 0, sizeof out);
        shz_xmtrx_load_rows_3x4(&r0, &r1, &r2);
        uint32_t end = (small ? dc_fast_strip_small : dc_fast_strip)((uint32_t)(out + 8), v, 2, &k);
        ok &= end == (uint32_t)(out + 8);
        for (int i = 0; i < 2; i++) {
            const uint32_t *o = out + 8 * i;
            const float *f = (const float *)o;
            float qx = 2.0f * v[i].p[0] + 5, qy = 3.0f * v[i].p[1] - 1, qz = v[i].p[2] + 20.0f, iz = 1 / qz;
            word u = {v[i].uv[0] / 256.0f}, w = {v[i].uv[1] / 256.0f};
            if (small)
                u.u = ((u.u + 0x8000u) & 0xffff0000u) | (w.u + 0x8000u) >> 16, w.u = 0;
            ok &= o[0] == (i ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX) && o[4] == u.u && o[5] == w.u &&
                  o[6] == col[v[i].colour] && o[7] == 0 && fabsf(f[1] - (320 + qx * iz)) < .01f &&
                  fabsf(f[2] - (240 - qy * iz)) < .01f && fabsf(f[3] - 1.5f * iz) < 1e-4f;
        }
    }
    /* the runs' loop: its own matrix (run_matrix's kind 2), the end in bit 15 */
    {
        static const dcm_pvert w[3] = {{{1, 2, 3}, {256, -512}, 1}, {{40, 50, 6}, {768, 1024}, 2 | 0x8000},
                                       {{7, 8, 9}, {-256, 300}, 0 | 0x8000}};
        for (int small = 0; small < 2; small++) {
            memset(out, 0, sizeof out);
            dcm_pvert wm[3]; /* short uv: u, v made as runs_build makes them (UV_MADE) */
            memcpy(wm, w, sizeof wm);
            for (int i = 0; small && i < 3; i++) {
                const word a = {w[i].uv[0] / 256.0f}, b = {w[i].uv[1] / 256.0f};
                wm[i].uv[0] = (int16_t)(uint16_t)((a.u + 0x8000u) >> 16);
                wm[i].uv[1] = (int16_t)(uint16_t)((b.u + 0x8000u) >> 16);
                wm[i].colour |= UV_MADE;
            }
            const shz_vec4_t x = {.x = 2, .y = 0, .z = 320, .w = 5 + 320 * 20.0f},
                             y = {.x = 0, .y = -3, .z = 240, .w = 240 * 20.0f + 1}, z = {.z = 1, .w = 20};
            shz_xmtrx_load_rows_3x4(&x, &y, &z);
            /* two vertices, to out and out + 8 (the toggle is xor 32); the third is only read ahead */
            uint32_t end = (small ? dc_run_strips_small : dc_run_strips)((uint32_t)(out + 8), wm, 2, &k);
            ok &= end == (uint32_t)(out + 8);
            for (int i = 0; i < 2; i++) {
                const uint32_t *o = out + 8 * i;
                const float *f = (const float *)o;
                float qx = 2.0f * w[i].p[0] + 5, qy = 3.0f * w[i].p[1] - 1, qz = w[i].p[2] + 20.0f, iz = 1 / qz;
                word u = {w[i].uv[0] / 256.0f}, vv = {w[i].uv[1] / 256.0f};
                if (small)
                    u.u = ((u.u + 0x8000u) & 0xffff0000u) | (vv.u + 0x8000u) >> 16, vv.u = 0;
                ok &= o[0] == (i ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX) && o[4] == u.u && o[5] == vv.u &&
                      o[6] == col[w[i].colour & 0x7fff] && o[7] == 0 && fabsf(f[1] - (320 + qx * iz)) < .01f &&
                      fabsf(f[2] - (240 - qy * iz)) < .01f && fabsf(f[3] - 1.5f * iz) < 1e-4f;
            }
        }
    }
    shz_xmtrx_init_identity();
    printf("render: dc_fast_strip.s check %s\n", ok ? "good" : "BAD, fast_vertex instead");
    return ok;
}
#endif

/* A plain group wholly on the screen (box_inside): no tests on its vertices,
   each strip's n - 1 then its last (the end-of-strip command), headers only
   where the texture or the kind of strip changes. tools/vbench measures it. */
SHZ_NO_UNROLL_LOOPS
static __attribute__((noinline)) void fast_group(const dc_course *c, const dcm_group *g, const dcm_strip *strips, const group_src *gs,
                       cv *buf, int pass)
{
    const dcm_pvert *pv = gs->pv;
    const uint32_t *colour = gs->colour;
    const float uvs = gs->uv, cx = centre_x, cy = centre_y, ds = depth_scale;
    const float vertex = dc_sq_bits(PVR_CMD_VERTEX), eol = dc_sq_bits(PVR_CMD_VERTEX_EOL);
    const int fog = set_fog && fog_near > 0;
    unsigned sent = 0, xf = 0, runs = 0, key = ~0u;
    int tex = -2;
    dc_tex *t = NULL;
    fog_mode = fog ? FOG_TABLE : FOG_OFF;
    dc_render_fast_groups++;
    for (unsigned si = 0; si < g->nstrips; si++) {
        const dcm_strip *s = &strips[si];
        const int n = s->len & (SMALL - 1);
        if (strip_pass(s) != pass || s->flags & (set_lamps | DCM_STRIP_ENV)) {
            pv += n;
            continue;
        }
        if (s->tex != tex) { /* the texture once for a run of strips with it */
            tex = s->tex;
            t = tex >= 0 && tex < c->ntex ? &c->tex[tex] : NULL;
            if (t)
                tex_need(c, t);
            key = ~0u;
        }
        xf += (unsigned)n;
        if (pass == PASS_TR || (t && !t->vram)) { /* blended, or its average colour: strip by strip */
            sent += plain_strip(c, s, pv, n, buf, pass, gs, fog);
            pv += n;
            key = ~0u;
            continue;
        }
        const int sm = (s->len & SMALL) != 0 && t, cull = (s->flags & DCM_STRIP_CULL) != 0;
        if ((unsigned)(sm << 1 | cull) != key) {
            key = (unsigned)(sm << 1 | cull);
            header(strip_header(t ? t : &untextured, pass, PVR_BLEND_SRCALPHA, PVR_BLEND_INVSRCALPHA, cull, 0, fog,
                                sm, 0));
        }
#if defined(__sh__) && !defined(MOON_DCSIM)
        if (fast_asm && !uv_made) {
            const dc_fast_ctx k = {colour, uvs, cx, cy, ds, PVR_CMD_VERTEX, PVR_CMD_VERTEX_EOL};
            pvr_dr_addr = (sm ? dc_fast_strip_small : dc_fast_strip)(pvr_dr_addr, pv, (unsigned)n, &k);
            pv += n;
        } else
#endif
        if (sm) {
            for (int j = 1; j < n; j++, pv++)
                fast_vertex(pv, vertex, 1, uvs, colour, cx, cy, ds);
            fast_vertex(pv++, eol, 1, uvs, colour, cx, cy, ds);
        } else {
            for (int j = 1; j < n; j++, pv++)
                fast_vertex(pv, vertex, 0, uvs, colour, cx, cy, ds);
            fast_vertex(pv++, eol, 0, uvs, colour, cx, cy, ds);
        }
        sent += (unsigned)n;
        runs++;
    }
    st->strips += runs;
    dc_prof_count[DCP_VERTS_FAST] += sent;
    st->verts += sent;
    dc_render_sent += sent;
    dc_prof_count[DCP_VERTS_3D] += sent;
    dc_prof_count[DCP_VERTS_XFORM] += xf;
}

/* A course's set in runs. The track never moves, so what draw_set decides for
   each strip every frame is decided once, as the set is first drawn: a run is
   strips one after another in a group, of one pass and one look (texture,
   culling, short coordinates, blend, lamps), within RUN_METRES; it has a
   sphere round it, and each strip's last vertex is marked in its colour index
   (bit 15, RUN_EOL), so a run goes to the store queues in one loop
   (dc_run_strips, dc_fast_strip.s). Each frame: each group tested once (not
   once a pass), then the runs of those seen by their spheres; one wholly in
   front of the near plane goes in one loop, one across it strip by strip
   (plain_strip), only one wholly off is left out. The same strips in the same
   order as draw_set's, the same picture. */
#define RUN_EOL 0x8000u
#define RUN_METRES 30.0f
typedef struct {
    float c[3], r;          /* the sphere, world */
    const dcm_pvert *pv;    /* its first vertex */
    uint32_t first_strip;   /* in the set's strips: its look (all alike) */
    uint16_t n, ns;         /* vertices (corners), strips */
    uint16_t look, pad;     /* its look (dc_look) */
} dc_run;                   /* 32 bytes: one cache line */
/* What runs of one pass share: their strips' texture, flags and blend. Its
   headers and what it needs are made once a frame, the first time a run of
   it is drawn (look_update), so a run costs a compare where its look is the
   last one's. Own copies of the headers: strip_header's may be made over. */
typedef struct {
    pvr_poly_hdr_t hdr;     /* as the loop sends it (short coordinates where sm) */
    pvr_poly_hdr_t hdr_long; /* the near plane's cut triangles' */
    int stamp;              /* the frame and haze it was made for; -1 never */
    int16_t tex;
    uint8_t flags, blend, sm, fixed, pass;
    uint8_t slow;           /* strip by strip (plain_strip): texture out of VRAM, a blend the loop has not */
    uint8_t pad[20];
} dc_look;                  /* 96 bytes, on 32 (dc_calloc32: KOS's header writes) */
_Static_assert(sizeof(dc_look) == 96, "dc_look: a multiple of 32");
_Static_assert(sizeof(dc_run) == 32, "dc_run: one cache line");
struct dc_runs {
    dc_run *run;
    dc_look *look;
    unsigned nlook;
    uint32_t *first;        /* [pass * (ngroups + 1) + gi]: the pass's runs of group gi */
    uint8_t *seen;          /* per group this frame: 0 off, 1 partly, 2 wholly in front */
    float *ball;            /* per group: the box's centre and the radius round it */
    int uv_made;            /* short-uv strips' u, v made (UV_MADE) */
    int seen_frame;
    const float *seen_m;
    unsigned maxlen;        /* the longest strip */
};

static void runs_free(struct dc_runs *r)
{
    if (!r)
        return;
    free(r->run);
    free(r->look);
    free(r->first);
    free(r->seen);
    free(r->ball);
    free(r);
}

/* the look that must be alike all along a run */
static int run_alike(const dcm_strip *a, const dcm_strip *b)
{
    return a->tex == b->tex && a->flags == b->flags && a->blend == b->blend &&
           (a->len & SMALL) == (b->len & SMALL) &&
           (!(a->flags & DCM_STRIP_BLEND) || a->fixed_alpha == b->fixed_alpha);
}

/* d cut into runs, its strips' ends marked; NULL where it cannot be (a set
   read while driving, a colour index with bit 15, no memory) */
static __attribute__((noinline)) struct dc_runs *runs_build(dc_set *d)
{
    if (d->gs || !d->pv || !d->s || !d->n.ngroups) {
        printf("render: no runs for a set of %u groups (%s)\n", (unsigned)d->n.ngroups, d->gs ? "read while driving" : "not packed");
        return NULL;
    }
    const unsigned ng = d->n.ngroups;
    for (unsigned gi = 0; gi < ng; gi++) { /* bit 15 free? */
        const dcm_pvert *p = d->pv[gi];
        for (unsigned j = 0; j < d->g[gi].nverts; j++)
            if (p[j].colour & (RUN_EOL | UV_MADE)) {
                printf("render: no runs for a set of %u groups (colour %u)\n", ng, p[j].colour);
                return NULL;
            }
    }
    struct dc_runs *r = calloc(1, sizeof *r);
    unsigned cap = 1024, nr = 0;
    if (r) {
        r->run = malloc(sizeof *r->run * cap);
        r->first = malloc(sizeof *r->first * PASSES * (ng + 1));
        r->seen = calloc(ng, 1);
        r->ball = malloc(sizeof *r->ball * 4 * (ng ? ng : 1));
    }
    if (!r || !r->run || !r->first || !r->seen || !r->ball) {
        runs_free(r);
        return NULL;
    }
    r->seen_frame = -1;
    for (unsigned gi = 0; gi < ng; gi++) {
        const dcm_group *g = &d->g[gi];
        float e2 = 0;
        for (int k = 0; k < 3; k++) {
            r->ball[gi * 4 + k] = 0.5f * (g->lo[k] + g->hi[k]);
            const float e = 0.5f * (g->hi[k] - g->lo[k]);
            e2 += e * e;
        }
        r->ball[gi * 4 + 3] = sqrtf(e2) * 1.001f + 0.01f;
    }
    for (int pass = 0; pass < PASSES; pass++)
        for (unsigned gi = 0; gi < ng; gi++) {
            const dcm_group *g = &d->g[gi];
            const dcm_grid *q = &d->grid[gi];
            const dcm_strip *strips = d->s + g->first_strip;
            const dcm_pvert *pv = d->pv[gi];
            r->first[pass * (ng + 1) + gi] = nr;
            dc_run *cur = NULL;
            float lo[3], hi[3];
            for (unsigned si = 0; si < g->nstrips; si++) {
                const dcm_strip *s = &strips[si];
                const unsigned n = s->len & (SMALL - 1);
                if (n > r->maxlen)
                    r->maxlen = n;
                if (strip_pass(s) != pass || s->flags & DCM_STRIP_ENV) {
                    pv += n;
                    cur = NULL;
                    continue;
                }
                float slo[3] = {1e30f, 1e30f, 1e30f}, shi[3] = {-1e30f, -1e30f, -1e30f};
                for (unsigned j = 0; j < n; j++)
                    for (int k = 0; k < 3; k++) {
                        float w = q->origin[k] + pv[j].p[k] * q->step;
                        slo[k] = w < slo[k] ? w : slo[k];
                        shi[k] = w > shi[k] ? w : shi[k];
                    }
                int join = cur && run_alike(&d->s[cur->first_strip + cur->ns - 1], s) &&
                           cur->n + n < 65535 && cur->ns < 65535;
                for (int k = 0; join && k < 3; k++)
                    join = fmaxf(hi[k], shi[k]) - fminf(lo[k], slo[k]) <= RUN_METRES;
                if (!join) {
                    if (nr == cap) {
                        dc_run *nb = realloc(r->run, sizeof *r->run * cap * 2);
                        if (!nb) {
                            runs_free(r);
                            return NULL;
                        }
                        r->run = nb;
                        cap *= 2;
                    }
                    cur = &r->run[nr++];
                    memset(cur, 0, sizeof *cur);
                    cur->pv = pv;
                    cur->first_strip = g->first_strip + si;
                    const int sm = (s->len & SMALL) != 0, fixed = (s->blend >> 4 & 3) == 2;
                    unsigned li = 0;
                    while (li < r->nlook &&
                           !(r->look[li].tex == s->tex && r->look[li].flags == (uint8_t)s->flags &&
                             r->look[li].blend == s->blend && r->look[li].sm == sm && r->look[li].fixed == fixed &&
                             r->look[li].pass == pass))
                        li++;
                    if (li == r->nlook) {
                        if (li == 65535)
                            goto failed;
                        if ((li & 255) == 0) { /* 256 more, on 32 */
                            dc_look *nl = dc_calloc32(li + 256, sizeof *nl);
                            if (!nl)
                                goto failed;
                            if (li)
                                memcpy(nl, r->look, sizeof *nl * li);
                            free(r->look);
                            r->look = nl;
                        }
                        dc_look *L = &r->look[r->nlook++];
                        L->stamp = -1;
                        L->tex = (int16_t)s->tex;
                        L->flags = (uint8_t)s->flags;
                        L->blend = s->blend;
                        L->sm = (uint8_t)sm;
                        L->fixed = (uint8_t)fixed;
                        L->pass = (uint8_t)pass;
                    }
                    cur->look = (uint16_t)li;
                    memcpy(lo, slo, sizeof lo);
                    memcpy(hi, shi, sizeof hi);
                } else
                    for (int k = 0; k < 3; k++) {
                        lo[k] = fminf(lo[k], slo[k]);
                        hi[k] = fmaxf(hi[k], shi[k]);
                    }
                cur->n += (uint16_t)n;
                cur->ns++;
                float rr = 0;
                for (int k = 0; k < 3; k++) {
                    cur->c[k] = (lo[k] + hi[k]) / 2;
                    rr += (hi[k] - lo[k]) * (hi[k] - lo[k]);
                }
                cur->r = sqrtf(rr) / 2 + q->step; /* and the grid's rounding */
                pv += n;
            }
            r->first[pass * (ng + 1) + gi + 1] = nr;
        }
    /* every strip's end marked, whichever pass it is of: the other ways mask it */
    for (unsigned gi = 0; gi < ng; gi++) {
        dcm_pvert *pv = (dcm_pvert *)d->pv[gi];
        const dcm_strip *strips = d->s + d->g[gi].first_strip;
        for (unsigned si = 0; si < d->g[gi].nstrips; si++) {
            const unsigned n = strips[si].len & (SMALL - 1);
            if (n)
                pv[n - 1].colour |= RUN_EOL;
            pv += n;
        }
    }
    /* short-uv strips: u, v as the PVR takes them, made now (UV_MADE) */
    for (unsigned gi = 0; gi < ng; gi++) {
        dcm_pvert *pv = (dcm_pvert *)d->pv[gi];
        const float uvs = d->grid[gi].uv_step;
        const dcm_strip *strips = d->s + d->g[gi].first_strip;
        for (unsigned si = 0; si < d->g[gi].nstrips; si++) {
            const unsigned n = strips[si].len & (SMALL - 1);
            if (strips[si].len & SMALL)
                for (unsigned j = 0; j < n; j++) {
                    const word u = {pv[j].uv[0] * uvs}, v = {pv[j].uv[1] * uvs};
                    pv[j].uv[0] = (int16_t)(uint16_t)((u.u + 0x8000u) >> 16);
                    pv[j].uv[1] = (int16_t)(uint16_t)((v.u + 0x8000u) >> 16);
                    pv[j].colour |= UV_MADE;
                }
            pv += n;
        }
    }
    r->uv_made = 1;
    {
        unsigned all = 0, small = 0, tris = 0, one = 0, two = 0;
        for (uint32_t i = 0; i < d->n.nstrips; i++) {
            const unsigned n = d->s[i].len & (SMALL - 1);
            all += n;
            tris += n > 2 ? n - 2 : 0;
            one += n == 3, two += n == 4;
            small += d->s[i].len & SMALL ? n : 0;
        }
        printf("render: %u groups, %u strips cut into %u runs, %u vertices (%u short uv), %u triangles, "
               "strips of 1 triangle %u, of 2 %u\n", ng, (unsigned)d->n.nstrips, nr, all, small, tris, one, two);
    }
    return r;
failed:
    printf("render: no runs (no memory)\n");
    runs_free(r);
    return NULL;
}

/* which of d's groups show this frame: 0 none, 1 partly, 2 wholly in front */
static DC_HOT __attribute__((noinline)) void runs_seen(const dc_course *c, const dc_set *d, const float m[12], int shows)
{
    struct dc_runs *r = d->runs;
    r->seen_frame = frame_no;
    r->seen_m = m;
    /* the box's ball first: the box tests (8 corners each) only for a ball
       across the screen's edges */
    const float lx = 1 / sqrtf(focal * focal + half_w * half_w), ly = 1 / sqrtf(focal_y * focal_y + half_h * half_h);
    const float ax = focal * lx, az = half_w * lx, by = focal_y * ly, bz = half_h * ly;
    const float guard_x = 4096 / focal, guard_y = 4096 / focal_y;
    for (unsigned gi = 0; gi < d->n.ngroups; gi++) {
        const dcm_group *g = &d->g[gi];
        if ((c->sight.data && d == &c->set[DCM_WORLD] && !c->shown[g->model]) ||
            (shows >= 0 && !dc_shapes_shows(c->shapes, (uint32_t)shows + gi))) {
            r->seen[gi] = 0;
            continue;
        }
        const float *b = &r->ball[gi * 4], rad = b[3];
        const float x = m[0] * b[0] + m[1] * b[1] + m[2] * b[2] + m[3],
                    y = m[4] * b[0] + m[5] * b[1] + m[6] * b[2] + m[7],
                    z = m[8] * b[0] + m[9] * b[1] + m[10] * b[2] + m[11];
        if (z + rad < NEAR_CLIP || z - rad > FAR_CLIP || ax * x + az * z < -rad || -ax * x + az * z < -rad ||
            by * y + bz * z < -rad || -by * y + bz * z < -rad) {
            r->seen[gi] = 0; /* the ball is off, so the box in it */
            continue;
        }
        if (z - rad >= NEAR_CLIP && z + rad <= FAR_CLIP && fabsf(x) + rad <= guard_x * (z - rad) &&
            fabsf(y) + rad <= guard_y * (z - rad)) { /* the ball wholly in the guard band */
            const int on = ax * x + az * z >= rad && -ax * x + az * z >= rad && by * y + bz * z >= rad &&
                           -by * y + bz * z >= rad; /* and on the screen: the box is seen */
            r->seen[gi] = on || box_visible(g, m) ? 2 : 0;
            continue;
        }
        r->seen[gi] = box_visible(g, m) ? (uint8_t)(1 + box_inside(g, m)) : 0;
    }
}

/* a run across the near plane or not all drawable at once: strip by strip */
static __attribute__((noinline)) unsigned run_slow(const dc_course *c, const dc_set *d, const dc_run *u, cv *buf,
                                                   int pass, const group_src *gs, int fog)
{
    const dcm_strip *s = d->s + u->first_strip;
    const dcm_pvert *pv = u->pv;
    unsigned sent = 0;
    fog_mode = fog ? FOG_TABLE : FOG_OFF;
    for (unsigned k = 0; k < u->ns; k++) {
        const int n = s[k].len & (SMALL - 1);
        sent += plain_strip(c, &s[k], pv, n, buf, pass, gs, fog);
        pv += n;
    }
    return sent;
}


/* run_send in C: the simulator's, or where dc_fast_strip.s's check failed */
static __attribute__((noinline)) void run_send_c(const dcm_pvert *pv, unsigned n, int sm, const uint32_t *colour,
                                                 float uvs)
{
    const float cx = centre_x, cy = centre_y, ds = depth_scale;
    const float vertex = dc_sq_bits(PVR_CMD_VERTEX), eol = dc_sq_bits(PVR_CMD_VERTEX_EOL);
    for (unsigned j = 0; j < n; j++, pv++)
        fast_vertex(pv, pv->colour & RUN_EOL ? eol : vertex, sm, uvs, colour, cx, cy, ds);
}


/* a run, wholly in front, in one loop: the matrix is the group's */
static inline void run_send(const dcm_pvert *pv, unsigned n, int sm, const uint32_t *colour, float uvs)
{
#if defined(__sh__) && !defined(MOON_DCSIM)
    if (fast_asm) {
        const dc_fast_ctx k = {colour, uvs, centre_x, centre_y, depth_scale, PVR_CMD_VERTEX, 0};
        pvr_dr_addr = (sm ? dc_run_strips_small : dc_run_strips)(pvr_dr_addr, pv, n, &k);
        return;
    }
#endif
    run_send_c(pv, n, sm, colour, uvs);
}

/* XMTRX for a group's matrix pm (world to the camera, the grid's scale in
   it): kind 1 draw_set's (x times focal, y times focal_y, depth), for
   plain_strip; kind 2 the runs' loop's on the SH4 (dc_fast_strip.s): X =
   focal x + cx w, Y = cy w - focal_y y, w. The simulator's loop (fast_vertex)
   wants kind 1. */
static DC_HOT void run_matrix(const float pm[12], int kind)
{
#if defined(__sh__) && !defined(MOON_DCSIM)
    if (kind == 2 && fast_asm) {
        const float cx = centre_x, cy = centre_y;
        const shz_vec4_t r0 = {.x = focal * pm[0] + cx * pm[8], .y = focal * pm[1] + cx * pm[9],
                               .z = focal * pm[2] + cx * pm[10], .w = focal * pm[3] + cx * pm[11]},
                         r1 = {.x = cy * pm[8] - focal_y * pm[4], .y = cy * pm[9] - focal_y * pm[5],
                               .z = cy * pm[10] - focal_y * pm[6], .w = cy * pm[11] - focal_y * pm[7]},
                         r2 = {.x = pm[8], .y = pm[9], .z = pm[10], .w = pm[11]};
        shz_xmtrx_load_rows_3x4(&r0, &r1, &r2);
        return;
    }
#endif
    (void)kind;
    const shz_vec4_t r0 = {.x = pm[0] * focal, .y = pm[1] * focal, .z = pm[2] * focal, .w = pm[3] * focal},
                     r1 = {.x = pm[4] * focal_y, .y = pm[5] * focal_y, .z = pm[6] * focal_y, .w = pm[7] * focal_y},
                     r2 = {.x = pm[8], .y = pm[9], .z = pm[10], .w = pm[11]};
    shz_xmtrx_load_rows_3x4(&r0, &r1, &r2);
}

/* A run across the near plane. Each strip is transformed once by the runs'
   matrix (run_matrix kind 2) and only its smallest w looked at: one wholly in
   front goes by the runs' loop, as any other; in one that crosses, a triangle
   is looked at only for w (the PVR cuts at the screen's sides itself), those
   wholly in front go on as strips, and an edge across the plane is cut once,
   in the camera's space, before the divide. o: X, Y, w as the matrix gives
   them (on the SH4 X and Y have the screen's centre in them, run_matrix). */
static inline void emit_h(const cv *o, int eol, int meese)
{
    const float iz = shz_invf_fsrra(o->w), ds = depth_scale;
    const float x = meese ? o->x * iz : centre_x + o->x * iz, y = meese ? o->y * iz : centre_y - o->y * iz;
    dc_sq_vertex(pvr_dr_target(), dc_sq_bits(eol ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX), x, y, iz * ds, o->u, o->v,
                 dc_sq_bits(o->argb), 0);
}

static cv cut_h(const cv *a, const cv *b) /* where a (in front) to b crosses the near plane */
{
    const float t = (a->w - NEAR_CLIP) / (a->w - b->w);
    cv o;
    o.x = a->x + t * (b->x - a->x);
    o.y = a->y + t * (b->y - a->y);
    o.w = NEAR_CLIP;
    o.u = a->u + t * (b->u - a->u);
    o.v = a->v + t * (b->v - a->v);
    o.argb = 0;
    for (int k = 0; k < 32; k += 8) {
        const float ca = (float)(a->argb >> k & 255), cb = (float)(b->argb >> k & 255);
        o.argb |= (uint32_t)(ca + t * (cb - ca) + 0.5f) << k;
    }
    return o;
}

/* one triangle of a strip with a corner behind the plane; odd: the strip's
   odd one (wound the other way) */
static void cut_triangle(const cv *tri, int odd, int meese)
{
    const cv in[3] = {tri[odd], tri[!odd], tri[2]};
    cv poly[4];
    int n = 0;
    for (int i = 0; i < 3; i++) {
        const cv *a = &in[i], *b = &in[(i + 1) % 3];
        const int ia = a->w >= NEAR_CLIP, ib = b->w >= NEAR_CLIP;
        if (ia)
            poly[n++] = *a;
        if (ia != ib)
            poly[n++] = ia ? cut_h(a, b) : cut_h(b, a);
    }
    if (n < 3)
        return;
    emit_h(&poly[0], 0, meese);
    emit_h(&poly[1], 0, meese);
    if (n == 4) {
        emit_h(&poly[3], 0, meese);
        emit_h(&poly[2], 1, meese);
    } else
        emit_h(&poly[2], 1, meese);
    st->verts += (unsigned)n + 0u;
    dc_render_sent += (unsigned)n;
    dc_prof_count[DCP_VERTS_3D] += (unsigned)n;
}

/* the run u (opaque, cut out, or translucent of a plain blend), with its
   header hdr (short coordinates where sm) and hdr_long (without) */
static __attribute__((noinline)) unsigned run_clip(const dc_set *d, const dc_run *u, cv *buf, int sm, float uvs,
                                                   const pvr_poly_hdr_t *hdr, const pvr_poly_hdr_t *hdr_long,
                                                   int cull)
{
#if defined(__sh__) && !defined(MOON_DCSIM)
    const int meese = fast_asm;
#else
    const int meese = 0;
#endif
    const dcm_strip *s = d->s + u->first_strip;
    const dcm_pvert *pv = u->pv;
    const uint32_t *colour = d->colour;
    unsigned sent = 0;
    const shz_vec4_t zr = shz_xmtrx_read_row(2); /* the depth's row */
    const float r0 = zr.x, r1 = zr.y, r2 = zr.z, r3 = zr.w;
    const dcm_pvert *front = NULL; /* strips wholly in front, not sent yet: one call */
    unsigned front_n = 0;
    for (unsigned k = 0; k < u->ns; k++) {
        const int n = s[k].len & (SMALL - 1);
        /* only the depth */
        float least = 1e30f;
        for (int j = 0; j < n; j++) {
            const float w = r0 * pv[j].p[0] + r1 * pv[j].p[1] + r2 * pv[j].p[2] + r3;
            least = w < least ? w : least;
        }
        if (least >= NEAR_CLIP) { /* wholly in front: the loop, with the next ones */
            if (!front)
                front = pv;
            front_n += (unsigned)n;
            sent += (unsigned)n;
            pv += n;
            continue;
        }
        if (front_n) {
            header(hdr);
            run_send(front, front_n, sm, colour, uvs);
            front = NULL, front_n = 0;
        }
        for (int j = 0; j < n; j++) {
            shz_vec3_t p = shz_xmtrx_transform_point3(shz_vec3_init(pv[j].p[0], pv[j].p[1], pv[j].p[2]));
            buf[j].x = p.x, buf[j].y = p.y, buf[j].w = p.z;
        }
        header(hdr_long);
        for (int j = 0; j < n; j++) {
            pv_uv(&pv[j], uvs, &buf[j].u, &buf[j].v);
            buf[j].argb = colour[pv[j].colour & idx_mask];
        }
        for (int j = 0; j + 2 < n;) {
            const int in0 = buf[j].w >= NEAR_CLIP, in1 = buf[j + 1].w >= NEAR_CLIP, in2 = buf[j + 2].w >= NEAR_CLIP;
            if (!(in0 & in1 & in2)) {
                if (in0 | in1 | in2)
                    cut_triangle(&buf[j], j & 1, meese);
                j++;
                continue;
            }
            int e = j; /* triangles j .. e wholly in front */
            while (e + 3 < n && buf[e + 3].w >= NEAR_CLIP)
                e++;
            const int count = e - j + 3;
            if (cull && j & 1) /* keep the winding of a run from an odd triangle */
                emit_h(&buf[j], 0, meese), sent++;
            for (int i = 0; i < count; i++)
                emit_h(&buf[j + i], i == count - 1, meese);
            sent += (unsigned)count;
            j = e + 1;
        }
        pv += n;
    }
    if (front_n) {
        header(hdr);
        run_send(front, front_n, sm, colour, uvs);
    }
    return sent;
}

/* a look's headers and needs for this frame (draw_runs, the first run of it) */
static __attribute__((noinline)) void look_update(const dc_course *c, dc_look *L, int fog, int stamp)
{
    dc_tex *t = L->tex >= 0 && L->tex < c->ntex ? &c->tex[L->tex] : NULL;
    if (t)
        tex_need(c, t);
    const int pass = L->pass;
    int src = PVR_BLEND_SRCALPHA, dst = PVR_BLEND_INVSRCALPHA;
    if (pass == PASS_TR)
        gs_blend(L->blend, &src, &dst);
    L->slow = (t && !t->vram) || (pass == PASS_TR && (L->fixed || (fog && dst == PVR_BLEND_ONE)));
    if (!L->slow) {
        const int cull = (L->flags & DCM_STRIP_CULL) != 0, flat = pass == PASS_TR && L->flags & DCM_STRIP_NO_DEPTH;
        dc_tex *ht = t ? t : &untextured;
        L->hdr_long = *strip_header(ht, pass, src, dst, cull, flat, fog, 0, 0);
        L->hdr = L->sm && t ? *strip_header(ht, pass, src, dst, cull, flat, fog, 1, 0) : L->hdr_long;
    }
    L->stamp = stamp;
}

/* d's runs made, the first time it is drawn; 0: it cannot have them (not
   tried again) */
static __attribute__((noinline)) int runs_first(dc_set *d)
{
    static const dc_set *failed[DCM_ALL_SETS * 4];
    for (unsigned i = 0; i < sizeof failed / sizeof *failed; i++)
        if (failed[i] == d)
            return 0;
    d->runs = runs_build(d);
    if (!d->runs)
        for (unsigned i = 0; i < sizeof failed / sizeof *failed; i++)
            if (!failed[i]) {
                failed[i] = d;
                break;
            }
    return d->runs != NULL;
}

/* d by its runs (see dc_run); 0: it has none, draw_set's own way */
/* -O3 but no loop copies (unswitched, split, peeled): they doubled it, and it
   must stay small in the 8 KB code cache */
static DC_HOT __attribute__((noinline, optimize("no-unswitch-loops", "no-split-loops", "no-peel-loops",
                                          "no-version-loops-for-strides"))) int draw_runs(const dc_course *c, dc_set *d, const float m[12], int pass, cv **bufp, unsigned *capp)
{
    if (!d->runs && !runs_first(d))
        return 0;
    struct dc_runs *r = d->runs;
    uv_made = r->uv_made ? UV_MADE : 0; /* made just now, the first time */
    idx_mask = uv_made ? 0x3fffu : 0x7fffu;
    const unsigned ng = d->n.ngroups;
    if (r->maxlen > *capp) {
        cv *nb = realloc(*bufp, sizeof *nb * r->maxlen);
        if (!nb)
            return 0;
        *bufp = nb;
        *capp = r->maxlen;
    }
    cv *buf = *bufp;
    const int shows = !c->shapes ? -1 : d == &c->set[DCM_WORLD] ? 0 : d == &c->set[DCM_FAR] ? (int)c->set[DCM_WORLD].n.ngroups : -1;
    if (r->seen_frame != frame_no || r->seen_m != m) /* each group once a frame */
        runs_seen(c, d, m, shows);
    /* the frustum's sides as unit planes in the camera's space */
    const float lx = 1 / sqrtf(focal * focal + half_w * half_w), ly = 1 / sqrtf(focal_y * focal_y + half_h * half_h);
    const float ax = focal * lx, az = half_w * lx, by = focal_y * ly, bz = half_h * ly;
    const int fog = set_fog && fog_near > 0;
    const float guard_x = 4096 / focal, guard_y = 4096 / focal_y;
    unsigned sent = 0, xf = 0, fast = 0;
    const dc_look *last = NULL; /* the look of the header last sent */
    const int stamp = frame_no * 2 + fog;
    /* runs in front, one after another in memory with one header: one call */
    const dcm_pvert *batch = NULL;
    unsigned batch_n = 0;
    int batch_sm = 0;
    float batch_uv = 0;
#define FLUSH()                                                                                       \
    do {                                                                                              \
        if (batch_n)                                                                                  \
            run_send(batch, batch_n, batch_sm, d->colour, batch_uv);                                  \
        batch_n = 0;                                                                                  \
    } while (0)
    for (unsigned gi = 0; gi < ng; gi++) {
        const uint32_t a = r->first[pass * (ng + 1) + gi], b = r->first[pass * (ng + 1) + gi + 1];
        if (a == b || !r->seen[gi])
            continue;
        const dcm_grid *q = &d->grid[gi];
        const int inside = r->seen[gi] == 2;
        int loaded = 0; /* the matrix in XMTRX: 1 draw_set's, 2 the runs' loop's (run_matrix) */
        float pm[12];
        group_src gsrc = {NULL, d->pv ? d->pv[gi] : NULL, d->colour, q->uv_step, NULL};
        st->groups += pass == PASS_OP;
        for (int rr = 0; rr < 12; rr += 4) {
            pm[rr + 3] = m[rr] * q->origin[0] + m[rr + 1] * q->origin[1] + m[rr + 2] * q->origin[2] + m[rr + 3];
            for (int k = 0; k < 3; k++)
                pm[rr + k] = m[rr + k] * q->step;
        }
        for (uint32_t ri = a; ri < b; ri++) {
            const dc_run *u = &r->run[ri];
            __builtin_prefetch(u + 2); /* the records, in order: two ahead */
            dc_look *L = &r->look[u->look];
            if (L->flags & set_lamps)
                continue;
            int whole = inside;
            if (!inside) {
                const float x = m[0] * u->c[0] + m[1] * u->c[1] + m[2] * u->c[2] + m[3],
                            y = m[4] * u->c[0] + m[5] * u->c[1] + m[6] * u->c[2] + m[7],
                            z = m[8] * u->c[0] + m[9] * u->c[1] + m[10] * u->c[2] + m[11], rad = u->r;
                if (z + rad < NEAR_CLIP || ax * x + az * z < -rad || -ax * x + az * z < -rad ||
                    by * y + bz * z < -rad || -by * y + bz * z < -rad)
                    continue; /* wholly off */
                whole = z - rad >= NEAR_CLIP && fabsf(x) + rad <= guard_x * (z - rad) &&
                        fabsf(y) + rad <= guard_y * (z - rad);
            }
            xf += u->n;
            if (L->stamp != stamp)
                look_update(c, L, fog, stamp);
            if (L->slow) { /* strip by strip, with its tests */
                FLUSH();
                if (loaded != 1)
                    run_matrix(pm, 1), loaded = 1;
                sent += run_slow(c, d, u, buf, pass, &gsrc, fog);
                last = NULL;
                continue;
            }
            const int sm = L->sm && L->tex >= 0 && L->tex < c->ntex;
            if (!whole) { /* across the near plane: strips wholly in front by the loop */
                FLUSH();
                if (loaded != 2)
                    run_matrix(pm, 2), loaded = 2;
                unsigned got;
                got = run_clip(d, u, buf, sm, q->uv_step, &L->hdr, &L->hdr_long, (L->flags & DCM_STRIP_CULL) != 0);
                sent += got;
                fast += u->n;
                last = NULL;
                continue;
            }
            if (last != L) {
                if (!last_hdr || memcmp(last_hdr, &L->hdr, sizeof L->hdr)) { /* alike: sent once */
                    FLUSH();
                    header(&L->hdr);
                    st->strips++;
                }
                last = L;
            }
            if (loaded != 2) {
                FLUSH();
                run_matrix(pm, 2);
                loaded = 2;
            }
#ifdef MOON_DCSIM
            { /* the header in force is the one draw_set's way makes for this run */
                dc_tex *t = L->tex >= 0 && L->tex < c->ntex ? &c->tex[L->tex] : NULL;
                int src = PVR_BLEND_SRCALPHA, dst = PVR_BLEND_INVSRCALPHA;
                if (pass == PASS_TR)
                    gs_blend(L->blend, &src, &dst);
                const pvr_poly_hdr_t *want = strip_header(t ? t : &untextured, pass, src, dst,
                                                          (L->flags & DCM_STRIP_CULL) != 0,
                                                          pass == PASS_TR && L->flags & DCM_STRIP_NO_DEPTH, fog, sm, 0);
                static unsigned bad;
                if ((!last_hdr || memcmp(last_hdr, want, 32)) && bad++ < 10)
                    printf("DCSIM: run %u, header in force not its own\n", (unsigned)ri);
            }
#endif
            if (batch_n && batch + batch_n == u->pv && batch_n + u->n < 65536)
                batch_n += u->n;
            else {
                FLUSH();
                batch = u->pv;
                batch_n = u->n;
                batch_sm = sm;
                batch_uv = q->uv_step;
            }
            sent += u->n;
            fast += u->n;
        }
        FLUSH(); /* the next group has another matrix */
    }
#undef FLUSH
    st->verts += sent;
    dc_render_sent += sent;
    dc_prof_count[DCP_VERTS_3D] += sent;
    dc_prof_count[DCP_VERTS_FAST] += fast;
    dc_prof_count[DCP_VERTS_XFORM] += xf;
    fog_mode = fog ? FOG_TABLE : FOG_OFF;
    return 1;
}

/* A car's group wholly in front of the near plane (box_inside), lit, opaque
   or cut out: the same sums as draw_set's own way (light_vertex,
   reflect_vertex), without its tests on each vertex and each triangle, and
   each strip straight to the store queue. dc_render_fast_cars 0: draw_set's
   own way (the bench's comparison); 2: only groups wholly on the screen (to
   check against it in the simulator). */
int dc_render_fast_cars = 1;
int dc_render_car_skip; /* tools/vbench: 1 no light_vertex, 2 no reflect_vertex, 4 no lit_strip, 8 nothing sent,
                           16 no header (vertices still sent) */

/* every strip of the pass is of a kind fast_car_group does */
static int fast_car_ok(const dcm_strip *strips, unsigned ns, int pass, const model_light *light)
{
    if (pass == PASS_TR && light->nenv > 1) /* more maps: layers drawn again, draw_set's way */
        return 0;
    for (unsigned si = 0; si < ns; si++) {
        const dcm_strip *s = &strips[si];
        if (strip_pass(s) != pass || s->flags & set_lamps)
            continue;
        const int both = (s->flags & (DCM_STRIP_ENV | DCM_STRIP_PAINTED)) == (DCM_STRIP_ENV | DCM_STRIP_PAINTED);
        if (s->flags & DCM_STRIP_ENV && !both && pass != PASS_TR)
            return 0;
        if (both && !(light->nenv && light->env[0]->vram))
            return 0;
    }
    return 1;
}

static int box_on_screen(const dcm_group *g, const float m[12])
{
    uint32_t any = 0;
    for (int c = 0; c < 8; c++) {
        float p[3] = {c & 1 ? g->hi[0] : g->lo[0], c & 2 ? g->hi[1] : g->lo[1], c & 4 ? g->hi[2] : g->lo[2]};
        float x = m[0] * p[0] + m[1] * p[1] + m[2] * p[2] + m[3];
        float y = m[4] * p[0] + m[5] * p[1] + m[6] * p[2] + m[7];
        float z = m[8] * p[0] + m[9] * p[1] + m[10] * p[2] + m[11];
        float sx = focal * x, sy = focal_y * y;
        any |= (uint32_t)((sx < -half_w * z) | (sx > half_w * z) | (sy > half_h * z) | (sy < -half_h * z) |
                          (z < NEAR_CLIP));
    }
    return !any;
}

static __attribute__((noinline)) void fast_car_group(const dc_course *c, const dc_set *d, const dcm_group *g, const dcm_strip *strips,
                           cv *buf, int pass, const model_light *light)
{
    const dcm_vert *v = d->v + g->first_vert;
    const int fog = set_fog && fog_near > 0;
    const float cx = centre_x, cy = centre_y, ds = depth_scale;
    const float vertex = dc_sq_bits(PVR_CMD_VERTEX), eol = dc_sq_bits(PVR_CMD_VERTEX_EOL);
    unsigned at = 0, sent = 0, xf = 0;
    for (unsigned si = 0; si < g->nstrips; si++, at += (unsigned)(strips[si - 1].len & (SMALL - 1))) {
        const dcm_strip *s = &strips[si];
        const int n = s->len & (SMALL - 1);
        if (strip_pass(s) != pass || s->flags & set_lamps)
            continue;
        const int both = (s->flags & (DCM_STRIP_ENV | DCM_STRIP_PAINTED)) == (DCM_STRIP_ENV | DCM_STRIP_PAINTED);
        const int env = s->flags & DCM_STRIP_ENV && !both; /* a reflection layer (translucent) */
        const int painted = (s->flags & DCM_STRIP_PAINTED) != 0, cull = (s->flags & DCM_STRIP_CULL) != 0;
        dc_tex *t = both || env ? (light->nenv ? light->env[0] : NULL)
                                : s->tex >= 0 && s->tex < c->ntex ? &c->tex[s->tex] : NULL;
        if (env && (!t || !s->mat))
            continue;
        const dcm_vert *sv = v + at;
        for (int j = 0; j < n; j++) {
            cv *o = &buf[j];
            shz_vec3_t q = shz_xmtrx_transform_point3(shz_vec3_init(sv[j].x, sv[j].y, sv[j].z));
            float iz = shz_invf_fsrra(q.z);
            o->x = cx + q.x * iz;
            o->y = cy - q.y * iz;
            o->z = iz * ds;
            o->w = q.z;
            o->u = sv[j].u;
            o->v = sv[j].v;
            o->argb = sv[j].argb;
            o->off = 0;
        }
        xf += (unsigned)n;
        if ((s->mat || both) && d->nrm) {
            const dcm_mat *k = s->mat ? &d->mat[s->mat - 1] : NULL;
            lit lk;
            if (!env && k && !(dc_render_car_skip & 4))
                lit_strip(&lk, k, light);
            const int8_t(*nb)[4] = &d->nrm[g->first_vert + at];
            for (int j = 0; j < n; j++) {
                if (env) {
                    if (!(dc_render_car_skip & 2))
                        reflect_vertex(&buf[j], &sv[j], nb[j], k->diffuse, light, light->env_weight[0]);
                    continue;
                }
                if (k && !(dc_render_car_skip & 1))
                    light_vertex(&buf[j], nb[j], &lk, painted);
                if (both && !(dc_render_car_skip & 2)) {
                    const float u = sv[j].u, much[3] = {u, u, u};
                    uint32_t cc = buf[j].argb, a = cc >> 24;
                    if (pass == PASS_TR) /* the paint by its alpha, the reflection whole */
                        cc = (cc >> 16 & 255) * a / 255 << 16 | (cc >> 8 & 255) * a / 255 << 8 | (cc & 255) * a / 255;
                    buf[j].off = cc;
                    reflect_vertex(&buf[j], &sv[j], nb[j], much, light, light->env_weight[0]);
                }
            }
        }
        small = (s->len & SMALL) != 0;
        if ((both || env) && t && !t->clamp) { /* as draw_set: within one half of the map, from the other side */
            float lo[2] = {1, 1}, hi[2] = {0, 0};
            for (int j = 0; j < n; j++) {
                lo[0] = buf[j].u < lo[0] ? buf[j].u : lo[0], hi[0] = buf[j].u > hi[0] ? buf[j].u : hi[0];
                lo[1] = buf[j].v < lo[1] ? buf[j].v : lo[1], hi[1] = buf[j].v > hi[1] ? buf[j].v : hi[1];
            }
            small = t->w <= 128 && t->h <= 128 && (hi[0] < .5f || lo[0] > .5f) && (hi[1] < .5f || lo[1] > .5f);
            for (int j = 0; small && j < n; j++) {
                buf[j].u -= lo[0] > .5f;
                buf[j].v -= lo[1] > .5f;
            }
        }
        if (t && !both && !env)
            tex_need(c, t);
        if (!t || !t->vram)
            small = 0;
        if (t && !t->vram)
            for (int j = 0; j < n; j++) {
                uint32_t a = buf[j].argb, b = t->tint;
                buf[j].argb = (a & 0xff000000u) | ((a >> 16 & 255) * (b >> 16 & 255) / 255) << 16 |
                              ((a >> 8 & 255) * (b >> 8 & 255) / 255) << 8 | (a & 255) * (b & 255) / 255;
            }
        int src = PVR_BLEND_SRCALPHA, dst = PVR_BLEND_INVSRCALPHA;
        if (pass == PASS_TR) {
            gs_blend(s->blend, &src, &dst);
            if (env) {
                src = PVR_BLEND_SRCALPHA;
                dst = PVR_BLEND_ONE;
            } else if (both) {
                src = t ? PVR_BLEND_ONE : src;
            } else if ((s->blend >> 4 & 3) == 2) { /* C = FIX: the strip's alpha */
                uint32_t a = s->fixed_alpha >= 128 ? 255u : (uint32_t)s->fixed_alpha * 2u;
                for (int j = 0; j < n; j++)
                    buf[j].argb = (buf[j].argb & 0xffffffu) | a << 24;
            }
        }
        const int fade = fog && pass == PASS_TR && dst == PVR_BLEND_ONE;
        dc_tex *ht = t && t->vram ? t : &untextured;
        const int offset = both && t;
        if (offset)
            ht = painted_map(t, pass);
        if (dc_render_car_skip & 8)
            continue;
        if (!(dc_render_car_skip & 16))
            header(strip_header(ht, pass, src, dst, cull, 0, fog && !fade, small, offset));
        st->strips++;
        for (int j = 0; j < n; j++) {
            const cv *o = &buf[j];
            word u = {o->u}, w = {o->v};
            uint32_t argb = o->argb;
            if (small) {
                u.u = ((u.u + 0x8000u) & 0xffff0000u) | (w.u + 0x8000u) >> 16;
                w.u = 0;
            }
            if (fade && o->w > fog_near) { /* as emit */
                float a = (1.0f - fog_floor) * (1.0f - fog_near * o->z / depth_scale);
                uint32_t p = argb & 0xff000000u;
                for (int k = 0; k < 3; k++)
                    p |= (uint32_t)((float)(argb >> (16 - 8 * k) & 255) * (1.0f - a)) << (16 - 8 * k);
                argb = p;
            }
            dc_sq_vertex(pvr_dr_target(), j == n - 1 ? eol : vertex, o->x, o->y, o->z, u.f, w.f, dc_sq_bits(argb),
                         dc_sq_bits(o->off));
        }
        sent += (unsigned)n;
    }
    small = 0;
    fog_mode = fog ? FOG_TABLE : FOG_OFF;
    st->verts += sent;
    dc_render_sent += sent;
    dc_prof_count[DCP_VERTS_3D] += sent;
    dc_prof_count[DCP_VERTS_FAST] += sent;
    dc_prof_count[DCP_VERTS_XFORM] += xf;
}

/* draw_set's own way for one group, strip by strip with every test: cars that
   fast_car_group does not take, shadows, the shine's mask, rooms. A function
   of its own: within draw_set it made one of 18 KB, more than twice the SH4's
   8 KB code cache, its halves pushing each other out. */
static void __attribute__((noinline)) old_group(const dc_course *c, const dc_set *d, const dcm_group *g,
                                                const dcm_strip *strips, cv *buf, const dcm_vert *v,
                                                group_src gsrc, int pass, const model_light *light)
{
    cv *sv = buf;
    int map = 0; /* a reflection strip comes round once for each map */
    unsigned done = ~0u; /* the strip whose vertices are on the screen already */
    for (unsigned si = 0; si < g->nstrips; si++) {
        const dcm_strip *s = &strips[si];
        int n = s->len & (SMALL - 1);
        /* a car's surface with its paint and its reflection in one: further
           maps (another place's, while they change) go on it as layers */
        int both = (s->flags & (DCM_STRIP_ENV | DCM_STRIP_PAINTED)) == (DCM_STRIP_ENV | DCM_STRIP_PAINTED);
        int own = strip_pass(s) == pass;
        if (both && !own && pass == PASS_TR && !map)
            map = 1;
        if ((!own && !map) || s->flags & set_lamps) {
            sv += n;
            continue;
        }
        dc_tex *t = s->tex >= 0 && s->tex < c->ntex ? &c->tex[s->tex] : NULL;
        int surface = both && !map, env = s->flags & DCM_STRIP_ENV && !surface, cull = (s->flags & DCM_STRIP_CULL) != 0;
        if (env) {
            t = light && map < light->nenv ? light->env[map] : NULL;
            if (!t || (!s->mat && !both)) {
                map = 0;
                sv += n;
                continue;
            }
        }
        if (done != si) { /* once, though it comes round for more maps */
            transform(&gsrc, buf, (unsigned)(sv - buf), (unsigned)n);
            done = si;
        }
        const int painted = light && s->flags & DCM_STRIP_PAINTED;
        if (surface && light && light->nenv && light->env[0]->vram)
            t = light->env[0];
        if (light && (s->mat || both) && d->nrm) {
            draw_push(SWP_DRAW_LIGHT);
            const dcm_mat *k = s->mat ? &d->mat[s->mat - 1] : NULL;
            lit lk;
            if (!env && k)
                lit_strip(&lk, k, light);
            unsigned at = (unsigned)(sv - buf);
            for (int j = 0; j < n; j++) {
                const int8_t *nb = d->nrm[g->first_vert + at + j];
                const float u = v[at + j].u, much[3] = {u, u, u};
                if (env && !both) {
                    reflect_vertex(&sv[j], &v[at + j], nb, k->diffuse, light, light->env_weight[map]);
                    continue;
                }
                if (!env && k)
                    light_vertex(&sv[j], nb, &lk, painted);
                if (surface && !t)
                    continue;
                if (both) {
                    uint32_t c = sv[j].argb, a = c >> 24;
                    if (pass == PASS_TR && surface) /* the paint by its alpha, the reflection whole */
                        c = (c >> 16 & 255) * a / 255 << 16 | (c >> 8 & 255) * a / 255 << 8 | (c & 255) * a / 255;
                    sv[j].off = c;
                    sv[j].argb |= surface ? 0 : 0xff000000u;
                    reflect_vertex(&sv[j], &v[at + j], nb, much, light, light->env_weight[map]);
                }
            }
            draw_pop();
        }
        small = (s->len & SMALL) != 0;
        if ((env || surface) && t && !t->clamp) { /* u and v are within the map: those past its middle, from the other side */
            float lo[2] = {1, 1}, hi[2] = {0, 0};
            for (int j = 0; j < n; j++) {
                lo[0] = sv[j].u < lo[0] ? sv[j].u : lo[0], hi[0] = sv[j].u > hi[0] ? sv[j].u : hi[0];
                lo[1] = sv[j].v < lo[1] ? sv[j].v : lo[1], hi[1] = sv[j].v > hi[1] ? sv[j].v : hi[1];
            }
            /* below a half they are off by 1/1024 at most */
            small = t->w <= 128 && t->h <= 128 &&
                    (hi[0] < .5f || lo[0] > .5f) && (hi[1] < .5f || lo[1] > .5f);
            for (int j = 0; small && j < n; j++) {
                sv[j].u -= lo[0] > .5f;
                sv[j].v -= lo[1] > .5f;
            }
        }
        if (t && !env && !surface)
            tex_need(c, t);
        if (!t || !t->vram)
            small = 0;
        if (t && !t->vram) /* not in VRAM: its average colour, modulated */
            for (int j = 0; j < n; j++) {
                uint32_t a = sv[j].argb, b = t->tint;
                sv[j].argb = (a & 0xff000000u) |
                             ((a >> 16 & 255) * (b >> 16 & 255) / 255) << 16 |
                             ((a >> 8 & 255) * (b >> 8 & 255) / 255) << 8 |
                             (a & 255) * (b & 255) / 255;
            }
        int src = PVR_BLEND_SRCALPHA, dst = PVR_BLEND_INVSRCALPHA;
        if (set_mask)
            src = dst = PVR_BLEND_ONE;
        else if (pass == PASS_TR) {
            gs_blend(s->blend, &src, &dst);
            if (env) {
                src = PVR_BLEND_SRCALPHA;
                dst = PVR_BLEND_ONE;
            } else if (surface) {
                src = t ? PVR_BLEND_ONE : src;
            } else if ((s->blend >> 4 & 3) == 2) { /* C = FIX: the strip's alpha */
                uint32_t a = s->fixed_alpha >= 128 ? 255u : (uint32_t)s->fixed_alpha * 2u;
                for (int j = 0; j < n; j++)
                    sv[j].argb = (sv[j].argb & 0xffffffu) | a << 24;
            }
        }
        if (set_bright != 1 || set_opacity != 1)
            for (int j = 0; j < n; j++) {
                float c[3];
                for (int k = 0; k < 3; k++)
                    c[k] = (float)(sv[j].argb >> (16 - 8 * k) & 255) * set_bright / 255.0f;
                sv[j].argb = pack(c, (uint32_t)((float)(sv[j].argb >> 24) * set_opacity) << 24);
            }
        fog_mode = !set_fog || fog_near <= 0 ? FOG_OFF
                   : pass == PASS_TR && dst == PVR_BLEND_ONE ? FOG_FADE : FOG_TABLE;
        dc_tex *ht = t && t->vram ? t : &untextured;
        int hpass = set_opacity != 1 ? PASS_TR : pass,
            flat = pass == PASS_TR && s->flags & DCM_STRIP_NO_DEPTH && !light ? 1 : 0;
        const int offset = surface && t;
        if (offset)
            ht = painted_map(t, pass);
        draw_push(SWP_DRAW_SEND);
        send_strip(sv, n, ht, hpass, src, dst, cull, flat, offset);
        draw_pop();
        if (light && (env || surface) && pass == PASS_TR && ++map < light->nenv) {
            si--;
            continue;
        }
        map = 0;
        sv += n;
    }
}

static void draw_set(const dc_course *c, const dc_set *d, const float m[12], int pass,
                     const model_light *light, const float *shadow)
{
    static cv *buf;
    static unsigned cap;
    /* which of the .vis file's groups are the set's, -1 none */
    int shows = !c->shapes ? -1 : d == &c->set[DCM_WORLD] ? 0 : d == &c->set[DCM_FAR] ? (int)c->set[DCM_WORLD].n.ngroups : -1;
    const int plain = dc_render_plain && !light && !shadow && !set_mask && set_bright == 1 && set_opacity == 1 &&
                      flat_z <= 0 && d->pv;
    uv_made = d->runs && d->runs->uv_made ? UV_MADE : 0;
    idx_mask = uv_made ? 0x3fffu : 0x7fffu;
    if (plain && dc_render_runs && set_part < 0 && draw_runs(c, (dc_set *)d, m, pass, &buf, &cap))
        return;
    for (unsigned gi = 0; gi < d->n.ngroups; gi++) {
        const dcm_group *g = &d->g[gi];
        if (!(d->pass[gi] & 1u << pass) || (set_part >= 0 && g->model != (uint32_t)set_part) ||
            (c->sight.data && d == &c->set[DCM_WORLD] && !c->shown[g->model]) ||
            (shows >= 0 && !dc_shapes_shows(c->shapes, (uint32_t)shows + gi)) || !box_visible(g, m))
            continue;
        const dcm_strip *strips = d->gs ? d->gs[gi] : d->s + g->first_strip;
        if (d->gs && !strips)
            continue; /* could not be had */
        st->groups += pass == PASS_OP;
        if (g->nverts > cap) {
            cv *nb = realloc(buf, sizeof *buf * g->nverts);
            if (!nb)
                return;
            buf = nb;
            cap = g->nverts;
        }
        /* the matrix for the group's vertices: each strip's go through it
           only when the strip is drawn in this pass (transform) */
        const dcm_vert *v = d->v ? d->v + g->first_vert : NULL;
        group_src gsrc = {v, d->pv ? d->pv[gi] : NULL, d->colour, 0, shadow};
        float pm[12];
        const float *mm = m;
        if (gsrc.pv) { /* the matrix from the group's grid */
            const dcm_grid *q = &d->grid[gi];
            gsrc.uv = q->uv_step;
            for (int r = 0; r < 12; r += 4) {
                pm[r + 3] = m[r] * q->origin[0] + m[r + 1] * q->origin[1] + m[r + 2] * q->origin[2] + m[r + 3];
                for (int k = 0; k < 3; k++)
                    pm[r + k] = m[r + k] * q->step;
            }
            mm = pm;
        }
        const shz_vec4_t r0 = {.x = mm[0] * focal, .y = mm[1] * focal, .z = mm[2] * focal, .w = mm[3] * focal},
                         r1 = {.x = mm[4] * focal_y, .y = mm[5] * focal_y, .z = mm[6] * focal_y, .w = mm[7] * focal_y},
                         r2 = {.x = mm[8], .y = mm[9], .z = mm[10], .w = mm[11]};
        shz_xmtrx_load_rows_3x4(&r0, &r1, &r2);
        if (plain) {
            if (dc_render_plain > 1 && box_inside(g, m))
                fast_group(c, g, strips, &gsrc, buf, pass);
            else
                plain_group(c, g, strips, &gsrc, buf, pass);
            continue;
        }
        if (dc_render_fast_cars && light && !shadow && !set_mask && set_bright == 1 && set_opacity == 1 &&
            flat_z <= 0 && !one_list && d->v && d->nrm &&
            (dc_render_fast_cars > 1 ? box_on_screen(g, m) : box_inside(g, m)) &&
            fast_car_ok(strips, g->nstrips, pass, light)) {
            fast_car_group(c, d, g, strips, buf, pass, light);
            continue;
        }
        old_group(c, d, g, strips, buf, v, gsrc, pass, light);
    }
    small = 0;
}

static float cam_m[12], sky_m[12];
static dc_cam cur_cam;

/* The frame's sets, drawn once per list by dc_render_end. */
typedef struct {
    const dc_course *c;
    const dc_set *d;
    float m[12], depth_scale;
    int light; /* lights[]'s index, -1 unlit */
    int is_shadow, part, lamps;
    float shadow[4], bright, opacity;
} queued;
static model_light lights[128];
static int nlights;
static queued queue[256];
static int nqueue;
static int sheen_at; /* before which of them the road's sheen is drawn, -1 none */
static const dc_course *sheen_of, *smoke_of;
enum { SMOKE = 400 };
static race_smoke_quad smoke[SMOKE];
static int nsmoke, smoke_add;

static void enqueue(const dc_course *c, const dc_set *d, const float m[12], float scale)
{
    if (nqueue == (int)(sizeof queue / sizeof queue[0]) || !d->n.ngroups)
        return;
    queued *q = &queue[nqueue++];
    q->c = c;
    q->d = d;
    memcpy(q->m, m, sizeof q->m);
    q->depth_scale = scale;
    q->light = -1;
    q->is_shadow = q->lamps = 0;
    q->part = -1;
    q->bright = q->opacity = 1;
}

void dc_render_begin(const dc_cam *cam, dc_stats *stats)
{
#if defined(__sh__) && !defined(MOON_DCSIM)
    static int checked;
    if (!checked)
        checked = 1, fast_asm = fast_check();
#endif
    static dc_stats dummy;
    st = stats ? stats : &dummy;
    memset(st, 0, sizeof *st);
    focal = cam->focal;
    focal_y = cam->focal_y;
    cur_cam = *cam;
    /* world -> camera rows; the sky is centred on the eye */
    for (int k = 0; k < 3; k++) {
        const float *a = k == 0 ? cam->r : k == 1 ? cam->u : cam->f;
        for (int j = 0; j < 3; j++)
            cam_m[k * 4 + j] = sky_m[k * 4 + j] = a[j];
        cam_m[k * 4 + 3] = -(a[0] * cam->eye[0] + a[1] * cam->eye[1] + a[2] * cam->eye[2]);
        sky_m[k * 4 + 3] = 0;
    }
    nqueue = nlights = nsmoke = 0;
    sheen_at = -1;
    frame_no++;
    SWP_VOID(SWP_TEXTURES, close_gaps());
    fog_near = 0;
    dc_render_viewport(320, 240);
}

void dc_render_viewport(float x, float y)
{
    centre_x = x;
    centre_y = y;
    half_w = x > 320 ? x : 640 - x;
    half_h = y > 240 ? y : 480 - y;
}

void dc_render_room(const dc_course *room, float bright, float opacity)
{
    int before = nqueue;
    if (room && opacity > 0)
        /* behind flat_z; each a little before the last, whose strips may run
           another way and so round to other depths */
        enqueue(room, &room->set[DCM_WORLD], cam_m, 0.256f * (1.0f + 0.004f * (float)before));
    if (nqueue > before) {
        queue[before].bright = bright;
        queue[before].opacity = opacity;
    }
}

void dc_render_course(const dc_course *c)
{
    if (!c)
        return;
    for (int i = 0; i < c->ntex; i++)
        st->tex_missing += !c->tex[i].vram && !c->tex[c->tex[i].own].data;
    /* the sky dome (40 m) behind everything, then the rest with its depth
       scaled up past it (the GL renderer clears depth) */
    if (c->sight.data) { /* the models authored for where the eye is */
        const uint8_t *list = gt4_course_vision_select(&c->sight, cur_cam.eye, NULL);
        memset(c->shown, list == NULL, (size_t)c->nmodels);
        for (int i = 0, n = list ? list[0] | list[1] << 8 : 0; i < n; i++)
            c->shown[list[2 + i * 2] | list[3 + i * 2] << 8] = 1;
        if (c->shapes) {
            const dc_set *d = &c->set[DCM_WORLD];
            dc_shapes_frame(c->shapes, cur_cam.eye, list);
            for (unsigned i = 0; d->gs && i < d->n.ngroups; i++)
                if (c->shown[d->g[i].model] && dc_shapes_shows(c->shapes, i) && box_visible(&d->g[i], cam_m))
                    dc_shapes_need(c->shapes, i);
            SWP_VOID(SWP_TEXTURES, dc_shapes_wait(c->shapes));
        }
    }
    fog_near = c->light.fog_distance;
    fog_floor = c->light.fog_max < 0 ? 0 : c->light.fog_max > 1 ? 1 : c->light.fog_max;
    for (int k = 0; k < 3; k++)
        fog_col[k] = c->light.fog_rgb[k] > 1 ? 1 : c->light.fog_rgb[k];
    haze_table();
    enqueue(c, &c->set[DCM_SKY], sky_m, 1.0f);
    enqueue(c, &c->set[DCM_FAR], cam_m, COURSE_DEPTH);
    enqueue(c, &c->set[DCM_WORLD], cam_m, COURSE_DEPTH);
    if (c->picture) { /* after the world, before the cars' shadows */
        sheen_at = nqueue;
        sheen_of = c;
    }
}

/* The lights race_lights.c found for a car, turned into its space. */
static int road_under(const dc_course *crs, const float pos[3])
{
    int triangle = -1;
    float y;
    gt4_course_surface_triangle(crs->surface, pos[0], pos[2], pos[1] + 5, &y, NULL, &triangle);
    return triangle;
}

static void add_env(model_light *l, const dc_course *crs, float weight)
{
    int env = crs ? crs->light.env_tex : -1;
    if (env < 0 || env >= crs->ntex || !tex_need(crs, &crs->tex[env]) || l->nenv == 4 || weight <= 0)
        return;
    memcpy(l->env_color, crs->light.env_color, sizeof l->env_color);
    l->env[l->nenv] = &crs->tex[env];
    l->env_weight[l->nenv++] = weight;
}

static void light_model(const dc_course *crs, const r3d_lights *in, const float pos[3],
                        const float rot[9], model_light *l)
{
    float view[3], d[3];
    memset(l, 0, sizeof *l);
    for (int k = 0; k < 3; k++)
        d[k] = cur_cam.eye[k] - pos[k];
    for (int k = 0; k < 3; k++) { /* world to model: the transpose */
        l->eye[k] = rot[k] * d[0] + rot[3 + k] * d[1] + rot[6 + k] * d[2];
        view[k] = -(rot[k] * cur_cam.f[0] + rot[3 + k] * cur_cam.f[1] + rot[6 + k] * cur_cam.f[2]);
    }
    memcpy(l->rot, rot, sizeof l->rot);
    for (unsigned i = 0; i < (unsigned)in->count; i++) {
        const float *w = in->direction[i];
        float len = sqrtf(dot(w, w));
        for (int k = 0; k < 3; k++)
            l->ambient[k] += in->ambient[i][k];
        if (len < 1e-6f)
            continue;
        int n = l->n++;
        for (int k = 0; k < 3; k++) {
            l->dir[n][k] = (rot[k] * w[0] + rot[3 + k] * w[1] + rot[6 + k] * w[2]) / len;
            l->half[n][k] = l->dir[n][k] + view[k];
            l->diffuse[n][k] = in->diffuse[i][k];
            l->specular[n][k] = in->specular[i][k];
        }
        len = sqrtf(dot(l->half[n], l->half[n]));
        for (int k = 0; k < 3; k++)
            l->half[n][k] = len > 1e-6f ? l->half[n][k] / len : 0;
    }
    l->limit = in->vertex_limit;
    add_env(l, crs, 1);
}

/* the lights on something standing at pos, rot (and scaled): lights[]'s index */
static int light_at(const dc_course *crs, const r3d_lights *lit, const float pos[3],
                    const float rot[9], float scale)
{
    if (!lit || nlights == (int)(sizeof lights / sizeof lights[0]))
        return -1;
    model_light *l = &lights[nlights];
    light_model(crs, lit, pos, rot, l);
    for (int k = 0; k < 3; k++)
        l->eye[k] /= scale;
    return nlights++;
}

static void enqueue_part(const dc_course *mdl, int part, const float pos[3], const float rot[9],
                         float scale, int light, int brake)
{
    if (!(mdl->parts & 1u << part))
        return;
    /* camera = A (rot p + pos - eye): rows A rot, translation A (pos - eye) */
    float m[12], d[3] = {pos[0] - cur_cam.eye[0], pos[1] - cur_cam.eye[1], pos[2] - cur_cam.eye[2]};
    for (int k = 0; k < 3; k++) {
        const float *a = &cam_m[k * 4];
        for (int j = 0; j < 3; j++)
            m[k * 4 + j] = (a[0] * rot[j] + a[1] * rot[3 + j] + a[2] * rot[6 + j]) * scale;
        m[k * 4 + 3] = a[0] * d[0] + a[1] * d[1] + a[2] * d[2];
    }
    int before = nqueue;
    enqueue(mdl, &mdl->set[DCM_WORLD], m, 256.0f);
    if (nqueue == before)
        return;
    queue[before].part = part;
    queue[before].lamps = brake ? DCM_STRIP_LAMP_OFF : DCM_STRIP_LAMP_ON;
    queue[before].light = light;
}

/* out = a * b, at = a * p + pos: a frame inside another */
static void frame_in(const float a[9], const float pos[3], const float b[9], const float p[3],
                     float out[9], float at[3])
{
    for (int i = 0; i < 3; i++) {
        at[i] = pos[i] + a[i * 3] * p[0] + a[i * 3 + 1] * p[1] + a[i * 3 + 2] * p[2];
        for (int j = 0; j < 3; j++)
            out[i * 3 + j] = a[i * 3] * b[j] + a[i * 3 + 1] * b[3 + j] + a[i * 3 + 2] * b[6 + j];
    }
}

static void dc_render_parts(const dc_course *mdl, const dc_course *crs, const r3d_lights *lit,
                            const float pos[3], const float rot[9], const float wheels[4][3],
                            int brake);
void dc_render_model(const dc_course *mdl, const dc_course *crs, const float pos[3],
                     const float rot[9], const float wheels[4][3], int brake, float sun, float level)
{
    if (!mdl)
        return;
    /* the lights by the road under the car: the sun, or the nearest lamps */
    r3d_lights found, *lit = NULL;
    if (crs && race_lights_sample(&crs->road, road_under(crs, pos), pos, sun, level, &found))
        lit = &found;
    dc_render_parts(mdl, crs, lit, pos, rot, wheels, brake);
}

static void dc_render_parts(const dc_course *mdl, const dc_course *crs, const r3d_lights *lit,
                            const float pos[3], const float rot[9], const float wheels[4][3],
                            int brake)
{
    float p[3], r[9];
    int light = light_at(crs, lit, pos, rot, 1);
    enqueue_part(mdl, DCM_BODY, pos, rot, 1, light, brake);
    enqueue_part(mdl, mdl->wing ? DCM_MOUNT : DCM_STOCK, pos, rot, 1, light, brake);
    if (mdl->wing) { /* scaled and placed on the body, leaning with it (dcm_fit) */
        const float *w = mdl->fit.wing, sn = mdl->fit.pose[0], cs = mdl->fit.pose[1];
        const float lean[9] = {1, 0, 0, 0, cs, sn, 0, -sn, cs};
        const float at[3] = {w[0], cs * w[1] + sn * w[2] + mdl->fit.pose[2], cs * w[2] - sn * w[1]};
        float scale = w[3] > 1e-4f ? w[3] : 1;
        frame_in(rot, pos, lean, at, r, p);
        enqueue_part(mdl->wing, 0, p, r, scale, light_at(crs, lit, p, r, scale), brake);
    }
    /* race_view.c's wheel_place: about the hub, lifted; the brake before
       its wheel, steered but not turning; the tyre before its rim */
    for (int i = 0; i < 4; i++)
        for (int turning = 0; turning < 2; turning++) {
            if (!(mdl->parts & (turning ? 1u << (DCM_WHEEL + i) | 1u << (DCM_RIM + i) : 1u << (DCM_BRAKE + i))))
                continue;
            float cy = cosf(wheels[i][0]), sy = sinf(wheels[i][0]);
            float cx = turning ? cosf(wheels[i][1]) : 1, sx = turning ? sinf(wheels[i][1]) : 0;
            const float local[9] = {cy, sy * sx, sy * cx, 0, cx, -sx, -sy, cy * sx, cy * cx};
            const float hub[3] = {mdl->hub[i][0], mdl->hub[i][1] + wheels[i][2], mdl->hub[i][2]};
            frame_in(rot, pos, local, hub, r, p);
            light = light_at(crs, lit, p, r, 1);
            enqueue_part(mdl, (turning ? DCM_WHEEL : DCM_BRAKE) + i, p, r, 1, light, brake);
            const float *tyre = mdl->fit.tyre[i];
            if (!turning)
                continue;
            if (!mdl->wheel || !(tyre[2] > 0)) {
                enqueue_part(mdl, DCM_RIM + i, p, r, 1, light, brake);
                continue;
            }
            for (int k = 0; k < 3; k++) /* a fitted rim stands at the tyre's outer side */
                p[k] += r[k * 3] * (i & 1 ? -.5f : .5f) * tyre[0];
            enqueue_part(mdl->wheel, i & 1, p, r, tyre[2], light_at(crs, lit, p, r, tyre[2]), brake);
        }
}

/* The car's shadow on the ground (race_view.c's draw_shadow): pos and rot
   the ground's frame under the car; its shape laid flat along the sun, then
   the dark patch under it. */
static void enqueue_shadow(const dc_course *mdl, int set, const float pos[3], const float rot[9],
                           const float *way, const float rgb[3], float alpha)
{
    float r[9], m[12], d[3], flat[3] = {0, 0, 0};
    if (!(alpha > 0))
        return;
    memcpy(r, rot, sizeof r);
    if (way) { /* laid flat along the light */
        for (int c = 0; c < 3; c++)
            for (int k = 0; k < 3; k++)
                flat[c] += rot[k * 3 + c] * way[k];
        for (int k = 0; k < 3; k++)
            r[k * 3 + 1] = rot[k * 3] * flat[0] + rot[k * 3 + 2] * flat[2];
    }
    for (int k = 0; k < 3; k++)
        d[k] = pos[k] + rot[k * 3 + 1] * 0.02f - cur_cam.eye[k];
    for (int k = 0; k < 3; k++) {
        const float *a = &cam_m[k * 4];
        for (int j = 0; j < 3; j++)
            m[k * 4 + j] = a[0] * r[j] + a[1] * r[3 + j] + a[2] * r[6 + j];
        m[k * 4 + 3] = a[0] * d[0] + a[1] * d[1] + a[2] * d[2];
    }
    int before = nqueue;
    /* a little nearer, so the road's own triangles do not cut it */
    enqueue(mdl, &mdl->set[set], m, 256.0f * 1.003f);
    if (nqueue == before)
        return;
    queue[before].is_shadow = 1;
    memcpy(queue[before].shadow, rgb, 3 * sizeof *rgb);
    queue[before].shadow[3] = alpha;
}

void dc_render_shadow(const dc_course *mdl, const dc_course *crs, const float pos[3],
                      const float rot[9], float sun, float level)
{
    if (!mdl || !crs)
        return;
    const dcm_light *l = &crs->light;
    race_lamp_shadows lamps;
    /* one volume for each of the two nearest lamps, else the sun's */
    race_lights_shadows(&crs->road, road_under(crs, pos), pos, NULL, 0, &lamps);
    for (int i = 0; lamps.count >= 2 && i < 2; i++)
        enqueue_shadow(mdl, DCM_CAST, pos, rot, lamps.lamp[i].way, lamps.lamp[i].rgb,
                       lamps.lamp[i].alpha);
    if (!lamps.count)
        enqueue_shadow(mdl, DCM_CAST, pos, rot, l->shadow_way, l->shadow_rgb,
                       l->shadow_alpha * (sun * (l->shadow_sun - l->shadow_shade) + l->shadow_shade) *
                           level);
    enqueue_shadow(mdl, DCM_CONTACT, pos, rot, NULL, l->shadow_rgb, l->shadow_alpha);
    static const float none[3];
    enqueue_shadow(mdl, DCM_GLOW, pos, rot, NULL, none, l->glow_alpha);
}

void dc_render_show_car(const dc_course *mdl, const r3d_lights *lit, const float pos[3],
                        const float rot[9], dc_course *const rooms[4], const float weight[4],
                        const float way[3], float cast, float contact)
{
    static const float still[4][3], black[3];
    int first = nlights;
    if (!mdl)
        return;
    dc_render_parts(mdl, NULL, lit, pos, rot, still, 0);
    for (int i = first; i < nlights; i++)
        for (int k = 0; k < 4; k++)
            add_env(&lights[i], rooms[k], weight[k]);
    if (way)
        enqueue_shadow(mdl, DCM_CAST, pos, rot, way, black, cast);
    enqueue_shadow(mdl, DCM_CONTACT, pos, rot, NULL, black, contact);
}

const gt4_course *dc_course_road(const dc_course *c)
{
    return c && c->surface ? &c->road : NULL;
}

static int missing(const dc_course *c);
int dc_course_missing(const dc_course *c)
{
    return c ? missing(c) + missing(c->wheel) + missing(c->wing) : 0;
}
static int missing(const dc_course *c)
{
    int n = 0;
    for (int i = 0; c && i < c->ntex; i++)
        n += !c->tex[i].vram && !c->tex[c->tex[i].own].data;
    return n;
}

static void header_again(void)
{
    last_hdr = NULL;
}

/* ---- the road's sheen and the tyres' smoke -------------------------------- */

static int picture_ready; /* for this frame */

/* The mirrored scenery from the same eye into the course's small picture, in a
   scene of its own before the frame's (race_view.c's road_sheen). */
static void draw_picture(const dc_course *c)
{
    static const int lists[PASSES] = {PVR_LIST_OP_POLY, PVR_LIST_PT_POLY, PVR_LIST_TR_POLY};
    float keep[8] = {focal, focal_y, centre_x, centre_y, half_w, half_h, fog_near, fog_floor};
    float col[3], wide = (float)c->picture_w, tall = (float)c->picture_h;
    const dcm_sheen *h = &c->sheen;
    memcpy(col, fog_col, sizeof col);
    /* the haze is one table for the whole PVR: each scene's
       drawing must be over before the next one's is set */
    swp_push(SWP_WAIT_SHINE_LAST);
    dc_pvr_wait_render();
    swp_pop();
    if (pvr_scene_begin_rtt(c->picture, (uint32_t)c->picture_w, (uint32_t)c->picture_h,
                            (uint32_t)c->picture_w))
        return;
    focal *= wide / 640;
    focal_y *= tall / 480;
    centre_x = half_w = wide / 2;
    centre_y = half_h = tall / 2;
    fog_near = h->fog_distance;
    fog_floor = h->fog_max < 0 ? 0 : h->fog_max > 1 ? 1 : h->fog_max;
    memcpy(fog_col, h->fog_rgb, sizeof fog_col);
    haze_table();
    set_part = -1;
    set_lamps = 0;
    set_bright = set_opacity = 1;
    for (int pass = 0; pass < PASSES; pass++) {
        pvr_list_begin(lists[pass]);
        last_hdr = NULL;
        depth_scale = 1;
        set_fog = 0;
        draw_set(c, &c->set[DCM_SHEEN_SKY], sky_m, pass, NULL, NULL);
        depth_scale = 256;
        set_fog = 1;
        draw_set(c, &c->set[DCM_SHEEN], cam_m, pass, NULL, NULL);
        pvr_list_finish();
    }
    pvr_scene_finish();
    swp_push(SWP_WAIT_SHINE); /* the picture is drawn before the frame's scene begins */
    dc_pvr_wait_ready();
    dc_pvr_wait_render();
    swp_pop();
    focal = keep[0], focal_y = keep[1], centre_x = keep[2], centre_y = keep[3];
    half_w = keep[4], half_h = keep[5], fog_near = keep[6], fog_floor = keep[7];
    memcpy(fog_col, col, sizeof col);
    haze_table();
    picture_ready = 1;
}

/* a square over the whole screen, whatever is there */
static void cover(const dc_course *c, int src, int dst, uint32_t argb, float blur)
{
    pvr_poly_cxt_t cxt;
    pvr_poly_hdr_t h;
    if (c) {
        pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_NONTWIDDLED,
                         c->picture_w, c->picture_h, c->picture, PVR_FILTER_BILINEAR);
        cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
        cxt.txr.alpha = PVR_TXRALPHA_DISABLE;
        cxt.txr.env = PVR_TXRENV_MODULATE;
    } else
        pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = src;
    cxt.blend.dst = dst;
    pvr_poly_compile(&h, &cxt);
    pvr_vertex_t v[4];
    memset(v, 0, sizeof v);
    for (int i = 0; i < 4; i++) {
        v[i].flags = i == 3 ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
        v[i].x = i & 1 ? 640 : 0;
        v[i].y = i & 2 ? 480 : 0;
        v[i].z = 1;
        v[i].u = c && i & 1 ? 1 - blur / (float)c->picture_w : 0;
        v[i].v = c && i & 2 ? 1 - blur / (float)c->picture_h : 0;
        v[i].argb = argb;
    }
    header_again();
    pvr_prim(&h, sizeof h);
    pvr_prim(v, sizeof v);
    dc_render_sent += 4;
}

/* The frame's alpha (the PVR keeps it while a tile is drawn) is cleared, the
   mask added to it, and the picture put on by it: as the GS does. */
static void draw_sheen(const dc_course *c)
{
    const dcm_sheen *h = &c->sheen;
    cover(NULL, PVR_BLEND_DESTCOLOR, PVR_BLEND_ZERO, 0x00ffffffu, 0);
    set_mask = 1;
    set_fog = 0;
    set_part = -1;
    set_lamps = 0;
    set_bright = set_opacity = 1;
    depth_scale = 256 * 1.001f;
    draw_set(c, &c->set[DCM_MASK], cam_m, PASS_TR, NULL, NULL);
    set_mask = 0;
    cover(c, PVR_BLEND_DESTALPHA, h->mix ? PVR_BLEND_INVDESTALPHA : PVR_BLEND_ONE,
          pack(h->rgb, 0xff000000u), h->blur && h->blur < 4 ? (float)h->blur - .5f : 0);
    last_hdr = NULL;
}

void dc_render_smoke(const dc_course *c, const struct race_smoke *s)
{
    float rows[9];
    if (!c || !s || c->sheen.smoke_tex < 0 || c->sheen.smoke_tex >= c->ntex)
        return;
    for (int k = 0; k < 3; k++) {
        rows[k] = cur_cam.r[k];
        rows[3 + k] = cur_cam.u[k];
        rows[6 + k] = -cur_cam.f[k];
    }
    nsmoke = race_smoke_quads(s, cur_cam.eye, rows, smoke, SMOKE);
    smoke_add = race_smoke_blend(s) == 0x48;
    smoke_of = c;
}

static void draw_smoke(void)
{
    if (!nsmoke)
        return;
    const dcm_sheen *h = &smoke_of->sheen;
    dc_tex *t = &smoke_of->tex[h->smoke_tex];
    if (!tex_need(smoke_of, t) || !t->vram)
        return;
    header_again();
    depth_scale = 256;
    fog_mode = FOG_OFF;
    header(strip_header(t, PASS_TR, PVR_BLEND_SRCALPHA, smoke_add ? PVR_BLEND_ONE : PVR_BLEND_INVSRCALPHA,
                        0, 1, 0, 0, 0));
    for (int i = 0; i < nsmoke; i++) {
        const race_smoke_quad *q = &smoke[i];
        float c[3], a = q->rgba[3] / h->smoke_again * 255;
        if (-q->xyz[0][2] < NEAR_CLIP || -q->xyz[1][2] < NEAR_CLIP || -q->xyz[2][2] < NEAR_CLIP ||
            -q->xyz[3][2] < NEAR_CLIP)
            continue;
        for (int k = 0; k < 3; k++)
            c[k] = q->rgba[k] / h->smoke_gain;
        for (int k = 0; k < 4; k++) {
            cv o = {0, 0, 0, q->uv[k][0], q->uv[k][1], pack(c, (uint32_t)(a > 255 ? 255 : a) << 24), 0, 0, 0};
            project(&o, focal * q->xyz[k][0], focal_y * q->xyz[k][1], -q->xyz[k][2]);
            emit(&o, k == 3);
        }
    }
    last_hdr = NULL;
}

static void draw_pass(int pass)
{
    last_hdr = NULL;
    for (int i = 0; i <= nqueue; i++) {
        if (pass == PASS_TR && i == sheen_at && picture_ready)
            draw_sheen(sheen_of);
        if (i == nqueue)
            break;
        depth_scale = queue[i].depth_scale;
        set_fog = queue[i].depth_scale != 1.0f;
        set_part = queue[i].part;
        set_lamps = queue[i].lamps;
        set_bright = queue[i].bright;
        set_opacity = queue[i].opacity;
        float flat = one_list && queue[i].is_shadow ? 1.0f + 0.01f * (float)i : 0;
        if (flat != flat_z)
            header_again();
        flat_z = flat;
        swp_push(queue[i].is_shadow ? SWP_SHADOWS : queue[i].light >= 0 ? SWP_CARS : SWP_COURSE);
        draw_set(queue[i].c, queue[i].d, queue[i].m, pass,
                 queue[i].light >= 0 ? &lights[queue[i].light] : NULL,
                 queue[i].is_shadow ? queue[i].shadow : NULL);
        swp_pop();
    }
    if (pass == PASS_TR)
        draw_smoke();
    flat_z = 0;
    set_bright = set_opacity = 1;
}

static void draw_lists(int leave_open)
{
    static const int lists[PASSES] = {PVR_LIST_OP_POLY, PVR_LIST_PT_POLY, PVR_LIST_TR_POLY};
    for (int pass = 0; pass < PASSES; pass++) {
        pvr_list_begin(lists[pass]);
        draw_pass(pass);
        if (pass != PASS_TR || !leave_open)
            pvr_list_finish();
    }
}

void dc_render_end(void)
{
    dc_pvr_wait_ready();
    pvr_scene_begin();
    draw_lists(0);
    pvr_scene_finish();
}

/* The same headers and passes one after another in the translucent list,
   which is not sorted (dc_video.c): its depth test works as in the others. */
void dc_render_translucent(void)
{
    one_list = 1;
    for (int pass = 0; pass < PASSES; pass++)
        draw_pass(pass);
    one_list = 0;
}

void dc_render_lists(void)
{
    if (sheen_at >= 0) {
        if (sheen_of != picture_of || (++picture_frames & 1) == 0) {
            draw_picture(sheen_of);
            picture_of = picture_ready ? sheen_of : NULL;
        } else
            picture_ready = 1; /* last frame's */
    }
    dc_video_begin_scene();
    draw_lists(1);
    picture_ready = 0;
}

void dc_chase_cam(const float pos[3], const float rot[9], dc_cam *cam)
{
    /* the PC race view's camera and field of view (race_camera.h) */
    float target[3];
    race_chase_camera(pos, rot, 0, RACE_CAMERA_DISTANCE, cam->eye, target);
    race_look_at(cam->eye, target, cam->r, cam->u, cam->f);
    cam->focal = cam->focal_y = 240.0f / tanf(RACE_CAMERA_FOV_Y / 2 * 3.14159265f / 180.0f);
}

int dc_course_cam_point(const dc_course *c, int view, float point[8])
{
    if (!c || view < 0 || view >= c->ncam)
        return 0;
    memcpy(point, c->cam_point[view], 8 * sizeof *point);
    return 1;
}

void dc_lens_cam(const float eye[3], const float rows[9], float sx, float sy, dc_cam *cam)
{
    for (int k = 0; k < 3; k++) {
        cam->eye[k] = eye[k];
        cam->r[k] = rows[k];
        cam->u[k] = rows[3 + k];
        cam->f[k] = -rows[6 + k];
    }
    /* on a 4:3 frame 448 lines high (race_view.c), here 640x480 */
    cam->focal = sx * (448.0f * 4 / 3) / 2;
    cam->focal_y = sy * 240.0f;
}

void dc_game_cam(const float eye[3], const float rows[9], dc_cam *cam)
{
    /* race_game.c's lens behind the car */
    dc_lens_cam(eye, rows, 1.73205f, 1.73205f * 1.30122f, cam);
}
