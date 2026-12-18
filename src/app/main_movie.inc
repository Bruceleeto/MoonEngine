#include "ipic.h"
#include "moon_pref.h"
typedef struct {
    gt4_vol *volume;
    gt4_ipic ipic;
    uint8_t *ipic_data, *ipic_pixels;
    plat_texture *poster;
    int poster_index;
    plat_thread *thread;
    plat_mutex *lock;
    plat_cond *wake;
    sdl_movie *decoder, *pending, *retired, *previous;
    uint64_t switched;
    char name[128], request[128];
    unsigned generation, completed, displayed, finish_notified;
    int stop, interlace, repeat, audio_track, seen, drawn, muted, failed, unavailable;
} movie_view;
static void movie_preload_ipic(movie_view *v)
{
#if !defined(__SWITCH__) || defined(MOON_SWITCH_MOVIES)
    /* Original: func_001FD528 +0x3C..0x68 loads the named .ipic archive.
       arcade.ad loadIpic("course") L30 preloads the menu movie pictures. */
    size_t size = 0;
    uint8_t *data = v->volume ? gt4_vol_read(v->volume, "/mpeg/main/course.ipic", &size) : NULL;
    gt4_ipic archive;
    if (!gt4_ipic_open(&archive, data, size)) {
        free(data);
        return;
    }
    uint8_t *pixels = sdl_movie_ipic_archive_decode(&archive);
    if (!pixels) {
        free(data);
        return;
    }
    plat_mutex_lock(v->lock);
    v->ipic = archive;
    v->ipic_data = data;
    v->ipic_pixels = pixels;
    plat_mutex_unlock(v->lock);
    fprintf(stderr, "movie: preloaded %u original menu pictures\n", archive.count);
#endif
}
/* R2 kill switch: with the linked decoder's first Android appearance under
   suspicion, the whole movie layer can be turned off without a rebuild.
   MOON_NO_MOVIES=1 in the environment, or an empty file
   <user root>/no-movies (on Android that is the reachable external root, so a
   file manager can drop it over USB), makes every MovieFace fall back to the
   authored poster -- or to nothing -- exactly as when a decoder fails to open.
   Documented in docs/reports/2026-10-18.md. */
static int moon_movies_disabled(void)
{
    static int cached = -1;
    if (cached < 0) {
        cached = getenv("MOON_NO_MOVIES") != NULL;
        if (!cached) {
            char path[1300];
            char *pref = moon_pref_path();
            if (pref) {
                snprintf(path, sizeof path, "%sno-movies", pref);
                FILE *file = fopen(path, "rb");
                if (file) {
                    cached = 1;
                    fclose(file);
                }
                free(pref);
            }
        }
        if (cached)
            fprintf(stderr,
                    "movie: disabled by MOON_NO_MOVIES=1 (or the no-movies file); the menu shows "
                    "posters only\n");
    }
    return cached;
}
static int movie_worker(void *arg)
{
    movie_view *v = arg;
    unsigned handled = 0;
    if (!moon_movies_disabled())
        movie_preload_ipic(v);
    for (;;) {
        plat_mutex_lock(v->lock);
        while (!v->stop && handled == v->generation && !v->retired)
            plat_cond_wait(v->wake, v->lock);
        sdl_movie *old = v->retired;
        v->retired = NULL;
        if (v->stop) {
            plat_mutex_unlock(v->lock);
            sdl_movie_close(old);
            break;
        }
        unsigned gen = v->generation;
        char name[128];
        strcpy(name, v->request);
        int interlace = v->interlace, repeat = v->repeat, audio_track = v->audio_track;
        plat_mutex_unlock(v->lock);
        sdl_movie_close(old);
        if (gen == handled)
            continue;
        sdl_movie *next = NULL;
#if (!defined(__SWITCH__) && !defined(MOON_DC)) || defined(MOON_SWITCH_MOVIES)
        if (!moon_movies_disabled() && *name && v->volume) {
            char path[160];
            size_t size = 0;
            snprintf(path, sizeof path, "/mpeg/main/%s.pss", name);
            uint8_t *data = gt4_vol_read(v->volume, path, &size);
            if (data) {
#ifdef MOON_SWITCH_MOVIES
                next = sdl_movie_open_owned(data, size, interlace, repeat, audio_track);
#else
                next = sdl_movie_open(data, size, interlace, repeat, audio_track);
                free(data);
#endif
            }
        }
#endif
        if (!next)
            fprintf(stderr, "movie: cannot load %s; skipping unavailable movie\n", name);
        plat_mutex_lock(v->lock);
        handled = gen;
        if (gen == v->generation) {
            old = v->pending;
            v->pending = next;
            v->completed = gen;
            v->failed = next == NULL;
            next = NULL;
        } else
            old = NULL;
        plat_mutex_unlock(v->lock);
        sdl_movie_close(old);
        sdl_movie_close(next);
    }
    return 0;
}
static movie_view *layer_movie;
/* The PS2 plays menu movies on one layer of the render context: a movie
   started by a page (TopRoot's start_game) keeps playing under pages pushed
   over it that have no MovieFace, seen through their translucent parts
   (GameRoot's mode selection). Only while the page playing it is still in
   the stack: CourseRoot's course preview must not stay behind MakerRoot,
   which replaced it (startPage). */
#include "menu_movie_layer.h"
static int draw_movie(void *user, const char *name, float x, float y, float w, float h,
                      float opacity, int interlace, int repeat, int audio_track);
static int draw_layer_movie(void *user, const char *name, float x, float y, float w, float h,
                            float opacity, int interlace, int repeat, int audio_track)
{
    movie_view *v = user;
    int muted = v->muted;
    v->muted = 1;
    int result = draw_movie(user, name, x, y, w, h, opacity, interlace, repeat, audio_track);
    v->muted = muted;
    return result;
}
static void movie_layer(menu *m)
{
    /* Pump the requested movie every frame, including decoder promotion and
       retirement. Comparing only its requested name used to stop pumping as
       soon as TopRoot was requested again: the CourseRoot decoder then stayed
       visible forever underneath GameRoot. */
    if (layer_movie)
        menu_movie_layer_draw(m, draw_layer_movie, layer_movie);
}

static void dialog_background(menu *m)
{
    ui_set_scene_renderer(menu_ui(m), draw_pregrid_face, NULL);
    menu_dialog_background_draw(m, draw_layer_movie, layer_movie);
}
static int draw_movie(void *user, const char *name, float x, float y, float w, float h,
                      float opacity, int interlace, int repeat, int audio_track)
{
    movie_view *v = user;
    v->seen = 1;
    if (moon_movies_disabled()) {
        v->unavailable = 1;
        v->generation = 1; /* makes the front-end's finish gate fire, as a failed decode does */
        return 0;
    }
    if (!v->thread || strlen(name) >= 100 || strchr(name, '/') || strchr(name, '\\')) {
        v->unavailable = 1;
        v->generation = 1;
        return 0;
    }
    plat_mutex_lock(v->lock);
    if (strcmp(v->name, name) || v->interlace != interlace || v->repeat != repeat ||
        v->audio_track != audio_track) {
        sdl_movie_audio(v->decoder, 0);
        sdl_movie_audio(v->previous, 0);
        snprintf(v->name, sizeof v->name, "%s", name);
        strcpy(v->request, v->name);
        v->interlace = interlace;
        v->repeat = repeat;
        v->audio_track = audio_track;
        v->generation++;
        plat_cond_signal(v->wake);
    }
    int poster_index = gt4_ipic_find(&v->ipic, name);
    const uint8_t *poster_pixels =
        poster_index >= 0 ? v->ipic_pixels + (size_t)poster_index * 640 * 448 * 4 : NULL;
    v->unavailable = v->completed == v->generation && v->failed;
    if (v->completed == v->generation && v->pending &&
        (sdl_movie_ready(v->pending) || sdl_movie_finished(v->pending)) && !v->retired &&
        !v->previous) {
        v->previous = v->decoder;
        v->decoder = v->pending;
        v->pending = NULL;
        v->displayed = v->generation;
        v->switched = plat_time_ns();
        sdl_movie_audio(v->decoder, !v->muted && audio_track > 0);
    }
    plat_mutex_unlock(v->lock);
    /* Only a visible MovieFace may enable movie audio. */
    sdl_movie_audio(v->decoder, v->displayed == v->generation && !v->muted && audio_track > 0);
    float blend = v->previous ? (float)((plat_time_ns() - v->switched) / 180000000.0) : 1;
    if (blend > 1)
        blend = 1;
    if (poster_pixels && (!v->poster || v->poster_index != poster_index)) {
        if (v->poster)
            plat_texture_update(v->poster, poster_pixels);
        else
            v->poster = plat_texture_create(640, 448, poster_pixels);
        v->poster_index = poster_index;
    }
    int has_poster = poster_pixels && v->poster;
    if (has_poster && (v->displayed != v->generation || v->previous)) {
        uint8_t tint[4] = {255, 255, 255, (uint8_t)(opacity * 255)};
        plat_draw_quad(v->poster, x, y, w, h, 0, 0, 1, 1, tint);
    } else if (v->previous)
        sdl_movie_draw(v->previous, x, y, w, h, opacity);
    int drawn = has_poster && v->displayed != v->generation
                    ? 1
                    : sdl_movie_draw(v->decoder, x, y, w, h, opacity * blend);
    /* An authored still is already a usable MovieFace. Waiting for the PSS
       decoder here made the outer loading gate consume course-card input. */
    v->drawn = has_poster || (drawn && v->displayed == v->generation && blend >= 1);
    if (v->previous && blend >= 1) {
        plat_mutex_lock(v->lock);
        if (!v->retired) {
            sdl_movie_release_texture(v->previous);
            v->retired = v->previous;
            v->previous = NULL;
            plat_cond_signal(v->wake);
        }
        plat_mutex_unlock(v->lock);
    }
    return drawn;
}
