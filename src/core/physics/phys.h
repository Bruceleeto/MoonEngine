/*
 * GT4 vehicle physics, rewritten from the original code (CORE.GT4, US v2.00)
 * and checked against it (tests/physics, docs/analysis/PHYSICS.md).
 *
 * The state keeps the game's field layout: an object is a 32-bit word holding
 * its address, a field is that plus an offset (phys_mem.h), read with
 * GT4_F32 and friends or, with the object resolved once, GT4C_F32.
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

#include "phys_mem.h"

#ifdef MOON_RAM_CHECK
/* Check builds: an access through an object that is not there says where. */
void gt4_ptr_bad(uint32_t addr, const void *at);
#endif
static inline void *gt4_ptr(uint32_t addr)
{
#ifdef MOON_RAM_CHECK
    if (addr < 0x10000u)
        gt4_ptr_bad(addr, __builtin_return_address(0));
#endif
    return (void *)(uintptr_t)addr;
}
#define gt4_mem_set(a, v, n) ((void)memset(gt4_ptr(a), (v), (n)))
#define gt4_mem_put(a, src, n) ((void)memcpy(gt4_ptr(a), (src), (n)))
#define gt4_mem_get(dst, a, n) ((void)memcpy((dst), gt4_ptr(a), (n)))
#define gt4_mem_copy(a, b, n) ((void)memmove(gt4_ptr(a), gt4_ptr(b), (n)))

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

/* An object resolved once; GT4C_* then read it. off is an offset from it,
   which may be negative. */
static inline uint8_t *gt4_car_host(uint32_t car)
{
    return (uint8_t *)gt4_ptr(car);
}
#define GT4C_AT(p, off) ((p) + (int32_t)(uint32_t)(off))
#define GT4C_F32(p, off) (*(float *)GT4C_AT(p, off))
#define GT4C_U32(p, off) (*(uint32_t *)GT4C_AT(p, off))
#define GT4C_U16(p, off) (*(uint16_t *)GT4C_AT(p, off))
#define GT4C_U8(p, off) (*(uint8_t *)GT4C_AT(p, off))

void gt4_phys_fpu_enter(void);

/* A case of the game's that is not rewritten (two-wheeled layouts, ...): said
   once, and the race's set-up fails on it. NULL: none so far. */
extern const char *gt4_phys_missing;
void gt4_unsupported(const char *what);

/* The kinds of race session (conductor + CONDUCTOR_FIELD_SESSION_KIND). */
enum {
    GT4_SESSION_RACE = 1, /* against other cars */
    GT4_SESSION_BATTLE,   /* two players */
    GT4_SESSION_TIME_TRIAL,
    GT4_SESSION_PRACTICE,
    GT4_SESSION_MACHINE_TEST,
    GT4_SESSION_LICENSE,
    GT4_SESSION_TRAINING,
    GT4_SESSION_MISSION
};
#define CONDUCTOR_FIELD_SESSION_KIND 0x10140u

/* The kinds of race world (world + WORLD_KIND). */
enum {
    GT4_WORLD_ARCADE = 1,
    GT4_WORLD_BATTLE,
    GT4_WORLD_FREE_RUN, /* the Time Trial's */
    GT4_WORLD_PRACTICE,
    GT4_WORLD_MACHINE_TEST,
    GT4_WORLD_LICENSE,
    GT4_WORLD_TRAINING,
    GT4_WORLD_MISSION,
    GT4_WORLD_GT,
    GT4_WORLD_CHAMPIONSHIP
};
#define WORLD_KIND 0x64u
#define WORLD_CONDUCTOR 0x70u
#define WORLD_MODE_NUMBER 0xd68u
#define WORLD_PIT_MENU 0xe00u /* 1 while the host plays the pit menu */
#define WORLD_VIEWED 0xe04u   /* (world +0xF050) read by the vibration; nothing sets it */
#define WORLD_RECORDS 0xe80u  /* the Time Trial's records object */
#define WORLD_SIZE 0x1000u

/* The race session's methods (session.c), named by the number the game's own
   table gave them; v0 returned, f0 to *f0. */
uint32_t gt4_session(uint32_t cond, uint32_t off, uint32_t a1, uint32_t a2, uint32_t a3,
                     uint32_t t0, uint32_t t1, float *f0);
/* the same with t2 and f12 */
uint32_t gt4_session_x(uint32_t cond, uint32_t off, uint32_t a1, uint32_t a2, uint32_t a3,
                       uint32_t t0, uint32_t t1, uint32_t t2, float f12, float *f0);
/* The Time Trial's ghost, the presentation's part of its start and lap
   events for the player's car (func_003F59F8 / func_003F5B80 through the
   world's ghost objects, vt+0x240): lap 0 at the first crossing, else the
   lap just ended and its time; rest (50 - the crossing's fiftieths) and
   the crossing's fraction of the step as the events receive them. */
typedef void (*gt4_tt_ghost_fn)(void *ctx, uint32_t cond, uint32_t lap, uint32_t lap_time,
                                uint32_t rest, float frac);
extern gt4_tt_ghost_fn gt4_tt_ghost;
extern void *gt4_tt_ghost_ctx;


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
