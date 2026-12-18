/* PC preview of the Dreamcast renderer (pvr_preview.h). */
#include "pvr_preview.h"
#include "render3d.h"

#include <SDL.h>
#include <dc/pvr.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "kos_pvr.h"
#include "pvr_host.h"

/* 3.5 MB of the 16 MB VRAM for vertices (32 bytes each); the rest after
   the frame buffers is texture heap. */
#define VERTEX_BYTES (3584u * 1024) /* ~114k vertices */
#define MAX_VERTS (VERTEX_BYTES / sizeof(pvr_vertex_t) - 64)

/* The decoder's triangles joined back into strips: triangle n of a strip
   is vertices n, n+1, n+2, so it costs one vertex, not three. */
struct pvr_preview_mesh {
    int count;           /* triangles */
    int nverts, nstrips;
    float (*p)[3];       /* strip vertices, strip after strip */
    float (*uv)[2];
    uint32_t *argb;
    int *len;            /* vertices in each strip (>= 3) */
    int *tex;            /* each strip's texture */
    float lo[3], hi[3];  /* bounds */
    int ntex;
    struct pvr_tex *t;   /* the mesh's textures */
};

/* A texture converted at load (power of two, twiddled RGB565) and kept in
   RAM; it goes to VRAM the first time a strip that uses it is drawn. */
struct pvr_tex {
    uint16_t *texels;    /* NULL: no image */
    int w, h, filter;
    uint32_t tint;       /* its average colour, for when it is not in VRAM */
    pvr_ptr_t vram;
    int failed;          /* VRAM was full */
    pvr_poly_hdr_t hdr;
};

static unsigned tex_bytes, tex_failed, tex_ram;
static const pvr_poly_hdr_t *last_hdr; /* header in force in the vertex stream */

static int state; /* 0 not tried, 1 on, -1 off */
static int recording; /* inside the main view (pvr_preview_pass) */
static pvr_vertex_t *verts;
static unsigned nverts, dropped, draws, strips, bad;
static pvr_poly_hdr_t header;

/* The preview window must not leave its own context current: the game's GL
   calls that follow would go to it (a crash in the 32-bit driver). */
static SDL_Window *gl_window;
static SDL_GLContext gl_context;
static void save_gl(void)
{
    gl_window = SDL_GL_GetCurrentWindow();
    gl_context = SDL_GL_GetCurrentContext();
}
static void restore_gl(void)
{
    if (gl_window && gl_context && SDL_GL_GetCurrentContext() != gl_context)
        SDL_GL_MakeCurrent(gl_window, gl_context);
}

int pvr_preview_on(void)
{
    if (state)
        return state > 0;
    const char *env = getenv("MOON_PVR");
    state = -1;
    if (!env || !*env || *env == '0')
        return 0;
    verts = malloc(MAX_VERTS * sizeof *verts);
    save_gl();
    int opened = verts && !pvr_host_open("Moon Engine - PVR preview", 1);
    restore_gl();
    if (!opened)
        return 0;
    kos_pvr_set_vertex_bytes(VERTEX_BYTES);
    if (pvr_init_defaults()) {
        fprintf(stderr, "pvr preview: pvr_init failed\n");
        return 0;
    }
    pvr_set_bg_color(0.25f, 0.3f, 0.4f);
    pvr_poly_cxt_t cxt;
    pvr_poly_cxt_col(&cxt, PVR_LIST_OP_POLY);
    cxt.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&header, &cxt);
    state = 1;
    fprintf(stderr, "pvr preview: on (%u vertices a frame, %u KB VRAM free for textures)\n",
            (unsigned)MAX_VERTS, (unsigned)(pvr_mem_available() / 1024));
    return 1;
}

static uint32_t pack(const float rgb[3], float scale)
{
    uint32_t c = 0xff000000u;
    for (int k = 0; k < 3; k++) {
        float v = rgb[k] * scale * 255.0f;
        int i = v <= 0 ? 0 : v >= 255 ? 255 : (int)v;
        c |= (uint32_t)i << (16 - 8 * k);
    }
    return c;
}

/* A texture's average colour (sampled), 0..1: stands in for the texture
   until textures are uploaded. */
static void texture_average(const tex1_image *t, float out[3])
{
    out[0] = out[1] = out[2] = 1.0f;
    if (!t || !t->rgba || t->width <= 0 || t->height <= 0)
        return;
    double sum[3] = {0, 0, 0};
    int n = 0, step_x = t->width / 16 + 1, step_y = t->height / 16 + 1;
    for (int y = 0; y < t->height; y += step_y)
        for (int x = 0; x < t->width; x += step_x) {
            const uint8_t *px = t->rgba + ((size_t)y * t->width + x) * 4;
            for (int k = 0; k < 3; k++)
                sum[k] += px[k];
            n++;
        }
    for (int k = 0; k < 3; k++)
        out[k] = n ? (float)(sum[k] / n / 255.0) : 1.0f;
}

/* PVR twiddled order: Morton code of (v, u) inside each square block of
   the smaller side; non-square textures are blocks one after another. */
static uint32_t spread(uint32_t x)
{
    x &= 0x3ff;
    x = (x | (x << 8)) & 0x00ff00ff;
    x = (x | (x << 4)) & 0x0f0f0f0f;
    x = (x | (x << 2)) & 0x33333333;
    return (x | (x << 1)) & 0x55555555;
}
static uint32_t twiddle(int u, int v, int w, int h)
{
    int m = w < h ? w : h, bits = 0;
    while ((1 << bits) < m)
        bits++;
    uint32_t i = spread((uint32_t)v & (m - 1)) | spread((uint32_t)u & (m - 1)) << 1;
    return i + (uint32_t)((w > h ? u : v) >> bits) * (uint32_t)(m * m);
}
static int pow2_size(int n)
{
    int p = 8;
    while (p < n && p < 256)
        p <<= 1;
    return p;
}

/* A texture resampled (nearest) to a power of two from 8 to 256 and
   twiddled, in RAM. */
static void convert_texture(const tex1_image *im, struct pvr_tex *t)
{
    float avg[3];
    texture_average(im, avg);
    t->tint = pack(avg, 1.0f);
    if (!im->rgba || im->width <= 0 || im->height <= 0)
        return;
    int w = pow2_size(im->width), h = pow2_size(im->height);
    t->texels = malloc((size_t)w * h * 2);
    if (!t->texels)
        return;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            const uint8_t *c =
                im->rgba + ((size_t)(y * im->height / h) * im->width + x * im->width / w) * 4;
            t->texels[twiddle(x, y, w, h)] =
                (uint16_t)((c[0] >> 3) << 11 | (c[1] >> 2) << 5 | c[2] >> 3);
        }
    t->w = w;
    t->h = h;
    t->filter = im->magnify || im->minify ? PVR_FILTER_BILINEAR : PVR_FILTER_NONE;
    tex_ram += (unsigned)(w * h * 2);
}

/* In VRAM, uploading it on first use; 0 when there is no room. */
static int texture_ready(struct pvr_tex *t)
{
    if (t->vram)
        return 1;
    if (!t->texels || t->failed)
        return 0;
    size_t bytes = (size_t)t->w * t->h * 2;
    t->vram = pvr_mem_malloc(bytes);
    if (!t->vram) {
        t->failed = 1;
        tex_failed++;
        return 0;
    }
    pvr_txr_load(t->texels, t->vram, bytes);
    tex_bytes += (unsigned)bytes;
    pvr_poly_cxt_t cxt;
    pvr_poly_cxt_txr(&cxt, PVR_LIST_OP_POLY, PVR_TXRFMT_RGB565 | PVR_TXRFMT_TWIDDLED, t->w, t->h,
                     t->vram, t->filter);
    cxt.gen.culling = PVR_CULLING_NONE;
    pvr_poly_compile(&t->hdr, &cxt);
    return 1;
}

/* a x b per channel, 255 = 1 (alpha from a) */
static uint32_t modulate(uint32_t a, uint32_t b)
{
    uint32_t r = (a >> 16 & 255) * (b >> 16 & 255) / 255, g = (a >> 8 & 255) * (b >> 8 & 255) / 255,
             bl = (a & 255) * (b & 255) / 255;
    return (a & 0xff000000u) | r << 16 | g << 8 | bl;
}

/* One vertex as the preview keeps it. */
typedef struct {
    float p[3], uv[2];
    uint32_t argb;
} mesh_vert;

static int same_vert(const mesh_vert *a, const mesh_vert *b)
{
    return !memcmp(a->p, b->p, sizeof a->p) && !memcmp(a->uv, b->uv, sizeof a->uv) &&
           a->argb == b->argb;
}

pvr_preview_mesh *pvr_preview_mesh_create(const gt4_model *m)
{
    if (!m || m->count <= 0 || !pvr_preview_on())
        return NULL;
    pvr_preview_mesh *pm = calloc(1, sizeof *pm);
    if (!pm)
        return NULL;
    pm->count = m->count;
    /* worst case: every triangle its own strip */
    pm->p = malloc(sizeof *pm->p * 3 * (size_t)m->count);
    pm->argb = malloc(sizeof *pm->argb * 3 * (size_t)m->count);
    pm->uv = malloc(sizeof *pm->uv * 3 * (size_t)m->count);
    pm->len = malloc(sizeof *pm->len * (size_t)m->count);
    pm->tex = malloc(sizeof *pm->tex * (size_t)m->count);
    float (*avg)[3] = calloc((size_t)(m->ntextures > 0 ? m->ntextures : 1), sizeof *avg);
    pm->ntex = m->ntextures > 0 ? m->ntextures : 0;
    pm->t = calloc((size_t)pm->ntex + 1, sizeof *pm->t);
    if (!pm->p || !pm->argb || !pm->uv || !pm->len || !pm->tex || !avg || !pm->t) {
        free(avg);
        pvr_preview_mesh_free(pm);
        return NULL;
    }
    for (int k = 0; k < 3; k++) {
        pm->lo[k] = INFINITY;
        pm->hi[k] = -INFINITY;
    }
    for (int i = 0; i < m->ntextures; i++)
        convert_texture(&m->textures[i], &pm->t[i]);
    mesh_vert a = {{0}}, b = {{0}}; /* the open strip's last two vertices */
    for (int t = 0; t < m->count; t++) {
        const gt4_triangle *tri = &m->triangles[t];
        int tex = tri->texture;
        mesh_vert in[3];
        for (int j = 0; j < 3; j++) {
            const gt4_vertex *v = &tri->v[j];
            float rgb[3];
            /* the shade only: the texture, or its average colour when it is
               not in VRAM (modulate), is applied when drawn */
            for (int k = 0; k < 3; k++) {
                rgb[k] = v->rgb[k] * 2.0f;
                pm->lo[k] = v->p[k] < pm->lo[k] ? v->p[k] : pm->lo[k];
                pm->hi[k] = v->p[k] > pm->hi[k] ? v->p[k] : pm->hi[k];
            }
            memcpy(in[j].p, v->p, sizeof v->p);
            memcpy(in[j].uv, v->uv, sizeof v->uv);
            in[j].argb = pack(rgb, 1.0f);
        }
        /* continues the open strip if it holds its last two vertices and one
           new one (any winding: culling is off) */
        int fresh = -1;
        if (pm->nstrips && pm->tex[pm->nstrips - 1] == tex) {
            int has_a = 0, has_b = 0;
            for (int j = 0; j < 3; j++) {
                if (!has_a && same_vert(&in[j], &a))
                    has_a = 1;
                else if (!has_b && same_vert(&in[j], &b))
                    has_b = 1;
                else
                    fresh = j;
            }
            if (!has_a || !has_b)
                fresh = -1;
        }
        if (fresh >= 0) {
            memcpy(pm->p[pm->nverts], in[fresh].p, sizeof in[fresh].p);
            memcpy(pm->uv[pm->nverts], in[fresh].uv, sizeof in[fresh].uv);
            pm->argb[pm->nverts++] = in[fresh].argb;
            pm->len[pm->nstrips - 1]++;
            a = b;
            b = in[fresh];
            continue;
        }
        for (int j = 0; j < 3; j++) {
            memcpy(pm->p[pm->nverts], in[j].p, sizeof in[j].p);
            memcpy(pm->uv[pm->nverts], in[j].uv, sizeof in[j].uv);
            pm->argb[pm->nverts++] = in[j].argb;
        }
        pm->len[pm->nstrips] = 3;
        pm->tex[pm->nstrips++] = tex;
        a = in[1];
        b = in[2];
    }
    free(avg);
    static unsigned long long all_tris, all_verts;
    all_tris += (unsigned)m->count;
    all_verts += (unsigned)pm->nverts;
    if (getenv("MOON_PVR_TRACE") || m->count > 20000)
        fprintf(stderr, "pvr preview: mesh %d triangles -> %d strips, %d vertices "
                        "(%.2f a triangle; all meshes so far %.2f)\n",
                m->count, pm->nstrips, pm->nverts, (double)pm->nverts / m->count,
                (double)all_verts / all_tris);
    return pm;
}

void pvr_preview_mesh_free(pvr_preview_mesh *pm)
{
    if (!pm)
        return;
    free(pm->p);
    free(pm->argb);
    free(pm->uv);
    free(pm->len);
    free(pm->tex);
    for (int i = 0; pm->t && i < pm->ntex; i++) {
        if (pm->t[i].vram) {
            pvr_mem_free(pm->t[i].vram);
            tex_bytes -= (unsigned)(pm->t[i].w * pm->t[i].h * 2);
            last_hdr = NULL;
        }
        if (pm->t[i].texels)
            tex_ram -= (unsigned)(pm->t[i].w * pm->t[i].h * 2);
        free(pm->t[i].texels);
    }
    free(pm->t);
    free(pm);
}

/* A point in camera space: x right, y up, z forward. */
typedef struct {
    float x, y, z, u, v;
    uint32_t argb;
} cam_vert;

static void to_camera(const r3d_view *v, const float p[3], cam_vert *o)
{
    float w[3];
    for (int k = 0; k < 3; k++)
        w[k] = v->rot[k * 3] * p[0] + v->rot[k * 3 + 1] * p[1] + v->rot[k * 3 + 2] * p[2] +
               v->pos[k] - v->cam[k];
    o->x = w[0] * v->r[0] + w[1] * v->r[1] + w[2] * v->r[2];
    o->y = w[0] * v->u[0] + w[1] * v->u[1] + w[2] * v->u[2];
    o->z = w[0] * v->f[0] + w[1] * v->f[1] + w[2] * v->f[2];
}

static float fx_, fy_, max_z;
/* r3d_clear_depth in the main view: what follows must win over what came
   before (the 40 m sky dome), so its 1/z is scaled up (as iortcw does) */
static float depth_scale = 1.0f;

static void emit(const cam_vert *c, int eol)
{
    pvr_vertex_t *o = &verts[nverts++];
    float iz = 1.0f / c->z;
    if (c->z > max_z)
        max_z = c->z;
    o->flags = eol ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
    o->x = 320.0f + fx_ * c->x * iz;
    o->y = 240.0f - fy_ * c->y * iz;
    o->z = iz * depth_scale;
    if (!isfinite(o->x) || !isfinite(o->y) || !isfinite(o->z))
        bad++;
    o->u = c->u;
    o->v = c->v;
    o->argb = c->argb;
    o->oargb = 0;
}

static cam_vert lerp(const cam_vert *a, const cam_vert *b, float near)
{
    float t = (near - a->z) / (b->z - a->z);
    cam_vert o = {a->x + (b->x - a->x) * t, a->y + (b->y - a->y) * t, near,
                  a->u + (b->u - a->u) * t, a->v + (b->v - a->v) * t, a->argb};
    /* colours: nearest end's (no per-channel lerp needed for a preview) */
    if (t > 0.5f)
        o.argb = b->argb;
    return o;
}

/* Triangle a, b, c: clipped against z = near, off-screen ones dropped,
   sent as a 3 or 4 vertex strip. */
static void triangle(const cam_vert *in, float near)
{
    cam_vert poly[4];
    int n = 0;
    for (int i = 0; i < 3; i++) {
        const cam_vert *a = &in[i], *b = &in[(i + 1) % 3];
        if (a->z >= near)
            poly[n++] = *a;
        if ((a->z >= near) != (b->z >= near))
            poly[n++] = lerp(a, b, near);
    }
    if (n < 3)
        return;
    /* all on one side outside the view? (x/z beyond the screen edges) */
    int left = 1, right = 1, top = 1, bottom = 1;
    for (int i = 0; i < n; i++) {
        float sx = fx_ * poly[i].x, sy = fy_ * poly[i].y, z = poly[i].z;
        left &= sx < -320.0f * z;
        right &= sx > 320.0f * z;
        top &= sy > 240.0f * z;
        bottom &= sy < -240.0f * z;
    }
    if (left || right || top || bottom)
        return;
    if (nverts + 4 > MAX_VERTS) {
        dropped++;
        return;
    }
    if (n == 3) {
        emit(&poly[0], 0);
        emit(&poly[1], 0);
        emit(&poly[2], 1);
    } else {
        emit(&poly[0], 0);
        emit(&poly[1], 0);
        emit(&poly[3], 0);
        emit(&poly[2], 1);
    }
}

static int saved_recording, depth;

void pvr_preview_pass(int main_view)
{
    if (getenv("MOON_PVR_TRACE"))
        fprintf(stderr, "pvr trace: pass %d (target depth %d)\n", main_view, depth);
    /* a full-size view begun inside an off-screen target (the reflection
       cube's faces) is not the screen */
    if (depth > 0)
        return;
    recording = main_view;
}
void pvr_preview_clear_depth(void)
{
    if (state > 0 && recording && depth == 0)
        depth_scale *= 256.0f;
}

void pvr_preview_push(void)
{
    if (depth++ == 0)
        saved_recording = recording;
    recording = 0;
}
void pvr_preview_pop(void)
{
    if (depth > 0 && --depth == 0)
        recording = saved_recording;
}

void pvr_preview_draw(const pvr_preview_mesh *pm, const void *view_)
{
    const r3d_view *v = view_;
    static int trace = -1;
    if (trace < 0)
        trace = getenv("MOON_PVR_TRACE") ? atoi(getenv("MOON_PVR_TRACE")) : 0;
    if (trace > 0 && state > 0)
        fprintf(stderr, "pvr trace: mesh=%p tris=%d rec=%d mirror=%d shadow=%d skin=%d\n",
                (void *)pm, pm ? pm->count : 0, recording, v ? v->mirror : -1,
                v ? v->shadow : -1, v ? v->skin_palette != NULL : -1);
    if (state <= 0 || !recording || !pm || !v || v->mirror || v->shadow || v->skin_palette)
        return;
    float near = v->near_clip > 0 ? v->near_clip : 0.2f;
    fx_ = v->focal;
    fy_ = v->focal_y > 0 ? v->focal_y : v->focal;

    /* the bounds' 8 corners all behind the near plane or past one edge: skip */
    {
        int behind = 1, left = 1, right = 1, top = 1, bottom = 1;
        for (int c = 0; c < 8; c++) {
            float p[3] = {c & 1 ? pm->hi[0] : pm->lo[0], c & 2 ? pm->hi[1] : pm->lo[1],
                          c & 4 ? pm->hi[2] : pm->lo[2]};
            cam_vert q;
            to_camera(v, p, &q);
            /* the frustum's side planes pass through the camera: test them
               with the true depth, also for corners behind the camera */
            float z = q.z;
            behind &= q.z < near;
            left &= fx_ * q.x < -320.0f * z;
            right &= fx_ * q.x > 320.0f * z;
            top &= fy_ * q.y > 240.0f * z;
            bottom &= fy_ * q.y < -240.0f * z;
        }
        if (behind || (left | right | top | bottom))
            return;
    }
    draws++;
    static cam_vert *c;
    static int cap;
    const float (*p)[3] = (const float (*)[3])pm->p;
    const uint32_t *argb = pm->argb;
    const float (*uv)[2] = (const float (*)[2])pm->uv;
    for (int s = 0; s < pm->nstrips; s++) {
        int n = pm->len[s], t = pm->tex[s];
        /* the texture is uploaded only if the strip turns out to be on screen */
        struct pvr_tex *tx = t >= 0 && t < pm->ntex ? &pm->t[t] : NULL;
        if (n > cap) {
            cam_vert *nc = realloc(c, sizeof *c * (size_t)n);
            if (!nc)
                return;
            c = nc;
            cap = n;
        }
        /* each vertex transformed once, shared by up to three triangles */
        static uint8_t *oc;
        static int oc_cap;
        if (n > oc_cap) {
            uint8_t *no = realloc(oc, (size_t)n);
            if (!no)
                return;
            oc = no;
            oc_cap = n;
        }
        /* outcodes: 1 left, 2 right, 4 top, 8 bottom, 16 behind the near
           plane, 32 past the guard band (4096 px off screen: strips carry
           only sane coordinates, such triangles go one by one) */
        int all = 63;
        for (int j = 0; j < n; j++) {
            to_camera(v, p[j], &c[j]);
            c[j].argb = argb[j]; /* shade; tinted below if untextured */
            c[j].u = uv[j][0];
            c[j].v = uv[j][1];
            float sx = fx_ * c[j].x, sy = fy_ * c[j].y, z = c[j].z;
            oc[j] = (uint8_t)((sx < -320.0f * z) | (sx > 320.0f * z) << 1 | (sy > 240.0f * z) << 2 |
                              (sy < -240.0f * z) << 3 | (z < near) << 4 |
                              (fabsf(sx) > 4096.0f * z || fabsf(sy) > 4096.0f * z) << 5);
            all &= oc[j];
        }
        p += n;
        argb += n;
        uv += n;
        if (all & 31)
            continue;
        const pvr_poly_hdr_t *h = &header;
        if (tx && texture_ready(tx)) {
            h = &tx->hdr;
        } else {
            uint32_t tint = tx ? tx->tint : 0xff808080u;
            for (int j = 0; j < n; j++)
                c[j].argb = modulate(c[j].argb, tint);
        }
        if (h != last_hdr) { /* a header is 32 bytes, like a vertex */
            if (nverts + 1 + 4 > MAX_VERTS) {
                dropped += (unsigned)n - 2;
                continue;
            }
            memcpy(&verts[nverts++], h, sizeof *h);
            last_hdr = h;
        }
        /* Runs of triangles that are on screen and in front of the near
           plane go out as strips; a triangle wholly off one side is left
           out (cutting the strip), one crossing the near plane is clipped
           on its own. */
        for (int j = 0; j + 2 < n;) {
            uint8_t and3 = oc[j] & oc[j + 1] & oc[j + 2], or3 = oc[j] | oc[j + 1] | oc[j + 2];
            if (and3 & 15) {
                j++;
                continue;
            }
            static int no_strips = -1;
            if (no_strips < 0)
                no_strips = getenv("MOON_PVR_NOSTRIP") != NULL;
            if ((or3 & 48) || no_strips) {
                triangle(&c[j], near);
                j++;
                continue;
            }
            int k = j; /* last triangle of the run */
            while (k + 3 < n && !(oc[k + 1] & oc[k + 2] & oc[k + 3] & 15) &&
                   !((oc[k + 1] | oc[k + 2] | oc[k + 3]) & 48))
                k++;
            int count = k - j + 3;
            if (nverts + (unsigned)count > MAX_VERTS) {
                dropped += (unsigned)count - 2;
                j = k + 1;
                continue;
            }
            strips++;
            for (int i = 0; i < count; i++)
                emit(&c[j + i], i == count - 1);
            j = k + 1;
        }
    }
}

void pvr_preview_frame(void)
{
    static unsigned frames;
    if (state <= 0)
        return;
    save_gl();
    pvr_wait_ready();
    pvr_scene_begin();
    pvr_list_begin(PVR_LIST_OP_POLY);
    pvr_prim(&header, sizeof header);
    if (nverts)
        pvr_prim(verts, nverts * sizeof *verts);
    pvr_list_finish();
    pvr_scene_finish();
    restore_gl();
    /* MOON_PVR_SHOT=<n>:<prefix> writes every nth frame to <prefix>NNNNN.ppm */
    const char *shot = getenv("MOON_PVR_SHOT");
    int every = shot ? atoi(shot) : 0;
    if (every > 0 && strchr(shot, ':') && (frames + 1) % (unsigned)every == 0) {
        static uint8_t rgb[640 * 480 * 3];
        char path[512];
        snprintf(path, sizeof path, "%s%05u.ppm", strchr(shot, ':') + 1, frames + 1);
        FILE *f = pvr_host_read_front(rgb, 640 * 3) ? fopen(path, "wb") : NULL;
        if (f) {
            fprintf(f, "P6\n640 480\n255\n");
            fwrite(rgb, 1, sizeof rgb, f);
            fclose(f);
        }
    }
    if (++frames % 30 == 0)
        fprintf(stderr, "pvr preview: %u draws, %u strips, %u vertices, %u triangles dropped, farthest %.0f, "
                "textures %u KB in VRAM (%u did not fit), %u KB in RAM\n",
                draws, strips, nverts, dropped, max_z, tex_bytes / 1024, tex_failed,
                tex_ram / 1024);
    bad = 0;
    nverts = dropped = draws = strips = 0;
    last_hdr = &header; /* the frame's stream starts with it */
    max_z = 0;
    depth_scale = 1.0f;
    {
        static int left = -1;
        if (left < 0)
            left = getenv("MOON_PVR_TRACE") ? atoi(getenv("MOON_PVR_TRACE")) : 0;
        if (left > 0 && --left == 0)
            unsetenv("MOON_PVR_TRACE");
    }
}
