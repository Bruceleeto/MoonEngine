/* Host FPU setup for the physics: denormals flushed to zero (they are slow on
   x86, and the SH4 runs with them flushed). Rounding stays the default. */
#include "phys.h"
#if defined(_M_X64) || defined(_M_IX86) || defined(__SSE__)
#include <xmmintrin.h>
#endif

void gt4_phys_fpu_enter(void)
{
#if defined(_M_X64) || defined(_M_IX86) || defined(__SSE__)
    _mm_setcsr(_mm_getcsr() | 0x8040u); /* FTZ | DAZ */
#endif
}
