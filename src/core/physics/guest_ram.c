/* The physics' sparse guest memory (guest_ram.h). */
#include "guest_ram.h"
#include "inflate.h"
#include "platform/platform.h"
#include "vol.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CORE_MAGIC 0x176265b3u
#define CORE_RECORDS 0x12cu
/* Pages a fault allocates together (one aligned 64 KB group), so nearby
   accesses share one contiguous block. */
#ifndef FAULT_GROUP
#define FAULT_GROUP 4u
#endif

typedef struct chunk {
    struct chunk *next;
    size_t size;
} chunk;

typedef struct {
    uint32_t va, size, off;
} core_record;

struct gt4_ram {
    uintptr_t page[GT4_PAGES]; /* biased (guest_ram.h); live in gt4_phys_tab while current */
    chunk *chunks;
    size_t bytes;
    uint8_t *core;     /* CORE.GT4 unpacked, or */
    plat_file *source; /* <folder>/root/CORE.BIN, the same written by make assets */
    core_record *recs;
    int nrecs;
};

gt4_ram *gt4_phys_ram;
#ifdef MOON_RAM_TRACE
uint8_t gt4_ram_seen[0x2000];
#endif
uintptr_t gt4_phys_tab[GT4_PAGES];

static uintptr_t *tab(gt4_ram *ram)
{
    return ram == gt4_phys_ram ? gt4_phys_tab : ram->page;
}

static uint8_t *host(const uintptr_t *t, uint32_t p)
{
    return t[p] ? (uint8_t *)(t[p] + ((uintptr_t)p << GT4_PAGE_SHIFT)) : NULL;
}

static uint32_t le32(const uint8_t *p)
{
    return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

gt4_ram *gt4_ram_new(void)
{
    return calloc(1, sizeof(gt4_ram));
}

static void drop_pages(gt4_ram *ram)
{
    for (chunk *c = ram->chunks, *next; c; c = next) {
        next = c->next;
        free(c);
    }
    ram->chunks = NULL;
    ram->bytes = 0;
    memset(tab(ram), 0, sizeof ram->page);
}

void gt4_ram_free(gt4_ram *ram)
{
    if (!ram)
        return;
    if (gt4_phys_ram == ram)
        gt4_ram_use(NULL);
    drop_pages(ram);
    gt4_ram_drop_core(ram);
    free(ram);
}

void gt4_ram_reset(gt4_ram *ram)
{
    if (ram)
        drop_pages(ram);
}

void gt4_ram_drop_core(gt4_ram *ram)
{
    if (!ram)
        return;
    free(ram->core);
    free(ram->recs);
    if (ram->source)
        plat_file_close(ram->source);
    ram->source = NULL;
    ram->core = NULL;
    ram->recs = NULL;
    ram->nrecs = 0;
}

void gt4_ram_use(gt4_ram *ram)
{
    if (ram == gt4_phys_ram)
        return;
    if (gt4_phys_ram)
        memcpy(gt4_phys_ram->page, gt4_phys_tab, sizeof gt4_phys_tab);
    if (ram)
        memcpy(gt4_phys_tab, ram->page, sizeof gt4_phys_tab);
    else
        memset(gt4_phys_tab, 0, sizeof gt4_phys_tab);
    gt4_phys_ram = ram;
}

size_t gt4_ram_bytes(const gt4_ram *ram)
{
    return ram ? ram->bytes : 0;
}

/* The unpacked image beside the packed one: only its record list stays in
   memory, pages are read as they are first touched. */
static int open_core_file(gt4_ram *ram, const char *disc)
{
    char path[1400];
    uint8_t h[8];
    if ((size_t)snprintf(path, sizeof path, "%s/root/CORE.BIN", disc ? disc : "") >= sizeof path)
        return 0;
    plat_file *f = plat_file_open(path);
    if (!f)
        return 0;
    uint64_t size = plat_file_size(f);
    core_record *recs = NULL;
    int n = 0, cap = 0, ok = plat_file_read_at(f, 0x100, h, 4) == 4 && le32(h) == CORE_MAGIC;
    for (uint64_t at = CORE_RECORDS; ok && at + 8 <= size;) {
        if (n == cap) {
            core_record *grown = realloc(recs, (size_t)(cap = cap ? cap * 2 : 16) * sizeof *grown);
            if (!grown) {
                ok = 0;
                break;
            }
            recs = grown;
        }
        ok = plat_file_read_at(f, at, h, 8) == 8;
        core_record r = {le32(h), le32(h + 4), (uint32_t)at + 8};
        ok = ok && r.size <= size - at - 8 && r.va <= GT4_RAM_SIZE && r.size <= GT4_RAM_SIZE - r.va;
        recs[n++] = r;
        at += 8 + (uint64_t)r.size;
    }
    if (!ok || !n) {
        free(recs);
        plat_file_close(f);
        return 0;
    }
    gt4_ram_drop_core(ram);
    ram->source = f;
    ram->recs = recs;
    ram->nrecs = n;
    drop_pages(ram);
    return 1;
}

int gt4_ram_load_core(gt4_ram *ram, const char *disc, char *msg, size_t len)
{
    if (open_core_file(ram, disc))
        return 1;
    size_t n = 0;
    uint8_t *raw = gt4_disc_read_root(disc, "CORE.GT4", &n), *img;
    uint32_t size;
    int count = 0;
    if (!raw || n < 6 || raw[0] != 1 || raw[1] != 1) {
        snprintf(msg, len, "no CORE.GT4 on the disc");
        free(raw);
        return 0;
    }
    size = le32(raw + 2);
    img = malloc(size ? size : 1);
    if (!img || core_inflate_raw(raw + 6, n - 6, img, size) != size || size < CORE_RECORDS ||
        le32(img + 0x100) != CORE_MAGIC) {
        snprintf(msg, len, "CORE.GT4: cannot unpack (another disc?)");
        free(raw);
        free(img);
        return 0;
    }
    free(raw);
    for (uint32_t at = CORE_RECORDS; at + 8 <= size; count++) {
        uint32_t va = le32(img + at), sz = le32(img + at + 4);
        at += 8;
        if (sz > size - at || va > GT4_RAM_SIZE || sz > GT4_RAM_SIZE - va) {
            snprintf(msg, len, "CORE.GT4: record out of range");
            free(img);
            return 0;
        }
        at += sz;
    }
    gt4_ram_drop_core(ram);
    ram->recs = calloc((size_t)count + 1, sizeof *ram->recs);
    if (!ram->recs) {
        free(img);
        ram->core = NULL;
        snprintf(msg, len, "out of memory");
        return 0;
    }
    ram->core = img;
    ram->nrecs = 0;
    for (uint32_t at = CORE_RECORDS; at + 8 <= size;) {
        core_record *r = &ram->recs[ram->nrecs++];
        r->va = le32(img + at);
        r->size = le32(img + at + 4);
        r->off = at + 8;
        at += 8 + r->size;
    }
    drop_pages(ram);
    return 1;
}

/* A page's starting contents: zero, with any CORE.GT4 bytes it holds. */
static void fill_page(const gt4_ram *ram, uint32_t page, uint8_t *dst)
{
    uint32_t lo = page << GT4_PAGE_SHIFT, hi = lo + GT4_PAGE_SIZE;
    memset(dst, 0, GT4_PAGE_SIZE);
    for (int i = 0; i < ram->nrecs; i++) {
        const core_record *r = &ram->recs[i];
        uint32_t a = r->va > lo ? r->va : lo, b = r->va + r->size < hi ? r->va + r->size : hi;
        if (a >= b)
            continue;
        if (ram->core)
            memcpy(dst + (a - lo), ram->core + r->off + (a - r->va), b - a);
        else if (plat_file_read_at(ram->source, r->off + (a - r->va), dst + (a - lo), b - a) != b - a) {
            fprintf(stderr, "guest RAM: cannot read CORE.BIN\n");
            abort();
        }
    }
}

static uint8_t *alloc_block(gt4_ram *ram, uint32_t pages)
{
    size_t size = (size_t)pages * GT4_PAGE_SIZE;
    /* the header is padded to 64 bytes so the pages stay well aligned */
    chunk *c = malloc(64 + size);
    if (!c) {
        fprintf(stderr, "guest RAM: out of memory (%zu bytes)\n", size);
        abort();
    }
    c->next = ram->chunks;
    c->size = size;
    ram->chunks = c;
    ram->bytes += size;
    return (uint8_t *)c + 64;
}

/* Pages [first, last] backed by one new block; present pages are moved in. */
static void back(gt4_ram *ram, uint32_t first, uint32_t last)
{
    uintptr_t *t = tab(ram);
    uint8_t *block = alloc_block(ram, last - first + 1);
    for (uint32_t p = first; p <= last; p++) {
        uint8_t *dst = block + (size_t)(p - first) * GT4_PAGE_SIZE, *old = host(t, p);
        if (old)
            memcpy(dst, old, GT4_PAGE_SIZE);
        else
            fill_page(ram, p, dst);
        t[p] = (uintptr_t)dst - ((uintptr_t)p << GT4_PAGE_SHIFT);
    }
}

static uint8_t *page_of(gt4_ram *ram, uint32_t addr)
{
    uintptr_t *t = tab(ram);
    uint32_t p = (addr & GT4_RAM_MASK) >> GT4_PAGE_SHIFT;
    if (!t[p]) {
        /* the run of absent pages around p within its aligned group */
        uint32_t g = p & ~(FAULT_GROUP - 1u), first = p, last = p;
        while (first > g && !t[first - 1])
            first--;
        while (last + 1 < g + FAULT_GROUP && !t[last + 1])
            last++;
        back(ram, first, last);
    }
    return host(t, p);
}

uintptr_t gt4_ram_fault(uint32_t addr)
{
    uint32_t p = (addr & GT4_RAM_MASK) >> GT4_PAGE_SHIFT;
    page_of(gt4_phys_ram, addr);
    return gt4_phys_tab[p];
}

void gt4_ram_map(gt4_ram *ram, uint32_t addr, uint32_t size)
{
    uint32_t first, last;
    if (!size)
        return;
    addr &= GT4_RAM_MASK;
    first = addr >> GT4_PAGE_SHIFT;
    last = (addr + size - 1u) >> GT4_PAGE_SHIFT;
    if (last >= GT4_PAGES)
        last = GT4_PAGES - 1u;
    /* already one contiguous block? */
    /* biased entries of one block are all equal */
    uintptr_t *t = tab(ram);
    int contiguous = t[first] != 0;
    for (uint32_t p = first + 1; contiguous && p <= last; p++)
        contiguous = t[p] == t[first];
    if (!contiguous)
        back(ram, first, last);
}

void gt4_ram_read(gt4_ram *ram, uint32_t addr, void *dst, size_t size)
{
    uint8_t *out = dst;
    while (size) {
        uint32_t off = addr & GT4_PAGE_MASK;
        size_t n = GT4_PAGE_SIZE - off < size ? GT4_PAGE_SIZE - off : size;
        memcpy(out, page_of(ram, addr) + off, n);
        out += n;
        addr += (uint32_t)n;
        size -= n;
    }
}

void gt4_ram_write(gt4_ram *ram, uint32_t addr, const void *src, size_t size)
{
    const uint8_t *in = src;
    while (size) {
        uint32_t off = addr & GT4_PAGE_MASK;
        size_t n = GT4_PAGE_SIZE - off < size ? GT4_PAGE_SIZE - off : size;
        memcpy(page_of(ram, addr) + off, in, n);
        in += n;
        addr += (uint32_t)n;
        size -= n;
    }
}

#ifdef MOON_RAM_CHECK
/* Check builds: a car must be one contiguous block (car_p walks it). */
uint8_t *gt4_car_host_checked(uint32_t car)
{
    uint32_t a = car & GT4_RAM_MASK, first = a >> GT4_PAGE_SHIFT,
             last = (a + 0x10a0u - 1u) >> GT4_PAGE_SHIFT;
    uint8_t *p = page_of(gt4_phys_ram, a) + (a & GT4_PAGE_MASK);
    if (car && last < GT4_PAGES) {
        page_of(gt4_phys_ram, a + 0x10a0u - 1u);
        for (uint32_t q = first + 1; q <= last; q++)
            if (gt4_phys_tab[q] != gt4_phys_tab[first]) {
                fprintf(stderr, "guest RAM: car %08x is not one block\n", car);
                abort();
            }
    }
    return p;
}
#endif

#ifdef MOON_RAM_PROFILE
#undef gt4_ptr
typedef struct {
    const char *file;
    int line;
    uint64_t n;
} count_slot;
static count_slot counts[1 << 16];
int gt4_ram_counting;
void gt4_ram_count(const char *file, int line)
{
    if (!gt4_ram_counting)
        return;
    uint32_t h = ((uint32_t)(uintptr_t)file * 2654435761u ^ (uint32_t)line * 40503u) & 0xffffu;
    while (counts[h].file && (counts[h].file != file || counts[h].line != line))
        h = (h + 1) & 0xffffu;
    counts[h].file = file;
    counts[h].line = line;
    counts[h].n++;
}
void gt4_ram_count_dump(FILE *f)
{
    for (int i = 0; i < 1 << 16; i++)
        if (counts[i].n)
            fprintf(f, "%llu %s:%d\n", (unsigned long long)counts[i].n, counts[i].file, counts[i].line);
}
#endif
