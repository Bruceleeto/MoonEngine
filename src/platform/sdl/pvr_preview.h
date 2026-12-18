/*
 * PC preview of the Dreamcast renderer (make PVR=1, run with MOON_PVR=1).
 *
 * A second 640x480 window drawn by libpvr, the software PowerVR in
 * tools/gpu_pvr, through the KOS pvr API: what the Dreamcast build will
 * call. Meshes are drawn untextured in their vertex colours, transformed
 * and near-clipped on the CPU as the SH4 will do. The GL renderer is
 * untouched; this only watches what it is asked to draw.
 */
#ifndef MOON_PVR_PREVIEW_H
#define MOON_PVR_PREVIEW_H

#include "model.h"

typedef struct pvr_preview_mesh pvr_preview_mesh;

#ifdef MOON_PVR_PREVIEW
/* Opens the window when MOON_PVR is set; 0 when off. Safe to call often. */
int pvr_preview_on(void);
/* The model's triangles, kept for the preview (NULL when off). */
pvr_preview_mesh *pvr_preview_mesh_create(const gt4_model *m);
void pvr_preview_mesh_free(pvr_preview_mesh *mesh);
/* One draw of a mesh with a view (an r3d_view). */
void pvr_preview_draw(const pvr_preview_mesh *mesh, const void *view);
/* Whether the draws that follow are the main view's (1) or an off-screen
   pass, a mirror or the UI's (0, not drawn). */
void pvr_preview_pass(int main_view);
/* An off-screen target inside a view: not drawn; pop resumes the view. */
void pvr_preview_push(void);
/* The main view's depth buffer cleared: what follows draws over what came before. */
void pvr_preview_clear_depth(void);
void pvr_preview_pop(void);
/* End of frame: the buffered draws go to the PVR and the window. */
void pvr_preview_frame(void);
#else
#define pvr_preview_on() 0
#define pvr_preview_mesh_create(m) ((pvr_preview_mesh *)0)
#define pvr_preview_mesh_free(m) ((void)0)
#define pvr_preview_draw(m, v) ((void)0)
#define pvr_preview_frame() ((void)0)
#define pvr_preview_pass(m) ((void)0)
#define pvr_preview_push() ((void)0)
#define pvr_preview_clear_depth() ((void)0)
#define pvr_preview_pop() ((void)0)
#endif

#endif
