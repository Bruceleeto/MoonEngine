/*
 * The on-screen profiler, from iortcw's (qcommon/dc_prof.c, after SHAR's perf
 * overlay): down on the d-pad twice, quickly, shows and hides it. The frame
 * rate and a graph of the last frames, where a frame's time goes, what it
 * draws, and main RAM and VRAM, averaged over half a second.
 *
 * Its sections are the SWP_ marks (platform/switch_profile.h). They nest and
 * each counts only its own time: "physics" is without the AI and walls in it.
 * Only the game's own thread is timed. The clock is KOS's timer, not the
 * SH4's performance counters, which Flycast lacks.
 */
#ifndef DC_PROF_H
#define DC_PROF_H
#include "platform/switch_profile.h"

enum dc_prof_counter {
    DCP_VERTS_3D,
    DCP_VERTS_2D,
    DCP_TEX_LOADS,    /* course textures put into VRAM while drawing */
    DCP_TEX_KB,       /* counted in bytes */
    DCP_TEX_LEFT_OUT, /* for which there was no room */
    DCP_VERTS_XFORM,  /* track and car vertices put through the matrix (dc_render.c) */
    DCP_VERTS_FAST,   /* of the 3D's, those sent by fast_group (dc_render.c) */
    DCP_COUNTERS
};
extern unsigned dc_prof_count[DCP_COUNTERS]; /* since the start */

void dc_prof_init(void);   /* after pvr_init, before anything else takes VRAM */
void dc_prof_draw(void);   /* into the open translucent list, its last */
void dc_prof_frame(void);  /* a frame's end */
void dc_prof_toggle(void);
unsigned dc_stack_used(unsigned *size) __attribute__((weak)); /* dc_platform.c; not in dc-race */
#endif
