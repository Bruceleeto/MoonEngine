/* Threads, locks and atomics for the game code: pthreads and C11 atomics,
   the same on Linux and on KallistiOS. Mutexes are recursive (the game's
   code relies on relocking from the same thread). */
#ifndef MOON_PLAT_THREAD_H
#define MOON_PLAT_THREAD_H

#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdlib.h>
#include "platform/platform.h"

typedef struct { atomic_int value; } plat_atomic;
/* set and add return the previous value */
static inline int plat_atomic_get(plat_atomic *a) { return atomic_load(&a->value); }
static inline int plat_atomic_set(plat_atomic *a, int v) { return atomic_exchange(&a->value, v); }
static inline int plat_atomic_add(plat_atomic *a, int v) { return atomic_fetch_add(&a->value, v); }

typedef pthread_mutex_t plat_mutex;
static inline plat_mutex *plat_mutex_create(void)
{
    plat_mutex *m = malloc(sizeof *m);
    pthread_mutexattr_t attr;
    if (!m)
        return NULL;
    pthread_mutexattr_init(&attr);
    pthread_mutexattr_settype(&attr, PTHREAD_MUTEX_RECURSIVE);
    if (pthread_mutex_init(m, &attr)) {
        free(m);
        m = NULL;
    }
    pthread_mutexattr_destroy(&attr);
    return m;
}
static inline int plat_mutex_lock(plat_mutex *m) { return m ? pthread_mutex_lock(m) : -1; }
static inline int plat_mutex_unlock(plat_mutex *m) { return m ? pthread_mutex_unlock(m) : -1; }
static inline void plat_mutex_destroy(plat_mutex *m)
{
    if (m) {
        pthread_mutex_destroy(m);
        free(m);
    }
}

typedef pthread_cond_t plat_cond;
static inline plat_cond *plat_cond_create(void)
{
    plat_cond *c = malloc(sizeof *c);
    if (c && pthread_cond_init(c, NULL)) {
        free(c);
        c = NULL;
    }
    return c;
}
static inline int plat_cond_wait(plat_cond *c, plat_mutex *m) { return pthread_cond_wait(c, m); }
static inline int plat_cond_signal(plat_cond *c) { return c ? pthread_cond_signal(c) : -1; }
static inline int plat_cond_broadcast(plat_cond *c) { return c ? pthread_cond_broadcast(c) : -1; }
static inline void plat_cond_destroy(plat_cond *c)
{
    if (c) {
        pthread_cond_destroy(c);
        free(c);
    }
}

typedef int (*plat_thread_fn)(void *data);
typedef struct plat_thread {
    pthread_t id;
    plat_thread_fn fn;
    void *data;
    int result;
} plat_thread;
static inline void *plat_thread_entry_(void *arg)
{
    plat_thread *t = arg;
    t->result = t->fn(t->data);
    return NULL;
}
/* name is for debuggers only; NULL on failure */
static inline plat_thread *plat_thread_create(plat_thread_fn fn, const char *name, void *data)
{
    plat_thread *t = malloc(sizeof *t);
    pthread_attr_t attr;
    (void)name;
    if (!t)
        return NULL;
    t->fn = fn;
    t->data = data;
    t->result = 0;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 256 * 1024);
    if (pthread_create(&t->id, &attr, plat_thread_entry_, t)) {
        free(t);
        t = NULL;
    }
    pthread_attr_destroy(&attr);
    return t;
}
static inline void plat_thread_wait(plat_thread *t, int *result)
{
    if (!t)
        return;
    pthread_join(t->id, NULL);
    if (result)
        *result = t->result;
    free(t);
}
/* the thread's struct is leaked on purpose: it may still be running */
static inline void plat_thread_detach(plat_thread *t)
{
    if (t)
        pthread_detach(t->id);
}

static inline uint32_t plat_ticks_ms(void) { return (uint32_t)(plat_time_ns() / 1000000u); }

#endif
