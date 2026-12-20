/*
 * make dcsim: the Dreamcast build (MOON_DC, src/platform/dc) as a Linux
 * program that draws nothing, to see what holds its memory and to debug it.
 * After iortcw's DCSIM: malloc is KOS's (mallocr.inc) on an arena the size
 * of the RAM the Dreamcast has free, from the end of gt4.elf's image
 * to the top of its RAM; texture memory is counted the same way.
 *
 *   DCSIM_MEGS=<n>     RAM of the machine, 32 by default
 *   DCSIM_PVR=1        a line a scene: vertex buffer used, VRAM free
 *   DCSIM_VRAM_KB=<n>  texture memory, 3712 by default (what the PVR leaves)
 *   DCSIM_DIR=<dir>    the run's folder: user/ (saves), shots/ (menu.txt,
 *                      args.txt), heap<n>.txt for each scripted "heap" line
 *
 * The clock is the program's own: a frame is 1/60 s however long it takes.
 */
#include <errno.h>
#include <execinfo.h>
#include <fcntl.h>
#include <dirent.h>
#include <malloc.h>
#include <pthread.h>
#include <sched.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <dc/pvr.h>

void *__real_malloc(size_t n);
void *__real_calloc(size_t n, size_t k);
void *__real_realloc(void *p, size_t n);
void __real_free(void *p);

/* ---- main RAM ------------------------------------------------------------- */

static unsigned char *arena; /* where DCSIM_HEAP_START is */
static uintptr_t mem_top, sbrk_at;
static void dump(void);
static int env(const char *name, int other);
static void *dcsim_sbrk(ptrdiff_t n)
{
    uintptr_t base = sbrk_at, next;
    n = (n + 3) & ~3;
    next = base + n;
    if (next >= mem_top) {
        printf("Out of memory. Requested sbrk_base 0x%x, was 0x%x, diff %d\n", (unsigned)next,
               (unsigned)base, (int)n);
        if (env("DCSIM_OOM", 0)) /* a heap file of what was in the way */
            dump();
        return (void *)-1;
    }
    sbrk_at = next;
    return arena + (base - DCSIM_HEAP_START);
}

#define malloc dl_malloc
#define calloc dl_calloc
#define realloc dl_realloc
#define memalign dl_memalign
#define free dl_free
#define cfree dl_cfree
#define valloc dl_valloc
#define pvalloc dl_pvalloc
#define mallinfo dl_mallinfo
#define mallopt dl_mallopt
#define malloc_stats dl_malloc_stats
#define malloc_trim dl_malloc_trim
#define malloc_usable_size dl_malloc_usable_size
#define HAVE_MMAP 0
#define MORECORE dcsim_sbrk
#define MORECORE_CLEARS 0
#define malloc_getpagesize (4096)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wmisleading-indentation"
#include "mallocr.inc"
#pragma GCC diagnostic pop
#undef malloc
#undef calloc
#undef realloc
#undef memalign
#undef free
#undef mallinfo

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;

/* every live block, and the calls that made it */
enum { SLOTS = 1 << 19, FRAMES = 12, VBLOCKS = 4096 };
typedef struct {
    void *p; /* (void *)1: was one */
    unsigned size;
    void *by[FRAMES];
} block;
static block *blocks;
static unsigned most;

static unsigned slot_of(const void *p)
{
    return (unsigned)(((uintptr_t)p >> 3) * 2654435761u) & (SLOTS - 1);
}
static void remember(void *p, size_t n)
{
    void *by[FRAMES + 2] = {0};
    unsigned i = slot_of(p);
    if (!p)
        return;
    backtrace(by, FRAMES + 2);
    while (blocks[i].p > (void *)1)
        i = (i + 1) & (SLOTS - 1);
    blocks[i].p = p;
    blocks[i].size = (unsigned)n;
    memcpy(blocks[i].by, by + 2, sizeof blocks[i].by);
}
static void forget(const void *p)
{
    for (unsigned i = slot_of(p); p && blocks[i].p; i = (i + 1) & (SLOTS - 1))
        if (blocks[i].p == p) {
            blocks[i].p = (void *)1;
            return;
        }
}

static int env(const char *name, int other)
{
    const char *s = getenv(name);
    return s && *s ? atoi(s) : other;
}
static void start(void)
{
    if (arena)
        return;
    mem_top = 0x8c000000u + (uintptr_t)env("DCSIM_MEGS", 32) * 1024 * 1024 - 64 * 1024;
    size_t size = mem_top - DCSIM_HEAP_START;
    unsigned char *at = mmap(NULL, size + 8192, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    blocks = mmap(NULL, SLOTS * sizeof *blocks, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (at == MAP_FAILED || blocks == MAP_FAILED)
        abort();
    arena = at + (DCSIM_HEAP_START & 4095);
    sbrk_at = DCSIM_HEAP_START;
    /* KOS's own before the game starts, and the game thread's stack */
    dl_malloc(105472);
    dl_malloc(DC_STACK_BYTES);
}
static int ours(const void *p)
{
    return arena && (const unsigned char *)p >= arena &&
           (const unsigned char *)p < arena + (mem_top - DCSIM_HEAP_START);
}
static void dump(void);
static void *made(void *p, size_t n)
{
    if (p) {
        remember(p, n);
        unsigned used = (unsigned)dl_mallinfo().uordblks;
        if (used > most)
            most = used;
        /* DCSIM_PEAK=<KB>: who holds what, the first time the heap is that full */
        static int told;
        if (!told && used >> 10 >= (unsigned)env("DCSIM_PEAK", 1 << 20)) {
            told = 1;
            dump();
        }
    }
    return p;
}
/* DCSIM_SPOIL=1: what is freed turns to rubbish, so using it still shows */
static void spoil(void *p)
{
    if (p && env("DCSIM_SPOIL", 0))
        memset(p, 0xdd, dl_malloc_usable_size(p));
}
void *__wrap_malloc(size_t n)
{
    pthread_mutex_lock(&lock);
    start();
    void *p = made(dl_malloc(n), n);
    pthread_mutex_unlock(&lock);
    return p;
}
void *__wrap_calloc(size_t n, size_t k)
{
    pthread_mutex_lock(&lock);
    start();
    void *p = k && n > SIZE_MAX / k ? NULL : made(dl_calloc(n, k), n * k);
    pthread_mutex_unlock(&lock);
    return p;
}
void *__wrap_memalign(size_t line, size_t n)
{
    pthread_mutex_lock(&lock);
    start();
    void *p = made(dl_memalign(line, n), n);
    pthread_mutex_unlock(&lock);
    return p;
}
void *__wrap_realloc(void *old, size_t n)
{
    if (old && !ours(old))
        return __real_realloc(old, n);
    pthread_mutex_lock(&lock);
    start();
    void *p;
    if (old && n && env("DCSIM_SPOIL", 0)) { /* always somewhere else */
        size_t had = dl_malloc_usable_size(old);
        if ((p = dl_malloc(n))) {
            memcpy(p, old, had < n ? had : n);
            spoil(old);
            dl_free(old);
        }
    } else
        p = dl_realloc(old, n);
    if (p || !n) {
        forget(old);
        made(p, n);
    }
    pthread_mutex_unlock(&lock);
    return p;
}
void __wrap_free(void *p)
{
    if (!ours(p)) { /* libc's own */
        __real_free(p);
        return;
    }
    pthread_mutex_lock(&lock);
    forget(p);
    spoil(p);
    dl_free(p);
    pthread_mutex_unlock(&lock);
}
char *__wrap_strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *p = __wrap_malloc(n);
    return p ? memcpy(p, s, n) : NULL;
}
struct mallinfo __wrap_mallinfo(void)
{
    struct mallinfo out = {0};
    pthread_mutex_lock(&lock);
    start();
    out.uordblks = dl_mallinfo().uordblks;
    pthread_mutex_unlock(&lock);
    return out;
}

/* not inlined with the type in sight: the compiler would take it as aligned */
void dcsim_header_at(uintptr_t at)
{
    if (at & 31) {
        printf("DCSIM: a PVR header at %lx, not on 32 bytes: a real Dreamcast loses its neighbours\n",
               (unsigned long)at);
        fflush(stdout);
        abort();
    }
}

/* for the profiler (dc_prof.c) */
void dcsim_memory(unsigned *all, unsigned *program, unsigned *spare)
{
    *all = (unsigned)env("DCSIM_MEGS", 32) << 20;
    *program = DCSIM_HEAP_START - 0x8c000000u;
    pthread_mutex_lock(&lock);
    *spare = (unsigned)(mem_top - sbrk_at) + (unsigned)dl_mallinfo().fordblks;
    pthread_mutex_unlock(&lock);
}

/* ---- texture memory: first fit, in 32-byte steps -------------------------- */

static struct {
    uint32_t at, size, asked;
    void *by[FRAMES];
} vram[VBLOCKS]; /* by address */
static int nvram;
static uint32_t vram_base, vram_used;

static uint32_t vram_size(void)
{
    return (uint32_t)env("DCSIM_VRAM_KB", 3712) * 1024;
}
/* The vertex buffer as the PVR fills it, in the registers dc_alive.c reads: a
   strip is kept in pieces of 6 triangles, each 3 words and its corners.
   What lies off the screen, which the real one leaves out, is counted. */
enum { VERTBUF_START = 0xa05f8128, VERTBUF_END = 0xa05f8130, VERTBUF_POS = 0xa05f8138 };
static unsigned buffer_size, kept, strip_length, vertex_words = 4;
static void keep_vertex(int last)
{
    strip_length++;
    if (!last)
        return;
    unsigned pieces = strip_length > 2 ? (strip_length - 2 + 5) / 6 : 0;
    if (pieces)
        kept += (pieces * 3 + (strip_length + 2 * (pieces - 1)) * vertex_words) * 4;
    strip_length = 0;
    *(uint32_t *)VERTBUF_POS = kept;
}

int pvr_init(const pvr_init_params_t *p)
{
    buffer_size = (unsigned)p->vertex_buf_size;
    vram_base = 0xa4800000u - vram_size();
    setvbuf(stdout, NULL, _IOLBF, 0);
    /* what the game uses by address: VRAM, the screen and where that is */
    static const struct {
        uintptr_t at;
        size_t size;
    } seen[] = {{0xa4000000u, 8 << 20}, {0xa5000000u, 8 << 20}, {0xa05f8000u, 4096}};
    for (int i = 0; i < 3; i++)
        if (mmap((void *)seen[i].at, seen[i].size, PROT_READ | PROT_WRITE,
                 MAP_PRIVATE | MAP_ANONYMOUS | MAP_FIXED_NOREPLACE, -1, 0) != (void *)seen[i].at) {
            printf("DCSIM: no memory at %lx\n", (unsigned long)seen[i].at);
            return -1;
        }
    *(uint32_t *)VERTBUF_END = buffer_size;
    return 0;
}
int pvr_shutdown(void)
{
    return 0;
}
pvr_ptr_t pvr_mem_malloc(size_t n)
{
    uint32_t at = vram_base, size = ((uint32_t)n + 31) & ~31u;
    int i = 0;
    for (; i < nvram && vram[i].at - at < size; i++)
        at = vram[i].at + vram[i].size;
    if (nvram == VBLOCKS || at + size > 0xa4800000u || !n)
        return NULL;
    memmove(vram + i + 1, vram + i, (size_t)(nvram++ - i) * sizeof *vram);
    vram[i].at = at;
    vram[i].size = size;
    vram[i].asked = (uint32_t)n;
    void *by[FRAMES + 1] = {0};
    backtrace(by, FRAMES + 1);
    memcpy(vram[i].by, by + 1, sizeof vram[i].by);
    vram_used += size;
    return (pvr_ptr_t)at;
}
void pvr_mem_free(pvr_ptr_t p)
{
    for (int i = 0; i < nvram; i++)
        if (vram[i].at == (uint32_t)p) {
            vram_used -= vram[i].size;
            memmove(vram + i, vram + i + 1, (size_t)(--nvram - i) * sizeof *vram);
            return;
        }
    printf("DCSIM: pvr_mem_free of %p, which is not allocated\n", p);
}
size_t pvr_mem_available(void)
{
    return vram_size() - vram_used;
}

/* ---- the clock ------------------------------------------------------------ */

static uint64_t now = 1000000000;
static int frame;
static uint64_t pass(uint64_t ns)
{
    return __atomic_add_fetch(&now, ns, __ATOMIC_RELAXED);
}
uint64_t timer_ns_gettime64(void)
{
    return pass(2000); /* loops that wait for a time get there */
}
void thd_sleep(int ms)
{
    pass((uint64_t)ms * 1000000);
    sched_yield();
}
void thd_pass(void)
{
    sched_yield();
}
int pvr_wait_ready(void)
{
    return 0;
}
int pvr_wait_render_done(void)
{
    return 0;
}
void pvr_scene_begin(void)
{
    kept = strip_length = 0;
}
int pvr_scene_begin_rtt(pvr_ptr_t txr, uint32_t w, uint32_t h, uint32_t stride)
{
    (void)w, (void)h, (void)stride;
    kept = strip_length = 0;
    return txr ? 0 : -1;
}
int pvr_scene_finish(void)
{
    static int tell = -1;
    if (tell < 0)
        tell = env("DCSIM_PVR", 0);
    if (tell)
        printf("PVR %d: %u KB of vertices, %u KB VRAM free\n", frame, kept >> 10,
               (unsigned)pvr_mem_available() >> 10);
    pass(16666667);
    frame++;
    return 0;
}
/* What is sent is only looked over: a bad vertex spoils a real frame.
   DCSIM_DRAW=<n>: the headers and vertices of frame n to stdout. */
int pvr_prim(const void *d, size_t n)
{
    static int told, shown = -1;
    if (shown < 0)
        shown = env("DCSIM_DRAW", 0);
    for (const uint32_t *w = d; n >= 32; n -= 32, w += 8) {
        const pvr_vertex_t *v = (const void *)w;
        int vertex = w[0] >> 29 == 7;
        vertex ? keep_vertex(w[0] >> 28 & 1) : (void)(vertex_words = w[7]);
        if (shown && frame == shown)
            vertex ? printf("DRAW v%s %.2f %.2f %.5f %.3f %.3f %08x\n", w[0] & 1u << 28 ? "e" : " ",
                            v->x, v->y, v->z, v->u, v->v, (unsigned)v->argb)
                   : printf("DRAW h %08x %08x %08x %08x\n", (unsigned)w[0], (unsigned)w[1], (unsigned)w[2],
                            (unsigned)w[3]); /* cmd, mode1, mode2, mode3 (the texture) */
        if (vertex && !(v->x > -5000 && v->x < 6000 && v->y > -5000 && v->y < 6000 && v->z > 0 &&
                        v->z < 1e6f) && told++ < 10)
            printf("DCSIM: frame %d, bad vertex %g %g %g\n", frame, v->x, v->y, v->z);
    }
    return 0;
}
int pvr_get_stats(pvr_stats_t *s)
{
    s->frame_rate = 60;
    return 0;
}

/* ---- files: /pc is pc/, its user and shots folders the run's own ---------- */

static const char *host(const char *path, char out[1024])
{
    const char *dir = getenv("DCSIM_DIR");
    if (strncmp(path, "/pc", 3) || (path[3] && path[3] != '/'))
        return path;
    if (!dir)
        dir = "build/dcsim/run";
    if (!strncmp(path, "/pc/user", 8) || !strncmp(path, "/pc/shots", 9))
        snprintf(out, 1024, "%s%s", dir, path + 3);
    else
        snprintf(out, 1024, "pc%s", path + 3);
    return out;
}
FILE *__real_fopen(const char *, const char *);
FILE *__wrap_fopen(const char *p, const char *m)
{
    char b[1024];
    return __real_fopen(host(p, b), m);
}
DIR *__real_opendir(const char *);
DIR *__wrap_opendir(const char *p)
{
    char b[1024];
    return __real_opendir(host(p, b));
}
int __real_stat(const char *, struct stat *);
int __wrap_stat(const char *p, struct stat *s)
{
    char b[1024];
    return __real_stat(host(p, b), s);
}
int __real_open(const char *, int, ...);
int __wrap_open(const char *p, int f, ...)
{
    char b[1024];
    va_list a;
    va_start(a, f);
    int mode = f & O_CREAT ? va_arg(a, int) : 0;
    va_end(a);
    return __real_open(host(p, b), f, mode);
}
int __real_access(const char *, int);
int __wrap_access(const char *p, int m)
{
    char b[1024];
    return __real_access(host(p, b), m);
}
int __real_mkdir(const char *, mode_t);
int __wrap_mkdir(const char *p, mode_t m)
{
    char b[1024];
    return __real_mkdir(host(p, b), m);
}
int __real_remove(const char *);
int __wrap_remove(const char *p)
{
    char b[1024];
    return __real_remove(host(p, b));
}
int __real_unlink(const char *);
int __wrap_unlink(const char *p)
{
    char b[1024];
    return __real_unlink(host(p, b));
}
int __real_rename(const char *, const char *);
int __wrap_rename(const char *p, const char *q)
{
    char b[1024], c[1024];
    return __real_rename(host(p, b), host(q, c));
}

/* ---- a "heap" line in shots/menu.txt: who holds what, for tools/dcsim.py -- */

static void dump(void)
{
    static int count;
    char name[1024];
    const char *dir = getenv("DCSIM_DIR");
    snprintf(name, sizeof name, "%s/heap%d.txt", dir ? dir : "build/dcsim/run", ++count);
    FILE *f = __real_fopen(name, "w");
    if (!f)
        return;
    fprintf(f, "# ram %u %u %u vram %u %u\n", (unsigned)dl_mallinfo().uordblks, most,
            (unsigned)(mem_top - DCSIM_HEAP_START), (unsigned)vram_used, (unsigned)vram_size());
    for (unsigned i = 0; i < SLOTS; i++)
        if (blocks[i].p > (void *)1) {
            fprintf(f, "M %u", blocks[i].size);
            for (int k = 0; k < FRAMES && blocks[i].by[k]; k++)
                fprintf(f, " %p", blocks[i].by[k]);
            fputc('\n', f);
        }
    for (int i = 0; i < nvram; i++) {
        fprintf(f, "V %u", (unsigned)vram[i].size);
        for (int k = 0; k < FRAMES && vram[i].by[k]; k++)
            fprintf(f, " %p", vram[i].by[k]);
        fputc('\n', f);
    }
    fclose(f);
    printf("DCSIM: %s\n", name);
}
void dc_memtrace_dump(void)
{
    pthread_mutex_lock(&lock);
    dump();
    pthread_mutex_unlock(&lock);
}
