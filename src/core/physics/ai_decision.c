/* The lab's decision layer: one awareness pass over the whole field (player,
   officials and phantoms), forward projection, look-ahead, a continuous
   lateral choice and the resulting decision. It reads the live model and
   chooses inputs; the banked difficulty writes are still the five profile
   fields in race_run.c, and the only added write is the driven car's model
   steering in a non-vanilla lab run (CRUISE writes nothing). A normal race
   never calls it. */
#include "race_run.h"

#include "car.h"
#include "fields_conductor.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#define PI_F 3.14159265f
#define CLEAR_MAX 6.0f
#define CAR_HALF_WIDTH 0.9f
#define LANE_WIDTH 2.5f
#define ALONGSIDE_LONG 1.5f
#define ALONGSIDE_LAT 2.0f

static float clampf(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

/* R1 switch: the A1/A2/A4 extension is opt-in so an unset tree is the old
   attempt-1 behaviour. */
int gt4_race_run_ai_awareness_ext(void)
{
    const char *v = getenv("MOON_AI_AWARENESS");
    return v && *v && *v != '0';
}

/* A2: time a lane change needs, from the car's own grip. An out-and-back
   shift of one lane at lateral acceleration a takes 2*sqrt(L/a). */
static float line_change_time(const gt4_ai_car *c)
{
    float a = c->grip > 1.f ? c->grip : 9.81f;
    return 2.f * shz_sqrtf(LANE_WIDTH / a);
}

/* A4: a corner's turn-in is ahead when the current or next sections are
   arcs (kind != 0) with a real radius. */
static int turn_in_ahead(const gt4_ai_car *c)
{
    uint32_t obj;
    int sec;
    float d, x, y, rad;
    int kind;
    if (!c || !c->present)
        return 0;
    obj = c->car + CAR_FIELD_DRIVER_MODEL;
    sec = (int)GT4_U8(obj + 0x1d);
    for (int k = 0; k <= 2; k++) {
        if (!gt4_ai_pace_section(obj, sec + k, &d, &x, &y, &rad, &kind))
            break;
        if (kind != 0 && shz_fabsf(rad) > 2.f && shz_fabsf(rad) < 200.f)
            return 1;
        if (k == 0 && kind == 0 && c->radius > 2.f && c->radius < 200.f)
            return 1;
    }
    return 0;
}

/* The car's lateral offset from the centre of the line it is running. */
static float line_lateral(uint32_t lines, int line, float dist, float x, int *ok)
{
    float q[3];
    *ok = 0;
    if (line < 0 || !gt4_line_course_point(lines, line, dist, q))
        return 0.f;
    /* line points are world x, ground height, render z (z = -world y) */
    *ok = 1;
    return x - q[0];
}

/* A1: one function for the scan distance. The unset tree keeps attempt 1's
   number; the extension scales the horizon 1.5 s at 40 km/h to 3 s at
   250 km/h and returns speed * horizon. */
float gt4_race_run_ai_look_ahead(const gt4_race_run *r, const gt4_ai_car *c)
{
    float v40 = 40.f / 3.6f, v250 = 250.f / 3.6f, horizon;
    if (!c || !c->present)
        return 0.f;
    (void)r;
    if (!gt4_race_run_ai_awareness_ext())
        return clampf(c->speed * 2.2f, 18.f, 90.f);
    horizon = 1.5f + (c->speed - v40) * (3.0f - 1.5f) / (v250 - v40);
    horizon = clampf(horizon, 1.5f, 3.0f);
    return c->speed * horizon;
}

/* A2: project each car 1.5..3 s forward from its speed and the line's
   curvature. The pair TTC/closing below is derived from these projections,
   not from the current gap alone. */
void gt4_race_run_ai_predict(gt4_ai_awareness *a)
{
    if (!a)
        return;
    for (int i = 0; i < a->n; i++) {
        gt4_ai_car *c = &a->car[i];
        float fx, fz, arc, px, pz, radius;
        if (!c->present)
            continue;
        c->pred_horizon = clampf(1.5f + c->speed * .025f, 1.5f, 3.f);
        arc = c->speed * c->pred_horizon;
        fx = shz_sinf(c->heading);
        fz = shz_cosf(c->heading);
        radius = c->radius;
        px = c->x + fx * arc;
        pz = c->z + fz * arc;
        if (radius > 2.f && arc > .1f && c->line >= 0) {
            /* the line's own tangent at the projected distance gives the
               turn direction; the radius gives the arc's size */
            float q0[3], q1[3], turn, ang, nfx, nfz;
            uint32_t lines = c->lines;
            if (gt4_line_course_point(lines, c->line, c->dist, q0) &&
                gt4_line_course_point(lines, c->line, c->dist + arc, q1)) {
                turn = fx * (q1[2] - q0[2]) - fz * (q1[0] - q0[0]);
                ang = (arc / radius) * (turn >= 0.f ? 1.f : -1.f);
                nfx = fx * shz_cosf(ang) + fz * shz_sinf(ang);
                nfz = -fx * shz_sinf(ang) + fz * shz_cosf(ang);
                px = c->x + (fx + nfx) * .5f * arc;
                pz = c->z + (fz + nfz) * .5f * arc;
            }
        }
        c->pred_x = px;
        c->pred_z = pz;
        c->pred_speed = c->speed;
        c->pred_progress = c->progress + arc;
    }
}

/* A2/A3: project each pair from the progress gap and closing rate, then the
   single decision. `aggression` is E1 (0..3). */
int gt4_race_run_ai_decide(gt4_ai_awareness *a, int i, int aggression)
{
    gt4_ai_car *c, *t = NULL;
    float floor_clear = 1.2f + .15f * (float)clampf((float)aggression, 0.f, 3.f);
    float side_clear;
    int decision = GT4_AI_CRUISE, reason = 0;
    float margin = CLEAR_MAX;
    if (!a || i < 0 || i >= a->n)
        return GT4_AI_CRUISE;
    c = &a->car[i];
    if (!c->present)
        return GT4_AI_CRUISE;
    if (c->ahead_id >= 0 && c->ahead_id < a->n)
        t = &a->car[c->ahead_id];
    c->look_ahead = gt4_race_run_ai_look_ahead(NULL, c);
    c->ttc = c->closing > .1f ? c->gap / c->closing : 99.f;
    if (gt4_race_run_ai_awareness_ext()) {
        c->lane_change_t = line_change_time(c);
        c->ttc_warn = c->closing > .1f && c->gap < c->look_ahead &&
                      c->ttc < c->lane_change_t;
        c->turn_in = turn_in_ahead(c);
    } else {
        c->lane_change_t = 0.f;
        c->ttc_warn = 0;
        c->turn_in = 0;
    }
    side_clear = c->clear_l > c->clear_r ? c->clear_l : c->clear_r;
    margin = side_clear;
    if (t && c->gap < 60.f) {
        if (c->ahead_lapped) {
            /* A6: a lapped car is not a rival; pass it and continue. */
            decision = side_clear > floor_clear ? GT4_AI_OVERTAKE : GT4_AI_FOLLOW;
            reason = 5;
        } else if (c->gap < 15.f && c->closing <= .05f) {
            decision = GT4_AI_FOLLOW; /* A5: close and not closing */
            reason = 3;
            margin = c->gap;
        } else if ((c->closing > .05f || c->gap < 25.f) && c->gap < 45.f) {
            if (side_clear > floor_clear) {
                decision = GT4_AI_OVERTAKE; /* B3: on the straight, before braking */
                reason = 1;
                margin = side_clear;
            } else {
                decision = GT4_AI_ABORT; /* B4/E3: no room, back out */
                reason = 2;
                margin = side_clear;
            }
        } else if (c->gap < 15.f) {
            decision = GT4_AI_FOLLOW; /* A5: tuck in behind */
            reason = 3;
            margin = c->gap;
        }
    } else if (c->behind_id >= 0 && c->behind_gap < 40.f && aggression >= 1 &&
               c->behind_closing > -.5f) {
        /* C1/C2: one move to cover the inside, then hold it. */
        decision = GT4_AI_DEFEND;
        reason = 4;
        margin = c->behind_gap;
    } else if (c->behind_id >= 0 && c->behind_gap < 8.f && c->behind_closing > 1.f) {
        /* A6: being lapped, let the faster car by. */
        decision = GT4_AI_LET_LAPPED_BY;
        reason = 6;
        margin = c->behind_gap;
    }
    c->decision = decision;
    c->reason = reason;
    c->margin = margin;
    return decision;
}

int gt4_race_run_ai_aware(gt4_race_run *r, gt4_ai_awareness *out, int aggression)
{
    uint32_t lines;
    float course;
    int n, pairs = 0;
    if (!r || !out)
        return 0;
    memset(out, 0, sizeof *out);
    n = gt4_race_run_cars(r) + gt4_race_run_phantom_count(r);
    if (n > MOON_MAX_CARS)
        n = MOON_MAX_CARS;
    out->n = n;
    lines = gt4_race_run_conductor(r) + CONDUCTOR_FIELD_LINES_U;
    course = gt4_race_run_course_length(r);
    if (!(course > 1.f))
        course = 1.f;
    for (int i = 0; i < n; i++) {
        gt4_ai_car *c = &out->car[i];
        uint32_t car = i < gt4_race_run_cars(r) ? gt4_race_run_car(r, i)
                                                : gt4_race_run_phantom_car(r, i - gt4_race_run_cars(r));
        uint8_t *car_p = gt4_car_host(car);
        int line_ok = 0;
        c->id = i;
        c->official = i < gt4_race_run_cars(r);
        c->car = car;
        c->lines = lines;
        c->present = car != 0;
        c->ahead_id = c->behind_id = c->alongside_id = -1;
        c->clear_l = c->clear_r = CLEAR_MAX;
        if (!car)
            continue;
        if (c->official)
            out->official_n++;
        else
            out->phantom_n++;
        c->x = GT4C_F32(car_p, CAR_POSITION);
        c->y = GT4C_F32(car_p, (CAR_POSITION + 8));
        c->z = -GT4C_F32(car_p, (CAR_POSITION + 4));
        c->speed = shz_fabsf(GT4C_F32(car_p, CAR_SPEED));
        c->heading = GT4C_F32(car_p, CAR_BLOCK_HEADING);
        c->dist = GT4C_F32(car_p, CAR_FIELD_COURSE_DISTANCE);
        c->line = (int)GT4C_U8(car_p, (CAR_FIELD_DRIVER_MODEL + 0x1c));
        c->progress = (float)(int16_t)GT4C_U16(car_p, (CAR_POSITION + CAR_BLOCK_LAP_COUNT)) * course +
                      c->dist;
        c->lateral = line_lateral(lines, c->line, c->dist, c->x, &line_ok);
        if (!line_ok)
            c->lateral = 0.f;
        c->radius = c->grip = 0.f;
        {
            float rad = 0.f, grip = 0.f;
            if (gt4_ai_lab_corner(car + CAR_FIELD_DRIVER_MODEL, &rad, &grip)) {
                c->radius = rad;
                c->grip = grip;
            }
        }
    }
    gt4_race_run_ai_predict(out);
    /* The single pair pass: n*(n-1)/2. No allocation, no per-kind loops. */
    for (int i = 0; i < n; i++) {
        gt4_ai_car *a = &out->car[i];
        if (!a->present)
            continue;
        for (int j = i + 1; j < n; j++) {
            gt4_ai_car *b = &out->car[j];
            float dx, dz, d2, along, side, gap;
            int ahead, behind;
            if (!b->present)
                continue;
            pairs++;
            dx = b->x - a->x;
            dz = b->z - a->z;
            d2 = dx * dx + dz * dz;
            if (d2 < .25f)
                out->contact = 1;
            /* A4: alongside means the bodies overlap longitudinally (~1.5 m)
               and the lateral gap is inside the track (~2 m). */
            if (gt4_race_run_ai_awareness_ext()) {
                float along_a = dx * shz_sinf(a->heading) + dz * shz_cosf(a->heading);
                float side_a = dx * shz_cosf(a->heading) - dz * shz_sinf(a->heading);
                if (shz_fabsf(along_a) <= ALONGSIDE_LONG && shz_fabsf(side_a) <= ALONGSIDE_LAT) {
                    if (a->alongside_id < 0) {
                        a->alongside_id = j;
                        a->alongside_side = side_a;
                    }
                    if (b->alongside_id < 0) {
                        b->alongside_id = i;
                        b->alongside_side = -side_a;
                    }
                }
            }
            /* nearest ahead by course progress; the pair maths is symmetric */
            if (b->progress >= a->progress) {
                ahead = j;
                behind = i;
                gap = b->progress - a->progress;
            } else {
                ahead = i;
                behind = j;
                gap = a->progress - b->progress;
            }
            {
                gt4_ai_car *trail = &out->car[behind], *lead = &out->car[ahead];
                if (trail->ahead_id < 0 || gap < trail->gap) {
                    trail->ahead_id = ahead;
                    trail->gap = gap;
                    trail->ahead_lapped = gap > course * .75f;
                }
                if (lead->behind_id < 0 || gap < lead->behind_gap) {
                    lead->behind_id = behind;
                    lead->behind_gap = gap;
                }
            }
            /* lateral room in the followers' frame */
            along = dx * shz_sinf(a->heading) + dz * shz_cosf(a->heading);
            side = dx * shz_cosf(a->heading) - dz * shz_sinf(a->heading);
            if (along > -2.f && along < 30.f) {
                if (side > 0.f && side < CLEAR_MAX)
                    a->clear_r = shz_fminf(a->clear_r, shz_fmaxf(0.f, side - CAR_HALF_WIDTH));
                else if (side < 0.f && -side < CLEAR_MAX)
                    a->clear_l = shz_fminf(a->clear_l, shz_fmaxf(0.f, -side - CAR_HALF_WIDTH));
            }
            along = -dx * shz_sinf(b->heading) - dz * shz_cosf(b->heading);
            side = -dx * shz_cosf(b->heading) + dz * shz_sinf(b->heading);
            if (along > -2.f && along < 30.f) {
                if (side > 0.f && side < CLEAR_MAX)
                    b->clear_r = shz_fminf(b->clear_r, shz_fmaxf(0.f, side - CAR_HALF_WIDTH));
                else if (side < 0.f && -side < CLEAR_MAX)
                    b->clear_l = shz_fminf(b->clear_l, shz_fmaxf(0.f, -side - CAR_HALF_WIDTH));
            }
        }
    }
    out->pairs = pairs;
    for (int i = 0; i < n; i++) {
        gt4_ai_car *c = &out->car[i];
        if (!c->present)
            continue;
        if (c->ahead_id >= 0 && c->ahead_id < n) {
            const gt4_ai_car *lead = &out->car[c->ahead_id];
            float hz = shz_fminf(c->pred_horizon, lead->pred_horizon);
            float pred_gap = lead->pred_progress - c->pred_progress;
            float rate = hz > .01f ? (c->gap - pred_gap) / hz : 0.f;
            c->pred_gap = pred_gap;
            c->closing = rate;
            c->ttc = rate > .1f ? c->gap / rate : 99.f;
        }
        if (c->behind_id >= 0 && c->behind_id < n) {
            const gt4_ai_car *trail = &out->car[c->behind_id];
            float hz = shz_fminf(c->pred_horizon, trail->pred_horizon);
            float gap = c->progress - trail->progress;
            float pred_gap = c->pred_progress - trail->pred_progress;
            c->behind_closing = hz > .01f ? (gap - pred_gap) / hz : 0.f;
        }
        gt4_race_run_ai_decide(out, i, aggression);
        /* A3: the same pair pass feeds both types; count what it reached. */
        if (c->ahead_id >= 0 || c->behind_id >= 0) {
            if (c->official)
                out->official_aware++;
            else
                out->phantom_aware++;
        }
    }
    return n;
}
