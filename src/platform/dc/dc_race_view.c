/*
 * The race view (race_view.h) on the Dreamcast: the course and cars that
 * make assets converted (pc/dc/crs/<course>.dcm, pc/dc/car/<label>.dcm)
 * drawn by dc_render.c, placed and seen from where the game says. The race
 * itself, its cameras and its HUD are the game's own (src/app/race_game.c).
 *
 * Not drawn yet: the driver, smoke, leaves, the pit crew, best and assist
 * lines, mirrors, split screen, Photo Travel, car icons; a car has its
 * first colour and its own wheels; a ghost car is left out.
 */
#include "race_view.h"
#include "dc_render.h"
#include "platform/switch_profile.h"
#include "dc_shapes.h"
#include "race_limits.h"
#include "video_gl.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ENTRIES = 12 }; /* the official six, and room for custom fields */

typedef struct {
    char label[48], wheel[32], wing[32];
    dc_course *model;
    int colour;
    int shared; /* the model belongs to an earlier entry */
    int on, wheels_on, shadow_on, brake;
    float pos[3], rot[9], wheels[4][3], ghost;
    float shadow_pos[3], shadow_rot[9], sun, level;
} entry;

struct race_view {
    char disc[256], course_name[84];
    dc_course *course;
    entry car[ENTRIES]; /* 0 the player's */
    int cars, next_cars;
    char next_label[ENTRIES][48];
    int next_colour[ENTRIES];
    char next_wheel[ENTRIES][32], next_wing[ENTRIES][32];
    int step; /* the next thing race_view_poll loads, -1 nothing */
    int zone;
    int cam_on, hide_car;
    float eye[3], rows[9], sx, sy, near_clip, far_clip;
    double seconds;
    const struct race_smoke *smoke;
};

void race_view_set_smoke(race_view *v, const struct race_smoke *s)
{
    if (v)
        v->smoke = s;
}

static int last_draws;

race_view *race_view_open(const char *disc)
{
    race_view *v = calloc(1, sizeof *v);
    if (v) {
        snprintf(v->disc, sizeof v->disc, "%s", disc ? disc : "/pc");
        v->step = -1;
        v->next_cars = 1;
    }
    return v;
}

void race_view_clear(race_view *v)
{
    if (!v)
        return;
    for (int i = 0; i < ENTRIES; i++)
        if (!v->car[i].shared)
            dc_course_free(v->car[i].model);
    memset(v->car, 0, sizeof v->car);
    dc_course_free(v->course);
    v->course = NULL;
    v->cars = 0;
    v->step = -1;
}

void race_view_close(race_view *v)
{
    race_view_clear(v);
    free(v);
}

/* ---- loading: one file a poll, so the loading screen keeps moving --------- */

static void course_path(const race_view *v, char *path, size_t n)
{
    snprintf(path, n, "%s/dc/crs/%s.dcm", v->disc, v->course_name);
}

int race_view_set_opponents(race_view *v, const char *const *cars, const int *colors, int n)
{
    if (!v || v->step >= 0 || n < 0)
        return 0;
    if (n > ENTRIES - 1)
        n = ENTRIES - 1;
    for (int i = 0; i < n; i++) {
        snprintf(v->next_label[i + 1], sizeof v->next_label[0], "%s", cars[i] ? cars[i] : "");
        v->next_colour[i + 1] = colors ? colors[i] : 0;
    }
    v->next_cars = n + 1;
    return 1;
}

int race_view_set_film_parts(race_view *v, unsigned entry, const char *wheel, const char *wing)
{
    if (!v || v->step >= 0 || entry >= ENTRIES || !wheel || !wing || strlen(wheel) >= 32 ||
        strlen(wing) >= 32 || strchr(wheel, '/') || strchr(wing, '/'))
        return 0;
    strcpy(v->next_wheel[entry], wheel);
    strcpy(v->next_wing[entry], wing);
    return 1;
}

int race_view_request(race_view *v, const char *course, const char *car, int color)
{
    if (!v || v->step >= 0 || !course || !*course || strlen(course) >= sizeof v->course_name ||
        strchr(course, '/') || strchr(course, '\\'))
        return 0;
    race_view_clear(v);
    strcpy(v->course_name, course);
    snprintf(v->next_label[0], sizeof v->next_label[0], "%s", car ? car : "");
    v->next_colour[0] = color;
    char path[400];
    course_path(v, path, sizeof path);
    FILE *f = fopen(path, "rb");
    if (!f) {
        printf("race view: no %s (make assets DC_COURSES=%s)\n", path, course);
        return 0;
    }
    fclose(f);
    v->zone = dc_course_time_zone(path);
    v->step = 0;
    return 1;
}

static void load_car(race_view *v, int i)
{
    entry *e = &v->car[i];
    e->colour = v->next_colour[i];
    snprintf(e->label, sizeof e->label, "%s", v->next_label[i]);
    if (!*e->label)
        return;
    strcpy(e->wheel, v->next_wheel[i]);
    strcpy(e->wing, v->next_wing[i]);
    for (int k = 0; k < i; k++)
        if (!strcmp(v->car[k].label, e->label) && v->car[k].colour == e->colour && v->car[k].model &&
            !strcmp(v->car[k].wheel, e->wheel) && !strcmp(v->car[k].wing, e->wing)) {
            e->model = v->car[k].model;
            e->shared = 1;
            return;
        }
    if (!(e->model = dc_car_load(v->disc, e->label, v->zone, e->colour)))
        printf("race view: no car model of %s: it is not drawn\n", e->label);
    else
        printf("race view: %s in colour %d\n", e->label, dc_car_colour(e->model));
    dc_car_fit(e->model, v->disc, e->wheel, e->wing);
}

int race_view_poll(race_view *v, int cancel)
{
    if (!v || v->step < 0)
        return -1;
    if (cancel) {
        race_view_clear(v);
        return 1;
    }
    if (v->step < v->next_cars) { /* the cars first: their textures matter most */
        load_car(v, v->step++);
        return 0;
    }
    char path[400];
    course_path(v, path, sizeof path);
    v->course = dc_course_load(path);
    v->cars = v->next_cars;
    v->step = -1;
    if (!v->course) {
        printf("race view: cannot load %s\n", path);
        race_view_clear(v);
        return -1;
    }
    int missing = dc_course_missing(v->course);
    for (int i = 0; i < v->cars; i++)
        missing += v->car[i].shared ? 0 : dc_course_missing(v->car[i].model);
    printf("race view: %s and %d cars loaded, %d textures not in VRAM\n", v->course_name, v->cars,
           missing);
    return 1;
}

/* ---- what the game sets --------------------------------------------------- */

static entry *at(const race_view *v, int i)
{
    return v && i >= 0 && i < ENTRIES ? (entry *)&v->car[i] : NULL;
}

static void place_entry(entry *e, const float pos[3], const float rot[9])
{
    if (!e)
        return;
    e->on = pos != NULL;
    if (pos) {
        memcpy(e->pos, pos, sizeof e->pos);
        memcpy(e->rot, rot, sizeof e->rot);
    }
}

static void turn_wheels(entry *e, const float wheels[4][3])
{
    if (!e)
        return;
    e->wheels_on = wheels != NULL;
    if (wheels)
        memcpy(e->wheels, wheels, sizeof e->wheels);
}

void race_view_set_pose(race_view *v, const float pos[3], const float rot[9])
{
    place_entry(at(v, 0), pos, rot);
}
void race_view_set_wheels(race_view *v, const float wheels[4][3])
{
    turn_wheels(at(v, 0), wheels);
}
void race_view_set_opponent(race_view *v, int i, const float pos[3], const float rot[9],
                            const float wheels[4][3])
{
    if (i < 0)
        return;
    place_entry(at(v, i + 1), pos, rot);
    turn_wheels(at(v, i + 1), wheels);
}
void race_view_set_ghost(race_view *v, int i, float alpha)
{
    entry *e = i < 0 ? NULL : at(v, i + 1);
    if (e)
        e->ghost = alpha;
}
void race_view_set_shadow(race_view *v, int i, const float pos[3], const float rot[9], float sun,
                          float level)
{
    entry *e = at(v, i);
    if (!e)
        return;
    e->shadow_on = pos != NULL;
    if (pos) {
        memcpy(e->shadow_pos, pos, sizeof e->shadow_pos);
        memcpy(e->shadow_rot, rot, sizeof e->shadow_rot);
        e->sun = sun;
        e->level = level;
    }
}

/* Only the brake lamps of it: no driver is drawn. */
int race_view_step_driver(race_view *v, unsigned i, const int transmission[4],
                          const gt4_driver_animation_input *input)
{
    entry *e = at(v, (int)i);
    (void)transmission;
    if (!e || !input)
        return 0;
    e->brake = input->brake > 0;
    return 1;
}
int race_view_brake_lamp(const race_view *v, unsigned i)
{
    const entry *e = at(v, (int)i);
    return e && e->brake;
}

void race_view_show_car(race_view *v, int on)
{
    if (v)
        v->hide_car = !on;
}
int race_view_car_visible(const race_view *v)
{
    return v && !v->hide_car;
}
void race_view_daylight_time(race_view *v, double seconds)
{
    if (v)
        v->seconds = seconds;
}
double race_view_daylight_seconds(const race_view *v)
{
    return v ? v->seconds : 0;
}

void race_view_set_camera(race_view *v, const float eye[3], const float rows[9], float sx, float sy,
                          float near_clip)
{
    if (!v)
        return;
    v->cam_on = eye != NULL;
    if (eye) {
        memcpy(v->eye, eye, sizeof v->eye);
        memcpy(v->rows, rows, sizeof v->rows);
        v->sx = sx;
        v->sy = sy;
        v->near_clip = near_clip;
        v->far_clip = 20000;
    }
}
int race_view_get_camera(const race_view *v, float eye[3], float rows[9], float projection[3])
{
    if (!v || !v->cam_on)
        return 0;
    memcpy(eye, v->eye, sizeof v->eye);
    memcpy(rows, v->rows, sizeof v->rows);
    projection[0] = v->sx;
    projection[1] = v->sy;
    projection[2] = v->near_clip;
    return 1;
}
void race_view_set_camera_far(race_view *v, float far_clip)
{
    if (v && isfinite(far_clip) && far_clip > v->near_clip)
        v->far_clip = far_clip;
}
float race_view_camera_far(const race_view *v)
{
    return v && v->far_clip > v->near_clip ? v->far_clip : 20000;
}
int race_view_camera_point_entry(const race_view *v, int i, int point, float out[8])
{
    const entry *e = at(v, i);
    return e && dc_course_cam_point(e->model, point, out);
}
int race_view_camera_point(const race_view *v, int i, float out[8])
{
    return race_view_camera_point_entry(v, 0, i, out);
}

/* race_view.c's: in the display's 640x448 units */
int race_view_world_to_screen(const race_view *v, const float p[3], float *x, float *y, float *depth)
{
    if (!v || !v->cam_on || !p || !x || !y)
        return 0;
    float d[3] = {p[0] - v->eye[0], p[1] - v->eye[1], p[2] - v->eye[2]}, c[3];
    for (int k = 0; k < 3; k++)
        c[k] = d[0] * v->rows[k * 3] + d[1] * v->rows[k * 3 + 1] + d[2] * v->rows[k * 3 + 2];
    float z = -c[2];
    if (!(z > .5f) || !isfinite(z))
        return 0;
    *x = 320.f + c[0] * v->sx * (448.f * 4.f / 3.f) / 2.f * video_projection_x() / z;
    *y = 224.f - c[1] * v->sy / z * 224.f;
    if (depth)
        *depth = z;
    return 1;
}

const gt4_course *race_view_course(const race_view *v)
{
    return v ? dc_course_road(v->course) : NULL;
}
int race_view_car_count(void)
{
    return last_draws;
}
int race_view_car_draws(void)
{
    return last_draws;
}

/* ---- drawing -------------------------------------------------------------- */

#ifdef MOON_DCSIM
/* DCSIM_TOUR=<metres a frame>: the camera goes once round the driving line and
   the program ends with what the lap took. */
static int tour(const gt4_course *road, dc_cam *cam, float step)
{
    static int at;
    static float along;
    static const float ahead = 12;
    float p[2][3];
    for (int k = 0; k < 2; k++) {
        float left = along + (k ? ahead : 0);
        int i = at;
        for (;; i++) {
            float a[3], b[3], d = 0;
            if (i + 1 >= road->path_count)
                return 0;
            memcpy(a, road->data + road->path + (size_t)i * 16, 12);
            memcpy(b, road->data + road->path + (size_t)(i + 1) * 16, 12);
            for (int j = 0; j < 3; j++)
                d += (b[j] - a[j]) * (b[j] - a[j]);
            d = sqrtf(d);
            if (left < d) {
                for (int j = 0; j < 3; j++)
                    p[k][j] = a[j] + (b[j] - a[j]) * left / d;
                break;
            }
            left -= d;
            if (!k) {
                at = i + 1;
                along = left;
            }
        }
    }
    along += step;
    float f[3] = {p[1][0] - p[0][0], 0, p[1][2] - p[0][2]}, n = sqrtf(f[0] * f[0] + f[2] * f[2]);
    if (n < .01f)
        return 1;
    /* the chase view's height and lens, level */
    memset(cam, 0, sizeof *cam);
    cam->eye[0] = p[0][0], cam->eye[1] = p[0][1] + 1.6f, cam->eye[2] = p[0][2];
    cam->f[0] = f[0] / n, cam->f[2] = f[2] / n;
    cam->u[1] = 1;
    cam->r[0] = -cam->f[2], cam->r[2] = cam->f[0];
    cam->focal = cam->focal_y = 520;
    return 1;
}
#endif

static int draw_scene_in(race_view *v, int cars);
static int draw_scene(race_view *v, int cars)
{
    if (!v || !v->course)
        return 0;
    swp_push(SWP_VIEW);
    int drawn = draw_scene_in(v, cars);
    swp_pop();
    return drawn;
}

static int draw_scene_in(race_view *v, int cars)
{
    dc_cam cam;
    entry *me = &v->car[0];
    const gt4_course *road = dc_course_road(v->course);
    if (!me->on && road) { /* not placed: on the first grid spot */
        gt4_grid g = gt4_course_grid(road, 0);
        float cs = -cosf(g.heading), sn = -sinf(g.heading);
        const float rot[9] = {cs, 0, sn, 0, 1, 0, -sn, 0, cs};
        gt4_course_height(road, g.pos[0], g.pos[2], g.pos[1] + 5, &g.pos[1]);
        place_entry(me, g.pos, rot);
    }
    if (v->cam_on)
        dc_lens_cam(v->eye, v->rows, v->sx, v->sy, &cam);
    else if (me->on)
        dc_chase_cam(me->pos, me->rot, &cam);
    else
        return 0;
    if (!dc_video_take_lists()) {
        static int told;
        if (!told++)
            printf("race view: 2D was drawn before the scene, or two scenes: not drawn\n");
        return 0;
    }
    dc_stats stats;
#ifdef MOON_DCSIM
    static float step = -1;
    static unsigned frames, most, most_bytes, bad, verts, swaps;
    if (step < 0)
        step = getenv("DCSIM_TOUR") ? (float)atof(getenv("DCSIM_TOUR")) : 0;
    if (step > 0 && road && !tour(road, &cam, step)) {
        printf("SHAPES %s: room for %u KB, %u KB read, waited %u times (%u ms), %u lost\n", v->course_name,
               dc_shapes_stats.room_kb, dc_shapes_stats.kb_read, dc_shapes_stats.waits,
               dc_shapes_stats.wait_ms, dc_shapes_stats.lost);
        printf("TOUR %s: %u frames, %u textures swapped in, at most %u (%u KB) in a frame; "
               "%u frames short of a texture; gaps closed %u times; at most %u vertices\n",
               v->course_name, frames, swaps, most, most_bytes >> 10, bad, dc_tex_packs, verts);
        exit(0);
    }
    dc_tex_swaps = dc_tex_bytes = dc_tex_fails = 0;
    if (getenv("DCSIM_NO_CARS"))
        cars = 0;
#endif
    dc_render_begin(&cam, &stats);
    swp_push(SWP_TRACK_PICK);
    dc_render_course(v->course);
    swp_pop();
    last_draws = 0;
    for (int i = 0; cars && i < v->cars; i++) {
        static const float still[4][3];
        const entry *e = &v->car[i];
        if (!e->on || !e->model || (!i && v->hide_car) || e->ghost > 0)
            continue;
        if (e->shadow_on)
            dc_render_shadow(e->model, v->course, e->shadow_pos, e->shadow_rot, e->sun, e->level);
        dc_render_model(e->model, v->course, e->pos, e->rot, e->wheels_on ? e->wheels : still,
                        e->brake, e->shadow_on ? e->sun : 1, e->shadow_on ? e->level : 1);
        last_draws++;
    }
    if (cars)
        dc_render_smoke(v->course, v->smoke);
    swp_push(SWP_LISTS);
    dc_render_lists();
    swp_pop();
#ifdef MOON_DCSIM
    if (frames++ > 2) { /* the first ones fill it */
        swaps += dc_tex_swaps;
        most = dc_tex_swaps > most ? dc_tex_swaps : most;
        most_bytes = dc_tex_bytes > most_bytes ? dc_tex_bytes : most_bytes;
        bad += dc_tex_fails > 0;
        verts = stats.verts > verts ? stats.verts : verts;
    }
    if (getenv("DCSIM_PVR"))
        printf("RACE: %u textures swapped in, %u KB, %u left out\n", dc_tex_swaps, dc_tex_bytes >> 10,
               dc_tex_fails);
#endif
    return 1;
}

int race_view_draw(race_view *v)
{
    dc_video_page("race");
    return draw_scene(v, 1);
}
int race_view_draw_pregrid(race_view *v)
{
    return draw_scene(v, 0);
}
int race_view_draw_license_menu(race_view *v)
{
    return draw_scene(v, 1);
}
