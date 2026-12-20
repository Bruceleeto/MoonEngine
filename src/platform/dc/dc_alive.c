/* See dc_alive.h. */
#include <arch/timer.h>
#include <dc/pvr.h>
#include <malloc.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include "dc_alive.h"
#include "dc_prof.h"
#ifndef MOON_DCSIM
#include <dc/asic.h>
#include <kos/dbgio.h>
#include <kos/thread.h>
#endif

enum { EVERY_MS = 5000, DEPTH = 32 };
#define REG(at) (*(volatile uint32_t *)(0xa05f8000u + (at)))
enum { TA_VERTBUF_START = 0x128, TA_VERTBUF_END = 0x130, TA_OPB_POS = 0x134, TA_VERTBUF_POS = 0x138 };

static volatile unsigned frames, steps, gave_up[2], errors[6];
static unsigned vertbuf_most, vertbuf_size;
/* the PVR's own times for a frame (pvr_get_stats), since the last line:
   rendering (ISP and TSP, after the lists are in) and taking the lists in */
static uint64_t rnd_sum, rnd_most, reg_sum;
static unsigned rnd_frames;
static size_t rnd_seen = (size_t)-1;
static volatile int stack[DEPTH], depth;
static pthread_t game;
static int started;

static unsigned now_ms(void)
{
    return (unsigned)(timer_ns_gettime64() / 1000000u);
}

void dc_alive_section(int stage)
{
    if (!started || !pthread_equal(pthread_self(), game))
        return;
    if (stage < 0)
        depth -= depth > 0;
    else {
        if (depth < DEPTH)
            stack[depth] = stage;
        depth++;
    }
}

int dc_pvr_wait_ready(void)
{
    int r = pvr_wait_ready();
    gave_up[0] += r < 0;
    return r;
}
int dc_pvr_wait_render(void)
{
    int r = pvr_wait_render_done();
    gave_up[1] += r < 0;
    return r;
}

/* the PVR's side, the same in both lines */
static int pvr_line(char *s, size_t n)
{
    const unsigned k = rnd_frames ? rnd_frames : 1;
    int put = snprintf(s, n, "PVR renders %.1f ms (most %.1f), takes in %.1f, ", (double)rnd_sum / 1e6 / k,
                       (double)rnd_most / 1e6, (double)reg_sum / 1e6 / k);
    rnd_sum = rnd_most = reg_sum = 0;
    rnd_frames = 0;
    if (put < 0 || (size_t)put >= n)
        return put;
    s += put, n -= (size_t)put;
    return put + snprintf(s, n, "PVR waits given up %u+%u, vertex buffer most %u of %u KB, "
                    "PVR errors: isp %u strip %u param %u opb %u input %u overflow %u",
                    gave_up[0], gave_up[1], vertbuf_most / 1024, vertbuf_size / 1024, errors[0],
                    errors[1], errors[2], errors[3], errors[4], errors[5]);
}

static void tell(void)
{
    static unsigned last, last_frames, last_steps;
    unsigned now = now_ms();
    if (last && now - last < EVERY_MS)
        return;
    if (last) {
        char s[320];
        unsigned took = now - last;
        pvr_line(s, sizeof s);
        printf("alive: %u s, %u frames and %u race steps in %u ms, heap %u KB, %s\n", now / 1000,
               frames - last_frames, steps - last_steps, took, (unsigned)(mallinfo().uordblks / 1024), s);
        fflush(stdout);
    }
    last = now_ms();
    last_frames = frames;
    last_steps = steps;
}

void dc_alive_logic(void)
{
    steps++;
    tell();
}

void dc_alive_frame(void)
{
    unsigned start = REG(TA_VERTBUF_START), used = REG(TA_VERTBUF_POS) - start;
    vertbuf_size = REG(TA_VERTBUF_END) - start;
    if (used > vertbuf_most && used < 8u << 20)
        vertbuf_most = used;
#ifndef MOON_DCSIM
    pvr_stats_t ps;
    if (!pvr_get_stats(&ps) && ps.frame_count != rnd_seen) { /* each frame the PVR finished, once */
        rnd_seen = ps.frame_count;
        rnd_sum += ps.rnd_last_time;
        reg_sum += ps.reg_last_time;
        if (ps.rnd_last_time > rnd_most)
            rnd_most = ps.rnd_last_time;
        rnd_frames++;
    }
#endif
    frames++;
    tell(); /* menus and loading have no race steps */
}

#ifndef MOON_DCSIM
static asic_evt_handler_entry_t kos_handler[6];
static void pvr_error(uint32_t code, void *data)
{
    unsigned i = code & 7;
    (void)data;
    if (i < 6) {
        errors[i]++;
        if (kos_handler[i].hdl)
            kos_handler[i].hdl(code, kos_handler[i].data);
    }
}

/* Straight to dcload: the stuck thread may hold stdout. */
static void say(const char *s)
{
    dbgio_write_str(s);
}

extern char _etext;
static int is_return(uint32_t a)
{
    if (a < 0x8c010004u || a >= (uint32_t)&_etext || (a & 1))
        return 0;
    uint16_t op = *(const uint16_t *)(a - 4);
    return (op & 0xf0ff) == 0x400b || (op & 0xf0ff) == 0x0003 || (op & 0xf000) == 0xb000;
}

static void report(const kthread_t *t, unsigned still)
{
    char s[320];
    int d = depth > DEPTH ? DEPTH : depth;
    snprintf(s, sizeof s, "STUCK: no frame for %u s (frame %u, race step %u), in section %d of %d marks\n",
             still / 1000, frames, steps, d ? stack[d - 1] : -1, d);
    say(s);
    snprintf(s, sizeof s, "STUCK: thread state %d, waiting for \"%s\", PC %08lx PR %08lx\nSTUCK: calls",
             (int)t->state, t->state == STATE_WAIT && t->wait_msg ? t->wait_msg : "nothing",
             (unsigned long)t->context.pc, (unsigned long)t->context.pr);
    say(s);
    uint32_t sp = t->context.r[15], low = (uint32_t)t->stack, end = low + t->stack_size;
    for (int n = 0; sp >= low && !(sp & 3) && sp < end && n < 16; sp += 4) {
        uint32_t a = *(const uint32_t *)sp;
        if (is_return(a)) {
            snprintf(s, sizeof s, " %08lx", (unsigned long)a);
            say(s);
            n++;
        }
    }
    say("\nSTUCK: ");
    pvr_line(s, sizeof s);
    say(s);
    say("\n");
}

static void *watch(void *data)
{
    const kthread_t *t = data;
    unsigned seen = frames, since = now_ms(), told = since;
    for (;;) {
        thd_sleep(500);
        unsigned now = now_ms();
        if (frames != seen) {
            seen = frames;
            since = told = now;
        } else if (now - told >= EVERY_MS) {
            report(t, now - since);
            told = now_ms();
        }
    }
    return NULL;
}
#endif

void dc_alive_start(void)
{
    if (started)
        return;
    game = pthread_self();
    started = 1;
#ifndef MOON_DCSIM
    for (int i = 0; i < 6; i++) {
        uint16_t code = (uint16_t)(ASIC_EVT_PVR_ISP_OUTOFMEM + i);
        kos_handler[i] = asic_evt_set_handler(code, pvr_error, NULL);
        asic_evt_enable(code, ASIC_IRQ_DEFAULT);
    }
    kthread_t *t = thd_create(1, watch, thd_get_current());
    if (t) /* ahead of the game's: it must run while that one spins */
        thd_set_prio(t, PRIO_DEFAULT - 1);
    else
        printf("alive: no thread to watch with\n");
#endif
}
