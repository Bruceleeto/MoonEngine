/* Forced into every Dreamcast compile (Makefile, PLATFORM=dc).
   newlib for SH has <fenv.h> without the rounding modes; the SH4 has them
   in FPSCR.RM (0 to nearest, 1 towards zero), which these set. */
#ifndef MOON_DC_COMPAT_H
#define MOON_DC_COMPAT_H
#include <fenv.h>
#ifndef FE_TONEAREST
#define FE_TONEAREST 0
#endif
#ifndef FE_TOWARDZERO
#define FE_TOWARDZERO 1
#endif
#ifndef MOON_DCSIM /* the Linux build of it has the real ones */
static inline int moon_dc_fegetround(void)
{
    return (int)(__builtin_sh_get_fpscr() & 3u);
}
static inline int moon_dc_fesetround(int mode)
{
    if (mode != FE_TONEAREST && mode != FE_TOWARDZERO)
        return 1;
    __builtin_sh_set_fpscr((__builtin_sh_get_fpscr() & ~3u) | (unsigned)mode);
    return 0;
}
#define fegetround moon_dc_fegetround
#define fesetround moon_dc_fesetround
#endif
/* sh-elf GCC 15 dies (gen_reg_rtx) on a few functions at -O1 and up;
   those build unoptimised on the Dreamcast. */
#define MOON_DC_NO_OPT __attribute__((optimize("O0")))

/* The game thread's stack (dc_platform.c; dcsim.c counts it too). Menus and a
   race used 135 KB; the deepest calls known need about 200 (make dc STACK=1). */
#define DC_VERTEX_KB 2240u /* the PVR's vertex buffer (dc_video.c): a KB of it takes two from
                              the textures, for they begin at one place in both halves of VRAM */
#define DC_STACK_BYTES (384 * 1024)

/* calloc on a 32-byte line, for whatever holds a pvr_poly_hdr_t: KOS writes
   those with movca.l, and off the line a real SH4 (not Flycast) loses the
   fields beside them. free() takes it. */
#include <malloc.h>
#include <string.h>
static inline void *dc_calloc32(size_t n, size_t size)
{
    void *p = memalign(32, n * size);
    return p ? memset(p, 0, n * size) : NULL;
}

#endif
