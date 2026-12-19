/* The physics' memory and the disc's tables (phys_mem.h). */
#include "phys_mem.h"
#include "inflate.h"
#include "platform/platform.h"
#include "vol.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if UINTPTR_MAX > 0xffffffffu
#include <sys/mman.h>
#endif

#define CORE_MAGIC 0x176265b3u
#define CORE_RECORDS 0x12cu

_Alignas(32) gt4_tables gt4_tab;
_Alignas(32) uint8_t gt4_scratch_mem[0x800];

/* One piece of CORE.GT4: its place in the file's map, its size, and where it goes. */
typedef struct {
    uint32_t at, size;
    uint8_t *dst;
} piece;

/* The tuning tables' place in CORE.GT4's map; the links inside them count from it. */
#define TUNE_AT 0x00620000u

static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

/* CORE.GT4 is a list of records {place, size, bytes}: what one of them, its
   bytes at `off` of the file or image, has of the pieces. */
static int take(const piece *want, int n, uint32_t at, uint32_t size, uint64_t off,
                const uint8_t *image, plat_file *file, size_t *got)
{
    for (int i = 0; i < n; i++) {
        uint32_t a = want[i].at > at ? want[i].at : at,
                 b = want[i].at + want[i].size < at + size ? want[i].at + want[i].size : at + size;
        if (a >= b)
            continue;
        if (image)
            memcpy(want[i].dst + (a - want[i].at), image + off + (a - at), b - a);
        else if (plat_file_read_at(file, off + (a - at), want[i].dst + (a - want[i].at), b - a) !=
                 b - a)
            return 0;
        *got += b - a;
    }
    return 1;
}

/* From the unpacked file make assets writes; -1 when there is none. */
static int read_unpacked(const char *disc, const piece *want, int n, size_t *got)
{
    char path[1400];
    uint8_t h[8];
    if ((size_t)snprintf(path, sizeof path, "%s/root/CORE.BIN", disc ? disc : "") >= sizeof path)
        return -1;
    plat_file *f = plat_file_open(path);
    if (!f)
        return -1;
    uint64_t size = plat_file_size(f);
    int ok = plat_file_read_at(f, 0x100, h, 4) == 4 && le32(h) == CORE_MAGIC;
    for (uint64_t at = CORE_RECORDS; ok && at + 8 <= size;) {
        ok = plat_file_read_at(f, at, h, 8) == 8 && le32(h + 4) <= size - at - 8;
        if (ok)
            ok = take(want, n, le32(h), le32(h + 4), at + 8, NULL, f, got);
        at += 8 + (uint64_t)le32(h + 4);
    }
    plat_file_close(f);
    return ok;
}

/* From the disc's own packed file. */
static int read_packed(const char *disc, const piece *want, int n, size_t *got)
{
    size_t len = 0;
    uint8_t *raw = gt4_disc_read_root(disc, "CORE.GT4", &len), *img = NULL;
    int ok = raw && len >= 6 && raw[0] == 1 && raw[1] == 1;
    uint32_t size = ok ? le32(raw + 2) : 0;
    ok = ok && size >= CORE_RECORDS && (img = malloc(size)) &&
         core_inflate_raw(raw + 6, len - 6, img, size) == size && le32(img + 0x100) == CORE_MAGIC;
    for (uint32_t at = CORE_RECORDS; ok && size - at >= 8;) {
        uint32_t place = le32(img + at), bytes = le32(img + at + 4);
        at += 8;
        ok = bytes <= size - at && take(want, n, place, bytes, at, img, NULL, got);
        at += ok ? bytes : 0;
    }
    free(raw);
    free(img);
    return ok;
}

static int read_core(const char *disc, const piece *want, int n)
{
    size_t got = 0, all = 0;
    for (int i = 0; i < n; i++)
        all += want[i].size;
    int ok = read_unpacked(disc, want, n, &got);
    if (ok < 0)
        ok = read_packed(disc, want, n, &got);
    return ok && got == all;
}

int gt4_core_read(const char *disc, uint32_t at, void *dst, size_t size)
{
    piece p = {at, (uint32_t)size, dst};
    return read_core(disc, &p, 1);
}

int gt4_tables_load(gt4_tables *t, const char *disc, char *msg, size_t len)
{
    memset(t, 0, sizeof *t);
    const piece want[] = {
        {TUNE_AT, sizeof t->tune, t->tune},
        {0x0069f4c8u, 0x10, t->fixed + GT4_FIX_VIEW},
        {0x0069f780u, 0x180, t->fixed + GT4_FIX_CAREER},
        {0x006a0250u, 0x48, t->fixed + GT4_FIX_FALLOFF},
        {0x006a3978u, 0x50, t->fixed + GT4_FIX_GADGET},
        {0x006a4028u, 0x10, t->fixed + GT4_FIX_TYRES},
        {0x006a6910u, 0x78, t->fixed + GT4_FIX_MILEAGE},
    };
    if (read_core(disc, want, (int)(sizeof want / sizeof want[0])))
        return 1;
    snprintf(msg, len, "cannot read the disc's CORE.GT4 (another disc?)");
    return 0;
}

/* The curves among the tables that point at their own points: {where the
   curve's x link is, the x points}, the y link in the next word. The last is
   filled in by the set-up, its points in the work tables. */
static void set_links(void)
{
    static const uint16_t links[][2] = {
        {0xbac, 0xb90}, {0xbb0, 0xb90}, {0xbfc, 0xbd8}, {0xc00, 0xbd8},
        {0xc84, 0xc08}, {0xc88, 0xc30}, {0xc94, 0xc08}, {0xc98, 0xc58},
    };
    for (size_t i = 0; i < sizeof links / sizeof links[0]; i++) {
        uint32_t v = GT4_TUNE(links[i][1]);
        memcpy(gt4_tab.tune + links[i][0], &v, 4);
    }
    uint32_t x = GT4_WORK(0xb68), y = GT4_WORK(0xb98);
    memcpy(gt4_tab.tune + 0xca4, &x, 4);
    memcpy(gt4_tab.tune + 0xca8, &y, 4);
}

void gt4_tables_use(const gt4_tables *t)
{
    gt4_tab = *t;
    set_links();
}

gt4_tables *gt4_tables_push(void)
{
    gt4_tables *kept = malloc(sizeof *kept);
    if (kept)
        *kept = gt4_tab;
    return kept;
}

void gt4_tables_pop(gt4_tables *kept)
{
    if (kept)
        gt4_tab = *kept;
    free(kept);
}

#if UINTPTR_MAX > 0xffffffffu
/* 64-bit: from below 4 GB, where a 32-bit word can hold the address */
uint32_t gt4_mem_new(size_t size)
{
    size += 16;
    uint64_t *p = mmap(NULL, size, PROT_READ | PROT_WRITE,
                       MAP_PRIVATE | MAP_ANONYMOUS | MAP_32BIT, -1, 0);
    if (p == MAP_FAILED)
        return 0;
    *p = size;
    return GT4_ADDR(p) + 16;
}

void gt4_mem_free(uint32_t obj)
{
    if (obj) {
        uint64_t *p = (uint64_t *)(uintptr_t)(obj - 16);
        munmap(p, *p);
    }
}
#else
uint32_t gt4_mem_new(size_t size)
{
    return GT4_ADDR(calloc(1, size));
}

void gt4_mem_free(uint32_t obj)
{
    free((void *)(uintptr_t)obj);
}
#endif
