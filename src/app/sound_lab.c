/* The Sound Lab — bench renderer (sounds/SOUND-LAB.md, slice S2).
 *
 * No car, no track, no guest memory, no audio device: one engine bank's layers
 * driven at a chosen rpm through the same ENGN control the race uses
 * (gt4_engine_control_step_ex) and the same SPU voices (gt4_spu_voice_render),
 * written to a WAV. Centre pan, no reverb, group volume 0x3fff.
 */
#include "sound_lab.h"
#include "sound_turbo.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "race_sound.h"
#include "spu.h"
#include "vol.h"

#define SL_RATE 48000
#define SL_TICK 800 /* 60 Hz */
#define SL_FULL 0x0600 /* bench level: the engine alone, ~-12 dBFS, no clipping */
#define SL_TURBO_GAIN 9000.f /* the synthesized turbo layer, under the engine */

static void put16(FILE *f, unsigned v)
{
    fputc(v & 0xff, f);
    fputc((v >> 8) & 0xff, f);
}
static void put32(FILE *f, unsigned v)
{
    put16(f, v & 0xffff);
    put16(f, (v >> 16) & 0xffff);
}

static int write_wav(const char *path, const int16_t *pcm, size_t frames)
{
    FILE *f = fopen(path, "wb");
    if (!f)
        return 0;
    unsigned bytes = (unsigned)(frames * 2 * 2);
    fwrite("RIFF", 1, 4, f);
    put32(f, 36 + bytes);
    fwrite("WAVEfmt ", 1, 8, f);
    put32(f, 16);
    put16(f, 1); /* PCM */
    put16(f, 2); /* stereo */
    put32(f, SL_RATE);
    put32(f, SL_RATE * 4);
    put16(f, 4);
    put16(f, 16);
    fwrite("data", 1, 4, f);
    put32(f, bytes);
    fwrite(pcm, 4, frames, f);
    fclose(f);
    return 1;
}

int sound_lab_bench(const char *disc, unsigned id, int variant, int rpm0, int rpm1,
                    float seconds, const char *out, const char *mode, int trace)
{
    const char *err = NULL;
    gt4_vol *vol = gt4_vol_open(disc, &err);
    if (!vol) {
        fprintf(stderr, "sound bench: cannot open disc: %s\n", err ? err : "?");
        return 1;
    }
    gt4_engine_bank *bank = gt4_engine_bank_open(vol, id, variant);
    if (!bank || !bank->count) {
        fprintf(stderr, "sound bench: bank %05u variant %d has no layers\n", id, variant);
        if (bank)
            gt4_engine_bank_close(bank);
        return 1;
    }
    if (seconds <= 0.f || seconds > 30.f)
        seconds = 4.f;
    size_t frames = (size_t)(seconds * SL_RATE);
    int16_t *pcm = calloc(frames * 2, sizeof *pcm);
    if (!pcm) {
        gt4_engine_bank_close(bank);
        return 1;
    }
    static int16_t sine[4096];
    for (int i = 0; i < 4096; i++)
        sine[i] = (int16_t)(32767.0 * sin(6.283185307179586 * i / 4096.0));
    gt4_engine_control ctl;
    gt4_engine_control_init(&ctl);
    /* The control swaps a continuing layer between its two slots, so a bench must
       follow the LAYER, not the slot: one SPU voice per sounding layer, keyed off
       only when that layer stops (release, not a cut). Hard re-keying per slot was
       what made the sweep go "weeu weeu" with a click at every boundary. */
    struct {
        int layer; /* -1 free */
        gt4_spu_voice v;
        int sounding; /* keyed on */
        float left;   /* seconds since key off */
    } act[2] = {{-1, {0}, 0, 0.f}, {-1, {0}, 0, 0.f}};
    int voiced[2] = {0, 0};
    size_t at = 0;
    unsigned ticks = (unsigned)(seconds * 60.f + 0.5f);
    /* GEARS (the captain, 2026-12-14: "I want both automatic and manual shifting. Using a
       button"): `auto` pulls 1st..6th and shifts at the redline; `shift=<t>,<t>,...` is a
       manual run, one press at each time (the panel's SHIFT button will use this). The
       ratios are a six-speed like the R34's own gearbox row; the shift drops rpm by
       ratio[old]/ratio[new], and the engine sound simply follows rpm. */
    static const float ratios[6] = {3.31f, 2.05f, 1.42f, 1.09f, 0.86f, 0.69f};
    int gear_mode = 0, gear = 0;
    float shift_at[16];
    int shifts = 0;
    if (mode && !strcmp(mode, "auto"))
        gear_mode = 1;
    else if (mode && !strcmp(mode, "turbo"))
        gear_mode = 3;
    else if (mode && !strncmp(mode, "shift=", 6)) {
        gear_mode = 2;
        const char *p = mode + 6;
        while (*p && shifts < 16) {
            shift_at[shifts++] = (float)atof(p);
            const char *c = strchr(p, ',');
            if (!c)
                break;
            p = c + 1;
        }
    }
    gt4_turbo_synth turbo;
    int turbo_on = variant >= 4; /* turbo banks: 4..7 */
    if (turbo_on)
        gt4_turbo_init(&turbo, variant - 3, 21609u * 7u + (unsigned)variant, (float)SL_RATE);
    float rpmf = (float)rpm0;
    /* GT4's own auto rule (gearbox.c auto_gear): shift when the engine reaches the
       shift rpm for the throttle, and the engine falls to the next gear's rpm over a
       clutch time - not in one sample. That instant step was the "not smooth" part. */
    float shift_timer = 0.f, shift_from = 0.f, shift_to = 0.f;
    const float SHIFT_TIME = 0.18f;
    /* THE GEARBOX CLUNK: GT4's banks carry no mechanical shift sound, so this is ours -
       a 90 ms driveline thump (65 Hz body + a noise tick) fired on the shift edge, mixed
       under the engine at -10 dB. */
    int clunk_left = 0;
    const int CLUNK_LEN = (int)(0.09f * SL_RATE);
    uint32_t clunk_seed = 0x9e3779b9u;
    int32_t clunk_v = 0;
    printf("sound bench: id %05u variant %d rpm %d -> %d, %.1f s, %u layers, %s%s%s\n", id,
           variant, rpm0, rpm1, seconds, bank->count, out, gear_mode ? " " : "",
           gear_mode == 1 ? "auto-gears" : gear_mode == 2 ? "manual-shifts" : "");
    for (unsigned t = 0; t < ticks && at < frames; t++) {
        float u = ticks > 1 ? (float)t / (float)(ticks - 1) : 0.f;
        float time = (float)t / 60.f;
        int rpm = (int)(rpm0 + (rpm1 - rpm0) * u);
        float throttle = 1.f;
        if (gear_mode == 3) { /* the turbo test: hold, lift, hold */
            float dur = seconds > 0.1f ? seconds : 7.f;
            if (time < dur * 0.45f) {
                throttle = 1.f;
                rpmf = rpm0 + (rpm1 - rpm0) * (time / (dur * 0.45f));
            } else if (time < dur * 0.62f) {
                throttle = 0.f;
                rpmf = rpm0 + (rpm1 - rpm0) * 0.78f;
            } else {
                throttle = 1.f;
                rpmf = rpm0 + (rpm1 - rpm0) * (0.78f + 0.22f * (time - dur * 0.62f) / (dur * 0.38f));
            }
            rpm = (int)rpmf;
        } else if (gear_mode) {
            /* a full-throttle pull. A shift is a real clutch event, not a cut: the
               throttle drops (the engine goes quiet and the intake shuts), the revs fall
               to the next gear's rpm over the clutch time, then the throttle comes back. */
            if (shift_timer > 0.f) {
                shift_timer -= 1.f / 60.f;
                float k = 1.f - fmaxf(0.f, shift_timer) / SHIFT_TIME;
                rpmf = shift_from + (shift_to - shift_from) * k;
                throttle = 0.05f + 0.35f * k; /* off-throttle most of the shift */
            } else {
                float rate = 3300.f * (ratios[gear] / ratios[0]);
                rpmf += rate / 60.f * throttle;
                int shift_now = 0;
                if (gear_mode == 1 && rpmf >= 7300.f && gear < 5)
                    shift_now = 1;
                else if (gear_mode == 2 && shifts > 0 && time >= shift_at[0]) {
                    for (int k = 1; k < shifts; k++)
                        shift_at[k - 1] = shift_at[k];
                    shifts--;
                    if (gear < 5)
                        shift_now = 1;
                }
                if (shift_now) {
                    float before = rpmf;
                    gear++;
                    shift_from = rpmf;
                    shift_to = rpmf * ratios[gear] / ratios[gear - 1];
                    shift_timer = SHIFT_TIME;
                    clunk_left = CLUNK_LEN;
                    if (trace)
                        printf("  t=%.2f shift%s -> gear %d (%.0f -> %.0f rpm over %.0f ms)\n", time,
                               gear_mode == 2 ? " (button)" : "", gear + 1, before, shift_to,
                               SHIFT_TIME * 1000.f);
                }
            }
            rpm = (int)rpmf;
        }
        int16_t vol = (int16_t)(SL_FULL * (0.35f + 0.65f * throttle));
        gt4_engine_control_step_ex(bank, &ctl, rpm, vol, vol, sine, voiced);
        int want[2] = {ctl.voice[0].layer, ctl.voice[1].layer};
        for (int k = 0; k < 2; k++) {
            if (want[k] < 0)
                continue;
            int slot = -1;
            for (int s = 0; s < 2; s++)
                if (act[s].layer == want[k])
                    slot = s;
            if (slot < 0) { /* take a free slot, else the one NOT wanted this tick */
                for (int s = 0; s < 2; s++)
                    if (act[s].layer < 0)
                        slot = s;
                if (slot < 0)
                    for (int s = 0; s < 2; s++)
                        if (act[s].layer != want[0] && act[s].layer != want[1])
                            slot = s;
                if (slot < 0)
                    continue;
                if (act[slot].sounding)
                    gt4_spu_key_off(&act[slot].v);
                memset(&act[slot].v, 0, sizeof act[slot].v);
                act[slot].layer = want[k];
                act[slot].v.wave = &bank->layers[want[k]].sample.wave;
                act[slot].v.adsr1 = 3;
                act[slot].v.adsr2 = 0xa;
                gt4_spu_key_on(&act[slot].v);
                act[slot].sounding = 1;
                act[slot].left = 0.f;
                if (trace)
                    printf("  t=%.2f layer %d on (rpm %d, pitch %u)\n", (float)t / 60.f, want[k],
                           rpm, ctl.voice[k].pitch);
            }
            gt4_engine_voice *c = ctl.voice + k;
            act[slot].v.pitch = (uint16_t)c->pitch;
            act[slot].v.voll = c->left;
            act[slot].v.volr = c->right;
            act[slot].v.reverb = 0;
        }
        for (int s = 0; s < 2; s++) { /* a layer that stopped: release, then free */
            if (act[s].layer < 0)
                continue;
            int still = act[s].layer == want[0] || act[s].layer == want[1];
            if (!still && act[s].sounding) {
                gt4_spu_key_off(&act[s].v);
                act[s].sounding = 0;
                act[s].left = 0.f;
            }
            if (!act[s].sounding) {
                act[s].left += (float)SL_TICK / SL_RATE;
                if (act[s].left > 0.4f)
                    act[s].layer = -1; /* released long enough */
            }
        }
        size_t n = frames - at < SL_TICK ? frames - at : SL_TICK;
        int32_t dry[SL_TICK * 2] = {0}, wet[SL_TICK * 2] = {0};
        for (int s = 0; s < 2; s++)
            if (act[s].layer >= 0)
                gt4_spu_voice_render(&act[s].v, dry, wet, (int)n);
        float tmono[SL_TICK] = {0};
        if (turbo_on)
            gt4_turbo_mix(&turbo, throttle, rpm, tmono, (int)n);
        for (size_t i = 0; i < n * 2; i++) {
            int32_t v = dry[i];
            v += (int32_t)(tmono[i >> 1] * SL_TURBO_GAIN);
            if (clunk_left > 0 && (i & 1) == 0) { /* one clunk sample per frame */
                float tt = (float)(CLUNK_LEN - clunk_left) / SL_RATE;
                float env = expf(-tt * 42.f);
                clunk_seed = clunk_seed * 1664525u + 1013904223u;
                float noise = (float)((clunk_seed >> 9) & 0xffff) / 32768.f - 1.f;
                float thump = env * (0.55f * sinf(6.2831853f * 62.f * tt) + 0.18f * noise);
                clunk_v = (int32_t)(thump * 9000.f);
                clunk_left--;
            }
            int32_t o = v + clunk_v;
            pcm[at * 2 + i] = (int16_t)(o < -32768 ? -32768 : o > 32767 ? 32767 : o);
        }
        at += n;
    }
    int ok = write_wav(out, pcm, frames);
    printf("sound bench: wrote %s (%zu frames, %s)\n", out, frames, ok ? "ok" : "FAILED");
    free(pcm);
    gt4_engine_bank_close(bank);
    return ok ? 0 : 1;
}
