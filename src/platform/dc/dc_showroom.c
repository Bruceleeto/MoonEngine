/*
 * The menus' 3D cars (showroom.h) on the Dreamcast: car select's showroom,
 * with its room, its moving lights and its turntable, and the cars inside
 * pages (CarFace). Models from make assets: pc/dc/car/<label>.dcm and
 * pc/dc/menu/studio<n>.dcm. How they move and are lit is showroom.c's.
 *
 * Not drawn yet: the floor's mirror image, the garage crew.
 */
#include "showroom.h"
#include "dc_render.h"
#include "mot1.h"
#include "platform/platform.h"
#include "vol.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct showroom {
    char disc[256];
    char code[96], loaded[96], placed[96]; /* asked for; in car; moved in */
    dc_course *car, *room[4];
    gt4_mot1 *light;
    int tried_room, has_camera, asked; /* asked: draws since code changed */
    int loaded_color; /* as asked; color becomes the paint's own number */
    int color, showing, restart_light;
    char wheel[32], wing[32]; /* fitted, "": its own */
    float light_time, spin, angle, fade, car_z;
    dc_cam cam; /* camera.mot's, for a 640x448 view */
};

/* several may be open (a split screen's two); they share the room */
static struct {
    dc_course *room[4];
    gt4_mot1 *light;
    int users;
} studio;

showroom *showroom_open(const char *disc)
{
    showroom *s = calloc(1, sizeof *s);
    if (s) {
        snprintf(s->disc, sizeof s->disc, "%s", disc ? disc : "/pc");
        s->restart_light = 1;
    }
    return s;
}
showroom *showroom_open_studio(const char *disc)
{
    return showroom_open(disc);
}

static void drop_room(showroom *s)
{
    if (s->tried_room && studio.users && !--studio.users) {
        for (int i = 0; i < 4; i++)
            dc_course_free(studio.room[i]);
        gt4_mot1_close(studio.light);
        memset(&studio, 0, sizeof studio);
    }
    memset(s->room, 0, sizeof s->room);
    s->light = NULL;
    s->tried_room = 0;
}

void showroom_close(showroom *s)
{
    if (!s)
        return;
    dc_course_free(s->car);
    drop_room(s);
    free(s);
}

void dc_showroom_release(showroom *s)
{
    if (!s)
        return;
    dc_course_free(s->car);
    s->car = NULL;
    s->loaded[0] = s->code[0] = s->placed[0] = 0;
    s->showing = 0;
    drop_room(s);
}

/* ---- loading -------------------------------------------------------------- */

static gt4_mot1 *motion(gt4_vol *v, const char *path)
{
    size_t n = 0;
    uint8_t *d = gt4_vol_read(v, path, &n);
    gt4_mot1 *m = d ? gt4_mot1_open(d, n) : NULL;
    free(d);
    return m;
}

static void cross(const float a[3], const float b[3], float out[3])
{
    out[0] = a[1] * b[2] - a[2] * b[1];
    out[1] = a[2] * b[0] - a[0] * b[2];
    out[2] = a[0] * b[1] - a[1] * b[0];
}
static int unit(float v[3])
{
    float n = sqrtf(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]);
    for (int k = 0; k < 3 && n > 1e-6f; k++)
        v[k] /= n;
    return n > 1e-6f;
}
/* eye, target, up to the camera's axes */
static int look_at(const float look[9], dc_cam *c)
{
    for (int k = 0; k < 3; k++) {
        c->eye[k] = look[k];
        c->f[k] = look[3 + k] - look[k];
    }
    if (!unit(c->f))
        return 0;
    cross(c->f, look + 6, c->r);
    if (!unit(c->r))
        return 0;
    cross(c->r, c->f, c->u);
    return 1;
}

static void load_room(showroom *s)
{
    if (s->tried_room)
        return;
    s->tried_room = 1;
    const char *err = NULL;
    gt4_vol *v = gt4_vol_open(s->disc, &err);
    if (!studio.users++) {
        char path[320];
        studio.light = v ? motion(v, "/menu/select/light.mot") : NULL;
        for (int i = 0; i < 4; i++) {
            snprintf(path, sizeof path, "%s/dc/menu/studio%d.dcm", s->disc, i);
            if (!(studio.room[i] = dc_course_load(path)))
                printf("showroom: no %s (make assets)\n", path);
        }
    }
    memcpy(s->room, studio.room, sizeof s->room);
    s->light = studio.light;
    gt4_mot1 *camera = v ? motion(v, "/menu/select/camera.mot") : NULL;
    float look[9], fov = 0;
    s->has_camera = camera && gt4_mot1_camera(camera, 0, look, &fov) && fov > 0 && fov < 3 &&
                    look_at(look, &s->cam);
    s->cam.focal = s->cam.focal_y = s->has_camera ? 224 / tanf(fov / 2) : 1010.48f;
    if (!s->has_camera) { /* showroom.c's carface_camera */
        const float plain[9] = {0, .98f, 9, 0, .98f - .0524f, 8, 0, 1, 0};
        look_at(plain, &s->cam);
    }
    gt4_mot1_close(camera);
    gt4_vol_close(v);
}

static void ask(showroom *s, const char *code)
{
    if (!strcmp(s->code, code))
        return;
    snprintf(s->code, sizeof s->code, "%s", code);
    s->color = 0;
    s->showing = 0;
    s->asked = 0;
}

static int load_car(showroom *s)
{
    if (!strcmp(s->loaded, s->code) && (s->loaded_color == s->color || !s->car)) {
        dc_car_fit(s->car, s->disc, s->wheel, s->wing);
        return s->car != NULL;
    }
    dc_course_free(s->car);
    snprintf(s->loaded, sizeof s->loaded, "%s", s->code);
    if (!(s->car = dc_car_load(s->disc, s->code, 0, s->color)))
        printf("showroom: no car model of %s\n", s->code);
    else
        printf("showroom: %s in colour %d, %d textures not in VRAM\n", s->code, dc_car_colour(s->car),
               dc_course_missing(s->car));
    s->loaded_color = s->color = dc_car_colour(s->car);
    dc_car_fit(s->car, s->disc, s->wheel, s->wing);
    return s->car != NULL;
}

int showroom_prepare(showroom *s, const char *code)
{
    if (!s || !code)
        return -1;
    ask(s, code);
    return load_car(s) ? 1 : -1;
}

/* ---- drawing -------------------------------------------------------------- */

static float value(const showroom *s, const char *name, float t, float other)
{
    float v;
    return s->light && gt4_mot1_value(s->light, name, t, &v) ? v : other;
}

/* showroom_draw's clock: the turntable, the fade, the car driving in */
static void advance(showroom *s, float dt)
{
    if (!s->showing && s->car) {
        s->showing = 1;
        s->fade = 0;
        if (strcmp(s->placed, s->loaded)) {
            snprintf(s->placed, sizeof s->placed, "%s", s->loaded);
            s->car_z = 8.5f;
            s->angle = 0;
        }
    }
    dt = fminf(dt, .05f);
    if (s->showing && s->restart_light) {
        s->light_time = 0;
        s->restart_light = 0;
    } else
        s->light_time += dt;
    for (float left = dt; left > 0; left -= 1.f / 60) {
        float step = fminf(left, 1.f / 60);
        s->spin += (80 - 4 * s->spin) * step;
        s->angle += s->spin * step * .01745329f;
    }
    s->fade = fminf(1, s->fade + dt * 2.5f);
    s->car_z *= powf(1 - .025f, dt * 60);
}

static void turn(float angle, float rot[9])
{
    float sn = sinf(angle), cs = cosf(angle);
    const float r[9] = {cs, 0, sn, 0, 1, 0, -sn, 0, cs};
    memcpy(rot, r, sizeof r);
}

/* where the light throws the shadow, per unit of height */
static int shadow_way(const float to_light[3], float way[3])
{
    if (to_light[1] < .05f)
        return 0;
    for (int k = 0; k < 3; k++)
        way[k] = -to_light[k] / to_light[1];
    return 1;
}

static void ready_lights(r3d_lights *l)
{
    for (int i = 0; i < l->count; i++)
        for (int k = 0; k < 3; k++)
            l->specular[i][k] *= l->specular_scale > 0 ? l->specular_scale : 1;
    l->vertex_limit = 1;
}

/* Loads what is asked for once it has been asked for twice: flicking past
   cars reads none of them. */
static int loading(showroom *s, const char *code)
{
    ask(s, code);
    load_room(s);
    if (s->asked++ < 2) /* until then a new paint's car stays in the old one */
        return s->car && !strcmp(s->loaded, s->code);
    return load_car(s);
}

int showroom_draw(showroom *s, const char *code, float dt)
{
    if (!s || !code)
        return 0;
    int ready = loading(s, code);
    if (ready)
        advance(s, dt);
    else
        s->light_time += fminf(dt, .05f);
    float t = s->light ? gt4_mot1_wrap(s->light, s->light_time) : 0, w[4], sum = 0;
    static const char *const names[4] = {"Alpha0", "Alpha1", "Alpha2", "Alpha3"};
    for (int i = 0; i < 4; i++)
        sum += w[i] = fmaxf(0, value(s, names[i], t, i == 0));
    float bright = value(s, "ColorScale", t, 1) * fminf(1, sum), over = 0;
    dc_cam cam = s->cam;
    cam.focal_y *= 480.f / 448;
    dc_render_begin(&cam, NULL);
    for (int i = 0; i < 4; i++) /* each over the ones before, by its share so far */
        if (w[i] > .004f) {
            over += w[i];
            dc_render_room(s->room[i], bright, over == w[i] ? 1 : w[i] / over);
        }
    dc_video_scene();
    if (!ready || !s->showing)
        return 0;
    r3d_lights lit = {0};
    for (int l = 0; s->light && l < 4; l++) {
        float c[4] = {0};
        if (gt4_mot1_light(s->light, 0x0C, l, t, c) >= 3)
            memcpy(lit.diffuse[l], c, 12);
        if (gt4_mot1_light(s->light, 0x0D, l, t, c) >= 3)
            memcpy(lit.ambient[l], c, 12);
        if (gt4_mot1_light(s->light, 0x0E, l, t, c) >= 3)
            memcpy(lit.specular[l], c, 12);
        if (gt4_mot1_light(s->light, 0x0F, l, t, c) == 3)
            memcpy(lit.direction[l], c, 12);
        lit.count = l + 1;
    }
    lit.specular_scale = .18f;
    ready_lights(&lit);
    float rot[9], pos[3] = {0, 0, -s->car_z}, way[3];
    turn(s->angle, rot);
    int cast = lit.count && shadow_way(lit.direction[0], way);
    dc_render_begin(&cam, NULL);
    dc_render_show_car(s->car, &lit, pos, rot, s->room, w, cast ? way : NULL,
                       value(s, "shadowDarkness0", t, 0), fminf(1, value(s, "bottomShadow", t, .55f)));
    dc_video_scene();
    return 1;
}

MOON_DC_NO_OPT int showroom_draw_face(showroom *s, const char *code, float dt, const showroom_face *f)
{
    if (!s || !code || !f)
        return 0;
    if (!loading(s, code))
        return 0;
    advance(s, dt);
    if (!s->showing)
        return 0;
    float rot[9], pos[3] = {0, 0, 0}, angle;
    dc_cam cam = s->cam;
    if (s->has_camera && !f->pose_valid) {
        angle = s->angle;
        pos[2] = -s->car_z;
    } else {
        float p = f->rotate[0] * .01745329f, y = f->rotate[1] * .01745329f;
        float st = sinf(p), ct = cosf(p), sy = sinf(y), cy = cosf(y);
        const float r[3] = {cy, 0, -sy}, u[3] = {sy * st, ct, cy * st}, d[3] = {-sy * ct, st, -cy * ct};
        memcpy(cam.eye, f->eye, sizeof cam.eye);
        memcpy(cam.r, r, sizeof r);
        memcpy(cam.u, u, sizeof u);
        memcpy(cam.f, d, sizeof d);
        cam.focal = cam.focal_y = 224 / tanf((f->view_angle > 1 ? f->view_angle : 25) * .00872665f);
        angle = f->pose_valid ? f->car_angle : s->angle + 3.14159265f;
        if (f->pose_valid)
            memcpy(pos, f->car_position, sizeof pos);
        else
            pos[2] = s->car_z;
    }
    if (f->look_valid)
        look_at(f->look, &cam);
    /* the lens covers the widget's rectangle, 640x448 units of it */
    cam.focal *= f->w / 640;
    cam.focal_y *= f->h / 448;
    r3d_lights lit = f->lights;
    ready_lights(&lit);
    static const float even[4] = {1, 0, 0, 0};
    float way[3];
    int cast = f->service_pass && lit.count && shadow_way(lit.direction[0], way);
    turn(angle, rot);
    dc_render_begin(&cam, NULL);
    dc_render_viewport(f->x + f->w / 2, f->y + f->h / 2);
    dc_render_show_car(s->car, lit.count ? &lit : NULL, pos, rot, s->room, even, cast ? way : NULL,
                       f->service_shadow, f->service_pass ? 0 : .55f);
    dc_video_scene();
    return 1;
}

/* ---- what the menus set --------------------------------------------------- */

void showroom_hide(showroom *s)
{
    if (s) {
        s->showing = 0;
        s->restart_light = 1;
        s->placed[0] = 0;
    }
}
void showroom_set_color(showroom *s, int index)
{
    if (s && index >= 0 && s->color != index) {
        s->color = index;
        s->asked = 0;
    }
}
void showroom_color(showroom *s, int delta)
{
    if (s && delta) {
        s->color += delta;
        s->asked = 0;
    }
}
int showroom_color_index(showroom *s)
{
    return s ? s->color : 0;
}
void showroom_set_selection(showroom *s, const char *code, int index)
{
    if (!s || !code)
        return;
    ask(s, code);
    showroom_set_color(s, index);
}
const char *showroom_caption(showroom *s)
{
    return s ? s->loaded : "";
}
void showroom_set_wheel(showroom *s, const char *wheel)
{
    if (s)
        snprintf(s->wheel, sizeof s->wheel, "%s", wheel ? wheel : "");
}
void showroom_set_wing(showroom *s, const char *wing)
{
    if (s)
        snprintf(s->wing, sizeof s->wing, "%s", wing ? wing : "");
}
void showroom_service_channels(showroom_face *face, const struct gt4_mot1 *m, float time)
{
    static const struct {
        const char *name;
        size_t at;
    } c[] = {{"shadowOpacity", offsetof(showroom_face, service_shadow)},
             {"lift", offsetof(showroom_face, service_lift)}};
    for (int i = 0; face && m && i < 2; i++)
        gt4_mot1_value(m, c[i].name, time, (float *)((char *)face + c[i].at));
}
