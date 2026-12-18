/*
 * Dreamcast entry point (first step): no renderer yet. Opens the extracted
 * game data (make assets) at /pc -- dcload's view of the pc/ folder on the
 * PC -- and runs a headless 6-car race on Tsukuba, printing the physics cost
 * per step, the same measurement as tools/physics_step_cost.c on the PC.
 *
 *   MoonEngine.elf [data dir] [course] [cars] [ticks]
 */
#include <kos.h>

#include "car.h"
#include "disc_replay.h"
#include "race_run.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

KOS_INIT_FLAGS(INIT_DEFAULT);

static int idle_pad(void *context, uint32_t car, uint8_t out[32], const uint8_t event[32])
{
    if (car != *(uint32_t *)context)
        return 0;
    memset(out, 0, 32);
    out[1] = 1;
    out[3] = event[3];
    memcpy(out + 16, event + 16, event[3] <= 16 ? event[3] : 16);
    return 1;
}

static int wheel(void *context, uint32_t car, int16_t out[2])
{
    (void)context;
    (void)car;
    out[0] = out[1] = 0;
    return 1;
}

static int vibration(void *context, uint32_t car, const uint8_t out[16])
{
    (void)context;
    (void)car;
    (void)out;
    return 1;
}

int main(int argc, char **argv)
{
    const char *data = argc > 1 ? argv[1] : "/pc";
    const char *course = argc > 2 ? argv[2] : "tsukuba";
    int cars = argc > 3 ? atoi(argv[3]) : 6;
    int ticks = argc > 4 ? atoi(argv[4]) : 600;
    if (cars < 1 || cars > 6 || ticks < 1)
        return 2;
    printf("MoonEngine (Dreamcast): data %s, course %s, %d cars, %d ticks\n", data, course, cars,
           ticks);

    const char *err = NULL;
    gt4_vol *vol = gt4_vol_open(data, &err);
    if (!vol) {
        printf("cannot open the game data at %s: %s\n", data, err ? err : "?");
        return 1;
    }
    gt4_disc_replay *reader = gt4_disc_replay_open(vol);
    gt4_replay_file donor;
    char error[256];
    if (!reader ||
        !gt4_disc_replay_read(reader, "/replay/Rdemo0/Rdemo0", &donor, error, sizeof error)) {
        printf("cannot read the demo replay (its car list is used)\n");
        return 1;
    }

    gt4_race_desc desc = {0};
    snprintf(desc.course, sizeof desc.course, "%s", course);
    desc.cars = cars;
    desc.bspec = 1;
    for (int car = 0; car < cars; car++)
        desc.car[car] = donor.car_id[0];
    gt4_race_run *run = gt4_race_run_open(data, &desc, error, sizeof error);
    if (!run) {
        printf("race: %s\n", error);
        return 1;
    }
    uint32_t player = gt4_race_run_car(run, 0);
    gt4_phys_pad = (gt4_phys_pads){&player, idle_pad, wheel, vibration};
    for (int warm = 0; warm < 60; warm++)
        if (!gt4_race_run_frame(run))
            return 1;
    uint64_t start = timer_us_gettime64();
    for (int tick = 0; tick < ticks; tick++)
        if (!gt4_race_run_frame(run))
            return 1;
    uint64_t us = timer_us_gettime64() - start;
    printf("course=%s cars=%d ticks=%d us_per_step=%.1f\n", course, cars, ticks,
           (double)us / ticks);

    gt4_race_run_close(run);
    gt4_phys_pad = (gt4_phys_pads){0};
    gt4_replay_free(&donor);
    gt4_disc_replay_close(reader);
    gt4_vol_close(vol);
    return 0;
}
