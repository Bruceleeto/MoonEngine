/*
 * OpenGL 3.3 video for the SDL backend: window, 2D drawing for the menus
 * (batched textured quads in the virtual screen set by plat_video_set_view,
 * letterboxed into the window at its own resolution) and the frame target
 * the 3D renderer draws into (render3d.c).
 *
 * Every frame is drawn into an offscreen framebuffer the size of the
 * window's drawable and copied to the window at the end, so captures read
 * the same pixels with a visible or a hidden window.
 */
#include "platform/switch_profile.h"
#ifdef __SWITCH__
#include <switch.h>
#endif
#include "platform/platform.h"
#include "plat_sdl.h"
#include "video_gl.h"
#include "frame_profile.h"
#include "gl.h"
#include "vk_render.h" /* plain C: the stats type is used with or without Vulkan */
#include "race_view.h"
#include "fsr.h"
#include "../common/frame_pacing.h"
#if defined(__SWITCH__) || defined(MOON_SWITCH_RENDER_TEST)
#include "switch_quality.h"
#endif

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void plat_audio_shutdown(void);
int r3d_shadow_packed(void);

static SDL_Window *window;
static SDL_GLContext context;

static void graphics_size(SDL_Window *win, int *width, int *height)
{
#ifdef MOON_PC_VULKAN
    if (moon_vk_render_active()) {
        moon_vk_render_size(win, width, height);
        return;
    }
#endif
    SDL_GL_GetDrawableSize(win, width, height);
}
static int upscale, scene_upscale;
#ifdef __ANDROID__
/* Android render-scale: 0 full output, 1 = 75%, 2 = 50%, 3 = 35%. */
static int android_scene_scale;
void video_set_scene_render_scale(int level)
{
    android_scene_scale = level >= 0 && level <= 3 ? level : 0;
}
#endif
static int menu_pacing = 1, frame_presented;
static unsigned pacing_logged_rate;
static const char *pacing_logged_reason;
static int menu_projection = 1;
static void layout_view(void);
static moon_frame_pacer frame_pacer;
static int frame_limit;
/* Frames that began already past their pacing deadline (debug overlay only). */
static uint64_t frame_late_count;
uint64_t video_frame_late_count(void)
{
    return frame_late_count;
}
void video_performance_options(int low_latency, int fps_limit)
{
    const char *source = "off";
    if (fps_limit == 1000) {
        SDL_DisplayMode mode;
        int display_rate = SDL_GetCurrentDisplayMode(0, &mode) == 0 ? mode.refresh_rate : 0;
        frame_limit = display_rate > 0 ? display_rate : 60;
        source = "display";
    } else {
        frame_limit = fps_limit >= 0 && fps_limit <= 500 ? fps_limit : 0;
        if (frame_limit > 0)
            source = "setting";
    }
    fprintf(stderr, "pacing: fps_limit=%d source=%s\n", frame_limit, source);
    frame_pacer.rate = 0;
#ifdef MOON_PC_VULKAN
    moon_vk_render_low_latency(low_latency);
#else
    (void)low_latency;
#endif
}
void video_set_menu_pacing(int enabled)
{
    enabled = enabled != 0;
    if (menu_pacing != enabled) {
        menu_pacing = enabled;
        frame_pacer.rate = 0;
    }
}
/* Diagnostic only: synchronize the GPU to measure complete frame work. */
static int profile_frames, profile_draws, profile_quads;
static uint64_t profile_start, profile_total, profile_window;
static unsigned profile_count;
static uint64_t profile_buckets[VIDEO_BUCKET_COUNT];
static uint64_t profile_gap_ns, profile_last_end_ns;
static int bench_finish;
static uint64_t bench_finish_ns;
static uint64_t frame_work_start, frame_work_ns;
uint64_t video_frame_work_ns(void) { return frame_work_ns; }
/* MOON_CPU_PROFILE: last frame's frame-limiter sleep and present call. */
static int cpu_stage_timing;
static uint64_t cpu_stage_wait_ns, cpu_stage_present_ns;
uint64_t video_frame_wait_ns(void) { return cpu_stage_wait_ns; }
uint64_t video_frame_present_ns(void) { return cpu_stage_present_ns; }
/* Render-stage sub-timers live in frame_profile.c: every renderer needs them. */
void video_set_bench_finish(int on) { bench_finish = on != 0; }
uint64_t video_bench_finish_ns(void) { return bench_finish_ns; }
void video_bench_reset(void) { bench_finish_ns = 0; }
static unsigned profile_gap_frames, profile_sleep_calls;
static uint64_t profile_sleep_ns;
void video_profile_bucket(int bucket, uint64_t ns)
{
    if (profile_frames && bucket >= 0 && bucket < VIDEO_BUCKET_COUNT)
        profile_buckets[bucket] += ns;
}

/* P: optional native-resolution filming, independent of the preview window.
   Each record is one real rendered frame; no resampling or duplicated frames.
   The pipe receives bottom-up RGBA, with presentation times in a sidecar. */
static int capture_w, capture_h, capture_attempted, capture_pixel_w, capture_pixel_h;
static const char *capture_pipe, *capture_gate, *capture_times_path;
static FILE *capture_stream, *capture_times;
static unsigned char *capture_pixels;
static uint64_t capture_frame;
int video_export_fixed_step(void)
{
    return capture_stream && getenv("MOON_CAPTURE_FIXED_STEP") != NULL;
}

/* frame target */
static GLuint fbo, color_rb, depth_rb;
static int fb_w, fb_h;
static GLuint scene_fbo, scene_color, scene_depth, scene_tex, scene_resolve;
static int scene_w, scene_h, scene_samples, scene_active, output_w, output_h;
/* R3: on Vulkan with HDR single-sample, render straight into scene_tex so the
   scene_fbo -> scene_resolve colour blit is not needed. */
static int scene_direct;
static int scene_scale_percent = 100, scene_quality_antialiasing, scene_quality_render_scale;
static int speed_blur, speed_blur_amount, speed_vignette, speed_post_warned;
static int speed_lab; /* --ai-lab: kill the sense-of-speed post pass, lab only */
static float speed_level;
static GLuint speed_program, speed_fbo, speed_tex, speed_vao, speed_vbo;
static int speed_tex_w, speed_tex_h;
static unsigned speed_trace_frames;
static int scene_frame_has_content;

/* virtual screen and its letterbox rectangle in framebuffer pixels */
static int ui_panel_on, ui_panel_x, ui_panel_y, ui_panel_w, ui_panel_h;
static int ui_clip_on, ui_clip_x, ui_clip_y, ui_clip_w, ui_clip_h;
static float view_w = 640, view_h = 480, scale_x = 1, scale_y = 1, off_x, off_y;

/* 2D batch */
typedef struct {
    float x, y, u, v;
    uint8_t c[4];
} vertex2d;
#define BATCH 16384
static vertex2d batch[BATCH];
static int nbatch;
static GLuint batch_tex, white_tex, program2d, vao2d, vbo2d;
static GLuint license_program, license_lut;
static GLint license_uview, license_utex, license_uclut, license_umix[3];
static uint8_t license_cached_lut[256][3];
static int license_lut_valid;
static GLint u_view2d, u_tex2d, u_kind2d, u_filter2d, u_text2d;
static int batch_kind, ui_filter = 0;
static float text_sharpness = 0;
static float batch_fixed_alpha = -1;

static void capture_framebuffer(void)
{
    if (!capture_pipe)
        return;
    if (!capture_attempted) {
        FILE *gate = capture_gate ? fopen(capture_gate, "rb") : NULL;
        if (capture_gate && !gate)
            return;
        if (gate)
            fclose(gate);
        capture_attempted = 1;
        capture_stream = fopen(capture_pipe, "wb");
        capture_times = capture_times_path ? fopen(capture_times_path, "wb") : NULL;
        capture_pixels = malloc((size_t)fb_w * fb_h * 4);
        capture_pixel_w = fb_w;
        capture_pixel_h = fb_h;
        if (!capture_stream || !capture_times || !capture_pixels) {
            fprintf(stderr, "native capture: cannot open output\n");
            if (capture_stream)
                fclose(capture_stream);
            capture_stream = NULL;
            return;
        }
        setvbuf(capture_stream, NULL, _IONBF, 0);
        fprintf(capture_times, "frame,time_ns,width,height,upscale,ui_filter,text_sharpness\n");
    }
    if (!capture_stream)
        return;
    if (fb_w != capture_pixel_w || fb_h != capture_pixel_h) {
        fclose(capture_stream);
        capture_stream = NULL;
        fprintf(stderr, "native capture: resized output rejected\n");
        return;
    }
    uint64_t now = plat_time_ns();
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, fb_w, fb_h, GL_RGBA, GL_UNSIGNED_BYTE, capture_pixels);
    size_t bytes = (size_t)fb_w * fb_h * 4;
    if (fwrite(capture_pixels, 1, bytes, capture_stream) != bytes) {
        fclose(capture_stream);
        capture_stream = NULL;
        fprintf(stderr, "native capture: output closed\n");
        return;
    }
    fprintf(capture_times, "%llu,%llu,%d,%d,%d,%d,%.2f\n", (unsigned long long)capture_frame++,
            (unsigned long long)now, fb_w, fb_h, upscale, ui_filter, text_sharpness);
    fflush(capture_times);
}

struct plat_texture {
    GLuint id;
    int w, h;
    int screen_capture;
};

SDL_Window *plat_sdl_window(void)
{
    return window;
}

static const char *vs2d =
    "#version 330 core\n"
    "layout(location=0) in vec2 pos; layout(location=1) in vec2 uv; layout(location=2) in vec4 col;\n"
    "uniform vec2 view; out vec2 v_uv; out vec4 v_col;\n"
    "void main(){ gl_Position=vec4(pos.x/view.x*2.0-1.0, 1.0-pos.y/view.y*2.0, 0.0, 1.0); v_uv=uv; v_col=col; }\n";
static const char *fs2d =
    "#version 330 core\n"
    "in vec2 v_uv; in vec4 v_col; uniform sampler2D tex; out vec4 o;\n"
    "uniform int kind,filter_mode; uniform float text_sharpness;\n"
    "vec4 weights(float f){return vec4(-.5*f+f*f-.5*f*f*f,1.-2.5*f*f+1.5*f*f*f,.5*f+2.*f*f-1.5*f*f*f,-.5*f*f+.5*f*f*f);}\n"
    "vec4 sharpSample(vec2 uv){\n"
    " vec2 sz=vec2(textureSize(tex,0)),p=uv*sz-.5,b=floor(p);vec4 wx=weights(fract(p.x)),wy=weights(fract(p.y)),c=vec4(0);\n"
    " for(int y=0;y<4;y++)for(int x=0;x<4;x++){vec4 q=texelFetch(tex,clamp(ivec2(b)+ivec2(x-1,y-1),ivec2(0),ivec2(sz)-1),0);q.rgb*=q.a;c+=q*wx[x]*wy[y];}\n"
    " c.a=clamp(c.a,0.,1.);c.rgb=c.a>.0001?clamp(c.rgb/c.a,0.,1.):vec3(0);return c; }\n"
    "void main(){vec4 c=texture(tex,v_uv);\n"
    /* Glyph atlases are distance fields (core glyph_sdf.c): r holds the
       disc's coverage, a the signed distance to the letter's edge (0.5 on
       it). Text Clarity 0 draws the coverage as the disc does; above it the
       edge is cut at 0.5 with a transition measured on screen (fwidth):
       about 2 px at 0.5, under 1 px at 1, sharp at any window size. */
    " if(kind==1){float a=c.r;\n"
    "  if(text_sharpness>0.){float w=max(fwidth(c.a)*mix(2.,.7,text_sharpness),1e-4);a=mix(a,smoothstep(.5-w,.5+w,c.a),min(1.,text_sharpness*4.));}\n"
    "  c=vec4(1,1,1,a);}\n"
    " else if(kind==0 && filter_mode==1){vec2 ratio=vec2(textureSize(tex,0))*fwidth(v_uv);if(max(ratio.x,ratio.y)<1.)c=sharpSample(v_uv);}\n"
    " else if(kind==0 && filter_mode==2){vec2 sz=vec2(textureSize(tex,0));c=texture(tex,(floor(v_uv*sz)+.5)/sz);}\n"
    " o=c*v_col;}\n";

static int display_aspect;
static int fill_window; /* the studio fills the window; the game keeps the disc's 4:3 */
static float content_width, content_x, side_margin;
static void report_view(void)
{
    static int lw = -1, lh = -1;
    static float lx, ly, lox, loy;
    if (lw == fb_w && lh == fb_h && lx == scale_x && ly == scale_y && lox == off_x && loy == off_y)
        return;
    lw = fb_w; lh = fb_h; lx = scale_x; ly = scale_y; lox = off_x; loy = off_y;
    fprintf(stderr, "viewport: win=%dx%d view=%.0fx%.0f scale_x=%.4f scale_y=%.4f off=%.1f,%.1f\n",
            fb_w, fb_h, view_w, view_h, scale_x, scale_y, off_x, off_y);
}
static void layout_view(void)
{
    float aspect = display_aspect ? 16.f / 9.f : 4.f / 3.f;
    if (ui_panel_on) {
        /* Each half has its own 640x240 UI space. Applying the full-screen
           4:3 fit here would crop half the HUD horizontally. */
        side_margin = view_w * (aspect / (4.f / 3.f) - 1) * .5f;
        scale_x = ui_panel_w / (view_w + 2 * side_margin);
        scale_y = ui_panel_h / view_h;
        report_view();
        return;
    }
    if (fill_window) {
        /* The view's own aspect is the window's: one uniform scale everywhere, so
           neither the studio raster (W x 448, W = aspect*448) nor the pixel-space
           dock is ever stretched. */
        scale_x = scale_y = (float)fb_w / view_w;
        float content_h = view_h * scale_y;
        content_width = (float)fb_w;
        content_x = 0;
        off_x = 0;
        off_y = ((float)fb_h - content_h) * .5f;
        side_margin = 0;
        report_view();
        return;
    }
    float height = fminf((float)fb_h, fb_w / aspect), width = height * aspect;
    scale_x = scale_y = height / view_h;
    content_width = width;
    content_x = (fb_w - width) * .5f;
    side_margin = (width / scale_x - view_w) * .5f;
    off_x = content_x + side_margin * scale_x;
    off_y = (fb_h - height) * .5f;
    /* Menu pages keep the same uniform scale as the world: the authored
       640x480 page is centred and the leftover width is a pillar, never a
       horizontal stretch. The anamorphic option is the only wide stretch. */
    report_view();
}

static int ensure_framebuffer(void)
{
    int w = 0, h = 0;
    graphics_size(window, &w, &h);
    if (capture_w > 0 && capture_h > 0) {
        w = capture_w;
        h = capture_h;
    }
    if (w < 1)
        w = 1;
    if (h < 1)
        h = 1;
    if (fbo && w == fb_w && h == fb_h)
        return 1;
    if (!fbo) {
        glGenFramebuffers(1, &fbo);
        glGenRenderbuffers(1, &color_rb);
        glGenRenderbuffers(1, &depth_rb);
    }
    glBindRenderbuffer(GL_RENDERBUFFER, color_rb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, w, h);
    glBindRenderbuffer(GL_RENDERBUFFER, depth_rb);
    glRenderbufferStorage(GL_RENDERBUFFER,
                          gl_reversed_z ? 0x8CAD /* GL_DEPTH32F_STENCIL8 */ : GL_DEPTH24_STENCIL8,
                          w, h);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, color_rb);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER,
                              depth_rb);
    if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
        fprintf(stderr, "OpenGL: incomplete frame target\n");
        return 0;
    }
    fb_w = w;
    fb_h = h;
    layout_view();
    return 1;
}

static int window_backend(const plat_video_desc *d)
{
#ifdef MOON_PC_VULKAN
    int backend = d->backend;
    const char *override = getenv("MOON_GRAPHICS_API");
    if (override && !strcmp(override, "vulkan"))
        backend = 1;
    else if (override && !strcmp(override, "opengl"))
        backend = 0;
    return backend;
#else
    (void)d;
    return 0;
#endif
}
static Uint32 window_flags(const plat_video_desc *d, int backend)
{
    Uint32 flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI;
#ifdef MOON_PC_VULKAN
    flags |= backend ? SDL_WINDOW_VULKAN : SDL_WINDOW_OPENGL;
#else
    (void)backend;
    flags |= SDL_WINDOW_OPENGL;
#endif
    if (d->fullscreen)
        flags |= SDL_WINDOW_FULLSCREEN_DESKTOP;
    if (getenv("MOON_WINDOW_HIDDEN"))
        flags |= SDL_WINDOW_HIDDEN;
    return flags;
}

SDL_Window *plat_video_window(void)
{
    return window;
}

/* SDL keeps this internal: only a static SDL exports it. It is needed only
   to switch a window between OpenGL and Vulkan, so only Vulkan builds use it. */
#ifdef MOON_PC_VULKAN
extern int SDL_RecreateWindow(SDL_Window *window, Uint32 flags);
#endif

/* The single owner of the app's window. The launcher asks first; the engine
   asks at handover and gets the same SDL_Window back. Reusing it is the whole
   point: Android refuses a second window, and START must not make one. */
SDL_Window *plat_video_acquire_window(const plat_video_desc *d)
{
    int backend = window_backend(d);
    Uint32 flags = window_flags(d, backend);
    if (window) {
#ifdef MOON_PC_VULKAN
        /* A different graphics API is the one thing a native window cannot
           change in place. SDL rebuilds the handle while keeping this same
           SDL_Window pointer; no second window is ever added. */
        if ((SDL_GetWindowFlags(window) & SDL_WINDOW_VULKAN) != (flags & SDL_WINDOW_VULKAN)) {
            if (SDL_RecreateWindow(window, flags) != 0)
                return NULL;
        }
#endif
        SDL_SetWindowTitle(window, "Moon Engine");
        if (!d->fullscreen && d->width > 0 && d->height > 0) {
            int w = 0, h = 0;
            SDL_GetWindowSize(window, &w, &h);
            if (w != d->width || h != d->height)
                SDL_SetWindowSize(window, d->width, d->height);
            if (d->placed)
                SDL_SetWindowPosition(window, d->x, d->y);
        }
        if (!(SDL_GetWindowFlags(window) & SDL_WINDOW_HIDDEN))
            SDL_ShowWindow(window);
        SDL_SetWindowFullscreen(window, d->fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        if (d->maximized && !d->fullscreen)
            SDL_MaximizeWindow(window);
        return window;
    }
    int window_x = d->placed ? d->x : SDL_WINDOWPOS_CENTERED,
        window_y = d->placed ? d->y : SDL_WINDOWPOS_CENTERED;
    const char *capture_position = getenv("MOON_WINDOW_POSITION");
    if (capture_position && sscanf(capture_position, "%d,%d", &window_x, &window_y) == 2)
        SDL_SetHint(SDL_HINT_WINDOW_NO_ACTIVATION_WHEN_SHOWN, "1");
    if (!SDL_WasInit(SDL_INIT_VIDEO) && SDL_InitSubSystem(SDL_INIT_VIDEO) != 0)
        return NULL;
    window = SDL_CreateWindow("Moon Engine", window_x, window_y, d->width, d->height, flags);
    if (window && d->maximized && !d->fullscreen)
        SDL_MaximizeWindow(window);
    return window;
}

int plat_video_init(const plat_video_desc *d)
{
#if !defined(__SWITCH__) && !defined(__ANDROID__)
    /* Keep the desktop-fullscreen window mode across Alt+Tab. */
    SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
#endif
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS | SDL_INIT_GAMECONTROLLER) != 0)
        return -1;
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_CORE);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    int window_width = d->width, window_height = d->height, fullscreen = d->fullscreen;
#ifdef __SWITCH__
    /* devkitPro SDL resizes a resizable window when the operation mode changes.
       Its desktop mode is always 1080p, even at handheld startup. */
    int docked = appletGetOperationMode() == AppletOperationMode_Console;
    window_width = docked ? 1920 : 1280;
    window_height = docked ? 1080 : 720;
    fullscreen = 0;
#endif
    plat_video_desc open = *d;
    open.width = window_width;
    open.height = window_height;
    open.fullscreen = fullscreen;
    int backend = window_backend(&open);
    window = plat_video_acquire_window(&open);
    if (!window)
        return -1;
    /* 4.3 for the FSR shaders; 3.3 is enough for everything else */
#ifdef __SWITCH__
    static const int versions[1][2] = {{3, 3}};
#else
    static const int versions[2][2] = {{4, 3}, {3, 3}};
#endif
#ifdef MOON_PC_VULKAN
    if (backend == 1) {
        if (!moon_vk_render_open(window))
            return -1;
    } else
#endif
    for (unsigned i = 0; i < sizeof versions / sizeof *versions && !context; i++) {
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, versions[i][0]);
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, versions[i][1]);
        context = SDL_GL_CreateContext(window);
    }
    if (
#ifdef MOON_PC_VULKAN
        !moon_vk_render_active() &&
#endif
        !context)
        return -1;
    if (!gl_load())
        return -1;
#ifdef __SWITCH__
    u32 performance = 0;
    Result performance_result = appletGetCurrentPerformanceConfiguration(&performance);
    fprintf(stderr, "Switch GL: vendor=%s, renderer=%s, version=%s\n",
            (const char *)glGetString(GL_VENDOR), (const char *)glGetString(GL_RENDERER),
            (const char *)glGetString(GL_VERSION));
    fprintf(stderr, "Switch mode: applet=%u, docked=%d, performance=0x%x (result=0x%x)\n",
            (unsigned)appletGetAppletType(), docked, performance, performance_result);
#endif
    if (gl_enable_reversed_z()) {
#ifdef MOON_PC_VULKAN
        const char *api = moon_vk_render_active() ? "Vulkan" : "OpenGL";
#else
        const char *api = "OpenGL";
#endif
        fprintf(stderr, "%s: reversed float depth\n", api);
    }
    profile_frames = getenv("MOON_VIDEO_PROFILE") != NULL;
    {
        const char *cpuprof = getenv("MOON_CPU_PROFILE");
        cpu_stage_timing = cpuprof && *cpuprof && strcmp(cpuprof, "0") != 0;
    }
#ifdef __SWITCH__
    /* The passive benchmark must never force GPU completion. */
    profile_frames = 0;
#endif
    capture_pipe = getenv("MOON_CAPTURE_PIPE");
    capture_gate = getenv("MOON_CAPTURE_GATE");
    capture_times_path = getenv("MOON_CAPTURE_TIMES");
    const char *capture_size = getenv("MOON_CAPTURE_SIZE");
    if (capture_size && (sscanf(capture_size, "%dx%d", &capture_w, &capture_h) != 2 ||
                         capture_w < 1 || capture_h < 1 || capture_w > 4096 || capture_h > 4096))
        capture_w = capture_h = 0;
    upscale = d->upscale;

    program2d = gl_program(vs2d, fs2d);
    if (!program2d)
        return -1;
    u_view2d = glGetUniformLocation(program2d, "view");
    u_tex2d = glGetUniformLocation(program2d, "tex");
    u_kind2d = glGetUniformLocation(program2d, "kind");
    u_filter2d = glGetUniformLocation(program2d, "filter_mode");
    u_text2d = glGetUniformLocation(program2d, "text_sharpness");
    glGenVertexArrays(1, &vao2d);
    glGenBuffers(1, &vbo2d);
    moon_vk_gpu_mark("ui");
    glBindVertexArray(vao2d);
    glBindBuffer(GL_ARRAY_BUFFER, vbo2d);
    glBufferData(GL_ARRAY_BUFFER, sizeof batch, NULL, GL_STREAM_DRAW);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(vertex2d), (void *)0);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(vertex2d), (void *)8);
    glVertexAttribPointer(2, 4, GL_UNSIGNED_BYTE, GL_TRUE, sizeof(vertex2d), (void *)16);
    glEnableVertexAttribArray(0);
    glEnableVertexAttribArray(1);
    glEnableVertexAttribArray(2);
    const uint8_t white[4] = {255, 255, 255, 255};
    glGenTextures(1, &white_tex);
    glBindTexture(GL_TEXTURE_2D, white_tex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, 1, 1, 0, GL_RGBA, GL_UNSIGNED_BYTE, white);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return ensure_framebuffer() ? 0 : -1;
}

void video_flush2d(void)
{
    uint64_t bucket_start = profile_frames ? plat_time_ns() : 0;
    if (!nbatch)
        return;
    uint64_t fp_start = moon_frame_profile_is_on() ? plat_time_ns() : 0;
    SWP_PUSH(SWP_GL);
    glUseProgram(program2d);
    glUniform2f(u_view2d, view_w + 2 * side_margin, view_h);
    glUniform1i(u_tex2d, 0);
    glUniform1i(u_kind2d, batch_kind);
    glUniform1i(u_filter2d, ui_filter);
    glUniform1f(u_text2d, text_sharpness);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, batch_tex ? batch_tex : white_tex);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    if (batch_fixed_alpha >= 0) {
        glBlendColor(0, 0, 0, batch_fixed_alpha);
        glBlendFuncSeparate(GL_CONSTANT_ALPHA, GL_ONE_MINUS_CONSTANT_ALPHA, GL_ONE,
                            GL_ONE_MINUS_CONSTANT_ALPHA);
    } else
        glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (ui_panel_on) {
        glViewport(ui_panel_x, ui_panel_y, ui_panel_w, ui_panel_h);
        int x = ui_panel_x, y = ui_panel_y, w = ui_panel_w, h = ui_panel_h;
        if (ui_clip_on) {
            int right = x + w, bottom = y + h;
            if (ui_clip_x > x)
                x = ui_clip_x;
            if (ui_clip_y > y)
                y = ui_clip_y;
            if (ui_clip_x + ui_clip_w < right)
                right = ui_clip_x + ui_clip_w;
            if (ui_clip_y + ui_clip_h < bottom)
                bottom = ui_clip_y + ui_clip_h;
            w = right > x ? right - x : 0;
            h = bottom > y ? bottom - y : 0;
        }
        glEnable(GL_SCISSOR_TEST);
        glScissor(x, y, w, h);
    } else
        glViewport((GLint)content_x, (GLint)off_y, (GLsizei)(content_width + .5f),
                   (GLsizei)(view_h * scale_y + .5f));
    glBindVertexArray(vao2d);
    glBindBuffer(GL_ARRAY_BUFFER, vbo2d);
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(nbatch * sizeof(vertex2d)), batch);
    glDrawArrays(GL_TRIANGLES, 0, nbatch);
    if (profile_frames) {
        profile_draws++;
        profile_quads += nbatch / 6;
    }
    nbatch = 0;
    SWP_POP();
    moon_vk_gpu_mark("ui_end");
    if (bucket_start)
        video_profile_bucket(VIDEO_BUCKET_UI, plat_time_ns() - bucket_start);
    if (fp_start)
        moon_frame_profile_add(MOON_FP_HUD, plat_time_ns() - fp_start);
}

void video_license_image(const plat_texture *t, float x, float y, float w, float h,
                         const uint8_t lut[256][3], const uint8_t mix[3][3])
{
    if (!t)
        return;
    /* Full-frame captures include the expanded race viewport. */
    if (t->screen_capture && side_margin > 0) {
        float ratio = (view_w + 2 * side_margin) / view_w;
        x = view_w * .5f + (x - view_w * .5f) * ratio;
        w *= ratio;
    }
    video_flush2d();
    if (!license_program) {
        /* 004A81A8: channel lookup then three GS MODULATE/add passes.
           A: GL capture raster/sample positions still need GS pixel oracle. */
        const char *fs =
            "#version 330 core\n"
            "in vec2 v_uv; uniform sampler2D tex,clut; uniform vec3 mr,mg,mb; out vec4 o;\n"
            "void main(){ivec3 p=ivec3(floor(texture(tex,v_uv).rgb*255.+.5));"
            "int r=int(texelFetch(clut,ivec2(p.r,0),0).r*255.+.5);"
            "int g=int(texelFetch(clut,ivec2(p.g,0),0).g*255.+.5);"
            "int b=int(texelFetch(clut,ivec2(p.b,0),0).b*255.+.5);"
            "ivec3 c=(r*ivec3(mr))/128+(g*ivec3(mg))/128+(b*ivec3(mb))/128;"
            "o=vec4(vec3(min(c,ivec3(255)))/255.,1.);}";
        license_program = gl_program(vs2d, fs);
        if (!license_program)
            return;
        license_uview = glGetUniformLocation(license_program, "view");
        license_utex = glGetUniformLocation(license_program, "tex");
        license_uclut = glGetUniformLocation(license_program, "clut");
        license_umix[0] = glGetUniformLocation(license_program, "mr");
        license_umix[1] = glGetUniformLocation(license_program, "mg");
        license_umix[2] = glGetUniformLocation(license_program, "mb");
        glGenTextures(1, &license_lut);
        glBindTexture(GL_TEXTURE_2D, license_lut);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGB8, 256, 1, 0, GL_RGB, GL_UNSIGNED_BYTE, NULL);
    }
    glUseProgram(license_program);
    glUniform2f(license_uview, view_w + 2 * side_margin, view_h);
    glUniform1i(license_utex, 0);
    glUniform1i(license_uclut, 1);
    /* Coefficients are bytes represented exactly as floats. */
    for (int i = 0; i < 3; i++) {
        float c[3] = {(float)mix[i][0], (float)mix[i][1], (float)mix[i][2]};
        glUniform3fv(license_umix[i], 1, c);
    }
    glActiveTexture(GL_TEXTURE0 + 1);
    glBindTexture(GL_TEXTURE_2D, license_lut);
    if (!license_lut_valid || memcmp(license_cached_lut, lut, sizeof license_cached_lut)) {
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGB, GL_UNSIGNED_BYTE, lut);
        memcpy(license_cached_lut, lut, sizeof license_cached_lut);
        license_lut_valid = 1;
    }
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, t->id);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glDisable(GL_BLEND);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    int vx, vy, vw, vh;
    video_viewport(0, 0, view_w, view_h, &vx, &vy, &vw, &vh);
    glViewport(vx, vy, vw, vh);
    const float xs[4] = {x, x + w, x, x + w}, ys[4] = {y, y, y + h, y + h};
    const int order[6] = {0, 1, 2, 2, 1, 3};
    vertex2d verts[6];
    for (int i = 0; i < 6; i++) {
        int k = order[i];
        verts[i] = (vertex2d){
            xs[k] + side_margin, ys[k], (float)(k & 1), k < 2 ? 1.f : 0.f, {255, 255, 255, 255}};
    }
    glBindVertexArray(vao2d);
    glBindBuffer(GL_ARRAY_BUFFER, vbo2d);
    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof verts, verts);
    glDrawArrays(GL_TRIANGLES, 0, 6);
    if (profile_frames) {
        profile_draws++;
        profile_quads++;
    }
}

static void quad(GLuint tex, int kind, const float x[4], const float y[4], const float u[4],
                 const float v[4], const uint8_t c[4][4])
{
    /* Lists may retain hundreds of faces outside the viewport. Reject their
       quads before a texture change flushes the batch; GL clipping alone
       still submits every invisible glyph and its outline to the driver.
       Use all four vertices so rotated/sheared faces keep their visible ink. */
    float left = x[0], right = x[0], top = y[0], bottom = y[0];
    for (int i = 1; i < 4; i++) {
        left = fminf(left, x[i]);
        right = fmaxf(right, x[i]);
        top = fminf(top, y[i]);
        bottom = fmaxf(bottom, y[i]);
    }
    if (right < -side_margin || left > view_w + side_margin || bottom < 0 || top > view_h)
        return;
    if (batch_fixed_alpha < 0 && !(c[0][3] | c[1][3] | c[2][3] | c[3][3]))
        return;
    if (tex != batch_tex || kind != batch_kind || nbatch + 6 > BATCH) {
        video_flush2d();
        batch_tex = tex;
        batch_kind = kind;
    }
    static const int order[6] = {0, 1, 2, 2, 1, 3};
    for (int i = 0; i < 6; i++) {
        vertex2d *b = &batch[nbatch++];
        int k = order[i];
        b->x = x[k] + side_margin;
        b->y = y[k];
        /* Only full-screen backgrounds extend; text and controls keep their shape. */
        if (kind == 0 && fabsf(x[0]) < .01f && fabsf(x[2]) < .01f && fabsf(x[1] - view_w) < .01f &&
            fabsf(x[3] - view_w) < .01f)
            b->x += (k == 0 || k == 2) ? -side_margin : side_margin;
        b->u = u[k];
        b->v = v[k];
        memcpy(b->c, c[k], 4);
    }
}

void plat_video_view_rect(int *w, int *h, int *x, int *y)
{
    if (w)
        *w = (int)(view_w + .5f);
    if (h)
        *h = (int)(view_h + .5f);
    if (x)
        *x = (int)(content_x + .5f);
    if (y)
        *y = (int)(off_y + .5f);
}

void plat_video_set_view(float width, float height)
{
    video_flush2d();
    if (width > 0 && height > 0) {
        view_w = width;
        view_h = height;
    }
    layout_view();
}

void plat_set_clip(float x, float y, float w, float h)
{
    video_flush2d();
    if (ui_panel_on) {
        ui_clip_on = w > 0 && h > 0;
        if (ui_clip_on) {
            float sx = ui_panel_w / (view_w + 2 * side_margin), sy = ui_panel_h / view_h;
            ui_clip_x = ui_panel_x + (int)floorf((floorf(x) + side_margin) * sx + .5f);
            ui_clip_y = ui_panel_y + (int)floorf((view_h - floorf(y) - floorf(h + .5f)) * sy + .5f);
            ui_clip_w = (int)floorf(floorf(w + .5f) * sx + .5f);
            ui_clip_h = (int)floorf(floorf(h + .5f) * sy + .5f);
            if (x <= 0 && x + w >= view_w) {
                ui_clip_x = ui_panel_x;
                ui_clip_w = ui_panel_w;
            }
        }
        return;
    }
    if (w <= 0 || h <= 0) {
        glDisable(GL_SCISSOR_TEST);
        return;
    }
    /* same integer rectangle as SDL_RenderSetClipRect, in framebuffer pixels */
    float rx = floorf(x), ry = floorf(y), rw = floorf(w + .5f), rh = floorf(h + .5f);
    int sx = (int)floorf(off_x + rx * scale_x + .5f),
        sy = (int)floorf(off_y + (view_h - ry - rh) * scale_y + .5f);
    int sw = (int)floorf(rw * scale_x + .5f), sh = (int)floorf(rh * scale_y + .5f);
    if (rx <= 0 && rx + rw >= view_w) {
        sx = (int)(content_x + .5f);
        sw = (int)(content_width + .5f);
    }
    glEnable(GL_SCISSOR_TEST);
    glScissor(sx, sy, sw > 0 ? sw : 0, sh > 0 ? sh : 0);
}

static int next_frame_covered;
void plat_video_set_next_frame_covered(int covered)
{
    next_frame_covered = covered != 0;
}
void plat_video_begin_frame(void)
{
    int covered = next_frame_covered;
    next_frame_covered = 0;
    scene_frame_has_content = 0;
    moon_vk_gpu_mark("frame_begin");
    /* Native UI advances at 60 Hz. A high-refresh display or disabled swap
       interval must not make an idle menu submit unbounded GPU work.
       Sleep before rendering, yield near the deadline, and avoid catch-up bursts. */
    unsigned rate = menu_pacing || capture_pipe ? 60u : (unsigned)frame_limit;
    const char *pacing_reason = menu_pacing ? "menu" : capture_pipe ? "capture" : "limit";
    if (rate != pacing_logged_rate || pacing_reason != pacing_logged_reason) {
        pacing_logged_rate = rate;
        pacing_logged_reason = pacing_reason;
        fprintf(stderr, "render: pacing rate=%u reason=%s source=%s\n", rate, pacing_reason,
                menu_pacing ? "menu_pacing" : capture_pipe ? "capture_pipe" : "frame_limit");
    }
    uint64_t now = plat_time_ns();
    if (profile_frames && profile_last_end_ns) {
        profile_gap_ns += now - profile_last_end_ns;
        profile_gap_frames++;
    }
    uint64_t deadline = moon_frame_deadline(&frame_pacer, now, rate);
    if (now > deadline)
        frame_late_count++; /* started behind: the last frame/gap overran the rate */
    uint64_t cpu_wait_start = cpu_stage_timing ? plat_time_ns() : 0;
    while (now < deadline) {
        uint64_t remaining = deadline - now;
        uint64_t sleep_start = plat_time_ns();
        if (remaining > 1500000)
            SDL_Delay((Uint32)((remaining - 500000) / 1000000));
        else
            SDL_Delay(0);
        profile_sleep_calls++;
        profile_sleep_ns += plat_time_ns() - sleep_start;
        now = plat_time_ns();
    }
    cpu_stage_wait_ns = cpu_wait_start ? plat_time_ns() - cpu_wait_start : 0;
    frame_work_start = plat_time_ns();
    if (profile_frames) {
        profile_start = frame_work_start;
        if (!profile_window)
            profile_window = profile_start;
    }
    SWP_PUSH(SWP_GL);
    ensure_framebuffer();
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glDisable(GL_SCISSOR_TEST);
    glViewport(0, 0, fb_w, fb_h);
    glClearColor(0, 0, 0, 1);
    /* A prior transparent draw may leave writes disabled; glClear respects it. */
    glDepthMask(GL_TRUE);
    glClearDepth(GL_DEPTH_FAR);
    if (!covered)
        glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    SWP_POP();
}

void plat_video_end_frame(void)
{
    video_flush2d();
    capture_framebuffer();
    uint64_t present_start = profile_frames ? plat_time_ns() : 0;
    SWP_PUSH(SWP_GL);
    glDisable(GL_SCISSOR_TEST);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, fbo);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
    int preview_w, preview_h;
    graphics_size(window, &preview_w, &preview_h);
    moon_vk_gpu_mark("blit");
    glBlitFramebuffer(0, 0, fb_w, fb_h, 0, 0, preview_w, preview_h, GL_COLOR_BUFFER_BIT,
                      GL_NEAREST);
    moon_vk_gpu_mark("blit_end");
    moon_vk_gpu_mark("frame_end");
    if (present_start)
        video_profile_bucket(VIDEO_BUCKET_PRESENT, plat_time_ns() - present_start);
    if ((bench_finish || profile_frames) && !getenv("MOON_BENCH_NO_SYNC")) {
        uint64_t wait_start = plat_time_ns();
        glFinish();
        uint64_t waited = plat_time_ns() - wait_start;
        bench_finish_ns += waited;
        if (profile_frames)
            video_profile_bucket(VIDEO_BUCKET_PRESENT, waited);
        if (profile_frames) {
        profile_total += plat_time_ns() - profile_start;
        profile_count++;
        if (profile_count == 30) {
            moon_vk_render_stats vk = {0};
#ifdef MOON_PC_VULKAN
            if (moon_vk_render_active())
                vk = moon_vk_render_statistics();
#endif
            fprintf(stderr,
                    "video profile: %.3f ms/frame, %.1f draws/frame, %.1f quads/frame, "
                    "%.1f fps, cars=%d car_draws=%d pipeline_lookups=%llu pipeline_misses=%llu "
                    "descriptor_builds=%llu submits=%llu barriers=%llu update_buffer=%llu "
                    "queue_waits=%llu mem_flushes=%llu "
                    "uploads: vert=%.1f MB uni=%.1f MB streamed_draws=%llu resident_draws=%llu "
                    "gap=%.2f submit_ms=%.2f present_ms=%.2f sleep_calls=%.1f sleep_ms=%.2f "
                    "events_ms=%.2f\n",
                    profile_total / 1e6 / profile_count, (double)profile_draws / profile_count,
                    (double)profile_quads / profile_count,
                    (profile_count - 1) * 1e9 / (profile_start - profile_window),
                    race_view_car_count(), race_view_car_draws(),
                    (unsigned long long)vk.pipeline_lookups,
                    (unsigned long long)vk.pipeline_misses,
                    (unsigned long long)vk.descriptor_builds,
                    (unsigned long long)vk.submissions, (unsigned long long)vk.barriers,
                    (unsigned long long)vk.update_buffer, (unsigned long long)vk.queue_waits,
                    (unsigned long long)vk.mem_flushes,
                    (double)vk.vertex_upload_bytes / 1048576.0 / 30.0,
                    (double)vk.uniform_upload_bytes / 1048576.0 / 30.0,
                    (unsigned long long)vk.streamed_draws,
                    (unsigned long long)vk.resident_draws,
                    profile_gap_frames ? profile_gap_ns / 1e6 / profile_gap_frames : 0.0,
                    vk.last_submit_ns / 1e6, vk.last_present_ns / 1e6,
                    (double)profile_sleep_calls / 30.0, profile_sleep_ns / 1e6 / 30.0,
                    profile_buckets[VIDEO_BUCKET_EVENTS] / 1e6 / 30.0);
            profile_count = profile_draws = profile_quads = 0;
            profile_total = profile_window = 0;
            fprintf(stderr,
                    "frame buckets: track=%.1f car=%.1f (shadow=%.1f body=%.1f wheels=%.1f) "
                    "lights=%.1f guest=%.1f ui=%.1f present=%.1f ms\n",
                    profile_buckets[VIDEO_BUCKET_TRACK] / 1e6 / 30.0,
                    profile_buckets[VIDEO_BUCKET_CAR] / 1e6 / 30.0,
                    profile_buckets[VIDEO_BUCKET_SHADOW] / 1e6 / 30.0,
                    profile_buckets[VIDEO_BUCKET_BODY] / 1e6 / 30.0,
                    profile_buckets[VIDEO_BUCKET_WHEELS] / 1e6 / 30.0,
                    profile_buckets[VIDEO_BUCKET_LIGHTS] / 1e6 / 30.0,
                    profile_buckets[VIDEO_BUCKET_GUEST] / 1e6 / 30.0,
                    profile_buckets[VIDEO_BUCKET_UI] / 1e6 / 30.0,
                    profile_buckets[VIDEO_BUCKET_PRESENT] / 1e6 / 30.0);
            memset(profile_buckets, 0, sizeof profile_buckets);
            profile_gap_ns = profile_gap_frames = 0;
            profile_sleep_calls = 0;
            profile_sleep_ns = 0;
        }
        }
    }
    SWP_POP();
    /* Offline export consumes the FBO itself. An optional sparse preview
       avoids background-window swap throttling while preserving every
       exported frame. Ordinary gameplay always presents every frame. */
    uint64_t cpu_present_start = cpu_stage_timing ? plat_time_ns() : 0;
    if (!video_export_fixed_step() || !getenv("MOON_CAPTURE_SPARSE_PREVIEW") ||
        capture_frame % 60 == 0)
    {
#ifdef MOON_PC_VULKAN
        if (moon_vk_render_active())
            moon_vk_render_present();
        else
#endif
            SWP_VOID(SWP_SWAP, SDL_GL_SwapWindow(window));
    }
    if (cpu_present_start) {
#ifdef MOON_PC_VULKAN
        /* Vulkan: present is the vkQueuePresentKHR call; the flush and submit
           that precede it are render submission and stay in the render stage. */
        if (moon_vk_render_active())
            cpu_stage_present_ns = moon_vk_render_statistics().last_present_ns;
        else
#endif
            cpu_stage_present_ns = plat_time_ns() - cpu_present_start;
    } else
        cpu_stage_present_ns = 0;
    frame_presented = 1;
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    SWP_FRAME(fb_w, fb_h);
    frame_work_ns = plat_time_ns() - frame_work_start;
    profile_last_end_ns = plat_time_ns();
}

GLuint video_draw_framebuffer(void)
{
    /* Temporary Photo/CarFace targets can be active inside a scene. */
    GLint current;
    glGetIntegerv(GL_DRAW_FRAMEBUFFER_BINDING, &current);
    return (GLuint)current;
}

unsigned char *plat_sdl_read_pixels(int *width, int *height)
{
    video_flush2d();
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    unsigned char *px = malloc((size_t)fb_w * fb_h * 4), *row = malloc((size_t)fb_w * 4);
    if (!px || !row) {
        free(px);
        free(row);
        return NULL;
    }
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, fb_w, fb_h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    for (int y = 0; y < fb_h / 2; y++) {
        unsigned char *a = px + (size_t)y * fb_w * 4, *b = px + (size_t)(fb_h - 1 - y) * fb_w * 4;
        memcpy(row, a, (size_t)fb_w * 4);
        memcpy(a, b, (size_t)fb_w * 4);
        memcpy(b, row, (size_t)fb_w * 4);
    }
    free(row);
    *width = fb_w;
    *height = fb_h;
    return px;
}

/* the game's picture only: the frame target less the side or top bars
   around the display's 4:3 (or 16:9) area */
unsigned char *plat_sdl_read_view(int *width, int *height)
{
    int w, h,
        x = (int)(content_x + .5f),
        y = (int)(((float)fb_h -
                   fminf((float)fb_h, content_width * (display_aspect ? 9.f / 16.f : 3.f / 4.f))) *
                      .5f +
                  .5f);
    int cw = (int)(content_width + .5f), ch = fb_h - 2 * y;
    unsigned char *px = plat_sdl_read_pixels(&w, &h), *out;
    if (!px)
        return NULL;
    if (x < 0 || y < 0 || cw < 1 || ch < 1 || x + cw > w || y + ch > h) {
        *width = w;
        *height = h;
        return px;
    }
    out = malloc((size_t)cw * ch * 4);
    if (out)
        for (int r = 0; r < ch; r++)
            memcpy(out + (size_t)r * cw * 4, px + ((size_t)(y + r) * w + x) * 4, (size_t)cw * 4);
    free(px);
    *width = cw;
    *height = ch;
    return out;
}

#if !defined(__SWITCH__) && !defined(MOON_SWITCH_RENDER_TEST) && !defined(__ANDROID__)
static void daylight_post_destroy(void);
static void edge_aa_destroy(void);
#endif
void plat_video_shutdown(void)
{
    if (capture_stream)
        fclose(capture_stream);
    if (capture_times)
        fclose(capture_times);
    free(capture_pixels);
    capture_pixels = NULL;
    capture_stream = capture_times = NULL;
    capture_frame = 0;
    capture_attempted = 0;
    capture_pipe = capture_gate = capture_times_path = NULL;
    capture_w = capture_h = 0;
#if !defined(__SWITCH__) && !defined(MOON_SWITCH_RENDER_TEST) && !defined(__ANDROID__)
    edge_aa_destroy();
    daylight_post_destroy();
#endif
    plat_audio_shutdown();
    plat_input_shutdown();
    if (license_lut)
        glDeleteTextures(1, &license_lut);
    if (license_program)
        glDeleteProgram(license_program);
    license_lut = license_program = 0;
    license_lut_valid = 0;
#ifdef MOON_PC_VULKAN
    moon_vk_render_close();
#endif
    if (context)
        SDL_GL_DeleteContext(context);
    if (window)
        SDL_DestroyWindow(window);
    context = NULL;
    window = NULL;
    fbo = 0;
    SDL_Quit();
}

void video_set_menu_projection(int enabled)
{
    video_flush2d();
    menu_projection = enabled != 0;
    layout_view();
}
void video_set_aspect(int widescreen)
{
#ifdef __SWITCH__
    /* P: the handheld display and docked output both use 16:9. */
    widescreen = 1;
#endif
    video_flush2d();
    display_aspect = widescreen != 0;
    layout_view();
}

/* Widescreen expands horizontal field of view instead of stretching meshes.
   In fill mode the view already carries the window's aspect (the studio raster
   width), so the horizontal normalisation is the view's own half-width - 320 was
   the fixed half of a 640 view. */
float video_projection_x(void)
{
    return fill_window ? 640.f / view_w
                       : view_w / (view_h * (display_aspect ? 16.f / 9.f : 4.f / 3.f));
}

/* The studio wants the room to fill the window; the game keeps the disc's ratio. */
void video_set_fill_window(int enabled)
{
    video_flush2d();
    fill_window = enabled != 0;
    layout_view();
}
int video_fill_window(void) { return fill_window; }
void video_target_size(int *width, int *height)
{
    if (width)
        *width = fb_w;
    if (height)
        *height = fb_h;
}
void video_scene_target_size(int *width, int *height)
{
    if (width)
        *width = scene_w;
    if (height)
        *height = scene_h;
}

int video_set_upscale(int mode)
{
    if (mode < 0 || mode > 4 || (mode && !fsr_available()))
        return 0;
    upscale = mode;
    return 1;
}
int video_fsr_available(void)
{
    return fsr_available();
}

#ifdef __ANDROID__
void video_set_scene_scale(int percent) { (void)percent; }
#endif
#if !defined(__SWITCH__) && !defined(__ANDROID__)
static int scene_antialiasing, scene_render_scale = 2, scene_size_limit;
void video_set_scene_scale(int percent)
{
    if (percent < 25) percent = 25;
    if (percent > 200) percent = 200;
    scene_scale_percent = percent;
    video_scene_quality(scene_quality_antialiasing, scene_quality_render_scale);
}

void video_scene_quality(int antialiasing, int render_scale)
{
    scene_quality_antialiasing = antialiasing;
    scene_quality_render_scale = render_scale;
    scene_size_limit = 0;
    scene_antialiasing = antialiasing >= 0 && antialiasing <= 4 ? antialiasing : 0;
    scene_render_scale = render_scale >= 0 && render_scale <= 2 ? render_scale : 2;
}
#endif

#if !defined(__SWITCH__) && !defined(MOON_SWITCH_RENDER_TEST) && !defined(__ANDROID__)
#include "video_daylight_post.inc"
#include "video_edge_aa.inc"
#else
void video_light_volume_view(const video_light_volume *view){(void)view;}
void video_ambient_occlusion(int enabled){(void)enabled;}
void video_hdr_options(int enabled,int rays){(void)enabled;(void)rays;}
int video_hdr_active(void){return 0;}
void video_solar_projection(float x,float y,float visible,const float color[3]){(void)x;(void)y;(void)visible;(void)color;}
#endif
void video_begin_scene(void)
{
    video_flush2d();
    output_w = fb_w;
    output_h = fb_h;
#if defined(__SWITCH__) || defined(MOON_SWITCH_RENDER_TEST)
    /* P: only 3D is reduced; native-size UI is drawn after video_end_scene.
       Single-sample rendering avoids desktop MSAA resolve/bandwidth costs. */
    int w, h, samples = 1, mode = 0;
    switch_scene_dimensions(output_w, output_h, &w, &h);
#else
    static const float ratios[] = {1, 1.3f, 1.5f, 1.7f, 2};
    int mode = upscale >= 0 && upscale <= 4 ? upscale : 0;
    if (mode && !fsr_available())
        mode = 0;
    int w = (int)(output_w / ratios[mode] + .5f), h = (int)(output_h / ratios[mode] + .5f);
    GLint max_samples = 1;
    glGetIntegerv(GL_MAX_SAMPLES, &max_samples);
    int samples = max_samples >= 4 ? 4 : 1;
#if !defined(__ANDROID__)
    if (scene_antialiasing || scene_render_scale != 2) {
        static const float scales[] = {.5f, .75f, 1.f};
        float scale = scene_antialiasing == 2   ? 1.5f
                      : scene_antialiasing == 3 ? 2.f
                                                : scales[scene_render_scale];
        if (scene_antialiasing == 2 || scene_antialiasing == 3 || scene_render_scale != 2) {
            w = (int)(output_w * scale + .5f);
            h = (int)(output_h * scale + .5f);
            mode = 0;
        }
        if (!scene_size_limit)
            glGetIntegerv(GL_MAX_RENDERBUFFER_SIZE, &scene_size_limit);
        if (scene_size_limit > 0 && (w > scene_size_limit || h > scene_size_limit)) {
            float fit = fminf((float)scene_size_limit / w, (float)scene_size_limit / h);
            w = (int)(w * fit);
            h = (int)(h * fit);
        }
        samples = 1;
    }
#endif
#ifdef __ANDROID__
    /* Android render-scale (P): shrink only the 3D scene target; the existing
       linear blit in video_end_scene scales it back to the output size and the
       UI is drawn at native size afterwards. Level 0 keeps the scene full. */
    if (android_scene_scale > 0) {
        static const float android_scales[] = {1.f, .75f, .5f, .35f};
        w = (int)(output_w * android_scales[android_scene_scale] + .5f);
        h = (int)(output_h * android_scales[android_scene_scale] + .5f);
        if (w < 1)
            w = 1;
        if (h < 1)
            h = 1;
    }
#endif
#endif
    if (scene_scale_percent != 100) {
        w = (int)(output_w * (float)scene_scale_percent / 100.f + .5f);
        h = (int)(output_h * (float)scene_scale_percent / 100.f + .5f);
        if (w < 1) w = 1;
        if (h < 1) h = 1;
    }
    scene_upscale = mode;
    int hdr=0;
#if !defined(__SWITCH__) && !defined(MOON_SWITCH_RENDER_TEST) && !defined(__ANDROID__)
    hdr=daylight_post.enabled;
    if(hdr)samples=1;
#endif
    GLenum color_format=hdr?0x881A:GL_RGBA8;
    if (!scene_fbo) {
        glGenFramebuffers(1, &scene_fbo);
        glGenFramebuffers(1, &scene_resolve);
        glGenRenderbuffers(1, &scene_color);
        glGenRenderbuffers(1, &scene_depth);
        glGenTextures(1, &scene_tex);
    }
    if (w != scene_w || h != scene_h || samples != scene_samples
#if !defined(__SWITCH__) && !defined(MOON_SWITCH_RENDER_TEST) && !defined(__ANDROID__)
        || hdr!=daylight_post.allocated_hdr
#endif
    ) {
        glBindRenderbuffer(GL_RENDERBUFFER, scene_color);
#if defined(__SWITCH__) || defined(MOON_SWITCH_RENDER_TEST)
        /* Multisample storage with samples=1 may round up to the driver's
           minimum (four on the host fixture); request ordinary storage. */
        glRenderbufferStorage(GL_RENDERBUFFER, color_format, w, h);
#else
        if (samples == 1)
            glRenderbufferStorage(GL_RENDERBUFFER, color_format, w, h);
        else
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, color_format, w, h);
#endif
        glBindRenderbuffer(GL_RENDERBUFFER, scene_depth);
#if defined(__SWITCH__) || defined(MOON_SWITCH_RENDER_TEST)
        glRenderbufferStorage(GL_RENDERBUFFER, gl_reversed_z ? 0x8CAD : GL_DEPTH24_STENCIL8, w, h);
#else
        if (samples == 1)
            glRenderbufferStorage(GL_RENDERBUFFER, gl_reversed_z ? 0x8CAD : GL_DEPTH24_STENCIL8, w,
                                  h);
        else
            glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples,
                                             gl_reversed_z ? 0x8CAD : GL_DEPTH24_STENCIL8, w, h);
#endif
        glBindTexture(GL_TEXTURE_2D, scene_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, color_format, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        scene_direct = 0;
#ifdef MOON_PC_VULKAN
        if (moon_vk_render_active() && samples == 1 && hdr)
            scene_direct = 1;
#endif
        glBindFramebuffer(GL_FRAMEBUFFER, scene_fbo);
        if (scene_direct)
            glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D,
                                   scene_tex, 0);
        else
            glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER,
                                      scene_color);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER,
                                  scene_depth);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            return;
        }
        scene_w = w;
        scene_h = h;
        scene_samples = samples;
#if !defined(__SWITCH__) && !defined(MOON_SWITCH_RENDER_TEST) && !defined(__ANDROID__)
        daylight_post.allocated_hdr=hdr;
#endif
        printf("scene: %dx%d -> %dx%d, MSAA %dx, %s\n", w, h, output_w, output_h, samples,
               mode ? "FSR 1" : "native");
        fprintf(stderr, "settings: scene_scale=%d scene_target=%dx%d\n", scene_scale_percent, w, h);
#ifdef __SWITCH__
        fprintf(stderr, "Switch scene: %dx%d -> %dx%d, samples=%d, linear upscale\n", w, h,
                output_w, output_h, samples);
#endif
    }
    glBindFramebuffer(GL_FRAMEBUFFER, scene_fbo);
#ifdef MOON_PC_VULKAN
    if (moon_vk_render_active())
        moon_vk_scene_begin(!scene_frame_has_content);
#endif
    glDisable(GL_SCISSOR_TEST);
    glEnable(GL_MULTISAMPLE);
    glViewport(0, 0, w, h);
    glClearColor(0, 0, 0, 1);
    /* A prior transparent draw may leave writes disabled; glClear respects it. */
    glDepthMask(GL_TRUE);
    glClearDepth(GL_DEPTH_FAR);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
    fb_w = w;
    fb_h = h;
    layout_view();
    scene_active = 1;
}

void video_set_speed_lab(int on)
{
    speed_lab = on != 0;
}

void video_set_speed_post(int blur, int amount, int vignette)
{
    speed_blur = blur != 0;
    speed_blur_amount = amount < 0 ? 0 : amount > 100 ? 100 : amount;
    speed_vignette = vignette != 0;
#if defined(__SWITCH__) || defined(__ANDROID__)
    if ((speed_blur || speed_vignette) && !speed_post_warned) {
        speed_post_warned = 1;
        fprintf(stderr, "speed: radial blur and vignette unavailable on this platform; "
                        "FOV, camera and audio remain\n");
    }
#endif
}

void video_set_speed_level(float level)
{
    speed_level = level < 0.f ? 0.f : level > 1.f ? 1.f : level;
}

#if !defined(__SWITCH__) && !defined(__ANDROID__)
static const char *vs_speed_post =
    "#version 330 core\n"
    "layout(location=0) in vec2 pos; layout(location=1) in vec2 uv; out vec2 v_uv;\n"
    "void main(){v_uv=uv;gl_Position=vec4(pos,0,1);}\n";
static const char *fs_speed_post =
    "#version 330 core\n"
    "uniform sampler2D tex; uniform float blur; uniform float vignette;\n"
    "in vec2 v_uv; out vec4 o;\n"
    "void main(){vec2 uv=clamp(v_uv,0.,1.);vec4 c=texture(tex,uv);\n"
    " if(blur>0.0001){vec2 d=uv-vec2(.5);vec3 sum=vec3(0);float wsum=0.;\n"
    "  for(int i=0;i<6;i++){float t=float(i)/5.;float w=1.-t;sum+=texture(tex,clamp(uv-d*blur*t,0.,1.)).rgb*w;wsum+=w;}\n"
    "  c.rgb=sum/wsum;}\n"
    " if(vignette>0.001){float d=length(uv-.5);float v=smoothstep(.35,.80,d);c.rgb*=1.-v*.55*vignette;}\n"
    " o=c;}\n";
static GLuint speed_post_apply(GLuint source, int w, int h)
{
    if (!speed_program) {
        speed_program = gl_program(vs_speed_post, fs_speed_post);
        if (!speed_program) {
            if (!speed_post_warned) {
                speed_post_warned = 1;
                fprintf(stderr, "speed: post shader unavailable; blur/vignette off\n");
            }
            speed_blur = speed_vignette = 0;
            return 0;
        }
        glGenFramebuffers(1, &speed_fbo);
        glGenTextures(1, &speed_tex);
        glGenVertexArrays(1, &speed_vao);
        glGenBuffers(1, &speed_vbo);
        static const float verts[] = {-1, -1, 0, 0, 1, -1, 1, 0,
                                      -1,  1, 0, 1, 1,  1, 1, 1};
        glBindVertexArray(speed_vao);
        glBindBuffer(GL_ARRAY_BUFFER, speed_vbo);
        glBufferData(GL_ARRAY_BUFFER, sizeof verts, verts, GL_STATIC_DRAW);
        glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float), (void *)0);
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(float),
                              (void *)(2 * sizeof(float)));
        glEnableVertexAttribArray(0);
        glEnableVertexAttribArray(1);
    }
    if (w != speed_tex_w || h != speed_tex_h) {
        glBindTexture(GL_TEXTURE_2D, speed_tex);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glBindFramebuffer(GL_FRAMEBUFFER, speed_fbo);
        glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, speed_tex, 0);
        if (glCheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            glBindFramebuffer(GL_FRAMEBUFFER, fbo);
            speed_blur = speed_vignette = 0;
            return 0;
        }
        speed_tex_w = w;
        speed_tex_h = h;
    }
    glBindFramebuffer(GL_FRAMEBUFFER, speed_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, speed_tex, 0);
    glViewport(0, 0, w, h);
    glDisable(GL_SCISSOR_TEST);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_BLEND);
    /* The scene leaves face culling on; the full-screen strip has one
       triangle per winding, so culling would leave a diagonal half-frame. */
    glDisable(GL_CULL_FACE);
    glDisable(GL_STENCIL_TEST);
    glUseProgram(speed_program);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, source);
    glUniform1i(glGetUniformLocation(speed_program, "tex"), 0);
    glUniform1f(glGetUniformLocation(speed_program, "blur"),
                !speed_lab && speed_blur ? (float)speed_blur_amount / 100.f * .08f * speed_level
                                         : 0.f);
    glUniform1f(glGetUniformLocation(speed_program, "vignette"),
                !speed_lab && speed_vignette ? speed_level : 0.f);
    glBindVertexArray(speed_vao);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    return speed_tex;
}
#endif

void video_end_scene(void)
{
    if (!scene_active)
        return;
    video_flush2d();
    glDisable(GL_SCISSOR_TEST);
    if (!scene_direct) {
        glBindFramebuffer(GL_DRAW_FRAMEBUFFER, scene_resolve);
        glFramebufferTexture2D(GL_DRAW_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, scene_tex,
                               0);
        glBindFramebuffer(GL_READ_FRAMEBUFFER, scene_fbo);
        glBlitFramebuffer(0, 0, scene_w, scene_h, 0, 0, scene_w, scene_h, GL_COLOR_BUFFER_BIT,
                          GL_NEAREST);
    }
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    GLuint resolved = scene_tex;
    moon_vk_gpu_mark("post");
#if !defined(__SWITCH__) && !defined(MOON_SWITCH_RENDER_TEST) && !defined(__ANDROID__)
    if(daylight_post.allocated_hdr)resolved=daylight_post_resolve(scene_tex,scene_fbo,scene_w,scene_h);
    if(scene_antialiasing==4)resolved=edge_aa_resolve(resolved,scene_w,scene_h);
#endif
#if !defined(__SWITCH__) && !defined(__ANDROID__)
    if (!speed_lab && (speed_blur || speed_vignette) && speed_level > 0.0001f) {
        GLuint posted = speed_post_apply(resolved, scene_w, scene_h);
        if (posted)
            resolved = posted;
    }
#endif
    moon_vk_gpu_mark("post_end");
    int source_w = scene_w, source_h = scene_h;
#if !defined(__SWITCH__) && !defined(MOON_SWITCH_RENDER_TEST)
    if (scene_upscale && (scene_w < output_w || scene_h < output_h)) {
        GLuint reconstructed = fsr_resolve(resolved, scene_w, scene_h, output_w, output_h);
        if (reconstructed) {
            resolved = reconstructed;
            source_w = output_w;
            source_h = output_h;
        }
    }
#endif
    /* The speed pass returns its own FBO. Blit from that attachment
       directly instead of re-attaching its colour texture to the resolve
       FBO: the texture is never both a draw attachment and the blit source
       on a second FBO, and the handoff has an explicit barrier. */
    GLuint read_fbo = scene_resolve;
    int speed_source = 0;
#if !defined(__SWITCH__) && !defined(__ANDROID__)
    if (!speed_lab && (speed_blur || speed_vignette) && speed_level > 0.0001f &&
        resolved == speed_tex) {
        if (moon_glMemoryBarrier)
            moon_glMemoryBarrier(GL_TEXTURE_FETCH_BARRIER_BIT | GL_FRAMEBUFFER_BARRIER_BIT);
        glFlush();
        read_fbo = speed_fbo;
        speed_source = 1;
    }
#endif
    if (getenv("MOON_SPEED_TRACE") && speed_level > 0.0001f && speed_trace_frames++ % 60 == 0)
        fprintf(stderr,
                "speed handoff: function=video_end_scene scene=%dx%d speed_tex=%dx%d "
                "output=%dx%d source=%s pass_ended=1 read_fbo=%s\n",
                scene_w, scene_h, speed_tex_w, speed_tex_h, output_w, output_h,
                speed_source ? "speed_tex" : resolved == scene_tex ? "scene_tex" : "resolved",
                speed_source ? "speed_fbo" : "scene_resolve");
    glBindFramebuffer(GL_READ_FRAMEBUFFER, read_fbo);
    if (!speed_source)
        glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, resolved, 0);
    glBindFramebuffer(GL_DRAW_FRAMEBUFFER, fbo);
    glBlitFramebuffer(0, 0, source_w, source_h, 0, 0, output_w, output_h, GL_COLOR_BUFFER_BIT,
                      GL_LINEAR);
    fb_w = output_w;
    fb_h = output_h;
    scene_active = 0;
#if !defined(__SWITCH__) && !defined(MOON_SWITCH_RENDER_TEST) && !defined(__ANDROID__)
    /* A menu without a solar scene must not reuse the previous race camera. */
    daylight_post.solar[2] = 0;
    daylight_post.world.valid=0;
#endif
    scene_frame_has_content = 1;
    layout_view();
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
}

void video_ui_quality(int filter, float sharpness)
{
    video_flush2d();
    ui_filter = filter < 0 ? 0 : filter > 2 ? 2 : filter;
    text_sharpness = fminf(1, fmaxf(0, sharpness));
}

plat_texture *plat_texture_create(int w, int h, const uint8_t *rgba)
{
    plat_texture *t = calloc(1, sizeof *t);
    if (!t)
        return NULL;
    /* UI is sampled once at drawable resolution. Never run EASU/RCAS on
       glyph atlases, transparency or frame slices. */
    glGenTextures(1, &t->id);
    glBindTexture(GL_TEXTURE_2D, t->id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    t->w = w;
    t->h = h;
    return t;
}

plat_texture *video_grab(plat_texture *t, float x, float y, float w, float h)
{
    video_flush2d();
    int vx, vy, vw, vh;
    video_viewport(x, y, w, h, &vx, &vy, &vw, &vh);
    if (vw <= 0 || vh <= 0)
        return t;
    if (!t) {
        t = calloc(1, sizeof *t);
        if (!t)
            return NULL;
        glGenTextures(1, &t->id);
    }
    glBindTexture(GL_TEXTURE_2D, t->id);
    if (t->w != vw || t->h != vh) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, vw, vh, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        t->w = vw;
        t->h = vh;
    }
    t->screen_capture = x <= 0 && x + w >= view_w;
    glCopyTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, vx, vy, vw, vh);
    return t;
}

uint8_t *video_grab_pixels(const plat_texture *t, int *w, int *h, int *screen)
{
    if (!t || t->w < 1 || t->h < 1)
        return NULL;
    uint8_t *px = malloc((size_t)t->w * t->h * 4);
    if (!px)
        return NULL;
    video_flush2d();
    GLint read = 0;
    GLuint f = 0;
    glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &read);
    glGenFramebuffers(1, &f);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, f);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->id, 0);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, t->w, t->h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    glBindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)read);
    glDeleteFramebuffers(1, &f);
    *w = t->w, *h = t->h, *screen = t->screen_capture;
    return px;
}

plat_texture *video_grab_restore(int w, int h, const uint8_t *rgba, int screen)
{
    plat_texture *t = plat_texture_create(w, h, rgba);
    if (t)
        t->screen_capture = screen;
    return t;
}

void plat_texture_update(plat_texture *t, const uint8_t *rgba)
{
    if (!t || !rgba)
        return;
    if (batch_tex == t->id)
        video_flush2d();
    glBindTexture(GL_TEXTURE_2D, t->id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, t->w, t->h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
}

void plat_texture_destroy(plat_texture *t)
{
    if (!t)
        return;
    if (batch_tex == t->id)
        video_flush2d();
    glDeleteTextures(1, &t->id);
    free(t);
}

void plat_draw_quad4(const plat_texture *t, float x, float y, float w, float h, float u0, float v0,
                     float u1, float v1, const uint8_t c[4][4])
{
    /* 002182E0 +0xA4..0xF0 draws the retained framebuffer in its own
       dimensions. A capture includes the wide viewport; map every scaled
       piece in that space, not only quads exactly spanning 0..view_w.
       GL adapter A: this does not certify the original GS rasterization. */
    if (t && t->screen_capture && side_margin > 0) {
        float ratio = (view_w + 2 * side_margin) / view_w;
        x = view_w * .5f + (x - view_w * .5f) * ratio;
        w *= ratio;
    }
    const float px[4] = {x, x + w, x, x + w}, py[4] = {y, y, y + h, y + h};
    const float tu[4] = {u0, u1, u0, u1}, tv[4] = {v0, v0, v1, v1};
    quad(t ? t->id : 0, 0, px, py, tu, tv, c);
}

void plat_draw_quad(const plat_texture *t, float x, float y, float w, float h, float u0, float v0,
                    float u1, float v1, const uint8_t c[4])
{
    uint8_t cc[4][4];
    for (int i = 0; i < 4; i++)
        memcpy(cc[i], c, 4);
    plat_draw_quad4(t, x, y, w, h, u0, v0, u1, v1, cc);
}

void plat_draw_solid_quad(const float xy[4][2], const uint8_t c[4])
{
    float x[4], y[4];
    const float uv[4] = {0, 0, 0, 0};
    uint8_t colors[4][4];
    for (int i = 0; i < 4; i++) {
        x[i] = xy[i][0];
        y[i] = xy[i][1];
        memcpy(colors[i], c, 4);
    }
    quad(0, 0, x, y, uv, uv, colors);
}

void plat_draw_band(const float (*pts)[2], int n, float w0, float w1, const uint8_t rgba[4])
{
    enum { BAND_MAX = 64 };
    vertex2d verts[BAND_MAX * 2];
    float half, lx, ly;
    if (!pts || n < 2 || n > BAND_MAX)
        return;
    video_flush2d();
    for (int i = 0; i < n; i++) {
        float tx = 0.f, ty = 0.f, tl, nx, ny, scale = 1.f;
        if (i > 0) {
            float dx = pts[i][0] - pts[i - 1][0], dy = pts[i][1] - pts[i - 1][1];
            float dl = sqrtf(dx * dx + dy * dy);
            if (dl > .0001f) {
                tx += dx / dl;
                ty += dy / dl;
            }
        }
        if (i < n - 1) {
            float dx = pts[i + 1][0] - pts[i][0], dy = pts[i + 1][1] - pts[i][1];
            float dl = sqrtf(dx * dx + dy * dy);
            if (dl > .0001f) {
                tx += dx / dl;
                ty += dy / dl;
            }
        }
        tl = sqrtf(tx * tx + ty * ty);
        if (tl < .0001f) {
            tx = 1.f;
            ty = 0.f;
        } else {
            tx /= tl;
            ty /= tl;
        }
        nx = -ty;
        ny = tx;
        if (i > 0 && i < n - 1) {
            float dx = pts[i + 1][0] - pts[i - 1][0];
            float dy = pts[i + 1][1] - pts[i - 1][1];
            float dl = sqrtf(dx * dx + dy * dy);
            if (dl > .0001f) {
                float c = (dx / dl) * tx + (dy / dl) * ty;
                if (c > .0001f) {
                    scale = 1.f / c;
                    if (scale > 2.f)
                        scale = 2.f; /* miter clamp: 2x width */
                }
            }
        }
        half = (w0 + (w1 - w0) * (float)i / (float)(n - 1)) * .5f * scale;
        lx = nx * half;
        ly = ny * half;
        verts[i * 2] = (vertex2d){pts[i][0] + lx + side_margin, pts[i][1] + ly, 0.f, 0.f,
                                  {rgba[0], rgba[1], rgba[2], rgba[3]}};
        verts[i * 2 + 1] = (vertex2d){pts[i][0] - lx + side_margin, pts[i][1] - ly, 0.f, 0.f,
                                      {rgba[0], rgba[1], rgba[2], rgba[3]}};
    }
    glUseProgram(program2d);
    glUniform2f(u_view2d, view_w + 2 * side_margin, view_h);
    glUniform1i(u_tex2d, 0);
    glUniform1i(u_kind2d, 0);
    glUniform1i(u_filter2d, ui_filter);
    glUniform1f(u_text2d, text_sharpness);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, white_tex);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
    glEnable(GL_BLEND);
    glBlendEquationSeparate(GL_FUNC_ADD, GL_FUNC_ADD);
    glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    if (ui_panel_on) {
        glViewport(ui_panel_x, ui_panel_y, ui_panel_w, ui_panel_h);
        int x = ui_panel_x, y = ui_panel_y, w = ui_panel_w, h = ui_panel_h;
        if (ui_clip_on) {
            int right = x + w, bottom = y + h;
            if (ui_clip_x > x)
                x = ui_clip_x;
            if (ui_clip_y > y)
                y = ui_clip_y;
            if (ui_clip_x + ui_clip_w < right)
                right = ui_clip_x + ui_clip_w;
            if (ui_clip_y + ui_clip_h < bottom)
                bottom = ui_clip_y + ui_clip_h;
            w = right > x ? right - x : 0;
            h = bottom > y ? bottom - y : 0;
        }
        glEnable(GL_SCISSOR_TEST);
        glScissor(x, y, w, h);
    } else
        glViewport((GLint)content_x, (GLint)off_y, (GLsizei)(content_width + .5f),
                   (GLsizei)(view_h * scale_y + .5f));
    glBindVertexArray(vao2d);
    glBindBuffer(GL_ARRAY_BUFFER, vbo2d);
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(n * 2 * sizeof(vertex2d)), verts);
    glDrawArrays(GL_TRIANGLE_STRIP, 0, n * 2);
    if (profile_frames) {
        profile_draws++;
        profile_quads += n - 1;
    }
    moon_vk_gpu_mark("ui_end");
}

void plat_draw_quad_blend(const plat_texture *t, float x, float y, float w, float h, float u0,
                          float v0, float u1, float v1, const uint8_t color[4], float factor)
{
    video_flush2d();
    batch_fixed_alpha = fminf(1, fmaxf(0, factor));
    plat_draw_quad(t, x, y, w, h, u0, v0, u1, v1, color);
    video_flush2d();
    batch_fixed_alpha = -1;
}

void plat_draw_glyph(const plat_texture *t, float x, float y, float w, float h, float baseline,
                     float shear, float u0, float v0, float u1, float v1, const uint8_t c[4])
{
    float px[4], py[4];
    const float tu[4] = {u0, u1, u0, u1}, tv[4] = {v0, v0, v1, v1};
    uint8_t cc[4][4];
    for (int i = 0; i < 4; i++) {
        py[i] = y + (i / 2) * h;
        px[i] = x + (i % 2) * w + shear * (py[i] - baseline);
        memcpy(cc[i], c, 4);
    }
    quad(t ? t->id : 0, 1, px, py, tu, tv, cc);
}

void plat_draw_rotated(const plat_texture *t, float x, float y, float w, float h, float cx,
                       float cy, float degrees, const uint8_t c[4])
{
    float a = degrees * 0.01745329252f, sn = sinf(a), cs = cosf(a), px[4], py[4];
    const float tu[4] = {0, 1, 0, 1}, tv[4] = {0, 0, 1, 1};
    uint8_t cc[4][4];
    for (int i = 0; i < 4; i++) {
        float xx = x + (i % 2) * w - cx, yy = y + (i / 2) * h - cy;
        px[i] = cx + cs * xx - sn * yy;
        py[i] = cy + sn * xx + cs * yy;
        memcpy(cc[i], c, 4);
    }
    quad(t ? t->id : 0, 0, px, py, tu, tv, cc);
}

void plat_draw_rotated_uv(const plat_texture *t, float x, float y, float w, float h, float cx,
                       float cy, float degrees, float u0, float v0, float u1, float v1, const uint8_t c[4])
{
    float a = degrees * 0.01745329252f, sn = sinf(a), cs = cosf(a), px[4], py[4];
    const float tu[4] = {u0, u1, u0, u1}, tv[4] = {v0, v0, v1, v1};
    uint8_t cc[4][4];
    for (int i = 0; i < 4; i++) {
        float xx = x + (i % 2) * w - cx, yy = y + (i / 2) * h - cy;
        px[i] = cx + cs * xx - sn * yy;
        py[i] = cy + sn * xx + cs * yy;
        memcpy(cc[i], c, 4);
    }
    quad(t ? t->id : 0, 1, px, py, tu, tv, cc);
}

/* ---- for the 3D renderer ---- */

GLuint video_texture_id(const plat_texture *t)
{
    return t ? t->id : 0;
}

#ifndef __SWITCH__
int video_window_to_ui(int x, int y, float *u, float *v)
{
    int ww, wh;
    SDL_GetWindowSize(plat_sdl_window(), &ww, &wh);
    if (ww <= 0 || wh <= 0 || scale_x <= 0 || scale_y <= 0) return 0;
    *u = (x * (float)fb_w / ww - off_x) / scale_x;
    *v = (y * (float)fb_h / wh - off_y) / scale_y;
    return *u >= 0 && *v >= 0 && *u < view_w && *v < view_h;
}

int video_ui_to_window(float u, float v, int *x, int *y)
{
    int ww, wh;
    SDL_GetWindowSize(plat_sdl_window(), &ww, &wh);
    if (!x || !y || ww <= 0 || wh <= 0 || fb_w <= 0 || fb_h <= 0) return 0;
    *x = (int)((u * scale_x + off_x) * (float)ww / fb_w + .5f);
    *y = (int)((v * scale_y + off_y) * (float)wh / fb_h + .5f);
    return 1;
}
#endif

void video_viewport(float x, float y, float w, float h, int *vx, int *vy, int *vw, int *vh)
{
    *vx = (int)floorf(off_x + x * scale_x + .5f);
    *vy = (int)floorf(off_y + (view_h - y - h) * scale_y + .5f);
    *vw = (int)floorf(w * scale_x + .5f);
    *vh = (int)floorf(h * scale_y + .5f);
    /* Only the actual full-screen viewport uses the content bounds.
       ModelFace (00217058 projection, 004A59B8) can grow its frustum
       beyond the screen: clamping only X compresses the model's width. */
    if (x == 0 && w == view_w) {
        *vx = (int)(content_x + .5f);
        *vw = (int)(content_width + .5f);
    }
}

void video_ui_panel(float y, float h)
{
    video_flush2d();
    ui_clip_on = 0;
    if (h > 0) {
        video_viewport(0, y, 640, h, &ui_panel_x, &ui_panel_y, &ui_panel_w, &ui_panel_h);
        ui_panel_on = 1;
    } else {
        ui_panel_on = 0;
        glDisable(GL_SCISSOR_TEST);
    }
    layout_view();
}

plat_texture *video_capture_frame(plat_texture *t)
{
    return frame_presented ? video_grab(t, 0, 0, view_w, view_h) : t;
}

float video_view_height(void)
{
    return view_h;
}
