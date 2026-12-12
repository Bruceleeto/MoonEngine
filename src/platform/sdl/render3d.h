/*
 * GPU renderer for converted GT4 models (OpenGL 3.3). It reproduces the
 * rules of the software rasterizer in showroom.c (the reference): PS2 blend
 * equation (A-B)*C+D, alpha coefficients (128 = 1), alpha test with its fail
 * action, destination alpha test, texture addressing modes, CarFace
 * lighting and the spherical environment reflection. See docs/RENDERER.md.
 */
#ifndef MOON_RENDER3D_H
#define MOON_RENDER3D_H

#include <stdint.h>
#include "model.h"
#include "tex1.h"

typedef struct r3d_mesh r3d_mesh;
#if !defined(__SWITCH__) && !defined(__ANDROID__)
void r3d_texture_smoothing(int enabled);
/* P: 0 retained sampling; 1 trilinear; 2/3/4 anisotropic 4x/8x/16x. */
void r3d_texture_filtering(int mode);
/* P: authored material response evaluated per pixel; zero retains vertex lighting. */
void r3d_material_shading(int enabled);
/* P: generated reflection targets: Original 128, High 256, Ultra 512. */
void r3d_reflection_quality(int mode);
int r3d_reflection_size(void);

#endif

/* An object placement and camera: world = rot * p + pos; the camera at cam
   with right/up/forward axes; focal in pixels of the 640x448 view. */
typedef struct {
    float rot[9], pos[3], cam[3], r[3], u[3], f[3];
    float focal;
    float focal_y;     /* vertical focal when the projection's differs (0: focal) */
    float jitter[2];   /* clip XY offset for authored CarFace sample */
    float near_clip;   /* 0: 0.2 */
    int unlit;         /* course world: vertex colours only */
    float color_scale; /* unlit: the vertex colours' scale (0: 1) */
    int shadow; /* contact shadow: vertex colours, their alpha times shadow_alpha, at most 1 (VU1 0x2A1) */
    float shadow_alpha;  /* 0: 0.55 */
    float shadow_rgb[3]; /* shadow: added to the vertex colours (func_004A6100) */
    float env_color
        [2];   /* reflections: their colour times [0] + [1] * min(I.N, 0) / |I| (0, 0: as it is) */
    int daylight;
    int authored_environment; /* retain source sky/celestial placement and baked reference */
    float sky_seconds; /* presentation clock: deterministic clouds, no wall clock */
    float authored_night; /* P: retain authored local radiance at night, 0..1. */
    float sun_direction[3], sun_color[3], sky_color[3], haze_color[3];
    int modern_light; /* PC race/replay boundary; source material remains authored. */
    int brake; /* the brake pedal down: the cars' lit lamp branch (car callback 0) */
    /* func_0049AB58: the projection made with its near and far planes this
       much further, so that what is drawn comes out nearer in depth */
    float depth_bias;
    float far_clip; /* 0 keeps the ordinary 20000 m projection; PCAM stores an explicit far plane. */
    int mirror;         /* reflected in the floor (y = 0): the car's floor reflection */
    int screen_reflect; /* rear-view projection reverses triangle winding */
    /* Optional 20 column-major pose * inverse-bind matrices. The mesh and
       textures stay resident; only this palette changes between frames. */
    const float (*skin_palette)[16];
    float grasp; /* recorded hand closure 0..1; resident authored morph only */
    int authored_color;
    float color_mul[3], color_add[3]; /* 004A60E0/004A6100 */
    /* 004A60E0's alpha on the vertex colours (MODULATE), 1 unless set:
       the hot brake layers' wheel block +0x28 (00453798) */
    int vertex_alpha_set;
    float vertex_alpha;
    int wheel_blur;                   /* 00453E68: 0 sharp, 1 authored bank, >1 accumulation */
    /* The GS's fog as the VU1 programs give it to each vertex (004A40B0):
       beyond fog_distance of view depth the colour goes to fog_rgb, by at
       most 1 - fog_max: F = max*255 + 0.1 + (255 - max*255) * min(w, d) / w,
       colour * F + fog * (255 - F). A draw's own fog colour (commands 33-35)
       replaces fog_rgb. Off when fog is 0. */
    int fog;
    float fog_distance, fog_max, fog_rgb[3];
    float wheel_interval; /* absolute exposed radians */
    /* a colour filter on what is drawn: c' = (grey + (c - grey) * [3]) *
       [0..2] + [4], mixed in by [5] (0: none); the Dive's (func_004007D8) */
    float grade[6];
    /* the Time Trial's ghost: 1 writes the opaque parts' depth alone, 2
       then blends them over the scene at ghost_alpha (its nearest surface
       only); 0 as it is */
    int ghost;
    float ghost_alpha;
    const uint8_t *model_list; /* Vls0 u16 count + ordered u16 model indices */
} r3d_view;
#if !defined(__SWITCH__) && !defined(MOON_SWITCH_RENDER_TEST) && !defined(__ANDROID__)
/* P: geometric car silhouettes on the local receiver plane; Classic is disabled. */
void r3d_car_shadows(int enabled);
int r3d_car_shadows_enabled(void);
/* P: local directional car shadow maps; zero keeps the retained shadow paths. */
void r3d_night_sky(int enabled);
int r3d_night_sky_enabled(void);
float r3d_solar_hour(double seconds,int authored_night);
void r3d_daylight_options(int enabled, int hour, int cycle);
int r3d_daylight_enabled(void);
float r3d_daylight_hour(double seconds);
#define R3D_CAR_LAMPS 24
typedef struct {float position[4], direction[4], color[4];} r3d_car_lamp;
void r3d_car_lamps(int enabled);
int r3d_car_lamps_enabled(void);
void r3d_car_lamp_frame(const r3d_car_lamp *lamps, unsigned count);
/* P: depth atlas for the active lamp frame, using resident visual geometry.
   begin, then light/mesh/end_light for each source; bind finalizes the atlas
   and restores the receiver target/viewport. No receiver draw between tiles. */
typedef struct r3d_lamp_shadow r3d_lamp_shadow;
void r3d_lamp_shadow_destroy(r3d_lamp_shadow *atlas);
int r3d_lamp_shadow_begin(r3d_lamp_shadow **atlas);
int r3d_lamp_shadow_light(r3d_lamp_shadow *atlas, unsigned index);
void r3d_lamp_shadow_mesh(r3d_lamp_shadow *atlas, const r3d_mesh *mesh, const r3d_view *view);
void r3d_lamp_shadow_end_light(r3d_lamp_shadow *atlas);
void r3d_lamp_shadow_bind(r3d_lamp_shadow *atlas);
void r3d_modern_lighting(int enabled);
int r3d_modern_lighting_enabled(void);
void r3d_shadow_map_quality(int mode);
/* graphics.shadow_filter: 0 Soft (sixteen taps), 1 Fast (four taps). */
void r3d_shadow_filter(int fast);
int r3d_shadow_map_size(void);
typedef struct r3d_shadow_map r3d_shadow_map;
void r3d_shadow_map_destroy(r3d_shadow_map *map);
int r3d_shadow_map_begin(r3d_shadow_map **map, const float centre[3], const float direction[3]);
int r3d_shadow_map_contains(const r3d_shadow_map *map, const float point[3]);
void r3d_shadow_map_mesh(r3d_shadow_map *map, const r3d_mesh *mesh, const r3d_view *view, float opacity);
void r3d_shadow_map_end(r3d_shadow_map *map);
void r3d_shadow_map_bind(r3d_shadow_map *map);
int r3d_shadow_map_covers(const float point[3]);
void r3d_shadow_map_volume(const r3d_view *view);
typedef struct r3d_car_shadow r3d_car_shadow;
r3d_mesh *r3d_wheel_contact_create(void);
void r3d_car_shadow_destroy(r3d_car_shadow *shadow);
int r3d_car_shadow_begin(r3d_car_shadow **shadow, const r3d_view *view,
                         const float plane[4], const float direction[3]);
void r3d_car_shadow_mesh(r3d_car_shadow *shadow, const r3d_mesh *mesh, const r3d_view *view);
void r3d_car_shadow_end(r3d_car_shadow *shadow, float opacity, const float rgb[3]);
#endif


int r3d_available(void);
#if defined(__SWITCH__) || defined(MOON_SWITCH_RENDER_TEST) || defined(MOON_PC_VULKAN)
/* P: initialize and exercise lazy GPU passes before interactive screens. */
int r3d_warmup(void);
#endif
typedef struct {
    unsigned draws, triangles, culled_groups, wheel_passes, wheel_cache_hits;
    unsigned texture_updates, texture_cache_hits;
    unsigned state_updates, state_cache_hits;
    unsigned merged_groups;
    uint64_t visibility_tests, spatial_rejected, readbacks;
} r3d_stats;
r3d_stats r3d_frame_stats(void);
/* Lifetime counters include nested views; snapshots can span complete frames. */
typedef struct {
    uint64_t draws, triangles, merged_groups, culled_groups;
    uint64_t texture_updates, texture_hits, state_updates, state_hits;
    uint64_t visibility_tests, spatial_rejected, readbacks;
} r3d_totals;
r3d_totals r3d_work_totals(void);
/* PC presentation choices; Classic retains flat visibility and CPU remapping. */
void r3d_scene_options(int spatial, int resident_reflections);
int r3d_resident_reflections(void);
/* Upload (main thread, GL context current). The model is not kept. */
r3d_mesh *r3d_mesh_create(const gt4_model *m);
/* Body/brake subsets using the same texture table; references survive either
   mesh being destroyed first. No duplicate GPU texture upload. */
r3d_mesh *r3d_mesh_create_shared(const gt4_model *m, const r3d_mesh *textures);
void r3d_mesh_destroy(r3d_mesh *mesh);
/* Starts drawing into the rectangle (x, y, w, h) of the 640x480 virtual
   screen; clears depth and fills it with the background image if given. */
void r3d_begin(float x, float y, float w, float h, const tex1_image *environment);
/* The environment image's pixels changed (same pointer): upload it again
   at the next r3d_begin. */
void r3d_environment_changed(void);
void r3d_draw(r3d_mesh *mesh, const r3d_view *view);
/* MOON_SKY_LAST: same draw with depth test EQUAL and no depth write. */
void r3d_draw_depth_equal(r3d_mesh *mesh, const r3d_view *view);
/* MOON_SKY_STATS=1 measurement around the sky mesh draw. */
void r3d_sky_stats_begin(r3d_mesh *mesh);
void r3d_sky_stats_end(void);
/* MOON_SKY_NEARFIRST=1: draw the sky opaque groups nearest first. */
void r3d_draw_sky_nearfirst(r3d_mesh *mesh, const r3d_view *view);
/* Draw the sky with the per-group no-alpha-discard variant where safe. */
void r3d_draw_sky_no_discard(r3d_mesh *mesh, const r3d_view *view);
/* Run a mesh's wheel-blur accumulation now (into its own small targets, which
   do not read the scene), so a frame can emit every wheel pair before its
   scene draws. The later draw recomputes the same angle and hits the cache;
   only the render-pass boundaries move, no pixels. */
void r3d_wheel_prepare(r3d_mesh *mesh, const r3d_view *view);
/* Reuse a rigid single-material vertex buffer for small procedural props.
   No allocation, texture upload or GPU readback during updates. */
int r3d_mesh_update_positions(r3d_mesh *mesh, const float (*positions)[3], unsigned vertices,
                              float alpha);
/* Re-upload a rigid mesh's vertex colours from `model` (the same triangles
   it was created from), for ribbons whose shading changes per frame. */
int r3d_mesh_update_colours(r3d_mesh *mesh, const gt4_model *model);
/* Recompute every group's bounds from the model's current vertex positions,
   after a mesh whose geometry moves per frame has been re-uploaded. */
void r3d_mesh_update_bounds(r3d_mesh *mesh, const gt4_model *model);
/* ModelFace's authored light; separate from the showroom/course lighting. */
typedef struct {
    float direction[3], ambient[3], diffuse[3], specular[3];
} r3d_ui_light;
void r3d_draw_ui(r3d_mesh *mesh, const r3d_view *view, const r3d_ui_light *light);
/* Up to four directional lights, each ambient + diffuse + specular (the
   showroom studio's light.mot lights). */
typedef struct {
    int count;
    float direction[4][3], ambient[4][3], diffuse[4][3], specular[4][3];
    float specular_scale; /* 0: 1 */
    /* Above 0: the sum as the race's VU1 programs make it for a
                    car (0x23, 0x52, 0x83, chosen by the material's shine below
                    6, below 12, or more): ambient + diffuse * N.L + specular *
                    (N.H)^4, ^8 or ^16, limited to this value (the vertex
                    colour's 255 in the lights' own units), and the whole of
                    it times the texel. */
    float vertex_limit;
    int authored_local; /* selected RNW4 list, not the global solar rig */
} r3d_lights;
void r3d_draw_lit(r3d_mesh *mesh, const r3d_view *view, const r3d_lights *lights);
/* Studio silhouette on y=0, drawn/blurred on the GPU at native half size.
   Uses authored light position/darkness; blur approximates the PS2 jitter. */
int r3d_floor_shadow(r3d_mesh *mesh, const r3d_view *view, const float light[3], float darkness,
                     float blur);
/* Model framing may overflow its widget; keep the inherited UI clip. */
void r3d_begin_ui(float x, float y, float w, float h);
/* the same with an environment picture for the reflections */
void r3d_begin_ui_environment(float x, float y, float w, float h, const tex1_image *environment);
/* Clears the depth: what was drawn stays behind what follows. */
void r3d_clear_depth(void);
/* CarFace passes, 00217058: copy_page selects a regular layer, otherwise
   a black reflected layer. FIX is truncated to 1/128 at composition. */
int r3d_begin_layer(int copy_page);
void r3d_end_layer(float opacity, int additive);
/* 00216E78 +0x178..0x1a0: merge sample i with FIX(1/(i+1)), then
   compose the final accumulated target. Intermediate samples stay on GPU. */
void r3d_end_layer_sample(float opacity, int additive, int index, int samples);
/* An offscreen square (size x size, its own depth, cleared to black):
   draws go there until r3d_end_target reads it back (rgba: size*size*4,
   top row first; NULL: discard). Views use the same focal convention
   (focal 320 / focal_y 224: 90 degrees across). */
int r3d_begin_target(int size);
void r3d_end_target(uint8_t *rgba);
/* The view's alpha set to `alpha` (0..1 for the GS's 0..128), colours kept
   (func_00342370: the frame's alpha cleared before a mask is drawn). */
void r3d_clear_alpha(float alpha);
/* As r3d_begin_target, keeping the view's own horizontal scale, so the
   square holds the same field as the view it will be laid over. */
int r3d_begin_target_view(int size);
/* Ends that target and adds its picture over the view through the frame's
   alpha: frame += picture * rgb * alpha, the GS's (Cs - 0) * Ad + Cd
   (ALPHA 0x58), the frame's alpha left at one. Before that, `blur` times
   the picture is copied half a texel across (each pixel the mean of four,
   func_003411D0's loop), and it is stretched over the view from its first
   size - (blur - 0.5) texels, sampled linearly. */
void r3d_end_target_add(const float rgb[3], int blur);
/* P: angle-weighted rough road reflection; NULL retains the original path. */
void r3d_end_target_add_road(const float rgb[3], int blur, const r3d_view *road);
void r3d_end(void);
/* Squares already in view space (x right, y up, z towards the viewer),
   each 4 corners in the GS's strip order (0 1 2, 1 3 2) of 9 floats: x y z,
   u v, r g b a; the texel times the colour (the GS's MODULATE), by mode:
   0 blended over the frame by alpha, (Cs - Cd) * As + Cd (ALPHA 0x44),
   1 added, Cs * As + Cd (0x48), 2 put as they are where the texel has
   alpha (ALPHA 0x64 with FIX 128; the alpha test's level not read);
   depth tested, not written. The tyres' smoke, the leaves. */
typedef struct r3d_sprite_texture r3d_sprite_texture;
r3d_sprite_texture *r3d_sprite_texture_create(const tex1_image *image);
void r3d_sprite_texture_destroy(r3d_sprite_texture *t);
void r3d_draw_sprites(const r3d_sprite_texture *t, const r3d_view *view, const float *corners,
                      int squares, int mode);

/* Borrow the GPU-produced environment for this submission; owner retains it. */
void r3d_gpu_environment(unsigned texture, int width, int height);
void r3d_copy_target(unsigned destination_fbo, int destination_x);
#endif
