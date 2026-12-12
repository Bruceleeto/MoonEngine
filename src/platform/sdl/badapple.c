/* Dev-only car pixel screen. Cars are placed on a fixed grid; each cell is one
   bit from the in-memory test pattern, and the bit picks the view's colour
   multiplier. No files, no save, no menu. */
#include "badapple.h"

#include "car_model.h"
#include "model.h"
#include "platform/platform.h"
#include "render3d.h"
#include "video_gl.h"
#include "vol.h"
#include "mod_manifest.h"

#include <float.h>
#include <math.h>
#include <SDL.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bapple_capture_fn capture_png;
static bapple_hint_fn hint_draw;
static void *hint_draw_user;
static bapple_audio_start_fn egg_audio_start;
static bapple_audio_clock_fn egg_audio_clock;
static bapple_audio_ended_fn egg_audio_ended;
static void *egg_audio_user;
static double egg_audio_offset;
static int egg_audio_on, egg_escaped;

void badapple_audio_clock(bapple_audio_start_fn start, bapple_audio_clock_fn clock,
                          bapple_audio_ended_fn ended, void *user, double start_offset)
{
    egg_audio_start = start;
    egg_audio_clock = clock;
    egg_audio_ended = ended;
    egg_audio_user = user;
    egg_audio_offset = start_offset > 0 ? start_offset : 0;
    egg_audio_on = start != NULL && clock != NULL;
}
void badapple_audio_clock_off(void)
{
    egg_audio_on = 0;
    egg_audio_start = NULL;
    egg_audio_clock = NULL;
    egg_audio_ended = NULL;
    egg_audio_user = NULL;
    egg_audio_offset = 0;
}
int badapple_easter_escaped(void) { return egg_escaped; }

extern const unsigned char moon_badapple_pack[];
extern const unsigned long moon_badapple_pack_len;

void badapple_set_capture(bapple_capture_fn fn)
{
    capture_png = fn;
}

void badapple_set_hint_hook(bapple_hint_fn fn, void *user)
{
    hint_draw = fn;
    hint_draw_user = user;
}

static uint16_t pack_u16(const uint8_t *p)
{
    return (uint16_t)(p[0] | (uint16_t)p[1] << 8);
}
static uint32_t pack_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static int pack_validate(uint8_t *file, size_t size, bapple_pack *pack)
{
    if (!file || size < 16) {
        fprintf(stderr, "bapple: pack refused: shorter than the 16-byte header\n");
        return 0;
    }
    if (!(file[0] == 'B' && file[1] == 'A' && file[2] == 'P' && file[3] == 'P')) {
        fprintf(stderr, "bapple: pack refused: magic mismatch\n");
        return 0;
    }
    unsigned version = pack_u16(file + 4);
    if (version != 1) {
        fprintf(stderr, "bapple: pack refused: version %u (need 1)\n", version);
        return 0;
    }
    unsigned cols = pack_u16(file + 6), rows = pack_u16(file + 8);
    unsigned fps = pack_u16(file + 10), frames = pack_u32(file + 12);
    if (!cols || !rows) {
        fprintf(stderr, "bapple: pack refused: grid is %ux%u\n", cols, rows);
        return 0;
    }
    if (cols > 256 || rows > 256) {
        fprintf(stderr, "bapple: pack refused: grid %ux%u exceeds the 256x256 car-wall limit\n",
                cols, rows);
        return 0;
    }
    if (!fps) {
        fprintf(stderr, "bapple: pack refused: fps=0\n");
        return 0;
    }
    if (!frames) {
        fprintf(stderr, "bapple: pack refused: frame count=0\n");
        return 0;
    }
    uint64_t frame_bytes = ((uint64_t)cols * rows + 7) / 8;
    uint64_t expected = 16 + (uint64_t)frames * frame_bytes;
    if (expected != (uint64_t)size) {
        fprintf(stderr,
                "bapple: pack refused: size %zu != expected %llu (cols=%u rows=%u frames=%u "
                "frame_bytes=%llu)\n",
                size, (unsigned long long)expected, cols, rows, frames,
                (unsigned long long)frame_bytes);
        return 0;
    }
    pack->cols = cols;
    pack->rows = rows;
    pack->fps = fps;
    pack->frames = frames;
    pack->bytes = size;
    pack->frame_bytes = (size_t)frame_bytes;
    pack->file = file;
    pack->owned = 0;
    return 1;
}

int bapple_pack_open(const char *path, bapple_pack *pack)
{
    if (!path || !*path || !pack)
        return 0;
    memset(pack, 0, sizeof *pack);
    FILE *f = fopen(path, "rb");
    if (!f) {
        fprintf(stderr, "bapple: pack refused: cannot open '%s'\n", path);
        return 0;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fprintf(stderr, "bapple: pack refused: cannot seek '%s'\n", path);
        fclose(f);
        return 0;
    }
    long end = ftell(f);
    if (end < 16) {
        fprintf(stderr, "bapple: pack refused: file is shorter than the 16-byte header\n");
        fclose(f);
        return 0;
    }
    rewind(f);
    uint8_t *file = malloc((size_t)end);
    if (!file || fread(file, 1, (size_t)end, f) != (size_t)end) {
        fprintf(stderr, "bapple: pack refused: cannot read '%s'\n", path);
        free(file);
        fclose(f);
        return 0;
    }
    fclose(f);
    if (!pack_validate(file, (size_t)end, pack)) {
        free(file);
        return 0;
    }
    pack->owned = 1;
    return 1;
}

int bapple_pack_open_memory(const uint8_t *data, size_t size, bapple_pack *pack)
{
    if (!data || !pack || size < 16)
        return 0;
    memset(pack, 0, sizeof *pack);
    return pack_validate((uint8_t *)data, size, pack);
}

void bapple_pack_close(bapple_pack *pack)
{
    if (!pack)
        return;
    if (pack->owned)
        free(pack->file);
    memset(pack, 0, sizeof *pack);
}

static int pack_readable(const char *path)
{
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (!f)
        return 0;
    fclose(f);
    return 1;
}

int badapple_content_available(void)
{
    if (moon_badapple_pack_len > 0)
        return 1;
    char mods[1400], path[1500];
    if (moon_mods_dir(mods, sizeof mods)) {
        snprintf(path, sizeof path, "%s/badapple.bpack", mods);
        if (pack_readable(path))
            return 1;
    }
    char *base = SDL_GetBasePath();
    if (base) {
        size_t n = strlen(base);
        int sep = n && (base[n - 1] == '/' || base[n - 1] == '\\');
        snprintf(path, sizeof path, "%s%sbadapple.bpack", base, sep ? "" : "/");
        SDL_free(base);
        if (pack_readable(path))
            return 1;
    }
    return 0;
}

/* 1 embedded build content, else mods, else beside the exe; explicit path wins. */
static int pack_resolve(const char *explicit_path, bapple_pack *pack)
{
    if (explicit_path && *explicit_path) {
        if (!bapple_pack_open(explicit_path, pack))
            return 0;
        snprintf(pack->source, sizeof pack->source, "%s", explicit_path);
        fprintf(stderr, "badapple: pack from file \"%s\" (frames=%u cols=%u rows=%u)\n",
                explicit_path, pack->frames, pack->cols, pack->rows);
        return 1;
    }
    if (moon_badapple_pack_len > 0) {
        if (!bapple_pack_open_memory(moon_badapple_pack, (size_t)moon_badapple_pack_len, pack))
            return 0;
        snprintf(pack->source, sizeof pack->source, "%s", "<build>");
        fprintf(stderr, "badapple: pack from build (frames=%u cols=%u rows=%u)\n", pack->frames,
                pack->cols, pack->rows);
        return 1;
    }
    char mods[1400], path[1500];
    if (moon_mods_dir(mods, sizeof mods)) {
        snprintf(path, sizeof path, "%s/badapple.bpack", mods);
        if (pack_readable(path)) {
            if (!bapple_pack_open(path, pack))
                return 0;
            snprintf(pack->source, sizeof pack->source, "%s", path);
            fprintf(stderr, "badapple: pack from mods (frames=%u cols=%u rows=%u)\n",
                    pack->frames, pack->cols, pack->rows);
            return 1;
        }
    }
    char *base = SDL_GetBasePath();
    if (base) {
        size_t n = strlen(base);
        int sep = n && (base[n - 1] == '/' || base[n - 1] == '\\');
        snprintf(path, sizeof path, "%s%sbadapple.bpack", base, sep ? "" : "/");
        SDL_free(base);
        if (pack_readable(path)) {
            if (!bapple_pack_open(path, pack))
                return 0;
            snprintf(pack->source, sizeof pack->source, "%s", path);
            fprintf(stderr, "badapple: pack beside the exe (frames=%u cols=%u rows=%u)\n",
                    pack->frames, pack->cols, pack->rows);
            return 1;
        }
    }
    return 0;
}

/* The converter publishes no gt4_model bounds helper, so measure the body's
   triangle box here; pitch is the long horizontal axis times 1.05. */
static int car_bounds(const gt4_model *m, float centre[3], float *length, float *x_ext,
                      float *z_ext)
{
    if (!m || !m->triangles || m->count <= 0)
        return 0;
    float lo[3] = {FLT_MAX, FLT_MAX, FLT_MAX}, hi[3] = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
    for (int i = 0; i < m->count; i++)
        for (int v = 0; v < 3; v++) {
            const float *p = m->triangles[i].v[v].p;
            for (int k = 0; k < 3; k++) {
                if (p[k] < lo[k])
                    lo[k] = p[k];
                if (p[k] > hi[k])
                    hi[k] = p[k];
            }
        }
    if (hi[0] < lo[0] || hi[1] < lo[1] || hi[2] < lo[2])
        return 0;
    for (int k = 0; k < 3; k++)
        centre[k] = (lo[k] + hi[k]) * .5f;
    *x_ext = hi[0] - lo[0];
    *z_ext = hi[2] - lo[2];
    *length = fmaxf(*x_ext, *z_ext);
    return 1;
}

/* One 1x1 m white quad on y=0: the cell tile under each car. The renderer
   uploads it once; the model itself does not need to outlive r3d_mesh_create. */
static void build_tile_model(gt4_model *model, gt4_triangle tris[2])
{
    static const float p[4][3] = {
        {-.5f, 0.f, -.5f}, {.5f, 0.f, -.5f}, {.5f, 0.f, .5f}, {-.5f, 0.f, .5f}};
    static const int idx[2][3] = {{0, 2, 1}, {0, 3, 2}};
    memset(model, 0, sizeof *model);
    memset(tris, 0, 2 * sizeof *tris);
    for (int i = 0; i < 2; i++) {
        for (int j = 0; j < 3; j++) {
            gt4_vertex *v = &tris[i].v[j];
            const float *q = p[idx[i][j]];
            v->p[0] = q[0];
            v->p[1] = q[1];
            v->p[2] = q[2];
            v->normal[0] = 0.f;
            v->normal[1] = 1.f;
            v->normal[2] = 0.f;
            v->uv[0] = v->uv[1] = 0.f;
            v->rgb[0] = v->rgb[1] = v->rgb[2] = 1.f;
            v->alpha = 1.f;
        }
        tris[i].texture = 0;
        tris[i].state.color_mask = 0; /* 0 = write every channel */
        tris[i].state.depth_write = 1;
        tris[i].state.depth_test = 1;
        tris[i].state.depth_func = 2; /* strict less: the tile is the ground */
        tris[i].state.cull = 0;
    }
    model->triangles = tris;
    model->count = 2;
    model->ntextures = 0;
}

static void draw_grid(r3d_mesh *mesh, r3d_mesh *tile_mesh, const r3d_view *base, int cols, int rows,
                      int pattern, const uint8_t *bits, float col_pitch, float row_pitch,
                      const float centre[3], const float rot[9], float view_w, float view_h,
                      float scale)
{
    r3d_begin(0, 0, view_w, view_h, NULL);
    for (int row = 0; row < rows; row++) {
        for (int col = 0; col < cols; col++) {
            int bit;
            if (bits) {
                size_t cell = (size_t)row * (size_t)cols + (size_t)col;
                bit = (bits[cell >> 3] >> (cell & 7)) & 1;
            } else
                bit = pattern == 1 ? 1 : pattern == 2 ? 0 : ((col + row) & 1);
            float x = ((float)col - (float)(cols - 1) * .5f) * col_pitch;
            float z = ((float)row - (float)(rows - 1) * .5f) * row_pitch;
            r3d_view view = *base;
            view.pos[0] = x - (rot[0] * centre[0] + rot[1] * centre[1] + rot[2] * centre[2]);
            view.pos[1] = -(rot[3] * centre[0] + rot[4] * centre[1] + rot[5] * centre[2]);
            view.pos[2] = z - (rot[6] * centre[0] + rot[7] * centre[1] + rot[8] * centre[2]);
            /* render3d applies color_mul on its authored-colour branch
               (u_colorop == 1), so this must be 1 to make the bit visible. */
            view.authored_color = 1;
            /* The dark parts of the video ARE the black cars: a 0 bit draws a black
               car on the white ground; a 1 bit is white and the car vanishes into it. */
            view.color_mul[0] = view.color_mul[1] = view.color_mul[2] = bit ? 1.f : 0.f;
            view.color_add[0] = view.color_add[1] = view.color_add[2] = 0.f;
            if (tile_mesh) {
                r3d_view tile = *base;
                tile.rot[0] = col_pitch;
                tile.rot[1] = tile.rot[2] = 0.f;
                tile.rot[3] = tile.rot[5] = 0.f;
                tile.rot[4] = 1.f;
                tile.rot[6] = tile.rot[7] = 0.f;
                tile.rot[8] = row_pitch;
                tile.pos[0] = x;
                tile.pos[1] = -.02f;
                tile.pos[2] = z;
                tile.authored_color = view.authored_color;
                /* the ground is always white: it is the paper the black cars are drawn on */
                tile.color_mul[0] = tile.color_mul[1] = tile.color_mul[2] = 1.f;
                memcpy(tile.color_add, view.color_add, sizeof tile.color_add);
                r3d_draw(tile_mesh, &tile);
            }
            /* `scale` shrinks the black between the cars: each one is drawn larger than its
               own footprint, so a neighbour's rounded edge lands on a neighbour instead of
               on the ground. 1.0 = the car's real size. */
            if (scale != 1.f)
                for (int i = 0; i < 9; i++)
                    view.rot[i] *= scale;
            r3d_draw(mesh, &view);
        }
    }
    r3d_end();
}

int badapple_easter_play(const char *disc, const char *pack_path)
{
    return badapple_run(disc, 0, 0, "ford_gt_no_stripe_05", NULL, pack_path, -1, 0.0, 0, 1, 1.0,
                        NULL, 0.0, 1);
}

int badapple_run(const char *disc, int cols, int rows, const char *code, const char *pattern,
                 const char *pack_path, int freeze_frame, double gap, int stretch_fit, int tiles_on,
                 double scale_arg, const char *shot, double shot_delay, int exit_on_escape)
{
    const float cell_scale = (float)(scale_arg > 0.05 ? scale_arg : 1.0);
    bapple_pack pack = {0};
    int have_pack = 0;
    int explicit_pack = pack_path && *pack_path;
    int want_pack = explicit_pack || exit_on_escape;
    if (want_pack) {
        if (!pack_resolve(pack_path, &pack))
            return 1;
        have_pack = 1;
        if (cols > 0 && rows > 0 &&
            ((unsigned)cols != pack.cols || (unsigned)rows != pack.rows))
            fprintf(stderr, "bapple: pack grid %ux%u wins over --bapple %dx%d\n", pack.cols,
                    pack.rows, cols, rows);
        cols = (int)pack.cols;
        rows = (int)pack.rows;
        if (freeze_frame >= 0 && (unsigned)freeze_frame >= pack.frames) {
            fprintf(stderr, "bapple: freeze frame %d out of range (frames=%u)\n", freeze_frame,
                    pack.frames);
            bapple_pack_close(&pack);
            return 1;
        }
    } else {
        if (freeze_frame >= 0) {
            fprintf(stderr, "bapple: --bapple-freeze requires --bapple-play\n");
            return 1;
        }
        if (cols < 1 || cols > 256 || rows < 1 || rows > 256)
            return 1;
    }
    if (!disc || !code || !*code) {
        if (have_pack)
            bapple_pack_close(&pack);
        return 1;
    }

    int pat = 0;
    if (!have_pack) {
        if (pattern && !strcmp(pattern, "allon"))
            pat = 1;
        else if (pattern && !strcmp(pattern, "alloff"))
            pat = 2;
        else if (pattern && strcmp(pattern, "checker")) {
            fprintf(stderr, "bapple: unknown pattern '%s'\n", pattern);
            return 1;
        }
    }

    const char *err = NULL;
    gt4_vol *vol = gt4_vol_open(disc, &err);
    if (!vol) {
        fprintf(stderr, "bapple: cannot open disc: %s\n", err ? err : "");
        if (have_pack)
            bapple_pack_close(&pack);
        return 1;
    }
    car_model_tables *tables = car_model_tables_open(vol);
    if (!tables) {
        fprintf(stderr, "bapple: cannot open car model tables\n");
        gt4_vol_close(vol);
        if (have_pack)
            bapple_pack_close(&pack);
        return 1;
    }
    car_model *cm = car_model_load(vol, tables, code, 0);
    if (!cm || !cm->car) {
        fprintf(stderr, "bapple: cannot load car '%s'\n", code);
        car_model_tables_close(tables);
        gt4_vol_close(vol);
        if (have_pack)
            bapple_pack_close(&pack);
        return 1;
    }
    r3d_mesh *mesh = r3d_mesh_create(cm->car);
    int gpu_ok = mesh && r3d_available();
    r3d_mesh *tile_mesh = NULL;
    if (gpu_ok && tiles_on) {
        gt4_model tile_model;
        gt4_triangle tile_tris[2];
        build_tile_model(&tile_model, tile_tris);
        tile_mesh = r3d_mesh_create(&tile_model);
        if (!tile_mesh) {
            fprintf(stderr, "bapple: cannot create the tile mesh\n");
            gpu_ok = 0;
        }
    }
    if (!gpu_ok) {
        if (!mesh)
            fprintf(stderr, "bapple: cannot create the car mesh\n");
        r3d_mesh_destroy(tile_mesh);
        r3d_mesh_destroy(mesh);
        car_model_free(cm);
        car_model_tables_close(tables);
        gt4_vol_close(vol);
        if (have_pack)
            bapple_pack_close(&pack);
        return 1;
    }

    float centre[3] = {0, 0, 0}, length = 0, x_ext = 0, z_ext = 0;
    int have_bounds = car_bounds(cm->car, centre, &length, &x_ext, &z_ext);
    float col_pitch, row_pitch;
    if (have_bounds && x_ext > 1e-3f && z_ext > 1e-3f) {
        col_pitch = x_ext * (1.f + (float)gap);
        row_pitch = z_ext * (1.f + (float)gap);
    } else {
        col_pitch = row_pitch = 5.f;
        fprintf(stderr, "bapple: no body bounds; using single pitch 5.00\n");
    }
    fprintf(stderr, "bapple: pitch col=%.2f row=%.2f gap=%.2f (x_ext=%.2f z_ext=%.2f)\n",
            col_pitch, row_pitch, gap, x_ext, z_ext);
    fprintf(stderr, "bapple: bounds centre=(%.2f,%.2f,%.2f) length=%.2f\n", centre[0], centre[1],
            centre[2], length);

    float cam_height = fmaxf(20.f, fmaxf(col_pitch, row_pitch) * 4.f);
    float world_w = (float)cols * col_pitch, world_h = (float)rows * row_pitch;
    video_set_fill_window(1);
    int fbw = 0, fbh = 0;
    video_target_size(&fbw, &fbh);
    if (fbw <= 0 || fbh <= 0) {
        fbw = 1600;
        fbh = 900;
    }
    float view_h = 448.f, view_w = view_h * (float)fbw / (float)fbh;
    if (view_w < 320.f)
        view_w = 320.f;
    float projection_x = view_w >= 640.f ? 640.f / view_w : 1.f;
    /* stretch keeps the old per-axis margins; uniform uses one margin for both
       axes so the recommended grid can fill without stretch. */
    float mx = stretch_fit ? .98f : .995f;
    float my = stretch_fit ? .96f : .995f;
    float focal_x = mx * 640.f * cam_height / (world_w * projection_x);
    float focal_y = my * 448.f * cam_height / world_h;
    if (!(focal_x > 1.f))
        focal_x = 1000.f;
    if (!(focal_y > 1.f))
        focal_y = 1000.f;
    float uniform_focal = fminf(focal_x, focal_y);
    fprintf(stderr,
            "bapple: world=%.2fx%.2f focal_x=%.2f focal_y=%.2f fit=%s focal=%.2f "
            "view=%.2fx%.2f cam=%.2f\n",
            world_w, world_h, focal_x, focal_y, stretch_fit ? "stretch" : "uniform",
            stretch_fit ? focal_x : uniform_focal, view_w, view_h, cam_height);

    float car_aspect = (x_ext > 1e-6f && z_ext > 1e-6f) ? x_ext / z_ext : 1.f;
    float screen_aspect = (float)fbw / (float)fbh;
    float world_aspect = world_w / world_h;
    fprintf(stderr, "bapple: aspect world=%.3f screen=%.3f car=%.3f (x_ext/z_ext)\n",
            world_aspect, screen_aspect, car_aspect);
    int rec_rows = rows < 4 ? 4 : rows > 200 ? 200 : rows;
    int rec_cols = (int)ceilf((float)rec_rows * screen_aspect / car_aspect);
    if (rec_cols < 4)
        rec_cols = 4;
    if (rec_cols > 200)
        rec_cols = 200;
    fprintf(stderr, "bapple: recommended grid for a full frame: cols=%d rows=%d\n", rec_cols,
            rec_rows);

    /* Straight down, up = -z, right = +x: local x (width) is the column axis,
       local z (length) is the row axis, so neighbours touch on both. */
    float rot[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};

    r3d_view base = {{1, 0, 0, 0, 1, 0, 0, 0, 1}};
    if (stretch_fit) {
        base.focal = focal_x;
        base.focal_y = focal_y;
    } else {
        base.focal = uniform_focal;
        base.focal_y = 0.f;
    }
    memcpy(base.rot, rot, sizeof rot);
    base.cam[0] = 0.f;
    base.cam[1] = cam_height;
    base.cam[2] = 0.f;
    base.r[0] = 1.f;
    base.r[1] = 0.f;
    base.r[2] = 0.f;
    base.u[0] = 0.f;
    base.u[1] = 0.f;
    base.u[2] = -1.f;
    base.f[0] = 0.f;
    base.f[1] = -1.f;
    base.f[2] = 0.f;
    base.near_clip = .2f;
    base.far_clip = cam_height + world_w + world_h + 1000.f;
    base.unlit = 1; /* the colour multiplier is applied on the unlit branch */

    if (exit_on_escape) {
        if (!have_pack) {
            r3d_mesh_destroy(tile_mesh);
            r3d_mesh_destroy(mesh);
            car_model_free(cm);
            car_model_tables_close(tables);
            gt4_vol_close(vol);
            return 1;
        }
        fprintf(stderr, "badapple: playing %s frames=%u cols=%u rows=%u\n",
                pack.source[0] ? pack.source : "<build>", pack.frames, pack.cols, pack.rows);
        plat_video_set_view(view_w, view_h);
        egg_escaped = 0;
        if (egg_audio_on && egg_audio_start)
            egg_audio_start(egg_audio_user);
        uint64_t egg_start = plat_time_ns();
        int quit = 0, egg_first = 1;
        double egg_last_log = -1;
        const uint64_t hint_hold_ns = UINT64_C(3000000000);
        const uint64_t leave_hold_ns = UINT64_C(1200000000);
        uint64_t hint_last_input = 0, hold_since = 0;
        int hint_visible = 0, key_holds = 0, pad_holds = 0;
        while (!quit) {
            SDL_Event ev;
            while (SDL_PollEvent(&ev)) {
                if (ev.type == SDL_QUIT) {
                    SDL_PushEvent(&ev); /* the studio loop must still see the close */
                    egg_escaped = 1;
                    quit = 1;
                } else if (ev.type == SDL_KEYDOWN && ev.key.keysym.sym == SDLK_ESCAPE) {
                    egg_escaped = 1;
                    fprintf(stderr, "badapple: escape\n");
                    quit = 1;
                } else if (ev.type == SDL_KEYDOWN) {
                    if (!ev.key.repeat) {
                        hint_last_input = plat_time_ns();
                        key_holds++;
                    }
                } else if (ev.type == SDL_KEYUP) {
                    if (key_holds > 0)
                        key_holds--;
                } else if (ev.type == SDL_CONTROLLERBUTTONDOWN) {
                    hint_last_input = plat_time_ns();
                    pad_holds++;
                } else if (ev.type == SDL_CONTROLLERBUTTONUP) {
                    if (pad_holds > 0)
                        pad_holds--;
                } else if (ev.type == SDL_MOUSEBUTTONDOWN) {
                    hint_last_input = plat_time_ns();
                }
            }
            if (quit)
                break;
            uint64_t now = plat_time_ns();
            int hint_on = hint_last_input && now - hint_last_input <= hint_hold_ns;
            if (hint_on != hint_visible) {
                if (hint_on)
                    fprintf(stderr, "badapple: hint shown at +%.2fs\n",
                            (double)(now - egg_start) / 1e9);
                else
                    fprintf(stderr,
                            "badapple: hint hidden %.2fs after the last input at +%.2fs\n",
                            (double)(now - hint_last_input) / 1e9,
                            (double)(now - egg_start) / 1e9);
                hint_visible = hint_on;
            }
            int keys_down = 0, nkeys = 0;
            const Uint8 *keys = SDL_GetKeyboardState(&nkeys);
            for (int k = 0; keys && k < nkeys; k++)
                if (keys[k]) {
                    keys_down = 1;
                    break;
                }
            if (keys_down || key_holds > 0 || pad_holds > 0) {
                if (!hold_since)
                    hold_since = now;
                if (now - hold_since >= leave_hold_ns) {
                    fprintf(stderr, "badapple: hold leave at +%.2fs\n",
                            (double)(now - egg_start) / 1e9);
                    quit = 1;
                    break;
                }
            } else
                hold_since = 0;
            float hint_alpha = hint_on ? 1.f : 0.f;
            if (egg_audio_on) {
                double song = egg_audio_clock(egg_audio_user);
                if (egg_audio_ended && egg_audio_ended(egg_audio_user)) {
                    fprintf(stderr, "badapple: song ended\n");
                    quit = 1;
                    break;
                }
                if (song < 0 || song < egg_audio_offset) {
                    /* the fade is still black: no wall frame before the first sample */
                    plat_video_begin_frame();
                    plat_video_set_view(view_w, view_h);
                    plat_video_end_frame();
                    plat_sleep_ms(5);
                    continue;
                }
                double wall_time = song - egg_audio_offset;
                int frame_index = egg_first ? 0 : (int)(wall_time * (double)pack.fps + .5);
                egg_first = 0;
                if (frame_index < 0)
                    frame_index = 0;
                if ((unsigned)frame_index >= pack.frames)
                    frame_index = (int)pack.frames - 1;
                const uint8_t *bits = pack.file + 16 + (size_t)frame_index * pack.frame_bytes;
                plat_video_begin_frame();
                plat_video_set_view(view_w, view_h);
                draw_grid(mesh, tile_mesh, &base, cols, rows, pat, bits, col_pitch, row_pitch,
                          centre, rot, view_w, view_h, cell_scale);
                if (hint_draw)
                    hint_draw(hint_draw_user, hint_alpha);
                plat_video_end_frame();
                if (wall_time - egg_last_log >= 1.0) {
                    fprintf(stderr, "badapple: frame %d at +%.2fs\n", frame_index, wall_time);
                    egg_last_log = wall_time;
                }
                plat_sleep_ms(5);
                continue;
            }
            double elapsed = (double)(now - egg_start) / 1e9;
            uint64_t tick = (uint64_t)(elapsed * pack.fps);
            int frame_index = (int)(tick % pack.frames);
            const uint8_t *bits = pack.file + 16 + (size_t)frame_index * pack.frame_bytes;
            plat_video_begin_frame();
            plat_video_set_view(view_w, view_h);
            draw_grid(mesh, tile_mesh, &base, cols, rows, pat, bits, col_pitch, row_pitch, centre,
                      rot, view_w, view_h, cell_scale);
            if (hint_draw)
                hint_draw(hint_draw_user, hint_alpha);
            plat_video_end_frame();
            double next = (double)(tick + 1) / pack.fps;
            uint64_t target = egg_start + (uint64_t)(next * 1e9);
            now = plat_time_ns();
            if (target > now)
                plat_sleep_ms((uint32_t)((target - now) / 1000000ull));
        }
        r3d_mesh_destroy(tile_mesh);
        r3d_mesh_destroy(mesh);
        car_model_free(cm);
        car_model_tables_close(tables);
        gt4_vol_close(vol);
        bapple_pack_close(&pack);
        return 0;
    }

    plat_video_set_view(view_w, view_h);
    double seconds = shot ? shot_delay : .25;
    if (!(seconds > 0))
        seconds = 0;
    uint64_t start = plat_time_ns();
    uint64_t deadline = start + (uint64_t)(seconds * 1e9);
    int frames_drawn = 0;
    if (!shot) {
        while (plat_time_ns() < deadline) {
            uint64_t now = plat_time_ns();
            int frame_index = 0;
            const uint8_t *bits = NULL;
            if (have_pack) {
                if (freeze_frame >= 0)
                    frame_index = freeze_frame;
                else {
                    double elapsed = (double)(now - start) / 1e9;
                    frame_index = (int)((uint64_t)(elapsed * pack.fps) % pack.frames);
                }
                bits = pack.file + 16 + (size_t)frame_index * pack.frame_bytes;
            }
            plat_video_begin_frame();
            plat_video_set_view(view_w, view_h);
            draw_grid(mesh, tile_mesh, &base, cols, rows, pat, bits, col_pitch, row_pitch, centre, rot,
                      view_w, view_h, cell_scale);
            plat_video_end_frame();
            frames_drawn++;
            plat_sleep_ms(2);
        }
    }
    /* Shot/clock: choose the frame for the requested time before the (slow)
       render, then wait and draw it once. This keeps 2.0 s and 2.2 s on
       different frames instead of whichever frame the previous render finished. */
    if (shot)
        while (plat_time_ns() < deadline)
            plat_sleep_ms(1);
    {
        uint64_t now = plat_time_ns();
        int frame_index = 0;
        const uint8_t *bits = NULL;
        if (have_pack) {
            if (freeze_frame >= 0)
                frame_index = freeze_frame;
            else {
                double elapsed = (double)(now - start) / 1e9;
                frame_index = (int)((uint64_t)(elapsed * pack.fps) % pack.frames);
            }
            bits = pack.file + 16 + (size_t)frame_index * pack.frame_bytes;
        }
        plat_video_begin_frame();
        plat_video_set_view(view_w, view_h);
        draw_grid(mesh, tile_mesh, &base, cols, rows, pat, bits, col_pitch, row_pitch, centre, rot,
                  view_w, view_h, cell_scale);
        plat_video_end_frame();
        frames_drawn++;
        if (shot) {
            if (capture_png)
                capture_png(shot);
            else
                fprintf(stderr, "bapple: no capture writer for '%s'\n", shot);
        }
    }
    r3d_totals totals = r3d_work_totals();
    fprintf(stderr, "bapple: r3d_work_totals().draws=%llu frames=%d\n",
            (unsigned long long)totals.draws, frames_drawn);
    printf("bapple: cols=%d rows=%d draws=%d\n", cols, rows, cols * rows);
    fflush(stdout);

    r3d_mesh_destroy(tile_mesh);
    r3d_mesh_destroy(mesh);
    car_model_free(cm);
    car_model_tables_close(tables);
    gt4_vol_close(vol);
    if (have_pack)
        bapple_pack_close(&pack);
    return 0;
}
