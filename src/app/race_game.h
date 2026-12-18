/* A race in the game: the native race (src/core/physics/race_run.c) with
   the player's controller, drawn by the race view. */
#ifndef MOON_RACE_GAME_H
#define MOON_RACE_GAME_H

#include <stddef.h>
#include "physics/race_run.h"
#include "menu.h"
#include "replay_file.h"
#include "logger.h"

typedef struct race_game race_game;

race_game *race_game_open(const char *disc);
void race_game_close(race_game *g);
/* race.field_size for the next menu race (default 6, validated 1..MOON_MAX_CARS). */
void race_game_set_field_size(int field_size);
/* --ai-lab: force the assist line, draw the breadcrumb and the debug panel,
   and take the F5/1..4 keys. Behaviour of a normal race is unchanged. */
void race_game_set_ai_lab(int on);
/* --ai-lab-hero <mode>: in an --ai-lab run only, car 0 gets that difficulty
   (0 vanilla, 1 easy, 2 medium, 3 hard) while the field keeps race.ai_difficulty. */
void race_game_set_ai_lab_hero(int mode);
/* --ai-lab-all <mode>: one difficulty for every car in the lab (-1 off). */
void race_game_set_ai_lab_all(int mode);
int race_game_ai_lab_all(void);
/* --ai-lab-one-make <label>: use that car for every official and phantom slot
   on the lab's first launch (later panel Apply may override). */
void race_game_set_lab_one_make(const char *label);
/* --ai-lab-opponents <car_code>: opponents ids 1..5 only; hero stays --race-car. */
void race_game_set_lab_opponents(const char *label);
/* The hero mode requested for car 0 in the lab, or -1 when not requested.
   The HUD needs it because the field mode alone would mislabel car 0. */
int race_game_ai_lab_hero(void);
/* 1 while the lab menu (TAB) is open (so mouse-look and free-cam input can
   be suspended). Normal races always report 0. */
int race_game_ai_lab_panel_open(const race_game *g);
/* the simulation frame of the live race (0 before a race exists); read only */
unsigned race_game_frames(const race_game *g);
/* dev: the player's place and the camera, for tools/compare_frames.sh */
void race_game_print_state(const race_game *g);
/* the field the live race runs (player plus every official and phantom) */
int race_game_field_count(const race_game *g);
/* --bench-freeze: copy every opponent's car now and put it back after each
   physics step, so a bench measures the player moving past a still field.
   The player's car and the camera are left alone. Only meaningful inside a
   --bench-frames run; a normal race never calls these. */
void race_game_bench_freeze_start(race_game *g);
int race_game_bench_freeze_finish(race_game *g);
/* Mouse over the lab menu, in the 640x448 canvas; action is the platform's
   mouse_button (3 a left press). Returns 1 when it consumed the event. */
int race_game_lab_pointer(race_game *g, int enabled, float x, float y, int action);
/* --ai-lab-watch <n>: in the lab the HUD, camera and breadcrumb follow car n
   (default 0, car 0). A normal race is untouched. */
void race_game_set_ai_lab_watch(int car);
/* --ai-lab-defend 0|1: lab defence layer, default on. */
void race_game_set_ai_lab_defend(int on);
int race_game_ai_lab_defend(void);
/* --cam-top / --cam-top-fixed: the lab opens straight in the top camera,
   following the car or parked over a fixed world point. */
void race_game_set_ai_cam_top(float height);
void race_game_set_ai_cam_top_fixed(float x, float z, float height);
/* Custom Modes: arm elimination on the run after the race is built. */
void race_game_set_elimination(race_game *g, int on, int thunder);
int race_game_elimination(const race_game *g);
int race_game_elimination_thunder(const race_game *g);
/* Custom Modes: a non-final player cut gets the licence-failure screen. */
int race_game_take_player_fail(race_game *g);
int race_game_player_failed(const race_game *g);
uint32_t race_game_player_fail_time(const race_game *g);
int race_game_player_fail_lap(const race_game *g);
/* Custom Modes' private licence-failure screen; not used by licence races. */
void race_game_fail_open(race_game *g);
void race_game_fail_update(race_game *g, double dt);
void race_game_fail_input(race_game *g);
int race_game_fail_key(race_game *g, int key);
int race_game_fail_press(race_game *g);
int race_game_fail_active(const race_game *g);
int race_game_fail_over(const race_game *g);
int race_game_fail_retry(const race_game *g);
int race_game_fail_retry_race(race_game *g, char *msg, size_t len);
void race_game_draw_fail(race_game *g, double dt);
void race_game_fail_close(race_game *g);
/* The player's elimination waiting for its strike presentation: serial or 0.
   *thunder is the setting that was captured when the serial changed. */
unsigned race_game_take_strike(race_game *g, int *thunder);
/* The L test key: one real elimination cut for the player, same code as the
   lap line. 1 when it fired (the log line names the serial). */
int race_game_strike_test(race_game *g);
/* The K test key: one non-final player cut through the fail-screen path. */
int race_game_fail_test(race_game *g);
/* Silence only the race music, leaving the engines and effects alive. */
void race_game_mute_music(race_game *g, int on);
/* The world-space strike bolt at the player's car; age < 0 hides it. */
void race_game_set_strike_visual(race_game *g, double age, unsigned serial);

/* A race on `course` with the player's car (GENERIC_CAR label, paint) and
   the other cars (labels and paints, colors may be NULL; up to MOON_CONDUCTOR_CARS-1). The physics is set up at once; the
   models load on a thread (race_game_poll). 0 with msg on failure. */
int race_game_start(race_game *g, const char *course, const char *car, int color,
                    const char *const *others, const int *colors, int nothers, char *msg,
                    size_t len);
/* Prepared GT grid: consumes the descriptor synchronously, retains owned
   buffers for restart/replay, and draws paints from the constructed setups. */
int race_game_start_prepared(race_game *g, const gt4_race_desc *desc, char *msg, size_t len);
int race_game_license_active(const race_game *g);
/* the race is a driving mission (RaceMission, desc.license 3) */
int race_game_mission_active(const race_game *g);
int race_game_license_result(const race_game *g, int32_t *state, uint32_t *time);
/* a passed licence attempt kept as the ghost now (SaveGhost on the result) */
void race_game_keep_licence_ghost(race_game *g);
int race_game_license_retry(const race_game *g);
/* Borrowed until the next start/close; player telemetry, no invented ghost. */
const gt4_logger_sampler *race_game_license_log(const race_game *g);
/* the Logger's tracks from the last race (Time Trial, licences): entries
   0 and 1 as they ran; 0 when there is nothing to show */
int race_game_logger_source(const race_game *g, menu_logger_source *s);
/* the Logger's Load Track: the session replayed with no picture, the
   loaded best lap (the ghost) as the track asked for (0 A, 1 B) */
int race_game_logger_load(race_game *, const gt4_replay_file *, int track, char *msg, size_t len);
int race_game_logger_analyze(race_game *g, int track, char *msg, size_t len);
/* the same, a frame at a time (00122FA8 on its thread): begin, step for
   budget seconds (1 done, 0 more, -1 failed; progress 0..1), end (ok 0:
   stopped, the race back as it was before the analysis) */
int race_game_logger_analyze_begin(race_game *g, char *msg, size_t len);
int race_game_logger_analyze_step(race_game *g, double budget, float *progress);
void race_game_logger_analyze_end(race_game *g, int track, int ok);
/* the last race to a replay file (its tape lent) and a file's race back as
   the last one, for race_game_replay */
int race_game_replay_export(const race_game *g, gt4_replay_file *r, int kind);
/* 1 with the user-facing reason when phantoms make the replay format unable
   to carry this race; 0 when the race is replayable. */
int race_game_replay_refusal(const race_game *g, char *msg, size_t len);
/* The Time Trial's ghost kept for the session (its best lap, carried into
   the next start on the same course with the same car): whether there is
   one, it as a best-lap replay (lent), and a saved one taken in its place
   (0 when it was driven elsewhere or with another car) */
int race_game_has_ghost(const race_game *g);
int race_game_ghost_export(race_game *g, gt4_replay_file *r);
int race_game_ghost_import(race_game *g, const gt4_replay_file *r);
/* the saved replay's picture: wanted once the player has finished, given
   the drawn race frame (RGBA) */
int race_game_wants_thumbnail(const race_game *g);
void race_game_set_thumbnail(race_game *g, const uint8_t *rgba, int w, int h);
int race_game_replay_import(race_game *g, const gt4_replay_file *r);
/* Disc demonstrations use the same native pad playback as saved replays. */
int race_game_read_replay(race_game *g, const char *name, gt4_replay_file *r, char *msg,
                          size_t len);
/* NULL code selects the current examination's owned label. */
int race_game_license_demo(race_game *g, const char *code, char *msg, size_t len);
int race_game_demonstrating(const race_game *g);
int race_game_end_demo(race_game *g, char *msg, size_t len);
int race_game_restart(race_game *g, char *msg, size_t len);
/* Refresh the saved player setup before restarting a prepared GT event.
   Does not mutate a running simulation or the physics implementation. */
int race_game_setting(race_game *g, const uint8_t body[0x4b8]);
/* 0 loading, 1 ready, -1 failed (the race is dropped) */
int race_game_poll(race_game *g);
/* dt seconds of play: the controller read, the physics at 60 steps a
   second, the cars placed for drawing */
void race_game_update(race_game *g, double dt);
int race_game_draw(race_game *g);
void race_game_pregrid_update(race_game *g, double dt);
int race_game_draw_pregrid(race_game *g);
/* MenuRaceBase's end/restart fade, after drawing all menu pages. */
void race_game_draw_pregrid_overlay(race_game *g, menu *mn);
/* Retain the course behind the returned menu; starting again resets physics. */
void race_game_return_pregrid(race_game *g);
/* the race display over the drawn view (after the 3D scene) */
void race_game_draw_hud(race_game *g, double dt);
/* the speed's unit on the display: 0 km/h, 1 mph */
void race_game_set_unit(race_game *g, int unit);
/* Refresh presentation units after the shared Options page applies them. */
void race_game_apply_units(race_game *g, menu *options);
/* the power's unit on the replay's opening: the unit_power option's text */
void race_game_set_power_unit(race_game *g, const char *unit);
/* a key for the pause menu (Escape holds/continues, arrows and Enter in it) */
int race_game_pause_pointer(race_game *g,int enabled,float x,float y,int action);
int race_game_pause_touch(race_game *g, int phase, long long id, float x, float y);
int race_game_is_paused(const race_game *g);
void race_game_pause_back(race_game *g);
void race_game_key(race_game *g, int key);
/* 1 once the pause menu chose to leave the race */
int race_game_quit(const race_game *g);
void race_game_set_audio(race_game *g, int bgm, int enabled, int se);
/* User-requested PC inspection feature (P): F3 toggles an unclipped camera. */
void race_game_inspect_toggle(race_game *g);
/* P: manual PC filming, F9. Free/follow/body mount, target focus and lens.
   Camera state is presentation only; controller driving stays live. */
int race_game_cinematic(race_game *g);
void race_game_cinematic_toggle(race_game *g);
int race_game_cinematic_key(race_game *g, int key);
void race_game_cinematic_mouse(race_game *g, int dx, int dy, int wheel);
/* the race dropped (back to the menus) */
void race_game_stop(race_game *g);
/* Only its course and cars go; nothing may draw it again before race_game_stop. */
void race_game_drop_view(race_game *g);
int race_game_active(const race_game *g);
/* the GENERIC_CAR id of entry i of the race set up (0 the player's), 0
   when there is none */
unsigned race_game_car_id(const race_game *g, int i);
/* seconds since the player's car finished, -1 before */
double race_game_finished(const race_game *g);
/* 1 once the results let the race go (their movie's cb_raceexit) */
int race_game_over(const race_game *g);
/* The replay: the last race's commands for the player's car, one a
   step. can_replay: there is one; race_game_replay starts that race again
   (as race_game_start, loading) playing them back, through the TV
   cameras; replaying: this race is one. */
int race_game_can_replay(const race_game *g);
int race_game_replay(race_game *g, char *msg, size_t len);
int race_game_replaying(const race_game *g);
/* the replay's first mode from the options: replay_display_enable, replay_mode DIVE */
void race_game_set_replay_options(race_game *g, int display, int dive);
/* the driving options of the next race_game_start: the tyres (the
   Arcade's index, -1 the car's own), the gearbox and the aids */
void race_game_set_driving(race_game *g, int tire, int manual, int assist_asm, int assist_tcs);
int race_game_set_transmission(race_game *g, int manual);
/* The Arcade's QuickTune at Start (00111DC0): 1 when the built race must
   be rebuilt to take it. Cleared for a newly selected race (00111B50). */
int race_game_quick_tune(race_game *g, int tuned, int power, int weight, int front, int rear,
                         int gear, int transmission, int assist);
void race_game_quick_clear(race_game *g);
/* the player's gearbox range for the QuickTune (00111B50) */
int race_game_gear_range(const race_game *g, int *gear, int *lo, int *hi);
/* the laps of the next race_game_start (0: the default two) */
void race_game_set_laps(race_game *g, int laps);
/* Power & Speed: car 0 through (1), its test (the laps word: 1 400 m, 2
   1000 m, 0/3 top speed), best time (ms) and top speed (m/s) */
int race_game_machine_result(const race_game *g, int *test, uint32_t *time, float *speed);
/* Two local humans; NULL restores the ordinary single-player start. */
void race_game_set_split(race_game *g, const gt4_race_desc *options);
/* Owned garage selection for Arcade/Time Trial; NULL selects catalog. */
void race_game_set_arcade_owned(race_game *g, const uint8_t *body);
int race_game_split(const race_game *g);
int race_game_take_retry(race_game *g);
/* the next races are the Arcade's Time Trial (00112620) */
void race_game_set_time_trial(race_game *g, int on);
/* the next race's world mode (GT Mode Free Run 11, Practice 12; 0 the path's own) */
void race_game_set_world_mode(race_game *g, int mode);
/* B-Spec (the quick menu's Spectator): the player's car driven by its
   driver, the pad's orders (pace, overtake, pit) sent through the race's
   event block. Returns 1 when the built race must be rebuilt. */
int race_game_set_bspec(race_game *g, int on);
int race_game_bspec(const race_game *g);
void race_game_set_career(race_game *g,menu *career);
int race_game_commit_bspec(race_game *g,menu *career);
/* 003C12A8: race options +970, A/B-Spec takeover allowed at the box. */
void race_game_set_pit_mode_change(race_game *g, int allowed);
/* the player's best lap of the race just run (0x157529FF none) */
uint32_t race_game_best_lap(const race_game *g);
int race_game_player_wear(const race_game *g, uint8_t wear[32]);
int race_game_player_distances(const race_game *g, uint32_t *a, uint32_t *b);
/* the race's driving mode, world+0xCC8 (0 A-Spec, 1 B-Spec): 00114498 /
   00119D38 score A-Spec points only for 0 or 2 */
int race_game_driver_mode(const race_game *g);
int race_game_player_hud(const race_game *g, gt4_race_hud *hud);
int race_game_championship_grid(const race_game *g, gt4_race_desc *desc, uint8_t bodies[6][0x4b8]);
int race_game_finish_order(const race_game *g, uint8_t order[6]);
int race_game_quick_grid(const race_game *g, menu_quick_race *grid);
int race_game_quick_points(const race_game *g, menu_quick_race *grid, const int32_t points[6]);
int race_game_quick_results(const race_game *g, menu_quick_race *grid);
int race_game_event_position(const race_game *g);
/* The merged place order (official and phantom ids) for prize/points. */
int race_game_classification_order(const race_game *g, uint8_t *ids, int max);

struct race_view;
struct race_view *race_game_photo_view(race_game *);
/* Original replay Select edge; release/ordinary driving never enters PhotoPause. */
int race_game_photo_select(race_game *, int ps2key, int release);
void race_game_photo_pause(race_game *, int on);
int race_game_photo_ground(void *, const float[3]);
int race_game_photo_wall(void *, float, const float[3], const float[3], float[3], int *);
int race_game_photo_camera_data(race_game *, float size[4], float *distance);
#endif
