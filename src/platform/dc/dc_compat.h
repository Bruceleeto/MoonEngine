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
#define DC_VERTEX_TXT "1120"
#define DC_VERTEX_KB 1120u /* each of the PVR's two vertex buffers (dc_video.c): the CPU sends a
                              frame while the PVR draws the last */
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

/* libm through sh4zam (SH4 asm; its SW back-end in the simulator), for every
   file, the physics too. The headers come first: what they define is not
   renamed, nor are later includes of them (their guards). */
#include <math.h>
#include <sh4zam/shz_sh4zam.h>
#define sqrtf(x) shz_sqrtf(x)
#define fabsf(x) shz_fabsf(x)
#define floorf(x) shz_floorf(x)
#define ceilf(x) shz_ceilf(x)
#define roundf(x) shz_roundf(x)
#define truncf(x) shz_truncf(x)
#define fmodf(...) shz_fmodf(__VA_ARGS__)
#if defined(__sh__) && !defined(MOON_DCSIM)
/* fsca as sh4zam's own asm: with -ffast-math sh4zam's sinf/cosf are GCC's
   builtins, and GCC's fsca for them (-mfsca) dies in reload (gen_reg_rtx) in
   a few functions at -O3. The same instructions: x * 2^15/pi, ftrc, fsca. */
static inline __attribute__((always_inline)) float moon_dc_sinf(float x)
{
    float s, c;
    shz_sincosf_ftrc_sh4(x * SHZ_FSCA_RAD_FACTOR, &s, &c);
    return s;
}
static inline __attribute__((always_inline)) float moon_dc_cosf(float x)
{
    float s, c;
    shz_sincosf_ftrc_sh4(x * SHZ_FSCA_RAD_FACTOR, &s, &c);
    return c;
}
#define sinf(x) moon_dc_sinf(x)
#define cosf(x) moon_dc_cosf(x)
#define shz_sinf(x) moon_dc_sinf(x) /* the game's own calls of them too */
#define shz_cosf(x) moon_dc_cosf(x)
#else
#define sinf(x) shz_sinf(x)
#define cosf(x) shz_cosf(x)
#endif
#define tanf(x) shz_tanf(x)
#define asinf(x) shz_asinf(x)
#define acosf(x) shz_acosf(x)
#define atanf(x) shz_atanf(x)
#define atan2f(...) shz_atan2f(__VA_ARGS__)
#define powf(...) shz_powf(__VA_ARGS__)
#define expf(x) shz_expf(x)
#define logf(x) shz_logf(x)
#define log2f(x) shz_log2f(x)
#define hypotf(...) shz_hypotf(__VA_ARGS__)
#define memcpy(...) shz_memcpy(__VA_ARGS__)

#endif
