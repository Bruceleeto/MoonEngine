/* The turbo layer — see sound_turbo.h and sounds/SOUND-TURBO-STUDY.md. */
#include "sound_turbo.h"
#include <math.h>
#include <string.h>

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
            t->surge_rate = 50.f;
            t->surge_amp = 1.0f;
            t->surge_att = 0.f;
            t->surge_bf = t->boost / t->bmax;
            t->chuff_phase = 0.f;
            t->chuff_env = 1.f;
        } else if (t->valve == 1) {
            t->surge_left = 1.0f;
            t->surge_rate = 18.f + 8.f * (t->boost / t->bmax);
            t->surge_amp = 1.0f;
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
        float chigh = noise - clow - 0.77f * t->c_band; /* Q ~ 1.3 */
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

        /* SUTUTUTUTU — the prior-art recipe (rawcommit-dev/engine-sound-synth):
           bandpass 2.5 kHz Q1.3 + HP 500, a gate that is 45 % on / 12 % off,
           rate 22 Hz falling to 9 Hz, envelope tau 0.25-0.55 s, 6 ms attack. */
        if (t->surge_left > 0.f) {
            t->surge_left -= dt;
            if (t->surge_att < 1.f)
                t->surge_att += dt / 0.006f;
            t->chuff_phase += t->surge_rate * dt;
            if (t->chuff_phase >= 1.f)
                t->chuff_phase -= 1.f;
            t->surge_rate = fmaxf(38.f, t->surge_rate - 20.f * dt);
            float am = t->chuff_phase < 0.45f ? 1.f : 0.10f;
            t->chuff_env *= expf(-dt / (0.25f + 0.3f * t->surge_bf));
            float hp = 0.9365f * (t->chp_y + t->c_band - t->chp_x);
            t->chp_x = t->c_band;
            t->chp_y = hp;
            v += hp * t->surge_att * am * t->chuff_env * t->surge_amp * 1.6f * 1.2f;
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
