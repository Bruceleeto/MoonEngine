/* The on-screen profiler (dc_prof.h). Laid out and drawn as iortcw's is, in
   pixels on the 640x480 screen; its font is the same 128x128 VQ .dt. */
#include "dc_sample.h"
#include <arch/timer.h>
#include <dc/pvr.h>
#include <malloc.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "dc_alive.h"
#include "dc_prof.h"
#include "dc_prof_font.inc"
#ifndef MOON_DCSIM
#include <arch/arch.h>
#include <dc/maple.h>
#include <dc/maple/controller.h>
#include <dc/vblank.h>
#include <unistd.h>
#endif

unsigned dc_prof_count[DCP_COUNTERS];
unsigned dc_video_vram(void) __attribute__((weak)); /* dc_video.c; not in dc-race */

enum { ENGINE = SWP_STAGE_COUNT, SECTIONS }; /* ENGINE: in no section */
static const char *const names[SECTIONS] = {
    [SWP_PHYSICS] = "physics, the rest", [SWP_SCENE] = "scene, 2D",
    [SWP_GL] = "gl",                     [SWP_SWAP] = "submit",
    [SWP_AUDIO_MIX] = "audio mix",       [SWP_AUDIO_SYNTH] = "audio synth",
    [SWP_AUDIO_CONTROL] = "audio",       [SWP_DISC] = "disc",
    [SWP_INFLATE] = "inflate",           [SWP_LOADING] = "loading",
    [SWP_LOGIC] = "menu logic",          [SWP_IDLE] = "idle",
    [SWP_GPU_FENCE] = "gpu wait",        [SWP_GPU_ACQUIRE] = "gpu acquire",
    [SWP_GPU_COPY] = "gpu copy",         [SWP_GPU_DATE] = "gpu date",
    [SWP_RACE] = "race logic",           [SWP_AI] = "physics: drivers",
    [SWP_WALLS] = "physics: walls",      [SWP_GROUND] = "physics: ground",
    [SWP_CHASSIS] = "physics: chassis",  [SWP_HUD] = "hud",
    [SWP_COURSE] = "draw track",         [SWP_CARS] = "draw cars",
    [SWP_SHADOWS] = "draw shadows",      [SWP_TEXTURES] = "texture loads",
    [SWP_PROFILER] = "profiler",         [ENGINE] = "engine",
    [SWP_DRAW_XFORM] = " transform",     [SWP_DRAW_LIGHT] = " light, reflect",
    [SWP_DRAW_SEND] = " send",
    [SWP_WAIT_SHINE_LAST] = "gpu wait: last frame", [SWP_WAIT_SHINE] = "gpu wait: shine",
    [SWP_WAIT_BEGIN] = "gpu wait: scene begin",
    [SWP_RACE_DRAW] = "race draw, rest", [SWP_VIEW] = "race view, rest",
    [SWP_TRACK_PICK] = "track: what to draw", [SWP_LISTS] = "lists, rest",
};
static const char *const counter_names[DCP_COUNTERS] = {
    [DCP_VERTS_3D] = "vertices 3D",     [DCP_VERTS_2D] = "vertices 2D",
    [DCP_TEX_LOADS] = "textures loaded", [DCP_TEX_KB] = "  K of them",
    [DCP_TEX_LEFT_OUT] = "textures left out",
    [DCP_VERTS_XFORM] = "vertices transformed",
    [DCP_VERTS_FAST] = "3D sent fast",
};

/* ---- the sections --------------------------------------------------------- */

enum { DEPTH = 32 };
static int stack[DEPTH], depth;
static uint64_t last, frame_ns[SECTIONS];
static int timed;
static pthread_t owner; /* the game's thread: loaders' marks don't count */

static void charge(uint64_t now)
{
    int top = depth > DEPTH ? DEPTH : depth;
    frame_ns[top ? stack[top - 1] : ENGINE] += now - last;
    last = now;
}

void swp_push(enum swp_stage stage)
{
    dc_alive_section((int)stage);
    if (!timed || !pthread_equal(pthread_self(), owner))
        return;
    charge(timer_ns_gettime64());
    if (depth < DEPTH)
        stack[depth] = (int)stage;
    depth++;
}

void swp_pop(void)
{
    dc_alive_section(-1);
    if (!timed || !pthread_equal(pthread_self(), owner))
        return;
    charge(timer_ns_gettime64());
    if (depth)
        depth--;
}

/* ---- half a second of them, laid out -------------------------------------- */

enum { INTERVAL = 30, HISTORY = 128, LISTED = 20 }; /* frames; sections */
enum { LINE = 12, GRAPH_X = 16, GRAPH_Y = 44, GRAPH_H = 64, RIGHT_X = 420, VALUE_X = 610 };
#define PX_MS (GRAPH_H / 50.0f)
#define WHITE 0xffffffffu
#define GREY 0xff9aa0b0u
#define GREEN 0xff40e060u
#define YELLOW 0xffffd040u
#define RED 0xffff5050u
#define BLUE 0xff5080ffu
#define PANEL 0xb0101010u

static volatile int shown;
static uint64_t sum_ns[SECTIONS], sum_total, sum_most;
static int sum_frames, laid_out;
static unsigned mark[DCP_COUNTERS];
static float ms[SECTIONS], per_frame[DCP_COUNTERS], fps, frame_ms, most_ms;
static float history[HISTORY], history_gpu[HISTORY];
static int history_at;
static unsigned vram_all, heap_most;

typedef struct {
    short x0, y0, x1, y1;
    uint32_t argb;
} box;
typedef struct {
    short x, y;
    uint32_t argb;
    char s[32];
} text;
static box panels[4];
static text texts[160];
static int npanels, ntexts, left, top, right, y;

void dc_prof_toggle(void)
{
    shown = !shown;
}

/* the font's characters from ' ', packed into rows 11 high */
static const uint8_t widths[95] = {
    3, 1, 4, 6, 5, 7, 6, 2, 3, 3, 5, 5, 2, 4, 1, 7, 5, 2, 5, 5, 5, 5, 5, 5, 5, 5, 1, 1, 3, 4, 3, 6,
    7, 6, 6, 6, 6, 6, 6, 6, 6, 3, 5, 6, 5, 7, 6, 6, 6, 6, 6, 6, 7, 6, 7, 7, 6, 6, 6, 2, 7, 2, 3, 5,
    2, 5, 5, 5, 5, 5, 4, 5, 5, 1, 2, 5, 2, 5, 5, 5, 5, 5, 5, 5, 4, 5, 5, 5, 5, 5, 5, 3, 1, 3, 4};
enum { FONT_H = 10 };
static float char_u[95], char_v[95];
static pvr_ptr_t font;
static pvr_poly_hdr_t font_hdr, box_hdr;

static int width(const char *s)
{
    int w = 0;
    for (; *s; s++)
        w += *s >= ' ' && *s <= '~' ? widths[*s - ' '] + 2 : 0;
    return w;
}

/* at x, or ending there if it is a value */
static void put(int x, int value, uint32_t argb, const char *format, ...)
    __attribute__((format(printf, 4, 5)));
static void put(int x, int value, uint32_t argb, const char *format, ...)
{
    if (ntexts == (int)(sizeof texts / sizeof *texts))
        return;
    text *t = &texts[ntexts++];
    va_list a;
    va_start(a, format);
    vsnprintf(t->s, sizeof t->s, format, a);
    va_end(a);
    int w = width(t->s);
    x -= value ? w : 0;
    t->x = (short)x;
    t->y = (short)y;
    t->argb = argb;
    if (x + w > right)
        right = x + w;
}

static void begin_panel(int x, int at)
{
    left = right = x;
    top = y = at;
}

static void end_panel(void)
{
    panels[npanels++] =
        (box){(short)(left - 5), (short)(top - 4), (short)(right + 5), (short)(y + 2), PANEL};
}

static void row(const char *name, uint32_t argb, unsigned n)
{
    put(RIGHT_X, 0, argb, "%s", name);
    put(VALUE_X, 1, argb, "%u", n);
    y += LINE;
}

static uint32_t rate_colour(float t)
{
    return t <= 17.5f ? GREEN : t <= 34.5f ? YELLOW : RED;
}

/* bytes: the RAM the machine has, what the program itself takes, and what
   malloc could still hand out */
#ifdef MOON_DCSIM
void dcsim_memory(unsigned *all, unsigned *program, unsigned *spare);
#else
extern char end[];
static void ram(unsigned *all, unsigned *program, unsigned *spare)
{
    *all = HW_MEMSIZE;
    *program = (unsigned)((uintptr_t)end - 0x8c000000u);
    *spare = (unsigned)(_arch_mem_top - 64 * 1024 - (uintptr_t)sbrk(0));
}
#endif

static void lay_out(void)
{
    int order[SECTIONS], n = 0, names_w = 0;
    float listed = 0, all = 0;
    npanels = ntexts = 0;

    begin_panel(GRAPH_X, 14);
    put(GRAPH_X, 0, rate_colour(frame_ms), "%.1f", (double)fps);
    put(GRAPH_X + 48, 0, WHITE, "fps   %.1f ms   max %.1f", (double)frame_ms, (double)most_ms);
    y = 27;
    put(GRAPH_X + 48, 0, BLUE, "gpu wait %.1f ms",
        (double)(ms[SWP_GPU_FENCE] + ms[SWP_WAIT_SHINE_LAST] + ms[SWP_WAIT_SHINE] + ms[SWP_WAIT_BEGIN]));
    int base = GRAPH_Y + GRAPH_H, end_x = GRAPH_X + 2 * HISTORY + 4;
    y = base - (int)(16.7f * PX_MS) - 6;
    put(end_x, 0, GREEN, "16.7");
    y = base - (int)(33.3f * PX_MS) - 6;
    put(end_x, 0, YELLOW, "33.3");
    y = base + 2;
    end_panel();

    /* the sections, most first */
    for (int i = 0; i < SECTIONS; i++) {
        all += ms[i];
        if (ms[i] < 0.005f)
            continue;
        int at = n++;
        for (; at && ms[order[at - 1]] < ms[i]; at--)
            order[at] = order[at - 1];
        order[at] = i;
    }
    if (n > LISTED)
        n = LISTED;
    for (int i = 0; i < n; i++)
        if (width(names[order[i]]) > names_w)
            names_w = width(names[order[i]]);
    int ms_x = GRAPH_X + names_w + 48, part_x = ms_x + 32;
    begin_panel(GRAPH_X, base + 12);
    put(GRAPH_X, 0, GREY, "section");
    put(ms_x, 1, GREY, "ms");
    put(part_x, 1, GREY, "%%");
    y += LINE;
    for (int i = 0; i < n; i++) {
        float t = ms[order[i]], part = frame_ms > 0 ? t * 100 / frame_ms : 0;
        uint32_t c = part >= 15 ? YELLOW : WHITE;
        listed += t;
        put(GRAPH_X, 0, c, "%s", names[order[i]]);
        put(ms_x, 1, c, "%.2f", (double)t);
        put(part_x, 1, c, "%.0f", (double)part);
        y += LINE;
    }
    if (all - listed > 0.005f) {
        put(GRAPH_X, 0, GREY, "others %.2f ms", (double)(all - listed));
        y += LINE;
    }
    end_panel();

    /* what it drew */
    begin_panel(RIGHT_X, 14);
    put(RIGHT_X, 0, GREY, "count");
    put(VALUE_X, 1, GREY, "a frame");
    y += LINE;
    for (int i = 0; i < DCP_COUNTERS; i++)
        row(counter_names[i], i == DCP_TEX_LEFT_OUT && per_frame[i] > 0 ? RED : WHITE,
            (unsigned)(per_frame[i] / (i == DCP_TEX_KB ? 1024 : 1) + 0.999f));
    /* 32 bytes each as sent; the buffer keeps about 3/4 of that */
    unsigned sent = (unsigned)((per_frame[DCP_VERTS_3D] + per_frame[DCP_VERTS_2D]) / 32);
    row("vertex K, of " DC_VERTEX_TXT, sent > DC_VERTEX_KB ? RED : sent > DC_VERTEX_KB * 7 / 8 ? YELLOW : WHITE, sent);

    /* the memory */
    unsigned total, program, spare;
#ifdef MOON_DCSIM
    dcsim_memory(&total, &program, &spare);
    unsigned heap = (unsigned)mallinfo().uordblks;
#else
    struct mallinfo mi = mallinfo();
    unsigned heap = (unsigned)mi.uordblks;
    ram(&total, &program, &spare);
    spare += (unsigned)mi.fordblks;
#endif
    if (heap > heap_most)
        heap_most = heap;
    unsigned used = program + heap;
    y += 4;
    put(RIGHT_X, 0, GREY, "RAM");
    put(VALUE_X, 1, GREY, "K of %u", total / 1024);
    y += LINE;
    row("program", WHITE, program / 1024);
    row("heap", WHITE, heap / 1024);
    row("heap, most seen", WHITE, heap_most / 1024);
    unsigned stack = 0, most = dc_stack_used ? dc_stack_used(&stack) : 0;
    if (stack)
        row("stack, most used", most > stack / 8 * 7 ? RED : WHITE, most / 1024);
    row("free", spare < 512 * 1024 ? RED : spare < 2048 * 1024 ? YELLOW : WHITE, spare / 1024);
    if (used > 16u << 20)
        row("over 16 MB by", YELLOW, (used - (16u << 20)) / 1024);
    y += 4;
    unsigned spare_vram = (unsigned)pvr_mem_available(), flat = dc_video_vram ? dc_video_vram() : 0;
    unsigned solid = vram_all - spare_vram > flat ? vram_all - spare_vram - flat : 0;
    put(RIGHT_X, 0, GREY, "texture VRAM");
    put(VALUE_X, 1, GREY, "K of %u", vram_all / 1024);
    y += LINE;
    row("track and cars", WHITE, solid / 1024);
    row("2D", WHITE, flat / 1024);
    row("free", spare_vram < 64 * 1024 ? YELLOW : WHITE, spare_vram / 1024);
    end_panel();
}

void dc_prof_frame(void)
{
    static uint64_t started;
    uint64_t now = timer_ns_gettime64();
    if (!timed) {
        owner = pthread_self();
        timed = 1;
        last = started = now;
        return;
    }
    charge(now);
    uint64_t took = now - started;
    started = now;
    sum_total += took;
    if (took > sum_most)
        sum_most = took;
    history[history_at] = (float)took / 1e6f;
    history_gpu[history_at] = (float)(frame_ns[SWP_GPU_FENCE] + frame_ns[SWP_WAIT_SHINE_LAST] +
                                      frame_ns[SWP_WAIT_SHINE] + frame_ns[SWP_WAIT_BEGIN]) / 1e6f;
    history_at = (history_at + 1) % HISTORY;
    for (int i = 0; i < SECTIONS; i++)
        sum_ns[i] += frame_ns[i];
    memset(frame_ns, 0, sizeof frame_ns);
    /* half a second, however slow the frames */
    if (++sum_frames < INTERVAL && sum_total < 500000000u)
        return;
    float n = (float)sum_frames;
    frame_ms = (float)sum_total / 1e6f / n;
    fps = frame_ms > 0 ? 1000 / frame_ms : 0;
    most_ms = (float)sum_most / 1e6f;
    for (int i = 0; i < SECTIONS; i++)
        ms[i] = (float)sum_ns[i] / 1e6f / n;
    for (int i = 0; i < DCP_COUNTERS; i++) {
        per_frame[i] = (float)(dc_prof_count[i] - mark[i]) / n;
        mark[i] = dc_prof_count[i];
    }
    memset(sum_ns, 0, sizeof sum_ns);
    sum_total = sum_most = 0;
    sum_frames = 0;
    laid_out = 0;
}

/* ---- drawn ---------------------------------------------------------------- */

static void rectangle(float x0, float y0, float x1, float y1, float u0, float v0, float u1,
                      float v1, uint32_t argb)
{
    pvr_vertex_t p[4];
    for (int i = 0; i < 4; i++) {
        p[i].flags = i == 3 ? PVR_CMD_VERTEX_EOL : PVR_CMD_VERTEX;
        p[i].x = i & 1 ? x1 : x0;
        p[i].y = i & 2 ? y1 : y0;
        p[i].z = 1;
        p[i].u = i & 1 ? u1 : u0;
        p[i].v = i & 2 ? v1 : v0;
        p[i].argb = argb;
        p[i].oargb = 0;
    }
    pvr_prim(p, sizeof p);
    dc_prof_count[DCP_VERTS_2D] += 4;
}

static void draw(void)
{
    if (!laid_out)
        lay_out();
    laid_out = 1;
    pvr_prim(&box_hdr, sizeof box_hdr);
    for (int i = 0; i < npanels; i++)
        rectangle(panels[i].x0, panels[i].y0, panels[i].x1, panels[i].y1, 0, 0, 0, 0, panels[i].argb);
    /* the frames, oldest first, the wait for the PVR on top of the rest */
    const float base = GRAPH_Y + GRAPH_H;
    for (int i = 0; i < HISTORY; i++) {
        int at = (history_at + i) % HISTORY;
        float h = history[at] * PX_MS, g = history_gpu[at] * PX_MS, x = (float)(GRAPH_X + 2 * i);
        h = h > GRAPH_H ? GRAPH_H : h;
        g = g > h ? h : g;
        if (h - g >= 1)
            rectangle(x, base - (h - g), x + 2, base, 0, 0, 0, 0, rate_colour(history[at]));
        if (g >= 1)
            rectangle(x, base - h, x + 2, base - (h - g), 0, 0, 0, 0, BLUE);
    }
    for (int i = 1; i < 3; i++) {
        float line = base - (float)(int)(16.67f * PX_MS * (float)i);
        rectangle(GRAPH_X, line, GRAPH_X + 2 * HISTORY, line + 1, 0, 0, 0, 0, 0x90ffffffu);
    }
    if (!font)
        return;
    pvr_prim(&font_hdr, sizeof font_hdr);
    for (int i = 0; i < ntexts; i++) {
        float x = texts[i].x, at = texts[i].y;
        for (const char *s = texts[i].s; *s; s++) {
            if (*s < ' ' || *s > '~')
                continue;
            int c = *s - ' ';
            float w = widths[c];
            if (c)
                rectangle(x, at, x + w, at + FONT_H, char_u[c], char_v[c], char_u[c] + w / 128,
                          char_v[c] + FONT_H / 128.0f, texts[i].argb);
            x += w + 2;
        }
    }
}

void dc_prof_draw(void)
{
    if (shown && timed)
        SWP_VOID(SWP_PROFILER, draw());
}

/* ---- the pad -------------------------------------------------------------- */

#ifndef MOON_DCSIM
/* Watched at each vertical blank: at a few frames a second the game's own
   look at the pad misses a quick press. */
static void watch(uint32_t code, void *data)
{
    static uint32_t before;
    static int since = 1000;
    (void)code, (void)data;
    maple_device_t *d = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
    const cont_state_t *c = d ? (const cont_state_t *)maple_dev_status(d) : NULL;
    if (!c)
        return;
    uint32_t pressed = c->buttons & ~before;
    before = c->buttons;
    if (since < 1000)
        since++;
    static uint32_t first; /* the d-pad's way pressed first */
    if ((pressed == CONT_DPAD_DOWN || pressed == CONT_DPAD_UP) && pressed == first && since <= 20) {
        if (pressed == CONT_DPAD_DOWN) /* down twice, quickly: the profiler */
            dc_prof_toggle();
        else /* up twice: 5 s of where the CPU is (dc_sample.c) */
            dc_sample_request();
        since = 1000;
    } else if (pressed) {
        first = pressed;
        since = pressed == CONT_DPAD_DOWN || pressed == CONT_DPAD_UP ? 0 : 1000;
    }
}
#endif

static void header(pvr_poly_hdr_t *hdr, pvr_poly_cxt_t *cxt)
{
    cxt->gen.alpha = PVR_ALPHA_ENABLE;
    cxt->gen.culling = PVR_CULLING_NONE;
    cxt->depth.comparison = PVR_DEPTHCMP_ALWAYS;
    cxt->depth.write = PVR_DEPTHWRITE_DISABLE;
    cxt->blend.src = PVR_BLEND_SRCALPHA;
    cxt->blend.dst = PVR_BLEND_INVSRCALPHA;
    pvr_poly_compile(hdr, cxt);
}

void dc_prof_init(void)
{
    pvr_poly_cxt_t cxt;
    uint32_t type;
    size_t at = ((size_t)perfFontDt[9] + 1) * 32; /* the .dt's header */
    vram_all = (unsigned)pvr_mem_available();
    pvr_poly_cxt_col(&cxt, PVR_LIST_TR_POLY);
    header(&box_hdr, &cxt);
    /* 6 KB, taken now: in a race there may be no room left */
    font = pvr_mem_malloc(sizeof perfFontDt - at);
    if (font) {
        pvr_txr_load(perfFontDt + at, font, sizeof perfFontDt - at);
        memcpy(&type, perfFontDt + 16, 4);
        pvr_poly_cxt_txr(&cxt, PVR_LIST_TR_POLY, (int)(type & 0x7e000000u), 128, 128, font,
                         PVR_FILTER_NONE);
        cxt.txr.env = PVR_TXRENV_MODULATEALPHA;
        header(&font_hdr, &cxt);
    }
    for (int i = 0, x = 1, v = 1; i < 95; i++) {
        if (x + widths[i] + 1 > 128) {
            x = 1;
            v += FONT_H + 1;
        }
        char_u[i] = (float)x / 128;
        char_v[i] = (float)v / 128;
        x += widths[i] + 1;
    }
#ifndef MOON_DCSIM
    vblank_handler_add(watch, NULL);
#endif
}
