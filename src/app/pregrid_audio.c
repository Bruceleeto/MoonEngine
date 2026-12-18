/* PCM stream bridge: quick-arcade.ad L159, 0023E740 and 0045FFF8.
   Keep it independent of the menu MIDI worker: these files live in /bgm. */
#include "platform/plat_thread.h"
#include "pregrid_audio.h"
#include "music_override.h"
#include "pcm_music.h"
#include "platform/platform.h"
#include "platform/switch_profile.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct pregrid_audio {
    const char *disc;
    gt4_pcm_music *pcm;
    plat_thread *thread;
    plat_atomic ready, volume, ended, paused, custom_context;
    char group[64], worker_group[64], loaded_group[64];
    int selected, repeat, worker_selected, worker_repeat;
    unsigned serial;
    uint32_t random_state, pending_random, worker_random;
    unsigned request, worker_request, sequence;
    int wanted, playing;
};
static void render(int16_t *out, int frames, void *user)
{
    pregrid_audio *p = user;
    /* Menu songs belong only to the map MIDI producer, never menu PCM. */
    if(plat_atomic_get(&p->custom_context)>0 && (p->repeat || plat_atomic_get(&p->custom_context)==3 || !strcmp(p->group,"racing") || !strcmp(p->group,"replay_theater")) && moon_music_override_render(plat_atomic_get(&p->custom_context),out,frames,plat_atomic_get(&p->volume),plat_atomic_get(&p->paused)))return;
    if (plat_atomic_get(&p->paused)) {
        memset(out, 0, (size_t)frames * 4);
        return;
    } /* sound.pauseStream: held where it is */
    gt4_pcm_music_render(out, frames, p->pcm);
    if (gt4_pcm_music_ended(p->pcm))
        plat_atomic_set(&p->ended, 1);
    /* quick-arcade.ad L159 / 00180AA8 +0x78..+0xA4: saved raw /128. */
    int volume = plat_atomic_get(&p->volume);
    if (volume != 128)
        for (int i = 0; i < frames * 2; i++)
            out[i] = (int16_t)((int)out[i] * volume / 128);
}
static int prepare(void *user)
{
    SWP_CHECKPOINT("pregrid PCM worker begin");
    pregrid_audio *p = user;
    const char *error = NULL;
#ifdef MOON_DC
    gt4_vol *v = NULL; /* 11 MB of PCM, and no sound yet */
    (void)error;
#else
    gt4_vol *v = gt4_vol_open(p->disc, &error);
#endif
    unsigned count = v ? gt4_pcm_music_count(v, p->worker_group) : 0;
    unsigned sequence =
        count ? (p->worker_selected < 0 ? p->worker_random : (unsigned)p->worker_selected) % count
              : 0;
    /* The old callback has been detached before a new request starts.
       Reuse a decoded track when the original random selector picks it again. */
    if (!p->pcm || p->sequence != sequence || strcmp(p->loaded_group, p->worker_group) || !count) {
        gt4_pcm_music_close(p->pcm);
        p->pcm = NULL;
        if (count)
            p->pcm = gt4_pcm_music_open(v, p->worker_group, sequence);
    }
    SWP_CHECKPOINT("pregrid PCM decoded");
    p->sequence = sequence;
    snprintf(p->loaded_group, sizeof p->loaded_group, "%s", p->worker_group);
    gt4_pcm_music_once(p->pcm, !p->worker_repeat);
    if (v)
        gt4_vol_close(v);
    if (!p->pcm)
        fprintf(stderr, "music: cannot decode PCM/%s\n", p->worker_group);
    plat_atomic_set(&p->ready, 1);
    SWP_CHECKPOINT("pregrid PCM worker ready");
    return 0;
}
pregrid_audio *pregrid_audio_create(const char *disc)
{
    pregrid_audio *p = calloc(1, sizeof *p);
    if (p)
        p->disc = disc;
    return p;
}
void pregrid_audio_update(pregrid_audio *p, const char *group, int volume, uint32_t clock)
{
    pregrid_audio_update_ex(p, group, volume, clock, -1, 1, 0);
}
void pregrid_audio_context(pregrid_audio *p,int context)
{if(p)plat_atomic_set(&p->custom_context,context);}
void pregrid_audio_pause(pregrid_audio *p, int paused)
{
    if (p)
        plat_atomic_set(&p->paused, paused != 0);
}
int pregrid_audio_playing(pregrid_audio *p)
{
    return p && p->wanted &&
           ((!p->playing && (p->thread || p->worker_request != p->request)) ||
            (p->playing && !plat_atomic_get(&p->ended)));
}
int pregrid_audio_prepared(pregrid_audio *p)
{
    return p && p->wanted && p->request == p->worker_request && plat_atomic_get(&p->ready);
}
void pregrid_audio_update_ex(pregrid_audio *p, const char *group, int volume, uint32_t clock,
                             int sequence, int repeat, unsigned serial)
{
    pregrid_audio_update_gated(p, group, volume, clock, sequence, repeat, serial, 1);
}
void pregrid_audio_update_gated(pregrid_audio *p, const char *group, int volume, uint32_t clock,
                                int sequence, int repeat, unsigned serial, int publish)
{
    if (!p)
        return;
    int wanted = group && *group && strlen(group) < sizeof p->group;
    if (!wanted) {
        /* Owner check prevents this stream from stopping a movie or MIDI
           source which the destination menu has installed in the meantime. */
        if (p->playing)
            plat_audio_release_music(p);
        p->playing = 0;
        p->wanted = 0;
        return;
    }
    if (volume < 0)
        volume = 0;
    if (volume > 128)
        volume = 128;
    plat_atomic_set(&p->volume, volume);
    if (!p->wanted || strcmp(p->group, group) || p->selected != sequence || p->repeat != repeat ||
        p->serial != serial) {
        if (p->playing)
            plat_audio_release_music(p);
        p->playing = 0;
        snprintf(p->group, sizeof p->group, "%s", group);
        p->selected = sequence;
        p->repeat = repeat;
        p->serial = serial;
        p->wanted = 1;
        p->request++;
        /* 0045FFF8 +0x48, 00579330/00579358. A: PC clock replaces PS2 timer. */
        p->pending_random = gt4_pcm_music_random(&p->random_state, clock);
    }
    if (p->thread) {
        if (!plat_atomic_get(&p->ready))
            return;
        plat_thread_wait(p->thread, NULL);
        p->thread = NULL;
    }
    if (p->worker_request != p->request) {
        p->worker_request = p->request;
        p->worker_random = p->pending_random;
        snprintf(p->worker_group, sizeof p->worker_group, "%s", p->group);
        p->worker_selected = p->selected;
        p->worker_repeat = p->repeat;
        plat_atomic_set(&p->ready, 0);
        p->thread = plat_thread_create(prepare, "pregrid PCM preparation", p);
        if (!p->thread)
            fprintf(stderr, "music: cannot start PCM worker\n");
        return;
    }
    if (p->playing && !plat_audio_music_owned(p)) {
        /* Something else took the music output (another stream, a movie, a menu
           track): this stream thought it was still playing and stayed silent.
           Publish again below. */
        fprintf(stderr, "music: PCM/%s lost the music output; taking it back\n", p->loaded_group);
        p->playing = 0;
    }
    if (!publish && p->playing) {
        printf("music: PCM/%s held while the screen loads\n", p->loaded_group);
        plat_audio_release_music(p);
        p->playing = 0;
    }
    if (publish && !p->playing && plat_atomic_get(&p->ready) && p->pcm) {
        gt4_pcm_music_rewind(p->pcm);
        plat_atomic_set(&p->ended, 0);
        p->playing = plat_audio_set_music(render, p) == 0;
        if (p->playing) {
            printf("music: PCM/%s sequence=%u, 48000 Hz\n", p->loaded_group, p->sequence);
            fflush(stdout);
        }
    }
}
void pregrid_audio_close(pregrid_audio *p)
{
    if (!p)
        return;
    if (p->playing)
        plat_audio_release_music(p);
    if (p->thread)
        plat_thread_wait(p->thread, NULL);
    gt4_pcm_music_close(p->pcm);
    free(p);
}
