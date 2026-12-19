/*
 * The physics' guest memory: the PS2's 32 MB address space, kept sparse.
 *
 * The physics state keeps the original game's layout and 32-bit addresses
 * (phys.h). Instead of one 32 MB block, the space is split into 4 KB pages
 * allocated when first touched. CORE.GT4 (the game's executable data) is
 * unpacked once and its pages copied in only when read, so a race costs
 * about what it uses (Tsukuba 0.65 MB, most of it the course) instead of 32.
 *
 * Page boundaries are invisible to the GT4_F32/U32/U16/U8 accessors. Code
 * that takes one pointer with gt4_ptr() and walks past a page boundary must
 * use gt4_mem_get/put/set/copy instead, or map the object first with
 * gt4_ram_map (one contiguous block for the whole span).
 */
#ifndef MOON_GUEST_RAM_H
#define MOON_GUEST_RAM_H

#include <stddef.h>
#include <stdint.h>

#define GT4_RAM_SIZE 0x02000000u
#define GT4_RAM_MASK 0x01ffffffu
#ifndef GT4_PAGE_SHIFT
#define GT4_PAGE_SHIFT 12
#endif
#define GT4_PAGE_SIZE (1u << GT4_PAGE_SHIFT)
#define GT4_PAGE_MASK (GT4_PAGE_SIZE - 1u)
#define GT4_PAGES (GT4_RAM_SIZE >> GT4_PAGE_SHIFT)

typedef struct gt4_ram gt4_ram;

/* An empty address space (every page reads as zero once touched). */
gt4_ram *gt4_ram_new(void);
void gt4_ram_free(gt4_ram *ram);

/* CORE.GT4 from the disc's root, unpacked and kept; its pages are copied in
   when first touched. 0 with msg set when the disc has none. */
int gt4_ram_load_core(gt4_ram *ram, const char *disc, char *msg, size_t len);

/* Forget CORE.GT4: pages touched from now on start as zero (a whole-memory
   capture replaces it). */
void gt4_ram_drop_core(gt4_ram *ram);

/* Back to the state right after gt4_ram_load_core: every page dropped. */
void gt4_ram_reset(gt4_ram *ram);

/* One contiguous block for [addr, addr + size), so a raw pointer may walk
   it. Pages already present keep their contents (moved into the block). */
void gt4_ram_map(gt4_ram *ram, uint32_t addr, uint32_t size);

/* Byte copies that may cross pages. */
void gt4_ram_read(gt4_ram *ram, uint32_t addr, void *dst, size_t size);
void gt4_ram_write(gt4_ram *ram, uint32_t addr, const void *src, size_t size);

/* The same in the current space, for what is not mapped as one block. The two
   ranges of a copy may overlap. */
void gt4_mem_set(uint32_t addr, int value, size_t size);
void gt4_mem_put(uint32_t addr, const void *src, size_t size);
void gt4_mem_get(void *dst, uint32_t addr, size_t size);
void gt4_mem_copy(uint32_t dst, uint32_t src, size_t size);

/* Bytes of page memory allocated (for reports). */
size_t gt4_ram_bytes(const gt4_ram *ram);

/* The current space. Its page table is gt4_phys_tab, a global array so an
   access costs one load: entry + addr is the host address of guest addr
   (entries are biased by the page's guest address), 0 for a page not yet
   present. gt4_ram_use swaps tables in and out. */
extern gt4_ram *gt4_phys_ram;
extern uintptr_t gt4_phys_tab[GT4_PAGES];
void gt4_ram_use(gt4_ram *ram);

/* gt4_ptr's slow path: makes the page present; returns its table entry. */
uintptr_t gt4_ram_fault(uint32_t addr);

#endif
