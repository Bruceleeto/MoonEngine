/* One strip of packed course vertices (dcm_pvert: u16 x y z, s16 u v, u16
   colour index; 12 bytes) to the store queues with 8-byte stores, after the
   way Meese's loop does it (as Falco Girgis told it):

   - XMTRX gives (Y, W, flags, X): its third row is 0 0 0 PVR_CMD_VERTEX, so
     the matrix makes the vertex's command word and nothing has to write it;
     the screen's centre is in the X and Y rows (bench.c, pairs())
   - with FPSCR.SZ set for the strip, three fmov.d write flags+x, y+z and
     u+v, and one mov.l the colour: four stores a vertex instead of eight
   - the last vertex is the loop's body once more, with the end-of-strip
     command put over the matrix's

   uint32_t vb_sq_strip(uint32_t sq, const dcm_pvert *p, unsigned n, const vb_ctx *k)
     sq  the first store queue half (pvr_dr_target()), n >= 2
     k   { const uint32_t *colour; float uv_step, depth_scale; }
   Returns the half after the last one written. */

    .text
    .align  2

/* one vertex: r5 the source, r4 the half; fr8 uv step, fr9 depth scale, r3 colours */
.macro VERTEX last
    mov.w   @r5+, r0        /* x */
    extu.w  r0, r0
    lds     r0, fpul
    mov.w   @r5+, r1        /* y */
    float   fpul, fr0
    extu.w  r1, r1
    lds     r1, fpul
    mov.w   @r5+, r2        /* z */
    float   fpul, fr1
    extu.w  r2, r2
    lds     r2, fpul
    mov.w   @r5+, r0        /* u */
    float   fpul, fr2
    fldi1   fr3
    ftrv    xmtrx, fv0      /* fr0 Y*W, fr1 W, fr2 flags, fr3 X*W */
    lds     r0, fpul
    mov.w   @r5+, r1        /* v */
    float   fpul, fr6
    lds     r1, fpul
    mov.w   @r5+, r0        /* colour index */
    float   fpul, fr7
    extu.w  r0, r0
    shll2   r0
    mov.l   @(r0,r3), r1
    fmul    fr8, fr6
    fmul    fr8, fr7
    fmul    fr1, fr1
    fsrra   fr1             /* 1/W, W > 0 */
    mov.l   r1, @(24,r4)    /* argb */
    fmul    fr1, fr3
    fmul    fr1, fr0
    fmul    fr9, fr1        /* z */
    mov     #16, r0
    fmov    dr6, @(r0,r4)   /* u v */
    fmov    dr2, @r4        /* flags x */
    mov     #8, r0
    fmov    dr0, @(r0,r4)   /* y z */
  .if \last
    mov     #-16, r1        /* PVR_CMD_VERTEX_EOL, 0xf0000000 */
    shll16  r1
    shll8   r1
    mov.l   r1, @r4
  .endif
    pref    @r4
    mov     r4, r0
    xor     #32, r0
    mov     r0, r4
.endm

    .global _vb_sq_strip
_vb_sq_strip:
    mov.l   @r7+, r3
    fmov.s  @r7+, fr8
    fmov.s  @r7, fr9
    add     #-1, r6
    fschg                   /* SZ = 1: fmov drN moves 8 bytes */
1:
    VERTEX  0
    dt      r6
    bf      1b
    VERTEX  1
    fschg
    rts
    mov     r4, r0
