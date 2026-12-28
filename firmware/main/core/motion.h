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

/*
 * The level: a filter that opens with speed (a "1 euro" filter). Held still it follows very slowly,
 * so that a hand's tremble and pulse do not show; turned, it follows at once. How fast it is being
 * turned is how far a quick look and a longer one have come apart.
 */
#define LEVEL_QUICK_S      0.02f
#define LEVEL_LONG_S       0.4f   /* long enough that a pulse's to and fro mostly cancels itself */
#define LEVEL_CUT_HZ       0.22f  /* how quickly it follows while still */
#define LEVEL_FREE_G_S     0.02f  /* turning slower than this, in g a second, counts as still */
#define LEVEL_GAIN         30.0f  /* and this much quicker for each g a second beyond it */

#define TILT_FULL_G       0.42f   /* this much sideways gravity (about 25 degrees) is full tilt */
#define TILT_REST_SECONDS 5.0f    /* how quickly a new way of holding it becomes the new "level", */
#define TILT_LEASH_G      0.6f    /* which is never further behind than this */
/*
 * Picking the device up and putting it down are not tilts to play with. Lying still, level is as it
 * lies. Lifted from there quickly, or just woken, level goes along until it is held still. And held
 * one way for a while, that becomes level soon.
 */
#define LIE_G             0.008f  /* lying: it has not wandered further than this... */
#define LIE_S             1.5f    /* ...for this long. A hand never manages that. */
#define LIE_FLAT_S        0.2f    /* flat on its back and this still, it has probably just been put down */
#define LIE_FLAT_G        0.07f
#define FLAT_NONE_G       0.035f  /* flat, nothing rolls however it was held before: no tilt at 2 degrees, */
#define FLAT_FULL_G       0.2f    /* all of it from 12 */
#define LIE_LEVEL_S       0.12f   /* how quickly level goes along */
#define LIFT_SOON_S       1.2f    /* a lift comes within this after it last lay still */
#define LIFT_G_S          0.4f    /* and turns it at least this fast, in g a second */
#define LIFT_MOST_S       2.5f    /* level goes along no longer than this */
#define LIFT_STILL_G_S    0.15f   /* turning slower than this... */
#define LIFT_STILL_S      0.25f   /* ...for this long, it is being held */
#define HOLD_G            0.1f    /* held one way: within about 6 degrees */
#define HOLD_S            2.0f
#define HOLD_LEVEL_S      0.35f
#define SHAKE_G           1.3f    /* a jolt this strong counts towards a shake */
#define SHAKE_APART_S     0.06f   /* and no sooner than this after the last one counted */
#define SHAKE_LASTS_S     0.15f   /* three of them over less than this is one knock, ringing */

typedef struct {
    bool started;
    float fx, fy, fz;        /* lightly smoothed reading */
    float qx, qy, qz;        /* hardly smoothed at all */
    float mx, my, mz;        /* smoothed over longer */
    float lx, ly, lz;        /* what the level goes by */
    float rx, ry, rz;        /* how it is being held */
    float gx, gy, gz;        /* slow average, to take gravity out for shakes */
    float px, py, pz;        /* last jolt */
    float ox, oy, oz, lying_s;    /* where it began to lie still, and for how long it has */
    float ex, ey, ez, holding_s;  /* the same for being held one way */
    float since_lying, lift_s, still_s;   /* lift_s: how much longer level goes along */
    int jolts;
    float since_jolt, shaken_for, cooldown;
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
/* The screen has just come on: the way it is held now, once it is held still, is level. */
void motion_woken(motion_t *m);
/* Returns true once when a shake is recognised. dt is the time since the last reading. */
bool motion_feed(motion_t *m, float ax, float ay, float az, float dt);
