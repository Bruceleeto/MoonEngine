/* Where the CPU is, sampled on a timer (dc_sample.c) */
#pragma once
void dc_sample_start(void);
void dc_sample_request(void); /* from an interrupt (the pad): started at the next frame */
void dc_sample_poll(void); /* each frame: writes the samples once there are enough */
