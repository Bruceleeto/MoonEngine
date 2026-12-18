/*
 * DCM: a course converted for the Dreamcast by `make assets`
 * (tools/assets/gt4_dcmesh.c) and drawn by src/platform/dc/dc_render.c.
 * Little-endian, as the SH4. One file per course, pc/dc/crs/<course>.dcm:
 *
 *   dcm_header
 *   textures[ntex]:  dcm_texture, then size bytes: a pvrtex .dt file (its
 *                    32-byte header gives the PVR format: VQ, mipmaps)
 *   sets[DCM_SETS]:  dcm_set, then groups[ngroups], strips[nstrips],
 *                    verts[nverts]
 *
 * A strip is a PVR triangle strip: vertex n, n+1, n+2 is triangle n. A
 * group is a run of strips from one source model with its bounding box,
 * the unit of culling. Vertex colours are the shade (PS2 0x80 = 1.0 is
 * 0x80 here doubled to 0xFF); untextured strips carry their colour.
 */
#ifndef MOON_DCM_H
#define MOON_DCM_H
#include <stdint.h>

#define DCM_MAGIC 0x324d4344u /* "DCM2" */
enum { DCM_WORLD, DCM_FAR, DCM_SKY, DCM_SETS };

typedef struct {
    uint32_t magic, ntex;
} dcm_header;

typedef struct {
    uint16_t w, h;      /* powers of two, 8..256 */
    uint32_t tint;      /* average colour, ARGB, for when it is not in VRAM */
    uint32_t size;      /* bytes of .dt file that follow (a multiple of 32) */
} dcm_texture;

typedef struct {
    uint32_t ngroups, nstrips, nverts;
} dcm_set;

typedef struct {
    uint32_t first_strip, nstrips, first_vert, nverts;
    float lo[3], hi[3];
} dcm_group;

#define DCM_STRIP_BLEND 1u      /* GS alpha blending on (TR list) */
#define DCM_STRIP_ALPHA_TEST 2u /* alpha test on (PT list) */
#define DCM_STRIP_DEST_ALPHA 4u /* blends by the frame's alpha (C = Ad): the
                                   reflection and shine passes; not drawn yet */
typedef struct {
    uint16_t len;   /* vertices, >= 3 */
    int16_t tex;    /* texture index, -1 none */
    uint8_t flags;  /* DCM_STRIP_* */
    uint8_t blend;  /* GS ALPHA register (A, B, C, D) when blending */
    uint8_t fixed_alpha, pad;
} dcm_strip;

typedef struct {
    float x, y, z, u, v;
    uint32_t argb;
} dcm_vert;

#endif
