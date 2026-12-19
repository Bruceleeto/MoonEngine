/*
 * The physics' memory.
 *
 * Objects (the race, the conductor with its cars, the entries, the course's
 * runway) are plain allocations, and the links kept inside them are ordinary
 * pointers stored in 32-bit words: GT4_F32(a) and friends (phys.h) simply
 * dereference. Both targets are 32-bit; the 64-bit PC build takes its memory
 * from below 4 GB (gt4_mem_new) and is linked at a fixed low address.
 *
 * The game's constant tables come from the user's disc (CORE.GT4) and are
 * adjusted by the race's set-up, so they sit in gt4_tab, the copy in use. Menu
 * calculations that run beside a race (ratings, the garage) put it aside and
 * back with gt4_tables_push / gt4_tables_pop.
 */
#ifndef MOON_PHYS_MEM_H
#define MOON_PHYS_MEM_H

#include <stddef.h>
#include <stdint.h>

/* Where each piece of the disc's smaller tables goes in gt4_tab.fixed */
enum {
    GT4_FIX_VIEW = 0,         /* view.c: yaw stiffness and damping */
    GT4_FIX_CAREER = 0x10,    /* the career's copy of the settings (0x180) */
    GT4_FIX_FALLOFF = 0x190,  /* the car sounds' distances, [2][3][2] */
    GT4_FIX_GADGET = 0x1d8,   /* a course object's corners [5][4] */
    GT4_FIX_TYRES = 0x228,    /* tyre ratings of a record */
    GT4_FIX_MILEAGE = 0x238,  /* a used car's kilometres by age [15][2] */
    GT4_FIX_SIZE = 0x2b0
};

typedef struct {
    uint8_t tune[0x5000];        /* the tuning tables */
    uint8_t work[0x1180];        /* tables the set-up fills in */
    uint8_t fixed[GT4_FIX_SIZE]; /* small constant tables */
    uint32_t random;             /* the random generator's state */
    uint32_t pad[3];
} gt4_tables;

extern gt4_tables gt4_tab;
/* Memory for calculations, nothing kept in it from one call to the next. */
extern uint8_t gt4_scratch_mem[0x800];

#define GT4_ADDR(p) ((uint32_t)(uintptr_t)(p))
#define GT4_TUNE(off) (GT4_ADDR(gt4_tab.tune) + (off))
#define GT4_WORK(off) (GT4_ADDR(gt4_tab.work) + (off))
#define GT4_FIXED(off) (GT4_ADDR(gt4_tab.fixed) + (off))
#define GT4_SCRATCH(off) (GT4_ADDR(gt4_scratch_mem) + (off))

/* The tables as the disc has them. 0 with msg set when it has none. */
int gt4_tables_load(gt4_tables *t, const char *disc, char *msg, size_t len);
/* Makes gt4_tab a copy of `t` (links inside the tables are set for it). */
void gt4_tables_use(const gt4_tables *t);
/* The tables in use put aside (NULL: out of memory), and back. */
gt4_tables *gt4_tables_push(void);
void gt4_tables_pop(gt4_tables *kept);

/* Other data of the disc's CORE.GT4, `at` being its place in that file's map. */
int gt4_core_read(const char *disc, uint32_t at, void *dst, size_t size);

/* A zeroed object; 0 when there is no memory. */
uint32_t gt4_mem_new(size_t size);
void gt4_mem_free(uint32_t obj);

#endif
