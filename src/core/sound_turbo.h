/* The turbo layer: intake breathing on top of GT4's recorded engine banks.
 *
 * sounds/SOUND-TURBO-STUDY.md is the spec. Two phases off one air path:
 *   VRIUUUUUU (throttle held) - intake suction noise through the car's formant,
 *                               whistle riding on top, rising with spool.
 *   SUTUTUTUTU (lift)         - compressor surge: the same formant chopped into
 *                               8-15 ms chuffs at 12-34 Hz, decaying 0.3-0.6 s.
 *   PUSHH (lift, BOV kits)    - vented burst, bandpass sweeping 6k -> 2k, ~110 ms.
 *
 * Stage sets the character: 1 small (fast spool, high vowel, flutter only),
 * 2 mid (small valve: short flutter + modest PUSHH), 3 big (slow spool, deep
 * vowel, big PUSHH). kit_hash jitters the vowel/whistle so every turbo differs.
 */
#ifndef GT4_SOUND_TURBO_H
#define GT4_SOUND_TURBO_H

typedef struct gt4_turbo_synth {
    int stage;            /* 1..3 */
    int valve;            /* 0 none (surge), 1 small BOV, 2 big BOV */
    float spool;          /* seconds to build boost */
    float bmax;           /* peak boost, 0..1.25 */
    float formant;        /* Hz, intake vowel */
    float whistle_hz;     /* blade-pass centre */
    float sr;
    float boost;
    float th_prev;
    float s_low, s_band, s_q;   /* suction SVF */
    float c_low, c_band;        /* chuff SVF (surge) */
    float chp_x, chp_y;         /* chuff high-pass (kills the drum body) */
    float c_f;                  /* chuff centre Hz */
    float g_low, g_band, g_q;   /* event SVF (surge / BOV) */
    float w_phase;
    unsigned rng;
    float surge_left, surge_rate, chuff_phase, chuff_env, surge_amp;
    float surge_bf; /* boost at trigger: held so the train does not fade on its own */
    float surge_att;
    float chirp_phase, chirp_f, chuff_burst;
    float s_rate0, s_rate1, s_pitch0, s_pitch1, s_tone, s_noise, s_tau, s_burst;
    int flavor; float c_q;
    float bov_left, bov_len, bov_env;
} gt4_turbo_synth;

void gt4_turbo_init(gt4_turbo_synth *t, int stage, unsigned kit_hash, float sample_rate);
/* Add n mono samples of turbo layer into out. throttle 0..1, rpm engine rpm. */
void gt4_turbo_mix(gt4_turbo_synth *t, float throttle, int rpm, float *out, int n);

#endif
