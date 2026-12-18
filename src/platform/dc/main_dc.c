/*
 * Dreamcast entry point. Opens the extracted game data (make assets) at
 * /pc -- dcload's view of the pc/ folder on the PC -- and runs a B-spec
 * race with the PC game's default field (race_default_field.h), drawn
 * with a chase camera behind car 0 from the converted course and cars
 * (pc/dc/crs/<course>.dcm, pc/dc/car/<label>.dcm). Start quits. Every 60 frames: frame
 * rate, physics and render time, what was drawn.
 *
 *   MoonEngine.elf [data dir] [course] [cars] [frames, 0 = until Start]
 */
#include <kos.h>

#include "dc_render.h"

#include "car.h"
#include "disc_replay.h"
#include "race_default_field.h"
#include "race_run.h"
#include "specdb.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

KOS_INIT_FLAGS(INIT_DEFAULT);

static int idle_pad(void *context, uint32_t car, uint8_t out[32], const uint8_t event[32])
{
    if (car != *(uint32_t *)context)
        return 0;
    memset(out, 0, 32);
    out[1] = 1;
    out[3] = event[3];
    memcpy(out + 16, event + 16, event[3] <= 16 ? event[3] : 16);
    return 1;
}

static int wheel(void *context, uint32_t car, int16_t out[2])
{
    (void)context;
    (void)car;
    out[0] = out[1] = 0;
    return 1;
}

static int vibration(void *context, uint32_t car, const uint8_t out[16])
{
    (void)context;
    (void)car;
    (void)out;
    return 1;
}

static int start_pressed(void)
{
    maple_device_t *dev = maple_enum_type(0, MAPLE_FUNC_CONTROLLER);
    cont_state_t *pad = dev ? (cont_state_t *)maple_dev_status(dev) : NULL;
    return pad && (pad->buttons & CONT_START);
}

#define SHOT_DIR "/pc/shots"

/* Writes the frame just drawn to SHOT_DIR/dc_<frame>.ppm: waits for the
   PVR to finish it and for the display to show it, then reads the buffer
   the display is scanning (FB_R_SOF1) as 640x480 RGB565. */
static void shoot(int frame)
{
    pvr_wait_ready();
    vid_waitvbl();
    vid_waitvbl();
    uint32_t sof = *(volatile uint32_t *)0xa05f8050 & 0x00fffffc;
    const uint16_t *fb = (const uint16_t *)(0xa5000000u | sof);
    int w = vid_mode->width, h = vid_mode->height;
    uint8_t *rgb = malloc((size_t)w * 3);
    char path[64];
    snprintf(path, sizeof path, SHOT_DIR "/dc_%04d.ppm", frame);
    FILE *f = fopen(path, "wb");
    if (!f || !rgb) {
        printf("shot: cannot write %s\n", path);
        free(rgb);
        if (f)
            fclose(f);
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            uint16_t p = fb[y * w + x];
            rgb[x * 3] = (uint8_t)((p >> 11) << 3 | (p >> 13));
            rgb[x * 3 + 1] = (uint8_t)((p >> 5 & 63) << 2 | (p >> 9 & 3));
            rgb[x * 3 + 2] = (uint8_t)((p & 31) << 3 | (p >> 2 & 7));
        }
        fwrite(rgb, 3, (size_t)w, f);
    }
    fclose(f);
    free(rgb);
    printf("shot: %s\n", path);
}

/* the pedal the PC's lamps go by (race_view.c: input->brake > 0) */
static int braking(const gt4_race_run *run, int i)
{
    return GT4_F32(gt4_race_run_car(run, i) + CAR_BRAKE_PEDAL) > 0;
}

int main(int argc, char **argv)
{
    const char *data = argc > 1 ? argv[1] : "/pc";
    /* the track: argument, else the name in <data>/dc/course.txt */
    char picked[32] = "tsukuba", pick_path[256];
    snprintf(pick_path, sizeof pick_path, "%s/dc/course.txt", data);
    FILE *pick = fopen(pick_path, "r");
    if (pick) {
        if (fscanf(pick, "%31s", picked) != 1)
            snprintf(picked, sizeof picked, "tsukuba");
        fclose(pick);
    }
    const char *course = argc > 2 ? argv[2] : picked;
    int cars = argc > 3 ? atoi(argv[3]) : 6;
    int frames = argc > 4 ? atoi(argv[4]) : 0;
    if (cars < 1 || cars > 6 || frames < 0)
        return 2;
    printf("MoonEngine (Dreamcast): data %s, course %s, %d cars\n", data, course, cars);
    if (dc_render_init()) {
        printf("pvr_init failed\n");
        return 1;
    }
    const char *err = NULL;
    gt4_vol *vol = gt4_vol_open(data, &err);
    if (!vol) {
        printf("cannot open the game data at %s: %s\n", data, err ? err : "?");
        return 1;
    }
    char error[256];
    size_t idi_size = 0;
    uint8_t *idi = gt4_vol_read(vol, "/specdb/GT4_US2560/GENERIC_CAR.idi", &idi_size);
    gt4_race_desc desc = {0};
    snprintf(desc.course, sizeof desc.course, "%s", course);
    desc.cars = cars;
    desc.bspec = 1;
    /* the cars first (their textures get VRAM first), then the course */
    char path[256];
    dc_course *car_mesh[MOON_DEFAULT_FIELD_CARS] = {0};
    uint64_t t0 = timer_us_gettime64();
    char tag[8] = "";
    snprintf(path, sizeof path, "%s/dc/crs/%s.dcm", data, course);
    int zone = dc_course_time_zone(path);
    if (zone)
        snprintf(tag, sizeof tag, "_z%d", zone);
    for (int i = 0; i < cars; i++) {
        const char *label = moon_default_field[i];
        if (!idi || !gt4_specdb_label(idi, idi_size, label, &desc.car[i])) {
            printf("no GENERIC_CAR id for %s\n", label);
            return 1;
        }
        snprintf(path, sizeof path, "%s/dc/car/%s%s.dcm", data, label, tag);
        if (!(car_mesh[i] = dc_course_load(path)))
            printf("no car model %s (make assets): it is not drawn\n", path);
    }
    free(idi);
    snprintf(path, sizeof path, "%s/dc/crs/%s.dcm", data, course);
    dc_course *crs = dc_course_load(path);
    if (!crs) {
        printf("cannot load %s (make assets)\n", path);
        return 1;
    }
    printf("loaded in %.1f s, %u KB VRAM left\n", (timer_us_gettime64() - t0) / 1e6,
           (unsigned)(pvr_mem_available() / 1024));
    gt4_race_run *run = gt4_race_run_open(data, &desc, error, sizeof error);
    if (!run) {
        printf("race: %s\n", error);
        return 1;
    }
    uint32_t player = gt4_race_run_car(run, 0);
    gt4_phys_pad = (gt4_phys_pads){&player, idle_pad, wheel, vibration};

    /* frames to save for comparing with the PC (tools/compare_frames.sh):
       physics frame numbers, ascending. Nothing is drawn between them. */
    int shot_list[16], shots = 0, shot_n = 0;
    FILE *lf = fopen(SHOT_DIR "/frames.txt", "r");
    while (lf && shots < 16 && fscanf(lf, "%d", &shot_list[shots]) == 1)
        shots++;
    if (lf)
        fclose(lf);
    uint64_t phys_us = 0, draw_us = 0, last = timer_us_gettime64();
    for (int frame = 0; !frames || frame < frames; frame++) {
        if (start_pressed())
            break;
        uint64_t a = timer_us_gettime64();
        if (!gt4_race_run_frame(run))
            break;
        uint64_t b = timer_us_gettime64();
        int shot_at = 0;
        if (shots) {
            static int was; /* frames worth asking for */
            if (braking(run, 0) != was) {
                was = !was;
                printf("brake %s at %u\n", was ? "on" : "off", gt4_race_run_frames(run));
            }
            if ((int)gt4_race_run_frames(run) < shot_list[shot_n])
                continue;
            shot_at = shot_list[shot_n];
        }
        float pos[3], rot[9], wheels[4][3], pos0[3] = {0};
        dc_cam cam = {0};
        dc_stats stats;
        if (gt4_race_run_pose(run, 0, pos, rot, wheels)) {
            memcpy(pos0, pos, sizeof pos0);
            float point[8], eye[3], rows[9];
            if (dc_course_cam_point(car_mesh[0], 1, point) &&
                gt4_race_run_camera(run, 0, 1, point, eye, rows))
                dc_game_cam(eye, rows, &cam);
            else
                dc_chase_cam(pos, rot, &cam);
            dc_render_begin(&cam, &stats);
            dc_render_course(crs);
            for (int i = 0; i < cars; i++)
                if (gt4_race_run_pose(run, i, pos, rot, wheels)) {
                    float sp[3], sr[9], sun = 1, level = 1;
                    if (gt4_race_run_shadow(run, i, sp, sr, &sun, &level))
                        dc_render_shadow(car_mesh[i], crs, sp, sr, sun, level);
                    dc_render_model(car_mesh[i], crs, pos, rot, wheels, braking(run, i), sun, level);
                }
            dc_render_end();
        }
        if (shot_at) {
            printf("state %d: car %.4f %.4f %.4f eye %.4f %.4f %.4f\n", shot_at, pos0[0], pos0[1],
                   pos0[2], cam.eye[0], cam.eye[1], cam.eye[2]);
            shoot(shot_at);
            if (++shot_n == shots)
                break;
        }
        uint64_t c = timer_us_gettime64();
        phys_us += b - a;
        draw_us += c - b;
        if ((frame + 1) % 60 == 0) {
            uint64_t now = timer_us_gettime64();
            printf("%.1f fps | physics %.1f ms, render %.1f ms | %u groups, %u strips, "
                   "%u vertices | %u textures not in VRAM\n",
                   60e6 / (double)(now - last), phys_us / 60e3, draw_us / 60e3, stats.groups,
                   stats.strips, stats.verts, stats.tex_missing);
            last = now;
            phys_us = draw_us = 0;
        }
    }

    gt4_race_run_close(run);
    gt4_phys_pad = (gt4_phys_pads){0};
    gt4_vol_close(vol);
    dc_course_free(crs);
    for (int i = 0; i < MOON_DEFAULT_FIELD_CARS; i++)
        dc_course_free(car_mesh[i]);
    return 0;
}
