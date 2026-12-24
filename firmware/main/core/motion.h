/*
 * Turns raw accelerometer readings (in g, chip axes) into screen tilt and shakes. Plain C.
 * Tilt is measured from how the device has been held for the last few seconds, not from flat,
 * so the Brick stays at home whether the device is on a table or upright in a hand.
 */
#pragma once

#include <stdbool.h>

#include "power.h"        /* how much counts as movement */

/*
 * Which way the chip is mounted is not known until it runs on the real board.
 * These two lines are the only place to change: screen x grows to the right, screen y grows down.
 */
#define TILT_SCREEN_X(ax, ay, az) (-(ax))
#define TILT_SCREEN_Y(ax, ay, az) (+(ay))

#define TILT_FULL_G       0.42f   /* this much sideways gravity (about 25 degrees) is full tilt */
#define TILT_REST_SECONDS 5.0f    /* how quickly a new way of holding it becomes the new "level" */
#define SHAKE_G           0.8f    /* a jolt this strong counts towards a shake */

typedef struct {
    bool started;
    float fx, fy, fz;        /* lightly smoothed reading */
    float rx, ry, rz;        /* how it is being held */
    float gx, gy, gz;        /* slow average, to take gravity out for shakes */
    float px, py, pz;        /* last jolt */
    int jolts;
    float since_jolt, cooldown;
    float tilt_x, tilt_y;    /* result, -1..1 */
    float level_x, level_y;  /* result: tilt from true level, -1..1 */
    float face_z;            /* result: gravity across the screen, in g */
    float sx, sy, sz;        /* how it was lying a moment ago */
    float dx, dy, dz;        /* smoothed distance from that */
    bool moving;             /* result: being moved or picked up right now */
} motion_t;

void motion_init(motion_t *m);
/* Returns true once when a shake is recognised. dt is the time since the last reading. */
bool motion_feed(motion_t *m, float ax, float ay, float az, float dt);
