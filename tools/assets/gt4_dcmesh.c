/*
 * make assets: a course converted for the Dreamcast renderer.
 *
 *   gt4_dcmesh <data dir or disc> <course> <out.dcm> [max texture size]
 *   gt4_dcmesh <data dir or disc> --car <label|demo|field> <out dir> [max texture size]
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
#include "model.h"
#include "race_default_field.h"
#include "specdb.h"
#include "vol.h"

#include "../../src/platform/dc/dcm.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- textures ------------------------------------------------------------- */

/* Textures go through KOS's pvrtex (PVRTEX, default its place in KOS):
   -f AUTO picks the format, -c makes it VQ, -m adds mipmaps to square ones.
   Results are kept in <pc>/dc/tex/<hash>.dt, so make assets only converts
   what changed; up to TEX_JOBS run at once. */
static int tex_max = 256;
static char tex_dir[600];
enum { TEX_JOBS = 8 };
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
static int tex_start(const tex1_image *im, tex_job *j)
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
            memcpy(o, c, 4);
            if (((x ^ y) & 3) == 0)
                for (int k = 0; k < 3; k++, n += k == 3)
                    sum[k] += c[k];
        }
    j->t.w = (uint16_t)w;
    j->t.h = (uint16_t)h;
    j->t.tint = n ? argb((float)(sum[0] / n / 255), (float)(sum[1] / n / 255),
                         (float)(sum[2] / n / 255), 1)
                  : 0xff808080u;
    uint64_t hash = 1469598103934665603ull; /* FNV-1a over the options and the texels */
    const char *opts = w == h ? "vq1 AUTO -c -m" : "vq1 AUTO -c";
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
    while (tex_running >= TEX_JOBS)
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
        snprintf(cmd, sizeof cmd, "\"$0\" -i \"$1\" -o \"$2.$$.dt\" -f AUTO -c %s && mv -f \"$2.$$.dt\" \"$2\"",
                 w == h ? "-m" : "");
        execl("/bin/sh", "sh", "-c", cmd, tool, tga, j->path, (char *)NULL);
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
    unsigned ng, ns, nv;
} set_out;

static int same(const dcm_vert *a, const dcm_vert *b)
{
    return !memcmp(a, b, sizeof *a);
}

/* 0: opaque, 1: alpha only on or off, 2: partial alpha */
static int tex_alpha_class(const tex1_image *im) /* 0 opaque, 1 on/off, 2 partial */
{
    int cls = 0;
    for (int i = 0; im->rgba && i < im->width * im->height; i++) {
        uint8_t a = im->rgba[i * 4 + 3];
        if (a != 255)
            cls = a == 0 && cls < 2 ? 1 : 2;
        if (cls == 2)
            break;
    }
    return cls;
}

static void build_set(const gt4_model *m, const int *remap, set_out *o)
{
    memset(o, 0, sizeof *o);
    if (!m || m->count <= 0)
        return;
    o->g = calloc((size_t)m->count, sizeof *o->g);
    o->s = calloc((size_t)m->count, sizeof *o->s);
    o->v = calloc((size_t)m->count * 3, sizeof *o->v);
    if (!o->g || !o->s || !o->v)
        return;
    /* which textures have alpha: 0 none, 1 on/off, 2 partial */
    int *cls = malloc(sizeof(int) * (size_t)(m->ntextures + 1));
    for (int i = 0; cls && i < m->ntextures; i++)
        cls[i] = tex_alpha_class(&m->textures[i]);
    dcm_vert a = {0}, b = {0};
    int model = -1;
    for (int t = 0; t < m->count; t++) {
        const gt4_triangle *tri = &m->triangles[t];
        dcm_strip key = {0};
        int textured = tri->texture >= 0 && tri->texture < m->ntextures;
        key.tex = (int16_t)(textured ? remap[tri->texture] : -1);
        /* GT4 tests and blends almost everything; what is opaque in
           effect (an opaque texture, vertex alpha 1, the ordinary blend)
           goes to the OP list */
        int tex_alpha = textured && cls ? cls[tri->texture] : 0;
        int vert_alpha = tri->v[0].alpha < .999f || tri->v[1].alpha < .999f || tri->v[2].alpha < .999f;
        int blend = tri->blend_enabled;
        uint8_t ga = tri->state.blend;
        if (blend && (ga >> 4 & 3) == 1)
            key.flags |= DCM_STRIP_DEST_ALPHA;
        else if (blend && ga == 0x44 && !tex_alpha && !vert_alpha)
            blend = 0; /* Cs As + Cd (1 - As) with As = 1 */
        else if (blend && (ga >> 4 & 3) == 2 && tri->state.fixed_alpha >= 128 && ga == 0x64)
            blend = 0; /* the same with FIX = 1 */
        key.flags |= (uint8_t)((blend ? DCM_STRIP_BLEND : 0) |
                               (tri->state.alpha_test && tex_alpha ? DCM_STRIP_ALPHA_TEST : 0));
        key.blend = (uint8_t)tri->state.blend;
        key.fixed_alpha = tri->state.fixed_alpha;
        dcm_vert in[3];
        for (int j = 0; j < 3; j++) {
            const gt4_vertex *v = &tri->v[j];
            float s = textured ? 2.0f : 1.0f; /* untextured: the PS2 vertex colour as is */
            in[j] = (dcm_vert){v->p[0], v->p[1], v->p[2], v->uv[0], v->uv[1],
                               argb(v->rgb[0] * s, v->rgb[1] * s, v->rgb[2] * s,
                                    v->alpha > 1 ? 1 : v->alpha)};
        }
        /* a new group where the source model changes */
        if (tri->source_model != model || !o->ng) {
            model = tri->source_model;
            dcm_group *g = &o->g[o->ng++];
            g->first_strip = o->ns;
            g->first_vert = o->nv;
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
                s->fixed_alpha == key.fixed_alpha && s->len < 0xfff0) {
                int has_a = 0, has_b = 0;
                for (int j = 0; j < 3; j++) {
                    if (!has_a && same(&in[j], &a))
                        has_a = 1;
                    else if (!has_b && same(&in[j], &b))
                        has_b = 1;
                    else
                        fresh = j;
                }
                if (!has_a || !has_b)
                    fresh = -1;
            }
        }
        if (fresh >= 0) {
            o->v[o->nv++] = in[fresh];
            o->s[o->ns - 1].len++;
            a = b;
            b = in[fresh];
        } else {
            for (int j = 0; j < 3; j++)
                o->v[o->nv++] = in[j];
            key.len = 3;
            o->s[o->ns++] = key;
            a = in[1];
            b = in[2];
        }
        g->nstrips = o->ns - g->first_strip;
        g->nverts = o->nv - g->first_vert;
    }
    free(cls);
}

/* ---- the course ----------------------------------------------------------- */

static gt4_model *course_set(const uint8_t *data, size_t size, int field)
{
    size_t at = (size_t)data[field] | (size_t)data[field + 1] << 8 |
                (size_t)data[field + 2] << 16 | (size_t)data[field + 3] << 24;
    if (!at || at > size || size - at < 128 || memcmp(data + at, "MDLS", 4))
        return NULL;
    return gt4_model_decode_world(data + at, size - at, NULL);
}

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

static int write_dcm(const char *out, gt4_model *const sets[DCM_SETS], const char *name)
{
    {
        static const char *what[DCM_SETS] = {"world", "far", "sky"};
        for (int s = 0; s < DCM_SETS; s++)
            print_stats(sets[s], what[s]);
    }
    FILE *f = fopen(out, "wb");
    if (!f) {
        fprintf(stderr, "dcmesh: cannot write %s\n", out);
        return 0;
    }
    int *remap[DCM_SETS] = {0};
    dcm_header h = {DCM_MAGIC, 0};
    for (int s = 0; s < DCM_SETS; s++) {
        const gt4_model *m = sets[s];
        if (!m)
            continue;
        remap[s] = malloc(sizeof(int) * (size_t)(m->ntextures + 1));
        for (int i = 0; i < m->ntextures; i++)
            remap[s][i] = -1;
        for (int t = 0; t < m->count; t++) {
            int x = m->triangles[t].texture;
            if (x >= 0 && x < m->ntextures && remap[s][x] < 0)
                remap[s][x] = 0; /* used; numbered below */
        }
        for (int i = 0; i < m->ntextures; i++)
            if (!remap[s][i])
                remap[s][i] = (int)h.ntex++;
    }
    tex_bytes = 0;
    tex_job *jobs = calloc(h.ntex + 1, sizeof *jobs);
    int ok = jobs && fwrite(&h, sizeof h, 1, f) == 1;
    tex_failed = 0;
    for (int s = 0; s < DCM_SETS; s++)
        for (int i = 0; ok && sets[s] && i < sets[s]->ntextures; i++)
            if (remap[s][i] >= 0)
                ok = tex_start(&sets[s]->textures[i], &jobs[remap[s][i]]);
    while (tex_running > 0)
        tex_wait_one();
    if (tex_failed)
        fprintf(stderr, "dcmesh: pvrtex failed %d times (PVRTEX=%s)\n", tex_failed,
                getenv("PVRTEX") ? getenv("PVRTEX") : "KOS's");
    for (unsigned i = 0; ok && i < h.ntex; i++)
        ok = write_texture(f, &jobs[i]);
    free(jobs);
    static const char *names[DCM_SETS] = {"world", "far", "sky"};
    for (int s = 0; s < DCM_SETS && ok; s++) {
        set_out o;
        build_set(sets[s], remap[s], &o);
        dcm_set ds = {o.ng, o.ns, o.nv};
        ok = fwrite(&ds, sizeof ds, 1, f) == 1 && fwrite(o.g, sizeof *o.g, o.ng, f) == o.ng &&
             fwrite(o.s, sizeof *o.s, o.ns, f) == o.ns && fwrite(o.v, sizeof *o.v, o.nv, f) == o.nv;
        if (sets[s])
            fprintf(stderr, "dcmesh: %s %s: %d triangles -> %u strips, %u vertices, %u groups\n",
                    name, names[s], sets[s]->count, o.ns, o.nv, o.ng);
        free(o.g);
        free(o.s);
        free(o.v);
        free(remap[s]);
    }
    long bytes = ftell(f);
    if (fclose(f))
        ok = 0;
    fprintf(stderr, "dcmesh: %s: %u textures (%lu KB), %ld KB in all\n", out, h.ntex,
            tex_bytes / 1024, bytes / 1024);
    return ok;
}

/* The race model of a car (GENERIC_CAR label, or "demo": the demo
   replay's car) to <dir>/<label>.dcm. */
static int convert_car(gt4_vol *vol, const char *label, const char *dir)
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
    car_model_tables *tables = car_model_tables_open(vol);
    car_model *car = tables ? car_model_load_race(vol, tables, code, 0, 6, 0) : NULL;
    if (!car || !car->car) {
        fprintf(stderr, "dcmesh: car %s does not load\n", code);
        return 0;
    }
    char out[512];
    snprintf(out, sizeof out, "%s/%s.dcm", dir, code);
    gt4_model *sets[DCM_SETS] = {car->car, NULL, NULL};
    int ok = write_dcm(out, sets, code);
    car_model_free(car);
    car_model_tables_close(tables);
    return ok;
}

int main(int argc, char **argv)
{
    if (argc < 4 || argc > 6) {
        fprintf(stderr,
                "usage: %s <data dir or disc> <course> <out.dcm> [max texture size]\n"
                "       %s <data dir or disc> --car <label|demo> <out dir> [max texture size]\n",
                argv[0], argv[0]);
        return 2;
    }
    int car = !strcmp(argv[2], "--car");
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
            ok &= convert_car(vol, moon_default_field[i], argv[4]);
        gt4_vol_close(vol);
        return ok ? 0 : 1;
    }
    if (car) {
        int ok = convert_car(vol, argv[3], argv[4]);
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
    int ok = write_dcm(argv[3], sets, argv[2]);
    for (int s = 0; s < DCM_SETS; s++)
        gt4_model_free(sets[s]);
    free(data);
    gt4_vol_close(vol);
    return ok ? 0 : 1;
}
