#ifndef MOON_SOUND_LAB_H
#define MOON_SOUND_LAB_H
/* Bench renderer for the Sound Lab: one engine bank, a chosen rpm sweep,
   rendered offline to a WAV. See sounds/SOUND-LAB.md (slice S2). */
int sound_lab_bench(const char *disc, unsigned id, int variant, int rpm0, int rpm1,
                    float seconds, const char *out, const char *mode, int trace);
#endif
