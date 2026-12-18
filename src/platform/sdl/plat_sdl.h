/* SDL-specific extras the app uses until input moves behind platform.h. */
#ifndef MOON_PLAT_SDL_H
#define MOON_PLAT_SDL_H

#include "platform/platform.h"

/* Desktop Input: confine only fullscreen mouse, never keyboard/Alt+Tab. */
void plat_sdl_confine_mouse(int enabled);
int plat_sdl_mouse_should_confine(int enabled, unsigned window_flags);


/* Deterministic command-line UI tests only; -1 restores interactive dialogs. */
void plat_sdl_dialog_answer(int answer);
int plat_sdl_get_dialog_answer(void);
/* PC transport preroll: publish at least the frames consumed on attachment. */
enum { PLAT_SDL_MUSIC_PREROLL = 8192 };
unsigned plat_sdl_audio_underruns(void);
/* True until the device has consumed the authored fade duration. */
int plat_sdl_music_fading(void);

unsigned plat_sdl_menu_buttons(void);
unsigned plat_sdl_menu_directions(int desktop_keys);
/* RGBA pixels of the current frame (before present), top row first; the
   caller frees them. Size of the window's drawable. */
unsigned char *plat_sdl_read_pixels(int *width, int *height);
unsigned char *
plat_sdl_read_view(int *width, int *height); /* the game's area only, without the window's bars */

/* SDL's own types: the PC only. */
#ifndef MOON_DC
#include <SDL.h>
SDL_GameController *plat_sdl_pad(int index); /* borrowed until disconnect/shutdown */
/* the PS2 keysym an event stands for (the controller's L1/L2/R1/R2,
   Square and Select; the keyboard's Q/E held as L1/R1, Insert and
   Delete), 0 none; *release for its letting go */
int plat_sdl_ps2_key(const SDL_Event *e, int *release);
int plat_sdl_controller_key(const SDL_Event *event);
SDL_Window *plat_sdl_window(void);
#endif

#endif
