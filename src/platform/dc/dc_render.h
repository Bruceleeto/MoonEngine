/* The Dreamcast renderer: a converted course (dcm.h) drawn through the KOS
   pvr API. Built for the Dreamcast, and on the PC against tools/gpu_pvr
   (the same API over a software PVR) for testing. */
#ifndef MOON_DC_RENDER_H
#define MOON_DC_RENDER_H

typedef struct dc_course dc_course;

/* A camera: eye position, right/up/forward axes (world space, y up), focal
   length in pixels of the 640x480 screen. */
typedef struct {
    float eye[3], r[3], u[3], f[3];
    float focal;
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
void dc_course_free(dc_course *c);
/* One frame: begin, the course (sky, far set, world), models, end. A
   model is a converted car (its world set), placed by gt4_race_run_pose's
   pos and rot (row-major, world = rot * model + pos). */
void dc_render_begin(const dc_cam *cam, dc_stats *stats);
void dc_render_course(const dc_course *c);
void dc_render_model(const dc_course *model, const float pos[3], const float rot[9]);
void dc_render_end(void);
/* A chase camera behind a car (gt4_race_run_pose's pos and rot). */
void dc_chase_cam(const float pos[3], const float rot[9], dc_cam *cam);

#endif
