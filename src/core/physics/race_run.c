/*
 * A race run natively (race_run.h). The race's objects are the ones the
 * Arcade's setup reads before building the rest (docs/analysis/PHYSICS.md,
 * "Out of the snapshot"), at the addresses of the Arcade captures; the
 * course's runway and lines come from its files as the game loads them;
 * each car's garage entry from the SpecDB; then the race init
 * (func_0034D490), the race's start (func_003C0190) and, per frame, the
 * race's parts around the step.
 */
#include "race_run.h"
#include "fields_conductor.h"
#include "course_objects.h"
#include "license_session.h"
#include "pcm_music.h"
#include "car.h"
#include "assist_line.h"
#include "career_original.h"
#include "course.h"
#include "inflate.h"
#include "spectables.h"
#include "specdb.h"
#include "vol.h"

#include <fenv.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Lab engine swap state (file scope: the disc is open before the swap runs). */
static int engine_req_donor = -1;
static float engine_req_scale = 1.f;
static int engine_req_redline = 0;
static uint64_t engine_req_donor_key;
static char engine_req_donor_label[32];
static int engine_applied;

#define RAM_SIZE GT4_RAM_SIZE

/* the race's objects (as in the Arcade captures) */
#define COND 0x01cf8ed0u
#define RACE 0x01c3f620u
#define ENTRIES 0x00a47cb0u
#define WORLD 0x01ce6910u
#define PROFILE 0x01cf8cdcu    /* the player's driver profile */
#define AI_PROFILE 0x00622b60u /* the AI's, in the executable's data */
#define GHOST_PROFILE                                                                              \
    0x01e31000u              /* the Time Trial's second car's: a player's
                                     kind as the TT captures give it, in
                                     memory the setup does not otherwise use */
#define SETTINGS 0x00bcd010u /* race+0x70: the race's settings */
#define COURSE 0x00bcd180u
#define COURSE_DATA 0x00ccd600u /* course+4: the runway, the lines after it */
#define COURSE_END 0x01b00000u
/* Phantom opponents: a second conductor and its own objects, in guest RAM
   above the real conductor's tail (measured zero to cond+0x139130 in the
   32 MiB race captures, docs/vulcan4/MEASURED-TAIL-SITES.md). */
#define PHANTOM_COND 0x01d10000u
#define PHANTOM_RACE 0x01d21000u
#define PHANTOM_ENTRIES 0x01d22000u
#define PHANTOM_ENTRY_BASE 0x01d23000u
/* MOON_MAX_PHANTOMS entry records are 0x35e0 each: 94 of them end at
   0x01e5f8c0, so the world and scratch blocks sit above that, not at the
   old 0x1d40000/0x1e30000 (which overlapped slots past the eighth). */
#define PHANTOM_WORLD 0x01e60000u
#define PHANTOM_SCRATCH 0x01e70000u
#define PHANTOM_COND_SIZE 0x10144u
#define PHANTOM_WORLD_SIZE 0xf000u
#define PHANTOM_ENTRY_SIZE 0x35e0u
#define PHANTOM_RACE_SIZE 0x200u
_Static_assert(PHANTOM_ENTRY_BASE + (uint32_t)MOON_MAX_PHANTOMS * PHANTOM_ENTRY_SIZE <
                   PHANTOM_WORLD,
               "phantom entry records must not reach the phantom world block");
_Static_assert(PHANTOM_WORLD + PHANTOM_WORLD_SIZE <= PHANTOM_SCRATCH,
               "phantom world block must not reach the phantom scratch block");
_Static_assert(PHANTOM_SCRATCH + 0x10000u <= RAM_SIZE,
               "phantom scratch block must fit in guest RAM");

/* The guest's conductor layout is six cars deep: the car blocks at 0x6698
   end at 0xCA58, and a seventh block lands on the conductor's own course
   pointer, lines and per-car tables. So a field richer than six phantoms is
   spread over several unchanged six-car conductors ("shards") instead of
   widening the guest layout. Shard 0 keeps the historic addresses above;
   shards 1..3 sit in the free guest RAM between the phantom scratch block
   and PHYS_SCRATCH. Each shard block is cond + race + entries + world. */
#define PHANTOM_SHARD_CARS MOON_CONDUCTOR_CARS
#define PHANTOM_SHARDS 12
#define PHANTOM_CAPACITY (PHANTOM_SHARDS * PHANTOM_SHARD_CARS)
/* Shards 1..3 in the window below the physics scratch block. Shards 4..11
   sit above it: four independent race captures (race / optimized / wet /
   replay) show 0x1eeffe4 .. 0x2000000 zero to the top of RAM - 1.06 MB,
   eight more 128 KB blocks. Measured 2026-12-14, docs/R15-phantom-ceiling.md. */
#define PHANTOM_EXTRA_BASE 0x01e80000u
#define PHANTOM_TOP_BASE 0x01ef0000u
#define PHANTOM_SHARD_STRIDE 0x20000u
#define PHANTOM_SHARD_RACE_OFF 0x10200u
#define PHANTOM_SHARD_ENTRIES_OFF 0x10400u
#define PHANTOM_SHARD_WORLD_OFF 0x11000u
_Static_assert(PHANTOM_SHARD_WORLD_OFF + PHANTOM_WORLD_SIZE <= PHANTOM_SHARD_STRIDE,
               "phantom shard block must fit its stride");

#define RACE_VT 0x00679ce8u
#define TT_VT 0x00685890u        /* the Time Trial's session: DynamicsConductorFreeRun (003F54E0) */
#define TT_WORLD 0x00680140u     /* the Time Trial's world: RaceFreeRun (003B9A18) */
#define ARCADE_WORLD 0x0067bad8u /* RaceArcadeSingle's table (world+0x64) */
#define GT_WORLD 0x00684678u     /* func_003EDE50 +0x38 */
#define CHAMP_WORLD 0x00684bf0u  /* func_003EF498 +0x50 */
#define PROFILE_VT 0x00686618u

/* guest memory the rewritten code borrows: below where the game's stack
   would be */
#define GARAGE_SCRATCH 0x01e32000u
#define PHYS_SCRATCH 0x01ee0000u
#define INIT_SCRATCH 0x01eef900u
#define STEP_BUF 0x01eeffc0u
_Static_assert(PHANTOM_EXTRA_BASE + 3u * PHANTOM_SHARD_STRIDE <= PHYS_SCRATCH,
               "phantom shard blocks 1..3 must stay below the physics scratch block");
_Static_assert(PHANTOM_TOP_BASE + (PHANTOM_SHARDS - 4u) * PHANTOM_SHARD_STRIDE <= RAM_SIZE,
               "phantom shard blocks above the physics scratch must fit in guest RAM");

struct gt4_race_run {
    gt4_course_gadgets *objects;
    gt4_ram *ram;
    gt4_vol *vol;
    gt4_spec_tables *tables;
    gt4_specdb_src db;
    uint32_t cond;
    int cars;
    int field_size;   /* the requested field, official cars plus phantoms */
    int phantom_count;
    int phantom_laps_set;
    int phantom_rolling_hold;
    int phantom_rolling_start;
    int phantom_clock_cleared;
    int phantom_lap_base;
    int phantom_bad;
    int native_phantoms;
    int phantom_line, phantom_line2, phantom_line_points;
    int phantom_method, phantom_method_logged;
    float phantom_pace_min, phantom_pace_max, phantom_pace_sum;
    unsigned phantom_pace_samples, phantom_pace_violations;
    int phantom_pace_logged;
    float phantom_cap[MOON_MAX_PHANTOMS];
    float phantom_accel_peak, phantom_accel_prev_kmh;
    unsigned phantom_accel_peak_frame;
    float phantom_ground_max;
    int phantom_contact_logged[MOON_MAX_PHANTOMS];
    int course_grid_count;
    gt4_grid course_grid[64];
    char course[32];
    uint32_t phantom_cond, phantom_race, phantom_entries, phantom_world;
    gt4_race_entrant entrants[MOON_MAX_CARS];
    uint8_t class_order[MOON_MAX_CARS];
    int class_n, class_frozen;
    uint8_t finish_seen[MOON_MAX_CARS];
    uint32_t finish_time[MOON_MAX_CARS];
    int finish_serial[MOON_MAX_CARS];
    int finish_next;
    int elimination, elim_done, elim_last_lap, elim_serial;
    int player_failed, player_fail_lap, player_fail_running;
    uint32_t player_fail_time;
    int elim_field_size, elim_thunder;
    float elim_start_dist;
    int elim_cut_count, elim_last_count;
    char elim_last_names[3][96];
    int elim_card_kind, elim_card_place, elim_card_remaining;
    char elim_card_name[96];
    unsigned elim_card_frame;
    int eliminated[MOON_MAX_CARS];
    float elim_pos[MOON_MAX_CARS][3];
    float elim_refs[MOON_MAX_CARS][16];
    float elim_matrix[MOON_MAX_CARS][18];
    float elim_heading[MOON_MAX_CARS];
    float elim_dist[MOON_MAX_CARS];
    char elim_msg[128];
    unsigned elim_msg_frame;
    char entrant_name[MOON_MAX_CARS][96];
    uint32_t entrant_color[MOON_MAX_CARS];
    uint32_t phantom_entry[MOON_MAX_PHANTOMS], phantom_car[MOON_MAX_PHANTOMS];
    float phantom_travel0[MOON_MAX_PHANTOMS][4];
    struct {
        float dist, speed, heading, pos[3], lateral;
        int lap, finished;
        uint32_t finish_time, color;
        char name[96];
    } native[MOON_MAX_PHANTOMS];
    /* The parked start pose: position, four reference points, matrix,
       heading and course distance, restored while the officials count down. */
    float phantom_start[MOON_MAX_PHANTOMS][3];
    float phantom_refs[MOON_MAX_PHANTOMS][12];
    float phantom_matrix[MOON_MAX_PHANTOMS][18];
    float phantom_heading[MOON_MAX_PHANTOMS];
    float phantom_dist0[MOON_MAX_PHANTOMS];
    float phantom_prog0[MOON_MAX_PHANTOMS]; /* official-scale distance at spawn */
    float phantom_base_dist[MOON_MAX_PHANTOMS]; /* first real own-scale reading */
    float phantom_travelled[MOON_MAX_PHANTOMS]; /* metres since spawn (integrated) */
    int phantom_lap0[MOON_MAX_PHANTOMS];        /* the officials' lap at spawn */
    float phantom_dist_offset; /* official distance scale minus the phantom
                                  conductor's own course-distance origin */
    int phantom_offset_set;
    int phantom_lap_base_i[MOON_MAX_PHANTOMS]; /* per-phantom lap offset */
    int phantom_lap_base_set;
    int phantom_placed; /* the field's real poses exist; phantoms put down once */
    float phantom_last_dist[MOON_MAX_PHANTOMS];
    int phantom_last_lap[MOON_MAX_PHANTOMS];
    /* The rival bridge: the real car immediately ahead in the merged order
       and its speed, fed to the phantom AI's 0x51/0x43 read. */
    float phantom_rival_speed[MOON_MAX_PHANTOMS];
    int phantom_rival_gap_i[MOON_MAX_PHANTOMS];
    int phantom_rival_valid[MOON_MAX_PHANTOMS];
    int phantom_src[MOON_MAX_PHANTOMS];
    int phantom_line_copied;
    int phantom_refused; /* VANILLA + phantoms: the field was cut to officials */
    int legacy_recording;
    /* AI difficulty layer: 0 vanilla (no writes), 1..3 the scaled profile.
       ai_diff_base keeps each AI slot's vanilla values so a re-apply after
       a reset cannot compound the factors. */
    int ai_difficulty;
    int ai_hero_difficulty; /* --ai-lab-hero: car 0's own profile mode, 0 vanilla */
    int ai_all_difficulty;  /* --ai-lab-all: one profile mode for every car */
    int ai_all_active;      /* --ai-lab-all requested, including vanilla (0) */
    int ai_lab_drive;       /* --ai-lab: car 0 runs the officials' model, not the pad */
    /* --ai-lab: the race has no finish. The session's finish line is
       ignored, so the lap counter passes the course's configured count;
       the count is kept for the evidence log. */
    uint32_t ai_lab_orig_laps;
    int ai_lab_no_finish;
    int ai_diff_base_set[MOON_MAX_CARS];
    float ai_diff_base[MOON_MAX_CARS][5];
    /* R11: the last craft decision per merged id, so the phantom conductor's
       own step can honour it (an overtake must not be capped to the car
       ahead). Filled by gt4_race_run_ai_craft, read by phantom_bridge_update. */
    int8_t ai_last_decision[MOON_MAX_CARS];
    int ai_hero_profile_logged;
    unsigned frames;                /* display time since the start event, at 60 Hz */
    int aspec_points;               /* func_003C0FF8, computed after the entries start */
    float height[MOON_CONDUCTOR_CARS], travel0[MOON_CONDUCTOR_CARS][4]; /* at the start */
    /* The Time Trial's ghost (the world's objects at vt+0x240): the
       player's commands as the replay records them (func_003F59A0 ->
       00426C50), the lap being recorded and the best one, each the
       player's car at its lap's start and its commands from there */
    uint8_t *tape;
    size_t tape_n, tape_cap;
    struct ghost_lap {
        uint8_t car[GT4_GHOST_CAR];
        uint32_t rest;
        float frac;
        size_t from, to;
        int ok, saved;
    } rec, ghost;
    uint8_t *saved_tape; /* a saved best lap's commands (gt4_race_run_ghost_set) */
    uint32_t ghost_time; /* the ghost's lap (func_003F5580: 0x157529FF none) */
    size_t ghost_at;     /* the next command the ghost reads */
    int ghost_on;
    gt4_phys_pads outer; /* the caller's controller, around the ghost's */
};

static gt4_race_run *phantom_bridge_run;

/* The shards: one unchanged six-car conductor each. Shard 0 uses the fixed
   addresses; the rest are contiguous blocks in the free window above the
   phantom scratch block. */
static int phantom_shards_needed(int p)
{
    return p > 0 ? (p + PHANTOM_SHARD_CARS - 1) / PHANTOM_SHARD_CARS : 0;
}
static uint32_t phantom_shard_cond(int s)
{
    if (s == 0)
        return PHANTOM_COND;
    if (s <= 3)
        return PHANTOM_EXTRA_BASE + (uint32_t)(s - 1) * PHANTOM_SHARD_STRIDE;
    return PHANTOM_TOP_BASE + (uint32_t)(s - 4) * PHANTOM_SHARD_STRIDE;
}
static uint32_t phantom_shard_race(int s)
{
    return s == 0 ? PHANTOM_RACE : phantom_shard_cond(s) + PHANTOM_SHARD_RACE_OFF;
}
static uint32_t phantom_shard_entries(int s)
{
    return s == 0 ? PHANTOM_ENTRIES : phantom_shard_cond(s) + PHANTOM_SHARD_ENTRIES_OFF;
}
static uint32_t phantom_shard_world(int s)
{
    return s == 0 ? PHANTOM_WORLD : phantom_shard_cond(s) + PHANTOM_SHARD_WORLD_OFF;
}
static int is_phantom_cond(uint32_t c)
{
    for (int s = 0; s < PHANTOM_SHARDS; s++)
        if (c == phantom_shard_cond(s))
            return 1;
    return 0;
}

/* The rival bridge read from ai.c: the phantom conductor has no real car in
   its six slots, so the car-ahead speed comes from the merged order instead.
   The official conductor keeps the original per-slot read. */
static float phantom_sight_speed[MOON_MAX_PHANTOMS];
static float phantom_sight_sev[MOON_MAX_PHANTOMS]; /* 1 = right ahead on the line, 0 = far */
static int phantom_sight_valid[MOON_MAX_PHANTOMS];
static unsigned phantom_sight_frame;

/* R10b: "a car I have to deal with", not "any car inside a radius". The cap
   only applies to a slower phantom that is genuinely ahead in the official's
   path: a real headway at the official's own speed, split same/adjacent line
   from another line, and scaled down as the car gets farther or more lateral.
   A faster phantom, or one alongside with longitudinal overlap, is left
   alone (it may still feed the alongside/cover decision elsewhere). */
#define SIGHT_CAR_LEN 4.6f    /* bumper-to-bumper overlap: not "ahead" */
#define SIGHT_LANE 5.0f       /* two 2.5 m lanes: same or adjacent line */
#define SIGHT_HEADWAY_T 1.2f  /* seconds the official needs, at its speed */
#define SIGHT_CLOSE_BIAS 5.5555553f /* ai.c's close<3 subtraction (0x40b1c71b) */
#define SIGHT_MIN_SEV 0.08f    /* below this the cap is ~zero: do not inject */

static float native_course_length(uint32_t cond);

/* Signed lateral offset of a car from the line at the phantom's distance, in
   the same world frame ai_decision.c uses: x at car+0x104, z = -(+0x108),
   line points (world x, height, world z) at q[0]/q[2]. 1e9 = no geometry. */
static float sight_lateral(uint32_t lines, int line, float dist, float car_x, float car_z)
{
    float q0[3], q1[3], tx, tz, n;
    if (line < 0 || !gt4_line_course_point(lines, line, dist, q0) ||
        !gt4_line_course_point(lines, line, dist + 3.f, q1))
        return 1e9f;
    tx = q1[0] - q0[0];
    tz = q1[2] - q0[2];
    n = shz_sqrtf(tx * tx + tz * tz);
    if (n < 1e-4f)
        return 1e9f;
    return (car_x - q0[0]) * (-tz / n) + (car_z - q0[2]) * (tx / n);
}

/* Officials' eyes: the phantom conductor is separate, so inject the nearest
   phantom that is genuinely in the official's path into the official's own
   follow/target field (obj+0x51/0x44), the field gt4_ai_model reads. NCARS
   and the six-deep pair tables are not touched. */
void gt4_phantom_sight(uint32_t c)
{
    int pc, nc, trace;
    float len;
    gt4_race_run *r = phantom_bridge_run;
    if (getenv("MOON_PHANTOM_SIGHT_OFF"))
        return;
    if (is_phantom_cond(c))
        return;
    if (!r)
        return;
    pc = r->phantom_count;
    if (pc <= 0 || pc > MOON_MAX_PHANTOMS)
        return;
    nc = (int)GT4_U32(c + CONDUCTOR_FIELD_CAR_COUNT);
    if (nc <= 0 || nc > MOON_CONDUCTOR_CARS)
        return;
    len = native_course_length(c);
    phantom_sight_frame++;
    for (int j = 0; j < pc; j++) {
        uint32_t p = r->phantom_car[j];
        phantom_sight_speed[j] = p ? GT4_F32(p + CAR_SPEED) : 0.f;
        phantom_sight_valid[j] = p != 0;
    }
    trace = getenv("MOON_PHANTOM_SEE") != NULL && phantom_sight_frame % 60u == 0u;
    for (int i = 0; i < nc; i++) {
        uint32_t car = c + CONDUCTOR_FIELD_CARS_U + (uint32_t)i * CAR_SIZE;
        uint8_t *car_p = gt4_car_host(car);
        uint32_t obj = car + CAR_FIELD_DRIVER_MODEL;
        int prev = (int8_t)GT4_U8(obj + 0x51);
        float prog = GT4C_F32(car_p, CAR_FIELD_COURSE_DISTANCE);
        float ov = GT4C_F32(car_p, CAR_SPEED);
        float ox = GT4C_F32(car_p, CAR_POSITION);
        float oz = -GT4C_F32(car_p, (CAR_POSITION + 4));
        int oline = (int8_t)GT4C_U8(car_p, (CAR_FIELD_DRIVER_MODEL + 0x1c));
        float max_gap = ov * SIGHT_HEADWAY_T + SIGHT_CAR_LEN;
        int best = -1;
        float best_sev = 0.f, best_gap = 0.f, best_lat = 0.f;
        for (int j = 0; j < pc; j++) {
            uint32_t p = r->phantom_car[j];
            float pv = phantom_sight_speed[j];
            if (!p)
                continue;
            float pd = GT4_F32(p + CAR_FIELD_COURSE_DISTANCE);
            float px = GT4_F32(p + CAR_POSITION);
            float pz = -GT4_F32(p + CAR_POSITION + 4);
            int pline = (int8_t)GT4_U8(p + CAR_FIELD_DRIVER_MODEL + 0x1c);
            float gap = pd - prog, lo, lp, lat, sg, sl, sev;
            if (gap <= 0.f && len > 1.f && -gap < len * 0.5f)
                gap += len; /* just across the start/finish line */
            if (gap <= SIGHT_CAR_LEN || gap > max_gap)
                continue; /* alongside (overlap) or beyond the headway */
            if (pv >= ov - 0.2f)
                continue; /* a faster (or equal) phantom never caps */
            lo = sight_lateral(c + CONDUCTOR_FIELD_LINES_U, oline >= 0 ? oline : pline, pd, ox, oz);
            lp = sight_lateral(c + CONDUCTOR_FIELD_LINES_U, oline >= 0 ? oline : pline, pd, px, pz);
            if (lo > 1e8f || lp > 1e8f)
                continue; /* no line geometry: never guess a cap */
            lat = shz_fabsf(lp - lo);
            if (lat > SIGHT_LANE)
                continue; /* another line: not in this official's path */
            sg = (max_gap - gap) / (max_gap - SIGHT_CAR_LEN);
            sl = 1.f - lat / SIGHT_LANE;
            sg = sg < 0.f ? 0.f : (sg > 1.f ? 1.f : sg);
            sl = sl < 0.f ? 0.f : (sl > 1.f ? 1.f : sl);
            sev = sg * sl;
            if (sev > best_sev && sev >= SIGHT_MIN_SEV) {
                best_sev = sev;
                best = j;
                best_gap = gap;
                best_lat = lat;
            }
        }
        if (best >= 0) {
            GT4_U8(obj + 0x51) = (uint8_t)(8 + best);
            GT4_F32(obj + 0x44) = 1.0f;
            phantom_sight_sev[best] = best_sev;
            if (trace)
                fprintf(stderr, "see: car=%d kind=phantom id=%d gap=%.1f lat=%.2f sev=%.2f\n",
                        i, best, (double)best_gap, (double)best_lat, (double)best_sev);
        } else if (prev >= 8 && prev < 8 + MOON_MAX_PHANTOMS) {
            /* The last frame's phantom is no longer in the path (faster now,
               another line, or beside): drop the cap so a stale rival cannot
               keep dragging the official. */
            GT4_U8(obj + 0x51) = 0xff;
            GT4_F32(obj + 0x44) = 0.f;
        }
    }
}

float gt4_phantom_rival_speed(uint32_t session, int rival, uint32_t car)
{
    uint8_t *car_p = gt4_car_host(car);
    if (!is_phantom_cond(session) && rival >= 8 && rival < 8 + MOON_MAX_PHANTOMS &&
        phantom_sight_valid[rival - 8]) {
        float pv = phantom_sight_speed[rival - 8];
        float ov = GT4C_F32(car_p, CAR_SPEED);
        float sev = phantom_sight_sev[rival - 8];
        float blend;
        if (sev < 0.f)
            sev = 0.f;
        else if (sev > 1.f)
            sev = 1.f;
        /* ai.c subtracts SIGHT_CLOSE_BIAS for the close<3 branch below, so
           add it back: the returned speed yields exactly the scaled cap
           (phantom speed when dead ahead, the official's own when far). */
        blend = pv + (1.f - sev) * (ov - pv) + SIGHT_CLOSE_BIAS;
        GT4C_U8(car_p, (CAR_FIELD_DRIVER_MODEL + 0x43)) = 2;
        return blend;
    }
    if (is_phantom_cond(session) && phantom_bridge_run) {
        gt4_race_run *r = phantom_bridge_run;
        for (int j = 0; j < r->phantom_count; j++) {
            if (r->phantom_car[j] != car)
                continue;
            if (!r->phantom_rival_valid[j])
                break;
            {
                int gap = r->phantom_rival_gap_i[j];
                int close = gap <= 3 ? 1 : 0;
                GT4C_U8(car_p, (CAR_FIELD_DRIVER_MODEL + 0x43)) = (uint8_t)close;
            }
            return r->phantom_rival_speed[j];
        }
    }
    return GT4_F32(session + 0x6698u + (uint32_t)(int32_t)rival * CAR_SIZE + 0x640);
}

static const uint32_t entry_at[MOON_CONDUCTOR_CARS] = {
    0x01bd7710u, 0x01bdacf0u, 0x01cd9190u, 0x01cdc770u, 0x01cdfd50u, 0x01ce3330u};

static void w32(uint32_t a, uint32_t v)
{
    GT4_U32(a) = v;
}
static uint32_t le32(const uint8_t *p)
{
    uint32_t v;
    memcpy(&v, p, 4);
    return v;
}

/* Nothing is left to the original: a call there is a bug, reported once */
static uint32_t missing;
static float no_original(uint32_t addr, uint32_t a0, uint32_t a1, float f12, float f13)
{
    (void)a0;
    (void)a1;
    (void)f12;
    (void)f13;
    /* 0035AF10 +0..4: jr ra / daddu v0,zero,zero. This virtual query
       is reached by endurance; it has no memory writes or solver work. */
    if (addr == 0x0035af10u) {
        gt4_orig_v0 = 0;
        return 0;
    }
    /* 0038B980 +0..c: return the word at this+0xE408. Pit-entry
       virtual query; preserve the existing session value. */
    if (addr == 0x0038b980u) {
        gt4_orig_v0 = GT4_U32(a0 + 0xe408u);
        return 0;
    }
    if (!missing)
        fprintf(stderr, "race: original function 0x%08x called\n", addr);
    missing = addr;
    return 0;
}

/* The objects the setup reads (40 words found on a capture) */
static void make_race(int cars, int laps, int time_trial)
{
    w32(0x006244e8u, 1);                        /* the display units */
    w32(0x00874d50u, 0xba8350bdu);              /* the random generator's state */
    w32(0x00a46a94u, 0x00687ff0u);              /* the controller's object: its table */
    w32(RACE, (uint32_t)(laps > 0 ? laps : 2)); /* the laps (session +0x128, func_003577F0) */
    w32(RACE + 0x60, ENTRIES);
    w32(RACE + 0x70, SETTINGS);
    w32(RACE + 0x78, 0x0000000au); /* the COURSE row's key */
    w32(RACE + 0x80, COURSE);
    w32(RACE + 0x84, WORLD);
    w32(WORLD + 0x64, ARCADE_WORLD);
    w32(WORLD + 0x70, COND);
    w32(WORLD + 0xd68, 1); /* Arcade Single Race (capture ar_02) */
    w32(COURSE + 0x04, COURSE_DATA);
    /* no layout variant (cond+0xF839 -1 in every capture: Arcade, Time
       Trial, Nurburgring): the race's start (func_00395220) then keeps the
       course on the runway's own grid and timing points (course+0xB0 -1),
       the sections the display's T1, T2... come from */
    GT4_U8(COND + 0xf839u) = 0xff;
    GT4_U8(SETTINGS + 0x40) = 2; /* ten seconds (func_003C0208, kind + 1) */
    w32(ENTRIES + 0x00, (uint32_t)cars);
    w32(ENTRIES + 0x08, ENTRIES + 0x24);
    for (int i = 0; i < cars; i++) {
        w32(ENTRIES + 0x24 + (uint32_t)i * 4, entry_at[i]);
        w32(entry_at[i] + 0x343c, i ? (time_trial ? GHOST_PROFILE : AI_PROFILE) : PROFILE);
        /* the grid slot; the Time Trial's two cars both 0 (a_parado, nur_02) */
        w32(entry_at[i] + 0x3444, time_trial ? 0u : (uint32_t)(i ? i - 1 : cars - 1));
        w32(entry_at[i] + 0x347c, 1);
    }
    w32(PROFILE + 0xd0, PROFILE_VT);
    w32(PROFILE + 0x1cc, 1); /* the car is not held at the start */
    w32(AI_PROFILE + 0xd0, PROFILE_VT);
    if (time_trial) {
        w32(GHOST_PROFILE + 0xd0, PROFILE_VT);
        w32(GHOST_PROFILE + 0x1cc, 1);
    }
    w32(COND, RACE);
    w32(COND + CONDUCTOR_FIELD_SESSION_VTABLE, RACE_VT);
    w32(COND + CONDUCTOR_FIELD_CONTACT_PENALTY_LIMIT, 0x50);
    w32(COND + CONDUCTOR_FIELD_CAR_COUNT, (uint32_t)cars);
}

static void arcade_tyres(uint32_t gar, uint32_t car, int level, const gt4_specdb_src *db);

static float native_course_length(uint32_t cond)
{
    uint32_t race = GT4_U32(cond), course = GT4_U32(race + 0x80), data = GT4_U32(course + 4),
             runway = GT4_U32(data + 0xdc);
    return GT4_F32(runway + 0x14);
}

/* The phantom field: a second conductor in free guest RAM, with its own
   car blocks, states and per-player tail. The official conductor is copied
   once, then its car slots are replaced by phantom cars. It is stepped by
   the same gt4_step path; it never touches the official conductor. */
/* The officials' conductor's own "race over": the official leader has
   really finished, i.e. CAR_BLOCK_FINISH_DRIVE_STARTED (set by
   session.c:1105 race_finish_line through gt4_car_finish_drive,
   ai.c:2641) or its finish flag. No lap arithmetic. `last_lap` is the
   leader's lap word when it finished (3 on a "3-lap" race in this data). */
static int phantom_race_state(const gt4_race_run *r, int *last_lap)
{
    uint32_t o = GT4_U32(r->cond + CONDUCTOR_FIELD_POSITION_ORDER_U);
    uint32_t lead;
    if (o >= (uint32_t)r->cars)
        return 0;
    lead = r->cond + CONDUCTOR_FIELD_CARS_U + o * CAR_SIZE;
    if (!GT4_U8(lead + CAR_POSITION + CAR_BLOCK_FINISH_DRIVE_STARTED) &&
        !GT4_U8(lead + CAR_5B6))
        return 0;
    if (last_lap)
        *last_lap = (int)(int16_t)GT4_U16(lead + CAR_POSITION + CAR_BLOCK_LAP_COUNT);
    return 1;
}

static void make_phantoms(gt4_race_run *r, const gt4_race_desc *d)
{
    int p = r->phantom_count, official = d->cars;
    if (p < 1 || p > MOON_MAX_PHANTOMS)
        return;
    int phantom_gap = 0;
    int rolling = GT4_U8(COND + CONDUCTOR_FIELD_CLOCK_STOPPED_U) != 0;
    r->phantom_rolling_start = rolling;
    fprintf(stderr, "race: field_size=%d official=%d phantoms=%d\n", r->field_size, official, p);
    fprintf(stderr, "race start: rolling=%d start_speed=%d start_distance=%d\n",
            rolling,
            (int)GT4_U8(COND + CONDUCTOR_FIELD_START_SPEED_U),
            (int)(int16_t)GT4_U16(COND + CONDUCTOR_FIELD_START_DISTANCE_U));
    if (p > 0 && getenv("MOON_PHANTOM_NATIVE")) {
        /* A/B fallback: native kinematics, not the guest conductor. */
        r->native_phantoms = 1;
        int last = official - 1;
        uint32_t ref = COND + CONDUCTOR_FIELD_CARS_U + (uint32_t)last * CAR_SIZE;
        uint32_t player_ref = COND + CONDUCTOR_FIELD_CARS_U;
        float len = native_course_length(COND);
        float d0 = GT4_F32(ref + CAR_FIELD_COURSE_DISTANCE);
        float player_dist = GT4_F32(player_ref + CAR_FIELD_COURSE_DISTANCE);
        int lap0 = (int16_t)GT4_U16(ref + CAR_POSITION + CAR_BLOCK_LAP_COUNT);
        float min_gap = 1e9f, max_lat = 0.f, first_dist = 0.f, last_dist = 0.f;
        float prev = player_dist;
        for (int i = 0; i < p; i++) {
            /* The course's own grid slots the officials do not occupy. A
               phantom behind the player, two wide, 7 m or more apart. */
            int slot = official + i < r->course_grid_count ? official + i : -1;
            int col = slot >= 0 ? slot % 2 : i % 2;
            float dist_i = player_dist - 7.f - (float)i * 7.f;
            if (len > 1.f)
                while (dist_i < 0.f)
                    dist_i += len;
            float lateral = col ? 1.8f : -1.8f;
            r->native[i].dist = dist_i;
            r->native[i].lap = lap0;
            r->native[i].speed = 0;
            r->native[i].lateral = lateral;
            snprintf(r->native[i].name, sizeof r->native[i].name, "%s", d->phantom_label[i]);
            r->native[i].color = (uint32_t)d->phantom_color[i];
            r->native[i].finished = 0;
            r->native[i].finish_time = 0;
            if (i == 0)
                first_dist = dist_i;
            last_dist = dist_i;
            float gap = prev - dist_i;
            if (gap < 0.f)
                gap += len;
            if (gap < min_gap)
                min_gap = gap;
            if (shz_fabsf(lateral) > max_lat)
                max_lat = shz_fabsf(lateral);
            prev = dist_i;
        }
        fprintf(stderr,
                "phantom grid: course=%s slots=%d player_dist=%.1f first=%.1f last=%.1f "
                "min_gap=%.1f max_lat=%.1f\n",
                r->course, r->course_grid_count, player_dist, first_dist, last_dist, min_gap,
                max_lat);
        return;
    }
    if (p > PHANTOM_CAPACITY) {
        fprintf(stderr,
                "race: %d phantoms requested, this build runs %d (%d six-car conductors); "
                "field refused\n",
                p, PHANTOM_CAPACITY, PHANTOM_SHARDS);
        r->phantom_bad = 1;
        return;
    }
    int shards = phantom_shards_needed(p);
    r->phantom_cond = phantom_shard_cond(0);
    r->phantom_race = phantom_shard_race(0);
    r->phantom_entries = phantom_shard_entries(0);
    r->phantom_world = phantom_shard_world(0);

    gt4_mem_set(PHANTOM_ENTRY_BASE, 0, (size_t)p * PHANTOM_ENTRY_SIZE);
    gt4_mem_set(PHANTOM_SCRATCH, 0, 0x1000);

    /* R10 measurement knob (default: the disc's own grid gap). Spacing the
       phantom field further apart was measured and did not help; keep the
       disc's placement unless MOON_R10_GAP asks for an A/B. */
    {
        const char *g = getenv("MOON_R10_GAP");
        if (g && *g) {
            unsigned gap = (unsigned)atoi(g);
            if (gap < 5u)
                gap = 5u;
            if (gap > 200u)
                gap = 200u;
            phantom_gap = (int)gap;
            fprintf(stderr, "phantom grid: gap=%u m (MOON_R10_GAP)\n", gap);
        }
    }

    for (int s = 0; s < shards; s++) {
        int first = s * PHANTOM_SHARD_CARS;
        int n = p - first;
        uint32_t cond = phantom_shard_cond(s), race = phantom_shard_race(s),
                 entries = phantom_shard_entries(s), world = phantom_shard_world(s);
        if (n > PHANTOM_SHARD_CARS)
            n = PHANTOM_SHARD_CARS;
        gt4_ram_map(gt4_phys_ram, cond, PHANTOM_COND_SIZE); /* its cars: walked by pointer */
        gt4_mem_set(cond, 0, PHANTOM_COND_SIZE);
        gt4_mem_set(race, 0, PHANTOM_RACE_SIZE);
        gt4_mem_set(entries, 0, 0x100);
        gt4_mem_set(world, 0, PHANTOM_WORLD_SIZE);

        gt4_mem_copy(cond, COND, PHANTOM_COND_SIZE);
        w32(cond, race);
        w32(cond + CONDUCTOR_FIELD_CAR_COUNT, (uint32_t)n);
        for (int i = 0; i < MOON_CONDUCTOR_CARS; i++)
            w32(cond + CONDUCTOR_FIELD_POSITION_ORDER + (uint32_t)i * 4, (uint32_t)i);
        /* the phantom cars are the only live ones in this conductor */
        gt4_mem_set(cond + 0x98, 0, 0x6698 - 0x98);
        gt4_mem_set(cond + CONDUCTOR_FIELD_CARS_U, 0, 0xCA58 - 0x6698);
        gt4_mem_set(cond + 0xCA58, 0, 0xCBD8 - 0xCA58);
        gt4_mem_set(cond + 0xCC14, 0, 0xDA50 - 0xCC14);
        gt4_mem_set(cond + 0xF8F8, 0, 0x30);
        gt4_mem_set(cond + 0xCBFC, 0, 6 * 4);
        gt4_mem_set(cond + 0x10024, 0, 6 * 4);

        gt4_mem_copy(race, RACE, PHANTOM_RACE_SIZE);
        w32(race + 0x60, entries);
        w32(race + 0x84, world);
        gt4_mem_copy(world, WORLD, PHANTOM_WORLD_SIZE);
        w32(world + 0x70, cond);

        w32(entries, (uint32_t)n);
        w32(entries + 8, entries + 0x24);
        for (int i = 0; i < n; i++)
            w32(entries + 0x24 + (uint32_t)i * 4,
                PHANTOM_ENTRY_BASE + (uint32_t)(first + i) * PHANTOM_ENTRY_SIZE);

        if (rolling) {
            /* The conductor was copied from COND, so its per-car start tables
               hold the officials' starts. session methods 0x118/0x120 return
               those and race_start_at stops before the grid formula. Clear
               them so 0xF0 lays the phantoms out from CAR_COUNT and slots. */
            gt4_mem_set(cond + CONDUCTOR_FIELD_UNK_F866_U, 0, 6);
            gt4_mem_set(cond + CONDUCTOR_FIELD_UNK_F86C_U, 0, 12);
        }
        if (phantom_gap > 0)
            GT4_U8(cond + CONDUCTOR_FIELD_START_GAP_U) = (uint8_t)phantom_gap;
    }

    uint8_t phantom_course_row[22];
    int phantom_tire_type = r->db.row(r->db.ctx, 0x22, GT4_U32(SETTINGS + 0xa0), 0,
                                      phantom_course_row, sizeof phantom_course_row) ==
                                    sizeof phantom_course_row
                                ? phantom_course_row[0x10]
                                : -1;

    /* The course publishes only its own grid slots (6 here). Continue the
       last two slots to author slots 6..11 and point the course's grid
       pointer at the extended table, so the guest's own grid placement
       (gt4_car_init kind 0) puts the phantoms behind the field. Entries
       0..n-1 are byte-identical. */
    {
        uint32_t rw = GT4_U32(GT4_U32(COURSE + 4) + 0xdc);
        int32_t v = (int32_t)GT4_U32(COURSE + 0xb0);
        uint32_t ptrloc =
            v < 0 ? rw + 0x5c : GT4_U32(rw + 0x9c) + (uint32_t)v * 32 + 0x18;
        uint32_t list = GT4_U32(ptrloc);
        int n = r->course_grid_count, want = official + p;
        {
            uint32_t e = list + 5u * 16u, oc = COND + CONDUCTOR_FIELD_CARS_U;
            fprintf(stderr, "grid entry: slot=5 w0=%.3f w1=%.3f w2=%.3f w3=%.3f\n",
                    GT4_F32(e), GT4_F32(e + 4), GT4_F32(e + 8), GT4_F32(e + 0xc));
            fprintf(stderr, "car 0 pos=%.3f %.3f %.3f\n", GT4_F32(oc + CAR_POSITION),
                    GT4_F32(oc + CAR_POSITION + 4), GT4_F32(oc + CAR_POSITION + 8));
            float clen = native_course_length(COND), best = 1e30f, bt = 0;
            float bq[3] = {0, 0, 0};
            for (float t = 0.f; t < clen; t += 2.f) {
                float q[3];
                if (!gt4_line_course_point(COND + CONDUCTOR_FIELD_LINES_U, 6, t, q))
                    continue;
                float dx = q[0] - GT4_F32(e), dy = q[1] + GT4_F32(e + 8);
                float d2 = dx * dx + dy * dy;
                if (d2 < best) {
                    best = d2;
                    bt = t;
                    bq[0] = q[0];
                    bq[1] = q[1];
                    bq[2] = q[2];
                }
            }
            fprintf(stderr, "line6 nearest slot5: t=%.1f x=%.3f y=%.3f z=%.3f d=%.2f\n", bt, bq[0],
                    bq[1], bq[2], shz_sqrtf(best));
        }
        if (!list || n < 2 || n > 64 || want < 2 || want > 128 || want * 16 > 0x800) {
            fprintf(stderr,
                    "phantom grid table: refused slots=%d want=%d list=%08x (v=%d)\n", n, want,
                    list, v);
        } else if (n < want) {
            uint32_t dst = PHANTOM_SCRATCH + 0x900;
            float clen = native_course_length(COND);
            float base = -1.f, base_q[3] = {0, 0, 0};
            float prev = -1.f, prev_q[3] = {0, 0, 0};
            gt4_mem_copy(dst, list, (size_t)n * 16);
            /* The line-6 parameter nearest the last grid slot, and the one
               nearest the slot before it: their world gap is the pitch. */
            for (int s = 0; s < 2; s++) {
                uint32_t e = list + (uint32_t)(n - 1 - s) * 16;
                float w0 = GT4_F32(e), w2 = GT4_F32(e + 8), best = 1e30f, bt = 0;
                float bq[3] = {0, 0, 0};
                for (float t = 0.f; t < clen; t += 2.f) {
                    float q[3];
                    if (!gt4_line_course_point(COND + CONDUCTOR_FIELD_LINES_U, 6, t, q))
                        continue;
                    float dx = q[0] - w0, dy = q[1] + w2;
                    float d2 = dx * dx + dy * dy;
                    if (d2 < best) {
                        best = d2;
                        bt = t;
                        bq[0] = q[0];
                        bq[1] = q[1];
                        bq[2] = q[2];
                    }
                }
                if (s == 0) {
                    base = bt;
                    base_q[0] = bq[0];
                    base_q[1] = bq[1];
                    base_q[2] = bq[2];
                } else {
                    prev = bt;
                    prev_q[0] = bq[0];
                    prev_q[1] = bq[1];
                    prev_q[2] = bq[2];
                }
            }
            float pitch = 8.f;
            if (base >= 0.f && prev >= 0.f) {
                float dx = base_q[0] - prev_q[0], dy = base_q[1] - prev_q[1];
                pitch = shz_sqrtf(dx * dx + dy * dy);
                if (!(pitch >= 5.f && pitch <= 12.f))
                    pitch = 8.f;
            }
            if (base < 0.f)
                base = 0.f;
            /* Entry mapping (measured): w0 = world x, w1 = line ground
               height, w2 = render z, w3 = heading - pi (grid_heading adds
               pi). Author the missing slots along line 6. */
            for (int i = 0; i < want - n; i++) {
                float t = base - pitch * (float)(i + 1);
                if (clen > 1.f) {
                    while (t < 0.f)
                        t += clen;
                    while (t >= clen)
                        t -= clen;
                }
                float q0[3], q1[3];
                if (!gt4_line_course_point(COND + CONDUCTOR_FIELD_LINES_U, 6, t, q0) ||
                    !gt4_line_course_point(COND + CONDUCTOR_FIELD_LINES_U, 6, t + 3.f, q1)) {
                    fprintf(stderr, "phantom grid table: line 6 missing at t=%.1f\n", t);
                    break;
                }
                uint32_t e = dst + (uint32_t)(n + i) * 16;
                GT4_F32(e) = q0[0];
                GT4_F32(e + 4) = q0[2];
                GT4_F32(e + 8) = -q0[1];
                GT4_F32(e + 0xc) = shz_atan2f(q0[0] - q1[0], q1[1] - q0[1]) - 3.14159265f;
                fprintf(stderr,
                        "phantom grid slot: %d x=%.2f h=%.2f z=%.2f hdg=%.3f\n", n + i, q0[0],
                        q0[2], -q0[1], GT4_F32(e + 0xc));
            }
            w32(ptrloc, dst);
            fprintf(stderr,
                    "phantom grid table: slots=%d -> %d at %08x (v=%d) pitch=%.2f base=%.1f\n", n,
                    want, dst, v, pitch, base);
        }
    }
    for (int i = 0; i < p; i++) {
        int shard = i / PHANTOM_SHARD_CARS, local = i % PHANTOM_SHARD_CARS;
        uint32_t pcond = phantom_shard_cond(shard), prace = phantom_shard_race(shard);
        int src = official > 1 ? 1 + i % (official - 1) : 0;
        /* If this phantom shares an official's car, clone that official:
           its entry, its params and the line it actually drives. */
        if (d->phantom_car[i]) {
            for (int k = 1; k < official; k++)
                if (d->car[k] == d->phantom_car[i]) {
                    src = k;
                    break;
                }
        }
        uint32_t entry = PHANTOM_ENTRY_BASE + (uint32_t)i * PHANTOM_ENTRY_SIZE,
                 car = pcond + CONDUCTOR_FIELD_CARS_U + (uint32_t)local * CAR_SIZE;
        gt4_mem_copy(entry, entry_at[src], PHANTOM_ENTRY_SIZE);
        w32(entry + 0x3444, (uint32_t)(official + i)); /* the game's own slot */
        w32(entry + 0x343c, AI_PROFILE);
        w32(entry + 0x347c, 1);
        r->phantom_entry[i] = entry;
        r->phantom_car[i] = car;
        r->phantom_src[i] = src;
        if (d->phantom_car[i] && !getenv("MOON_PHANTOM_KEEP_OFFICIAL_CAR")) {
            if (!gt4_garage_new(entry + 0x20, d->phantom_car[i], &r->db, GARAGE_SCRATCH))
                r->phantom_bad = 1;
            GT4_U8(entry + 0x38) = (uint8_t)d->phantom_color[i];
            gt4_garage_world_tyres(entry + 0x20, phantom_tire_type, &r->db);
            if (d->tire > 0)
                arcade_tyres(entry + 0x20, d->phantom_car[i], d->tire - 1, &r->db);
        }
        gt4_race_init_extra_car(pcond, prace, (uint32_t)local, entry, car, &r->db,
                                PHANTOM_SCRATCH);
        if (rolling) {
            /* Read-only second 0xF0: the start this init actually used. */
            uint32_t k = PHANTOM_SCRATCH + 0x800, d = PHANTOM_SCRATCH + 0x804,
                     v = PHANTOM_SCRATCH + 0x808;
            GT4_U32(k) = GT4_U32(d) = GT4_U32(v) = 0;
            gt4_session(pcond, 0xf0, (uint32_t)local, k, d, v, 0, NULL);
            fprintf(stderr, "phantom start: i=%d slot=%d kind=%u dist=%d speed=%u\n", i,
                    (int)GT4_U32(entry + 0x3444), GT4_U32(k), (int32_t)GT4_U32(d), GT4_U32(v));
        }
        /* The shadow's grid slot is not its source entry's, so init_car can
           start the phantom a lap down. The whole field starts on the same
           lap; copy the official field's count before the first step. */
        GT4_U16(car + CAR_POSITION + CAR_BLOCK_LAP_COUNT) =
            GT4_U16(COND + CONDUCTOR_FIELD_CARS_U + CAR_POSITION + CAR_BLOCK_LAP_COUNT);
        GT4_U8(car + CAR_VIBRATION_ON) = 0;
        GT4_U8(car + CAR_56A) = 2;
        GT4_U8(car + CAR_56B) = 0;
        {
            uint32_t obj = car + CAR_FIELD_DRIVER_MODEL;
            /* The entry was cloned from official `src`; give the phantom the
               line/section/state/flags that official actually drives. Line 6
               is the grid placement line, not the racing line. */
            uint32_t ocar = COND + CONDUCTOR_FIELD_CARS_U + (uint32_t)src * CAR_SIZE;
            uint32_t oobj = ocar + CAR_FIELD_DRIVER_MODEL;
            GT4_U32(obj + 0xe4) = pcond;
            GT4_U32(obj + 0xe8) = car;
            GT4_U32(obj + 0xec) = pcond + CONDUCTOR_FIELD_LINES_U;
            GT4_U8(obj + 0x1c) = GT4_U8(oobj + 0x1c);
            GT4_U8(obj + 0x1d) = GT4_U8(oobj + 0x1d);
            GT4_U8(obj + 0x1e) = GT4_U8(oobj + 0x1e);
            GT4_U8(obj + 0x1f) = GT4_U8(oobj + 0x1f);
            fprintf(stderr, "phantom line: i=%d src=%d line=%u sec=%u state=%u flags=%u\n", i,
                    src, GT4_U8(obj + 0x1c), GT4_U8(obj + 0x1d), GT4_U8(obj + 0x1e),
                    GT4_U8(obj + 0x1f));
        }
        /* The merged classification needs the same official-scale base the
           hand placement used: the field's start distance, stepped back one
           gap per phantom. */
        {
            float pd = GT4_F32(COND + CONDUCTOR_FIELD_CARS_U + CAR_FIELD_COURSE_DISTANCE);
            int gap = phantom_gap > 0 ? phantom_gap : GT4_U8(COND + CONDUCTOR_FIELD_START_GAP_U);
            if (gap <= 0)
                gap = 20;
            r->phantom_prog0[i] = pd - (float)gap * (float)(i + 1);
            r->phantom_lap0[i] =
                (int16_t)GT4_U16(COND + CONDUCTOR_FIELD_CARS_U + CAR_POSITION +
                                 CAR_BLOCK_LAP_COUNT);
            r->phantom_travelled[i] = 0;
        }
        for (int k = 0; k < 3; k++)
            r->phantom_start[i][k] = GT4_F32(car + CAR_POSITION + (uint32_t)k * 4);
        for (int k = 0; k < 3; k++) {
            r->phantom_refs[i][k] = GT4_F32(car + CAR_REF_A + (uint32_t)k * 4);
            r->phantom_refs[i][3 + k] = GT4_F32(car + CAR_REF_B + (uint32_t)k * 4);
            r->phantom_refs[i][6 + k] = GT4_F32(car + CAR_REF_A_PREV + (uint32_t)k * 4);
            r->phantom_refs[i][9 + k] = GT4_F32(car + CAR_REF_B_PREV + (uint32_t)k * 4);
        }
        for (int k = 0; k < 18; k++)
            r->phantom_matrix[i][k] = GT4_F32(car + CAR_MATRIX + (uint32_t)k * 4);
        r->phantom_heading[i] = GT4_F32(car + CAR_BLOCK_HEADING);
        r->phantom_dist0[i] = GT4_F32(car + CAR_FIELD_COURSE_DISTANCE);
        r->phantom_last_dist[i] = r->phantom_dist0[i];
        r->phantom_last_lap[i] = (int16_t)GT4_U16(car + CAR_POSITION + CAR_BLOCK_LAP_COUNT);
        {
            float ground = 0;
            for (int k = 0; k < 4; k++) {
                uint32_t w = gt4_car_wheel(car, k);
                uint8_t *w_p = (uint8_t *)gt4_ptr(w);
                ground += GT4C_F32(w_p, WHEEL_8C);
                r->phantom_travel0[i][k] = GT4C_F32(w_p, WHEEL_TRAVEL);
            }
            (void)ground;
        }
    }
    /* Sight and the rival bridge read the phantom cars through this run
       before the first frame's bridge update. */
    phantom_bridge_run = r;
}

/* The Arcade's tyres: the car's parts of that compound level (its parts
   list, CARS/<car>: FRONTTIRE 0x19 and REARTIRE 0x1A) into its garage
   entry's front and rear tyre (+0x60, +0x68), as the two Arcade captures'
   entries have them (level = the driving options' tyre index) */
static void arcade_tyres(uint32_t gar, uint32_t car, int level, const gt4_specdb_src *db)
{
    size_t size = 0;
    uint8_t *parts = db->car_parts ? db->car_parts(db->ctx, car, &size) : NULL;
    int32_t n;
    if (!parts || size < 8) {
        free(parts);
        return;
    }
    memcpy(&n, parts, 4);
    for (uint32_t table = 0x19; table <= 0x1a; table++)
        for (int32_t i = 0; i < n && 8 + (size_t)i * 16 + 16 <= size; i++) {
            const uint8_t *e = parts + 8 + (size_t)i * 16;
            uint32_t t;
            memcpy(&t, e + 4, 4);
            if (t != table || e[8] != level)
                continue;
            gt4_mem_put(gar + (table == 0x19 ? 0x60 : 0x68), e, 8);
            break;
        }
    free(parts);
}

/* The course's runway (at its own offset in the course file, as the game
   has it) and the .ad file's blocks after it */
static int load_course(gt4_race_run *run, gt4_vol *vol, const char *name, char *msg, size_t len)
{
    char path[64];
    size_t n = 0, an = 0;
    uint8_t *crs, *adf;
    gt4_course co;
    uint32_t size, rw, ad;
    crs = gt4_vol_read_course(vol, name, &n);
    snprintf(path, sizeof path, "/crs/%s.ad", name);
    adf = gt4_vol_read(vol, path, &an);
    if (!crs || !adf || an < 24 || !gt4_course_open(&co, crs, n)) {
        snprintf(msg, len, "cannot read course %s", name);
        free(crs);
        free(adf);
        return 0;
    }
    size = le32(crs + co.runway + 8);
    rw = COURSE_DATA + (uint32_t)co.runway;
    ad = (rw + size + 15u) & ~15u;
    if (size > n - co.runway || an > 0x40000u || ad + an > COURSE_END) {
        snprintf(msg, len, "course %s too big", name);
        free(crs);
        free(adf);
        return 0;
    }
    /* runway and .ad blocks as one block: the course code walks them by pointer */
    gt4_ram_map(gt4_phys_ram, rw, ad + (uint32_t)an - rw);
    gt4_ram_write(gt4_phys_ram, rw, crs + co.runway, size);
    gt4_runway_relocate(rw);
    w32(COURSE_DATA + 0xdc, rw);
    gt4_ram_write(gt4_phys_ram, ad, adf, an);
    for (uint32_t k = 0; k < 5; k++) {
        uint32_t off = le32(adf + 4 + k * 4);
        w32(COURSE + 0x9c + k * 4, off ? ad + off : 0);
    }
    run->course_grid_count = co.grid_count < 64 ? co.grid_count : 64;
    for (int i = 0; i < run->course_grid_count; i++)
        run->course_grid[i] = gt4_course_grid(&co, i);
    run->objects = gt4_course_gadgets_open_state(&co);
    free(crs);
    free(adf);
    return 1;
}

/* Original: func_003DDAD8 +0x00 */
void gt4_race_restore_entry(uint32_t entry, const uint8_t *record)
{
    gt4_mem_put(entry + 0x20, record, 0x178);
    gt4_mem_put(entry + 0x3468, record + 0x178, 0x20);
    gt4_mem_put(entry + 0x198, record + 0x198, 4);
    gt4_mem_put(entry + 0x3444, record + 0x19c, 4);
    GT4_U32(entry + 0x3448) = record[0x1a0] != 0;
    GT4_U32(entry + 0x344c) = (uint32_t)(int32_t)(int8_t)record[0x1a1];
    GT4_U32(entry + 0x3450) = record[0x1a2] != 0;
    GT4_U32(entry + 0x3454) = record[0x1a3] != 0;
    GT4_U32(entry + 0x3458) = record[0x1a4] != 0;
    GT4_U32(entry + 0x345c) = (uint32_t)(int32_t)(int8_t)record[0x1a5];
}

gt4_race_run *gt4_race_run_open(const char *disc, const gt4_race_desc *d, char *msg, size_t len)
{
    gt4_race_set_no_finish(0); /* a normal run never inherits the lab's gate */
    gt4_ai_reset_lab_commit();
    gt4_race_run *r;
    const char *err = NULL;
    fenv_t env;
    msg[0] = 0;
    gt4_race_desc tt;
    if (d && d->time_trial && d->cars == 1 && !d->disc_race_options) {
        /* the Time Trial's entries: the player's car and its ghost, the
           same car (the TT captures' two entries, car 0x3B both) */
        /* 003DDA08 imports exactly GT4M +0x958 entries. An original saved
           recording must not acquire a ghost absent from that list. */
        tt = *d;
        tt.cars = 2;
        tt.car[1] = d->car[0];
        tt.owned_car[1] = d->owned_car[0];
        tt.tuned_car[1] = d->tuned_car[0];
        tt.event_paint[1] = d->event_paint[0];
        d = &tt;
    }
    if (!d || d->cars < 1 || d->cars > MOON_CONDUCTOR_CARS ||
        (d->split_battle && (d->cars != 2 || d->time_trial || d->event_row))) {
        snprintf(msg, len, "a race has 1 to %d official cars", MOON_CONDUCTOR_CARS);
        return NULL;
    }
    {
        int field_size = d->field_size ? d->field_size : d->cars;
        if (field_size < d->cars || field_size > MOON_MAX_CARS) {
            snprintf(msg, len,
                     "race.field_size=%d refused: allowed %d..%d (the prepared field has %d)",
                     field_size, d->cars, MOON_MAX_CARS, d->cars);
            return NULL;
        }

    }
    r = calloc(1, sizeof *r);
    if (!r || !(r->ram = gt4_ram_new())) {
        free(r);
        snprintf(msg, len, "out of memory");
        return NULL;
    }
    r->cond = COND;
    snprintf(r->course, sizeof r->course, "%s", d->course);
    r->phantom_line = r->phantom_line2 = -1;
    r->cars = d->cars;
    r->field_size = d->field_size ? d->field_size : d->cars;
    r->ai_difficulty = d->ai_difficulty >= 0 && d->ai_difficulty <= 4 ? d->ai_difficulty : 0;
    r->phantom_count = r->field_size - d->cars;
    if (r->phantom_count > MOON_MAX_PHANTOMS) {
        snprintf(msg, len,
                 "race.field_size=%d refused: %d phantoms, this build has %d slots",
                 r->field_size, r->phantom_count, MOON_MAX_PHANTOMS);
        gt4_ram_free(r->ram);
        free(r);
        return NULL;
    }
    r->legacy_recording = d->legacy_recording;
    r->ghost_time = 0x157529ffu;
    gt4_ram_use(r->ram);
    gt4_orig_call = no_original;
    gt4_phys_headless = 1;
    gt4_phys_scratch = PHYS_SCRATCH;
    missing = 0;
    if (!gt4_ram_load_core(r->ram, disc, msg, len))
        goto fail;
    gt4_ram_map(r->ram, 0x00620000u, 0x5000u); /* the constant tables: walked by pointer */
    r->vol = gt4_vol_open(disc, &err);
    /* --engine-donor <name>: resolve the disc's own car label to its key here,
       the one place that has the disc open before the race is built. */
    if (r->vol && engine_req_donor_label[0]) {
        size_t n = 0;
        uint8_t *tab = gt4_vol_read(r->vol, "/specdb/GT4_US2560/GENERIC_CAR.idi", &n);
        uint32_t id = 0;
        if (tab && gt4_specdb_label(tab, n, engine_req_donor_label, &id)) {
            engine_req_donor_key = id;
            fprintf(stderr, "engine: donor name '%s' -> car %u\n", engine_req_donor_label, id);
        } else {
            fprintf(stderr, "engine: donor name '%s' is not on this disc\n",
                    engine_req_donor_label);
        }
        free(tab);
    }
    if (!r->vol) {
        snprintf(msg, len, "disc: %s", err ? err : "cannot open");
        goto fail;
    }
    r->tables = gt4_spec_tables_open(r->vol, NULL);
    r->db.row = gt4_spec_tables_row;
    r->db.ctx = r->tables;
    r->db.str = gt4_spec_tables_str;
    r->db.car_parts = gt4_spec_tables_car_parts;
    gt4_phys_specdb = &r->db;
    make_race(d->cars, d->laps, d->time_trial);
    if (d->split_battle) {
        /* 003470B0 +0x18: Battle2P table. 0032F028 +0x8C..0x120
           binds a separate human controller to each entry. Host profiles
           use existing scratch storage; no dynamics parameters change. */
        w32(COND + CONDUCTOR_FIELD_SESSION_VTABLE, 0x00679988u);
        w32(WORLD + 0x64, 0x00676c48u);
        w32(entry_at[1] + 0x343c, GHOST_PROFILE);
        w32(GHOST_PROFILE + 0xd0, PROFILE_VT);
        w32(GHOST_PROFILE + 0x1cc, 1);
        /* 003471A8 / 00347108 / 00347188: independent battle rules. */
        w32(RACE + 0x14, d->split_boost);
        w32(RACE + 0x18, d->split_handicap);
        w32(RACE + 0x1c, d->split_tire_damage);
    }
    if (d->time_trial) {
        /* the Time Trial captures (a_parado, b_reta, nur_02): its session
           and world tables, the world's mode 2 (ARCADE_TIME_TRIAL in the
           mode names at 0069FE58), no car-against-car penalty threshold
           (cond+0xF864 0) */
        w32(COND + CONDUCTOR_FIELD_SESSION_VTABLE, TT_VT);
        w32(WORLD + 0x64, TT_WORLD);
        w32(WORLD + 0xd68, 2);
        w32(COND + CONDUCTOR_FIELD_CONTACT_PENALTY_LIMIT, 0);
    }
    if (d->disc_settings) {
        /* Original: func_0034D418 +0x14. Keep the serialized builder's
           settings without changing an Arcade world's session class. */
        gt4_mem_put(SETTINGS, d->disc_settings, 151);
        gt4_career_session_rules(d->disc_settings, gt4_ptr(COND + CONDUCTOR_FIELD_RULES));
    }
    if (d->event_row) {
        /* 0034D418 +0x14..0x30 binds the decoded RACE object through
           0035E108 to conductor+0xf818. Constructors 003EDE50 and
           003EF498 set the GT world type/mode, not Arcade Single. */
        gt4_mem_put(SETTINGS, d->event_row, 151);
        gt4_career_session_rules(d->event_row, gt4_ptr(COND + CONDUCTOR_FIELD_RULES));
        /* 003BF6E8 (RaceMission): world 006815E0, mode 10, conductor
           00685DA0; otherwise the training's (003ECD40 their base) */
        w32(WORLD + 0x64, d->license == 3   ? 0x006815e0u
                          : d->license == 2 ? 0x00683c20u
                          : d->license      ? 0x006807a8u
                          : d->championship ? CHAMP_WORLD
                                            : GT_WORLD);
        w32(WORLD + 0xd68, d->license == 3 ? 10 : d->license ? 3 : d->championship ? 14 : 13);
        GT4_U32(RACE) = d->event_row[0x43];
        if (d->license) {
            /* 003BDB98 reserves two entries; 003BB478 clamps the count.
               003BDC88 copies the exam setup, with grid slot zero. */
            int capacity = d->license >= 2 ? 6 : 2;
            int expected = d->event_row[0x3e] < capacity ? d->event_row[0x3e] : capacity;
            if (d->cars != expected) {
                snprintf(msg, len, "invalid licence entry count");
                goto fail;
            }
            /* 003ED298 +0x38/+0x74 installs the training world/session.
               003ECC70 keeps the normal grid; only the student receives
               garage +0x178=0x100 (003ECB68 +0x40..0x48). */
            w32(COND + CONDUCTOR_FIELD_SESSION_VTABLE, d->license == 3   ? GT4_MISSION_SESSION_VT
                                                       : d->license == 2 ? GT4_TRAINING_SESSION_VT
                                                                         : GT4_LICENSE_SESSION_VT);
            for (int i = 0; i < d->cars; i++) {
                if (d->license >= 2) {
                    if (!i)
                        w32(entry_at[i] + 0x198, 0x100);
                    /* Guide entries retain 003B4B38 +0x11c..0x124
                       defaults; player options below only replace entry 0.
                       Confirmed in the B-5 slot-2 initial scene. */
                    w32(entry_at[i] + 0x3450, 1);
                    w32(entry_at[i] + 0x3454, 1);
                    if (i)
                        w32(entry_at[i] + 0x3458, 1);
                } else {
                    w32(entry_at[i] + 0x3444, 0);
                    w32(entry_at[i] + 0x198, 0x100u + (uint32_t)i);
                }
            }
        }
    }
    { /* the race's COURSE row (race+0x78) by the course's label: its
           settings (func_00447F48) say, among others, whether it starts
           rolling (cond+0xCBE6) */
        size_t n = 0;
        uint8_t *labels = gt4_vol_read(r->vol, "/specdb/GT4_US2560/COURSE.idi", &n);
        uint32_t key;
        if (labels && gt4_specdb_label(labels, n, d->course, &key))
            w32(RACE + 0x78, key);
        w32(SETTINGS + 0xa0, GT4_U32(RACE + 0x78)); /* same COURSE key, as in ar_02 */
        free(labels);
    }
    {
        /* the player's driving options into its entry, as the Arcade's
           race start does (func_00111B50, func_00111DC0): the gearbox
           (+0x3448, the car's shift kind through the session's 0xE8) and
           the aids' level (func_00110B70: 2 with both, 1 with TCS alone)
           as the stability aids (+0x3450) and traction control (+0x3454) */
        int level = d->assist_asm ? (d->assist_tcs ? 2 : 0) : d->assist_tcs != 0;
        w32(entry_at[0] + 0x3448, d->manual != 0);
        w32(entry_at[0] + 0x3450, level == 2);
        w32(entry_at[0] + 0x3454, level != 0);
        /* the Time Trial's ghost drives the player's commands again: its
           car gets the same gearbox and aids, or its TCS / ASM answer them
           otherwise (TCS on, Escort WRC at Laguna Seca: 852 m off a lap,
           tt_game_probe PROBE_TCS). A: the PS2's own entry 1 holds 1, 1 in
           nur_02/03 with the player's 0, 0 (both off in the slot-2 capture);
           which of the car's blocks those reach is not read */
        if (d->time_trial && d->cars == 2)
            for (uint32_t o = 0x3448; o <= 0x3454; o += 4)
                w32(entry_at[1] + o, GT4_U32(entry_at[0] + o));
    }
    if (d->split_battle) {
        int level = d->assist_asm_2p ? (d->assist_tcs_2p ? 2 : 0) : d->assist_tcs_2p != 0;
        w32(entry_at[1] + 0x3448, d->manual_2p != 0);
        w32(entry_at[1] + 0x3450, level == 2);
        w32(entry_at[1] + 0x3454, level != 0);
    }
    /* GT Mode's Free Run (00117668): RaceFreeRun (003B9A18), the Time
       Trial's own classes (RaceFreeRun / DynamicsConductorFreeRun, the
       tables above), its mode 11. Practice (00118670): RaceFreePractice
       (003B92D0, 0067FC70) with DynamicsConductorFreePractice (003F4EB8,
       006856E0), mode 12; the two share the Arcade world's layout (base
       003D5CF8, the conductor at +0x125C0). */
    if (d->world_mode == 12) {
        w32(WORLD + 0x64, 0x0067fc70u);
        w32(COND + CONDUCTOR_FIELD_SESSION_VTABLE, 0x006856e0u);
    }
    /* Power & Speed (00115A90 -> 003BDD60): RaceMachineTest, world
       00680EE0 with DynamicsConductorMachineTest (003F6958, 00685BF0),
       mode 15; the test is the race's laps word (session.c) */
    if (d->world_mode == 15) {
        w32(WORLD + 0x64, 0x00680ee0u);
        w32(COND + CONDUCTOR_FIELD_SESSION_VTABLE, 0x00685bf0u);
    }
    if (d->world_mode)
        w32(WORLD + 0xd68, (uint32_t)d->world_mode);
    /* B-Spec slots 05..08: world +0xCC0..+0xCCC 1 (A-Spec ar_02/03, licences: 0) */
    for (uint32_t o = 0xcc0; o <= 0xccc; o += 4)
        w32(GT4_U32(RACE + 0x84) + o, d->bspec ? 1 : 0);
    /* Original: func_00387CF0 +0x00. Playback retains A/B-Spec in CC4
       while CC0/CC8 select the corresponding recorded mode, 2/3. */
    if (d->disc_race_options) {
        w32(WORLD + 0xcc0, d->bspec ? 3 : 2);
        w32(WORLD + 0xcc8, d->bspec ? 3 : 2);
    }
    /* world+0xE408: the pit menu (003DCA28's object, a pointer 0038B980
       only tests); the host plays it */
    w32(GT4_U32(RACE + 0x84) + 0xe408u, d->pit_menu ? 1 : 0);
    if (!load_course(r, r->vol, d->course, msg, len))
        goto fail;
    if (r->frames == 0 && getenv("MOON_CONDUCTOR_GAP_DUMP")) {
        uint32_t c = r->cond;
        fprintf(stderr, "gap dump: n=%u rule=%u order0=%u\n",
                GT4_U32(c + CONDUCTOR_FIELD_CAR_COUNT),
                (unsigned)GT4_U8(c + CONDUCTOR_FIELD_RULE_KIND),
                GT4_U32(c + CONDUCTOR_FIELD_POSITION_ORDER));
        fprintf(stderr, "gap @ca58:");
        for (int k = 0; k < 64; k++)
            fprintf(stderr, " %02x", (unsigned)GT4_U8(c + 0xca58u + (uint32_t)k));
        fprintf(stderr, "\n");
    }
    fegetenv(&env);
    gt4_phys_fpu_enter();
    for (int i = 0; i < d->cars; i++) {
        if (d->owned_car[i]) {
            /* 001140C0 +0xb4..e8 / 0011B160 +0x94..c8 select the
               owned setup (00441248) before copying it (004452F8).
               The 0x178-byte block is consumed at entry +0x20 by
               0034D490 (gt4_race_init), including equipped parts/settings. */
            uint8_t setup[0x178];
            if (!gt4_career_active_setup(d->owned_car[i], setup) || le32(setup) != d->car[i] ||
                le32(setup + 4) != 0) {
                fesetenv(&env);
                snprintf(msg, len, "owned setup does not match car 0x%x", (unsigned)d->car[i]);
                goto fail;
            }
            gt4_mem_put(entry_at[i] + 0x20, setup, sizeof setup);
            /* 0043E098 serializes live wear +0x4a0 to body +0x498;
               0034D490 passes entry +0x3468 to 00361908/gt4_car_init. */
            gt4_mem_put(entry_at[i] + 0x3468, d->owned_car[i] + 0x498, 0x20);
            if (d->event_row && !i)
                w32(entry_at[i] + 0x198, 0x100); /* 003EDCB0 +0x3c */
            continue;
        }
        if (d->tuned_car[i]) {
            /* 003BB5A8 -> 004474B0 -> 00444690 constructs the exact
               prepared opponent selected from the event's RACES list. */
            if (!gt4_garage_tuned(entry_at[i] + 0x20, d->tuned_car[i], &r->db, GARAGE_SCRATCH) ||
                GT4_U32(entry_at[i] + 0x20) != d->car[i] || GT4_U32(entry_at[i] + 0x24) != 0) {
                fesetenv(&env);
                snprintf(msg, len, "cannot construct tuned entry %llx",
                         (unsigned long long)d->tuned_car[i]);
                goto fail;
            }
            continue;
        }
        gt4_mem_set(GARAGE_SCRATCH, 0, 0x680);
        if (!gt4_garage_new(entry_at[i] + 0x20, d->car[i], &r->db, GARAGE_SCRATCH)) {
            fesetenv(&env);
            snprintf(msg, len, "no car 0x%x", (unsigned)d->car[i]);
            goto fail;
        }
        int tire = d->split_battle && i == 1 ? d->tire_2p : d->tire;
        if (tire > 0)
            arcade_tyres(entry_at[i] + 0x20, d->car[i], tire - 1, &r->db);
    }
    if (d->quick_tuned && d->cars > 0) {
        /* 00111DC0 +0x54..0xB8: the QuickTune into the player's setup:
           power and weight over 100, the tyres by axle, the gearbox's top
           speed with its automatic ratios (00443240), +0x165 marking it */
        uint32_t setup = entry_at[0] + 0x20;
        GT4_U8(setup + 0x163) = (uint8_t)(d->quick_power + 100);
        GT4_U8(setup + 0x162) = (uint8_t)(d->quick_weight + 100);
        GT4_U8(setup + 0x160) = (uint8_t)d->quick_front_tire;
        GT4_U8(setup + 0x161) = (uint8_t)d->quick_rear_tire;
        if ((uint8_t)d->quick_gear) {
            GT4_U8(setup + 0x12a) = (uint8_t)d->quick_gear;
            uint64_t key = (uint64_t)GT4_U32(setup + 0x48) | (uint64_t)GT4_U32(setup + 0x4c) << 32;
            uint8_t row[256];
            int n = r->db.row(r->db.ctx, (uint32_t)(key >> 32), (uint32_t)key, 0, row, sizeof row);
            if (n > 0x25 && row[0x25]) {
                /* 00443240, as gt4_career_vehicle_auto_gears */
                gt4_mem_set(GARAGE_SCRATCH + 0x10000, 0, 0x2000);
                gt4_car_record_rows(&r->db, setup, GARAGE_SCRATCH + 0x10000);
                gt4_car_auto_ratios(GARAGE_SCRATCH + 0x10000, (int32_t)GT4_U8(setup + 0x12a) * 10,
                                    GARAGE_SCRATCH + 0x14000, 1, GARAGE_SCRATCH + 0x10600);
                gt4_mem_copy(setup + 0x110, GARAGE_SCRATCH + 0x14000, 24);
            }
        }
        GT4_U8(setup + 0x165) = 1;
    }
    if (d->license >= 2) { /* a mission's too: 0011BEC0 -> 003D6300, 003ECB68 */
        for (int i = 0; i < d->cars; i++) {
            /* 001151F0 +0x64..0x80 / 003D6300 +0x24..0x30;
               003ECB68 +0xa4..0xdc chooses each guide's RACES paint.
               -1 paint falls back to 0 for training, never random. */
            uint32_t setup = entry_at[i] + 0x20;
            uint32_t rgb[32];
            int total = gt4_garage_paint_palette(setup, &r->db, 0, rgb);
            int color =
                gt4_career_paint_list_index(d->event_paint[i], total, (int8_t)GT4_U8(setup + 0x18));
            GT4_U8(setup + 0x18) = (uint8_t)(color < 0 ? 0 : color);
            GT4_U8(setup + 0x166) = 1;
        }
    }
    if (d->event_row && !d->license) {
        gt4_career_paint_car paints[6] = {0};
        int prepared = 0;
        for (int i = 0; i < d->cars; i++)
            prepared |= d->tuned_car[i] != 0;
        if (prepared && !d->event_rng) {
            fesetenv(&env);
            snprintf(msg, len, "prepared event grid requires its RNG state");
            goto fail;
        }
        if (d->event_rng) {
            for (int i = 0; i < d->cars; i++) {
                uint32_t setup = entry_at[i] + 0x20;
                int color = (int8_t)GT4_U8(setup + 0x18);
                if (d->tuned_car[i]) {
                    /* 004474B0 +0x40..70 -> 00445880: RACES indices
                       are one-based; rejected indices retain the setup. */
                    int total = gt4_garage_paint_palette(setup, &r->db, 0, paints[i].rgb);
                    color = gt4_career_paint_list_index(d->event_paint[i], total, color);
                }
                paints[i].color = color;
                paints[i].count =
                    gt4_garage_paint_palette(setup, &r->db, color == -1, paints[i].rgb);
            }
            /* 003BB5A8 -> 0040AA48 assigns pending paints after the
               complete grid exists, including the player's fixed color. */
            uint32_t seed = *d->event_rng;
            if (!gt4_career_select_paints(paints, (unsigned)d->cars, &seed)) {
                fesetenv(&env);
                snprintf(msg, len, "invalid event paint palette");
                goto fail;
            }
            for (int i = 0; i < d->cars; i++)
                GT4_U8(entry_at[i] + 0x38) = (uint8_t)paints[i].color;
            *d->event_rng = seed;
        }
    }
    /* Original: func_003DDA08 +0x30. Replay entries retain their grid,
       individual aids and driver options before world tyre initialization. */
    for (int i = 0; i < d->cars; i++)
        if (d->disc_entry[i])
            gt4_race_restore_entry(entry_at[i], d->disc_entry[i]);
    if (d->event_row && !d->license) {
        /* 003EE3C8 -> 00447550 +0x10..0x38: type comes from
           COURSE +0x10, resolved by settings +0xa0, not the RACE row. */
        uint8_t course_row[22]; /* decoded COURSE width, table ID is 0x22 */
        int type = r->db.row(r->db.ctx, 0x22, GT4_U32(SETTINGS + 0xa0), 0, course_row,
                             sizeof course_row) == sizeof course_row
                       ? course_row[0x10]
                       : -1;
        for (int i = 0; i < d->cars; i++)
            gt4_garage_event_tyres(entry_at[i] + 0x20, type, &r->db);
    } else if (!d->event_row && !d->license) {
        /* 00387FB0 -> the Arcade world's +0x2E0 (00387348): course kind
           by the same COURSE row (00447550), then each car's tyres */
        uint8_t course_row[22];
        int type = r->db.row(r->db.ctx, 0x22, GT4_U32(SETTINGS + 0xa0), 0, course_row,
                             sizeof course_row) == sizeof course_row
                       ? course_row[0x10]
                       : -1;
        for (int i = 0; i < d->cars; i++)
            gt4_garage_world_tyres(entry_at[i] + 0x20, type, &r->db);
    }
    /* Original: func_003DD838 +0x44, func_00388E38 +0x98. */
    if (d->disc_race_options)
        gt4_mem_put(RACE, d->disc_race_options, 0x60);
    /* Original: func_0010BBB0 +0x1AC. Mark playback before session entry. */
    if (d->disc_race_options)
        GT4_U32(RACE + 0xf0) = 1;
    /* the sequence resets the records (003C0108, e.g. 00118EF0 +0x570)
       before the world starts the session: Practice's after-cars method
       (003F4F60) reads each entry's best lap there (+0x1198) */
    gt4_race_records_start(RACE);
    gt4_race_init(COND,
                  d->disc_race_options ? (d->bspec ? 3 : 2)
                                       : GT4_U8(COND + CONDUCTOR_FIELD_DRIVING_MODE_U),
                  &r->db, INIT_SCRATCH);
    if (d->license) { /* 003F5FA8 after 0034D490 */
        GT4_U32(RACE + 0x88) = 0xfffffffeu;
        GT4_U32(RACE + 0x8c) = 0x157529ffu;
        GT4_U16(COND + CONDUCTOR_FIELD_UNK_1003E) = 0;
    }
    for (int i = 0; i < d->cars; i++) {
        uint32_t car = COND + CONDUCTOR_FIELD_CARS_U + (uint32_t)i * CAR_SIZE;
        uint8_t *car_p = gt4_car_host(car);
        float ground = 0;
        for (int k = 0; k < 4; k++) {
            ground = gt4_sat(ground + GT4_F32(gt4_car_wheel(car, k) + WHEEL_8C));
            r->travel0[i][k] = GT4_F32(gt4_car_wheel(car, k) + WHEEL_TRAVEL);
        }
        r->height[i] = GT4C_F32(car_p, (CAR_POSITION + 8)) - ground * .25f;
    }
    /* 00387FB0 +0x418..0x47c: common world initialization consults
       conductor virtual +0x50, including GT and Time Trial worlds. */
    gt4_race_begin(RACE);
    gt4_race_select_start(RACE, gt4_session(COND, 0x50, 0, 0, 0, 0, 0, NULL));
    gt4_race_entries_begin(RACE, COND);
    gt4_course_objects_init(r->objects, COURSE);
    r->aspec_points = (int)gt4_race_aspec_points(RACE, 0, &r->db);
    make_phantoms(r, d);
    fesetenv(&env);
    if (r->phantom_bad) {
        snprintf(msg, len, "phantom car setup failed");
        goto fail;
    }
    if (missing) {
        snprintf(msg, len, "original function 0x%08x needed", missing);
        goto fail;
    }
    return r;
fail:
    gt4_race_run_close(r);
    return NULL;
}

static void native_phantom_pace_report(gt4_race_run *r);
static void native_phantom_ground_report(gt4_race_run *r);

void gt4_race_run_close(gt4_race_run *r)
{
    if (!r)
        return;
    if (phantom_bridge_run == r)
        phantom_bridge_run = NULL;
    native_phantom_pace_report(r);
    native_phantom_ground_report(r);
    if (gt4_phys_specdb == &r->db)
        gt4_phys_specdb = NULL;
    gt4_spec_tables_close(r->tables);
    gt4_vol_close(r->vol);
    gt4_course_gadgets_close(r->objects);
    free(r->tape);
    free(r->saved_tape);
    gt4_ram_free(r->ram);
    free(r);
}

/* func_003F8540: the player's car as the ghost's recording keeps it at
   its lap's start (func_003F5820 through func_0035AB08: header +0x54) */
static void ghost_take(uint32_t cond, uint8_t out[GT4_GHOST_CAR])
{
    gt4_mem_get(out, cond + CONDUCTOR_FIELD_CARS_U, GT4_GHOST_CAR);
}

/* func_003F58B0 with func_0035ABA8: the ghost (car 1) from a recording,
   its lap counter at `lap` + 1 and the step's fraction against the
   recording's; behind it, one step of the ghost alone (func_0034DB30 with
   1). A: the AI block the recording also keeps (0045CDC8 / 0045CF18,
   cond+0xDA78) is not restored. */
static void ghost_put(uint32_t cond, const uint8_t snap[GT4_GHOST_CAR], uint32_t rest,
                      float frac_then, uint32_t lap, float frac_now)
{
    uint32_t car = cond + CONDUCTOR_FIELD_CARS_U + CAR_SIZE, b = car + CAR_POSITION, keep[5], v;
    uint8_t *car_p = gt4_car_host(car);
    uint8_t index = GT4_U8(b + CAR_BLOCK_PLAYER), flags = GT4_U8(b + CAR_BLOCK_VIBRATION_ON);
    float f;
    /* func_003F85F0: the copy over the car's first five words
       (func_003F84E0 / func_003F8510), then its model's links
       (func_00463930) */
    memcpy(keep, (void *)GT4C_AT(car_p, 0), sizeof keep);
    memcpy((void *)GT4C_AT(car_p, 0), snap, GT4_GHOST_CAR);
    memcpy((void *)GT4C_AT(car_p, 0), keep, sizeof keep);
    GT4C_U32(car_p, (CAR_FIELD_DRIVER_MODEL + 0xe8)) = car;
    GT4C_U32(car_p, (CAR_FIELD_DRIVER_MODEL + 0xec)) =
        GT4C_U32(car_p, CAR_SESSION) + CONDUCTOR_FIELD_LINES_U;
    GT4C_U32(car_p, (CAR_FIELD_DRIVER_MODEL + 0xe4)) = GT4C_U32(car_p, CAR_SESSION);
    GT4_U8(b + CAR_BLOCK_VIBRATION_ON) = flags;
    GT4_U8(b + CAR_BLOCK_PLAYER) = index;
    /* func_003455F0 */
    v = GT4C_U32(car_p, CAR_SESSION) + index * 48u + 0xcab8u;
    GT4_U32(b + CAR_BLOCK_VIEW_YAW_LAG) = 0;
    GT4_U32(b + 0x600) = 0;
    GT4_F32(v) = GT4_F32(b + CAR_BLOCK_HEADING);
    GT4_U32(v + 8) = 0;
    GT4_U32(v + 4) = 0;
    GT4_F32(v + 0xc) = GT4_F32(b + CAR_BLOCK_ANGLES);
    for (uint32_t o = 0x10; o <= 0x2c; o += 4)
        GT4_U32(v + o) = 0;
    /* func_003584A0: the lap's start on the race clock (cond+0xF898) */
    GT4_U32(b + CAR_BLOCK_LAP_TIMING_REFERENCE) =
        (GT4_U32(cond + CONDUCTOR_FIELD_RACE_CLOCK_U) + 50 - rest) / 3;
    GT4_U16(b + CAR_BLOCK_LAP_COUNT) = (uint16_t)(lap + 1);
    f = frac_now - frac_then;
    if (!(f < 0)) {
        GT4C_F32(car_p, CAR_VIEW_BLEND) = f;
        return;
    }
    if (!GT4_U32(GT4_U32(cond) + 0xe0) && index == 1)
        gt4_step(cond, 1, STEP_BUF);
    GT4C_F32(car_p, CAR_VIEW_BLEND) = f + 1.0f;
}

/* func_003F59F8 / func_003F5B80, the player's start and lap events: a lap
   ended better than the ghost's becomes the ghost (00426CA0); with the
   ghost's car (cond+0xF8A0 2) the ghost starts its lap with the player
   (003F58B0); unless time runs slowed (cond+0xCBDC), the recording starts
   the next lap (003F5820). A: the recorder's own checks (00426C38,
   00426C78) are not read. */
static void ghost_event(void *ctx, uint32_t cond, uint32_t lap, uint32_t lap_time, uint32_t rest,
                        float frac)
{
    gt4_race_run *r = ctx;
    if (lap && r->rec.ok) {
        r->rec.to = r->tape_n;
        if (lap_time < r->ghost_time) {
            r->ghost = r->rec;
            r->ghost_time = lap_time;
        }
    }
    if (!GT4_U32(GT4_U32(cond) + 0xe0) && GT4_U32(cond + CONDUCTOR_FIELD_CAR_COUNT_U) == 2 &&
        r->ghost.ok) {
        r->ghost_at = r->ghost.from;
        r->ghost_on = 1;
        ghost_put(cond, r->ghost.car, r->ghost.rest, r->ghost.frac, lap, frac);
    }
    if (!GT4_U8(cond + CONDUCTOR_FIELD_DRIVING_MODE_U)) {
        ghost_take(cond, r->rec.car);
        r->rec.rest = rest;
        r->rec.frac = frac;
        r->rec.from = r->tape_n;
        r->rec.ok = 1;
    }
}

/* The controllers during a Time Trial's step: the player's through the
   caller's, its commands kept; the ghost's (car 1) its lap's commands as
   the player gave them, then nothing (A: what it does past them is not
   read). */
static gt4_race_run *ghost_run;
static int ghost_read(void *u, uint32_t car, uint8_t *cmd, const uint8_t *ev)
{
    gt4_race_run *r = ghost_run;
    (void)u;
    if (car == r->cond + CONDUCTOR_FIELD_CARS_U + CAR_SIZE) {
        if (r->ghost_on && r->ghost_at < r->ghost.to)
            memcpy(cmd, (r->ghost.saved ? r->saved_tape : r->tape) + r->ghost_at++ * 0x20, 0x20);
        else {
            memset(cmd, 0, 0x20);
            cmd[1] = 1;
            cmd[3] = ev[3];
            r->ghost_on = 0;
        }
        return 1;
    }
    if (!r->outer.read || !r->outer.read(r->outer.ctx, car, cmd, ev))
        return 0;
    if (car == r->cond + CONDUCTOR_FIELD_CARS_U) {
        if (r->tape_n == r->tape_cap) {
            size_t cap = r->tape_cap ? r->tape_cap * 2 : 60 * 60 * 4;
            uint8_t *t = realloc(r->tape, cap * 0x20);
            if (!t)
                return 1;
            r->tape = t;
            r->tape_cap = cap;
        }
        memcpy(r->tape + r->tape_n++ * 0x20, cmd, 0x20);
    }
    return 1;
}
static int ghost_wheel(void *u, uint32_t car, int16_t state[2])
{
    gt4_race_run *r = ghost_run;
    (void)u;
    if (car == r->cond + CONDUCTOR_FIELD_CARS_U + CAR_SIZE)
        return 1; /* no wheel */
    return r->outer.wheel_state && r->outer.wheel_state(r->outer.ctx, car, state);
}
static int ghost_write(void *u, uint32_t car, const uint8_t *out)
{
    gt4_race_run *r = ghost_run;
    (void)u;
    if (car == r->cond + CONDUCTOR_FIELD_CARS_U + CAR_SIZE)
        return 1; /* no motors */
    return r->outer.write && r->outer.write(r->outer.ctx, car, out);
}

unsigned gt4_race_run_frames(const gt4_race_run *r)
{
    return r ? (unsigned)r->frames : 0;
}

/* AI difficulty, the five profile fields measured in
   docs/AI-DIFFICULTY-RESEARCH.md: +0x6c throttle ceiling, +0x00 brake
   trim, +0x60 steer rate, +0x0c steer gain, +0x04 corner speed. */
enum { AI_DIFF_FIELDS = 5 };
static const uint32_t ai_diff_offset[AI_DIFF_FIELDS] = {0x6c, 0x00, 0x60, 0x0c, 0x04};
/* Retuned (docs/R6b-ai-difficulty-ladder-2026-12-13.md) so the ladder is
   monotonic on the measured harness: easy +4.0, medium +1.3, hard -1.5,
   ruthless -3.1 s/lap against vanilla 92.06. Throttle ceiling is the pace
   lever; HARD and RUTHLESS share one clean chassis and differ only in
   throttle so the fastest mode never over-brakes or over-commits. */
static const float ai_diff_mul[4][AI_DIFF_FIELDS] = {
    {0.84f, 0.90f, 0.65f, 0.85f, 0.96f}, /* EASY */
    {0.93f, 1.02f, 0.88f, 0.95f, 1.00f}, /* MEDIUM */
    {1.07f, 1.12f, 1.15f, 1.10f, 1.03f}, /* HARD */
    /* RUTHLESS: HARD plus the whole awareness/overtake/defence row set.
       The profile writes stay the five measured fields. */
    {1.14f, 1.12f, 1.15f, 1.10f, 1.03f}, /* RUTHLESS */
};
static const char *const ai_diff_name[5] = {"VANILLA", "EASY", "MEDIUM", "HARD", "RUTHLESS"};

int gt4_race_run_ai_difficulty(const gt4_race_run *r)
{
    return r ? r->ai_difficulty : 0;
}

int gt4_race_run_ai_all_active(const gt4_race_run *r)
{
    return r ? r->ai_all_active : 0;
}

int gt4_race_run_ai_all_difficulty(const gt4_race_run *r)
{
    return r ? r->ai_all_difficulty : 0;
}

int gt4_race_run_ai_hero_difficulty(const gt4_race_run *r)
{
    return r ? r->ai_hero_difficulty : 0;
}

/* One car's profile with the given mode. The field's caller skips slot 0 of
   the official conductor; --ai-lab-hero calls it for slot 0 only. Writes only
   when a value actually differs. */
static void ai_diff_car(gt4_race_run *r, int id, uint32_t car, int mode)
{
    uint8_t *car_p = gt4_car_host(car);
    static const float pace[5] = {1.f, 1.f, 1.f, 1.f, 1.f};
    uint32_t sess = GT4C_U32(car_p, CAR_SESSION);
    int player = (int)GT4C_U8(car_p, CAR_PLAYER);
    uint32_t prof = sess ? GT4_U32(sess + 0x10024u + (uint32_t)player * 4u) : 0;
    const float *m = mode > 0 ? ai_diff_mul[mode - 1] : NULL;
    int changed = 0;
    if (!prof || id < 0 || id >= MOON_MAX_CARS)
        return;
    if (mode == 0) {
        int player = (int)GT4C_U8(car_p, CAR_PLAYER);
        gt4_ai_set_lab_pace(player, 1.f);
        return;
    }
    if (!r->ai_diff_base_set[id]) {
        for (int k = 0; k < AI_DIFF_FIELDS; k++)
            r->ai_diff_base[id][k] = GT4_F32(prof + ai_diff_offset[k]);
        r->ai_diff_base_set[id] = 1;
    }
    for (int k = 0; k < AI_DIFF_FIELDS; k++) {
        float want = r->ai_diff_base[id][k] * m[k];
        float now = GT4_F32(prof + ai_diff_offset[k]);
        if (!(shz_fabsf(now - want) <= 1e-6f * (1.0f + shz_fabsf(want)))) {
            GT4_F32(prof + ai_diff_offset[k]) = want;
            changed = 1;
        }
    }
    {
        int player = (int)GT4C_U8(car_p, CAR_PLAYER);
        gt4_ai_set_lab_pace(player, mode >= 0 && mode <= 4 ? pace[mode] : 1.f);
    }
    if (id == 0 && mode == r->ai_hero_difficulty && !r->ai_hero_profile_logged) {
        r->ai_hero_profile_logged = 1;
        fprintf(stderr,
                "ai lab hero profile: car=0 grip=%.2f brake=%.2f throttle=%.2f steer=%.2f "
                "target=%.2f\n",
                (double)GT4_F32(prof + 0x0c), (double)GT4_F32(prof + 0x00),
                (double)GT4_F32(prof + 0x6c), (double)GT4_F32(prof + 0x60),
                (double)GT4_F32(prof + 0x04));
    }
    if (changed)
        fprintf(stderr, "ai diff: car=%d mode=%s\n", id, ai_diff_name[mode]);
}

/* E2 - deliberate mistakes. A lift, not a nudge: one car's throttle ceiling
   is lowered for a few tenths and then restored. The rate is per difficulty,
   the lift is never lateral, so it cannot push a car off the road. */
typedef struct {
    float until, saved;
    int on;
} mistake_state;
static mistake_state mistake[MOON_MAX_CARS];
static uint32_t mistake_seed = 0x2545f491u;
static uint32_t mistake_rand(void)
{
    uint32_t x = mistake_seed;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    mistake_seed = x;
    return x;
}
static float mistake_rate(int mode)
{
    switch (mode) {
    case 1: return 0.012f; /* EASY: about one every 80 s */
    case 2: return 0.008f;
    case 3: return 0.005f; /* HARD: about one every 200 s */
    case 4: return 0.003f; /* RUTHLESS makes the fewest */
    default: return 0.f;
    }
}
static void ai_mistake_car(gt4_race_run *r, int id, uint32_t car, int mode, float now, float dt)
{
    uint8_t *car_p = gt4_car_host(car);
    float rate = mistake_rate(mode);
    if (!(rate > 0.f) || id < 0 || id >= MOON_MAX_CARS)
        return;
    mistake_state *m = &mistake[id];
    uint32_t sess = GT4C_U32(car_p, CAR_SESSION);
    int player = (int)GT4C_U8(car_p, CAR_PLAYER);
    uint32_t prof = sess ? GT4_U32(sess + 0x10024u + (uint32_t)player * 4u) : 0;
    if (!prof)
        return;
    if (m->on) {
        if (now >= m->until) {
            GT4_F32(prof + 0x6c) = m->saved;
            m->on = 0;
        }
        return;
    }
    if ((float)(mistake_rand() % 1000000u) / 1000000.f < rate * dt) {
        float lift = .65f + .2f * ((float)(mistake_rand() % 1000u) / 1000.f);
        m->saved = GT4_F32(prof + 0x6c);
        GT4_F32(prof + 0x6c) = m->saved * lift;
        m->until = now + .35f + .45f * ((float)(mistake_rand() % 1000u) / 1000.f);
        m->on = 1;
        fprintf(stderr, "ai mistake: car=%d t=%.2f lift=%.2f dur=%.2f\n", id, (double)now,
                (double)lift, (double)(m->until - now));
    }
}
static void ai_mistake_step(gt4_race_run *r, float dt)
{
    const char *off = getenv("MOON_AI_MISTAKE_OFF");
    if (!r || (off && *off && *off != '0'))
        return;
    if (r->ai_difficulty <= 0 && r->ai_hero_difficulty <= 0 && !r->ai_all_active)
        return;
    float now = (float)r->frames / 60.f;
    /* Slot 0 is the captain's car: it never gets a mistake. The lab's own
       autopilot (ai_hero_difficulty) is the one exception, as in ai_diff_car. */
    for (int i = 0; i < r->cars; i++) {
        if (i == 0 && r->ai_hero_difficulty <= 0 && !r->ai_all_active)
            continue;
        int mode = r->ai_all_difficulty > 0
                       ? r->ai_all_difficulty
                       : (i == 0 && r->ai_hero_difficulty > 0 ? r->ai_hero_difficulty
                                                              : r->ai_difficulty);
        ai_mistake_car(r, i, r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)i * CAR_SIZE, mode,
                       now, dt);
    }
    if (!r->native_phantoms)
        for (int j = 0; j < r->phantom_count; j++) {
            int mode = r->ai_all_difficulty > 0 ? r->ai_all_difficulty : r->ai_difficulty;
            ai_mistake_car(r, r->cars + j, r->phantom_car[j], mode, now, dt);
        }
}

static void ai_diff_apply(gt4_race_run *r)
{
    static float tmode[5] = {0.f, .75f, .85f, .95f, .85f};
    const char *rt = getenv("MOON_AI_RUTHLESS_T");
    if (rt && *rt) {
        float t = strtof(rt, NULL);
        if (t > 0.f && t <= 2.f)
            tmode[4] = t;
    }
    if (!r)
        return;
    /* MOON_AI_DRIVE_NORMAL probe: the commit was gated on the lab flag alone, so
       opening the craft gate changed decisions but never reached the cars. */
    int commit_probe = 0;
    {
        const char *p = getenv("MOON_AI_DRIVE_NORMAL");
        commit_probe = p && *p;
    }
    if (r->ai_lab_drive || commit_probe) {
        for (int i = 0; i < r->cars; i++) {
            uint32_t car = r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)i * CAR_SIZE;
            uint8_t *car_p = gt4_car_host(car);
            int mode = r->ai_all_difficulty > 0
                           ? r->ai_all_difficulty
                           : (i == 0 && r->ai_hero_difficulty > 0 ? r->ai_hero_difficulty
                                                                  : r->ai_difficulty);
            int player = (int)GT4C_U8(car_p, CAR_PLAYER);
            gt4_ai_set_lab_commit_t(player, mode >= 0 && mode <= 4 ? tmode[mode] : 0.f);
        }
        if (!r->native_phantoms)
            for (int j = 0; j < r->phantom_count; j++) {
                int player = (int)GT4_U8(r->phantom_car[j] + CAR_PLAYER);
                int mode = r->ai_all_difficulty > 0 ? r->ai_all_difficulty : r->ai_difficulty;
                gt4_ai_set_lab_commit_t(player, mode >= 0 && mode <= 4 ? tmode[mode] : 0.f);
            }
    }
    if (r->ai_difficulty <= 0 && r->ai_hero_difficulty <= 0 && !r->ai_all_active) {
        return; /* vanilla: zero mode writes, no snapshot */
    }
    if (r->ai_all_active) {
        for (int i = 0; i < r->cars; i++)
            ai_diff_car(r, i, r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)i * CAR_SIZE,
                        r->ai_all_difficulty);
        if (!r->native_phantoms)
            for (int j = 0; j < r->phantom_count; j++)
                ai_diff_car(r, r->cars + j, r->phantom_car[j], r->ai_all_difficulty);
        return;
    }
    if (r->ai_hero_difficulty > 0)
        ai_diff_car(r, 0, r->cond + CONDUCTOR_FIELD_CARS_U, r->ai_hero_difficulty);
    if (r->ai_difficulty > 0) {
        for (int i = 1; i < r->cars; i++)
            ai_diff_car(r, i, r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)i * CAR_SIZE,
                        r->ai_difficulty);
        if (!r->native_phantoms)
            for (int j = 0; j < r->phantom_count; j++)
                ai_diff_car(r, r->cars + j, r->phantom_car[j], r->ai_difficulty);
    }
}

void gt4_race_run_set_ai_difficulty(gt4_race_run *r, int mode)
{
    if (!r)
        return;
    if (mode < 0)
        mode = 0;
    else if (mode > 4)
        mode = 4;
    r->ai_difficulty = mode;
    ai_diff_apply(r);
}
void gt4_race_run_set_ai_hero_difficulty(gt4_race_run *r, int mode)
{
    if (!r)
        return;
    if (mode < 0)
        mode = 0;
    else if (mode > 4)
        mode = 4;
    r->ai_hero_difficulty = mode;
    ai_diff_apply(r);
}

void gt4_race_run_set_ai_all_difficulty(gt4_race_run *r, int mode)
{
    if (!r)
        return;
    if (mode < 0)
        mode = 0;
    else if (mode > 4)
        mode = 4;
    r->ai_all_difficulty = mode;
    r->ai_all_active = 1;
    ai_diff_apply(r);
}


/* Resolve a merged classification id to the live car object that conductor
   steps: officials are 0..cars-1, the phantom conductor's cars follow as
   cars..cars+phantom_count-1 (the same order gt4_race_run_ai_aware builds and
   gt4_race_run_phantom_car returns). 0 = no such car (native phantoms have no
   exposed objects). One decision layer addresses both conductors by this id. */
static uint32_t race_car_for_id(const gt4_race_run *r, int id)
{
    if (!r || id < 0)
        return 0;
    if (id < r->cars)
        return r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)id * CAR_SIZE;
    if (!r->native_phantoms) {
        int j = id - r->cars;
        if (j >= 0 && j < r->phantom_count)
            return r->phantom_car[j];
    }
    return 0;
}

void gt4_race_run_ai_defend(gt4_race_run *r, int id, int lane)
{
    uint32_t car = race_car_for_id(r, id), obj;
    if (!car)
        return;
    obj = car + CAR_FIELD_DRIVER_MODEL;
    if (lane >= 1 && lane <= 6)
        gt4_ai_line_switch(obj, lane, 0);
    GT4_U16(obj + 0x18) = 180;
}

void gt4_race_run_ai_defend_release(gt4_race_run *r, int id, int lane)
{
    uint32_t car = race_car_for_id(r, id), obj;
    if (!car)
        return;
    obj = car + CAR_FIELD_DRIVER_MODEL;
    if (lane >= 1 && lane <= 6)
        gt4_ai_line_switch(obj, lane, 0);
    GT4_U16(obj + 0x18) = 0;
}

void gt4_race_run_ai_intent(gt4_race_run *r, int id, int rival_player)
{
    uint32_t car = race_car_for_id(r, id), obj;
    if (!car)
        return;
    obj = car + CAR_FIELD_DRIVER_MODEL;
    GT4_U8(obj + 0x51) = (uint8_t)rival_player;
    GT4_F32(obj + 0x44) = 1.0f;
}

void gt4_race_run_ai_intent_clear(gt4_race_run *r, int id)
{
    uint32_t car = race_car_for_id(r, id), obj;
    if (!car)
        return;
    obj = car + CAR_FIELD_DRIVER_MODEL;
    GT4_U8(obj + 0x51) = 0;
    GT4_F32(obj + 0x44) = 0.0f;
}

/* R11: record the craft decision for a merged id so the phantom conductor's
   bridge (which owns the phantom's speed target) can honour it next step. */
void gt4_race_run_ai_note_decision(gt4_race_run *r, int id, int decision)
{
    if (!r || id < 0 || id >= MOON_MAX_CARS)
        return;
    r->ai_last_decision[id] = (int8_t)decision;
}

void gt4_race_run_set_ai_lab_drive(gt4_race_run *r, int on)
{
    uint32_t race;
    if (!r)
        return;
    r->ai_lab_drive = on != 0;
    race = GT4_U32(r->cond);
    if (on) {
        if (!r->ai_lab_no_finish && race)
            r->ai_lab_orig_laps = GT4_U32(race);
        r->ai_lab_no_finish = 1;
        gt4_race_set_no_finish(1);
        fprintf(stderr, "ai lab: finish line disabled (course laps=%u)\n",
                r->ai_lab_orig_laps);
    } else {
        r->ai_lab_no_finish = 0;
        gt4_race_set_no_finish(0);
    }
}
uint32_t gt4_race_run_original_laps(const gt4_race_run *r)
{
    return r ? r->ai_lab_orig_laps : 0;
}
int gt4_race_run_ai_lab_drive(const gt4_race_run *r)
{
    return r ? r->ai_lab_drive : 0;
}
int gt4_race_run_field_size(const gt4_race_run *r)
{
    return r ? r->field_size : 0;
}
int gt4_race_run_phantom_count(const gt4_race_run *r)
{
    return r ? r->phantom_count : 0;
}
int gt4_race_run_phantoms_refused(const gt4_race_run *r)
{
    return r ? r->phantom_refused : 0;
}
uint32_t gt4_race_run_phantom_car(const gt4_race_run *r, int i)
{
    return r && !r->native_phantoms && i >= 0 && i < r->phantom_count ? r->phantom_car[i] : 0;
}
uint32_t gt4_race_run_phantom_entry(const gt4_race_run *r, int i)
{
    return r && !r->native_phantoms && i >= 0 && i < r->phantom_count ? r->phantom_entry[i] : 0;
}
const char *gt4_race_run_phantom_name(const gt4_race_run *r, int i)
{
    if (!r || i < 0 || i >= r->phantom_count || r->cars + i >= MOON_MAX_CARS)
        return "";
    return r->entrant_name[r->cars + i];
}
int gt4_race_run_ghost_on(const gt4_race_run *r)
{
    return r && r->ghost_on;
}

int gt4_race_run_ghost_get(const gt4_race_run *r, const uint8_t **car, uint32_t *rest, float *frac,
                           uint32_t *lap_time, const uint8_t **tape, size_t *steps)
{
    if (!r || !r->ghost.ok || r->ghost.to <= r->ghost.from || r->ghost_time == 0x157529ffu)
        return 0;
    *car = r->ghost.car;
    *rest = r->ghost.rest;
    *frac = r->ghost.frac;
    *lap_time = r->ghost_time;
    *tape = (r->ghost.saved ? r->saved_tape : r->tape) + r->ghost.from * 0x20;
    *steps = r->ghost.to - r->ghost.from;
    return 1;
}

int gt4_race_run_ghost_set(gt4_race_run *r, const uint8_t car[GT4_GHOST_CAR], uint32_t rest,
                           float frac, uint32_t lap_time, const uint8_t *tape, size_t steps)
{
    uint8_t *t;
    if (!r || !car || !tape || !steps || !(t = malloc(steps * 0x20)))
        return 0;
    memcpy(t, tape, steps * 0x20);
    free(r->saved_tape);
    r->saved_tape = t;
    memcpy(r->ghost.car, car, GT4_GHOST_CAR);
    r->ghost.rest = rest;
    r->ghost.frac = frac;
    r->ghost.from = 0;
    r->ghost.to = steps;
    r->ghost.ok = 1;
    r->ghost.saved = 1;
    r->ghost_time = lap_time;
    return 1;
}

/* The live order across the official and phantom conductors: each car's
   merged place goes to its own +0x5B3, nothing else. Runs after both steps
   so the phantom conductor's own positions cannot overwrite it. */
static float entrant_progress(int laps, float distance, float length)
{
    float len = length > 1.f ? length : 1e6f;
    return (float)laps * len + distance;
}

/* The phantom conductor sometimes reports a zero course distance for a frame
   while its lap word still says the same lap (the lap counter and the
   distance wrap disagree between the two conductors). Rank on the best
   progress a car has been seen at, so one stale read cannot swap places. */
static float entrant_progress_hold(gt4_race_entrant *e, float length)
{
    float p = entrant_progress(e->laps, e->distance, length);
    if (p > e->progress)
        e->progress = p;
    return e->progress;
}

static int entrant_cmp(const gt4_race_entrant *a, const gt4_race_entrant *b)
{
    if (a->eliminated != b->eliminated)
        return a->eliminated ? 1 : -1;
    if (a->finished != b->finished)
        return a->finished ? -1 : 1;
    if (a->finished) {
        if (a->finish_time != b->finish_time)
            return a->finish_time < b->finish_time ? -1 : 1;
        if (a->live_rank != b->live_rank)
            return a->live_rank < b->live_rank ? -1 : 1;
        return a->id < b->id ? -1 : a->id > b->id;
    }
    if (a->official && b->official) {
        /* gt4_position_order_cross returns 1 when a is ahead; entrant_cmp
           uses -1 for a ahead (the finished branch above). */
        return -gt4_position_order_cross(a->cond, a->car + CAR_POSITION, b->cond,
                                         b->car + CAR_POSITION);
    }
    if (a->progress != b->progress)
        return a->progress > b->progress ? -1 : 1;
    return a->id < b->id ? -1 : a->id > b->id;
}

/* Sort the merged list: finished cars by their one captured finish time,
   then running cars by track order. The same list feeds the live places,
   the result board, prize and points. */
static void order_classification(gt4_race_run *r, int n)
{
    for (int i = 0; i < n; i++) {
        r->class_order[i] = (uint8_t)i;
        r->entrants[i].place = 0;
    }
    for (int k = 1; k < n; k++) {
        uint8_t cur = r->class_order[k];
        int j = k - 1;
        for (; j >= 0; j--) {
            if (entrant_cmp(&r->entrants[r->class_order[j]], &r->entrants[cur]) <= 0)
                break;
            r->class_order[j + 1] = r->class_order[j];
        }
        r->class_order[j + 1] = cur;
    }
    for (int k = 0; k < n; k++) {
        gt4_race_entrant *e = &r->entrants[r->class_order[k]];
        e->place = k + 1;
        if (e->car)
            GT4_U8(e->car + CAR_FIELD_POSITION) = (uint8_t)(k + 1);
    }
    r->class_n = n;
    if (getenv("MOON_PHANTOM_POS_TRACE")) {
        static int tick;
        if (++tick % 60 == 0) {
            fprintf(stderr, "rank: n=%d spd=%.2f/%.2f", n,
                    GT4_F32(r->cond + CONDUCTOR_FIELD_CARS_U + CAR_ABS_SPEED),
                    GT4_F32(r->cond + CONDUCTOR_FIELD_CARS_U + CAR_SPEED));
            if (r->phantom_count && r->phantom_car[0])
                fprintf(stderr,
                        " ph0: spd=%.2f thr=%.2f/%.2f gear=%d dist=%.1f pos=(%.0f,%.0f)"
                        " | off: thr=%.2f/%.2f gear=%d hdg=%.2f ph_hdg=%.2f tq=%.0f/%.0f ph_tq=%.0f/%.0f",
                        GT4_F32(r->phantom_car[0] + CAR_ABS_SPEED),
                        GT4_F32(r->phantom_car[0] + CAR_POSITION + CAR_BLOCK_THROTTLE_REQ),
                        GT4_F32(r->phantom_car[0] + CAR_POSITION + CAR_BLOCK_THROTTLE),
                        (int)GT4_U8(r->phantom_car[0] + CAR_POSITION + CAR_BLOCK_GEAR),
                        GT4_F32(r->phantom_car[0] + CAR_FIELD_COURSE_DISTANCE),
                        GT4_F32(r->phantom_car[0] + CAR_POSITION),
                        GT4_F32(r->phantom_car[0] + CAR_POSITION + 8),
                        GT4_F32(r->cond + CONDUCTOR_FIELD_CARS_U + CAR_SIZE +
                                CAR_POSITION + CAR_BLOCK_THROTTLE_REQ),
                        GT4_F32(r->cond + CONDUCTOR_FIELD_CARS_U + CAR_SIZE +
                                CAR_POSITION + CAR_BLOCK_THROTTLE),
                        (int)GT4_U8(r->cond + CONDUCTOR_FIELD_CARS_U + CAR_SIZE +
                                    CAR_POSITION + CAR_BLOCK_GEAR),
                        GT4_F32(r->cond + CONDUCTOR_FIELD_CARS_U + CAR_SIZE +
                                CAR_BLOCK_HEADING),
                        GT4_F32(r->phantom_car[0] + CAR_BLOCK_HEADING),
                        GT4_F32(r->cond + CONDUCTOR_FIELD_CARS_U + CAR_SIZE + CAR_ENGINE_TORQUE),
                        GT4_F32(r->cond + CONDUCTOR_FIELD_CARS_U + CAR_SIZE + CAR_CLUTCH_TORQUE),
                        GT4_F32(r->phantom_car[0] + CAR_ENGINE_TORQUE),
                        GT4_F32(r->phantom_car[0] + CAR_CLUTCH_TORQUE));
            if (r->phantom_count && r->phantom_car[0]) {
                uint32_t oc0 = r->cond + CONDUCTOR_FIELD_CARS_U + CAR_SIZE,
                         pc0 = r->phantom_car[0];
                fprintf(stderr, " tm off=%d ph=%d",
                        (int)GT4_U8(oc0 + CAR_FIELD_THROTTLE_MODE),
                        (int)GT4_U8(pc0 + CAR_FIELD_THROTTLE_MODE));
                fprintf(stderr, " wheels off c=%d,%d,%d,%d | ph c=%d,%d,%d,%d",
                        (int)GT4_U8(oc0 + CAR_WHEELS + WHEEL_CONTACT),
                        (int)GT4_U8(oc0 + CAR_WHEELS + WHEEL_SIZE + WHEEL_CONTACT),
                        (int)GT4_U8(oc0 + CAR_WHEELS + 2 * WHEEL_SIZE + WHEEL_CONTACT),
                        (int)GT4_U8(oc0 + CAR_WHEELS + 3 * WHEEL_SIZE + WHEEL_CONTACT),
                        (int)GT4_U8(pc0 + CAR_WHEELS + WHEEL_CONTACT),
                        (int)GT4_U8(pc0 + CAR_WHEELS + WHEEL_SIZE + WHEEL_CONTACT),
                        (int)GT4_U8(pc0 + CAR_WHEELS + 2 * WHEEL_SIZE + WHEEL_CONTACT),
                        (int)GT4_U8(pc0 + CAR_WHEELS + 3 * WHEEL_SIZE + WHEEL_CONTACT));
            }
            if (r->phantom_count && r->phantom_car[0]) {
                uint32_t oc = r->cond + CONDUCTOR_FIELD_CARS_U + CAR_SIZE;
                uint32_t pc = r->phantom_car[0];
                uint32_t oo = oc + CAR_FIELD_DRIVER_MODEL, po = pc + CAR_FIELD_DRIVER_MODEL;
                int og = GT4_U8(oc + CAR_GEAR), pg = GT4_U8(pc + CAR_GEAR);
                uint32_t op = GT4_U32(oc + CAR_PARAMS) + PARAMS_DRIVE,
                         pp = GT4_U32(pc + CAR_PARAMS) + PARAMS_DRIVE;
                fprintf(stderr, " aiobj off: st=%d t24=%.1f t28=%.1f t34=%.2f g40=%d g=%d 62a=%d 56a=%d 546=%d rpm=%d ratio=%.2f cnt=%d red=%d r1=%.2f r2=%.2f r3=%.2f r4=%.2f | ph: st=%d t24=%.1f t28=%.1f t34=%.2f g40=%d g=%d 62a=%d 56a=%d 546=%d rpm=%d ratio=%.2f cnt=%d red=%d r1=%.2f r2=%.2f r3=%.2f r4=%.2f",
                        GT4_U8(oo + 0x1e), GT4_F32(oo + 0x24), GT4_F32(oo + 0x28),
                        GT4_F32(oo + 0x34), (int)(int8_t)GT4_U8(oo + 0x40), og,
                        GT4_U8(oc + 0x62a), GT4_U8(oc + CAR_56A), GT4_U8(oc + 0x546),
                        GT4_U16(oc + CAR_ENGINE_RPM),
                        GT4_F32(op + 0x68 + (uint32_t)og * 4), GT4_U8(op + 2),
                        (int)GT4_U16(GT4_U32(oc + CAR_PARAMS) + PARAMS_ENGINE + ENGINE_REDLINE),
                        GT4_F32(op + 0x68 + 4), GT4_F32(op + 0x68 + 8),
                        GT4_F32(op + 0x68 + 12), GT4_F32(op + 0x68 + 16),
                        GT4_U8(po + 0x1e), GT4_F32(po + 0x24), GT4_F32(po + 0x28),
                        GT4_F32(po + 0x34), (int)(int8_t)GT4_U8(po + 0x40), pg,
                        GT4_U8(pc + 0x62a), GT4_U8(pc + CAR_56A), GT4_U8(pc + 0x546),
                        GT4_U16(pc + CAR_ENGINE_RPM),
                        GT4_F32(pp + 0x68 + (uint32_t)pg * 4), GT4_U8(pp + 2),
                        (int)GT4_U16(GT4_U32(pc + CAR_PARAMS) + PARAMS_ENGINE + ENGINE_REDLINE),
                        GT4_F32(pp + 0x68 + 4), GT4_F32(pp + 0x68 + 8),
                        GT4_F32(pp + 0x68 + 12), GT4_F32(pp + 0x68 + 16));
            }
            for (int k = 0; k < n; k++) {
                const gt4_race_entrant *e = &r->entrants[r->class_order[k]];
                fprintf(stderr, " | %d%s%d:%s lap=%d prog=%.1f", k + 1,
                        e->official ? "O" : "P", e->id, e->name, e->laps, e->progress);
            }
            fprintf(stderr, "\n");
        }
    }
}

/* Build the one merged order. Stable ids are official cars first, then the
   phantoms. Finished cars sort by their one captured finish time, then by
   the live rank at the line; running cars use the cross-conductor
   comparator. Membership freezes when the player finishes; the finished
   rows keep re-sorting by time as the remaining cars cross. */
static void build_classification(gt4_race_run *r)
{
    int official, phantoms, n;
    float course_len = 0;
    if (!r)
        return;
    course_len = native_course_length(r->cond);
    if (r->class_frozen) {
        int official = (int)GT4_U32(r->cond + CONDUCTOR_FIELD_CAR_COUNT_U);
        int n = official + r->phantom_count;
        /* The order is frozen at the player's finish, but cars still on
           track must acquire their finish time for the result rows. The
           identity is not frozen: names and colours may be set after the
           player crossed the line, so keep every row bound to its stable
           entrant id. */
        for (int i = 0; i < n && i < MOON_MAX_CARS; i++) {
            gt4_race_entrant *e = &r->entrants[i];
            int is_official = i < official;
            e->id = i;
            e->official = is_official;
            snprintf(e->name, sizeof e->name, "%s", r->entrant_name[i]);
            e->color = r->entrant_color[i];
            if (is_official) {
                uint32_t car = r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)i * CAR_SIZE;
                e->car = car;
                e->cond = r->cond;
                e->laps = (int16_t)GT4_U16(car + CAR_POSITION + CAR_BLOCK_LAP_COUNT);
                e->distance = GT4_F32(car + CAR_POSITION + CAR_BLOCK_COURSE_DISTANCE);
            e->progress = entrant_progress(e->laps, e->distance, course_len);
                e->live_rank = (int8_t)GT4_U8(car + CAR_FIELD_POSITION);
                if (GT4_U8(car + CAR_5B6) && !r->finish_seen[i]) {
                    r->finish_seen[i] = 1;
                    r->finish_serial[i] = ++r->finish_next;
                    r->finish_time[i] = GT4_U32(r->cond + CONDUCTOR_FIELD_RACE_CLOCK_U) / 3u;
                }
                e->finished = r->finish_seen[i];
                e->finish_time = r->finish_time[i];
            } else if (r->native_phantoms) {
                int j = i - official;
                e->car = 0;
                e->cond = 0;
                e->laps = r->native[j].lap;
                e->distance = r->native[j].dist;
            e->progress = entrant_progress(e->laps, e->distance, course_len);
                e->live_rank = 0;
                e->finished = r->native[j].finished;
                e->finish_time = r->native[j].finish_time;
            } else {
                uint32_t car = r->phantom_car[i - official];
                e->car = car;
                e->cond = GT4_U32(car + CAR_SESSION);
                {
                    float len = course_len > 1.f ? course_len : 1e6f;
                    float total = r->phantom_prog0[i - official] +
                                  (float)r->phantom_lap0[i - official] * len +
                                  r->phantom_travelled[i - official];
                    e->laps = (int16_t)(total / len);
                    {
                        int last = 0;
                        if (phantom_race_state(r, &last) && last > 0 && e->laps > last)
                            e->laps = last;
                    }
                    e->distance = total - (float)e->laps * len;
                }
            e->progress = entrant_progress_hold(e, course_len);
                e->live_rank = (int8_t)GT4_U8(car + CAR_FIELD_POSITION);
                {
                    int last = 0;
                    int plap = (int16_t)GT4_U16(car + CAR_POSITION + CAR_BLOCK_LAP_COUNT);
                    if (phantom_race_state(r, &last) && last > 0 && plap >= last &&
                        GT4_U8(car + CAR_5B6) && !r->finish_seen[i]) {
                        r->finish_seen[i] = 1;
                        r->finish_serial[i] = ++r->finish_next;
                        r->finish_time[i] =
                            GT4_U32(r->cond + CONDUCTOR_FIELD_RACE_CLOCK_U) / 3u;
                    }
                }
                e->finished = r->finish_seen[i];
                e->finish_time = r->finish_time[i];
            }
            e->eliminated = r->eliminated[i];
        }
        order_classification(r, n);
        return;
    }
    official = (int)GT4_U32(r->cond + CONDUCTOR_FIELD_CAR_COUNT_U);
    phantoms = r->phantom_count;
    n = official + phantoms;
    if (official > MOON_CONDUCTOR_CARS || n > MOON_MAX_CARS)
        return;
    for (int i = 0; i < n; i++) {
        gt4_race_entrant *e = &r->entrants[i];
        int is_official = i < official;
        e->id = i;
        e->official = is_official;
        snprintf(e->name, sizeof e->name, "%s", r->entrant_name[i]);
        e->color = r->entrant_color[i];
        if (is_official) {
            uint32_t car = r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)i * CAR_SIZE;
            int fin = GT4_U8(car + CAR_5B6) != 0;
            e->car = car;
            e->cond = r->cond;
            if (fin && !r->finish_seen[i]) {
                r->finish_seen[i] = 1;
                r->finish_serial[i] = ++r->finish_next;
                r->finish_time[i] = GT4_U32(r->cond + CONDUCTOR_FIELD_RACE_CLOCK_U) / 3u;
            }
            e->finished = r->finish_seen[i];
            e->finish_time = r->finish_time[i];
            e->laps = (int16_t)GT4_U16(car + CAR_POSITION + CAR_BLOCK_LAP_COUNT);
            e->distance = GT4_F32(car + CAR_POSITION + CAR_BLOCK_COURSE_DISTANCE);
            e->progress = entrant_progress(e->laps, e->distance, course_len);
            e->live_rank = (int8_t)GT4_U8(car + CAR_FIELD_POSITION);
        } else if (r->native_phantoms) {
            int j = i - official;
            e->car = 0;
            e->cond = 0;
            e->finished = r->native[j].finished;
            e->finish_time = r->native[j].finish_time;
            e->laps = r->native[j].lap;
            e->distance = r->native[j].dist;
            e->progress = entrant_progress(e->laps, e->distance, course_len);
            e->live_rank = 0;
        } else {
            uint32_t car = r->phantom_car[i - official];
            int fin = GT4_U8(car + CAR_5B6) != 0;
            e->car = car;
            e->cond = GT4_U32(car + CAR_SESSION);
            if (fin && !r->finish_seen[i]) {
                r->finish_seen[i] = 1;
                r->finish_serial[i] = ++r->finish_next;
                r->finish_time[i] = GT4_U32(r->cond + CONDUCTOR_FIELD_RACE_CLOCK_U) / 3u;
            }
            e->finished = r->finish_seen[i];
            e->finish_time = r->finish_time[i];
            {
                float len = course_len > 1.f ? course_len : 1e6f;
                float total = r->phantom_prog0[i - official] +
                              (float)r->phantom_lap0[i - official] * len +
                              r->phantom_travelled[i - official];
                e->laps = (int16_t)(total / len);
                {
                    int last = 0;
                    if (phantom_race_state(r, &last) && last > 0 && e->laps > last)
                        e->laps = last;
                }
                e->distance = total - (float)e->laps * len;
            }
            e->progress = entrant_progress_hold(e, course_len);
            e->live_rank = (int8_t)GT4_U8(car + CAR_FIELD_POSITION);
        }
        e->eliminated = r->eliminated[i];
    }
    order_classification(r, n);
    if (r->entrants[0].finished)
        r->class_frozen = 1;
}

int gt4_race_run_classification(const gt4_race_run *r, gt4_race_entrant *out, int max)
{
    if (!r || !r->phantom_count || !out || max <= 0)
        return 0;
    build_classification((gt4_race_run *)r);
    int n = r->class_n < max ? r->class_n : max;
    for (int k = 0; k < n; k++)
        out[k] = r->entrants[r->class_order[k]];
    return n;
}

int gt4_race_run_classification_order(const gt4_race_run *r, uint8_t *ids, int max)
{
    if (!r || !r->phantom_count || !ids || max <= 0)
        return 0;
    build_classification((gt4_race_run *)r);
    int n = r->class_n < max ? r->class_n : max;
    for (int k = 0; k < n; k++)
        ids[k] = (uint8_t)r->entrants[r->class_order[k]].id;
    return n;
}

void gt4_race_run_set_elimination(gt4_race_run *r, int on)
{
    if (!r)
        return;
    r->elimination = on ? 1 : 0;
    r->elim_done = 0;
    r->elim_last_lap = -1;
    r->elim_serial = 0;
    r->elim_msg[0] = 0;
    r->elim_msg_frame = 0;
    r->elim_field_size = r->field_size > 0 ? r->field_size : r->cars + r->phantom_count;
    r->elim_start_dist = 0;
    r->elim_thunder = 1;
    r->elim_cut_count = 0;
    r->elim_last_count = 0;
    memset(r->elim_last_names, 0, sizeof r->elim_last_names);
    r->elim_card_kind = r->elim_card_place = r->elim_card_remaining = 0;
    r->elim_card_name[0] = 0;
    r->elim_card_frame = 0;
    r->player_failed = 0;
    r->player_fail_lap = 0;
    r->player_fail_running = 0;
    r->player_fail_time = 0;
    memset(r->eliminated, 0, sizeof r->eliminated);
    if (on) {
        /* no lap limit: the lap line is only the elimination checkpoint */
        w32(RACE, 0);
        if (r->phantom_count)
            for (int s = 0; s < phantom_shards_needed(r->phantom_count); s++)
                w32(phantom_shard_race(s), 0);
        {
            build_classification(r);
            for (int k = 0; k < r->class_n; k++) {
                int id = r->class_order[k];
                if (!r->entrants[id].eliminated && !r->entrants[id].finished) {
                    r->elim_start_dist = r->entrants[id].distance;
                    break;
                }
            }
        }
        fprintf(stderr, "custom modes: elimination armed, laps=0 start_dist=%.2f\n",
                r->elim_start_dist);
    }
}

int gt4_race_run_elimination(const gt4_race_run *r)
{
    return r && r->elimination;
}

int gt4_race_run_elimination_serial(const gt4_race_run *r)
{
    return r && r->elimination ? r->elim_serial : 0;
}

int gt4_race_run_elimination_player(const gt4_race_run *r)
{
    return r && r->elimination && r->eliminated[0] ? 1 : 0;
}

void gt4_race_run_set_elimination_thunder(gt4_race_run *r, int on)
{
    if (r)
        r->elim_thunder = on ? 1 : 0;
}

int gt4_race_run_elimination_thunder(const gt4_race_run *r)
{
    return r && r->elimination ? r->elim_thunder : 0;
}

float gt4_race_run_course_length(const gt4_race_run *r)
{
    return r ? native_course_length(r->cond) : 0.f;
}

static void elim_copy_upper(char *dst, size_t cap, const char *src)
{
    if (!dst || !cap)
        return;
    if (!src || !*src)
        src = "UNKNOWN DRIVER";
    size_t n = 0;
    for (; src[n] && n + 1 < cap; n++) {
        unsigned char c = (unsigned char)src[n];
        dst[n] = c >= 'a' && c <= 'z' ? (char)(c - 'a' + 'A') : (char)c;
    }
    dst[n] = 0;
}

int gt4_race_run_elimination_hud(const gt4_race_run *r, gt4_elimination_hud *out)
{
    if (!r || !r->elimination || !out)
        return 0;
    memset(out, 0, sizeof *out);
    build_classification((gt4_race_run *)r);
    int running = 0, last = -1, leader = -1;
    for (int k = 0; k < r->class_n; k++) {
        int id = r->class_order[k];
        gt4_race_entrant *e = &r->entrants[id];
        if (e->eliminated || e->finished)
            continue;
        if (leader < 0)
            leader = id;
        last = id;
        running++;
    }
    out->field_size = r->elim_field_size > 0 ? r->elim_field_size : r->cars + r->phantom_count;
    out->remaining = running;
    out->next_out = last;
    elim_copy_upper(out->next_name, sizeof out->next_name,
                    last >= 0 ? r->entrant_name[last] : "");
    out->player_last = last == 0;
    float len = native_course_length(r->cond);
    if (leader >= 0 && len > 1.f) {
        float d = r->entrants[leader].distance;
        if (d < 0)
            d = 0;
        d -= r->elim_start_dist;
        if (d < 0)
            d += len;
        if (d >= len)
            d -= len;
        out->lap_progress = d / len;
        if (out->lap_progress < 0)
            out->lap_progress = 0;
        if (out->lap_progress > 1)
            out->lap_progress = 1;
    }
    out->warning = !r->elim_done && out->lap_progress >= .80f;
    out->eliminated_count = r->elim_last_count;
    for (int i = 0; i < r->elim_last_count && i < 3; i++)
        elim_copy_upper(out->last_names[i], sizeof out->last_names[i], r->elim_last_names[i]);
    out->card_kind = r->elim_card_kind;
    out->card_place = r->elim_card_place;
    out->card_remaining = r->elim_card_remaining;
    elim_copy_upper(out->card_name, sizeof out->card_name, r->elim_card_name);
    out->card_age = r->frames >= r->elim_card_frame ? r->frames - r->elim_card_frame : 0;
    return 1;
}

int gt4_race_run_elimination_message(const gt4_race_run *r, const char **msg, unsigned *age)
{
    if (!r || !r->elimination || !r->elim_msg[0] || r->frames < r->elim_msg_frame)
        return 0;
    unsigned a = r->frames - r->elim_msg_frame;
    if (getenv("MOON_CUSTOM_ELIM_MSG_HOLD"))
        a = 0;
    else if (a >= 120)
        return 0;
    if (msg)
        *msg = r->elim_msg;
    if (age)
        *age = a;
    return 1;
}

static uint32_t elim_car(const gt4_race_run *r, int id)
{
    if (id < 0 || id >= MOON_MAX_CARS || r->native_phantoms)
        return 0;
    if (id < r->cars)
        return r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)id * CAR_SIZE;
    id -= r->cars;
    return id >= 0 && id < r->phantom_count ? r->phantom_car[id] : 0;
}

static void elim_mark_finished(gt4_race_run *r, int id)
{
    if (!r || id < 0)
        return;
    if (r->native_phantoms && id >= r->cars) {
        int j = id - r->cars;
        if (j >= 0 && j < r->phantom_count) {
            r->native[j].finished = 1;
            r->native[j].speed = 0;
            r->native[j].finish_time = GT4_U32(r->cond + CONDUCTOR_FIELD_RACE_CLOCK_U) / 3u;
        }
        return;
    }
    uint32_t car = elim_car(r, id);
    uint8_t *car_p = gt4_car_host(car);
    if (car)
        GT4C_U8(car_p, CAR_5B6) = 1;
}

static void elim_stop(gt4_race_run *r, int id)
{
    if (r->native_phantoms && id >= r->cars) {
        int j = id - r->cars;
        if (j >= 0 && j < r->phantom_count) {
            r->native[j].finished = 1;
            r->native[j].speed = 0;
            r->native[j].finish_time = GT4_U32(r->cond + CONDUCTOR_FIELD_RACE_CLOCK_U) / 3u;
            fprintf(stderr, "custom modes: stop id=%d native phantom finished\n", id);
        }
        return;
    }
    uint32_t car = elim_car(r, id);
    uint8_t *car_p = gt4_car_host(car);
    if (!car || id < 0 || id >= MOON_MAX_CARS)
        return;
    for (int k = 0; k < 3; k++) {
        r->elim_pos[id][k] = GT4C_F32(car_p, (CAR_POSITION + (uint32_t)k * 4));
        GT4C_F32(car_p, (CAR_VELOCITY + (uint32_t)k * 4)) = 0;
    }
    for (int k = 0; k < 4; k++) {
        r->elim_refs[id][k] = GT4C_F32(car_p, (CAR_REF_A + (uint32_t)k * 4));
        r->elim_refs[id][4 + k] = GT4C_F32(car_p, (CAR_REF_B + (uint32_t)k * 4));
        r->elim_refs[id][8 + k] = GT4C_F32(car_p, (CAR_REF_A_PREV + (uint32_t)k * 4));
        r->elim_refs[id][12 + k] = GT4C_F32(car_p, (CAR_REF_B_PREV + (uint32_t)k * 4));
    }
    for (int k = 0; k < 18; k++)
        r->elim_matrix[id][k] = GT4C_F32(car_p, (CAR_MATRIX + (uint32_t)k * 4));
    r->elim_heading[id] = GT4C_F32(car_p, CAR_BLOCK_HEADING);
    r->elim_dist[id] = GT4C_F32(car_p, CAR_FIELD_COURSE_DISTANCE);
    GT4C_F32(car_p, CAR_SPEED) = 0;
    GT4C_F32(car_p, CAR_LAT_SPEED) = 0;
    GT4C_F32(car_p, CAR_ABS_SPEED) = 0;
    GT4C_U8(car_p, CAR_VIBRATION_ON) = 1;
    /* The player's own finish flag is what makes the guest raise the results
       board: leave it clear so the app can play the strike first. */
    if (id != 0)
        GT4C_U8(car_p, CAR_5B6) = 1;
    fprintf(stderr,
            "custom modes: stop id=%d pos=%.2f,%.2f,%.2f speed=%.2f vel=%.2f,%.2f,%.2f passable=%d finish=%d\n",
            id, r->elim_pos[id][0], r->elim_pos[id][1], r->elim_pos[id][2],
            GT4C_F32(car_p, CAR_SPEED), GT4C_F32(car_p, CAR_VELOCITY),
            GT4C_F32(car_p, (CAR_VELOCITY + 4)), GT4C_F32(car_p, (CAR_VELOCITY + 8)),
            GT4C_U8(car_p, CAR_VIBRATION_ON), GT4C_U8(car_p, CAR_5B6));
}

static void elim_hold(gt4_race_run *r)
{
    if (!r || !r->elimination)
        return;
    for (int id = 0; id < r->cars + r->phantom_count && id < MOON_MAX_CARS; id++) {
        uint32_t car;
        if (!r->eliminated[id] || !(car = elim_car(r, id)))
            continue;
        for (int k = 0; k < 3; k++) {
            GT4_F32(car + CAR_POSITION + (uint32_t)k * 4) = r->elim_pos[id][k];
            GT4_F32(car + CAR_REF_A + (uint32_t)k * 4) = r->elim_refs[id][k];
            GT4_F32(car + CAR_REF_B + (uint32_t)k * 4) = r->elim_refs[id][4 + k];
            GT4_F32(car + CAR_REF_A_PREV + (uint32_t)k * 4) = r->elim_refs[id][8 + k];
            GT4_F32(car + CAR_REF_B_PREV + (uint32_t)k * 4) = r->elim_refs[id][12 + k];
            GT4_F32(car + CAR_VELOCITY + (uint32_t)k * 4) = 0;
        }
        for (int k = 0; k < 18; k++)
            GT4_F32(car + CAR_MATRIX + (uint32_t)k * 4) = r->elim_matrix[id][k];
        GT4_F32(car + CAR_BLOCK_HEADING) = r->elim_heading[id];
        GT4_F32(car + CAR_FIELD_COURSE_DISTANCE) = r->elim_dist[id];
        GT4_F32(car + CAR_SPEED) = 0;
        GT4_F32(car + CAR_LAT_SPEED) = 0;
        GT4_F32(car + CAR_ABS_SPEED) = 0;
        GT4_U8(car + CAR_VIBRATION_ON) = 1;
    }
}

static void elim_end(gt4_race_run *r, int winner)
{
    if (!r || r->elim_done)
        return;
    r->elim_done = 1;
    if (winner >= 0) {
        elim_mark_finished(r, winner);
        if (winner != 0)
            snprintf(r->elim_msg, sizeof r->elim_msg, "Winner: %s",
                     r->entrant_name[winner][0] ? r->entrant_name[winner] : "UNKNOWN DRIVER");
        r->elim_card_kind = 2;
        elim_copy_upper(r->elim_card_name, sizeof r->elim_card_name,
                        r->entrant_name[winner][0] ? r->entrant_name[winner] : "");
        r->elim_card_remaining = 1;
        r->elim_card_frame = r->frames;
    }
    if (r->eliminated[0]) {
        /* The player is out, but the round must NOT be classified here: the
           app plays the strike over the live picture and cuts to black
           itself. Eliminating the player never raises his own finish flag
           (see elim_stop), so the guest keeps the track live for that. */
        r->elim_card_kind = 3;
        r->elim_card_remaining = r->elim_field_size - r->elim_cut_count;
        r->elim_card_place = r->elim_card_remaining + 1;
        r->elim_card_name[0] = 0;
        r->elim_card_frame = r->frames;
    }
    r->elim_msg_frame = r->frames;
    fprintf(stderr, "custom modes: winner id=%d %s\n", winner,
            winner >= 0 && r->entrant_name[winner][0] ? r->entrant_name[winner] : "UNKNOWN DRIVER");
    native_phantom_pace_report(r);
    native_phantom_ground_report(r);
    fprintf(stderr, "custom modes: race over, winner=%d player_eliminated=%d\n", winner,
            r->eliminated[0]);
}

static int elim_cut(gt4_race_run *r, int last, int leader_lap, int running, int force_strike)
{
    int n;
    int failed;
    if (!r || !r->elimination || r->elim_done)
        return 0;
    if (last < 0 || last >= r->cars + r->phantom_count || last >= MOON_MAX_CARS)
        return 0;
    if (r->eliminated[last] || r->entrants[last].finished)
        return 0;
    if (running <= 1)
        return 0;
    n = r->class_n;
    failed = last == 0 && running > 2 && !force_strike;
    r->eliminated[last] = 1;
    r->elim_cut_count++;
    if (failed) {
        r->player_failed = 1;
        r->player_fail_lap = leader_lap;
        r->player_fail_running = running;
        r->player_fail_time = GT4_U32(r->cond + CONDUCTOR_FIELD_RACE_CLOCK_U) / 3u;
        fprintf(stderr, "custom modes: player failed running=%d lap=%d time=%u\n", running,
                leader_lap, r->player_fail_time);
    } else
        r->elim_serial++;
    elim_stop(r, last);
    for (int k = 2; k > 0; k--)
        snprintf(r->elim_last_names[k], sizeof r->elim_last_names[k], "%s",
                 r->elim_last_names[k - 1]);
    snprintf(r->elim_last_names[0], sizeof r->elim_last_names[0], "%s",
             r->entrant_name[last][0] ? r->entrant_name[last] : "UNKNOWN DRIVER");
    if (r->elim_last_count < 3)
        r->elim_last_count++;
    r->elim_card_kind = 1;
    elim_copy_upper(r->elim_card_name, sizeof r->elim_card_name,
                    r->entrant_name[last][0] ? r->entrant_name[last] : "");
    r->elim_card_remaining = running - 1;
    r->elim_card_frame = r->frames;
    running--;
    snprintf(r->elim_msg, sizeof r->elim_msg, "%s eliminated, %d left",
             r->entrant_name[last][0] ? r->entrant_name[last] : "car", running);
    r->elim_msg_frame = r->frames;
    fprintf(stderr, "custom modes: lap %d eliminated id=%d %s, %d running\n", leader_lap, last,
            r->entrant_name[last], running);
    if (last == 0) {
        int winner = -1;
        for (int k = n - 1; k >= 0; k--) {
            int id = r->class_order[k];
            if (!r->eliminated[id] && !r->entrants[id].finished) {
                winner = id;
                break;
            }
        }
        snprintf(r->elim_msg, sizeof r->elim_msg, "Eliminated. Winner: %s",
                 winner >= 0 && r->entrant_name[winner][0] ? r->entrant_name[winner] : "car");
        r->elim_msg_frame = r->frames;
        elim_end(r, winner);
    } else if (running <= 1) {
        int winner = -1;
        for (int k = 0; k < n; k++) {
            int id = r->class_order[k];
            if (!r->eliminated[id] && !r->entrants[id].finished) {
                winner = id;
                break;
            }
        }
        snprintf(r->elim_msg, sizeof r->elim_msg, "Winner: %s",
                 winner >= 0 && r->entrant_name[winner][0] ? r->entrant_name[winner] : "car");
        r->elim_msg_frame = r->frames;
        elim_end(r, winner);
    }
    return r->elim_serial;
}

static void elim_step(gt4_race_run *r)
{
    int n, running = 0, leader_lap = -1, last = -1, first = -1;
    if (!r || !r->elimination || r->elim_done)
        return;
    if (gt4_race_run_countdown(r, 0) > 0)
        return;
    n = r->class_n;
    for (int k = 0; k < n; k++) {
        int id = r->class_order[k];
        gt4_race_entrant *e = &r->entrants[id];
        if (e->eliminated || e->finished)
            continue;
        running++;
        if (first < 0)
            first = id;
        if (leader_lap < 0)
            leader_lap = e->laps;
        last = id;
    }
    if (running <= 1) {
        elim_end(r, last);
        return;
    }
    if (r->elim_last_lap < 0) {
        r->elim_last_lap = leader_lap;
        fprintf(stderr, "custom modes: elim armed at lap=%d (first lap not counted)\n",
                leader_lap);
        return;
    }
    /* The final two: the next lap line decides. First across it wins; if the
       player is the one behind, the strike takes him out. */
    if (running == 2 && !r->eliminated[0] && !r->entrants[0].finished &&
        leader_lap > r->elim_last_lap) {
        r->elim_last_lap = leader_lap;
        if (first == 0) {
            fprintf(stderr, "custom modes: final lap %d player first, win\n", leader_lap);
            elim_end(r, 0);
        } else {
            fprintf(stderr, "custom modes: final lap %d player not first, eliminated\n",
                    leader_lap);
            elim_cut(r, 0, leader_lap, running, 0);
        }
        return;
    }
    if (leader_lap < r->elim_last_lap + 2)
        return;
    r->elim_last_lap = leader_lap;
    if (last < 0)
        return;
    /* tests: keep the stationary player in so the field can run to one. */
    if (last == 0 && getenv("MOON_CUSTOM_KEEP_PLAYER")) {
        for (int k = n - 1; k >= 0; k--) {
            int id = r->class_order[k];
            if (id && !r->eliminated[id] && !r->entrants[id].finished) {
                last = id;
                break;
            }
        }
    }
    elim_cut(r, last, leader_lap, running, 0);
}

static int elim_running(const gt4_race_run *r)
{
    int n, running = 0;
    if (!r)
        return 0;
    n = r->class_n;
    for (int k = 0; k < n; k++) {
        int id = r->class_order[k];
        if (!r->entrants[id].eliminated && !r->entrants[id].finished)
            running++;
    }
    return running;
}

int gt4_race_run_elimination_test_cut(gt4_race_run *r)
{
    int leader_lap, running;
    if (!r || !r->elimination || r->elim_done || r->eliminated[0])
        return 0;
    if (gt4_race_run_countdown(r, 0) > 0)
        return 0;
    build_classification(r);
    running = elim_running(r);
    leader_lap = r->elim_last_lap >= 0 ? r->elim_last_lap : 0;
    return elim_cut(r, 0, leader_lap, running, 1);
}

int gt4_race_run_elimination_test_fail(gt4_race_run *r)
{
    int leader_lap, running;
    if (!r || !r->elimination || r->elim_done || r->eliminated[0])
        return 0;
    if (gt4_race_run_countdown(r, 0) > 0)
        return 0;
    build_classification(r);
    running = elim_running(r);
    if (running <= 2)
        return 0;
    leader_lap = r->elim_last_lap >= 0 ? r->elim_last_lap : 0;
    elim_cut(r, 0, leader_lap, running, 0);
    return gt4_race_run_player_failed(r) ? running : 0;
}

int gt4_race_run_player_failed(const gt4_race_run *r)
{
    return r && r->player_failed ? 1 : 0;
}

int gt4_race_run_take_player_failed(gt4_race_run *r)
{
    int failed = r && r->player_failed;
    if (r)
        r->player_failed = 0;
    return failed;
}

int gt4_race_run_player_fail_lap(const gt4_race_run *r)
{
    return r ? r->player_fail_lap : 0;
}

int gt4_race_run_player_fail_running(const gt4_race_run *r)
{
    return r ? r->player_fail_running : 0;
}

uint32_t gt4_race_run_player_fail_time(const gt4_race_run *r)
{
    return r ? r->player_fail_time : 0;
}

int gt4_race_run_player_place(const gt4_race_run *r)
{
    if (!r || !r->phantom_count)
        return -1;
    build_classification((gt4_race_run *)r);
    for (int k = 0; k < r->class_n; k++)
        if (r->entrants[r->class_order[k]].id == 0)
            return k;
    return -1;
}

void gt4_race_run_set_entrant_identity(gt4_race_run *r, int slot, const char *name, uint32_t color)
{
    if (!r || slot < 0 || slot >= MOON_MAX_CARS)
        return;
    snprintf(r->entrant_name[slot], sizeof r->entrant_name[slot], "%s", name ? name : "");
    r->entrant_color[slot] = color;
}

/* The native minimum for the cross-conductor pair: the guest's car-to-car
   collision is conductor-scoped (walls.c hulls are indexed inside one
   conductor), so test each official x phantom pair in track space, move
   them apart and exchange the closing velocity with the game's own
   restitution (0x00846630, measured 0.5). */
static void contact_body_speed(uint32_t car, float vx, float vy)
{
    uint8_t *car_p = gt4_car_host(car);
    float fx = GT4C_F32(car_p, CAR_MATRIX), fy = GT4C_F32(car_p, (CAR_MATRIX + 4));
    float rx = GT4C_F32(car_p, (CAR_MATRIX + 0xc)), ry = GT4C_F32(car_p, (CAR_MATRIX + 0x10));
    GT4C_F32(car_p, CAR_SPEED) = vx * fx + vy * fy;
    GT4C_F32(car_p, CAR_LAT_SPEED) = vx * rx + vy * ry;
    GT4C_F32(car_p, CAR_ABS_SPEED) = shz_sqrtf(vx * vx + vy * vy);
}

static float contact_hull_radius(uint32_t car)
{
    uint8_t *car_p = gt4_car_host(car);
    uint32_t p = GT4C_U32(car_p, CAR_PARAMS);
    float w = GT4_F32(p), hl = GT4_F32(p + 8) * .5f;
    return shz_sqrtf(w * w + hl * hl);
}

/* One cross-conductor pair. The guest solver only sees the six cars inside
   one conductor; this is our box approximation for the pairs it cannot see. */
static int phantom_contact_pair(gt4_race_run *r, uint32_t ca, uint32_t cb, int ia, int ib,
                                const char *kind, float e)
{
    if (GT4_U8(ca + CAR_5B6) || GT4_U8(cb + CAR_5B6))
        return 0;
    float course_a0 = GT4_F32(ca + CAR_FIELD_COURSE_DISTANCE);
    float course_b0 = GT4_F32(cb + CAR_FIELD_COURSE_DISTANCE);
    float dx = GT4_F32(cb + CAR_POSITION) - GT4_F32(ca + CAR_POSITION);
    float dy = GT4_F32(cb + CAR_POSITION + 4) - GT4_F32(ca + CAR_POSITION + 4);
    float dz = GT4_F32(cb + CAR_POSITION + 8) - GT4_F32(ca + CAR_POSITION + 8);
    if (shz_fabsf(dz) > 2.f)
        return 0;
    float ra = contact_hull_radius(ca), rb = contact_hull_radius(cb);
    float d = shz_sqrtf(dx * dx + dy * dy);
    if (d >= ra + rb || d < .05f)
        return 0;
    uint32_t params_a = GT4_U32(ca + CAR_PARAMS), params_b = GT4_U32(cb + CAR_PARAMS);
    float hw_a = GT4_F32(params_a), hl_a = GT4_F32(params_a + 8) * .5f;
    float hw_b = GT4_F32(params_b), hl_b = GT4_F32(params_b + 8) * .5f;
    float afx = GT4_F32(ca + CAR_MATRIX), afz = GT4_F32(ca + CAR_MATRIX + 8);
    float asx = GT4_F32(ca + CAR_MATRIX + 0xc), asz = GT4_F32(ca + CAR_MATRIX + 0x10);
    float bfx = GT4_F32(cb + CAR_MATRIX), bfz = GT4_F32(cb + CAR_MATRIX + 8);
    float bsx = GT4_F32(cb + CAR_MATRIX + 0xc), bsz = GT4_F32(cb + CAR_MATRIX + 0x10);
    const float axes[4][2] = {{afx, afz}, {asx, asz}, {bfx, bfz}, {bsx, bsz}};
    float best = 1e30f, nx = 0, ny = 0;
    for (int k = 0; k < 4; k++) {
        float ax = axes[k][0], ay = axes[k][1];
        float al = shz_sqrtf(ax * ax + ay * ay);
        if (al < .001f)
            continue;
        ax /= al;
        ay /= al;
        float proj = shz_fabsf(dx * ax + dy * ay);
        float ea = hw_a * shz_fabsf(afx * ax + afz * ay) + hl_a * shz_fabsf(asx * ax + asz * ay);
        float eb = hw_b * shz_fabsf(bfx * ax + bfz * ay) + hl_b * shz_fabsf(bsx * ax + bsz * ay);
        float overlap = ea + eb - proj;
        if (overlap <= 0)
            return 0;
        if (overlap < best) {
            best = overlap;
            nx = dx * ax + dy * ay >= 0 ? ax : -ax;
            ny = dx * ax + dy * ay >= 0 ? ay : -ay;
        }
    }
    float ob[3], pb[3];
    for (int k = 0; k < 3; k++) {
        ob[k] = GT4_F32(ca + CAR_POSITION + (uint32_t)k * 4);
        pb[k] = GT4_F32(cb + CAR_POSITION + (uint32_t)k * 4);
    }
    for (int k = 0; k < 3; k++) {
        float n = k == 0 ? nx : k == 1 ? ny : 0.f, half = n * best * .5f;
        GT4_F32(ca + CAR_POSITION + (uint32_t)k * 4) = ob[k] - half;
        GT4_F32(cb + CAR_POSITION + (uint32_t)k * 4) = pb[k] + half;
        GT4_F32(ca + CAR_REF_A + (uint32_t)k * 4) -= half;
        GT4_F32(ca + CAR_REF_B + (uint32_t)k * 4) -= half;
        GT4_F32(ca + CAR_REF_A_PREV + (uint32_t)k * 4) -= half;
        GT4_F32(ca + CAR_REF_B_PREV + (uint32_t)k * 4) -= half;
        GT4_F32(cb + CAR_REF_A + (uint32_t)k * 4) += half;
        GT4_F32(cb + CAR_REF_B + (uint32_t)k * 4) += half;
        GT4_F32(cb + CAR_REF_A_PREV + (uint32_t)k * 4) += half;
        GT4_F32(cb + CAR_REF_B_PREV + (uint32_t)k * 4) += half;
    }
    float vox = GT4_F32(ca + CAR_VELOCITY), voy = GT4_F32(ca + CAR_VELOCITY + 4);
    float vpx = GT4_F32(cb + CAR_VELOCITY), vpy = GT4_F32(cb + CAR_VELOCITY + 4);
    float vrel = (vpx - vox) * nx + (vpy - voy) * ny, impulse = 0;
    if (vrel < 0) {
        float mo = GT4_F32(params_a + 0x48), mp = GT4_F32(params_b + 0x48);
        if (!(mo > 0))
            mo = 1;
        if (!(mp > 0))
            mp = 1;
        impulse = -(1.f + e) * vrel / (1.f / mo + 1.f / mp);
        vox -= impulse / mo * nx;
        voy -= impulse / mo * ny;
        vpx += impulse / mp * nx;
        vpy += impulse / mp * ny;
        GT4_F32(ca + CAR_VELOCITY) = vox;
        GT4_F32(ca + CAR_VELOCITY + 4) = voy;
        GT4_F32(cb + CAR_VELOCITY) = vpx;
        GT4_F32(cb + CAR_VELOCITY + 4) = vpy;
        contact_body_speed(ca, vox, voy);
        contact_body_speed(cb, vpx, vpy);
    }
    if (getenv("MOON_PHANTOM_CONTACT_TRACE")) {
        float q108_a = 0, q108_b = 0;
        gt4_session(GT4_U32(ca + CAR_SESSION), 0x108, ca, 0, 0, 0, 0, &q108_a);
        gt4_session(GT4_U32(cb + CAR_SESSION), 0x108, cb, 0, 0, 0, 0, &q108_b);
        fprintf(stderr,
                "phantom contact: pair=%s a=%d b=%d before=(%.3f,%.3f,%.3f)/(%.3f,%.3f,%.3f) "
                "after=(%.3f,%.3f,%.3f)/(%.3f,%.3f,%.3f) sep=%.3f radii=%.3f+%.3f "
                "vrel=%.3f impulse=%.3f e=%.3f "
                "course_a=(%.3f->%.3f) course_b=(%.3f->%.3f) q108_a=%.3f q108_b=%.3f\n",
                kind, ia, ib, ob[0], ob[1], ob[2], pb[0], pb[1], pb[2],
                GT4_F32(ca + CAR_POSITION), GT4_F32(ca + CAR_POSITION + 4),
                GT4_F32(ca + CAR_POSITION + 8), GT4_F32(cb + CAR_POSITION),
                GT4_F32(cb + CAR_POSITION + 4), GT4_F32(cb + CAR_POSITION + 8), d, ra, rb,
                vrel, impulse, e, course_a0, GT4_F32(ca + CAR_FIELD_COURSE_DISTANCE), course_b0,
                GT4_F32(cb + CAR_FIELD_COURSE_DISTANCE), q108_a, q108_b);
    }
    return 1;
}

static void phantom_contacts(gt4_race_run *r)
{
    if (!r || !r->phantom_count || r->native_phantoms)
        return;
    float e = GT4_F32(0x00846630u);
    if (!(e >= 0.f && e <= 1.f))
        e = 0.5f;
    for (int i = 0; i < r->cars; i++) {
        uint32_t co = r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)i * CAR_SIZE;
        for (int j = 0; j < r->phantom_count; j++)
            phantom_contact_pair(r, co, r->phantom_car[j], i, j,
                                 i == 0 ? "player-phantom" : "official-phantom", e);
    }
    for (int i = 0; i < r->phantom_count; i++)
        for (int j = i + 1; j < r->phantom_count; j++)
            phantom_contact_pair(r, r->phantom_car[i], r->phantom_car[j], i, j,
                                 "phantom-phantom", e);
}

static int native_pick_line(gt4_race_run *r)
{
    uint32_t lines = r->cond + CONDUCTOR_FIELD_LINES_U;
    int table = gt4_ai_line_table_count(lines);
    if (table < 1) {
        fprintf(stderr, "phantom line: course=%s table=0 none usable\n", r->course);
        return -1;
    }
    enum { CAP = 20000 };
    gt4_ai_line_point *pts = calloc(CAP, sizeof *pts);
    if (!pts)
        return -1;
    for (int i = table - 1; i >= 0; i--) {
        int active = -1;
        int points = gt4_ai_line_export(lines, i, pts, CAP, &active);
        if (points > 0) {
            r->phantom_line = active;
            r->phantom_line_points = points;
            r->phantom_line2 = -1;
            for (int k = table - 1; k >= 0; k--) {
                float q[3];
                if (k != active &&
                    gt4_line_course_point(r->cond + CONDUCTOR_FIELD_LINES_U, k, 0.f, q)) {
                    r->phantom_line2 = k;
                    break;
                }
            }
            fprintf(stderr, "phantom line: course=%s table=%d used=%d points=%d\n", r->course,
                    table, active, points);
            free(pts);
            return active;
        }
    }
    free(pts);
    fprintf(stderr, "phantom line: course=%s table=%d none usable\n", r->course, table);
    return -1;
}

static int phantom_official_pose(gt4_race_run *r, int i, float out[3], float *heading)
{
    int official = r->cars;
    uint32_t car = 0;
    if (official > 0)
        car = r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)(i % official) * CAR_SIZE;
    else if (gt4_race_run_car(r, 0))
        car = r->cond + CONDUCTOR_FIELD_CARS_U;
    if (!car)
        return 0;
    out[0] = GT4_F32(car + CAR_POSITION);
    out[1] = GT4_F32(car + CAR_POSITION + 8);
    out[2] = -GT4_F32(car + CAR_POSITION + 4);
    if (heading)
        *heading = GT4_F32(car + CAR_BLOCK_HEADING);
    return 1;
}

static void phantom_log_method(gt4_race_run *r, int method)
{
    if (r->phantom_method_logged && r->phantom_method == method)
        return;
    static const char *names[] = {"line", "lines", "grid", "player"};
    fprintf(stderr, "phantom place: course=%s method=%s\n", r->course, names[method]);
    r->phantom_method = method;
    r->phantom_method_logged = 1;
}

/* The line's own corner cap: the heading change between the tangent at
   dist and the tangent 15 m later gives the radius, v = sqrt(a*r). */
static float native_phantom_corner_cap(const gt4_race_run *r, int line, float dist)
{
    if (!r || line < 0)
        return 1e9f;
    float a[3], b[3], c[3];
    uint32_t lines = r->cond + CONDUCTOR_FIELD_LINES_U;
    if (!gt4_line_course_point(lines, line, dist, a) ||
        !gt4_line_course_point(lines, line, dist + 7.5f, b) ||
        !gt4_line_course_point(lines, line, dist + 15.f, c))
        return 1e9f;
    float h0 = shz_atan2f(b[0] - a[0], b[1] - a[1]);
    float h1 = shz_atan2f(c[0] - b[0], c[1] - b[1]);
    float dh = shz_fabsf(remainderf(h1 - h0, 6.2831853f));
    if (dh < 1e-4f)
        return 1e9f;
    float radius = 7.5f / dh;
    return shz_sqrtf(14.f * radius);
}

static void native_phantom_pace_report(gt4_race_run *r)
{
    if (!r || r->phantom_pace_logged || !r->phantom_pace_samples)
        return;
    r->phantom_pace_logged = 1;
    fprintf(stderr,
            "phantom pace: course=%s min=%.1f avg=%.1f max=%.1f violations=%u\n",
            r->course, r->phantom_pace_min, r->phantom_pace_sum / r->phantom_pace_samples,
            r->phantom_pace_max, r->phantom_pace_violations);
}

static void native_phantom_ground_report(gt4_race_run *r)
{
    if (r && r->native_phantoms && r->phantom_count)
        fprintf(stderr, "phantom ground: max_dy=%.3f\n", r->phantom_ground_max);
}

static void native_phantoms_step(gt4_race_run *r)
{
    if (!r || !r->native_phantoms || !r->phantom_count)
        return;
    if (r->phantom_line < 0 && !getenv("MOON_PHANTOM_NO_LINE"))
        native_pick_line(r);
    int go = gt4_race_run_countdown(r, 0) <= 0;
    float len = native_course_length(r->cond);
    int laps = (int)gt4_session(r->cond, 0x128, 0, 0, 0, 0, 0, NULL);
    if (!(len > 1.f))
        return;
    const float dt = 1.f / 60.f;
    const char *speed_env = getenv("MOON_PHANTOM_SPEED");
    float base_speed = speed_env ? (float)atof(speed_env) : 45.f;
    if (!(base_speed > 0.f))
        base_speed = 45.f;
    for (int i = 0; i < r->phantom_count; i++) {
        if (r->native[i].finished)
            continue;
        float target = base_speed + (float)(i % 9) * 1.5f;
        if (!getenv("MOON_PHANTOM_NO_LINE") && r->phantom_line >= 0)
            r->phantom_cap[i] =
                native_phantom_corner_cap(r, r->phantom_line, r->native[i].dist);
        else
            r->phantom_cap[i] = 1e9f;
        if (r->phantom_cap[i] < target)
            target = r->phantom_cap[i];
        int blocked = 0;
        for (int j = 0; j < r->phantom_count; j++) {
            if (j == i || r->native[j].finished)
                continue;
            float gap = r->native[j].dist - r->native[i].dist;
            if (gap > 0 && gap < 12.f) {
                blocked = 1;
                break;
            }
        }
        if (blocked)
            target *= 0.65f;
        if (target < 4.f)
            target = 4.f;
        if (go) {
            float speed = r->native[i].speed;
            float accel = 7.5f * (1.f - shz_fminf(1.f, speed / shz_fmaxf(target, 1.f)));
            if (accel < 1.f)
                accel = 1.f;
            speed += accel * dt;
            if (speed > target)
                speed = target;
            if (speed > r->phantom_cap[i])
                speed = r->phantom_cap[i];
            r->native[i].speed = speed;
            r->native[i].dist += r->native[i].speed * dt;
            if (r->native[i].dist >= len) {
                r->native[i].dist -= len;
                r->native[i].lap++;
                if (laps > 0 && r->native[i].lap > laps) {
                    r->native[i].finished = 1;
                    r->native[i].finish_time =
                        GT4_U32(r->cond + CONDUCTOR_FIELD_RACE_CLOCK_U) / 3u;
                    r->native[i].speed = 0;
                }
            }
        } else
            r->native[i].speed = 0;
        float p0[3], p1[3], p0p[3], p1p[3];
        int method = -1;
        int line = r->phantom_line;
        if (!getenv("MOON_PHANTOM_NO_LINE") && line >= 0 &&
            gt4_line_course_point(r->cond + CONDUCTOR_FIELD_LINES_U, line, r->native[i].dist,
                                  p0p)) {
            method = 0;
        } else if (!getenv("MOON_PHANTOM_NO_LINE") && r->phantom_line2 >= 0 &&
                   gt4_line_course_point(r->cond + CONDUCTOR_FIELD_LINES_U, r->phantom_line2,
                                         r->native[i].dist, p0p)) {
            line = r->phantom_line2;
            method = 1;
        } else {
            float h = 0;
            if (phantom_official_pose(r, i, p0, &h)) {
                method = 2;
                r->native[i].heading = h;
                r->native[i].pos[0] = p0[0] + (float)(i % 3 - 1);
                r->native[i].pos[1] = p0[1];
                r->native[i].pos[2] = p0[2];
                phantom_log_method(r, method);
                continue;
            }
            if (gt4_race_run_car(r, 0)) {
                uint32_t pc = r->cond + CONDUCTOR_FIELD_CARS_U;
                r->native[i].pos[0] = GT4_F32(pc + CAR_POSITION);
                r->native[i].pos[1] = GT4_F32(pc + CAR_POSITION + 8);
                r->native[i].pos[2] = -GT4_F32(pc + CAR_POSITION + 4) - 2.f;
                r->native[i].heading = GT4_F32(pc + CAR_BLOCK_HEADING);
                phantom_log_method(r, 3);
            }
            continue;
        }
        phantom_log_method(r, method);
        p0[0] = p0p[0];
        p0[1] = p0p[2];
        p0[2] = -p0p[1];
        if (!gt4_line_course_point(r->cond + CONDUCTOR_FIELD_LINES_U, line,
                                   r->native[i].dist + 3.f, p1p))
            memcpy(p1p, p0p, sizeof p1p);
        p1[0] = p1p[0];
        p1[1] = p1p[2];
        p1[2] = -p1p[1];
        float dx = p1[0] - p0[0], dz = p1[2] - p0[2], n = shz_sqrtf(dx * dx + dz * dz);
        if (n > 1e-4f) {
            dx /= n;
            dz /= n;
        } else {
            dx = 0;
            dz = -1;
        }
        r->native[i].heading = shz_atan2f(dx, -dz);
        r->native[i].pos[0] = p0[0] - dz * r->native[i].lateral;
        r->native[i].pos[1] = p0[1];
        r->native[i].pos[2] = p0[2] + dx * r->native[i].lateral;
        uint32_t ground_car = gt4_race_run_car(r, 0);
        if (ground_car) {
            float ground_y = GT4_F32(ground_car + CAR_POSITION + 4);
            float dy = shz_fabsf(r->native[i].pos[1] - ground_y);
            if (dy > r->phantom_ground_max)
                r->phantom_ground_max = dy;
            r->native[i].pos[1] = ground_y;
        }
        uint32_t player_car = gt4_race_run_car(r, 0);
        float px = 0, pz = 0;
        if (player_car && gt4_race_run_xy(r, 0, &px, &pz)) {
            float dxp = r->native[i].pos[0] - px;
            float dzp = r->native[i].pos[2] - pz;
            float d = shz_sqrtf(dxp * dxp + dzp * dzp);
            if (d < 2.5f) {
                r->native[i].dist -= 1.f;
                r->native[i].speed *= .35f;
                GT4_F32(player_car + CAR_ABS_SPEED) *= .65f;
                GT4_F32(player_car + CAR_FIELD_COURSE_DISTANCE) -= .5f;
                if (!r->phantom_contact_logged[i]) {
                    r->phantom_contact_logged[i] = 1;
                    fprintf(stderr, "phantom contact: i=%d\n", i);
                }
            } else
                r->phantom_contact_logged[i] = 0;
        }
        for (int j = i + 1; j < r->phantom_count; j++) {
            float ddx = r->native[i].pos[0] - r->native[j].pos[0];
            float ddz = r->native[i].pos[2] - r->native[j].pos[2];
            if (ddx * ddx + ddz * ddz < 2.2f * 2.2f) {
                r->native[j].dist -= .8f;
                r->native[j].speed *= .5f;
                if (!r->phantom_contact_logged[j]) {
                    r->phantom_contact_logged[j] = 1;
                    fprintf(stderr, "phantom contact: i=%d\n", j);
                }
            }
        }
    }
    if (go && r->phantom_count && r->frames % 60 == 0) {
        for (int i = 0; i < r->phantom_count; i++) {
            float kmh = r->native[i].speed * 3.6f;
            if (r->native[i].speed > r->phantom_cap[i] * 1.02f)
                r->phantom_pace_violations++;
            if (!r->phantom_pace_samples || kmh < r->phantom_pace_min)
                r->phantom_pace_min = kmh;
            if (kmh > r->phantom_pace_max)
                r->phantom_pace_max = kmh;
            r->phantom_pace_sum += kmh;
            r->phantom_pace_samples++;
        }
    }
    if (go && r->phantom_count && r->frames <= 300 && r->frames % 30 == 0) {
        float kmh = r->native[0].speed * 3.6f;
        if (r->frames >= 30) {
            float acc = (kmh - r->phantom_accel_prev_kmh) / .5f / 3.6f;
            if (acc > r->phantom_accel_peak) {
                r->phantom_accel_peak = acc;
                r->phantom_accel_peak_frame = r->frames;
            }
        }
        r->phantom_accel_prev_kmh = kmh;
        fprintf(stderr, "phantom accel: t=%.1f kmh=%.1f\n", r->frames / 60.f, kmh);
        if (r->frames == 300)
            fprintf(stderr, "phantom accel peak=%.1f m/s2 at t=%.1f\n",
                    r->phantom_accel_peak, r->phantom_accel_peak_frame / 60.f);
    }
    if (go && r->phantom_count && r->frames % 120 == 0) {
        float kmh = r->native[0].speed * 3.6f;
        fprintf(stderr, "phantom trace: frame=%u car=0 kmh=%.1f cap=%.1f\n", r->frames, kmh,
                r->phantom_cap[0] * 3.6f);
    }
    if (go && r->frames == 3600)
        native_phantom_pace_report(r);
}

static void phantom_hold_start(gt4_race_run *r)
{
    for (int i = 0; i < r->phantom_count; i++) {
        uint32_t car = r->phantom_car[i];
        uint8_t *car_p = gt4_car_host(car);
        for (int k = 0; k < 3; k++) {
            GT4C_F32(car_p, (CAR_POSITION + (uint32_t)k * 4)) = r->phantom_start[i][k];
            GT4C_F32(car_p, (CAR_REF_A + (uint32_t)k * 4)) = r->phantom_refs[i][k];
            GT4C_F32(car_p, (CAR_REF_B + (uint32_t)k * 4)) = r->phantom_refs[i][3 + k];
            GT4C_F32(car_p, (CAR_REF_A_PREV + (uint32_t)k * 4)) = r->phantom_refs[i][6 + k];
            GT4C_F32(car_p, (CAR_REF_B_PREV + (uint32_t)k * 4)) = r->phantom_refs[i][9 + k];
            GT4C_F32(car_p, (CAR_VELOCITY + (uint32_t)k * 4)) = 0;
        }
        for (int k = 0; k < 18; k++)
            GT4C_F32(car_p, (CAR_MATRIX + (uint32_t)k * 4)) = r->phantom_matrix[i][k];
        GT4C_F32(car_p, CAR_BLOCK_HEADING) = r->phantom_heading[i];
        GT4C_F32(car_p, CAR_SPEED) = 0;
        GT4C_F32(car_p, CAR_LAT_SPEED) = 0;
        GT4C_F32(car_p, CAR_ABS_SPEED) = 0;
        GT4C_F32(car_p, CAR_FIELD_COURSE_DISTANCE) = r->phantom_dist0[i];
    }
    for (int s = 0; s < phantom_shards_needed(r->phantom_count); s++) {
        uint32_t cond = phantom_shard_cond(s);
        w32(cond + CONDUCTOR_FIELD_RACE_CLOCK_U,
            GT4_U32(COND + CONDUCTOR_FIELD_RACE_CLOCK_U));
        w32(cond + CONDUCTOR_FIELD_RUNNING_CLOCK_U,
            GT4_U32(COND + CONDUCTOR_FIELD_RUNNING_CLOCK_U));
    }
}

/* Feed each phantom the real car directly ahead in the last merged order:
   its speed caps the phantom's target (ai.c's 0x51 read) and the gap sets
   the 0x43 penalty. We write 0x51 before the step, so the driver model in
   that step reads the bridge; the conductor's own car-vs-car may overwrite
   it later in the step, but the next frame rewrites it. */
static void phantom_bridge_update(gt4_race_run *r)
{
    phantom_bridge_run = r;
    if (!r || r->native_phantoms || r->phantom_count <= 0)
        return;
    int official = r->cars;
    for (int j = 0; j < r->phantom_count; j++) {
        uint32_t car = r->phantom_car[j];
        uint8_t *car_p = gt4_car_host(car);
        r->phantom_rival_valid[j] = 0;
        r->phantom_rival_gap_i[j] = 0;
        r->phantom_rival_speed[j] = 0.f;
        if (!car)
            continue;
        int id = official + j;
        if (r->class_n <= 0 || id >= r->class_n) {
            GT4C_U8(car_p, (CAR_FIELD_DRIVER_MODEL + 0x51)) = 0xff;
            continue;
        }
        gt4_race_entrant *e = &r->entrants[id];
        gt4_race_entrant *ahead = NULL;
        for (int k = 0; k < r->class_n; k++) {
            gt4_race_entrant *o = &r->entrants[r->class_order[k]];
            if (o->place == e->place - 1) {
                ahead = o;
                break;
            }
        }
        if (e->place <= 1 || !ahead || !ahead->car || ahead->finished) {
            GT4C_U8(car_p, (CAR_FIELD_DRIVER_MODEL + 0x51)) = 0xff;
            continue;
        }
        {
            float gap = ahead->progress - e->progress;
            float my_speed = GT4C_F32(car_p, CAR_SPEED);
            float ahead_speed = GT4_F32(ahead->car + CAR_SPEED);
            uint32_t pobj = car + CAR_FIELD_DRIVER_MODEL;
            /* R10: the phantom conductor follows a slower car at a
               speed-scaled headway (0.5 s, min 8 m) instead of the disc's
               fixed 5 m, so a same-pace train opens out a little instead of
               drafting nose-to-tail. It only ever *caps* the phantom's
               target; it never raises it. MOON_R10_HEADWAY sets the time in
               seconds (0 restores the disc's fixed 5 m for an A/B). */
            int near;
            float sec = 0.5f;
            const char *hw = getenv("MOON_R10_HEADWAY");
            if (hw && *hw)
                sec = (float)atof(hw);
            if (sec > 0.f) {
                float headway = my_speed * sec;
                if (headway < 8.f)
                    headway = 8.f;
                else if (headway > 45.f)
                    headway = 45.f;
                near = gap > 0.f && gap < headway;
            } else
                near = gap > 0.f && gap <= 5.f && my_speed > ahead_speed;
            if (near && r->ai_last_decision[id] != GT4_AI_OVERTAKE) {
                r->phantom_rival_valid[j] = 1;
                r->phantom_rival_gap_i[j] = (int)(gap + 0.5f);
                r->phantom_rival_speed[j] = ahead_speed;
                GT4_U8(pobj + 0x51) = 0;
            } else {
                /* R11: when the craft layer has decided this phantom should
                   overtake (room found), it is not capped to the car ahead —
                   the same escape an official gets from the sight bridge.
                   Without a decision (layer off) this is the old cap. */
                GT4_U8(pobj + 0x51) = 0xff;
            }
        }
    }
}

#define MOON_AI_SETTINGS 0x00623e50u

static void phantom_settings_dump(const char *when)
{
    fprintf(stderr,
            "ai settings %s: +24=%08x +44=%08x +5c=%08x +64=%08x +67=%08x +74=%08x "
            "+78=%08x +7c=%08x +80=%08x +bc=%08x +dc=%08x +e8=%08x\n",
            when, GT4_U32(MOON_AI_SETTINGS + 0x24), GT4_U32(MOON_AI_SETTINGS + 0x44),
            GT4_U32(MOON_AI_SETTINGS + 0x5c), GT4_U32(MOON_AI_SETTINGS + 0x64),
            GT4_U32(MOON_AI_SETTINGS + 0x67), GT4_U32(MOON_AI_SETTINGS + 0x74),
            GT4_U32(MOON_AI_SETTINGS + 0x78), GT4_U32(MOON_AI_SETTINGS + 0x7c),
            GT4_U32(MOON_AI_SETTINGS + 0x80), GT4_U32(MOON_AI_SETTINGS + 0xbc),
            GT4_U32(MOON_AI_SETTINGS + 0xdc), GT4_U32(MOON_AI_SETTINGS + 0xe8));
}

static void phantom_profile_line(const char *kind, int idx, uint32_t car)
{
    uint8_t *car_p = gt4_car_host(car);
    uint32_t sess = GT4C_U32(car_p, CAR_SESSION);
    int player = (int)GT4C_U8(car_p, CAR_PLAYER);
    uint32_t prof = GT4_U32(sess + 0x10024u + (uint32_t)player * 4u);
    uint32_t params = GT4C_U32(car_p, CAR_PARAMS);
    uint8_t *params_p = (uint8_t *)gt4_ptr(params);
    fprintf(stderr,
            "%s i=%d car=%08x player=%d prof=%08x "
            "p18=%08x p1c=%08x p20=%08x p60=%08x p64=%08x p67=%08x p6c=%08x p70=%08x "
            "p74=%08x p78=%08x p7c=%08x p80=%08x pbc=%08x "
            "par31=%08x par32=%08x par54=%08x par103c=%08x par106c=%08x par1070=%08x "
            "par1084=%08x\n",
            kind, idx, car, player, prof, GT4_U32(prof + 0x18), GT4_U32(prof + 0x1c),
            GT4_U32(prof + 0x20), GT4_U32(prof + 0x60), GT4_U32(prof + 0x64),
            GT4_U32(prof + 0x67), GT4_U32(prof + 0x6c), GT4_U32(prof + 0x70),
            GT4_U32(prof + 0x74), GT4_U32(prof + 0x78), GT4_U32(prof + 0x7c),
            GT4_U32(prof + 0x80), GT4_U32(prof + 0xbc), GT4C_U32(params_p, 0x31),
            GT4C_U32(params_p, 0x32), GT4C_U32(params_p, 0x54), GT4C_U32(params_p, 0x103c),
            GT4C_U32(params_p, 0x106c), GT4C_U32(params_p, 0x1070), GT4C_U32(params_p, 0x1084));
}

static void phantom_profile_dump(gt4_race_run *r)
{
    fprintf(stderr, "phantom profile dump f=%u\n", r->frames);
    for (int i = 0; i < r->cars; i++)
        phantom_profile_line("official", i,
                             r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)i * CAR_SIZE);
    for (int j = 0; j < r->phantom_count; j++)
        phantom_profile_line("phantom", j, r->phantom_car[j]);
    fprintf(stderr,
            "profile table official: %08x %08x %08x %08x %08x %08x\n",
            GT4_U32(r->cond + 0x10024u), GT4_U32(r->cond + 0x10024u + 4u),
            GT4_U32(r->cond + 0x10024u + 8u), GT4_U32(r->cond + 0x10024u + 12u),
            GT4_U32(r->cond + 0x10024u + 16u), GT4_U32(r->cond + 0x10024u + 20u));
    fprintf(stderr, "profile table phantom : %08x %08x %08x %08x %08x %08x\n",
            GT4_U32(PHANTOM_COND + 0x10024u), GT4_U32(PHANTOM_COND + 0x10024u + 4u),
            GT4_U32(PHANTOM_COND + 0x10024u + 8u), GT4_U32(PHANTOM_COND + 0x10024u + 12u),
            GT4_U32(PHANTOM_COND + 0x10024u + 16u), GT4_U32(PHANTOM_COND + 0x10024u + 20u));
}

/* Measurement only: official 5 vs phantom 0, the same car in the same
   event, every 30 frames and on every corner-state change. */
static void phantom_side_trace(gt4_race_run *r)
{
    static int prev_state[2] = {-1, -1};
    static float prev_ratio[2] = {-1e9f, -1e9f};
    if (!r || r->phantom_count < 1 || r->cars < 6)
        return;
    uint32_t cars[2];
    cars[0] = r->cond + CONDUCTOR_FIELD_CARS_U + 5u * CAR_SIZE;
    cars[1] = r->phantom_car[0];
    for (int k = 0; k < 2; k++) {
        uint32_t car = cars[k], b = car + CAR_POSITION, obj = car + CAR_FIELD_DRIVER_MODEL;
        uint8_t *car_p = gt4_car_host(car);
        int player = (int)GT4C_U8(car_p, CAR_PLAYER);
        float ratio = GT4_F32(0x01eeffa0u + (uint32_t)player * 4u);
        int st = (int)GT4_U8(obj + 0x1e);
        int changed = st != prev_state[k] || shz_fabsf(ratio - prev_ratio[k]) > 1e-4f;
        if (!(r->frames % 30 == 0) && !changed)
            continue;
        prev_state[k] = st;
        prev_ratio[k] = ratio;
        fprintf(stderr,
                "side f=%u kind=%s dist=%.2f speed=%.2f thr=%.3f "
                "st1b=%u st1c=%u st1d=%u st1e=%u st1f=%u g4af=%d s49=%d s4a=%d s4b=%d s4c=%d "
                "t18=%u g43=%d w44=%.2f r51=%d "
                "f58=%.2f f5c=%.2f u67=%u g74=%.2f g78=%.2f "
                "ratio=%.3f cruise=%.2f target=%.2f throttle=%.3f lead=%u fd8=%.2f\n",
                r->frames, k ? "phantom" : "official",
                GT4C_F32(car_p, CAR_FIELD_COURSE_DISTANCE), GT4C_F32(car_p, CAR_SPEED),
                GT4_F32(b + CAR_BLOCK_THROTTLE_REQ), GT4_U8(obj + 0x1b), GT4_U8(obj + 0x1c),
                GT4_U8(obj + 0x1d), GT4_U8(obj + 0x1e), GT4_U8(obj + 0x1f),
                (int)(int8_t)GT4C_U8(car_p, (CAR_POSITION + CAR_BLOCK_UNK_4AF)),
                (int)(int8_t)GT4_U8(obj + 0x49),
                (int)(int8_t)GT4_U8(obj + 0x4a), (int)(int8_t)GT4_U8(obj + 0x4b),
                (int)(int8_t)GT4_U8(obj + 0x4c), GT4_U16(obj + 0x18),
                (int)(int8_t)GT4_U8(obj + 0x43),
                GT4_F32(obj + 0x44), (int)(int8_t)GT4_U8(obj + 0x51), GT4_F32(obj + 0x58),
                GT4_F32(obj + 0x5c), GT4_U8(obj + 0x67), GT4_F32(obj + 0x74),
                GT4_F32(obj + 0x78), ratio, GT4_F32(obj + 0x24), GT4_F32(obj + 0x28),
                GT4_F32(obj + 0x34),
                GT4_U16(GT4C_U32(car_p, CAR_SESSION) + 0xf878u + (uint32_t)player * 2u),
                GT4_F32(GT4C_U32(car_p, CAR_PARAMS) + 0xfd8));
    }
}

/* Measurement only (MOON_PHANTOM_TRAFFIC_DUMP): every 120 frames, the
   traffic state the driver model acts on, officials and phantoms side by
   side. No field is written, so the race is unchanged. `cap` mirrors the
   rival-speed cap's guard (ai.c rival != -1 && obj+0x18 < 0x78); `lane` is
   the lane-change hold (>0); overlap is the frames where both are live. */
static float traffic_rival_speed(const gt4_race_run *r, uint32_t car, int phantom, int idx)
{
    uint8_t *car_p = gt4_car_host(car);
    uint32_t obj = car + CAR_FIELD_DRIVER_MODEL;
    if (phantom && idx >= 0 && idx < r->phantom_count && r->phantom_rival_valid[idx] &&
        r->phantom_rival_speed[idx] > 0.f)
        return r->phantom_rival_speed[idx];
    int rival = (int8_t)GT4_U8(obj + 0x51);
    if (rival < 0)
        return -1.f;
    return GT4_F32(GT4C_U32(car_p, CAR_SESSION) + 0x6698u +
                   (uint32_t)(int32_t)rival * CAR_SIZE + 0x640);
}

static void phantom_traffic_dump(gt4_race_run *r)
{
    if (!r || !getenv("MOON_PHANTOM_TRAFFIC_DUMP"))
        return;
    if (r->frames == 0 || r->frames % 120 != 0)
        return;
    for (int k = 0; k < 2; k++) {
        int n = k ? r->phantom_count : r->cars;
        for (int i = 0; i < n; i++) {
            uint32_t car = k ? r->phantom_car[i]
                             : r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)i * CAR_SIZE;
            uint8_t *car_p = gt4_car_host(car);
            if (!car)
                continue;
            uint32_t obj = car + CAR_FIELD_DRIVER_MODEL;
            int rival = (int8_t)GT4_U8(obj + 0x51);
            int t18 = (int)GT4_U16(obj + 0x18);
            /* The phantom driver model reads the bridge's rival, not the
               post-step 0x51 (the conductor's own nearby rewrites that). */
            int cap = k && i < r->phantom_count ? r->phantom_rival_valid[i] : rival != -1;
            int lane = t18 > 0;
            if (!(t18 < 0x78))
                cap = 0;
            fprintf(stderr,
                    "traffic f=%u kind=%s i=%d car=%08x g43=%d w44=%.3f "
                    "s49=%d s4a=%d s4b=%d s4c=%d l1c=%u l1d=%u l1e=%u "
                    "r51=%d rspd=%.2f t18=%d spd=%.2f dist=%.1f cap=%d lane=%d overlap=%d\n",
                    r->frames, k ? "phantom" : "official", i, car,
                    (int)(int8_t)GT4_U8(obj + 0x43), GT4_F32(obj + 0x44),
                    (int)(int8_t)GT4_U8(obj + 0x49), (int)(int8_t)GT4_U8(obj + 0x4a),
                    (int)(int8_t)GT4_U8(obj + 0x4b), (int)(int8_t)GT4_U8(obj + 0x4c),
                    GT4_U8(obj + 0x1c), GT4_U8(obj + 0x1d), GT4_U8(obj + 0x1e), rival,
                    traffic_rival_speed(r, car, k, i), t18, GT4C_F32(car_p, CAR_SPEED),
                    GT4C_F32(car_p, CAR_FIELD_COURSE_DISTANCE), cap, lane, cap && lane);
        }
    }
}

/* Measurement only (MOON_R10_TRACE): per-frame per-car state for the jam
   study, officials and phantoms each in their own conductor. No field is
   written, so the race is unchanged. */
static void r10_gap_trace(gt4_race_run *r)
{
    if (!r || !getenv("MOON_R10_TRACE"))
        return;
    {
        const char *cap = getenv("MOON_R10_FRAMES");
        if (cap && *cap && (int)r->frames > atoi(cap))
            return;
    }
    if (r->frames == 0)
        fprintf(stderr, "r10 len=%.3f cars=%d phantoms=%d\n",
                (double)native_course_length(r->cond), r->cars, r->phantom_count);
    for (int k = 0; k < 2; k++) {
        int n = k ? r->phantom_count : r->cars;
        for (int i = 0; i < n; i++) {
            uint32_t car = k ? r->phantom_car[i]
                             : r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)i * CAR_SIZE;
            uint8_t *car_p = gt4_car_host(car);
            if (!car)
                continue;
            uint32_t obj = car + CAR_FIELD_DRIVER_MODEL;
            fprintf(stderr,
                    "r10 f=%u k=%d i=%d lap=%d d=%.2f spd=%.2f thr=%.3f "
                    "g43=%d r51=%d t18=%u w44=%.3f\n",
                    r->frames, k, i,
                    (int)(int16_t)GT4C_U16(car_p, (CAR_POSITION + CAR_BLOCK_LAP_COUNT)),
                    (double)GT4C_F32(car_p, CAR_FIELD_COURSE_DISTANCE),
                    (double)GT4C_F32(car_p, CAR_SPEED), (double)GT4C_F32(car_p, CAR_THROTTLE_REQ),
                    (int)(int8_t)GT4_U8(obj + 0x43), (int)(int8_t)GT4_U8(obj + 0x51),
                    (unsigned)GT4_U16(obj + 0x18), (double)GT4_F32(obj + 0x44));
        }
    }
}

#define RATE_REC 0x01d00000u  /* the record, the parameters at +0x600 (0x1800) */
#define RATE_GAR 0x01d02000u  /* the garage entry (0x680) */
#define RATE_WEAR 0x01d02800u /* no wear (func_003433E8) */
#define RATE_BUF 0x01d03000u
#define RATE_RACE 0x006203c8u /* D_006203C8: the settings func_00364868 passes */

/* Lab engine swap: one player-only transplant, applied after the race is
   built and before the physics step. No save/UI/credits. */

/* Where the donor's own garage entry lives, and what the swap was, so the audio
   layer can open the donor's engine bank (label + soundNum) for that one car. */
enum { DONOR_REC = 0x01e40000, DONOR_GAR = 0x01e41900, DONOR_WEAR = 0x01e42000,
       DONOR_BUF = 0x01e43000, DONOR_SCRATCH = 0x01e44000 };
static int engine_swap_active;
static uint64_t engine_swap_car;
static uint32_t engine_swap_garage;
uint32_t gt4_race_run_engine_donor_garage(void)
{
    return engine_swap_active ? engine_swap_garage : 0;
}
uint64_t gt4_race_run_engine_donor_car(void)
{
    return engine_swap_active ? engine_swap_car : 0;
}
void gt4_race_run_engine_donor_label(const char *label)
{
    snprintf(engine_req_donor_label, sizeof engine_req_donor_label, "%s", label ? label : "");
    engine_req_donor_key = 0;
    engine_applied = 0;
}
void gt4_race_run_engine_donor_key(uint64_t key)
{
    engine_req_donor_label[0] = 0;
    engine_req_donor_key = key;
    engine_applied = 0;
}
/* Build a full parameter block for any car on the disc from its key, using the
   same pipeline the grid's ratings use. Lab only. */
static int build_donor_params(const gt4_specdb_src *db, uint64_t key, uint32_t *out)
{
    /* Its own scratch: the ratings' block (0x01d00000) is live during a race, and
       borrowing it killed the whole field (0 rpm, car never moved). */
    gt4_ram_map(gt4_phys_ram, DONOR_REC, 0x1800); /* parameters in it are walked by pointer */
    gt4_mem_set(DONOR_GAR, 0, 0x680);
    gt4_mem_set(DONOR_SCRATCH, 0, 0x680);
    if (!gt4_garage_new(DONOR_GAR, key, db, DONOR_SCRATCH))
        return 0;
    gt4_mem_set(DONOR_WEAR, 0, 0x20);
    GT4_U8(DONOR_WEAR + 0x14) = 1;
    gt4_surface_bumps(0);
    gt4_mem_set(DONOR_REC, 0, 0x1800);
    gt4_car_record(DONOR_REC, DONOR_GAR, 0, db);
    gt4_orig_t0 = RATE_RACE;
    gt4_orig_t1 = DONOR_WEAR;
    gt4_car_params(DONOR_REC + 0x600, DONOR_REC, 0, 0, RATE_RACE, DONOR_WEAR, DONOR_BUF);
    *out = DONOR_REC + 0x600;
    return 1;
}
void gt4_race_run_engine_request(int donor, float scale, int redline)
{
    engine_req_donor = donor;
    engine_req_scale = scale > 0.f ? scale : 1.f;
    engine_req_redline = redline;
    engine_applied = 0;
}
void gt4_race_run_engine_apply(gt4_race_run *r)
{
    uint32_t pc, dc, pe, de, psetup, dsetup;
    int donor;
    if (!r || engine_applied ||
        (engine_req_donor < 0 && engine_req_scale == 1.f && engine_req_redline == 0 &&
         engine_req_donor_key == 0))
        return;
    engine_applied = 1;
    pc = gt4_race_run_car(r, 0);
    if (!pc)
        return;
    donor = engine_req_donor;
    if (donor > 0 && donor < gt4_race_run_cars(r)) {
        dc = gt4_race_run_car(r, donor);
        if (dc) {
            pe = GT4_U32(pc + CAR_PARAMS) + PARAMS_ENGINE;
            de = GT4_U32(dc + CAR_PARAMS) + PARAMS_ENGINE;
            gt4_mem_copy(pe, de, 0x100); /* torque/redline/turbo block */
            psetup = entry_at[0] + 0x20;
            dsetup = entry_at[donor] + 0x20;
            gt4_mem_copy(psetup + 0x38, dsetup + 0x38, 8); /* engine key */
            gt4_mem_copy(psetup + 0xb0, dsetup + 0xb0, 8); /* turbine key */
            /* The transmission travels with the engine: without the donor's
               ratios the chassis' own gearing strangles the bigger motor
               (measured: kei + 9000 rpm engine = 68.9 km/h vs 87.2 stock). */
            {
                uint32_t pd = GT4_U32(pc + CAR_PARAMS) + PARAMS_DRIVE;
                uint32_t dd = GT4_U32(dc + CAR_PARAMS) + PARAMS_DRIVE;
                gt4_mem_copy(pd + DRIVE_RATIOS, dd + DRIVE_RATIOS, 0x48);
                GT4_U8(pd + 2) = GT4_U8(dd + 2);
                GT4_U16(pd + DRIVE_CLUTCH_RPM) = GT4_U16(dd + DRIVE_CLUTCH_RPM);
                GT4_U16(pd + 0x2e) = GT4_U16(dd + 0x2e);
                fprintf(stderr, "engine: swap gears player0 <- donor%d gears=%u\n", donor,
                        (unsigned)GT4_U8(pd + 2));
            }
            fprintf(stderr, "engine: swap player0 <- donor%d key=%016llx\n", donor,
                    (unsigned long long)((uint64_t)GT4_U32(psetup + 0x38) |
                                         (uint64_t)GT4_U32(psetup + 0x3c) << 32));
        }
    }
    if (engine_req_donor_key) {
        uint32_t dp = 0;
        if (build_donor_params(&r->db, engine_req_donor_key, &dp)) {
            uint32_t pp = GT4_U32(pc + CAR_PARAMS);
            uint32_t pd = pp + PARAMS_DRIVE, dd = dp + PARAMS_DRIVE;
            gt4_mem_copy(pp + PARAMS_ENGINE, dp + PARAMS_ENGINE, 0x100);
            gt4_mem_copy(pd + DRIVE_RATIOS, dd + DRIVE_RATIOS, 0x48);
            GT4_U8(pd + 2) = GT4_U8(dd + 2);
            GT4_U16(pd + DRIVE_CLUTCH_RPM) = GT4_U16(dd + DRIVE_CLUTCH_RPM);
            GT4_U16(pd + 0x2e) = GT4_U16(dd + 0x2e);
            psetup = entry_at[0] + 0x20;
            /* Slot 0x38 stays the car's OWN engine row, so the audio layer can
               still fetch it; the donor's voice is applied in race_audio.c from
               the donor's garage entry below. Writing the donor's CAR key here
               made the sound fetch return nothing (engine=00000). */
            engine_swap_car = engine_req_donor_key;
            engine_swap_garage = DONOR_GAR;
            engine_swap_active = 1;
            fprintf(stderr, "engine: donor key=%016llx gears=%u\n",
                    (unsigned long long)engine_req_donor_key, (unsigned)GT4_U8(pd + 2));
        } else
            fprintf(stderr, "engine: donor key=%016llx NOT FOUND\n",
                    (unsigned long long)engine_req_donor_key);
    }
    {
        pe = GT4_U32(pc + CAR_PARAMS) + PARAMS_ENGINE;
        if (engine_req_scale != 1.f) {
            /* torque_nm[] is 24 floats at +0x6c (engine.h). The old code walked
               them in 2-byte steps as uint16, i.e. it corrupted the curve rather
               than scaling it: any --engine-scale left the car unable to move. */
            for (int k = 0; k < 24; k++) {
                uint32_t at = pe + 0x6c + (uint32_t)k * 4;
                GT4_F32(at) = GT4_F32(at) * engine_req_scale;
            }
            {
                float rl = (float)GT4_U16(pe + 0xcc) * engine_req_scale;
                GT4_U16(pe + 0xcc) = (uint16_t)(rl < 1000.f ? 1000.f : rl > 20000.f ? 20000.f : rl);
            }
        }
        if (engine_req_redline > 0) {
            int rl = engine_req_redline < 1000 ? 1000 : engine_req_redline > 20000 ? 20000
                                                                                   : engine_req_redline;
            GT4_U16(pe + 0xcc) = (uint16_t)rl;
        }
    }
}
int gt4_race_run_frame(gt4_race_run *r)
{
    static int engine_traced;
    fenv_t env;
    if (!r)
        return 0;
    { /* dev: hold the simulation at one exact frame for a pixel comparison */
        const char *freeze = getenv("MOON_RACE_FREEZE_AT");
        if (freeze && *freeze && r->frames >= (unsigned)strtoul(freeze, NULL, 10))
            return 1;
    }
    if (r->frames == 0 && getenv("MOON_ENGINE_TRACE") && !engine_traced) {
        engine_traced = 1;
        for (int i = 0; i < 6 && i < r->cars; i++) {
            uint32_t c = gt4_race_run_car(r, i), e, setup;
            uint64_t key;
            int sound = 0, peak_k = 0;
            float peak = 0.f;
            if (!c)
                continue;
            e = GT4_U32(c + CAR_PARAMS) + PARAMS_ENGINE;
            setup = entry_at[i] + 0x20;
            key = (uint64_t)GT4_U32(setup + 0x38) | (uint64_t)GT4_U32(setup + 0x3c) << 32;
            if (gt4_phys_specdb && gt4_phys_specdb->row) {
                uint8_t row[0x100];
                if (gt4_phys_specdb->row(gt4_phys_specdb->ctx, (uint32_t)(key >> 32),
                                         (uint32_t)key, 0, row, sizeof row) > 0x18)
                    sound = row[0x18];
            }
            for (int k = 0; k < 24; k++) {
                float t = GT4_F32(e + 0x6c + (uint32_t)k * 4); /* torque_nm[] */
                if (t > peak) {
                    peak = t;
                    peak_k = k;
                }
            }
            fprintf(stderr, "engine: car=%d car_key=%016llx\n", i,
                    (unsigned long long)((uint64_t)GT4_U32(setup) |
                                         (uint64_t)GT4_U32(setup + 4) << 32));
            fprintf(stderr,
                    "engine: car=%d key=%016llx redline=%.0f tq_peak=%.1f@%.0f tq_points=%d "
                    "sound=%u\n",
                    i, (unsigned long long)key, (double)GT4_U16(e + 0xcc), (double)peak,
                    (double)GT4_F32(e + 0x0c + (uint32_t)peak_k * 4), 24, (unsigned)sound);
            if (i == 0)
                fprintf(stderr, "engine: car=0 key_addr=%p bytes=%02x%02x%02x%02x%02x%02x%02x%02x "
                                "torque_addr=%p\n",
                        (void *)(uintptr_t)(setup + 0x38), GT4_U8(setup + 0x38),
                        GT4_U8(setup + 0x39), GT4_U8(setup + 0x3a), GT4_U8(setup + 0x3b),
                        GT4_U8(setup + 0x3c), GT4_U8(setup + 0x3d), GT4_U8(setup + 0x3e),
                        GT4_U8(setup + 0x3f), (void *)(uintptr_t)(e + 0x9c));
        }
    }
    /* Lab instrument: hold the player flat out, so an engine change can be
       measured instead of the autopilot's own speed cap. Never a product path. */
    if (getenv("MOON_LAB_FULL_THROTTLE") && r->frames > 30u) {
        uint32_t c0 = gt4_race_run_car(r, 0);
        if (c0) {
            GT4_F32(c0 + CAR_THROTTLE_REQ) = 1.f;
            GT4_F32(c0 + CAR_THROTTLE) = 1.f;
        }
    }
    if (getenv("MOON_ENGINE_ACCEL_TRACE") && r->frames % 6u == 0u) {
        uint32_t c0 = gt4_race_run_car(r, 0);
        if (c0)
            fprintf(stderr,
                    "eng run: f=%u t=%.2f kmh=%.1f dist=%.2f rpm=%u lim=%u thr=%.2f gear=%u\n",
                    r->frames, (double)r->frames / 60.0,
                    (double)GT4_F32(c0 + CAR_ABS_SPEED) * 3.6,
                    (double)GT4_F32(c0 + CAR_FIELD_COURSE_DISTANCE),
                    (unsigned)GT4_U16(c0 + CAR_ENGINE_RPM), (unsigned)GT4_U8(c0 + CAR_LIMITER),
                    (double)GT4_F32(c0 + CAR_THROTTLE), (unsigned)GT4_U8(c0 + CAR_BLOCK_GEAR));
    }
    fegetenv(&env);
    gt4_phys_fpu_enter();
    /* 00389990 +80..90 -> 003C04E8: transition tick before race step. */
    uint32_t session = GT4_U32(r->cond), dt_bits = 0x3c888888;
    float dt;
    memcpy(&dt, &dt_bits, 4);
    if (gt4_music_fade_step(&GT4_F32(session + 0xd4), dt))
        gt4_race_queue_push(session + 0xf4, 1, 0, 0);
    gt4_race_queue_age(RACE + 0xf4); /* func_00389758 -> 003B75D8: last frame's events age */
    int official_release = gt4_race_run_countdown(r, 0) <= 0;
    if (r->frames == 120 && getenv("MOON_PHANTOM_PROFILE_TRACE"))
        phantom_settings_dump("pre-official");
    gt4_race_before_step(RACE);
    if (r->ai_lab_drive && r->cars > 0) {
        /* --ai-lab: slot 0 is the player's entry, built with the player's
           control mode. The model only drives (target, pedals, brake) when
           that byte is an AI mode, so give it the officials' own mode; the
           host controller is skipped for this car in race_game.c. */
        uint32_t c0 = r->cond + CONDUCTOR_FIELD_CARS_U;
        uint8_t mode = r->cars > 1
                           ? GT4_U8(r->cond + CONDUCTOR_FIELD_CARS_U + CAR_SIZE +
                                    CAR_FIELD_DRIVING_CONTROL_MODE)
                           : 2;
        if (!mode)
            mode = 2;
        if (GT4_U8(c0 + CAR_FIELD_DRIVING_CONTROL_MODE) != mode)
            GT4_U8(c0 + CAR_FIELD_DRIVING_CONTROL_MODE) = mode;
    }
    gt4_race_run_ai_craft(r);
    ai_mistake_step(r, 1.f / 60.f);
    if (r->cars == 2 && GT4_U32(r->cond + CONDUCTOR_FIELD_SESSION_VTABLE) == TT_VT) {
        /* the Time Trial: the ghost's controller around the caller's */
        r->outer = gt4_phys_pad;
        ghost_run = r;
        gt4_phys_pad.read = ghost_read;
        gt4_phys_pad.wheel_state = ghost_wheel;
        gt4_phys_pad.write = ghost_write;
        gt4_tt_ghost = ghost_event;
        gt4_tt_ghost_ctx = r;
        gt4_step(r->cond, 0, STEP_BUF);
        gt4_tt_ghost = NULL;
        gt4_tt_ghost_ctx = NULL;
        gt4_phys_pad = r->outer;
    } else
        gt4_step(r->cond, 0, STEP_BUF);
    if (getenv("MOON_AI_CMP_TRACE")) {
        static uint32_t cmp_start;
        static int cmp_on;
        if (r->frames == 0) {
            cmp_start = 0;
            cmp_on = 0;
        }
        if (official_release) {
            if (!cmp_on && r->cars > 0 &&
                GT4_F32(r->cond + CONDUCTOR_FIELD_CARS_U + CAR_POSITION + CAR_BLOCK_SPEED) > 1.0f) {
                cmp_on = 1;
                cmp_start = r->frames;
            }
            if (r->frames - cmp_start < 7800 && (r->frames - cmp_start) % 60 == 0) {
                for (int k = 0; k < 2 && k < r->cars; k++) {
                    uint32_t car = r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)k * CAR_SIZE;
                    uint32_t obj = car + 0x14u;
                    uint32_t sess = GT4_U32(obj + 0xe4);
                    uint32_t prof = sess ? GT4_U32(sess + 0x10024u +
                                                   GT4_U8(GT4_U32(obj + 0xe8) + CAR_PLAYER) * 4u)
                                         : 0;
                    fprintf(stderr,
                            "ai cmp: car=%d t=%u target=%.2f throttle=%.2f brake=%.2f "
                            "steer=%.2f line=%d prof=%p\n",
                            k, (r->frames - cmp_start) / 60u,
                            (double)GT4_F32(obj + 0x28), (double)GT4_F32(obj + 0x34),
                            (double)GT4_F32(obj + 0x38), (double)GT4_F32(obj + 0x30),
                            (int)GT4_U8(obj + 0x1c), (void *)(uintptr_t)prof);
                    fprintf(stderr,
                            "ai cmp state: car=%d t=%u s18=%u s1b=%u s1c=%u s1d=%u s1e=%u s1f=%u\n",
                            k, (r->frames - cmp_start) / 60u, (unsigned)GT4_U16(obj + 0x18),
                            (unsigned)GT4_U8(obj + 0x1b), (unsigned)GT4_U8(obj + 0x1c),
                            (unsigned)GT4_U8(obj + 0x1d), (unsigned)GT4_U8(obj + 0x1e),
                            (unsigned)GT4_U8(obj + 0x1f));
                    fprintf(stderr,
                            "ai cmp actual: car=%d t=%u thr=%.2f req=%.2f brake=%.2f speed=%.2f "
                            "pit=%u ctrl=%u ai=%u gear=%u prof0=%.2f prof4=%.2f profc=%.2f "
                            "prof64=%.2f prof6c=%.2f\n",
                            k, (r->frames - cmp_start) / 60u,
                            (double)GT4_F32(car + CAR_POSITION + CAR_BLOCK_THROTTLE),
                            (double)GT4_F32(car + CAR_POSITION + CAR_BLOCK_THROTTLE_REQ),
                            (double)GT4_F32(car + CAR_BRAKE_PEDAL),
                            (double)GT4_F32(car + CAR_POSITION + CAR_BLOCK_SPEED),
                            (unsigned)GT4_U8(car + CAR_POSITION + CAR_BLOCK_PIT_LANE_STATE),
                            (unsigned)GT4_U8(car + CAR_POSITION + CAR_BLOCK_DRIVING_CONTROL_MODE),
                            (unsigned)GT4_U8(car + CAR_POSITION + CAR_BLOCK_UNK_4BC),
                            (unsigned)GT4_U8(car + CAR_GEAR),
                            (double)GT4_F32(prof), (double)GT4_F32(prof + 4),
                            (double)GT4_F32(prof + 0xc), (double)GT4_F32(prof + 0x64),
                            (double)GT4_F32(prof + 0x6c));
                }
            }
        }
    }
    if (r->phantom_count) {
        if (r->phantom_rolling_start && !r->phantom_clock_cleared &&
            GT4_U8(r->cond + CONDUCTOR_FIELD_CLOCK_STOPPED_U) == 0) {
            r->phantom_clock_cleared = 1;
            fprintf(stderr, "phantom clock: cleared at f=%u (latched rolling stays on)\n",
                    r->frames);
        }
        if (r->native_phantoms) {
            native_phantoms_step(r);
        } else {
            int rolling = r->phantom_rolling_start;
            phantom_bridge_update(r);
            if (r->frames == 120 && getenv("MOON_PHANTOM_PROFILE_TRACE"))
                phantom_settings_dump("pre-phantom");
            gt4_race_before_step(PHANTOM_RACE);
            gt4_step(r->phantom_cond, 0, STEP_BUF);
            gt4_race_after_step(PHANTOM_RACE);
            /* Each shard is its own six-car conductor; step them all. */
            for (int s = 1; s < phantom_shards_needed(r->phantom_count); s++) {
                uint32_t cond = phantom_shard_cond(s), race = phantom_shard_race(s);
                gt4_race_before_step(race);
                gt4_step(cond, 0, STEP_BUF);
                gt4_race_after_step(race);
            }
            /* No hand placement: the guest's own init put every phantom on
               the extended grid, so hold/step stay on the same pose. */
            /* The phantom conductors need the same race clocks as the real
               one every frame, not only while a standing start is held:
               with a stopped clock their AI drives as if the race has not
               started and the cars crawl. */
            for (int s = 0; s < phantom_shards_needed(r->phantom_count); s++) {
                uint32_t cond = phantom_shard_cond(s);
                w32(cond + CONDUCTOR_FIELD_RACE_CLOCK_U,
                    GT4_U32(COND + CONDUCTOR_FIELD_RACE_CLOCK_U));
                if (!getenv("MOON_PHANTOM_NO_CLOCK_COPY"))
                    w32(cond + CONDUCTOR_FIELD_RUNNING_CLOCK_U,
                        GT4_U32(COND + CONDUCTOR_FIELD_RUNNING_CLOCK_U));
            }
            if (!r->phantom_laps_set) {
                uint16_t lap = GT4_U16(r->cond + CONDUCTOR_FIELD_CARS_U + CAR_POSITION +
                                       CAR_BLOCK_LAP_COUNT);
                for (int i = 0; i < r->phantom_count; i++)
                    GT4_U16(r->phantom_car[i] + CAR_POSITION + CAR_BLOCK_LAP_COUNT) = lap;
                r->phantom_laps_set = 1;
            }
            for (int i = 0; i < r->phantom_count; i++) {
                /* Do NOT overwrite the car's course distance from a session
                   query: session 0x108 returns a different metric (measured
                   717 m for a car the conductor had at ~1708 m), and writing
                   it back left the AI 1.3 km "behind" itself - the phantom
                   then crawled at 0.4 m/s for the whole race. The conductor
                   already updates CAR_FIELD_COURSE_DISTANCE every step, the
                   same way it does for the officials. Only guard against a
                   one-frame zero. */
                uint32_t car = r->phantom_car[i];
                int lap = (int16_t)GT4_U16(car + CAR_POSITION + CAR_BLOCK_LAP_COUNT);
                /* Mirror the officials' lap freeze: race_finish_line() calls
                   gt4_car_finish_drive(), whose CAR_BLOCK_FINISH_DRIVE_STARTED
                   makes laps.c skip the next increment. The phantom
                   conductor's finish event does not set it, so clamp here at
                   the race's total laps and set the same flag; the car keeps
                   driving. RACE+0 is the lap count make_race() wrote. */
                {
                    int last = 0;
                    if (phantom_race_state(r, &last) && last > 0) {
                        if (lap > last) {
                            GT4_U16(car + CAR_POSITION + CAR_BLOCK_LAP_COUNT) = (uint16_t)last;
                            lap = last;
                        }
                        if (lap >= last) {
                            if (!GT4_U8(car + CAR_POSITION +
                                        CAR_BLOCK_FINISH_DRIVE_STARTED))
                                GT4_U8(car + CAR_POSITION +
                                       CAR_BLOCK_FINISH_DRIVE_STARTED) = 1;
                            GT4_U8(car + CAR_5B6) = 1;
                        }
                    }
                }
                {
                    /* Keep each phantom's lap word on the officials' scale:
                       a phantom sitting on the start line crosses it on the
                       first step and would otherwise report lap 1 while
                       every official still reports lap 0 (it ranked 7th from
                       the grid). The offset only ever grows. */
                    int olap = (int16_t)GT4_U16(COND + CONDUCTOR_FIELD_CARS_U + CAR_POSITION +
                                                CAR_BLOCK_LAP_COUNT);
                    int diff = lap - olap;
                    if (diff > r->phantom_lap_base_i[i])
                        r->phantom_lap_base_i[i] = diff;
                }
                float d = GT4_F32(car + CAR_FIELD_COURSE_DISTANCE);
                if (r->phantom_base_dist[i] <= 1.f && d > 1.f)
                    r->phantom_base_dist[i] = d;
                /* Travel is integrated from the car's own speed, not read
                   from the distance field: that field is in the phantom
                   conductor's scale and is not written every frame. */
                {
                    float sp = shz_fabsf(GT4_F32(car + CAR_SPEED));
                    if (sp < 200.f)
                        r->phantom_travelled[i] += sp / 60.f;
                }
                /* The phantom conductor's course distance has a different
                   origin from the officials' (measured 718 m where the grid
                   is ~1737 m). Measure the constant offset once, from the
                   spawn value we assigned, and read every phantom distance
                   in the officials' scale. */
                if (!r->phantom_offset_set && r->phantom_dist0[i] > 1.f && d > 1.f) {
                    r->phantom_dist_offset = r->phantom_dist0[i] - d;
                    r->phantom_offset_set = 1;
                    fprintf(stderr, "phantom distance: offset=%.2f (spawn %.1f, step %.1f)\n",
                            r->phantom_dist_offset, r->phantom_dist0[i], d);
                }
                if (d == 0.f && lap == r->phantom_last_lap[i] &&
                    r->phantom_last_dist[i] > 0.f)
                    GT4_F32(car + CAR_FIELD_COURSE_DISTANCE) = r->phantom_last_dist[i];
                else {
                    r->phantom_last_lap[i] = lap;
                    r->phantom_last_dist[i] = d;
                }
            }
            if (!r->phantom_lap_base) {
                uint16_t plap = GT4_U16(r->phantom_car[0] + CAR_POSITION + CAR_BLOCK_LAP_COUNT);
                uint16_t olap = GT4_U16(r->cond + CONDUCTOR_FIELD_CARS_U + CAR_POSITION +
                                        CAR_BLOCK_LAP_COUNT);
                if (plap > olap &&
                    shz_fabsf(GT4_F32(r->phantom_car[0] + CAR_FIELD_COURSE_DISTANCE)) < 1.f)
                    r->phantom_lap_base = (int)plap - (int)olap;
            }
            /* Hold the phantoms until the official field actually starts
               moving, not only until the countdown word reaches zero: an
               auto-started race can begin with no countdown at all, and the
               countdown word then never releases them (they sat frozen at
               their spawn point all race). */
            if (!rolling) {
                float official_speed = GT4_F32(r->cond + CONDUCTOR_FIELD_CARS_U + CAR_ABS_SPEED);
                if (!official_release && official_speed < 1.f)
                    phantom_hold_start(r);
                else if (!r->phantom_rolling_hold) {
                    phantom_hold_start(r);
                    r->phantom_rolling_hold = 1;
                }
            }
            phantom_contacts(r);
            if (getenv("MOON_PHANTOM_POS_TRACE") &&
                (r->frames == 0 || r->frames == 120 || r->frames == 240)) {
                for (int i = 0; i < r->cars; i++) {
                    uint32_t car = r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)i * CAR_SIZE;
                    fprintf(stderr,
                            "phantom pace: f=%u i=%d kind=official speed=%.2f thr=%.2f "
                            "dist=%.1f lap=%d off=%u marked=%u\n",
                            r->frames, i, GT4_F32(car + CAR_ABS_SPEED),
                            GT4_F32(car + CAR_THROTTLE_REQ),
                            GT4_F32(car + CAR_FIELD_COURSE_DISTANCE),
                            (int)(int16_t)GT4_U16(car + CAR_POSITION + CAR_BLOCK_LAP_COUNT),
                            GT4_U8(car + 0x62c), GT4_U8(car + 0x62d));
                }
                for (int i = 0; i < r->phantom_count; i++) {
                    uint32_t car = r->phantom_car[i];
                    fprintf(stderr,
                            "phantom pace: f=%u i=%d kind=phantom speed=%.2f thr=%.2f "
                            "dist=%.1f lap=%d off=%u marked=%u\n",
                            r->frames, r->cars + i, GT4_F32(car + CAR_ABS_SPEED),
                            GT4_F32(car + CAR_THROTTLE_REQ),
                            GT4_F32(car + CAR_FIELD_COURSE_DISTANCE),
                            (int)(int16_t)GT4_U16(car + CAR_POSITION + CAR_BLOCK_LAP_COUNT),
                            GT4_U8(car + 0x62c), GT4_U8(car + 0x62d));
                }
            }
            if (getenv("MOON_PHANTOM_POS_TRACE")) {
                uint32_t f = r->frames;
                if (f == 0 || f == 120 || f == 300 || f == 480 || f == 600 || f == 660 ||
                    f == 690 || f == 720 || f == 750 || f == 780 || f == 840) {
                    for (int i = 0; i < 2 && i < r->cars; i++) {
                        uint32_t car = r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)i * CAR_SIZE;
                        fprintf(stderr,
                                "phantom xyz: f=%u i=%d kind=official x=%.2f z=%.2f dist=%.1f\n",
                                f, i, GT4_F32(car + CAR_POSITION),
                                GT4_F32(car + CAR_POSITION + 8),
                                GT4_F32(car + CAR_FIELD_COURSE_DISTANCE));
                    }
                    for (int i = 0; i < r->phantom_count; i++) {
                        uint32_t car = r->phantom_car[i];
                        fprintf(stderr,
                                "phantom xyz: f=%u i=%d kind=phantom x=%.2f z=%.2f dist=%.1f\n",
                                f, r->cars + i, GT4_F32(car + CAR_POSITION),
                                GT4_F32(car + CAR_POSITION + 8),
                                GT4_F32(car + CAR_FIELD_COURSE_DISTANCE));
                    }
                }
                if (f == 0 || f == 720) {
                    float speed0 = r->phantom_count ? GT4_F32(r->phantom_car[0] + CAR_ABS_SPEED)
                                                    : 0.f;
                    fprintf(stderr,
                            "phantom state: f=%u placed=%d rolling_start=%d rolling_hold=%d "
                            "speed0=%.2f\n",
                            f, r->phantom_placed, r->phantom_rolling_start,
                            r->phantom_rolling_hold, speed0);
                }
            }
        }
        build_classification(r);
        /* R5b measurement probe (off by default): per-frame trace of the
           phantom's SOURCE official and the phantom side by side, so both
           read at the SAME course distance. The gate compared the phantom to
           this official (same car id), not to slot 0. */
        if (getenv("MOON_PHANTOM_CMP_TRACE") && r->phantom_count && r->phantom_car[0]) {
            int src = r->phantom_src[0];
            if (src < 0 || src >= r->cars)
                src = 0;
            uint32_t ocar = r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)src * CAR_SIZE;
            uint32_t pcar = r->phantom_car[0];
            uint32_t oobj = ocar + CAR_FIELD_DRIVER_MODEL, pobj = pcar + CAR_FIELD_DRIVER_MODEL;
            if (r->frames == 0) {
                uint32_t oop = GT4_U32(ocar + CAR_PARAMS) + PARAMS_DRIVE,
                         ooe = GT4_U32(ocar + CAR_PARAMS) + PARAMS_ENGINE,
                         pop = GT4_U32(pcar + CAR_PARAMS) + PARAMS_DRIVE,
                         poe = GT4_U32(pcar + CAR_PARAMS) + PARAMS_ENGINE;
                fprintf(stderr,
                        "cmp id: OFF src=%d kind=%u red=%.0f r1=%.2f r2=%.2f r3=%.2f r4=%.2f | "
                        "PH kind=%u red=%.0f r1=%.2f r2=%.2f r3=%.2f r4=%.2f\n",
                        src, (unsigned)GT4_U8(oop + DRIVE_KIND),
                        (double)GT4_U16(ooe + ENGINE_REDLINE), (double)GT4_F32(oop + 0x68),
                        (double)GT4_F32(oop + 0x6c), (double)GT4_F32(oop + 0x70),
                        (double)GT4_F32(oop + 0x74), (unsigned)GT4_U8(pop + DRIVE_KIND),
                        (double)GT4_U16(poe + ENGINE_REDLINE), (double)GT4_F32(pop + 0x68),
                        (double)GT4_F32(pop + 0x6c), (double)GT4_F32(pop + 0x70),
                        (double)GT4_F32(pop + 0x74));
            }
            fprintf(stderr,
                    "cmp: f=%u | OFF d=%.2f lap=%d spd=%.3f tgt=%.2f thr=%.3f brk=%.3f "
                    "req=%.3f line=%u sec=%u st=%u s18=%u s1b=%u steer=%.3f | "
                    "PH d=%.2f lap=%d spd=%.3f tgt=%.2f thr=%.3f brk=%.3f req=%.3f "
                    "line=%u sec=%u st=%u s18=%u s1b=%u steer=%.3f\n",
                    r->frames, (double)GT4_F32(ocar + CAR_FIELD_COURSE_DISTANCE),
                    (int)(int16_t)GT4_U16(ocar + CAR_POSITION + CAR_BLOCK_LAP_COUNT),
                    (double)GT4_F32(ocar + CAR_ABS_SPEED), (double)GT4_F32(oobj + 0x28),
                    (double)GT4_F32(oobj + 0x34), (double)GT4_F32(oobj + 0x38),
                    (double)GT4_F32(ocar + CAR_THROTTLE_REQ), (unsigned)GT4_U8(oobj + 0x1c),
                    (unsigned)GT4_U8(oobj + 0x1d), (unsigned)GT4_U8(oobj + 0x1e),
                    (unsigned)GT4_U16(oobj + 0x18), (unsigned)GT4_U8(oobj + 0x1b),
                    (double)GT4_F32(oobj + 0x30),
                    (double)GT4_F32(pcar + CAR_FIELD_COURSE_DISTANCE),
                    (int)(int16_t)GT4_U16(pcar + CAR_POSITION + CAR_BLOCK_LAP_COUNT),
                    (double)GT4_F32(pcar + CAR_ABS_SPEED), (double)GT4_F32(pobj + 0x28),
                    (double)GT4_F32(pobj + 0x34), (double)GT4_F32(pobj + 0x38),
                    (double)GT4_F32(pcar + CAR_THROTTLE_REQ), (unsigned)GT4_U8(pobj + 0x1c),
                    (unsigned)GT4_U8(pobj + 0x1d), (unsigned)GT4_U8(pobj + 0x1e),
                    (unsigned)GT4_U16(pobj + 0x18), (unsigned)GT4_U8(pobj + 0x1b),
                    (double)GT4_F32(pobj + 0x30));
        }
        if (getenv("MOON_PHANTOM_POS_TRACE") && r->frames % 30 == 0) {
            float course_len = native_course_length(r->cond);
            for (int i = 0; i < r->class_n; i++) {
                gt4_race_entrant *e = &r->entrants[i];
                uint32_t car = e->official ? r->cond + CONDUCTOR_FIELD_CARS_U +
                                                (uint32_t)i * CAR_SIZE
                                          : r->phantom_car[i - r->cars];
                fprintf(stderr,
                        "pos table: f=%u id=%d %s name=%s lap=%d dist=%.3f len=%.3f "
                        "total=%.3f fin=%d merged=%d guest=%d hud=%d\n",
                        r->frames, i, e->official ? "official" : "phantom", e->name, e->laps,
                        e->distance, course_len, e->progress, e->finished, e->place,
                        car ? (int)GT4_U8(car + CAR_FIELD_POSITION) : -1,
                        i == 0 ? (int)GT4_U8(r->cond + CONDUCTOR_FIELD_CARS_U +
                                             CAR_FIELD_POSITION) : -1);
            }
        }
        elim_step(r);
        elim_hold(r);
    }
    if (r->elimination && !r->phantom_count) {
        build_classification(r);
        elim_step(r);
        elim_hold(r);
    }
    gt4_race_after_step(RACE);
    if (r->frames == 120 && getenv("MOON_PHANTOM_PROFILE_TRACE"))
        phantom_profile_dump(r);
    if (getenv("MOON_PHANTOM_SIDE_TRACE") && r->frames >= 120 && r->frames <= 1200)
        phantom_side_trace(r);
    phantom_traffic_dump(r);
    r10_gap_trace(r);
    /* 0033C538: prop manager runs after 00389990 world simulation. */
    gt4_course_objects_step(r->objects, r->cond, dt);
    ai_diff_apply(r); /* re-apply after a pit exit, respawn or race restart */
    r->frames++;
    fesetenv(&env);
    return !missing;
}

/* The physics frame (x, y, z up) to the render frame (x, y up, z) */
static void to_render(const float v[3], float out[3])
{
    out[0] = v[0];
    out[1] = v[2];
    out[2] = -v[1];
}

/* func_0034C518: the course's line 6 at distance d, in the render frame */
int gt4_race_run_course_point(const gt4_race_run *r, float d, float out[3])
{
    float p[3];
    int line = r && r->native_phantoms && r->phantom_line >= 0 ? r->phantom_line : 6;
    if (!r || !gt4_line_course_point(r->cond + CONDUCTOR_FIELD_LINES_U, line, d, p))
        return 0;
    to_render(p, out);
    return 1;
}

/* the replay cameras' checks on the course (the render frame is the
   course's: x, height, z) */
int gt4_race_run_ground_id(const gt4_race_run *r, const float p[3])
{
    return r ? gt4_camera_ground_id(GT4_U32(r->cond + CONDUCTOR_FIELD_COURSE_U), p) : -1;
}

int gt4_race_run_camera_wall(const gt4_race_run *r, float margin, const float from[3],
                             const float to[3], float out[3], int *id)
{
    int32_t g = *id;
    int hit;
    if (!r) {
        memcpy(out, to, 3 * sizeof *out);
        return 0;
    }
    hit = gt4_camera_wall(GT4_U32(r->cond + CONDUCTOR_FIELD_COURSE_U), margin, from, to, out, &g);
    *id = g;
    return hit;
}

float gt4_race_run_course_distance(const gt4_race_run *r, const float p[3])
{
    uint32_t id = 0xffffffffu;
    return r ? gt4_course_distance_p(GT4_U32(r->cond + CONDUCTOR_FIELD_COURSE_U), p, &id) : 0;
}

static int pose_car(uint32_t car, const float travel0[4], float pos[3], float rot[9],
                       float wheels[4][3])
{
    uint8_t *car_p = gt4_car_host(car);
    float p[3], a[3], up[3], fwd[3], u[3], c0[3], c2[3];
    if (!car)
        return 0;
    for (int k = 0; k < 3; k++) {
        p[k] = GT4C_F32(car_p, (CAR_POSITION + 4 * (uint32_t)k));
        a[k] = GT4C_F32(car_p, (CAR_MATRIX + 4 * (uint32_t)k));         /* forward */
        up[k] = GT4C_F32(car_p, (CAR_MATRIX + 0x18 + 4 * (uint32_t)k)); /* up */
    }
    (void)p;
    /* the model's origin: the car's reference point in the ground frame
       (car+0x894, already in the render frame: the position less
       params+0x50 along the car, chassis.c), as drawn between the last
       step's (+0x8B0) and this one's by the frame's part (+0x554); the
       cameras hang from the same point's other frame (+0x888) */
    {
        float t = 0 + GT4C_F32(car_p, CAR_VIEW_BLEND);
        for (int k = 0; k < 3; k++)
            pos[k] = GT4C_F32(car_p, (CAR_REF_B_PREV + 4 * (uint32_t)k)) * t +
                     GT4C_F32(car_p, (CAR_REF_B + 4 * (uint32_t)k)) * (1 - t);
    }
    to_render(a, fwd);
    to_render(up, u);
    for (int k = 0; k < 3; k++)
        c2[k] = -fwd[k];
    c0[0] = u[1] * c2[2] - u[2] * c2[1];
    c0[1] = u[2] * c2[0] - u[0] * c2[2];
    c0[2] = u[0] * c2[1] - u[1] * c2[0];
    for (int k = 0; k < 3; k++) {
        rot[k * 3] = c0[k];
        rot[k * 3 + 1] = u[k];
        rot[k * 3 + 2] = c2[k];
    }
    if (wheels) {
        memset(wheels, 0, 4 * sizeof *wheels);
        for (int k = 0; k < 4; k++) {
            uint32_t w = gt4_car_wheel(car, k);
            uint8_t *w_p = (uint8_t *)gt4_ptr(w);
            float m[3], rr[3], local[3];
            int slot;
            for (int j = 0; j < 3; j++)
                m[j] = GT4C_F32(w_p, (WHEEL_MOUNT + 4 * (uint32_t)j));
            to_render(m, rr);
            for (int j = 0; j < 3; j++)
                local[j] = rot[j] * rr[0] + rot[3 + j] * rr[1] + rot[6 + j] * rr[2];
            slot = (local[2] > 0 ? 2 : 0) + (local[0] > 0 ? 0 : 1);
            wheels[slot][0] = GT4C_F32(w_p, WHEEL_STEER);
            wheels[slot][1] = -GT4C_F32(w_p, WHEEL_ROTATION);
            wheels[slot][2] = travel0[k] - GT4C_F32(w_p, WHEEL_TRAVEL);
        }
    }
    return 1;}
int gt4_race_run_pose(const gt4_race_run *r, int i, float pos[3], float rot[9], float wheels[4][3])
{
    if (!r || i < 0 || i >= r->cars)
        return 0;
    return pose_car(gt4_race_run_car(r, i), r->travel0[i], pos, rot, wheels);
}
float gt4_race_run_phantom_speed(const gt4_race_run *r, int i)
{
    if (!r || i < 0 || i >= r->phantom_count || !r->native_phantoms)
        return 0;
    return r->native[i].speed;
}

int gt4_race_run_phantom_pose(const gt4_race_run *r, int i, float pos[3], float rot[9],
                              float wheels[4][3])
{
    if (!r || i < 0 || i >= r->phantom_count)
        return 0;
    if (r->native_phantoms) {
        memcpy(pos, r->native[i].pos, sizeof r->native[i].pos);
        float c = shz_cosf(r->native[i].heading), s = shz_sinf(r->native[i].heading);
        float m[9] = {c, 0, -s, 0, 1, 0, s, 0, c};
        memcpy(rot, m, sizeof m);
        memset(wheels, 0, 4 * 3 * sizeof(float));
        return 1;
    }
    return pose_car(r->phantom_car[i], r->phantom_travel0[i], pos, rot, wheels);
}

uint32_t gt4_race_run_conductor(const gt4_race_run *r)
{
    return r ? r->cond : 0;
}
int gt4_race_run_finished(const gt4_race_run *r)
{
    return r && GT4_U8(gt4_race_run_car(r, 0) + 0x5b6) != 0;
}
int gt4_race_run_license_result(const gt4_race_run *r, int32_t *state, uint32_t *time)
{
    if (!r || (GT4_U32(r->cond + CONDUCTOR_FIELD_SESSION_VTABLE) != GT4_LICENSE_SESSION_VT &&
               GT4_U32(r->cond + CONDUCTOR_FIELD_SESSION_VTABLE) != GT4_TRAINING_SESSION_VT &&
               GT4_U32(r->cond + CONDUCTOR_FIELD_SESSION_VTABLE) != GT4_MISSION_SESSION_VT))
        return 0;
    uint32_t race = GT4_U32(r->cond);
    if (state)
        *state = (int32_t)GT4_U32(race + 0x88);
    if (time)
        *time = GT4_U32(race + 0x8c);
    return 1;
}
uint32_t gt4_race_run_car(const gt4_race_run *r, int i)
{
    return r && i >= 0 && i < r->cars ? r->cond + CONDUCTOR_FIELD_CARS_U + (uint32_t)i * CAR_SIZE
                                      : 0;
}
int gt4_race_run_cars(const gt4_race_run *r)
{
    return r ? r->cars : 0;
}
float gt4_race_run_mass(const gt4_race_run *r, int i)
{
    uint32_t car = gt4_race_run_car(r, i);
    float m;
    if (!car)
        return 0;
    gt4_ram_read(r->ram, car + CAR_MASS_A, &m, 4);
    return m;
}

/* func_00343B50: the lap the car is on (the session asked first, 0x128,
   its answer unused): at least 1, one less while +0x4B2 holds */
static int display_lap(uint32_t car)
{
    uint8_t *car_p = gt4_car_host(car);
    int lap = (int16_t)GT4C_U16(car_p, (CAR_POSITION + 0x4ac));
    if (lap <= 0)
        return 1;
    return GT4C_U8(car_p, (CAR_POSITION + 0x4b2)) ? lap - 1 : lap;
}

int gt4_race_run_countdown(const gt4_race_run *r, int i)
{
    if (!r || !r->cond || i < 0 || i > 5)
        return 0;
    return (int32_t)GT4_U32(GT4_U32(r->cond) + 0xbc) +
           (int32_t)GT4_U32(r->cond + CONDUCTOR_FIELD_UNK_CBFC_U + (uint32_t)i * 4u);
}

int gt4_race_run_hud(const gt4_race_run *r, int i, gt4_race_hud *out)
{
    uint32_t car = gt4_race_run_car(r, i);
    uint8_t *car_p = gt4_car_host(car);
    if (!car)
        return 0;
    out->rank = (int8_t)GT4C_U8(car_p, CAR_FIELD_POSITION);
    out->lap = display_lap(car);
    out->laps = (int32_t)gt4_session(r->cond, 0x128, 0, 0, 0, 0, 0,
                                     NULL); /* as the display takes it (func_0039B2B8) */
    out->lap_time = GT4_U32(r->cond + CONDUCTOR_FIELD_RACE_CLOCK_U) / 3u -
                    GT4C_U32(car_p, CAR_FIELD_UNK_718); /* func_00357800 */
    out->best_lap = GT4C_U32(car_p, CAR_FIELD_BEST_LAP_TIME);
    out->last_lap = GT4_U32(entry_at[i] + 0x11dc);
    out->speed = GT4C_F32(car_p, CAR_ABS_SPEED);
    out->rpm = (float)(int32_t)GT4C_F32(car_p, CAR_TACHO);
    out->gear = GT4C_U8(car_p, CAR_GEAR);
    /* 0039E150/0039E1BC read the inline driver model's signed hint and flash flag. */
    out->suggested_gear = (int8_t)GT4C_U8(car_p, CAR_FIELD_SUGGESTED_GEAR);
    out->suggested_gear_flash = GT4C_U8(car_p, CAR_FIELD_SUGGESTED_GEAR_FLASH) != 0;
    out->throttle = GT4C_F32(car_p, CAR_THROTTLE_REQ);
    out->brake = GT4C_F32(car_p, CAR_BRAKE_PEDAL);
    out->side_g = -GT4C_F32(car_p, CAR_LAT_G) * 0.102f;
    { /* func_003F3758: past the params' shift rpm (+0x262), or +0x625 */
        uint32_t params = GT4C_U32(car_p, CAR_PARAMS);
        out->shift_lamp = (int16_t)GT4C_U16(car_p, CAR_ENGINE_RPM) > (int)GT4_U16(params + 0x262) ||
                          GT4C_U8(car_p, CAR_LIMITER);
    }
    out->finished = GT4C_U8(car_p, CAR_5B6) != 0;
    out->line_time = GT4C_U32(car_p, CAR_FIELD_UNK_718);
    out->signal = GT4C_U8(car_p, 0x6fe);
    out->rolling = GT4_U8(r->cond + CONDUCTOR_FIELD_CLOCK_STOPPED_U) != 0;
    out->start_frames = (int32_t)GT4_U32(GT4_U32(r->cond) + 0xbc);
    out->count_frames =
        out->start_frames + (int32_t)GT4_U32(r->cond + CONDUCTOR_FIELD_UNK_CBFC_U + i * 4u);
    out->start_seconds = (int32_t)GT4_U32(GT4_U32(r->cond) + 0xb8);
    out->grid_slot = (int32_t)GT4_U32(entry_at[i] + 0x3444);
    out->intro_elapsed = r->frames / 60.f;
    out->aspec_points = r->aspec_points;
    { /* func_0036CDF8: the meters' scales */
        uint32_t params = GT4C_U32(car_p, CAR_PARAMS);
        int n = (int)(GT4_F32(params + 0xfd8) * 1.1f / 22.2222233f) + 1;
        out->speed_steps = n < 2 ? 2 : n > 4 ? 4 : n;
        out->tacho_scale = (float)(GT4_U8(params + 0x1075) * 1000);
    }
    out->odometer = GT4C_U32(car_p, CAR_ENGINE_WEAR);
    /* 0039D218 -> 003F3790 enables the onboard boost display. */
    out->has_boost = GT4_F32(GT4C_U32(car_p, CAR_PARAMS) + PARAMS_ENGINE + ENGINE_TURBO) != 0;
    out->boost = GT4C_F32(car_p, CAR_FIELD_BOOST_SMOOTH);
    out->fuel = GT4C_F32(car_p, CAR_EXTRA_MASS);
    out->fuel_cap = GT4C_F32(car_p, CAR_FUEL_TANK);
    out->rev_limit = (float)(GT4_U8(GT4C_U32(car_p, CAR_PARAMS) + 0x1074) * 100);
    out->aid =
        GT4C_U8(car_p, 0x6fc) > GT4C_U8(car_p, 0x6fd) ? GT4C_U8(car_p, 0x6fc) : GT4C_U8(car_p, 0x6fd);
    out->brake_lock = GT4C_F32(car_p, CAR_HANDBRAKE) > 0.25f;
    { /* func_003451D8: not held (+0x441), and a player's kind (0, 1) or 4 */
        int8_t kind = (int8_t)GT4C_U8(car_p, (CAR_POSITION + 0x466));
        out->driving = !GT4C_U8(car_p, (CAR_POSITION + 0x441)) && (kind == 0 || kind == 4 || kind == 1);
    }
    /* 003D80A8: each tyre's colour by the car's wheel layout (00359538:
       D_00620478 + params+0x30 * 0x54, kind 0..3) from its wheel's
       condition (003446D8: car + wheel * 0xEC + 0x215) through 003677F8 */
    int kind = GT4_U8(0x00620478u + GT4_U8(GT4C_U32(car_p, CAR_PARAMS) + 0x30) * 0x54u);
    /* 003D80A8 +0x10..0x58: black unless the race wears its tyres
       (00367D40: cond+4 +0x68 or +0x69) and the player's car is watched */
    int shown = (GT4_U8(r->cond + CONDUCTOR_FIELD_TYRE_STATE + 0x68) ||
                 GT4_U8(r->cond + CONDUCTOR_FIELD_TYRE_STATE + 0x69)) &&
                (i == 0 || out->driving);
    for (int wheel = 0; wheel < 4; wheel++) {
        if (!shown) {
            memset(out->tire_rgb[wheel], 0, 3);
            continue;
        }
        int k = kind == 1   ? (wheel < 2 ? 0 : wheel - 1)
                : kind == 2 ? (wheel < 3 ? wheel : 2)
                : kind == 3 ? wheel >> 1
                            : wheel;
        int t = (int8_t)GT4C_U8(car_p, ((uint32_t)k * 0xec + 0x215));
        uint8_t r = 0, gg = 0, b = 0;
        if (t >= 0x40) {
            r = 0xfc;
            gg = (uint8_t)((0x7f - t) * 2);
        } else if (t >= 0x20) {
            r = 0xfc;
            gg = (uint8_t)((0x5f - t) * 4);
        } else if (t >= 0) {
            r = (uint8_t)(t * 8);
            gg = 0xfc;
        } else if (t >= -0x3f) {
            b = (uint8_t)(-t * 4);
            gg = (uint8_t)(0xfc + t * 4);
        }
        out->tire_rgb[wheel][0] = r;
        out->tire_rgb[wheel][1] = gg;
        out->tire_rgb[wheel][2] = b;
    }
    return 1;
}

/* func_00344798 and the like: a car value drawn between the last step's
   (old) and this one's (new) by the frame's part (+0x554) */
static float drawn(uint32_t car, uint32_t now, uint32_t old)
{
    uint8_t *car_p = gt4_car_host(car);
    float t = 0 + GT4C_F32(car_p, CAR_VIEW_BLEND);
    return GT4C_F32(car_p, now) * t + GT4C_F32(car_p, old) * (1 - t);
}

/* The matrix stack's turns as the game makes them (func_004A79D8 about
   z, func_004A7988 about x, func_004A79B0 about y, in that order):
   Rz(z) * Rx(x) * Ry(y), radians */
static void turns(float z, float x, float y, float R[9])
{
    float sa = shz_sinf(y), ca = shz_cosf(y), sb = shz_sinf(x), cb = shz_cosf(x), sc = shz_sinf(z), cc = shz_cosf(z), A[9];
    A[0] = ca;
    A[1] = 0;
    A[2] = sa;
    A[3] = sb * sa;
    A[4] = cb;
    A[5] = -sb * ca;
    A[6] = -cb * sa;
    A[7] = sb;
    A[8] = cb * ca;
    for (int k = 0; k < 3; k++) {
        R[k] = cc * A[k] - sc * A[3 + k];
        R[3 + k] = sc * A[k] + cc * A[3 + k];
        R[6 + k] = A[6 + k];
    }
}

int gt4_race_run_camera(const gt4_race_run *r, int i, int type, const float point[8], float eye[3],
                        float rows[9])
{
    uint32_t car = gt4_race_run_car(r, i);
    uint8_t *car_p = gt4_car_host(car);
    float p[3], yaw, pitch, roll = 0, R[9];
    if (!car)
        return 0;
    p[0] = drawn(car, 0x8a4, 0x888);  /* func_00344798 */
    p[1] = drawn(car, 0x8a8, 0x88c);  /* func_003447F8 */
    p[2] = drawn(car, 0x8ac, 0x890);  /* func_00344828 */
    yaw = drawn(car, 0x8c4, 0x674);   /* func_003448B8 */
    pitch = drawn(car, 0x8bc, 0x66c); /* func_00344858 */
    if (type == 0) {
        /* on the car (func_0037B020): its roll (func_00344888) and the
           view's bob, the player's view block +0x18 (func_0034A760) */
        roll = drawn(car, 0x8c0, 0x670);
        pitch += GT4_F32(GT4C_U32(car_p, CAR_SESSION) + CONDUCTOR_FIELD_UNK_CAB8_U +
                         GT4C_U8(car_p, CAR_PLAYER) * 0x30u + 0x18);
    } else if (type == 1) {
        /* behind it (func_0037B020): the view's lag (func_00345138,
           func_00345168), no roll */
        yaw -= drawn(car, 0x994, 0x700);
        pitch -= drawn(car, 0x998, 0x704);
    } else
        roll = drawn(car, 0x8c0, 0x670); /* func_0037B580: the car's turns as they are */
    /* the matrix stack: the point, then Rz(roll), Rx(-pitch), Ry(-yaw),
       then the car's place: view = Rz * Rx * Ry * (world - p) + point */
    turns(roll, -pitch, -yaw, R);
    for (int k = 0; k < 3; k++)
        eye[k] = p[k] - (R[k] * point[0] + R[3 + k] * point[1] + R[6 + k] * point[2]);
    if (type != 0 && type != 1) {
        /* func_0037B580: first the point's own turns (+0x14 about z, +0xC
           about x, +0x10 about y, degrees) */
        const float d = 3.14159265f / 180;
        float E[9], M[9];
        turns(point[5] * d, point[3] * d, point[4] * d, E);
        for (int r = 0; r < 3; r++)
            for (int c = 0; c < 3; c++)
                M[r * 3 + c] = E[r * 3] * R[c] + E[r * 3 + 1] * R[3 + c] + E[r * 3 + 2] * R[6 + c];
        memcpy(R, M, sizeof R);
    }
    memcpy(rows, R, sizeof R);
    return 1;
}

int gt4_race_run_place(const gt4_race_run *r, int i, float p[3], float *yaw)
{
    uint32_t car = gt4_race_run_car(r, i);
    if (!car)
        return 0;
    p[0] = drawn(car, 0x8a4, 0x888);
    p[1] = drawn(car, 0x8a8, 0x88c);
    p[2] = drawn(car, 0x8ac, 0x890);
    *yaw = drawn(car, 0x8c4, 0x674);
    return 1;
}

int gt4_race_run_shadow(const gt4_race_run *r, int i, float pos[3], float rot[9], float *sun,
                        float *level)
{
    uint32_t car = gt4_race_run_car(r, i);
    float R[9], a = 0, b = 0;
    if (!car)
        return 0;
    pos[0] = drawn(car, 0x8b0, 0x894); /* func_003448E8 */
    pos[1] = drawn(car, 0x8b4, 0x898); /* func_00344918 */
    pos[2] = drawn(car, 0x8b8, 0x89c); /* func_00344948 */
    /* func_00451D18: func_004A79B0 (y) with the heading (func_003449D8),
       func_004A7988 (x) with the ground's pitch (func_00344978), then
       func_004A79D8 (z) with its roll negated (func_003449A8): the
       inverse of the cameras' Rz(roll) * Rx(-pitch) * Ry(-yaw) */
    turns(drawn(car, 0x8cc, 0x67c), -drawn(car, 0x8c8, 0x678), -drawn(car, 0x8c4, 0x674), R);
    for (int k = 0; k < 3; k++)
        for (int c = 0; c < 3; c++)
            rot[k * 3 + c] = R[c * 3 + k];
    /* func_003D7460: func_00344EC8 (+0x7CC, the last step's +0x930) and
       func_00344F40 (+0x7D0, +0x940) of the four wheels, a quarter each */
    for (uint32_t w = 0; w < 4; w++) {
        a += drawn(car, 0x930 + 4 * w, 0x7cc + 0x34 * w);
        b += drawn(car, 0x940 + 4 * w, 0x7d0 + 0x34 * w);
    }
    *sun = a * 0.25f;
    *level = b * 0.25f;
    return 1;
}

int gt4_race_run_xy(const gt4_race_run *r, int i, float *x, float *y)
{
    uint32_t car;
    if (r && i >= r->cars) {
        int j = i - r->cars;
        if (j < 0 || j >= r->phantom_count)
            return 0;
        if (r->native_phantoms) {
            *x = r->native[j].pos[0];
            *y = r->native[j].pos[2];
            return r->native[j].finished ? 2 : 3;
        }
        car = r->phantom_car[j];
    } else
        car = gt4_race_run_car(r, i);
    if (!car)
        return 0;
    { /* func_00344798, func_00344828: the drawn position (+0x8A4, the
           render frame's x and z) blended from the last step's (+0x888)
           by the frame's part (+0x554) */
        float t = GT4_F32(car + CAR_VIEW_BLEND);
        *x = GT4_F32(car + CAR_REF_A_PREV) * t + GT4_F32(car + CAR_REF_A) * (1 - t);
        *y = GT4_F32(car + 0x8ac) * t + GT4_F32(car + 0x890) * (1 - t);
    }
    return gt4_car_presence(car);
}

/* the car's setup as the race took it: its entry +0x20 (0x178 bytes) */
int gt4_race_run_setup(const gt4_race_run *r, int i, uint8_t out[0x178])
{
    if (!r || !out || i < 0 || i >= r->cars || i >= 6)
        return 0;
    gt4_ram_read(r->ram, entry_at[i] + 0x20, out, 0x178);
    return 1;
}

/* func_00445AE8 -> 00445B28 / 004458D0: the car's paint chip, its
   VARIATION row (the setup's +0x10 key) of order +0x18 + 1, its four
   colours at +0x24; none for paint -1 or past the rows */
int gt4_race_run_paint_chip(const gt4_race_run *r, int i, uint32_t chip[4])
{
    uint8_t setup[0x178], row[52];
    uint64_t key;
    int color, count = 0;
    if (!chip)
        return 0;
    memset(chip, 0, 16);
    if (!gt4_race_run_setup(r, i, setup))
        return 0;
    memcpy(&key, setup + 0x10, 8);
    color = (int8_t)setup[0x18];
    if (color == -1)
        return 0;
    while (count < 64 &&
           r->db.row(r->db.ctx, (uint32_t)(key >> 32), (uint32_t)key, count, row, sizeof row) > 0)
        count++;
    if (color >= count)
        return 0;
    for (int n = 0; n < count; n++) {
        uint32_t order;
        if (r->db.row(r->db.ctx, (uint32_t)(key >> 32), (uint32_t)key, n, row, sizeof row) != 52)
            return 0;
        memcpy(&order, row + 4, 4);
        if (order == (uint32_t)color + 1) {
            memcpy(chip, row + 0x24, 16);
            return 1;
        }
    }
    return 0;
}

int gt4_race_run_gear_range(const gt4_race_run *r, int i, int *gear, int *lo, int *hi)
{
    uint8_t setup[0x178], row[256];
    if (!gt4_race_run_setup(r, i, setup) || !gear || !lo || !hi)
        return 0;
    uint64_t key;
    memcpy(&key, setup + 0x48, 8);
    int n = r->db.row(r->db.ctx, (uint32_t)(key >> 32), (uint32_t)key, 0, row, sizeof row);
    *gear = *lo = *hi = 0;
    if (n > 0x27 && row[0x25]) {
        *gear = setup[0x12a];
        *lo = row[0x26];
        *hi = row[0x27];
    }
    return 1;
}

/* ------------------------------------------------ the cars' ratings */

/* per car: its rating, and what the quick menu's grid shows: the engine
   summary's peak power (PS, truncated) and the weight (kg, the parameters'
   mass less the driver's 70) */
typedef struct {
    uint64_t key;
    float rating;
    int power, weight;
} car_rated;

struct gt4_car_ratings {
    char *disc;
    int n, cap;
    car_rated *car;
};

gt4_car_ratings *gt4_car_ratings_open(const char *disc)
{
    gt4_car_ratings *r = calloc(1, sizeof *r);
    if (!r)
        return NULL;
    r->disc = malloc(strlen(disc) + 1);
    if (!r->disc) {
        free(r);
        return NULL;
    }
    strcpy(r->disc, disc);
    return r;
}

void gt4_car_ratings_close(gt4_car_ratings *r)
{
    if (!r)
        return;
    free(r->disc);
    free(r->car);
    free(r);
}

static const car_rated *rating_cached(const gt4_car_ratings *r, uint64_t key)
{
    for (int i = 0; i < r->n; i++)
        if (r->car[i].key == key)
            return &r->car[i];
    return NULL;
}

static void rating_keep(gt4_car_ratings *r, const car_rated *c)
{
    if (r->n == r->cap) {
        int cap = r->cap ? r->cap * 2 : 256;
        car_rated *k = realloc(r->car, (size_t)cap * sizeof *k);
        if (!k)
            return;
        r->car = k;
        r->cap = cap;
    }
    r->car[r->n++] = *c;
}

/* func_001305A0 / func_00130540 with func_00364868 */
static void rate_car(car_rated *c, const gt4_specdb_src *db)
{
    uint64_t key = c->key;
    c->rating = 0;
    c->power = c->weight = 0;
    gt4_mem_set(RATE_GAR, 0, 0x680);
    gt4_mem_set(GARAGE_SCRATCH, 0, 0x680);
    if (!gt4_garage_new(RATE_GAR, key, db, GARAGE_SCRATCH))
        return; /* func_004443A8 failed */
    gt4_mem_set(RATE_WEAR, 0, 0x20);
    GT4_U8(RATE_WEAR + 0x14) = 1;
    gt4_surface_bumps(0);
    gt4_mem_set(RATE_REC, 0, 0x1800);
    gt4_car_record(RATE_REC, RATE_GAR, 0, db);
    gt4_orig_t0 = RATE_RACE;
    gt4_orig_t1 = RATE_WEAR;
    gt4_car_params(RATE_REC + 0x600, RATE_REC, 0, 0, RATE_RACE, RATE_WEAR, RATE_BUF);
    c->rating = GT4_F32(RATE_REC + 0x600 + 0xfe0); /* func_00364F00 */
    c->power = (int)gt4_engine_peak_power(RATE_REC + 0x600, RATE_WEAR);
    c->weight = (int)GT4_F32(RATE_REC + 0x600 + PARAMS_MASS) - 70;
}

/* the ratings' own memory: the executable's data from the disc, the
   physics pointed at it until left */
typedef struct {
    gt4_ram *ram, *old_mem;
    float (*old_call)(uint32_t, uint32_t, uint32_t, float, float);
    int old_headless;
    uint32_t old_scratch, old_t0, old_t1;
    const gt4_specdb_src *old_db;
    gt4_vol *vol;
    gt4_spec_tables *tables;
    gt4_specdb_src db;
    fenv_t env;
} rate_env;

static int rate_enter(const gt4_car_ratings *r, rate_env *e)
{
    char msg[160];
    const char *err = NULL;
    memset(e, 0, sizeof *e);
    e->old_mem = gt4_phys_ram;
    e->old_call = gt4_orig_call;
    e->old_headless = gt4_phys_headless;
    e->old_scratch = gt4_phys_scratch;
    e->old_db = gt4_phys_specdb;
    e->old_t0 = gt4_orig_t0;
    e->old_t1 = gt4_orig_t1;
    e->ram = gt4_ram_new();
    if (!e->ram)
        return 0;
    gt4_ram_use(e->ram);
    gt4_orig_call = no_original;
    gt4_phys_headless = 1;
    gt4_phys_scratch = PHYS_SCRATCH;
    e->vol = gt4_ram_load_core(e->ram, r->disc, msg, sizeof msg) ? gt4_vol_open(r->disc, &err) : NULL;
    if (!e->vol) {
        fprintf(stderr, "car ratings: %s\n", err ? err : msg);
        return 0;
    }
    gt4_ram_map(e->ram, 0x00620000u, 0x5000u); /* walked by pointer, like the parameters */
    gt4_ram_map(e->ram, RATE_REC, 0x1800);
    e->tables = gt4_spec_tables_open(e->vol, NULL);
    e->db.row = gt4_spec_tables_row;
    e->db.ctx = e->tables;
    e->db.str = gt4_spec_tables_str;
    e->db.car_parts = gt4_spec_tables_car_parts;
    gt4_phys_specdb = &e->db;
    fegetenv(&e->env);
    gt4_phys_fpu_enter();
    return 1;
}

static void rate_leave(rate_env *e)
{
    if (!e->ram)
        return;
    if (e->vol)
        fesetenv(&e->env);
    gt4_spec_tables_close(e->tables);
    gt4_vol_close(e->vol);
    gt4_ram_free(e->ram);
    e->ram = NULL;
    gt4_ram_use(e->old_mem);
    gt4_orig_call = e->old_call;
    gt4_phys_headless = e->old_headless;
    gt4_phys_scratch = e->old_scratch;
    gt4_phys_specdb = e->old_db;
    gt4_orig_t0 = e->old_t0;
    gt4_orig_t1 = e->old_t1;
    if (missing) {
        fprintf(stderr, "car ratings: original function 0x%08x needed\n", missing);
        missing = 0;
    }
}

static int rate_cars(gt4_car_ratings *r, const uint64_t *keys, int n, float *out, int *power,
                     int *weight)
{
    rate_env e;
    int entered = 0, ok = 1;
    if (!r || n < 0)
        return 0;
    for (int i = 0; i < n; i++) {
        const car_rated *had = rating_cached(r, keys[i]);
        car_rated c;
        if (had) {
            if (out)
                out[i] = had->rating;
            if (power)
                power[i] = had->power;
            if (weight)
                weight[i] = had->weight;
            continue;
        }
        if (!entered) {
            entered = 1;
            if (!rate_enter(r, &e)) {
                ok = 0;
                break;
            }
        }
        c.key = keys[i];
        rate_car(&c, &e.db);
        rating_keep(r, &c);
        if (out)
            out[i] = c.rating;
        if (power)
            power[i] = c.power;
        if (weight)
            weight[i] = c.weight;
    }
    if (entered)
        rate_leave(&e);
    return ok;
}

/* func_00364868 then func_00364E78 (the replay's opening, func_0039C838):
   the record from the setup with the career's settings (D_0069F780), the
   parameters with no wear (func_00343490), the engine's peak power plus
   func_00356EA8's (drive 7: func_00356E08; drive+0x13 4: 13.597);
   GENERIC +0x12 bit 3 hides it (func_004489A0). The tyres' types:
   func_004462E0 / func_00446320, the front's row +0x3A, the rear's +0x38. */
int gt4_car_ratings_setup(gt4_car_ratings *r, const uint8_t setup[0x178], float *power, int *front,
                          int *rear)
{
    rate_env e;
    uint8_t generic[24], row[256], settings[0x180];
    uint64_t key;
    if (!r || !setup)
        return 0;
    if (!rate_enter(r, &e)) {
        rate_leave(&e);
        return 0;
    }
    gt4_mem_set(RATE_GAR, 0, 0x680);
    gt4_mem_put(RATE_GAR, setup, 0x178);
    gt4_mem_set(RATE_WEAR, 0, 0x20);
    GT4_U8(RATE_WEAR + 0x14) = 1;
    gt4_surface_bumps(0);
    gt4_mem_set(RATE_REC, 0, 0x1800);
    /* func_003F3B68 takes the career's settings (D_0069F780) where the
       port's record reads them (D_00620CD8) */
    gt4_mem_get(settings, 0x620cd8, sizeof settings);
    gt4_mem_copy(0x620cd8, 0x69f780, sizeof settings);
    gt4_car_record(RATE_REC, RATE_GAR, 0, &e.db);
    gt4_mem_put(0x620cd8, settings, sizeof settings);
    gt4_orig_t0 = RATE_RACE;
    gt4_orig_t1 = RATE_WEAR;
    gt4_car_params(RATE_REC + 0x600, RATE_REC, 0, 0, RATE_RACE, RATE_WEAR, RATE_BUF);
    if (power) {
        uint32_t drive = RATE_REC + 0x834;
        float p = gt4_engine_peak_power(RATE_REC + 0x600, RATE_WEAR), extra = 0;
        if (GT4_U8(drive) == 7) {
            float a = (float)GT4_U8(0x62045a), b = (float)GT4_U8(0x62045b);
            extra = ((a + a) + b) / gt4_f32(0x3f3c49ba);
        } else if (GT4_U8(drive + 0x13) == 4)
            extra = gt4_f32(0x41598a02);
        *power = p + extra;
        memset(generic, 0, sizeof generic);
        e.db.row(e.db.ctx, 0, le32(setup), 0, generic, sizeof generic);
        if (generic[0x12] & 8)
            *power = -1;
    }
    for (int k = 0; k < 2; k++) {
        int *out = k ? rear : front;
        if (!out)
            continue;
        memcpy(&key, setup + (k ? 0x68 : 0x60), 8);
        *out = -1;
        memset(row, 0, sizeof row);
        if (key != UINT64_MAX && e.db.row(e.db.ctx, (uint32_t)(key >> 32), (uint32_t)key, 0, row,
                                          sizeof row) > (k ? 0x38 : 0x3a))
            *out = row[k ? 0x38 : 0x3a];
    }
    rate_leave(&e);
    return 1;
}

int gt4_car_ratings_get(gt4_car_ratings *r, const uint64_t *keys, int n, float *out)
{
    return rate_cars(r, keys, n, out, NULL, NULL);
}

int gt4_car_ratings_spec(gt4_car_ratings *r, uint64_t key, int *power, int *weight)
{
    return rate_cars(r, &key, 1, NULL, power, weight);
}

/* Tests: the whole guest memory from a PCSX2 capture (eeMemory.bin) in
   place of the race's, so a frozen race shows the captured moment. */
int gt4_race_run_restore(gt4_race_run *r, const char *path)
{
    FILE *f;
    uint8_t chunk[GT4_PAGE_SIZE];
    uint32_t at = 0;
    if (!r || !path || !(f = fopen(path, "rb")))
        return 0;
    /* the capture is the whole memory: pages it leaves zero stay zero */
    gt4_ram_reset(r->ram);
    gt4_ram_drop_core(r->ram);
    gt4_ram_use(r->ram);
    for (; at < RAM_SIZE; at += GT4_PAGE_SIZE) {
        int any = 0;
        if (fread(chunk, 1, sizeof chunk, f) != sizeof chunk)
            break;
        for (size_t k = 0; k < sizeof chunk && !any; k++)
            any = chunk[k] != 0;
        if (any)
            gt4_ram_write(r->ram, at, chunk, sizeof chunk);
    }
    fclose(f);
    if (at != RAM_SIZE)
        return 0;
    /* the conductor where the capture has it: its session table at +0x10140 */
    for (uint32_t a = 0x00100000u; a + 0x10144u <= RAM_SIZE; a += 16)
        if (gt4_phys_tab[(a + 0x10140u) >> GT4_PAGE_SHIFT] &&
            (GT4_U32(a + 0x10140u) == RACE_VT ||
             GT4_U32(a + 0x10140u) == 0x00685890u)) { /* Arcade, Time Trial */
            r->cond = a;
            break;
        }
    return 1;
}

const gt4_course_gadgets *gt4_race_run_objects(const gt4_race_run *r)
{
    return r ? r->objects : NULL;
}
