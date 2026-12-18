/* The race's chase camera, shared by the PC's race view and the Dreamcast:
   the eye `distance` behind the car's heading (plus `orbit`), 2.2 m up,
   looking at a point 2 m ahead of the car and 0.8 m up. pos and rot are
   gt4_race_run_pose's (y up, row-major, the car facing -z). */
#ifndef MOON_RACE_CAMERA_H
#define MOON_RACE_CAMERA_H

#define RACE_CAMERA_DISTANCE 6.5f
#define RACE_CAMERA_FOV_Y 40.0f /* degrees, vertical */

void race_chase_camera(const float pos[3], const float rot[9], float orbit, float distance,
                       float eye[3], float target[3]);
/* right, up and forward rows looking from eye at target, y up */
void race_look_at(const float eye[3], const float target[3], float r[3], float u[3], float f[3]);

#endif
