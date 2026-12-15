/* The turbo layer — see sound_turbo.h and sounds/SOUND-TURBO-STUDY.md. */
#include "sound_turbo.h"
#include <math.h>
#include <string.h>
#include <stdlib.h>

static float clampf(float v, float a, float b) { return v < a ? a : v > b ? b : v; }

static float turbo_rand(gt4_turbo_synth *t) /* 0..1 */
{
    t->rng ^= t->rng << 13;
    t->rng ^= t->rng >> 17;
    t->rng ^= t->rng << 5;
    return (float)(t->rng & 0xffff) / 65535.f;
}

void gt4_turbo_init(gt4_turbo_synth *t, int stage, unsigned kit_hash, float sample_rate)
{
    memset(t, 0, sizeof *t);
    t->stage = stage < 1 ? 1 : stage > 3 ? 3 : stage;
    t->sr = sample_rate > 0.f ? sample_rate : 48000.f;
    /* stage table (SOUND-TURBO-STUDY.md §3b) */
    static const float spool[3] = {0.18f, 0.32f, 0.50f};
    static const float bmax[3] = {0.55f, 0.85f, 1.25f};
    static const float formant[3] = {1500.f, 1050.f, 720.f};
    static const float whistle[3] = {7800.f, 5600.f, 3300.f};
    static const int valve[3] = {0, 1, 2};
    t->spool = spool[t->stage - 1];
    t->bmax = bmax[t->stage - 1];
    t->valve = valve[t->stage - 1];
    /* per-kit jitter: +-8 % vowel, +-10 % whistle (every turbo has its own voice) */
    float j = (float)(kit_hash % 1000u) / 1000.f;      /* 0..1 */
    float k = (float)((kit_hash / 1000u) % 1000u) / 1000.f;
    t->formant = formant[t->stage - 1] * (0.92f + 0.16f * j);
    t->whistle_hz = whistle[t->stage - 1] * (0.90f + 0.20f * k);
    t->rng = kit_hash ? kit_hash : 0x1234567u;
    /* flutter flavors (MOON_TURBO_FLAVOR=1..5) - rate0->rate1 Hz, pitch0->pitch1 Hz,
       tone/noise mix, train tau, burst decay */
    static const float FL[11][8] = {
        { 9.f, 13.f, 1500.f, 900.f, 1.00f, 0.35f, 0.45f, 0.012f}, /* 1 WattGrowl: rising rate, falling note */
        {24.f, 11.f, 1500.f, 900.f, 1.00f, 0.50f, 0.45f, 0.012f}, /* 2 SpartanEngine: up to 34 then slew to 11 */
        {12.f, 16.f, 1400.f, 800.f, 1.00f, 0.00f, 0.45f, 0.010f}, /* 3 pure tone chops */
        {16.f, 22.f, 1800.f,1100.f, 0.80f, 0.70f, 0.40f, 0.010f}, /* 4 tone + more air */
        {20.f, 30.f, 2200.f,1400.f, 1.00f, 0.30f, 0.40f, 0.008f}, /* 5 high and fast */
        {12.f, 16.f, 1800.f,1600.f, 0.00f, 1.00f, 0.40f, 0.020f}, /* 6 pure noise chops, silence between */
        {18.f, 24.f, 2600.f,2200.f, 0.00f, 1.00f, 0.35f, 0.012f}, /* 7 brighter, faster noise chops */
        {11.f, 13.f, 4200.f,4000.f, 0.00f, 1.00f, 0.45f, 0.040f}, /* 8 SIBILANT: long airy "su" hiss, hard cut, gap */
        {14.f, 16.f, 6000.f,5600.f, 0.00f, 1.00f, 0.40f, 0.030f}, /* 9 brighter/faster "su" */
        {16.f, 16.f, 2800.f,2000.f, 0.65f, 1.00f, 0.80f, 0.020f}, /* 10 guide: Q5 bandpass 2.8k, 16 Hz, -30% gain/pulse, tone drops */
        {16.f, 16.f, 3200.f,2200.f, 0.35f, 1.00f, 0.80f, 0.020f}, /* 11 guide, less tone */
    };
    int fl = 1;
    const char *e = getenv("MOON_TURBO_FLAVOR");
    if (e) fl = atoi(e);
    if (fl < 1) fl = 1;
    if (fl > 11)
        fl = 11;
    t->flavor = fl;
    t->c_q = 0.77f;
    if (fl >= 8) {
        t->c_f = FL[fl - 1][2];
        t->c_q = 1.35f;
    }
    if (fl >= 10) {
        t->c_f = 2500.f;
        t->c_q = 0.20f;
    }
    if (fl == 11)
        t->c_f = 3200.f;
    t->s_rate0 = FL[fl-1][0]; t->s_rate1 = FL[fl-1][1];
    t->s_pitch0 = FL[fl-1][2]; t->s_pitch1 = FL[fl-1][3];
    t->s_tone = FL[fl-1][4]; t->s_noise = FL[fl-1][5];
    t->s_tau = FL[fl-1][6]; t->s_burst = FL[fl-1][7];
    t->s_q = 0.45f;
    t->g_q = 0.55f;
    /* the "tsu" of a chuff is a bright airy chirp, not a click: 2.8x the vowel
       (4 kHz on stage 1) so the train reads "sututut", not "tukutuku" */
    t->c_f = 3800.f;
    t->g_q = 1.05f;
}

void gt4_turbo_mix(gt4_turbo_synth *t, float throttle, int rpm, float *out, int n)
{
    const float dt = 1.f / t->sr;
    throttle = clampf(throttle, 0.f, 1.f);
    float flow = clampf((float)rpm / 2500.f, 0.f, 1.f);
    float target = t->bmax * throttle * flow;
    /* spool / decay (this call is a whole block, so step over n samples) */
    const float dtb = (float)n / t->sr;
    if (throttle > 0.05f)
        t->boost += (target - t->boost) * clampf(dtb / (t->spool * 0.5f), 0.f, 1.f);
    else
        t->boost -= t->boost * clampf(dtb / 0.18f, 0.f, 1.f);
    if (t->boost < 0.f)
        t->boost = 0.f;

    /* lift edge: surge (no valve) or PUSHH (valve fitted) */
    if (t->th_prev > 0.30f && throttle < 0.05f && t->boost > 0.30f) {
        if (t->valve == 0) {
            t->surge_left = 1.2f;
            t->surge_rate = t->s_rate0;
            t->chirp_f = t->s_pitch0;
            t->chuff_burst = 1.f;
            t->surge_amp = 0.45f;
            t->surge_att = 0.f;
            t->surge_bf = t->boost / t->bmax;
            t->chuff_phase = 0.f;
            t->chuff_env = 1.f;
        } else if (t->valve == 1) {
            t->surge_left = 1.0f;
            t->surge_rate = 18.f + 8.f * (t->boost / t->bmax);
            t->surge_amp = 0.45f;
            t->surge_bf = t->boost / t->bmax;
            t->chuff_phase = 0.f;
            t->chuff_env = 0.9f;
            t->bov_left = t->bov_len = 0.16f;
            t->bov_env = 0.55f;
        } else {
            t->bov_left = t->bov_len = 0.30f;
            t->bov_env = 1.0f;
        }
    }
    t->th_prev = throttle;

    float sf = 2.f * sinf(3.14159265f * clampf(t->formant, 80.f, t->sr * 0.2f) / t->sr);
    float cf = 2.f * sinf(3.14159265f * clampf(t->c_f, 80.f, t->sr * 0.2f) / t->sr);
    float gf = 2.f * sinf(3.14159265f * clampf(t->formant * 1.15f, 80.f, t->sr * 0.2f) / t->sr);
    float bf = clampf(t->boost / t->bmax, 0.f, 1.f);

    for (int i = 0; i < n; i++) {
        float noise = turbo_rand(t) * 2.f - 1.f;
        /* suction SVF (bandpass) */
        float low = t->s_low + sf * t->s_band;
        float high = noise - low - t->s_q * t->s_band;
        t->s_low = low;
        t->s_band += sf * high;
        /* chuff SVF (surge) */
        float clow = t->c_low + cf * t->c_band;
        float chigh = noise - clow - t->c_q * t->c_band;
        t->c_low = clow;
        t->c_band += cf * chigh;
        /* event SVF — BOV sweep: 6 kHz down to 1.8 kHz across the burst */
        float gf2 = gf;
        if (t->bov_left > 0.f) {
            float bu = 1.f - clampf(t->bov_left / t->bov_len, 0.f, 1.f);
            float bf_hz = 6000.f + (1800.f - 6000.f) * bu;
            gf2 = 2.f * sinf(3.14159265f * clampf(bf_hz, 80.f, t->sr * 0.2f) / t->sr);
        }
        float glow = t->g_low + gf2 * t->g_band;
        float ghigh = noise - glow - t->g_q * t->g_band;
        t->g_low = glow;
        t->g_band += gf2 * ghigh;

        float v = 0.f;
        /* VRIUUUUUU: suction body + whistle */
        v += t->s_band * (throttle * (0.20f + 0.55f * bf)) * 0.55f;
        t->w_phase += 6.2831853f * t->whistle_hz * (0.55f + 0.45f * bf) * dt;
        if (t->w_phase > 6.2831853f)
            t->w_phase -= 6.2831853f;
        v += sinf(t->w_phase) * (0.06f * bf) * (0.3f + 0.7f * throttle);

        /* SUTUTUTUTU: a train of short PITCHED notes (the wheel's own tone, falling),
           noise on top, rate slewing as the pipe empties - see
           sounds/ENGINE-SOUND-RESEARCH.md (SpartanEngine, WattGrowl). */
        if (t->surge_left > 0.f) {
            t->surge_left -= dt;
            if (t->surge_att < 1.f)
                t->surge_att += dt / 0.006f;
            t->chuff_phase += t->surge_rate * dt;
            if (t->chuff_phase >= 1.f) {
                t->chuff_phase -= 1.f;
                if (t->flavor >= 10) { /* guide: each pulse -30 % and the rate slows 4 % */
                    t->chuff_burst *= 0.7f;
                    t->surge_rate *= 0.96f;
                } else {
                    t->chuff_burst = 0.7f + 0.3f * turbo_rand(t);
                }
            }
            t->surge_rate += (t->s_rate1 - t->surge_rate) * (dt / 0.25f);
            t->chirp_f += (t->s_pitch1 - t->chirp_f) * (dt / 0.25f);
            t->chirp_phase += 6.2831853f * t->chirp_f * dt;
            if (t->chirp_phase > 6.2831853f)
                t->chirp_phase -= 6.2831853f;
            t->chuff_burst *= expf(-dt / t->s_burst);
            t->chuff_env *= expf(-dt / t->s_tau);
            if (t->flavor == 8 || t->flavor == 9) {
                /* the "su": hiss ramps in over 15 ms, holds, then stops dead; gap after */
                float ph = t->chuff_phase, g;
                if (ph < 0.15f) g = ph / 0.15f;
                else if (ph < 0.50f) g = 1.f;
                else if (ph < 0.55f) g = (0.55f - ph) / 0.05f;
                else g = 0.f;
                v += t->c_band * g * t->chuff_env * t->surge_att * 0.10f;
            } else {
                float note = sinf(t->chirp_phase) * t->s_tone + t->c_band * t->s_noise;
                float gs = t->flavor >= 10 ? 0.45f : 1.0f;
                v += note * gs * t->chuff_burst * t->chuff_env * t->surge_att * t->surge_amp * 1.2f;
            }
        }
        /* PUSHH */
        if (t->bov_left > 0.f) {
            t->bov_left -= dt;
            float u = 1.f - clampf(t->bov_left / t->bov_len, 0.f, 1.f);
            float env = expf(-u * 3.0f) * (u < 0.04f ? u / 0.04f : 1.f);
            v += t->g_band * env * t->bov_env * 2.4f;
        }
        out[i] += v;
    }
}
