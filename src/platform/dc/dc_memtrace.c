/*
 * make dc MEMTRACE=1: who holds the heap. malloc and friends go through
 * here (the linker's --wrap), each block's caller kept in a table;
 * dc_memtrace_dump prints the live KB per call site, largest first, for
 * sh-elf-addr2line. Not in a normal build.
 */
#include <kos.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

void *__real_malloc(size_t n);
void *__real_calloc(size_t n, size_t k);
void *__real_realloc(void *p, size_t n);
void __real_free(void *p);
void dc_memtrace_dump(void);

enum { SLOTS = 1 << 17, SITES = 2048 };
static struct {
    uint32_t at, site, size;
} slot[SLOTS]; /* open addressing; at 1: a freed one */
static unsigned lost;

static unsigned hash(uint32_t p)
{
    return (p >> 3) * 2654435761u >> 15;
}

static void add(void *p, size_t n, void *site)
{
    if (!p)
        return;
    int irq = irq_disable();
    unsigned i = hash((uint32_t)p), k = 0;
    while (slot[i].at > 1 && ++k < SLOTS)
        i = (i + 1) & (SLOTS - 1);
    if (k < SLOTS) {
        slot[i].at = (uint32_t)p;
        slot[i].site = (uint32_t)site;
        slot[i].size = (uint32_t)n;
    } else
        lost++;
    irq_restore(irq);
}

static void drop(void *p)
{
    if (!p)
        return;
    int irq = irq_disable();
    for (unsigned i = hash((uint32_t)p), k = 0; slot[i].at && k < SLOTS; i = (i + 1) & (SLOTS - 1), k++)
        if (slot[i].at == (uint32_t)p) {
            slot[i].at = 1;
            break;
        }
    irq_restore(irq);
}

void *__wrap_malloc(size_t n)
{
    void *p = __real_malloc(n);
    add(p, n, __builtin_return_address(0));
    return p;
}
void *__wrap_calloc(size_t n, size_t k)
{
    void *p = __real_calloc(n, k);
    add(p, n * k, __builtin_return_address(0));
    return p;
}
void *__wrap_realloc(void *old, size_t n)
{
    void *p = __real_realloc(old, n);
    if (p || !n) {
        drop(old);
        add(p, n, __builtin_return_address(0));
    }
    return p;
}
void __wrap_free(void *p)
{
    drop(p);
    __real_free(p);
}

void dc_memtrace_dump(void)
{
    static struct {
        uint32_t site, bytes, blocks;
    } s[SITES];
    unsigned n = 0, all = 0;
    memset(s, 0, sizeof s);
    for (unsigned i = 0; i < SLOTS; i++) {
        if (slot[i].at <= 1)
            continue;
        unsigned k = 0;
        while (k < n && s[k].site != slot[i].site)
            k++;
        if (k == SITES)
            continue;
        if (k == n)
            s[n++].site = slot[i].site;
        s[k].bytes += slot[i].size;
        s[k].blocks++;
        all += slot[i].size;
    }
    printf("heap: %u KB at %u sites, %u lost\n", all / 1024, n, lost);
    for (int line = 0; line < 40; line++) {
        unsigned best = 0;
        for (unsigned k = 1; k < n; k++)
            if (s[k].bytes > s[best].bytes)
                best = k;
        if (!n || !s[best].bytes)
            break;
        printf("heap: %08lx %6lu KB %6lu blocks\n", (unsigned long)s[best].site,
               (unsigned long)s[best].bytes / 1024, (unsigned long)s[best].blocks);
        s[best].bytes = 0;
    }
}
