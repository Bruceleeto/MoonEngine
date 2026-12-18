/* The physics' math library. These were exact copies of the PS2 SDK's libm
   (func_0057D008..0057D8A0); they are sh4zam now: hand-written SH4 assembly
   on the Dreamcast, portable C on the PC. The old copies had sine and cosine
   under each other's names (func_0057D1F0 is the cosine); the callers were
   renamed with them, so gt4_sinf is the sine here. */
#include "phys.h"

#define K(bits) gt4_f32(bits)

float gt4_atanf(float x)
{
    return shz_atanf(x);
}

float gt4_atan2f(float y, float x)
{
    return shz_atan2f(y, x);
}

float gt4_sinf(float x)
{
    return shz_sinf(x);
}

float gt4_cosf(float x)
{
    return shz_cosf(x);
}

float gt4_tanf(float x)
{
    return shz_tanf(x);
}

/* func_0036CB20: wraps any angle to about [-pi, pi]. */
static float angle_wrap_far(float x)
{
    const float two_pi = K(0x40c90fdau);
    float n = (float)(int)((shz_fabsf(x) + K(0x40490fdau)) / two_pi); /* abs.s */
    return x < 0 ? x + n * two_pi : x + n * K(0xc0c90fdau);
}

/* func_0036CB90: to [-pi, pi), one turn at a time when close. */
float gt4_angle_wrap(float x)
{
    if (x < K(0xc0490fdau)) {
        if (x < K(0xc116cbe3u))
            return angle_wrap_far(x); /* -3 pi */
        return x + K(0x40c90fdau);
    }
    if (K(0x40490fdau) <= x) {
        if (K(0x4116cbe3u) < x)
            return angle_wrap_far(x);
        return x - K(0x40c90fdau);
    }
    return x;
}

/* func_0036CC40: a - b, both wrapped, wrapped again. */
float gt4_angle_diff(float a, float b)
{
    float d = gt4_angle_wrap(a) - gt4_angle_wrap(b);
    if (K(0x40490fdau) <= d)
        return d - K(0x40c90fdau);
    if (d < K(0xc0490fdau))
        return d + K(0x40c90fdau);
    return d;
}

void gt4_sincosf(float x, float *s_out, float *c_out)
{
    shz_sincos_t sc = shz_sincosf(x);
    *s_out = sc.sin;
    *c_out = sc.cos;
}
