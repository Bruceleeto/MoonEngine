/* Per-frame AI craft: awareness -> decision -> intent/defend/abort writes.
   The JSONL event log is the only evidence; no hand counters. */
#include "car.h"
#include "race_run.h"
#include "fields_car.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    int intent, target, plan_section, corners;
    int defend, threat, defend_lane, defend_base, defend_section;
    int last_pos, last_dec, last_see, hold_until, abort_last;
    int ttc_warn;         /* A2 edge: 0 -> 1 logs once */
    int alongside_refused; /* A4 edge: one refusal per event */
    /* R2 B2: the continuous offset held between the current and next line */
    int lat_active, lat_base, lat_target;
    float lat_metres;
    /* R2 C1: one legal block per corner */
    int block_done, block_section, block_dir, block_refused;
    /* R2 B3: one log per braking-zone refusal */
    int b3_last;
    /* R15: texture - the tow (A5) and riding alongside (C3) edges */
    int draft_last, crowd_last;
    int crowd_side; /* C3: +1 rival on our right, -1 on our left, 0 none */
} craft_car;
static craft_car craft[MOON_MAX_CARS];
static const gt4_race_run *craft_run;
static FILE *craft_log;
static int craft_contact_seen;
static int craft_aware_logged;
/* Lab watch: live model values, fixed ring for crash dumps. */
static int lab_watch_car = -1, lab_watch_hz = 10, lab_watch_last = -1;
static FILE *lab_watch_csv;
static char lab_ring[600][256];
static int lab_ring_n, lab_ring_i;

void gt4_lab_ring_add(const char *line)
{
    if (!line)
        return;
    snprintf(lab_ring[lab_ring_i], sizeof lab_ring[0], "%s", line);
    lab_ring_i = (lab_ring_i + 1) % 600;
    if (lab_ring_n < 600)
        lab_ring_n++;
}

void gt4_lab_ring_dump(FILE *f)
{
    if (!f)
        return;
    int start = lab_ring_n < 600 ? 0 : lab_ring_i;
    for (int k = 0; k < lab_ring_n; k++)
        fprintf(f, "%s\n", lab_ring[(start + k) % 600]);
}

void gt4_lab_watch_config(int car, int hz, const char *csv)
{
    lab_watch_car = car;
    lab_watch_hz = hz > 0 ? hz : 10;
    if (csv && *csv)
        lab_watch_csv = fopen(csv, "w");
    if (lab_watch_csv)
        fprintf(lab_watch_csv,
                "f,car,v,tgt,dec,why,gap,clearL,clearR,lap,d\n");
}

int gt4_race_run_ai_mode(const gt4_race_run *r, int id)
{
    if (!r)
        return 0;
    if (gt4_race_run_ai_all_active(r))
        return gt4_race_run_ai_all_difficulty(r);
    if (id == 0 && gt4_race_run_ai_hero_difficulty(r) > 0)
        return gt4_race_run_ai_hero_difficulty(r);
    return gt4_race_run_ai_difficulty(r);
}

static const char *dec_name(int d)
{
    switch (d) {
    case GT4_AI_CRUISE: return "cruise";
    case GT4_AI_FOLLOW: return "follow";
    case GT4_AI_OVERTAKE: return "overtake";
    case GT4_AI_DEFEND: return "defend";
    case GT4_AI_ABORT: return "abort";
    case GT4_AI_LET_LAPPED_BY: return "let";
    default: return "unknown";
    }
}

static int why_code(const char *w)
{
    if (!w) return 0;
    if (!strcmp(w, "room")) return 1;
    if (!strcmp(w, "plan_lost")) return 2;
    if (!strcmp(w, "cooldown")) return 3;
    if (!strcmp(w, "contact")) return 4;
    if (!strcmp(w, "pace")) return 5;
    if (!strcmp(w, "window")) return 6;
    if (!strcmp(w, "braking")) return 8;
    return 7;
}

/* The clean-racing row set (continuous offsets, pass-before-braking, one
   legal block, late braking) used to be env-only, so a normal HARD race ran
   without any of it. It is on by default whenever the craft layer runs at
   HARD or up; MOON_AI_CLEAN=1 forces it on elsewhere and MOON_AI_CLEAN_OFF=1
   forces it off for an A/B. */
static int craft_clean_default;
static int clean_ext(void)
{
    static int on = -1;
    const char *off = getenv("MOON_AI_CLEAN_OFF");
    if (off && *off && *off != '0')
        return 0;
    if (on < 0) {
        const char *v = getenv("MOON_AI_CLEAN");
        on = v && *v && *v != '0';
    }
    return on || craft_clean_default;
}

/* R15 texture A/B: one switch per rule, so a race can be measured with the
   rule and without it, everything else identical. */
static int rule_off(const char *name)
{
    const char *v = getenv(name);
    return v && *v && *v != '0';
}

static float clamp_off(float v, float lo, float hi)
{
    return v < lo ? lo : v > hi ? hi : v;
}

#define CLEAN_LANE 2.5f

/* The adjacent line on one side: 1 left, 6 middle, 2 right. */
static int side_line(int cur, int dir)
{
    if (cur == 6)
        return dir < 0 ? 1 : 2;
    if (cur == 1)
        return dir > 0 ? 6 : 0;
    if (cur == 2)
        return dir < 0 ? 6 : 0;
    return 0;
}

/* B2: hold a continuous offset in metres, blending toward the adjacent
   line, instead of snapping to it. 1 = the current (base) line, 0 = the
   adjacent one. */
static void lateral_apply(craft_car *s, uint32_t car)
{
    uint32_t obj = car + CAR_FIELD_DRIVER_MODEL;
    float frac;
    if (!s->lat_active)
        return;
    frac = 1.f - clamp_off(s->lat_metres / CLEAN_LANE, 0.f, .9f);
    GT4_F32(obj + 0x2c) = frac;
}

static void lateral_begin(craft_car *s, uint32_t car, int dir, float metres)
{
    uint32_t obj = car + CAR_FIELD_DRIVER_MODEL;
    int cur = (int)GT4_U8(obj + 0x1c), target;
    if (s->lat_active) {
        s->lat_metres = clamp_off(metres, 0.f, .9f * CLEAN_LANE);
        lateral_apply(s, car);
        return;
    }
    if (s->crowd_side && ((dir > 0 && s->crowd_side > 0) || (dir < 0 && s->crowd_side < 0)))
        return; /* C3: never steer into the car that is already there */
    target = side_line(cur, dir);
    if (!target)
        return;
    if (!gt4_ai_line_switch(obj, target, 0))
        return;
    s->lat_active = 1;
    s->lat_base = cur;
    s->lat_target = target;
    s->lat_metres = clamp_off(metres, 0.f, .9f * CLEAN_LANE);
    lateral_apply(s, car);
}

static void lateral_end(craft_car *s, uint32_t car)
{
    uint32_t obj = car + CAR_FIELD_DRIVER_MODEL;
    if (!s->lat_active)
        return;
    gt4_ai_line_switch(obj, s->lat_base, 1);
    s->lat_active = 0;
    s->lat_metres = 0.f;
}

/* B3: can this pass be finished before the braking zone? The numbers it
   used are gap, closing, distance to the commitment point and time needed.
   A pass is refused once at or past the commitment point. */
static int pass_before_braking(const gt4_ai_car *c, float course, float *out_gap,
                               float *out_closing, float *out_to_brake, float *out_need)
{
    uint32_t obj;
    int sec, kind, found = 0;
    float d, x, y, rad, to_corner, brake_d, commitment, v, a, need;
    if (!c || !c->present || !c->car || !c->official)
        return 1; /* phantom distance is its own scale; B3 is officials only */
    obj = c->car + CAR_FIELD_DRIVER_MODEL;
    sec = (int)GT4_U8(obj + 0x1d);
    to_corner = course > 1.f ? course : 1.f;
    for (int k = 0; k <= 8; k++) {
        if (!gt4_ai_pace_section(obj, sec + k, &d, &x, &y, &rad, &kind))
            break;
        if (kind != 0 && shz_fabsf(rad) > 2.f && shz_fabsf(rad) < 250.f) {
            to_corner = d - c->dist;
            if (to_corner < 0.f && course > 1.f)
                to_corner += course;
            if (to_corner < 0.f)
                to_corner = 0.f;
            found = 1;
            break;
        }
    }
    v = c->speed;
    a = c->grip > 1.f ? c->grip * .8f : 8.f;
    brake_d = v > 0.f ? v * v / (2.f * a) : 0.f;
    commitment = to_corner - brake_d;
    if (commitment < 0.f)
        commitment = 0.f;
    need = c->gap / (c->closing > .1f ? c->closing : .1f) + .8f;
    if (out_gap)
        *out_gap = c->gap;
    if (out_closing)
        *out_closing = c->closing;
    if (out_to_brake)
        *out_to_brake = commitment / (v > 1.f ? v : 1.f);
    if (out_need)
        *out_need = need;
    if (!found)
        return 1;
    return commitment > .5f && need < (commitment / (v > 1.f ? v : 1.f));
}

static void ev(unsigned frame, int car, const char *event, const char *why, float gap,
               float clear, int mode)
{
    if (!craft_log)
        return;
    char line[256];
    snprintf(line, sizeof line,
             "{\"frame\":%u,\"car\":%d,\"event\":\"%s\",\"why\":\"%s\",\"gap\":%.2f,"
             "\"clear\":%.2f,\"mode\":%d}",
             frame, car, event, why, (double)gap, (double)clear, mode);
    gt4_lab_ring_add(line);
    if (!craft_log)
        return;
    fprintf(craft_log, "%s\n", line);
}

static void lab_watch(gt4_race_run *r, gt4_ai_awareness *a, unsigned frame)
{
    if (lab_watch_car < -1 || lab_watch_hz <= 0)
        return;
    if ((int)frame % (60 / lab_watch_hz > 0 ? 60 / lab_watch_hz : 1) != 0)
        return;
    for (int i = 0; i < a->n; i++) {
        gt4_ai_car *c = &a->car[i];
        uint32_t car, obj;
        float v, tgt;
        char line[256];
        if (!c->present || (lab_watch_car >= 0 && c->id != lab_watch_car))
            continue;
        car = c->car;
        obj = car + CAR_FIELD_DRIVER_MODEL;
        v = GT4_F32(car + CAR_ABS_SPEED) * 3.6f;
        tgt = GT4_F32(obj + 0x28);
        snprintf(line, sizeof line,
                 "watch: f=%u car=%d v=%.1f tgt=%.1f dec=%s why=%s gap=%.1f clearL=%.1f "
                 "clearR=%.1f lap=%d d=%.1f",
                 frame, c->id, (double)v, (double)tgt, dec_name(c->decision),
                 c->reason == 2 ? "room" : c->reason == 3 ? "follow" : "decision",
                 (double)c->gap, (double)c->clear_l, (double)c->clear_r,
                 (int)(int16_t)GT4_U16(car + CAR_POSITION + CAR_BLOCK_LAP_COUNT),
                 (double)GT4_F32(car + CAR_FIELD_COURSE_DISTANCE));
        fputs(line, stderr);
        fputc('\n', stderr);
        gt4_lab_ring_add(line);
        if (lab_watch_csv)
            fprintf(lab_watch_csv, "%u,%d,%.1f,%.1f,%s,%s,%.1f,%.1f,%.1f,%d,%.1f\n", frame,
                    c->id, (double)v, (double)tgt, dec_name(c->decision),
                    c->reason == 2 ? "room" : c->reason == 3 ? "follow" : "decision",
                    (double)c->gap, (double)c->clear_l, (double)c->clear_r,
                    (int)(int16_t)GT4_U16(car + CAR_POSITION + CAR_BLOCK_LAP_COUNT),
                    (double)GT4_F32(car + CAR_FIELD_COURSE_DISTANCE));
    }
}

void gt4_race_run_ai_craft(gt4_race_run *r)
{
    gt4_ai_awareness a;
    const char *log_path;
    if (!r)
        return;
    /* R15: the decision layer used to be lab-only, which is why nothing the
       captain could see ever used it. From HARD up it runs in a normal race;
       VANILLA..MEDIUM keep the game's own driving and sight only. */
    static int gate_reason;
    if (!gt4_race_run_ai_lab_drive(r)) {
        const char *probe = getenv("MOON_AI_DRIVE_NORMAL");
        const char *off = getenv("MOON_AI_CRAFT_OFF");
        int mode = gt4_race_run_ai_all_active(r) ? gt4_race_run_ai_all_difficulty(r)
                                                 : gt4_race_run_ai_difficulty(r);
        int on = (probe && *probe) || (mode >= 3 && !(off && *off));
        /* Measured 2026-12-14: forcing the clean row set on at HARD gave 61
           contacts / 8 passes against 36 / 13 without it in one pair, with
           run-to-run noise of the same order - not proven, so it stays opt-in
           (MOON_AI_CLEAN=1) until repeats say otherwise. */
        craft_clean_default = 0;
        if (!on) {
            if (!gate_reason) {
                gate_reason = 1;
                fprintf(stderr, "ai craft: off (mode=%d, lab=%d, probe=%d, off=%d)\n", mode,
                        (int)gt4_race_run_ai_lab_drive(r), probe && *probe ? 1 : 0,
                        off && *off ? 1 : 0);
            }
            return; /* decisions are for the lab, the probe, or HARD and up */
        }
        if (gate_reason != 2) {
            gate_reason = 2;
            fprintf(stderr, "ai craft: on (mode=%d, lab=%d, probe=%d)\n", mode,
                    (int)gt4_race_run_ai_lab_drive(r), probe && *probe ? 1 : 0);
        }
    }
    log_path = getenv("MOON_CRAFT_LOG");
    if (craft_run != r) {
        if (craft_log)
            fclose(craft_log);
        craft_log = NULL;
        craft_run = r;
        craft_contact_seen = 0;
        craft_aware_logged = 0;
        memset(craft, 0, sizeof craft);
        if (log_path && *log_path)
            craft_log = fopen(log_path, "w");
    }
    int field_mode = gt4_race_run_ai_all_active(r) ? gt4_race_run_ai_all_difficulty(r)
                                                   : gt4_race_run_ai_difficulty(r);
    int aggr = field_mode > 0 ? field_mode - 1 : 0;
    int n = gt4_race_run_ai_aware(r, &a, aggr);
    unsigned frame = gt4_race_run_frames(r);
    lab_watch(r, &a, frame);
    if (!n)
        return;
    if (gt4_race_run_ai_awareness_ext() && getenv("MOON_AI_LAB_TRACE") &&
        !craft_aware_logged) {
        craft_aware_logged = 1;
        fprintf(stderr,
                "ai aware: officials=%d/%d phantoms=%d/%d pairs=%d\n",
                a.official_aware, a.official_n, a.phantom_aware, a.phantom_n, a.pairs);
    }
    if (a.contact && !craft_contact_seen)
        ev(frame, -1, "CONTACT", "contact", 0.f, 0.f, field_mode);
    craft_contact_seen = a.contact;
    for (int i = 0; i < n; i++) {
        gt4_ai_car *c = &a.car[i];
        craft_car *s;
        uint32_t car;
        int id, mode, pos, sec;
        float side;
        if (!c->present)
            continue;
        id = c->id;
        car = c->car;
        if (id < 0 || id >= MOON_MAX_CARS)
            continue;
        mode = gt4_race_run_ai_mode(r, id);
        if (mode <= 0)
            continue;
        if (id == 0 && !gt4_race_run_ai_lab_drive(r))
            continue;
        s = &craft[id];
        if (clean_ext() && s->lat_active && !s->intent && !s->defend)
            lateral_end(s, car);
        if (clean_ext() && s->lat_active)
            lateral_apply(s, car);
        pos = (int)GT4_U8(car + CAR_FIELD_POSITION);
        sec = (int)GT4_U8(car + CAR_FIELD_DRIVER_MODEL + 0x1d);
        side = shz_fmaxf(c->clear_l, c->clear_r);
        /* A5: in the tow - close behind, same line, straight-ish. The draft
           is closing speed the car does not pay for, so a pass can start
           from further back than the clean-air window allows. */
        int draft = 0;
        if (gt4_race_run_ai_awareness_ext() && c->ahead_id >= 0 && c->ahead_id < n) {
            const gt4_ai_car *av = &a.car[c->ahead_id];
            float dl = shz_fabsf(c->lateral - av->lateral);
            float sd = 0.f, sx = 0.f, sy = 0.f, srad = 0.f;
            int skind = 1;
            /* A tow needs a car the same speed on the same line; a gentle
               bend still counts (a straight-only test made the rule almost
               never fire: 88 events in 38 min). */
            if (gt4_ai_pace_section(car + CAR_FIELD_DRIVER_MODEL, sec, &sd, &sx, &sy, &srad,
                                    &skind))
                draft = !rule_off("MOON_AI_DRAFT_OFF") && (skind == 0 || shz_fabsf(srad) > 120.f) &&
                        c->gap > 5.f && c->gap < 28.f && shz_fabsf(c->closing) < 1.5f && dl < 1.5f;
        }
        if (draft != s->draft_last) {
            s->draft_last = draft;
            ev(frame, id, "DRAFT", draft ? "tow" : "lost", c->gap, side, mode);
        }
        /* C3: side by side, both give room - hold the line until it is clear
           instead of jinking into the car that is already there. */
        int crowd = gt4_race_run_ai_awareness_ext() && c->alongside_id >= 0 &&
                    !rule_off("MOON_AI_CROWD_OFF");
        s->crowd_side = crowd ? (c->alongside_side > 0.f ? 1 : -1) : 0;
        if (crowd != s->crowd_last) {
            s->crowd_last = crowd;
            ev(frame, id, "CROWD", crowd ? "hold" : "clear", c->gap, side, mode);
        }
        /* Leaving room is allowed and encouraged; turning into the rival is
           the only thing this rule forbids. */
        if (crowd && s->lat_active &&
            ((s->lat_target == 2 && s->crowd_side > 0) ||
             (s->lat_target == 1 && s->crowd_side < 0)))
            lateral_end(s, car);
        /* A2: log the one flag and the TTC number on the rising edge. */
        if (gt4_race_run_ai_awareness_ext() && c->ttc_warn && !s->ttc_warn) {
            ev(frame, id, "TTC", "warn", c->gap, side, mode);
            if (getenv("MOON_AI_LAB_TRACE"))
                fprintf(stderr,
                        "ai ttc: car=%d ttc=%.2f need=%.2f gap=%.1f closing=%.2f\n", id,
                        (double)c->ttc, (double)c->lane_change_t, (double)c->gap,
                        (double)c->closing);
        }
        s->ttc_warn = c->ttc_warn;
        /* A4: refuse the line at turn-in while a car is alongside and keep
           the outside; releasing an inward defence is the hold. */
        int alongside = gt4_race_run_ai_awareness_ext() && c->alongside_id >= 0 && c->turn_in;
        if (alongside &&
            (c->decision == GT4_AI_OVERTAKE || c->decision == GT4_AI_DEFEND)) {
            if (!s->alongside_refused) {
                ev(frame, id, "ALONGSIDE", "refuse", c->gap, side, mode);
                if (getenv("MOON_AI_LAB_TRACE"))
                    fprintf(stderr,
                            "ai alongside: car=%d other=%d side=%.2f refuse line\n", id,
                            c->alongside_id, (double)c->alongside_side);
                s->alongside_refused = 1;
            }
            if (s->intent) {
                gt4_race_run_ai_intent_clear(r, id);
                gt4_ai_abort_pass(car);
                s->intent = 0;
            }
            if (s->defend) {
                gt4_race_run_ai_defend_release(r, id, s->defend_base);
                s->defend = 0;
            }
            c->decision = GT4_AI_FOLLOW;
            c->reason = 3;
        } else if (!alongside) {
            s->alongside_refused = 0;
        }
        if (c->decision != s->last_dec) {
            s->last_dec = c->decision;
            ev(frame, id, "DECISION", dec_name(c->decision), c->gap, side, mode);
        }
        if (c->ahead_id != s->last_see && c->ahead_id >= 0) {
            s->last_see = c->ahead_id;
            ev(frame, id, "SEE", "target", c->gap, side, mode);
            if (getenv("MOON_AI_LAB_TRACE"))
                fprintf(stderr, "ai see: car=%d n=%d first=%d gap=%.1f\n", id, n,
                        c->ahead_id, (double)c->gap);
        }
        if (s->intent && pos > 0 && s->last_pos > 0 && pos < s->last_pos) {
            ev(frame, id, "PASS_DONE", "pass", c->gap, side, mode);
            s->hold_until = (int)frame + 240;
            gt4_race_run_ai_intent_clear(r, id);
            s->intent = 0;
        }
        if (s->intent && (a.contact || c->ahead_id != s->target ||
                          frame > (unsigned)s->hold_until + 600u)) {
            ev(frame, id, "ABORT", a.contact ? "contact" : "plan_lost", c->gap, side, mode);
            gt4_race_run_ai_intent_clear(r, id);
            gt4_ai_abort_pass(car);
            s->intent = 0;
            s->hold_until = (int)frame + (mode >= 4 ? 360 : 240);
        }
        if (s->intent && sec != s->plan_section) {
            s->plan_section = sec;
            if (--s->corners <= 0) {
                ev(frame, id, "ABORT", "plan_lost", c->gap, side, mode);
                gt4_race_run_ai_intent_clear(r, id);
                gt4_ai_abort_pass(car);
                s->intent = 0;
                s->hold_until = (int)frame + (mode >= 4 ? 360 : 240);
            }
        }
        if (!s->intent && c->decision == GT4_AI_OVERTAKE && c->ahead_id >= 0 &&
            c->ahead_id < n) {
            float closing = c->closing + (draft ? 2.0f : 0.f); /* A5: the tow */
            float catch_t = closing > .1f ? c->gap / closing : 99.f;
            float floor_clear = mode >= 4 ? 1.5f : 1.2f;
            float bg = 0.f, bc = 0.f, bt = 0.f, bn = 0.f;
            int b3ok = !clean_ext() ||
                       pass_before_braking(c, gt4_race_run_course_length(r), &bg, &bc, &bt, &bn);
            /* B5: a pass already alongside its rival, with a gap on the other
               side, carries into the braking zone - that is the late lunge,
               and it is the only case where B3's commitment point is ignored. */
            int b5 = 0;
            if (clean_ext() && !b3ok && !rule_off("MOON_AI_LATE_OFF") &&
                c->alongside_id >= 0 && side > 1.2f) {
                b5 = 1;
                b3ok = 1;
                if (s->b3_last != 9) {
                    ev(frame, id, "LATE", "gap", c->gap, side, mode);
                    s->b3_last = 9;
                }
            }
            const char *why = NULL;
            if (clean_ext() && !b3ok) {
                if (s->b3_last != 8) {
                    ev(frame, id, "PASS_NO", "braking", bg, side, mode);
                    if (getenv("MOON_AI_LAB_TRACE"))
                        fprintf(stderr,
                                "ai pass: car=%d gap=%.1f closing=%.2f to_brake=%.1f need=%.1f "
                                "ok=0\n",
                                id, (double)bg, (double)bc, (double)bt, (double)bn);
                    s->b3_last = 8;
                }
            } else {
                s->b3_last = 0;
            }
            if (frame < (unsigned)s->hold_until)
                why = "cooldown";
            else if (catch_t >= 2.5f)
                why = "pace";
            else if (c->gap > 60.f)
                why = "window";
            else if (side < floor_clear + (mode >= 3 ? 1.5f : 0.f))
                why = "room";
            else if (!b3ok)
                why = "braking";
            if (why) {
                int code = why_code(why);
                if (code != s->abort_last) {
                    ev(frame, id, "ABORT", why, c->gap, side, mode);
                    s->abort_last = code;
                }
            } else {
                s->abort_last = 0;
                uint32_t tc = a.car[c->ahead_id].car;
                int rival = tc ? (int)GT4_U8(tc + CAR_PLAYER) : 0;
                if (clean_ext()) {
                    int cur = (int)GT4_U8(car + CAR_FIELD_DRIVER_MODEL + 0x1c);
                    int dir = c->clear_l > c->clear_r ? -1 : 1;
                    float cs = shz_fmaxf(c->clear_l, c->clear_r);
                    if (!side_line(cur, dir))
                        dir = -dir;
                    if (!side_line(cur, dir))
                        dir = 0;
                    float off = clamp_off(cs - 1.2f, 0.f, .9f * CLEAN_LANE);
                    if (!crowd)
                        lateral_begin(s, car, dir, off);
                    if (s->lat_active) {
                        ev(frame, id, "LATERAL", "offset", off, cs, mode);
                        if (getenv("MOON_AI_LAB_TRACE"))
                            fprintf(stderr,
                                    "ai lateral: car=%d off=%.2f cap=%.2f dir=%d\n", id,
                                    (double)off, (double)cs, dir);
                    }
                }
                gt4_race_run_ai_intent(r, id, rival);
                ev(frame, id, "COMMIT", "intent", c->gap, side, mode);
                s->abort_last = 0;
                s->intent = 1;
                s->target = c->ahead_id;
                s->plan_section = sec;
                s->corners = mode >= 3 ? 2 : 1;
                s->hold_until = (int)frame + 240;
            }
        } else if (mode >= 3 && !s->intent && c->decision == GT4_AI_ABORT) {
            ev(frame, id, "ABORT", "room", c->gap, side, mode);
            gt4_ai_abort_pass(car);
            s->hold_until = (int)frame + (mode >= 4 ? 360 : 240);
        }
        if (mode >= 4 && !alongside && !crowd && !s->intent && c->behind_id >= 0 && c->behind_gap < 80.f &&
            c->behind_closing > .1f && c->behind_gap / c->behind_closing < 1.2f) {
            int kind = (int)GT4_U8(car + CAR_FIELD_DRIVER_MODEL + 0x1f);
            int cur = (int)GT4_U8(car + CAR_FIELD_DRIVER_MODEL + 0x1c);
            int inside = kind == 1 ? 1 : kind == 2 ? 2 : (cur == 1 ? 1 : 2);
            if (!s->defend) {
                if (clean_ext() && s->block_done && s->block_section == sec &&
                    s->block_dir != inside) {
                    int key = sec * 4 + inside;
                    if (s->block_refused != key) {
                        ev(frame, id, "BLOCK_REFUSED", "second", c->behind_gap, side, mode);
                        s->block_refused = key;
                    }
                } else {
                    ev(frame, id, "DEFEND_ON", "cover", c->behind_gap, side, mode);
                    s->defend = 1;
                    s->threat = c->behind_id;
                    s->defend_lane = inside;
                    s->defend_base = cur;
                    s->defend_section = sec;
                    s->block_done = 1;
                    s->block_section = sec;
                    s->block_dir = inside;
                    s->block_refused = 0;
                    if (clean_ext())
                        lateral_begin(s, car, inside == 1 ? -1 : 1, 2.0f);
                    else
                        gt4_race_run_ai_defend(r, id, inside);
                }
            } else if (clean_ext() && inside != s->defend_lane && s->block_section == sec) {
                int key = sec * 4 + inside + 2;
                if (s->block_refused != key) {
                    ev(frame, id, "BLOCK_REFUSED", "second", c->behind_gap, side, mode);
                    s->block_refused = key;
                }
            }
        }
        if (s->defend && (a.contact || c->behind_id != s->threat || c->behind_gap > 40.f ||
                          sec != s->defend_section)) {
            ev(frame, id, "DEFEND_OFF", "release", c->behind_gap, side, mode);
            if (s->lat_active)
                lateral_end(s, car);
            else
                gt4_race_run_ai_defend_release(r, id, s->defend_base);
            s->defend = 0;
            s->block_done = 0;
            s->block_section = -1;
            s->block_dir = 0;
        }
        s->last_pos = pos;
        /* R11: hand this car's decision to the run, so the phantom bridge
           (which owns the phantom's speed target) can honour an overtake. */
        gt4_race_run_ai_note_decision(r, id, c->decision);
    }
}
