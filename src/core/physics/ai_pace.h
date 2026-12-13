#ifndef GT4_AI_PACE_H
#define GT4_AI_PACE_H
#include <stdint.h>

/* MOON_AI_PACE_FRAC probe: v_game + frac * max(0, plan[sec] - v_game). */
float gt4_ai_pace_target(uint32_t obj, int sec, float v_game);

#endif
