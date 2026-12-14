/* The Sound Lab — bench renderer (docs/SOUND-LAB.md, slice S2).
 *
 * No car, no track, no guest memory, no audio device: one engine bank's layers
 * driven at a chosen rpm through the same ENGN control the race uses
 * (gt4_engine_control_step_ex) and the same SPU voices (gt4_spu_voice_render),
 * written to a WAV. Centre pan, no reverb, group volume 0x3fff.
 */
#include "sound_lab.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "race_sound.h"
#include "spu.h"
#include "vol.h"

#define SL_RATE 48000
#define SL_TICK 800 /* 60 Hz */
#define SL_FULL 0x1800 /* bench level: the engine alone, below clipping */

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
                    float seconds, const char *out, int trace)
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
    gt4_spu_voice voice[2];
    memset(voice, 0, sizeof voice);
    int prev_layer[2] = {-1, -1};
    int voiced[2] = {0, 0};
    size_t at = 0;
    unsigned ticks = (unsigned)(seconds * 60.f + 0.5f);
    printf("sound bench: id %05u variant %d rpm %d -> %d, %.1f s, %u layers, %s\n", id, variant,
           rpm0, rpm1, seconds, bank->count, out);
    for (unsigned t = 0; t < ticks && at < frames; t++) {
        float u = ticks > 1 ? (float)t / (float)(ticks - 1) : 0.f;
        int rpm = (int)(rpm0 + (rpm1 - rpm0) * u);
        gt4_engine_control_step_ex(bank, &ctl, rpm, SL_FULL, SL_FULL, sine, voiced);
        for (int k = 0; k < 2; k++) {
            gt4_engine_voice *c = ctl.voice + k;
            if (c->layer < 0) {
                if (voiced[k]) {
                    gt4_spu_key_off(voice + k);
                    voiced[k] = 0;
                }
                continue;
            }
            if (c->layer != prev_layer[k] || !voiced[k]) {
                if (voiced[k])
                    gt4_spu_key_off(voice + k);
                memset(voice + k, 0, sizeof voice[k]);
                voice[k].wave = &bank->layers[c->layer].sample.wave;
                voice[k].adsr1 = 3;
                voice[k].adsr2 = 0xa;
                gt4_spu_key_on(voice + k);
                prev_layer[k] = c->layer;
                voiced[k] = 1;
                if (trace)
                    printf("  t=%.2f voice %d -> layer %d (rpm %d, pitch %u)\n", (float)t / 60.f,
                           k, c->layer, rpm, c->pitch);
            }
            voice[k].pitch = (uint16_t)c->pitch;
            voice[k].voll = c->left;
            voice[k].volr = c->right;
            voice[k].reverb = 0;
        }
        size_t n = frames - at < SL_TICK ? frames - at : SL_TICK;
        int32_t dry[SL_TICK * 2] = {0}, wet[SL_TICK * 2] = {0};
        for (int k = 0; k < 2; k++)
            if (voiced[k])
                gt4_spu_voice_render(voice + k, dry, wet, (int)n);
        for (size_t i = 0; i < n * 2; i++) {
            int32_t v = dry[i];
            pcm[at * 2 + i] = (int16_t)(v < -32768 ? -32768 : v > 32767 ? 32767 : v);
        }
        at += n;
    }
    int ok = write_wav(out, pcm, frames);
    printf("sound bench: wrote %s (%zu frames, %s)\n", out, frames, ok ? "ok" : "FAILED");
    free(pcm);
    gt4_engine_bank_close(bank);
    return ok ? 0 : 1;
}
