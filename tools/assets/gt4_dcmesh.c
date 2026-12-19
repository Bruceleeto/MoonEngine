/*
 * make assets: a course converted for the Dreamcast renderer.
 *
 *   gt4_dcmesh <data dir or disc> <course> <out.dcm> [max texture size]
 *   gt4_dcmesh <data dir or disc> --car <label|demo|field|all> <out dir> [max texture size]
 *
 * The car mode writes <out dir>/<label>.dcm with the race model (body and
 * wheels) as its world set; "demo" is the car of the demo replay, which
 * the Dreamcast build races. Only textures some triangle uses are kept.
 *
 * Decodes the course's view sets (world +04, far +58, sky +54) as the PC
 * renderer does, joins each set's triangles back into strips (a triangle
 * holding the open strip's last two vertices and one new one continues
 * it), groups the strips by source model for culling, and converts the
 * textures through pvrtex: VQ, mipmaps when square, powers of two up to 256.
 * Format: src/platform/dc/dcm.h.
 */
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
#include "car_model.h"
#include "course.h"
#include "disc_replay.h"
#include "gpb.h"
#include "inflate.h"
#include "miniz.h"
#include "model.h"
#include "race_default_field.h"
#include "specdb.h"
#include "vol.h"

#include "../../src/platform/dc/dcm.h"

#include <limits.h>
#include <math.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- textures ------------------------------------------------------------- */

/* Textures go through KOS's pvrtex (PVRTEX, default its place in KOS):
   -f AUTO picks the format, -c makes it VQ, -m adds mipmaps to square ones.
   Results are kept in <pc>/dc/tex/<hash>.dt, so make assets only converts
   what changed; up to tex_jobs run at once. */
static int tex_max = 256;
static char tex_dir[600];
static int tex_jobs = 8;
static int tex_running, tex_failed;

static int pow2_size(int n)
{
    int p = 8;
    while (p < n && p < tex_max)
        p <<= 1;
    return p;
}

static uint32_t argb(float r, float g, float b, float a)
{
    float c[4] = {a, r, g, b};
    uint32_t out = 0;
    for (int k = 0; k < 4; k++) {
        float v = c[k] * 255.0f;
        out = out << 8 | (uint32_t)(v <= 0 ? 0 : v >= 255 ? 255 : (int)(v + 0.5f));
    }
    return out;
}

static unsigned long tex_bytes;

typedef struct {
    dcm_texture t;
    char path[700]; /* the .dt */
} tex_job;

static void tex_wait_one(void)
{
    int status = 0;
    if (wait(&status) > 0) {
        tex_running--;
        if (!WIFEXITED(status) || WEXITSTATUS(status))
            tex_failed++;
    }
}

static int start_pvrtex(const char *tga, const char *dt, const char *opts);
static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        p[i] = (uint8_t)(v >> (8 * i));
}
static uint32_t rd32(const uint8_t *p);

static int write_tga(const char *path, const uint8_t *rgba, int w, int h)
{
    uint8_t head[18] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                        (uint8_t)w, (uint8_t)(w >> 8), (uint8_t)h, (uint8_t)(h >> 8), 32, 0x28};
    FILE *f = fopen(path, "wb");
    if (!f)
        return 0;
    int ok = fwrite(head, sizeof head, 1, f) == 1;
    for (int i = 0; ok && i < w * h; i++) {
        uint8_t bgra[4] = {rgba[i * 4 + 2], rgba[i * 4 + 1], rgba[i * 4], rgba[i * 4 + 3]};
        ok = fwrite(bgra, 4, 1, f) == 1;
    }
    return fclose(f) == 0 && ok;
}

/* Resample to powers of two, find the tint, start pvrtex unless cached. */
enum { TEX_SOLID, TEX_CUT, TEX_BLEND, TEX_MASK /* a cut-out's shape alone, white */,
       TEX_MADE /* a page of pack_pictures, as it is to be stored; ref 1: of shapes */ };

/* Texture coordinates are of the stored power-of-two texture, of which the
   image may be a part (its clamp region): of the image, as it is converted. */
static float image_u(const tex1_image *im, float u)
{
    return im->tex_w > 0 && im->width > 0 ? u * (float)im->tex_w / (float)im->width : u;
}
static float image_v(const tex1_image *im, float v)
{
    return im->tex_h > 0 && im->height > 0 ? v * (float)im->tex_h / (float)im->height : v;
}

/* The texel a coordinate of the image falls on: wrap 1 and 2 clamp. */
static int texel_at(float u, int size, int wrap)
{
    int x = (int)((wrap == 1 || wrap == 2 ? u : u - floorf(u)) * (float)size);
    return x < 0 ? 0 : x >= size ? size - 1 : x;
}

/* How much brighter the texture can be stored: up to 2 (GT4 authors course
   textures at half intensity), letting one texel in 200 clip. */
static float tex_gain(const tex1_image *im)
{
    unsigned hist[256] = {0}, n = 0, over = 0;
    for (int i = 0; im->rgba && i < im->width * im->height; i++) {
        const uint8_t *c = im->rgba + i * 4;
        uint8_t m = c[0] > c[1] ? c[0] : c[1];
        if (!c[3])
            continue;
        hist[m > c[2] ? m : c[2]]++;
        n++;
    }
    int top = 255;
    while (top > 1 && (over += hist[top]) <= n / 200)
        top--;
    float g = 255.0f / (float)top;
    return g > 2 ? 2 : g;
}

/* How much stronger a blended texture's alpha can be stored, the vertex
   alpha that much weaker: the PVR keeps 4 bits of it, and the roads' grime
   uses only the bottom quarter. */
static float alpha_gain(const tex1_image *im, int mode)
{
    int top = 0;
    for (int i = 0; mode == TEX_BLEND && im->rgba && i < im->width * im->height; i++)
        top = im->rgba[i * 4 + 3] > top ? im->rgba[i * 4 + 3] : top;
    return !top ? 1 : 255.0f / (float)top > 8 ? 8 : 255.0f / (float)top;
}

static int alpha_passes(const tex1_image *im, int i, int func, int ref)
{
    int a = im->native_alpha ? im->native_alpha[i] : (im->rgba[i * 4 + 3] + 1) / 2;
    switch (func) {
    case 0: return 0;
    case 2: return a < ref;
    case 3: return a <= ref;
    case 4: return a == ref;
    case 5: return a >= ref;
    case 6: return a > ref;
    case 7: return a != ref;
    }
    return 1;
}

static int tex_start(const tex1_image *im, int mode, int func, int ref, float gain, float again,
                     tex_job *j)
{
    int have = im->rgba && im->width > 0 && im->height > 0;
    int w = have ? pow2_size(im->width) : 8, h = have ? pow2_size(im->height) : 8;
    uint8_t *rgba = calloc((size_t)w * h, 4);
    if (!rgba)
        return 0;
    double sum[3] = {0, 0, 0};
    int n = 0;
    for (int y = 0; y < h; y++)
        for (int x = 0; x < w; x++) {
            uint8_t *o = rgba + ((size_t)y * w + x) * 4;
            if (!have) {
                o[0] = o[1] = o[2] = 0x80, o[3] = 0xff;
                continue;
            }
            const uint8_t *c =
                im->rgba + ((size_t)(y * im->height / h) * im->width + x * im->width / w) * 4;
            /* made smaller: the mean of the texels it covers */
            int x0 = x * im->width / w, x1 = (x + 1) * im->width / w;
            int y0 = y * im->height / h, y1 = (y + 1) * im->height / h;
            float mean[4] = {0, 0, 0, 0}, weight = 0, count = 0;
            for (int sy = y0; mode != TEX_CUT && mode != TEX_MASK && sy < y1; sy++)
                for (int sx = x0; sx < x1; sx++) {
                    const uint8_t *q = im->rgba + ((size_t)sy * im->width + sx) * 4;
                    float a = mode == TEX_BLEND ? q[3] : 1;
                    for (int k = 0; k < 3; k++)
                        mean[k] += q[k] * a;
                    weight += a;
                    mean[3] += q[3];
                    count++;
                }
            for (int k = 0; k < 3; k++) {
                float v = (weight > 0 ? mean[k] / weight : c[k]) * gain + 0.5f;
                o[k] = (uint8_t)(v > 255 ? 255 : v);
            }
            float alpha = (count > 0 ? mean[3] / count : c[3]) * again + 0.5f;
            o[3] = mode == TEX_BLEND ? (uint8_t)(alpha > 255 ? 255 : alpha)
                   : (mode == TEX_CUT || mode == TEX_MASK) && !alpha_passes(im, (int)((c - im->rgba) / 4), func, ref)
                       ? 0 : 255;
            if (mode == TEX_MADE)
                memcpy(o, c, 4);
            else if (mode == TEX_MASK)
                o[0] = o[1] = o[2] = 255;
            if (((x ^ y) & 3) == 0)
                for (int k = 0; k < 3; k++, n += k == 3)
                    sum[k] += o[k];
        }
    j->t.w = (uint16_t)w;
    j->t.h = (uint16_t)h;
    j->t.clamp = (uint32_t)((im->wrap_u == 1 || im->wrap_u == 2) | (im->wrap_v == 1 || im->wrap_v == 2) << 1);
    j->t.tint = n ? argb((float)(sum[0] / n / 255), (float)(sum[1] / n / 255),
                         (float)(sum[2] / n / 255), 1)
                  : 0xff808080u;
    uint64_t hash = 1469598103934665603ull; /* FNV-1a over the options and the texels */
    /* a full codebook is 2 KB, more than a small texture itself */
    int texels = w * h, book = texels <= 512 ? 32 : texels <= 1024 ? 64 : texels <= 2048 ? 96
                               : texels <= 4096 ? 128 : 256;
    if (mode == TEX_MASK || (mode == TEX_MADE && ref)) /* 2x2 texels on or off: 16 ways */
        book = 32;
    char opts[32];
    snprintf(opts, sizeof opts, "-c %d%s", book, w == h ? " -m" : "");
    for (const char *c = opts; *c; c++)
        hash = (hash ^ (uint8_t)*c) * 1099511628211ull;
    for (size_t i = 0; i < (size_t)w * h * 4; i++)
        hash = (hash ^ rgba[i]) * 1099511628211ull;
    snprintf(j->path, sizeof j->path, "%s/%016llx_%dx%d.dt", tex_dir, (unsigned long long)hash, w,
             h);
    struct stat st;
    if (stat(j->path, &st) == 0 && st.st_size > 32) {
        free(rgba);
        return 1;
    }
    char tga[720];
    snprintf(tga, sizeof tga, "%s.%d.tga", j->path, (int)getpid());
    if (!write_tga(tga, rgba, w, h)) {
        free(rgba);
        return 0;
    }
    free(rgba);
    return start_pvrtex(tga, j->path, opts);
}

/* ---- menu images: gt4_dcmesh <data dir> --ui <out dir> --------------------

   <out dir> mirrors the volume: the US menu packages (/projects/x/US/y.gpb)
   with their Tex1 images converted, other assets as they were, and the
   /piece images. A converted image is "MUI1", u16 width and height of the
   image, u16 those of its texture, u32 0, then pvrtex's .dt: VQ but for the
   smallest, at full size in the next powers of two, its edges repeated. */
typedef struct {
    char path[700]; /* the .dt, "" for an asset kept as it is */
    uint16_t w, h, tw, th;
} ui_job;

static int ui_convert(const uint8_t *data, size_t size, ui_job *j)
{
    tex1_image *im = NULL;
    j->path[0] = 0;
    if (size < 4 || memcmp(data, "Tex1", 4))
        return 0;
    int count = tex1_decode(data, size, &im);
    if (count <= 0)
        return 0;
    int w = im[0].width, h = im[0].height, tw = 8, th = 8;
    while (tw < w)
        tw <<= 1;
    while (th < h)
        th <<= 1;
    uint8_t *rgba = w > 0 && h > 0 && tw <= 1024 && th <= 1024 ? malloc((size_t)tw * th * 4) : NULL;
    if (rgba) {
        const char *opts = tw * th > 1024 ? "-c" : "";
        uint64_t hash = 1469598103934665603ull + (opts[0] != 0);
        for (int y = 0; y < th; y++)
            for (int x = 0; x < tw; x++)
                memcpy(rgba + ((size_t)y * tw + x) * 4,
                       im[0].rgba + ((size_t)(y < h ? y : h - 1) * w + (x < w ? x : w - 1)) * 4, 4);
        for (size_t i = 0; i < (size_t)tw * th * 4; i++)
            hash = (hash ^ rgba[i]) * 1099511628211ull;
        *j = (ui_job){.w = (uint16_t)w, .h = (uint16_t)h, .tw = (uint16_t)tw, .th = (uint16_t)th};
        snprintf(j->path, sizeof j->path, "%s/ui_%016llx_%dx%d.dt", tex_dir,
                 (unsigned long long)hash, tw, th);
        struct stat st;
        char tga[720];
        snprintf(tga, sizeof tga, "%s.%d.tga", j->path, (int)getpid());
        /* the same image in two packages: its .tga says it is on its way */
        if ((stat(j->path, &st) || st.st_size <= 32) && stat(tga, &st))
            if (!write_tga(tga, rgba, tw, th) || !start_pvrtex(tga, j->path, opts))
                j->path[0] = 0;
    }
    free(rgba);
    tex1_free(im, count);
    return j->path[0] != 0;
}

/* The converted image with its header, malloc'd. */
static uint8_t *ui_result(const ui_job *j, size_t *size)
{
    char tga[720];
    snprintf(tga, sizeof tga, "%s.%d.tga", j->path, (int)getpid());
    remove(tga);
    FILE *f = fopen(j->path, "rb");
    uint8_t *out = NULL;
    if (f && !fseek(f, 0, SEEK_END)) {
        long n = ftell(f);
        rewind(f);
        if (n > 32 && (out = malloc(16 + (size_t)n)) && fread(out + 16, 1, (size_t)n, f) == (size_t)n) {
            uint16_t dims[4] = {j->w, j->h, j->tw, j->th};
            memset(out, 0, 16);
            memcpy(out, "MUI1", 4);
            memcpy(out + 4, dims, 8); /* both machines are little-endian */
            *size = 16 + (size_t)n;
        } else {
            free(out);
            out = NULL;
        }
    }
    if (f)
        fclose(f);
    if (!out)
        fprintf(stderr, "dcmesh: no %s\n", j->path);
    return out;
}

typedef struct {
    char path[200]; /* in the volume */
    ui_job *jobs;   /* one per asset; a plain image has one */
    int njobs;      /* 0: a plain image */
} ui_file;
typedef struct {
    gt4_vol *vol;
    ui_file *f;
    int n, cap;
    const char *dir, *end;
} ui_files;

static void ui_list(void *user, const char *name, int is_dir, uint32_t size)
{
    ui_files *l = user;
    size_t n = strlen(name), e = strlen(l->end);
    (void)size;
    if (is_dir != !*l->end || (e && (n < e || strcmp(name + n - e, l->end))))
        return;
    if (l->n == l->cap) {
        l->cap = l->cap ? l->cap * 2 : 1024;
        l->f = realloc(l->f, (size_t)l->cap * sizeof *l->f);
        if (!l->f)
            exit(1);
    }
    memset(&l->f[l->n], 0, sizeof *l->f);
    snprintf(l->f[l->n++].path, sizeof l->f->path, "%s/%s", l->dir, name);
}

static FILE *ui_create(const char *out, const char *path)
{
    char full[900];
    snprintf(full, sizeof full, "%s%s", out, path);
    for (char *p = full + 1; *p; p++)
        if (*p == '/') {
            *p = 0;
            mkdir(full, 0755);
            *p = '/';
        }
    return fopen(full, "wb");
}

static int convert_ui(gt4_vol *vol, const char *out)
{
    ui_files dirs = {.vol = vol, .end = ""}, l = {.vol = vol};
    dirs.dir = "/projects";
    gt4_vol_list(vol, dirs.dir, ui_list, &dirs);
    int projects = dirs.n;
    dirs.dir = "/piece";
    gt4_vol_list(vol, dirs.dir, ui_list, &dirs);
    for (int i = 0; i < dirs.n; i++) {
        char dir[220];
        snprintf(dir, sizeof dir, "%s%s", dirs.f[i].path, i < projects ? "/US" : "");
        l.dir = dir;
        l.end = i < projects ? ".gpb" : ".img";
        gt4_vol_list(vol, dir, ui_list, &l);
    }
    ui_job *plain = calloc((size_t)l.n + 1, sizeof *plain);
    int images = 0, kept = 0, bad = 0;
    for (int i = 0; plain && i < l.n; i++) {
        size_t n = 0;
        uint8_t *data = gt4_vol_read_disc(vol, l.f[i].path, &n);
        int count = data ? gpb_count(data, n) : 0;
        if (data && !count)
            images += ui_convert(data, n, &plain[i]);
        if (count && (l.f[i].jobs = calloc((size_t)count, sizeof *l.f[i].jobs))) {
            l.f[i].njobs = count;
            for (int k = 0; k < count; k++) {
                const char *name = gpb_name(data, n, k);
                size_t size = 0;
                /* reflection maps are decoded for the 3D, not drawn */
                uint8_t *asset = name && !strstr(name, "/env") ? gpb_load(data, n, name, &size) : NULL;
                if (asset && ui_convert(asset, size, &l.f[i].jobs[k]))
                    images++;
                else
                    kept++;
                free(asset);
            }
        }
        free(data);
    }
    while (tex_running > 0)
        tex_wait_one();
    unsigned long before = 0, after = 0;
    for (int i = 0; plain && i < l.n; i++) {
        size_t n = 0, size = 0;
        uint8_t *data = gt4_vol_read_disc(vol, l.f[i].path, &n);
        if (!data)
            continue;
        if (!l.f[i].njobs) {
            uint8_t *image = plain[i].path[0] ? ui_result(&plain[i], &size) : NULL;
            FILE *f = image ? ui_create(out, l.f[i].path) : NULL;
            if (!plain[i].path[0] && (f = ui_create(out, l.f[i].path))) {
                image = data; /* no picture of ours: as it was, it is nowhere else */
                data = NULL;
                size = n;
            }
            if (!f || fwrite(image, size, 1, f) != 1)
                bad++;
            if (f && fclose(f))
                bad++;
            before += n, after += size;
            free(image);
            free(data);
            continue;
        }
        /* the pairs and names as they were, up to the first asset */
        uint32_t head = (uint32_t)n, at;
        for (int k = 0; k < l.f[i].njobs; k++)
            if (rd32(data + 16 + 16 * k + 4) < head)
                head = rd32(data + 16 + 16 * k + 4);
        FILE *f = ui_create(out, l.f[i].path);
        int ok = f && fwrite(data, head, 1, f) == 1;
        at = head;
        for (int k = 0; ok && k < l.f[i].njobs; k++) {
            uint8_t *pair = data + 16 + 16 * k, *image = NULL;
            const uint8_t *asset = data + rd32(pair + 4);
            size = rd32(pair + 8);
            if (l.f[i].jobs[k].path[0]) {
                asset = image = ui_result(&l.f[i].jobs[k], &size);
                ok = image != NULL;
            } else
                ok = rd32(pair + 4) <= n && size <= n - rd32(pair + 4);
            static const uint8_t zero[16];
            size_t pad = (16 - size % 16) % 16;
            ok = ok && (!size || fwrite(asset, size, 1, f) == 1) && (!pad || fwrite(zero, pad, 1, f) == 1);
            put32(pair + 4, at);
            put32(pair + 8, (uint32_t)size);
            at += (uint32_t)(size + pad);
            free(image);
        }
        ok = ok && !fseek(f, 0, SEEK_SET) && fwrite(data, head, 1, f) == 1;
        if (f && fclose(f))
            ok = 0;
        bad += !ok;
        before += n, after += at;
        free(data);
    }
    printf("dcmesh: %d files, %d images converted, %d assets kept, %lu -> %lu MB, %d failed\n", l.n,
           images, kept, before >> 20, after >> 20, bad + tex_failed);
    return plain && !bad && !tex_failed;
}

static int start_pvrtex(const char *tga, const char *dt, const char *opts)
{
    while (tex_running >= tex_jobs)
        tex_wait_one();
    const char *tool = getenv("PVRTEX");
    if (!tool || !*tool)
        tool = "/opt/toolchains/dc/kos/utils/pvrtex/pvrtex";
    pid_t pid = fork();
    if (pid == 0) {
        int null = open("/dev/null", O_WRONLY);
        if (null >= 0) {
            dup2(null, 1);
            dup2(null, 2);
        }
        /* to a name of its own, renamed when whole: another dcmesh (make -j)
           may be converting the same texture */
        char cmd[3000];
        snprintf(cmd, sizeof cmd, "\"$0\" -i \"$1\" -o \"$2.$$.dt\" -f AUTO %s && mv -f \"$2.$$.dt\" \"$2\"",
                 opts);
        execl("/bin/sh", "sh", "-c", cmd, tool, tga, dt, (char *)NULL);
        _exit(127);
    }
    if (pid < 0)
        return 0;
    tex_running++;
    return 1;
}

static int write_texture(FILE *f, tex_job *j)
{
    char tga[720];
    snprintf(tga, sizeof tga, "%s.%d.tga", j->path, (int)getpid());
    remove(tga);
    FILE *in = fopen(j->path, "rb");
    if (!in) {
        fprintf(stderr, "dcmesh: pvrtex made no %s\n", j->path);
        return 0;
    }
    fseek(in, 0, SEEK_END);
    long size = ftell(in);
    fseek(in, 0, SEEK_SET);
    uint8_t *data = size > 32 ? malloc((size_t)size) : NULL;
    int ok = data && fread(data, 1, (size_t)size, in) == (size_t)size && !memcmp(data, "DcTx", 4);
    fclose(in);
    if (!ok) {
        fprintf(stderr, "dcmesh: %s is not a pvrtex .dt\n", j->path);
        free(data);
        return 0;
    }
    j->t.size = (uint32_t)size;
    ok = fwrite(&j->t, sizeof j->t, 1, f) == 1 && fwrite(data, 1, (size_t)size, f) == (size_t)size;
    tex_bytes += (unsigned long)size;
    free(data);
    return ok;
}

/* ---- strips --------------------------------------------------------------- */

typedef struct {
    dcm_group *g;
    dcm_strip *s;
    dcm_vert *v;
    int8_t (*n)[4]; /* normals and materials: cars only */
    dcm_mat *m;
    unsigned ng, ns, nv, nm;
} set_out;

/* The textures the strips use: one per image, alpha treatment and test. */
typedef struct {
    const tex1_image *im;
    int mode, func, ref;
    float gain, again;
} tex_use;
static tex_use *uses;
static int nuses;

static int same_image(const tex1_image *a, const tex1_image *b)
{
    return a == b || (a->rgba && b->rgba && a->width == b->width && a->height == b->height &&
                      a->wrap_u == b->wrap_u && a->wrap_v == b->wrap_v &&
                      !memcmp(a->rgba, b->rgba, (size_t)a->width * a->height * 4));
}

static int use_texture(const tex1_image *im, int mode, int func, int ref)
{
    if (mode != TEX_CUT && mode != TEX_MASK)
        func = ref = 0;
    for (int i = 0; i < nuses; i++)
        if (uses[i].mode == mode && uses[i].func == func && uses[i].ref == ref &&
            same_image(uses[i].im, im)) /* each wheel brings its own copy */
            return i;
    tex_use *q = realloc(uses, sizeof *uses * (size_t)(nuses + 1));
    if (!q || nuses > 32000)
        return -1;
    uses = q;
    uses[nuses] = (tex_use){im, mode, func, ref, tex_gain(im), alpha_gain(im, mode)};
    if (mode == TEX_MASK)
        uses[nuses].gain = uses[nuses].again = 1;
    return nuses++;
}

static int same(const dcm_vert *a, const dcm_vert *b)
{
    return !memcmp(a, b, sizeof *a);
}

/* 0: opaque (254 is a palette's 127 of 128), 1: alpha only on or off, 2: partial */
static int tex_alpha_class(const tex1_image *im)
{
    int cls = 0;
    for (int i = 0; im->rgba && i < im->width * im->height && cls < 2; i++) {
        uint8_t a = im->rgba[i * 4 + 3];
        if (a < 250)
            cls = a == 0 ? 1 : 2;
    }
    return cls;
}

/* Does the alpha test drop any texel? */
static int tex_cuts(const tex1_image *im, int func, int ref)
{
    for (int i = 0; im->rgba && i < im->width * im->height; i++)
        if (!alpha_passes(im, i, func, ref))
            return 1;
    return 0;
}

/* The frame's alpha, as a share, where triangle t is reflected on: what
   the last earlier triangle in the same place that writes alpha left there
   (sampled a little inside each corner), and nothing where the destination
   test (pass on bit 7) turns the reflection away: 128 is matte, 127 the
   fullest shine. 0 when no corner reflects. */
static int reflectivity(const gt4_model *m, int t, float out[3])
{
    const gt4_triangle *r = &m->triangles[t];
    for (int e = t - 1; e >= 0; e--) {
        const gt4_triangle *q = &m->triangles[e];
        int at[3] = {-1, -1, -1};
        if ((q->state.color_mask >> 24) == 0xff || q->texture < 0 || q->texture >= m->ntextures ||
            q->kind == 2 || q->source_model != r->source_model)
            continue;
        for (int j = 0; j < 3; j++)
            for (int k = 0; k < 3 && at[j] < 0; k++)
                if (!memcmp(r->v[j].p, q->v[k].p, sizeof q->v[k].p))
                    at[j] = k;
        if (at[0] < 0 || at[1] < 0 || at[2] < 0)
            continue;
        const tex1_image *im = &m->textures[q->texture];
        float cu = (q->v[0].uv[0] + q->v[1].uv[0] + q->v[2].uv[0]) / 3,
              cv = (q->v[0].uv[1] + q->v[1].uv[1] + q->v[2].uv[1]) / 3, any = 0;
        for (int j = 0; j < 3; j++) {
            float sum = 0;
            for (int step = 1; step <= 4; step++) { /* from near the corner toward the middle */
                float w = step * 0.12f;
                float u = q->v[at[j]].uv[0] * (1 - w) + cu * w, v = q->v[at[j]].uv[1] * (1 - w) + cv * w;
                int x = texel_at(image_u(im, u), im->width, im->wrap_u),
                    y = texel_at(image_v(im, v), im->height, im->wrap_v);
                int i = y * im->width + x;
                int a = im->native_alpha ? im->native_alpha[i] : (im->rgba[i * 4 + 3] + 1) / 2;
                if (r->state.destination_test && (a >> 7) != r->state.destination_bit)
                    a = 0;
                sum += a > 128 ? 128 : a;
            }
            out[j] = sum / (4 * 128);
            any += out[j];
        }
        return any > 0.01f;
    }
    out[0] = out[1] = out[2] = 1; /* nothing under it: as the layer has it */
    return -1;
}

enum { GROUP_METRES = 250 }; /* a longer group is split: 65536 steps of 1/256 m */
static int use_material(set_out *o, const gt4_vertex *v, float scale)
{
    dcm_mat k = {.shine = v->shine, .scale = scale};
    memcpy(k.diffuse, v->rgb, sizeof k.diffuse);
    memcpy(k.ambient, v->ambient, sizeof k.ambient);
    memcpy(k.specular, v->specular, sizeof k.specular);
    for (unsigned i = 0; i < o->nm; i++)
        if (!memcmp(&o->m[i], &k, sizeof k))
            return (int)i + 1;
    if (o->nm == 255)
        return 255;
    o->m[o->nm++] = k;
    return (int)o->nm;
}

enum { SET_COURSE, SET_CAR, SET_SHADOW, SET_GLOW /* a shadow's frame, its own blend */, SET_MASK };
static int mirrored; /* build_set's course set is for the sheen's picture: all its colours doubled */
static void build_set(const gt4_model *m, int what, set_out *o)
{
    int lit = what == SET_CAR;
    memset(o, 0, sizeof *o);
    if (!m || m->count <= 0)
        return;
    o->g = calloc((size_t)m->count, sizeof *o->g);
    o->s = calloc((size_t)m->count, sizeof *o->s);
    o->v = calloc((size_t)m->count * 3, sizeof *o->v);
    if (lit) {
        o->n = calloc((size_t)m->count * 3, sizeof *o->n);
        o->m = calloc(255, sizeof *o->m);
    }
    if (!o->g || !o->s || !o->v || (lit && (!o->n || !o->m)))
        return;
    int env_tris = 0, env_dull = 0, env_lost = 0;
    /* which textures have alpha: 0 none, 1 on/off, 2 partial */
    int *cls = malloc(sizeof(int) * (size_t)(m->ntextures + 1));
    for (int i = 0; cls && i < m->ntextures; i++)
        cls[i] = tex_alpha_class(&m->textures[i]);
    dcm_vert a = {0}, b = {0};
    int8_t na[4] = {0}, nb[4] = {0};
    int model = -1;
    for (int t = 0; t < m->count; t++) {
        const gt4_triangle *tri = &m->triangles[t];
        dcm_strip key = {0};
        int textured = tri->texture >= 0 && tri->texture < m->ntextures;
        float shine[3] = {1, 1, 1};
        const tex1_image *im = textured ? &m->textures[tri->texture] : NULL;
        key.tex = -1;
        /* layers that only write the frame's alpha: reflectivity() reads them */
        if ((tri->state.color_mask & 0xffffff) == 0xffffff && what < SET_SHADOW)
            continue;
        if (what == SET_MASK && tri->state.color_mask >> 24 == 0xff)
            continue;
        if (lit && tri->lamp)
            key.flags |= tri->lamp == 2 ? DCM_STRIP_LAMP_ON : DCM_STRIP_LAMP_OFF;
        int env = lit && tri->kind == 2 && tri->texture == -2;
        if (env) {
            env_tris++;
            int hit = reflectivity(m, t, shine);
            env_lost += hit < 0;
            if (!hit) {
                env_dull++;
                continue;
            }
        }
        /* GT4 tests and blends almost everything; what is opaque in
           effect (an opaque texture, vertex alpha 1, the ordinary blend)
           goes to the OP list */
        int tex_alpha = textured && cls ? cls[tri->texture] : 0;
        int vert_alpha = tri->v[0].alpha < .999f || tri->v[1].alpha < .999f || tri->v[2].alpha < .999f;
        int blend = tri->blend_enabled || what >= SET_SHADOW;
        uint8_t ga = what == SET_SHADOW ? 0x44 : tri->state.blend;
        if (env)
            key.flags |= DCM_STRIP_ENV;
        else if (blend && (ga >> 4 & 3) == 1)
            key.flags |= DCM_STRIP_DEST_ALPHA;
        else if (blend && ga == 0x44 && !tex_alpha && !vert_alpha && what < SET_SHADOW)
            blend = 0; /* Cs As + Cd (1 - As) with As = 1 */
        else if (blend && (ga >> 4 & 3) == 2 && tri->state.fixed_alpha >= 128 && ga == 0x64)
            blend = 0; /* the same with FIX = 1 */
        int cut = !blend && textured && tri->state.alpha_test &&
                  tex_cuts(im, tri->state.alpha_func, tri->state.alpha_ref);
        key.flags |= (uint8_t)((blend ? DCM_STRIP_BLEND : 0) | (cut ? DCM_STRIP_ALPHA_TEST : 0));
        if (tri->state.cull && what < SET_SHADOW)
            key.flags |= DCM_STRIP_CULL;
        if (blend && !tri->state.depth_write && (what == SET_COURSE || what == SET_MASK))
            key.flags |= DCM_STRIP_NO_DEPTH;
        key.blend = ga;
        key.fixed_alpha = tri->state.fixed_alpha;
        float gain = 1, again = 1;
        if (textured && !(key.flags & DCM_STRIP_DEST_ALPHA)) {
            key.tex = (int16_t)use_texture(im, blend ? TEX_BLEND : cut ? TEX_CUT : TEX_SOLID,
                                           tri->state.alpha_func, tri->state.alpha_ref);
            if (key.tex >= 0)
                gain = uses[key.tex].gain, again = uses[key.tex].again;
        }
        if (lit && (tri->kind == 1 || env))
            key.mat = (uint8_t)use_material(o, &tri->v[0], 1 / gain);
        dcm_vert in[3];
        int8_t nrm[3][4] = {{0}};
        for (int j = 0; j < 3; j++) {
            const gt4_vertex *v = &tri->v[j];
            /* the course's colours come out doubled (world.color_scale);
               untextured: the PS2 vertex colour as is; a car's flat ones
               are the colour itself */
            float s = what == SET_MASK ? 0 : what != SET_COURSE ? 1 / gain : textured || mirrored ? 2.0f / gain : 1.0f;
            in[j] = (dcm_vert){v->p[0], v->p[1], v->p[2], im ? image_u(im, v->uv[0]) : v->uv[0],
                               im ? image_v(im, v->uv[1]) : v->uv[1],
                               argb(v->rgb[0] * s, v->rgb[1] * s, v->rgb[2] * s,
                                    env ? shine[j] : (v->alpha > 1 ? 1 : v->alpha) / again)};
            float len = sqrtf(v->normal[0] * v->normal[0] + v->normal[1] * v->normal[1] +
                              v->normal[2] * v->normal[2]);
            for (int k = 0; lit && len > 1e-6f && k < 3; k++)
                nrm[j][k] = (int8_t)lrintf(v->normal[k] / len * 127);
        }
        if (tri->state.cull == 2) { /* its front face is the one dropped */
            dcm_vert sv = in[1];
            int8_t sn[4];
            in[1] = in[2];
            in[2] = sv;
            memcpy(sn, nrm[1], 4);
            memcpy(nrm[1], nrm[2], 4);
            memcpy(nrm[2], sn, 4);
        }
        /* a new group where the source model changes */
        int far = 0; /* too long for its grid */
        for (int k = 0; k < 3 && o->ng && (what == SET_COURSE || what == SET_MASK); k++) {
            float lo = fminf((&in[0].x)[k], fminf((&in[1].x)[k], (&in[2].x)[k])),
                  hi = fmaxf((&in[0].x)[k], fmaxf((&in[1].x)[k], (&in[2].x)[k]));
            const dcm_group *g = &o->g[o->ng - 1];
            far |= g->hi[k] - g->lo[k] <= GROUP_METRES && hi - lo <= GROUP_METRES &&
                   fmaxf(hi, g->hi[k]) - fminf(lo, g->lo[k]) > GROUP_METRES;
        }
        if (tri->source_model != model || !o->ng || far) {
            model = tri->source_model;
            dcm_group *g = &o->g[o->ng++];
            g->first_strip = o->ns;
            g->first_vert = o->nv;
            g->model = (uint32_t)model;
            for (int k = 0; k < 3; k++) {
                g->lo[k] = INFINITY;
                g->hi[k] = -INFINITY;
            }
        }
        dcm_group *g = &o->g[o->ng - 1];
        for (int j = 0; j < 3; j++)
            for (int k = 0; k < 3; k++) {
                float p = (&in[j].x)[k];
                g->lo[k] = p < g->lo[k] ? p : g->lo[k];
                g->hi[k] = p > g->hi[k] ? p : g->hi[k];
            }
        int fresh = -1;
        if (o->ns > g->first_strip) {
            const dcm_strip *s = &o->s[o->ns - 1];
            if (s->tex == key.tex && s->flags == key.flags && s->blend == key.blend &&
                s->fixed_alpha == key.fixed_alpha && s->mat == key.mat && s->len < 0xfff0) {
                int has_a = 0, has_b = 0;
                for (int j = 0; j < 3; j++) {
                    if (!has_a && same(&in[j], &a) && !memcmp(nrm[j], na, 4))
                        has_a = 1;
                    else if (!has_b && same(&in[j], &b) && !memcmp(nrm[j], nb, 4))
                        has_b = 1;
                    else
                        fresh = j;
                }
                if (!has_a || !has_b)
                    fresh = -1;
                /* a one-sided strip's triangles must alternate */
                if (fresh >= 0 && key.flags & DCM_STRIP_CULL &&
                    !same(&in[(fresh + 1) % 3], s->len & 1 ? &b : &a))
                    fresh = -1;
            }
        }
        if (fresh >= 0) {
            if (lit)
                memcpy(o->n[o->nv], nrm[fresh], 4);
            o->v[o->nv++] = in[fresh];
            o->s[o->ns - 1].len++;
            a = b;
            b = in[fresh];
            memcpy(na, nb, 4);
            memcpy(nb, nrm[fresh], 4);
        } else {
            for (int j = 0; j < 3; j++) {
                if (lit)
                    memcpy(o->n[o->nv], nrm[j], 4);
                o->v[o->nv++] = in[j];
            }
            key.len = 3;
            o->s[o->ns++] = key;
            a = in[1];
            b = in[2];
            memcpy(na, nrm[1], 4);
            memcpy(nb, nrm[2], 4);
        }
        g->nstrips = o->ns - g->first_strip;
        g->nverts = o->nv - g->first_vert;
    }
    free(cls);
    if (env_tris)
        fprintf(stderr, "dcmesh: reflections: %d triangles, %d matte, %d with nothing under them\n",
                env_tris, env_dull, env_lost);
}

static gt4_model *course_set(const uint8_t *data, size_t size, int field)
{
    size_t at = (size_t)data[field] | (size_t)data[field + 1] << 8 |
                (size_t)data[field + 2] << 16 | (size_t)data[field + 3] << 24;
    if (!at || at > size || size - at < 128 || memcmp(data + at, "MDLS", 4))
        return NULL;
    return gt4_model_decode_world(data + at, size - at, NULL);
}

/* ---- a course's light ----------------------------------------------------- */

static uint32_t rd32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

/* Env0's lights, reflection colour and fog (race_view.c: course_lights,
   course_env_colour, course_fog). turn: the reflected sky's, degrees. */
static void read_light(const uint8_t *data, size_t size, dcm_light *l, float turn[2])
{
    memset(l, 0, sizeof *l);
    l->env_tex = -1;
    uint32_t env = size >= 0x84 ? rd32(data + 0x80) : 0;
    if (!env || env > size || size - env < 0xAD0 || memcmp(data + env, "Env0", 4))
        return;
    const uint8_t *e = data + env;
    float k[8], scale[2], c[3];
    memcpy(scale, e + 0x38, 8);
    uint32_t flags = rd32(e + 0x10);
    l->time_zone = flags & 0x80000 ? 2 : flags & 0x8000 ? 1 : 0;
    memcpy(&l->glow_alpha, e + 0x58, 4);
    memcpy(k, e + 0x30, 12);
    float fix = k[2] * 128;
    fix = fix < 0 ? 0 : fix > 255 ? 255 : (float)(int)fix;
    l->env_color[0] = k[1] * fix / 128;
    l->env_color[1] = k[1] * k[0] * fix / 128;
    memcpy(&turn[0], e + 0x48, 4);
    memcpy(&turn[1], e + 0x28, 4);
    memcpy(c, e + 0x60, 12);
    memcpy(&l->fog_distance, e + 0x70, 4);
    memcpy(&l->fog_max, e + 0x74, 4);
    float q = scale[0] * scale[1];
    for (int i = 0; i < 3; i++) {
        float v = c[i] / (q > 0 ? q : 1);
        l->fog_rgb[i] = (float)(int)((v < 0 ? 0 : v > 1 ? 1 : v) * 255) / 255 * 2;
    }
}

/* Env0's car shadow (race_view.c: course_shadow). */
static void read_shadow(const uint8_t *data, size_t size, dcm_light *l)
{
    uint32_t env = size >= 0x84 ? rd32(data + 0x80) : 0;
    if (!env || env > size || size - env < 0xABC || memcmp(data + env, "Env0", 4))
        return;
    float c[4], t[3], f[3], scale;
    const float d = 3.14159265f / 180;
    memcpy(c, data + env + 0xA60, 16);
    memcpy(t, data + env + 0xA70, 12);
    memcpy(f, data + env + 0xAB0, 12);
    memcpy(&scale, data + env + 0x38, 4);
    if (!(scale > 0))
        return;
    float fix = scale * 128;
    fix = fix > 255 ? 255 : (float)(int)fix;
    for (int i = 0; i < 3; i++)
        l->shadow_rgb[i] = c[i] / scale * fix / 128;
    l->shadow_alpha = c[3];
    l->shadow_sun = f[0];
    l->shadow_shade = f[2];
    float a = -t[0] * d, b = -t[1] * d;
    l->shadow_way[0] = sinf(b) * cosf(a) * t[2];
    l->shadow_way[1] = -sinf(a) * t[2];
    l->shadow_way[2] = cosf(b) * cosf(a) * t[2];
}

/* The bytes a checked Vls0 block reaches: its tables and lists. */
static size_t vision_extent(const uint8_t *d)
{
    unsigned cells = (unsigned)(d[0x10] | d[0x11] << 8) * (unsigned)(d[0x12] | d[0x13] << 8);
    size_t grid = rd32(d + 0x14), count = rd32(d + 0x30), nodes = rd32(d + 0x34);
    size_t end = grid + cells * 4;
    if (nodes + count * 16 > end)
        end = nodes + count * 16;
    for (size_t i = 0; i < count; i++) {
        size_t list = rd32(d + nodes + i * 16);
        size_t e = list + 2 + (size_t)(d[list] | d[list + 1] << 8) * 2;
        end = e > end ? e : end;
    }
    for (unsigned i = 0; i < cells; i++) {
        size_t at = rd32(d + grid + i * 4);
        while (rd32(d + at))
            at += 4;
        end = at + 4 > end ? at + 4 : end;
    }
    return end;
}

/* Where the ray from o along d meets the triangle: distance or -1. */
static float ray_triangle(const gt4_triangle *t, const float o[3], const float d[3], float *u, float *v)
{
    float a[3], b[3], p[3], s[3], q[3];
    for (int k = 0; k < 3; k++) {
        a[k] = t->v[1].p[k] - t->v[0].p[k];
        b[k] = t->v[2].p[k] - t->v[0].p[k];
        s[k] = o[k] - t->v[0].p[k];
    }
    p[0] = d[1] * b[2] - d[2] * b[1], p[1] = d[2] * b[0] - d[0] * b[2], p[2] = d[0] * b[1] - d[1] * b[0];
    float det = a[0] * p[0] + a[1] * p[1] + a[2] * p[2];
    if (fabsf(det) < 1e-12f)
        return -1;
    *u = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) / det;
    if (*u < 0 || *u > 1)
        return -1;
    q[0] = s[1] * a[2] - s[2] * a[1], q[1] = s[2] * a[0] - s[0] * a[2], q[2] = s[0] * a[1] - s[1] * a[0];
    *v = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) / det;
    if (*v < 0 || *u + *v > 1)
        return -1;
    return (b[0] * q[0] + b[1] * q[1] + b[2] * q[2]) / det;
}

/* The triangle's colour at a hit, 0..1 and alpha, not doubled (as the PS2
   has the reflection picture in memory). */
static void shade(const gt4_model *m, const gt4_triangle *t, float u, float v, float out[4])
{
    const gt4_vertex *a = &t->v[0], *b = &t->v[1], *c = &t->v[2];
    float w = 1 - u - v;
    const tex1_image *im = t->texture >= 0 && t->texture < m->ntextures ? &m->textures[t->texture] : NULL;
    for (int k = 0; k < 3; k++)
        out[k] = (a->rgb[k] * w + b->rgb[k] * u + c->rgb[k] * v) * (im ? 1 : 0.5f);
    out[3] = a->alpha * w + b->alpha * u + c->alpha * v;
    if (im && im->rgba) {
        float s = a->uv[0] * w + b->uv[0] * u + c->uv[0] * v, r = a->uv[1] * w + b->uv[1] * u + c->uv[1] * v;
        const uint8_t *p = im->rgba + (texel_at(image_v(im, r), im->height, im->wrap_v) * im->width +
                                       texel_at(image_u(im, s), im->width, im->wrap_u)) * 4;
        for (int k = 0; k < 4; k++)
            out[k] *= p[k] / 255.0f;
    }
    for (int k = 0; k < 4; k++)
        out[k] = out[k] < 0 ? 0 : out[k] > 1 ? 1 : out[k];
}

/* The surroundings the cars reflect, seen from `from`: the course's
   reflection scenery (+0x14) before its reflected sky (+0x5C). The PC draws
   them around each car every frame; here one picture serves the course. */
enum { ENV_SIZE = 128 };
static int bake_env(gt4_model *scenery, gt4_model *sky, const float from[3], const float turn[2], tex1_image *im)
{
    memset(im, 0, sizeof *im);
    if ((!scenery && !sky) || !(im->rgba = malloc(ENV_SIZE * ENV_SIZE * 4)))
        return 0;
    im->width = im->height = im->tex_w = im->tex_h = ENV_SIZE;
    const float deg = 3.14159265f / 180, zero[3] = {0, 0, 0};
    float cx = cosf(turn[0] * deg), sx = sinf(turn[0] * deg), cy = cosf(turn[1] * deg), sy = sinf(turn[1] * deg);
    const float r[9] = {cy, 0, sy, sx * sy, cx, -sx * cy, -cx * sy, sx, cx * cy}; /* Rx * Ry */
    for (int y = 0; y < ENV_SIZE; y++)
        for (int x = 0; x < ENV_SIZE; x++) {
            float px = ((x + .5f) / ENV_SIZE * 2 - 1) / DCM_ENV_SCALE, pz = ((y + .5f) / ENV_SIZE * 2 - 1) / DCM_ENV_SCALE;
            float q = px * px + pz * pz, d[3] = {2 * px / (1 + q), (1 - q) / (1 + q), 2 * pz / (1 + q)};
            float c[3] = {0, 0, 0}, best = 1e30f, u, v, hit[4];
            for (int t = 0; scenery && t < scenery->count; t++) {
                float at = ray_triangle(&scenery->triangles[t], from, d, &u, &v);
                if (at <= 0.05f || at >= best)
                    continue;
                shade(scenery, &scenery->triangles[t], u, v, hit);
                if (hit[3] < 0.5f)
                    continue;
                best = at;
                memcpy(c, hit, sizeof c);
            }
            if (best > 1e29f && sky) { /* its layers in their order */
                float s[3];
                for (int k = 0; k < 3; k++) /* into the turned sky: the transpose */
                    s[k] = r[k] * d[0] + r[3 + k] * d[1] + r[6 + k] * d[2];
                for (int t = 0; t < sky->count; t++) {
                    if (ray_triangle(&sky->triangles[t], zero, s, &u, &v) <= 0)
                        continue;
                    shade(sky, &sky->triangles[t], u, v, hit);
                    float a = sky->triangles[t].blend_enabled ? hit[3] : 1;
                    for (int k = 0; k < 3; k++)
                        c[k] = c[k] * (1 - a) + hit[k] * a;
                }
            }
            uint8_t *o = im->rgba + (y * ENV_SIZE + x) * 4;
            for (int k = 0; k < 3; k++)
                o[k] = (uint8_t)(c[k] * 255 + 0.5f);
            o[3] = 255;
        }
    fprintf(stderr, "dcmesh: reflection map from %d scenery and %d sky triangles\n",
            scenery ? scenery->count : 0, sky ? sky->count : 0);
    gt4_model_free(scenery);
    gt4_model_free(sky);
    return 1;
}

/* ---- the course ----------------------------------------------------------- */


/* Writes the sets, keeping the textures some triangle uses. */
/* DCMESH_STATS=1: triangles by draw state (blend on, GS ALPHA, alpha test,
   kind), with vertex colour, vertex alpha and texture alpha ranges. */

static void print_stats(const gt4_model *m, const char *what)
{
    if (!m || !getenv("DCMESH_STATS"))
        return;
    enum { MAXK = 256 };
    struct {
        unsigned key, tris, tex[3], untex;
        float rgb[3], amin, amax;
    } k[MAXK];
    int nk = 0;
    int *cls = malloc(sizeof(int) * (size_t)(m->ntextures + 1));
    for (int i = 0; i < m->ntextures; i++)
        cls[i] = tex_alpha_class(&m->textures[i]);
    for (int t = 0; t < m->count; t++) {
        const gt4_triangle *tri = &m->triangles[t];
        unsigned key = (unsigned)tri->blend_enabled << 24 | (unsigned)tri->state.blend << 16 |
                       (unsigned)tri->state.alpha_test << 8 | tri->kind;
        int i = 0;
        while (i < nk && k[i].key != key)
            i++;
        if (i == nk) {
            if (nk == MAXK)
                continue;
            memset(&k[nk], 0, sizeof k[nk]);
            k[nk].key = key;
            k[nk].amin = 1e9f;
            k[nk].amax = -1e9f;
            nk++;
        }
        k[i].tris++;
        if (tri->texture >= 0 && tri->texture < m->ntextures)
            k[i].tex[cls[tri->texture]]++;
        else
            k[i].untex++;
        for (int v = 0; v < 3; v++) {
            for (int c = 0; c < 3; c++)
                k[i].rgb[c] += tri->v[v].rgb[c] / 3;
            if (tri->v[v].alpha < k[i].amin)
                k[i].amin = tri->v[v].alpha;
            if (tri->v[v].alpha > k[i].amax)
                k[i].amax = tri->v[v].alpha;
        }
    }
    fprintf(stderr, "stats %s: blend alpha(A B C D) atest kind | tris | rgb avg | valpha | tex opaque/onoff/partial/none\n", what);
    for (int i = 0; i < nk; i++) {
        unsigned b = k[i].key >> 16 & 255;
        fprintf(stderr, "  %u  %u%u%u%u  %u  %u | %6u | %.2f %.2f %.2f | %.2f..%.2f | %u/%u/%u/%u\n",
                k[i].key >> 24, b & 3, b >> 2 & 3, b >> 4 & 3, b >> 6 & 3, k[i].key >> 8 & 255,
                k[i].key & 255, k[i].tris, k[i].rgb[0] / k[i].tris, k[i].rgb[1] / k[i].tris,
                k[i].rgb[2] / k[i].tris, k[i].amin, k[i].amax, k[i].tex[0], k[i].tex[1], k[i].tex[2],
                k[i].untex);
    }
    free(cls);
}

/* ---- packing a course's sets ------------------------------------------------ */

typedef struct {
    int v[3], used;
    int next[3]; /* the next triangle with edge k's hash */
} strip_tri;

static uint32_t hash_bytes(const void *p, size_t n)
{
    uint32_t h = 2166136261u;
    for (const uint8_t *b = p; n--; b++)
        h = (h ^ *b) * 16777619u;
    return h ^ h >> 15;
}

typedef struct {
    strip_tri *t;
    int n, *head, *vert_of; /* vert_of: strip vertices under way */
    uint32_t mask;
    int either; /* two-sided: an edge fits both ways */
} strip_job;

static int edge_slot(const strip_job *j, int a, int b)
{
    uint32_t h = (uint32_t)a * 73856093u ^ (uint32_t)b * 19349663u;
    return (int)((h ^ h >> 16) & j->mask);
}

/* an unused triangle with the directed edge a, b; its third vertex in *c */
static int find_tri(const strip_job *j, int a, int b, int mark, int *c)
{
    for (int flip = 0; flip <= j->either; flip++) {
        int x = flip ? b : a, y = flip ? a : b;
        for (int e = j->head[edge_slot(j, x, y)]; e >= 0; e = j->t[e / 3].next[e % 3]) {
            const strip_tri *t = &j->t[e / 3];
            int k = e % 3;
            if (t->used != 1 && t->used != mark && t->v[k] == x && t->v[(k + 1) % 3] == y) {
                *c = t->v[(k + 2) % 3];
                return e / 3;
            }
        }
    }
    return -1;
}

/* the strip from triangle t turned by r, its triangles marked; out NULL: only how long */
static int grow(strip_job *j, int t, int r, int mark, int *out)
{
    int a = j->t[t].v[(r + 1) % 3], b = j->t[t].v[(r + 2) % 3], n = 3, c;
    if (out)
        out[0] = j->t[t].v[r], out[1] = a, out[2] = b;
    j->t[t].used = mark;
    while (n < 4000 && (t = n & 1 ? find_tri(j, b, a, mark, &c) : find_tri(j, a, b, mark, &c)) >= 0) {
        j->t[t].used = mark;
        if (out)
            out[n] = c;
        n++;
        a = b;
        b = c;
    }
    return n;
}

/* Longer strips for the run of strips from..to of one kind: the same triangles in
   another order. Writes over them; returns how many strips and *nv vertices. */
static int restrip(dcm_strip *s, int count, dcm_vert *v, int nv, int *out_nv)
{
    dcm_strip key = s[0];
    int max = nv - 2 * count, ns = 0, at = 0, n = 0, slots = 64;
    while (slots < max * 4)
        slots <<= 1;
    dcm_vert *uniq = malloc(sizeof *uniq * (size_t)nv), *made = malloc(sizeof *made * (size_t)max * 3 + 1);
    int *id = malloc(sizeof *id * (size_t)nv), *table = malloc(sizeof *table * (size_t)slots),
        *seq = malloc(sizeof *seq * ((size_t)max + 4)), *lens = malloc(sizeof *lens * ((size_t)max + 1)),
        nu = 0;
    strip_job j = {.t = calloc((size_t)max + 1, sizeof *j.t), .head = malloc(sizeof *j.head * (size_t)slots),
                   .mask = (uint32_t)slots - 1, .either = !(key.flags & DCM_STRIP_CULL)};
    if (!uniq || !made || !id || !table || !seq || !lens || !j.t || !j.head)
        exit(1);
    memset(table, -1, sizeof *table * (size_t)slots);
    memset(j.head, -1, sizeof *j.head * (size_t)slots);
    for (int i = 0; i < nv; i++) {
        uint32_t h = hash_bytes(&v[i], sizeof v[i]) & j.mask;
        while (table[h] >= 0 && memcmp(&uniq[table[h]], &v[i], sizeof v[i]))
            h = (h + 1) & j.mask;
        if (table[h] < 0) {
            table[h] = nu;
            uniq[nu++] = v[i];
        }
        id[i] = table[h];
    }
    for (int k = 0, first = 0; k < count; first += s[k++].len)
        for (int i = 0; i + 2 < s[k].len; i++) {
            int a = id[first + i + (i & 1)], b = id[first + i + !(i & 1)], c = id[first + i + 2];
            if (!memcmp(&uniq[a], &uniq[b], 12) || !memcmp(&uniq[b], &uniq[c], 12) ||
                !memcmp(&uniq[a], &uniq[c], 12))
                continue; /* no area */
            j.t[j.n++] = (strip_tri){.v = {a, b, c}};
        }
    for (int t = 0; t < j.n; t++)
        for (int k = 0; k < 3; k++) {
            int h = edge_slot(&j, j.t[t].v[k], j.t[t].v[(k + 1) % 3]);
            j.t[t].next[k] = j.head[h];
            j.head[h] = t * 3 + k;
        }
    int mark = 2;
    for (int round = 0; round < 2; round++) /* from the edges of the surface, then the rest */
        for (int t = 0; t < j.n; t++) {
            if (j.t[t].used == 1)
                continue;
            int near = 0, c;
            for (int k = 0; k < 3 && !round; k++) {
                int e = find_tri(&j, j.t[t].v[(k + 1) % 3], j.t[t].v[k], 1, &c);
                near += e >= 0 && e != t;
            }
            if (!round && near > 1)
                continue;
            int best = 0, len = 0;
            for (int r = 0; r < 3; r++) {
                int got = grow(&j, t, r, ++mark, NULL);
                if (got > len)
                    len = got, best = r;
            }
            n = grow(&j, t, best, 1, seq);
            lens[ns++] = n;
            for (int i = 0; i < n; i++)
                made[at++] = uniq[seq[i]];
        }
    if (at < nv) {
        memcpy(v, made, sizeof *made * (size_t)at);
        for (int i = 0; i < ns; i++) {
            s[i] = key;
            s[i].len = (uint16_t)lens[i];
        }
    } else /* the game's own were as good */
        ns = count, at = nv;
    free(lens);
    free(uniq), free(made), free(id), free(table), free(seq), free(j.t), free(j.head);
    *out_nv = at;
    return ns;
}

/* Each group onto its grid, its strips made longer, what is not drawn left out. */
static dcm_grid *pack_set(set_out *o)
{
    dcm_grid *grid = calloc(o->ng + 1, sizeof *grid);
    unsigned ns = 0, nv = 0, ng = 0;
    /* apart from what is still to be read: a run may come out as more strips */
    dcm_strip *strips = malloc(sizeof *strips * (o->nv + 1));
    dcm_vert *verts_out = malloc(sizeof *verts_out * ((size_t)o->nv * 3 + 1));
    if (!strips || !verts_out)
        exit(1);
    for (unsigned gi = 0; grid && gi < o->ng; gi++) {
        dcm_group g = o->g[gi];
        dcm_grid *q = &grid[ng];
        dcm_vert *v = o->v + g.first_vert;
        float ext = 0, uv = 0;
        for (int k = 0; k < 3; k++)
            ext = fmaxf(ext, g.hi[k] - g.lo[k]);
        for (unsigned i = 0; i < g.nverts; i++)
            uv = fmaxf(uv, fmaxf(fabsf(v[i].u), fabsf(v[i].v)));
        q->step = 1 / 256.f;
        while (ext > q->step * 65000)
            q->step *= 2;
        q->uv_step = 1 / 4096.f;
        while (uv > q->uv_step * 32000)
            q->uv_step *= 2;
        for (int k = 0; k < 3; k++)
            q->origin[k] = floorf(g.lo[k] / q->step) * q->step;
        for (unsigned i = 0; i < g.nverts; i++) {
            for (int k = 0; k < 3; k++)
                (&v[i].x)[k] = q->origin[k] + roundf(((&v[i].x)[k] - q->origin[k]) / q->step) * q->step + 0.f;
            v[i].u = roundf(v[i].u / q->uv_step) * q->uv_step + 0.f;
            v[i].v = roundf(v[i].v / q->uv_step) * q->uv_step + 0.f;
        }
        unsigned from = ns, vfrom = nv, at = g.first_vert;
        for (unsigned si = 0; si < g.nstrips;) {
            const dcm_strip *s = &o->s[g.first_strip + si];
            unsigned run = 0, verts = 0;
            while (si + run < g.nstrips && s[run].tex == s->tex && s[run].flags == s->flags &&
                   s[run].blend == s->blend && s[run].fixed_alpha == s->fixed_alpha)
                verts += s[run++].len;
            if (!(s->flags & DCM_STRIP_DEST_ALPHA)) {
                int made = 0;
                memcpy(strips + ns, s, run * sizeof *s);
                memcpy(verts_out + nv, o->v + at, verts * sizeof *o->v);
                ns += (unsigned)restrip(strips + ns, (int)run, verts_out + nv, (int)verts, &made);
                nv += (unsigned)made;
            }
            at += verts;
            si += run;
        }
        if (ns == from)
            continue;
        g.first_strip = from;
        g.nstrips = ns - from;
        g.first_vert = vfrom;
        g.nverts = nv - vfrom;
        o->g[ng++] = g;
    }
    free(o->s);
    free(o->v);
    o->s = strips;
    o->v = verts_out;
    o->ng = ng;
    o->ns = ns;
    o->nv = nv;
    return grid;
}

static int write_packed(FILE *f, const set_out *o, const dcm_grid *grid)
{
    enum { SLOTS = 1 << 18 };
    dcm_set ds = {o->ng, o->ns, o->nv, 0};
    uint32_t *colour = malloc(65536 * 4), n = 0;
    int *table = malloc(SLOTS * sizeof *table);
    dcm_pvert *p = malloc(sizeof *p * (o->nv + 1));
    int ok = colour && table && p;
    if (ok)
        memset(table, -1, SLOTS * sizeof *table);
    for (unsigned gi = 0; ok && gi < o->ng; gi++)
        for (unsigned i = o->g[gi].first_vert; ok && i < o->g[gi].first_vert + o->g[gi].nverts; i++) {
            const dcm_vert *v = &o->v[i];
            uint32_t h = hash_bytes(&v->argb, 4) & (SLOTS - 1);
            while (table[h] >= 0 && colour[table[h]] != v->argb)
                h = (h + 1) & (SLOTS - 1);
            if (table[h] < 0) {
                if (n == 65536) {
                    fprintf(stderr, "dcmesh: too many colours\n");
                    ok = 0;
                    break;
                }
                table[h] = (int)n;
                colour[n++] = v->argb;
            }
            for (int k = 0; k < 3; k++)
                p[i].p[k] = (uint16_t)lrintf(((&v->x)[k] - grid[gi].origin[k]) / grid[gi].step);
            p[i].uv[0] = (int16_t)lrintf(v->u / grid[gi].uv_step);
            p[i].uv[1] = (int16_t)lrintf(v->v / grid[gi].uv_step);
            p[i].colour = (uint16_t)table[h];
        }
    ok = ok && fwrite(&ds, sizeof ds, 1, f) == 1 && fwrite(o->g, sizeof *o->g, o->ng, f) == o->ng &&
         fwrite(o->s, sizeof *o->s, o->ns, f) == o->ns && fwrite(grid, sizeof *grid, o->ng, f) == o->ng &&
         fwrite(&n, 4, 1, f) == 1 && fwrite(colour, 4, n, f) == n && fwrite(p, sizeof *p, o->nv, f) == o->nv;
    free(colour);
    free(table);
    free(p);
    return ok;
}

/* ---- cars in plain colours ---------------------------------------------------

   Most of a car's pictures are paint, plastic or glass of nearly one colour,
   which VQ makes blotchy. A triangle no small part of which is far from colours
   in its corners, in any of the car's paints, has them there (DCM_STRIP_PAINTED);
   where it has a reflection too the two are one (the PVR adds an offset colour to
   the map). With holes in it the picture's shape alone stays, in white. Of the
   textures only what the other triangles show is kept, packed
   into small pages. */
#define PLAIN_VERSION 1 /* of the notes in tex_dir: raise it with any change to plain_decide */
#ifndef PLAIN_LIMIT
#define PLAIN_CELL .06f
#define PLAIN_LIMIT 12.0f /* how far from plain, of 255, as stored */
#endif
enum { CELL = 4, MARGIN = 2, PAGE_BLOCKS = 320 }; /* texels: a page is put together in cells */

static struct { /* for the car being made, the same for all of its paints (plain_measure) */
    unsigned nv;
    int ntex;
    uint8_t *plain;  /* by a triangle's first vertex: 1 plain, 2 but for its holes */
    uint8_t *varies; /* textures another paint has otherwise */
} look_at;
static uint8_t **made_pages; /* the last car's, uses[] points at them */
static tex1_image **made_images;
static int nmade;

/* The size pictures are looked at and packed in: their own, or what they are
   stored at when that is less. */
static int kept_w(const tex1_image *im)
{
    return im->width > tex_max ? tex_max : im->width;
}
static int kept_h(const tex1_image *im)
{
    return im->height > tex_max ? tex_max : im->height;
}

static int make_texel(const tex_use *q, int x, int y, float out[4])
{
    const tex1_image *im = q->im;
    const int w = kept_w(im), h = kept_h(im);
    x = texel_at(((float)x + .5f) / (float)w, w, im->wrap_u);
    y = texel_at(((float)y + .5f) / (float)h, h, im->wrap_v);
    int x0 = x * im->width / w, x1 = (x + 1) * im->width / w, y0 = y * im->height / h, y1 = (y + 1) * im->height / h;
    int i = y0 * im->width + x0;
    int hole = (q->mode == TEX_CUT || q->mode == TEX_MASK) && !alpha_passes(im, i, q->func, q->ref);
    float sum[4] = {0}, weight = 0;
    if (q->mode == TEX_CUT || q->mode == TEX_MASK)
        x1 = x0 + 1, y1 = y0 + 1;
    for (int b = y0; b < y1; b++) /* made smaller: the mean, as tex_start */
        for (int a = x0; a < x1; a++) {
            const uint8_t *c = im->rgba + ((size_t)b * im->width + a) * 4;
            float m = q->mode == TEX_BLEND ? c[3] : 1;
            for (int k = 0; k < 3; k++)
                sum[k] += c[k] * m;
            sum[3] += c[3];
            weight += m;
        }
    for (int k = 0; k < 4; k++) {
        float v = k == 3 ? sum[3] / (float)((x1 - x0) * (y1 - y0)) * q->again
                  : (weight > 0 ? sum[k] / weight : im->rgba[i * 4 + k]) * q->gain;
        out[k] = k == 3 && q->mode != TEX_BLEND ? (hole ? 0 : 255) : q->mode == TEX_MASK ? 255 : v > 255 ? 255 : v;
    }
    return !hole;
}

/* The pictures' texels as made, by place in uses[], while triangles are looked at */
static struct texels {
    const tex1_image *im;
    float (*at)[5]; /* [4]: no hole */
} *seen;
static int nseen;
static void forget_texels(void)
{
    for (int i = 0; i < nseen; i++)
        free(seen[i].at);
    free(seen);
    seen = NULL;
    nseen = 0;
}

/* a texel as it is stored; 0: a hole */
static int plain_texel(const tex_use *q, int x, int y, float out[4])
{
    const int i = (int)(q - uses), w = kept_w(q->im), h = kept_h(q->im);
    if (i >= nseen) {
        seen = realloc(seen, sizeof *seen * (size_t)(i + 1));
        if (!seen)
            exit(1);
        memset(seen + nseen, 0, sizeof *seen * (size_t)(i + 1 - nseen));
        nseen = i + 1;
    }
    if (seen[i].im != q->im) {
        free(seen[i].at);
        seen[i].im = q->im;
        seen[i].at = malloc(sizeof *seen[i].at * (size_t)(w * h));
        if (!seen[i].at)
            exit(1);
        for (int k = 0; k < w * h; k++)
            seen[i].at[k][4] = (float)make_texel(q, k % w, k / w, seen[i].at[k]);
    }
    if ((unsigned)x >= (unsigned)w)
        x = texel_at(((float)x + .5f) / (float)w, w, q->im->wrap_u);
    if ((unsigned)y >= (unsigned)h)
        y = texel_at(((float)y + .5f) / (float)h, h, q->im->wrap_v);
    const float *c = seen[i].at[y * w + x];
    memcpy(out, c, 4 * sizeof *out);
    return c[4] != 0;
}

/* the texels of a triangle, in those of the image */
typedef struct {
    float p[3][2], det;
    int x0, x1, y0, y1;
} uv_tri;
static int uv_open(const tex_use *q, const dcm_vert *v, uv_tri *t)
{
    float lo[2] = {1e9f, 1e9f}, hi[2] = {-1e9f, -1e9f};
    for (int i = 0; i < 3; i++) {
        t->p[i][0] = v[i].u * (float)kept_w(q->im);
        t->p[i][1] = v[i].v * (float)kept_h(q->im);
        for (int k = 0; k < 2; k++) {
            lo[k] = fminf(lo[k], t->p[i][k]);
            hi[k] = fmaxf(hi[k], t->p[i][k]);
        }
    }
    if (!(lo[0] > -30000 && lo[1] > -30000 && hi[0] < 30000 && hi[1] < 30000) ||
        (hi[0] - lo[0]) * (hi[1] - lo[1]) > 400000)
        return 0;
    t->x0 = (int)floorf(lo[0]), t->x1 = (int)ceilf(hi[0]);
    t->y0 = (int)floorf(lo[1]), t->y1 = (int)ceilf(hi[1]);
    t->det = (t->p[1][0] - t->p[0][0]) * (t->p[2][1] - t->p[0][1]) -
             (t->p[2][0] - t->p[0][0]) * (t->p[1][1] - t->p[0][1]);
    return 1;
}
static int uv_weights(const uv_tri *t, int x, int y, float w[3])
{
    if (fabsf(t->det) < 1e-6f)
        return 0;
    float px = (float)x + .5f - t->p[0][0], py = (float)y + .5f - t->p[0][1];
    w[1] = (px * (t->p[2][1] - t->p[0][1]) - (t->p[2][0] - t->p[0][0]) * py) / t->det;
    w[2] = ((t->p[1][0] - t->p[0][0]) * py - px * (t->p[1][1] - t->p[0][1])) / t->det;
    w[0] = 1 - w[1] - w[2];
    return w[0] >= 0 && w[1] >= 0 && w[2] >= 0;
}

/* A triangle that shows a line of the picture, or next to nothing of it: places
   on it, evenly, are looked at, not texels. 0: it has texels enough. */
static int uv_thin(const uv_tri *t)
{
    float l = 0;
    for (int i = 0; i < 3; i++)
        l = fmaxf(l, hypotf(t->p[(i + 1) % 3][0] - t->p[i][0], t->p[(i + 1) % 3][1] - t->p[i][1]));
    if (fabsf(t->det) >= l * 1.5f && fabsf(t->det) >= 8) /* 1.5 texels wide at least */
        return 0;
    int n = (int)ceilf(l * 2);
    return n < 4 ? 4 : n > 48 ? 48 : n;
}
static int floor_int(float f)
{
    int i = (int)f;
    return i - (f < (float)i);
}
static void thin_place(const uv_tri *t, int n, int i, int j, float w[3], int *x, int *y)
{
    w[0] = ((float)i + 1 / 3.f) / (float)n;
    w[1] = ((float)j + 1 / 3.f) / (float)n;
    w[2] = 1 - w[0] - w[1];
    *x = floor_int(t->p[0][0] * w[0] + t->p[1][0] * w[1] + t->p[2][0] * w[2]);
    *y = floor_int(t->p[0][1] * w[0] + t->p[1][1] * w[1] + t->p[2][1] * w[2]);
}

/* strip_of[v]: whose triangle vertex v starts, -1 none */
static int *plain_strips(const set_out *o)
{
    int *of = malloc((o->nv + 1) * sizeof *of);
    unsigned at = 0;
    for (unsigned s = 0; of && s < o->ns; at += o->s[s++].len)
        for (unsigned k = 0; k < o->s[s].len; k++)
            of[at + k] = k + 2 < o->s[s].len ? (int)s : -1;
    return of;
}

static int has_picture(const set_out *o, int s, int n)
{
    return s >= 0 && o->s[s].tex >= 0 && o->s[s].tex < n && uses[o->s[s].tex].im->rgba &&
           !(o->s[s].flags & (DCM_STRIP_ENV | DCM_STRIP_DEST_ALPHA));
}

/* The same place on the same picture: one colour. key[v] is the first such vertex. */
static unsigned *plain_keys(const set_out *o)
{
    unsigned slots = 64;
    while (slots < o->nv * 3)
        slots <<= 1;
    unsigned *key = malloc((o->nv + 1) * sizeof *key), *table = calloc(slots, sizeof *table);
    int16_t *tex = malloc((o->nv + 1) * sizeof *tex);
    unsigned at = 0;
    if (!key || !table || !tex)
        exit(1);
    for (unsigned s = 0; s < o->ns; at += o->s[s++].len)
        for (unsigned k = 0; k < o->s[s].len; k++)
            tex[at + k] = o->s[s].tex;
    for (unsigned v = 0; v < o->nv; v++) {
        unsigned h = (hash_bytes(&o->v[v], offsetof(dcm_vert, argb)) ^ hash_bytes(o->n[v], 3) * 31u ^
                      (unsigned)tex[v] * 2654435761u) & (slots - 1);
        while (table[h]) {
            unsigned a = table[h] - 1;
            if (tex[a] == tex[v] && !memcmp(&o->v[a], &o->v[v], offsetof(dcm_vert, argb)) &&
                !memcmp(o->n[a], o->n[v], 3))
                break;
            h = (h + 1) & (slots - 1);
        }
        if (!table[h])
            table[h] = v + 1;
        key[v] = table[h] - 1;
    }
    free(table);
    free(tex);
    return key;
}

/* The colours (0..255, by key) with which the triangles of mask come closest to
   their pictures; NULL: all triangles. */
static void plain_fit(const set_out *o, int n, const int *of, const unsigned *key, const uint8_t *mask, float (*c)[4])
{
    float (*add)[5] = calloc(o->nv + 1, sizeof *add);
    if (!add)
        exit(1);
    memset(c, 0, (o->nv + 1) * sizeof *c);
    for (int round = 0; round < 8; round++) {
        memset(add, 0, (o->nv + 1) * sizeof *add);
        for (unsigned t = 0; t < o->nv; t++) {
            uv_tri q;
            if ((mask && !mask[t]) || !has_picture(o, of[t], n) || !uv_open(&uses[o->s[of[t]].tex], &o->v[t], &q))
                continue;
            const tex_use *im = &uses[o->s[of[t]].tex];
            const int step = fabsf(q.det) > 1024 ? 2 : 1, thin = uv_thin(&q);
            for (int y = thin ? 0 : q.y0; y < (thin ? thin : q.y1); y += step)
                for (int x = thin ? 0 : q.x0; x < (thin ? thin - y : q.x1); x += step) {
                    float w[3], p[4], much = thin ? fmaxf(fabsf(q.det), .02f) / (float)(thin * thin) : 1;
                    int tx = x, ty = y;
                    if (thin)
                        thin_place(&q, thin, x, y, w, &tx, &ty);
                    else if (!uv_weights(&q, x, y, w))
                        continue;
                    if (!plain_texel(im, tx, ty, p))
                        continue;
                    for (int k = 0; k < 4; k++)
                        for (int i = 0; i < 3 && round; i++)
                            p[k] -= c[key[t + (unsigned)i]][k] * w[i];
                    for (int i = 0; i < 3; i++) {
                        float *a = add[key[t + (unsigned)i]], m = (round ? w[i] : w[i] * w[i]) * much;
                        for (int k = 0; k < 4; k++)
                            a[k] += p[k] * m;
                        a[4] += m;
                    }
                }
        }
        for (unsigned v = 0; v < o->nv; v++)
            for (int k = 0; k < 4 && add[v][4] > 0; k++) {
                c[v][k] += add[v][k] / add[v][4];
                c[v][k] = c[v][k] < 0 ? 0 : c[v][k] > 255 ? 255 : c[v][k];
            }
    }
    free(add);
}

/* how far a triangle's picture is from them: its worst cell; holes: how many texels */
static float plain_score(const set_out *o, unsigned t, int tex, const unsigned *key, float (*c)[4], int *holes)
{
    static float (*cell)[5];
    static size_t cap;
    uv_tri q;
    *holes = 0;
    if (!uv_open(&uses[tex], &o->v[t], &q))
        return INFINITY;
    const int thin = uv_thin(&q);
    float worst = 0, all[5] = {0};
    for (int y = 0; y < thin; y++)
        for (int x = 0; x < thin - y; x++) {
            float w[3], p[4];
            int tx, ty;
            thin_place(&q, thin, x, y, w, &tx, &ty);
            if (!plain_texel(&uses[tex], tx, ty, p))
                ++*holes;
            else
                for (int k = 0; k < 4; k++)
                    worst = fmaxf(worst, fabsf(p[k] - c[key[t]][k] * w[0] - c[key[t + 1]][k] * w[1] - c[key[t + 2]][k] * w[2]));
        }
    if (thin)
        return worst;
    /* a cell is at most 4x4 texels and 6 cm on the car, but for a texel larger than that */
    int at[2] = {2, 2};
    for (int k = 0; k < 2 && fabsf(q.det) > 1e-6f; k++) {
        const dcm_vert *v = &o->v[t];
        const float a = q.p[1][!k] - q.p[0][!k], b = q.p[2][!k] - q.p[0][!k], s = k ? -1 : 1;
        float d[3] = {s * ((v[1].x - v[0].x) * b - (v[2].x - v[0].x) * a) / q.det,
                      s * ((v[1].y - v[0].y) * b - (v[2].y - v[0].y) * a) / q.det,
                      s * ((v[1].z - v[0].z) * b - (v[2].z - v[0].z) * a) / q.det};
        float l = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]); /* a texel's length */
        at[k] = l * 4 <= PLAIN_CELL ? 2 : l * 2 <= PLAIN_CELL ? 1 : 0;
    }
    const int su = at[0], sv = at[1];
    const float few = (float)(1 << (su + sv)) / 4;
    int cx = q.x0 >> su, cy = q.y0 >> sv, cw = (q.x1 >> su) - cx + 1, ch = (q.y1 >> sv) - cy + 1;
    if ((size_t)cw * ch > cap) {
        cap = (size_t)cw * ch;
        free(cell);
        cell = malloc(cap * sizeof *cell);
    }
    if (!cell)
        exit(1);
    memset(cell, 0, (size_t)cw * ch * sizeof *cell);
    for (int y = q.y0; y < q.y1; y++)
        for (int x = q.x0; x < q.x1; x++) {
            float w[3], p[4], *a = cell[((y >> sv) - cy) * cw + (x >> su) - cx];
            if (!uv_weights(&q, x, y, w))
                continue;
            if (!plain_texel(&uses[tex], x, y, p)) {
                ++*holes;
                continue;
            }
            for (int k = 0; k < 4; k++) {
                p[k] -= c[key[t]][k] * w[0] + c[key[t + 1]][k] * w[1] + c[key[t + 2]][k] * w[2];
                a[k] += p[k];
                all[k] += p[k];
            }
            a[4]++;
            all[4]++;
        }
    for (int i = 0; i < cw * ch; i++)
        for (int k = 0; k < 4 && cell[i][4] > 0 && cell[i][4] >= few; k++)
            worst = fmaxf(worst, fabsf(cell[i][k] / cell[i][4]));
    for (int k = 0; k < 4 && all[4] > 0; k++)
        worst = fmaxf(worst, fabsf(all[k] / all[4]));
    return worst;
}

/* which triangles do without their picture, in this paint; those of the pictures in
   known are not looked at and said to */
static uint8_t *plain_decide(const set_out *o, int n, const uint8_t *known)
{
    uint8_t *plain = calloc(o->nv + 1, 1);
    int *of = plain_strips(o);
    unsigned *key = plain_keys(o);
    float (*c)[4] = malloc((o->nv + 1) * sizeof *c);
    if (!plain || !of || !c)
        exit(1);
    uint8_t *look = calloc(o->nv + 1, 1);
    if (!look)
        exit(1);
    for (unsigned t = 0; t < o->nv; t++)
        look[t] = has_picture(o, of[t], n) && !(known && known[o->s[of[t]].tex]);
    for (int round = 0; round < 3; round++) { /* the colours are then of the plain ones alone */
        plain_fit(o, n, of, key, round ? plain : look, c);
        for (unsigned t = 0; t < o->nv; t++) {
            int holes = 0;
            plain[t] = (!round || plain[t]) && look[t] &&
                       plain_score(o, t, o->s[of[t]].tex, key, c, &holes) <= PLAIN_LIMIT * (round == 0 ? 2.5f : round == 1 ? 1.25f : 1);
            plain[t] = plain[t] && holes ? 2 : plain[t];
        }
    }
    for (unsigned t = 0; t < o->nv; t++)
        plain[t] = (uint8_t)(plain[t] ? plain[t] : has_picture(o, of[t], n) && !look[t]);
    free(look);
    free(of);
    free(key);
    free(c);
    forget_texels();
    return plain;
}

/* A few plain triangles among others would only cut the strips: as those beside
   them. Fewer than FEW that hang together go over to what they touch. */
enum { FEW = 4 };
typedef struct {
    unsigned a, b, t;
} tri_edge;
static int by_edge(const void *x, const void *y)
{
    const tri_edge *p = x, *q = y;
    return p->a != q->a ? (p->a < q->a ? -1 : 1) : p->b != q->b ? (p->b < q->b ? -1 : 1) : p->t < q->t ? -1 : p->t > q->t;
}
static int root_of(int *up, int i)
{
    while (up[i] != i)
        i = up[i] = up[up[i]];
    return i;
}
static void plain_smooth(const set_out *o, int n, uint8_t *plain)
{
    int *of = plain_strips(o), *up = malloc((o->nv + 1) * sizeof *up), *size = malloc((o->nv + 1) * sizeof *size);
    unsigned *key = plain_keys(o), ne = 0;
    uint8_t *by = malloc(o->nv + 1);
    tri_edge *e = malloc((size_t)(o->nv * 3 + 1) * sizeof *e);
    if (!of || !up || !size || !by || !e)
        exit(1);
    for (unsigned t = 0; t < o->nv; t++)
        for (unsigned k = 0; k < 3 && has_picture(o, of[t], n); k++) {
            unsigned a = key[t + k], b = key[t + (k + 1) % 3];
            e[ne++] = (tri_edge){a < b ? a : b, a < b ? b : a, t};
        }
    qsort(e, ne, sizeof *e, by_edge);
    for (int round = 0; round < 3; round++) {
        for (unsigned t = 0; t < o->nv; t++)
            up[t] = (int)t, size[t] = 0, by[t] = 255;
        for (unsigned i = 0; i + 1 < ne; i++)
            if (e[i].a == e[i + 1].a && e[i].b == e[i + 1].b && plain[e[i].t] == plain[e[i + 1].t])
                up[root_of(up, (int)e[i].t)] = root_of(up, (int)e[i + 1].t);
        for (unsigned t = 0; t < o->nv; t++)
            size[root_of(up, (int)t)]++;
        for (unsigned i = 0; i + 1 < ne; i++)
            if (e[i].a == e[i + 1].a && e[i].b == e[i + 1].b && plain[e[i].t] != plain[e[i + 1].t])
                for (int k = 0; k < 2; k++) { /* 0: the picture has the last word */
                    int at = root_of(up, (int)e[i + (unsigned)k].t), other = plain[e[i + 1 - (unsigned)k].t];
                    by[at] = (uint8_t)(other < by[at] ? other : by[at]);
                }
        for (unsigned t = 0; t < o->nv; t++) {
            int at = root_of(up, (int)t);
            if (plain[t] && size[at] < FEW && by[at] != 255 && (by[at] != 1 || plain[t] == 1))
                plain[t] = by[at];
        }
    }
    free(of), free(up), free(size), free(key), free(by), free(e);
}

/* a vertex of the same place and normal in triangle t of a strip, -1 none */
static int plain_corner(const set_out *o, unsigned t, unsigned v)
{
    for (unsigned k = 0; k < 3; k++)
        if (!memcmp(&o->v[t + k].x, &o->v[v].x, 12) && !memcmp(o->n[t + k], o->n[v], 3))
            return (int)k;
    return -1;
}

/* For each painted triangle, the reflection that lies on it alone, by its first
   vertex + 1, when it can go into it; gone: those reflections. */
static unsigned *plain_shine(const set_out *o, const int *of, const uint8_t *painted, uint8_t *gone)
{
    unsigned *over = calloc(o->nv + 1, sizeof *over), slots = 64;
    int *part = malloc((o->ns + 1) * sizeof *part);
    while (slots < o->nv * 3)
        slots <<= 1;
    int *head = malloc(slots * sizeof *head), *next = malloc((o->nv + 1) * sizeof *next);
    if (!over || !part || !head || !next)
        exit(1);
    for (unsigned g = 0; g < o->ng; g++)
        for (unsigned s = 0; s < o->g[g].nstrips; s++)
            part[o->g[g].first_strip + s] = (int)o->g[g].model;
#define PLACE(t) ((hash_bytes(&o->v[t].x, 12) + hash_bytes(&o->v[(t) + 1].x, 12) + hash_bytes(&o->v[(t) + 2].x, 12)) & (slots - 1))
    memset(head, -1, slots * sizeof *head);
    for (unsigned t = 0; t < o->nv; t++)
        if (of[t] >= 0 && !(o->s[of[t]].flags & (DCM_STRIP_ENV | DCM_STRIP_DEST_ALPHA))) {
            unsigned h = PLACE(t);
            next[t] = head[h];
            head[h] = (int)t;
        }
    for (unsigned r = 0; r < o->nv; r++) {
        if (of[r] < 0 || !(o->s[of[r]].flags & DCM_STRIP_ENV))
            continue;
        int best = -1, at = -1;
        for (int b = head[PLACE(r)]; b >= 0; b = next[b]) { /* what is drawn last there */
            const dcm_strip *q = &o->s[of[b]];
            int order = q->flags & DCM_STRIP_BLEND ? 2 : q->flags & DCM_STRIP_ALPHA_TEST ? 1 : 0, hit = 1;
            if (part[of[b]] != part[of[r]] || order < best || (order == best && b < at))
                continue;
            for (unsigned k = 0; k < 3 && hit; k++) {
                hit = 0;
                for (int j = 0; j < 3; j++)
                    hit |= !memcmp(&o->v[r + k].x, &o->v[b + j].x, 12);
            }
            if (hit)
                best = order, at = b;
        }
        if (at >= 0) /* two reflections on one: left as they are */
            over[at] = over[at] ? ~0u : r + 1;
    }
#undef PLACE
    for (unsigned t = 0; t < o->nv; t++) {
        unsigned r = over[t];
        over[t] = 0;
        if (!r || r == ~0u || !painted[t] || o->s[of[t]].flags & (DCM_STRIP_LAMP_ON | DCM_STRIP_LAMP_OFF) ||
            (o->s[of[t]].flags & DCM_STRIP_BLEND && o->s[of[t]].blend != 0x44))
            continue;
        const dcm_strip *e = &o->s[of[r - 1]];
        const float *d = e->mat ? o->m[e->mat - 1].diffuse : NULL;
        if (plain_corner(o, r - 1, t) < 0 || plain_corner(o, r - 1, t + 1) < 0 || plain_corner(o, r - 1, t + 2) < 0 ||
            !d || fabsf(d[0] - d[1]) > .02f || fabsf(d[0] - d[2]) > .02f ||
            (e->flags ^ o->s[of[t]].flags) & DCM_STRIP_CULL)
            continue;
        over[t] = r;
        gone[r - 1] = 1;
    }
    free(part);
    free(head);
    free(next);
    return over;
}

/* ---- what is left of the pictures, in pages --------------------------------- */

typedef struct {
    int tex, cells, page, at[2]; /* at: where its box is in the page, in cells */
    int x, y, w, h;              /* its box on the picture, in cells */
    uint8_t *has;                /* w * h: which of them */
} island;
typedef struct {
    int mode, varies, w, h; /* cells */
    float blocks;
    uint8_t *taken;
} page;

static int book_size(int texels)
{
    return texels <= 512 ? 32 : texels <= 1024 ? 64 : texels <= 2048 ? 96 : texels <= 4096 ? 128 : 256;
}
/* has 3: beside it only its own or nothing; taken 2: kept free for that */
static int place_island(page *p, island *a)
{
#define OWN(i, j) ((i) >= 0 && (j) >= 0 && (i) < a->w && (j) < a->h && a->has[(j) * a->w + (i)])
#define BESIDE(n) (x + i + (n) % 3 - 1 < 0 || y + j + (n) / 3 - 1 < 0 || x + i + (n) % 3 - 1 >= p->w || \
                   y + j + (n) / 3 - 1 >= p->h || OWN(i + (n) % 3 - 1, j + (n) / 3 - 1) \
                   ? NULL : &p->taken[(y + j + (n) / 3 - 1) * p->w + x + i + (n) % 3 - 1])
    for (int y = 0; y + a->h <= p->h; y++)
        for (int x = 0; x + a->w <= p->w; x++) {
            int ok = 1;
            for (int j = 0; j < a->h && ok; j++)
                for (int i = 0; i < a->w && ok; i++) {
                    ok = !(OWN(i, j) && p->taken[(y + j) * p->w + x + i]);
                    for (int n = 0; n < 9 && ok && OWN(i, j) && a->has[j * a->w + i] == 3; n++)
                        ok = !BESIDE(n) || *BESIDE(n) != 1;
                }
            if (!ok)
                continue;
            for (int j = 0; j < a->h; j++)
                for (int i = 0; i < a->w; i++) {
                    if (OWN(i, j))
                        p->taken[(y + j) * p->w + x + i] = 1;
                    for (int n = 0; n < 9 && OWN(i, j) && a->has[j * a->w + i] == 3; n++)
                        if (BESIDE(n))
                            *BESIDE(n) = 2;
                }
            a->at[0] = x;
            a->at[1] = y;
            return 1;
        }
#undef BESIDE
#undef OWN
    return 0;
}
static int larger_island(const void *a, const void *b)
{
    const island *x = a, *y = b;
    return x->cells != y->cells ? y->cells - x->cells : x->tex != y->tex ? x->tex - y->tex
           : x->y != y->y ? x->y - y->y : x->x - y->x;
}

/* the cells a triangle shows, with a margin for the filter (less than 0: those it
   is that far into); NULL list: how many */
static int tri_cells(const uv_tri *q, float margin, int gx, int gy, int gw, int gh, int *list)
{
    int n = 0;
    float s = q->det < 0 ? -1.f : 1.f, e[3][3]; /* inside: e . (x, y, 1) >= 0, in texels */
    for (int i = 0; i < 3; i++) {
        const float *a = q->p[i], *b = q->p[(i + 1) % 3];
        float nx = -(b[1] - a[1]) * s, ny = (b[0] - a[0]) * s, l = sqrtf(nx * nx + ny * ny);
        l = l > 1e-6f ? l : 1;
        e[i][0] = nx / l, e[i][1] = ny / l, e[i][2] = -(nx * a[0] + ny * a[1]) / l;
    }
    for (int cy = (q->y0 - MARGIN) >> 2; cy <= (q->y1 + MARGIN - 1) >> 2; cy++)
        for (int cx = (q->x0 - MARGIN) >> 2; cx <= (q->x1 + MARGIN - 1) >> 2; cx++) {
            int in = 1;
            for (int i = 0; i < 3 && in && fabsf(q->det) > 1e-6f; i++) { /* the cell's corner furthest in */
                float x = (float)(cx * CELL + (e[i][0] > 0 ? CELL : 0)), y = (float)(cy * CELL + (e[i][1] > 0 ? CELL : 0));
                in = e[i][0] * x + e[i][1] * y + e[i][2] > -margin;
            }
            if (!in)
                continue;
            if (cx < gx || cy < gy || cx >= gx + gw || cy >= gy + gh)
                return -1;
            if (list)
                list[n] = (cy - gy) * gw + cx - gx;
            n++;
        }
    return n;
}

static int tex_cost(int w, int h, int mode)
{
    return w * h / 4 * (w == h ? 4 : 3) / 3 + (mode == TEX_MASK ? 32 : book_size(w * h)) * 8;
}

/* The pages for these pieces, one way of it (side: how large a page is to begin
   with; dense: pieces keep their share of their picture's colour blocks, or what
   their size has of them); what all the pictures then take, the ones left apart
   too. */
static int pack_pages(island *all, int count, int n, int nvary, const uint8_t *varies, const int *shown, int side,
                      int dense, uint8_t *apart, page **out, int *nout)
{
    page *pages = NULL;
    int npages = 0, total = 0;
    memset(apart, 0, (size_t)n);
    for (int again = 1; again;) {
        again = 0;
        while (npages)
            free(pages[--npages].taken);
        for (int i = 0; i < count; i++) {
            island *a = &all[i];
            int mode = uses[a->tex].mode, v = varies && a->tex < nvary ? varies[a->tex] : 0;
            float blocks = (float)book_size(pow2_size(uses[a->tex].im->width) * pow2_size(uses[a->tex].im->height)) *
                           (float)a->cells / (dense ? (float)shown[a->tex] : (float)(kept_w(uses[a->tex].im) * kept_h(uses[a->tex].im)) /
                                                                             (CELL * CELL));
            a->page = -1;
            if (apart[a->tex])
                continue;
            for (int p = 0; p < npages && a->page < 0; p++)
                if (pages[p].mode == mode && pages[p].varies == v &&
                    (mode == TEX_MASK || pages[p].blocks + blocks <= PAGE_BLOCKS) && place_island(&pages[p], a)) {
                    a->page = p;
                    pages[p].blocks += blocks;
                }
            if (a->page >= 0)
                continue;
            page p = {mode, v, side, side, blocks, NULL};
            while (p.w < a->w)
                p.w *= 2;
            while (p.h < a->h)
                p.h *= 2;
            p.taken = calloc((size_t)(p.w * p.h), 1);
            pages = realloc(pages, sizeof *pages * (size_t)(npages + 1));
            if (!p.taken || !pages)
                exit(1);
            place_island(&p, a);
            a->page = npages;
            pages[npages++] = p;
        }
        for (int p = 0; p < npages; p++) {
            page best = pages[p];
            int cost = tex_cost(best.w * CELL, best.h * CELL, best.mode);
            for (int w = 2; w <= 64; w *= 2) /* the smallest that takes them */
                for (int h = 2; h <= 64; h *= 2) {
                    if (tex_cost(w * CELL, h * CELL, best.mode) >= cost)
                        continue;
                    page q = {best.mode, best.varies, w, h, best.blocks, calloc((size_t)(w * h), 1)};
                    island *keep = malloc(sizeof *keep * (size_t)count);
                    int ok = q.taken && keep;
                    if (!ok)
                        exit(1);
                    memcpy(keep, all, sizeof *keep * (size_t)count);
                    for (int i = 0; i < count && ok; i++)
                        if (all[i].page == p)
                            ok = place_island(&q, &all[i]);
                    if (ok) {
                        free(best.taken);
                        best = q;
                        cost = tex_cost(w * CELL, h * CELL, best.mode);
                    } else {
                        memcpy(all, keep, sizeof *keep * (size_t)count);
                        free(q.taken);
                    }
                    free(keep);
                }
            pages[p] = best;
            float alone = 0;
            for (int i = 0; i < count; i++)
                if (all[i].page == p) {
                    const tex_use *u = &uses[all[i].tex];
                    alone += (float)tex_cost(pow2_size(u->im->width), pow2_size(u->im->height), u->mode) *
                             (float)all[i].cells / (float)shown[all[i].tex];
                }
            for (int i = 0; i < count && (float)cost >= alone; i++)
                if (all[i].page == p)
                    apart[all[i].tex] = 1, again = 1;
        }
    }
    for (int p = 0; p < npages; p++)
        total += tex_cost(pages[p].w * CELL, pages[p].h * CELL, pages[p].mode);
    for (int t = 0; t < n; t++)
        if (apart[t])
            total += tex_cost(pow2_size(uses[t].im->width), pow2_size(uses[t].im->height), uses[t].mode);
    *out = pages;
    *nout = npages;
    return total;
}

/* Only where it takes less room, and a page's pictures not many more colours of the
   2x2 blocks VQ has than they had alone. */
static int pack_pictures(set_out *o, int n, int nvary, const uint8_t *varies)
{
    uint8_t *apart = calloc((size_t)n + 1, 1);
    int *shown = calloc((size_t)n + 1, sizeof *shown);
    if (!apart || !shown)
        exit(1);
    island *all = NULL;
    int count = 0, npages = 0;
    page *pages = NULL;
    /* by whole repeats, each strip to the picture's own place */
    int *home = malloc((o->ns + 1) * sizeof *home), *first = malloc((o->ns + 1) * sizeof *first);
    int *list = malloc(sizeof *list * 200000);
    if (!home || !first || !list)
        exit(1);
    for (unsigned s = 0, at = 0; s < o->ns; at += o->s[s++].len) {
        home[s] = -1;
        first[s] = (int)at;
    }
    for (int t = 0; t < n; t++) {
        const tex1_image *im = uses[t].im;
        if (!im->rgba || im->width < 1 || im->height < 1)
            continue;
        int gx = -4, gy = -4, gw = (kept_w(im) * 2 + 3) / CELL + 8, gh = (kept_h(im) * 2 + 3) / CELL + 8, ok = 1, used = 0;
        int *up = malloc(sizeof *up * (size_t)(gw * gh));
        uint8_t *has = calloc((size_t)(gw * gh), 1);
        if (!up || !has)
            exit(1);
        for (int i = 0; i < gw * gh; i++)
            up[i] = i;
        for (unsigned s = 0; s < o->ns && ok; s++) {
            if (o->s[s].tex != t || o->s[s].flags & (DCM_STRIP_ENV | DCM_STRIP_DEST_ALPHA))
                continue;
            dcm_vert *v = o->v + first[s];
            for (int k = 0; k < 2; k++) {
                int wrap = k ? im->wrap_v : im->wrap_u;
                float lo = 1e9f;
                for (int i = 0; i < o->s[s].len; i++)
                    lo = fminf(lo, k ? v[i].v : v[i].u);
                for (int i = 0; i < o->s[s].len && wrap != 1 && wrap != 2; i++)
                    *(k ? &v[i].v : &v[i].u) -= floorf(lo + 1e-4f);
            }
            for (int i = 0; i + 2 < o->s[s].len && ok; i++) {
                uv_tri q;
                int some = 0, c = uv_open(&uses[t], v + i, &q) ? tri_cells(&q, MARGIN, gx, gy, gw, gh, NULL) : -1;
                ok = c > 0 && c < 200000;
                if (!ok)
                    break;
                tri_cells(&q, MARGIN, gx, gy, gw, gh, list);
                for (int j = 0; j < c; j++) {
                    int x = list[j] % gw + gx, y = list[j] / gw + gy;
                    int in = x >= 0 && y >= 0 && x * CELL < kept_w(im) && y * CELL < kept_h(im);
                    has[list[j]] = in ? 1 : has[list[j]] ? has[list[j]] : 2;
                    some |= has[list[j]] == 1;
                    up[root_of(up, list[j])] = root_of(up, list[0]);
                }
                if (!some) /* a sliver along the edge */
                    has[list[0]] = 1;
                c = tri_cells(&q, -.5f, gx, gy, gw, gh, list);
                for (int j = 0; j < c; j++) /* repeated, or past a clamped edge: shown all the same */
                    has[list[j]] = 1;
            }
        }
        int from = count;
        for (int i = 0; i < gw * gh; i++) {
            used += has[i] == 1;
            has[i] = has[i] == 2 ? 0 : has[i];
        }
        shown[t] = used;
        if (!ok || !used) {
            free(up);
            free(has);
            continue;
        }
        int *which = malloc(sizeof *which * (size_t)(gw * gh));
        if (!which)
            exit(1);
        for (int i = 0; i < gw * gh; i++)
            which[i] = -1;
        for (int i = 0; i < gw * gh; i++) {
            if (!has[i])
                continue;
            int r = root_of(up, i), x = i % gw, y = i / gw;
            if (which[r] < 0) {
                all = realloc(all, sizeof *all * (size_t)(count + 1));
                if (!all)
                    exit(1);
                which[r] = count;
                all[count++] = (island){.tex = t, .x = x, .y = y, .w = x, .h = y, .page = -1};
            }
            island *a = &all[which[r]];
            a->cells++;
            a->x = x < a->x ? x : a->x, a->y = y < a->y ? y : a->y;
            a->w = x > a->w ? x : a->w, a->h = y > a->h ? y : a->h;
        }
        for (int i = from; i < count; i++) {
            all[i].w -= all[i].x - 1;
            all[i].h -= all[i].y - 1;
            ok &= all[i].w * CELL <= 256 && all[i].h * CELL <= 256;
            all[i].has = calloc((size_t)(all[i].w * all[i].h), 1);
            if (!all[i].has)
                exit(1);
        }
        for (int i = 0; i < gw * gh; i++)
            if (has[i]) {
                island *a = &all[which[root_of(up, i)]];
                a->has[(i / gw - a->y) * a->w + i % gw - a->x] = 1;
            }
        for (int i = from; i < count; i++) /* edges of the picture: nothing foreign beside them */
            for (int j = 0; j < all[i].w * all[i].h; j++) {
                island *a = &all[i];
                int x = j % a->w + a->x + gx, y = j / a->w + a->y + gy;
                if (a->has[j] && (x == 0 || y == 0 || (x + 1) * CELL >= kept_w(im) || (y + 1) * CELL >= kept_h(im)))
                    a->has[j] = 3;
            }
        for (int i = from; i < count; i++)
            all[i].x += gx, all[i].y += gy;
        if (!ok) { /* one longer than a page: it stays as it is */
            while (count > from)
                free(all[--count].has);
        } else
            for (unsigned s = 0; s < o->ns; s++)
                if (o->s[s].tex == t && !(o->s[s].flags & (DCM_STRIP_ENV | DCM_STRIP_DEST_ALPHA)))
                    home[s] = 0;
        free(which);
        free(up);
        free(has);
    }
    if (count)
        qsort(all, (size_t)count, sizeof *all, larger_island);
    int least = INT_MAX, sides[3] = {128, 64, 256};
    island *tried = malloc(((size_t)count + 1) * sizeof *tried);
    uint8_t *alone = calloc((size_t)n + 1, 1);
    if (!tried || !alone)
        exit(1);
    for (int way = 0; way < 6; way++) {
        page *these = NULL;
        int many = 0;
        memcpy(tried, all, (size_t)count * sizeof *tried);
        int cost = pack_pages(tried, count, n, nvary, varies, shown, sides[way / 2] / CELL, way & 1, alone, &these, &many);
        if (cost < least) {
            page *was = pages;
            int had = npages;
            least = cost;
            pages = these, npages = many;
            these = was, many = had;
            memcpy(all, tried, (size_t)count * sizeof *tried);
            memcpy(apart, alone, (size_t)n);
        }
        while (many)
            free(these[--many].taken);
        free(these);
    }
    free(tried);
    free(alone);
    for (unsigned s = 0; s < o->ns; s++)
        if (home[s] == 0 && apart[o->s[s].tex])
            home[s] = -1;
    for (int i = 0; i < nmade; i++) {
        free(made_pages[i]);
        free(made_images[i]);
    }
    made_pages = realloc(made_pages, sizeof *made_pages * (size_t)(npages + 1));
    made_images = realloc(made_images, sizeof *made_images * (size_t)(npages + 1));
    if (!made_pages || !made_images)
        exit(1);
    nmade = npages;
    for (int p = 0; p < npages; p++) {
        page best = pages[p];
        int W = best.w * CELL, H = best.h * CELL;
        uint8_t *px = calloc((size_t)W * H, 4), *done = calloc((size_t)W * H, 1);
        tex1_image *im = calloc(1, sizeof *im);
        if (!px || !done || !im)
            exit(1);
        double sum[4] = {0};
        int texels = 0;
        for (int i = 0; i < count; i++)
            for (int j = 0; all[i].page == p && j < all[i].w * all[i].h; j++)
                for (int k = 0; all[i].has[j] && k < CELL * CELL; k++) {
                    const island *a = &all[i];
                    int x = j % a->w * CELL + k % CELL, y = j / a->w * CELL + k / CELL;
                    int to = (a->at[1] * CELL + y) * W + a->at[0] * CELL + x;
                    float c[4];
                    plain_texel(&uses[a->tex], a->x * CELL + x, a->y * CELL + y, c);
                    for (int m = 0; m < 4; m++) {
                        px[to * 4 + m] = (uint8_t)(c[m] + .5f);
                        sum[m] += c[m];
                    }
                    done[to] = 1;
                    texels++;
                }
        for (int round = 0; round < 8; round++) { /* nothing foreign beside them in the small mipmaps */
            uint8_t *was = malloc((size_t)W * H);
            if (!was)
                exit(1);
            memcpy(was, done, (size_t)W * H);
            for (int i = 0; i < W * H; i++) {
                int x = i % W, y = i / W, from = was[i] ? -1 : x && was[i - 1] ? i - 1 : x + 1 < W && was[i + 1] ? i + 1
                        : y && was[i - W] ? i - W : y + 1 < H && was[i + W] ? i + W : -1;
                if (from >= 0) {
                    memcpy(px + i * 4, px + from * 4, 4);
                    done[i] = 1;
                }
            }
            free(was);
        }
        for (int i = 0; i < W * H; i++)
            for (int m = 0; m < 4 && !done[i]; m++)
                px[i * 4 + m] = m == 3 && (best.mode == TEX_CUT || best.mode == TEX_MASK) ? 0 : (uint8_t)(sum[m] / texels + .5);
        free(done);
        im->width = im->tex_w = W;
        im->height = im->tex_h = H;
        im->wrap_u = im->wrap_v = 2; /* ends where its edge does */
        im->rgba = px;
        made_pages[p] = px;
        made_images[p] = im;
        tex_use *more = realloc(uses, sizeof *uses * (size_t)(nuses + 1));
        if (!more)
            exit(1);
        uses = more;
        uses[nuses++] = (tex_use){im, TEX_MADE, 0, best.mode == TEX_MASK, 1, 1};
    }
    for (unsigned s = 0; s < o->ns; s++) {
        dcm_strip *q = &o->s[s];
        if (home[s] < 0)
            continue;
        dcm_vert *v = o->v + first[s];
        const tex1_image *im = uses[q->tex].im;
        uv_tri u;
        const island *a = NULL;
        uv_open(&uses[q->tex], v, &u);
        int c = tri_cells(&u, MARGIN, -4, -4, 1024, 1024, list);
        for (int k = 0; k < c && !a; k++) { /* its cells are all of one piece */
            int x = list[k] % 1024 - 4, y = list[k] / 1024 - 4;
            for (int i = 0; i < count && !a; i++) {
                const island *b = &all[i];
                if (b->tex == q->tex && x >= b->x && y >= b->y && x < b->x + b->w && y < b->y + b->h &&
                    b->has[(y - b->y) * b->w + x - b->x])
                    a = b;
            }
        }
        if (!a) {
            fprintf(stderr, "dcmesh: a strip without its part of the picture\n");
            return 0;
        }
        for (int i = 0; i < q->len; i++) {
            v[i].u = (v[i].u * (float)kept_w(im) + (float)((a->at[0] - a->x) * CELL)) / (float)(pages[a->page].w * CELL);
            v[i].v = (v[i].v * (float)kept_h(im) + (float)((a->at[1] - a->y) * CELL)) / (float)(pages[a->page].h * CELL);
        }
        q->tex = (int16_t)(nuses - npages + a->page);
    }
    for (int i = 0; i < count; i++)
        free(all[i].has);
    for (int i = 0; i < npages; i++)
        free(pages[i].taken);
    free(all);
    free(pages);
    free(home);
    free(first);
    free(apart);
    free(shown);
    free(list);
    return 1;
}

/* o[0] is the car's world set, with the first n textures; those that nothing
   uses any more are taken off the list */
static int plain_sets(set_out *o, int nsets, int n)
{
    if (!o->nv || !o->n)
        return 1;
    int known = look_at.plain && look_at.nv == o->nv && look_at.ntex == n;
    uint8_t *plain = known ? look_at.plain : plain_decide(o, n, NULL), *gone = calloc(o->nv + 1, 1),
            *painted = calloc(o->nv + 1, 1);
    int *of = plain_strips(o);
    unsigned *key = plain_keys(o), before = o->nv, tris[4] = {0};
    float (*c)[4] = malloc((o->nv + 1) * sizeof *c), (*much)[2] = calloc(o->nv + 1, sizeof *much);
    if (!plain || !gone || !painted || !of || !c || !much)
        exit(1);
    plain_smooth(o, n, plain);
    plain_fit(o, n, of, key, plain, c);
    for (unsigned t = 0; t < o->nv; t++)
        painted[t] = plain[t] == 1 || (of[t] >= 0 && o->s[of[t]].tex < 0 &&
                                  !(o->s[of[t]].flags & (DCM_STRIP_ENV | DCM_STRIP_DEST_ALPHA)));
    unsigned *over = plain_shine(o, of, painted, gone);
    /* how much a vertex reflects: one value for all its triangles, where they about agree */
#define SHINES(t, k) (o->m[o->s[of[over[t] - 1]].mat - 1].diffuse[1] * \
                      (float)(o->v[over[t] - 1 + (unsigned)plain_corner(o, over[t] - 1, (t) + (k))].argb >> 24) / 255)
    for (unsigned t = 0; t < o->nv; t++)
        for (unsigned k = 0; over[t] && k < 3; k++)
            much[key[t + k]][0] += SHINES(t, k), much[key[t + k]][1]++;
    set_out r = *o;
    r.s = calloc((size_t)o->nv + 1, sizeof *r.s);
    r.v = calloc((size_t)o->nv * 3 + 1, sizeof *r.v);
    r.n = calloc((size_t)o->nv * 3 + 1, sizeof *r.n);
    dcm_vert *soup = malloc((size_t)(o->nv * 3 + 1) * sizeof *soup);
    dcm_strip *cut = malloc((size_t)(o->nv + 1) * sizeof *cut);
    if (!r.s || !r.v || !r.n || !soup || !cut)
        exit(1);
    r.ns = r.nv = 0;
    unsigned *same = malloc((o->nv + 1) * sizeof *same); /* key, where the vertex's own colour is its key's too */
    if (!same)
        exit(1);
    for (unsigned v = 0; v < o->nv; v++) {
        same[v] = key[v];
        while (same[v] < v && o->v[same[v]].argb != o->v[v].argb)
            for (same[v]++; same[v] < v && key[same[v]] != key[v];)
                same[v]++;
    }
    unsigned at = 0;
    for (unsigned g = 0; g < o->ng; g++) {
        dcm_group *G = &o->g[g];
        unsigned s = G->first_strip, end = s + G->nstrips;
        G->first_strip = r.ns;
        G->first_vert = r.nv;
        while (s < end) {
            /* strips of one kind that follow each other: what keeps its picture, the plain, the plain with a shine */
            unsigned e = s, stop = at;
            for (; e < end && !memcmp((char *)&o->s[e] + 2, (char *)&o->s[s] + 2, sizeof o->s[e] - 2); e++)
                stop += o->s[e].len;
            const dcm_strip *q = &o->s[s];
            const int layer = q->flags & DCM_STRIP_ENV;
            for (int kind = 0; kind < 4; kind++) { /* 3: plain but for its holes */
                int count = 0, nv = 0;
                for (unsigned t = at; t < stop; t++) {
                    if (of[t] < 0 || (layer && gone[t]) || (painted[t] ? over[t] ? 2 : 1 : of[t] >= 0 && plain[t] == 2 ? 3 : 0) != kind)
                        continue;
                    unsigned first = t;
                    while (first > at && of[first - 1] == of[t])
                        first--;
                    for (unsigned k = 0; k < 3; k++) {
                        unsigned v = t + (k < 2 && (t - first) & 1 ? 1 - k : k);
                        dcm_vert x = o->v[v];
                        /* where it came from, in argb; what makes two vertices one is kept */
                        x.argb = same[v];
                        if (kind) {
                            x.argb = key[v];
                            if (kind != 3)
                                x.u = x.v = 0;
                            if (kind == 2) {
                                float own = SHINES(t, v - t), mean = much[key[v]][0] / much[key[v]][1];
                                x.u = fabsf(own - mean) < .1f ? mean : own;
                            }
                        }
                        soup[nv++] = x;
                    }
                    cut[count] = *q;
                    cut[count++].len = 3;
                }
                if (!count)
                    continue;
                tris[kind] += (unsigned)count;
                count = restrip(cut, count, soup, nv, &nv);
                int shape = -1;
                if (kind == 3) {
                    tex_use m = uses[q->tex]; /* by value: the list may move */
                    shape = use_texture(m.im, TEX_MASK, m.func, m.ref);
                }
                for (int i = 0; i < count; i++) {
                    dcm_strip *to = &r.s[r.ns++];
                    *to = cut[i];
                    if (kind == 3) {
                        to->flags |= DCM_STRIP_PAINTED;
                        to->tex = (int16_t)shape;
                    }
                    if (!kind || kind == 3)
                        continue;
                    to->flags = (uint8_t)((to->flags & ~(q->tex >= 0 ? DCM_STRIP_ALPHA_TEST : 0u)) | DCM_STRIP_PAINTED |
                                          (kind == 2 ? DCM_STRIP_ENV : 0));
                    to->tex = -1;
                }
                for (int i = 0; i < nv; i++) {
                    unsigned v = soup[i].argb;
                    uint32_t a = o->v[v].argb;
                    dcm_vert x = soup[i];
                    x.argb = a;
                    if (kind) {
                        float f[4];
                        for (int k = 0; k < 4; k++)
                            f[k] = q->tex >= 0 ? c[v][k] / 255 : 1;
                        for (int k = 0; k < 3 && !q->mat; k++) /* lit: the light comes to it later */
                            f[k] *= (float)(a >> (16 - 8 * k) & 255) / 255;
                        x.argb = argb(f[0], f[1], f[2], f[3] * (float)(a >> 24) / 255);
                    }
                    memcpy(r.n[r.nv], o->n[v], 4);
                    r.v[r.nv++] = x;
                }
            }
            at = stop;
            s = e;
        }
        G->nstrips = r.ns - G->first_strip;
        G->nverts = r.nv - G->first_vert;
    }
#undef SHINES
    free(o->s), free(o->v), free(o->n);
    *o = r;
    free(same), free(soup), free(cut), free(of), free(key), free(c), free(much), free(over), free(gone), free(painted);
    if (!known)
        free(plain);
    int was, ok = pack_pictures(o, nuses, n, known ? look_at.varies : NULL), kept = 0;
    forget_texels();
    was = nuses;
    int *to = calloc((size_t)nuses + 1, sizeof *to);
    if (!to)
        exit(1);
    for (int s = 0; s < nsets; s++)
        for (unsigned i = 0; i < o[s].ns; i++)
            if (o[s].s[i].tex >= 0)
                to[o[s].s[i].tex] = 1;
    for (int i = 0; i < nuses; i++)
        if (to[i]) {
            uses[kept] = uses[i];
            to[i] = kept++;
        }
    for (int s = 0; s < nsets; s++)
        for (unsigned i = 0; i < o[s].ns; i++)
            if (o[s].s[i].tex >= 0)
                o[s].s[i].tex = (int16_t)to[o[s].s[i].tex];
    unsigned sent[3] = {0};
    for (unsigned i = 0; i < o->ns; i++)
        sent[o->s[i].flags & DCM_STRIP_PAINTED ? o->s[i].flags & DCM_STRIP_ENV ? 2 : 1 : 0] += o->s[i].len;
    fprintf(stderr, "dcmesh: plain: textures %d -> %d; triangles %u with a picture or a layer, %u plain, %u plain with their "
            "reflection, %u but for holes; vertices %u -> %u (%u, %u, %u)\n", was, kept, tris[0], tris[1], tris[2], tris[3], before, o->nv,
            sent[0], sent[1], sent[2]);
    nuses = kept;
    free(to);
    return ok;
}

static struct { /* a course's, for write_dcm */
    gt4_model *set[DCM_ALL_SETS - DCM_SETS];
    dcm_sheen h;
    tex1_image *smoke;
    int smoke_count;
} extra;
static int fitted_part; /* write_dcm's world set is a wheel or a wing, lit as a car */
static int write_dcm(const char *out, gt4_model *const sets[DCM_SETS], const char *name,
                     const car_model *car, const dcm_light *light, const tex1_image *env,
                     const uint8_t *lamps, size_t lamp_size, const uint8_t *vision,
                     size_t vision_size)
{
    {
        static const char *what[DCM_SETS] = {"world", "far", "sky", "glow"};
        for (int s = 0; s < DCM_SETS; s++)
            print_stats(sets[s], what[s]);
    }
    FILE *f = fopen(out, "wb");
    if (!f) {
        fprintf(stderr, "dcmesh: cannot write %s\n", out);
        return 0;
    }
    int packed = lamp_size > 0; /* a course */
    dcm_header h = {.magic = packed ? DCM_PACKED : car ? DCM_CAR : DCM_MAGIC};
    dcm_fit fit = {0};
    if (car) {
        memcpy(fit.tyre, car->tire_size, sizeof fit.tyre);
        memcpy(fit.wing, car->wing_at, sizeof fit.wing);
        fit.pose[0] = car->body_sine;
        fit.pose[1] = car->body_cosine;
        fit.pose[2] = car->body_lift;
        h.ncam = (uint32_t)(car->cam_points < DCM_CAM_POINTS ? car->cam_points : DCM_CAM_POINTS);
        memcpy(h.cam_point, car->cam_point, h.ncam * sizeof h.cam_point[0]);
        memcpy(h.hub, car->hub, sizeof h.hub);
    }
    nuses = 0;
    set_out o[DCM_ALL_SETS];
    int world = 0; /* textures of the first set */
    int nsets = packed ? DCM_ALL_SETS : DCM_SETS;
    for (int s = 0; s < DCM_SETS; s++)
        build_set(sets[s], !car && !fitted_part ? SET_COURSE : s == DCM_WORLD ? SET_CAR
                          : s == DCM_GLOW ? SET_GLOW : SET_SHADOW, &o[s]), world = s ? world : nuses;
    int plain = !car || plain_sets(o, DCM_SETS, world);
    for (int s = DCM_SETS; s < nsets; s++) {
        mirrored = s != DCM_MASK;
        build_set(extra.set[s - DCM_SETS], s == DCM_MASK ? SET_MASK : SET_COURSE, &o[s]);
        mirrored = 0;
    }
    if (packed) {
        extra.h.smoke_tex = extra.smoke ? use_texture(&extra.smoke[0], TEX_BLEND, 0, 0) : -1;
        if (extra.h.smoke_tex >= 0) {
            extra.h.smoke_gain = uses[extra.h.smoke_tex].gain;
            extra.h.smoke_again = uses[extra.h.smoke_tex].again;
        }
    }
    h.light.env_tex = -1;
    if (light)
        h.light = *light;
    if (env && env->rgba) {
        h.light.env_tex = use_texture(env, TEX_SOLID, 0, 0);
        float g = h.light.env_tex >= 0 ? uses[h.light.env_tex].gain : 1;
        h.light.env_color[0] /= g;
        h.light.env_color[1] /= g;
    }
    h.ntex = (uint32_t)nuses;
    h.lamp_size = (uint32_t)lamp_size;
    h.vision_size = (uint32_t)vision_size;
    h.nmodels = sets[DCM_WORLD] ? sets[DCM_WORLD]->source_models : 0;
    tex_bytes = 0;
    tex_job *jobs = calloc(h.ntex + 1, sizeof *jobs);
    int ok = plain && jobs && fwrite(&h, sizeof h, 1, f) == 1 && (!car || fwrite(&fit, sizeof fit, 1, f) == 1) &&
             (!packed || fwrite(&extra.h, sizeof extra.h, 1, f) == 1) &&
             (!lamp_size || fwrite(lamps, lamp_size, 1, f) == 1) &&
             (!vision_size || fwrite(vision, vision_size, 1, f) == 1);
    tex_failed = 0;
    for (int i = 0; ok && i < nuses; i++)
        ok = tex_start(uses[i].im, uses[i].mode, uses[i].func, uses[i].ref, uses[i].gain,
                       uses[i].again, &jobs[i]);
    while (tex_running > 0)
        tex_wait_one();
    if (tex_failed)
        fprintf(stderr, "dcmesh: pvrtex failed %d times (PVRTEX=%s)\n", tex_failed,
                getenv("PVRTEX") ? getenv("PVRTEX") : "KOS's");
    for (unsigned i = 0; ok && i < h.ntex; i++)
        ok = write_texture(f, &jobs[i]);
    free(jobs);
    static const char *names[DCM_ALL_SETS] = {"world", "far", "sky", "glow", "mask", "sheen", "sheen's sky"};
    for (int s = 0; s < nsets && ok; s++) {
        set_out *q = &o[s];
        unsigned before = q->nv;
        dcm_grid *grid = packed ? pack_set(q) : NULL;
        dcm_set ds = {q->ng, q->ns, q->nv, q->nm};
        if (packed)
            ok = grid && write_packed(f, q, grid);
        else
            ok = fwrite(&ds, sizeof ds, 1, f) == 1 && fwrite(q->g, sizeof *q->g, q->ng, f) == q->ng &&
             fwrite(q->s, sizeof *q->s, q->ns, f) == q->ns && fwrite(q->v, sizeof *q->v, q->nv, f) == q->nv;
        if (ok && q->nm)
            ok = fwrite(q->n, sizeof *q->n, q->nv, f) == q->nv && fwrite(q->m, sizeof *q->m, q->nm, f) == q->nm;
        const gt4_model *from = s < DCM_SETS ? sets[s] : extra.set[s - DCM_SETS];
        if (from)
            fprintf(stderr, "dcmesh: %s %s: %d triangles -> %u strips, %u vertices (%u before), %u groups\n",
                    name, names[s], from->count, q->ns, q->nv, before, q->ng);
        free(grid);
        free(q->g);
        free(q->s);
        free(q->v);
        free(q->n);
        free(q->m);
    }
    long bytes = ftell(f);
    if (fclose(f))
        ok = 0;
    fprintf(stderr, "dcmesh: %s: %u textures (%lu KB), %ld KB in all\n", out, h.ntex,
            tex_bytes / 1024, bytes / 1024);
    return ok;
}

/* ---- the viewer's original (tools/viewer) ----------------------------------- */

static const char *view_out; /* --view: the sets as decoded go here, nothing is converted */

/* Little-endian: "GTVW", textures, sets, car; start x y z heading; hubs.
   Textures: u16 w, h, u8 wrap u, v (1 clamps), u16 0, u32 hash, RGBA. Sets:
   u32 n, then for n triangles float pos[9], float uv[6], u16 colour[12] and
   ambient[12] (halved), s8 normal[12], and s16 texture, u16 model, u8
   DCM_STRIP_ flags, blend, alpha func (0xff no test), alpha ref. */
static int write_view(gt4_model *const *sets, int nsets, int is_car, const float hub[4][3],
                      const float start[4])
{
    FILE *f = fopen(view_out, "wb");
    if (!f)
        return 0;
    uint32_t h[4] = {0x57565447u, 0, (uint32_t)nsets, (uint32_t)is_car};
    for (int s = 0; s < nsets; s++)
        h[1] += sets[s] ? (uint32_t)sets[s]->ntextures : 0;
    fwrite(h, sizeof h, 1, f);
    fwrite(start, 4, 4, f);
    fwrite(hub, 4, 12, f);
    for (int s = 0; s < nsets; s++)
        for (int i = 0; sets[s] && i < sets[s]->ntextures; i++) {
            const tex1_image *im = &sets[s]->textures[i];
            int have = im->rgba && im->width > 0 && im->height > 0;
            size_t n = have ? (size_t)im->width * im->height * 4 : 4;
            uint16_t size[2] = {have ? (uint16_t)im->width : 1, have ? (uint16_t)im->height : 1};
            uint8_t wrap[4] = {im->wrap_u == 1 || im->wrap_u == 2, im->wrap_v == 1 || im->wrap_v == 2, 0, 0};
            static const uint8_t grey[4] = {128, 128, 128, 255};
            uint32_t hash = hash_bytes(have ? im->rgba : grey, n);
            fwrite(size, 4, 1, f);
            fwrite(wrap, 4, 1, f);
            fwrite(&hash, 4, 1, f);
            fwrite(have ? im->rgba : grey, n, 1, f);
        }
    int base = 0;
    for (int s = 0; s < nsets; s++) {
        const gt4_model *m = sets[s];
        uint32_t n = 0, all = m && m->count > 0 ? (uint32_t)m->count : 0;
        float *pos = malloc(all * 36 + 1), *uv = malloc(all * 24 + 1);
        uint16_t *col = malloc(all * 24 + 1), *amb = malloc(all * 24 + 1);
        int8_t *nrm = malloc(all * 12 + 1);
        uint8_t *info = malloc(all * 8 + 1), *cls = calloc(m ? (size_t)m->ntextures + 1 : 1, 1);
        if (!pos || !uv || !col || !amb || !nrm || !info || !cls)
            exit(1);
        for (int i = 0; m && i < m->ntextures; i++)
            cls[i] = (uint8_t)tex_alpha_class(&m->textures[i]);
        for (uint32_t t = 0; t < all; t++) {
            const gt4_triangle *tri = &m->triangles[t];
            const gt4_draw_state *st = &tri->state;
            int mask = !is_car && s == DCM_MASK, shadow = is_car && s != DCM_WORLD;
            if ((st->color_mask & 0xffffff) == 0xffffff && !mask && !shadow)
                continue;
            int textured = tri->texture >= 0 && tri->texture < m->ntextures;
            const tex1_image *im = textured ? &m->textures[tri->texture] : NULL;
            int solid = !(textured && cls[tri->texture]) && tri->v[0].alpha >= .999f &&
                        tri->v[1].alpha >= .999f && tri->v[2].alpha >= .999f;
            int lit = is_car && s == DCM_WORLD && tri->kind == 1;
            uint8_t flags = 0, ga = shadow ? 0x44 : st->blend;
            if (is_car && s == DCM_WORLD && tri->kind == 2 && tri->texture == -2)
                flags |= DCM_STRIP_ENV;
            else if (tri->blend_enabled && (ga >> 4 & 3) == 1)
                flags |= DCM_STRIP_DEST_ALPHA;
            if ((tri->blend_enabled || shadow || mask) && !(ga == 0x44 && solid && !shadow && !mask))
                flags |= DCM_STRIP_BLEND;
            if (st->cull && !shadow && !mask)
                flags |= DCM_STRIP_CULL;
            if (is_car && tri->lamp)
                flags |= tri->lamp == 2 ? DCM_STRIP_LAMP_ON : DCM_STRIP_LAMP_OFF;
            if (!st->depth_write)
                flags |= DCM_STRIP_NO_DEPTH;
            float gain = is_car ? 1 : textured || s >= DCM_SHEEN ? 2 : 1;
            for (int j = 0; j < 3; j++) {
                const gt4_vertex *v = &tri->v[st->cull == 2 && j ? 3 - j : j];
                float a = v->alpha < 0 ? 0 : v->alpha > 1 ? 1 : v->alpha;
                if ((st->blend >> 4 & 3) == 2 && tri->blend_enabled)
                    a = st->fixed_alpha >= 128 ? 1 : st->fixed_alpha / 128.f;
                memcpy(pos + n * 9 + j * 3, v->p, 12);
                uv[n * 6 + j * 2] = im ? image_u(im, v->uv[0]) : 0;
                uv[n * 6 + j * 2 + 1] = im ? image_v(im, v->uv[1]) : 0;
                float len = sqrtf(v->normal[0] * v->normal[0] + v->normal[1] * v->normal[1] +
                                  v->normal[2] * v->normal[2]);
                for (int k = 0; k < 3; k++) {
                    float c = (lit ? v->rgb[k] : v->rgb[k] * gain) / 2, b = lit ? v->ambient[k] / 2 : 0;
                    col[n * 12 + j * 4 + k] = (uint16_t)(fminf(1, fmaxf(0, c)) * 65535);
                    amb[n * 12 + j * 4 + k] = (uint16_t)(fminf(1, fmaxf(0, b)) * 65535);
                    nrm[n * 12 + j * 4 + k] = (int8_t)(lit && len > 1e-6f ? lrintf(v->normal[k] / len * 127) : 0);
                }
                col[n * 12 + j * 4 + 3] = (uint16_t)(a * 65535);
                amb[n * 12 + j * 4 + 3] = 0;
                nrm[n * 12 + j * 4 + 3] = 0;
            }
            int16_t tex = textured ? (int16_t)(tri->texture + base) : -1;
            memcpy(info + n * 8, &tex, 2);
            memcpy(info + n * 8 + 2, &tri->source_model, 2);
            info[n * 8 + 4] = flags;
            info[n * 8 + 5] = ga;
            info[n * 8 + 6] = textured && st->alpha_test ? st->alpha_func : 0xff;
            info[n * 8 + 7] = st->alpha_ref;
            n++;
        }
        fwrite(&n, 4, 1, f);
        fwrite(pos, 36, n, f);
        fwrite(uv, 24, n, f);
        fwrite(col, 24, n, f);
        fwrite(amb, 24, n, f);
        fwrite(nrm, 12, n, f);
        fwrite(info, 8, n, f);
        free(pos), free(uv), free(col), free(amb), free(nrm), free(info), free(cls);
        base += m ? m->ntextures : 0;
    }
    int ok = !ferror(f);
    return !fclose(f) && ok;
}

/* The race's car in the parts it moves (race_view.c's meshes): triangles
   and textures of body, brakes and wheels in one model, the part as their
   source model. The brakes' blended layers, the hot disc's glow, are left
   out (car_model.c keeps them apart). fitted: the car with a wing, its own
   left out, for the body's two other parts; NULL without. Borrows the images. */
static int body_triangle(const gt4_triangle *t)
{
    return !t->attachment || t->attachment >= 5;
}
static int same_triangle(const gt4_model *a, const gt4_triangle *s, const gt4_model *b,
                         const gt4_triangle *t)
{
    return !memcmp(s->v, t->v, sizeof s->v) && s->kind == t->kind && s->lamp == t->lamp &&
           s->blend_enabled == t->blend_enabled && s->night_lens == t->night_lens &&
           s->attachment == t->attachment && (s->texture < 0) == (t->texture < 0) &&
           (s->texture < 0 || same_image(&a->textures[s->texture], &b->textures[t->texture]));
}
static int join_parts(const car_model *car, const car_model *fitted, int wing_tris, gt4_model *m)
{
    memset(m, 0, sizeof *m);
    int tris = car->car->count, texs = car->car->ntextures, whole = car->body_count <= 0;
    int nb = !whole && fitted ? fitted->body_count - wing_tris : 0;
    if (nb > 0) {
        tris += nb;
        texs += fitted->car->ntextures;
    }
    for (int i = 0; i < 4 && !whole; i++) {
        tris += (car->brake[i] ? car->brake[i]->count : 0) + (car->wheel[i] ? car->wheel[i]->count : 0);
        texs += car->wheel[i] ? car->wheel[i]->ntextures : 0;
    }
    m->triangles = malloc((size_t)tris * sizeof *m->triangles);
    m->textures = malloc((size_t)(texs + 1) * sizeof *m->textures);
    if (!m->triangles || !m->textures)
        return 0;
    memcpy(m->textures, car->car->textures, (size_t)car->car->ntextures * sizeof *m->textures);
    m->ntextures = car->car->ntextures;
    uint8_t *both = calloc((size_t)(nb > 0 ? nb : 0) + 1, 1);
    int next = 0;
    if (!both)
        return 0;
    for (int i = 0; i < (whole ? car->car->count : car->body_count); i++) {
        const gt4_triangle *t = &car->car->triangles[i];
        if (!whole && !body_triangle(t))
            continue;
        int part = DCM_BODY;
        if (nb > 0) { /* is it there with a wing too? mostly in the same order */
            int k = 0, at = next;
            while (k < nb && (both[at] || !same_triangle(car->car, t, fitted->car,
                                                         &fitted->car->triangles[at]))) {
                k++;
                at = at + 1 < nb ? at + 1 : 0;
            }
            if (k < nb) {
                both[at] = 1;
                next = at + 1 < nb ? at + 1 : 0;
            } else
                part = DCM_STOCK;
        }
        m->triangles[m->count] = *t;
        m->triangles[m->count++].source_model = (uint16_t)part;
    }
    if (nb > 0) {
        int base = m->ntextures;
        memcpy(m->textures + base, fitted->car->textures,
               (size_t)fitted->car->ntextures * sizeof *m->textures);
        m->ntextures += fitted->car->ntextures;
        for (int i = 0; i < nb; i++) {
            const gt4_triangle *t = &fitted->car->triangles[i];
            if (both[i] || !body_triangle(t))
                continue;
            gt4_triangle *q = &m->triangles[m->count++];
            *q = *t;
            q->source_model = DCM_MOUNT;
            if (q->texture >= 0)
                q->texture += base;
        }
    }
    free(both);
    for (int i = 0; i < 8 && !whole; i++) { /* the brakes, then the wheels */
        const gt4_model *p = i < 4 ? car->brake[i] : car->wheel[i - 4];
        int base = i < 4 ? 0 : m->ntextures;
        if (!p)
            continue;
        if (i >= 4) {
            memcpy(m->textures + base, p->textures, (size_t)p->ntextures * sizeof *m->textures);
            m->ntextures += p->ntextures;
        }
        for (int t = 0; t < p->count; t++) {
            gt4_triangle *q = &m->triangles[m->count++];
            *q = p->triangles[t];
            q->source_model = (uint16_t)(i >= 4 && t >= car->tire_count[i - 4] ? DCM_RIM + i - 4 : DCM_BRAKE + i);
            if (q->texture >= 0)
                q->texture += base;
        }
    }
    m->source_models = DCM_PARTS;
    return 1;
}

/* The car as join_parts' fitted one: with the first wing of the disc on. */
static car_model *with_wing(gt4_vol *vol, const car_model_tables *tables, const char *label,
                            int colour, int *wing_tris)
{
    static int count;
    if (!count) {
        size_t n = 0;
        uint8_t *d = gt4_vol_read(vol, "/wing/lod/p001", &n);
        gt4_model *m = d ? gt4_model_decode_part(d, n, 0, 0) : NULL;
        count = m ? m->count : 0;
        gt4_model_free(m);
        free(d);
    }
    *wing_tris = count;
    return count ? car_model_load_race_parts(vol, tables, label, colour, 6, 0, NULL, "p001") : NULL;
}

/* Which triangles of a car do without their picture in all of its paints, and
   which pictures are not the same in all: look_at. Kept in tex_dir, for the
   paints are made by another run. */
static int plain_measure(gt4_vol *vol, const char *label, int zone)
{
    char path[800];
    uint32_t h[4] = {PLAIN_VERSION};
    free(look_at.plain);
    free(look_at.varies);
    memset(&look_at, 0, sizeof look_at);
    if (view_out)
        return 1;
    snprintf(path, sizeof path, "%s/%s_z%d.plain", tex_dir, label, zone);
    FILE *f = fopen(path, "rb");
    if (f) {
        int ok = fread(h, sizeof h, 1, f) == 1 && h[0] == PLAIN_VERSION && h[1] < 1000000 && h[2] < 100000 &&
                 (look_at.plain = malloc(h[1] + 1)) && (look_at.varies = malloc(h[2] + 1)) &&
                 fread(look_at.plain, 1, h[1], f) == h[1] && fread(look_at.varies, 1, h[2], f) == h[2];
        fclose(f);
        if (ok) {
            look_at.nv = h[1];
            look_at.ntex = (int)h[2];
            return 1;
        }
        free(look_at.plain);
        free(look_at.varies);
        memset(&look_at, 0, sizeof look_at);
    }
    car_model_tables *tables = car_model_tables_open(vol);
    if (zone)
        car_model_tables_time_zone(tables, zone);
    int ok = 1;
    uint32_t *sum = NULL;
    for (int c = 0, colours = 1; ok && c < colours; c++) {
        car_model *car = tables ? car_model_load_race(vol, tables, label, c, 6, 0) : NULL;
        int wing = 0;
        car_model *fitted = car ? with_wing(vol, tables, label, c, &wing) : NULL;
        gt4_model parts = {0};
        set_out o = {0};
        ok = car && car->car && join_parts(car, fitted, wing, &parts);
        if (ok) {
            nuses = 0;
            build_set(&parts, SET_CAR, &o);
            if (!c) {
                colours = car->count;
                look_at.nv = o.nv;
                look_at.ntex = nuses;
                look_at.varies = calloc((size_t)nuses + 1, 1);
                sum = calloc((size_t)nuses + 1, sizeof *sum);
                ok = look_at.varies && sum;
            }
            if (ok && o.nv && o.n && o.nv == look_at.nv && nuses == look_at.ntex) {
                uint8_t *same = calloc((size_t)nuses + 1, 1);
                if (!same)
                    exit(1);
                for (int i = 0; i < nuses; i++) {
                    const tex1_image *im = uses[i].im;
                    uint32_t x = im->rgba ? hash_bytes(im->rgba, (size_t)im->width * im->height * 4) : 0;
                    x ^= hash_bytes(&uses[i].gain, sizeof uses[i].gain) ^ (uint32_t)uses[i].ref << 8 ^ (uint32_t)uses[i].func;
                    same[i] = c && x == sum[i];
                    look_at.varies[i] |= !same[i] && c;
                    sum[i] = c ? sum[i] : x;
                }
                uint8_t *p = plain_decide(&o, nuses, same);
                free(same);
                if (!look_at.plain)
                    look_at.plain = p;
                else {
                    for (unsigned i = 0; i < o.nv; i++)
                        look_at.plain[i] = !p[i] || !look_at.plain[i] ? 0 : p[i] > look_at.plain[i] ? p[i] : look_at.plain[i];
                    free(p);
                }
            }
        }
        free(o.g), free(o.s), free(o.v), free(o.n), free(o.m);
        free(parts.triangles);
        free(parts.textures);
        car_model_free(car);
        car_model_free(fitted);
    }
    free(sum);
    car_model_tables_close(tables);
    if (ok && look_at.plain && (f = fopen(path, "wb"))) {
        h[1] = look_at.nv;
        h[2] = (uint32_t)look_at.ntex;
        fwrite(h, sizeof h, 1, f);
        fwrite(look_at.plain, 1, look_at.nv, f);
        fwrite(look_at.varies, 1, (size_t)look_at.ntex, f);
        fclose(f);
    }
    return ok;
}

/* The race model of a car (GENERIC_CAR label, or "demo": the demo
   replay's car) to <dir>/<label>.dcm. */
static int convert_car(gt4_vol *vol, const char *label, const char *dir, int zone, int colour)
{
    char code[64];
    if (!strcmp(label, "demo")) {
        gt4_disc_replay *reader = gt4_disc_replay_open(vol);
        gt4_replay_file donor;
        char error[256];
        size_t n = 0;
        uint8_t *idi = gt4_vol_read(vol, "/specdb/GT4_US2560/GENERIC_CAR.idi", &n);
        const char *l = NULL;
        if (reader && idi &&
            gt4_disc_replay_read(reader, "/replay/Rdemo0/Rdemo0", &donor, error, sizeof error)) {
            l = gt4_specdb_label_for_id(idi, n, (uint32_t)donor.car_id[0]);
            gt4_replay_free(&donor);
        }
        snprintf(code, sizeof code, "%s", l ? l : "");
        free(idi);
        gt4_disc_replay_close(reader);
        if (!*code) {
            fprintf(stderr, "dcmesh: no demo replay car\n");
            return 0;
        }
    } else {
        snprintf(code, sizeof code, "%s", label);
    }
    if (!plain_measure(vol, code, zone))
        return 0;
    car_model_tables *tables = car_model_tables_open(vol);
    if (zone)
        car_model_tables_time_zone(tables, zone);
    car_model *car = tables ? car_model_load_race(vol, tables, code, colour, 6, 0) : NULL;
    if (!car || !car->car) {
        fprintf(stderr, "dcmesh: car %s does not load\n", code);
        return 0;
    }
    char out[512];
    char tag[24] = ""; /* a night course's cars have their lamps on */
    if (zone)
        snprintf(tag, sizeof tag, "_z%d", zone);
    if (colour)
        snprintf(tag + strlen(tag), sizeof tag - strlen(tag), "_c%d", colour);
    snprintf(out, sizeof out, "%s/%s%s.dcm", dir, code, tag);
    gt4_model parts;
    gt4_model *sets[DCM_SETS] = {&parts, car->shadow, car->cast, car->glow};
    int wing = 0;
    car_model *fitted = with_wing(vol, tables, code, colour, &wing);
    static const float nowhere[4];
    int ok = join_parts(car, fitted, wing, &parts) &&
             (view_out ? write_view(sets, DCM_SETS, 1, (const float(*)[3])car->hub, nowhere)
                       : write_dcm(out, sets, code, car, NULL, NULL, NULL, 0, NULL, 0));
    free(parts.triangles);
    free(parts.textures);
    car_model_free(car);
    car_model_free(fitted);
    car_model_tables_close(tables);
    return ok;
}

/* ---- wheels and wings to fit: <dir>/wheel, wing/<label>.dcm (dcm_fit) ------ */

static int convert_fitted(gt4_vol *vol, int wheel, const char *label, const char *dir)
{
    char path[600];
    size_t n = 0;
    snprintf(path, sizeof path, "/%s/lod/%s", wheel ? "wheel" : "wing", label);
    uint8_t *d = gt4_vol_read(vol, path, &n);
    gt4_model *m = NULL, all = {0};
    int ok = 1;
    for (int side = 0; ok && side < (wheel ? 2 : 1); side++) {
        m = !d ? NULL : wheel ? gt4_model_decode_wheel_part(d, n, 0) : gt4_model_decode_part(d, n, 0, 0);
        const float as_is[1][6] = {{0, 0, 0, wheel && !side ? -1 : 1, 1, 1}};
        int from = all.count;
        ok = m && m->count && gt4_model_attach(&all, m, as_is, 1);
        for (int i = from; ok && i < all.count; i++)
            all.triangles[i].source_model = (uint16_t)side;
        gt4_model_free(m);
    }
    all.source_models = 2;
    gt4_model *sets[DCM_SETS] = {&all};
    snprintf(path, sizeof path, "%s/%s/%s.dcm", dir, wheel ? "wheel" : "wing", label);
    fitted_part = 1;
    ok = ok && write_dcm(path, sets, label, NULL, NULL, NULL, NULL, 0, NULL, 0);
    fitted_part = 0;
    if (!ok)
        fprintf(stderr, "dcmesh: NOT MADE: %s\n", path);
    for (int i = 0; i < all.ntextures; i++)
        free(all.textures[i].rgba);
    free(all.textures);
    free(all.triangles);
    free(d);
    return ok;
}

typedef struct {
    char (*label)[32];
    int n;
} fitted_list;
static void list_fitted(void *user, const char *name, int is_dir, uint32_t size)
{
    fitted_list *l = user;
    (void)size;
    if (is_dir || strlen(name) >= sizeof *l->label)
        return;
    l->label = realloc(l->label, sizeof *l->label * (size_t)(l->n + 1));
    if (!l->label)
        exit(1);
    strcpy(l->label[l->n++], name);
}

/* every wheel and wing, by four processes */
static int convert_all_fitted(const char *disc, gt4_vol *vol, const char *dir)
{
    enum { WORKERS = 4 };
    fitted_list l = {0};
    gt4_vol_list(vol, "/wheel/lod", list_fitted, &l);
    int wheels = l.n, ok = 1, status;
    gt4_vol_list(vol, "/wing/lod", list_fitted, &l);
    fflush(NULL);
    for (int w = 0; w < WORKERS; w++)
        if (fork() == 0) {
            const char *err = NULL;
            gt4_vol *own = gt4_vol_open(disc, &err);
            int bad = 0;
            tex_jobs = 2;
            for (int i = w; own && i < l.n; i += WORKERS)
                bad += !convert_fitted(own, i < wheels, l.label[i], dir);
            exit(own && !bad ? 0 : 1);
        }
    while (wait(&status) > 0)
        ok &= WIFEXITED(status) && !WEXITSTATUS(status);
    printf("dcmesh: %d wheels, %d wings%s\n", wheels, l.n - wheels, ok ? "" : ", SOME FAILED");
    ok = ok && wheels && l.n > wheels;
    free(l.label);
    return ok;
}

/* The course file cut down to what the game reads besides the meshes: its
   header, an empty world set, Env0, the camera banks (TV +0xB0, pre-race
   +0xC0, start +0xD0, replay opening +0xD4) and the runway. */
/* ---- a car's other paints: <dir>/<label>.pnt (dcm.h) ----------------------- */

typedef struct {
    int ntex;
    tex_job *jobs;
    set_out o;
} paint_look;

static void free_look(paint_look *p)
{
    free(p->jobs);
    free(p->o.g);
    free(p->o.s);
    free(p->o.v);
    free(p->o.n);
    free(p->o.m);
    memset(p, 0, sizeof *p);
}

/* the car's world set in one colour, its textures as write_dcm numbers them */
static int make_look(const car_model *car, const car_model *fitted, int wing, paint_look *p)
{
    gt4_model parts;
    memset(p, 0, sizeof *p);
    nuses = 0;
    int ok = join_parts(car, fitted, wing, &parts);
    if (ok) {
        build_set(&parts, SET_CAR, &p->o);
        ok = plain_sets(&p->o, 1, nuses);
        p->ntex = nuses;
        ok = ok && (p->jobs = calloc((size_t)nuses + 1, sizeof *p->jobs)) != NULL;
        for (int i = 0; ok && i < nuses; i++)
            ok = tex_start(uses[i].im, uses[i].mode, uses[i].func, uses[i].ref, uses[i].gain,
                           uses[i].again, &p->jobs[i]);
        while (tex_running > 0)
            tex_wait_one();
    }
    free(parts.triangles);
    free(parts.textures);
    return ok;
}

/* the same shape under another paint: only what dcm_paint holds may differ */
static int same_shape(const paint_look *a, const paint_look *b)
{
    if (a->ntex != b->ntex || a->o.ng != b->o.ng || a->o.ns != b->o.ns || a->o.nv != b->o.nv ||
        memcmp(a->o.g, b->o.g, a->o.ng * sizeof *a->o.g) ||
        memcmp(a->o.n, b->o.n, a->o.nv * sizeof *a->o.n))
        return 0;
    for (unsigned i = 0; i < a->o.nv; i++)
        if (memcmp(&a->o.v[i], &b->o.v[i], offsetof(dcm_vert, argb)))
            return 0;
    for (unsigned i = 0; i < a->o.ns; i++)
        if (a->o.s[i].len != b->o.s[i].len)
            return 0;
    return 1;
}

static int convert_paints(gt4_vol *vol, const char *label, const char *dir)
{
    struct placed {
        char path[700];
        dcm_texture t;
        uint32_t at;
    } *pool = NULL;
    int npool = 0, colours = 1, odd = 0, ok = 1;
    uint32_t *entry = NULL;
    FILE *f = NULL;
    char out[600];
    snprintf(out, sizeof out, "%s/%s.pnt", dir, label);
    remove(out);
    for (int zone = 0; ok && zone < DCM_ZONES; zone++) {
        car_model_tables *tables = car_model_tables_open(vol);
        if (zone)
            car_model_tables_time_zone(tables, zone);
        paint_look base = {0};
        ok = plain_measure(vol, label, zone);
        for (int c = 0; ok && c < colours; c++) {
            car_model *car = tables ? car_model_load_race(vol, tables, label, c, 6, 0) : NULL;
            int wing = 0;
            car_model *fitted = car ? with_wing(vol, tables, label, c, &wing) : NULL;
            paint_look look = {0};
            ok = car && car->car && make_look(car, fitted, wing, &look);
            car_model_free(fitted);
            if (ok && !c) {
                colours = car->count;
                base = look;
                car_model_free(car);
                if (colours > 1 && !f) {
                    dcm_paints h = {DCM_PAINT_MAGIC, (uint32_t)colours};
                    entry = calloc((size_t)colours * DCM_ZONES, sizeof *entry);
                    f = fopen(out, "wb");
                    ok = f && entry && fwrite(&h, sizeof h, 1, f) == 1 &&
                         fwrite(entry, sizeof *entry, (size_t)colours * DCM_ZONES, f) ==
                             (size_t)colours * DCM_ZONES;
                }
                continue;
            }
            car_model_free(car);
            if (ok && !same_shape(&base, &look)) {
                odd++;
                free_look(&look);
                entry[zone * colours + c] = DCM_PAINT_WHOLE;
                ok = convert_car(vol, label, dir, zone, c);
                continue;
            }
            dcm_paint_tex *tex = calloc((size_t)look.ntex + 1, sizeof *tex);
            uint32_t ntex = 0;
            ok = ok && tex;
            for (int i = 0; ok && i < look.ntex; i++) {
                tex_job *j = &look.jobs[i];
                if (!strcmp(j->path, base.jobs[i].path) && !memcmp(&j->t, &base.jobs[i].t, sizeof j->t))
                    continue;
                int k = 0;
                while (k < npool && strcmp(pool[k].path, j->path))
                    k++;
                if (k == npool) {
                    struct placed *grown = realloc(pool, sizeof *pool * (size_t)(npool + 1));
                    if (!(ok = grown != NULL))
                        break;
                    pool = grown;
                    strcpy(pool[k].path, j->path);
                    pool[k].at = (uint32_t)ftell(f) + sizeof(dcm_texture);
                    ok = write_texture(f, j);
                    pool[k].t = j->t;
                    npool++;
                }
                j->t.size = pool[k].t.size;
                tex[ntex++] = (dcm_paint_tex){(uint32_t)i, pool[k].at, j->t};
            }
            if (ok) {
                int recoloured = 0;
                for (unsigned i = 0; i < look.o.nv && !recoloured; i++)
                    recoloured = look.o.v[i].argb != base.o.v[i].argb;
                dcm_paint h = {ntex, look.o.ns, look.o.nm, recoloured ? look.o.nv : 0};
                entry[zone * colours + c] = (uint32_t)ftell(f);
                ok = fwrite(&h, sizeof h, 1, f) == 1 && fwrite(tex, sizeof *tex, ntex, f) == ntex &&
                     fwrite(look.o.s, sizeof *look.o.s, h.nstrips, f) == h.nstrips &&
                     fwrite(look.o.m, sizeof *look.o.m, h.nmats, f) == h.nmats;
                for (unsigned i = 0; ok && i < h.nargb; i++)
                    ok = fwrite(&look.o.v[i].argb, 4, 1, f) == 1;
            }
            free(tex);
            free_look(&look);
        }
        free_look(&base);
        car_model_tables_close(tables);
    }
    if (f) {
        ok = ok && !fseek(f, sizeof(dcm_paints), SEEK_SET) &&
             fwrite(entry, sizeof *entry, (size_t)colours * DCM_ZONES, f) == (size_t)colours * DCM_ZONES;
        if (fclose(f) || !ok) {
            ok = 0;
            remove(out);
        }
    }
    free(entry);
    free(pool);
    printf("paints: %s: %d colours, %d textures%s", label, colours, npool, ok ? "" : ", FAILED");
    if (odd)
        printf(", %d of another shape in files of their own", odd);
    printf("\n");
    fflush(stdout);
    return ok;
}

static uint8_t *keep_blocks(const uint8_t *data, size_t size, const gt4_course *c,
                            const uint32_t slot[5], int needed, size_t *n)
{
    enum { WORLD = 0x100, FIRST = 0x180, KEPT = 5 };
    uint32_t from[KEPT], bytes[KEPT], to[KEPT], rw = (uint32_t)c->runway, rw_at = FIRST;
    uint32_t rw_size = rd32(data + rw + 8);
    *n = 0;
    if ((needed && !rd32(data + 0x80)) || rw_size > size - rw)
        return NULL;
    for (int k = 0; k < KEPT; k++) { /* each to the next block */
        uint32_t end = (uint32_t)size;
        from[k] = slot[k] ? rd32(data + slot[k]) : 0;
        bytes[k] = to[k] = 0;
        if (!from[k] || from[k] >= size)
            continue;
        for (int i = 0; i < 64; i++) {
            uint32_t at = rd32(data + i * 4);
            if (at > from[k] && at < end)
                end = at;
        }
        to[k] = rw_at;
        bytes[k] = end - from[k];
        rw_at = (rw_at + bytes[k] + 31) & ~31u;
        fprintf(stderr, "dcmesh: block +%02x: %u bytes\n", slot[k], bytes[k]);
    }
    if (needed && !bytes[0])
        return NULL;
    uint8_t *b = calloc(1, rw_at + ((rw_size + 3) & ~3u));
    if (!b)
        return NULL;
    uint32_t world = WORLD;
    memcpy(b + 0x04, &world, 4);
    for (int k = 0; k < KEPT; k++) {
        if (!bytes[k])
            continue;
        memcpy(b + slot[k], &to[k], 4);
        memcpy(b + to[k], data + from[k], bytes[k]);
    }
    memcpy(b + 0xdc, &rw_at, 4);
    memcpy(b + WORLD, "MDLS", 4);
    memcpy(b + rw_at, data + rw, rw_size);
    *n = rw_at + ((rw_size + 3) & ~3u);
    return b;
}

/* CORE.TAB (GT4_CORE_TABLES): the records above the code whole, and the code
   only around what the table loaders check in it. Packed as CORE.GT4 is. */
static int write_tables(const uint8_t *img, uint32_t size, const char *out)
{
    enum { HEAD = 0x12c, DATA = 0x617a80, PAGE = 0x1000 };
    static const uint32_t code[] = {0x342ebc, 0x42febc, 0x43eebc, 0x440ebc, 0x449ebc, 0x578ebc};
    uint8_t *tab = malloc(size);
    size_t n = HEAD, packed = 0;
    if (!tab || size < HEAD)
        return 0;
    memcpy(tab, img, HEAD);
    for (uint32_t at = HEAD; at + 8 <= size;) {
        uint32_t va = rd32(img + at), len = rd32(img + at + 4);
        at += 8;
        if (len > size - at)
            break;
        if (va >= DATA) {
            memcpy(tab + n, img + at - 8, len + 8);
            n += len + 8;
        } else
            for (unsigned i = 0; i < sizeof code / sizeof *code; i++)
                if (code[i] >= va && code[i] + PAGE <= va + len) {
                    put32(tab + n, code[i]);
                    put32(tab + n + 4, PAGE);
                    memcpy(tab + n + 8, img + at + code[i] - va, PAGE);
                    n += 8 + PAGE;
                }
        at += len;
    }
    uint8_t head[6] = {1, 1}, *z = tdefl_compress_mem_to_heap(tab, n, &packed, 512);
    put32(head + 2, (uint32_t)n);
    FILE *f = z ? fopen(out, "wb") : NULL;
    int ok = f && fwrite(head, 6, 1, f) == 1 && fwrite(z, packed, 1, f) == 1;
    if (f && fclose(f))
        ok = 0;
    free(z);
    free(tab);
    return ok;
}

/* CORE.GT4 (01 01, u32 size, raw deflate) as it is in memory, or its tables */
static int unpack_core(const char *data_dir, const char *out, int tables)
{
    size_t n = 0;
    uint8_t *raw = gt4_disc_read_root(data_dir, "CORE.GT4", &n), *img = NULL;
    uint32_t size = raw && n > 6 && raw[0] == 1 && raw[1] == 1 ? rd32(raw + 2) : 0;
    int ok = size && (img = malloc(size)) && core_inflate_raw(raw + 6, n - 6, img, size) == size;
    FILE *f = ok && !tables ? fopen(out, "wb") : NULL;
    ok = ok && (tables ? write_tables(img, size, out) : f && fwrite(img, size, 1, f) == 1);
    if (f && fclose(f))
        ok = 0;
    if (!ok)
        fprintf(stderr, "dcmesh: cannot write %s\n", out);
    free(raw);
    free(img);
    return ok;
}

/* race_view.c's course_sheen (func_003411D0) and the smoke's texture */
static void read_sheen(const uint8_t *data, size_t size)
{
    dcm_sheen *h = &extra.h;
    uint32_t env = rd32(data + 0x80), smoke = rd32(data + 0x68);
    if (smoke && smoke < size && size - smoke >= 16 && !memcmp(data + smoke, "Tex1", 4)) {
        extra.smoke_count = tex1_decode(data + smoke, size - smoke, &extra.smoke);
        if (extra.smoke_count <= 0)
            extra.smoke = NULL;
    }
    if (!env || env > size || size - env < 0xC58 || memcmp(data + env, "Env0", 4))
        return;
    float c[4], f[6], scale[2];
    uint32_t alpha = rd32(data + env + 0xC20) & 0xff, w = rd32(data + env + 0xC24),
             tall = rd32(data + env + 0xC28);
    memcpy(c, data + env + 0xC10, 16);
    memcpy(f, data + env + 0xC40, 24);
    memcpy(scale, data + env + 0x38, 8);
    if ((alpha != 0x58 && alpha != 0x54) || !w || !tall || w > 256 || tall > 256 ||
        !((c[0] + c[1] + c[2]) * c[3] > 0))
        return;
    extra.set[0] = course_set(data, size, 0x34);
    extra.set[DCM_SHEEN - DCM_SETS] = course_set(data, size, 0x24);
    extra.set[DCM_SHEEN_SKY - DCM_SETS] = course_set(data, size, 0xC8);
    if (!extra.set[0] || (!extra.set[1] && !extra.set[2])) {
        for (int i = 0; i < 3; i++) {
            gt4_model_free(extra.set[i]);
            extra.set[i] = NULL;
        }
        return;
    }
    for (int i = 0; i < extra.set[0]->ntextures; i++) { /* only their alpha counts */
        tex1_image *im = &extra.set[0]->textures[i];
        for (int k = 0; im->rgba && k < im->width * im->height; k++)
            memset(im->rgba + k * 4, 0, 3);
    }
    h->w = w;
    h->h = tall;
    h->blur = rd32(data + env + 0xC2C);
    h->mix = alpha == 0x54; /* (Cs - Cd) * Ad + Cd */
    /* the frame is doubled after the sum (as course_sheen has it), the
       picture's colours are doubled already here */
    float fix = scale[0] * 128, k = scale[0] * scale[1];
    fix = fix < 0 ? 0 : fix > 255 ? 255 : (float)(int)fix;
    k = k > 0 ? k : 1;
    for (int i = 0; i < 3; i++) {
        h->rgb[i] = c[i] * c[3] * fix / 256;
        h->fog_rgb[i] = fminf(1, fmaxf(0, f[i] / k) * 2);
    }
    h->fog_distance = f[4];
    h->fog_max = f[5];
}

/* The menus' showroom: its room under each of its four lightings, and what a
   car reflects there, as <dir>/studio<n>.dcm (showroom.c's bg.mdl, env.mdl). */
static int convert_studio(gt4_vol *vol, const char *dir)
{
    size_t bn = 0, en = 0;
    uint8_t *bg = gt4_vol_read(vol, "/menu/select/bg.mdl", &bn);
    uint8_t *panels = gt4_vol_read(vol, "/menu/select/env.mdl", &en);
    int ok = bg && panels;
    for (int i = 0; ok && i < 4; i++) {
        const float from[3] = {0, 0.6f, 0}, turn[2] = {0, 0};
        gt4_model *sets[DCM_SETS] = {gt4_model_decode_part(bg, bn, 0, i)};
        dcm_light light = {.env_color = {1.1f, 1.3f}}; /* 00217058's */
        tex1_image env = {0};
        char out[600];
        snprintf(out, sizeof out, "%s/studio%d.dcm", dir, i);
        ok = sets[0] && bake_env(gt4_model_decode_part(panels, en, 0, i), NULL, from, turn, &env) &&
             write_dcm(out, sets, "studio", NULL, &light, &env, NULL, 0, NULL, 0);
        free(env.rgba);
        gt4_model_free(sets[0]);
    }
    free(bg);
    free(panels);
    return ok;
}

/* the disc's courses: the files in /crs with no ending */
static void course_name(void *user, const char *name, int is_dir, uint32_t size)
{
    void (*each)(const char *) = *(void (**)(const char *))user;
    (void)size;
    if (!is_dir && !strchr(name, '.'))
        each(name);
}
static void print_name(const char *name)
{
    puts(name);
}

static const char *check_dir;
static unsigned check_courses, check_bad;
static int check_file(const char *path, uint32_t magic)
{
    FILE *f = fopen(path, "rb");
    dcm_header h;
    int ok = f && fread(&h, sizeof h, 1, f) == 1 && h.magic == magic && !fseek(f, 0, SEEK_END) &&
             ftell(f) > (long)sizeof h;
    if (f)
        fclose(f);
    if (!ok) {
        fprintf(stderr, "dcmesh: MISSING OR BAD: %s\n", path);
        check_bad++;
    }
    return ok;
}
static void check_course(const char *name)
{
    char path[700];
    snprintf(path, sizeof path, "%s/crs/%s.dcm", check_dir, name);
    check_file(path, DCM_PACKED);
    snprintf(path, sizeof path, "%s/crs/%s.crs", check_dir, name);
    struct stat st;
    if (stat(path, &st) || st.st_size < 1024) {
        fprintf(stderr, "dcmesh: MISSING OR BAD: %s\n", path);
        check_bad++;
    }
    check_courses++;
}
/* Everything the disc has against what is in <pc>/dc. */
static int check(gt4_vol *vol, const char *dir)
{
    void (*each)(const char *) = check_course;
    size_t n = 0, cars = 0;
    check_dir = dir;
    gt4_vol_list(vol, "/crs", course_name, &each);
    uint8_t *idi = gt4_vol_read(vol, "/specdb/GT4_US2560/GENERIC_CAR.idi", &n);
    size_t count = gt4_specdb_idi_count(idi, n);
    for (size_t i = 0; i < count; i++) {
        const char *label;
        uint32_t id;
        char path[700];
        if (!gt4_specdb_idi_at(idi, n, i, &label, &id))
            continue;
        cars++;
        for (int zone = 0; zone < 3; zone++) {
            char tag[8] = "";
            if (zone)
                snprintf(tag, sizeof tag, "_z%d", zone);
            snprintf(path, sizeof path, "%s/car/%s%s.dcm", dir, label, tag);
            check_file(path, DCM_CAR);
        }
    }
    free(idi);
    fitted_list l = {0};
    gt4_vol_list(vol, "/wheel/lod", list_fitted, &l);
    int wheels = l.n;
    gt4_vol_list(vol, "/wing/lod", list_fitted, &l);
    for (int i = 0; i < l.n; i++) {
        char path[700];
        snprintf(path, sizeof path, "%s/%s/%s.dcm", dir, i < wheels ? "wheel" : "wing", l.label[i]);
        check_file(path, DCM_MAGIC);
    }
    free(l.label);
    for (int i = 0; i < 4; i++) {
        char path[700];
        snprintf(path, sizeof path, "%s/menu/studio%d.dcm", dir, i);
        check_file(path, DCM_MAGIC);
    }
    printf("dcmesh: checked %u courses, %lu cars, %d wheels and %d wings against the disc: %u missing or bad\n",
           check_courses, (unsigned long)cars, wheels, l.n - wheels, check_bad);
    return check_courses && cars && !check_bad;
}

int main(int argc, char **argv)
{
    if ((argc == 3 && !strcmp(argv[2], "--courses")) || (argc == 4 && !strcmp(argv[2], "--check"))) {
        const char *err = NULL;
        gt4_vol *vol = gt4_vol_open(argv[1], &err);
        void (*each)(const char *) = print_name;
        int ok = vol != NULL;
        if (vol && argc == 3)
            gt4_vol_list(vol, "/crs", course_name, &each);
        else if (vol)
            ok = check(vol, argv[3]);
        gt4_vol_close(vol);
        return ok ? 0 : 1;
    }
    if (argc == 4 && (!strcmp(argv[2], "--core") || !strcmp(argv[2], "--tables")))
        return unpack_core(argv[1], argv[3], !strcmp(argv[2], "--tables")) ? 0 : 1;
    if (argc == 6 && !strcmp(argv[2], "--view")) { /* course|car <name> <out>: the viewer's original */
        view_out = argv[5];
        if (!strcmp(argv[3], "car")) {
            const char *err = NULL;
            gt4_vol *vol = gt4_vol_open(argv[1], &err);
            return vol && convert_car(vol, argv[4], ".", 0, 0) ? 0 : 1;
        }
        argv[2] = argv[4];
        argv[3] = argv[5];
        argc = 4;
    }
    if (argc < 4 || argc > 6) {
        fprintf(stderr,
                "usage: %s <data dir or disc> <course> <out.dcm> [max texture size]\n"
                "       %s <data dir or disc> --car|--paint <label|all> <out dir> [max texture size]\n",
                argv[0], argv[0]);
        return 2;
    }
    if (!strcmp(argv[2], "--ui")) {
        const char *err = NULL;
        gt4_vol *vol = gt4_vol_open(argv[1], &err);
        snprintf(tex_dir, sizeof tex_dir, "%s/../tex", argv[3]);
        mkdir(argv[3], 0755);
        mkdir(tex_dir, 0755);
        int ok = vol && convert_ui(vol, argv[3]);
        gt4_vol_close(vol);
        return ok ? 0 : 1;
    }
    if (!strcmp(argv[2], "--fitted")) { /* dc/wheel and dc/wing */
        const char *err = NULL;
        gt4_vol *vol = gt4_vol_open(argv[1], &err);
        char dir[600];
        snprintf(tex_dir, sizeof tex_dir, "%s/tex", argv[3]);
        mkdir(tex_dir, 0755);
        snprintf(dir, sizeof dir, "%s/wheel", argv[3]);
        mkdir(dir, 0755);
        snprintf(dir, sizeof dir, "%s/wing", argv[3]);
        mkdir(dir, 0755);
        int ok = vol && convert_all_fitted(argv[1], vol, argv[3]);
        gt4_vol_close(vol);
        return ok ? 0 : 1;
    }
    if (!strcmp(argv[2], "--studio")) {
        const char *err = NULL;
        gt4_vol *vol = gt4_vol_open(argv[1], &err);
        snprintf(tex_dir, sizeof tex_dir, "%s/../tex", argv[3]);
        mkdir(argv[3], 0755);
        mkdir(tex_dir, 0755);
        tex_max = 256;
        int ok = vol && convert_studio(vol, argv[3]);
        gt4_vol_close(vol);
        return ok ? 0 : 1;
    }
    int paint = !strcmp(argv[2], "--paint"), car = paint || !strcmp(argv[2], "--car");
    if (car && argc == 4) {
        fprintf(stderr, "dcmesh: --car needs a label and an out dir\n");
        return 2;
    }
    const char *size_arg = car ? (argc > 5 ? argv[5] : NULL) : (argc == 5 ? argv[4] : NULL);
    if (size_arg)
        tex_max = atoi(size_arg) >= 8 && atoi(size_arg) <= 256 ? atoi(size_arg) : 256;
    { /* <pc>/dc/tex beside crs/ and car/ */
        char dir[600];
        snprintf(dir, sizeof dir, "%s", car ? argv[4] : argv[3]);
        if (!car) {
            char *slash = strrchr(dir, '/');
            if (slash)
                *slash = 0;
            else
                snprintf(dir, sizeof dir, ".");
        }
        snprintf(tex_dir, sizeof tex_dir, "%s/../tex", dir);
        if (!view_out)
            mkdir(tex_dir, 0755);
    }
    const char *err = NULL;
    gt4_vol *vol = gt4_vol_open(argv[1], &err);
    if (!vol) {
        fprintf(stderr, "dcmesh: %s: %s\n", argv[1], err ? err : "cannot open");
        return 1;
    }
    if (car && !strcmp(argv[3], "field")) { /* every car of the default field */
        int ok = 1;
        for (int i = 0; i < MOON_DEFAULT_FIELD_CARS; i++)
            for (int zone = 0; zone < 3; zone++)
                ok &= convert_car(vol, moon_default_field[i], argv[4], zone, 0);
        gt4_vol_close(vol);
        return ok ? 0 : 1;
    }
    if (car && !strcmp(argv[3], "all")) { /* every car of the game, by a process for each thread but two */
        const long threads = sysconf(_SC_NPROCESSORS_ONLN);
        const int WORKERS = threads < 6 ? 4 : threads > 18 ? 16 : (int)threads - 2;
        size_t n = 0;
        uint8_t *idi = gt4_vol_read(vol, "/specdb/GT4_US2560/GENERIC_CAR.idi", &n);
        size_t count = gt4_specdb_idi_count(idi, n);
        gt4_vol_close(vol); /* each worker opens its own */
        fflush(NULL);
        for (int w = 0; w < WORKERS; w++)
            if (fork() == 0) {
                int missing = 0;
                tex_jobs = 2;
                vol = gt4_vol_open(argv[1], &err);
                for (size_t i = (size_t)w; vol && i < count; i += (size_t)WORKERS) {
                    const char *label;
                    uint32_t id;
                    if (!gt4_specdb_idi_at(idi, n, i, &label, &id))
                        continue;
                    if (paint)
                        missing += !convert_paints(vol, label, argv[4]);
                    for (int zone = 0; !paint && zone < 3; zone++)
                        missing += !convert_car(vol, label, argv[4], zone, 0);
                }
                fprintf(stderr, "dcmesh: worker %d done, %d files not made\n", w, missing);
                exit(vol && !missing ? 0 : 1);
            }
        int ok = count > 0, status;
        while (wait(&status) > 0)
            ok &= WIFEXITED(status) && !WEXITSTATUS(status);
        printf("dcmesh: %lu cars\n", (unsigned long)count);
        free(idi);
        return ok ? 0 : 1;
    }
    if (car) {
        int ok = paint ? convert_paints(vol, argv[3], argv[4]) : 1;
        for (int zone = 0; !paint && zone < 3; zone++)
            ok &= convert_car(vol, argv[3], argv[4], zone, 0);
        gt4_vol_close(vol);
        return ok ? 0 : 1;
    }
    char path[128];
    snprintf(path, sizeof path, "/crs/%s", argv[2]);
    size_t size = 0;
    uint8_t *data = gt4_vol_read(vol, path, &size);
    gt4_course course;
    if (!data || !gt4_course_open(&course, data, size)) {
        fprintf(stderr, "dcmesh: no course %s\n", argv[2]);
        return 1;
    }
    gt4_model *sets[DCM_SETS] = {
        gt4_model_decode_world(data + course.world, size - course.world, NULL),
        course_set(data, size, 0x58),
        course_set(data, size, 0x54),
    };
    if (!sets[DCM_WORLD]) {
        fprintf(stderr, "dcmesh: %s: the world model does not decode\n", argv[2]);
        return 1;
    }
    if (view_out) {
        static const float none[4][3];
        gt4_grid g = gt4_course_grid(&course, 0);
        const float start[4] = {g.pos[0], g.pos[1], g.pos[2], g.heading};
        read_sheen(data, size);
        gt4_model *all[DCM_ALL_SETS] = {sets[0], sets[1], sets[2], sets[3],
                                        extra.set[0], extra.set[1], extra.set[2]};
        return write_view(all, DCM_ALL_SETS, 0, none, start) ? 0 : 1;
    }
    dcm_light light;
    float turn[2] = {0, 0};
    tex1_image env;
    read_light(data, size, &light, turn);
    read_shadow(data, size, &light);
    gt4_course_vision vision;
    uint32_t vision_at = rd32(data + 8);
    size_t vision_size = 0;
    if (vision_at && vision_at < size &&
        gt4_course_vision_open(&vision, data + vision_at, size - vision_at, sets[DCM_WORLD]->source_models)) {
        vision_size = (vision_extent(data + vision_at) + 3) & ~(size_t)3;
        if (vision_size > size - vision_at)
            vision_size = size - vision_at;
    }
    fprintf(stderr, "dcmesh: shadow %.2f %.2f %.2f alpha %.2f, %u models, vision lists %lu bytes\n",
            light.shadow_rgb[0], light.shadow_rgb[1], light.shadow_rgb[2], light.shadow_alpha,
            sets[DCM_WORLD]->source_models, (unsigned long)vision_size);
    gt4_grid grid = gt4_course_grid(&course, 0);
    float from[3] = {grid.pos[0], grid.pos[1], grid.pos[2]}, ground;
    if (gt4_course_height(&course, from[0], from[2], from[1] + 5, &ground))
        from[1] = ground;
    from[1] += 0.8f;
    bake_env(course_set(data, size, 0x14), course_set(data, size, 0x5C), from, turn, &env);
    fprintf(stderr, "dcmesh: time zone %u, glow %.2f, reflection %.2f %+.2f, fog %.0f m floor %.2f rgb %.2f %.2f %.2f\n",
            light.time_zone, light.glow_alpha, light.env_color[0], light.env_color[1], light.fog_distance, light.fog_max,
            light.fog_rgb[0], light.fog_rgb[1], light.fog_rgb[2]);
    read_sheen(data, size);
    size_t lamp_size = 0;
    static const uint32_t lamp_slots[5] = {0x80, 0xb0, 0xc0, 0xd0, 0xd4},
                          /* the HUD's map and logo, the cones: gt4_vol_read_course */
                          race_slots[5] = {0x84, 0xbc, 0xc4};
    uint8_t *lamps = keep_blocks(data, size, &course, lamp_slots, 1, &lamp_size);
    size_t race_size = 0;
    uint8_t *race = keep_blocks(data, size, &course, race_slots, 0, &race_size);
    char race_path[600];
    snprintf(race_path, sizeof race_path, "%s", argv[3]);
    char *dot = strrchr(race_path, '.');
    if (dot)
        strcpy(dot, ".crs");
    FILE *rf = race && dot ? fopen(race_path, "wb") : NULL;
    if (!rf || fwrite(race, 1, race_size, rf) != race_size || fclose(rf)) {
        fprintf(stderr, "dcmesh: cannot write %s\n", race_path);
        return 1;
    }
    free(race);
    fprintf(stderr, "dcmesh: lamp block %lu bytes\n", (unsigned long)lamp_size);
    int ok = write_dcm(argv[3], sets, argv[2], NULL, &light, &env, lamps, lamp_size,
                       vision_size ? data + vision_at : NULL, vision_size);
    free(lamps);
    free(env.rgba);
    for (int s = 0; s < DCM_SETS; s++)
        gt4_model_free(sets[s]);
    for (int s = 0; s < DCM_ALL_SETS - DCM_SETS; s++)
        gt4_model_free(extra.set[s]);
    tex1_free(extra.smoke, extra.smoke_count);
    free(data);
    gt4_vol_close(vol);
    return ok ? 0 : 1;
}
