/* Where the CPU is, sampled (dc_sample.h): TMU1 (free: KOS has TMU0 for its
   threads and TMU2 for its clock) interrupts DC_SAMPLE_HZ times a second and
   notes the address it stopped (pc) and the caller's (pr), for DC_SAMPLE_S
   seconds; then dc_sample_poll writes /pc/shots/samples.bin (dcload: onto
   the PC) and frees the buffer. tools/dc_samples.py reads it with the ELF:
   time by function and by source line. Costs ~100 cycles a sample (~0.2% of
   the CPU) and 8 bytes; nothing while off. A script line "<ms> sample"
   starts it. */
#include "dc_sample.h"

#ifdef MOON_DCSIM /* the simulator: no TMU */
void dc_sample_start(void) {}
void dc_sample_request(void) {}
void dc_sample_poll(void) {}
#else

#include <arch/irq.h>
#include <arch/timer.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#define DC_SAMPLE_HZ 4000u
#define DC_SAMPLE_S 5u
#define MOST (DC_SAMPLE_HZ * DC_SAMPLE_S)
#define TCR1 (*(volatile uint16_t *)0xffd8001c)
#define UNF 0x100

static uint32_t *buf; /* pc, pr */
static volatile unsigned taken;
static volatile int on, asked;

void dc_sample_request(void)
{
    asked = 1;
}

static void tick(irq_t src, irq_context_t *cx, void *data)
{
    (void)src, (void)data;
    TCR1 &= (uint16_t)~UNF;
    if (on && taken < MOST) {
        buf[taken * 2] = cx->pc;
        buf[taken * 2 + 1] = cx->pr;
        taken++;
    }
}

void dc_sample_start(void)
{
    if (buf)
        return;
    buf = malloc(MOST * 8);
    if (!buf) {
        printf("sample: no room for %u KB\n", MOST * 8 / 1024);
        return;
    }
    taken = 0;
    irq_set_handler(EXC_TMU1_TUNI1, tick, NULL);
    timer_prime(TMU1, DC_SAMPLE_HZ, 1);
    on = 1;
    timer_start(TMU1);
    printf("sample: %u a second for %u s\n", DC_SAMPLE_HZ, DC_SAMPLE_S);
}

void dc_sample_poll(void)
{
    if (asked) {
        asked = 0;
        dc_sample_start();
    }
    if (!buf || taken < MOST)
        return;
    on = 0;
    timer_stop(TMU1);
    timer_disable_ints(TMU1);
    irq_set_handler(EXC_TMU1_TUNI1, NULL, NULL);
    FILE *f = fopen("/pc/shots/samples.bin", "wb");
    size_t put = f ? fwrite(buf, 8, taken, f) : 0;
    if (f)
        fclose(f);
    printf("sample: %u written to /pc/shots/samples.bin (%s)\n", (unsigned)put, put == taken ? "good" : "FAILED");
    free(buf);
    buf = NULL;
}
#endif
