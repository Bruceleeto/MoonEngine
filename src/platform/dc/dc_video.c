/*
 * The platform layer's 2D drawing on the PVR (video_gl.c on the PC).
 * Everything goes to the translucent list with autosort off, so quads blend
 * in the order the menus draw them. Textures are 16-bit, twiddled, in the
 * next power of two (those of up to 16 colours, the fonts, with 4-bit texels
 * and a palette); nothing is kept in main RAM. A race's 3D goes into the
 * frame's other lists first (dc_video_take_lists).
 */
#include "dc_sample.h"
#include <dc/pvr.h>
#include <dc/video.h>
#include <malloc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "dc_alive.h"
#include "dc_prof.h"
#include "platform/platform.h"
#include "plat_sdl.h"
#include "video_gl.h"
#include "dc_render.h"

#define SCREEN_W 640
#define SCREEN_H 480

struct plat_texture {
    int w, h;   /* the image */
    int tw, th; /* its power-of-two texture */
    int format; /* PVR_TXRFMT_*, a 4-bit texture's palette with it */
    int bank;   /* its palette + 1 */
    uint64_t hash; /* a 4-bit texture's pixels: equal ones share their VRAM */
    pvr_ptr_t vram;
    uint32_t base;  /* where the PVR reads from: before vram with a short VQ codebook */
    size_t bytes;
    plat_texture *next;
    int used;       /* the frame it was last drawn, or failed to load */
    int reloadable; /* plat_texture_reloadable */
    pvr_poly_hdr_t hdr[2]; /* blended by the texel's alpha; by the vertex's alone */
};

enum { BLEND_TEXEL, BLEND_FIXED };

static int ready, in_frame, tr_open;
static float view_w = 640, view_h = 448, scale = 1, off_x, off_y, side_margin;
static float panel_y, panel_h; /* a clipped half of a split screen, in screen pixels */
static float clip[4];          /* x0 y0 x1 y1 in screen pixels */
static int clip_on;
static pvr_poly_hdr_t solid_hdr;
static const pvr_poly_hdr_t *last_hdr;
static int frames_presented;
static unsigned vertex_bytes, vertex_most; /* the 3D's: last frame, any frame */

static void compile(pvr_poly_hdr_t *hdr, const plat_texture *t, int fixed)
{
    pvr_poly_cxt_t cxt;
    if (t) {
        pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, t->format | PVR_TXRFMT_TWIDDLED, t->tw, t->th,
                         (pvr_ptr_t)t->base, PVR_FILTER_BILINEAR);
        cxt.txr.alpha = fixed ? PVR_TXRALPHA_DISABLE : PVR_TXRALPHA_ENABLE;
        cxt.txr.env = fixed ? PVR_TXRENV_MODULATE : PVR_TXRENV_MODULATEALPHA;
        cxt.txr.uv_clamp = PVR_UVCLAMP_UV;
    } else
        pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    cxt.gen.alpha = PVR_ALPHA_ENABLE;
    cxt.gen.culling = PVR_CULLING_NONE;
    cxt.depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt.depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt.blend.src = PVR_BLEND_SRCALPHA;
    cxt.blend.dst = PVR_BLEND_INVSRCALPHA;
    pvr_poly_compile(hdr, &cxt);
}

/* ---- the screen ----------------------------------------------------------- */

static void layout_view(void)
{
    float top = panel_h > 0 ? panel_y : 0, height = panel_h > 0 ? panel_h : SCREEN_H;
    scale = height / view_h;
    if (panel_h > 0) /* half a screen has its own 640-wide space: not a uniform scale */
        side_margin = 0, off_x = 0;
    else {
        side_margin = (SCREEN_W / scale - view_w) * 0.5f;
        off_x = side_margin * scale;
    }
    off_y = top;
}

static float scale_x(void)
{
    return panel_h > 0 ? SCREEN_W / view_w : scale;
}

int plat_video_init(const plat_video_desc *desc)
{
    (void)desc;
    if (ready)
        return 0;
    pvr_init_params_t params = {
        .opb_sizes = {PVR_BINSIZE_32, PVR_BINSIZE_0, PVR_BINSIZE_32, PVR_BINSIZE_0, PVR_BINSIZE_16},
        /* two vertex buffers: the CPU sends a frame while the PVR draws the
           last (with one, pvr_list_begin waited for the PVR, about 14 ms a
           frame at Tsukuba) */
        .vertex_buf_size = DC_VERTEX_KB * 1024,
        .autosort_disabled = 1,
        .opb_overflow_count = 3,
    };
    if (pvr_init(&params))
        return -1;
    printf("PVR: two vertex buffers of %u KB, %u KB for textures\n", DC_VERTEX_KB,
           (unsigned)(pvr_mem_available() / 1024));
    pvr_set_bg_color(0, 0, 0);
    pvr_set_pal_format(PVR_PAL_ARGB8888);
    compile(&solid_hdr, NULL, 0);
    ready = 1;
    layout_view();
    dc_prof_init();
    dc_alive_start();
    printf("video: PVR, %u KB for textures\n", (unsigned)(pvr_mem_available() / 1024));
    return 0;
}

void plat_video_shutdown(void)
{
    if (ready)
        pvr_shutdown();
    ready = 0;
}

void plat_video_begin_frame(void)
{
    if (!ready || in_frame)
        return;
    SWP_VOID(SWP_GPU_FENCE, dc_pvr_wait_ready()); /* "gpu wait": the last frame shown */
    last_hdr = NULL;
    clip_on = 0;
    in_frame = 1;
    tr_open = 0;
}

/* The 2D list, opened by the frame's first quad: a 3D scene comes before. */
static int scene_open;
void dc_video_begin_scene(void) /* not before a picture for the scene is made (draw_picture) */
{
    if (!scene_open) {
        swp_push(SWP_WAIT_BEGIN); /* one vertex buffer: may wait for the last frame's drawing */
        pvr_scene_begin();
        swp_pop();
    }
    scene_open = 1;
}
static void open_2d(void)
{
    dc_video_begin_scene();
    if (!tr_open)
        pvr_list_begin(PVR_LIST_TR_POLY);
    tr_open = 1;
}

int dc_video_take_lists(void)
{
    if (!in_frame || tr_open)
        return 0;
    tr_open = 1; /* dc_render_lists leaves it so */
    last_hdr = NULL;
    return 1;
}

void dc_video_scene(void)
{
    if (!in_frame)
        return;
    open_2d();
    dc_render_translucent();
    last_hdr = NULL;
}

/* Menu tests: /pc/shots/menu.txt holds lines "<ms> shot" and "<ms> key
   <keycode>", in order, from the first frame; shots go to
   /pc/shots/menu_<count>.ppm, "<ms> wait <page>" waits for a page and counts
   the times after it from there (ms only names it), "<ms> until <page>" also
   presses Return every <ms> until then, "<ms> quit" leaves, "<ms> heap" lists the heap (MEMTRACE=1), "<ms> prof" shows or hides the profiler. No file, no effect. */
static char page[32];
void dc_video_page(const char *name)
{
    snprintf(page, sizeof page, "%s", name);
}

void dc_memtrace_dump(void) __attribute__((weak)); /* dc_memtrace.c, MEMTRACE=1 */
static void run_script(void)
{
    static FILE *script;
    static int state, at, key;
    static char what[8], wanted[32];
    static int shots;
    static uint64_t start;
    if (!state) {
        state = (script = fopen("/pc/shots/menu.txt", "r")) ? 1 : -1;
        start = plat_time_ns();
    }
    if (state < 0)
        return;
    if (state == 1) {
        key = 0;
        if (fscanf(script, "%d %7s", &at, what) != 2 ||
            (!strcmp(what, "key") && fscanf(script, "%d", &key) != 1) ||
            ((!strcmp(what, "wait") || !strcmp(what, "until") || !strcmp(what, "wheel") ||
              !strcmp(what, "wing")) &&
             fscanf(script, "%31s", wanted) != 1)) {
            fclose(script);
            state = -1;
            return;
        }
        state = 2;
    }
    if (!strcmp(what, "wait") || !strcmp(what, "until")) {
        if (strcmp(page, wanted)) { /* until: Return every <ms>, for a page that may miss one */
            if (*what == 'u' && plat_time_ns() - start >= (uint64_t)at * 1000000) {
                plat_inject_key(13);
                start = plat_time_ns();
            }
            return;
        }
        start = plat_time_ns();
        state = 1;
        return;
    }
    if (plat_time_ns() - start < (uint64_t)at * 1000000)
        return;
    state = 1;
    if (key)
        plat_inject_key(key);
    else if (!strcmp(what, "quit"))
        exit(0);
    else if (!strcmp(what, "prof"))
        dc_prof_toggle();
    else if (!strcmp(what, "sample")) /* where the CPU is: /pc/shots/samples.bin, tools/dc_samples.py */
        dc_sample_start();
    else if (!strcmp(what, "wheel") || !strcmp(what, "wing")) /* on every car loaded from here on */
        strcpy(dc_fit_test[what[2] == 'n'], wanted);
    else if (!strcmp(what, "hang")) /* to see dc_alive.c notice */
        for (volatile int on = 1; on;)
            ;
    else if (!strcmp(what, "heap")) {
        unsigned stack = 0, most = dc_stack_used(&stack);
        if (stack)
            printf("stack: %u of %u KB used at most\n", most / 1024, stack / 1024);
        if (dc_memtrace_dump)
            dc_memtrace_dump();
    }
    else {
        char path[64];
        static uint8_t row[SCREEN_W * 3];
        dc_pvr_wait_ready();
        vid_waitvbl();
        vid_waitvbl();
        const volatile uint16_t *screen =
            (const volatile uint16_t *)(0xa5000000u | (*(volatile uint32_t *)0xa05f8050 & 0x7fffffu));
        snprintf(path, sizeof path, "/pc/shots/menu_%05d.ppm", ++shots);
        FILE *f = fopen(path, "wb");
        if (f)
            fprintf(f, "P6\n%d %d\n255\n", SCREEN_W, SCREEN_H);
        for (int y = 0; f && y < SCREEN_H; y++) {
            for (int x = 0; x < SCREEN_W; x++) {
                unsigned c = screen[y * SCREEN_W + x];
                row[x * 3] = (uint8_t)(c >> 11 << 3);
                row[x * 3 + 1] = (uint8_t)((c >> 5 & 63) << 2);
                row[x * 3 + 2] = (uint8_t)((c & 31) << 3);
            }
            fwrite(row, sizeof row, 1, f);
        }
        if (f)
            fclose(f);
        pvr_stats_t st;
        pvr_get_stats(&st);
        printf("script: %s frame %d, %.1f fps, vertices %u KB (most %u KB), %u KB VRAM free, "
               "%u KB heap used\n", path, frames_presented, (double)st.frame_rate,
               vertex_bytes / 1024, vertex_most / 1024,
               (unsigned)(pvr_mem_available() / 1024), (unsigned)(mallinfo().uordblks / 1024));
    }
}

void plat_video_end_frame(void)
{
    if (!in_frame)
        return;
    open_2d();
    dc_prof_draw();
    pvr_list_finish();
    vertex_bytes = dc_render_sent * 32;
    dc_render_sent = 0;
    if (vertex_bytes > vertex_most)
        vertex_most = vertex_bytes;
    dc_alive_frame();
    SWP_VOID(SWP_SWAP, pvr_scene_finish());
    in_frame = scene_open = 0;
    frames_presented++;
    dc_prof_frame();
    run_script();
    dc_sample_poll();
}

void plat_video_set_view(float width, float height)
{
    if (width > 0 && height > 0) {
        view_w = width;
        view_h = height;
    }
    layout_view();
}

void plat_video_view_rect(int *w, int *h, int *x, int *y)
{
    if (w)
        *w = (int)(view_w + .5f);
    if (h)
        *h = (int)(view_h + .5f);
    if (x)
        *x = 0;
    if (y)
        *y = (int)(off_y + .5f);
}

float video_view_height(void)
{
    return view_h;
}

float video_projection_x(void)
{
    return view_w / (view_h * (4.f / 3.f));
}

void video_viewport(float x, float y, float w, float h, int *vx, int *vy, int *vw, int *vh)
{
    *vx = (int)floorf(off_x + x * scale_x() + .5f);
    *vy = (int)floorf(off_y + y * scale + .5f);
    *vw = (int)floorf(w * scale_x() + .5f);
    *vh = (int)floorf(h * scale + .5f);
    if (x == 0 && w == view_w) {
        *vx = 0;
        *vw = SCREEN_W;
    }
}

void plat_set_clip(float x, float y, float w, float h)
{
    clip_on = w > 0 && h > 0;
    if (!clip_on)
        return;
    float rx = floorf(x), rw = floorf(w + .5f);
    clip[0] = off_x + rx * scale_x();
    clip[1] = off_y + floorf(y) * scale;
    clip[2] = clip[0] + rw * scale_x();
    clip[3] = clip[1] + floorf(h + .5f) * scale;
    if (rx <= 0 && rx + rw >= view_w) {
        clip[0] = 0;
        clip[2] = SCREEN_W;
    }
}

void video_ui_panel(float y, float h)
{
    int vx, vy, vw, vh;
    clip_on = 0;
    if (h > 0) {
        panel_h = 0;
        layout_view();
        video_viewport(0, y, 640, h, &vx, &vy, &vw, &vh);
        panel_y = (float)vy;
        panel_h = (float)vh;
    } else
        panel_h = 0;
    layout_view();
}

int plat_window_size(int *width, int *height)
{
    if (width)
        *width = SCREEN_W;
    if (height)
        *height = SCREEN_H;
    return 1;
}
int plat_display_size(int *width, int *height)
{
    return plat_window_size(width, height);
}
int plat_window_focused(void)
{
    return 1;
}
int plat_window_fullscreen(void)
{
    return 1;
}

/* ---- textures ------------------------------------------------------------- */

static int next_pow2(int n)
{
    int p = 8;
    while (p + p / 16 < n && p < 1024) /* 130 pixels go in 128 */
        p <<= 1;
    return p;
}

static uint16_t pack(const uint8_t *c, int format)
{
    if (format == PVR_TXRFMT_RGB565)
        return (uint16_t)((c[0] >> 3) << 11 | (c[1] >> 2) << 5 | c[2] >> 3);
    if (format == PVR_TXRFMT_ARGB1555)
        return (uint16_t)((c[3] >= 128) << 15 | (c[0] >> 3) << 10 | (c[1] >> 3) << 5 | c[2] >> 3);
    return (uint16_t)(((c[3] + 8) * 15 / 255 > 15 ? 15 : (c[3] + 8) * 15 / 255) << 12 |
                      (c[0] >> 4) << 8 | (c[1] >> 4) << 4 | c[2] >> 4);
}

/* Bit n of x spread to bit 2n, for twiddled addresses. */
static unsigned spread(unsigned x)
{
    x = (x | x << 8) & 0x00ff00ffu;
    x = (x | x << 4) & 0x0f0f0f0fu;
    x = (x | x << 2) & 0x33333333u;
    return (x | x << 1) & 0x55555555u;
}

/* Straight into VRAM, 16 bits at a time (it takes no bytes): no copy in RAM.
   The image's last row and column repeat into the padding for the filter. */
static void upload(plat_texture *t, const uint8_t *rgba)
{
    volatile uint16_t *out = (volatile uint16_t *)t->vram;
    int small = t->tw < t->th ? t->tw : t->th, bits = 0;
    while (1 << bits < small)
        bits++;
    int rows = t->h < t->th ? t->h + 1 : t->th, cols = t->w < t->tw ? t->w + 1 : t->tw;
    for (int y = 0; y < rows; y++) {
        int sy = t->h <= t->th ? (y < t->h ? y : t->h - 1) : y * t->h / t->th;
        const uint8_t *row = rgba + (size_t)sy * t->w * 4;
        unsigned yb = spread((unsigned)y & (small - 1)), far_y = (unsigned)y >> bits;
        for (int x = 0; x < cols; x++) {
            int sx = t->w <= t->tw ? (x < t->w ? x : t->w - 1) : x * t->w / t->tw;
            unsigned far = ((unsigned)x >> bits) + far_y; /* one of them is 0 */
            unsigned at = far << (2 * bits) | spread((unsigned)x & (small - 1)) << 1 | yb;
            out[at] = pack(row + sx * 4, t->format);
        }
    }
}

/* ---- 16-colour textures: the PVR's 1024 palette entries as 64 of 16 */
static struct {
    uint32_t c[16];
    int users;
} banks[64];

/* The image's colours, sorted by first use; 0 when there are more than 16. */
static int count_colours(const uint8_t *rgba, int n, uint32_t c[16])
{
    int used = 0;
    uint32_t last = 0;
    for (int i = 0; i < n; i++) {
        const uint8_t *p = rgba + i * 4;
        uint32_t v = (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
        if (i && v == last)
            continue;
        last = v;
        int k = 0;
        while (k < used && c[k] != v)
            k++;
        if (k == used) {
            if (used == 16)
                return 0;
            c[used++] = v;
        }
    }
    for (int k = used; k < 16; k++)
        c[k] = 0;
    return used;
}

static int take_bank(const uint32_t c[16])
{
    int at = -1;
    for (int b = 0; b < 64; b++)
        if (banks[b].users && !memcmp(banks[b].c, c, sizeof banks[b].c))
            at = b;
    for (int b = 0; b < 64 && at < 0; b++)
        if (!banks[b].users) {
            at = b;
            memcpy(banks[b].c, c, sizeof banks[b].c);
            for (int k = 0; k < 16; k++)
                pvr_set_pal_entry((uint32_t)(b * 16 + k), c[k]);
        }
    if (at >= 0)
        banks[at].users++;
    return at;
}

static void drop_bank(plat_texture *t)
{
    if (t->bank)
        banks[t->bank - 1].users--;
    t->bank = 0;
}

/* upload() with 4-bit texels, the even one of a pair in the low half: the place
   of the image's colour in the bank, or texel itself where there is no rgba. */
static int upload_pal(plat_texture *t, const uint8_t *rgba, const uint8_t *texel)
{
    uint8_t *out = calloc(1, t->bytes);
    if (!out)
        return 0;
    const uint32_t *c = banks[t->bank - 1].c;
    int small = t->tw < t->th ? t->tw : t->th, bits = 0, k = 0;
    while (1 << bits < small)
        bits++;
    int rows = t->h < t->th ? t->h + 1 : t->th, cols = t->w < t->tw ? t->w + 1 : t->tw;
    for (int y = 0; y < rows; y++) {
        int sy = t->h <= t->th ? (y < t->h ? y : t->h - 1) : y * t->h / t->th;
        unsigned yb = spread((unsigned)y & (small - 1)), far_y = (unsigned)y >> bits;
        for (int x = 0; x < cols; x++) {
            size_t from = (size_t)sy * t->w + (t->w <= t->tw ? (x < t->w ? x : t->w - 1) : x * t->w / t->tw);
            if (rgba) {
                const uint8_t *p = rgba + from * 4;
                uint32_t v = (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
                if (c[k] != v)
                    for (k = 0; k < 15 && c[k] != v;)
                        k++;
            } else
                k = texel[from];
            unsigned at = (((unsigned)x >> bits) + far_y) << (2 * bits) |
                          spread((unsigned)x & (small - 1)) << 1 | yb;
            out[at >> 1] |= (uint8_t)(k << ((at & 1) * 4));
        }
    }
    pvr_txr_load(out, t->vram, t->bytes);
    free(out);
    return 1;
}

static int pick_format(const uint8_t *rgba, int n)
{
    int format = PVR_TXRFMT_RGB565;
    for (int i = 0; i < n; i++) {
        uint8_t a = rgba[i * 4 + 3];
        if (a > 8 && a < 247)
            return PVR_TXRFMT_ARGB4444;
        if (a <= 8)
            format = PVR_TXRFMT_ARGB1555;
    }
    return format;
}

/* every texture in VRAM, for the report when it runs out */
static plat_texture *live;
static void report(void)
{
    static int told;
    unsigned used = 0, image = 0, n = 0;
    for (plat_texture *t = live; t; t = t->next) {
        plat_texture *o = t->next;
        while (o && o->vram != t->vram)
            o = o->next;
        used += o ? 0 : t->bytes;
        image += t->w * t->h * 2;
        n++;
    }
    printf("video: %u textures, %u KB in VRAM, %u KB without padding\n", n, used / 1024, image / 1024);
    for (plat_texture *t = live; t && !told; t = t->next)
        printf("texture %dx%d in %dx%d format %x\n", t->w, t->h, t->tw, t->th, t->format >> 27);
    told = 1;
}

static void release(plat_texture *t)
{
    for (plat_texture **at = &live; *at; at = &(*at)->next)
        if (*at == t) {
            *at = t->next;
            break;
        }
    int shared = 0;
    for (plat_texture *o = live; o && !shared; o = o->next)
        shared = o->vram == t->vram;
    if (!shared)
        pvr_mem_free(t->vram);
    t->vram = NULL;
}

/* The menus, the HUD and the pause menu each load the same fonts. */
static int share(plat_texture *t)
{
    for (plat_texture *o = live; o; o = o->next)
        if (o->bank && o->hash == t->hash && o->w == t->w && o->h == t->h) {
            t->tw = o->tw;
            t->th = o->th;
            t->used = frames_presented;
            t->vram = o->vram;
            t->base = o->base;
            t->bytes = o->bytes;
            t->next = live;
            live = t;
            return 1;
        }
    return 0;
}

/* The reloadable texture longest undrawn; the PVR may still read the last
   two frames' textures. */
static int evict(void)
{
    plat_texture *oldest = NULL;
    for (plat_texture *t = live; t; t = t->next)
        if (t->reloadable && t->used < frames_presented - 3 && (!oldest || t->used < oldest->used))
            oldest = t;
    if (oldest)
        release(oldest);
    return oldest != NULL;
}

/* what the 2D's textures take, shared ones once */
unsigned dc_video_vram(void)
{
    unsigned sum = 0;
    for (const plat_texture *t = live; t; t = t->next) {
        const plat_texture *o = live;
        while (o != t && o->vram != t->vram)
            o = o->next;
        sum += t->vram && o == t ? (unsigned)t->bytes : 0;
    }
    return sum;
}

int dc_video_evict(void)
{
    return evict();
}

static pvr_ptr_t find_vram(size_t bytes)
{
    for (;;) {
        pvr_ptr_t at = pvr_mem_available() >= bytes ? pvr_mem_malloc(bytes) : NULL;
        if (at || (!evict() && !dc_render_evict())) /* the menus' own first */
            return at;
    }
}

static int place(plat_texture *t)
{
    t->tw = next_pow2(t->w);
    t->th = next_pow2(t->h);
    t->used = frames_presented;
    size_t bytes = (size_t)t->tw * t->th * 2;
    /* a long texture is a row of squares: those past the image are never read */
    int side = t->tw < t->th ? t->tw : t->th, size = t->tw > t->th ? t->w : t->h;
    if (t->w <= t->tw && t->h <= t->th && size / side + 1 < (t->tw > t->th ? t->tw : t->th) / side)
        bytes = (size_t)side * side * 2 * (size / side + 1);
    size_t whole = (size_t)t->tw * t->th * 2;
    if (t->bank)
        bytes /= 4, whole /= 4;
    t->vram = find_vram(bytes);
    if (t->vram && bytes < whole && (uint32_t)t->vram + whole > 0xa4800000u) {
        /* its unread end past the end of VRAM: Flycast draws a solid box */
        pvr_mem_free(t->vram);
        bytes = whole;
        t->vram = find_vram(bytes);
    }
    if (!t->vram && !t->bank && t->tw >= 64 && t->th >= 64) { /* at half its size, then */
        t->tw /= 2;
        t->th /= 2;
        bytes = (size_t)t->tw * t->th * 2;
        t->vram = find_vram(bytes);
    }
    if (!t->vram) {
        printf("video: no VRAM for a %dx%d texture (%u KB, %u KB free)\n", t->w, t->h,
               (unsigned)(bytes / 1024), (unsigned)(pvr_mem_available() / 1024));
        report();
        return 0;
    }
    t->base = (uint32_t)t->vram;
    t->bytes = bytes;
    t->next = live;
    live = t;
    return 1;
}

static void compile_both(plat_texture *t)
{
    compile(&t->hdr[BLEND_TEXEL], t, 0);
    compile(&t->hdr[BLEND_FIXED], t, 1);
}

plat_texture *plat_texture_create(int w, int h, const uint8_t *rgba)
{
    plat_texture *t;
    if (w <= 0 || h <= 0 || !ready || !(t = dc_calloc32(1, sizeof *t)))
        return NULL;
    t->w = w;
    t->h = h;
    uint32_t colours[16];
    if (rgba && w * h >= 64 * 64 && w <= 1024 && h <= 1024 && count_colours(rgba, w * h, colours) &&
        (t->bank = take_bank(colours) + 1)) {
        t->format = PVR_TXRFMT_PAL4BPP | PVR_TXRFMT_4BPP_PAL(t->bank - 1);
        t->hash = 1469598103934665603ull; /* FNV-1a */
        for (size_t i = 0; i < (size_t)w * h * 4; i++)
            t->hash = (t->hash ^ rgba[i]) * 1099511628211ull;
        if (share(t)) {
            compile_both(t);
            return t;
        }
        if (place(t)) {
            if (upload_pal(t, rgba, NULL)) {
                compile_both(t);
                return t;
            }
            release(t);
        }
        drop_bank(t);
    }
    /* without pixels yet, plat_texture_update brings them, alpha and all */
    t->format = rgba ? pick_format(rgba, w * h) : PVR_TXRFMT_ARGB4444;
    if (!place(t))
        return t; /* lost: not drawn, and loaded again if it can be */
    if (rgba)
        upload(t, rgba);
    compile_both(t);
    return t;
}

/* Two images of one size drawn over each other, a font's letters and their
   outlines: where they have at most 16 pairs of colours between them, one 4-bit
   texture seen through two palettes. Else two textures. */
void plat_texture_create_pair(int w, int h, const uint8_t *a, const uint8_t *b, plat_texture **ta, plat_texture **tb)
{
    uint32_t c[2][16] = {{0}};
    uint8_t *texel = ready && a && b && w > 0 && h > 0 && w <= 1024 && h <= 1024 ? malloc((size_t)w * h) : NULL;
    plat_texture *t[2] = {NULL, NULL};
    int used = 0, k = 0, ok = texel != NULL;
    uint64_t hash = 1469598103934665603ull ^ 2; /* FNV-1a; not what create() makes of the same bytes */
    for (int i = 0; ok && i < w * h; i++) {
        const uint8_t *p = a + i * 4, *q = b + i * 4;
        uint32_t v = (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16 | (uint32_t)p[1] << 8 | p[2];
        uint32_t o = (uint32_t)q[3] << 24 | (uint32_t)q[0] << 16 | (uint32_t)q[1] << 8 | q[2];
        if (k >= used || c[0][k] != v || c[1][k] != o)
            for (k = 0; k < used && (c[0][k] != v || c[1][k] != o);)
                k++;
        if (k == 16)
            ok = 0;
        else if (k == used) {
            c[0][k] = v;
            c[1][k] = o;
            used++;
        }
        texel[i] = (uint8_t)k;
        hash = (hash ^ (uint64_t)k) * 1099511628211ull;
    }
    for (int i = 0; ok && i < 2; i++) {
        ok = (t[i] = dc_calloc32(1, sizeof *t[i])) != NULL;
        if (!ok)
            break;
        t[i]->w = w;
        t[i]->h = h;
        t[i]->hash = hash;
        ok = (t[i]->bank = take_bank(c[i]) + 1) > 0;
        if (!ok)
            break;
        t[i]->format = PVR_TXRFMT_PAL4BPP | PVR_TXRFMT_4BPP_PAL(t[i]->bank - 1);
        if (!share(t[i]))
            ok = place(t[i]) && upload_pal(t[i], NULL, texel);
        if (ok)
            compile_both(t[i]);
    }
    free(texel);
    if (!ok) {
        plat_texture_destroy(t[0]);
        plat_texture_destroy(t[1]);
        t[0] = plat_texture_create(w, h, a);
        t[1] = plat_texture_create(w, h, b);
    }
    *ta = t[0];
    *tb = t[1];
}

plat_texture *plat_texture_create_packed(const uint8_t *data, size_t size, int *w, int *h)
{
    uint16_t dims[4];
    uint32_t word;
    if (size < 16 + 64 || memcmp(data, "MUI1", 4) || memcmp(data + 16, "DcTx", 4))
        return NULL;
    memcpy(dims, data + 4, sizeof dims);
    *w = dims[0];
    *h = dims[1];
    /* pvrtex's .dt, as dc_render.c reads it */
    const uint8_t *dt = data + 16;
    size_t head = ((size_t)dt[9] + 1) * 32;
    memcpy(&word, dt + 16, 4);
    plat_texture *t = head < size - 16 && ready ? dc_calloc32(1, sizeof *t) : NULL;
    if (!t)
        return NULL;
    t->w = dims[0];
    t->h = dims[1];
    t->tw = dims[2];
    t->th = dims[3];
    t->format = (int)(word & 0x7c000000u);
    t->used = frames_presented;
    t->bytes = size - 16 - head;
    if (!(t->vram = find_vram(t->bytes))) {
        printf("video: no VRAM for a %dx%d menu image (%u KB)\n", t->w, t->h, (unsigned)(t->bytes / 1024));
        return t;
    }
    pvr_txr_load(dt + head, t->vram, t->bytes);
    t->base = (uint32_t)t->vram;
    if (t->format & PVR_TXRFMT_VQ_ENABLE)
        t->base = t->base - 2048 + ((uint32_t)dt[10] + 1) * 8;
    t->next = live;
    live = t;
    compile_both(t);
    return t;
}

void plat_texture_reloadable(plat_texture *t)
{
    if (t)
        t->reloadable = 1;
}
int plat_texture_lost(const plat_texture *t)
{
    /* one there was no room for waits half a second before the next try */
    return t && t->reloadable && !t->vram && frames_presented - t->used > 30;
}

void plat_texture_update(plat_texture *t, const uint8_t *rgba)
{
    if (!t || !rgba || !t->vram)
        return;
    int format = pick_format(rgba, t->w * t->h);
    if (t->bank) { /* pixels that change: 16-bit from now on */
        last_hdr = NULL;
        release(t);
        drop_bank(t);
        if (!place(t))
            return;
        t->format = -1;
    }
    if (format != t->format) {
        t->format = format;
        compile_both(t);
        last_hdr = NULL;
    }
    upload(t, rgba);
}

void plat_texture_destroy(plat_texture *t)
{
    if (!t)
        return;
    if (last_hdr == &t->hdr[0] || last_hdr == &t->hdr[1])
        last_hdr = NULL;
    if (t->vram)
        release(t);
    drop_bank(t);
    free(t);
}

void video_texture_dimensions(const plat_texture *t, int *width, int *height)
{
    *width = t ? t->w : 0;
    *height = t ? t->h : 0;
}

/* The picture on the screen as a texture, for the menus' transitions. Rows
   run bottom up, as a GL grab's do; 256x256 stands for the whole screen, seen
   only while it fades (512x512 took 512 KB, kept through a race). */
plat_texture *video_grab(plat_texture *t, float x, float y, float w, float h)
{
    int vx, vy, vw, vh;
    if (!ready)
        return t;
    video_viewport(x, y, w, h, &vx, &vy, &vw, &vh);
    if (vw <= 0 || vh <= 0)
        return t;
    int tw = vw > 256 ? 256 : next_pow2(vw), th = vh > 256 ? 256 : next_pow2(vh);
    if (t && (t->w != tw || t->h != th)) {
        plat_texture_destroy(t);
        t = NULL;
    }
    if (!t) {
        if (!(t = dc_calloc32(1, sizeof *t)))
            return NULL;
        t->w = tw;
        t->h = th;
        t->format = PVR_TXRFMT_RGB565;
        if (!place(t)) {
            free(t);
            return NULL;
        }
        compile_both(t);
    }
    const volatile uint16_t *screen =
        (const volatile uint16_t *)(0xa5000000u | (*(volatile uint32_t *)0xa05f8050 & 0x7fffffu));
    volatile uint16_t *out = (volatile uint16_t *)t->vram;
    int small = tw < th ? tw : th, bits = 0;
    while (1 << bits < small)
        bits++;
    for (int j = 0; j < th; j++) {
        int sy = vy + (th - 1 - j) * vh / th;
        unsigned yb = spread((unsigned)j & (small - 1)), far_y = (unsigned)j >> bits;
        for (int i = 0; i < tw; i++) {
            int sx = vx + i * vw / tw, in = sx >= 0 && sx < SCREEN_W && sy >= 0 && sy < SCREEN_H;
            unsigned at = (((unsigned)i >> bits) + far_y) << (2 * bits) |
                          spread((unsigned)i & (small - 1)) << 1 | yb;
            out[at] = in ? screen[sy * SCREEN_W + sx] : 0;
        }
    }
    return t;
}

plat_texture *video_capture_frame(plat_texture *t)
{
    return frames_presented ? video_grab(t, 0, 0, view_w, view_h) : t;
}

/* ---- quads ---------------------------------------------------------------- */

typedef struct {
    float x, y, u, v, c[4];
} corner;

static void emit(const corner *p, int last)
{
    pvr_vertex_t v;
    uint32_t c[4];
    for (int k = 0; k < 4; k++)
        c[k] = p->c[k] <= 0 ? 0 : p->c[k] >= 255 ? 255 : (uint32_t)(p->c[k] + .5f);
    v.flags = last ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
    v.x = p->x;
    v.y = p->y;
    v.z = 1;
    v.u = p->u;
    v.v = p->v;
    v.argb = c[3] << 24 | c[0] << 16 | c[1] << 8 | c[2];
    v.oargb = 0;
    pvr_prim(&v, sizeof v);
    dc_prof_count[DCP_VERTS_2D]++;
}

/* Cuts a convex polygon by one side of the clip rectangle. */
static int cut(const corner *in, int n, corner *out, int axis, float at, int keep_above)
{
    int m = 0;
    for (int i = 0; i < n; i++) {
        const corner *a = &in[i], *b = &in[(i + 1) % n];
        float da = (axis ? a->y : a->x) - at, db = (axis ? b->y : b->x) - at;
        if (!keep_above)
            da = -da, db = -db;
        if (da >= 0)
            out[m++] = *a;
        if ((da >= 0) != (db >= 0)) {
            float k = da / (da - db);
            const float *pa = &a->x, *pb = &b->x;
            float *po = &out[m++].x;
            for (int j = 0; j < (int)(sizeof(corner) / sizeof(float)); j++)
                po[j] = pa[j] + (pb[j] - pa[j]) * k;
        }
    }
    return m;
}

/* Corners top left, top right, bottom left, bottom right, in the view. */
static void quad(const plat_texture *t, int blend, int background, const float x[4],
                 const float y[4], const float u[4], const float v[4], const uint8_t c[4][4])
{
    corner q[4];
    if (!in_frame || !(c[0][3] | c[1][3] | c[2][3] | c[3][3]) || (t && !t->vram))
        return;
    if (t)
        ((plat_texture *)t)->used = frames_presented;
    float ku = t && t->w <= t->tw ? (float)t->w / t->tw : 1,
          kv = t && t->h <= t->th ? (float)t->h / t->th : 1, sx = scale_x();
    int wide = background && fabsf(x[0]) < .01f && fabsf(x[2]) < .01f &&
               fabsf(x[1] - view_w) < .01f && fabsf(x[3] - view_w) < .01f;
    for (int i = 0; i < 4; i++) {
        q[i].x = wide ? (i & 1 ? SCREEN_W : 0) : off_x + x[i] * sx;
        q[i].y = off_y + y[i] * scale;
        q[i].u = u[i] * ku;
        q[i].v = v[i] * kv;
        for (int k = 0; k < 4; k++)
            q[i].c[k] = c[i][k];
    }
    float box[4] = {0, panel_h > 0 ? panel_y : 0, SCREEN_W,
                    panel_h > 0 ? panel_y + panel_h : SCREEN_H};
    if (clip_on)
        for (int k = 0; k < 4; k++)
            box[k] = k < 2 ? fmaxf(box[k], clip[k]) : fminf(box[k], clip[k]);
    float lo[2] = {q[0].x, q[0].y}, hi[2] = {q[0].x, q[0].y};
    for (int i = 1; i < 4; i++) {
        lo[0] = fminf(lo[0], q[i].x), hi[0] = fmaxf(hi[0], q[i].x);
        lo[1] = fminf(lo[1], q[i].y), hi[1] = fmaxf(hi[1], q[i].y);
    }
    if (hi[0] <= box[0] || hi[1] <= box[1] || lo[0] >= box[2] || lo[1] >= box[3])
        return;
    const pvr_poly_hdr_t *hdr = t ? &t->hdr[blend] : &solid_hdr;
    open_2d();
    if (hdr != last_hdr) {
        pvr_prim(hdr, sizeof *hdr);
        last_hdr = hdr;
    }
    if (lo[0] >= box[0] && lo[1] >= box[1] && hi[0] <= box[2] && hi[1] <= box[3]) {
        for (int i = 0; i < 4; i++)
            emit(&q[i], i == 3);
        return;
    }
    corner a[12], b[12];
    a[0] = q[0], a[1] = q[1], a[2] = q[3], a[3] = q[2]; /* round the edge */
    int n = cut(a, 4, b, 0, box[0], 1);
    n = cut(b, n, a, 0, box[2], 0);
    n = cut(a, n, b, 1, box[1], 1);
    n = cut(b, n, a, 1, box[3], 0);
    if (n < 3)
        return;
    /* a convex polygon as one strip: 0, 1, n-1, 2, n-2, ... */
    for (int i = 0; i < n; i++)
        emit(&a[i == 0 ? 0 : i & 1 ? (i + 1) / 2 : n - i / 2], i == n - 1);
}

void plat_draw_quad4(const plat_texture *t, float x, float y, float w, float h, float u0, float v0,
                     float u1, float v1, const uint8_t c[4][4])
{
    const float px[4] = {x, x + w, x, x + w}, py[4] = {y, y, y + h, y + h};
    const float tu[4] = {u0, u1, u0, u1}, tv[4] = {v0, v0, v1, v1};
    quad(t, BLEND_TEXEL, 1, px, py, tu, tv, c);
}

static void one_colour(uint8_t out[4][4], const uint8_t c[4])
{
    for (int i = 0; i < 4; i++)
        memcpy(out[i], c, 4);
}

void plat_draw_quad(const plat_texture *t, float x, float y, float w, float h, float u0, float v0,
                    float u1, float v1, const uint8_t c[4])
{
    uint8_t cc[4][4];
    one_colour(cc, c);
    plat_draw_quad4(t, x, y, w, h, u0, v0, u1, v1, cc);
}

void plat_draw_quad_blend(const plat_texture *t, float x, float y, float w, float h, float u0,
                          float v0, float u1, float v1, const uint8_t color[4], float factor)
{
    const float px[4] = {x, x + w, x, x + w}, py[4] = {y, y, y + h, y + h};
    const float tu[4] = {u0, u1, u0, u1}, tv[4] = {v0, v0, v1, v1};
    uint8_t cc[4][4], c[4] = {color[0], color[1], color[2], 0};
    c[3] = (uint8_t)(fminf(1, fmaxf(0, factor)) * 255 + .5f);
    one_colour(cc, c);
    quad(t, BLEND_FIXED, 1, px, py, tu, tv, cc);
}

void plat_draw_solid_quad(const float xy[4][2], const uint8_t c[4])
{
    const float uv[4] = {0, 0, 0, 0};
    float x[4], y[4];
    uint8_t cc[4][4];
    for (int i = 0; i < 4; i++) {
        x[i] = xy[i][0];
        y[i] = xy[i][1];
    }
    one_colour(cc, c);
    quad(NULL, BLEND_TEXEL, 1, x, y, uv, uv, cc);
}

void plat_draw_glyph(const plat_texture *t, float x, float y, float w, float h, float baseline,
                     float shear, float u0, float v0, float u1, float v1, const uint8_t c[4])
{
    if (!t || !t->vram) { /* no atlas: nothing, not a box */
        static int told;
        if (!told++)
            printf("video: text without its font texture (%s)\n", t ? "no VRAM" : "none made");
        return;
    }
    const float tu[4] = {u0, u1, u0, u1}, tv[4] = {v0, v0, v1, v1};
    float px[4], py[4];
    uint8_t cc[4][4];
    for (int i = 0; i < 4; i++) {
        py[i] = y + (i / 2) * h;
        px[i] = x + (i % 2) * w + shear * (py[i] - baseline);
    }
    one_colour(cc, c);
    quad(t, BLEND_TEXEL, 0, px, py, tu, tv, cc);
}

void plat_draw_rotated_uv(const plat_texture *t, float x, float y, float w, float h, float cx,
                          float cy, float degrees, float u0, float v0, float u1, float v1,
                          const uint8_t c[4])
{
    const float tu[4] = {u0, u1, u0, u1}, tv[4] = {v0, v0, v1, v1};
    float a = degrees * 0.01745329252f, sn = sinf(a), cs = cosf(a), px[4], py[4];
    uint8_t cc[4][4];
    for (int i = 0; i < 4; i++) {
        float xx = x + (i % 2) * w - cx, yy = y + (i / 2) * h - cy;
        px[i] = cx + cs * xx - sn * yy;
        py[i] = cy + sn * xx + cs * yy;
    }
    one_colour(cc, c);
    quad(t, BLEND_TEXEL, 0, px, py, tu, tv, cc);
}

void plat_draw_rotated(const plat_texture *t, float x, float y, float w, float h, float cx,
                       float cy, float degrees, const uint8_t c[4])
{
    plat_draw_rotated_uv(t, x, y, w, h, cx, cy, degrees, 0, 0, 1, 1, c);
}

/* A line through n points, its width going from w0 to w1. */
void plat_draw_band(const float (*pts)[2], int n, float w0, float w1, const uint8_t rgba[4])
{
    float left[2] = {0, 0}, right[2] = {0, 0};
    for (int i = 0; pts && n >= 2 && i < n; i++) {
        int p = i ? i - 1 : 0, q = i < n - 1 ? i + 1 : i;
        float tx = pts[q][0] - pts[p][0], ty = pts[q][1] - pts[p][1];
        float len = sqrtf(tx * tx + ty * ty), half = (w0 + (w1 - w0) * i / (n - 1)) * .5f;
        if (len < 1e-4f)
            tx = 1, ty = 0, len = 1;
        float l[2] = {pts[i][0] - ty / len * half, pts[i][1] + tx / len * half};
        float r[2] = {pts[i][0] + ty / len * half, pts[i][1] - tx / len * half};
        if (i) {
            const float xy[4][2] = {{left[0], left[1]}, {right[0], right[1]}, {l[0], l[1]}, {r[0], r[1]}};
            plat_draw_solid_quad(xy, rgba);
        }
        memcpy(left, l, sizeof l);
        memcpy(right, r, sizeof r);
    }
}
