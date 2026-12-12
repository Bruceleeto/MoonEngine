#ifndef MOON_WALL_MEDIA_H
#define MOON_WALL_MEDIA_H
#include <stddef.h>
#include <stdint.h>

/* Dev-only car-pixel screen: cars on a fixed grid, each cell one bit.
   No save, no menu, no options; the app supplies the PNG capture writer. */
typedef void (*bapple_capture_fn)(const char *path);
void wall_media_set_capture(bapple_capture_fn fn);

/* A packed BAD APPLE wall (docs/BAD-APPLE-FORMAT.md), read whole. */
typedef struct {
    unsigned cols, rows, fps, frames;
    size_t bytes, frame_bytes;
    uint8_t *file;
    int owned;
    char source[1500];
} bapple_pack;
/* 1 on success (prints the pack line); 0 on refusal (prints the reason). */
int bapple_pack_open(const char *path, bapple_pack *pack);
int bapple_pack_open_memory(const uint8_t *data, size_t size, bapple_pack *pack);
void bapple_pack_close(bapple_pack *pack);
/* 1 if the build, the mods folder or the exe has a wall. */
int wall_media_content_available(void);

/* pack_path NULL keeps the test pattern; otherwise the file's grid wins and
   freeze_frame >= 0 holds that frame instead of the clock. */
int wall_media_run(const char *disc, int cols, int rows, const char *code, const char *pattern,
                 const char *pack_path, int freeze_frame, double gap, int stretch_fit, int tiles_on,
                 double cell_scale, const char *shot, double shot_delay, int exit_on_escape);
/* The studio room's hidden egg: loop a pack full-window until ESC. */
int wall_media_easter_play(const char *disc, const char *pack_path);

/* The Jukebox egg drives the same wall from the song. `start` runs once, after
   the car/mesh are ready and just before the first wall frame; the clock returns
   song seconds (or a negative value while the first samples are not rendered),
   and ended says the audio reached EOF. start_offset is the first audible sample. */
/* Per-frame hint overlay: alpha is 1 while the leave hint is up, 0 otherwise.
   The app layer draws it; the player never touches the page's UI. */
typedef void (*bapple_hint_fn)(void *user, float alpha);
void wall_media_set_hint_hook(bapple_hint_fn fn, void *user);

typedef void (*bapple_audio_start_fn)(void *user);
typedef double (*bapple_audio_clock_fn)(void *user);
typedef int (*bapple_audio_ended_fn)(void *user);
void wall_media_audio_clock(bapple_audio_start_fn start, bapple_audio_clock_fn clock,
                          bapple_audio_ended_fn ended, void *user, double start_offset);
void wall_media_audio_clock_off(void);
/* 1 when the last easter wall was left with ESC/close, 0 when the song ended. */
int wall_media_easter_escaped(void);

#endif
