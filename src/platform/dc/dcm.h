/*
 * DCM: a course converted for the Dreamcast by `make assets`
 * (tools/assets/gt4_dcmesh.c) and drawn by src/platform/dc/dc_render.c.
 * Little-endian, as the SH4. One file per course, pc/dc/crs/<course>.dcm:
 *
 *   dcm_header, then the lamp block (lamp_size), then vision_size bytes: the course's Vls0 block, which world
 *                    models to draw by where the eye is (course.h)
 *   textures[ntex]:  dcm_texture, then size bytes: a pvrtex .dt file (its
 *                    32-byte header gives the PVR format: VQ, mipmaps)
 *   sets[DCM_SETS]:  dcm_set, then groups[ngroups], strips[nstrips],
 *                    verts[nverts]; with nmats also normals[nverts] (four
 *                    signed bytes each: x, y, z, 0; 127 is one) and
 *                    mats[nmats]
 *
 * A strip is a PVR triangle strip: vertex n, n+1, n+2 is triangle n. A
 * group is a run of strips from one source model with its bounding box,
 * the unit of culling. Vertex colours are the shade (PS2 0x80 = 1.0 is
 * 0x80 here doubled to 0xFF); untextured strips carry their colour. Dark
 * textures are stored brighter by a gain and the colours over them divided
 * by it: the PVR cannot multiply a texel by more than one.
 */
#ifndef MOON_DCM_H
#define MOON_DCM_H
#include <stdint.h>

#define DCM_MAGIC 0x384d4344u /* "DCM8" */
#define DCM_CAM_POINTS 7 /* views 0 (bumper), 1 (chase) .. 6 (roof) */
enum { DCM_WORLD, DCM_FAR, DCM_SKY, DCM_GLOW, DCM_SETS }; /* glow: a car's lamps on the road */
/* a course has three more: where its road shines (the alpha, on black), and
   the mirrored scenery it shines with and that one's sky (dcm_sheen) */
enum { DCM_MASK = DCM_SETS, DCM_SHEEN, DCM_SHEEN_SKY, DCM_ALL_SETS };
/* a car's other sets: the dark patch under it, and the shape that is laid
   flat along the sun for its shadow */
enum { DCM_CONTACT = DCM_FAR, DCM_CAST = DCM_SKY };
/* a car's world set in parts, its groups' model: the body, then each
   wheel's brake, tyre and rim about its hub (front, rear; +x side first),
   then what of the body is there only without a fitted wing, or with one */
enum {
    DCM_BODY,
    DCM_BRAKE,
    DCM_WHEEL = DCM_BRAKE + 4,
    DCM_RIM = DCM_WHEEL + 4,
    DCM_STOCK = DCM_RIM + 4,
    DCM_MOUNT,
    DCM_PARTS
};

/* A course's light (Env0, as race_view.c's course_env_colour and course_fog
   read it). The lights on the cars come from the lamp block: a course file
   with only its Env0 and runway, for race_lights.c. */
typedef struct {
    uint32_t time_zone; /* 0 day, else the cars' <label>_z<n>.dcm */
    float glow_alpha;   /* the cars' lamps' light on the road, 0 by day */
    float env_color[2];      /* reflection: x + y * min(view . normal, 0) */
    int32_t env_tex;         /* the reflection map's texture, -1 none */
    float fog_distance, fog_max, fog_rgb[3]; /* distance 0: no fog */
    float shadow_rgb[3], shadow_alpha, shadow_way[3], shadow_sun, shadow_shade; /* alpha 0: none */
} dcm_light;

/* The reflection map: the surroundings by world direction d (unit, y up),
   at 0.5 + DCM_ENV_SCALE / 2 * (d.x, d.z) / (1 + d.y). */
#define DCM_ENV_SCALE 0.7f

typedef struct {
    uint32_t magic, ntex;
    uint32_t ncam; /* a car's camera points (CAR4 +0x80), 0 for a course */
    float cam_point[DCM_CAM_POINTS][8];
    float hub[4][3]; /* a car's */
    dcm_light light; /* a course's */
    uint32_t lamp_size;
    uint32_t vision_size, nmodels; /* 0: draw everything */
} dcm_header;

/* A car file (magic DCM_CAR) has this after its header: what fitted parts
   need. They are files of their own with a world set alone, dc/wheel and
   dc/wing/<label>.dcm: a rim in rim radii from the tyre's outer side, as part
   0 for the +x side and part 1 for the other; a wing, placed by wing (x, y, z,
   scale) and then leaning with the body by pose (sine, cosine, lift). */
#define DCM_CAR 0x41434d44u /* "DMCA" */
typedef struct {
    float tyre[4][3]; /* width, radius, rim radius */
    float wing[4], pose[3];
} dcm_fit;

typedef struct {
    uint16_t w, h;      /* powers of two, 8..256 */
    uint32_t tint;      /* average colour, ARGB, for when it is not in VRAM */
    uint32_t size;      /* bytes of .dt file that follow (a multiple of 32) */
    uint32_t clamp;     /* 1: u stops at the edges instead of repeating, 2: v */
} dcm_texture;

typedef struct {
    uint32_t ngroups, nstrips, nverts, nmats;
} dcm_set;

typedef struct {
    uint32_t first_strip, nstrips, first_vert, nverts;
    uint32_t model; /* the source model, for the vision lists; a car's part */
    float lo[3], hi[3];
} dcm_group;

#define DCM_STRIP_BLEND 1u      /* GS alpha blending on (TR list) */
#define DCM_STRIP_ALPHA_TEST 2u /* alpha test on (PT list) */
#define DCM_STRIP_DEST_ALPHA 4u /* blends by the frame's alpha (C = Ad): a
                                   course's shine layers, which add nothing
                                   without lights of their own; not drawn */
#define DCM_STRIP_ENV 8u        /* a reflection, added (TR list): the light's env_tex, the
                                   vertex alpha how much the surface reflects */
#define DCM_STRIP_CULL 16u      /* one-sided: triangle 0 is counter-clockwise from its front,
                                   the next ones alternate */
#define DCM_STRIP_LAMP_OFF 32u  /* the lamps with the brake released */
#define DCM_STRIP_LAMP_ON 64u   /* and pressed */
#define DCM_STRIP_NO_DEPTH 128u /* a course's layer that keeps no depth: some float a few
                                   centimetres over the road and would hide its sheen */
typedef struct {
    uint16_t len;   /* vertices, >= 3 */
    int16_t tex;    /* texture index, -1 none */
    uint8_t flags;  /* DCM_STRIP_* */
    uint8_t blend;  /* GS ALPHA register (A, B, C, D) when blending */
    uint8_t fixed_alpha;
    uint8_t mat;    /* a set with nmats: the material + 1, 0 unlit */
} dcm_strip;

/* A lit surface: ambient * lights + diffuse * lights + specular * lights,
   up to the light's limit, all times scale (the texture's gain undone). */
typedef struct {
    float diffuse[3], ambient[3], specular[3];
    float shine, scale;
} dcm_mat;

typedef struct {
    float x, y, z, u, v;
    uint32_t argb;
} dcm_vert;

/* A course file's sets are packed (magic DCM_PACKED): after the groups and
   strips come dcm_grid[ngroups], a u32 count, that many ARGB colours, and
   dcm_pvert[nverts]. A position is the grid's origin + p * step, the same
   step for every group that fits it so that neighbours meet exactly.
   A dcm_sheen follows its header, and it has DCM_ALL_SETS sets. */
#define DCM_PACKED 0x424d4344u /* "DCMB" */
/* The road's sheen (race_view.c's course_sheen): the scenery's picture, w by h
   texels, blurred blur times, times rgb, goes on the road by the mask's
   alpha: added, or with mix in place of the road's colour. And the tyres'
   smoke and spray: a texture, how much brighter and stronger it is stored. */
typedef struct {
    uint32_t w, h, blur, mix; /* w 0: no sheen */
    float rgb[3], fog_distance, fog_max, fog_rgb[3];
    int32_t smoke_tex; /* -1 none */
    float smoke_gain, smoke_again;
} dcm_sheen;
typedef struct {
    float origin[3], step, uv_step;
} dcm_grid;
typedef struct {
    uint16_t p[3];
    int16_t uv[2];
    uint16_t colour;
} dcm_pvert;

/* A car's other paints, <label>.pnt beside its .dcm files: dcm_paints, then
   colours offsets of dcm_paint for each of the DCM_ZONES (0: as the .dcm).
   What differs from colour 0 in the world set: textures, all the strips (they
   name the materials), the materials, and the vertices' colours if any do.
   After a dcm_paint: its dcm_paint_tex, strips, mats, argb. */
#define DCM_PAINT_MAGIC 0x31544e50u /* "PNT1" */
#define DCM_ZONES 3
#define DCM_PAINT_WHOLE 1u /* an offset: another shape, in <label>[_z<n>]_c<colour>.dcm */
typedef struct {
    uint32_t magic, colours;
} dcm_paints;
typedef struct {
    uint32_t ntex, nstrips, nmats, nargb;
} dcm_paint;
typedef struct {
    uint32_t index, at; /* which texture; where in the file its .dt is */
    dcm_texture t;
} dcm_paint_tex;

#endif
