/* A course's shapes (strips and vertices of its world set), in RAM only round
   the car: those the game's own lists name from DCM_VIS_BEHIND steps behind it
   to DCM_VIS_AHEAD ahead are read from the .dcm by a thread of their own. And
   what of them shows from where (<course>.vis, dcm.h). What a frame needs and
   is not in yet is waited for: never a hole. */
#ifndef MOON_DC_SHAPES_H
#define MOON_DC_SHAPES_H
#include "course.h"
#include "dcm.h"

typedef struct dc_shapes dc_shapes;

/* The .vis beside a course's .dcm, NULL if there is none or it is for another. */
dc_shapes *dc_shapes_open(const char *dcm);
/* 1 if much of the course stays on the disc: then load neither strips nor
   vertices, and dc_shapes_start before drawing. */
int dc_shapes_apart(const dc_shapes *s);
uint32_t dc_shapes_groups(const dc_shapes *s); /* the world's */
int dc_shapes_fits(const dc_shapes *s, const dcm_group *world, uint32_t nworld, const dcm_group *far, uint32_t nfar);
const uint8_t *dc_shapes_pass(const dc_shapes *s); /* per group of the world: 1 << PASS_* */
/* strip and vert get each group's place, NULL while it is out; in is told of
   each that has come. */
int dc_shapes_start(dc_shapes *s, const dcm_group *world, const gt4_course_vision *sight, int nmodels,
                    long strips_at, long verts_at, dcm_strip **strip, dcm_pvert **vert,
                    void (*in)(void *user, uint32_t group), void *user);
/* The frame's eye and the list chosen for it. */
void dc_shapes_frame(dc_shapes *s, const float eye[3], const uint8_t *list);
int dc_shapes_shows(const dc_shapes *s, uint32_t group); /* the far set's after the world's */
void dc_shapes_need(dc_shapes *s, uint32_t group);       /* this frame draws it */
void dc_shapes_wait(dc_shapes *s);                       /* until all needed are in */
void dc_shapes_close(dc_shapes *s);

typedef struct {
    unsigned kb, room_kb, waits, wait_ms, groups, kb_read, lost;
} dc_shapes_count;
extern dc_shapes_count dc_shapes_stats;
#endif
