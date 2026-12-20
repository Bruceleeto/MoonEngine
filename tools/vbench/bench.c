/* The vertex bench (make vbench -> vbench.elf; run it on the console over
   dcload): dc_render.c's own drawing code on a road made up here (no game
   data), sent to the real PVR, timed with KOS's clock. What a vertex and a
   triangle cost, in ns and cycles (200 MHz), for:
     quads   the road as 4-vertex strips, as most of a course is
     rows    the same road as one strip a row (34 vertices)
     old     draw_set's general way (dc_render_plain 0); plain: plain_group (1);
             fast: fast_group where a group is wholly on the screen (2, the game's)
     tight   rows through a loop of the kind Le Mans uses: load, matrix,
             1/z, store queue, nothing else (what draw_set could come to)
     balls   rows the way the sh4zam example bruces_balls sends its balls:
             the matrix gives w first, the screen's centre is in it, the
             words that never change are put in both store-queue halves once
             a strip, barriers keep GCC from using a result before it is ready
     pairs   rows by sq_pairs.s, after Meese's loop: the matrix makes the
             command word too, 8-byte stores (flags+x, y+z, u+v) and the
             colour, the last vertex outside the loop
     pinned  rows like balls, each vertex's eight words pinned to dr8..dr14
             and written by four fmov.d (dc_sq.h, Falco's sketch)
     doa2    rows as float vertices (dcm_vert, 24 bytes, as cars have
             them) with DOA2's tricks: the store queue address is the
             command word (0xe..: a vertex), the next vertex prefetched,
             pinned pairs as above
     stream  quads and rows compiled once into a flat stream of 32-byte
             records, each with its own command word (the strip's end is in
             the data), one loop over a whole group's vertices with no work
             per strip: the idea of Ninja's direct mode (njDirectDraw)
   Flycast runs it too, but its times are not the console's. */
#include "../../src/platform/dc/dc_render.c"
#include <arch/timer.h>
#include "../../src/platform/dc/dc_sq.h"

#define COLS 16
#define ROWS 16
#define GROUPS 4
#define REPEAT 4  /* draws of the road a frame: 16k vertices at most, well inside the buffer */
#define FRAMES 60

static dcm_group groups[GROUPS];
static dcm_strip strips[GROUPS * ROWS * COLS];
static dcm_pvert verts[GROUPS * ROWS * COLS * 4];
static dcm_pvert *group_verts[GROUPS];
static dcm_grid grids[GROUPS];
static uint8_t passes[GROUPS];
static uint32_t colours[4] = {0xff808080u, 0xff909090u, 0xff707070u, 0xffa0a0a0u};
static dc_tex *road_tex;
static struct dc_course course;

/* 1 m a step on the grid, u and v in 1/256 */
static dcm_pvert corner(int x, int z, int c)
{
    return (dcm_pvert){{(uint16_t)x, 0, (uint16_t)z}, {(int16_t)(x * 256), (int16_t)(z * 256)}, (uint16_t)c};
}

/* groups of COLS by ROWS cells of 1 m, ahead of the camera */
static void make_road(int long_strips)
{
    dc_set *d = &course.set[DCM_WORLD];
    unsigned ns = 0, nv = 0;
    for (int gi = 0; gi < GROUPS; gi++) {
        dcm_group *g = &groups[gi];
        float oz = 4.0f + (float)(gi * ROWS);
        *g = (dcm_group){.first_strip = ns, .first_vert = nv, .lo = {0, 0, oz}, .hi = {COLS, 0, oz + ROWS}};
        grids[gi] = (dcm_grid){{0, 0, oz}, 1.0f, 1.0f / 256};
        group_verts[gi] = &verts[nv];
        unsigned at = 0;
        for (int r = 0; r < ROWS; r++) {
            if (long_strips) {
                for (int c = 0; c <= COLS; c++) {
                    verts[nv + at++] = corner(c, r, (c + r) & 3);
                    verts[nv + at++] = corner(c, r + 1, (c + r + 1) & 3);
                }
                strips[ns++] = (dcm_strip){.len = 2 * COLS + 2, .tex = 0};
            } else
                for (int c = 0; c < COLS; c++) {
                    verts[nv + at++] = corner(c, r, (c + r) & 3);
                    verts[nv + at++] = corner(c, r + 1, (c + r + 1) & 3);
                    verts[nv + at++] = corner(c + 1, r, (c + r + 1) & 3);
                    verts[nv + at++] = corner(c + 1, r + 1, (c + r) & 3);
                    strips[ns++] = (dcm_strip){.len = 4, .tex = 0};
                }
        }
        g->nstrips = ns - g->first_strip;
        g->nverts = at;
        nv += at;
        passes[gi] = 1u << PASS_OP;
    }
    d->n = (dcm_set){.ngroups = GROUPS, .nstrips = ns, .nverts = nv};
    d->pass = passes;
    d->g = groups;
    d->s = strips;
    d->grid = grids;
    d->colour = colours;
    d->pv = group_verts;
}

/* The floor to compare with: every vertex of every strip, no tests at all
   (the road is wholly in front), one pass from the file to the store queue */
static unsigned tight(const dc_set *d, const float m[12])
{
    unsigned sent = 0;
    header(strip_header(road_tex, PASS_OP, PVR_BLEND_SRCALPHA, PVR_BLEND_INVSRCALPHA, 0, 0, 1, 0, 0));
    for (unsigned gi = 0; gi < d->n.ngroups; gi++) {
        const dcm_group *g = &d->g[gi];
        const dcm_grid *q = &d->grid[gi];
        float pm[12];
        for (int r = 0; r < 12; r += 4) {
            pm[r + 3] = m[r] * q->origin[0] + m[r + 1] * q->origin[1] + m[r + 2] * q->origin[2] + m[r + 3];
            for (int k = 0; k < 3; k++)
                pm[r + k] = m[r + k] * q->step;
        }
        const shz_vec4_t r0 = {.x = pm[0] * focal, .y = pm[1] * focal, .z = pm[2] * focal, .w = pm[3] * focal},
                         r1 = {.x = -pm[4] * focal_y, .y = -pm[5] * focal_y, .z = -pm[6] * focal_y, .w = -pm[7] * focal_y},
                         r2 = {.x = pm[8], .y = pm[9], .z = pm[10], .w = pm[11]};
        shz_xmtrx_load_rows_3x4(&r0, &r1, &r2);
        const dcm_pvert *p = d->pv[gi];
        const dcm_strip *s = d->s + g->first_strip;
        const float uvs = q->uv_step, ds = depth_scale, cx = centre_x, cy = centre_y;
        const uint32_t *col = d->colour;
        for (unsigned si = 0; si < g->nstrips; si++) {
            unsigned n = s[si].len;
            for (unsigned j = 0; j < n; j++, p++) {
                shz_vec3_t v = shz_xmtrx_transform_point3(shz_vec3_init(p->p[0], p->p[1], p->p[2]));
                float iz = shz_invf_fsrra(v.z);
                uint32_t *o = pvr_dr_target();
                word x = {cx + v.x * iz}, y = {cy + v.y * iz}, z = {iz * ds}, u = {p->uv[0] * uvs},
                     w = {p->uv[1] * uvs};
                o[0] = j + 1 == n ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
                o[1] = x.u, o[2] = y.u, o[3] = z.u, o[4] = u.u, o[5] = w.u;
                o[6] = col[p->colour], o[7] = 0;
                pvr_dr_commit(o);
            }
            sent += n;
        }
    }
    return sent;
}

/* bruces_balls' way (kos-ports sh4zam/examples/bruces_balls), on the road */
SHZ_NO_UNROLL_LOOPS
static unsigned balls(const dc_set *d, const float m[12])
{
    unsigned sent = 0;
    header(strip_header(road_tex, PASS_OP, PVR_BLEND_SRCALPHA, PVR_BLEND_INVSRCALPHA, 0, 0, 1, 0, 0));
    for (unsigned gi = 0; gi < d->n.ngroups; gi++) {
        const dcm_group *g = &d->g[gi];
        const dcm_grid *q = &d->grid[gi];
        float pm[12];
        for (int r = 0; r < 12; r += 4) {
            pm[r + 3] = m[r] * q->origin[0] + m[r + 1] * q->origin[1] + m[r + 2] * q->origin[2] + m[r + 3];
            for (int k = 0; k < 3; k++)
                pm[r + k] = m[r + k] * q->step;
        }
        /* out: w (the depth) first, then x and y on the screen times w */
        const float cx = centre_x, cy = centre_y;
        shz_vec4_t rw = {.x = pm[8], .y = pm[9], .z = pm[10], .w = pm[11]}, rx, ry;
        rx = (shz_vec4_t){.x = focal * pm[0] + cx * pm[8], .y = focal * pm[1] + cx * pm[9],
                          .z = focal * pm[2] + cx * pm[10], .w = focal * pm[3] + cx * pm[11]};
        ry = (shz_vec4_t){.x = -focal_y * pm[4] + cy * pm[8], .y = -focal_y * pm[5] + cy * pm[9],
                          .z = -focal_y * pm[6] + cy * pm[10], .w = -focal_y * pm[7] + cy * pm[11]};
        shz_xmtrx_load_rows_4x4(&rw, &rx, &ry, &rw);
        const dcm_pvert *p = d->pv[gi];
        const dcm_strip *s = d->s + g->first_strip;
        const float uvs = q->uv_step, ds = depth_scale;
        const uint32_t *col = d->colour;
        for (unsigned si = 0; si < g->nstrips; si++) {
            unsigned n = s[si].len;
            for (int k = 0; k < 2; k++) { /* both halves: the command and offset colour stay */
                pvr_vertex_t *o = pvr_dr_target();
                o->flags = PVR_CMD_VERTEX;
                o->oargb = 0;
            }
            for (unsigned j = 0; j < n; j++, p++) {
                shz_vec4_t t = shz_xmtrx_transform_vec4(shz_vec4_init(p->p[0], p->p[1], p->p[2], 1.0f));
                pvr_vertex_t *o = pvr_dr_target();
                SHZ_MEMORY_BARRIER_SOFT();
                float iw = shz_invf_fsrra(t.x);
                if (j + 1 == n)
                    o->flags = PVR_CMD_VERTEX_EOL;
                o->x = t.y * iw;
                o->y = t.z * iw;
                o->z = iw * ds;
                o->u = p->uv[0] * uvs;
                o->v = p->uv[1] * uvs;
                o->argb = col[p->colour];
                pvr_dr_commit(o);
            }
            sent += n;
        }
    }
    return sent;
}

/* Falco's pinned pairs (dc_sq.h) with bruces_balls' w-first matrix */
static inline __attribute__((always_inline)) void pinned_vertex(const dcm_pvert *p, float cmd, float uvs,
                                                                float ds, const uint32_t *col)
{
    shz_vec4_t t = shz_xmtrx_transform_vec4(shz_vec4_init(p->p[0], p->p[1], p->p[2], 1.0f));
    float u = p->uv[0] * uvs, v = p->uv[1] * uvs, c = dc_sq_bits(col[p->colour]);
    float iw = shz_invf_fsrra(t.x);
    dc_sq_vertex(pvr_dr_target(), cmd, t.y * iw, t.z * iw, iw * ds, u, v, c, 0);
}

SHZ_NO_UNROLL_LOOPS
static unsigned pinned(const dc_set *d, const float m[12])
{
    unsigned sent = 0;
    const float vertex = dc_sq_bits(PVR_CMD_VERTEX), eol = dc_sq_bits(PVR_CMD_VERTEX_EOL);
    header(strip_header(road_tex, PASS_OP, PVR_BLEND_SRCALPHA, PVR_BLEND_INVSRCALPHA, 0, 0, 1, 0, 0));
    for (unsigned gi = 0; gi < d->n.ngroups; gi++) {
        const dcm_group *g = &d->g[gi];
        const dcm_grid *q = &d->grid[gi];
        float pm[12];
        for (int r = 0; r < 12; r += 4) {
            pm[r + 3] = m[r] * q->origin[0] + m[r + 1] * q->origin[1] + m[r + 2] * q->origin[2] + m[r + 3];
            for (int k = 0; k < 3; k++)
                pm[r + k] = m[r + k] * q->step;
        }
        const float cx = centre_x, cy = centre_y;
        shz_vec4_t rw = {.x = pm[8], .y = pm[9], .z = pm[10], .w = pm[11]}, rx, ry;
        rx = (shz_vec4_t){.x = focal * pm[0] + cx * pm[8], .y = focal * pm[1] + cx * pm[9],
                          .z = focal * pm[2] + cx * pm[10], .w = focal * pm[3] + cx * pm[11]};
        ry = (shz_vec4_t){.x = -focal_y * pm[4] + cy * pm[8], .y = -focal_y * pm[5] + cy * pm[9],
                          .z = -focal_y * pm[6] + cy * pm[10], .w = -focal_y * pm[7] + cy * pm[11]};
        shz_xmtrx_load_rows_4x4(&rw, &rx, &ry, &rw);
        const dcm_pvert *p = d->pv[gi];
        const dcm_strip *s = d->s + g->first_strip;
        const float uvs = q->uv_step, ds = depth_scale;
        const uint32_t *col = d->colour;
        for (unsigned si = 0; si < g->nstrips; si++) {
            unsigned n = s[si].len;
            for (unsigned j = 1; j < n; j++, p++)
                pinned_vertex(p, vertex, uvs, ds, col);
            pinned_vertex(p++, eol, uvs, ds, col);
            sent += n;
        }
    }
    return sent;
}

/* the road as float vertices, as a car's are (dcm_vert), for doa2() */
static dcm_vert fverts[GROUPS * ROWS * COLS * 4] __attribute__((aligned(32)));
static void make_float_road(const dc_set *d)
{
    for (unsigned gi = 0; gi < d->n.ngroups; gi++) {
        const dcm_group *g = &d->g[gi];
        const dcm_grid *q = &d->grid[gi];
        for (unsigned i = 0; i < g->nverts; i++) {
            const dcm_pvert *p = &d->pv[gi][i];
            fverts[g->first_vert + i] = (dcm_vert){q->origin[0] + p->p[0] * q->step, q->origin[1] + p->p[1] * q->step,
                                                   q->origin[2] + p->p[2] * q->step, p->uv[0] * q->uv_step,
                                                   p->uv[1] * q->uv_step, d->colour[p->colour]};
        }
    }
}

static inline __attribute__((always_inline)) void doa2_vertex(const dcm_vert *p, int last, float ds)
{
    SHZ_PREFETCH(p + 2);
    shz_vec4_t t = shz_xmtrx_transform_vec4(shz_vec4_init(p->x, p->y, p->z, 1.0f));
    void *sq = pvr_dr_target();
    float iw = shz_invf_fsrra(t.x);
    /* the address's top bits (0xe0000000 and up, bit 28 clear) say "vertex" */
    dc_sq_vertex(sq, last ? dc_sq_bits(PVR_CMD_VERTEX_EOL) : dc_sq_bits((uint32_t)sq), t.y * iw, t.z * iw, iw * ds,
                 p->u, p->v, dc_sq_bits(p->argb), 0);
}

SHZ_NO_UNROLL_LOOPS
static unsigned doa2(const dc_set *d, const float m[12])
{
    unsigned sent = 0;
    header(strip_header(road_tex, PASS_OP, PVR_BLEND_SRCALPHA, PVR_BLEND_INVSRCALPHA, 0, 0, 1, 0, 0));
    const float cx = centre_x, cy = centre_y, ds = depth_scale;
    shz_vec4_t rw = {.x = m[8], .y = m[9], .z = m[10], .w = m[11]}, rx, ry;
    rx = (shz_vec4_t){.x = focal * m[0] + cx * m[8], .y = focal * m[1] + cx * m[9], .z = focal * m[2] + cx * m[10],
                      .w = focal * m[3] + cx * m[11]};
    ry = (shz_vec4_t){.x = -focal_y * m[4] + cy * m[8], .y = -focal_y * m[5] + cy * m[9],
                      .z = -focal_y * m[6] + cy * m[10], .w = -focal_y * m[7] + cy * m[11]};
    shz_xmtrx_load_rows_4x4(&rw, &rx, &ry, &rw);
    for (unsigned gi = 0; gi < d->n.ngroups; gi++) {
        const dcm_group *g = &d->g[gi];
        const dcm_vert *p = &fverts[g->first_vert];
        const dcm_strip *s = d->s + g->first_strip;
        for (unsigned si = 0; si < g->nstrips; si++) {
            unsigned n = s[si].len;
            for (unsigned j = 1; j < n; j++, p++)
                doa2_vertex(p, 0, ds);
            doa2_vertex(p++, 1, ds);
            sent += n;
        }
    }
    return sent;
}

/* the compiled stream: a vertex record as the loop wants it, command word included */
typedef struct {
    uint32_t cmd;
    float x, y, z, u, v;
    uint32_t argb, pad;
} __attribute__((aligned(32))) stream_vert;
static stream_vert stream[GROUPS * ROWS * COLS * 4];
static unsigned stream_n;

static void make_stream(const dc_set *d)
{
    stream_n = 0;
    for (unsigned gi = 0; gi < d->n.ngroups; gi++) {
        const dcm_group *g = &d->g[gi];
        const dcm_grid *q = &d->grid[gi];
        const dcm_pvert *p = d->pv[gi];
        for (unsigned si = 0; si < g->nstrips; si++)
            for (unsigned j = 0, n = d->s[g->first_strip + si].len; j < n; j++, p++)
                stream[stream_n++] = (stream_vert){j + 1 == n ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX,
                                                   q->origin[0] + p->p[0] * q->step, q->origin[1] + p->p[1] * q->step,
                                                   q->origin[2] + p->p[2] * q->step, p->uv[0] * q->uv_step,
                                                   p->uv[1] * q->uv_step, d->colour[p->colour], 0};
    }
}

SHZ_NO_UNROLL_LOOPS
static unsigned stream_draw(const float m[12])
{
    header(strip_header(road_tex, PASS_OP, PVR_BLEND_SRCALPHA, PVR_BLEND_INVSRCALPHA, 0, 0, 1, 0, 0));
    const float cx = centre_x, cy = centre_y, ds = depth_scale;
    shz_vec4_t rw = {.x = m[8], .y = m[9], .z = m[10], .w = m[11]}, rx, ry;
    rx = (shz_vec4_t){.x = focal * m[0] + cx * m[8], .y = focal * m[1] + cx * m[9], .z = focal * m[2] + cx * m[10],
                      .w = focal * m[3] + cx * m[11]};
    ry = (shz_vec4_t){.x = -focal_y * m[4] + cy * m[8], .y = -focal_y * m[5] + cy * m[9],
                      .z = -focal_y * m[6] + cy * m[10], .w = -focal_y * m[7] + cy * m[11]};
    shz_xmtrx_load_rows_4x4(&rw, &rx, &ry, &rw);
    const stream_vert *p = stream, *end = stream + stream_n;
    for (; p < end; p++) {
        SHZ_PREFETCH(p + 1);
        shz_vec4_t t = shz_xmtrx_transform_vec4(shz_vec4_init(p->x, p->y, p->z, 1.0f));
        void *sq = pvr_dr_target();
        float iw = shz_invf_fsrra(t.x);
        dc_sq_vertex(sq, dc_sq_bits(p->cmd), t.y * iw, t.z * iw, iw * ds, p->u, p->v, dc_sq_bits(p->argb), 0);
    }
    return stream_n;
}

/* one vertex of pinned() into RAM: is each word where pvr_vertex_t has it? */
static int pinned_check(void)
{
    static pvr_vertex_t out __attribute__((aligned(32)));
    dc_sq_vertex(&out, dc_sq_bits(PVR_CMD_VERTEX), 1, 2, 3, 4, 5, dc_sq_bits(0x11223344u), dc_sq_bits(0x55667788u));
    int ok = out.flags == PVR_CMD_VERTEX && out.x == 1 && out.y == 2 && out.z == 3 && out.u == 4 && out.v == 5 &&
             out.argb == 0x11223344u && out.oargb == 0x55667788u;
    printf("VBENCH: dc_sq.h check %s: flags %08lx x %.0f y %.0f z %.0f u %.0f v %.0f argb %08lx oargb %08lx\n",
           ok ? "good" : "BAD, its line left out", (unsigned long)out.flags, out.x, out.y, out.z, out.u, out.v,
           (unsigned long)out.argb, (unsigned long)out.oargb);
    return ok;
}

/* sq_pairs.s */
typedef struct {
    const uint32_t *colour;
    float uv_step, depth_scale;
} vb_ctx;
uint32_t vb_sq_strip(uint32_t sq, const dcm_pvert *p, unsigned n, const vb_ctx *k);

/* XMTRX for sq_pairs.s: out (Y, W, flags, X), Y and X times W, on the screen */
static void pairs_matrix(const float m[12], const dcm_grid *q, uint32_t cmd)
{
    float pm[12];
    for (int r = 0; r < 12; r += 4) {
        pm[r + 3] = m[r] * q->origin[0] + m[r + 1] * q->origin[1] + m[r + 2] * q->origin[2] + m[r + 3];
        for (int k = 0; k < 3; k++)
            pm[r + k] = m[r + k] * q->step;
    }
    const float cx = centre_x, cy = centre_y;
    word flags = {.u = cmd};
    shz_vec4_t rw = {.x = pm[8], .y = pm[9], .z = pm[10], .w = pm[11]}, rf = {.w = flags.f}, rx, ry;
    rx = (shz_vec4_t){.x = focal * pm[0] + cx * pm[8], .y = focal * pm[1] + cx * pm[9],
                      .z = focal * pm[2] + cx * pm[10], .w = focal * pm[3] + cx * pm[11]};
    ry = (shz_vec4_t){.x = -focal_y * pm[4] + cy * pm[8], .y = -focal_y * pm[5] + cy * pm[9],
                      .z = -focal_y * pm[6] + cy * pm[10], .w = -focal_y * pm[7] + cy * pm[11]};
    shz_xmtrx_load_rows_4x4(&ry, &rw, &rf, &rx);
}

static unsigned pairs(const dc_set *d, const float m[12])
{
    unsigned sent = 0;
    header(strip_header(road_tex, PASS_OP, PVR_BLEND_SRCALPHA, PVR_BLEND_INVSRCALPHA, 0, 0, 1, 0, 0));
    for (unsigned gi = 0; gi < d->n.ngroups; gi++) {
        const dcm_group *g = &d->g[gi];
        pairs_matrix(m, &d->grid[gi], PVR_CMD_VERTEX);
        const vb_ctx k = {d->colour, d->grid[gi].uv_step, depth_scale};
        const dcm_pvert *p = d->pv[gi];
        const dcm_strip *s = d->s + g->first_strip;
        for (unsigned si = 0; si < g->nstrips; si++) {
            unsigned n = s[si].len;
            uint32_t sq = (uint32_t)pvr_dr_target();
            pvr_dr_addr = vb_sq_strip(sq, p, n, &k) ^ 32;
            p += n;
            sent += n;
        }
    }
    return sent;
}

/* sq_pairs.s into RAM once: the words where the PVR wants them, as pvr_vertex_t
   and the other loops have them? */
static int pairs_check(void)
{
    static uint32_t out[16] __attribute__((aligned(64))); /* the toggle is xor 32: bit 5 clear */
    static const dcm_pvert v[2] = {{{1, 2, 3}, {256, 512}, 1}, {{4, 5, 6}, {768, 1024}, 2}};
    static const uint32_t col[3] = {0x11111111u, 0x22222222u, 0x33333333u};
    const dcm_grid q = {{0, 0, 10}, 1, 1.0f / 256};
    const float m[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    const vb_ctx k = {col, q.uv_step, 1};
    pairs_matrix(m, &q, PVR_CMD_VERTEX);
    /* out and out + 8 stand for the two halves: the routine toggles by 32 bytes */
    uint32_t end = vb_sq_strip((uint32_t)out, v, 2, &k);
    pvr_vertex_t *a = (pvr_vertex_t *)out, *b = (pvr_vertex_t *)(out + 8);
    float za = 1.0f / 13, xa = centre_x + focal * 1 * za;
    int ok = end == (uint32_t)out && a->flags == PVR_CMD_VERTEX && b->flags == PVR_CMD_VERTEX_EOL &&
             a->argb == col[1] && b->argb == col[2] && a->u == 1.0f && a->v == 2.0f &&
             fabsf(a->x - xa) < 0.05f && fabsf(a->z - za) < 0.001f;
    printf("VBENCH: sq_pairs.s check %s: flags %08lx x %.2f (want %.2f) y %.2f z %.4f (want %.4f) u %.2f v %.2f "
           "argb %08lx; last flags %08lx\n",
           ok ? "good" : "BAD, its line left out", (unsigned long)a->flags, a->x, xa, a->y, a->z, za, a->u, a->v,
           (unsigned long)a->argb, (unsigned long)b->flags);
    return ok;
}

static unsigned triangles(const dc_set *d)
{
    unsigned n = 0;
    for (unsigned i = 0; i < d->n.nstrips; i++)
        n += d->s[i].len - 2u;
    return n;
}

/* Six of a real car (pc/dc/car/<label>.dcm, read through dcload's /pc) on a
   grid, two abreast, drawn by the game's own code (dc_render_parts, then
   draw_lists): lit by one sun, reflecting the road's texture as the
   course's map. The chase camera behind the last row, as at Tsukuba's grid. */
#define CAR_LABEL "ka_01"
static void cars(void)
{
    dc_course *car = dc_car_load("/pc", CAR_LABEL, 0, 0);
#ifdef VBENCH_PC
    if (!car)
        car = dc_car_load(VBENCH_PC, CAR_LABEL, 0, 0);
#endif
    if (!car) {
        printf("VBENCH: cars: no dc/car/" CAR_LABEL ".dcm in /pc nor the repo's pc/\n");
        return;
    }
    unsigned strips = 0, verts = 0;
    for (int set = 0; set < DCM_SETS; set++)
        if (set == DCM_WORLD)
            for (unsigned i = 0; i < car->set[set].n.nstrips; i++)
                strips++, verts += car->set[set].s[i].len & (SMALL - 1);
    course.light.env_tex = 0; /* the road's texture as the reflection map */
    course.light.env_color[0] = 0.5f, course.light.env_color[1] = 0.5f;
    r3d_lights lit = {.count = 1, .vertex_limit = 255.f / 128};
    const float sun[3] = {0.3f, -1, 0.4f}, amb[3] = {.35f, .35f, .35f}, dif[3] = {.8f, .8f, .75f},
                spec[3] = {.5f, .5f, .5f};
    memcpy(lit.direction[0], sun, sizeof sun);
    memcpy(lit.ambient[0], amb, sizeof amb);
    memcpy(lit.diffuse[0], dif, sizeof dif);
    memcpy(lit.specular[0], spec, sizeof spec);
    dc_cam cam = {.eye = {0, 1.8f, -7}, .r = {1, 0, 0}, .u = {0, 1, 0}, .f = {0, 0, 1},
                  .focal = 320 / 0.45f, .focal_y = 320 / 0.45f};
    float pitch = 0.08f, cp = cosf(pitch), sp = sinf(pitch);
    cam.u[1] = cp, cam.u[2] = sp, cam.f[1] = -sp, cam.f[2] = cp;
    const float rot[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1}, wheels[4][3] = {{0}};
    printf("VBENCH: cars: 6 of %s, its body %u strips, %u vertices (more with wheels, reflections)\n",
           CAR_LABEL, strips, verts);
    for (int how = 0; how < 9; how++) {
        uint64_t ns = 0;
        unsigned sent = 0, xf = 0;
        dc_render_fast_cars = how != 3;
        dc_render_car_skip = how == 4 ? 1 : how == 5 ? 2 : how == 6 ? 7 : how == 7 ? 15 : how == 8 ? 23 : 0;
        for (int f = 0; f < FRAMES; f++) {
            dc_stats stats;
            unsigned xf0 = dc_prof_count[DCP_VERTS_XFORM];
            dc_render_begin(&cam, &stats);
            pvr_wait_ready();
            pvr_scene_begin();
            uint64_t t0 = timer_ns_gettime64();
            for (int i = 0; i < 6; i++) {
                const float pos[3] = {i & 1 ? 1.8f : -1.8f, 0, 3 + 7.0f * (float)(i >> 1)};
                if (how == 0 || how >= 3)
                    dc_render_parts(car, &course, &lit, pos, rot, wheels, 0);
                else if (how == 1) /* unlit: what the light costs */
                    dc_render_parts(car, &course, NULL, pos, rot, wheels, 0);
                else /* far: no car near the camera, nothing needs cutting at the near plane */
                    dc_render_parts(car, &course, &lit, (const float[3]){pos[0], pos[1], pos[2] + 30}, rot,
                                    wheels, 0);
            }
            draw_lists(0);
            uint64_t t1 = timer_ns_gettime64();
            pvr_scene_finish();
            if (f >= 2) {
                ns += t1 - t0;
                sent += stats.verts;
                xf += dc_prof_count[DCP_VERTS_XFORM] - xf0;
            }
        }
        static const char *names[] = {"cars   6 lit, reflecting, fast_car", "cars   6 unlit",
                                      "cars   6 lit, 30 m further, fast_car", "cars   6 lit, reflecting, old path",
                                      "cars   fast_car, no light_vertex", "cars   fast_car, no reflect_vertex",
                                      "cars   fast_car, no light at all",
                                      "cars   fast_car, no light, nothing sent",
                                      "cars   fast_car, no light, no headers"};
        double per_v = (double)ns / sent;
        printf("VBENCH %-34s %6u sent, %6u transformed a frame: %6.1f ns = %5.0f cycles a sent vertex, "
               "%5.2f ms a frame\n",
               names[how], sent / (FRAMES - 2), xf / (FRAMES - 2), per_v, per_v / 5,
               (double)ns / (FRAMES - 2) / 1e6);
    }
    dc_course_free(car);
}

int main(int argc, char **argv)
{
    (void)argc, (void)argv;
    if (dc_render_init())
        return 1;
    road_tex = dc_calloc32(1, sizeof *road_tex);
    road_tex->vram = pvr_mem_malloc(64 * 64 * 2);
    road_tex->w = road_tex->h = 64;
    road_tex->tint = 0xff808080u;
    for (int i = 0; i < 64 * 64; i++)
        ((volatile uint16_t *)road_tex->vram)[i] = (uint16_t)((i ^ i >> 6) & 8 ? 0x8410 : 0x632c);
    course.ntex = 1;
    course.tex = road_tex;

    /* the chase camera's height, looking down the road from far enough back
       that every group is wholly on the screen (fast_group's case) */
    dc_cam cam = {.eye = {8, 2.2f, -36}, .r = {1, 0, 0}, .u = {0, 1, 0}, .f = {0, 0, 1},
                  .focal = 320 / 0.45f, .focal_y = 320 / 0.45f};
    float pitch = 0.04f, cp = cosf(pitch), sp = sinf(pitch);
    cam.u[1] = cp, cam.u[2] = sp, cam.f[1] = -sp, cam.f[2] = cp;

    enum { OLD, PLAIN, FAST, TIGHT, BALLS, PAIRS, PINNED, DOA2, STREAM };
    static const struct {
        const char *name;
        int rows, how;
    } methods[] = {
        {"quads  draw_set old path", 0, OLD},          {"quads  draw_set plain_group", 0, PLAIN},
        {"quads  draw_set fast_group", 0, FAST},       {"rows   draw_set old path", 1, OLD},
        {"rows   draw_set plain_group", 1, PLAIN},     {"rows   draw_set fast_group", 1, FAST},
        {"rows   tight loop", 1, TIGHT},               {"rows   bruces_balls way", 1, BALLS},
        {"rows   sq_pairs.s (Meese's way)", 1, PAIRS}, {"rows   pinned pairs (Falco's way)", 1, PINNED},
        {"rows   float verts, DOA2 tricks", 1, DOA2},  {"quads  compiled stream", 0, STREAM},
        {"rows   compiled stream", 1, STREAM},
    };
    printf("VBENCH: %d draws of %d groups of %dx%d cells a frame, %d frames\n"
           "VBENCH: quads = 4 vertices a strip (most of a course), rows = 34 a strip (the same road)\n"
           "VBENCH: draw_set old path    = dc_render.c's general strip loop (cars, shadows, translucent)\n"
           "VBENCH: draw_set plain_group = its loop for the course's unlit opaque strips, tests each strip\n"
           "VBENCH: draw_set fast_group  = the game's now: a group wholly on screen, no tests, dc_sq.h stores\n"
           "VBENCH: tight loop           = load, matrix, fsrra, store queue; no tests (bench.c)\n"
           "VBENCH: bruces_balls way     = w-first matrix, constant words once a strip (bench.c)\n"
           "VBENCH: sq_pairs.s           = command word from the matrix, 8-byte stores (asm)\n"
           "VBENCH: pinned pairs         = words pinned to dr8..dr14, four fmov.d (dc_sq.h)\n"
           "VBENCH: DOA2 tricks          = float vertices like a car's, sq address as command, prefetch\n"
           "VBENCH: compiled stream      = 32-byte records with their command word, no work a strip\n"
           "VBENCH:                        (the idea of Ninja's direct mode, njDirectDraw)\n",
           REPEAT, GROUPS, COLS, ROWS, FRAMES);
    const int pairs_ok = pairs_check(), pinned_ok = pinned_check();
    for (unsigned k = 0; k < sizeof methods / sizeof *methods; k++) {
        const int how = methods[k].how;
        if ((how == PAIRS && !pairs_ok) || (how >= PINNED && !pinned_ok))
            continue;
        make_road(methods[k].rows);
        if (how == DOA2)
            make_float_road(&course.set[DCM_WORLD]);
        if (how == STREAM)
            make_stream(&course.set[DCM_WORLD]);
        dc_render_plain = how <= FAST ? how : 2;
        uint64_t ns = 0;
        unsigned verts_sent = 0, fast_before = dc_render_fast_groups;
        for (int f = 0; f < FRAMES; f++) {
            dc_stats stats;
            dc_render_begin(&cam, &stats);
            depth_scale = COURSE_DEPTH;
            set_fog = 1;
            set_part = -1;
            pvr_wait_ready();
            pvr_scene_begin();
            pvr_list_begin(PVR_LIST_OP_POLY);
            last_hdr = NULL;
            unsigned sent = 0;
            const dc_set *d = &course.set[DCM_WORLD];
            uint64_t t0 = timer_ns_gettime64();
            for (int r = 0; r < REPEAT; r++)
                switch (how) {
                case TIGHT: sent += tight(d, cam_m); break;
                case BALLS: sent += balls(d, cam_m); break;
                case PAIRS: sent += pairs(d, cam_m); break;
                case PINNED: sent += pinned(d, cam_m); break;
                case DOA2: sent += doa2(d, cam_m); break;
                case STREAM: sent += stream_draw(cam_m); break;
                default: draw_set(&course, d, cam_m, PASS_OP, NULL, NULL);
                }
            uint64_t t1 = timer_ns_gettime64();
            pvr_list_finish();
            pvr_scene_finish();
            if (how <= FAST)
                sent = stats.verts;
            if (f >= 2) { /* the first frames make the headers and fill the caches */
                ns += t1 - t0;
                verts_sent += sent;
            }
        }
        unsigned tris = triangles(&course.set[DCM_WORLD]) * REPEAT * (FRAMES - 2);
        double per_v = (double)ns / verts_sent, per_t = (double)ns / tris;
        printf("VBENCH %-34s %6u vertices a frame: %6.1f ns = %5.0f cycles a vertex, %6.1f ns = %5.0f cycles a "
               "triangle, %5.2f ms a frame",
               methods[k].name, verts_sent / (FRAMES - 2), per_v, per_v / 5, per_t, per_t / 5,
               (double)ns / (FRAMES - 2) / 1e6);
        if (how == FAST)
            printf(" (fast groups %u of %u)", dc_render_fast_groups - fast_before, GROUPS * REPEAT * FRAMES);
        printf("\n");
    }
    cars();
    printf("VBENCH: done\n");
    return 0;
}
