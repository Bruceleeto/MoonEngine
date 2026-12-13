#ifndef GT4_AI_PACE_H
#define GT4_AI_PACE_H
#include <stdint.h>

/* MOON_AI_PACE_FRAC probe: v_game + frac * max(0, plan[sec] - v_game). */
float gt4_ai_pace_target(uint32_t obj, int sec, float v_game);

/* MOON_AI_DRIVE_PEDALS probe: blend the game's own throttle (OF 0x34) and
   brake (OF 0x38) toward a plan-driven pedal law. Returns 1 when it wrote
   *thr / *brk (0 leaves them untouched, byte-identical to stock). */
int gt4_ai_drive_pedals(uint32_t obj, float *thr, float *brk);

#endif
