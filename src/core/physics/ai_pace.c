/* Planned minimum-time target for GT4's own AI line.  This only changes the
   speed the AI is handed (OF(0x28)); physics, throttle and brake stay GT4's. */
#include "ai_pace.h"
#include "assist_line.h"
#include "car.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* One grip for the whole trace, measured from the AI's own apex speeds:
   at genuine apexes it uses mu 1.00 of the 1.29 the game reports. */
static const float PACE_MU = 1.00f;
static const float PACE_G = 9.81f;
/* Three-point circumradius arm and the acceleration budget, as the reference
   tool (tools/ai_speed_profile.py) uses them. */
static const int PACE_SPAN = 6;
static const float PACE_ACCEL = 0.55f;
/* A straight is curvature below this (radius > 10 km). */
static const float PACE_STRAIGHT_K = 1e-4f;

static float pace_frac;
static int pace_parsed, pace_set;
static int pace_logged[16];

typedef struct {
    uint32_t lines, params;
    int index;      /* sparse AI-line index */
    int count;      /* dense samples */
    int sections;   /* sparse AI-line points */
    int *section_idx;
    float *v;
    float *dist;    /* dense sample distance along the line */
    float top, length, lap_time;
    int done, ok;
} pace_plan;

static pace_plan plans[17]; /* 0: MOON_AI_PACE_FRAC, 1..16: pedals per player */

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

/* 3-point circumradius on the dense trace: p[i-span], p[i], p[i+span] in the
   horizontal plane (the export's x and z). 0 on collinear points. */
static float pace_curvature(const gt4_ai_line_point *p, int n, int i, int span)
{
    int a = (i - span + n) % n, b = i, c = (i + span) % n;
    float abx = p[b].x - p[a].x, abz = p[b].z - p[a].z;
    float bcx = p[c].x - p[b].x, bcz = p[c].z - p[b].z;
    float cax = p[a].x - p[c].x, caz = p[a].z - p[c].z;
    float ab = shz_sqrtf(abx * abx + abz * abz);
    float bc = shz_sqrtf(bcx * bcx + bcz * bcz);
    float ca = shz_sqrtf(cax * cax + caz * caz);
    float cross, denom;
    if (ab < 1e-6f || bc < 1e-6f || ca < 1e-6f)
        return 0.f;
    cross = abx * bcz - abz * bcx;
    denom = ab * bc * ca;
    if (shz_fabsf(denom) < 1e-12f)
        return 0.f;
    return 2.f * cross / denom;
}

/* Metres from sample i to the next one, from the line's own distance field. */
static float pace_ds(const gt4_ai_line_point *p, int n, int i, float length)
{
    float a = p[i].distance, b, ds;
    b = i + 1 < n ? p[i + 1].distance : p[0].distance + length;
    ds = b - a;
    if (ds <= 0.f)
        ds += length;
    if (ds <= 1e-4f || ds > length * .5f)
        ds = 1.f;
    return ds;
}

static void pace_free(pace_plan *plan)
{
    free(plan->v);
    free(plan->dist);
    free(plan->section_idx);
    plan->v = NULL;
    plan->dist = NULL;
    plan->section_idx = NULL;
}

/* Dense minimum-time trace along the AI's own line.  The line is sampled at
   ~1 m with the game's own arc-aware interpolator (gt4_ai_line_export), so a
   straight is straight and a hairpin is the arc it is authored as. */
static int pace_build(uint32_t obj, pace_plan *plan)
{
    uint32_t lines = 0, params = 0;
    int index = 0, sections = 0, active = -1;
    float top = 0.f, length = 0.f, lap = 0.f;
    gt4_ai_line_point *pts = NULL;
    float *k = NULL, *v = NULL, *tmp = NULL, *dist = NULL;
    int *secidx = NULL;
    int n = 0, cap, ok = 1;
    int straight_len = 0, straight_start = 0, hairpin = -1;
    float hairpin_k = 0.f, straight_v = 0.f, hairpin_v = 0.f, hairpin_lim = top;

    sections = gt4_ai_pace_info(obj, &lines, &index, &sections, &params, &top, &length);
    if (sections < 3 || !(length > 1.f) || !(top > 1.f))
        return 0;
    if (plan->done && plan->lines == lines && plan->index == index && plan->sections == sections &&
        plan->params == params)
        return plan->ok;

    pace_free(plan);
    plan->done = 0;
    plan->ok = 0;

    cap = (int)length + 8;
    pts = calloc((size_t)cap, sizeof *pts);
    if (!pts)
        goto fail;
    n = gt4_ai_line_export(lines, index, pts, cap, &active);
    if (n < 8)
        goto fail;

    k = calloc((size_t)n, sizeof *k);
    v = calloc((size_t)n, sizeof *v);
    tmp = calloc((size_t)n, sizeof *tmp);
    dist = calloc((size_t)n, sizeof *dist);
    secidx = calloc((size_t)sections, sizeof *secidx);
    if (!k || !v || !tmp || !dist || !secidx)
        goto fail;

    for (int i = 0; i < n; i++) {
        k[i] = shz_fabsf(pace_curvature(pts, n, i, PACE_SPAN));
        dist[i] = pts[i].distance;
    }
    for (int pass = 0; pass < 3; pass++) {
        for (int i = 0; i < n; i++)
            tmp[i] = (k[(i - 1 + n) % n] + 2.f * k[i] + k[(i + 1) % n]) * .25f;
        memcpy(k, tmp, (size_t)n * sizeof *k);
    }

    for (int i = 0; i < n; i++) {
        float lim = top;
        if (k[i] > 1e-9f) {
            lim = shz_sqrtf(PACE_MU * PACE_G / k[i]);
            if (lim > top)
                lim = top;
        }
        v[i] = lim;
    }

    /* Backward braking pass: arrive at the next sample's limit in time. */
    for (int pass = 0; pass < 2; pass++)
        for (int i = n - 1; i >= 0; i--) {
            int nx = (i + 1) % n;
            float ds = pace_ds(pts, n, i, length);
            float lim = shz_sqrtf(v[nx] * v[nx] + 2.f * PACE_MU * PACE_G * ds);
            if (lim < v[i])
                v[i] = lim;
        }
    /* Forward acceleration pass, same walk as the reference tool. */
    for (int pass = 0; pass < 2; pass++)
        for (int i = 0; i < n; i++) {
            int nx = (i + 1) % n;
            float ds = pace_ds(pts, n, i, length);
            float lim = shz_sqrtf(v[nx] * v[nx] + 2.f * PACE_ACCEL * PACE_MU * PACE_G * ds);
            if (lim < v[i])
                v[i] = lim;
        }

    /* Map each sparse AI section to the dense sample at its own distance. */
    for (int s = 0; s < sections; s++) {
        float d = 0.f, best = 1e30f;
        int at = 0;
        if (!gt4_ai_pace_section(obj, s, &d, NULL, NULL, NULL, NULL))
            goto fail;
        for (int i = 0; i < n; i++) {
            float delta = shz_fabsf(d - pts[i].distance);
            if (delta > length * .5f)
                delta = length - delta;
            if (delta < best) {
                best = delta;
                at = i;
            }
        }
        secidx[s] = at;
    }

    /* Self-check 1: the longest straight must reach the top speed. */
    {
        int cur = 0, start = 0;
        for (int i = 0; i < 2 * n; i++) {
            if (k[i % n] < PACE_STRAIGHT_K) {
                if (!cur)
                    start = i;
                cur++;
                if (cur > straight_len) {
                    straight_len = cur;
                    straight_start = start;
                }
            } else {
                cur = 0;
            }
        }
        for (int j = 0; j < straight_len; j++) {
            float sv = v[(straight_start + j) % n];
            if (sv > straight_v)
                straight_v = sv;
        }
        if (straight_len < 40 || shz_fabsf(straight_v - top) > .1f) {
            fprintf(stderr,
                    "ai pace check: FAIL mu=%.2f straight len=%dm max=%.2f top=%.2f\n",
                    (double)PACE_MU, straight_len, (double)straight_v, (double)top);
            ok = 0;
        }
    }

    /* Self-check 2: the hairpin must sit on sqrt(mu*g*R). */
    for (int i = 0; i < n; i++)
        if (k[i] > hairpin_k) {
            hairpin_k = k[i];
            hairpin = i;
        }
    if (hairpin >= 0 && hairpin_k > 1e-9f) {
        hairpin_lim = shz_sqrtf(PACE_MU * PACE_G / hairpin_k);
        if (hairpin_lim > top)
            hairpin_lim = top;
        hairpin_v = v[hairpin];
        if (shz_fabsf(hairpin_v - hairpin_lim) > .5f) {
            fprintf(stderr,
                    "ai pace check: FAIL mu=%.2f hairpin R=%.1f v=%.2f want=%.2f\n",
                    (double)PACE_MU, (double)(1.f / hairpin_k), (double)hairpin_v,
                    (double)hairpin_lim);
            ok = 0;
        }
    } else {
        fprintf(stderr, "ai pace check: FAIL mu=%.2f no hairpin found\n", (double)PACE_MU);
        ok = 0;
    }

    /* Self-check 3: one lap of this trace must be a lap, not a fantasy. */
    for (int i = 0; i < n; i++) {
        float ds = pace_ds(pts, n, i, length);
        lap += ds / (v[i] > .1f ? v[i] : .1f);
    }
    if (lap < 55.f || lap > 66.f) {
        fprintf(stderr, "ai pace check: FAIL mu=%.2f lap=%.2fs not in 55..66\n",
                (double)PACE_MU, (double)lap);
        ok = 0;
    }

    fprintf(stderr,
            "ai pace check: %s mu=%.2f samples=%d straight=%dm@%.0f v=%.2f/%.2f "
            "hairpin R=%.1f v=%.2f/%.2f lap=%.2fs line=%d\n",
            ok ? "PASS" : "FAIL", (double)PACE_MU, n, straight_len,
            straight_len ? pts[straight_start % n].distance : 0.0, (double)straight_v,
            (double)top, hairpin >= 0 ? (double)(1.f / (hairpin_k > 1e-9f ? hairpin_k : 1.f)) : 0.0,
            (double)hairpin_v, (double)hairpin_lim, (double)lap, active);

    plan->lines = lines;
    plan->params = params;
    plan->index = index;
    plan->sections = sections;
    plan->count = n;
    plan->top = top;
    plan->length = length;
    plan->lap_time = lap;
    plan->section_idx = secidx;
    plan->done = 1;
    plan->ok = ok;
    if (!ok) {
        free(v);
        free(dist);
        free(k);
        free(tmp);
        free(pts);
        return 0;
    }
    plan->v = v;
    plan->dist = dist;
    v = NULL;
    dist = NULL;
    free(k);
    free(tmp);
    free(pts);
    return 1;

fail:
    free(pts);
    free(k);
    free(v);
    free(tmp);
    free(dist);
    free(secidx);
    pace_free(plan);
    plan->lines = lines;
    plan->params = params;
    plan->index = index;
    plan->sections = sections;
    plan->count = 0;
    plan->done = 1;
    plan->ok = 0;
    return 0;
}

float gt4_ai_pace_target(uint32_t obj, int sec, float v_game)
{
    pace_plan *plan = &plans[0];
    uint32_t car;
    int player;
    float vp;
    pace_parse();
    if (!pace_set)
        return v_game;
    car = GT4_U32(obj + 0xe8);
    player = (int)GT4_U8(car + CAR_PLAYER);
    if (!plan->v || plan->lines != GT4_U32(obj + 0xec) || plan->index != (int)GT4_U8(obj + 0x1c) ||
        plan->params != GT4_U32(car + CAR_PARAMS)) {
        if (!pace_build(obj, plan))
            return v_game;
    }
    if (player >= 0 && player < 16 && !pace_logged[player]) {
        pace_logged[player] = 1;
        fprintf(stderr, "ai pace: frac=%.2f plan=%d samples (%d sections) lap=%.2fs\n",
                (double)pace_frac, plan->count, plan->sections, (double)plan->lap_time);
    }
    if (plan->count <= 0 || !plan->v || !plan->section_idx)
        return v_game;
    if (sec < 0 || sec >= plan->sections)
        sec = 0;
    vp = plan->v[plan->section_idx[sec]];
    if (vp > v_game)
        return v_game + pace_frac * (vp - v_game);
    return v_game;
}

/* --- MOON_AI_DRIVE_PEDALS: our throttle/brake, GT4 keeps everything else --- */

static float pedals_frac;
static int pedals_parsed, pedals_set;
static float pedals_clock[16];

static void pedals_parse(void)
{
    const char *s;
    if (pedals_parsed)
        return;
    pedals_parsed = 1;
    s = getenv("MOON_AI_DRIVE_PEDALS");
    if (!s || !*s)
        return;
    pedals_set = 1;
    pedals_frac = strtof(s, NULL);
    if (!(pedals_frac > 0.f))
        pedals_frac = 0.f;
    else if (pedals_frac > 1.f)
        pedals_frac = 1.f;
}

static float clamp01(float x)
{
    if (x < 0.f)
        return 0.f;
    if (x > 1.f)
        return 1.f;
    return x;
}

/* The plan speed at distance d along the dense trace (0 if unavailable). */
static float pace_speed_at(pace_plan *plan, float d)
{
    if (!plan->v || !plan->dist || plan->count < 2 || !(plan->length > 0.f))
        return 0.f;
    if (d < plan->dist[0])
        d += plan->length;
    while (d >= plan->dist[0] + plan->length)
        d -= plan->length;
    for (int i = 0; i + 1 < plan->count; i++)
        if (d >= plan->dist[i] && d < plan->dist[i + 1])
            return plan->v[i];
    return plan->v[plan->count - 1];
}

int gt4_ai_drive_pedals(uint32_t obj, float *thr, float *brk)
{
    pace_plan *plan;
    uint32_t car;
    int player;
    float f, d, speed, plan_v, need, our_thr, our_brk;
    pedals_parse();
    if (!pedals_set || !(pedals_frac > 0.f) || !thr || !brk)
        return 0;
    car = GT4_U32(obj + 0xe8);
    player = (int)GT4_U8(car + CAR_PLAYER);
    plan = &plans[1 + (player >= 0 && player < 16 ? player : 0)];
    if (!plan->v || plan->lines != GT4_U32(obj + 0xec) || plan->index != (int)GT4_U8(obj + 0x1c) ||
        plan->params != GT4_U32(car + CAR_PARAMS)) {
        if (!pace_build(obj, plan))
            return 0;
    }
    d = GT4_F32(car + CAR_FIELD_COURSE_DISTANCE);
    speed = GT4_F32(car + CAR_ABS_SPEED);
    if (!(speed > 0.f))
        speed = 0.f;
    /* Plan speed ~2 s of travel ahead. */
    plan_v = pace_speed_at(plan, d + speed * 2.f);
    need = plan_v - speed; /* m/s, positive = we are slow */
    our_thr = clamp01(need * 0.35f);
    our_brk = clamp01(-need * 0.25f);
    if (our_thr > 0.f) /* never both pedals down */
        our_brk = 0.f;
    else if (our_brk > 0.f)
        our_thr = 0.f;
    f = pedals_frac;
    *thr = clamp01(*thr * (1.f - f) + our_thr * f);
    *brk = clamp01(*brk * (1.f - f) + our_brk * f);

    if (player >= 0 && player < 16) {
        pedals_clock[player] += GT4_F32(car + CAR_DT);
        if (pedals_clock[player] >= 1.f) {
            pedals_clock[player] -= 1.f;
            fprintf(stderr,
                    "ai pedals: car=%d f=%.2f v=%.1f plan=%.1f thr=%.2f brk=%.2f\n", player,
                    (double)f, (double)speed, (double)plan_v, (double)*thr, (double)*brk);
        }
    }
    return 1;
}
