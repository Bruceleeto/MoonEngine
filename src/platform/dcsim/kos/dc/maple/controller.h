#include <stdint.h>
typedef struct { uint32_t buttons; int ltrig, rtrig, joyx, joyy, joy2x, joy2y; } cont_state_t;
enum { CONT_B = 2, CONT_A = 4, CONT_START = 8, CONT_DPAD_UP = 16, CONT_DPAD_DOWN = 32, CONT_DPAD_LEFT = 64,
       CONT_DPAD_RIGHT = 128, CONT_Y = 512, CONT_X = 1024 };
