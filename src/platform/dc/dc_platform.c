/* Dreamcast pieces of the platform layer that are not stubs. */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "moon_pref.h"
#include "platform/platform.h"
#include "video_gl.h"

/* the depth convention render3d uses (the PVR's is 1/w, nearer greater) */
int gl_reversed_z = 1;

/* KOS's newlib has neither: files are written whole, nothing to sync */
int fsync(int fd)
{
    (void)fd;
    return 0;
}
struct utimbuf;
int utime(const char *path, const struct utimbuf *times)
{
    (void)path, (void)times;
    return 0;
}

/* photo travel's readbacks (no camera saving yet) */
int video_read_texture(const plat_texture *texture, uint8_t *rgba)
{
    (void)texture, (void)rgba;
    return 0;
}
float video_read_depth(int x, int y)
{
    (void)x, (void)y;
    return 1.0f;
}

/* The player's folder: /pc/user/ through dcload (the PC's pc/user/) until
   saves go to the VMU. malloc'd, as on the PC. */
char *moon_pref_path(void)
{
    return strdup("/pc/user/");
}
char *plat_pref_path_named(const char *org, const char *app)
{
    (void)org, (void)app;
    return moon_pref_path();
}

/* KOS's main thread has a small fixed stack and the game's main keeps
   large buffers on it: run the game on a thread with 1 MB of stack. */
int moon_main(int argc, char **argv);
struct main_args {
    int argc;
    char **argv;
    int result;
};
static void *game_thread(void *data)
{
    struct main_args *a = data;
    a->result = moon_main(a->argc, a->argv);
    return NULL;
}
int main(int argc, char **argv)
{
    /* tests: options to add, in /pc/shots/args.txt (--race-course tsukuba) */
    static char word[14][64], *args[17];
    FILE *f = fopen("/pc/shots/args.txt", "r");
    int n = 0;
    args[n++] = argc > 0 ? argv[0] : "MoonEngine";
    args[n++] = argc > 1 ? argv[1] : "/pc";
    for (int i = 0; f && i < 14 && fscanf(f, "%63s", word[i]) == 1; i++)
        args[n++] = word[i];
    if (f)
        fclose(f);
    struct main_args a = {n > 2 ? n : argc, n > 2 ? args : argv, 1};
    pthread_attr_t attr;
    pthread_t thread;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 1024 * 1024);
    if (pthread_create(&thread, &attr, game_thread, &a)) {
        printf("cannot start the game thread\n");
        return 1;
    }
    pthread_join(thread, NULL);
    pthread_attr_destroy(&attr);
    return a.result;
}
