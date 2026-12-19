/*
 * Is it alive? For the console, where a lockup says nothing by itself.
 * Every 5 seconds the race's logic, or without a race the frame, prints "alive:". A thread of its own
 * prints "STUCK:" when no frame has ended for 5 seconds, with where the game's
 * thread is (addresses for sh-elf-addr2line).
 *   alive goes on, "PVR waits given up" grows:  the PVR locked up
 *   STUCK:                                      the game's thread did
 *   neither:                                    the whole CPU or its bus
 */
#ifndef DC_ALIVE_H
#define DC_ALIVE_H
void dc_alive_start(void);  /* on the game's thread, after pvr_init */
void dc_alive_logic(void);  /* a step of the race */
void dc_alive_frame(void);  /* a frame's end, its scene still open */
void dc_alive_section(int stage); /* an SWP_ mark begins; -1: ends */
int dc_pvr_wait_ready(void);      /* KOS's waits give up after 100 ms: counted */
int dc_pvr_wait_render(void);
#endif
