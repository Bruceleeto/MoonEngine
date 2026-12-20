/* One strip of packed course vertices (dcm_pvert: u16 x y z, s16 u v, u16
   colour index; 12 bytes) straight to the store queues: dc_render.c's
   fast_vertex by hand, every constant kept in a register (GCC spilled them:
   dc_sq.h's pinned fr8..fr15 left it too few).

   The same sums as fast_vertex: q = XMTRX p (as draw_set loaded it, focal
   in it), iz = fsrra(q.z * q.z), x = cx + q.x iz, y = cy - q.y iz,
   z = iz ds, u v = uv * uv_step (small: two 16-bit halves in u, v 0),
   argb = colour[index], offset colour 0. The command word comes out of the
   matrix: XMTRX's last row is (0 0 0 PVR_CMD_VERTEX) while the strip goes
   (xf15, put back to 1 at the end), so ftrv's fourth word is the command.

   uint32_t dc_fast_strip(uint32_t sq, const dcm_pvert *p, unsigned n, const dc_fast_ctx *k)
   uint32_t dc_fast_strip_small(...)  the same with short texture coordinates
     sq  pvr_dr_addr as it is: each vertex toggles it by 32 first, as
         pvr_dr_target() does; returns the last half written (the new
         pvr_dr_addr). n >= 2.
     k   { const uint32_t *colour; float uv_step, cx, cy, ds; uint32_t cmd, eol; }

   Registers: r0 r1 temps, r2 the end-of-strip command, r3 colours, r7 0x8000
   (small), fr0..fr3 the transformed vertex, fr4 cx, fr5 cy, fr6 ds, fr7 the
   uv step, fr8..fr15 the vertex's eight words (fr15 the offset colour, 0).
   fr12..fr15 are kept for the caller (SH4 ABI). */

    .section .text.dc_hot, "ax"
    .align  2

.macro VERTEX last small bits=0
    mov     r4, r0
    xor     #32, r0
    mov     r0, r4          /* pvr_dr_target() */
    mov.w   @r5+, r0        /* x */
    extu.w  r0, r0
    lds     r0, fpul
    mov.w   @r5+, r1        /* y */
    float   fpul, fr0
    extu.w  r1, r1
    lds     r1, fpul
    mov.w   @r5+, r0        /* z */
    float   fpul, fr1
    extu.w  r0, r0
    lds     r0, fpul
    mov.w   @r5+, r1        /* u */
    float   fpul, fr2
    fldi1   fr3
    ftrv    xmtrx, fv0      /* fr0 q.x, fr1 q.y, fr2 q.z, fr3 the command */
    lds     r1, fpul
    mov.w   @r5+, r0        /* v */
    float   fpul, fr12
    lds     r0, fpul
    mov.w   @r5+, r0        /* colour index; bit 15: the strip ends here (runs) */
    float   fpul, fr13
    extu.w  r0, r0
    mov     r0, r1
    and     r7, r1
    xor     r1, r0
  .if \bits
    shll8   r1              /* bit 15 to bit 28: VERTEX to VERTEX_EOL */
    shll2   r1
    shll2   r1
    shll    r1
    or      r2, r1
    lds     r1, fpul
    fsts    fpul, fr8
  .endif
    shll2   r0
    mov.l   @(r0, r3), r1
    fmul    fr7, fr12
    fmul    fr7, fr13
    fmov    fr2, fr11
    fmul    fr11, fr11
    fsrra   fr11            /* iz = 1 / q.z, q.z > 0 */
  .if \bits
  .elseif \last
    lds     r2, fpul
    fsts    fpul, fr8
  .else
    fmov    fr3, fr8
  .endif
    fmul    fr11, fr0
    fmov    fr4, fr9
    fmul    fr11, fr1
    fadd    fr0, fr9        /* cx + q.x iz */
    fmov    fr5, fr10
    fmul    fr6, fr11       /* iz ds */
    fsub    fr1, fr10       /* cy - q.y iz */
    lds     r1, fpul
    fsts    fpul, fr14      /* argb */
  .if \small
    flds    fr12, fpul
    sts     fpul, r0
    flds    fr13, fpul
    add     r7, r0
    sts     fpul, r1
    shlr16  r0
    add     r7, r1
    shll16  r0
    shlr16  r1
    or      r1, r0
    lds     r0, fpul
    fsts    fpul, fr12
    fldi0   fr13
  .endif
    add     #32, r4
    fschg
    fmov    dr14, @-r4
    fmov    dr12, @-r4
    fmov    dr10, @-r4
    fmov    dr8, @-r4
    fschg
    pref    @r4
.endm

.macro STRIP name small
    .global \name
\name:
    fmov.s  fr15, @-r15
    fmov.s  fr14, @-r15
    fmov.s  fr13, @-r15
    fmov.s  fr12, @-r15
    mov.l   @r7+, r3        /* colours */
    fmov.s  @r7+, fr7       /* uv step */
    fmov.s  @r7+, fr4       /* cx */
    fmov.s  @r7+, fr5       /* cy */
    fmov.s  @r7+, fr6       /* ds */
    frchg
    fmov.s  @r7+, fr15      /* xf15: the command */
    frchg
    mov.l   @r7, r2         /* the end-of-strip command */
    mov     #1, r7
    shll8   r7
    shll2   r7
    shll2   r7
    shll2   r7
    shll    r7              /* 0x8000 */
    fldi0   fr15
    add     #-1, r6
1:
    VERTEX  0, \small
    dt      r6
    bf      1b
    VERTEX  1, \small
    frchg
    fldi1   fr15            /* XMTRX as it was */
    frchg
    fmov.s  @r15+, fr12
    fmov.s  @r15+, fr13
    fmov.s  @r15+, fr14
    fmov.s  @r15+, fr15
    rts
    mov     r4, r0
.endm

    STRIP   _dc_fast_strip, 0
    STRIP   _dc_fast_strip_small, 1

/* Runs (dc_render.c's draw_runs): strips one after another, each one's last
   vertex marked in its colour index (bit 15), sent in one loop.
   uint32_t dc_run_strips(uint32_t sq, const dcm_pvert *p, unsigned n, const dc_fast_ctx *k)
   k: colours, uv step, (cx, cy unused), ds, PVR_CMD_VERTEX. n >= 1.

   XMTRX is draw_runs' screen matrix (run_matrix): its rows give X = focal x +
   cx w, Y = cy w - focal_y y and w, so x = X / w and y = Y / w with no adds.
   Scheduled for the SH4: the next vertex's six loads go while this one's sums
   wait for ftrv and fsrra, the stream is prefetched ~5 vertices ahead (the
   console counted its data-cache stalls), and the command word is one mov.l
   after the paired stores (it overwrites fr8's word in the store queue).

   r0 r1 temps (r1 the command), r2 PVR_CMD_VERTEX, r3 colours, r4 the store
   queue half, r5 the source (one vertex ahead), r6 count, r7 1 << 28 (the
   end-of-strip bit), r8..r13 the vertex's x y z u v colour as loaded, r14
   0x8000 (short coordinates); fr6 ds, fr7 the uv step, fr8..fr15 the words
   (fr15 the offset colour, 0). */

.macro RUNV small
    extu.w  r8, r8
    lds     r8, fpul
    extu.w  r9, r9
    float   fpul, fr0
    lds     r9, fpul
    extu.w  r10, r10
    float   fpul, fr1
    lds     r10, fpul
    mov     r13, r1         /* the command: bit 15, sign-extended, to bit 28 */
    float   fpul, fr2
    and     r7, r1
    fldi1   fr3
    or      r2, r1
    ftrv    xmtrx, fv0      /* fr0 X, fr1 Y, fr2 w */
  .if \small
    shll16  r11             /* u, v made at load (UV_MADE): one word */
    extu.w  r12, r12
    or      r12, r11
    lds     r11, fpul
    fsts    fpul, fr12
  .else
    lds     r11, fpul
    float   fpul, fr12
    lds     r12, fpul
    float   fpul, fr13
  .endif
    shll16  r13
    mov.w   @r5+, r8        /* the next vertex */
    shll2   r13             /* bits 15 (the end) and 14 (UV_MADE) gone */
    mov.w   @r5+, r9
    shlr16  r13             /* the index times 4 */
    mov.w   @r5+, r10
    mov     r13, r0
    mov.w   @r5+, r11
    mov.l   @(r0, r3), r0   /* argb */
    mov.w   @r5+, r12
  .if \small == 0
    fmul    fr7, fr12
    fmul    fr7, fr13
  .endif
    mov.w   @r5+, r13
    fmov    fr2, fr9
    fmul    fr9, fr9
    lds     r0, fpul
    fsrra   fr9             /* 1 / w, w > 0 */
    fsts    fpul, fr14
    mov     r5, r0
    add     #60, r0
    pref    @r0             /* the stream, ~5 vertices ahead */
    fmov    fr9, fr10
    fmov    fr9, fr11
    fmul    fr0, fr9        /* x */
    fmul    fr1, fr10       /* y */
    fmul    fr6, fr11       /* z */
    mov     r4, r0
    xor     #32, r0
    mov     r0, r4          /* pvr_dr_target() */
    add     #32, r4
    fschg
    fmov    dr14, @-r4
    fmov    dr12, @-r4
    fmov    dr10, @-r4
    fmov    dr8, @-r4
    fschg
    mov.l   r1, @r4         /* the command, over fr8's word */
    dt      r6
    pref    @r4
.endm

.macro RUN name small
    .global \name
\name:
    mov.l   r8, @-r15
    mov.l   r9, @-r15
    mov.l   r10, @-r15
    mov.l   r11, @-r15
    mov.l   r12, @-r15
    mov.l   r13, @-r15
    mov.l   r14, @-r15
    fmov.s  fr15, @-r15
    fmov.s  fr14, @-r15
    fmov.s  fr13, @-r15
    fmov.s  fr12, @-r15
    mov.l   @r7+, r3        /* colours */
    fmov.s  @r7+, fr7       /* uv step */
    add     #8, r7          /* cx, cy: in the matrix */
    fmov.s  @r7+, fr6       /* ds */
    mov.l   @r7, r2         /* PVR_CMD_VERTEX */
    mov     #1, r7
    shll16  r7
    shll8   r7
    shll2   r7
    shll2   r7              /* 1 << 28 */
    mov     #1, r14
    shll8   r14
    shll2   r14
    shll2   r14
    shll2   r14
    shll    r14             /* 0x8000 */
    fldi0   fr15
    fldi0   fr13            /* short uv: the word after u, v */
    mov.w   @r5+, r8        /* the first vertex */
    mov.w   @r5+, r9
    mov.w   @r5+, r10
    mov.w   @r5+, r11
    mov.w   @r5+, r12
    mov.w   @r5+, r13
1:
    RUNV    \small
    bf      1b
    fmov.s  @r15+, fr12
    fmov.s  @r15+, fr13
    fmov.s  @r15+, fr14
    fmov.s  @r15+, fr15
    mov.l   @r15+, r14
    mov.l   @r15+, r13
    mov.l   @r15+, r12
    mov.l   @r15+, r11
    mov.l   @r15+, r10
    mov.l   @r15+, r9
    mov.l   @r15+, r8
    rts
    mov     r4, r0
.endm

    RUN     _dc_run_strips, 0
    RUN     _dc_run_strips_small, 1
