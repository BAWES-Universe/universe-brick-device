/*
 * Turns raw accelerometer readings (in g, chip axes) into screen tilt and shakes. Plain C.
 * Tilt is measured from how the device has been held for the last few seconds, not from flat,
 * so the Brick stays at home whether the device is on a table or upright in a hand.
 */
#pragma once

#include <stdbool.h>

#include "power.h"        /* how much counts as movement */

/*
 * How the chip is mounted: screen x grows to the right, screen y grows down, and things go towards
 * the low side. Taken from Waveshare's own motion demo for this board (ESP32-S3-Touch-AMOLED-1.75C,
 * examples/esp-idf/04_Immersive_block/main/main.c, lines 398 to 415). These two lines are the only
 * place to change.
 */
#define TILT_SCREEN_X(ax, ay, az) (+(ay))
#define TILT_SCREEN_Y(ax, ay, az) (+(ax))

/* ---- is it in a hand? A hand is never quite still; a table is. */
#define HAND_G             0.005f /* wandering this much from where it just was, on average */
#define HAND_KEEP_S        3.0f   /* and it still counts as held this long after */

/* ---- the level: quick the moment it is really tilted, quiet while it only trembles */
#define LEVEL_QUICK_S      0.02f  /* a quick look and a longer one: apart, it is being tilted, however slowly; */
#define LEVEL_LONG_S       0.15f  /* together, it only trembles */
#define LEVEL_TREMBLE_G    0.006f /* this far apart is already a tilt */
#define LEVEL_STILL_S      0.16f  /* how slowly the level follows while still */

#define TILT_FULL_G       0.42f   /* this much sideways gravity (about 25 degrees) is full tilt */
#define TILT_REST_SECONDS 5.0f    /* how quickly a new way of holding it becomes the new "level" */
#define SHAKE_G           0.8f    /* a jolt this strong counts towards a shake */

typedef struct {
    bool started;
    float fx, fy, fz;        /* lightly smoothed reading */
    float qx, qy, qz;        /* hardly smoothed at all */
    float mx, my, mz;        /* smoothed over longer */
    float lx, ly, lz;        /* what the level goes by */
    float rx, ry, rz;        /* how it is being held */
    float gx, gy, gz;        /* slow average, to take gravity out for shakes */
    float px, py, pz;        /* last jolt */
    int jolts;
    float since_jolt, cooldown;
    float tilt_x, tilt_y;    /* result, -1..1 */
    float gravity_x, gravity_y;   /* result: gravity along the screen's x and y, in g */
    float face_z;            /* result: gravity across the screen, in g */
    float hx, hy, hz, wander, hand_t;
    bool in_hand;            /* result: somebody is holding it */
    float sx, sy, sz;        /* how it was lying a moment ago */
    float dx, dy, dz;        /* smoothed distance from that */
    bool moving;             /* result: being moved or picked up right now */
} motion_t;

void motion_init(motion_t *m);
/* Returns true once when a shake is recognised. dt is the time since the last reading. */
bool motion_feed(motion_t *m, float ax, float ay, float az, float dt);
