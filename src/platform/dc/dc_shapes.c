#include "dc_shapes.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <arch/timer.h>
#include <malloc.h>
#ifdef MOON_DCSIM
#include <pthread.h>
#define NAP(ms) usleep((ms) * 1000)
#else
#include <kos/thread.h>
#define NAP(ms) thd_sleep(ms)
#endif

enum { OUT, ASKED, IN };
enum { SEGMENT = 256 * 1024, QUEUE = 16, WINDOW = 8192, NONE = -1 };

/* A piece of the room: groups one after another, in the order of at. Closed
   up when there is enough free in it but no gap that is large enough. */
typedef struct {
    uint8_t *mem;
    uint32_t used; /* bytes */
    int first, asked;
} segment;
typedef struct {
    uint32_t at;
    int next;
    int16_t seg;
    uint8_t state, want, needed; /* want: steps away + 1, 0 not wanted */
} place;
typedef struct {
    int group, ok;
    uint8_t *to;
    uint32_t nstrips, nverts;
    long strips_at, verts_at;
} request;

struct dc_shapes {
    char path[400];
    dcm_vis v;
    dcm_vis_step *step;
    uint8_t *pass, *nrun, *shows; /* pass and nrun: all groups'; shows: for the step shown_at */
    dcm_vis_run *run;
    int shown_at;

    const dcm_group *g;
    const gt4_course_vision *sight;
    int nmodels, near_at, way, waiting;
    const uint8_t *list;
    uint8_t *model; /* the lists round the car: steps away + 1 */
    dcm_strip **strip;
    dcm_pvert **vert;
    long strips_at, verts_at;
    void (*in)(void *user, uint32_t group);
    void *user;
    place *p;
    segment *seg;
    int nseg;
    uint32_t seg_size;

    /* the thread's: asked is moved on by the game, done by the thread, taken by the game */
    request q[QUEUE];
    volatile unsigned asked, done;
    unsigned taken;
    volatile int quit;
    int fd, running;
#ifdef MOON_DCSIM
    pthread_t thread;
#else
    kthread_t *thread;
#endif
};
dc_shapes_count dc_shapes_stats;
static unsigned now_ms(void) { return (unsigned)(timer_ns_gettime64() / 1000000u); }
#define SYNC() __sync_synchronize()

/* ---- what shows ----------------------------------------------------------- */

dc_shapes *dc_shapes_open(const char *dcm)
{
    dc_shapes *s = calloc(1, sizeof *s);
    char path[400];
    size_t n = strlen(dcm);
    int fd = -1;
    if (!s || n < 5 || n >= sizeof path || strcmp(dcm + n - 4, ".dcm"))
        goto fail;
    strcpy(s->path, dcm);
    strcpy(path, dcm);
    strcpy(path + n - 4, ".vis");
    s->fd = s->near_at = NONE;
    s->shown_at = -2;
    s->way = 1;
    if ((fd = open(path, O_RDONLY)) < 0)
        goto fail;
    uint32_t groups, head, size;
    if (read(fd, &s->v, sizeof s->v) != (ssize_t)sizeof s->v || s->v.magic != DCM_VIS_MAGIC || s->v.nsteps < 4 ||
        s->v.nsteps > 65535 || s->v.nworld > 65535 || s->v.nfar > 65535 || s->v.nruns > 1u << 20)
        goto fail;
    groups = s->v.nworld + s->v.nfar;
    head = s->v.nsteps * (uint32_t)sizeof *s->step + ((groups * 2 + 3) & ~3u);
    size = head + s->v.nruns * (uint32_t)sizeof *s->run;
    if (!(s->step = malloc(size)) || !(s->shows = malloc(groups + 1)) || read(fd, s->step, size) != (ssize_t)size)
        goto fail;
    s->pass = (uint8_t *)(s->step + s->v.nsteps);
    s->nrun = s->pass + groups;
    s->run = (dcm_vis_run *)((uint8_t *)s->step + head);
    uint32_t runs = 0;
    for (uint32_t i = 0; i < groups; i++)
        runs += s->nrun[i];
    if (runs != s->v.nruns)
        goto fail;
    memset(s->shows, 1, groups);
    close(fd);
    return s;
fail:
    if (fd >= 0)
        close(fd);
    dc_shapes_close(s);
    return NULL;
}

int dc_shapes_fits(const dc_shapes *s, const dcm_group *world, uint32_t nworld, const dcm_group *far, uint32_t nfar)
{
    return nworld == s->v.nworld && nfar == s->v.nfar &&
           dcm_vis_hash(far, nfar, dcm_vis_hash(world, nworld, 2166136261u)) == s->v.dcm_hash;
}

int dc_shapes_apart(const dc_shapes *s) { return s && s->v.apart; }
uint32_t dc_shapes_groups(const dc_shapes *s) { return s->v.nworld; }
const uint8_t *dc_shapes_pass(const dc_shapes *s) { return s->pass; }
int dc_shapes_shows(const dc_shapes *s, uint32_t group) { return s->shows[group]; }

static void set_shows(dc_shapes *s, int at)
{
    const dcm_vis_run *r = s->run;
    if (at == s->shown_at)
        return;
    s->shown_at = at;
    for (uint32_t i = 0, n = s->v.nworld + s->v.nfar; i < n; i++) {
        int in = at < 0;
        for (int k = s->nrun[i]; k; k--, r++)
            in |= at >= r->first && at <= r->last;
        s->shows[i] = (uint8_t)in;
    }
}

/* ---- reading (the thread) -------------------------------------------------- */

typedef struct {
    long at;
    int have;
    uint8_t b[WINDOW] __attribute__((aligned(32)));
} window;

static unsigned read_bytes;
/* through a window of whole sectors: what is wanted mostly lies together */
static int fetch(dc_shapes *s, window *w, long at, uint8_t *to, uint32_t n)
{
    while (n) {
        if (at < w->at || at >= w->at + w->have) {
            w->at = at & ~2047L;
            w->have = 0;
            if (lseek(s->fd, w->at, SEEK_SET) != w->at)
                return 0;
            /* to the end of the sector it ends in: the next one often starts there */
            uint32_t all = ((uint32_t)(at - w->at) + n + 2047) & ~2047u;
            int got = (int)read(s->fd, w->b, all < WINDOW ? all : WINDOW);
            if (got <= at - w->at)
                return 0;
            w->have = got;
            read_bytes += (unsigned)got;
            dc_shapes_stats.kb_read = read_bytes >> 10;
        }
        uint32_t k = (uint32_t)(w->at + w->have - at);
        k = k < n ? k : n;
        memcpy(to, w->b + (at - w->at), k);
        at += (long)k;
        to += k;
        n -= k;
    }
    return 1;
}

static void *reader(void *arg)
{
    static window w[2]; /* the strips' and the vertices': one course at a time */
    dc_shapes *s = arg;
    w[0].have = w[1].have = 0;
    while (!s->quit) {
        if (s->done == s->asked) {
            NAP(4);
            continue;
        }
        SYNC();
        request *r = &s->q[s->done % QUEUE];
        r->ok = fetch(s, &w[0], r->strips_at, r->to, r->nstrips * (uint32_t)sizeof(dcm_strip)) &&
                fetch(s, &w[1], r->verts_at, r->to + r->nstrips * sizeof(dcm_strip), r->nverts * (uint32_t)sizeof(dcm_pvert));
        SYNC();
        s->done++;
    }
    return NULL;
}

/* ---- room ------------------------------------------------------------------ */

static void put(dc_shapes *s, int i)
{
    uint8_t *b = s->seg[s->p[i].seg].mem + s->p[i].at;
    s->strip[i] = (dcm_strip *)b;
    s->vert[i] = (dcm_pvert *)(b + s->g[i].nstrips * sizeof(dcm_strip));
}

static void drop(dc_shapes *s, int i)
{
    segment *q = &s->seg[s->p[i].seg];
    int *link = &q->first;
    while (*link != i)
        link = &s->p[*link].next;
    *link = s->p[i].next;
    q->used -= DCM_SHAPE_BYTES(&s->g[i]);
    s->p[i].state = OUT;
    s->strip[i] = NULL;
    s->vert[i] = NULL;
}

static int fit(dc_shapes *s, int q, int i)
{
    uint32_t size = DCM_SHAPE_BYTES(&s->g[i]), at = 0;
    int *link = &s->seg[q].first;
    if (s->seg[q].used + size > s->seg_size)
        return 0;
    for (;; link = &s->p[*link].next) {
        uint32_t end = *link == NONE ? s->seg_size : s->p[*link].at;
        if (end - at >= size)
            break;
        if (*link == NONE)
            return 0;
        at = end + DCM_SHAPE_BYTES(&s->g[*link]);
    }
    s->p[i].at = at;
    s->p[i].seg = (int16_t)q;
    s->p[i].next = *link;
    *link = i;
    s->seg[q].used += size;
    return 1;
}

static int add_segment(dc_shapes *s)
{
    segment *n = realloc(s->seg, sizeof *n * (size_t)(s->nseg + 1));
    if (!n)
        return 0;
    s->seg = n;
    n += s->nseg;
    n->used = 0;
    n->asked = 0;
    n->first = NONE;
    if (!(n->mem = memalign(32, s->seg_size)))
        return 0;
    s->nseg++;
    dc_shapes_stats.room_kb = (unsigned)s->nseg * (s->seg_size >> 10);
    return 1;
}

/* out: not drawn now, and wanted in more steps than this or not at all */
static int spare(const place *p, int keep)
{
    return !p->needed && (!p->want || p->want > keep);
}

static int make_room(dc_shapes *s, int i, int keep)
{
    uint32_t size = DCM_SHAPE_BYTES(&s->g[i]), best_free = 0;
    int best = NONE;
    for (int q = 0; q < s->nseg; q++) {
        uint32_t free = s->seg_size - s->seg[q].used;
        if (s->seg[q].asked)
            continue; /* the thread is writing there: nothing may move */
        for (int k = s->seg[q].first; k != NONE; k = s->p[k].next)
            free += spare(&s->p[k], keep) ? DCM_SHAPE_BYTES(&s->g[k]) : 0;
        if (free > best_free)
            best_free = free, best = q;
    }
    if (best == NONE || best_free < size)
        return 0;
    for (int k = s->seg[best].first, next; k != NONE && s->seg[best].used + size > s->seg_size; k = next) {
        next = s->p[k].next;
        if (spare(&s->p[k], keep))
            drop(s, k);
    }
    if (fit(s, best, i))
        return 1;
    uint32_t at = 0; /* closed up */
    for (int k = s->seg[best].first; k != NONE; k = s->p[k].next) {
        uint32_t n = DCM_SHAPE_BYTES(&s->g[k]);
        if (s->p[k].at != at) {
            memmove(s->seg[best].mem + at, s->seg[best].mem + s->p[k].at, n);
            s->p[k].at = at;
            put(s, k);
        }
        at += n;
    }
    return fit(s, best, i);
}

/* What is drawn now may put out what is wanted later, and have more RAM. */
static int find_room(dc_shapes *s, int i)
{
    for (int q = 0; q < s->nseg; q++)
        if (fit(s, q, i))
            return 1;
    if (make_room(s, i, 255))
        return 1;
    if (!s->p[i].needed || s->asked != s->taken) /* those on their way hold their segments */
        return 0;
    s->waiting = 1;
    return make_room(s, i, 10) || make_room(s, i, 0) || (add_segment(s) && fit(s, s->nseg - 1, i));
}

static int ask(dc_shapes *s, int i)
{
    if (s->asked - s->taken >= QUEUE || !find_room(s, i))
        return 0;
    request *r = &s->q[s->asked % QUEUE];
    r->group = i;
    r->to = s->seg[s->p[i].seg].mem + s->p[i].at;
    r->nstrips = s->g[i].nstrips;
    r->nverts = s->g[i].nverts;
    r->strips_at = s->strips_at + (long)(s->g[i].first_strip * sizeof(dcm_strip));
    r->verts_at = s->verts_at + (long)(s->g[i].first_vert * sizeof(dcm_pvert));
    s->p[i].state = ASKED;
    s->seg[s->p[i].seg].asked++;
    SYNC();
    s->asked++;
    return 1;
}

static void take(dc_shapes *s)
{
    while (s->taken != s->done) {
        SYNC();
        const request *r = &s->q[s->taken % QUEUE];
        s->seg[s->p[r->group].seg].asked--;
        if (r->ok) {
            s->p[r->group].state = IN;
            put(s, r->group);
            s->in(s->user, (uint32_t)r->group);
        } else { /* asked for again as long as it is wanted */
            drop(s, r->group);
            dc_shapes_stats.lost++;
        }
        s->taken++;
    }
}

/* the nearest first */
static void ask_wanted(dc_shapes *s)
{
    while (s->waiting && s->asked - s->taken < QUEUE) {
        int near = 256, left = 0;
        for (uint32_t i = 0; i < s->v.nworld; i++)
            if (s->p[i].want && s->p[i].state == OUT && ++left && s->p[i].want < near)
                near = s->p[i].want;
        s->waiting = left;
        for (uint32_t i = 0; left && i < s->v.nworld && s->asked - s->taken < QUEUE; i++)
            if (s->p[i].want == near && s->p[i].state == OUT && !ask(s, (int)i))
                return;
    }
}

#ifdef MOON_DCSIM
/* but for what small_strips does (dc_render.c): a mark, and u and v moved by whole repeats */
static int same_shape(const dcm_strip *a, const dcm_pvert *v, const dcm_strip *b, const dcm_pvert *w, const dcm_group *g)
{
    for (uint32_t i = 0; i < g->nstrips; i++, a++, b++) {
        if ((a->len & 0x7fff) != (b->len & 0x7fff) || a->tex != b->tex || memcmp(&a->flags, &b->flags, 4))
            return 0;
        int du = v->uv[0] - w->uv[0], dv = v->uv[1] - w->uv[1];
        if ((du | dv) & 255)
            return 0;
        for (int k = a->len; k; k--, v++, w++)
            if (memcmp(v->p, w->p, 6) || v->colour != w->colour || v->uv[0] - w->uv[0] != du || v->uv[1] - w->uv[1] != dv)
                return 0;
    }
    return 1;
}
#endif

/* ---- the frame -------------------------------------------------------------- */

static void mark(dc_shapes *s, const uint8_t *list, int far)
{
    if (!list)
        memset(s->model, far, (size_t)s->nmodels);
    for (int i = 0, n = list ? list[0] | list[1] << 8 : 0; i < n; i++)
        s->model[list[2 + i * 2] | list[3 + i * 2] << 8] = (uint8_t)far;
}

static void want_round(dc_shapes *s, int at, const uint8_t *list)
{
    int n = (int)s->v.nsteps;
    if (at == s->near_at && list == s->list)
        return;
    int moved = at - s->near_at;
    if (s->near_at >= 0 && moved && abs(moved) < 8)
        s->way = moved > 0 ? 1 : -1;
    s->near_at = at;
    s->list = list;
    memset(s->model, 0, (size_t)s->nmodels);
    for (int far = DCM_VIS_AHEAD; far >= 0; far--)
        for (int back = far <= DCM_VIS_BEHIND; back >= 0; back--) {
            int i = at + (back ? -far : far) * s->way;
            i = s->v.closed ? (i % n + n) % n : i < 0 ? 0 : i >= n ? n - 1 : i;
            float p[3] = {s->step[i].p[0], s->step[i].p[1] + 2.2f, s->step[i].p[2]};
            mark(s, gt4_course_vision_select(s->sight, p, NULL), far + 1);
        }
    mark(s, list, 1);
    for (uint32_t i = 0; i < s->v.nworld; i++)
        s->p[i].want = s->model[s->g[i].model];
    s->waiting = 1;
}

void dc_shapes_frame(dc_shapes *s, const float eye[3], const uint8_t *list)
{
    set_shows(s, dcm_vis_at(&s->v, s->step, eye));
    if (!s->running)
        return;
    for (uint32_t i = 0; i < s->v.nworld; i++)
        s->p[i].needed = 0;
    take(s);
    want_round(s, dcm_vis_near(&s->v, s->step, eye), list);
}

void dc_shapes_need(dc_shapes *s, uint32_t group)
{
    if (s->running)
        s->p[group].needed = 1;
}

void dc_shapes_wait(dc_shapes *s)
{
    if (!s->running)
        return;
    unsigned start = 0;
    int waited = 0;
    unsigned lost = dc_shapes_stats.lost;
    for (;;) {
        int out = 0, stuck = 0;
        take(s);
        for (uint32_t i = 0; i < s->v.nworld; i++)
            if (s->p[i].needed && s->p[i].state != IN) {
                out++;
                if (s->p[i].state == OUT && !ask(s, (int)i))
                    stuck = 1;
            }
        if (!out)
            break;
        if (!waited) {
            waited = 1;
            start = now_ms();
            dc_shapes_stats.waits++;
        }
        if ((stuck && s->asked == s->taken) || dc_shapes_stats.lost - lost > 20) {
            printf("shapes: %d groups cannot be had (%s)\n", out, stuck ? "no RAM" : "the disc does not answer");
            break; /* drawn without them */
        }
        NAP(1);
    }
    if (waited)
        dc_shapes_stats.wait_ms += now_ms() - start;
    ask_wanted(s);
#ifdef MOON_DCSIM
    static int frames, look = NONE; /* DCSIM_SHAPES: what is in is what is on the disc */
    look = look == NONE ? getenv("DCSIM_SHAPES") != NULL : look;
    int check = look && frames++ % 20 == 0;
    for (uint32_t i = 0; check && i < s->v.nworld; i++) {
        uint32_t a = s->g[i].nstrips * (uint32_t)sizeof(dcm_strip), n = a + s->g[i].nverts * (uint32_t)sizeof(dcm_pvert);
        uint8_t *was = s->p[i].state == IN ? malloc(n) : NULL;
        if (was && (pread(s->fd, was, a, s->strips_at + (long)(s->g[i].first_strip * sizeof(dcm_strip))) != (ssize_t)a ||
                    pread(s->fd, was + a, n - a, s->verts_at + (long)(s->g[i].first_vert * sizeof(dcm_pvert))) != (ssize_t)(n - a) ||
                    !same_shape((dcm_strip *)was, (dcm_pvert *)(was + a), s->strip[i], s->vert[i], &s->g[i]))) {
            printf("shapes: group %u is WRONG\n", i);
            abort();
        }
        free(was);
    }
#endif
    unsigned b = 0;
    for (int q = 0; q < s->nseg; q++)
        b += s->seg[q].used;
    dc_shapes_stats.kb = b >> 10;
}

int dc_shapes_start(dc_shapes *s, const dcm_group *world, const gt4_course_vision *sight, int nmodels,
                    long strips_at, long verts_at, dcm_strip **strip, dcm_pvert **vert,
                    void (*in)(void *user, uint32_t group), void *user)
{
    s->in = in;
    s->user = user;
    s->g = world;
    s->sight = sight;
    s->nmodels = nmodels;
    s->strips_at = strips_at;
    s->verts_at = verts_at;
    s->strip = strip;
    s->vert = vert;
    s->seg_size = SEGMENT;
    memset(&dc_shapes_stats, 0, sizeof dc_shapes_stats);
    read_bytes = 0;
    for (uint32_t i = 0; i < s->v.nworld; i++) {
        if (DCM_SHAPE_BYTES(&world[i]) > s->seg_size)
            s->seg_size = DCM_SHAPE_BYTES(&world[i]);
        if (world[i].model >= (uint32_t)nmodels)
            return 0;
    }
    s->p = calloc(s->v.nworld + 1, sizeof *s->p);
    s->model = malloc((size_t)nmodels + 1);
    if (!s->p || !s->model || (s->fd = open(s->path, O_RDONLY)) < 0)
        return 0;
    /* a little over the most: the groups do not fill it without gaps */
    for (uint32_t room = s->v.most + s->v.most / 16; (uint32_t)s->nseg * s->seg_size < room;)
        if (!add_segment(s))
            return 0;
#ifdef MOON_DCSIM
    s->running = !pthread_create(&s->thread, NULL, reader, s);
#else
    s->thread = thd_create(0, reader, s);
    s->running = s->thread != NULL;
#endif
    if (!s->running)
        return 0;
    float eye[3] = {s->step[s->v.start].p[0], s->step[s->v.start].p[1] + 2.2f, s->step[s->v.start].p[2]};
    dc_shapes_frame(s, eye, gt4_course_vision_select(sight, eye, NULL));
    for (uint32_t i = 0; i < s->v.nworld; i++)
        s->p[i].needed = s->p[i].want && s->p[i].want <= 12; /* the rest on the way */
    dc_shapes_wait(s);
    printf("shapes: %u KB of the course round the grid, room for %u KB, %u ms\n", dc_shapes_stats.kb,
           dc_shapes_stats.room_kb, dc_shapes_stats.wait_ms);
    dc_shapes_stats.waits = dc_shapes_stats.wait_ms = 0;
    return 1;
}

void dc_shapes_close(dc_shapes *s)
{
    if (!s)
        return;
    s->quit = 1;
    if (s->running) {
#ifdef MOON_DCSIM
        pthread_join(s->thread, NULL);
#else
        thd_join(s->thread, NULL);
#endif
    }
    if (s->fd >= 0)
        close(s->fd);
    for (int i = 0; i < s->nseg; i++)
        free(s->seg[i].mem);
    free(s->seg);
    free(s->p);
    free(s->model);
    free(s->step);
    free(s->shows);
    free(s);
}
