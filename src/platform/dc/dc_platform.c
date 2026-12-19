/* Dreamcast pieces of the platform layer that are not stubs. */
#include <kos/thread.h>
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
   saves go to the VMU; /ram/ when started from a disc (make cdi), lost at
   power off. malloc'd, as on the PC. */
char *moon_pref_path(void)
{
    return strdup(dc_user_dir);
}
char *plat_pref_path_named(const char *org, const char *app)
{
    (void)org, (void)app;
    return moon_pref_path();
}

/* KOS's main thread has a small fixed stack and the game's main keeps
   large buffers on it: run the game on a thread with DC_STACK_BYTES of it. */
int moon_main(int argc, char **argv);
struct main_args {
    int argc;
    char **argv;
    int result;
};
/* The most stack the game has used so far, of *size: what of the pattern laid
   down at its start is gone. 0 in the simulator. */
#ifndef MOON_DCSIM
#define STACK_MARK 0x5aa5c33cu
static const uint32_t *stack_base;
static unsigned stack_size;
static __attribute__((noinline)) void mark_stack(void)
{
    const kthread_t *t = thd_get_current();
    uint32_t here, *at = t->stack;
    stack_base = at;
    stack_size = (unsigned)t->stack_size;
    while (at < &here - 64)
        *(volatile uint32_t *)at++ = STACK_MARK;
}
#endif
unsigned dc_stack_used(unsigned *size)
{
#ifdef MOON_DCSIM
    *size = 0;
    return 0;
#else
    unsigned n = 0;
    while (n < stack_size / 4 && stack_base[n] == STACK_MARK)
        n++;
    *size = stack_size;
    return stack_size - n * 4;
#endif
}
static void *game_thread(void *data)
{
    struct main_args *a = data;
#ifndef MOON_DCSIM
    mark_stack();
#endif
    a->result = moon_main(a->argc, a->argv);
    return NULL;
}
int main(int argc, char **argv)
{
    /* tests: options to add, in /pc/shots/args.txt (--race-course tsukuba) */
    /* the data: /pc through dcload, else /cd (a disc from make cdi) */
    static char word[14][64], *args[17];
    const char *root = "/pc";
    FILE *f = fopen("/pc/vol.lst", "r");
    if (!f && (f = fopen("/cd/vol.lst", "r"))) {
        root = "/cd";
        dc_user_dir = "/ram/";
    }
    if (f)
        fclose(f);
    printf("data: %s, player's files %s\n", root, dc_user_dir);
    char opts[64];
    snprintf(opts, sizeof opts, "%s/shots/args.txt", root);
    f = fopen(opts, "r");
    int n = 0;
    args[n++] = argc > 0 ? argv[0] : "MoonEngine";
    args[n++] = argc > 1 ? argv[1] : (char *)root;
    for (int i = 0; f && i < 14 && fscanf(f, "%63s", word[i]) == 1; i++)
        args[n++] = word[i];
    if (f)
        fclose(f);
    struct main_args a = {n, args, 1};
    pthread_attr_t attr;
    pthread_t thread;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, DC_STACK_BYTES);
    if (pthread_create(&thread, &attr, game_thread, &a)) {
        printf("cannot start the game thread\n");
        return 1;
    }
    pthread_join(thread, NULL);
    pthread_attr_destroy(&attr);
    return a.result;
}
