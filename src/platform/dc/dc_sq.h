/* A whole PVR vertex into a store-queue half with four 8-byte stores (after
   Falco Girgis's sketch for sh4zam's bruces_balls): the eight words pinned to
   the pairs dr8..dr14, written by fmov.d between two fschg (EX group, paired
   with the LS-group fmov.d: no time of its own), then sent with pref.
   tools/vbench: 54 cycles a vertex against 60 for single stores.
   Not tied to a vertex type: the caller says what goes in each word; integer
   words (command, colours) go in as their bits (dc_sq_bits). The simulator
   (MOON_DCSIM) has the same in C, through its pvr_dr_commit. */
#ifndef DC_SQ_H
#define DC_SQ_H
#include <stdint.h>
#include <dc/pvr.h>

static inline __attribute__((always_inline)) float dc_sq_bits(uint32_t u)
{
    union {
        uint32_t u;
        float f;
    } w = {u};
    return w.f;
}

#ifdef MOON_DCSIM
static inline void dc_sq_vertex(void *sq, float cmd, float x, float y, float z, float u, float v, float argb,
                                float oargb)
{
    float *d = sq;
    d[0] = cmd, d[1] = x, d[2] = y, d[3] = z, d[4] = u, d[5] = v, d[6] = argb, d[7] = oargb;
    pvr_dr_commit(d);
}
#else
/* the 32 bytes one call writes, named as its output: GCC knows exactly what
   changes, so no "memory" clobber (which would spill and reload around every
   vertex) */
typedef struct {
    uint32_t w[8];
} dc_sq_line;

/* words 0..7: cmd x y z u v argb oargb, to sq (a store-queue half).
   volatile: its effect is the pref, a send to the PVR that GCC cannot see,
   and C never reads the line, so without it GCC may drop the asm as dead.
   It does not stop GCC scheduling other code around it. */
static inline __attribute__((always_inline)) void dc_sq_vertex(void *sq, float cmd, float x, float y, float z,
                                                               float u, float v, float argb, float oargb)
{
    register float f8 __asm__("fr8") = cmd;
    register float f9 __asm__("fr9") = x;
    register float f10 __asm__("fr10") = y;
    register float f11 __asm__("fr11") = z;
    register float f12 __asm__("fr12") = u;
    register float f13 __asm__("fr13") = v;
    register float f14 __asm__("fr14") = argb;
    register float f15 __asm__("fr15") = oargb;
    __asm__ __volatile__("add     #32, %[sq]\n\t"
                         "fschg\n\t"
                         "fmov.d  dr14, @-%[sq]\n\t"
                         "fmov.d  dr12, @-%[sq]\n\t"
                         "fmov.d  dr10, @-%[sq]\n\t"
                         "fmov.d  dr8, @-%[sq]\n\t"
                         "fschg\n\t"
                         "pref    @%[sq]"
                         : [sq] "+r"(sq), "=m"(*(dc_sq_line *)sq)
                         : "f"(f8), "f"(f9), "f"(f10), "f"(f11), "f"(f12), "f"(f13), "f"(f14), "f"(f15));
}
#endif
#endif
