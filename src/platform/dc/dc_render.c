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
/* the profiler's sections inside draw_set (transform, light, send): a timer
   read each per strip; 0 leaves them out */
#ifndef DRAW_SECTIONS
#define DRAW_SECTIONS 0
#endif
#define draw_push(stage) (DRAW_SECTIONS ? swp_push(stage) : (void)0)
#define draw_pop() (DRAW_SECTIONS ? swp_pop() : (void)0)
#include "race_smoke.h"

#define NEAR_CLIP 0.2f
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

static const pvr_poly_hdr_t *strip_header(dc_tex *t, int pass, int src, int dst, int cull,
                                          int no_depth, int fog, int small, int offset)
{
    uint16_t key = (uint16_t)((pass | src << 2 | dst << 5 | cull << 8 | no_depth << 9 | fog << 10 | small << 11 | offset << 12) + 1);
    for (int i = 0; i < t->nvar; i++)
        if (t->var[i].key == key)
            return &t->var[i].hdr;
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
static int tex_need(const dc_course *c, dc_tex *t)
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

void dc_course_free(dc_course *c)
{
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
static void header(const pvr_poly_hdr_t *h)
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
static int box_visible(const dcm_group *g, const float m[12])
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

static uint32_t pack(const float c[3], uint32_t argb)
{
    uint32_t o = argb & 0xff000000u;
    for (int k = 0; k < 3; k++) {
        float v = c[k] * 255.0f;
        o |= (uint32_t)(v < 0 ? 0 : v > 255.0f ? 255.0f : v) << (16 - 8 * k);
    }
    return o;
}

/* The PS2's vertex lighting (VU1 0x23 / 0x52 / 0x83, as render3d.c's
   u_lvertex): ambient, diffuse and N.H to the 4th, 8th or 16th power by
   the shine, summed and stopped at the limit. */
static void light_vertex(cv *o, const int8_t nb[4], const dcm_mat *k, const model_light *l, int painted)
{
    float n[3] = {nb[0] / 127.0f, nb[1] / 127.0f, nb[2] / 127.0f}, c[3];
    for (int j = 0; j < 3; j++)
        c[j] = k->ambient[j] * l->ambient[j];
    for (int i = 0; i < l->n; i++) {
        float d = dot(n, l->dir[i]), e = dot(n, l->half[i]);
        d = d < 0 ? 0 : d;
        e = e < 0 ? 0 : e;
        e *= e;
        e *= e;
        if (k->shine >= 6)
            e *= e;
        if (k->shine >= 12)
            e *= e;
        for (int j = 0; j < 3; j++)
            c[j] += k->diffuse[j] * l->diffuse[i][j] * d + k->specular[j] * l->specular[i][j] * e;
    }
    for (int j = 0; j < 3; j++)
    {
        c[j] = (c[j] > l->limit ? l->limit : c[j]) * k->scale;
        if (painted) /* what a texel would be multiplied by stops at one */
            c[j] = (c[j] > 1 ? 1 : c[j]) * (float)(o->argb >> (16 - 8 * j) & 255) / 255.0f;
    }
    o->argb = pack(c, o->argb);
}

/* The reflection layer (VU1 0x215): the view ray mirrored on the normal
   looks the surroundings up; brighter toward the outline. */
static void reflect_vertex(cv *o, const dcm_vert *v, const int8_t nb[4], const float much[3],
                           const model_light *l, float weight)
{
    float n[3] = {nb[0] / 127.0f, nb[1] / 127.0f, nb[2] / 127.0f};
    float i[3] = {v->x - l->eye[0], v->y - l->eye[1], v->z - l->eye[2]}, r[3], w[3], c[3];
    float len = sqrtf(dot(i, i)), s;
    if (len < 1e-6f)
        len = 1e-6f;
    for (int j = 0; j < 3; j++)
        i[j] /= len;
    s = dot(i, n);
    for (int j = 0; j < 3; j++)
        r[j] = i[j] - 2 * s * n[j];
    for (int j = 0; j < 3; j++)
        w[j] = dot(&l->rot[j * 3], r);
    float q = 1 + w[1], p[2];
    if (q < 0.05f)
        q = 0.05f;
    p[0] = w[0] / q * DCM_ENV_SCALE;
    p[1] = w[2] / q * DCM_ENV_SCALE;
    float far = sqrtf(p[0] * p[0] + p[1] * p[1]); /* below the map: its rim */
    if (far > 0.98f) {
        p[0] *= 0.98f / far;
        p[1] *= 0.98f / far;
    }
    o->u = 0.5f + 0.5f * p[0];
    o->v = 0.5f + 0.5f * p[1];
    float b = l->env_color[0] + l->env_color[1] * (s < 0 ? s : 0);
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
            o->u = pv[i].uv[0] * g->uv;
            o->v = pv[i].uv[1] * g->uv;
            o->argb = g->colour[pv[i].colour];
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

static void draw_set(const dc_course *c, const dc_set *d, const float m[12], int pass,
                     const model_light *light, const float *shadow)
{
    static cv *buf;
    static unsigned cap;
    /* which of the .vis file's groups are the set's, -1 none */
    int shows = !c->shapes ? -1 : d == &c->set[DCM_WORLD] ? 0 : d == &c->set[DCM_FAR] ? (int)c->set[DCM_WORLD].n.ngroups : -1;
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
                unsigned at = (unsigned)(sv - buf);
                for (int j = 0; j < n; j++) {
                    const int8_t *nb = d->nrm[g->first_vert + at + j];
                    const float u = v[at + j].u, much[3] = {u, u, u};
                    if (env && !both) {
                        reflect_vertex(&sv[j], &v[at + j], nb, k->diffuse, light, light->env_weight[map]);
                        continue;
                    }
                    if (!env && k)
                        light_vertex(&sv[j], nb, k, light, painted);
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
            const int was_small = small;
            draw_push(SWP_DRAW_SEND);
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
            draw_pop();
            if (light && (env || surface) && pass == PASS_TR && ++map < light->nenv) {
                si--;
                continue;
            }
            map = 0;
            sv += n;
        }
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
    dc_pvr_wait_render();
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
    dc_pvr_wait_ready();
    dc_pvr_wait_render();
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
    if (sheen_at >= 0)
        draw_picture(sheen_of);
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
