/* Physics arithmetic helpers. These used to call an integer model of the PS2
   FPU (third_party/ps2float) so replays matched the original bit for bit;
   they are now plain host floats. Kept as names so callers need no rewrite. */
#ifndef MOON_REPLAY_FLOAT_H
#define MOON_REPLAY_FLOAT_H
#include <sh4zam/shz_scalar.h>

static inline float gt4_replay_f_add(float a, float b) { return a + b; }
static inline float gt4_replay_f_sub(float a, float b) { return a - b; }
static inline float gt4_replay_f_mul(float a, float b) { return a * b; }
static inline float gt4_replay_f_div(float a, float b) { return a / b; }
static inline float gt4_replay_f_sqrt(float x) { return shz_sqrtf(x); }
static inline float gt4_replay_f_add_assign(float *a, float b) { return *a += b; }
static inline float gt4_replay_f_sub_assign(float *a, float b) { return *a -= b; }
static inline float gt4_replay_f_mul_assign(float *a, float b) { return *a *= b; }
static inline float gt4_replay_f_div_assign(float *a, float b) { return *a /= b; }
#endif
