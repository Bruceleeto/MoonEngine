/* What can be seen from where on a course, for the Dreamcast:
     gt4_hide <pc/dc/crs> <course>... [--test]
   Reads <course>.dcm and .crs, writes <course>.vis (dcm.h). From places all over
   the road the graphics card draws what the game's own list names there; a group
   of which not one pixel shows, from any of them, need not be sent. Careful
   rather than keen: only solid strips hide anything (no fences, no trees), what
   lies on a surface is pulled nearer, and a step has the steps beside it too.
   --test looks from other places, taken at random, and counts the pixels that
   would be missing. */
#define GL_GLEXT_PROTOTYPES
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GL/glcorearb.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "course.h"
#include "../../src/platform/dc/dcm.h"

enum { SIZE = 1024, EYES = 48, TEST = 12 };
typedef struct {
    uint32_t first[4], count[4]; /* indices: solid one-sided, solid, the rest one-sided, the rest */
    dcm_group g;
} piece;

static uint32_t rd32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

static uint8_t *read_file(const char *path, size_t *n)
{
    FILE *f = fopen(path, "rb");
    uint8_t *d = NULL;
    if (f && !fseek(f, 0, SEEK_END)) {
        *n = (size_t)ftell(f);
        rewind(f);
        d = malloc(*n + 1);
        if (d && fread(d, 1, *n, f) != *n) {
            free(d);
            d = NULL;
        }
    }
    if (f)
        fclose(f);
    return d;
}

/* ---- the road's middle (the same as the viewer's parseRoad) ---------------- */

typedef struct {
    float p[3], half;
} point;
static float dist(const point *a, const point *b)
{
    float x = a->p[0] - b->p[0], y = a->p[1] - b->p[1], z = a->p[2] - b->p[2];
    return sqrtf(x * x + y * y + z * z);
}

/* The runway's points are the track's two edges, then pieces such as the pit
   lane, one after another. Returns how many points the middle has, 0 none. */
static int middle(const gt4_course *c, point **out, int *closed)
{
    int n = c->path_count, loops = 0, at[2] = {0, 0}, len[2] = {0, 0}, open_at = 0, open_n = 0;
    float open_len = -1;
    point *all = calloc((size_t)n + 1, sizeof *all);
    if (!all)
        return 0;
    for (int i = 0; i < n; i++)
        memcpy(all[i].p, c->data + c->path + (size_t)i * 16, 12);
    for (int a = 0; a < n - 1;) {
        int cut = 0, i = a + 1;
        float gap = 60, l = 0;
        for (; i < n; i++) {
            float step = dist(&all[i], &all[i - 1]), g = dist(&all[i], &all[a]);
            if (step > 30 || l + step > c->length * 1.25f)
                break;
            l += step;
            if (l > c->length * .75f && g < gap)
                gap = g, cut = i;
        }
        if (cut) {
            if (loops < 2)
                at[loops] = a, len[loops] = cut + 1 - a;
            loops++;
        } else if (l > open_len)
            open_len = l, open_at = a, open_n = i - a;
        a = cut ? cut + 1 : i;
    }
    *closed = loops > 0;
    int m = loops ? len[0] : open_n;
    const point *p = all + (loops ? at[0] : open_at), *q = all + at[1];
    point *mid = calloc((size_t)m + 1, sizeof *mid), *even = calloc((size_t)m + 1, sizeof *even);
    for (int i = 0; mid && even && i < m; i++) {
        mid[i] = p[i];
        mid[i].half = 4;
        if (loops < 2)
            continue;
        float best = 3600, o[3] = {p[i].p[0], p[i].p[1], p[i].p[2]};
        for (int k = 0; k < len[1]; k++) { /* the nearest place on the other edge */
            const float *b = q[k].p, *e = q[(k + 1) % len[1]].p;
            float u[3], d[3], l = 0, t = 0, g = 0;
            for (int j = 0; j < 3; j++) {
                u[j] = e[j] - b[j];
                d[j] = p[i].p[j] - b[j];
                l += u[j] * u[j];
                t += d[j] * u[j];
            }
            t = l > 0 ? fminf(1, fmaxf(0, t / l)) : 0;
            for (int j = 0; j < 3; j++)
                g += (d[j] - u[j] * t) * (d[j] - u[j] * t);
            if (g < best) {
                best = g;
                for (int j = 0; j < 3; j++)
                    o[j] = b[j] + u[j] * t;
            }
        }
        for (int j = 0; j < 3; j++)
            mid[i].p[j] = (p[i].p[j] + o[j]) / 2;
        mid[i].half = best < 3600 ? fminf(12, fmaxf(2, sqrtf(best) / 2)) : 4;
    }
    for (int i = 0; mid && even && i < m; i++) { /* it jumps in bends: evened out */
        if (loops < 2) {
            even[i] = mid[i];
            continue;
        }
        for (int j = -5; j <= 5; j++) {
            const point *s = &mid[((i + j) % m + m) % m];
            for (int k = 0; k < 3; k++)
                even[i].p[k] += s->p[k] / 11;
            even[i].half += s->half / 11;
        }
    }
    free(all);
    free(mid);
    if (!even || m < 2) {
        free(even);
        return 0;
    }
    if (c->grid_count) { /* the way the cars on the grid face */
        gt4_grid g = gt4_course_grid(c, 0);
        point start = {{g.pos[0], g.pos[1], g.pos[2]}, 0};
        int near = 0;
        for (int i = 0; i < m; i++)
            if (dist(&even[i], &start) < dist(&even[near], &start))
                near = i;
        const float *a = even[near ? near - 1 : 0].p, *b = even[near + 1 < m ? near + 1 : m - 1].p;
        if ((b[0] - a[0]) * -sinf(g.heading) + (b[2] - a[2]) * -cosf(g.heading) < 0)
            for (int i = 0; i < m / 2; i++) {
                point t = even[i];
                even[i] = even[m - 1 - i];
                even[m - 1 - i] = t;
            }
    }
    *out = even;
    return m;
}

/* ---- the graphics card ----------------------------------------------------- */

static GLuint make_shader(GLenum kind, const char *text)
{
    GLuint s = glCreateShader(kind);
    GLint ok = 0;
    char log[600] = "";
    glShaderSource(s, 1, &text, NULL);
    glCompileShader(s);
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        glGetShaderInfoLog(s, sizeof log, NULL, log);
        fprintf(stderr, "hide: %s\n", log);
        exit(1);
    }
    return s;
}

static GLint u_m, u_count;
static int gl_open(void)
{
    PFNEGLGETPLATFORMDISPLAYEXTPROC get =
        (PFNEGLGETPLATFORMDISPLAYEXTPROC)eglGetProcAddress("eglGetPlatformDisplayEXT");
    PFNEGLQUERYDEVICESEXTPROC query = (PFNEGLQUERYDEVICESEXTPROC)eglGetProcAddress("eglQueryDevicesEXT");
    EGLDeviceEXT dev[8];
    EGLint n = 0;
    if (!get || !query || !query(8, dev, &n))
        n = 0;
    for (int i = 0; i <= n; i++) { /* the cards, then whatever there is */
        EGLDisplay d = i < n ? get(EGL_PLATFORM_DEVICE_EXT, dev[i], NULL) : eglGetDisplay(EGL_DEFAULT_DISPLAY);
        static const EGLint want[] = {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT, EGL_NONE};
        static const EGLint ver[] = {EGL_CONTEXT_MAJOR_VERSION, 4, EGL_CONTEXT_MINOR_VERSION, 3,
                                     EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT, EGL_NONE};
        EGLConfig cfg;
        EGLint got = 0;
        if (!d || !eglInitialize(d, NULL, NULL) || !eglBindAPI(EGL_OPENGL_API) ||
            !eglChooseConfig(d, want, &cfg, 1, &got) || !got)
            continue;
        EGLContext c = eglCreateContext(d, cfg, EGL_NO_CONTEXT, ver);
        if (c && eglMakeCurrent(d, EGL_NO_SURFACE, EGL_NO_SURFACE, c))
            break;
        if (i == n)
            return 0;
    }
    if (!eglGetCurrentContext())
        return 0;
    GLuint p = glCreateProgram(), fb, z;
    glAttachShader(p, make_shader(GL_VERTEX_SHADER,
        "#version 430\nlayout(location=0) in vec3 p; layout(location=1) in uint g; uniform mat4 m;\n"
        "flat out uint k; void main(){ k=g; gl_Position=m*vec4(p,1.); }"));
    glAttachShader(p, make_shader(GL_FRAGMENT_SHADER,
        "#version 430\nlayout(early_fragment_tests) in; flat in uint k; uniform int count;\n"
        "layout(std430,binding=0) buffer B { uint seen[]; };\n"
        "void main(){ if(count==1) seen[k]=1u; else if(count==2) atomicAdd(seen[k],1u); }"));
    glLinkProgram(p);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    glUseProgram(p);
    u_m = glGetUniformLocation(p, "m");
    u_count = glGetUniformLocation(p, "count");
    glGenFramebuffers(1, &fb);
    glBindFramebuffer(GL_FRAMEBUFFER, fb);
    glGenRenderbuffers(1, &z);
    glBindRenderbuffer(GL_RENDERBUFFER, z);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT32F, SIZE, SIZE);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, z);
    glDrawBuffer(GL_NONE);
    glReadBuffer(GL_NONE);
    glViewport(0, 0, SIZE, SIZE);
    glEnable(GL_DEPTH_TEST);
    glDepthFunc(GL_LEQUAL);
    glPolygonOffset(-1, -8);
    return ok && glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
}

static piece *pieces;
static uint32_t nworld, npieces;
static gt4_course_vision sight;
static int has_sight, nmodels;

/* the four ways round from an eye, what shows added to the card's list */
static void look(const float eye[3], int count)
{
    static GLsizei *n[4];
    static const void **at[4];
    static uint32_t cap;
    static uint8_t on[65536];
    if (cap < npieces)
        for (int k = cap = 0; k < 4; k++) {
            n[k] = realloc(n[k], sizeof **n * npieces);
            at[k] = realloc(at[k], sizeof **at * npieces);
        }
    cap = npieces;
    const uint8_t *list = has_sight ? gt4_course_vision_select(&sight, eye, NULL) : NULL;
    memset(on, list == NULL, sizeof on);
    for (int i = 0, c = list ? list[0] | list[1] << 8 : 0; i < c; i++)
        on[list[2 + i * 2] | list[3 + i * 2] << 8] = 1;
    for (int way = 0; way < 4; way++) {
        float s = way == 1 ? 1 : way == 3 ? -1 : 0, c = way == 0 ? 1 : way == 2 ? -1 : 0;
        float nr = .2f, fr = 20000, f[3] = {s, 0, -c}, r[3] = {c, 0, s};
        float a = (fr + nr) / (nr - fr), b = 2 * fr * nr / (nr - fr);
        float ez = -(f[0] * eye[0] + f[2] * eye[2]), ex = -(r[0] * eye[0] + r[2] * eye[2]);
        /* clip x = r.p, y = up, z = a * -depth + b, w = depth */
        float m[16] = {r[0], 0, -a * f[0], f[0], 0, 1, 0, 0, r[2], 0, -a * f[2], f[2], ex, -eye[1], -a * ez + b, ez};
        int k4[4] = {0, 0, 0, 0};
        for (uint32_t i = 0; i < npieces; i++) {
            const piece *p = &pieces[i];
            if (i < nworld && !on[p->g.model & 65535])
                continue;
            uint32_t all = 31;
            for (int k = 0; k < 8 && all; k++) {
                float x = k & 1 ? p->g.hi[0] : p->g.lo[0], y = k & 2 ? p->g.hi[1] : p->g.lo[1], z = k & 4 ? p->g.hi[2] : p->g.lo[2];
                float w = f[0] * x + f[2] * z + ez, X = r[0] * x + r[2] * z + ex, Y = y - eye[1];
                all &= (uint32_t)((X < -w) | (X > w) << 1 | (Y < -w) << 2 | (Y > w) << 3 | (w < nr) << 4);
            }
            for (int k = 0; !all && k < 4; k++)
                if (p->count[k]) {
                    n[k][k4[k]] = (GLsizei)p->count[k];
                    at[k][k4[k]++] = (const void *)(uintptr_t)(p->first[k] * 4u);
                }
        }
        glUniformMatrix4fv(u_m, 1, GL_FALSE, m);
        glDepthMask(GL_TRUE);
        glClear(GL_DEPTH_BUFFER_BIT);
        glUniform1i(u_count, 0);
        for (int k = 0; k < 2; k++) {
            (k ? glDisable : glEnable)(GL_CULL_FACE);
            glMultiDrawElements(GL_TRIANGLES, n[k], GL_UNSIGNED_INT, at[k], k4[k]);
        }
        glDepthMask(GL_FALSE);
        glEnable(GL_POLYGON_OFFSET_FILL);
        glUniform1i(u_count, count);
        for (int k = 0; k < 4; k++) {
            (k & 1 ? glDisable : glEnable)(GL_CULL_FACE);
            glMultiDrawElements(GL_TRIANGLES, n[k], GL_UNSIGNED_INT, at[k], k4[k]);
        }
        glDisable(GL_POLYGON_OFFSET_FILL);
    }
}

static void answers(uint32_t *seen)
{
    static const uint32_t zero;
    glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
    glGetBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, npieces * 4, seen);
    glClearBufferData(GL_SHADER_STORAGE_BUFFER, GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, &zero);
}

/* ---- a course -------------------------------------------------------------- */

static uint32_t rnd(void)
{
    static uint32_t s = 1;
    s ^= s << 13;
    s ^= s >> 17;
    return s ^= s << 5;
}
static float unit(void) { return (float)(rnd() >> 8) / 16777216.0f; }

static dcm_vis vis;
static dcm_vis_step *steps;
static void eye_at(int i, float along, float side, float up, float eye[3])
{
    int n = (int)vis.nsteps, a = i ? i - 1 : vis.closed ? n - 1 : 0, b = i + 1 < n ? i + 1 : vis.closed ? 0 : i;
    const dcm_vis_step *s = &steps[i];
    float fx = steps[b].p[0] - steps[a].p[0], fy = steps[b].p[1] - steps[a].p[1], fz = steps[b].p[2] - steps[a].p[2];
    float l = sqrtf(fx * fx + fz * fz);
    l = l < 1 ? 1 : l;
    eye[0] = s->p[0] + fx / l * along - fz / l * side * s->half;
    eye[1] = s->p[1] + fy / l * along + up;
    eye[2] = s->p[2] + fz / l * along + fx / l * side * s->half;
}

static int course(const char *dir, const char *name, int test)
{
    char path[700], tmp[710];
    size_t size, crs_size;
    snprintf(path, sizeof path, "%s/%s.dcm", dir, name);
    uint8_t *d = read_file(path, &size);
    snprintf(path, sizeof path, "%s/%s.crs", dir, name);
    uint8_t *crs = read_file(path, &crs_size);
    gt4_course road;
    dcm_header h;
    if (!d || !crs || size < sizeof h || !gt4_course_open(&road, crs, crs_size) ||
        (memcpy(&h, d, sizeof h), h.magic != DCM_PACKED)) {
        fprintf(stderr, "hide: %s: cannot be read\n", name);
        return 0;
    }
    point *line = NULL;
    int closed = 0, np = middle(&road, &line, &closed);
    float length = 0;
    for (int i = 1; i < np; i++)
        length += dist(&line[i], &line[i - 1]);
    memset(&vis, 0, sizeof vis);
    vis.nsteps = (uint32_t)(length / DCM_VIS_STEP);
    snprintf(path, sizeof path, "%s/%s.vis", dir, name);
    if (vis.nsteps < 4 || vis.nsteps > 60000) { /* a hall, a photo place: the game does without */
        printf("%-22s no driving line\n", name);
        remove(path);
        free(d), free(crs), free(line);
        return 1;
    }
    vis.magic = DCM_VIS_MAGIC;
    vis.dcm_size = (uint32_t)size;
    vis.closed = (uint32_t)closed;
    steps = calloc(vis.nsteps, sizeof *steps);
    float m = 0;
    for (uint32_t i = 0, k = 1; i < vis.nsteps; i++) {
        float want = (float)i * DCM_VIS_STEP, l;
        while ((l = dist(&line[k], &line[k - 1])), m + l < want && (int)k + 1 < np)
            m += l, k++;
        float t = l > 0 ? fminf(1, (want - m) / l) : 0;
        for (int j = 0; j < 3; j++)
            steps[i].p[j] = line[k - 1].p[j] + (line[k].p[j] - line[k - 1].p[j]) * t;
        steps[i].half = line[k - 1].half + (line[k].half - line[k - 1].half) * t;
    }
    if (road.grid_count) {
        gt4_grid g = gt4_course_grid(&road, 0);
        float near = 1e18f;
        for (uint32_t i = 0; i < vis.nsteps; i++) {
            float x = steps[i].p[0] - g.pos[0], y = steps[i].p[1] - g.pos[1], z = steps[i].p[2] - g.pos[2], q = x * x + y * y + z * z;
            if (q < near)
                near = q, vis.start = i;
        }
    }

    /* the .dcm: the lists, then past the textures to the two sets */
    size_t o = sizeof h + sizeof(dcm_sheen) + h.lamp_size;
    has_sight = h.vision_size && gt4_course_vision_open(&sight, d + o, h.vision_size, h.nmodels);
    nmodels = (int)h.nmodels;
    o += h.vision_size;
    for (uint32_t i = 0; i < h.ntex; i++)
        o += sizeof(dcm_texture) + rd32(d + o + 8);
    float *pos = NULL;
    uint32_t *ids = NULL, *idx = NULL, nv = 0, ni = 0;
    uint8_t *pass = NULL;
    pieces = NULL;
    npieces = 0;
    vis.dcm_hash = 2166136261u;
    for (int set = 0; set <= DCM_FAR; set++) {
        dcm_set n;
        memcpy(&n, d + o, sizeof n);
        const dcm_group *g = (const void *)(d + o + sizeof n);
        const dcm_strip *s = (const void *)(g + n.ngroups);
        const dcm_grid *grid = (const void *)(s + n.nstrips);
        uint32_t colours = rd32((const uint8_t *)(grid + n.ngroups));
        const dcm_pvert *v = (const void *)((const uint8_t *)(grid + n.ngroups) + 4 + colours * 4);
        o = (size_t)((const uint8_t *)(v + n.nverts) - d) + (n.nmats ? n.nverts * 4 + n.nmats * sizeof(dcm_mat) : 0);
        if (o > size)
            return 0;
        vis.dcm_hash = dcm_vis_hash(g, n.ngroups, vis.dcm_hash);
        pieces = realloc(pieces, sizeof *pieces * (npieces + n.ngroups + 1));
        pass = realloc(pass, npieces + n.ngroups + 1);
        pos = realloc(pos, 12 * (nv + n.nverts + 1));
        ids = realloc(ids, 4 * (nv + n.nverts + 1));
        idx = realloc(idx, 12 * (ni / 3 + n.nverts + 1));
        for (uint32_t i = 0; i < n.ngroups; i++) {
            piece *p = &pieces[npieces + i];
            p->g = g[i];
            pass[npieces + i] = 0;
            for (uint32_t k = 0; k < g[i].nverts; k++) {
                for (int j = 0; j < 3; j++)
                    pos[(nv + g[i].first_vert + k) * 3 + j] = grid[i].origin[j] + v[g[i].first_vert + k].p[j] * grid[i].step;
                ids[nv + g[i].first_vert + k] = npieces + i;
            }
            for (int kind = 0; kind < 4; kind++) {
                p->first[kind] = ni;
                uint32_t at = nv + g[i].first_vert;
                for (uint32_t k = 0; k < g[i].nstrips; at += s[g[i].first_strip + k++].len) {
                    const dcm_strip *t = &s[g[i].first_strip + k];
                    if (t->flags & DCM_STRIP_DEST_ALPHA)
                        continue; /* never drawn */
                    int rest = (t->flags & (DCM_STRIP_BLEND | DCM_STRIP_ALPHA_TEST | DCM_STRIP_ENV)) != 0;
                    pass[npieces + i] |= t->flags & DCM_STRIP_BLEND ? 4 : t->flags & DCM_STRIP_ALPHA_TEST ? 2 : 1;
                    if (kind != rest * 2 + !(t->flags & DCM_STRIP_CULL))
                        continue;
                    for (uint32_t j = 0; j + 2 < t->len; j++) {
                        idx[ni++] = at + j;
                        idx[ni++] = at + j + (j & 1 ? 2 : 1);
                        idx[ni++] = at + j + (j & 1 ? 1 : 2);
                    }
                }
                p->count[kind] = ni - p->first[kind];
            }
        }
        nv += n.nverts;
        npieces += n.ngroups;
        if (set == DCM_WORLD)
            nworld = n.ngroups;
    }
    vis.nworld = nworld;
    vis.nfar = npieces - nworld;

    GLuint vao, b[4];
    glGenVertexArrays(1, &vao);
    glBindVertexArray(vao);
    glGenBuffers(4, b);
    glBindBuffer(GL_ARRAY_BUFFER, b[0]);
    glBufferData(GL_ARRAY_BUFFER, nv * 12, pos, GL_STATIC_DRAW);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, NULL);
    glEnableVertexAttribArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, b[1]);
    glBufferData(GL_ARRAY_BUFFER, nv * 4, ids, GL_STATIC_DRAW);
    glVertexAttribIPointer(1, 1, GL_UNSIGNED_INT, 0, NULL);
    glEnableVertexAttribArray(1);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, b[2]);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, ni * 4, idx, GL_STATIC_DRAW);
    glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, b[3]);
    glBufferData(GL_SHADER_STORAGE_BUFFER, npieces * 4, NULL, GL_DYNAMIC_READ);

    uint32_t *seen = malloc(npieces * 4), n = vis.nsteps;
    uint8_t *at = calloc(n, npieces), *show = calloc(n, npieces);
    answers(seen);
    for (uint32_t i = 0; i < n; i++) {
        for (int e = 0; e < EYES; e++) {
            float eye[3];
            if (e < 5)
                eye_at((int)i, 0, (float)(e - 2) * .53f, 2.4f, eye);
            else if (e < 8)
                eye_at((int)i, 5, (float)(e - 6) * .8f, .6f, eye);
            else
                eye_at((int)i, unit() * 10 - 5, unit() * 2.12f - 1.06f, .5f + unit() * 2.3f, eye);
            look(eye, 1);
        }
        answers(seen);
        for (uint32_t g = 0; g < npieces; g++)
            at[i * npieces + g] = seen[g] != 0;
    }
    for (uint32_t i = 0; i < n; i++)
        for (int k = -2; k <= 2; k++) {
            uint32_t j = closed ? (i + n + (uint32_t)k) % n : (uint32_t)((int)i + k < 0 ? 0 : i + (uint32_t)k >= n ? n - 1 : i + (uint32_t)k);
            for (uint32_t g = 0; g < npieces; g++)
                show[i * npieces + g] |= at[j * npieces + g];
        }
    dcm_vis_run *run = NULL;
    uint8_t *runs = calloc(npieces, 1);
    int ok = 1;
    for (uint32_t g = 0; g < npieces; g++)
        for (uint32_t i = 0; i < n; i++) {
            if (!show[i * npieces + g])
                continue;
            uint32_t a = i;
            while (i + 1 < n && (show[(i + 1) * npieces + g] || (i + 2 < n && show[(i + 2) * npieces + g])))
                i++; /* a gap of one is not worth a run */
            if (runs[g] == 255) {
                run[vis.nruns - 1].last = (uint16_t)i;
                continue;
            }
            if (!(vis.nruns & 1023))
                run = realloc(run, sizeof *run * (vis.nruns + 1024));
            run[vis.nruns++] = (dcm_vis_run){(uint16_t)a, (uint16_t)i};
            runs[g]++;
        }
    /* the shapes in RAM at most: what the lists name round the car */
    uint32_t all = 0;
    uint8_t *lists = calloc(n, 65536), *want = malloc(65536);
    for (uint32_t i = 0; i < n; i++) {
        float eye[3];
        eye_at((int)i, 0, 0, 2.2f, eye);
        const uint8_t *l = has_sight ? gt4_course_vision_select(&sight, eye, NULL) : NULL;
        memset(lists + i * 65536u, !l, 65536);
        for (int k = 0, c = l ? l[0] | l[1] << 8 : 0; k < c; k++)
            lists[i * 65536u + (l[2 + k * 2] | (uint32_t)l[3 + k * 2] << 8)] = 1;
    }
    for (uint32_t i = 0; i < n; i++) {
        uint32_t sum = 0;
        memset(want, 0, 65536);
        for (int k = -DCM_VIS_BEHIND; k <= DCM_VIS_AHEAD; k++) {
            int j = (int)i + k;
            j = closed ? (j % (int)n + (int)n) % (int)n : j < 0 ? 0 : j >= (int)n ? (int)n - 1 : j;
            for (int q = 0; q < nmodels && q < 65536; q++)
                want[q] |= lists[(uint32_t)j * 65536u + (uint32_t)q];
        }
        for (uint32_t g = 0; g < nworld; g++)
            sum += want[pieces[g].g.model & 65535] ? DCM_SHAPE_BYTES(&pieces[g].g) : 0;
        vis.most = sum > vis.most ? sum : vis.most;
    }
    for (uint32_t g = 0; g < nworld; g++)
        all += DCM_SHAPE_BYTES(&pieces[g].g);

    vis.apart = has_sight && vis.most + vis.most / 16 + 131072 < all / 100 * 85;

    static const uint8_t pad[4];
    uint32_t fill = -(npieces * 2) & 3;
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    ok = f && fwrite(&vis, sizeof vis, 1, f) == 1 && fwrite(steps, sizeof *steps, n, f) == n &&
         fwrite(pass, 1, npieces, f) == npieces && fwrite(runs, 1, npieces, f) == npieces &&
         fwrite(pad, 1, fill, f) == fill && fwrite(run, sizeof *run, vis.nruns, f) == vis.nruns;
    ok = f && !fclose(f) && ok && !rename(tmp, path);

    uint64_t listed = 0, kept = 0;
    for (uint32_t i = 0; i < n; i++)
        for (uint32_t g = 0; g < nworld; g++)
            if (lists[i * 65536u + (pieces[g].g.model & 65535)])
                listed += pieces[g].g.nverts, kept += show[i * npieces + g] ? pieces[g].g.nverts : 0;
    printf("%-22s %5u steps %5u groups, shown %3.0f%% of the lists' vertices, shapes %5u KB, %5u in RAM at most, file %3lu KB",
           name, n, npieces, listed ? 100.0 * (double)kept / (double)listed : 100, all >> 10, vis.most >> 10,
           (unsigned long)((sizeof vis + n * sizeof *steps + npieces * 2 + vis.nruns * 4) >> 10));
    if (test) { /* as the race asks, from places of its own */
        uint32_t views = 0, off = 0, bad = 0, worst = 0;
        uint64_t sum = 0;
        for (uint32_t i = 0; i < n; i += n / 400 + 1) {
            float eye[3];
            eye_at((int)i, unit() * 10 - 5, unit() * 2.1f - 1.05f, .5f + unit() * 2.3f, eye);
            int s = dcm_vis_at(&vis, steps, eye);
            if (s < 0) {
                off++;
                continue;
            }
            look(eye, 2);
            answers(seen);
            uint32_t lost = 0;
            for (uint32_t g = 0; g < npieces; g++) {
                uint32_t k = 0;
                for (uint32_t q = 0; q < g; q++)
                    k += runs[q];
                int in = 0;
                for (uint32_t q = k; seen[g] && q < k + runs[g]; q++)
                    in |= s >= run[q].first && s <= run[q].last;
                lost += in ? 0 : seen[g];
            }
            views++;
            bad += lost != 0;
            sum += lost;
            worst = lost > worst ? lost : worst;
        }
        printf("; test: %u looks round, %u off the road, %u lack something, %.1f pixels on average, %u at worst of %u",
               views, off, bad, views ? (double)sum / views : 0, worst, 4 * SIZE * SIZE);
    }
    printf("\n");
    fflush(stdout);
    glDeleteBuffers(4, b);
    glDeleteVertexArrays(1, &vao);
    free(d), free(crs), free(line), free(steps), free(pos), free(ids), free(idx), free(pass), free(pieces);
    free(seen), free(at), free(show), free(run), free(runs), free(lists), free(want);
    return ok;
}

int main(int argc, char **argv)
{
    int test = argc > 2 && !strcmp(argv[argc - 1], "--test"), ok = argc - test > 2;
    if (!ok)
        fprintf(stderr, "gt4_hide <pc/dc/crs> <course>... [--test]\n");
    if (ok && !gl_open()) {
        fprintf(stderr, "hide: no OpenGL 4.3 here\n");
        return 1;
    }
    if (ok && test)
        printf("hide: %s\n", (const char *)glGetString(GL_RENDERER));
    for (int i = 2; i < argc - test; i++)
        ok = course(argv[1], argv[i], test) && ok;
    return ok ? 0 : 1;
}
