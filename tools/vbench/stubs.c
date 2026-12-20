/* What dc_render.c calls outside itself, done enough for the bench */
#include <stdint.h>
#include "platform/switch_profile.h"
#include "../../src/platform/dc/dc_prof.h"

unsigned dc_prof_count[DCP_COUNTERS];
void swp_push(enum swp_stage s) { (void)s; }
void swp_pop(void) {}
int dc_pvr_wait_render(void) { return 0; }
struct dc_shapes;
int dc_shapes_shows(const struct dc_shapes *s, uint32_t g) { (void)s, (void)g; return 1; }

/* a car: no road, no sight lists, no shapes read apart (it loads whole) */
struct gt4_course;
struct gt4_course_surface;
struct gt4_course_vision;
struct dcm_group;
int gt4_course_open(struct gt4_course *c, const uint8_t *data, unsigned long size)
{
    (void)c, (void)data, (void)size;
    return 0;
}
struct gt4_course_surface *gt4_course_surface_create(const struct gt4_course *c) { (void)c; return 0; }
void gt4_course_surface_free(struct gt4_course_surface *s) { (void)s; }
int gt4_course_vision_open(struct gt4_course_vision *v, const uint8_t *d, unsigned long n, unsigned m)
{
    (void)v, (void)d, (void)n, (void)m;
    return 0;
}
struct dc_shapes *dc_shapes_open(const char *dcm) { (void)dcm; return 0; }
int dc_shapes_apart(const struct dc_shapes *s) { (void)s; return 0; }
uint32_t dc_shapes_groups(const struct dc_shapes *s) { (void)s; return 0; }
int dc_shapes_fits(const struct dc_shapes *s, const struct dcm_group *w, uint32_t nw, const struct dcm_group *f,
                   uint32_t nf)
{
    (void)s, (void)w, (void)nw, (void)f, (void)nf;
    return 1;
}
const uint8_t *dc_shapes_pass(const struct dc_shapes *s) { (void)s; return 0; }
int dc_shapes_start(struct dc_shapes *s, ...) { (void)s; return 0; }
void dc_shapes_close(struct dc_shapes *s) { (void)s; }
