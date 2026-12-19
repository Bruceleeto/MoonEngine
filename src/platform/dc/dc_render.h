/* The Dreamcast renderer: a converted course (dcm.h) drawn through the KOS
   pvr API. */
#ifndef MOON_DC_RENDER_H
#define MOON_DC_RENDER_H

#include "course.h"
#include "render3d.h"

typedef struct dc_course dc_course;

/* A camera: eye position, right/up/forward axes (world space, y up), focal
   length in pixels of the 640x480 screen. */
typedef struct {
    float eye[3], r[3], u[3], f[3];
    float focal, focal_y;
} dc_cam;

typedef struct {
    unsigned groups, strips, verts, dropped, tex_kb, tex_missing;
} dc_stats;

/* pvr_init with the renderer's lists and vertex buffer; 0 on success. */
int dc_render_init(void);
/* A converted file: a course (pc/dc/crs/<course>.dcm) or a car
   (pc/dc/car/<label>.dcm); textures go to VRAM while there is room, so
   load what matters most first. NULL on failure. */
dc_course *dc_course_load(const char *path);
/* pc/dc/car/<label>.dcm of a time zone in one of its paints (<label>.pnt),
   the number wrapped to how many there are; dc_car_colour: which it has */
dc_course *dc_car_load(const char *disc, const char *label, int zone, int colour);
int dc_car_colour(const dc_course *car);
/* A wheel and a wing on it (pc/dc/wheel, pc/dc/wing/<label>.dcm); NULL, "", w000
   and p000: the car's own. */
void dc_car_fit(dc_course *car, const char *disc, const char *wheel, const char *wing);
extern char dc_fit_test[2][32]; /* a test script's, for cars that have none */
/* a course file's time of day: 0 day, else its cars are <label>_z<n>.dcm */
int dc_course_time_zone(const char *path);
void dc_course_free(dc_course *c);
/* One frame: begin, the course (sky, far set, world), models, end. A
   model is a converted car (its world set), placed by gt4_race_run_pose's
   pos and rot (row-major, world = rot * model + pos), lit by the course's
   lights over ground of this sun and level (gt4_race_run_shadow); wheels
   are the pose's too, brake lights the brake lamps. */
void dc_render_begin(const dc_cam *cam, dc_stats *stats);
void dc_render_course(const dc_course *c);
void dc_render_model(const dc_course *model, const dc_course *crs, const float pos[3],
                     const float rot[9], const float wheels[4][3], int brake, float sun,
                     float level);
/* its shadow: gt4_race_run_shadow's pos, rot, sun and level */
void dc_render_shadow(const dc_course *model, const dc_course *crs, const float pos[3],
                      const float rot[9], float sun, float level);
void dc_render_end(void);
/* dc_render_end inside a frame of dc_video.c's: the opaque and cut-out lists
   drawn and closed, the translucent one left open for the 2D over it. */
void dc_render_lists(void);
void dc_video_begin_scene(void); /* dc_video.c: pvr_scene_begin, once a frame */
/* The tyres' smoke and spray, over everything else of the scene. */
struct race_smoke;
void dc_render_smoke(const dc_course *c, const struct race_smoke *s);
/* The menus' cars, over and under 2D: dc_render_viewport after begin puts the
   lens on x, y (the car's place on the screen); the showroom's room, drawn
   at this brightness over what is there; a car under its own lights
   reflecting the rooms' maps by weight, with its floor shadows (way: where
   the light goes, cast 0 none). dc_video_scene then draws it all into the
   open translucent list, in order with the quads before and after it. */
void dc_render_viewport(float x, float y);
void dc_render_room(const dc_course *room, float bright, float opacity);
void dc_render_show_car(const dc_course *model, const r3d_lights *lit, const float pos[3],
                        const float rot[9], dc_course *const rooms[4], const float weight[4],
                        const float way[3], float cast, float contact);
void dc_render_translucent(void);
/* textures put into VRAM while drawing, their bytes, and those that found no room */
extern unsigned dc_tex_swaps, dc_tex_bytes, dc_tex_fails, dc_tex_packs;
int dc_render_evict(void); /* frees the VRAM of a course texture out of view; 0: none */
void dc_video_scene(void); /* dc_video.c */
/* vertices and headers sent since it was last set to 0 */
extern unsigned dc_render_sent;
/* The course file's other blocks (runway, Env0, camera banks), or NULL. */
const gt4_course *dc_course_road(const dc_course *c);
/* How many of its textures did not fit in VRAM. */
int dc_course_missing(const dc_course *c);
/* dc_game_cam with the game's own lens: x and y scales at unit depth. */
void dc_lens_cam(const float eye[3], const float rows[9], float sx, float sy, dc_cam *cam);
/* dc_video.c: frees the VRAM of the 2D texture longest not drawn that can be
   loaded again; 0 when none is left. */
int dc_video_evict(void) __attribute__((weak));
/* dc_video.c: the frame's lists for a 3D scene, 0 when 2D was drawn already. */
int dc_video_take_lists(void);
/* A car's camera point (its model's, for gt4_race_run_camera); 0 if none. */
int dc_course_cam_point(const dc_course *c, int view, float point[8]);
/* The game's race camera: gt4_race_run_camera's eye and rows (right, up,
   back), with the lens the PC gives the chase view. */
void dc_game_cam(const float eye[3], const float rows[9], dc_cam *cam);
/* The PC race view's fallback camera, for a car without camera points
   (gt4_race_run_pose's pos and rot). */
void dc_chase_cam(const float pos[3], const float rot[9], dc_cam *cam);

#endif
