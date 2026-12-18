/* The race's chase camera (race_camera.h). */
#include "race_camera.h"

#include <math.h>

void race_chase_camera(const float pos[3], const float rot[9], float orbit, float distance,
                       float eye[3], float target[3])
{
    /* forward is -z of the model: minus the third column */
    float fx = -rot[2], fz = -rot[8], len = sqrtf(fx * fx + fz * fz);
    if (len < 1e-4f) {
        fx = 0;
        fz = 1;
        len = 1;
    }
    fx /= len;
    fz /= len;
    float h = atan2f(fx, fz) + orbit;
    eye[0] = pos[0] - sinf(h) * distance;
    eye[1] = pos[1] + 2.2f;
    eye[2] = pos[2] - cosf(h) * distance;
    target[0] = pos[0] + fx * 2;
    target[1] = pos[1] + .8f;
    target[2] = pos[2] + fz * 2;
}

void race_look_at(const float eye[3], const float target[3], float r[3], float u[3], float f[3])
{
    float d[3] = {target[0] - eye[0], target[1] - eye[1], target[2] - eye[2]};
    float len = sqrtf(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    for (int k = 0; k < 3; k++)
        f[k] = d[k] / len;
    r[0] = -f[2];
    r[1] = 0;
    r[2] = f[0];
    len = sqrtf(r[0] * r[0] + r[2] * r[2]);
    for (int k = 0; k < 3; k++)
        r[k] /= len;
    u[0] = r[1] * f[2] - r[2] * f[1];
    u[1] = r[2] * f[0] - r[0] * f[2];
    u[2] = r[0] * f[1] - r[1] * f[0];
}
