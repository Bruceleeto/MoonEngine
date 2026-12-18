/*
 * A race in the game (race_game.h). The physics is the native race of
 * src/core/physics (race_run.c); the player's car answers to the keyboard
 * or a game controller through the physics' host hooks (gt4_phys_pad), as
 * in tests/physics/drive.c: the keyboard as a digital pad, a controller's
 * stick and triggers as an analog one; the other cars keep the AI. The
 * view draws the course and every car where the physics has it.
 */
#include "platform/plat_thread.h"
#include "platform/switch_profile.h"
#include "race_game.h"
#include "fields_conductor.h"
#include "race_run.h"
#include "race_view.h"
#include "race_hud.h"
#include "video_settings.h"
#include "license_session.h"
#include "license_presentation.h"
#include "license_concourse.h"
#include "license_motion.h"
#include "race_pit_crew.h"
#include "license_scene.h"
#include "license_image.h"
#include "car_model.h"
#include "career_license.h"
#include "career_original.h"
#include "career_bspec.h"
#include "fields_bspec.h"
#include "career_parts.h"
#include "logger.h"
#include "race_result.h"
#include "race_mission.h"
#include "render3d.h"
#include "video_gl.h"
#include "dev_overlay.h"
#include "screen_setting.h"
#include "race_pause.h"
#include "race_bspec.h"
#include "race_pitmenu.h"
#include "race_audio.h"
#include "race_smoke.h"
#include "race_leaves.h"
#include "pcm_music.h"
#include "course_motion.h"
#include "course_pregrid.h"
#include "course_tvcam.h"
#include "car.h"
#include "assist_line.h"
#include "specdb.h"
#include "arcade.h"
#include "vol.h"
#include "platform/platform.h"
#include "replay_file.h"
/* Match the Arcade callback type on strict cross compilers. */
static int arcade_ratings(void *context, const uint64_t *keys, int n, float *out)
{
    return gt4_car_ratings_get(context, keys, n, out);
}
#include "disc_replay.h"
#include "disc_checkpoint.h"
#include "race_split_layout.h"
#include "save.h"
#include "moon_pref.h"
#include "plat_sdl.h"

#include <SDL.h>
#include <fenv.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define STEP (1.0 / 60)

/* --ai-lab's top view: the eye straight above the car, looking down world Y,
   the car's nose up the screen. Height is edited with [ and ] in the lab. */
#define AI_LAB_TOP_VIEW 3
#define AI_LAB_TOP_HEIGHT_DEFAULT 45.f
#define AI_LAB_TOP_HEIGHT_MIN 10.f
#define AI_LAB_TOP_HEIGHT_MAX 200.f
#define AI_LAB_TOP_HEIGHT_STEP 2.5f
#define AI_LAB_TOP_WHEEL_STEP 5.f
/* --ai-lab's free view: a detached eye flown with WASD/QE and the mouse. */
#define AI_LAB_FREE_VIEW 2
#define AI_LAB_FREE_SPEED_DEFAULT 10.f
#define AI_LAB_FREE_SPEED_MIN 1.f
#define AI_LAB_FREE_SPEED_MAX 200.f
#define AI_LAB_FREE_PITCH_LIMIT (85.f * .017453292f)
#define AI_LAB_FREE_YAW_PER_PIXEL .003f
#define AI_LAB_FREE_PITCH_PER_PIXEL .003f

/* race.field_size: the request the next menu race starts with; 0 (phantoms off, the
   default) keeps the cars the race was given, as the original. */
static int field_size_request = 0;
static int ai_lab_request = 0;
/* --ai-lab-hero: car 0's own difficulty in the lab, -1 when not requested. */
static int ai_hero_request = -1;
/* --ai-lab-all: one difficulty for every car in the lab, -1 when not requested. */
static int ai_all_request = -1;
/* --ai-lab: the field's difficulty chosen in the lab menu, -1 keeps the
   OPTIONS setting. Kept in memory so a panel apply never writes options. */
static int ai_opponents_request = -1;
/* --ai-lab-one-make: the car every official and phantom slot uses on the
   lab's first launch. Consumed once so a later panel Apply can override it. */
static char lab_one_make_request[96];
/* --ai-lab-opponents: opponents only (ids 1..5), the hero keeps --race-car. */
static char lab_opponent_request[96];
/* --ai-lab-watch: the car the lab's HUD, camera and breadcrumb follow. */
static int ai_watch_request = 0;
static int ai_defend_request = 1; /* --ai-lab-defend: default on in the lab */
/* --cam-top / --cam-top-fixed: the lab opens straight in the top camera. */
static int ai_top_request = 0;      /* 0 off, 1 follow the car, 2 a fixed world point */
static float ai_top_height_request = 45.f;
static float ai_top_fx_request = 0.f, ai_top_fz_request = 0.f;

void race_game_set_field_size(int n)
{
    field_size_request = n;
}
void race_game_set_ai_lab(int on)
{
    ai_lab_request = on != 0;
}
int race_game_ai_lab_hero(void)
{
    return ai_hero_request;
}

int race_game_ai_lab_all(void)
{
    return ai_all_request;
}

void race_game_set_ai_lab_hero(int mode)
{
    ai_hero_request = mode >= 0 && mode <= 4 ? mode : -1;
}

void race_game_set_ai_lab_all(int mode)
{
    ai_all_request = mode >= 0 && mode <= 4 ? mode : -1;
}
void race_game_set_lab_one_make(const char *label)
{
    snprintf(lab_one_make_request, sizeof lab_one_make_request, "%s", label ? label : "");
}
void race_game_set_lab_opponents(const char *label)
{
    snprintf(lab_opponent_request, sizeof lab_opponent_request, "%s", label ? label : "");
}
void race_game_set_ai_lab_watch(int car)
{
    ai_watch_request = car >= 0 ? car : 0;
}
void race_game_set_ai_lab_defend(int on)
{
    ai_defend_request = on != 0;
}
int race_game_ai_lab_defend(void)
{
    return ai_defend_request;
}
void race_game_set_ai_cam_top(float height)
{
    ai_lab_request = 1;
    ai_top_request = 1;
    ai_top_height_request = height;
}
void race_game_set_ai_cam_top_fixed(float x, float z, float height)
{
    ai_lab_request = 1;
    ai_top_request = 2;
    ai_top_fx_request = x;
    ai_top_fz_request = z;
    ai_top_height_request = height;
}

struct race_game {
    char *disc;
    race_view *view;
    gt4_race_run *run;
    int loading, ready, others, laps, time_trial;
    int elim_seen;
    int strike_pending, strike_thunder;
    unsigned strike_serial;
    int music_muted;
    int elim_thunder;
    int player_failed, player_fail_taken, player_fail_lap, player_fail_running;
    uint32_t player_fail_time;
    int fail_test_done;
    struct race_fail_movie *cfail; /* Custom Modes' own failure screen */
    int hud_preparing;
    int world_mode; /* GT Mode Free Run 11 / Practice 12 (race_game_set_world_mode) */
    int tire, manual, assist_asm, assist_tcs;
    int split;
    gt4_race_desc split_options;
    uint8_t split_owned[2][0x4b8], arcade_owned[0x4b8];
    int arcade_owned_on;
    race_hud *hud_2p;
    int camera_2p, view_held_2p, look_back_2p, retry_requested;
    int pause_keys_2p[7];
    float split_eye[2][3], split_rows[2][9], split_projection[2][3];
    int split_camera_valid[2];
    /* B-Spec: the next race's (COMMAND_SPECTATOR) and the pad's buttons
       last frame, its orders sent on a press */
    int bspec, run_bspec;
    menu *bspec_career;
    int bspec_band, bspec_committed;
    uint32_t bspec_buttons, bspec_pressed;
    race_bspec *bspec_ui;                       /* the race's B-Spec display (world+0xE424) */
    race_pitmenu *pitmenu;                      /* the pit menu (world+0xE40C) */
    int pit_car, pit_touched, pit_mode_allowed; /* the car it is up for, a key sent to it (+0xE4) */
    const race_hud_state *bspec_hud;            /* the display's state while it draws (its map) */
    /* the Arcade's QuickTune as the next race takes it (00111DC0) */
    int quick_tuned, quick_power, quick_weight, quick_front_tire, quick_rear_tire, quick_gear;
    double finished;
    unsigned ids[MOON_CONDUCTOR_CARS];
    double acc;
    SDL_GameController *pad;
    gt4_vol *vol; /* the display's assets */
    race_hud *hud;
    race_audio *audio;
    int16_t *lap_chime_pcm;
    int lap_chime_frames, lap_chime_loaded, lap_chime_src, lap_chime_handle;

    gt4_license_motion *pit_motion[MOON_CONDUCTOR_CARS];
    gt4_pit_crew pit_crew[MOON_CONDUCTOR_CARS];
    license_scene *pit_scene;
    uint32_t pit_random, pit_camera_random;
    int pit_package;
    int bgm_volume, bgm_enabled, se_volume;
    int unit;
    float speed_prev_ms, speed_accel, speed_lag[3], speed_shake_trauma, speed_noise_time;
    float assist_kmh; /* the live speed the assist ribbon is painted from */
    int assist_kmh_set;
    int camera; /* the view (the car model's camera point): 1 behind the car (the start's), 0 on it, 6 the roof */
    int view_held;
    /* --ai-lab: the debug panel, the breadcrumb and the F5 view cycle. */
    int ai_lab, ai_difficulty, ai_lab_view;
    int ai_scene_w, ai_scene_h;
    /* the car the lab's HUD, camera and breadcrumb follow (default 0) */
    int ai_lab_watch;
    /* --ai-lab's menu: the selected entry, and the menus' own
       COURSE.idi / GENERIC_CAR.idi labels it cycles. */
    int lab_panel, lab_track, lab_car, lab_hero, lab_opponents;
    /* MODE is the persisted whole-field mode; OPPONENTS/HERO can override.
       AGGRESSION is E1 (0..3), PHANTOMS is 0..MOON_MAX_PHANTOMS, the two log
       switches are the captain's. */
    int lab_mode, lab_aggression, lab_phantoms, lab_calc_on, lab_act_on;
    /* the panel's hover state and the drawn cursor, in the 640x448 canvas */
    int lab_row, lab_button, lab_mouse_seen;
    float lab_mouse_x, lab_mouse_y;
    int lab_track_count, lab_car_count, lab_lists_loaded;
    char(*lab_tracks)[64], (*lab_cars)[64];
    /* --ai-lab's calculation log: the last five model readings, newest at
       the bottom, each with its own fade. */
    struct {
        char text[128];
        float alpha;
    } lab_log[5];
    int lab_log_n, lab_log_head, lab_log_src;
    int lab_log_prev_line, lab_log_prev_lane, lab_log_prev_rival;
    float lab_log_prev_target;
    unsigned lab_log_frame, lab_log_second;
    int lab_lane_on;
    /* --ai-lab's ACT log: what the field decided, newest at the bottom. */
    struct {
        char text[128];
        float alpha;
    } lab_act[5];
    int lab_act_n, lab_act_head;
    int lab_ai_prev_decision[MOON_MAX_CARS];
    int lab_ai_prev_target[MOON_MAX_CARS];
    /* contact measurement: frames with a pair within 0.5 m */
    int lab_contact_frames, lab_contact_now;
    int lab_act_count[6]; /* by decision kind */
    unsigned lab_apply_frame; /* the sim frame the lateral was last applied on */
    /* --ai-lab's top view: straight down from this height, optionally over a
       fixed world point instead of the driven car. */
    float ai_top_height;
    int ai_top_fixed;
    float ai_top_fx, ai_top_fz;
    /* --ai-lab's free view: a detached eye flown with WASD/QE and the mouse.
       Position only; the car, the AI and the physics are never touched. */
    float ai_free_pos[3], ai_free_yaw, ai_free_pitch, ai_free_speed;
    int ai_free_seeded, ai_free_moved;
    /* Right-mouse free look around the authored chase camera. */
    struct {
        int held;
        float yaw, pitch;      /* radians, applied around the car */
        float return_left;     /* seconds left of the ease-out return */
        float gain;            /* 1 while held, eases to 0 after release */
    } free_look;
    int look_back;
    int ghost_button, ghost_hidden;
    int best_line, best_line_button; /* R3's retained state; Tweaks may force it */
    /* Double-tap brake, gated by the HUD speed: hold the second press to
       select reverse instead of the brake (release restores braking). */
    uint64_t brake_tap_ms;
    int brake_was_down, reverse_tap_armed;
    char hud_course[32]; /* the course whose map the display takes next */
    race_result *result; /* the results over the race, from the player's finish */
    int mission_presentation;
    FILE *mission_test_pad;
    r3d_mesh *trophy[3];
    tex1_image trophy_env[3]; /* each variant's own texture: its reflection map */
    int trophy_tried;
    plat_texture *license_screen;
    gt4_screen_setting screen_setting;
    float license_saturation;
    int license_image_options[4], license_image_valid, license_image_active;
    uint8_t license_image_lut[256][3];
    gt4_ray_hit license_surfaces[3];
    gt4_license_motion *license_motion;
    license_scene *license_scene;
    gt4_license_concourse concourse;
    gt4_license_fade license_fade;
    gt4_driver_car license_car;
    float license_origin[4], license_people[3][4];
    unsigned license_camera_cycle;
    race_pause *pause; /* the pause menu while the race is held */
    race_pause *pause_ready; /* resident resources, inactive between openings */
    int quit;          /* the pause menu chose to leave */
    int replay_back_held;
    SDL_JoystickID pad_id;
    int pause_keys[7]; /* Start, D-pad and both pause confirmation buttons. */
    int confirm_held;
    char hud_names[MOON_CONDUCTOR_CARS][128]; /* 003B4D80 -> 00445450: CAR_NAME short string (+8). */
    char names[MOON_CONDUCTOR_CARS][96];          /* each car's name (CAR_NAME, the StrDB's) */
    gt4_motion_bank *start_cam; /* the course's start camera motions (header +0xD0) */
    int start_cam_tried, start_cam_on;
    gt4_license_motion *license_start_motion;
    float license_start_origin[4];
    int license_start_left, license_start_tried;
    gt4_pregrid *pregrid;
    gt4_tvcam *tvcam; /* the course's TV cameras (REP4 +0xB0) */
    gt4_dive *dive;   /* the replay's Dive mode on the course's camera points */
    int dive_tried, dive_had;
    float dive_prev[3];
    float cue;
    int cue_passed; /* the music's marks (race_audio_music_cue) */
    int tv_on, tv_tried;
    double pregrid_acc;
    int pregrid_tried;
    gt4_license_motion *license_menu_motion;
    unsigned license_menu_ticks;
    uint8_t *license_menu_tape;
    size_t license_menu_steps, license_menu_at;
    int license_menu_playing;
    gt4_race_desc license_menu_desc;
    gt4_license_menu_cycle license_menu_cycle;
    unsigned license_menu_cycles;
    float license_menu_origin[4], license_menu_pos[3], license_menu_rot[9],
        license_menu_wheels[4][3];
    float license_menu_distance;
    int inspect_on, inspect_seeded;
    float inspect_eye[3], inspect_yaw, inspect_pitch, inspect_projection[3];
    double film_clock; /* P: opt-in PC filming rig; never a physics clock */
    struct {
        int on, seeded, mode, target, aim, clean, paused, was_held, aperture, focus_auto;
        float eye[3], rows[9], projection[3], anchor[3], mount[3];
        float original_eye[3], original_rows[9], original_projection[3];
        int original_visible;
        float yaw, pitch, roll, velocity[3], focus, mouse[2];
        plat_texture *sample, *image;
    } cinema;
    /* The replay (func_003F59A0, the session's method 0xC8): the command
       read for the player's car each step goes to the world's recorder
       (+0x240, func_00426C50); the replay runs the same race again with
       those commands. The physics being the same step for step, the race
       comes out the same. */
    uint8_t *tape; /* 0x20 bytes a step */
    uint8_t thumb[GT4_REPLAY_THUMB_W * GT4_REPLAY_THUMB_H *
                  3]; /* the race's picture for a saved replay */
    int thumb_on;
    size_t tape_n, tape_cap, tape_at;
    uint8_t *tape_2p;
    size_t tape_n_2p, tape_cap_2p, tape_at_2p;
    unsigned license_test_frame; /* PC test-controller clock, not session state */
    gt4_logger_point *license_log_points;
    gt4_logger_sampler license_log;
    int license_log_collecting;
    /* the Logger's track B (entry 1: the ghost or the guide) and each
       entry's time when the collection ended */
    gt4_logger_point *log_b_points;
    char logger_loaded_car[2][96];
    int logger_loaded_power[2];
    gt4_logger_sampler log_b;
    uint32_t log_time[2];
    int log_analyzing; /* race_game_logger_analyze: its replay samples and has the ghost */
    size_t log_steps;  /* the analysis' steps so far */
    int photo_held;    /* Photo Drive retains the entire world between shots */
    double license_result_test_clock;
    unsigned license_result_test_sent;
    int replaying, replay_next;
    int legacy_replay_math; /* Native GT4R v1 playback only; live modes use EE math. */
    gt4_disc_replay *disc_replays;
    unsigned disc_segments, disc_segment, disc_segments_2p, disc_segment_2p;
    size_t disc_segment_at_2p[3];
    uint8_t disc_states_2p[3][0x14f4];
    size_t disc_segment_at[3];
    uint8_t disc_states[3][0x14f4];
    int demonstrating;
    struct {
        uint8_t *tape;
        size_t n, cap;
        int thumb_on;
        gt4_logger_sampler log;
    } before_demo;
    int held; /* the replay held (func_003C3B08's message): Select */
    /* the replay's controls (PCSX2, the user's map): Square the mode
       (Normal -> Dive -> Display, labels ReplayModeNormal/Dive/
       NormalDisplay), Circle the music (ReplayModeBGMOn/Off), Cross the
       car's camera, L3 the fast play (ReplayModeAccelerate/NormalSpeed),
       up/down the car watched */
    int rmode; /* 0 Normal, 1 Dive, 2 Display (the race's display) */
    int bgm_off, fast, car_cam, focus;
    float
        zoom; /* Triangle: the TV camera's lens times 4 (ShotManager +0x14C: 4.0 in rv_01, 1.0 elsewhere) */
    int zoom_on;          /* Triangle's flag (the view's +0x1E) */
    int start_events;     /* the start events (4) of the watched car seen */
    float zoom_spring[3]; /* 003852A0's spring: 1 to 4 over some frames */
    const char *label;    /* the plate's rtext key, shown for a while */
    double label_t;       /* its time left on (RaceReplayModeDisplay +0x54's envelope) */
    float label_v;        /* and its light */
    int label_out;
    int pad_held[8];
    long replay_open;  /* the opening's clock at the tape's start (frames), -1 unset */
    double replay_end; /* seconds since the tape ran out */
    /* the last race's lineup, for its replay */
    char last_course[32], last_car[96], last_others[MOON_MAX_CARS - 1][96];
    const char *last_other_ptr[MOON_MAX_CARS - 1];
    /* the lab's apply copies the opponents here first, so start_impl never
       writes last_others[i] from itself (the normal retry path does not). */
    char lab_restart_others[MOON_MAX_CARS - 1][96];
    /* --ai-lab: the CAR row applied to every slot (officials and phantoms),
       empty until the panel's Enter. A normal race never reads it. */
    char lab_uniform_car[96];
    /* --ai-lab-opponents: opponents only, the hero stays --race-car. */
    char lab_opponent_car[96];
    int last_color, last_colors[MOON_MAX_CARS - 1], last_nothers, last_has_colors;
    int last_prepared;
    gt4_race_desc last_desc;
    /* The phantom field the last race started. Kept even when the official
       lineup is not "prepared", so the pre-race overlay and the quick
       results can name and colour each extra car. */
    char field_label[MOON_MAX_PHANTOMS][96];
    int field_color[MOON_MAX_PHANTOMS];
    int field_phantoms;
    uint8_t disc_entries[MOON_CONDUCTOR_CARS][0x228];
    uint8_t disc_race_options[0x60];
    uint8_t last_owned[MOON_CONDUCTOR_CARS][0x4b8], last_event_row[151];
    uint32_t last_rng;
    int ghost_car;       /* the Time Trial's: car 1 drawn while it drives */
    /* The licence's ghost: the player's car as it was drawn (simulation frame, place,
       rotation, wheels) through the best passed attempt, drawn see-through beside the
       next. Presentation only: no car is added to the simulation. */
    struct {
        float *s; /* LIC_SAMPLE floats each */
        size_t n, cap;
    } lic_rec;
    struct {
        float *s;
        size_t n, cap; /* cap: the buffer's room, kept when it swaps with the recording's */
        uint32_t time;
        char course[64], car[64];
        int on;
    } lic_ghost;
    race_smoke *smoke;   /* the tyres' smoke (the world's +0x31D0) */
    race_leaves *leaves; /* the leaves the wheels throw up (the world's +0x3238) */
    /* The Time Trial's ghost kept for the session (the PS2 keeps the best
       lap's recording while the Time Trial goes on, and its best-lap
       replay can be saved and loaded): the course and car it was driven
       with, the car at the lap's start, the start's remaining thirds and
       step fraction, its time and commands */
    struct {
        int on;
        char course[32], car[96];
        uint8_t state[GT4_GHOST_CAR];
        uint32_t rest, lap;
        float frac;
        uint8_t *tape;
        size_t steps;
    } ghost;
    int power_unit; /* the unit_power option (PS HP BHP CH kW CV PF) */
    /* the replay's opening (race_hud_draw_opening): the player's car as
       the race took it */
    int open_on, open_front, open_rear;
    float open_power;
};
static uint32_t thunder_random(uint32_t *state)
{
    uint32_t x = *state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *state = x ? x : 0x6d2b79f5u;
    return *state;
}

static float thunder_noise(uint32_t *state)
{
    return ((int32_t)(thunder_random(state) >> 8) / 8388608.f) - 1.f;
}

static void custom_thunder(unsigned serial)
{
    char *root = moon_pref_path();
    char path[1200];
    SDL_AudioSpec spec;
    Uint8 *wav = NULL;
    Uint32 len = 0;
    if (!root)
        return;
    /* The captain's strikes: custom/thunder1.wav .. thunder3.wav, one of the
       ones that is there chosen at random per strike (custom/thunder.wav
       still counts as an extra take). */
    {
        static const char *const names[] = {"thunder1.wav", "thunder2.wav", "thunder3.wav",
                                            "thunder.wav"};
        enum { count = (int)(sizeof names / sizeof names[0]) };
        char present[count][1200];
        int have = 0;
        for (int i = 0; i < count; i++) {
            snprintf(path, sizeof path, "%scustom/%s", root, names[i]);
            FILE *probe = fopen(path, "rb");
            if (!probe)
                continue;
            fclose(probe);
            snprintf(present[have], sizeof present[have], "%s", path);
            have++;
        }
        if (have > 0) {
            /* Stir once per strike: two eliminations in a row should not
               always play the same take, and the serial keeps it in the log. */
            static unsigned spins;
            spins = spins * 1103515245u + 12345u + serial * 2654435761u;
            snprintf(path, sizeof path, "%s", present[(spins >> 16) % (unsigned)have]);
            fprintf(stderr, "custom modes: thunder take %s\n", path);
        }
    }
    if (!SDL_LoadWAV(path, &spec, &wav, &len)) {
        /* The disc's SE table has no thunder/kaminari/lightning entry (only
           rain_noiz), so synthesise the strike instead of shipping a file:
           a bright crack, then three rolling low lobes, stereo and seeded by
           the elimination serial so a log can reproduce it. */
        const int rate = 48000;
        const int frames = rate * 26 / 5; /* 5.2 s */
        int16_t *pcm = malloc((size_t)frames * 2 * sizeof *pcm);
        float *mix = malloc((size_t)frames * 2 * sizeof *mix);
        if (pcm && mix) {
            uint32_t seed = 0x9e3779b9u ^ (serial * 2654435761u);
            uint32_t jstate;
            uint32_t noise_state[2];
            float hp_lp[2] = {0.f, 0.f}, low_lp[2] = {0.f, 0.f};
            float lobe_start[3], lobe_attack[3], lobe_decay[3], lobe_level[3];
            float lobe_freq[3], lobe_phase[3][2];
            const float hp_alpha = 1.f - expf(-6.2831853f * 250.f / (float)rate);
            const float low_alpha = 1.f - expf(-6.2831853f * 70.f / (float)rate);
            const float target = 0.7079458f * 32767.f; /* -3 dBFS */
            float peak = 0.f, prev[2] = {0.f, 0.f};
            if (!seed)
                seed = 0x6d2b79f5u;
            jstate = seed;
            noise_state[0] = seed ^ 0xa511e9b3u;
            noise_state[1] = seed ^ 0x63d83595u;
            if (!noise_state[0])
                noise_state[0] = 0x1234567u;
            if (!noise_state[1])
                noise_state[1] = 0x7654321u;
            /* first lobe at 300-380 ms, then 500-800 ms and 600-900 ms apart */
            for (int l = 0; l < 3; l++) {
                float jitter = (float)(thunder_random(&jstate) >> 8) / 16777216.f;
                float gap = l == 0 ? 0.f : (l == 1 ? 0.50f : 0.60f) + jitter * .30f;
                lobe_start[l] = (l == 0 ? 0.30f + jitter * .08f : lobe_start[l - 1] + gap);
                lobe_attack[l] = 0.10f + .04f * (float)l + jitter * .03f;
                lobe_decay[l] = 0.65f + .30f * (float)l + jitter * .15f;
                lobe_level[l] = .60f - .14f * (float)l;
                lobe_freq[l] = 34.f + 4.f * (float)l + jitter * 5.f;
                lobe_phase[l][0] = jitter * 6.2831853f;
                lobe_phase[l][1] = lobe_phase[l][0] + 1.7f + .9f * (float)l;
            }
            for (int i = 0; i < frames; i++) {
                float t = (float)i / (float)rate;
                float crack_env = (1.f - expf(-t / .006f)) * expf(-t / .18f);
                float snap_env = expf(-t / .022f);
                float lobe_env[3] = {0.f, 0.f, 0.f};
                float body = 0.f, clap = 0.f;
                for (int l = 0; l < 3; l++) {
                    float d = t - lobe_start[l];
                    if (d > 0.f) {
                        lobe_env[l] = (1.f - expf(-d / lobe_attack[l])) *
                                      expf(-d / lobe_decay[l]);
                        body += lobe_level[l] * lobe_env[l];
                        clap += lobe_level[l] * lobe_env[l] * expf(-d / .07f);
                    }
                }
                for (int c = 0; c < 2; c++) {
                    float n = thunder_noise(&noise_state[c]);
                    float bright, low, tones = 0.f;
                    hp_lp[c] += hp_alpha * (n - hp_lp[c]);
                    low_lp[c] += low_alpha * (n - low_lp[c]);
                    bright = n - hp_lp[c];
                    low = low_lp[c];
                    for (int l = 0; l < 3; l++) {
                        if (lobe_env[l] <= 0.f)
                            continue;
                        float f = lobe_freq[l];
                        float ph = lobe_phase[l][c];
                        tones += lobe_level[l] * lobe_env[l] *
                                 (sinf(6.2831853f * f * t + ph) +
                                  .55f * sinf(6.2831853f * f * 1.5f * t + ph * .7f) +
                                  .30f * sinf(6.2831853f * f * 2.1f * t + ph * 1.3f));
                    }
                    float v = bright * (.55f * crack_env + .15f * snap_env) +
                              bright * clap * .35f + body * (low * 3.2f + tones * .85f);
                    /* A touch of inter-channel delay keeps the roll wide. */
                    float out = .82f * v + .18f * prev[c];
                    prev[c] = v;
                    mix[2 * i + c] = out;
                    if (out > peak)
                        peak = out;
                    else if (-out > peak)
                        peak = -out;
                }
            }
            if (peak > 1e-6f) {
                float gain = target / peak;
                for (int i = 0; i < frames * 2; i++) {
                    float v = mix[i] * gain;
                    if (v > 32767.f)
                        v = 32767.f;
                    if (v < -32768.f)
                        v = -32768.f;
                    pcm[i] = (int16_t)v;
                }
            } else
                memset(pcm, 0, (size_t)frames * 2 * sizeof *pcm);
            {
                int played = plat_audio_play(pcm, (size_t)frames, rate, 2);
                fprintf(stderr, "custom modes: thunder source=synth frames=%d played=%d\n", frames,
                        played);
                fprintf(stderr, "custom modes: thunder layers=4 frames=%d peak=%.3f seed=%u\n",
                        frames, (double)(target / 32767.f), seed);
            }
        }
        free(mix);
        free(pcm);
        free(root);
        return;
    }
    SDL_AudioCVT cvt;
    int need = SDL_BuildAudioCVT(&cvt, spec.format, spec.channels, spec.freq, AUDIO_S16SYS, 2,
                                 48000);
    if (need < 0) {
        fprintf(stderr, "custom modes: thunder cannot convert: %s\n", SDL_GetError());
        SDL_FreeWAV(wav);
        free(root);
        return;
    }
    cvt.len = (int)len;
    cvt.buf = malloc((size_t)len * (size_t)cvt.len_mult);
    if (!cvt.buf) {
        SDL_FreeWAV(wav);
        free(root);
        return;
    }
    memcpy(cvt.buf, wav, len);
    if (SDL_ConvertAudio(&cvt) == 0) {
        int frames = cvt.len_cvt / 4;
        int played = frames > 0 ? plat_audio_play((const int16_t *)cvt.buf, (size_t)frames, 48000, 2)
                                : 0;
        fprintf(stderr, "custom modes: thunder source=wav frames=%d played=%d seed=%u\n", frames,
                played, serial);
    } else
        fprintf(stderr, "custom modes: thunder convert failed: %s\n", SDL_GetError());
    free(cvt.buf);
    SDL_FreeWAV(wav);
    free(root);
}




void race_game_set_elimination(race_game *g, int on, int thunder)
{
    if (g && g->run) {
        g->elim_seen = 0;
        g->strike_pending = 0;
        g->strike_thunder = 0;
        g->strike_serial = 0;
        g->music_muted = 0;
        g->elim_thunder = thunder != 0;
        g->player_failed = 0;
        g->player_fail_taken = 0;
        g->player_fail_lap = 0;
        g->player_fail_running = 0;
        g->player_fail_time = 0;
        g->fail_test_done = 0;
        gt4_race_run_set_elimination(g->run, on);
        gt4_race_run_set_elimination_thunder(g->run, thunder);
    }
}

unsigned race_game_take_strike(race_game *g, int *thunder)
{
    unsigned serial;
    if (!g || !g->strike_pending)
        return 0;
    serial = g->strike_serial;
    if (thunder)
        *thunder = g->strike_thunder;
    g->strike_pending = 0;
    g->strike_serial = 0;
    g->strike_thunder = 0;
    return serial;
}

int race_game_fail_test(race_game *g)
{
    int running;
    if (!g || !g->run || !g->ready || g->replaying || g->split)
        return 0;
    if (!gt4_race_run_elimination(g->run)) {
        fprintf(stderr, "custom modes: fail test (K) refused, elimination off\n");
        return 0;
    }
    running = gt4_race_run_elimination_test_fail(g->run);
    if (!running) {
        fprintf(stderr, "custom modes: fail test (K) refused, countdown=%d\n",
                gt4_race_run_countdown(g->run, 0));
        return 0;
    }
    fprintf(stderr, "custom modes: fail test (K) running=%d\n", running);
    return 1;
}

int race_game_strike_test(race_game *g)
{
    int serial;
    if (!g || !g->run || !g->ready || g->replaying || g->split)
        return 0;
    if (!gt4_race_run_elimination(g->run)) {
        fprintf(stderr, "custom modes: strike test (L) refused, elimination off\n");
        return 0;
    }
    serial = gt4_race_run_elimination_test_cut(g->run);
    if (!serial) {
        fprintf(stderr, "custom modes: strike test (L) refused, countdown=%d\n",
                gt4_race_run_countdown(g->run, 0));
        return 0;
    }
    /* The natural path arms the presentation from the frame step; a forced
       cut has to arm it here or the round simply ends with no strike. */
    if (gt4_race_run_elimination_player(g->run)) {
        g->strike_pending = 1;
        g->strike_thunder = gt4_race_run_elimination_thunder(g->run);
        g->strike_serial = (unsigned)serial;
        if (g->strike_thunder)
            g->music_muted = 1;
    }
    fprintf(stderr, "custom modes: strike test (L) serial=%d\n", serial);
    return 1;
}

void race_game_mute_music(race_game *g, int on)
{
    if (g) {
        g->music_muted = on != 0;
        race_audio_mute_music(g->audio, on);
    }
}

void race_game_set_strike_visual(race_game *g, double age, unsigned serial)
{
    if (g && g->view)
        race_view_set_strike(g->view, age >= 0.0 && age < 1.05, age, serial);
}

int race_game_elimination(const race_game *g)
{
    return g && g->run ? gt4_race_run_elimination(g->run) : 0;
}

int race_game_ai_lab_panel_open(const race_game *g)
{
    return g && g->ai_lab && g->lab_panel ? 1 : 0;
}

unsigned race_game_frames(const race_game *g)
{
    return g && g->run ? gt4_race_run_frames(g->run) : 0;
}

int race_game_field_count(const race_game *g)
{
    return g && g->run ? gt4_race_run_field_size(g->run) : 0;
}

int race_game_elimination_thunder(const race_game *g)
{
    return g ? g->elim_thunder : 0;
}

int race_game_take_player_fail(race_game *g)
{
    if (!g || !g->player_failed || g->player_fail_taken)
        return 0;
    g->player_fail_taken = 1;
    return 1;
}

int race_game_player_failed(const race_game *g)
{
    return g && g->player_failed ? 1 : 0;
}

uint32_t race_game_player_fail_time(const race_game *g)
{
    return g ? g->player_fail_time : 0;
}

int race_game_player_fail_lap(const race_game *g)
{
    return g ? g->player_fail_lap : 0;
}



static float speed_lens_scale(const race_game *g, int view)
{
    /* --ai-lab: the captain's lab is a wired-in debug view; the speed lens
       is part of the sense-of-speed package and must read the slowest
       state here. Gated on the lab flag, so a normal race is untouched. */
    if (g && g->ai_lab)
        return 1.f;
    if (view != 1 || !video_settings_speed_fov())
        return 1.f;
    float deg = (float)video_settings_speed_fov_degrees() * video_settings_speed_level();
    if (deg <= 0.f)
        return 1.f;
    if (deg > 30.f)
        deg = 30.f;
    const float rad = 0.017453292f;
    /* focal for 60+deg, relative to the stock 60-degree chase lens:
       1/tan(30) is the stock sx, so the reciprocal below widens, not narrows. */
    return tanf(30.f * rad) / tanf((60.f + deg) * .5f * rad);
}

static float speed_noise(float x, unsigned seed)
{
    float fi = floorf(x);
    int i = (int)fi;
    float f = x - fi;
    unsigned a = (unsigned)i * 0x9e3779b9u + seed, b = (unsigned)(i + 1) * 0x9e3779b9u + seed;
    a ^= a >> 16;
    a *= 0x85ebca6bu;
    a ^= a >> 13;
    b ^= b >> 16;
    b *= 0x85ebca6bu;
    b ^= b >> 13;
    float g0 = (float)(a & 0xffffu) / 32767.5f - 1.f;
    float g1 = (float)(b & 0xffffu) / 32767.5f - 1.f;
    float u = f * f * (3.f - 2.f * f);
    return (g0 * f + (g1 * (f - 1.f) - g0 * f) * u) * 2.f;
}

static void speed_camera_apply(race_game *g, int view, float eye[3], float rows[9], double dt)
{
    if (!g || view != 1 || g->replaying || dt <= 0)
        return;
    gt4_race_hud h;
    float speed = gt4_race_run_hud(g->run, 0, &h) ? h.speed : g->speed_prev_ms;
    float prev = g->speed_prev_ms;
    g->speed_prev_ms = speed;
    float accel = (speed - prev) / (float)dt;
    g->speed_accel += (accel - g->speed_accel) * (1.f - expf((float)-dt / .05f));
    if (video_settings_speed_cam_lag()) {
        float target = fmaxf(-.18f, fminf(.18f, -g->speed_accel * .006f));
        float k = 1.f - expf((float)-dt / .12f);
        for (int i = 0; i < 3; i++) {
            g->speed_lag[i] += (rows[6 + i] * target - g->speed_lag[i]) * k;
            eye[i] += g->speed_lag[i];
        }
    } else {
        for (int i = 0; i < 3; i++)
            g->speed_lag[i] *= .9f;
    }
    if (video_settings_speed_shake()) {
        float bump = fminf(1.f, fabsf(accel) * .01f + fabsf(speed - prev) * .02f);
        g->speed_shake_trauma = fminf(1.f, g->speed_shake_trauma + bump * .05f);
        g->speed_shake_trauma = fmaxf(0.f, g->speed_shake_trauma - (float)dt * .9f);
        float amp = .15f * g->speed_shake_trauma * g->speed_shake_trauma;
        g->speed_noise_time += (float)dt;
        float yaw = speed_noise(g->speed_noise_time * 7.f, 0x1234u) * amp;
        float pitch = speed_noise(g->speed_noise_time * 9.f + 13.f, 0x5678u) * amp;
        float a = yaw * .017453292f, ca = cosf(a), sa = sinf(a);
        for (int k = 0; k < 3; k++) {
            float r = rows[k], f = rows[6 + k];
            rows[k] = ca * r - sa * f;
            rows[6 + k] = sa * r + ca * f;
        }
        a = pitch * .017453292f;
        ca = cosf(a);
        sa = sinf(a);
        for (int k = 0; k < 3; k++) {
            float u = rows[3 + k], f = rows[6 + k];
            rows[3 + k] = ca * u - sa * f;
            rows[6 + k] = sa * u + ca * f;
        }
    }
}

/* Right-mouse free look: orbit the authored chase pose around the car, with
   no roll, and ease back to that pose when the button is released. Nothing
   is touched when the button is not held. */
#define FREE_LOOK_RETURN_SECONDS .4f
#define FREE_LOOK_YAW_PER_PIXEL .004f
#define FREE_LOOK_PITCH_PER_PIXEL .003f
#define FREE_LOOK_PITCH_MIN (-12.f * .017453292f)
#define FREE_LOOK_PITCH_MAX (60.f * .017453292f)
#define FREE_LOOK_CLEARANCE .5f
#define FREE_LOOK_MIN_RADIUS 2.f

static void free_look_rotate_y(float v[3], float a)
{
    float c = cosf(a), s = sinf(a), x = v[0], z = v[2];
    v[0] = c * x + s * z;
    v[2] = -s * x + c * z;
}

static void free_look_rotate_axis(float v[3], const float axis[3], float a)
{
    float c = cosf(a), s = sinf(a), d = axis[0] * v[0] + axis[1] * v[1] + axis[2] * v[2];
    float cx = axis[1] * v[2] - axis[2] * v[1];
    float cy = axis[2] * v[0] - axis[0] * v[2];
    float cz = axis[0] * v[1] - axis[1] * v[0];
    for (int k = 0; k < 3; k++)
        v[k] = v[k] * c + (k == 0 ? cx : k == 1 ? cy : cz) * s + axis[k] * d * (1.f - c);
}

static void free_look_apply(race_game *g, int view, float eye[3], float rows[9], double dt)
{
    if (!g)
        return;
    int can = view == 1 && g->ready && !g->replaying && !g->split && !g->cinema.on &&
              !g->start_cam_on && !g->tv_on && !g->inspect_on && !g->lab_panel &&
              !race_game_is_paused(g);
    if (!can) {
        if (g->free_look.held) {
            g->free_look.held = 0;
            if (!g->cinema.on)
                SDL_SetRelativeMouseMode(SDL_FALSE);
        }
        g->free_look.yaw = g->free_look.pitch = 0;
        g->free_look.gain = g->free_look.return_left = 0;
        return;
    }
    int rmb = (SDL_GetMouseState(NULL, NULL) & SDL_BUTTON_RMASK) != 0;
    if (rmb && !g->free_look.held) {
        g->free_look.held = 1;
        g->free_look.return_left = 0;
        g->free_look.gain = 1;
        SDL_SetRelativeMouseMode(SDL_TRUE);
        return; /* ignore the cursor's jump into relative mode */
    }
    if (!rmb && g->free_look.held) {
        g->free_look.held = 0;
        if (!g->cinema.on)
            SDL_SetRelativeMouseMode(SDL_FALSE);
        g->free_look.return_left = FREE_LOOK_RETURN_SECONDS;
    }
    if (g->free_look.held) {
        int dx = 0, dy = 0;
        SDL_GetRelativeMouseState(&dx, &dy);
        g->free_look.yaw -= (float)dx * FREE_LOOK_YAW_PER_PIXEL;
        /* Mouse up (dy < 0) looks up: the authored camera rose when the pitch
           grew, so the vertical axis is flipped here only. */
        g->free_look.pitch -= (float)dy * FREE_LOOK_PITCH_PER_PIXEL;
        if (g->free_look.pitch < FREE_LOOK_PITCH_MIN)
            g->free_look.pitch = FREE_LOOK_PITCH_MIN;
        if (g->free_look.pitch > FREE_LOOK_PITCH_MAX)
            g->free_look.pitch = FREE_LOOK_PITCH_MAX;
        g->free_look.gain = 1;
    } else if (g->free_look.return_left > 0) {
        g->free_look.return_left -= (float)dt;
        if (g->free_look.return_left <= 0) {
            g->free_look.return_left = 0;
            g->free_look.yaw = g->free_look.pitch = 0;
            g->free_look.gain = 0;
        } else {
            float t = g->free_look.return_left / FREE_LOOK_RETURN_SECONDS;
            g->free_look.gain = t * t; /* ease out of the orbit, into the authored pose */
        }
    } else
        g->free_look.gain = 0;
    if (g->free_look.gain <= 0 || (!g->free_look.yaw && !g->free_look.pitch))
        return;
    float car[3], rot[9];
    if (!g->run || !gt4_race_run_pose(g->run, 0, car, rot, NULL))
        return;
    float yaw = g->free_look.yaw * g->free_look.gain;
    float pitch = g->free_look.pitch * g->free_look.gain;
    float rel[3] = {eye[0] - car[0], eye[1] - car[1], eye[2] - car[2]};
    free_look_rotate_y(rel, yaw);
    for (int k = 0; k < 3; k++)
        free_look_rotate_y(rows + k * 3, yaw);
    float right[3] = {rows[0], rows[1], rows[2]};
    free_look_rotate_axis(rel, right, pitch);
    for (int k = 0; k < 3; k++)
        free_look_rotate_axis(rows + k * 3, right, pitch);
    float radius = sqrtf(rel[0] * rel[0] + rel[1] * rel[1] + rel[2] * rel[2]);
    if (radius < FREE_LOOK_MIN_RADIUS && radius > 1e-4f) {
        float scale = FREE_LOOK_MIN_RADIUS / radius;
        for (int k = 0; k < 3; k++)
            rel[k] *= scale;
    }
    for (int k = 0; k < 3; k++)
        eye[k] = car[k] + rel[k];
    if (eye[1] < car[1] + FREE_LOOK_CLEARANCE)
        eye[1] = car[1] + FREE_LOOK_CLEARANCE;
}

/* a licence examination or training (desc.license 1, 2); a driving
   mission (3) races with the common display and results */
#define license_exam(g) ((g)->last_desc.license == 1 || (g)->last_desc.license == 2)
int race_game_mission_active(const race_game *g)
{
    return g && g->run && g->last_prepared && g->last_desc.license == 3;
}

/* the controller's command for the player's car, as the game reads it */
static int seed_bspec(race_game *g);
typedef struct {
    uint8_t flags, device, special;
    int8_t shift;
    int16_t steer, throttle, brake, reverse, handbrake;
} race_command;
static race_command command, command_2p;
static uint32_t player, player_2p;

static race_game *playing; /* the race whose player reads the controller */
static int host_read(void *u, uint32_t car, uint8_t *cmd, const uint8_t *ev)
{
    race_game *g = playing;
    (void)u;
    if (car != player && (!g || !g->split || car != player_2p))
        return 0;
    /* --ai-lab: car 0 is driven by the model; the harness input must not
       reach it. Feed a neutral pad so the game never takes the host
       controller path (which needs the original read in headless builds). */
    if (g && g->ai_lab && car == player) {
        memset(cmd, 0, 0x20);
        return 1;
    }
    const race_command *input = car == player ? &command : &command_2p;
    if (g && g->license_menu_playing) {
        if (g->license_menu_at < g->license_menu_steps)
            memcpy(cmd, g->license_menu_tape + 32 * g->license_menu_at++, 32);
        else
            memset(cmd, 0, 32);
        return 1; /* 003EAAC0: teacher recorder in Scene mode 2, no player recording. */
    }
    if (g && g->replaying) {
        size_t *at = car == player ? &g->tape_at : &g->tape_at_2p;
        size_t n = car == player ? g->tape_n : g->tape_n_2p;
        const uint8_t *tape = car == player ? g->tape : g->tape_2p;
        if (*at < n)
            memcpy(cmd, tape + (*at)++ * 0x20, 0x20);
        else {
            memset(cmd, 0, 0x20);
            cmd[1] = 1;
            cmd[3] = ev[3];
        }
        return 1;
    }
    cmd[0] = input->flags;
    cmd[1] = input->device; /* 1 digital pad, 2 analog pad */
    cmd[2] = (uint8_t)input->shift;
    cmd[3] = ev[3];
    memcpy(cmd + 4, &input->steer, 2);
    memcpy(cmd + 8, &input->throttle, 2);
    memcpy(cmd + 0xa, &input->brake, 2);
    /* 00349F48/00348EE8: +C reverse throttle, +7 nitrous request. */
    memcpy(cmd + 0xc, &input->reverse, 2);
    cmd[7] = input->special;
    memcpy(cmd + 0xe, &input->handbrake, 2);
    /* 00426D50: the event block's orders (ev+0x10, ev[3] bytes: the pit's
       and, for a car of kind 0/1, the B-Spec driver's at +0x14/+0x15) */
    memcpy(cmd + 0x10, ev + 0x10, ev[3] <= 0x10 ? ev[3] : 0x10);
    /* Test-only pad tape; normal session rules determine the outcome.
       The recorded bytes never write car state or solver parameters. */
    if (g && g->mission_test_pad) {
        if (fread(cmd, 1, 32, g->mission_test_pad) != 32) {
            memset(cmd, 0, 32);
            cmd[1] = 1;
            cmd[3] = ev[3];
        }
    }
    /* the recording ends with the player's finish (func_003BA260's state 4
       -> func_003BA3E8: the recorders closed, func_00346498 sets +0x38 and
       func_00346138 records no more) */
    if (g && (g->finished < 0 || (g->split && !GT4_U8(player_2p + 0x5b6)))) {
        /* 00426C50: one recorder per human entry. Both clocks keep
           advancing until the two-player result, including neutral inputs. */
        uint8_t **tape = car == player ? &g->tape : &g->tape_2p;
        size_t *n = car == player ? &g->tape_n : &g->tape_n_2p,
               *capacity = car == player ? &g->tape_cap : &g->tape_cap_2p;
        if (*n == *capacity) {
            size_t cap = *capacity ? *capacity * 2 : 60 * 60 * 4;
            uint8_t *t = realloc(*tape, cap * 0x20);
            if (!t)
                return 1;
            *tape = t;
            *capacity = cap;
        }
        memcpy(*tape + (*n)++ * 0x20, cmd, 0x20);
    }
    return 1;
}

static int host_wheel(void *u, uint32_t car, int16_t state[2])
{
    (void)u;
    (void)state;
    return car == player || (playing && playing->split && car == player_2p);
}

static SDL_GameController *rumble_pad;
static int host_write(void *u, uint32_t car, const uint8_t *out)
{
    (void)u;
    int port = car == player ? 0 : playing && playing->split && car == player_2p ? 1 : -1;
    if (port < 0)
        return 0;
    /* 00353EE8 writes out[2], 0x80 centred. Publish only that byte;
       the original force calculation and steering response are untouched. */
    int force_on = playing && !playing->pause && !playing->photo_held && !playing->replaying &&
                   !playing->demonstrating;
    plat_input_set_ffb(port, force_on ? (128.f - out[2]) / 127.f : 0.f);
    int rumble_on =
        force_on && menu_option_number(NULL, port ? "vibration_2p" : "vibration_1p", 1);
    rumble_pad = plat_sdl_pad(port);
    /* Playback is not a driven pad. Send zero as well as gating new output,
       so a live-race pulse cannot remain active when playback takes over. */
    if (rumble_pad)
        SDL_GameControllerRumble(rumble_pad,
                                 rumble_on ? (uint16_t)(out[1] > 127 ? 65535 : out[1] * 516) : 0,
                                 rumble_on && out[0] ? 32768 : 0, 100);
    return 1;
}

race_game *race_game_open(const char *disc)
{
    race_game *g = calloc(1, sizeof *g);
    if (!g)
        return NULL;
    g->disc = malloc(strlen(disc) + 1);
    if (g->disc)
        strcpy(g->disc, disc);
    g->view = race_view_open(disc);
    if (!g->disc || !g->view) {
        race_game_close(g);
        return NULL;
    }
    SDL_InitSubSystem(SDL_INIT_GAMECONTROLLER);
    {
        const char *err = NULL;
        g->vol = gt4_vol_open(disc, &err);
    }
    g->unit = 1;       /* the option unit_velocity's default (MPH) */
    g->power_unit = 1; /* unit_power: HP */
    g->camera = 1;
    g->ai_lab = ai_lab_request;
    g->lab_calc_on = g->lab_act_on = 1;
    video_set_speed_lab(g->ai_lab);
    g->ai_lab_view = ai_top_request ? 3 : 0;
    g->ai_lab_watch = ai_watch_request;
    g->ai_top_height = ai_top_height_request;
    if (g->ai_top_height < AI_LAB_TOP_HEIGHT_MIN)
        g->ai_top_height = AI_LAB_TOP_HEIGHT_MIN;
    if (g->ai_top_height > AI_LAB_TOP_HEIGHT_MAX)
        g->ai_top_height = AI_LAB_TOP_HEIGHT_MAX;
    g->ai_top_fixed = ai_top_request == 2;
    g->ai_top_fx = ai_top_fx_request;
    g->ai_top_fz = ai_top_fz_request;
    if (ai_top_request)
        fprintf(stderr, "ai lab: top height=%g\n", g->ai_top_height);
    g->bgm_enabled = 1;
    g->pit_mode_allowed = 1;            /* 003BFB90 +50: race options +970 default. */
    g->bgm_volume = g->se_volume = 120; /* menu option defaults */
    return g;
}

#define LIC_SAMPLE 25 /* frame, place 3, rotation 9, wheels 12 */
#define licence_exam_run(g) ((g)->last_prepared && (g)->last_desc.license == 1)
/* a passed licence attempt (gold 2, silver 3, bronze 4) quicker than the one held
   becomes the licence's ghost */
static void keep_licence_ghost(race_game *g)
{
    int32_t result;
    uint32_t time;
    if (!g->run || g->replaying || !licence_exam_run(g) || g->lic_rec.n < 2 ||
        !race_game_license_result(g, &result, &time) || result < 2 || result > 4)
        return;
    int same = g->lic_ghost.on && !strcmp(g->lic_ghost.course, g->last_course) &&
               !strcmp(g->lic_ghost.car, g->last_car);
    if (same && g->lic_ghost.time <= time)
        return;
    /* swap the buffers with their own room: the recording goes on in the old ghost's */
    float *s = g->lic_ghost.s;
    size_t cap = g->lic_ghost.cap;
    g->lic_ghost.s = g->lic_rec.s;
    g->lic_ghost.n = g->lic_rec.n;
    g->lic_ghost.cap = g->lic_rec.cap;
    g->lic_rec.s = s;
    g->lic_rec.cap = s ? cap : 0;
    g->lic_rec.n = 0;
    g->lic_ghost.time = time;
    snprintf(g->lic_ghost.course, sizeof g->lic_ghost.course, "%s", g->last_course);
    snprintf(g->lic_ghost.car, sizeof g->lic_ghost.car, "%s", g->last_car);
    g->lic_ghost.on = 1;
    fprintf(stderr, "ghost: licence attempt %u kept (%zu poses)\n", time, g->lic_ghost.n);
}
/* the run's best lap kept as the session's ghost, when it is better */
static void keep_ghost(race_game *g)
{
    keep_licence_ghost(g);
    const uint8_t *state, *tape;
    uint32_t rest, lap;
    float frac;
    size_t steps;
    uint8_t *copy;
    if (!g->run || !g->time_trial || g->replaying ||
        !gt4_race_run_ghost_get(g->run, &state, &rest, &frac, &lap, &tape, &steps))
        return;
    if (g->ghost.on && !strcmp(g->ghost.course, g->last_course) &&
        !strcmp(g->ghost.car, g->last_car) && g->ghost.lap <= lap)
        return;
    if (!(copy = malloc(steps * 0x20)))
        return;
    memcpy(copy, tape, steps * 0x20);
    free(g->ghost.tape);
    g->ghost.tape = copy;
    g->ghost.steps = steps;
    memcpy(g->ghost.state, state, GT4_GHOST_CAR);
    g->ghost.rest = rest;
    g->ghost.frac = frac;
    g->ghost.lap = lap;
    snprintf(g->ghost.course, sizeof g->ghost.course, "%s", g->last_course);
    snprintf(g->ghost.car, sizeof g->ghost.car, "%s", g->last_car);
    g->ghost.on = 1;
}

int race_game_has_ghost(const race_game *g)
{
    return g && (g->ghost.on || (licence_exam_run(g) && g->lic_ghost.on));
}
/* the licence's result is in: a passed attempt is kept now, so SaveGhost can offer it */
void race_game_keep_licence_ghost(race_game *g)
{
    if (g)
        keep_licence_ghost(g);
}

/* the session's ghost as a best-lap replay (labomode's MODE_SAVE_BESTLAP_REPLAY),
   its commands and car lent */
int race_game_ghost_export(race_game *g, gt4_replay_file *r)
{
    if (!g || !r)
        return 0;
    keep_ghost(g);
    if (licence_exam_run(g) && g->lic_ghost.on) {
        /* P: the licence's ghost as a best-lap file: its poses, one neutral command */
        static uint8_t neutral[0x20] = {0, 1};
        memset(r, 0, sizeof *r);
        r->kind = GT4_REPLAY_BEST_LAP;
        snprintf(r->course, sizeof r->course, "%s", g->lic_ghost.course);
        snprintf(r->car, sizeof r->car, "%s", g->lic_ghost.car);
        r->color = g->last_color;
        r->laps = 1;
        r->best_lap = r->race_time = g->lic_ghost.time;
        r->tape = neutral;
        r->steps = 1;
        r->license_poses = g->lic_ghost.s;
        r->license_pose_count = g->lic_ghost.n;
        snprintf(r->ghost_license, sizeof r->ghost_license, "%s", g->last_desc.license_code);
        return 1;
    }
    if (!g->ghost.on)
        return 0;
    memset(r, 0, sizeof *r);
    r->kind = GT4_REPLAY_BEST_LAP;
    snprintf(r->course, sizeof r->course, "%s", g->ghost.course);
    snprintf(r->car, sizeof r->car, "%s", g->ghost.car);
    r->color = g->last_color;
    r->laps = 1;
    r->tire = g->tire;
    r->manual = g->manual;
    r->assist_asm = g->assist_asm;
    r->assist_tcs = g->assist_tcs;
    r->time_trial = 1;
    r->best_lap = r->race_time = g->ghost.lap;
    r->tape = g->ghost.tape;
    r->steps = g->ghost.steps;
    r->ghost_car = g->ghost.state;
    r->ghost_rest = g->ghost.rest;
    r->ghost_frac = g->ghost.frac;
    return 1;
}

/* a saved best lap as the session's ghost: only for the course and car it
   was driven with (the car as it was is copied into the race whole) */
int race_game_ghost_import(race_game *g, const gt4_replay_file *r)
{
    uint8_t *copy;
    if (g && r && r->kind == GT4_REPLAY_BEST_LAP && r->license_poses && r->license_pose_count > 1) {
        /* a licence's saved ghost: for the same exam, course and car */
        float *s;
        size_t bytes = r->license_pose_count * LIC_SAMPLE * sizeof(float);
        if (!licence_exam_run(g) || strcmp(r->course, g->last_course) ||
            strcmp(r->car, g->last_car) ||
            (r->ghost_license[0] && strcmp(r->ghost_license, g->last_desc.license_code)) ||
            !(s = malloc(bytes)))
            return 0;
        memcpy(s, r->license_poses, bytes);
        free(g->lic_ghost.s);
        g->lic_ghost.s = s;
        g->lic_ghost.n = g->lic_ghost.cap = r->license_pose_count;
        g->lic_ghost.time = r->best_lap;
        snprintf(g->lic_ghost.course, sizeof g->lic_ghost.course, "%s", r->course);
        snprintf(g->lic_ghost.car, sizeof g->lic_ghost.car, "%s", r->car);
        g->lic_ghost.on = 1;
        return 1;
    }
    if (!g || !r || r->kind != GT4_REPLAY_BEST_LAP || !r->ghost_car || !r->steps ||
        strcmp(r->course, g->last_course) || strcmp(r->car, g->last_car) ||
        !(copy = malloc(r->steps * 0x20)))
        return 0;
    memcpy(copy, r->tape, r->steps * 0x20);
    free(g->ghost.tape);
    g->ghost.tape = copy;
    g->ghost.steps = r->steps;
    memcpy(g->ghost.state, r->ghost_car, GT4_GHOST_CAR);
    g->ghost.rest = r->ghost_rest;
    g->ghost.frac = r->ghost_frac;
    g->ghost.lap = r->best_lap;
    snprintf(g->ghost.course, sizeof g->ghost.course, "%s", r->course);
    snprintf(g->ghost.car, sizeof g->ghost.car, "%s", r->car);
    g->ghost.on = 1;
    return 1;
}

void race_game_stop(race_game *g)
{
    if (!g)
        return;
    if (g->cinema.on)
        race_game_cinematic_toggle(g);
    if (SDL_GetRelativeMouseMode())
        SDL_SetRelativeMouseMode(SDL_FALSE); /* the free view leaves it on */
    plat_texture_destroy(g->cinema.sample);
    plat_texture_destroy(g->cinema.image);
    memset(&g->cinema, 0, sizeof g->cinema);
    plat_input_set_ffb(0, 0);
    plat_input_set_ffb(1, 0);
    for (int port = 0; port < 2; port++) {
        SDL_GameController *pad = plat_sdl_pad(port);
        if (pad)
            SDL_GameControllerRumble(pad, 0, 0, 0);
    }
    if (g->mission_test_pad) {
        fclose(g->mission_test_pad);
        g->mission_test_pad = NULL;
    }
    g->photo_held = 0;
    g->mission_presentation = GT4_MISSION_RUNNING;
    if (g->split || g->hud_2p) {
        race_hud_close(g->hud);
        g->hud = NULL;
        race_hud_close(g->hud_2p);
        g->hud_2p = NULL;
    }
    if (g->license_motion)
        g->license_camera_cycle = (unsigned)g->concourse.camera_cycle;
    license_scene_close(g->license_scene);
    g->license_scene = NULL;
    for (unsigned i = 0; i < MOON_CONDUCTOR_CARS; i++)
        race_view_set_pit_crew(g->view, i, NULL);
    license_scene_close(g->pit_scene);
    g->pit_scene = NULL;
    for (int i = 5; i >= 0; i--) {
        gt4_license_motion_close(g->pit_motion[i]);
        g->pit_motion[i] = NULL;
    }
    memset(g->pit_crew, 0, sizeof g->pit_crew);
    gt4_license_motion_close(g->license_motion);
    g->license_motion = NULL;
    memset(&g->concourse, 0, sizeof g->concourse);
    keep_ghost(g);
    race_audio_close(g->audio);
    g->audio = NULL;
    race_bspec_close(g->bspec_ui);
    g->bspec_ui = NULL;
    race_pitmenu_close(g->pitmenu);
    g->pitmenu = NULL;
    if (g->loading) /* the loader finishes, what it made dropped */
        while (race_view_poll(g->view, 1) == 0)
            plat_sleep_ms(5);
    gt4_pregrid_close(g->pregrid);
    g->pregrid = NULL;
    g->pregrid_acc = 0;
    g->pregrid_tried = 0;
    free(g->license_menu_tape);
    g->license_menu_tape = NULL;
    g->license_menu_playing = 0;
    g->license_menu_at = g->license_menu_steps = 0;
    gt4_license_motion_close(g->license_menu_motion);
    g->license_menu_motion = NULL;
    g->license_menu_ticks = 0;
    gt4_tvcam_close(g->tvcam);
    g->tvcam = NULL;
    g->tv_tried = 0;
    gt4_dive_close(g->dive);
    g->dive = NULL;
    g->dive_tried = g->dive_had = 0;
    race_view_clear(g->view);
    race_game_fail_close(g);
    race_result_close(g->result);
    race_pause_close(g->pause);
    g->pause = NULL;
    race_pause_close(g->pause_ready);
    g->pause_ready = NULL;
    g->quit = 0;
    g->result = NULL;
    for (int i = 0; i < 3; i++) {
        r3d_mesh_destroy(g->trophy[i]);
        g->trophy[i] = NULL;
        free(g->trophy_env[i].rgba);
        memset(&g->trophy_env[i], 0, sizeof g->trophy_env[i]);
    }
    g->trophy_tried = 0;
    gt4_license_motion_close(g->license_start_motion);
    g->license_start_motion = NULL;
    g->license_start_left = 0;
    g->license_start_tried = 0;
    gt4_motion_bank_close(g->start_cam);
    g->start_cam = NULL;
    g->start_cam_tried = g->start_cam_on = 0;
    g->inspect_on = g->inspect_seeded = 0;
    g->film_clock = 0;
    gt4_race_run_close(g->run);
    g->run = NULL;
    g->player_failed = 0;
    g->player_fail_taken = 0;
    g->player_fail_lap = 0;
    g->player_fail_running = 0;
    g->player_fail_time = 0;
    g->fail_test_done = 0;
    g->loading = g->ready = 0;
    g->hud_preparing = 0;
    g->ghost_car = 0;
    if (gt4_wheel_smoke_user == g) {
        gt4_wheel_smoke = NULL;
        gt4_wheel_leaves = NULL;
        gt4_wheel_smoke_user = NULL;
    }
    race_view_set_smoke(g->view, NULL);
    race_smoke_close(g->smoke);
    g->smoke = NULL;
    race_view_set_leaves(g->view, NULL);
    race_leaves_close(g->leaves);
    g->leaves = NULL;
    gt4_phys_pad.read = NULL;
    gt4_phys_pad.wheel_state = NULL;
    gt4_phys_pad.write = NULL;
}

void race_game_close(race_game *g)
{
    if (g) {
        free(g->tape);
        free(g->tape_2p);
    }
    free(g->lap_chime_pcm);
    g->lap_chime_pcm = NULL;
    if (playing == g)
        playing = NULL;
    if (!g)
        return;
    free(g->before_demo.tape);
    gt4_disc_replay_close(g->disc_replays);
    race_game_stop(g);
    race_view_close(g->view);
    race_hud_close(g->hud);
    race_hud_close(g->hud_2p);
    gt4_vol_close(g->vol);
    g->pad = NULL; /* platform owns controller handles, including hotplug */
    free(g->ghost.tape);
    free(g->lic_rec.s);
    free(g->lic_ghost.s);
    free(g->disc);
    free(g->license_log_points);
    free(g->log_b_points);
    plat_texture_destroy(g->license_screen);
    screen_setting_close(&g->screen_setting);
    free(g->lab_tracks);
    free(g->lab_cars);
    free(g);
}

/* --ai-lab's menu cycles the two original label tables the menus and
   the race build already read: COURSE.idi and GENERIC_CAR.idi. Both are
   copied once, so the disc buffer can be freed here. */
static int lab_read_idi(gt4_vol *vol, const char *path, char (**out)[64], int *out_n)
{
    size_t n = 0, count;
    uint8_t *bytes;
    char(*labels)[64];
    int k = 0;
    if (!vol || !out || !out_n)
        return 0;
    bytes = gt4_vol_read(vol, path, &n);
    count = gt4_specdb_idi_count(bytes, n);
    labels = count ? calloc(count, sizeof *labels) : NULL;
    for (size_t i = 0; labels && i < count; i++) {
        const char *label = NULL;
        uint32_t id = 0;
        if (gt4_specdb_idi_at(bytes, n, i, &label, &id) && label && label[0] &&
            strlen(label) < sizeof labels[0]) {
            snprintf(labels[k], sizeof labels[0], "%s", label);
            k++;
        }
    }
    free(bytes);
    *out = labels;
    *out_n = k;
    return k;
}

static int lab_label_index(char(*labels)[64], int count, const char *label)
{
    for (int i = 0; label && *label && i < count; i++)
        if (!strcmp(labels[i], label))
            return i;
    return 0;
}

static void race_lab_lists_load(race_game *g)
{
    if (!g || g->lab_lists_loaded || !g->vol)
        return;
    g->lab_lists_loaded = 1;
    lab_read_idi(g->vol, "/specdb/GT4_US2560/COURSE.idi", &g->lab_tracks,
                 &g->lab_track_count);
    lab_read_idi(g->vol, "/specdb/GT4_US2560/GENERIC_CAR.idi", &g->lab_cars,
                 &g->lab_car_count);
    fprintf(stderr, "ai lab: track list COURSE.idi = %d entries; car list GENERIC_CAR.idi = %d "
                    "entries\n",
            g->lab_track_count, g->lab_car_count);
}

/* Selection follows the race that was just built, and the calculation log
   starts empty for it. */
static void race_lab_sync(race_game *g, const char *course, const char *car)
{
    if (!g || !g->ai_lab)
        return;
    race_lab_lists_load(g);
    g->lab_track = lab_label_index(g->lab_tracks, g->lab_track_count, course);
    g->lab_car = lab_label_index(g->lab_cars, g->lab_car_count, car);
    if (g->lab_track < 0 || g->lab_track >= g->lab_track_count)
        g->lab_track = 0;
    if (g->lab_car < 0 || g->lab_car >= g->lab_car_count)
        g->lab_car = 0;
    g->lab_mode = g->ai_difficulty >= 0 && g->ai_difficulty < 5 ? g->ai_difficulty : 0;
    g->lab_hero = ai_hero_request >= 0 ? ai_hero_request : g->lab_mode;
    g->lab_opponents = g->lab_mode;
    g->lab_aggression = g->lab_mode > 0 ? g->lab_mode - 1 : 0;
    if (g->lab_aggression < 0)
        g->lab_aggression = 0;
    if (g->lab_aggression > 3)
        g->lab_aggression = 3;
    g->lab_phantoms = gt4_race_run_phantom_count(g->run);
    if (g->lab_phantoms < 0)
        g->lab_phantoms = 0;
    if (g->lab_phantoms > MOON_MAX_PHANTOMS)
        g->lab_phantoms = MOON_MAX_PHANTOMS;
    g->lab_log_n = g->lab_log_head = 0;
    g->lab_log_src = -1;
    g->lab_log_prev_line = g->lab_log_prev_lane = g->lab_log_prev_rival = -1;
    g->lab_log_prev_target = -1.f;
    g->lab_lane_on = 0;
    g->lab_log_frame = 0;
    g->lab_log_second = 0;
    g->lab_act_n = g->lab_act_head = 0;
    g->lab_contact_frames = 0;
    memset(g->lab_act_count, 0, sizeof g->lab_act_count);
    for (int i = 0; i < MOON_MAX_CARS; i++)
        g->lab_ai_prev_decision[i] = g->lab_ai_prev_target[i] = -1;
}

/* Enter in the panel: the chosen entries become the next race, applied as
   the pause menu's Retry is (the app owns the loading transition). */
static int race_lab_apply(race_game *g, char *msg, size_t len)
{
    if (!g || !g->ai_lab)
        return 0;
    race_lab_lists_load(g);
    if (g->lab_track_count > 0) {
        g->lab_track = (g->lab_track % g->lab_track_count + g->lab_track_count) %
                       g->lab_track_count;
        snprintf(g->last_course, sizeof g->last_course, "%s", g->lab_tracks[g->lab_track]);
    }
    if (g->lab_car_count > 0) {
        g->lab_car = (g->lab_car % g->lab_car_count + g->lab_car_count) % g->lab_car_count;
        snprintf(g->last_car, sizeof g->last_car, "%s", g->lab_cars[g->lab_car]);
    }
    g->lab_mode = (g->lab_mode % 5 + 5) % 5;
    g->lab_hero = (g->lab_hero % 5 + 5) % 5;
    g->lab_opponents = (g->lab_opponents % 5 + 5) % 5;
    g->lab_aggression = (g->lab_aggression % 4 + 4) % 4;
    g->lab_phantoms = (g->lab_phantoms % (MOON_MAX_PHANTOMS + 1) + (MOON_MAX_PHANTOMS + 1)) %
                      (MOON_MAX_PHANTOMS + 1);
    ai_hero_request = g->lab_hero;
    ai_opponents_request = g->lab_opponents;
    g->ai_difficulty = g->lab_opponents;
    field_size_request = MOON_CONDUCTOR_CARS + g->lab_phantoms;
    g->lab_panel = 0;
    /* race_game_restart hands start_impl these same pointers; give it a
       separate source so its last_others copy is not a self-copy. The lab's
       CAR row is one-make: every official opponent becomes the chosen car,
       and start_impl applies the same id to the phantom slots. */
    snprintf(g->lab_uniform_car, sizeof g->lab_uniform_car, "%s", g->last_car);
    for (int i = 0; i < g->last_nothers && i < MOON_MAX_CARS - 1; i++) {
        snprintf(g->lab_restart_others[i], sizeof g->lab_restart_others[i], "%s",
                 g->lab_uniform_car);
        g->last_other_ptr[i] = g->lab_restart_others[i];
    }
    g->retry_requested = 1;
    fprintf(stderr, "ai lab: apply track=%s car=%s mode=%d hero=%d opponents=%d aggression=%d phantoms=%d one-make=1\n",
            g->last_course, g->last_car, g->lab_mode, g->lab_hero, g->lab_opponents,
            g->lab_aggression, g->lab_phantoms);
    (void)msg;
    (void)len;
    return 1;
}

#include "race_game_license.inc"

static int race_game_start_impl(race_game *g, const char *course, const char *car, int color,
                                const char *const *others, const int *colors, int nothers,
                                const gt4_race_desc *prepared, char *msg, size_t len)
{
    if(!prepared || !prepared->owned_car[0] || prepared->license) g->bspec_career=NULL;
    gt4_race_desc d;
    const char *err = NULL;
    gt4_vol *vol;
    uint8_t *labels;
    size_t n = 0;
    char prepared_labels[MOON_CONDUCTOR_CARS][96];
    const char *prepared_others[MOON_CONDUCTOR_CARS - 1];
    const char *one_make_others[MOON_CONDUCTOR_CARS - 1];
    int prepared_colors[MOON_CONDUCTOR_CARS - 1];
    int phantom_n = 0;
    char phantom_names[MOON_MAX_PHANTOMS][128] = {{0}};
    memset(&d, 0, sizeof d);
    msg[0] = 0;
    if (!g)
        return 0;
    if (g->ai_lab && lab_one_make_request[0]) {
        snprintf(g->lab_uniform_car, sizeof g->lab_uniform_car, "%s", lab_one_make_request);
        lab_one_make_request[0] = 0;
    }
    if (g->ai_lab && lab_opponent_request[0]) {
        snprintf(g->lab_opponent_car, sizeof g->lab_opponent_car, "%s", lab_opponent_request);
        lab_opponent_request[0] = 0;
    }
    race_game_stop(g);
    /* MOption.apply publishes MUnit globally (004365B8 +4C..68), so
       prepared license/mission/career races use the same applied units. */
    if (menu_option_text(NULL, "unit_velocity", NULL))
        race_game_apply_units(g, NULL);
    g->finished = -1;
    if (nothers > MOON_CONDUCTOR_CARS - 1) {
        fprintf(stderr,
                "race: %d opponents requested; the conductor takes %d official opponents, the "
                "rest are phantoms\n",
                nothers, MOON_CONDUCTOR_CARS - 1);
        nothers = MOON_CONDUCTOR_CARS - 1;
    }
    /* --ai-lab-one-make / the panel's CAR row: the labels the view loads for
       the hero and every official opponent are the same car. This happens
       before the descriptor is composed, so the field is really one-make,
       not only its logged ids. A later panel Apply overwrites the same
       g->lab_uniform_car and takes the same path. */
    {
        if (!prepared && g->ai_lab && g->lab_uniform_car[0]) {
            car = g->lab_uniform_car;
            for (int i = 0; i < nothers; i++)
                one_make_others[i] = g->lab_uniform_car;
            others = one_make_others;
        }
        if (!prepared && g->ai_lab && g->lab_opponent_car[0]) {
            for (int i = 0; i < nothers; i++)
                one_make_others[i] = g->lab_opponent_car;
            others = one_make_others;
        }
    }
    vol = gt4_vol_open(g->disc, &err);
    labels = vol ? gt4_vol_read(vol, "/specdb/GT4_US2560/GENERIC_CAR.idi", &n) : NULL;
    if (g->ai_lab && g->lab_opponent_car[0]) {
        uint32_t oid = 0;
        if (!labels || !gt4_specdb_label(labels, n, g->lab_opponent_car, &oid)) {
            fprintf(stderr, "ai lab: unknown opponent car %s\n", g->lab_opponent_car);
            snprintf(msg, len, "unknown opponent car %s", g->lab_opponent_car);
            free(labels);
            gt4_vol_close(vol);
            return 0;
        }
    }
    if (prepared) {
        d = *prepared;
        course = d.course;
        nothers = d.cars - 1;
        for (int i = 0; i < d.cars; i++) {
            const char *label = labels ? gt4_specdb_label_for_id(labels, n, d.car[i]) : NULL;
            if (!label || strlen(label) >= sizeof prepared_labels[i]) {
                snprintf(msg, len, "unknown prepared car %u", d.car[i]);
                free(labels);
                gt4_vol_close(vol);
                return 0;
            }
            snprintf(prepared_labels[i], sizeof prepared_labels[i], "%s", label);
            if (i)
                prepared_others[i - 1] = prepared_labels[i];
        }
        car = prepared_labels[0];
        others = prepared_others;
    }
    if (!prepared)
        snprintf(d.course, sizeof d.course, "%s", course);
    snprintf(g->hud_course, sizeof g->hud_course, "%s", course);
    if (!prepared) {
        d.laps = getenv("MOON_RACE_LAPS") ? atoi(getenv("MOON_RACE_LAPS"))
                                             : g->laps; /* tests: a shorter race */
        d.tire = g->tire;
        d.time_trial = g->time_trial;
        d.world_mode = g->world_mode;
        if (g->arcade_owned_on)
            d.owned_car[0] = g->arcade_owned;
        if (g->split) {
            d.split_battle = 1;
            d.tire_2p = g->split_options.tire_2p;
            d.manual_2p = g->split_options.manual_2p;
            d.assist_asm_2p = g->split_options.assist_asm_2p;
            d.assist_tcs_2p = g->split_options.assist_tcs_2p;
            d.split_boost = g->split_options.split_boost;
            d.split_handicap = g->split_options.split_handicap;
            d.split_tire_damage = g->split_options.split_tire_damage;
            for (int i = 0; i < 2; i++)
                d.owned_car[i] = g->split_options.owned_car[i];
            d.time_trial = d.bspec = 0;
        }
        if (getenv("MOON_RACE_BSPEC"))
            g->bspec = 1; /* tests: an Arcade race watched in B-Spec */
        d.bspec = g->bspec;
        d.manual = g->manual;
        d.assist_asm = g->assist_asm;
        d.assist_tcs = g->assist_tcs;
        d.quick_tuned = g->quick_tuned;
        d.quick_power = g->quick_power;
        d.quick_weight = g->quick_weight;
        d.quick_front_tire = g->quick_front_tire;
        d.quick_rear_tire = g->quick_rear_tire;
        d.quick_gear = g->quick_gear;
        g->finished = -1;
        for (int i = 0; i <= nothers; i++) {
            const char *label = i ? others[i - 1] : car;
            if (!labels || !gt4_specdb_label(labels, n, label, &d.car[d.cars])) {
                snprintf(msg, len, "unknown car %s", label);
                free(labels);
                gt4_vol_close(vol);
                return 0;
            }
            d.cars++;
        }
    }
    {
        int field_size;
        if (prepared)
            field_size = d.field_size ? d.field_size : d.cars;
        else if (g->split)
            field_size = 2;
        else if (g->time_trial)
            field_size = d.cars == 1 ? 2 : d.cars; /* the TT ghost entry */
        else
            field_size = field_size_request ? field_size_request : d.cars;
        if (field_size < 1 || field_size > MOON_MAX_CARS) {
            snprintf(msg, len, "race.field_size=%d refused: allowed 1..%d", field_size,
                     MOON_MAX_CARS);
            free(labels);
            gt4_vol_close(vol);
            return 0;
        }
        if (!prepared && !g->split && !g->time_trial && nothers > field_size - 1) {
            snprintf(msg, len,
                     "race.field_size=%d refused: %d opponents selected, but the field has %d cars",
                     field_size, nothers, field_size);
            free(labels);
            gt4_vol_close(vol);
            return 0;
        }
        if (field_size < d.cars) {
            snprintf(msg, len,
                     "race.field_size=%d refused: the prepared field has %d cars", field_size,
                     d.cars);
            free(labels);
            gt4_vol_close(vol);
            return 0;
        }
        d.field_size = field_size;
        phantom_n = field_size - d.cars;
        if (phantom_n > MOON_MAX_PHANTOMS) {
            snprintf(msg, len,
                     "race.field_size=%d refused: %d phantoms, this build has %d slots",
                     field_size, phantom_n, MOON_MAX_PHANTOMS);
            free(labels);
            gt4_vol_close(vol);
            return 0;
        }
        if (phantom_n > 0) {
            /* The real arcade menu asks PickUpEnemyCars for five cars at
               offset -0.025, range 0.005 around the player's rating. Use
               the same rated call for the phantoms, with the official cars
               removed from its pool. */
            const float pick_offset = -0.025f, pick_range = 0.005f;
            char used[MOON_CONDUCTOR_CARS + MOON_MAX_PHANTOMS][96];
            int nu = 0, got = 0;
            for (int i = 0; i < d.cars; i++) {
                const char *l = i ? others[i - 1] : car;
                snprintf(used[nu++], sizeof used[0], "%s", l ? l : "");
            }
            const char **pool = calloc(4096, sizeof *pool);
            int npool = 0;
            for (uint32_t id = 0; id < 4096 && pool; id++) {
                const char *l = labels ? gt4_specdb_label_for_id(labels, n, id) : NULL;
                if (!l || !*l)
                    continue;
                int official = 0;
                for (int i = 0; i < d.cars; i++)
                    if (d.car[i] == id)
                        official = 1;
                for (int i = 0; i < nu; i++)
                    if (!strcmp(l, used[i]))
                        official = 1;
                if (!official)
                    pool[npool++] = l;
            }
            gt4_arcade *arc = gt4_arcade_open(vol);
            gt4_car_ratings *ratings = gt4_car_ratings_open(g->disc);
            gt4_arcade_enemy picked[MOON_MAX_PHANTOMS];
            if (arc && ratings && pool) {
                got = gt4_arcade_pick_enemies(arc, arcade_ratings, ratings, car, pool,
                                              npool, pick_offset, pick_range, phantom_n, 0,
                                              picked);
                if (got < phantom_n) {
                    fprintf(stderr,
                            "race: rated phantom pool supplied %d of %d at offset %.3f range "
                            "%.3f; widening to the nearest ratings\n",
                            got, phantom_n, pick_offset, pick_range);
                    got = gt4_arcade_pick_enemies(arc, arcade_ratings, ratings, car, pool,
                                                  npool, 0.f, 1.f, phantom_n, 0, picked);
                }
            } else
                fprintf(stderr, "race: phantom ratings unavailable\n");
            if (got > 0) {
                float pr = 0, omin = 1e30f, omax = -1e30f, pmin = 1e30f, pmax = -1e30f;
                uint64_t pk = gt4_arcade_car_key(arc, car);
                if (pk != UINT64_MAX)
                    gt4_car_ratings_get(ratings, &pk, 1, &pr);
                fprintf(stderr,
                        "race: phantom ratings: player=%s %.6f offset=%.3f range=%.3f\n",
                        car ? car : "-", pr, pick_offset, pick_range);
                for (int i = 0; i < d.cars; i++) {
                    const char *l = gt4_specdb_label_for_id(labels, n, d.car[i]);
                    uint64_t k = l ? gt4_arcade_car_key(arc, l) : UINT64_MAX;
                    float r = 0;
                    if (k != UINT64_MAX && gt4_car_ratings_get(ratings, &k, 1, &r)) {
                        fprintf(stderr, "race: phantom ratings: official[%d]=%s %.6f\n", i,
                                l, r);
                        if (r < omin) omin = r;
                        if (r > omax) omax = r;
                    }
                }
                for (int j = 0; j < got; j++) {
                    uint64_t k = gt4_arcade_car_key(arc, picked[j].car);
                    float r = 0;
                    if (k != UINT64_MAX && gt4_car_ratings_get(ratings, &k, 1, &r)) {
                        fprintf(stderr, "race: phantom ratings: phantom[%d]=%s %.6f\n", j,
                                picked[j].car, r);
                        if (r < pmin) pmin = r;
                        if (r > pmax) pmax = r;
                    }
                }
                fprintf(stderr,
                        "race: phantom ratings spread: official %.6f..%.6f phantom %.6f..%.6f\n",
                        omin, omax, pmin, pmax);
            }
            /* PickUpEnemyCars is a five-car API. For a larger field, keep
               its rated front and fill the rest from the same distinct
               pool, never reusing an official or already picked label. */
            for (int j = got; j < phantom_n; j++) {
                for (int k = 0; k < npool; k++) {
                    int used_label = 0;
                    for (int u = 0; u < nu; u++)
                        if (!strcmp(pool[k], used[u]))
                            used_label = 1;
                    for (int u = 0; u < j; u++)
                        if (!strcmp(pool[k], picked[u].car))
                            used_label = 1;
                    if (used_label)
                        continue;
                    picked[j].car = pool[k];
                    picked[j].color = (j + 6) % 12;
                    snprintf(used[nu++], sizeof used[0], "%s", pool[k]);
                    got++;
                    break;
                }
            }
            free(pool);
            if (arc) gt4_arcade_close(arc);
            if (ratings) gt4_car_ratings_close(ratings);
            if (got < phantom_n) {
                snprintf(msg, len,
                         "race.field_size=%d refused: %d phantoms requested, %d distinct opponents available",
                         field_size, phantom_n, got);
                free(labels);
                gt4_vol_close(vol);
                return 0;
            }
            for (int j = 0; j < got; j++) {
                uint32_t id = 0;
                if (!gt4_specdb_label(labels, n, picked[j].car, &id)) {
                    snprintf(msg, len, "race: phantom car %s has no GENERIC_CAR id",
                             picked[j].car);
                    free(labels);
                    gt4_vol_close(vol);
                    return 0;
                }
                d.phantom_car[j] = id;
                snprintf(d.phantom_label[j], sizeof d.phantom_label[j], "%s", picked[j].car);
                d.phantom_color[j] = picked[j].color;
            }
            /* P5: cycle the opponent colour pool so every phantom slot has
               its own visible identity, not a clone of its source entry. */
            for (int j = 0; j < phantom_n; j++)
                d.phantom_color[j] = (d.cars + j) % 12;
            {
                /* Test-only: force one phantom into a named car, so a live
                   run can put it in the same model as an official. */
                const char *force = getenv("MOON_PHANTOM_CAR");
                uint32_t fid = 0;
                if (force && *force) {
                    if (gt4_specdb_label(labels, n, force, &fid)) {
                        d.phantom_car[0] = fid;
                        snprintf(d.phantom_label[0], sizeof d.phantom_label[0], "%s", force);
                        fprintf(stderr, "phantom car override: %s -> %08x\n", force, fid);
                    } else
                        fprintf(stderr, "phantom car override: %s not found\n", force);
                }
                /* Test-only: force EVERY phantom into one model, so the jam
                   can be measured against the solo pace of an identical car. */
                const char *force_all = getenv("MOON_PHANTOM_CAR_ALL");
                uint32_t faid = 0;
                if (force_all && *force_all &&
                    gt4_specdb_label(labels, n, force_all, &faid)) {
                    for (int j = 0; j < phantom_n; j++) {
                        d.phantom_car[j] = faid;
                        snprintf(d.phantom_label[j], sizeof d.phantom_label[j], "%s",
                                 force_all);
                    }
                    fprintf(stderr, "phantom car override all: %s -> %08x (x%d)\n",
                            force_all, faid, phantom_n);
                } else if (force_all && *force_all)
                    fprintf(stderr, "phantom car override all: %s not found\n", force_all);
            }
        }
    }
    /* A phantom body with no car id (a missing pick, or the test-only native
       path) has no model and cannot be drawn. Give it a model from the same
       pool the official cars use, so every phantom slot renders. */
    for (int j = 0; j < phantom_n; j++) {
        if (d.phantom_car[j]) {
            /* the body has its model; only a missing display label needs work */
            if (!d.phantom_label[j][0] && labels) {
                const char *own = gt4_specdb_label_for_id(labels, n, d.phantom_car[j]);
                if (own)
                    snprintf(d.phantom_label[j], sizeof d.phantom_label[j], "%s", own);
            }
            continue;
        }
        {
            int k = d.cars > 1 ? 1 + j % (d.cars - 1) : 0;
            const char *lbl = labels ? gt4_specdb_label_for_id(labels, n, d.car[k]) : NULL;
            if (!lbl || !*lbl)
                continue;
            d.phantom_car[j] = d.car[k];
            snprintf(d.phantom_label[j], sizeof d.phantom_label[j], "%s", lbl);
            d.phantom_color[j] = colors && k > 0 ? colors[k - 1] : 0;
            fprintf(stderr,
                    "phantom model fallback: slot=%d car=%s id=%08x (from official %d)\n",
                    d.cars + j, lbl, d.phantom_car[j], k);
        }
    }
    /* --ai-lab one-make: the CAR row applied in the panel's menu reaches every
       slot, official and phantom, not only the hero. */
    if (g->ai_lab && g->lab_uniform_car[0]) {
        uint32_t one = 0;
        if (labels && gt4_specdb_label(labels, n, g->lab_uniform_car, &one)) {
            for (int i = 0; i < d.cars; i++)
                d.car[i] = one;
            for (int j = 0; j < phantom_n; j++) {
                d.phantom_car[j] = one;
                snprintf(d.phantom_label[j], sizeof d.phantom_label[j], "%s",
                         g->lab_uniform_car);
            }
            fprintf(stderr, "ai lab: one-make field car=%s id=%08x slots=%d\n",
                    g->lab_uniform_car, one, d.cars + phantom_n);
        } else
            fprintf(stderr, "ai lab: one-make car %s has no GENERIC_CAR id\n",
                    g->lab_uniform_car);
    }
    /* The proof the lab asks for: every slot's own car id after an apply,
       and the phantom slots' colour so the identity is not a clone. */
    if (g->ai_lab) {
        uint32_t first = d.cars > 0 ? d.car[0] : 0;
        int same = 1;
        for (int i = 0; i < d.cars; i++) {
            const char *lbl = labels ? gt4_specdb_label_for_id(labels, n, d.car[i]) : NULL;
            fprintf(stderr, "ai lab: field slot=%d car=%s id=%08x\n", i, lbl ? lbl : "-",
                    d.car[i]);
            if (d.car[i] != first)
                same = 0;
        }
        for (int j = 0; j < phantom_n; j++) {
            fprintf(stderr, "ai lab: phantom slot=%d car=%s id=%08x colour=%d\n", d.cars + j,
                    d.phantom_label[j], d.phantom_car[j], d.phantom_color[j]);
            if (d.phantom_car[j] != first)
                same = 0;
        }
        fprintf(stderr, "ai lab: slot ids all identical=%s (id=%08x slots=%d)\n",
                same ? "yes" : "no", first, d.cars + phantom_n);
    }
    free(labels);
    { /* the names the results show: CAR_NAME's first word, a StrDB string */
        size_t nn = 0, ns = 0;
        uint8_t *names =
            vol ? gt4_vol_read(vol, "/specdb/GT4_US2560/CAR_NAME_american.dbt", &nn) : NULL;
        uint8_t *strs =
            vol ? gt4_vol_read(vol, "/specdb/GT4_US2560/american_StrDB.sdb", &ns) : NULL;
        for (int i = 0; i < MOON_CONDUCTOR_CARS; i++) {
            uint8_t row[256];
            const char *s = NULL, *short_name = NULL;
            int row_size = i < d.cars && names && strs
                               ? gt4_specdb_row(names, nn, d.car[i], row, sizeof row) : 0;
            if (row_size >= 4)
                s = gt4_specdb_string(strs, ns,
                                      (uint32_t)row[0] | (uint32_t)row[1] << 8 |
                                          (uint32_t)row[2] << 16 | (uint32_t)row[3] << 24);
            snprintf(g->names[i], sizeof g->names[i], "%s", s ? s : "");
            /* 00445450 reads CAR_NAME +8; results/full names use +0. */
            if (row_size >= 12)
                short_name = gt4_specdb_string(strs, ns,
                    (uint32_t)row[8] | (uint32_t)row[9] << 8 |
                    (uint32_t)row[10] << 16 | (uint32_t)row[11] << 24);
            snprintf(g->hud_names[i], sizeof g->hud_names[i], "%s", short_name ? short_name : "");
        }
        for (int j = 0; j < phantom_n; j++) {
            uint8_t row[256];
            const char *short_name = NULL;
            int row_size = names && strs
                               ? gt4_specdb_row(names, nn, d.phantom_car[j], row, sizeof row) : 0;
            if (row_size >= 12)
                short_name = gt4_specdb_string(
                    strs, ns, (uint32_t)row[8] | (uint32_t)row[9] << 8 |
                                  (uint32_t)row[10] << 16 | (uint32_t)row[11] << 24);
            snprintf(phantom_names[j], sizeof phantom_names[j], "%s",
                     short_name ? short_name : d.phantom_label[j]);
        }
        free(names);
        free(strs);
    }
    gt4_vol_close(vol);
    for (int i = 0; i < MOON_CONDUCTOR_CARS; i++)
        g->ids[i] = i < d.cars ? d.car[i] : 0;
    d.pit_menu = !d.license; /* every race world but the licences' makes the pit menu (003DCA28) */
    if (d.split_battle)
        d.bspec = 0;
    g->split = d.split_battle;
    d.legacy_recording = g->replay_next && !g->demonstrating && g->legacy_replay_math;
    if (!g->replay_next)
        g->legacy_replay_math = 0;
    /* The OPTIONS row and the lab's keys both land here: the difficulty the
       next race starts with. Replays and analyses keep their own field. The
       lab's menu keeps its choice in memory, never in options.ini. */
    g->ai_difficulty =
        (!g->replay_next && !g->log_analyzing)
            ? (g->ai_lab && ai_opponents_request >= 0 ? ai_opponents_request
                                                      : video_settings_ai_difficulty())
            : 0;
    d.ai_difficulty = g->ai_difficulty;
    if (g->ai_lab && g->lab_opponent_car[0]) {
        static const char *const mode_name[5] = {"vanilla", "easy", "medium", "hard",
                                                 "ruthless"};
        int mode = g->ai_difficulty >= 0 && g->ai_difficulty < 5 ? g->ai_difficulty : 0;
        fprintf(stderr, "ai lab field: hero=%s opponents=%s mode=%s\n", car,
                g->lab_opponent_car, mode_name[mode]);
    }
    g->run = gt4_race_run_open(g->disc, &d, msg, len);
    if (!g->run)
        return 0;
    gt4_race_run_engine_apply(g->run);
    gt4_race_run_set_ai_difficulty(g->run, g->ai_difficulty);
    if (g->ai_lab && ai_all_request >= 0) {
        static const char *const ai_mode_name[5] = {"vanilla", "easy", "medium", "hard",
                                                    "ruthless"};
        gt4_race_run_set_ai_all_difficulty(g->run, ai_all_request);
        fprintf(stderr, "ai lab: all=%s\n", ai_mode_name[ai_all_request]);
    }
    if (g->ai_lab) {
        /* the lab drives car 0 with the officials' own model, not the pad */
        int cars = gt4_race_run_cars(g->run);
        gt4_race_run_set_ai_lab_drive(g->run, 1);
        if (g->ai_lab_watch >= cars)
            g->ai_lab_watch = cars > 0 ? cars - 1 : 0;
    }
    if (g->ai_lab && ai_hero_request >= 0) {
        static const char *const ai_mode_name[5] = {"vanilla", "easy", "medium", "hard",
                                                    "ruthless"};
        int field = g->ai_difficulty >= 0 && g->ai_difficulty < 5 ? g->ai_difficulty : 0;
        gt4_race_run_set_ai_hero_difficulty(g->run, ai_hero_request);
        fprintf(stderr, "ai lab: hero=%s field=%s\n", ai_mode_name[ai_hero_request],
                ai_mode_name[field]);
    }
    if (g->ai_lab)
        race_lab_sync(g, course, car);
    for (int i = 0; i < d.cars; i++)
        gt4_race_run_set_entrant_identity(g->run, i, g->hud_names[i] ? g->hud_names[i] : "",
                                          (uint32_t)(i ? (colors ? colors[i - 1] : 0) : color));
    for (int j = 0; j < phantom_n; j++)
        gt4_race_run_set_entrant_identity(g->run, d.cars + j, phantom_names[j],
                                          (uint32_t)d.phantom_color[j]);
    g->field_phantoms = phantom_n;
    for (int j = 0; j < phantom_n && j < MOON_MAX_PHANTOMS; j++) {
        snprintf(g->field_label[j], sizeof g->field_label[j], "%s", d.phantom_label[j]);
        g->field_color[j] = d.phantom_color[j];
    }
    player = gt4_race_run_car(g->run, 0);
    player_2p = g->split ? gt4_race_run_car(g->run, 1) : 0;
    memset(&command, 0, sizeof command);
    memset(&command_2p, 0, sizeof command_2p);
    const char *mission_pad = getenv("MOON_MISSION_TEST_PAD");
    if (mission_pad && prepared && prepared->license == 3 && !g->replaying)
        g->mission_test_pad = fopen(mission_pad, "rb");
    memset(g->split_camera_valid, 0, sizeof g->split_camera_valid);
    g->camera_2p = 1;
    g->view_held_2p = g->look_back_2p = g->retry_requested = 0;
    memset(g->pause_keys_2p, 0, sizeof g->pause_keys_2p);
    if (d.license && !g->demonstrating)
        license_begin(g, car, d.cars);
    if (!g->replay_next && !g->log_analyzing)
        memset(g->logger_loaded_car, 0, sizeof g->logger_loaded_car);
    /* 0011D1B8 +28..38 isolates the retained attempt during the replay
       scene. Live telemetry (00122FA8 +9C..100) is enabled only below;
       retaining a tape must not retain the previous collection flag. */
    g->license_log_collecting = 0;
    if (!g->replay_next || g->log_analyzing) {
        g->license_log.count = 0;
        g->log_b.count = 0;
        g->log_time[0] = g->log_time[1] = 0;
    }
    if ((d.license || d.time_trial) && !g->demonstrating && (!g->replay_next || g->log_analyzing)) {
        /* 00122FA8 +0x9c..0x100 derives sample spacing from the runway and
           samples entries 0 and 1 (entry 0 again when there is no 1).
           A boundary: collect live physics instead of reconstructing replay.
           An absent demonstration stays absent. */
        if (!g->license_log_points)
            g->license_log_points = calloc(GT4_LOGGER_POINTS, sizeof *g->license_log_points);
        if (!g->log_b_points)
            g->log_b_points = calloc(GT4_LOGGER_POINTS, sizeof *g->log_b_points);
        if (!g->license_log_points || !g->log_b_points) {
            snprintf(msg, len, "cannot allocate licence telemetry");
            race_game_stop(g);
            return 0;
        }
        uint32_t r = GT4_U32(gt4_race_run_conductor(g->run)), c = GT4_U32(r + 0x80),
                 cd = GT4_U32(c + 4), rw = GT4_U32(cd + 0xdc);
        fenv_t env;
        fegetenv(&env);
        gt4_phys_fpu_enter();
        float length = GT4_F32(rw + 0x14);
        gt4_logger_begin(&g->license_log, g->license_log_points, gt4_logger_spacing(length),
                         length);
        gt4_logger_begin(&g->log_b, g->log_b_points, gt4_logger_spacing(length), length);
        fesetenv(&env);
        g->license_log_collecting = 1;
    }
    /* RaceTraining's second entry is the visible guide (003ECB68),
       while RaceLicense clones a ghost (003BDC88). */
    g->ghost_car = (d.time_trial || d.license == 1) && gt4_race_run_cars(g->run) == 2;
    g->lic_rec.n = 0;
    if (g->ghost_car && (!g->replay_next || g->log_analyzing) && g->ghost.on &&
        !strcmp(g->ghost.course, course) && !strcmp(g->ghost.car, car))
        gt4_race_run_ghost_set(g->run, g->ghost.state, g->ghost.rest, g->ghost.frac, g->ghost.lap,
                               g->ghost.tape, g->ghost.steps);
    if (prepared || (d.owned_car[0] || d.owned_car[1])) {
        /* 003BB5A8/0040AA48 finalize paints before presentation; models
           must use entry garage +0x18, not the raw RACES paint qword. */
        uint32_t race = GT4_U32(gt4_race_run_conductor(g->run)), entries = GT4_U32(race + 0x60);
        for (int i = 0; i < d.cars; i++) {
            if (!prepared && !d.owned_car[i]) {
                if (i)
                    prepared_colors[i - 1] = colors ? colors[i - 1] : 0;
                continue;
            }
            uint32_t entry = GT4_U32(GT4_U32(entries + 8) + i * 4);
            int paint = (int8_t)GT4_U8(entry + 0x38);
            if (i)
                prepared_colors[i - 1] = paint;
            else
                color = paint;
            d.event_paint[i] = (uint64_t)(int64_t)(paint + 1);
        }
        colors = prepared_colors;
    }
    /* tests: a PCSX2 capture's moment, frozen (render comparisons) */
    if (getenv("MOON_RACE_SNAPSHOT")) {
        static char snap[MOON_CONDUCTOR_CARS][48];
        static const char *snap_cars[MOON_CONDUCTOR_CARS];
        uint8_t *idi;
        size_t ni = 0;
        if (!gt4_race_run_restore(g->run, getenv("MOON_RACE_SNAPSHOT")))
            fprintf(stderr, "race: cannot read the capture %s\n", getenv("MOON_RACE_SNAPSHOT"));
        /* the captured lineup (race+0x60: the entries, each garage's car key at +0x20) */
        vol = gt4_vol_open(g->disc, &err);
        idi = vol ? gt4_vol_read(vol, "/specdb/GT4_US2560/GENERIC_CAR.idi", &ni) : NULL;
        for (int i = 0; i < MOON_CONDUCTOR_CARS && i <= nothers; i++) {
            uint32_t race = GT4_U32(gt4_race_run_conductor(g->run)), ents = GT4_U32(race + 0x60);
            const char *s =
                i < (int)GT4_U32(ents)
                    ? gt4_specdb_label_for_id(idi, ni, GT4_U32(GT4_U32(ents + 0x24 + i * 4) + 0x20))
                    : NULL;
            snprintf(snap[i], sizeof snap[i], "%s", s ? s : (i ? others[i - 1] : car));
            snap_cars[i] = snap[i];
        }
        free(idi);
        gt4_vol_close(vol);
        car = snap_cars[0];
        others = snap_cars + 1;
        colors = NULL;
    }
    if (getenv("MOON_RACE_AUTOPILOT"))
        gt4_car_take_over(player, 5); /* tests: the model drives the player's car too */
    if (g->split && getenv("MOON_RACE_AUTOPILOT_2P"))
        gt4_car_take_over(gt4_race_run_car(g->run, 1),
                          5); /* P: second original model driver for unattended filming */
    if (getenv("MOON_RACE_VIEW"))
        g->camera = atoi(getenv("MOON_RACE_VIEW")); /* tests: the view to start in */
    g->run_bspec = d.bspec; /* the race built B-Spec (the world's +0xCC0..+0xCCC) */
    if (!g->replay_next) {  /* the lineup kept for the replay */
        g->disc_segments = g->disc_segment = g->disc_segments_2p = g->disc_segment_2p = 0;
        g->last_prepared = prepared != NULL || (d.owned_car[0] || d.owned_car[1]);
        if (g->last_prepared) {
            g->last_desc = d;
            if (d.event_row) {
                memmove(g->last_event_row, d.event_row, sizeof g->last_event_row);
                g->last_desc.event_row = g->last_event_row;
            }
            for (int i = 0; i < d.cars; i++)
                if (d.owned_car[i]) {
                    memmove(g->last_owned[i], d.owned_car[i], sizeof g->last_owned[i]);
                    g->last_desc.owned_car[i] = g->last_owned[i];
                }
            /* RaceLicense (003BBF90) supplies the examination entries,
               without the event opponent/paint RNG (0040AA48). */
            if (d.event_rng) {
                g->last_rng = *d.event_rng;
                g->last_desc.event_rng = &g->last_rng;
            }
        }
        snprintf(g->last_course, sizeof g->last_course, "%s", course);
        snprintf(g->last_car, sizeof g->last_car, "%s", car);
        g->last_color = color;
        g->last_nothers = nothers;
        g->last_has_colors = colors != NULL;
        for (int i = 0; i < nothers && i < MOON_MAX_CARS - 1; i++) {
            snprintf(g->last_others[i], sizeof g->last_others[i], "%s", others[i]);
            g->last_other_ptr[i] = g->last_others[i];
            g->last_colors[i] = colors ? colors[i] : 0;
        }
    }
    g->replaying = g->replay_next;
    g->replay_next = 0;
    g->tape_at = 0;
    g->tape_at_2p = 0;
    g->license_test_frame = 0;
    g->license_result_test_clock = 0;
    g->license_result_test_sent = 0;
    g->replay_end = -1;
    g->replay_open = -1;
    g->held = 0;
    g->best_line = g->best_line_button = 0;
    g->bgm_off = g->fast = g->car_cam = g->focus = 0;
    g->zoom = 1;
    g->zoom_on = 0;
    memset(g->zoom_spring, 0, sizeof g->zoom_spring);
    g->start_events = 0;
    g->label = NULL;
    g->label_v = 0;
    memset(g->pad_held, 0, sizeof g->pad_held);
    if (!g->replaying) {
        g->tape_n = g->tape_n_2p = 0;
        g->thumb_on = 0;
    }
    g->open_on = 0;
    /* 0039BEC8 +FC..108: license modes 8/9 omit opening captions. */
    if (g->replaying &&
        !g->demonstrating) { /* before the first step: the ratings borrow the physics */
        uint8_t setup[0x178];
        gt4_car_ratings *cr = gt4_car_ratings_open(g->disc);
        g->open_on =
            cr && gt4_race_run_setup(g->run, 0, setup) &&
            gt4_car_ratings_setup(cr, setup, &g->open_power, &g->open_front, &g->open_rear);
        gt4_car_ratings_close(cr);
        if (getenv("MOON_RACE_REPLAY_LOG"))
            fprintf(stderr, "replay opening: %s power %.3f PS tyres %d/%d\n", g->names[0],
                    g->open_power, g->open_front, g->open_rear);
    }
    if(!seed_bspec(g)) { snprintf(msg,len,"B-Spec experience could not be loaded"); return 0; }
    playing = g;
    gt4_phys_pad.read = host_read;
    gt4_phys_pad.wheel_state = host_wheel;
    gt4_phys_pad.write = host_write;
    g->others = nothers;
    if ((g->time_trial || (prepared && d.license == 1)) &&
        !nothers) { /* the ghost: the player's car again */
        const char *ghost = car;
        race_view_set_opponents(g->view, &ghost, &color, 1);
    } else {
        int phantoms = gt4_race_run_phantom_count(g->run);
        if (phantoms > 0) {
            const char *render_others[MOON_MAX_OPPONENTS];
            int render_colors[MOON_MAX_OPPONENTS];
            int n = nothers;
            for (int i = 0; i < n; i++) {
                render_others[i] = others[i];
                render_colors[i] = colors ? colors[i] : 0;
            }
            for (int j = 0; j < phantoms; j++) {
                /* never hand the view an empty label: a phantom with no map
                   would otherwise load no model and stay invisible. */
                render_others[n + j] = d.phantom_label[j][0]
                                           ? d.phantom_label[j]
                                           : (n > 0 ? others[0] : car);
                render_colors[n + j] = d.phantom_color[j];
            }
            race_view_set_opponents(g->view, render_others, render_colors, n + phantoms);
        } else
            race_view_set_opponents(g->view, others, colors, nothers);
    }
    { /* 00390200/00390340 load fitted parts for each owned entry, not
           only P1. TT's duplicated ghost also uses the player's body. */
        char wheel[32] = "", wing[32] = "";
        gt4_vol *pv = gt4_vol_open(g->disc, &err);
        for (int entry = 0; entry < d.cars; entry++) {
            const uint8_t *body = d.owned_car[entry];
            if (entry == 1 && g->time_trial && !nothers)
                body = d.owned_car[0];
            wheel[0] = wing[0] = 0;
            if (pv && body)
                gt4_body_part_labels(pv, body, wheel, wing);
            race_view_set_film_parts(g->view, (unsigned)entry, wheel, wing);
        }
        /* A Time Trial run may describe one entry while the view adds ghost. */
        if ((g->time_trial || (prepared && d.license == 1)) && !nothers && d.cars == 1) {
            wheel[0] = wing[0] = 0;
            if (pv && d.owned_car[0])
                gt4_body_part_labels(pv, d.owned_car[0], wheel, wing);
            race_view_set_film_parts(g->view, 1, wheel, wing);
        }
        if (pv)
            gt4_vol_close(pv);
    }
    if (!race_view_request(g->view, course, car, color)) {
        snprintf(msg, len, "cannot load course %s", course);
        race_game_stop(g);
        return 0;
    }
    g->loading = 1;
    g->acc = 0;
    g->pad = plat_sdl_pad(0);
    rumble_pad = g->pad;
    return 1;
}

int race_game_start(race_game *g, const char *course, const char *car, int color,
                    const char *const *others, const int *colors, int nothers, char *msg,
                    size_t len)
{
    if (g)
        g->pit_mode_allowed = 1;
    return race_game_start_impl(g, course, car, color, others, colors, nothers, NULL, msg, len);
}
int race_game_start_prepared(race_game *g, const gt4_race_desc *d, char *msg, size_t len)
{
    if (!d || !d->event_row || (!d->license && (!d->event_rng || !d->owned_car[0])) ||
        d->cars < 1 || d->cars > 6) {
        snprintf(msg, len, "incomplete prepared career race");
        return 0;
    }
    race_game_set_split(g, NULL);
    if (g)
        g->pit_mode_allowed = 1;
    return race_game_start_impl(g, d->course, NULL, 0, NULL, NULL, d->cars - 1, d, msg, len);
}
int race_game_restart(race_game *g, char *msg, size_t len)
{
    if (!g || !g->last_course[0]) {
        snprintf(msg, len, "no race to restart");
        return 0;
    }
    char course[32], car[96];
    if (g->last_prepared)
        return race_game_start_impl(g, g->last_desc.course, NULL, 0, NULL, NULL,
                                    g->last_desc.cars - 1, &g->last_desc, msg, len);
    /* start_impl rewrites last_course; do not hand it its own buffer. */
    snprintf(course, sizeof course, "%s", g->last_course);
    snprintf(car, sizeof car, "%s", g->last_car);
    return race_game_start(g, course, car, g->last_color, g->last_other_ptr,
                           g->last_has_colors ? g->last_colors : NULL, g->last_nothers, msg, len);
}
int race_game_setting(race_game *g, const uint8_t body[0x4b8])
{
    if (!g || !g->last_prepared || g->last_desc.license || !body)
        return 0;
    uint32_t slot;
    memcpy(&slot, body + 0x488, 4);
    if (slot >= 3)
        return 0;
    /* 003EE3C8 / 00444840: the next attempt rebuilds the player from
    the selected sheet of the garage car; retain the opponent grid. */
    memcpy(g->last_owned[0], body, 0x4b8);
    g->last_desc.owned_car[0] = g->last_owned[0];
    g->last_desc.tuned_car[0] = 0;
    return 1;
}

/* func_003667A8 -> 00395C70 -> 003E75E8: each car's wheels, but the
   Time Trial's ghost (A: whether its copy of the car smokes is not read) */
static void smoke_wheel(void *user, uint32_t car, uint32_t e)
{
    race_game *g = user;
    race_smoke_wheel w;
    if (!g->smoke || !g->run || (g->ghost_car && car == gt4_race_run_car(g->run, 1)))
        return;
    w.wheel = (int)GT4_U32(e);
    w.surface = (int)GT4_U32(e + 4);
    for (int k = 0; k < 3; k++)
        w.pos[k] = GT4_F32(e + 8 + 4 * (uint32_t)k);
    w.shade = GT4_F32(e + 0x18);
    for (int k = 0; k < 4; k++)
        w.plane[k] = GT4_F32(e + 0x1c + 4 * (uint32_t)k);
    w.amount = GT4_F32(e + 0x2c);
    race_smoke_emit(g->smoke, &w);
}

/* func_003667A8 -> 00395C98 -> 003C2160: a wheel on a leaf triangle */
static void leaf_wheel(void *user, uint32_t car, uint32_t e, uint32_t vel)
{
    race_game *g = user;
    race_leaves_wheel w;
    if (!g->leaves || !g->run || (g->ghost_car && car == gt4_race_run_car(g->run, 1)))
        return;
    for (int k = 0; k < 3; k++) {
        w.pos[k] = GT4_F32(e + 8 + 4 * (uint32_t)k);
        w.vel[k] = GT4_F32(vel + 4 * (uint32_t)k);
    }
    w.heading = GT4_F32(e + 0x14);
    w.shade = GT4_F32(e + 0x18);
    for (int k = 0; k < 4; k++)
        w.plane[k] = GT4_F32(e + 0x1c + 4 * (uint32_t)k);
    w.spin = GT4_F32(e + 0x34);
    w.ground = GT4_F32(e + 0x38);
    race_leaves_emit(g->leaves, &w);
}

/* the smoke's classes from the course's Env0 (header +0x80) */
static void start_smoke(race_game *g)
{
    const gt4_course *c = race_view_course(g->view);
    uint32_t env;
    if (!c || c->size < 0x84 || g->smoke)
        return;
    memcpy(&env, c->data + 0x80, 4);
    if (!env || env >= c->size)
        return;
    g->smoke = race_smoke_open(c->data + env, c->size - env);
    if (!g->smoke)
        return;
    race_view_set_smoke(g->view, g->smoke);
    gt4_wheel_smoke = smoke_wheel;
    gt4_wheel_smoke_user = g;
    g->leaves = race_leaves_open(c->data + env, c->size - env);
    race_view_set_leaves(g->view, g->leaves);
    if (g->leaves)
        gt4_wheel_leaves = leaf_wheel;
}

static int prepare_hud(race_game *g);
static int prepare_pause(race_game *g);

int race_game_poll(race_game *g)
{
    int r;
    if (!g || !g->loading)
        return g && g->ready ? 1 : -1;
    r = g->hud_preparing ? 1 : race_view_poll(g->view, 0);
    if (r == 0)
        return 0;
    if (r > 0) {
        if (!g->hud_preparing)
            SWP_CHECKPOINT("race GPU assets ready; prepare HUD/pause");
        g->hud_preparing = 1;
        if (!prepare_hud(g))
            return 0; /* One font/upload batch per loading frame, before reveal. */
        if (!prepare_pause(g))
            return 0;
        SWP_CHECKPOINT("race HUD/pause ready");
        g->hud_preparing = 0;
    }
    g->loading = 0;
    if (r < 0) {
        race_game_stop(g);
        return -1;
    }
    g->ready = 1;
    /* 00394ED8 / 003CC7B0: COURSE selects the resident pit package.
       One immutable package, six small independent clock workspaces. */
    if (!g->split && !race_game_license_active(g)) {
        gt4_arcade *catalog = gt4_arcade_open(g->vol);
        g->pit_package = gt4_arcade_course_pit(catalog, g->last_course);
        gt4_arcade_close(catalog);
        size_t bytes = 0;
        uint8_t *package =
            g->pit_package
                ? gt4_vol_read(g->vol, g->pit_package == 2 ? "/pit/pit_002" : "/pit/pit_001",
                               &bytes)
                : NULL;
        g->pit_motion[0] = gt4_license_motion_open_pit(package, bytes);
        free(package);
        g->pit_random = 0xfffffff0u;        /* PitWorld constructor 003CC608 +11c. */
        g->pit_camera_random = 0xfffffff0u; /* 003CF198 +74 seeds camera RNG. */
        if (g->pit_motion[0])
            g->pit_scene = license_scene_open_pit(g->pit_motion[0]);
        if (g->pit_motion[0])
            for (int i = 0; i < gt4_race_run_cars(g->run); i++) {
                if (i)
                    g->pit_motion[i] = gt4_license_motion_clone(g->pit_motion[0]);
                gt4_pit_crew_init(g->pit_crew + i, g->pit_motion[i]);
                gt4_pit_crew_place(g->pit_crew + i, gt4_race_run_car(g->run, i), (unsigned)i,
                                   race_view_car_geometry(g->view, i), g->pit_package == 1,
                                   &g->pit_random);
                race_view_set_pit_crew(g->view, (unsigned)i, g->pit_crew + i);
            }
        if (g->pit_motion[0])
            for (unsigned i = 0; i < (unsigned)gt4_race_run_cars(g->run); i++) {
                gt4_pit_crew *c = g->pit_crew + i;
                float distance = 0;
                if (i) {
                    float dx = c->box[0] - g->pit_crew[i - 1].box[0],
                          dz = c->box[2] - g->pit_crew[i - 1].box[2];
                    distance = dx * dx + dz * dz;
                }
                /* 003CEB90 +38C..44C: shared actors for boxes 15/25 m apart. */
                c->walk_spacing = i ? (distance <= 225 ? 2 : distance <= 625 ? 1 : 0) : 0;
                gt4_pit_walk_init(c->walking, c->car, c->variant, gt4_pit_stage(c->car),
                                  c->walk_spacing, &g->pit_random);
            }
    }
    /* 0033BDB0 +114..124 / 00395B60: section from the built RaceCourse,
       including global objects. Ray queries only read its surface data. */
    uint32_t course = GT4_U32(gt4_race_run_car(g->run, 0) + 8);
    gt4_course_gadgets *objects = race_view_gadgets(g->view, (int32_t)GT4_U32(course + 0xb0));
    if (objects) {
        int section = (int32_t)GT4_U32(course + 0xb0);
        uint32_t rw = GT4_U32(GT4_U32(course + 4) + 0xdc);
        for (unsigned pass = 0; pass < 2; pass++) {
            if (pass && (section < 0 || (unsigned)section >= objects->sections))
                continue;
            unsigned slot = pass ? (unsigned)section + 1 : 0;
            for (unsigned j = 0; j < objects->length[slot]; j++) {
                gt4_course_gadget *object = objects->instance + objects->first[slot] + j;
                gt4_ray_hit hit;
                float pos[3] = {object->pos[0], object->pos[1] + 1, object->pos[2]};
                if (gt4_course_ray_down(rw, &hit, pos))
                    gt4_course_gadget_surface(object, hit.normal, hit.plane, hit.u, hit.v);
            }
        }
    }
    if (g->last_prepared && license_exam(g)) {
        /* 00387FB0 reconstructs the menu Scene after an attempt. Keep
           its initial presentation pose independently of the result's
           concourse handover. A: reset order still needs a menu oracle. */
        gt4_race_run_pose(g->run, 0, g->license_menu_pos, g->license_menu_rot,
                          g->license_menu_wheels);
        gt4_race_run_place(g->run, 0, g->license_menu_origin, g->license_menu_origin + 3);
        g->license_menu_distance = GT4_F32(gt4_race_run_car(g->run, 0) + 0x5a8);
    }
    start_smoke(g);
    SWP_CHECKPOINT("race ready");
    return 1;
}

int race_game_active(const race_game *g)
{
    return g && (g->loading || g->ready);
}
unsigned race_game_car_id(const race_game *g, int i)
{
    return g && i >= 0 && i < MOON_CONDUCTOR_CARS ? g->ids[i] : 0;
}
int race_game_player_hud(const race_game *g, gt4_race_hud *hud)
{
    return g && g->run && gt4_race_run_hud(g->run, 0, hud);
}

void race_game_set_career(race_game *g, menu *career)
{
    if (g)
        g->bspec_career = career;
}
static int seed_bspec(race_game *g)
{
    g->bspec_committed = 0;
    if (!g->bspec_career || g->replaying)
        return 1;
    uint8_t experience[0x180], skill[8], style[CAR_BSPEC_STYLE_SIZE];
    if (!menu_bspec_profile(g->bspec_career, g->last_desc.course, experience, skill, 0))
        return 0;
    uint32_t car = gt4_race_run_car(g->run, 0), cond = gt4_race_run_conductor(g->run);
    uint8_t *car_p = gt4_car_host(car);
    gt4_phys_fpu_enter();
    g->bspec_band = gt4_career_bspec_band(GT4_F32(GT4C_U32(car_p, CAR_PARAMS) + BSPEC_PARAMS_RATING));
    gt4_career_bspec_seed(experience, skill, g->bspec_band, style);
    /* Original: func_00468710 / func_003F1E60 +0x94, before driver sampling. */
    memcpy(gt4_ptr(GT4_U32(cond) + BSPEC_SESSION_STYLE), style, sizeof style);
    gt4_race_player_styles(cond);
    return 1;
}
int race_game_commit_bspec(race_game *g, menu *career)
{
    if (!g || !g->run || !career || g->replaying)
        return 0;
    if (g->bspec_committed)
        return 1;
    uint8_t experience[0x180], skill[8], style[CAR_BSPEC_STYLE_SIZE];
    if (!menu_bspec_profile(career, g->last_desc.course, experience, skill, 0))
        return 0;
    uint32_t car = gt4_race_run_car(g->run, 0), cond = gt4_race_run_conductor(g->run);
    uint8_t *car_p = gt4_car_host(car);
    /* Original: func_00468A40 +0x14 / func_00468A60 +0x34..0x74 */
    int kind = GT4_U8(cond + CONDUCTOR_FIELD_BSPEC_COURSE_KIND) ? 1 : -1;
    int bonus = !g->last_desc.time_trial && g->last_desc.cars >= 2 && GT4C_U8(car_p, CAR_5B6) &&
                (int8_t)GT4C_U8(car_p, CAR_FIELD_POSITION) == 1;
    memcpy(style, (void *)GT4C_AT(car_p, CAR_FIELD_DRIVING_STYLE), sizeof style);
    gt4_career_bspec_commit(experience, skill, g->bspec_band, kind, bonus, style);
    if (!menu_bspec_profile(career, g->last_desc.course, experience, skill, 1))
        return 0;
    g->bspec_committed = 1;
    return 1;
}
int race_game_player_wear(const race_game *g, uint8_t wear[32])
{
    if (!g || !g->run || !wear)
        return 0;
    uint32_t car = gt4_race_run_car(g->run, 0);
    uint8_t *car_p = gt4_car_host(car);
    if (!car)
        return 0;
    /* 0010FAA8..0010FB24: four eight-byte copies from car+0x6dc. */
    memcpy(wear, (void *)GT4C_AT(car_p, CAR_ENGINE_WEAR), 32);
    return 1;
}
int race_game_player_distances(const race_game *g, uint32_t *a, uint32_t *b)
{
    if (!g || !g->run || !a || !b)
        return 0;
    uint32_t car = gt4_race_run_car(g->run, 0);
    uint8_t *car_p = gt4_car_host(car);
    if (!car)
        return 0;
    /* 0035DDB0: kind 0 subtracts B-spec mileage, kind 1 returns it. */
    gt4_phys_fpu_enter();
    float bdistance = GT4C_F32(car_p, CAR_7B0);
    *a = gt4_career_distance_aspec(GT4C_F32(car_p, CAR_DISTANCE), bdistance);
    *b = gt4_career_distance_integer(bdistance);
    return 1;
}
int race_game_driver_mode(const race_game *g)
{
    if (!g || !g->run)
        return 0;
    return (int)GT4_U32(GT4_U32(GT4_U32(gt4_race_run_conductor(g->run)) + 0x84) + 0xcc8);
}
int race_game_championship_grid(const race_game *g, gt4_race_desc *desc, uint8_t bodies[MOON_CONDUCTOR_CARS][0x4b8])
{
    if (!g || !g->run || !g->last_prepared || !desc || !bodies)
        return 0;
    *desc = g->last_desc;
    memset(bodies, 0, 6 * 0x4b8);
    uint32_t race = GT4_U32(gt4_race_run_conductor(g->run)), entries = GT4_U32(race + 0x60);
    for (int i = 0; i < desc->cars; i++) {
        if (i == 0)
            memcpy(bodies[i], g->last_owned[0], 0x4b8);
        uint32_t entry = GT4_U32(GT4_U32(entries + 8) + i * 4);
        /* 003EEC70 retains the championship entrants between rounds. */
        memcpy(bodies[i], gt4_ptr(entry + 0x20), 0x178);
        desc->owned_car[i] = bodies[i];
        desc->tuned_car[i] = 0;
    }
    return 1;
}
int race_game_finish_order(const race_game *g, uint8_t order[MOON_CONDUCTOR_CARS])
{
    if (!g || !g->run || !order)
        return 0;
    int ranks[6], n = gt4_race_run_cars(g->run);
    /* 003B6FD0 uses stable signed car+0x5b3 ordering. */
    for (int i = 0; i < n; i++) {
        gt4_race_hud hud;
        if (!gt4_race_run_hud(g->run, i, &hud))
            return 0;
        ranks[i] = hud.rank;
        int j = i;
        while (j && ranks[order[j - 1]] > ranks[i]) {
            order[j] = order[j - 1];
            j--;
        }
        order[j] = (uint8_t)i;
    }
    return n;
}
int race_game_quick_grid(const race_game *g, menu_quick_race *grid)
{
    if (!g || !g->run || !grid)
        return 0;
    memset(grid, 0, sizeof *grid);
    grid->entries = gt4_race_run_cars(g->run);
    snprintf(grid->course, sizeof grid->course, "%s", g->last_course);
    grid->dry = 1;
    /* 00119918 +0x4f4 copies race+0; +0x4f0 uses cvt.w.s of
       00395400: course+4 -> data+0xdc -> runway+0x14 metres.
       EE cvt.w.s truncates/saturates; host rounding mode is irrelevant. */
    uint32_t race = GT4_U32(gt4_race_run_conductor(g->run));
    uint32_t course = GT4_U32(race + 0x80), data = GT4_U32(course + 4),
             runway = GT4_U32(data + 0xdc);
    grid->laps = (int32_t)GT4_U32(race);
    if (g->last_prepared && license_exam(g)) {
        grid->license = 1;
        grid->entries = 1;
        grid->gold_time = gt4_career_license_time(g->last_event_row, 0);
        grid->silver_time = gt4_career_license_time(g->last_event_row, 1);
        grid->bronze_time = gt4_career_license_time(g->last_event_row, 2);
        /* 0011D400 +0x4c..0x70: logger disabled on IB-6/IB-7;
           005C47A0 reads work +0x4b4, independent of row +0x75. */
        int exam = gt4_career_license_index(g->last_desc.license_code);
        grid->license_disable_logger = exam == 37 || exam == 38;
        grid->license_load_ghost = !g->last_event_row[0x75];
    }
    grid->course_length = gt4_career_course_length(GT4_F32(runway + 0x14));
    for (int i = 0; i < grid->entries; i++) {
        gt4_race_hud hud;
        if (!gt4_race_run_hud(g->run, i, &hud))
            return 0;
        /* quick-license.ad L225..278 presents the student's car only.
           RaceTraining (003ECB68) retains its multi-car grid positions;
           that position is not an index into this one-car summary. */
        int slot = grid->license ? 0 : hud.grid_slot;
        if (slot < 0 || slot >= grid->entries)
            return 0;
        if (!i)
            grid->player = slot;
        snprintf(grid->grid[slot].car, sizeof grid->grid[slot].car, "%s",
                 i ? g->last_others[i - 1] : g->last_car);
        grid->grid[slot].color = i ? g->last_colors[i - 1] : g->last_color;
        grid->grid[slot].time = gt4_career_grid_time(hud.finished, hud.line_time);
        uint32_t car = gt4_race_run_car(g->run, i), params = GT4_U32(car + CAR_PARAMS);
        /* 00112F44 / 00364868: summary of the actual prepared entry,
           not a stock reconstruction using its GENERIC_CAR label. */
        grid->grid[slot].power = (int)gt4_engine_peak_power(params, car + CAR_ENGINE_WEAR);
        grid->grid[slot].weight = (int)GT4_F32(params + PARAMS_MASS) - 70;
    }
    return 1;
}
int race_game_quick_points(const race_game *g, menu_quick_race *grid, const int32_t points[6])
{
    if (!g || !g->run || !grid || !points)
        return 0;
    /* 00119918 builds quick-work rows in grid order; championship points
       (003EEFE0/003EF1E8) remain attached to persistent entry identities. */
    for (int driver = 0; driver < grid->entries; driver++) {
        gt4_race_hud hud;
        if (!gt4_race_run_hud(g->run, driver, &hud) || hud.grid_slot < 0 ||
            hud.grid_slot >= grid->entries)
            return 0;
        grid->total_points[hud.grid_slot] = points[driver];
    }
    return 1;
}

int race_game_quick_results(const race_game *g, menu_quick_race *grid)
{
    menu_quick_race initial;
    if (!race_game_quick_grid(g, &initial))
        return 0;
    int phantoms = g->run ? gt4_race_run_phantom_count(g->run) : 0;
    if (phantoms) {
        /* A phantom field keeps one row per car in the merged classification,
           so a finish beyond the original six shows its own place and time
           instead of folding onto the six-row official board. */
        gt4_race_entrant ents[MOON_MAX_CARS];
        int n = gt4_race_run_classification(g->run, ents, MOON_MAX_CARS);
        if (n <= 0 || n > MOON_MAX_CARS)
            return 0;
        int official = gt4_race_run_cars(g->run);
        *grid = initial;
        grid->entries = n;
        for (int i = 0; i < n; i++) {
            if (ents[i].id < official) {
                gt4_race_hud hud;
                if (!gt4_race_run_hud(g->run, ents[i].id, &hud) || hud.grid_slot < 0 ||
                    hud.grid_slot >= initial.entries)
                    return 0;
                grid->grid[i] = initial.grid[hud.grid_slot];
            } else {
                int j = ents[i].id - official;
                if (j < 0 || j >= phantoms)
                    return 0;
                /* g->last_desc carries the prepared event's copy; the live
                   phantom identities are field_label/field_color (set from
                   the same start descriptor) and survive an ordinary Arcade
                   start, where last_prepared stays false. */
                const char *label = g->field_label[j][0] ? g->field_label[j]
                                    : g->last_desc.phantom_label[j][0]
                                        ? g->last_desc.phantom_label[j]
                                        : "";
                snprintf(grid->grid[i].car, sizeof grid->grid[i].car, "%s", label);
                grid->grid[i].color = g->field_label[j][0] ? g->field_color[j]
                                                           : g->last_desc.phantom_color[j];
                uint32_t car = ents[i].car;
                uint8_t *car_p = gt4_car_host(car);
                if (car) {
                    uint32_t params = GT4C_U32(car_p, CAR_PARAMS);
                    uint8_t *params_p = (uint8_t *)gt4_ptr(params);
                    grid->grid[i].power = (int)gt4_engine_peak_power(params, car + CAR_ENGINE_WEAR);
                    grid->grid[i].weight = (int)GT4C_F32(params_p, PARAMS_MASS) - 70;
                }
            }
            grid->grid[i].time = gt4_career_grid_time(ents[i].finished, ents[i].finish_time);
            if (ents[i].id == 0)
                grid->player = i;
        }
        return 1;
    }
    uint8_t order[MOON_CONDUCTOR_CARS];
    if (race_game_finish_order(g, order) != initial.entries)
        return 0;
    *grid = initial;
    /* 00114390 walks 003B6FD0's result list, not the initial grid.
       Map driver -> original grid slot before moving the entry. */
    for (int i = 0; i < initial.entries; i++) {
        gt4_race_hud hud;
        if (!gt4_race_run_hud(g->run, order[i], &hud))
            return 0;
        if (hud.grid_slot < 0 || hud.grid_slot >= initial.entries)
            return 0;
        grid->grid[i] = initial.grid[hud.grid_slot];
        if (!order[i])
            grid->player = i;
    }
    return 1;
}
int race_game_classification_order(const race_game *g, uint8_t *ids, int max)
{
    return g && g->run ? gt4_race_run_classification_order(g->run, ids, max) : 0;
}

int race_game_event_position(const race_game *g)
{
    gt4_race_hud player;
    if (!race_game_player_hud(g, &player))
        return -1;
    if (g->run && gt4_race_run_phantom_count(g->run)) {
        int place = gt4_race_run_player_place(g->run);
        if (place >= 0)
            return place;
    }
    int position = 0;
    /* 003B6FD0 stable insertion by signed car+0x5B3, then 00110570:
       player is entry zero, so equal-rank entries follow it. */
    for (int i = 1; i < gt4_race_run_cars(g->run); i++) {
        gt4_race_hud other;
        if (!gt4_race_run_hud(g->run, i, &other))
            return -1;
        if (other.rank < player.rank)
            position++;
    }
    return position;
}
double race_game_finished(const race_game *g)
{
    return g && g->ready ? g->finished : -1;
}
int race_game_license_active(const race_game *g)
{
    return g && g->run && g->last_prepared && license_exam(g);
}
int race_game_license_result(const race_game *g, int32_t *state, uint32_t *time)
{
    return g && g->run && g->last_prepared && license_exam(g) &&
           gt4_race_run_license_result(g->run, state, time);
}
int race_game_license_retry(const race_game *g)
{
    return g && race_result_retry(g->result);
}
const gt4_logger_sampler *race_game_license_log(const race_game *g)
{
    return g && g->license_log.count ? &g->license_log : NULL;
}
#include "race_game_logger.inc"

#include "race_game_replay.inc"

void race_game_set_laps(race_game *g, int laps)
{
    if (g)
        g->laps = laps;
}
/* 00115CB4..00115D74: Power & Speed's end, car 0 through: its time (best
   lap, 0035E3F0) and top speed (car +0x6CC); the test (the laps word) */
int race_game_machine_result(const race_game *g, int *test, uint32_t *time, float *speed)
{
    if (!g || !g->run || g->world_mode != 15 || g->replaying)
        return 0;
    uint32_t car = gt4_race_run_car(g->run, 0);
    uint8_t *car_p = gt4_car_host(car);
    if (!GT4C_U8(car_p, CAR_5B6))
        return 0;
    if (test)
        *test = g->laps < 4 ? g->laps : 0;
    if (time)
        *time = GT4C_U32(car_p, CAR_FIELD_BEST_LAP_TIME);
    if (speed)
        *speed = GT4C_F32(car_p, CAR_TOP_SPEED);
    return 1;
}
void race_game_set_time_trial(race_game *g, int on)
{
    if (g)
        g->time_trial = on != 0;
}
void race_game_set_world_mode(race_game *g, int mode)
{
    if (g)
        g->world_mode = mode;
}
/* B-Spec for the next build; the race already built keeps its own. Returns
   1 when the built race differs and must be rebuilt (race_game_restart). */
int race_game_set_bspec(race_game *g, int on)
{
    if (!g)
        return 0;
    g->bspec = on != 0;
    if (!g->last_prepared && !g->last_course[0])
        return 0;
    int changed = g->last_desc.bspec != g->bspec;
    g->last_desc.bspec = g->bspec;
    return changed;
}
int race_game_bspec(const race_game *g)
{
    return g && g->run && g->run_bspec;
}
uint32_t race_game_best_lap(const race_game *g)
{
    gt4_race_hud h;
    /* func_0035E3F0 on the player's car (car+0x71C), as 00112620 reads it
       after the race; the no-time 0x157529FF without one */
    if (!g || !g->run || !gt4_race_run_hud(g->run, 0, &h) || !h.best_lap)
        return 0x157529ffu;
    return h.best_lap;
}
/* 00111DC0 at the Arcade's start: the QuickTune's gearbox (+0x3C0 into
   the entry's +0x3448) and aids (+0x3C4, 00110B90: 2 both, 1 TCS alone)
   always; power, weight, tyres and top speed when IsQuickTuned. Returns
   1 when the race already built must be rebuilt to take them. */
int race_game_quick_tune(race_game *g, int tuned, int power, int weight, int front, int rear,
                         int gear, int transmission, int assist)
{
    if (!g)
        return 0;
    int asm_on = assist == 2, tcs_on = assist >= 1, changed = 0;
    changed |=
        g->manual != (transmission != 0) || g->assist_asm != asm_on || g->assist_tcs != tcs_on;
    g->manual = transmission != 0;
    g->assist_asm = asm_on;
    g->assist_tcs = tcs_on;
    if (tuned) {
        g->quick_tuned = 1;
        g->quick_power = power;
        g->quick_weight = weight;
        g->quick_front_tire = front;
        g->quick_rear_tire = rear;
        g->quick_gear = gear;
        changed = 1;
    }
    return changed;
}
void race_game_quick_clear(race_game *g)
{
    if (g)
        g->quick_tuned = 0;
}
int race_game_gear_range(const race_game *g, int *gear, int *lo, int *hi)
{
    return g && g->run && gt4_race_run_gear_range(g->run, 0, gear, lo, hi);
}

void race_game_set_split(race_game *g, const gt4_race_desc *options)
{
    if (!g)
        return;
    g->split = options != NULL;
    if (options)
        g->split_options = *options;
    else
        memset(&g->split_options, 0, sizeof g->split_options);
    /* Own both buffers across loading, Retry and the menu's lifetime.
       The verified race builder consumes active sheets via 00441248. */
    if (options)
        for (int i = 0; i < 2; i++)
            if (options->owned_car[i]) {
                memmove(g->split_owned[i], options->owned_car[i], sizeof g->split_owned[i]);
                g->split_options.owned_car[i] = g->split_owned[i];
            }
    if (g->split) {
        g->time_trial = g->bspec = 0;
        g->inspect_on = 0;
    }
}
void race_game_set_arcade_owned(race_game *g, const uint8_t *body)
{
    if (!g)
        return;
    g->arcade_owned_on = body != NULL;
    /* arcade.ad GameRoot.doGame passes car_garage to RaceArcade/RaceTT.
       The existing constructor reads its active sheet (00441248). */
    if (body)
        memmove(g->arcade_owned, body, sizeof g->arcade_owned);
}
int race_game_split(const race_game *g)
{
    return g && g->split;
}
int race_game_take_retry(race_game *g)
{
    int pending = g && g->retry_requested;
    if (g)
        g->retry_requested = 0;
    return pending;
}

/* 003D6350 +18..20 copies the option into the player controller.
   The native pregrid is already prepared; report whether it needs a
   rebuild, and retain this choice through prepared Retry. */
int race_game_set_transmission(race_game *g, int manual)
{
    if (!g)
        return 0;
    manual = manual != 0;
    int previous = g->last_prepared ? g->last_desc.manual : g->manual;
    g->manual = manual;
    if (g->last_prepared)
        g->last_desc.manual = manual;
    return previous != manual;
}

void race_game_set_driving(race_game *g, int tire, int manual, int assist_asm, int assist_tcs)
{
    if (!g)
        return;
    g->tire = tire >= 0 ? tire + 1 : 0;
    g->manual = manual;
    g->assist_asm = assist_asm;
    g->assist_tcs = assist_tcs;
}

#include "race_game_controls.inc"

static int watched_car(const race_game *g);
static void race_game_ai_lab_mouse(race_game *g, int dx, int dy, int wheel);

#include "race_game_bspec.inc"

/* P: native diagnostic controls requested by the user, not PS2 camera data.
   Speed 3 m/s (Shift 15), turn 1.5 rad/s and pitch limit are PC choices.
   No course/car collision query; the view starts at the active PS2 camera. */
static void inspect_camera(race_game *g, double dt)
{
    if (!g->inspect_on)
        return;
    if (!g->inspect_seeded) {
        float rows[9];
        if (!race_view_get_camera(g->view, g->inspect_eye, rows, g->inspect_projection))
            return;
        g->inspect_yaw = atan2f(-rows[6], -rows[8]);
        g->inspect_pitch = asinf(fmaxf(-1, fminf(1, -rows[7])));
        g->inspect_seeded = 1;
    }
    const Uint8 *keys = SDL_GetKeyboardState(NULL);
    float step = (float)fmax(0, fmin(dt, .1));
    g->inspect_yaw += 1.5f * step * (keys[SDL_SCANCODE_LEFT] - keys[SDL_SCANCODE_RIGHT]);
    g->inspect_pitch += 1.5f * step * (keys[SDL_SCANCODE_UP] - keys[SDL_SCANCODE_DOWN]);
    g->inspect_pitch = fmaxf(-1.55f, fminf(1.55f, g->inspect_pitch));
    float sy = sinf(g->inspect_yaw), cy = cosf(g->inspect_yaw), sp = sinf(g->inspect_pitch),
          cp = cosf(g->inspect_pitch);
    float forward[3] = {sy * cp, sp, cy * cp}, right[3] = {-cy, 0, sy};
    float rows[9] = {right[0], 0,           right[2],    -sy * sp,   cp,
                     -cy * sp, -forward[0], -forward[1], -forward[2]};
    float speed = step * ((keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT]) ? 15.f : 3.f);
    float ahead = keys[SDL_SCANCODE_W] - keys[SDL_SCANCODE_S],
          side = keys[SDL_SCANCODE_D] - keys[SDL_SCANCODE_A];
    float lift = keys[SDL_SCANCODE_E] - keys[SDL_SCANCODE_Q],
          length = sqrtf(ahead * ahead + side * side + lift * lift);
    if (length > 1)
        speed /= length;
    for (int k = 0; k < 3; k++)
        g->inspect_eye[k] += speed * (forward[k] * ahead + right[k] * side + (k == 1 ? lift : 0));
    race_view_set_camera(g->view, g->inspect_eye, rows, g->inspect_projection[0],
                         g->inspect_projection[1], g->inspect_projection[2]);
    race_view_show_car(g->view, 1);
    g->start_cam_on = 0;
}

/* P: authored PC camera moves for the user's native showcase, enabled only
   by MOON_RACE_FILM=orbit/crane/low. Reads the live pose and changes the
   camera/listener, never the car, controls, simulation speed or replay tape.
   Distances, lens and trajectories are deliberate filming choices, not PS2
   camera data. Clock starts after the race opening (10 seconds). */
static void film_camera(race_game *g, double dt)
{
    if (g->cinema.on)
        return;
    const char *mode = getenv("MOON_RACE_FILM");
    if (!mode || g->split ||
        (strcmp(mode, "orbit") && strcmp(mode, "crane") && strcmp(mode, "low")))
        return;
    g->film_clock += dt;
    float t = (float)fmax(0, g->film_clock - 10), pos[3], rot[9], wheels[4][3];
    if (!gt4_race_run_pose(g->run, 0, pos, rot, wheels))
        return;
    float local[3];
    if (!strcmp(mode, "crane")) {
        float q = fminf(1, t / 24), ease = q * q * (3 - 2 * q);
        local[0] = 4 + 5 * ease;
        local[1] = 1.5f + 20 * ease;
        local[2] = -3 + 10 * ease;
    } else if (!strcmp(mode, "low")) {
        local[0] = 3.6f;
        local[1] = .75f;
        local[2] = -2.2f + 4.4f * (.5f - .5f * cosf(t * .12f));
    } else {
        float angle = -1.3f + t * .11f;
        local[0] = 5.2f * sinf(angle);
        local[1] = 1.4f + .7f * (1 - cosf(t * .1f));
        local[2] = 5.2f * cosf(angle);
    }
    float eye[3], target[3], f[3], rows[9], length = 0;
    for (int k = 0; k < 3; k++) {
        eye[k] = pos[k];
        for (int j = 0; j < 3; j++)
            eye[k] += rot[k * 3 + j] * local[j];
        target[k] = pos[k] + rot[k * 3 + 1] * .65f;
        f[k] = target[k] - eye[k];
        length += f[k] * f[k];
    }
    length = sqrtf(length);
    if (length < .001f)
        return;
    for (int k = 0; k < 3; k++)
        f[k] /= length;
    length = sqrtf(f[0] * f[0] + f[2] * f[2]);
    if (length < .001f)
        return;
    rows[0] = -f[2] / length;
    rows[1] = 0;
    rows[2] = f[0] / length;
    rows[3] = -f[1] * rows[2];
    rows[4] = f[0] * rows[2] - f[2] * rows[0];
    rows[5] = f[1] * rows[0];
    for (int k = 0; k < 3; k++)
        rows[6 + k] = -f[k];
    race_view_set_camera(g->view, eye, rows, 1.5f, 1.95183f, .1f);
    race_view_show_car(g->view, 1);
    g->start_cam_on = 0;
}

static int rolling_phase(race_game *g);
static int tv_camera(race_game *g);
/* the car the cameras follow: the replay's (up/down), B-Spec's (its
   monitor's +0x64), else the player's */
static int watched_car(const race_game *g)
{
    if (g->ai_lab) { /* --ai-lab-watch: follow the requested official */
        int n = g->ai_lab_watch, cars = g->run ? gt4_race_run_cars(g->run) : 0;
        if (n < 0)
            n = 0;
        if (cars > 0 && n >= cars)
            n = cars - 1;
        return n;
    }
    if (g->bspec_ui)
        return race_bspec_selected(g->bspec_ui);
    return g->replaying ? g->focus : 0;
}
static int dive_camera(race_game *g);
#include "race_cinematic.inc"

/* The standing start's camera (CameraPathanim, func_0037D620): its
   clock a second ahead of the start's (the frames to it less 60), the
   motion by the time left (D_00621270: under 1 s the third, under 2 the
   second, else the first, held at its start until 9 s are left), each
   played from its start when chosen; the first in the frame of the
   pole's grid place (func_003FCA08: its heading turned half round), the
   others in the car's (its place and heading). The motion's eye, target
   and up (func_003EBCE8), its field of view (radians) the projection's. */
static void license_start_step(race_game *g)
{
    if (!g->last_prepared || !license_exam(g) || g->replaying)
        return;
    const gt4_course *c = race_view_course(g->view);
    if (!c)
        return;
    if (!g->license_start_tried) {
        g->license_start_tried = 1;
        uint32_t at = 0;
        if (c->size >= 0xd8)
            memcpy(&at, c->data + 0xd4, 4);
        if (at && at < c->size)
            g->license_start_motion = gt4_license_motion_open_camera(c->data + at, c->size - at);
        if (!g->license_start_motion ||
            !gt4_license_motion_select(g->license_start_motion, 3, "replay_start_camera1"))
            return;
        gt4_race_run_place(g->run, 0, g->license_start_origin, g->license_start_origin + 3);
        /* 00374720 selects kind 4 for a live license before start;
           003749A0 passes opening=1 to 0037D338: +60, no grid frame. */
        unsigned kind = g->last_event_row[0x40] + 1;
        int seconds = kind == 2 ? 8 : kind == 3 ? 10 : kind == 4 ? 0 : g->last_event_row[0x41];
        g->license_start_left = seconds * 60 + 60;
    }
    if (g->license_start_motion && --g->license_start_left >= 0)
        gt4_license_motion_step_control(g->license_start_motion, 3, gt4_f32(0x3c888888),
                                        gt4_license_opening_control(g->license_start_left));
}
static int start_camera(race_game *g)
{
    if (g->last_prepared && license_exam(g) && !g->replaying) {
        float look[9], fov, cc, tc;
        /* 00374720 +00..10: leave kind 4 when race+BC reaches zero,
           even though its internal opening clock includes another 60. */
        gt4_race_hud h;
        if (!gt4_race_run_hud(g->run, 0, &h) || h.start_frames <= 0)
            return 0;
        return g->license_start_left > 0 && g->license_start_motion &&
               gt4_license_motion_camera(g->license_start_motion, look, &fov, &cc, &tc) &&
               license_look(g, look, fov, g->license_start_origin);
    }
    /* func_0037D5B0: the motion by the seconds left, D_00621270 for the
       start, D_00621290 for the replay's opening (+0x1D0 set) */
    static const float start_until[3] = {1, 2, 9}, replay_until[5] = {1, 2, 3, 4, 11};
    const float *until = g->replaying ? replay_until : start_until;
    const int motions = g->replaying ? 5 : 3;
    gt4_race_hud h;
    const gt4_course *course = race_view_course(g->view);
    float t, local = 0, look[9], fov, ref[3], yaw, c, s, eye[3], target[3], up[3], rows[9];
    int id = 1;
    if (!course || !gt4_race_run_hud(g->run, 0, &h) || h.rolling)
        return 0;
    /* func_0037D338: the clock +0x18C is the frames to the start less 60,
       for the replay's opening (+0x1D0) plus 60, then one less a frame
       (func_0037D620): the opening runs on a second past the start */
    if (g->replaying) {
        if (g->replay_open < 0) { /* armed with the countdown */
            if (h.start_frames <= 0)
                return 0;
            g->replay_open = (long)h.start_frames + 60 + (long)g->tape_at;
        }
        t = (float)(g->replay_open - (long)g->tape_at) / 60;
        if (t <= 0)
            return 0;
    } else {
        if (h.start_frames <= 60)
            return 0;
        t = (float)(h.start_frames - 60) / 60;
    }
    if (!g->start_cam_tried) {
        /* the course header's Mot1 banks: +0xD0 the start's, +0xD4 the
           replay's opening (func_0037D620 at 0x0037D734 by +0x1D0) */
        unsigned o = g->replaying ? 0xd4 : 0xd0;
        uint32_t at;
        g->start_cam_tried = 1;
        at = course->size >= 0x100
                 ? (uint32_t)(course->data[o] | course->data[o + 1] << 8 |
                              course->data[o + 2] << 16 | (uint32_t)course->data[o + 3] << 24)
                 : 0;
        if (at && at < course->size)
            g->start_cam = gt4_motion_bank_open(course->data + at, course->size - at);
    }
    if (!g->start_cam)
        return 0;
    for (int k = 0; k < motions; k++)
        if (t < until[k]) {
            id = motions - k;
            local = until[k] - t;
            break;
        }
    if (!gt4_motion_bank_camera(g->start_cam, id - 1, local, look, &fov))
        return 0;
    /* func_0037D338: entry+0x3444 bit 0 sets +0x1D1; func_0037D620
       mirrors local x on the car-relative shots, never the grid shot.
       The replay's opening (+0x1D0) skips both: no mirror, every motion
       in the car's frame. */
    if (!g->replaying && id != 1 && (h.grid_slot & 1))
        for (int k = 0; k < 3; k++)
            look[3 * k] = -look[3 * k];
    if (id == 1 && !g->replaying) {
        gt4_grid p = gt4_course_grid(course, 0);
        ref[0] = p.pos[0];
        ref[1] = p.pos[1];
        ref[2] = p.pos[2];
        gt4_course_height(course, p.pos[0], p.pos[2], p.pos[1] + 2, &ref[1]);
        yaw = p.heading + 3.14159265f;
    } else if (!gt4_race_run_place(g->run, 0, ref, &yaw))
        return 0;
    /* world = the reference + Ry(yaw) * local (the view's Ry(-yaw)) */
    c = cosf(yaw);
    s = sinf(yaw);
    for (int k = 0; k < 3; k++) {
        const float *v = look + 3 * k;
        float *o = k == 0 ? eye : k == 1 ? target : up;
        float x = c * v[0] + s * v[2], z = -s * v[0] + c * v[2];
        o[0] = x + (k < 2 ? ref[0] : 0);
        o[1] = v[1] + (k < 2 ? ref[1] : 0);
        o[2] = z + (k < 2 ? ref[2] : 0);
    }
    { /* the view's rows: right, up, back */
        float b[3] = {eye[0] - target[0], eye[1] - target[1], eye[2] - target[2]}, r[3], u[3], n;
        n = sqrtf(b[0] * b[0] + b[1] * b[1] + b[2] * b[2]);
        if (n < 1e-6f)
            return 0;
        for (int k = 0; k < 3; k++)
            b[k] /= n;
        r[0] = up[1] * b[2] - up[2] * b[1];
        r[1] = up[2] * b[0] - up[0] * b[2];
        r[2] = up[0] * b[1] - up[1] * b[0];
        n = sqrtf(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
        if (n < 1e-6f)
            return 0;
        for (int k = 0; k < 3; k++)
            r[k] /= n;
        u[0] = b[1] * r[2] - b[2] * r[1];
        u[1] = b[2] * r[0] - b[0] * r[2];
        u[2] = b[0] * r[1] - b[1] * r[0];
        for (int k = 0; k < 3; k++) {
            rows[k] = r[k];
            rows[3 + k] = u[k];
            rows[6 + k] = b[k];
        }
    }
    if (getenv("MOON_START_CAM_LOG") && h.start_frames % 30 == 0) /* tests */
        fprintf(
            stderr,
            "start cam: %d frames, motion %d at %.3f, ref %.2f %.2f %.2f yaw %.3f, local eye %.2f %.2f %.2f target %.2f %.2f %.2f, fov %.3f\n",
            h.start_frames, id, local, ref[0], ref[1], ref[2], yaw, look[0], look[1], look[2],
            look[3], look[4], look[5], fov);
    {
        float sx = 1 / tanf(fov);
        race_view_set_camera(g->view, eye, rows, sx, sx * 1.30122f, 0.1f);
        race_view_show_car(g->view, 1);
    }
    return 1;
}

/* 00385478 / 0040CA58 / 0040D0A0: copy the driver's presentation inputs.
   The physics' human record is not written; race_view owns its controller. */
static void update_drivers(race_game *g)
{
    for (int i = 0; i <= g->others; i++) {
        uint32_t car = gt4_race_run_car(g->run, i);
        uint8_t *car_p = gt4_car_host(car);
        if (!car)
            continue;
        uint32_t params = GT4C_U32(car_p, CAR_PARAMS);
        uint8_t *params_p = (uint8_t *)gt4_ptr(params);
        gt4_driver_animation_input in = {0};
        int transmission[4];
        for (int k = 0; k < 4; k++)
            transmission[k] = (int32_t)GT4C_U32(car_p, (CAR_FIELD_UNK_1080 + k * 4));
        in.dt = GT4C_F32(car_p, CAR_DT);
        in.gear = GT4C_U8(car_p, CAR_GEAR);
        in.steering = -GT4C_F32(car_p, CAR_FIELD_UNK_768) * gt4_f32(0x3ecccccc);
        in.steering_fraction = GT4C_F32(car_p, CAR_56C);
        in.throttle = GT4C_F32(car_p, CAR_THROTTLE_REQ);
        in.brake = GT4C_F32(car_p, CAR_BRAKE_PEDAL);
        in.lever_pedal = GT4C_F32(car_p, CAR_THROTTLE); /* 003446A8, type-five lever */
        int count = GT4C_U8(params_p, (PARAMS_DRIVE + 2)), rpm = (int)GT4C_F32(car_p, CAR_TACHO);
        int up = in.gear == 0 || in.gear == count ? 99999 : (int)gt4_shift_rpm(car);
        int down = in.gear < 2 ? -99999 : GT4C_U16(params_p, (0x260 + in.gear * 2));
        if ((int8_t)GT4C_U8(car_p, CAR_56A) == 1 && in.gear >= 2)
            down = (down * GT4C_U8(car_p, CAR_FIELD_UNK_83)) >> 7;
        in.upshift = (in.gear == 1 ? rpm > up - 1000 && in.throttle > gt4_f32(0x3e4ccccc)
                                   : rpm > up - 300 && in.throttle > gt4_f32(0x3f333333));
        int speed_gear = gt4_gear_for_speed(car, fminf(GT4C_F32(car_p, 0x38), GT4C_F32(car_p, 0x3c)));
        if (in.gear == speed_gear)
            in.downshift = rpm < down - 1000;
        else if (in.throttle > 0)
            in.downshift = rpm < down;
        else if (in.brake == 0)
            in.downshift = rpm < down + 500;
        else {
            in.downshift = rpm < down + 1000;
            in.speed_shift = speed_gear > 0 && speed_gear < in.gear;
        }
        race_view_step_driver(g->view, (unsigned)i, transmission, &in);
    }
}

/* 003D73A0 -> 00344E48 supplies current/previous wheel angles to the
   renderer; its 003D73F8 exposure is read from the course in race_view.
   Read presentation inputs only. No physics fields are changed. */
static void update_wheel_motion(race_game *g, int entry, const float rot[9])
{
    uint32_t car = gt4_race_run_car(g->run, entry);
    uint8_t *car_p = gt4_car_host(car);
    if (!car)
        return;
    float current[4] = {0}, previous[4] = {0}, heat[4] = {0};
    for (int k = 0; k < gt4_car_wheels(car) && k < 4; k++) {
        uint32_t w = gt4_car_wheel(car, k);
        uint8_t *w_p = (uint8_t *)gt4_ptr(w);
        float rr[3] = {GT4C_F32(w_p, WHEEL_MOUNT), GT4C_F32(w_p, (WHEEL_MOUNT + 8)),
                       -GT4C_F32(w_p, (WHEEL_MOUNT + 4))};
        float x = rot[0] * rr[0] + rot[3] * rr[1] + rot[6] * rr[2],
              z = rot[2] * rr[0] + rot[5] * rr[1] + rot[8] * rr[2];
        int slot = (z > 0 ? 2 : 0) + (x > 0 ? 0 : 1); /* same render slots as race_run_pose */
        current[slot] = GT4C_F32(w_p, WHEEL_ROTATION);
        previous[slot] = GT4C_F32(car_p, (CAR_WHEEL_TURNS + k * 4));
        heat[slot] = GT4C_F32(w_p, 0xa4); /* 003F38D8 brake heat; 003D75F0 reads it */
    }
    race_view_set_brake_heat(g->view, (unsigned)entry, heat);
    race_view_set_wheel_motion(g->view, (unsigned)entry, current, previous,
                               GT4C_F32(car_p, CAR_VIEW_BLEND));
}

/* --ai-lab's menu: one geometry table shared by the drawing and the hit
   test, so a click target is exactly the row/button that was drawn. The
   panel lives in the 640x448 canvas the race HUD uses. */
enum { LAB_ROWS = 9 };
typedef struct {
    float x, y, w, h;
    float row_top[LAB_ROWS], row_h;
    float arrow_l, arrow_r, arrow_w;
    float apply_x, apply_y, apply_w, apply_h;
    float close_x, close_y, close_w, close_h;
} lab_layout;

static void lab_layout_get(lab_layout *l)
{
    /* compact: 320x200 centred, inside the dish's 320x200 ceiling */
    l->x = 160.f;
    l->y = 126.f;
    l->w = 320.f;
    l->h = 200.f;
    l->row_h = 15.f;
    for (int i = 0; i < LAB_ROWS; i++)
        l->row_top[i] = l->y + 38.f + (float)i * l->row_h;
    l->arrow_w = 18.f;
    l->arrow_l = l->x + l->w - 50.f;
    l->arrow_r = l->x + l->w - 30.f;
    l->apply_x = l->x + 10.f;
    l->apply_y = l->y + l->h - 26.f;
    l->apply_w = 190.f;
    l->apply_h = 18.f;
    l->close_x = l->x + 208.f;
    l->close_y = l->apply_y;
    l->close_w = 102.f;
    l->close_h = 18.f;
}

static int lab_hit_row(const lab_layout *l, float x, float y)
{
    if (x < l->x + 8.f || x > l->x + l->w - 8.f)
        return -1;
    for (int i = 0; i < LAB_ROWS; i++)
        if (y >= l->row_top[i] && y < l->row_top[i] + l->row_h)
            return i;
    return -1;
}

/* 0 row left arrow, 1 row right arrow, -1 none */
static int lab_hit_arrow(const lab_layout *l, float x, float y)
{
    int row = lab_hit_row(l, x, y);
    if (row < 0)
        return -1;
    if (x >= l->arrow_l && x < l->arrow_l + l->arrow_w)
        return row * 2;
    if (x >= l->arrow_r && x < l->arrow_r + l->arrow_w)
        return row * 2 + 1;
    return -1;
}

static int lab_hit_button(const lab_layout *l, float x, float y)
{
    if (x >= l->apply_x && x < l->apply_x + l->apply_w && y >= l->apply_y &&
        y < l->apply_y + l->apply_h)
        return 0;
    if (x >= l->close_x && x < l->close_x + l->close_w && y >= l->close_y &&
        y < l->close_y + l->close_h)
        return 1;
    return -1;
}

/* Change one row by dir and log it. The keyboard and the mouse arrows both
   come through here, so a click's change is the same change the keys make. */
static void lab_adjust(race_game *g, int row, int dir)
{
    static const char *const mode[5] = {"vanilla", "easy", "medium", "hard", "ruthless"};
    if (!g || !g->ai_lab || dir == 0)
        return;
    switch (row) {
    case 0:
        if (g->lab_track_count > 0) {
            g->lab_track = (g->lab_track + dir) % g->lab_track_count;
            g->lab_track =
                (g->lab_track % g->lab_track_count + g->lab_track_count) % g->lab_track_count;
            fprintf(stderr, "ai lab: panel track=%s\n", g->lab_tracks[g->lab_track]);
        }
        break;
    case 1:
        if (g->lab_car_count > 0) {
            g->lab_car = (g->lab_car + dir) % g->lab_car_count;
            g->lab_car = (g->lab_car % g->lab_car_count + g->lab_car_count) % g->lab_car_count;
            fprintf(stderr, "ai lab: panel car=%s\n", g->lab_cars[g->lab_car]);
        }
        break;
    case 2:
        g->lab_hero = (g->lab_hero + dir + 5) % 5;
        fprintf(stderr, "ai lab: panel hero=%s\n", mode[g->lab_hero]);
        break;
    case 3:
        g->lab_opponents = (g->lab_opponents + dir + 5) % 5;
        fprintf(stderr, "ai lab: panel opponents=%s\n", mode[g->lab_opponents]);
        break;
    case 4:
        g->lab_mode = (g->lab_mode + dir + 5) % 5;
        g->lab_hero = g->lab_opponents = g->lab_mode;
        g->lab_aggression = g->lab_mode > 0 ? g->lab_mode - 1 : 0;
        fprintf(stderr, "ai lab: panel mode=%s\n", mode[g->lab_mode]);
        break;
    case 5:
        g->lab_aggression = (g->lab_aggression + dir + 4) % 4;
        fprintf(stderr, "ai lab: panel aggression=%d\n", g->lab_aggression);
        break;
    case 6:
        g->lab_phantoms = (g->lab_phantoms + dir + (MOON_MAX_PHANTOMS + 1)) %
                          (MOON_MAX_PHANTOMS + 1);
        fprintf(stderr, "ai lab: panel phantoms=%d\n", g->lab_phantoms);
        break;
    case 7:
        g->lab_calc_on = !g->lab_calc_on;
        fprintf(stderr, "ai lab: panel calc=%d\n", g->lab_calc_on);
        break;
    case 8:
        g->lab_act_on = !g->lab_act_on;
        fprintf(stderr, "ai lab: panel act=%d\n", g->lab_act_on);
        break;
    default:
        return;
    }
    g->lab_row = row;
}

static void lab_open(race_game *g)
{
    if (!g || !g->ai_lab)
        return;
    g->lab_panel = 1;
    g->lab_row = -1;
    g->lab_button = -1;
    race_lab_lists_load(g);
    /* the cursor must be free while the menu owns it */
    SDL_SetRelativeMouseMode(SDL_FALSE);
#ifndef __SWITCH__
    {
        int wx = 0, wy = 0;
        float x = 320.f, y = 224.f;
        lab_layout l;
        SDL_GetMouseState(&wx, &wy);
        if (video_window_to_ui(wx, wy, &x, &y))
            y *= 448.f / video_view_height();
        g->lab_mouse_x = x;
        g->lab_mouse_y = y;
        g->lab_mouse_seen = 1;
        lab_layout_get(&l);
        g->lab_row = lab_hit_row(&l, x, y);
        g->lab_button = lab_hit_button(&l, x, y);
    }
#endif
    fprintf(stderr, "ai lab: menu open\n");
}

static void lab_close(race_game *g)
{
    if (!g)
        return;
    g->lab_panel = 0;
    g->lab_row = -1;
    g->lab_button = -1;
    /* the free camera wants the relative mouse back when the menu leaves */
    if (g->ai_lab && g->ai_lab_view == AI_LAB_FREE_VIEW)
        SDL_SetRelativeMouseMode(SDL_TRUE);
    fprintf(stderr, "ai lab: menu close\n");
}

/* Mouse over the menu, already in the 640x448 canvas. action is the
   platform's mouse_button: 3 a left press (click), 4 left-held motion. */
int race_game_lab_pointer(race_game *g, int enabled, float x, float y, int action)
{
    lab_layout l;
    if (!g || !g->ai_lab || !g->lab_panel)
        return 0;
    lab_layout_get(&l);
    g->lab_mouse_x = x;
    g->lab_mouse_y = y;
    g->lab_mouse_seen = enabled;
    int row = enabled ? lab_hit_row(&l, x, y) : -1;
    int button = enabled ? lab_hit_button(&l, x, y) : -1;
    g->lab_row = row;
    g->lab_button = button;
    if (!enabled)
        return 0;
    if (action == 3) {
        int arrow = lab_hit_arrow(&l, x, y);
        if (arrow >= 0) {
            lab_adjust(g, arrow / 2, arrow % 2 ? 1 : -1);
            return 1;
        }
        if (button == 0) {
            char msg[128];
            fprintf(stderr, "ai lab: click apply at %.0f,%.0f\n", x, y);
            race_lab_apply(g, msg, sizeof msg);
            return 1;
        }
        if (button == 1) {
            fprintf(stderr, "ai lab: click close at %.0f,%.0f\n", x, y);
            lab_close(g);
            return 1;
        }
    }
    return 0;
}

#include "race_game_pause.inc"

/* func_0039F0C0: the car at a rank (car+0x5B3), its icon only for a car
   the race drives (func_00366678 3: +0x441 clear); -1 none */
static int icon_at_rank(race_game *g, int rank)
{
    for (int c = 0; c < gt4_race_run_cars(g->run); c++) {
        uint32_t car = gt4_race_run_car(g->run, c);
        if ((int8_t)GT4_U8(car + CAR_FIELD_POSITION) != rank)
            continue;
        return GT4_U8(car + CAR_POSITION + 0x441) ? -1 : c;
    }
    int phantoms = gt4_race_run_phantom_count(g->run);
    if (phantoms > 0 && gt4_race_run_phantom_car(g->run, 0) == 0) {
        gt4_race_entrant ents[MOON_MAX_CARS];
        int n = gt4_race_run_classification(g->run, ents, MOON_MAX_CARS);
        int official = gt4_race_run_cars(g->run);
        for (int k = 0; k < n; k++)
            if (!ents[k].official && ents[k].place == rank)
                return g->others + (ents[k].id - official) + 1;
        return -1;
    }
    for (int j = 0; j < phantoms; j++) {
        uint32_t car = gt4_race_run_phantom_car(g->run, j);
        if ((int8_t)GT4_U8(car + CAR_FIELD_POSITION) != rank)
            continue;
        return GT4_U8(car + CAR_POSITION + 0x441) ? -1 : g->others + j + 1;
    }
    return -1;
}

/* The race's events of this step the display shows for the player (car
   0, the display's +0x2E), as func_0039DBB8 reads the queue at race+0xF4:
   a section passed (0xE, func_0039F368) or a lap (0xD, func_0039F200)
   with that car's time (0x10), and its gap (0x11, func_003A04B0) against
   the leader, or the second when leading (func_003A1030 -> 0039F0C0: the
   car of that rank, car+0x5B3), with that car's icon unless it is a
   ghost (func_00366678). Only the events posted this step (count still
   2: func_003B75D8 ages them each frame) */
static int lap_chime_missing_once;

static int lap_chime_load(race_game *g)
{
    char *root;
    char path[1200];
    SDL_AudioSpec spec;
    Uint8 *wav = NULL;
    Uint32 len = 0;
    if (!g)
        return 0;
    if (g->lap_chime_loaded)
        return g->lap_chime_frames > 0;
    g->lap_chime_loaded = 1;
    root = moon_pref_path();
    if (!root)
        return 0;
    snprintf(path, sizeof path, "%scustom/lapchime.wav", root);
    if (SDL_LoadWAV(path, &spec, &wav, &len)) {
        SDL_AudioCVT cvt;
        if (SDL_BuildAudioCVT(&cvt, spec.format, spec.channels, spec.freq, AUDIO_S16SYS, 2,
                              48000) >= 0) {
            cvt.len = (int)len;
            cvt.buf = malloc((size_t)len * (size_t)cvt.len_mult);
            if (cvt.buf) {
                memcpy(cvt.buf, wav, len);
                if (SDL_ConvertAudio(&cvt) == 0 && cvt.len_cvt >= 4) {
                    int frames = cvt.len_cvt / 4;
                    g->lap_chime_pcm = malloc((size_t)frames * 4);
                    if (g->lap_chime_pcm) {
                        const int16_t *src = (const int16_t *)cvt.buf;
                        for (int i = 0; i < frames * 2; i++)
                            g->lap_chime_pcm[i] = (int16_t)((int)src[i] * 501 / 1000);
                        g->lap_chime_frames = frames;
                        g->lap_chime_src = 1;
                    }
                }
                free(cvt.buf);
            }
        }
        SDL_FreeWAV(wav);
    }
    if (!g->lap_chime_frames) {
        const int rate = 48000, frames = rate * 600 / 1000;
        g->lap_chime_pcm = malloc((size_t)frames * 4);
        if (!g->lap_chime_pcm) {
            free(root);
            return 0;
        }
        for (int i = 0; i < frames; i++) {
            float t = (float)i / (float)rate;
            float env = (1.f - expf(-t / .02f)) * expf(-t / .22f);
            float tone = .70f * sinf(6.2831853f * 1046.5f * t) +
                         .50f * sinf(6.2831853f * 1568.0f * (t > .22f ? t - .22f : 0.f));
            if (t < .22f)
                tone = .70f * sinf(6.2831853f * 1046.5f * t);
            float v = tone * env * .28f * 32767.f;
            if (v > 32767.f) v = 32767.f;
            if (v < -32768.f) v = -32768.f;
            g->lap_chime_pcm[i * 2] = g->lap_chime_pcm[i * 2 + 1] = (int16_t)v;
        }
        g->lap_chime_frames = frames;
        g->lap_chime_src = 2;
        if (!lap_chime_missing_once) {
            lap_chime_missing_once = 1;
            fprintf(stderr, "lap chime: file=missing synth=1\n");
        }
    }
    free(root);
    return g->lap_chime_frames > 0;
}

static void lap_chime_play(race_game *g, uint32_t ms)
{
    int lap;
    if (!g || !g->run || !video_settings_lap_chime())
        return;
    if (g->lap_chime_handle > 0) {
        plat_audio_stop(g->lap_chime_handle);
        g->lap_chime_handle = 0;
    }
    if (!lap_chime_load(g))
        return;
    g->lap_chime_handle = plat_audio_play_handle(g->lap_chime_pcm, (size_t)g->lap_chime_frames,
                                                 48000, 2);
    lap = (int)(int16_t)GT4_U16(gt4_race_run_car(g->run, 0) + CAR_POSITION +
                                CAR_BLOCK_LAP_COUNT);
    if (getenv("MOON_LAP_CHIME_TRACE"))
        fprintf(stderr, "lap chime: lap=%d t=%d:%02d.%03d src=%s\n", lap,
                (int)(ms / 60000u), (int)((ms / 1000u) % 60u), (int)(ms % 1000u),
                g->lap_chime_src == 1 ? "file" : "synth");
}

static void timing_events(race_game *g)
{
    uint32_t race, q;
    int n, cars, lead;
    if (!g->hud || !g->run)
        return;
    race = GT4_U32(gt4_race_run_conductor(g->run));
    q = race + 0xf4;
    n = (int)GT4_U32(q + 0x824);
    { /* func_0039E9B0: each event 4 (the start) of the watched car, or of
           none, with its countdown over: START (003A1488, the race only)
           and the start's sound (D_00621515). Ours stay queued: a new one
           is one more of them */
        int starts = 0, watched = watched_car(g);
        for (int i = 0; i < n && i < 0x100; i++) {
            uint32_t e = q + 8 + (uint32_t)i * 8;
            int32_t who = (int32_t)GT4_U32(e + 4);
            if ((int16_t)GT4_U16(e) == 4 && (who < 0 || who == watched))
                starts++;
        }
        if (starts > g->start_events && gt4_race_run_countdown(g->run, watched) <= 0) {
            if (!g->replaying)
                race_hud_start(g->hud);
            race_audio_start(g->audio);
        }
        g->start_events = starts;
    }
    cars = gt4_race_run_cars(g->run);
    lead = (int8_t)GT4_U8(gt4_race_run_car(g->run, 0) + 0x5b3) == 1;
    for (int i = 0; i < n && i < 0x100; i++) {
        uint32_t e = q + 8 + (uint32_t)i * 8, v = GT4_U32(e + 4);
        int kind = (int16_t)GT4_U16(e);
        if (GT4_U16(e + 2) != 2)
            continue;
        if (kind ==
            0x12) { /* func_003A0308: the player's laps behind the leader, or leading, the second's */
            int second = -1;
            for (int c = 0; c < cars; c++)
                if ((int8_t)GT4_U8(gt4_race_run_car(g->run, c) + 0x5b3) == 2)
                    second = c;
            if (!lead && (v & 15) == 0)
                race_hud_laps_behind(g->hud, (int32_t)v >> 6, icon_at_rank(g, 1));
            else if (lead && second >= 0 && (int)(v & 15) == second)
                race_hud_laps_behind(g->hud, -((int32_t)v >> 6), icon_at_rank(g, 2));
            continue;
        }
        if ((v & 15) != 0)
            continue;
        if (kind == 0x13) { /* func_003A0600 -> 003A3778: the speed x10 above the car */
            race_hud_top_speed(g->hud, (float)((v >> 4) & 0x3fffu) * 0.1f, g->unit == 1);
            continue;
        }
        if (kind == 0xe || kind == 0xd) {
            uint32_t ms = 0x157529FFu;
            for (int k = 0; k < n; k++) { /* the first time message (0x10) of the same car */
                uint32_t f = q + 8 + (uint32_t)k * 8, t = GT4_U32(f + 4);
                int32_t x;
                if ((int16_t)GT4_U16(f) != 0x10 || (t & 15) != 0)
                    continue;
                x = (int32_t)t >> 6; /* func_003A3680 */
                ms = (uint32_t)x + 0x1fffffeu > 0x3fffffcu ? 0x157529FFu : (uint32_t)x;
                break;
            }
            if (kind == 0xe)
                race_hud_section_time(g->hud, (int)((v >> 4) & 15) + 1, ms);
            else {
                race_hud_lap_time(g->hud, ms);
                lap_chime_play(g, ms);
            }
        } else if (kind == 0x11) {
            int32_t t = (int32_t)v >> 6;
            if ((uint32_t)t + 0x1fffffeu > 0x3fffffcu)
                continue; /* func_003A3620: no time */
            race_hud_gap(g->hud, t, (int)((v >> 4) & 3),
                         icon_at_rank(g, t < 0 ? 2 : 1)); /* func_003A1030 */
        }
    }
}

/* 003B5E80 +0x1FC..+0x37C consumes consecutive camera positions for
   Doppler. Publish the camera after each simulation frame, before its
   sound requests, even when the PC draws several simulation frames at once.
   Camera construction remains the existing original-derived path. */
static void split_camera(race_game *g, int port)
{
    int view = port ? g->camera_2p : g->camera;
    float point[8];
    float *eye = g->split_eye[port], *rows = g->split_rows[port],
          *projection = g->split_projection[port];
    if (!race_view_camera_point_entry(g->view, port, view, point) ||
        !gt4_race_run_camera(g->run, port, view, point, eye, rows))
        return;
    if (port ? g->look_back_2p : g->look_back) {
        for (int k = 0; k < 3; k++) {
            if (view != 6)
                eye[k] += 2 * (rows[k] * point[0] + rows[6 + k] * point[2]);
            rows[k] = -rows[k];
            rows[6 + k] = -rows[6 + k];
        }
    }
    /* 0033FD88 +1DC..260: viewport/fullscreen height-to-width ratio
       times f23 (0032FDA4..AC: 0x3F999999). 004A7890 scales X/Y.
       A: the inherited single-view base lens still comes from captures. */
    float sx = view == 0 || view == 1 ? 1.73205f : 1 / tanf(atanf(1 / point[6]) * 4 / 3);
    sx *= speed_lens_scale(g, view);
    float scale = gt4_f32(0x3f999999u);
    projection[0] = sx * .5f * scale;
    projection[1] = sx * 1.30122f * scale;
    projection[2] = .1f;
    g->split_camera_valid[port] = 1;
}
static void split_camera_audio_update(race_game *g)
{
    split_camera(g, 0);
    split_camera(g, 1);
    g->start_cam_on = g->tv_on = 0;
    race_view_set_camera(g->view, g->split_eye[0], g->split_rows[0], g->split_projection[0][0],
                         g->split_projection[0][1], g->split_projection[0][2]);
    /* Original 003B5F44..D8 selects the human entry's viewport. */
    if (!g->audio)
        g->audio = race_audio_open_replay(g->disc, g->run, race_view_course(g->view), 0);
    if (g->audio)
        race_audio_set_ai_lab(g->audio, g->ai_lab);
    if (g->audio)
        for (int i = 0; i < gt4_race_run_cars(g->run); i++)
            race_audio_set_exhaust_count(g->audio, (unsigned)i,
                                         race_view_exhaust_count(g->view, i));
    if (g->audio) {
        const int views[2] = {g->camera, g->camera_2p};
        race_audio_update_split(g->audio, g->run, g->split_eye, g->split_rows, views,
                                g->bgm_enabled && !g->music_muted ? g->bgm_volume : -1,
                                g->se_volume);
    }
}
/* --ai-lab top view: a straight-down eye with no shake and no chase lag. The
   rows are built directly: the view looks along world -Y, screen-up is the
   car's forward flattened onto the ground (so the nose points up), and right
   = view x up. Over a fixed point the car still drives underneath. */
static void ai_lab_top_camera(race_game *g)
{
    if (!g || !g->run)
        return;
    float pos[3], rot[9];
    if (!gt4_race_run_pose(g->run, watched_car(g), pos, rot, NULL))
        return;
    float eye[3], f[3] = {0, -1, 0}, u[3], r[3];
    if (g->ai_top_fixed) {
        eye[0] = g->ai_top_fx;
        eye[1] = g->ai_top_height;
        eye[2] = g->ai_top_fz;
    } else {
        eye[0] = pos[0];
        eye[1] = pos[1] + g->ai_top_height;
        eye[2] = pos[2];
    }
    /* The car's rotation's third column is -forward, so forward = -rot[6..8]. */
    float fx = -rot[6], fz = -rot[8];
    float fl = sqrtf(fx * fx + fz * fz);
    if (fl < 1e-4f) {
        fx = 0;
        fz = -1;
        fl = 1;
    }
    u[0] = fx / fl;
    u[1] = 0;
    u[2] = fz / fl;
    r[0] = f[1] * u[2] - f[2] * u[1];
    r[1] = f[2] * u[0] - f[0] * u[2];
    r[2] = f[0] * u[1] - f[1] * u[0];
    float rows[9] = {r[0], r[1], r[2], u[0], u[1], u[2], 0, 1, 0};
    float sx = 1.73205f;
    race_view_set_camera(g->view, eye, rows, sx, sx * 1.30122f, .1f);
    race_view_show_car(g->view, 1);
}
/* --ai-lab free view: a detached fly camera. It starts from the live camera,
   then W/S move along the view, A/D strafe, Q/E drop/rise, Shift is x4 and
   the mouse turns it. Camera only: no car, AI or physics write. */
static void ai_lab_free_log(const race_game *g)
{
    fprintf(stderr, "ai lab: free cam pos=%.2f,%.2f,%.2f yaw=%.1f\n", g->ai_free_pos[0],
            g->ai_free_pos[1], g->ai_free_pos[2], g->ai_free_yaw * 57.29578f);
}
static void ai_lab_free_camera(race_game *g, double dt)
{
    if (!g || !g->run)
        return;
    /* The menu owns the cursor: suspend the free camera, keep its last pose. */
    if (g->lab_panel)
        return;
    if (!g->ai_free_seeded) {
        float rows[9], projection[3], eye[3];
        if (!race_view_get_camera(g->view, eye, rows, projection))
            return;
        memcpy(g->ai_free_pos, eye, sizeof g->ai_free_pos);
        g->ai_free_yaw = atan2f(-rows[6], -rows[8]);
        g->ai_free_pitch = asinf(fmaxf(-1, fminf(1, -rows[7])));
        g->ai_free_speed = AI_LAB_FREE_SPEED_DEFAULT;
        g->ai_free_seeded = 1;
        g->ai_free_moved = 0;
        ai_lab_free_log(g);
    }
    if (!SDL_GetRelativeMouseMode())
        SDL_SetRelativeMouseMode(SDL_TRUE);
    const Uint8 *keys = SDL_GetKeyboardState(NULL);
    float step = (float)fmax(0, fmin(dt, .1));
    float sy = sinf(g->ai_free_yaw), cy = cosf(g->ai_free_yaw), sp = sinf(g->ai_free_pitch),
          cp = cosf(g->ai_free_pitch);
    float forward[3] = {sy * cp, sp, cy * cp}, right[3] = {-cy, 0, sy};
    float ahead = keys[SDL_SCANCODE_W] - keys[SDL_SCANCODE_S],
          side = keys[SDL_SCANCODE_D] - keys[SDL_SCANCODE_A],
          lift = keys[SDL_SCANCODE_E] - keys[SDL_SCANCODE_Q];
    float length = sqrtf(ahead * ahead + side * side + lift * lift);
    if (length > 1) {
        ahead /= length;
        side /= length;
        lift /= length;
    }
    if (length > 0) {
        float speed = g->ai_free_speed * step *
                      ((keys[SDL_SCANCODE_LSHIFT] || keys[SDL_SCANCODE_RSHIFT]) ? 4.f : 1.f);
        for (int k = 0; k < 3; k++)
            g->ai_free_pos[k] += speed * (forward[k] * ahead + right[k] * side + (k == 1 ? lift : 0));
        if (!g->ai_free_moved) {
            g->ai_free_moved = 1;
            ai_lab_free_log(g);
        }
    }
    float rows[9] = {right[0],    0,          right[2],  -sy * sp,  cp,
                     -cy * sp,   -forward[0], -forward[1], -forward[2]};
    float sx = 1.73205f;
    race_view_set_camera(g->view, g->ai_free_pos, rows, sx, sx * 1.30122f, .1f);
    race_view_show_car(g->view, 1);
    g->start_cam_on = 0;
}
/* The wheel and the relative mouse, forwarded from the race's mouse path.
   In free view the wheel changes the fly speed; in top view it would step
   the height by 5 m when this path receives a wheel event. */
static void race_game_ai_lab_mouse(race_game *g, int dx, int dy, int wheel)
{
    if (!g || !g->ai_lab || g->lab_panel)
        return;
    if (g->ai_lab_view == AI_LAB_FREE_VIEW) {
        if (dx || dy) {
            g->ai_free_yaw -= (float)dx * AI_LAB_FREE_YAW_PER_PIXEL;
            g->ai_free_pitch -= (float)dy * AI_LAB_FREE_PITCH_PER_PIXEL;
            if (g->ai_free_pitch < -AI_LAB_FREE_PITCH_LIMIT)
                g->ai_free_pitch = -AI_LAB_FREE_PITCH_LIMIT;
            if (g->ai_free_pitch > AI_LAB_FREE_PITCH_LIMIT)
                g->ai_free_pitch = AI_LAB_FREE_PITCH_LIMIT;
        }
        if (wheel) {
            g->ai_free_speed *= powf(1.15f, (float)wheel);
            if (g->ai_free_speed < AI_LAB_FREE_SPEED_MIN)
                g->ai_free_speed = AI_LAB_FREE_SPEED_MIN;
            if (g->ai_free_speed > AI_LAB_FREE_SPEED_MAX)
                g->ai_free_speed = AI_LAB_FREE_SPEED_MAX;
            if (g->ai_free_seeded)
                ai_lab_free_log(g);
        }
    } else if (g->ai_lab_view == AI_LAB_TOP_VIEW && wheel) {
        g->ai_top_height += (float)wheel * AI_LAB_TOP_WHEEL_STEP;
        if (g->ai_top_height < AI_LAB_TOP_HEIGHT_MIN)
            g->ai_top_height = AI_LAB_TOP_HEIGHT_MIN;
        if (g->ai_top_height > AI_LAB_TOP_HEIGHT_MAX)
            g->ai_top_height = AI_LAB_TOP_HEIGHT_MAX;
        fprintf(stderr, "ai lab: top height=%g\n", g->ai_top_height);
    }
}
static void race_camera_audio_update(race_game *g, double dt)
{
    int previous_start = g->start_cam_on, previous_tv = g->tv_on;
    if (g->split) {
        split_camera_audio_update(g);
        return;
    }
    int top = g->ai_lab && g->ai_lab_view == AI_LAB_TOP_VIEW;
    int freecam = g->ai_lab && g->ai_lab_view == AI_LAB_FREE_VIEW;
    if (top || freecam) {
        g->start_cam_on = 0;
        g->tv_on = 0;
        g->inspect_on = 0;
        g->inspect_seeded = 0;
    }
    if (!top && !freecam && (!g->inspect_on || !g->inspect_seeded)) {
        g->start_cam_on = getenv("MOON_RACE_SNAPSHOT") ? 0 : start_camera(g);
        if (g->replaying)
            g->cue = race_audio_music_cue(g->audio, &g->cue_passed); /* 0033D170, each frame */
        if (g->replaying)
            g->zoom = gt4_tvcam_zoom_step(g->zoom_spring, g->zoom_on); /* 003751F0, each frame */
        g->tv_on = !g->start_cam_on && g->replaying && !g->car_cam && g->rmode == 1 &&
                   dive_camera(g); /* Dive */
        {
            float grade[6];
            gt4_dive_filter(g->dive, grade);
            race_view_set_grade(g->view, g->tv_on && g->dive ? grade : NULL);
        }
        if (!g->tv_on)
            g->tv_on =
                !g->start_cam_on &&
                (rolling_phase(g) || (g->replaying && !g->car_cam) || getenv("MOON_RACE_TV") ||
                 (g->bspec_ui && race_bspec_view(g->bspec_ui) == 2)) &&
                tv_camera(g);
        if (!g->tv_on && g->tvcam)
            gt4_tvcam_reset(g->tvcam);
        if (!g->start_cam_on &&
            !g->tv_on) { /* the game's chase camera on the player's car (its model's camera point 1) */
            float point[8], eye[3], rows[9];
            /* the replay's car camera (Cross, the selector's type 2) follows
           the car watched; A: through the player's model's point */
            int watched = watched_car(g), view = g->replaying ? 1
                                                 : g->bspec_ui
                                                     ? (race_bspec_view(g->bspec_ui) == 0 ? 0 : 1)
                                                     : g->camera;
            if (race_view_camera_point(g->view, view, point) &&
                gt4_race_run_camera(g->run, watched, view, point, eye, rows)) {
                if (!g->replaying && g->look_back && (view == 0 || view == 1 || view == 6)) {
                    /* 0037B3FC..0037B418: reverse pitch/roll and add pi to
                   yaw. Ry(pi)*view flips rows 0/2 and the translated
                   camera offset around the car, without touching physics.
                   Roof 0037B718..0037B738 keeps the point's position and
                   only reverses the orientation. A: full matrix not compared. */
                    for (int k = 0; k < 3; k++) {
                        if (view != 6)
                            eye[k] += 2 * (rows[k] * point[0] + rows[6 + k] * point[2]);
                        rows[k] = -rows[k];
                        rows[6 + k] = -rows[6 + k];
                    }
                }
                /* the projection: the captures' (0x01CE9860) for the views on
               and behind the car; the others their point's own (+0x18, the
               field's half width at unit depth, func_0037B580), the height
               in the same proportion */
                float sx = 1.73205f;
                if (view != 0 && view != 1)
                    /* the point's field (+0x18 its half width at unit depth: 52
                   degrees on the Ka) spread by 4/3, as the roof capture's
                   projection has it (1.44331 for 2.05) */
                    sx = 1 / tanf(atanf(1 / point[6]) * 4 / 3);
                sx *= speed_lens_scale(g, view);
                speed_camera_apply(g, view, eye, rows, dt);
                free_look_apply(g, view, eye, rows, dt);
                race_view_set_camera(g->view, eye, rows, sx, sx * 1.30122f, 0.1f);
            }
            race_view_show_car(g->view, view != 0);
        }
    }
    if (previous_start != g->start_cam_on || previous_tv != g->tv_on)
        race_audio_camera_cut(g->audio);
    if (!top && !freecam && (!g->inspect_on || !g->inspect_seeded))
        license_camera(g);
    if (!top && !freecam && !g->split && !g->start_cam_on && (!g->inspect_on || !g->inspect_seeded)) {
        int entry = watched_car(g);
        float look[9], fov, origin[4] = {0};
        /* 003CD0A0 -> 003CCBD0: return previous seed, then store the
           XOR-swapped next value; it advances on each camera evaluation. */
        int random = (int)g->pit_camera_random;
        uint32_t next = g->pit_camera_random * 17u + 17u;
        g->pit_camera_random = next ^ ((next << 16) | (next >> 16));
        if (entry >= 0 && entry < MOON_CONDUCTOR_CARS)
            gt4_pit_camera_pick(g->pit_crew + entry, random);
        if (entry >= 0 && entry < MOON_CONDUCTOR_CARS && gt4_pit_camera(g->pit_crew + entry, look, &fov))
            license_look(g, look, fov, origin);
    }
    if (!top && !freecam)
        inspect_camera(g, dt);
    if (!top && !freecam)
        film_camera(g, dt);
    if (!top && !freecam && g->cinema.on) {
        race_view_get_camera(g->view, g->cinema.original_eye, g->cinema.original_rows,
                             g->cinema.original_projection);
        g->cinema.original_visible = race_view_car_visible(g->view);
    }
    if (!top && !freecam)
        cinematic_camera(g, dt);
    if (top)
        ai_lab_top_camera(g);
    if (freecam)
        ai_lab_free_camera(g, dt);
    if (!g->audio)
        g->audio = race_audio_open_replay(g->disc, g->run, race_view_course(g->view), g->replaying);
    if (g->audio)
        race_audio_set_ai_lab(g->audio, g->ai_lab);
    if (g->audio)
        for (int i = 0; i < gt4_race_run_cars(g->run); i++)
            race_audio_set_exhaust_count(g->audio, (unsigned)i,
                                         race_view_exhaust_count(g->view, i));
    if (g->audio) {
        float eye[3], rows[9], projection[3];
        if (race_view_get_camera(g->view, eye, rows, projection))
            race_audio_update(
                g->audio, g->run, eye, rows,
                top || freecam || g->start_cam_on || g->tv_on || g->inspect_on || g->cinema.on ||
                        getenv("MOON_RACE_FILM") ||
                        (watched_car(g) < MOON_CONDUCTOR_CARS && g->pit_crew[watched_car(g)].camera_control >= 0)
                    ? -1
                    : g->camera,
                (g->bgm_enabled != g->bgm_off && !g->music_muted) ? g->bgm_volume : -1,
                g->se_volume);
    }
}

/* the world's frame for the pit menu (0038AB98): the watched car's stop
   asks for it (0035BC70: its tyres, its fuel; B-Spec's mode from
   world+0xCC8 1 or 3), it goes when the stop no longer waits (0035BCE8),
   the first key stops the stop's own countdown (0035BCC8), the choice goes
   to the car (0035BF08). Unavailable service roles are presentation
   flags (003D3080/003D30D0/003D3120); they do not change service physics. */
static void pit_sound(void *user, const char *name)
{
    race_game *g = user;
    race_audio_menu_sound(g->audio, name, g->se_volume);
}
void race_game_set_pit_mode_change(race_game *g, int allowed)
{
    /* Native session options are kept on the host; captured sessions
       still read their original option block. No physics memory write. */
    if (g)
        g->pit_mode_allowed = allowed != 0;
}
static void pit_frame(race_game *g, double dt)
{
    race_pitmenu_choice c;
    if (g->replaying || !g->run)
        return;
    { /* tests: MOON_RACE_PIT=x:<keys> has the B-Spec driver pit 8 s in, then
           sends the menu Flash key codes ("38,39,13"), one each 0.4 s */
        static double clock, up;
        static int sent, keys;
        const char *t = getenv("MOON_RACE_PIT");
        if (t && g->bspec_ui && sent < 2 && (clock += dt) > 8) {
            sent++;
            bspec_order(g, 6, 1);
        }
        if (t && race_pitmenu_up(g->pitmenu)) {
            int n = 0;
            if (!g->pit_touched)
                g->pit_touched = 1;
            up += dt;
            for (const char *q = strchr(t, ':'); q; q = strchr(q + 1, ','), n++)
                if (n == keys && up > 1 + 0.4 * keys) {
                    race_pitmenu_key(g->pitmenu, atoi(q + 1));
                    keys++;
                    break;
                }
        }
    }
    if (!g->pitmenu && !(g->pitmenu = race_pitmenu_open(g->vol, pit_sound, g)))
        return;
    {
        int i = watched_car(g), v;
        uint32_t car = gt4_race_run_car(g->run, i), cond = gt4_race_run_conductor(g->run),
                 world = GT4_U32(GT4_U32(cond) + 0x84);
        v = gt4_pit_menu_ask(car);
        if (v & 1) {
            race_pitmenu_setup s;
            memset(&s, 0, sizeof s);
            s.tyres = v >> 1 & 1;
            s.feed = v >> 3 & 1;
            s.front = GT4_U8(cond + 0xfb20u + (uint32_t)i * 2);
            s.rear = GT4_U8(cond + 0xfb21u + (uint32_t)i * 2);
            s.bspec = GT4_U32(world + 0xcc8) == 1 || GT4_U32(world + 0xcc8) == 3;
            s.mode = g->pit_mode_allowed;
            uint32_t options = GT4_U32(world + 0x6c);
            /* 0038AB98 +244 -> 003C12A8: original mode-change gate. */
            if (options && options < 0x2000000 - 0x974)
                s.mode = GT4_U32(options + 0x970) != 0;
            if (i == 0 && g->last_prepared && g->last_desc.event_row && g->last_desc.owned_car[0]) {
                s.owned_filter = 1;
                gt4_pit_owned_tires(g->last_owned[0], s.owned);
            }
            for (int entry = 0; entry < gt4_race_run_cars(g->run); entry++)
                gt4_pit_crew_service_enable(g->pit_crew + entry, s.tyres, s.feed);
            race_pitmenu_show(g->pitmenu, &s);
            g->pit_car = i;
            g->pit_touched = 0;
        }
    }
    if (!race_pitmenu_up(g->pitmenu))
        return;
    {
        uint32_t car = gt4_race_run_car(g->run, g->pit_car);
        if (gt4_pit_menu_gone(car)) {
            race_pitmenu_hide(g->pitmenu);
            return;
        }
        if (g->pit_touched == 1) {
            gt4_pit_menu_touch(car);
            g->pit_touched = 2;
        }
        race_pitmenu_update(g->pitmenu, dt);
        if (race_pitmenu_choice_take(g->pitmenu, &c))
            gt4_pit_menu_choose(car, c.front, c.rear, c.feed, c.mode);
    }
}

static void publish_photo_poses(race_game *g)
{
    const gt4_course_gadgets *state = gt4_race_run_objects(g->run);
    uint32_t course = GT4_U32(gt4_race_run_car(g->run, 0) + 8);
    gt4_course_gadgets *draw = race_view_gadgets(g->view, (int32_t)GT4_U32(course + 0xb0));
    if (state && draw && state->count == draw->count)
        for (unsigned i = 0; i < draw->count; i++) {
            const uint8_t *descriptor = draw->instance[i].descriptor;
            draw->instance[i] = state->instance[i];
            draw->instance[i].descriptor = descriptor;
        }
    float pos[3], rot[9], wheels[4][3];
    int watch = watched_car(g);
    int crumb_watch = g->ai_lab && watch != 0;
    if (gt4_race_run_pose(g->run, 0, pos, rot, wheels)) {
        race_view_set_crumb_from_pose(g->view, !crumb_watch);
        race_view_set_pose(g->view, pos, rot);
        race_view_set_wheels(g->view, wheels);
        update_wheel_motion(g, 0, rot);
    }
    if (crumb_watch) {
        /* --ai-lab-watch: the breadcrumb follows the car on screen, while the
           scene still draws car 0 at the pose above. */
        float wpos[3], wrot[9];
        if (gt4_race_run_pose(g->run, watch, wpos, wrot, NULL))
            race_view_add_breadcrumb(g->view, wpos);
    }
    for (int i = 0; i <= g->others; i++) {
        float sun, level;
        if (gt4_race_run_shadow(g->run, i, pos, rot, &sun, &level))
            race_view_set_shadow(g->view, i, pos, rot, sun, level);
        else
            race_view_set_shadow(g->view, i, NULL, NULL, 0, 0);
    }
    for (int i = 1; i <= g->others; i++)
        if (gt4_race_run_pose(g->run, i, pos, rot, wheels)) {
            race_view_set_opponent(g->view, i - 1, pos, rot, wheels);
            update_wheel_motion(g, i, rot);
        }
    for (int j = 0; j < gt4_race_run_phantom_count(g->run); j++)
        if (gt4_race_run_phantom_pose(g->run, j, pos, rot, wheels)) {
            race_view_set_opponent(g->view, g->others + j, pos, rot, wheels);
            float speed = gt4_race_run_phantom_speed(g->run, j);
            race_view_set_opponent_wheel_spin(g->view, g->others + j,
                                              speed / .3f * (180.f / 3.14159265f) / 60.f);
        }
    if (licence_exam_run(g) && !g->ghost_car && !g->split) {
        unsigned frame = gt4_race_run_frames(g->run);
        float now[LIC_SAMPLE];
        if (!g->replaying && gt4_race_run_pose(g->run, 0, now + 1, now + 4, (float(*)[3])(now + 13))) {
            now[0] = (float)frame;
            if (!g->lic_rec.n || g->lic_rec.s[(g->lic_rec.n - 1) * LIC_SAMPLE] < now[0]) {
                if (g->lic_rec.n == g->lic_rec.cap) {
                    size_t cap = g->lic_rec.cap ? g->lic_rec.cap * 2 : 4096;
                    float *s = realloc(g->lic_rec.s, cap * LIC_SAMPLE * sizeof(float));
                    if (s) {
                        g->lic_rec.s = s;
                        g->lic_rec.cap = cap;
                    }
                }
                if (g->lic_rec.n < g->lic_rec.cap)
                    memcpy(g->lic_rec.s + g->lic_rec.n++ * LIC_SAMPLE, now, sizeof now);
            }
        }
        /* the held attempt at this frame, between its two nearest poses */
        int shown = 0;
        if (!g->replaying && g->lic_ghost.on && g->lic_ghost.n > 1 &&
            !strcmp(g->lic_ghost.course, g->last_course) && !strcmp(g->lic_ghost.car, g->last_car)) {
            const float *s = g->lic_ghost.s;
            size_t lo = 0, hi = g->lic_ghost.n - 1;
            if ((float)frame >= s[0] && (float)frame <= s[hi * LIC_SAMPLE]) {
                while (hi - lo > 1) {
                    size_t mid = (lo + hi) / 2;
                    if (s[mid * LIC_SAMPLE] <= (float)frame)
                        lo = mid;
                    else
                        hi = mid;
                }
                const float *a = s + lo * LIC_SAMPLE, *b = s + hi * LIC_SAMPLE;
                float t = b[0] > a[0] ? ((float)frame - a[0]) / (b[0] - a[0]) : 0, out[LIC_SAMPLE];
                for (int k = 1; k < LIC_SAMPLE; k++)
                    out[k] = a[k] + (b[k] - a[k]) * t;
                race_view_set_ghost(g->view, 0, .55f);
                race_view_set_opponent(g->view, 0, out + 1, out + 4, (float(*)[3])(out + 13));
                if (!g->lic_rec.n || g->lic_rec.n == 1)
                    fprintf(stderr, "ghost: licence attempt %u shown\n", g->lic_ghost.time);
                shown = 1;
            }
        }
        if (!shown)
            race_view_set_opponent(g->view, 0, NULL, NULL, NULL);
    }
    if (g->ghost_car) { /* the ghost, while it drives a lap */
        /* see-through: measured on a PCSX2 frame (Escort, Laguna Seca): its rear
           (64, 66, 72) between the player's same body (13, 13, 36) and the
           road beside it (125, 124, 122) gives 0.53..0.58 by channel; the
           code that blends it is not found */
        race_view_set_ghost(g->view, 0, .55f);
        if (!g->ghost_hidden &&
            (gt4_race_run_ghost_on(g->run) || getenv("MOON_RACE_SNAPSHOT")) &&
            gt4_race_run_pose(g->run, 1, pos, rot, wheels)) {
            race_view_set_opponent(g->view, 0, pos, rot, wheels);
            update_wheel_motion(g, 1, rot);
        } else
            race_view_set_opponent(g->view, 0, NULL, NULL, NULL);
    }
}

/* --bench-freeze: the opponents' car blocks are copied at the bench start and
   written back after every physics step. Restoring the whole block keeps the
   pose, speed, gear, wheel and finish/respawn flags exactly where they began,
   so only the player's car can move. Entry 0 is the player and is never copied.
   The array addresses are stable (conductor + fixed car stride). */
static int bench_frozen_cars;
static int bench_frozen_on;
static uint8_t *bench_frozen_block[MOON_MAX_OPPONENTS];
static uint32_t bench_frozen_pos[MOON_MAX_OPPONENTS][3];

static uint32_t bench_car_pos_bits(const gt4_race_run *run, int entry, int axis)
{
    uint32_t car = gt4_race_run_car(run, entry), bits = 0;
    uint8_t *car_p = gt4_car_host(car);
    if (car)
        memcpy(&bits, (void *)GT4C_AT(car_p, (CAR_POSITION + (uint32_t)axis * 4)), sizeof bits);
    return bits;
}

static void bench_frozen_restore(race_game *g)
{
    if (!bench_frozen_on || !g || !g->run)
        return;
    for (int i = 0; i < bench_frozen_cars; i++) {
        uint32_t car = gt4_race_run_car(g->run, i + 1);
        uint8_t *car_p = gt4_car_host(car);
        if (car && bench_frozen_block[i])
            memcpy((void *)GT4C_AT(car_p, 0), bench_frozen_block[i], CAR_SIZE);
    }
}

static void bench_frozen_print(const uint32_t *pos)
{
    /* The physics leaves the FPU in the EE's toward-zero mode; decimal
       conversion honours it, so the same bits would print with a different
       last digit before and after a step. Print under round-to-nearest and
       put the caller's mode back. */
    fenv_t env;
    fegetenv(&env);
    fesetround(FE_TONEAREST);
    fprintf(stderr, "bench: frozen cars=%d", bench_frozen_cars);
    for (int i = 0; i < bench_frozen_cars; i++) {
        float p[3];
        for (int k = 0; k < 3; k++)
            memcpy(&p[k], &pos[i * 3 + k], sizeof p[k]);
        fprintf(stderr, " p%d=%.3f,%.3f,%.3f", i, (double)p[0], (double)p[1], (double)p[2]);
    }
    fprintf(stderr, "\n");
    fesetenv(&env);
}

void race_game_bench_freeze_start(race_game *g)
{
    if (!g || !g->run || bench_frozen_on)
        return;
    int cars = gt4_race_run_cars(g->run);
    bench_frozen_cars = cars > 0 ? cars - 1 : 0;
    if (bench_frozen_cars > MOON_MAX_OPPONENTS)
        bench_frozen_cars = MOON_MAX_OPPONENTS;
    for (int i = 0; i < bench_frozen_cars; i++) {
        uint32_t car = gt4_race_run_car(g->run, i + 1);
        uint8_t *car_p = gt4_car_host(car);
        bench_frozen_block[i] = car ? malloc(CAR_SIZE) : NULL;
        if (bench_frozen_block[i])
            memcpy(bench_frozen_block[i], (void *)GT4C_AT(car_p, 0), CAR_SIZE);
        for (int k = 0; k < 3; k++)
            bench_frozen_pos[i][k] = bench_car_pos_bits(g->run, i + 1, k);
    }
    bench_frozen_on = 1;
    bench_frozen_print(&bench_frozen_pos[0][0]);
}

int race_game_bench_freeze_finish(race_game *g)
{
    if (!bench_frozen_on)
        return 1;
    uint32_t end[MOON_MAX_OPPONENTS][3] = {{0}};
    int cars = g && g->run ? gt4_race_run_cars(g->run) : 0;
    int n = cars > 0 ? cars - 1 : 0;
    int ok = n == bench_frozen_cars;
    if (n > MOON_MAX_OPPONENTS)
        n = MOON_MAX_OPPONENTS;
    for (int i = 0; i < bench_frozen_cars; i++) {
        for (int k = 0; k < 3; k++) {
            end[i][k] = i < n ? bench_car_pos_bits(g->run, i + 1, k) : 0;
            if (ok && end[i][k] != bench_frozen_pos[i][k])
                ok = 0;
        }
    }
    bench_frozen_print(&end[0][0]);
    fprintf(stderr, ok ? "bench: freeze ok\n" : "bench: freeze FAILED\n");
    for (int i = 0; i < bench_frozen_cars; i++) {
        free(bench_frozen_block[i]);
        bench_frozen_block[i] = NULL;
    }
    bench_frozen_on = 0;
    bench_frozen_cars = 0;
    return ok;
}

void race_game_update(race_game *g, double dt)
{
    if (!g || !g->ready || !g->run || g->photo_held)
        return;
    if (g->cfail)
        race_game_fail_input(g);
    else
        pause_input(g);
    { /* tests: MOON_RACE_PAUSE=<seconds>[,key,key...] opens the pause
           menu then sends Flash key codes, one each half second */
        const char *t = getenv("MOON_RACE_PAUSE");
        static double clock;
        static int sent;
        if (t) {
            clock += dt;
            double at = atof(t);
            if (!sent && clock >= at) {
                pause_toggle(g);
                sent = 1;
            }
            const char *q = strchr(t, ',');
            for (int k = 1; q && g->pause; k++, q = strchr(q + 1, ','))
                if (sent == k && clock >= at + k * .5) {
                    race_pause_key(g->pause, atoi(q + 1));
                    sent++;
                }
        }
    }
    if (g->pause || g->held) { /* held: no step, no controls; the car sounds quiet */
        cinematic_camera(g, dt);
        if (g->audio) {
            float eye[3], rows[9], projection[3];
            if (race_view_get_camera(g->view, eye, rows, projection))
                race_audio_update(g->audio, g->run, eye, rows,
                                  g->start_cam_on || g->inspect_on ? -1 : g->camera,
                                  (g->bgm_enabled != g->bgm_off && !g->music_muted)
                                      ? g->bgm_volume
                                      : -1,
                                  0);
            race_audio_hold(g->audio, dt);
        }
        return;
    }
    {
        gt4_race_hud hud;
        float kmh = gt4_race_run_hud(g->run, 0, &hud) ? hud.speed * 3.6f : 0.f;
        if (!g->assist_kmh_set) {
            g->assist_kmh = kmh;
            g->assist_kmh_set = 1;
        } else
            g->assist_kmh += (kmh - g->assist_kmh) * (1.f - expf((float)-dt / .25f));
        video_settings_speed_frame(kmh, dt);
        moon_debug_overlay_set_race(kmh, video_settings_assist_line(),
                                    (int)(video_settings_speed_level() * 100.f + .5f));
    }
    read_controls(g);
    bspec_frame(g, dt);
    if (!g->split)
        pit_frame(g, dt);
    double camera_dt = dt;
    if (g->bspec_ui)
        dt *= race_bspec_speed(
            g->bspec_ui); /* the monitor's view speed (+0x74, x1..x3). A: how the world applies it not read */
    if (getenv("MOON_RACE_SPEED"))
        dt *= atof(getenv("MOON_RACE_SPEED")); /* tests: the race run faster */
    if (g->replaying && g->fast)
        dt *=
            2; /* A: the replay player's step (+0x74, func_003D9FB8: 1 to 3) taken as one up; L3's own handler not read */
    if (g->label) { /* func_003A9780 */
        if (!g->label_out && (g->label_t -= camera_dt) < 0)
            g->label_out = 1;
        g->label_v = fmaxf(0, fminf(1, g->label_v + (float)camera_dt * (g->label_out ? -4 : 4)));
        if (g->label_out && g->label_v <= 0)
            g->label = NULL;
    }
    g->acc += dt;
    if (g->acc > 0.1 + dt)
        g->acc = 0.1 + dt;
    if (getenv("MOON_RACE_SNAPSHOT"))
        g->acc = 0; /* tests: the captured moment stays */
    int stepped = 0;
    while (g->acc >= STEP) {
        /* 0033C490 +10..34: an event-10 stop is consumed on the next
           world tick before advancing the car. Preserve its final pose. */
        g->mission_presentation = gt4_mission_begin_frame(g->mission_presentation);
        if (g->mission_presentation == GT4_MISSION_STOPPED) {
            fprintf(stderr, "mission stop: frame %u\n", g->license_test_frame);
            g->acc -= STEP;
            break;
        }
        if (g->replaying && g->disc_segment < g->disc_segments &&
            g->tape_at == g->disc_segment_at[g->disc_segment]) {
            /* FreeRun replay entry, 00359D40 +A4..134: reset clock to
               100 thirds and restore the recorded car before its tape.
               A: app frame entry replaces the original session callback. */
            uint32_t cond = gt4_race_run_conductor(g->run), race = GT4_U32(cond);
            if (!g->disc_segment) {
                GT4_U32(cond + CONDUCTOR_FIELD_RACE_CLOCK) = 100;
                GT4_U32(race + 0xbc) = 0;
            }
            fenv_t env;
            fegetenv(&env);
            gt4_phys_fpu_enter();
            disc_checkpoint_restore(cond, 0, g->disc_states[g->disc_segment]);
            GT4_F32(gt4_race_run_car(g->run, 0) + 0x554) = 0;
            fesetenv(&env);
            g->disc_segment++;
        }
        if (g->replaying && g->disc_segment_2p < g->disc_segments_2p &&
            g->tape_at_2p == g->disc_segment_at_2p[g->disc_segment_2p]) {
            fenv_t env;
            fegetenv(&env);
            gt4_phys_fpu_enter();
            disc_checkpoint_restore(gt4_race_run_conductor(g->run), 1,
                                    g->disc_states_2p[g->disc_segment_2p]);
            GT4_F32(gt4_race_run_car(g->run, 1) + 0x554) = 0;
            fesetenv(&env);
            g->disc_segment_2p++;
        }
        /* Controller sampling follows the physics step, including accelerated
           test runs. Ordinary input is still sampled by read_controls. */
        if (getenv("MOON_LICENSE_TEST_BRAKE_AT"))
            read_controls(g);
        uint64_t guest_start = plat_time_ns();
        int guest_ok = SWP_VALUE(SWP_PHYSICS, gt4_race_run_frame(g->run));
        video_profile_bucket(VIDEO_BUCKET_GUEST, plat_time_ns() - guest_start);
        if (!guest_ok) {
            fprintf(stderr, "race: the step failed\n");
            race_game_stop(g);
            return;
        }
        {
            int serial = gt4_race_run_elimination_serial(g->run);
            if (serial && serial != g->elim_seen) {
                int thunder = gt4_race_run_elimination_thunder(g->run);
                g->elim_seen = serial;
                if (thunder)
                    custom_thunder((unsigned)serial);
                if (gt4_race_run_elimination_player(g->run)) {
                    g->strike_pending = 1;
                    g->strike_thunder = thunder;
                    g->strike_serial = (unsigned)serial;
                    if (thunder) {
                        g->music_muted = 1;
                        race_audio_mute_music(g->audio, 1);
                    }
                }
            }
            { /* tests: MOON_ELIM_TEST=3 forces a non-final player cut. */
                const char *elim = getenv("MOON_ELIM_TEST");
                if (elim && atoi(elim) == 3 && !g->fail_test_done &&
                    gt4_race_run_elimination_test_fail(g->run))
                    g->fail_test_done = 1;
            }
            if (gt4_race_run_take_player_failed(g->run)) {
                g->player_failed = 1;
                g->player_fail_lap = gt4_race_run_player_fail_lap(g->run);
                g->player_fail_running = gt4_race_run_player_fail_running(g->run);
                g->player_fail_time = gt4_race_run_player_fail_time(g->run);
                race_game_fail_open(g);
            }
        }
        g->license_test_frame++;
        license_start_step(g);
        license_step(g);
        if (race_game_mission_active(g) && !g->replaying) {
            uint32_t race = GT4_U32(gt4_race_run_conductor(g->run));
            int previous = g->mission_presentation;
            g->mission_presentation = gt4_mission_presentation(gt4_ptr(race + 0xf4), previous);
            if (g->mission_presentation && g->finished < 0)
                g->finished = 0;
            if (previous != g->mission_presentation)
                fprintf(stderr, "mission presentation: %s frame %u\n",
                        g->mission_presentation == GT4_MISSION_RETURN ? "return" : "board",
                        g->license_test_frame);
        }
        if (g->license_log_collecting)
            logger_sample(g);
        /* 00389B08: arm the end-of-replay fade after the recorded step. */
        if (g->replaying) {
            uint32_t session = GT4_U32(gt4_race_run_conductor(g->run));
            gt4_music_replay_fade(&GT4_F32(session + 0xd4), &GT4_F32(session + 0xd8),
                                  (int32_t)(g->tape_n - g->tape_at), 2,
                                  GT4_U32(session + 0xe0) != 0, 0);
        }
        update_drivers(g);
        bench_frozen_restore(g);
        timing_events(g);
        race_smoke_update(g->smoke, (float)STEP);   /* 0033C4F0 -> 003E7A58 */
        race_leaves_update(g->leaves, (float)STEP); /* 0033C4F0 -> 003C2780 */
        /* Presentation only, after the service solver. All crews advance
           once per physical step; only the watched car posts one-shots. */
        {
            gt4_pit_crew_sound heard = {0};
            int watched = watched_car(g);
            for (int i = 0; i < gt4_race_run_cars(g->run); i++)
                if (g->pit_motion[i]) {
                    gt4_pit_crew_sound out;
                    /* 003D03E0: 003D0D88 placement precedes 003CFA98 clocks.
                   Retain the previous phase for its seek/history test. */
                    int previous = g->pit_crew[i].stage,
                        next = gt4_pit_stage(gt4_race_run_car(g->run, i));
                    if (next) {
                        g->pit_crew[i].stage = next;
                        gt4_pit_crew_place(g->pit_crew + i, gt4_race_run_car(g->run, i),
                                           (unsigned)i, race_view_car_geometry(g->view, i),
                                           g->pit_package == 1, &g->pit_random);
                        g->pit_crew[i].stage = previous;
                    }
                    gt4_pit_crew_step(g->pit_crew + i, gt4_race_run_car(g->run, i), (float)STEP,
                                      &out);
                    gt4_pit_camera_step(g->pit_crew + i, (float)STEP);
                    heard.refueling |= out.refueling;
                    if (i == watched) {
                        heard.count = out.count;
                        memcpy(heard.effect, out.effect, out.count);
                    }
                }
            race_audio_pit(g->audio, &heard);
            for (unsigned i = 0; i < (unsigned)gt4_race_run_cars(g->run); i++)
                if (g->pit_motion[i]) {
                    gt4_pit_crew *c = g->pit_crew + i;
                    unsigned lane = GT4_U8(c->car + CAR_56B);
                    /* 003CFA98 keeps 0035BD10's command only in phase 1. */
                    int commands = c->stage == 1 ? (lane == 4                ? 1
                                                    : lane == 2 || lane == 3 ? (int)lane
                                                                             : 0)
                                                 : 0;
                    gt4_pit_walk_step(g->pit_crew, (unsigned)gt4_race_run_cars(g->run), i, commands,
                                      (float)STEP, &g->pit_random);
                }
        }
        SWP_VOID(SWP_AUDIO_CONTROL, race_camera_audio_update(g, STEP));
        /* 0033B358: retain adjacent render frames, without advancing during exposure. */
        publish_photo_poses(g);
        race_view_photo_record(g->view);
        SWP_VOID(SWP_AUDIO_CONTROL, race_audio_step(g->audio, g->run));
        stepped++;
        if (getenv(
                "MOON_RACE_REPLAY_LOG")) { /* tests: the player's place by the tape's step, live and replayed */
            size_t at = g->replaying ? g->tape_at : g->tape_n;
            float p3[3], r9[9], w[4][3];
            if (at && at % 300 == 0 && gt4_race_run_pose(g->run, 0, p3, r9, w))
                fprintf(stderr, "replay-log %s %zu %.6f %.6f %.6f\n",
                        g->replaying ? "play" : "live", at, p3[0], p3[1], p3[2]);
        }
        g->acc -= STEP;
        { /* tests: MOON_REPLAY_BUTTONS=<seconds>:<button>,... presses the replay's buttons */
            const char *t = getenv("MOON_REPLAY_BUTTONS");
            for (; g->replaying && t && *t; t = strchr(t, ',') ? strchr(t, ',') + 1 : "")
                if ((size_t)(atof(t) * 60) == g->tape_at && strchr(t, ':'))
                    replay_button(g, atoi(strchr(t, ':') + 1));
        }
        if (g->replaying && g->tape_at >= g->tape_n && (!g->split || g->tape_at_2p >= g->tape_n_2p))
            g->replay_end = g->replay_end < 0 ? 0 : g->replay_end + STEP;
        if (g->finished >= 0)
            g->finished += STEP;
        else if (gt4_race_run_finished(g->run))
            g->finished = 0;
    }
    if (g->cfail)
        race_game_fail_update(g, dt);
    if (!stepped)
        publish_photo_poses(g);
    /* Snapshot/initialization has no physics tick to publish its camera. */
    if (!stepped &&
        (!g->audio || getenv("MOON_RACE_SNAPSHOT") || (g->cinema.on && !g->cinema.seeded)))
        race_camera_audio_update(g, camera_dt);
}

static int race_game_draw_scene(race_game *g)
{
    if(g && g->run) race_view_daylight_time(g->view,gt4_race_run_frames(g->run)/60.);
    if (!g || !g->ready)
        return 0;
    if (g->split) {
        int drawn = 1;
        /* 0032FCC8 +130..258: horizontal top/bottom, each height/2.
           Models, textures, animation and physics remain shared. */
        for (int i = 0; i < 2; i++) {
            if (!g->split_camera_valid[i])
                split_camera(g, i);
            float *p = g->split_projection[i];
            race_view_set_camera(g->view, g->split_eye[i], g->split_rows[i], p[0], p[1], p[2]);
            drawn &= race_view_draw_player(g->view, i, (i ? g->camera_2p : g->camera) != 0,
                                           i * 224.f, 224);
            int camera = i ? g->camera_2p : g->camera;
            if (camera == 0 || camera == 6) {
                /* 0032FCC8 +17c..1d0 / +280..2d4 -> 00341E50:
                   E2E0 = (200,16/8,240,40,2). Rear camera +18,
                   projection reflection at 0034203c..4c.
                   A: pose adapter uses the installed camera axes. */
                float rear[9];
                memcpy(rear, g->split_rows[i], sizeof rear);
                for (int k = 0; k < 3; k++)
                    rear[6 + k] = -rear[6 + k];
                const float *m = gt4_split_mirror[i];
                race_view_set_camera(g->view, g->split_eye[i], rear, m[4] * m[3] / m[2], m[4],
                                     p[2]);
                race_view_draw_mirror(g->view, i, m[0], i * 224.f + m[1], m[2], m[3]);
                race_view_set_camera(g->view, g->split_eye[i], g->split_rows[i], p[0], p[1], p[2]);
            }
        }
        return drawn;
    }
    for (int i = 0; g->audio && g->run && i < gt4_race_run_cars(g->run) && i < MOON_CONDUCTOR_CARS;
         i++) { /* the backfire's flames */
        float flames[4][3];
        int on = race_audio_afterfire(g->audio, (unsigned)i, flames);
        race_view_set_afterfire(g->view, (unsigned)i, flames, on);
    }
    {
        int licence = g->last_desc.license == 1 || g->last_desc.license == 2;
        int started = g->run &&
                      GT4_U32(gt4_race_run_conductor(g->run) + CONDUCTOR_FIELD_RACE_CLOCK_U) > 0;
        /* the lab needs the assist line for its decision path from the first
           frame, before the race clock starts; a normal race keeps the old
           started-and-enabled gate */
        int show = (g->ai_lab && g->run) ||
                   (started && (video_settings_assist_line() || (licence && g->best_line)));
        /* the top camera shows forward intent, not the travelled history */
        race_view_set_breadcrumb(g->view, g->ai_lab && g->ai_lab_view != AI_LAB_TOP_VIEW);
        uint32_t player = g->run ? gt4_race_run_car(g->run, 0) : 0;
        uint32_t lines = player ? GT4_U32(player + CAR_FIELD_DRIVER_MODEL + 0xec) : 0;
        int line_index = player ? GT4_U8(player + CAR_FIELD_DRIVER_MODEL + 0x1c) : 6;
        race_view_set_assist_source(g->view, lines, line_index);
        static int assist_dumped;
        if (lines && !assist_dumped && getenv("MOON_ASSIST_DUMP")) {
            assist_dumped = 1;
            enum { DUMP_MAX = 16384 };
            gt4_ai_line_point *pts = calloc(DUMP_MAX, sizeof *pts);
            if (pts) {
                int active = -1;
                int n = gt4_ai_line_export(lines, line_index, pts, DUMP_MAX, &active);
                fprintf(stderr,
                        "assist dump: course=%s active_line=%d table_lines=%d points=%d\n",
                        g->last_course, active, gt4_ai_line_table_count(lines), n);
                for (int i = 0; i < n && i < 3; i++)
                    fprintf(stderr, "  first[%d] x=%.3f y=%.3f z=%.3f d=%.2f trim=%d r=%.1f kind=%d\n",
                            i, pts[i].x, pts[i].y, pts[i].z, pts[i].distance, pts[i].speed_trim,
                            pts[i].arc_radius, pts[i].kind);
                for (int i = n > 3 ? n - 3 : 0; i < n; i++)
                    fprintf(stderr, "  last[%d] x=%.3f y=%.3f z=%.3f d=%.2f trim=%d r=%.1f kind=%d\n",
                            i, pts[i].x, pts[i].y, pts[i].z, pts[i].distance, pts[i].speed_trim,
                            pts[i].arc_radius, pts[i].kind);
                /* MOON_ASSIST_CSV=<path>: the whole line, one point per row, for the
                   difficulty lab (a standalone simulator that must not touch the game). */
                const char *csv = getenv("MOON_ASSIST_CSV");
                if (csv && *csv) {
                    FILE *f = fopen(csv, "w");
                    if (f) {
                        fprintf(f, "i,x,y,z,distance,trim,radius,kind\n");
                        for (int i = 0; i < n; i++)
                            fprintf(f, "%d,%.4f,%.4f,%.4f,%.4f,%d,%.4f,%d\n", i, pts[i].x,
                                    pts[i].y, pts[i].z, pts[i].distance, pts[i].speed_trim,
                                    pts[i].arc_radius, pts[i].kind);
                        fclose(f);
                        fprintf(stderr, "assist csv: %d points -> %s\n", n, csv);
                    }
                }
                free(pts);
            }
        }
        {
            static const gt4_race_run *line_dumped;
            const char *line_path = getenv("MOON_LINE_DUMP");
            if (lines && line_dumped != g->run && line_path && *line_path) {
                line_dumped = g->run;
                int line = -1;
                int pts = gt4_line_dump_course(lines, line_index, line_path, &line);
                fprintf(stderr, "line dump: course=%s line=%d points=%d length=%.1f -> %s\n",
                        g->last_course, line, pts,
                        (double)gt4_race_run_course_length(g->run), line_path);
            }
        }
        if (g->ai_lab && g->run && getenv("MOON_AI_LAB_TRACE")) {
            static const gt4_race_run *calc_run;
            static unsigned calc_sec = ~0u;
            unsigned sec = gt4_race_run_frames(g->run) / 60u;
            if (calc_run != g->run) {
                calc_run = g->run;
                calc_sec = ~0u;
            }
            if (sec != calc_sec) {
                calc_sec = sec;
                float rad = 0.f, grip = 0.f;
                if (player && gt4_ai_lab_corner(player + CAR_FIELD_DRIVER_MODEL, &rad, &grip)) {
                    uint32_t params = GT4_U32(player + CAR_PARAMS);
                    fprintf(stderr,
                            "ai lab calc: car=0 grip=%.2f mu=%.2f radius=%.1f top=%.2f\n",
                            (double)grip, (double)(grip / 9.81f), (double)rad,
                            (double)GT4_F32(params + 0xfd8));
                }
            }
        }
        int authored = show && licence &&
                       race_view_set_best_line(g->view, g->last_desc.license_code, 1);
        if (authored)
            race_view_set_assist_line(g->view, NULL, 0, 0);
        else if (show && g->last_course[0]) {
            if (!licence)
                race_view_set_best_line(g->view, NULL, 0);
            race_view_set_assist_line(g->view, g->last_course, 1, g->assist_kmh);
        } else {
            race_view_set_best_line(g->view, NULL, 0);
            race_view_set_assist_line(g->view, NULL, 0, 0);
        }
    }
    int drawn = race_view_draw(g->view);
    {
        static unsigned draw_frame;
        if (g->run && gt4_race_run_phantom_count(g->run) && draw_frame++ % 120 == 0)
            fprintf(stderr, "phantom draw: submitted=%d drawn=%d frame=%u\n",
                    gt4_race_run_phantom_count(g->run), race_view_phantom_draws(), draw_frame - 1);
    }
    if (drawn && g->pit_scene) {
        r3d_view view = {0};
        float rows[9], projection[3];
        if (race_view_get_camera(g->view, view.cam, rows, projection)) {
            memcpy(view.r, rows, 12);
            memcpy(view.u, rows + 3, 12);
            for (unsigned k = 0; k < 3; k++)
                view.f[k] = -rows[6 + k];
            view.focal = (448.f * 4.f / 3.f) * .5f * projection[0];
            view.focal_y = 224 * projection[1];
            view.near_clip = projection[2];
            for (int i = 0; i < gt4_race_run_cars(g->run); i++)
                if (g->pit_crew[i].placed)
                    license_scene_draw_pit(g->pit_scene, &view, g->pit_crew + i,
                                           GT4_U32(gt4_race_run_car(g->run, i) + 8),
                                           race_view_course(g->view), i == watched_car(g));
        }
    }
    if (drawn && g->license_scene && g->concourse.placement_ready) {
        r3d_view view = {0};
        float rows[9], projection[3];
        if (race_view_get_camera(g->view, view.cam, rows, projection)) {
            memcpy(view.r, rows, 12);
            memcpy(view.u, rows + 3, 12);
            for (unsigned k = 0; k < 3; k++)
                view.f[k] = -rows[6 + k];
            /* Same native pixel transform as race_view_draw's world/car.
               This adapter is A; scalar lens coefficients are tested C. */
            view.focal = (448.f * 4.f / 3.f) * .5f * projection[0];
            view.focal_y = 224 * projection[1];
            view.near_clip = projection[2];
            /* 00408490 draws authored pitman01 shadows and workman00
               with each actor's ground light context (00409B68). */
            uint32_t car = gt4_race_run_car(g->run, 0);
            uint8_t *car_p = gt4_car_host(car);
            license_scene_draw(g->license_scene, &view, g->license_people,
                               GT4C_U32(car_p, CAR_COURSE), race_view_course(g->view),
                               g->license_surfaces);
        }
    }
    if (drawn && g->license_motion && g->license_fade.value < 1.f) {
        /* 0038B5A0 +0x18 draws Scene fade before display/result overlays.
           Original color 00620200 = black. A: 8-bit GL alpha conversion;
           the clock, clamping and cubic factor are tested separately E. */
        float factor = gt4_license_fade_factor(g->license_fade.value);
        uint8_t black[4] = {0, 0, 0, (uint8_t)((1.f - factor) * 255.f)};
        plat_video_set_view(640, 448);
        plat_draw_quad(NULL, 0, 0, 640, 448, 0, 0, 1, 1, black);
    }
    return drawn;
}

int race_game_draw(race_game *g)
{
    if (!g || !g->cinema.on || !g->cinema.aperture || g->split)
        return race_game_draw_scene(g);
    /* P: optional live depth of field, eight GPU samples of the existing
       Photo Travel lens. Scene/physics clocks never advance between samples. */
    float eye[3], rows[9], pr[3], samples[8][4];
    if (!race_view_get_camera(g->view, eye, rows, pr))
        return 0;
    gt4_photo_samples(samples, 8);
    static const float aperture[4] = {0, 2.8f, 5.6f, 11};
    const uint8_t tint[4] = {255, 255, 255, 255};
    int drawn = 0;
    for (int i = 0; i < 8; i++) {
        float shift[2], jitter[2], e[3];
        cinematic_lens(pr, aperture[g->cinema.aperture], g->cinema.focus, samples[i], shift,
                       jitter);
        for (int k = 0; k < 3; k++)
            e[k] = eye[k] + rows[k] * shift[0] + rows[3 + k] * shift[1];
        race_view_set_camera(g->view, e, rows, pr[0], pr[1], pr[2]);
        race_view_photo_jitter(g->view, jitter);
        if (!race_game_draw_scene(g))
            goto done;
        g->cinema.sample = video_grab(g->cinema.sample, 0, 0, 640, 448);
        if (!g->cinema.sample)
            goto done;
        if (i) {
            plat_draw_quad(g->cinema.image, 0, 0, 640, 448, 0, 1, 1, 0, tint);
            video_flush2d();
        }
        plat_draw_quad_blend(g->cinema.sample, 0, 0, 640, 448, 0, 1, 1, 0, tint, 1.f / (i + 1));
        g->cinema.image = video_grab(g->cinema.image, 0, 0, 640, 448);
        if (!g->cinema.image)
            goto done;
    }
    drawn = 1;
done:
    race_view_photo_jitter(g->view, NULL);
    race_view_set_camera(g->view, eye, rows, pr[0], pr[1], pr[2]);
    return drawn;
}

#include "race_game_cameras.inc"

#include "race_game_pregrid.inc"

void race_game_set_unit(race_game *g, int unit)
{
    if (g)
        g->unit = unit;
}
void race_game_set_power_unit(race_game *g, const char *unit)
{
    static const char *const names[7] = {"PS", "HP", "BHP", "CH", "KW", "CV", "PF"};
    if (!g)
        return;
    g->power_unit = 1;
    for (int i = 0; i < 7; i++)
        if (unit && !strcmp(unit, names[i]))
            g->power_unit = i;
    if (unit && !strcmp(unit, "kW"))
        g->power_unit = 4; /* previous native files */
}

void race_game_apply_units(race_game *g, menu *options)
{
    /* GranTurismo4Option unit_velocity: KMPH=0, MPH=1 (005A6978).
       UnitRoot.apply publishes these shared presentation preferences. */
    race_game_set_unit(g, strcmp(menu_option_text(options, "unit_velocity", "MPH"), "KMPH") != 0);
    race_game_set_power_unit(g, menu_option_text(options, "unit_power", "HP"));
}

/* the replay's opening, the tape's seconds in (func_0039BEC8: the mode's
   key from the session, vtable+0x308) */
static void replay_opening(race_game *g)
{
    race_hud_opening o;
    if (!g->open_on || !g->hud)
        return;
    o.car = g->names[0];
    o.power = g->open_power;
    o.unit = g->power_unit;
    o.front = g->open_front;
    o.rear = g->open_rear;
    o.mode = g->time_trial      ? "ARCADE_TIME_TRIAL"
             : g->last_prepared ? "GTMODE_EVENT_RACE"
                                : "ARCADE_SINGLE_RACE";
    o.mode_n = 0;
    race_hud_draw_opening(g->hud, &o, (float)g->tape_at / 60);
}
void race_game_set_audio(race_game *g, int bgm, int enabled, int se)
{
    if (g) {
        g->bgm_volume = bgm;
        g->bgm_enabled = enabled != 0;
        g->se_volume = se;
    }
}

#include "race_game_hud.inc"

#include "race_game_fail_screen.inc"

/* 0011ABE0: Photo Drive single-car RACE mode 0, or a resident replay.
   This borrows only the renderer; the command tape and solver stay paused. */
race_view *race_game_photo_view(race_game *g)
{
    return g && g->ready && !g->split &&
                   (g->replaying || (g->last_prepared && !g->last_desc.license &&
                                     g->last_desc.cars == 1 && g->last_desc.event_row[0x43] == 0))
               ? g->view
               : NULL;
}
int race_game_photo_select(race_game *g, int ps2key, int release)
{
    /* Retail manual pp24/25/28: Select during replay opens PhotoPause.
       The original attract/replay caller reaches 003C3CE8 at 0010CE14. */
    return g && g->replaying && ps2key == 0xffff && !release && race_game_photo_view(g);
}
void race_game_photo_pause(race_game *g, int on)
{
    if (g) {
        g->photo_held = on != 0;
        race_audio_pause(g->audio, on || g->held);
        if (on) {
            plat_input_set_ffb(0, 0);
            plat_input_set_ffb(1, 0);
        }
    }
}

/* Existing immutable camera queries, shared with PhotoPause. */
int race_game_photo_ground(void *ctx,const float p[3])
{
    race_game *g=ctx;return g&&g->run?gt4_race_run_ground_id(g->run,p):-1;
}
int race_game_photo_wall(void *ctx,float margin,const float from[3],const float to[3],float out[3],int *id)
{
    race_game *g=ctx;return gt4_race_run_camera_wall(g?g->run:NULL,margin,from,to,out,id);
}

int race_game_photo_camera_data(race_game *g, float size[4], float *distance)
{
    if (!g || !g->run || !size || !distance)
        return 0;
    uint32_t car = gt4_race_run_car(g->run, watched_car(g)), params = GT4_U32(car + CAR_PARAMS);
    uint8_t *car_p = gt4_car_host(car);
    /* 003F3708/20/38/48, frozen car parameters; 003FDC50 distance. */
    size[0] = GT4_F32(params) + GT4_F32(params + 0x50);
    size[1] = GT4_F32(params + 4) - GT4_F32(params + 0x50);
    size[2] = GT4_F32(params + 8);
    size[3] = GT4_F32(params + 12);
    *distance = GT4C_F32(car_p, CAR_FIELD_COURSE_DISTANCE);
    return 1;
}
