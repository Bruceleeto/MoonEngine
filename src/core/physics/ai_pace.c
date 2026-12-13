/* Planned minimum-time target for GT4's own AI line.  This only changes the
   speed the AI is handed (OF(0x28)); physics, throttle and brake stay GT4's. */
#include "ai_pace.h"
#include "car.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static float pace_frac;
static int pace_parsed, pace_set;
static int pace_logged[16];

typedef struct {
    uint32_t lines, params;
    int index, count;
    float *v;
    float top, length;
} pace_plan;

static pace_plan plan;

static void pace_parse(void)
{
    const char *s;
    if (pace_parsed)
        return;
    pace_parsed = 1;
    s = getenv("MOON_AI_PACE_FRAC");
    if (!s || !*s)
        return;
    pace_set = 1;
    pace_frac = strtof(s, NULL);
    if (!(pace_frac > 0.f))
        pace_frac = 0.f;
    else if (pace_frac > 1.f)
        pace_frac = 1.f;
}

static float pace_curvature(const float *x, const float *y, int n, int i)
{
    int a = (i - 1 + n) % n, b = i, c = (i + 1) % n;
    float abx = x[b] - x[a], aby = y[b] - y[a];
    float bcx = x[c] - x[b], bcy = y[c] - y[b];
    float cax = x[a] - x[c], cay = y[a] - y[c];
    float ab = sqrtf(abx * abx + aby * aby);
    float bc = sqrtf(bcx * bcx + bcy * bcy);
    float ca = sqrtf(cax * cax + cay * cay);
    float cross, denom;
    if (ab < 1e-6f || bc < 1e-6f || ca < 1e-6f)
        return 0.f;
    cross = abx * bcy - aby * bcx;
    denom = ab * bc * ca;
    if (fabsf(denom) < 1e-12f)
        return 0.f;
    return 2.f * cross / denom;
}

static int pace_build(uint32_t obj)
{
    uint32_t lines = 0, params = 0;
    int index = 0, count = 0;
    float top = 0.f, length = 0.f;
    float *d, *x, *y, *grip, *k, *v, *tmp;
    int straight = -1, hairpin = -1, ok = 1;
    float hairpin_r = 1e30f;

    count = gt4_ai_pace_info(obj, &lines, &index, &count, &params, &top, &length);
    if (count < 3)
        return 0;
    if (plan.v && plan.lines == lines && plan.index == index && plan.count == count &&
        plan.params == params)
        return 1;
    free(plan.v);
    plan.v = NULL;
    d = calloc((size_t)count, sizeof *d);
    x = calloc((size_t)count, sizeof *x);
    y = calloc((size_t)count, sizeof *y);
    grip = calloc((size_t)count, sizeof *grip);
    k = calloc((size_t)count, sizeof *k);
    v = calloc((size_t)count, sizeof *v);
    tmp = calloc((size_t)count, sizeof *tmp);
    if (!d || !x || !y || !grip || !k || !v || !tmp)
        goto fail;
    for (int i = 0; i < count; i++) {
        int kind = 0;
        float r = 0.f, g = 0.f;
        if (!gt4_ai_pace_section(obj, i, &d[i], &x[i], &y[i], &r, &kind))
            goto fail;
        if (!gt4_ai_pace_grip(obj, i, &r, &g) || !(g > .01f))
            g = 9.81f;
        grip[i] = g;
        if (kind == 0 && straight < 0)
            straight = i;
        if (kind != 0 && fabsf(r) > .5f && fabsf(r) < hairpin_r) {
            hairpin_r = fabsf(r);
            hairpin = i;
        }
    }
    for (int i = 0; i < count; i++)
        k[i] = fabsf(pace_curvature(x, y, count, i));
    for (int pass = 0; pass < 3; pass++) {
        for (int i = 0; i < count; i++)
            tmp[i] = (k[(i - 1 + count) % count] + 2.f * k[i] + k[(i + 1) % count]) * .25f;
        memcpy(k, tmp, (size_t)count * sizeof *k);
    }
    for (int i = 0; i < count; i++) {
        float lim = top;
        if (k[i] > 1e-9f) {
            lim = sqrtf(grip[i] / k[i]);
            if (lim > top)
                lim = top;
        }
        v[i] = lim;
    }
    for (int pass = 0; pass < 2; pass++) {
        for (int i = count - 1; i >= 0; i--) {
            int nx = (i + 1) % count;
            float ds = d[nx] - d[i];
            if (ds <= 0.f)
                ds += length;
            if (ds <= 0.f)
                ds = 1.f;
            float lim = sqrtf(v[nx] * v[nx] + 2.f * grip[i] * ds);
            if (lim < v[i])
                v[i] = lim;
        }
    }
    for (int pass = 0; pass < 2; pass++) {
        for (int i = 0; i < count; i++) {
            int nx = (i + 1) % count;
            float ds = d[nx] - d[i];
            if (ds <= 0.f)
                ds += length;
            if (ds <= 0.f)
                ds = 1.f;
            float lim = sqrtf(v[nx] * v[nx] + 2.f * .55f * grip[i] * ds);
            if (lim < v[i])
                v[i] = lim;
        }
    }
    plan.lines = lines;
    plan.params = params;
    plan.index = index;
    plan.count = count;
    plan.top = top;
    plan.length = length;
    plan.v = v;
    v = NULL;
    {
        int true_straight = -1;
        for (int i = 0; i < count; i++)
            if (gt4_ai_pace_section(obj, i, NULL, NULL, NULL, NULL, &straight) && straight == 0 &&
                k[i] < .005f) {
                true_straight = i;
                break;
            }
        if (true_straight >= 0) {
            float lim = top;
            if (k[true_straight] > 1e-9f)
                lim = sqrtf(grip[true_straight] / k[true_straight]);
            if (lim > top)
                lim = top;
            if (fabsf(lim - top) > .5f) {
                fprintf(stderr, "ai pace check: straight lim=%.2f top=%.2f FAIL\n", (double)lim,
                        (double)top);
                ok = 0;
            }
            straight = true_straight;
        }
    }
    if (hairpin >= 0) {
        float lim = top;
        if (k[hairpin] > 1e-9f)
            lim = sqrtf(grip[hairpin] / k[hairpin]);
        if (lim > top)
            lim = top;
        if (fabsf(plan.v[hairpin] - lim) > 1.5f) {
            fprintf(stderr, "ai pace check: hairpin v=%.2f want=%.2f FAIL\n",
                    (double)plan.v[hairpin], (double)lim);
            ok = 0;
        }
    }
    fprintf(stderr, "ai pace check: %s straight=%d hairpin=%d\n", ok ? "PASS" : "FAIL", straight,
            hairpin);
    free(d);
    free(x);
    free(y);
    free(grip);
    free(k);
    free(tmp);
    return 1;
fail:
    free(d);
    free(x);
    free(y);
    free(grip);
    free(k);
    free(tmp);
    free(v);
    return 0;
}

float gt4_ai_pace_target(uint32_t obj, int sec, float v_game)
{
    uint32_t car;
    int player;
    float vp;
    pace_parse();
    if (!pace_set)
        return v_game;
    car = GT4_U32(obj + 0xe8);
    player = (int)GT4_U8(car + CAR_PLAYER);
    if (!plan.v || plan.lines != GT4_U32(obj + 0xec) || plan.params != GT4_U32(car + CAR_PARAMS)) {
        if (!pace_build(obj))
            return v_game;
    }
    if (player >= 0 && player < 16 && !pace_logged[player]) {
        pace_logged[player] = 1;
        fprintf(stderr, "ai pace: frac=%.2f plan=%d sections\n", (double)pace_frac,
                plan.count);
    }
    if (plan.count <= 0)
        return v_game;
    if (sec < 0 || sec >= plan.count)
        sec = 0;
    vp = plan.v[sec];
    if (vp > v_game)
        return v_game + pace_frac * (vp - v_game);
    return v_game;
}
