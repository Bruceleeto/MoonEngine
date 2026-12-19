/* make dcsim: the part of KOS's pvr.h the game uses, for a PVR that only
   keeps count of its memory (dcsim.c). Nothing is drawn. */
#ifndef DCSIM_PVR_H
#define DCSIM_PVR_H
#include <stddef.h>
#include <stdint.h>
typedef void *pvr_ptr_t;
enum { PVR_UVFMT_32BIT, PVR_UVFMT_16BIT };
typedef struct __attribute__((aligned(32))) { uint32_t cmd, mode1, mode2, mode3, d[4]; } pvr_poly_hdr_t;
typedef struct { uint32_t flags; float x, y, z, u, v; uint32_t argb, oargb; } pvr_vertex_t;
typedef struct {
    int list_type;
    struct { int alpha, shading, fog_type, culling, color_clamp, clip_mode, modifier_mode, specular; } gen;
    struct { int src, dst, src_enable, dst_enable; } blend;
    struct { int color, uv, modifier; } fmt;
    struct { int comparison, write; } depth;
    struct {
        int enable, filter, mipmap, mipmap_bias, uv_flip, uv_clamp, alpha, env, width, height, format;
        pvr_ptr_t base;
    } txr;
} pvr_poly_cxt_t;
typedef struct {
    int opb_sizes[5], vertex_buf_size, dma_enabled, fsaa_enabled, autosort_disabled;
    int opb_overflow_count, vbuf_doublebuf_disabled;
} pvr_init_params_t;
typedef struct { float frame_rate; } pvr_stats_t;
enum { PVR_LIST_OP_POLY, PVR_LIST_OP_MOD, PVR_LIST_TR_POLY, PVR_LIST_TR_MOD, PVR_LIST_PT_POLY };
enum { PVR_BINSIZE_0 = 0, PVR_BINSIZE_8 = 8, PVR_BINSIZE_16 = 16, PVR_BINSIZE_32 = 32 };
enum { PVR_BLEND_ZERO, PVR_BLEND_ONE, PVR_BLEND_DESTCOLOR, PVR_BLEND_INVDESTCOLOR, PVR_BLEND_SRCALPHA,
       PVR_BLEND_INVSRCALPHA, PVR_BLEND_DESTALPHA,
    PVR_BLEND_INVDESTALPHA };
enum { PVR_UVCLAMP_NONE, PVR_UVCLAMP_V, PVR_UVCLAMP_U, PVR_UVCLAMP_UV };
#define PVR_TXRFMT_NONTWIDDLED (1 << 26)
enum { PVR_TXRENV_REPLACE, PVR_TXRENV_MODULATE, PVR_TXRENV_DECALALPHA, PVR_TXRENV_MODULATEALPHA };
enum { PVR_CULLING_NONE, PVR_CULLING_SMALL, PVR_CULLING_CCW, PVR_CULLING_CW };
enum { PVR_FILTER_NONE, PVR_FILTER_BILINEAR = 2 };
enum { PVR_DEPTHCMP_GREATER = 4, PVR_DEPTHCMP_GEQUAL = 6, PVR_DEPTHCMP_ALWAYS = 7 };
enum { PVR_TXRALPHA_ENABLE, PVR_TXRALPHA_DISABLE, PVR_ALPHA_DISABLE = 0, PVR_ALPHA_ENABLE };
enum { PVR_DEPTHWRITE_ENABLE, PVR_DEPTHWRITE_DISABLE, PVR_SPECULAR_DISABLE = 0, PVR_SPECULAR_ENABLE };
enum { PVR_MIPMAP_DISABLE, PVR_MIPMAP_ENABLE, PVR_MIPBIAS_NORMAL = 4, PVR_FOG_TABLE = 0, PVR_FOG_VERTEX, PVR_FOG_DISABLE };
enum { PVR_PAL_ARGB1555, PVR_PAL_RGB565, PVR_PAL_ARGB4444, PVR_PAL_ARGB8888 };
#define PVR_TXRFMT_VQ_ENABLE (1 << 30)
#define PVR_TXRFMT_ARGB1555 (0 << 27)
#define PVR_TXRFMT_RGB565 (1 << 27)
#define PVR_TXRFMT_ARGB4444 (2 << 27)
#define PVR_TXRFMT_PAL4BPP (5 << 27)
#define PVR_TXRFMT_TWIDDLED (0 << 26)
#define PVR_TXRFMT_4BPP_PAL(x) ((x) << 21)
#define PVR_CMD_VERTEX 0xe0000000u
#define PVR_CMD_VERTEX_EOL 0xf0000000u
int pvr_init(const pvr_init_params_t *p);
int pvr_shutdown(void);
pvr_ptr_t pvr_mem_malloc(size_t n);
void pvr_mem_free(pvr_ptr_t p);
size_t pvr_mem_available(void);
int pvr_wait_ready(void);
int pvr_wait_render_done(void);
void pvr_scene_begin(void);
int pvr_scene_begin_rtt(pvr_ptr_t txr, uint32_t w, uint32_t h, uint32_t stride);
int pvr_scene_finish(void);
int pvr_get_stats(pvr_stats_t *s);
static inline int pvr_list_begin(int l) { (void)l; return 0; }
static inline int pvr_list_finish(void) { return 0; }
int pvr_prim(const void *d, size_t n);
/* direct render: a vertex written to a store queue half, sent on commit */
static inline void *dcsim_dr_target(void)
{
    static uint32_t half[2][8] __attribute__((aligned(32)));
    static int at;
    return half[at ^= 1];
}
#define pvr_dr_target(...) dcsim_dr_target()
#define pvr_dr_commit(addr) pvr_prim((addr), 32)
static inline void pvr_txr_load(const void *s, pvr_ptr_t d, uint32_t n) { (void)s, (void)d, (void)n; }
/* KOS writes a header with movca.l: off a 32-byte line, a real SH4 (not
   Flycast) loses what else is in that line. */
void dcsim_header_at(uintptr_t at);
static inline void pvr_poly_compile(pvr_poly_hdr_t *h, const pvr_poly_cxt_t *c)
{
    dcsim_header_at((uintptr_t)h);
    *h = (pvr_poly_hdr_t){.cmd = 0x80000000u, .d = {(uint32_t)c->blend.src, (uint32_t)c->blend.dst, (uint32_t)c->list_type, c->txr.base ? (c->fmt.uv ? 5 : 6) + (c->gen.specular != 0) : 4}}; /* words a vertex */
}
static inline void pvr_poly_cxt_col(pvr_poly_cxt_t *c, int l) { *c = (pvr_poly_cxt_t){.list_type = l}; }
static inline void pvr_poly_cxt_txr(pvr_poly_cxt_t *c, int l, int f, int w, int h, pvr_ptr_t b, int filter)
{
    *c = (pvr_poly_cxt_t){.list_type = l, .txr = {.format = f, .width = w, .height = h, .base = b, .filter = filter}};
}
static inline void pvr_set_bg_color(float r, float g, float b) { (void)r, (void)g, (void)b; }
static inline void pvr_set_pal_format(int f) { (void)f; }
static inline void pvr_set_pal_entry(uint32_t i, uint32_t v) { (void)i, (void)v; }
static inline void pvr_fog_table_color(float a, float r, float g, float b) { (void)a, (void)r, (void)g, (void)b; }
static inline void pvr_fog_far_depth(float d) { (void)d; }
static inline void pvr_fog_table_custom(float *t) { (void)t; }
#endif
