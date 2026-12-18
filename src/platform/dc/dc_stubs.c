/* Generated stand-ins for the PC platform layer (gen: genstubs.py):
   each does nothing until the Dreamcast version replaces it. */
#include <stddef.h>
#include <string.h>
#include "app_update.h"
#include "dev_overlay.h"
#include "launcher.h"
#include "moon_pref.h"
#include "movie.h"
#include "music_override.h"
#include "plat_sdl.h"
#include "platform/platform.h"
#include "race_view.h"
#include "render3d.h"
#include "showroom.h"
#include "video_gl.h"
#include "vulkan_device.h"
#include "wall_media.h"

void app_update_finish(void) {}
void app_update_start(int enabled) {}
int launcher_bootstrap(int *argc,char ***argv,launcher_startup *startup) { return 0; }
int launcher_capture_gallery(const char *disc,const char *folder) { return 0; }
void moon_debug_overlay_draw(void) {}
void moon_debug_overlay_init(void) {}
void moon_debug_overlay_set_race(float kmh, int assist_line, int speed_percent) {}
void moon_music_override_clear(void *user) {}
int moon_music_override_render(int context, int16_t *out, int frames, int gain, int paused) { return 0; }
void moon_music_override_set(moon_music_override callback, void *user) {}
int moon_music_override_title(int context, char *out, int capacity) { return 0; }
void moon_music_override_titles(moon_music_title callback) {}
int moon_vk_check_transfer(moon_vk_device *device, uint32_t pattern, uint32_t expected, char *error,
                           size_t capacity) { return 0; }
void moon_vk_close(moon_vk_device *device) {}
const char * moon_vk_name(const moon_vk_device *device) { return NULL; }
moon_vk_device * moon_vk_open(const char *loader, char *error, size_t capacity) { return NULL; }
void plat_audio_fade_music(float seconds) {}
int plat_audio_init(const plat_audio_desc *desc, plat_audio_cb cb, void *user) { return 0; }
int plat_audio_music_owned(void *user) { return 0; }
int plat_audio_play(const int16_t *pcm, size_t frames, int rate, int channels) { return 0; }
int plat_audio_play_handle(const int16_t *pcm, size_t frames, int rate, int channels) { return 0; }
void plat_audio_release_music(void *user) {}
int plat_audio_set_music(plat_audio_cb cb, void *user) { return 0; }
void plat_audio_shutdown(void) {}
void plat_audio_stop(int handle) {}
int plat_dialog(const char *title, const char *message, int confirm) { return 0; }
int plat_display_size(int *width, int *height) { return 0; }
void plat_draw_band(const float (*pts)[2], int n, float w0, float w1, const uint8_t rgba[4]) {}
void plat_draw_glyph(const plat_texture *t, float x, float y, float w, float h, float baseline,
                     float shear, float u0, float v0, float u1, float v1, const uint8_t color[4]) {}
void plat_draw_quad(const plat_texture *t, float x, float y, float w, float h, float u0, float v0,
                    float u1, float v1, const uint8_t color[4]) {}
void plat_draw_quad4(const plat_texture *t, float x, float y, float w, float h, float u0, float v0,
                     float u1, float v1, const uint8_t colors[4][4]) {}
void plat_draw_quad_blend(const plat_texture *t, float x, float y, float w, float h, float u0,
                          float v0, float u1, float v1, const uint8_t color[4], float factor) {}
void plat_draw_rotated(const plat_texture *t, float x, float y, float w, float h, float cx,
                       float cy, float degrees, const uint8_t color[4]) {}
void plat_draw_rotated_uv(const plat_texture *t, float x, float y, float w, float h, float cx,
                          float cy, float degrees, float u0, float v0, float u1, float v1,
                          const uint8_t color[4]) {}
void plat_draw_solid_quad(const float xy[4][2], const uint8_t color[4]) {}
const char * plat_error(void) { return NULL; }
void plat_inject_key(int keycode) {}
void plat_inject_pointer(int x, int y, int click) {}
int plat_input_init(void) { return 0; }
int plat_input_is_wheel(int index) { return 0; }
int plat_input_poll(int index, plat_pad_state *out) { return 0; }
void plat_input_rumble(int port, float low, float high, int ms) {}
void plat_input_set_ffb(int index, float torque) {}
int plat_key_held(int key) { return 0; }
int plat_key_mods(void) { return 0; }
const uint8_t * plat_key_state(void) { return NULL; }
void plat_mouse_delta(int *dx, int *dy) {}
void plat_mouse_relative(int on) {}
int plat_mouse_relative_on(void) { return 0; }
int plat_mouse_state(int *x, int *y) { return 0; }
int plat_pad_button(int port, int button) { return 0; }
int plat_pad_id(int port) { return 0; }
int plat_poll_key(plat_key_event *ev) { return 0; }
void plat_pump_events(void) {}
int plat_quit_pending(void) { return 0; }
void plat_sdl_confine_mouse(int enabled) {}
void plat_sdl_dialog_answer(int answer) {}
int plat_sdl_get_dialog_answer(void) { return 0; }
unsigned plat_sdl_menu_buttons(void) { return 0; }
unsigned plat_sdl_menu_directions(int desktop_keys) { return 0; }
int plat_sdl_music_fading(void) { return 0; }
unsigned char * plat_sdl_read_pixels(int *width, int *height) { return NULL; }
unsigned char * plat_sdl_read_view(int *width, int *height) { return NULL; }
void plat_set_clip(float x, float y, float w, float h) {}
int plat_should_quit(void) { return 0; }
void plat_show_cursor(int shown) {}
void plat_sleep_ms(uint32_t ms) {}
void plat_text_input(int on) {}
plat_texture * plat_texture_create(int width, int height, const uint8_t *rgba) { return NULL; }
void plat_texture_destroy(plat_texture *t) {}
void plat_texture_update(plat_texture *t, const uint8_t *rgba) {}
uint64_t plat_time_ns(void) { return 0; }
void plat_video_begin_frame(void) {}
void plat_video_end_frame(void) {}
int plat_video_init(const plat_video_desc *desc) { return 0; }
void plat_video_set_icon(const uint8_t *rgba, int width, int height) {}
void plat_video_set_next_frame_covered(int covered) {}
void plat_video_set_view(float width, float height) {}
void plat_video_shutdown(void) {}
void plat_video_view_rect(int *w, int *h, int *x, int *y) {}
int16_t * plat_wav_load(const char *path, int rate, size_t *frames) { return NULL; }
int plat_window_focused(void) { return 0; }
int plat_window_fullscreen(void) { return 0; }
void plat_window_resize(int width, int height) {}
int plat_window_set_fullscreen(int fullscreen) { return 0; }
int plat_window_size(int *width, int *height) { return 0; }
void r3d_begin_ui_environment(float x, float y, float w, float h, const tex1_image *environment) {}
void r3d_car_lamps(int enabled) {}
void r3d_car_shadows(int enabled) {}
void r3d_daylight_options(int enabled, int hour, int cycle) {}
void r3d_draw(r3d_mesh *mesh, const r3d_view *view) {}
void r3d_draw_lit(r3d_mesh *mesh, const r3d_view *view, const r3d_lights *lights) {}
void r3d_draw_ui(r3d_mesh *mesh, const r3d_view *view, const r3d_ui_light *light) {}
void r3d_end(void) {}
r3d_stats r3d_frame_stats(void) { r3d_stats z; memset(&z, 0, sizeof z); return z; }
void r3d_material_shading(int enabled) {}
r3d_mesh * r3d_mesh_create(const gt4_model *m) { return NULL; }
r3d_mesh * r3d_mesh_create_shared(const gt4_model *m, const r3d_mesh *textures) { return NULL; }
void r3d_mesh_destroy(r3d_mesh *mesh) {}
int r3d_mesh_update_positions(r3d_mesh *mesh, const float (*positions)[3], unsigned vertices,
                              float alpha) { return 0; }
void r3d_modern_lighting(int enabled) {}
void r3d_night_sky(int enabled) {}
void r3d_reflection_quality(int mode) {}
void r3d_scene_options(int spatial, int resident_reflections) {}
void r3d_shadow_filter(int fast) {}
void r3d_shadow_map_quality(int mode) {}
void r3d_texture_filtering(int mode) {}
void r3d_texture_smoothing(int enabled) {}
void race_view_add_breadcrumb(race_view *v, const float pos[3]) {}
const gt4_assist_line * race_view_assist_line(const race_view *v) { return NULL; }
void race_view_camera(race_view *v, float orbit, float zoom) {}
float race_view_camera_far(const race_view *) { return 0; }
int race_view_camera_point(const race_view *v, int i, float out[8]) { return 0; }
int race_view_camera_point_entry(const race_view *v, int entry, int point, float out[8]) { return 0; }
const gt4_driver_car * race_view_car_geometry(const race_view *v, int entry) { return NULL; }
int race_view_car_visible(const race_view *v) { return 0; }
void race_view_clear(race_view *v) {}
void race_view_close(race_view *v) {}
const gt4_course * race_view_course(const race_view *v) { return NULL; }
void race_view_daylight_time(race_view *v, double seconds) {}
int race_view_draw(race_view *v) { return 0; }
void race_view_draw_icon(race_view *v, int i, float x, float y, float w, float h) {}
void race_view_draw_icon_front(race_view *v, int i, float x, float y, float w, float h) {}
void race_view_draw_icon_front_alpha(race_view *v, int i, float x, float y, float w, float h, float opacity) {}
int race_view_draw_license_menu(race_view *v) { return 0; }
int race_view_draw_mirror(race_view *, int entry, float x, float y, float w, float h) { return 0; }
int race_view_draw_photo(race_view *v, float x, float y, float w, float h) { return 0; }
int race_view_draw_photo_map(race_view *v, const gt4_photo_mode *p, float x, float y, float w,
                             float h) { return 0; }
int race_view_draw_player(race_view *v, int entry, int show, float y, float h) { return 0; }
int race_view_draw_pregrid(race_view *v) { return 0; }
unsigned race_view_exhaust_count(const race_view *v, int entry) { return 0; }
gt4_course_gadgets * race_view_gadgets(race_view *v, int section) { return NULL; }
int race_view_get_camera(const race_view *v, float eye[3], float rows[9], float projection[3]) { return 0; }
race_view * race_view_open(const char *disc) { return NULL; }
int race_view_phantom_draws(void) { return 0; }
void race_view_photo_begin(race_view *) {}
void race_view_photo_end(race_view *) {}
int race_view_photo_environment(race_view *, const uint8_t *, size_t) { return 0; }
void race_view_photo_jitter(race_view *, const float jitter[2]) {}
int race_view_photo_pose(const race_view *, float pos[3], float rot[9]) { return 0; }
void race_view_photo_record(race_view *) {}
void race_view_photo_sample(race_view *, float time, float eye[3], float rows[9]) {}
int race_view_poll(race_view *v, int cancel) { return 0; }
int race_view_request(race_view *v, const char *course, const char *car, int color) { return 0; }
int race_view_request_film(race_view *v, const char *course, const char *car, int color) { return 0; }
int race_view_request_photo(race_view *v, const char *course, const char *car, int color) { return 0; }
void race_view_set_afterfire(race_view *v, unsigned entry, const float flames[4][3], int on) {}
int race_view_set_assist_line(race_view *v, const char *course, int on, float speed_kmh) { return 0; }
void race_view_set_assist_source(race_view *v, uint32_t lines, int index) {}
int race_view_set_best_line(race_view *v, const char *code, int on) { return 0; }
void race_view_set_brake_heat(race_view *v, unsigned entry, const float heat[4]) {}
void race_view_set_breadcrumb(race_view *v, int on) {}
void race_view_set_camera(race_view *v, const float eye[3], const float rows[9], float sx, float sy,
                          float near_clip) {}
void race_view_set_camera_far(race_view *, float far_clip) {}
void race_view_set_crumb_from_pose(race_view *v, int on) {}
void race_view_set_driver_grasp(race_view *v, unsigned entry, const float grasp[2]) {}
int race_view_set_driver_snapshot(race_view *v, unsigned entry, const gt4_driver_skeleton *s) { return 0; }
int race_view_set_film_body(race_view *, unsigned entry, const char *body) { return 0; }
int race_view_set_film_gadgets(race_view *, const uint8_t *, size_t) { return 0; }
int race_view_set_film_parts(race_view *v, unsigned entry, const char *wheel, const char *wing) { return 0; }
int race_view_set_film_tires(race_view *v, unsigned entry, const float tires[4][3]) { return 0; }
void race_view_set_ghost(race_view *v, int i, float alpha) {}
void race_view_set_grade(race_view *v, const float grade[6]) {}
void race_view_set_leaves(race_view *v, const struct race_leaves *l) {}
void race_view_set_opponent(race_view *v, int i, const float pos[3], const float rot[9],
                            const float wheels[4][3]) {}
void race_view_set_opponent_wheel_spin(race_view *v, int i, float degrees) {}
int race_view_set_opponents(race_view *v, const char *const *cars, const int *colors, int n) { return 0; }
void race_view_set_parts(race_view *v, const char *wheel, const char *wing) {}
void race_view_set_pit_crew(race_view *v, unsigned entry, const struct gt4_pit_crew_tag *crew) {}
void race_view_set_pose(race_view *v, const float pos[3], const float rot[9]) {}
void race_view_set_shadow(race_view *v, int entry, const float pos[3], const float rot[9],
                          float sun, float level) {}
void race_view_set_smoke(race_view *v, const struct race_smoke *s) {}
void race_view_set_strike(race_view *v, int on, double age, unsigned serial) {}
void race_view_set_wheel_motion(race_view *v, unsigned entry, const float current[4],
                                const float previous[4], float interpolation) {}
void race_view_set_wheel_snapshot(race_view *, unsigned entry, const float wheels[4][8]) {}
void race_view_set_wheels(race_view *v, const float wheels[4][3]) {}
void race_view_show_car(race_view *v, int on) {}
int race_view_step_driver(race_view *v, unsigned entry, const int transmission[4],
                          const gt4_driver_animation_input *input) { return 0; }
int race_view_world_to_screen(const race_view *v, const float p[3], float *x, float *y,
                              float *depth) { return 0; }
void sdl_movie_audio(sdl_movie *m, int enabled) {}
void sdl_movie_close(sdl_movie *m) {}
int sdl_movie_draw(sdl_movie *m, float x, float y, float w, float h, float opacity) { return 0; }
int sdl_movie_finished(sdl_movie *m) { return 0; }
uint64_t sdl_movie_frame_count(const sdl_movie *m) { return 0; }
uint8_t * sdl_movie_ipic_archive_decode(const gt4_ipic *archive) { return NULL; }
sdl_movie * sdl_movie_open(const uint8_t *data, size_t size, int interlace, int repeat,
                          int audio_track) { return NULL; }
int sdl_movie_ready(sdl_movie *m) { return 0; }
void sdl_movie_release_texture(sdl_movie *m) {}
const char * showroom_caption(showroom *s) { return NULL; }
void showroom_close(showroom *s) {}
void showroom_color(showroom *s, int delta) {}
int showroom_color_index(showroom *s) { return 0; }
int showroom_draw(showroom *s, const char *code, float dt) { return 0; }
int showroom_draw_face(showroom *s, const char *code, float dt, const showroom_face *face) { return 0; }
void showroom_hide(showroom *s) {}
showroom * showroom_open(const char *disc) { return NULL; }
showroom * showroom_open_studio(const char *disc) { return NULL; }
int showroom_prepare(showroom *s, const char *code) { return 0; }
void showroom_service_channels(showroom_face *face, const struct gt4_mot1 *motion, float time) {}
void showroom_set_color(showroom *s, int index) {}
void showroom_set_selection(showroom *s, const char *code, int index) {}
void showroom_set_wheel(showroom *s, const char *wheel) {}
void showroom_set_wing(showroom *s, const char *wing) {}
void video_ambient_occlusion(int enabled) {}
void video_begin_scene(void) {}
uint64_t video_bench_finish_ns(void) { return 0; }
void video_bench_reset(void) {}
plat_texture * video_capture_frame(plat_texture *t) { return NULL; }
void video_end_scene(void) {}
int video_export_fixed_step(void) { return 0; }
int video_fill_window(void) { return 0; }
void video_flush2d(void) {}
uint64_t video_frame_present_ns(void) { return 0; }
uint64_t video_frame_wait_ns(void) { return 0; }
int video_fsr_available(void) { return 0; }
plat_texture * video_grab(plat_texture *t, float x, float y, float w, float h) { return NULL; }
void video_hdr_options(int enabled, int rays) {}
void video_license_image(const plat_texture *t, float x, float y, float w, float h,
                         const uint8_t lut[256][3], const uint8_t mix[3][3]) {}
void video_performance_options(int low_latency, int fps_limit) {}
void video_profile_bucket(int bucket, uint64_t ns) {}
float video_projection_x(void) { return 0; }
void video_scene_quality(int antialiasing, int render_scale) {}
void video_set_aspect(int widescreen) {}
void video_set_bench_finish(int on) {}
void video_set_fill_window(int enabled) {}
void video_set_menu_pacing(int enabled) {}
void video_set_menu_projection(int enabled) {}
void video_set_scene_scale(int percent) {}
void video_set_speed_lab(int on) {}
void video_set_speed_level(float level) {}
void video_set_speed_post(int blur, int amount, int vignette) {}
int video_set_upscale(int mode) { return 0; }
void video_ui_panel(float y, float h) {}
void video_ui_quality(int filter, float text_sharpness) {}
int video_ui_to_window(float u, float v, int *x, int *y) { return 0; }
float video_view_height(void) { return 0; }
void video_viewport(float x, float y, float w, float h, int *vx, int *vy, int *vw, int *vh) {}
int video_window_to_ui(int x, int y, float *u, float *v) { return 0; }
void wall_media_audio_clock(bapple_audio_start_fn start, bapple_audio_clock_fn clock,
                          bapple_audio_ended_fn ended, void *user, double start_offset) {}
void wall_media_audio_clock_off(void) {}
int wall_media_content_available(void) { return 0; }
int wall_media_easter_escaped(void) { return 0; }
int wall_media_easter_play(const char *disc, const char *pack_path) { return 0; }
int wall_media_run(const char *disc, int cols, int rows, const char *code, const char *pattern,
                 const char *pack_path, int freeze_frame, double gap, int stretch_fit, int tiles_on,
                 double cell_scale, const char *shot, double shot_delay, int exit_on_escape) { return 0; }
void wall_media_set_capture(bapple_capture_fn fn) {}
void wall_media_set_hint_hook(bapple_hint_fn fn, void *user) {}
