/*
 * GT4 vehicle physics, rewritten from the original code (CORE.GT4, US v2.00)
 * and checked against it (tests/physics, docs/analysis/PHYSICS.md).
 *
 * The physics state retains the game's memory layout and 32-bit addresses,
 * resolved through gt4_ptr (guest_ram.h). Native gameplay and oracle tests use this
 * layout, allowing direct field-by-field and bit-for-bit comparisons with
 * the original step in the test harness.
 *
 * Arithmetic: plain host floats, with sh4zam for sqrt and trig (fast on the
 * SH4, portable C everywhere else). Replays recorded on the PS2 no longer
 * reproduce bit for bit.
 */
#ifndef MOON_PHYS_H
#define MOON_PHYS_H

#include <stdint.h>
#include <string.h>
#include <sh4zam/shz_scalar.h>
#include <sh4zam/shz_trig.h>

/* The memory that holds the physics state: the guest's address space, sparse
   (guest_ram.h). gt4_ptr resolves a guest address through its page table. */
#include "guest_ram.h"

#ifdef MOON_RAM_TRACE
/* Measurement builds only: every 4 KB page of the image that is touched. */
extern uint8_t gt4_ram_seen[0x2000];
#endif
static inline void *gt4_ptr(uint32_t addr)
{
    uintptr_t base;
    addr &= GT4_RAM_MASK;
#ifdef MOON_RAM_TRACE
    gt4_ram_seen[addr >> 12] = 1;
#endif
    base = gt4_phys_tab[addr >> GT4_PAGE_SHIFT];
    if (__builtin_expect(base == 0, 0))
        base = gt4_ram_fault(addr);
    return (void *)(base + addr);
}
#ifdef MOON_RAM_PROFILE
/* Measurement builds only: lookups counted per source line. */
void gt4_ram_count(const char *file, int line);
static inline void *gt4_ptr_counted(uint32_t addr, const char *file, int line)
{
    gt4_ram_count(file, line);
    return gt4_ptr(addr);
}
#define gt4_ptr(a) gt4_ptr_counted((a), __FILE__, __LINE__)
#endif
static inline float gt4_f32(uint32_t bits)
{
    float f;
    memcpy(&f, &bits, 4);
    return f;
}

/* The PS2 FPU has no infinities: results past the largest float stay at it.
   The game relies on that where -FLT_MAX means "nothing there" (no ground
   under a wheel) and such values get added. IEEE floats would overflow to
   inf and then make NaN; gt4_sat puts them back at +-FLT_MAX. Used only
   where the original depends on it. */
static inline float gt4_sat(float x)
{
    const float max = 3.40282347e+38f;
    return x > max ? max : (x < -max ? -max : x);
}

static inline float gt4_select(int c, float a, float b)
{
    return c ? a : b;
}

/* Typed access to the state by address. */
#define GT4_F32(a) (*(float *)gt4_ptr(a))
#define GT4_U32(a) (*(uint32_t *)gt4_ptr(a))
#define GT4_U16(a) (*(uint16_t *)gt4_ptr(a))
#define GT4_U8(a) (*(uint8_t *)gt4_ptr(a))

/* A car block (CAR_SIZE bytes, one contiguous block: the conductor's car
   array is mapped so) resolved once; GT4C_* then read it with no lookup.
   off is a guest offset from the car, wrapped like the guest's own math. */
#ifdef MOON_RAM_CHECK
uint8_t *gt4_car_host_checked(uint32_t car);
#define gt4_car_host gt4_car_host_checked
#else
static inline uint8_t *gt4_car_host(uint32_t car)
{
    return (uint8_t *)gt4_ptr(car);
}
#endif
#define GT4C_AT(p, off) ((p) + (int32_t)(uint32_t)(off))
#define GT4C_F32(p, off) (*(float *)GT4C_AT(p, off))
#define GT4C_U32(p, off) (*(uint32_t *)GT4C_AT(p, off))
#define GT4C_U16(p, off) (*(uint16_t *)GT4C_AT(p, off))
#define GT4C_U8(p, off) (*(uint8_t *)GT4C_AT(p, off))

void gt4_phys_fpu_enter(void);

/* Bridge for unsupported paths and oracle comparisons. Oracle tests can
   install the recompiled original; gameplay installs no_original (race_run.c),
   which reports unsupported calls rather than executing original game code.
   Arguments a0, a1, f12, f13; returns f0 and leaves v0 in gt4_orig_v0. */
extern float (*gt4_orig_call)(uint32_t addr, uint32_t a0, uint32_t a1, float f12, float f13);
extern uint32_t gt4_orig_v0;
/* a2/a3 for the next gt4_orig_call (reset to 0 by the call). */
extern uint32_t gt4_orig_a2, gt4_orig_a3, gt4_orig_t0, gt4_orig_t1, gt4_orig_t2, gt4_orig_t3;
extern float gt4_orig_f14, gt4_orig_f15;
/* Enables native paths not yet exercised by a snapshot. Otherwise those
   paths may use gt4_orig_call: the original is available only in oracle tests;
   gameplay reports unsupported calls through no_original. */
extern int gt4_phys_unverified;
/* Headless: the step leaves out what only feeds the presentation (replay
   recording, pad vibration and force feedback, the engine sound, the car
   the view follows); the physics is the same without it. */
extern int gt4_phys_headless;
#define GT4_ORIG(addr, a0) ((void)gt4_orig_call((addr), (a0), 0, 0.0f, 0.0f))

/* The race session's methods (session.c): the conductor's virtual table
   at +0x10140, entry `off`; supported tables dispatch native methods. Unknown
   entries use gt4_orig_call. v0 returned, f0 to *f0. gt4_session_orig forces
   bridge dispatch for oracle tests; gameplay has no original-code fallback. */
uint32_t gt4_session(uint32_t cond, uint32_t off, uint32_t a1, uint32_t a2, uint32_t a3,
                     uint32_t t0, uint32_t t1, float *f0);
/* the same with t2 and f12 */
uint32_t gt4_session_x(uint32_t cond, uint32_t off, uint32_t a1, uint32_t a2, uint32_t a3,
                       uint32_t t0, uint32_t t1, uint32_t t2, float f12, float *f0);
extern int gt4_session_orig;
/* The Time Trial's ghost, the presentation's part of its start and lap
   events for the player's car (func_003F59F8 / func_003F5B80 through the
   world's ghost objects, vt+0x240): lap 0 at the first crossing, else the
   lap just ended and its time; rest (50 - the crossing's fiftieths) and
   the crossing's fraction of the step as the events receive them. */
typedef void (*gt4_tt_ghost_fn)(void *ctx, uint32_t cond, uint32_t lap, uint32_t lap_time,
                                uint32_t rest, float frac);
extern gt4_tt_ghost_fn gt4_tt_ghost;
extern void *gt4_tt_ghost_ctx;

/* The race worlds' methods that only return 0 (func_00389DF0,
   func_00389DF8, func_0038A3B0) */
static inline int gt4_returns_zero(uint32_t fn)
{
    return fn == 0x00389df0u || fn == 0x00389df8u || fn == 0x0038a3b0u;
}

/* Transitional: a virtual call through the table at [obj + table], entry
   `off` (s16 this adjustment, function address); returns v0. */
static inline uint32_t gt4_vcall(uint32_t obj, uint32_t table, uint32_t off, uint32_t a1,
                                 uint32_t a2, uint32_t a3)
{
    uint32_t e;
    int16_t adj;
    if (table == 0x10140u)
        return gt4_session(obj, off, a1, a2, a3, 0, 0, NULL);
    e = *(uint32_t *)gt4_ptr(obj + table) + off;
    if (gt4_returns_zero(*(uint32_t *)gt4_ptr(e + 4)))
        return 0;
    memcpy(&adj, gt4_ptr(e), 2);
    gt4_orig_a2 = a2;
    gt4_orig_a3 = a3;
    gt4_orig_call(*(uint32_t *)gt4_ptr(e + 4), obj + (uint32_t)(int32_t)adj, a1, 0.0f, 0.0f);
    return gt4_orig_v0;
}

/* Piecewise linear table: n points (x ascending), clamped at both ends.
   `x` and `y` hold addresses of the arrays (in the engine they point to the
   inline arrays that follow). */
typedef struct {
    int16_t n;
    int16_t pad;
    uint32_t x, y;
} gt4_curve;

float gt4_curve_eval(const gt4_curve *c, float x);
/* 00359830: linear scan, with its original multiplication operand order. */
float gt4_curve_eval_linear(const gt4_curve *c, float x);
void gt4_curve_eval2(const gt4_curve *a, const gt4_curve *b, float x, float *ya, float *yb);

/* The game's own float math (polynomials, not the C library's). */
float gt4_atanf(float x);                      /* func_0057D008 */
float gt4_atan2f(float y, float x);            /* func_0057D118 */
float gt4_cosf(float x);                       /* func_0057D1F0 */
float gt4_sinf(float x);                       /* func_0057D2B8 */
float gt4_tanf(float x);                       /* func_0057D380 */
float gt4_angle_wrap(float x);                 /* func_0036CB90: to [-pi, pi) */
float gt4_angle_diff(float a, float b);        /* func_0036CC40 */
void gt4_sincosf(float x, float *s, float *c); /* func_0057D8A0 */

#endif
