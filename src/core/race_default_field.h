/* The race field when nothing is chosen (--race-course without --race-car,
   and the Dreamcast build): the player's car first, then the opponents.
   GENERIC_CAR labels. One list for the PC game, make assets (which
   converts these cars for the Dreamcast) and the Dreamcast build. */
#ifndef MOON_RACE_DEFAULT_FIELD_H
#define MOON_RACE_DEFAULT_FIELD_H
#define MOON_DEFAULT_FIELD_CARS 6
static const char *const moon_default_field[MOON_DEFAULT_FIELD_CARS] = {
    "ka_01", "_1100_standard_type11_49", "z_act_70", "today_g_85", "midget2_d_type_98", "s500_63",
};
#endif
