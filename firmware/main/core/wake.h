/*
 * Lifting it to look, told apart from being carried about, from the same accelerometer readings as
 * the movement (in g, chip axes). Plain C, so the same file runs on the device and in the tests.
 * A lift: the way it is held has turned LIFT_TURN_DEG within LIFT_WITHIN_S, and then for
 * LIFT_HELD_S the glass faces up, between flat and LIFT_UP_DEG, and is held steady.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define LIFT_TURN_COS     0.906f    /* 25 degrees */
#define LIFT_WITHIN_S     1.5f
#define LIFT_HELD_S       0.25f     /* and lit within .6 s of coming to rest, screen chip's wake included */
#define LIFT_UP_Z         0.42f     /* the glass faces up, 65 degrees from flat at most */
#define LIFT_TURNING_G_S  0.3f      /* steady: turning slower than this, in g a second, */
#define LIFT_JOLT_G       0.15f     /* and no jolt: the reading's length this far from 1 g */
#define JOLTS_LAST_S      2.0f      /* a jolt still tells of walking this long after */

#define WAKE_PAST         18        /* ways it was held, a tenth of a second apart */

typedef struct {
    bool started, told;
    float fx, fy, fz;       /* lightly smoothed */
    float sx, sy, sz;       /* smoothed a little longer: how far the two are apart says how fast it turns */
    int8_t past[WAKE_PAST][3];     /* directions, 127 to the g: small, to spare the fast memory */
    int at;                 /* where the next one goes */
    float since_past, held_s, calm_s;
} wake_t;

void wake_init(wake_t *w);
/* One reading. +1 or -1 once when a lift has just been completed: the side of the chip's z that
   points up. Else 0. */
int wake_feed(wake_t *w, float ax, float ay, float az, float dt);
/* Walking, or anything else that jolts: there has been a jolt within JOLTS_LAST_S. */
static inline bool wake_jolted(const wake_t *w) { return w->calm_s < JOLTS_LAST_S; }
