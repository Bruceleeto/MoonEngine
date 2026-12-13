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
    return 7;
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
    if (!gt4_race_run_ai_lab_drive(r)) {
        const char *probe = getenv("MOON_AI_DRIVE_NORMAL");
        if (!probe || !*probe) {
            static int gate_logged;
            if (!gate_logged) {
                gate_logged = 1;
                fprintf(stderr, "ai craft: normal race gate returns (lab-only, probe off)\n");
            }
            return; /* decisions are lab-only; normal races get sight only */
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
        pos = (int)GT4_U8(car + CAR_FIELD_POSITION);
        sec = (int)GT4_U8(car + CAR_FIELD_DRIVER_MODEL + 0x1d);
        side = fmaxf(c->clear_l, c->clear_r);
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
            float catch_t = c->closing > .1f ? c->gap / c->closing : 99.f;
            float floor_clear = mode >= 4 ? 1.5f : 1.2f;
            const char *why = NULL;
            if (frame < (unsigned)s->hold_until)
                why = "cooldown";
            else if (catch_t >= 2.5f)
                why = "pace";
            else if (c->gap > 60.f)
                why = "window";
            else if (side < floor_clear + (mode >= 3 ? 1.5f : 0.f))
                why = "room";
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
        if (mode >= 4 && !alongside && !s->intent && c->behind_id >= 0 && c->behind_gap < 80.f &&
            c->behind_closing > .1f && c->behind_gap / c->behind_closing < 1.2f) {
            int kind = (int)GT4_U8(car + CAR_FIELD_DRIVER_MODEL + 0x1f);
            int cur = (int)GT4_U8(car + CAR_FIELD_DRIVER_MODEL + 0x1c);
            int inside = kind == 1 ? 1 : kind == 2 ? 2 : (cur == 1 ? 1 : 2);
            if (!s->defend) {
                ev(frame, id, "DEFEND_ON", "cover", c->behind_gap, side, mode);
                s->defend = 1;
                s->threat = c->behind_id;
                s->defend_lane = inside;
                s->defend_base = cur;
                s->defend_section = sec;
                gt4_race_run_ai_defend(r, id, inside);
            }
        }
        if (s->defend && (a.contact || c->behind_id != s->threat || c->behind_gap > 40.f ||
                          sec != s->defend_section)) {
            ev(frame, id, "DEFEND_OFF", "release", c->behind_gap, side, mode);
            gt4_race_run_ai_defend_release(r, id, s->defend_base);
            s->defend = 0;
        }
        s->last_pos = pos;
    }
}
